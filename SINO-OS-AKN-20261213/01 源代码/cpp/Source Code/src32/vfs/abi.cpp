#include "abi.h"
#include "directory.h"
namespace vfs {
static_assert(NameMax == FILE_V2_NAME_MAX && PathBytes == FILE_V2_PATH_BYTES && IoMax == FILE_V2_IO_MAX, "file policy matches ABI");
namespace {
void copy(void* to, const void* from, u32 bytes) {
  for (u32 i = 0; i < bytes; ++i) { static_cast<u8*>(to)[i] = static_cast<const u8*>(from)[i]; }
}
bool version(u32 size, u32 expected, u32 value) { return size == expected && value == FILE_V2_VERSION; }
}
Status request_layout(RequestKind kind, u32 bytes, RequestLayout& out) {
  u32 legacy = 0, wide = 0;
  switch (kind) {
    case RequestKind::Open: legacy = sizeof(OpenRequest); break;
    case RequestKind::Rename: legacy = sizeof(RenameSpec); break;
    case RequestKind::Remove: break;
    case RequestKind::Read: case RequestKind::Write: legacy = sizeof(FileIo); wide = sizeof(FileIoV2); break;
    case RequestKind::Stat: legacy = sizeof(FileStat); wide = sizeof(FileStatV2); break;
    case RequestKind::DirectoryRead: legacy = sizeof(DirPage); wide = sizeof(DirPageV2); break;
    case RequestKind::Stage: legacy = sizeof(StageSpec); wide = sizeof(StageSpecV2); break;
    case RequestKind::Publish: case RequestKind::Commit: legacy = sizeof(CommitInfo); wide = sizeof(CommitInfoV2); break;
    default: return Status::Invalid;
  }
  if (!wide && bytes == legacy) { out = RequestLayout::Shared; return Status::Ok; }
  if (wide && bytes == legacy) { out = RequestLayout::Legacy; return Status::Ok; }
  if (wide && bytes == wide) { out = RequestLayout::V2; return Status::Ok; }
  return Status::Invalid;
}
Status file_request(u32 call, u32 a, u32 b, u32 c, RequestInput& out, RequestLayout& layout) {
  RequestKind kind;
  switch (call) {
    case SYS_OPEN_AT: kind = RequestKind::Open; break;
    case SYS_FILE_READ_AT: kind = RequestKind::Read; break;
    case SYS_FILE_WRITE_AT: kind = RequestKind::Write; break;
    case SYS_FILE_STAT: kind = RequestKind::Stat; break;
    case SYS_DIR_READ: kind = RequestKind::DirectoryRead; break;
    case SYS_REMOVE_AT: kind = RequestKind::Remove; break;
    case SYS_RENAME_AT: kind = RequestKind::Rename; break;
    case SYS_FILE_STAGE: kind = RequestKind::Stage; break;
    case SYS_FILE_PUBLISH: kind = RequestKind::Publish; break;
    case SYS_FILE_COMMIT: kind = RequestKind::Commit; break;
    default: return Status::Invalid;
  }
  RequestInput result{kind, a, {b, c}, {}};
  if (kind == RequestKind::Rename) {
    if (c) { return Status::Invalid; }
    result.handle = 0; // The source handle is copied from RenameSpec after preparation.
    result.header = {a, b};
  }
  if (kind == RequestKind::Remove) {
    if (c > 1) { return Status::Invalid; }
    result.header = {}; result.arguments[0] = b; result.arguments[1] = c;
  }
  Status status = request_layout(kind, result.header.bytes, layout);
  if (status == Status::Ok) { out = result; } return status;
}
Status decode_file_request(const RequestInput& input, const void* bytes, RequestSpec& out) {
  RequestLayout layout;
  Status status = request_layout(input.kind, input.header.bytes, layout);
  if (status != Status::Ok) { return status; }
  if (layout == RequestLayout::Legacy) { return Status::NotSupported; }
  if (input.header.bytes && !bytes) { return Status::Invalid; }
  RequestSpec result;
  switch (input.kind) {
    case RequestKind::Open: {
      OpenRequest r{}; copy(&r, bytes, sizeof(r)); result.path = r.path; result.rights = r.rights; result.flags = r.flags; break;
    }
    case RequestKind::Read: case RequestKind::Write: {
      FileIoV2 r{}; copy(&r, bytes, sizeof(r));
      if (!version(r.size, sizeof(r), r.version) || r.reserved || (r.flags & ~FILE_IO_APPEND) ||
          (r.flags && (input.kind != RequestKind::Write || r.offset))) { return Status::Invalid; }
      if (r.bytes > IoMax) { return Status::Limit; }
      if ((u64)r.bytes > ~0ull - r.offset) { return Status::FileTooLarge; }
      result.offset = r.offset; result.data = {r.bytes ? r.buffer : 0, r.bytes};
      result.flags = r.flags ? (u32)RequestFlag::Append : 0; break;
    }
    case RequestKind::Stat: {
      FileStatV2 r{}; copy(&r, bytes, sizeof(r));
      if (!version(r.size, sizeof(r), r.version)) { return Status::Invalid; }
      result.output = input.header; break;
    }
    case RequestKind::DirectoryRead: return decode_directory_request(input, bytes, out);
    case RequestKind::Stage: {
      StageSpecV2 r{}; copy(&r, bytes, sizeof(r));
      if (!version(r.size, sizeof(r), r.version) || r.reserved || (r.flags & ~FILE_STAGE_EXPECT_ABSENT) ||
          (r.flags ? (r.expected_file || r.expected_change) : (!r.expected_file || !r.expected_change))) { return Status::Invalid; }
      result.path = r.path; result.observed_handle = r.expected_file; result.expected_change = r.expected_change;
      result.flags = r.flags ? (u32)RequestFlag::Absent : 0; break;
    }
    case RequestKind::Publish: case RequestKind::Commit: {
      CommitInfoV2 r{}; copy(&r, bytes, sizeof(r));
      if (!version(r.size, sizeof(r), r.version) || r.reserved) { return Status::Invalid; }
      result.output = input.header; break;
    }
    case RequestKind::Remove:
      if (input.arguments[1] > 1 || input.arguments[2]) { return Status::Invalid; }
      result.path = input.arguments[0]; result.flags = input.arguments[1] ? (u32)RequestFlag::Directory : 0; break;
    case RequestKind::Rename: {
      RenameSpec r{}; copy(&r, bytes, sizeof(r));
      if (!r.source_dir || !r.target_dir) { return Status::Invalid; }
      result.source_handle = r.source_dir; result.second_handle = r.target_dir;
      result.path = r.source_path; result.second_path = r.target_path; break;
    }
    default: return Status::Invalid;
  }
  out = result; return Status::Ok;
}
void encode_file_result(RequestKind kind, const RequestOutcome& result, void* output, u32 bytes) {
  if (!output) { return; }
  if (kind == RequestKind::DirectoryRead) { encode_directory_result(result, output, bytes); return; }
  if (kind == RequestKind::Stat && bytes == sizeof(FileStatV2) && result.status == Status::Ok) {
    const NodeStat& stat = result.metadata;
    u32 type = result.binding_kind == BindingKind::Directory ? FILE_DIRECTORY :
        result.binding_kind == BindingKind::Stage ? FILE_STAGING : FILE_REGULAR;
    FileStatV2 report{sizeof(report), FILE_V2_VERSION, type, stat.readonly ? 1u : 0u,
      stat.size, stat.allocated_bytes, stat.identity.mount_id, stat.identity.object_key, stat.change};
    copy(output, &report, sizeof(report));
  } else if ((kind == RequestKind::Publish || kind == RequestKind::Commit) && bytes == sizeof(CommitInfoV2) &&
      result.publication.identity.mount_id && result.publication.identity.object_key) {
    const StageInfo& stat = result.publication;
    CommitInfoV2 report{sizeof(report), FILE_V2_VERSION, stat.published ? 1u : 0u, stat.durable ? 1u : 0u,
      stat.identity.mount_id, stat.identity.object_key, stat.published_change, stat.commit_sequence, (i32)result.status, 0};
    copy(output, &report, sizeof(report));
  }
}
i32 file_result(RequestKind kind, const RequestOutcome& result) {
  if (result.status != Status::Ok) { return (i32)result.status; }
  if (kind == RequestKind::Open || kind == RequestKind::Stage) {
    return result.opened_handle && result.opened_handle <= 0x7fffffffu ? (i32)result.opened_handle : (i32)Status::Corrupt;
  }
  if (kind == RequestKind::Read || kind == RequestKind::Write) { return result.bytes <= IoMax ? (i32)result.bytes : (i32)Status::Corrupt; }
  return 0;
}
}
