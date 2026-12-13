#ifndef SINO_TEST_VFS_RANGE_SUPPORT_H
#define SINO_TEST_VFS_RANGE_SUPPORT_H
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "../../../src32/vfs/internal.h"
#include "../../../src32/mm/kmalloc.h"
using namespace vfs;
using namespace vfs::detail;
static u32 allocations, allocation_calls;
static int fail_allocation = -1;
extern "C" void* kzalloc(u32 bytes) {
  ++allocation_calls;
  if (fail_allocation == 0) { return nullptr; }
  if (fail_allocation > 0) { --fail_allocation; }
  void* result = std::calloc(1, bytes);
  if (result) { ++allocations; }
  return result;
}
extern "C" void kfree(void* pointer) {
  if (pointer) { assert(allocations); --allocations; std::free(pointer); }
}
static void expect(Status actual, Status wanted, int line) {
  if (actual != wanted) {
    std::fprintf(stderr, "line %d: actual=%d expected=%d\n", line, (int)actual, (int)wanted); std::abort();
  }
}
#define EXPECT(expr, wanted) expect((expr), (wanted), __LINE__)
#define OK(expr) EXPECT((expr), Status::Ok)
static inline void io(IoResult result, Status wanted, u32 bytes, int line) {
  expect(result.status, wanted, line);
  if (result.bytes != bytes) { std::fprintf(stderr, "line %d: bytes=%u expected=%u\n", line, result.bytes, bytes); std::abort(); }
}
#define IO(expr, status, bytes) io((expr), (status), (bytes), __LINE__)
struct Script {
  struct Inode {
    BackendStat attrs{};
    u64 parent = 1;
    u32 pins = 0;
    bool cleanup_reserved = true, pending = false, reclaimed = false, extended = false;
    std::map<u64, u8> data;
  };
  struct Entry { u64 parent, key; std::string name; bool used = true; };
  std::vector<Inode> nodes;
  std::vector<Entry> entries;
  u32 loads = 0, stats = 0, reads = 0, writes = 0, creates = 0, removes = 0, renames = 0, lookups = 0, parents = 0, iterations = 0;
  u32 truncates = 0, stages = 0, publications = 0, commits = 0, queued = 0, cleaned = 0;
  u64 last_offset = 0, observed_key = 0, max_size = ~0ull;
  u32 last_bytes = 0, short_read = ~0u, short_write = ~0u;
  Status read_error = Status::Ok, write_error = Status::Ok, truncate_error = Status::Ok;
  Status create_after = Status::Ok, rename_after = Status::Ok, publish_before = Status::Ok;
  Status publish_after = Status::Ok, commit_error = Status::Ok, stage_error = Status::Ok;
  bool overread = false, overwrite = false, metadata_only = false, truncate_after = false;
  bool deny_after_stage = false, deny_after_publish = false;
  Script() {
    Inode root; root.attrs = {NodeKind::Directory, 0, 0, 0, 0755, 1, 0, 0, 0}; nodes.push_back(root);
  }
  static u64 key(u32 index) { return index == 1 ? 1 : 0x100000000ull + index; }
  Inode& inode(u64 value) {
    u32 index = (u32)value;
    assert(index && index <= nodes.size() && key(index) == value);
    assert(!nodes[index - 1].reclaimed); return nodes[index - 1];
  }
  u64 add(u64 directory, const std::string& name, NodeKind kind = NodeKind::Regular, const std::string& text = "") {
    Inode node; node.parent = directory;
    node.attrs = {kind, (u64)text.size(), 0, 0, kind == NodeKind::Directory ? 0755u : 0644u, 1, 0, 0, 0};
    for (u32 i = 0; i < text.size(); ++i) { node.data[i] = (u8)text[i]; }
    nodes.push_back(node); u64 value = key((u32)nodes.size());
    entries.push_back({directory, value, name}); return value;
  }
  Entry* entry(u64 parent, Name name) {
    for (auto& e : entries) {
      if (e.used && e.parent == parent && e.name.size() == name.length &&
          std::memcmp(e.name.data(), name.bytes, name.length) == 0) { return &e; }
    }
    return nullptr;
  }
  void alias(u64 directory, const std::string& name, u64 value) {
    entries.push_back({directory, value, name}); ++inode(value).attrs.links;
  }
  u32 pins() const { u32 result = 0; for (const auto& n : nodes) { result += n.pins; } return result; }
  void drain() {
    for (auto& n : nodes) {
      if (n.pending) {
        assert(!n.pins && !n.attrs.links); n.pending = false; n.reclaimed = true; n.data.clear(); ++cleaned;
      }
    }
  }
  static Status root(void*, u64& out) { out = 1; return Status::Ok; }
  static Status stat(void* p, u64 value, BackendStat& out) {
    auto& s = *static_cast<Script*>(p); ++s.stats; out = s.inode(value).attrs;
    u64 previous = ~0ull; out.allocated_bytes = 0;
    for (const auto& byte : s.inode(value).data) {
      u64 page = byte.first >> 12;
      if (page != previous) { out.allocated_bytes += 4096; previous = page; }
    }
    return Status::Ok;
  }
  static Status load(void* p, u64 value, BackendStat& out) {
    auto& s = *static_cast<Script*>(p); ++s.loads; ++s.inode(value).pins; return stat(p, value, out);
  }
  static void forget(void* p, u64 value) {
    auto& s = *static_cast<Script*>(p); auto& n = s.inode(value); assert(n.pins); --n.pins;
    if (!n.pins && !n.attrs.links) {
      assert(n.cleanup_reserved && !n.pending); n.pending = true; ++s.queued;
    }
  }
  static Status lookup(void* p, u64 directory, Name name, u64& out) {
    auto& s = *static_cast<Script*>(p); ++s.lookups; auto* found = s.entry(directory, name);
    if (!found) { return Status::NotFound; }
    out = found->key; return Status::Ok;
  }
  static Status parent(void* p, u64 directory, u64& out) {
    auto& s = *static_cast<Script*>(p); ++s.parents; out = s.inode(directory).parent; return Status::Ok;
  }
  static IoResult read(void* p, u64 value, u64 offset, void* buffer, u32 bytes) {
    auto& s = *static_cast<Script*>(p); ++s.reads; s.last_offset = offset; s.last_bytes = bytes;
    if (s.read_error != Status::Ok) { ((u8*)buffer)[0] = 0xee; return {s.read_error, 0}; }
    const auto& n = s.inode(value); u32 count = bytes < s.short_read ? bytes : s.short_read;
    for (u32 i = 0; i < count; ++i) {
      auto cell = n.data.find(offset + i); ((u8*)buffer)[i] = cell == n.data.end() ? 0 : cell->second;
    }
    return {Status::Ok, s.overread ? bytes + 1 : count};
  }
  static WriteResult write(void* p, u64 value, u64 offset, const void* buffer, u32 bytes) {
    auto& s = *static_cast<Script*>(p); ++s.writes; s.last_offset = offset; s.last_bytes = bytes;
    auto& n = s.inode(value);
    if (offset > s.max_size || bytes > s.max_size - offset) { return {Status::FileTooLarge, 0, false}; }
    if (s.metadata_only) { ++n.attrs.modify_time; return {Status::Io, 0, true}; }
    u32 count = bytes < s.short_write ? bytes : s.short_write;
    if (s.write_error != Status::Ok && count == bytes) { return {s.write_error, 0, false}; }
    for (u32 i = 0; i < count; ++i) { n.data[offset + i] = ((const u8*)buffer)[i]; }
    if (count && offset + count > n.attrs.size) { n.attrs.size = offset + count; }
    return {s.write_error, s.overwrite ? bytes + 1 : count, count != 0};
  }
  static MutationResult truncate(void* p, u64 value, u64 length) {
    auto& s = *static_cast<Script*>(p); ++s.truncates;
    if (length > s.max_size) { return {Status::FileTooLarge, false}; }
    if (s.truncate_error != Status::Ok && !s.truncate_after) { return {s.truncate_error, false}; }
    auto& n = s.inode(value); n.attrs.size = length; n.data.erase(n.data.lower_bound(length), n.data.end());
    return {s.truncate_error, true};
  }
  static MutationResult create(void* p, u64 parent, Name name, NodeKind kind, CreatedNode& out) {
    auto& s = *static_cast<Script*>(p); ++s.creates;
    if (s.entry(parent, name)) { return {Status::Exists, false}; }
    u64 value = s.add(parent, std::string(name.bytes, name.length), kind);
    if (s.create_after != Status::Ok) { return {s.create_after, true}; }
    ++s.inode(value).pins; out = {value, s.inode(value).attrs}; return {Status::Ok, true};
  }
  static MutationResult remove(void* p, u64 parent, Name name, NodeKind kind) {
    auto& s = *static_cast<Script*>(p); ++s.removes;
    auto* e = s.entry(parent, name); if (!e) { return {Status::NotFound, false}; }
    if (kind == NodeKind::Directory) {
      for (const auto& child : s.entries) {
        if (child.used && child.parent == e->key) { return {Status::NotEmpty, false}; }
      }
    }
    --s.inode(e->key).attrs.links; e->used = false; return {Status::Ok, true};
  }
  static MutationResult rename(void* p, u64 from, Name old, u64 to, Name name) {
    auto& s = *static_cast<Script*>(p); ++s.renames;
    auto* e = s.entry(from, old); if (!e) { return {Status::NotFound, false}; }
    if (s.entry(to, name)) { return {Status::Exists, false}; }
    s.inode(e->key).parent = to; e->parent = to; e->name.assign(name.bytes, name.length);
    return {s.rename_after, true};
  }
  static Status stage(void* p, u64 directory, u64 observed, const BackendStat& attrs, CreatedNode& out) {
    auto& s = *static_cast<Script*>(p); ++s.stages; s.observed_key = observed;
    if (s.stage_error != Status::Ok) { return s.stage_error; }
    if (observed && s.inode(observed).extended) { return Status::NotSupported; }
    Inode node; node.attrs = attrs; node.parent = directory; node.pins = 1;
    s.nodes.push_back(node); u64 value = key((u32)s.nodes.size()); out = {value, s.inode(value).attrs};
    if (s.deny_after_stage) { fail_allocation = 0; }
    return Status::Ok;
  }
  static MutationResult publish(void* p, u64 directory, Name name, u64 value) {
    auto& s = *static_cast<Script*>(p); ++s.publications;
    if (s.publish_before != Status::Ok) { return {s.publish_before, false}; }
    assert(s.inode(value).attrs.links == 0 && s.inode(value).pins);
    auto* e = s.entry(directory, name);
    if (e) { --s.inode(e->key).attrs.links; e->key = value; }
    else { s.entries.push_back({directory, value, std::string(name.bytes, name.length)}); }
    ++s.inode(value).attrs.links;
    if (s.deny_after_publish) { fail_allocation = 0; }
    return {s.publish_after, true};
  }
  static CommitResult commit(void* p, u64 value, u64 change) {
    auto& s = *static_cast<Script*>(p); ++s.commits; assert(s.inode(value).attrs.links && change);
    return {s.commit_error, s.commit_error == Status::Ok ? 0x100000000ull + s.commits : 0};
  }
};
static BackendOps operations() {
  BackendOps out{};
  out.root = Script::root; out.load = Script::load; out.forget = Script::forget; out.stat = Script::stat;
  out.lookup = Script::lookup; out.read_at = Script::read; out.write_at = Script::write;
  out.truncate = Script::truncate; out.create = Script::create; out.remove = Script::remove;
  out.rename = Script::rename; out.stage = Script::stage; out.publish = Script::publish;
  out.commit = Script::commit; out.parent = Script::parent; return out;
}
struct Backend {
  Script script;
  BackendOps ops = operations();
  MountRef mount;
  explicit Backend(bool readonly = false) { OK(register_backend(ops, &script, readonly, mount)); }
  ~Backend() {
    if (Access::get(mount)->attached) { OK(detach_mount(mount)); }
    OK(unregister_backend(mount)); assert(script.pins() == 0); script.drain();
  }
};
struct Fixture {
  Backend backend;
  PathRef root;
  explicit Fixture(bool readonly = false) : backend(readonly) {
    OK(attach_root(backend.mount)); OK(namespace_root(root));
  }
  ~Fixture() { release(root); }
};
#endif
