#ifndef SINO_USER_FILE_V2_H
#define SINO_USER_FILE_V2_H
#include "directory_v2.h"

namespace sino::file_v2 {
inline bool valid_stat(const FileStatV2& stat) {
  return stat.size == sizeof(stat) && stat.version == FILE_V2_VERSION && stat.readonly <= 1 &&
      stat.kind >= FILE_REGULAR && stat.kind <= FILE_STAGING && stat.mount_id && stat.object_key && stat.change;
}
// Only use successful Stat results while both FILE handles remain alive.
inline bool same_file(const FileStatV2& a, const FileStatV2& b) {
  return valid_stat(a) && valid_stat(b) && a.kind == FILE_REGULAR && b.kind == FILE_REGULAR &&
      a.mount_id == b.mount_id && a.object_key == b.object_key;
}
inline bool valid_commit(const CommitInfoV2& info, int status) {
  return status <= 0 && info.size == sizeof(info) && info.version == FILE_V2_VERSION && !info.reserved &&
      info.status == status && info.mount_id && info.object_key && info.published <= 1 && info.durable <= 1 &&
      (info.published ? info.change != 0 : (!info.change && !info.durable && !info.commit_sequence)) &&
      (info.durable ? info.commit_sequence != 0 : info.commit_sequence == 0);
}
// Transport merely maps caller-owned pointers to u32 user addresses and invokes
// the existing syscall. No ownership, allocation, v1 fallback or alternate SDK.
template<typename Transport> class Client {
  Transport& transport_;
  int invoke(u32 syscall, u32 handle, const void* request, u32 bytes) {
    return transport_.call(syscall, handle, transport_.address(request, bytes), bytes);
  }
  int io(u32 syscall, int handle, u64 offset, const void* data, u32 bytes, u32 flags) {
    if (bytes > FILE_V2_IO_MAX) { return S_LIMIT; }
    if ((u64)bytes > ~0ull - offset) { return S_FILETOOLARGE; }
    if ((flags & ~FILE_IO_APPEND) || (flags && (syscall != SYS_FILE_WRITE_AT || offset))) { return S_INVALID; }
    FileIoV2 request{sizeof(request), FILE_V2_VERSION, offset, bytes ? transport_.address(data, bytes) : 0, bytes, flags, 0};
    int result = invoke(syscall, (u32)handle, &request, sizeof(request));
    return result > (int)bytes ? S_CORRUPT : result;
  }
  int finish(u32 syscall, int handle, CommitInfoV2* output) {
    if (!output) { return S_INVALID; }
    CommitInfoV2 info{sizeof(info), FILE_V2_VERSION};
    int status = invoke(syscall, (u32)handle, &info, sizeof(info));
    if (valid_commit(info, status)) { *output = info; return status; }
    return status < 0 ? status : S_CORRUPT;
  }
public:
  explicit Client(Transport& transport) : transport_(transport) {}
  int close(int handle) { return transport_.call(SYS_CLOSE, (u32)handle, 0, 0); }
  DirPageV2 directory_page(void* data, u32 bytes, u64 cursor = 0) {
    DirPageV2 page{sizeof(DirPageV2), DIRECTORY_V2_VERSION};
    page.buffer = bytes ? transport_.address(data, bytes) : 0;
    page.capacity = bytes; page.cursor = cursor; return page;
  }
  int open(int directory, const char* path, u32 rights, u32 flags = 0) {
    OpenRequest request{transport_.address(path, 0), rights, flags};
    return invoke(SYS_OPEN_AT, (u32)directory, &request, sizeof(request));
  }
  int read(int file, u64 offset, void* data, u32 bytes) { return io(SYS_FILE_READ_AT, file, offset, data, bytes, 0); }
  int write(int file, u64 offset, const void* data, u32 bytes, u32 flags = 0) { return io(SYS_FILE_WRITE_AT, file, offset, data, bytes, flags); }
  int append(int file, const void* data, u32 bytes) { return write(file, 0, data, bytes, FILE_IO_APPEND); }
  int stat(int file, FileStatV2* output) {
    if (!output) { return S_INVALID; }
    FileStatV2 info{sizeof(info), FILE_V2_VERSION};
    int status = invoke(SYS_FILE_STAT, (u32)file, &info, sizeof(info));
    if (status != S_OK) { return status < 0 ? status : S_CORRUPT; }
    if (!valid_stat(info)) { return S_CORRUPT; }
    *output = info; return S_OK;
  }
  int directory(int directory, DirPageV2& page, void* data, u32 available) {
    if (page.capacity > FILE_V2_IO_MAX) { return S_LIMIT; }
    if (page.capacity && page.buffer != transport_.address(data, page.capacity)) { return S_INVALID; }
    return directory_v2::read_page([&](DirPageV2& request) {
      return invoke(SYS_DIR_READ, (u32)directory, &request, sizeof(request));
    }, page, data, available);
  }
  int stage(int directory, const char* path, int expected_file, u64 expected_change, u32 flags = 0) {
    if ((flags & ~FILE_STAGE_EXPECT_ABSENT) ||
        (flags ? (expected_file || expected_change) : (expected_file <= 0 || !expected_change))) { return S_INVALID; }
    StageSpecV2 request{sizeof(request), FILE_V2_VERSION, transport_.address(path, 0), (u32)expected_file, expected_change, flags, 0};
    return invoke(SYS_FILE_STAGE, (u32)directory, &request, sizeof(request));
  }
  int publish(int stage, CommitInfoV2* output) { return finish(SYS_FILE_PUBLISH, stage, output); }
  int commit(int stage, CommitInfoV2* output) { return finish(SYS_FILE_COMMIT, stage, output); }
  int remove(int directory, const char* path, bool is_directory = false) {
    return transport_.call(SYS_REMOVE_AT, (u32)directory, transport_.address(path, 0), is_directory ? 1u : 0u);
  }
  int rename(int source_directory, const char* source, int target_directory, const char* target) {
    RenameSpec request{(u32)source_directory, transport_.address(source, 0), (u32)target_directory, transport_.address(target, 0)};
    return transport_.call(SYS_RENAME_AT, transport_.address(&request, sizeof(request)), sizeof(request), 0);
  }
};
}
#endif
