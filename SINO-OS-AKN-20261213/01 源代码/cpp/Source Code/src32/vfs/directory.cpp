#include "directory.h"
#include "internal.h"

namespace vfs {
namespace {
void copy(void* destination, const void* source, u32 bytes) {
  for (u32 i = 0; i < bytes; ++i) { static_cast<u8*>(destination)[i] = static_cast<const u8*>(source)[i]; }
}
Status entry_status(const BackendEntry& entry) {
  if (!entry.object_key || !entry.name_length || entry.name_length > NameMax ||
      (u32)entry.kind > (u32)NodeKind::Other) { return Status::Corrupt; }
  for (u32 i = 0; i < entry.name_length; ++i) {
    if (!entry.name[i] || entry.name[i] == '/') { return Status::Corrupt; }
  }
  return Status::Ok;
}
}
Status decode_directory_request(const RequestInput& input, const void* bytes, RequestSpec& out) {
  if (input.kind != RequestKind::DirectoryRead || input.header.bytes != sizeof(DirPageV2) || !bytes) { return Status::Invalid; }
  DirPageV2 page{}; copy(&page, bytes, sizeof(page));
  if (page.size != sizeof(page) || page.version != DIRECTORY_V2_VERSION || page.reserved) { return Status::Invalid; }
  if (page.capacity > IoMax) { return Status::Limit; }
  RequestSpec result;
  result.data = {page.capacity ? page.buffer : 0, page.capacity}; result.output = input.header; result.cursor = page.cursor;
  out = result; return Status::Ok;
}
void encode_directory_result(const RequestOutcome& outcome, void* output, u32 bytes) {
  if (!output || bytes != sizeof(DirPageV2) || outcome.status != Status::Ok) { return; }
  auto* header = static_cast<u8*>(output);
  const DirectoryProgress& progress = outcome.directory;
  u32 done = progress.done ? 1 : 0;
  copy(header + __builtin_offsetof(DirPageV2, used), &progress.used, sizeof(u32));
  copy(header + __builtin_offsetof(DirPageV2, count), &progress.count, sizeof(u32));
  copy(header + __builtin_offsetof(DirPageV2, done), &done, sizeof(u32));
  copy(header + __builtin_offsetof(DirPageV2, cursor), &progress.cursor, sizeof(u64));
}
Status read_directory(const NodeRef& ref, u64 cursor, void* data, u32 capacity, DirectoryProgress& out) {
  if (capacity > IoMax) { return Status::Limit; }
  if (capacity && !data) { return Status::Invalid; }
  auto* node = detail::Access::get(ref);
  if (!node) { return Status::BadHandle; }
  if (node->kind != NodeKind::Directory) { return Status::NotDirectory; }
  Status status = operation_status(ref, Operation::Iterate);
  if (status != Status::Ok) { return status; }
  DirectoryProgress progress; progress.cursor = cursor;
  DirectoryScanBudget scan;
  while (scan.remaining) {
    BackendEntry entry{}; DirectoryStep step = static_cast<DirectoryStep>(~0u);
    u32 before = scan.remaining;
    status = node->mount->ops->iterate(node->mount->context, node->key, progress.cursor, entry, step, scan);
    if (status != Status::Ok) { return status; }
    if (scan.remaining >= before) { return Status::Corrupt; }
    if (step == DirectoryStep::Yield) {
      if (scan.remaining || entry.next_cookie != progress.cursor) { return Status::Corrupt; }
      if (progress.cursor == cursor) { return Status::Again; }
      out = progress; return Status::Ok;
    }
    if (step == DirectoryStep::End) { progress.done = true; out = progress; return Status::Ok; }
    if ((step != DirectoryStep::Entry && step != DirectoryStep::Skip) || entry.next_cookie <= progress.cursor) { return Status::Corrupt; }
    if (step == DirectoryStep::Skip) { progress.cursor = entry.next_cookie; continue; }
    status = entry_status(entry);
    if (status != Status::Ok) { return status; }
    u32 bytes = (sizeof(DirEntryV2) + entry.name_length + 1 + 7) & ~7u;
    if (bytes > capacity - progress.used) {
      if (!progress.count) { return Status::Limit; }
      out = progress; return Status::Ok;
    }
    auto* destination = static_cast<u8*>(data) + progress.used;
    for (u32 i = 0; i < bytes; ++i) { destination[i] = 0; }
    DirEntryV2 header{entry.object_key, entry.next_cookie, bytes, (u16)entry.name_length, (u8)entry.kind, 0};
    copy(destination, &header, sizeof(header));
    copy(destination + sizeof(header), entry.name, entry.name_length);
    progress.used += bytes; ++progress.count; progress.cursor = entry.next_cookie;
  }
  if (progress.cursor == cursor) { return Status::Again; }
  out = progress; return Status::Ok;
}
}
