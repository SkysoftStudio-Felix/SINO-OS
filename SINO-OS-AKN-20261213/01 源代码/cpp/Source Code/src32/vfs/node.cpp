#include "internal.h"
#include "../mm/kmalloc.h"

namespace vfs {
using namespace detail;
namespace detail {
bool valid_kind(NodeKind kind) {
  return kind == NodeKind::Regular || kind == NodeKind::Directory ||
         kind == NodeKind::Symlink || kind == NodeKind::Other;
}
Status valid_name(Name name) {
  if (!name.length || !name.bytes) { return Status::Invalid; }
  if (name.length > NameMax) { return Status::NameTooLong; }
  if (name.bytes[0] == '.' && (name.length == 1 || (name.length == 2 && name.bytes[1] == '.'))) {
    return Status::Invalid;
  }
  for (u32 i = 0; i < name.length; ++i) {
    if (!name.bytes[i] || name.bytes[i] == '/') { return Status::Invalid; }
  }
  return Status::Ok;
}
Status acquire(Mount& mount, u64 key, NodeRef& out) {
  if (out.valid()) { return Status::Invalid; }
  if (!key) { return Status::Corrupt; }
  for (Node* node = mount.nodes; node; node = node->next) {
    if (node->key == key) {
      Status status = node->refs.retain();
      if (status == Status::Ok) { Access::set(out, node); }
      return status;
    }
  }
  Status status = mount.refs.retain();
  if (status != Status::Ok) { return status; }
  auto* node = static_cast<Node*>(kzalloc(sizeof(Node)));
  if (!node) { --mount.refs.value; return Status::NoMemory; }
  BackendStat data{};
  status = mount.ops->load(mount.context, key, data);
  if (status == Status::Ok) {
    const u32 tokens = data.kind == NodeKind::Directory ? 2 : 1;
    if (!valid_kind(data.kind)) { status = Status::Corrupt; }
    else if (!registry.instances.available(1) || !mount.changes.available(tokens)) { status = Status::Limit; }
    if (status == Status::Ok) {
      registry.instances.take(1, node->instance);
      mount.changes.take(tokens, node->change);
      node->directory_change = tokens == 2 ? node->change + 1 : 0;
    } else { mount.ops->forget(mount.context, key); }
  }
  if (status != Status::Ok) { kfree(node); --mount.refs.value; return status; }
  node->mount = &mount; node->key = key; node->kind = data.kind; node->refs.value = 1;
  node->next = mount.nodes;
  if (node->next) { node->next->previous = node; }
  mount.nodes = node; Access::set(out, node); return Status::Ok;
}
}
Status retain(const NodeRef& source, NodeRef& out) {
  if (out.valid()) { return Status::Invalid; }
  Node* node = Access::get(source);
  if (!node) { return Status::BadHandle; }
  Status status = node->refs.retain();
  if (status == Status::Ok) { Access::set(out, node); }
  return status;
}
void release(NodeRef& ref) {
  Node* node = Access::get(ref);
  if (!node) { return; }
  Access::set(ref, static_cast<Node*>(nullptr));
  if (--node->refs.value) { return; }
  Mount* mount = node->mount;
  if (node->previous) { node->previous->next = node->next; } else { mount->nodes = node->next; }
  if (node->next) { node->next->previous = node->previous; }
  mount->ops->forget(mount->context, node->key);
  kfree(node); --mount->refs.value;
}
Status retain(const PathRef& source, PathRef& out) {
  if (out.mount.valid() || out.node.valid()) { return Status::Invalid; }
  Node* node = Access::get(source.node);
  if (!node || !source.mount.valid()) { return Status::BadHandle; }
  if (node->mount != Access::get(source.mount)) { return Status::Invalid; }
  Status status = retain(source.mount, out.mount);
  if (status != Status::Ok) { return status; }
  status = retain(source.node, out.node);
  if (status != Status::Ok) { release(out.mount); }
  return status;
}
void release(PathRef& ref) { release(ref.node); release(ref.mount); }
Status lookup(const NodeRef& parent, Name name, NodeRef& out) {
  if (out.valid()) { return Status::Invalid; }
  Node* node = Access::get(parent);
  if (!node) { return Status::BadHandle; }
  if (node->kind != NodeKind::Directory) { return Status::NotDirectory; }
  Status status = valid_name(name);
  if (status != Status::Ok) { return status; }
  Mount& mount = *node->mount;
  if (!mount.ops->lookup) { return Status::NotSupported; }
  u64 key = 0;
  status = mount.ops->lookup(mount.context, node->key, name, key);
  return status == Status::Ok ? acquire(mount, key, out) : status;
}
Status stat(const NodeRef& ref, NodeStat& out) {
  Node* node = Access::get(ref);
  if (!node) { return Status::BadHandle; }
  Mount& mount = *node->mount;
  BackendStat data{};
  Status status = mount.ops->stat(mount.context, node->key, data);
  if (status != Status::Ok) { return status; }
  if (data.kind != node->kind) { return Status::Corrupt; }
  out = {{mount.id, node->key}, node->instance, node->change, node->directory_change,
         data.size, data.kind, data.uid, data.gid, data.mode, data.links,
         data.access_time, data.modify_time, data.change_time, data.allocated_bytes, mount.readonly};
  return Status::Ok;
}
Status operation_status(const NodeRef& ref, Operation operation) {
  Node* node = Access::get(ref);
  if (!node) { return Status::BadHandle; }
  Mount& mount = *node->mount;
  if (operation >= Operation::Create && operation <= Operation::Commit && mount.readonly) {
    return Status::ReadOnly;
  }
  const BackendOps& ops = *mount.ops;
  bool present = false;
  switch (operation) {
    case Operation::Root: present = ops.root; break;
    case Operation::Lookup: present = ops.lookup; break;
    case Operation::Stat: present = ops.stat; break;
    case Operation::Iterate: present = ops.iterate; break;
    case Operation::ReadAt: present = ops.read_at; break;
    case Operation::Create: present = ops.create; break;
    case Operation::Remove: present = ops.remove; break;
    case Operation::Rename: present = ops.rename; break;
    case Operation::WriteAt: present = ops.write_at; break;
    case Operation::Truncate: present = ops.truncate; break;
    case Operation::Stage: present = ops.stage; break;
    case Operation::Publish: present = ops.publish; break;
    case Operation::Commit: present = ops.commit; break;
    default: return Status::Invalid;
  }
  return present ? Status::Ok : Status::NotSupported;
}
Status prepare_change(const NodeRef& ref, ChangeKind kind, ChangeTicket& ticket) {
  if (Access::node(ticket).valid()) { return Status::Invalid; }
  Node* node = Access::get(ref);
  if (!node) { return Status::BadHandle; }
  if (kind != ChangeKind::Content && kind != ChangeKind::DirectoryEntries) { return Status::Invalid; }
  if (node->mount->readonly) { return Status::ReadOnly; }
  if (node->changing) { return Status::Busy; }
  if (kind == ChangeKind::DirectoryEntries && node->kind != NodeKind::Directory) { return Status::NotDirectory; }
  u32 count = kind == ChangeKind::DirectoryEntries ? 2 : 1;
  if (!node->mount->changes.available(count)) { return Status::Limit; }
  Status status = retain(ref, Access::node(ticket));
  if (status != Status::Ok) { return status; }
  node->mount->changes.take(count, Access::change(ticket));
  Access::directory(ticket) = count == 2 ? Access::change(ticket) + 1 : 0;
  node->changing = true; return Status::Ok;
}
void finish_change(ChangeTicket& ticket, bool changed) {
  Node* node = Access::get(Access::node(ticket));
  if (!node) { return; }
  if (changed) {
    node->change = Access::change(ticket);
    if (Access::directory(ticket)) { node->directory_change = Access::directory(ticket); }
  }
  node->changing = false; release(Access::node(ticket));
  Access::change(ticket) = 0; Access::directory(ticket) = 0;
}
Status reserve_node(const NodeRef& parent, NodeKind kind, NodeReservation& out) {
  if (Access::reserved(out)) { return Status::Invalid; }
  Node* directory = Access::get(parent);
  if (!directory) { return Status::BadHandle; }
  if (directory->kind != NodeKind::Directory) { return Status::NotDirectory; }
  if (kind != NodeKind::Regular && kind != NodeKind::Directory) { return Status::NotSupported; }
  Mount& mount = *directory->mount;
  if (mount.readonly) { return Status::ReadOnly; }
  const u32 tokens = kind == NodeKind::Directory ? 2 : 1;
  if (!registry.instances.available(1) || !mount.changes.available(tokens)) { return Status::Limit; }
  Status status = mount.refs.retain();
  if (status != Status::Ok) { return status; }
  auto* node = static_cast<Node*>(kzalloc(sizeof(Node)));
  if (!node) { --mount.refs.value; return Status::NoMemory; }
  registry.instances.take(1, node->instance); mount.changes.take(tokens, node->change);
  node->directory_change = tokens == 2 ? node->change + 1 : 0;
  node->mount = &mount; node->kind = kind;
  Access::reserved(out) = node; return Status::Ok;
}
void release(NodeReservation& reservation) {
  Node* node = Access::reserved(reservation);
  if (!node) { return; }
  Access::reserved(reservation) = nullptr;
  --node->mount->refs.value; kfree(node);
}
namespace detail {
Status adopt_node(NodeReservation& reservation, const CreatedNode& created, NodeRef& out) {
  Node* node = Access::reserved(reservation);
  if (!node || out.valid()) { return Status::Invalid; }
  Mount& mount = *node->mount;
  bool valid = created.key && created.stat.kind == node->kind;
  for (Node* live = mount.nodes; live; live = live->next) {
    if (live->key == created.key) { valid = false; break; }
  }
  if (!valid) {
    if (created.key) { mount.ops->forget(mount.context, created.key); }
    return Status::Corrupt;
  }
  node->key = created.key; node->refs.value = 1; node->next = mount.nodes;
  if (node->next) { node->next->previous = node; }
  mount.nodes = node; Access::set(out, node); Access::reserved(reservation) = nullptr;
  return Status::Ok;
}
}
}
