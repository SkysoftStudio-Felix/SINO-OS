#include "request.h"
#include "directory.h"
#include "internal.h"
#include "../api.h"
#include "../mm/kmalloc.h"

namespace vfs {
namespace {
using detail::Access;
constexpr u32 flag(RequestFlag f) { return (u32)f; }
bool has(u32 flags, RequestFlag f) { return (flags & flag(f)) != 0; }
bool span(UserRegion r) {
  return r.bytes ? r.address && (u64)r.address + r.bytes <= 0x100000000ull : r.address == 0;
}
bool overlap(UserRegion a, UserRegion b) {
  return a.bytes && b.bytes && (u64)a.address < (u64)b.address + b.bytes &&
      (u64)b.address < (u64)a.address + a.bytes;
}
bool equal(UserRegion a, UserRegion b) { return a.address == b.address && a.bytes == b.bytes; }
bool inout_header(RequestKind kind) {
  return kind == RequestKind::DirectoryRead || kind == RequestKind::Stat || kind == RequestKind::Publish || kind == RequestKind::Commit;
}
bool path_operation(RequestKind k) {
  return k == RequestKind::Open || k == RequestKind::Remove || k == RequestKind::Rename || k == RequestKind::Stage;
}
struct HeldPath { PathRef value; ~HeldPath() { release(value); } };
struct HeldParent { ParentPath value; ~HeldParent() { release(value); } };
struct HeldReservation { NodeReservation value; ~HeldReservation() { release(value); } };
void take_node(NodeRef& source, NodeRef& out) { Access::set(out, Access::get(source)); Access::set<detail::Node>(source, nullptr); }

class PreparedRequest {
  const RequestInput& input;
  const RequestAdapter& adapter;
  RequestSpec spec;
  alignas(8) u8 header[RequestHeaderMax]{};
  char* paths = nullptr;
  u32 lengths[2]{};
  void* data = nullptr;
  void* output = nullptr;
  RequestBinding bindings[3];
  u32 acquired = 0;
  ReservedOpen reserved;
  bool report_publication = false;
  RequestOutcome result;

  Status user_status(Status status) {
    if (status == Status::NoMemory) { result.retry = RetryPoint::UserPreparation; }
    return status;
  }
  Status validate() {
    RequestKind k = input.kind;
    if ((u32)k > (u32)RequestKind::Commit || (!input.handle && !(k == RequestKind::Rename && spec.source_handle)) ||
        (k != RequestKind::Rename && spec.source_handle)) { return Status::Invalid; }
    if (!span(spec.data) || !span(spec.output)) { return Status::Invalid; }
    if (spec.data.bytes > IoMax || spec.output.bytes > IoMax) { return Status::Limit; }
    if (overlap(spec.data, input.header) || overlap(spec.data, spec.output)) { return Status::Invalid; }
    if (overlap(spec.output, input.header) &&
        !(inout_header(k) && equal(spec.output, input.header))) { return Status::Invalid; }
    if (path_operation(k) != (spec.path != 0) ||
        (k == RequestKind::Rename) != (spec.second_path != 0) ||
        (k == RequestKind::Rename) != (spec.second_handle != 0)) { return Status::Invalid; }
    u32 allowed = 0;
    if (k == RequestKind::Open) {
      allowed = flag(RequestFlag::Create) | flag(RequestFlag::Exclusive) | flag(RequestFlag::Truncate) | flag(RequestFlag::Directory);
      if (has(spec.flags, RequestFlag::Exclusive) && !has(spec.flags, RequestFlag::Create)) { return Status::Invalid; }
      if (has(spec.flags, RequestFlag::Directory)) {
        if (directory_rights(spec.rights) != Status::Ok || has(spec.flags, RequestFlag::Truncate)) { return Status::Invalid; }
      } else if (file_authority(spec.rights, Operation::Stat) != Status::Ok ||
          (has(spec.flags, RequestFlag::Truncate) && !(spec.rights & FS_WRITE))) { return Status::Invalid; }
    } else if (spec.rights) { return Status::Invalid; }
    if (k == RequestKind::Remove) { allowed = flag(RequestFlag::Directory); }
    if (k == RequestKind::Write) { allowed = flag(RequestFlag::Append); }
    if (k == RequestKind::Stage) {
      allowed = flag(RequestFlag::Absent);
      if (has(spec.flags, RequestFlag::Absent) ? (spec.observed_handle || spec.expected_change) :
          (!spec.observed_handle || !spec.expected_change)) { return Status::Invalid; }
    } else if (spec.observed_handle || spec.expected_change) { return Status::Invalid; }
    if (spec.flags & ~allowed) { return Status::Invalid; }
    bool io = k == RequestKind::Read || k == RequestKind::Write;
    if ((!io && spec.offset) || (k != RequestKind::DirectoryRead && spec.cursor) ||
        (has(spec.flags, RequestFlag::Append) && k == RequestKind::Write && spec.offset)) { return Status::Invalid; }
    if (io && (u64)spec.data.bytes > ~0ull - spec.offset) { return Status::FileTooLarge; }
    if (!io && k != RequestKind::DirectoryRead && spec.data.bytes) { return Status::Invalid; }
    bool needs_output = k == RequestKind::Stat || k == RequestKind::DirectoryRead ||
        k == RequestKind::Publish || k == RequestKind::Commit;
    if ((needs_output && !spec.output.bytes) || (spec.output.bytes && !adapter.encode)) { return Status::Invalid; }
    return Status::Ok;
  }
  Status prepare() {
    if (!adapter.prepare || !adapter.decode || !adapter.acquire || !adapter.drop ||
        !span(input.header) || input.header.bytes > RequestHeaderMax) { return Status::Invalid; }
    void* mapped = nullptr;
    if (input.header.bytes) {
      Status status = user_status(adapter.prepare(adapter.context, input.header,
          inout_header(input.kind) ? UserAccess::ReadWrite : UserAccess::Read, mapped));
      if (status != Status::Ok) { return status; }
      if (!mapped) { return Status::Corrupt; }
      for (u32 i = 0; i < input.header.bytes; ++i) { header[i] = static_cast<const u8*>(mapped)[i]; }
    }
    Status status = adapter.decode(adapter.context, input, header, spec);
    if (status == Status::Ok) { status = validate(); }
    if (status != Status::Ok) { return status; }
    if (path_operation(input.kind)) {
      if (!adapter.copy_path) { return Status::Invalid; }
      u32 count = input.kind == RequestKind::Rename ? 2 : 1;
      paths = static_cast<char*>(kzalloc(count * PathBytes));
      if (!paths) { return Status::NoMemory; } // Kernel metadata: never replay.
      for (u32 i = 0; i < count; ++i) {
        u32 address = i ? spec.second_path : spec.path;
        char* destination = paths + i * PathBytes;
        status = user_status(adapter.copy_path(adapter.context, address, destination, PathBytes, lengths[i]));
        if (status != Status::Ok) { return status; }
        if (lengths[i] >= PathBytes) { return Status::NameTooLong; }
        if (!lengths[i] || destination[lengths[i]] || (u64)address + lengths[i] + 1 > 0x100000000ull) { return Status::Invalid; }
        for (u32 j = 0; j < lengths[i]; ++j) { if (!destination[j]) { return Status::Invalid; } }
        status = validate_path({destination, lengths[i]});
        if (status != Status::Ok) { return status; }
      }
    }
    if (spec.data.bytes) {
      status = user_status(adapter.prepare(adapter.context, spec.data,
          input.kind == RequestKind::Write ? UserAccess::Read : UserAccess::Write, data));
      if (status != Status::Ok) { return status; }
      if (!data) { return Status::Corrupt; }
    }
    if (spec.output.bytes) {
      if (inout_header(input.kind) && equal(spec.output, input.header)) { output = mapped; }
      else {
        status = user_status(adapter.prepare(adapter.context, spec.output, UserAccess::Write, output));
        if (status != Status::Ok) { return status; }
      }
      if (!output) { return Status::Corrupt; }
    }
    return Status::Ok;
  }
  PathView path(u32 index = 0) const { return {paths + index * PathBytes, lengths[index]}; }
  Status acquire(u32 handle, RequestBinding*& out) {
    if (acquired == 3) { return Status::Corrupt; }
    out = &bindings[acquired++];
    Status status = adapter.acquire(adapter.context, handle, *out);
    if (status != Status::Ok) { return status; }
    if (!out->lease) { return Status::Corrupt; }
    switch (out->kind) {
      case BindingKind::Directory: return out->directory ? Status::Ok : Status::Corrupt;
      case BindingKind::File: return out->file && out->file->valid() ? Status::Ok : Status::BadHandle;
      case BindingKind::Stage: return out->staging ? Status::Ok : Status::Corrupt;
      default: return Status::Corrupt;
    }
  }
  Status directory(const RequestBinding& binding, AuthorityContext& out) {
    return binding.kind == BindingKind::Directory ? authority_context(*binding.directory, binding.rights, out) : Status::BadHandle;
  }
  Status reserve(BindingKind kind, u32 rights) {
    if (!adapter.reserve || !adapter.cancel || !adapter.publish) { return Status::Invalid; }
    Status status = adapter.reserve(adapter.context, kind, rights, reserved);
    if (status != Status::Ok) { return status; }
    if (!reserved.token || !reserved.handle || reserved.handle > 0x7fffffffu) { return Status::Corrupt; }
    bool empty = kind == BindingKind::File ? reserved.file && !reserved.file->valid() :
        kind == BindingKind::Directory ? reserved.directory && directory_authority_empty(*reserved.directory) :
        reserved.staging && !Access::data(*reserved.staging).valid() &&
          !Access::parent(Access::observation(*reserved.staging)).valid() &&
          !Access::target(Access::observation(*reserved.staging)).valid() &&
          !Access::published(*reserved.staging) && !Access::durable(*reserved.staging) &&
          !Access::published_change(*reserved.staging) && !Access::commit_sequence(*reserved.staging);
    return empty ? Status::Ok : Status::Corrupt;
  }
  void publish_open() {
    result.opened_handle = reserved.handle; adapter.publish(adapter.context, reserved); reserved = {};
  }
  Status open(const AuthorityContext& context) {
    bool dir = has(spec.flags, RequestFlag::Directory);
    // Check all authority before reserving resources or looking up a path.
    AuthorityContext limited;
    Status status = attenuate_authority(context, spec.rights | FS_LOOKUP, limited);
    if (status == Status::Ok && has(spec.flags, RequestFlag::Create)) { status = authorize(context, Operation::Create); }
    if (status != Status::Ok) { return status; }
    status = reserve(dir ? BindingKind::Directory : BindingKind::File, spec.rights);
    if (status != Status::Ok) { return status; }
    HeldPath location;
    status = authority_resolve(context, path(), spec.rights, location.value);
    if (status == Status::Ok) {
      if (has(spec.flags, RequestFlag::Exclusive)) { return Status::Exists; }
      NodeKind kind = Access::get(location.value.node)->kind;
      if (dir && kind != NodeKind::Directory) { return Status::NotDirectory; }
      if (!dir && kind == NodeKind::Directory) { return Status::IsDirectory; }
      if (!dir && kind != NodeKind::Regular) { return Status::NotSupported; }
      if (has(spec.flags, RequestFlag::Truncate)) { status = truncate(location.value.node, 0); }
    } else if (status == Status::NotFound && has(spec.flags, RequestFlag::Create)) {
      HeldParent target;
      status = authority_parent(context, path(), Operation::Create, target.value);
      // The mount reference is needed by a directory result; take it before
      // create even though a regular file only needs the new NodeRef.
      if (status == Status::Ok) { status = retain(target.value.parent.mount, location.value.mount); }
      HeldReservation node;
      if (status == Status::Ok) {
        status = reserve_node(target.value.parent.node, dir ? NodeKind::Directory : NodeKind::Regular, node.value);
      }
      if (status == Status::Ok) {
        status = create(target.value, dir ? NodeKind::Directory : NodeKind::Regular, node.value, location.value.node);
      }
    }
    if (status != Status::Ok) { return status; }
    if (dir) { status = adopt_directory_authority(location.value, spec.rights, *reserved.directory); }
    else { take_node(location.value.node, *reserved.file); }
    if (status == Status::Ok) { publish_open(); }
    return status;
  }
  Status io(RequestBinding& binding) {
    Operation op = input.kind == RequestKind::Read ? Operation::ReadAt : Operation::WriteAt;
    IoResult transfer{Status::BadHandle, 0};
    if (binding.kind == BindingKind::File) {
      Status status = file_authority(binding.rights, op);
      if (status != Status::Ok) { return status; }
      transfer = op == Operation::ReadAt ? read_at(*binding.file, spec.offset, data, spec.data.bytes) :
          has(spec.flags, RequestFlag::Append) ? append(*binding.file, data, spec.data.bytes) :
          write_at(*binding.file, spec.offset, data, spec.data.bytes);
    } else if (binding.kind == BindingKind::Stage) {
      u32 needed = op == Operation::ReadAt ? FS_READ : FS_WRITE;
      if (!(binding.rights & needed) || (binding.rights & ~(FS_READ | FS_WRITE | FS_COMMIT))) { return Status::BadHandle; }
      transfer = op == Operation::ReadAt ? read_at(*binding.staging, spec.offset, data, spec.data.bytes) :
          has(spec.flags, RequestFlag::Append) ? append(*binding.staging, data, spec.data.bytes) :
          write_at(*binding.staging, spec.offset, data, spec.data.bytes);
    }
    result.bytes = transfer.bytes; return transfer.status;
  }
  Status execute() {
    RequestBinding* primary = nullptr;
    Status status = acquire(input.kind == RequestKind::Rename && spec.source_handle ? spec.source_handle : input.handle, primary);
    if (status != Status::Ok) { return status; }
    result.binding_kind = primary->kind;
    RequestKind kind = input.kind;
    if (kind == RequestKind::Read || kind == RequestKind::Write) { return io(*primary); }
    if (kind == RequestKind::Publish || kind == RequestKind::Commit) {
      u32 needed = kind == RequestKind::Publish ? FS_WRITE : FS_COMMIT;
      if (primary->kind != BindingKind::Stage || !(primary->rights & needed) ||
          (primary->rights & ~(FS_READ | FS_WRITE | FS_COMMIT))) { return Status::BadHandle; }
      status = stage_info(*primary->staging, result.publication);
      if (status != Status::Ok) { return status; }
      report_publication = true;
      status = kind == RequestKind::Publish ? publish(*primary->staging) : commit(*primary->staging);
      stage_info(*primary->staging, result.publication); return status;
    }
    if (kind == RequestKind::Stat && primary->kind != BindingKind::Directory) {
      if (primary->kind == BindingKind::File) {
        status = file_authority(primary->rights, Operation::Stat);
        return status == Status::Ok ? stat(*primary->file, result.metadata) : status;
      }
      if (!primary->rights || (primary->rights & ~(FS_READ | FS_WRITE | FS_COMMIT))) { return Status::BadHandle; }
      status = stage_info(*primary->staging, result.publication);
      return status == Status::Ok ? stat(Access::data(*primary->staging), result.metadata) : status;
    }
    AuthorityContext context;
    status = directory(*primary, context);
    if (status != Status::Ok) { return status; }
    if (kind == RequestKind::Open) { return open(context); }
    if (kind == RequestKind::Stat || kind == RequestKind::DirectoryRead) {
      const NodeRef* node = nullptr;
      status = authority_node(context, kind == RequestKind::Stat ? Operation::Stat : Operation::Iterate, node);
      if (status != Status::Ok) { return status; }
      if (kind == RequestKind::Stat) { return stat(*node, result.metadata); }
      return read_directory(*node, spec.cursor, data, spec.data.bytes, result.directory);
    }
    if (kind == RequestKind::Stage) {
      status = authorize(context, Operation::Stage);
      if (status != Status::Ok) { return status; }
      RequestBinding* observed = nullptr;
      if (!has(spec.flags, RequestFlag::Absent)) {
        status = acquire(spec.observed_handle, observed);
        if (status == Status::Ok && (observed->kind != BindingKind::File ||
            file_authority(observed->rights, Operation::Stat) != Status::Ok)) { status = Status::BadHandle; }
        if (status != Status::Ok) { return status; }
      }
      status = reserve(BindingKind::Stage, FS_READ | FS_WRITE | (context.rights() & FS_COMMIT));
      if (status != Status::Ok) { return status; }
      HeldParent target;
      status = authority_parent(context, path(), Operation::Stage, target.value);
      if (status == Status::Ok) {
        status = stage(target.value, has(spec.flags, RequestFlag::Absent) ? Expectation::Absent : Expectation::Present,
            observed ? observed->file : nullptr, spec.expected_change, *reserved.staging);
      }
      if (status == Status::Ok) { stage_info(*reserved.staging, result.publication); publish_open(); }
      return status;
    }
    if (kind == RequestKind::Remove) {
      HeldParent target;
      status = authority_parent(context, path(), Operation::Remove, target.value);
      return status == Status::Ok ? remove(target.value, has(spec.flags, RequestFlag::Directory) ? NodeKind::Directory : NodeKind::Regular) : status;
    }
    if (kind == RequestKind::Rename) {
      RequestBinding* destination = nullptr;
      status = acquire(spec.second_handle, destination);
      AuthorityContext other;
      if (status == Status::Ok) { status = directory(*destination, other); }
      if (status == Status::Ok) { status = authorize_rename(context, other); }
      HeldParent source, target;
      if (status == Status::Ok) { status = authority_parent(context, path(), Operation::Remove, source.value); }
      if (status == Status::Ok) { status = authority_parent(other, path(1), Operation::Create, target.value); }
      return status == Status::Ok ? rename(source.value, target.value) : status;
    }
    return Status::Invalid;
  }
public:
  PreparedRequest(const RequestInput& in, const RequestAdapter& ad) : input(in), adapter(ad) {}
  ~PreparedRequest() {
    if (reserved.token && adapter.cancel) { adapter.cancel(adapter.context, reserved); }
    while (acquired) {
      RequestBinding& binding = bindings[--acquired];
      if (binding.lease) { adapter.drop(adapter.context, binding); }
    }
    kfree(paths);
  }
  RequestOutcome run() {
    result.status = prepare();
    if (result.status != Status::Ok) { return result; }
    result.execution_started = true;
    result.status = execute();
    if (output && (result.status == Status::Ok || report_publication)) {
      adapter.encode(adapter.context, input.kind, result, output, spec.output.bytes);
    }
    return result;
  }
};
}
RequestOutcome execute_request(const RequestInput& input, const RequestAdapter& adapter) {
  PreparedRequest prepared(input, adapter); return prepared.run();
}
}
