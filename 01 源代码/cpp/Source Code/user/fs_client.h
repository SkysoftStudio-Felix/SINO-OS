#ifndef SINO_USER_FS_CLIENT_H
#define SINO_USER_FS_CLIENT_H
#include "file_v2.h"

// Workspace-relative byte paths. Display text is never an SDK path. No legacy
// node indices, ambient grants, command dispatch or implicit syscall in RAII.
namespace sino::fs_client {
inline void copy(char* to, const char* from, u32 bytes) {
  for (u32 i = 0; i < bytes; ++i) { to[i] = from[i]; }
}
inline int path_length(const char* path, u32& bytes) {
  if (!path) { return S_INVALID; }
  u32 component = 0;
  for (u32 i = 0; i < FILE_V2_PATH_BYTES; ++i) {
    if (!path[i]) { bytes = i; return S_OK; }
    component = path[i] == '/' ? 0 : component + 1;
    if (component > FILE_V2_NAME_MAX) { return S_NAMETOOLONG; }
  }
  return S_NAMETOOLONG;
}
// Output must be distinct from inputs. Check the whole result before writing;
// . and .. are intentionally left for the kernel, including missing/../file.
inline int join_path(const char* cwd, const char* input, char* out, u32 capacity) {
  u32 base = 0, bytes = 0;
  int status = path_length(input, bytes);
  if (status != S_OK) { return status; }
  if (!bytes || !out) { return S_INVALID; }
  u32 start = 0;
  if (input[0] == '/') {
    while (start < bytes && input[start] == '/') { ++start; }
  } else {
    status = path_length(cwd, base);
    if (status != S_OK) { return status; }
  }
  u32 size = base + (base && bytes > start ? 1u : 0u) + bytes - start;
  if (!size) { size = 1; } // Workspace root is addressed as ".".
  if (size >= FILE_V2_PATH_BYTES) { return S_NAMETOOLONG; }
  if (size >= capacity) { return S_LIMIT; }
  u32 used = 0;
  if (base) { copy(out, cwd, base); used = base; if (bytes > start) { out[used++] = '/'; } }
  copy(out + used, input + start, bytes - start); used += bytes - start;
  if (!used) { out[used++] = '.'; }
  out[used] = 0; return S_OK;
}
// cp checks both operands separately, then the joined destination. A trailing
// slash on source is not silently removed (it imposes directory semantics).
inline int copy_destination(const char* source, const char* directory, char* out, u32 capacity) {
  u32 bytes = 0, dir_bytes = 0;
  int status = path_length(source, bytes);
  if (status != S_OK) { return status; }
  status = path_length(directory, dir_bytes);
  if (status != S_OK) { return status; }
  if (!bytes || !dir_bytes || source[bytes - 1] == '/') { return S_INVALID; }
  u32 start = bytes;
  while (start && source[start - 1] != '/') { --start; }
  if ((bytes - start == 1 && source[start] == '.') ||
      (bytes - start == 2 && source[start] == '.' && source[start + 1] == '.')) { return S_INVALID; }
  // Unlike join_path, keep the directory's leading slash for subsequent routing.
  u32 slash = directory[dir_bytes - 1] == '/' ? 0 : 1;
  u32 total = dir_bytes + slash + bytes - start;
  if (total >= FILE_V2_PATH_BYTES) { return S_NAMETOOLONG; }
  if (!out) { return S_INVALID; }
  if (total >= capacity) { return S_LIMIT; }
  copy(out, directory, dir_bytes);
  if (slash) { out[dir_bytes] = '/'; }
  copy(out + dir_bytes + slash, source + start, bytes - start + 1); return S_OK;
}
inline bool quote_byte(u8 c) {
  return c == ' ' || c == '\\' || c == '\'' || c == '"' || c == '|' || c == '&' ||
      c == ';' || c == '<' || c == '>' || c == '$' || c == '`' || c == '*' || c == '?';
}
// Replaces one complete shell word; callers identify its raw span using their
// parser. Tail and cursor are preserved on failure, including unsupported bytes.
inline int replace_word(char* line, u32 capacity, u32& length, u32& cursor,
                        u32 begin, u32 end, const char* raw, bool space = false) {
  if (!line || !raw || length >= capacity || begin > end || end > length || cursor > length) { return S_INVALID; }
  u32 bytes = 0, quoted = 0;
  int status = path_length(raw, bytes);
  if (status != S_OK) { return status; }
  if (!bytes) { return S_INVALID; }
  for (u32 i = 0; i < bytes; ++i) {
    u8 c = (u8)raw[i];
    if (c < 32 || c == 127) { return S_NOTSUPPORTED; }
    quoted += quote_byte(c) ? 2u : 1u;
  }
  u32 inserted = quoted + (space ? 1u : 0u), retained = length - (end - begin);
  if (inserted >= capacity - retained) { return S_LIMIT; }
  u32 total = retained + inserted;
  // Shift including NUL in the correct direction. raw must not alias line.
  if (inserted > end - begin) {
    for (u32 i = length + 1; i > end; --i) { line[begin + inserted + i - 1 - end] = line[i - 1]; }
  } else {
    for (u32 i = end; i <= length; ++i) { line[begin + inserted + i - end] = line[i]; }
  }
  u32 at = begin;
  for (u32 i = 0; i < bytes; ++i) { if (quote_byte((u8)raw[i])) { line[at++] = '\\'; } line[at++] = raw[i]; }
  if (space) { line[at++] = ' '; }
  length = total; cursor = at; return S_OK;
}
inline int display_name(const directory_v2::EntryView& entry, char* out, u32 capacity) {
  if (!out || !entry.name || !entry.name_bytes || entry.name_bytes > FILE_V2_NAME_MAX) { return S_INVALID; }
  u32 size = 0;
  for (u32 i = 0; i < entry.name_bytes; ++i) {
    u8 c = (u8)entry.name[i]; size += c >= 32 && c < 127 && c != '\\' ? 1u : 4u;
  }
  if (size >= capacity) { return S_LIMIT; }
  const char hex[] = "0123456789abcdef";
  u32 used = 0;
  for (u32 i = 0; i < entry.name_bytes; ++i) {
    u8 c = (u8)entry.name[i];
    if (c >= 32 && c < 127 && c != '\\') { out[used++] = (char)c; }
    else { out[used++] = '\\'; out[used++] = 'x'; out[used++] = hex[c >> 4]; out[used++] = hex[c & 15]; }
  }
  out[used] = 0; return S_OK;
}
struct Memory {
  void* context;
  void* (*allocate)(void*, u32);
  void (*release)(void*, void*);
};
struct Policy {
  u32 directory_bytes = 4096, candidates = 128, entries = 16384, batches = 256;
};
struct Candidate { char name[FILE_V2_NAME_MAX + 1]; u16 bytes; DirectoryKindV2 kind; };
struct Completion {
  u32 matches = 0, stored = 0;
  bool more = false;
  DirectoryKindV2 single_kind = DirectoryKindV2::Unknown;
  char common[FILE_V2_NAME_MAX + 1]{};
};
// One allocation per session, reused for cd, enumeration and repeated Tab.
// Not copyable or reentrant. root is borrowed; release() frees memory only.
class Session {
  Memory memory_{};
  Policy policy_{};
  void* storage_ = nullptr;
  char *cwd_ = nullptr, *previous_ = nullptr, *request_ = nullptr, *canonical_ = nullptr, *word_ = nullptr;
  u8* page_ = nullptr;
  Candidate* candidates_ = nullptr;
  int root_ = 0;
  bool completion_ready_ = false;
  Completion completion_{};
  // Only called after a successful kernel directory open. No symlinks are
  // followed by the current VFS. This is saved spelling, not inode-based cwd.
  void canonicalize() {
    u32 used = 0, at = 0;
    while (request_[at]) {
      while (request_[at] == '/') { ++at; }
      u32 start = at;
      while (request_[at] && request_[at] != '/') { ++at; }
      u32 bytes = at - start;
      if (!bytes || (bytes == 1 && request_[start] == '.')) { continue; }
      if (bytes == 2 && request_[start] == '.' && request_[start + 1] == '.') {
        while (used && canonical_[used - 1] != '/') { --used; }
        if (used) { --used; }
      } else {
        if (used) { canonical_[used++] = '/'; }
        copy(canonical_ + used, request_ + start, bytes); used += bytes;
      }
    }
    canonical_[used] = 0;
  }
  template<typename Client> int commit_cwd(Client& client) {
    int handle = client.open(root_, request_, FS_LOOKUP, OPEN_DIRECTORY);
    if (handle <= 0) { return handle < 0 ? handle : S_CORRUPT; }
    canonicalize();
    int status = client.close(handle);
    if (status != S_OK) { return status; }
    u32 bytes = 0; path_length(cwd_, bytes); copy(previous_, cwd_, bytes + 1);
    path_length(canonical_, bytes); copy(cwd_, canonical_, bytes + 1);
    completion_ready_ = false; return S_OK;
  }
  template<typename Client, typename Visit> int scan_open(Client& client, int directory, Visit& visit) {
    u64 cursor = 0; u32 examined = 0;
    for (u32 batch = 0; batch < policy_.batches; ++batch) {
      DirPageV2 page = client.directory_page(page_, policy_.directory_bytes, cursor);
      int status = client.directory(directory, page, page_, policy_.directory_bytes);
      if (status != S_OK) { return status; }
      directory_v2::Iterator iterator;
      status = iterator.reset(page, page_, policy_.directory_bytes, cursor);
      if (status != S_OK) { return status; }
      directory_v2::EntryView entry{};
      while (iterator.next(entry)) {
        if (examined == policy_.entries) { return S_LIMIT; }
        ++examined; status = visit(directory, entry);
        if (status != S_OK) { return status; }
      }
      if (iterator.status() != S_OK) { return iterator.status(); }
      if (page.done) { return S_OK; }
      cursor = page.cursor;
    }
    return S_LIMIT;
  }
public:
  Session() = default;
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;
  int initialize(int root, Memory memory, Policy policy = {}) {
    if (storage_ || root <= 0 || !memory.allocate || !memory.release) { return S_INVALID; }
    if (policy.directory_bytes < 32 || policy.directory_bytes > FILE_V2_IO_MAX ||
        policy.candidates > 256 || !policy.entries || policy.entries > 65536 ||
        !policy.batches || policy.batches > 4096) { return S_LIMIT; }
    u32 page_bytes = (policy.directory_bytes + 7) & ~7u;
    u32 size = 5 * FILE_V2_PATH_BYTES + page_bytes + policy.candidates * sizeof(Candidate);
    void* block = memory.allocate(memory.context, size);
    if (!block) { return S_NOMEM; }
    memory_ = memory; policy_ = policy; root_ = root; storage_ = block;
    cwd_ = (char*)block; previous_ = cwd_ + FILE_V2_PATH_BYTES;
    request_ = previous_ + FILE_V2_PATH_BYTES; canonical_ = request_ + FILE_V2_PATH_BYTES;
    word_ = canonical_ + FILE_V2_PATH_BYTES; page_ = (u8*)word_ + FILE_V2_PATH_BYTES;
    candidates_ = (Candidate*)(page_ + page_bytes); cwd_[0] = previous_[0] = 0;
    completion_ready_ = false; return S_OK;
  }
  void release() {
    if (storage_) { memory_.release(memory_.context, storage_); }
    storage_ = nullptr; root_ = 0; cwd_ = previous_ = request_ = canonical_ = word_ = nullptr;
    page_ = nullptr; candidates_ = nullptr; completion_ready_ = false;
  }
  const char* cwd() const { return cwd_ ? cwd_ : ""; }
  const char* previous_cwd() const { return previous_ ? previous_ : ""; }
  int path(const char* input, char* out, u32 capacity) const {
    return storage_ ? join_path(cwd_, input, out, capacity) : S_INVALID;
  }
  template<typename Client> int change_directory(Client& client, const char* input) {
    if (!storage_) { return S_INVALID; }
    int status = join_path(cwd_, input, request_, FILE_V2_PATH_BYTES);
    return status == S_OK ? commit_cwd(client) : status;
  }
  template<typename Client> int back(Client& client) {
    if (!storage_) { return S_INVALID; }
    u32 bytes = 0; path_length(previous_, bytes);
    if (bytes) { copy(request_, previous_, bytes + 1); } else { request_[0] = '.'; request_[1] = 0; }
    return commit_cwd(client);
  }
  // Visit receives a borrowed raw view and temporary directory handle. A caller
  // wanting child stat must explicitly request FS_READ|FS_LOOKUP|FS_ENUM.
  template<typename Client, typename Visit> int scan(Client& client, const char* path, Visit&& visit, u32 rights = FS_ENUM) {
    if (!storage_) { return S_INVALID; }
    int status = join_path(cwd_, path, request_, FILE_V2_PATH_BYTES);
    if (status != S_OK) { return status; }
    int directory = client.open(root_, request_, rights, OPEN_DIRECTORY);
    if (directory <= 0) { return directory < 0 ? directory : S_CORRUPT; }
    status = scan_open(client, directory, visit);
    int closed = client.close(directory); return status == S_OK ? closed : status;
  }
  template<typename Client> int complete(Client& client, const char* parent, const char* prefix, Completion& out) {
    completion_ready_ = false;
    u32 prefix_bytes = 0; int status = path_length(prefix, prefix_bytes);
    if (status != S_OK) { return status; }
    if (prefix_bytes > FILE_V2_NAME_MAX) { return S_NAMETOOLONG; }
    for (u32 i = 0; i < prefix_bytes; ++i) { if (prefix[i] == '/') { return S_INVALID; } }
    Completion result{};
    auto visit = [&](int, const directory_v2::EntryView& entry) {
      if ((entry.name_bytes == 1 && entry.name[0] == '.') ||
          (entry.name_bytes == 2 && entry.name[0] == '.' && entry.name[1] == '.')) { return S_OK; }
      if (entry.name_bytes < prefix_bytes) { return S_OK; }
      for (u32 i = 0; i < prefix_bytes; ++i) { if (entry.name[i] != prefix[i]) { return S_OK; } }
      if (!result.matches) { copy(result.common, entry.name, entry.name_bytes + 1); result.single_kind = entry.kind; }
      else {
        u32 at = 0;
        while (at < entry.name_bytes && result.common[at] && result.common[at] == entry.name[at]) { ++at; }
        result.common[at] = 0; result.single_kind = DirectoryKindV2::Unknown;
      }
      ++result.matches;
      if (result.stored < policy_.candidates) {
        Candidate& candidate = candidates_[result.stored++];
        copy(candidate.name, entry.name, entry.name_bytes + 1); candidate.bytes = entry.name_bytes; candidate.kind = entry.kind;
      }
      return S_OK;
    };
    status = scan(client, parent, visit);
    if (status != S_OK) { return status; }
    result.more = result.matches > result.stored; completion_ = result;
    completion_ready_ = true; out = result; return S_OK;
  }
  const Candidate* candidate(u32 index) const {
    return completion_ready_ && index < completion_.stored ? &candidates_[index] : nullptr;
  }
  // token_directory is the raw spelling before the basename, e.g. "a/../".
  // Never pass a display_name() result here. Failure leaves line/cursor intact.
  int apply_completion(char* line, u32 capacity, u32& length, u32& cursor,
                       u32 begin, u32 end, const char* token_directory = "") {
    if (!storage_ || !completion_ready_ || !completion_.matches || !completion_.common[0]) { return S_INVALID; }
    u32 directory_bytes = 0, name_bytes = 0;
    int status = path_length(token_directory, directory_bytes);
    if (status != S_OK) { return status; }
    if (directory_bytes && token_directory[directory_bytes - 1] != '/') { return S_INVALID; }
    path_length(completion_.common, name_bytes);
    bool directory = completion_.matches == 1 && completion_.single_kind == DirectoryKindV2::Directory;
    if (directory_bytes + name_bytes + (directory ? 1u : 0u) >= FILE_V2_PATH_BYTES) { return S_NAMETOOLONG; }
    copy(word_, token_directory, directory_bytes); copy(word_ + directory_bytes, completion_.common, name_bytes);
    u32 bytes = directory_bytes + name_bytes;
    if (directory) { word_[bytes++] = '/'; }
    word_[bytes] = 0;
    return replace_word(line, capacity, length, cursor, begin, end, word_,
        completion_.matches == 1 && completion_.single_kind == DirectoryKindV2::Regular);
  }
};
template<typename Client> int stat_child(Client& client, int directory, const directory_v2::EntryView& entry, FileStatV2& out) {
  int file = client.open(directory, entry.name, FS_READ);
  if (file <= 0) { return file < 0 ? file : S_CORRUPT; }
  FileStatV2 stat{}; int status = client.stat(file, &stat);
  int closed = client.close(file);
  if (status != S_OK) { return status; }
  if (closed != S_OK) { return closed; }
  out = stat; return S_OK;
}
}
#endif
