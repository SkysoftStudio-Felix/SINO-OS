#include "internal.h"

namespace vfs {
using namespace detail;
namespace {
// These guards only return already-owned metadata/references. They never
// allocate, wait, flush or start device cleanup in their destructors.
struct HeldNode { NodeRef ref; ~HeldNode() { release(ref); } };
struct HeldPath { PathRef ref; ~HeldPath() { release(ref); } };
struct Reserved { NodeReservation ref; ~Reserved() { release(ref); } };
struct Changes {
  ChangeTicket tickets[4];
  u32 count = 0;
  Status add(const NodeRef& ref, ChangeKind kind = ChangeKind::Content) {
    if (count == 4) { return Status::Limit; }
    Status status = prepare_change(ref, kind, tickets[count]);
    if (status == Status::Ok) { ++count; }
    return status;
  }
  void finish(bool changed) {
    while (count) { finish_change(tickets[--count], changed); }
  }
  ~Changes() { finish(false); }
};
Status regular(const NodeRef& ref, Operation operation) {
  Status status = operation_status(ref, operation);
  if (status != Status::Ok) { return status; }
  Node* node = Access::get(ref);
  if (node->kind == NodeKind::Directory) { return Status::IsDirectory; }
  return node->kind == NodeKind::Regular ? Status::Ok : Status::NotSupported;
}
Status range(u64 offset, const void* buffer, u32 bytes) {
  if (bytes > IoMax) { return Status::Limit; }
  if (bytes && !buffer) { return Status::Invalid; }
  return (u64)bytes > ~0ull - offset ? Status::FileTooLarge : Status::Ok;
}
Status parent_request(const ParentPath& target, Operation operation) {
  Status status = inspect_path(target.parent);
  if (status != Status::Ok) { return status; }
  if (Access::get(target.parent.node)->kind != NodeKind::Directory) { return Status::NotDirectory; }
  status = valid_name(target.name());
  return status == Status::Ok ? operation_status(target.parent.node, operation) : status;
}
Status kind_status(NodeKind actual, NodeKind expected, bool require_directory) {
  if (require_directory && actual != NodeKind::Directory) { return Status::NotDirectory; }
  if (expected != NodeKind::Regular && expected != NodeKind::Directory) { return Status::NotSupported; }
  if (actual == NodeKind::Directory && expected != NodeKind::Directory) { return Status::IsDirectory; }
  if (actual != NodeKind::Directory && expected == NodeKind::Directory) { return Status::NotDirectory; }
  return actual == expected ? Status::Ok : Status::NotSupported;
}
Status changed_result(MutationResult result) {
  return result.status == Status::Ok && !result.changed ? Status::Corrupt : result.status;
}
bool published_unchanged(const Stage& stage) {
  return Access::get(Access::data(stage))->change == Access::published_change(stage);
}
}
IoResult read_at(const NodeRef& ref, u64 offset, void* buffer, u32 bytes) {
  Status status = range(offset, buffer, bytes);
  if (status == Status::Ok) { status = regular(ref, Operation::ReadAt); }
  if (status != Status::Ok || !bytes) { return {status, 0}; }
  NodeStat data{};
  status = stat(ref, data);
  if (status != Status::Ok) { return {status, 0}; }
  if (offset >= data.size) { return {Status::Ok, 0}; }
  if (data.size - offset < bytes) { bytes = (u32)(data.size - offset); }
  Node* node = Access::get(ref);
  IoResult result = node->mount->ops->read_at(node->mount->context, node->key, offset, buffer, bytes);
  return result.bytes <= bytes ? result : IoResult{Status::Corrupt, 0};
}
IoResult write_at(const NodeRef& ref, u64 offset, const void* buffer, u32 bytes) {
  Status status = range(offset, buffer, bytes);
  if (status == Status::Ok) { status = regular(ref, Operation::WriteAt); }
  if (status != Status::Ok || !bytes) { return {status, 0}; }
  Changes changes;
  status = changes.add(ref);
  if (status != Status::Ok) { return {status, 0}; }
  Node* node = Access::get(ref);
  WriteResult result = node->mount->ops->write_at(node->mount->context, node->key, offset, buffer, bytes);
  // A broken backend count makes output unusable, but must not leave an old
  // observation token apparently valid after a possible write.
  changes.finish(result.changed || result.bytes != 0);
  if (result.bytes > bytes || (result.bytes && !result.changed)) { return {Status::Corrupt, 0}; }
  return {result.status, result.bytes};
}
IoResult append(const NodeRef& ref, const void* buffer, u32 bytes) {
  Status status = range(0, buffer, bytes);
  if (status == Status::Ok) { status = regular(ref, Operation::WriteAt); }
  if (status != Status::Ok || !bytes) { return {status, 0}; }
  NodeStat data{};
  status = stat(ref, data);
  if (status != Status::Ok) { return {status, 0}; }
  return write_at(ref, data.size, buffer, bytes);
}
Status create(const ParentPath& target, NodeKind kind, NodeReservation& reservation, NodeRef& out) {
  if (out.valid() || !Access::reserved(reservation)) { return Status::Invalid; }
  Status status = parent_request(target, Operation::Create);
  if (status != Status::Ok) { return status; }
  Node* reserved = Access::reserved(reservation);
  Mount& mount = *Access::get(target.parent.mount);
  if (reserved->mount != &mount) { return Status::CrossDevice; }
  if (reserved->kind != kind) { return Status::Invalid; }
  status = kind_status(kind, kind, target.require_directory);
  if (status != Status::Ok) { return status; }
  HeldNode existing;
  status = lookup(target.parent.node, target.name(), existing.ref);
  if (status == Status::Ok) { return Status::Exists; }
  if (status != Status::NotFound) { return status; }
  Changes changes;
  status = changes.add(target.parent.node, ChangeKind::DirectoryEntries);
  if (status != Status::Ok) { return status; }
  CreatedNode created{};
  MutationResult result = mount.ops->create(mount.context, Access::get(target.parent.node)->key,
                                           target.name(), kind, created);
  changes.finish(result.changed);
  status = changed_result(result);
  if (result.status == Status::Ok) {
    // Even a protocol error must return the successful load-equivalent pin.
    if (status != Status::Ok) {
      if (created.key) { mount.ops->forget(mount.context, created.key); }
    } else { status = adopt_node(reservation, created, out); }
  }
  release(reservation); return status;
}
Status truncate(const NodeRef& ref, u64 length) {
  Status status = regular(ref, Operation::Truncate);
  if (status != Status::Ok) { return status; }
  NodeStat data{};
  status = stat(ref, data);
  if (status != Status::Ok || data.size == length) { return status; }
  Changes changes;
  status = changes.add(ref);
  if (status != Status::Ok) { return status; }
  Node* node = Access::get(ref);
  MutationResult result = node->mount->ops->truncate(node->mount->context, node->key, length);
  changes.finish(result.changed); return changed_result(result);
}
Status remove(const ParentPath& target, NodeKind expected) {
  Status status = parent_request(target, Operation::Remove);
  if (status != Status::Ok) { return status; }
  HeldNode node;
  status = lookup(target.parent.node, target.name(), node.ref);
  if (status != Status::Ok) { return status; }
  status = kind_status(Access::get(node.ref)->kind, expected, target.require_directory);
  if (status == Status::Ok) { status = namespace_change_status(node.ref); }
  if (status != Status::Ok) { return status; }
  Changes changes;
  status = changes.add(target.parent.node, ChangeKind::DirectoryEntries);
  if (status == Status::Ok) { status = changes.add(node.ref); }
  if (status != Status::Ok) { return status; }
  Mount& mount = *Access::get(target.parent.mount);
  MutationResult result = mount.ops->remove(mount.context, Access::get(target.parent.node)->key,
                                           target.name(), expected);
  changes.finish(result.changed); return changed_result(result);
}
Status rename(const ParentPath& source, const ParentPath& destination) {
  Status status = inspect_path(source.parent);
  if (status == Status::Ok) { status = inspect_path(destination.parent); }
  if (status != Status::Ok) { return status; }
  if (Access::get(source.parent.mount) != Access::get(destination.parent.mount)) { return Status::CrossDevice; }
  status = parent_request(source, Operation::Rename);
  if (status == Status::Ok) { status = parent_request(destination, Operation::Rename); }
  if (status != Status::Ok) { return status; }
  HeldPath node;
  status = lookup(source.parent.node, source.name(), node.ref.node);
  if (status != Status::Ok) { return status; }
  status = retain(source.parent.mount, node.ref.mount);
  if (status != Status::Ok) { return status; }
  NodeKind kind = Access::get(node.ref.node)->kind;
  status = kind_status(kind, kind, source.require_directory || destination.require_directory);
  if (status == Status::Ok) {
    status = kind == NodeKind::Directory ? directory_move_status(node.ref, destination.parent) :
        namespace_change_status(node.ref.node);
  }
  if (status != Status::Ok) { return status; }
  HeldNode existing;
  status = lookup(destination.parent.node, destination.name(), existing.ref);
  if (status == Status::Ok) { return Status::Exists; }
  if (status != Status::NotFound) { return status; }
  Changes changes;
  status = changes.add(source.parent.node, ChangeKind::DirectoryEntries);
  if (status == Status::Ok && Access::get(source.parent.node) != Access::get(destination.parent.node)) {
    status = changes.add(destination.parent.node, ChangeKind::DirectoryEntries);
  }
  if (status == Status::Ok) { status = changes.add(node.ref.node); }
  if (status != Status::Ok) { return status; }
  Mount& mount = *Access::get(source.parent.mount);
  MutationResult result = mount.ops->rename(mount.context, Access::get(source.parent.node)->key, source.name(),
                                           Access::get(destination.parent.node)->key, destination.name());
  changes.finish(result.changed); return changed_result(result);
}
Status stage(const ParentPath& target, Expectation expectation, const NodeRef* observed,
             u64 expected_change, Stage& out) {
  if (Access::data(out).valid() || Access::parent(Access::observation(out)).valid()) { return Status::Invalid; }
  Status status = parent_request(target, Operation::Stage);
  if (status != Status::Ok) { return status; }
  if (target.require_directory) { return Status::NotDirectory; }
  status = observe(target.parent.node, target.name(), expectation, observed, expected_change, Access::observation(out));
  if (status != Status::Ok) { return status; }
  BackendStat attrs{NodeKind::Regular, 0, 0, 0, 0644, 0, 0, 0, 0};
  u64 old_key = 0;
  if (expectation == Expectation::Present) {
    NodeStat old{};
    status = stat(*observed, old);
    if (status != Status::Ok) { release(out); return status; }
    old_key = old.identity.object_key; attrs.uid = old.uid; attrs.gid = old.gid; attrs.mode = old.mode;
  }
  Reserved reserved;
  status = reserve_node(target.parent.node, NodeKind::Regular, reserved.ref);
  if (status != Status::Ok) { release(out); return status; }
  Mount& mount = *Access::get(target.parent.mount);
  CreatedNode created{};
  status = mount.ops->stage(mount.context, Access::get(target.parent.node)->key, old_key, attrs, created);
  if (status == Status::Ok) {
    if (created.stat.kind != NodeKind::Regular || created.stat.size || created.stat.links ||
        created.stat.uid != attrs.uid || created.stat.gid != attrs.gid || created.stat.mode != attrs.mode) {
      if (created.key) { mount.ops->forget(mount.context, created.key); }
      status = Status::Corrupt;
    } else { status = adopt_node(reserved.ref, created, Access::data(out)); }
  }
  if (status != Status::Ok) { release(out); }
  return status;
}
IoResult read_at(const Stage& stage, u64 offset, void* buffer, u32 bytes) {
  if (Access::published(stage)) { return {Status::Busy, 0}; }
  return read_at(Access::data(stage), offset, buffer, bytes);
}
IoResult write_at(Stage& stage, u64 offset, const void* buffer, u32 bytes) {
  if (Access::published(stage)) { return {Status::Busy, 0}; }
  return write_at(Access::data(stage), offset, buffer, bytes);
}
IoResult append(Stage& stage, const void* buffer, u32 bytes) {
  if (Access::published(stage)) { return {Status::Busy, 0}; }
  return append(Access::data(stage), buffer, bytes);
}
Status publish(Stage& stage) {
  const NodeRef& data = Access::data(stage);
  if (!data.valid()) { return Status::BadHandle; }
  if (Access::published(stage)) { return published_unchanged(stage) ? Status::Ok : Status::Changed; }
  Observation& observation = Access::observation(stage);
  const NodeRef& parent = Access::parent(observation);
  if (!parent.valid()) { return Status::BadHandle; }
  Node* node = Access::get(data);
  if (node->mount != Access::get(parent)->mount) { return Status::CrossDevice; }
  Status status = operation_status(parent, Operation::Publish);
  if (status != Status::Ok) { return status; }
  Changes changes;
  status = changes.add(parent, ChangeKind::DirectoryEntries);
  if (status == Status::Ok) { status = changes.add(data); }
  if (status == Status::Ok && Access::target(observation).valid()) { status = changes.add(Access::target(observation)); }
  if (status != Status::Ok) { return status; }
  status = check_observation(observation);
  if (status != Status::Ok) { return status; }
  MutationResult result = node->mount->ops->publish(node->mount->context, Access::get(parent)->key,
                                                  Access::name(observation), node->key);
  changes.finish(result.changed);
  if (result.changed) {
    Access::published(stage) = true; Access::published_change(stage) = node->change;
    release(observation);
  }
  return changed_result(result);
}
Status commit(Stage& stage) {
  if (!Access::data(stage).valid()) { return Status::BadHandle; }
  if (!Access::published(stage)) { return Status::Again; }
  if (!published_unchanged(stage)) { return Status::Changed; }
  Status status = operation_status(Access::data(stage), Operation::Commit);
  if (status != Status::Ok) { return status; }
  if (Access::durable(stage)) { return Status::Ok; }
  Node* node = Access::get(Access::data(stage));
  CommitResult result = node->mount->ops->commit(node->mount->context, node->key, Access::published_change(stage));
  if (result.status == Status::Ok) {
    if (!result.sequence) { return Status::Corrupt; }
    Access::commit_sequence(stage) = result.sequence; Access::durable(stage) = true;
  }
  return result.status;
}
Status stage_info(const Stage& stage, StageInfo& out) {
  Node* node = Access::get(Access::data(stage));
  if (!node) { return Status::BadHandle; }
  out = {{node->mount->id, node->key}, Access::published_change(stage), Access::published(stage), Access::durable(stage), Access::commit_sequence(stage)};
  return Status::Ok;
}
void release(Stage& stage) {
  release(Access::observation(stage)); release(Access::data(stage));
  Access::published_change(stage) = 0; Access::published(stage) = false; Access::durable(stage) = false;
  Access::commit_sequence(stage) = 0;
}
}
