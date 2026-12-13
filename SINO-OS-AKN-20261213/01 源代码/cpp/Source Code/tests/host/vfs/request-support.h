#ifndef SINO_TEST_VFS_REQUEST_SUPPORT_H
#define SINO_TEST_VFS_REQUEST_SUPPORT_H
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "../../../src32/vfs/request.h"
#include "../../../src32/vfs/internal.h"
#include "../../../src32/mm/kmalloc.h"
#include "../../../src32/api.h"
using namespace vfs;
using namespace vfs::detail;
static u32 allocations, allocation_calls;
static bool fail_allocation, forbid_allocation;
extern "C" void* kzalloc(u32 bytes) {
  assert(!forbid_allocation); ++allocation_calls;
  if (fail_allocation) { return nullptr; }
  void* out = std::calloc(1, bytes); if (out) { ++allocations; } return out;
}
extern "C" void kfree(void* p) { if (p) { assert(allocations); --allocations; std::free(p); } }
static void expect(Status got, Status want, int line) {
  if (got != want) { std::fprintf(stderr, "line %d: got=%d want=%d\n", line, (int)got, (int)want); std::abort(); }
}
#define EXPECT(expr, want) expect((expr), (want), __LINE__)
#define OK(expr) EXPECT((expr), Status::Ok)
static PathView view(const char* s) { return {s, (u32)std::strlen(s)}; }
static u32 flags(RequestFlag flag) { return (u32)flag; }
struct Script {
  struct Inode { BackendStat stat; u64 parent; u32 pins; std::string data; };
  struct Entry { u64 parent, key; std::string name; };
  std::vector<Inode> nodes{{{NodeKind::Directory, 0, 0, 0, 0755, 1}, 1, 0, ""}};
  std::vector<Entry> entries;
  u32 calls = 0, reads = 0, writes = 0, creates = 0, truncates = 0, removes = 0, renames = 0, stages = 0, publications = 0, commits = 0;
  bool allowed = true, error_read = false, error_directory = false, error_publish = false;
  bool guard_effect = false;
  Status write_error = Status::Ok, stage_error = Status::Ok, commit_error = Status::Ok;
  void touch() { assert(allowed); ++calls; }
  void effect() { if (guard_effect) { forbid_allocation = true; } }
  Inode& node(u64 key) { assert(key && key <= nodes.size()); return nodes[(u32)key - 1]; }
  u64 add(u64 parent, std::string name, NodeKind kind, std::string data = "") {
    nodes.push_back({{kind, (u64)data.size(), 0, 0, kind == NodeKind::Directory ? 0755u : 0644u, name.empty() ? 0u : 1u}, parent, 0, data});
    u64 key = nodes.size(); if (!name.empty()) { entries.push_back({parent, key, name}); } return key;
  }
  Entry* entry(u64 parent, Name name) {
    for (auto& e : entries) { if (e.parent == parent && e.name == std::string(name.bytes, name.length)) { return &e; } }
    return nullptr;
  }
  static Status root(void* p, u64& out) { auto& s = *static_cast<Script*>(p); s.touch(); out = 1; return Status::Ok; }
  static Status stat(void* p, u64 key, BackendStat& out) {
    auto& s = *static_cast<Script*>(p); s.touch(); out = s.node(key).stat;
    out.allocated_bytes = s.node(key).data.size(); return Status::Ok;
  }
  static Status load(void* p, u64 key, BackendStat& out) {
    auto& s = *static_cast<Script*>(p); ++s.node(key).pins; return stat(p, key, out);
  }
  static void forget(void* p, u64 key) { auto& n = static_cast<Script*>(p)->node(key); assert(n.pins); --n.pins; }
  static Status lookup(void* p, u64 parent, Name name, u64& key) {
    auto& s = *static_cast<Script*>(p); s.touch(); auto* e = s.entry(parent, name);
    if (!e) { return Status::NotFound; } key = e->key; return Status::Ok;
  }
  static Status parent(void* p, u64 key, u64& out) { auto& s = *static_cast<Script*>(p); s.touch(); out = s.node(key).parent; return Status::Ok; }
  static IoResult read(void* p, u64 key, u64 offset, void* output, u32 bytes) {
    auto& s = *static_cast<Script*>(p); s.touch(); ++s.reads;
    std::memcpy(output, s.node(key).data.data() + (u32)offset, bytes);
    return {s.error_read ? Status::Io : Status::Ok, bytes};
  }
  static WriteResult write(void* p, u64 key, u64 offset, const void* input, u32 bytes) {
    auto& s = *static_cast<Script*>(p); s.touch(); ++s.writes;
    if (s.write_error != Status::Ok) { return {s.write_error, 0, false}; }
    auto& n = s.node(key); n.data.resize((u32)offset + bytes); std::memcpy(&n.data[(u32)offset], input, bytes);
    n.stat.size = n.data.size(); s.effect(); return {Status::Ok, bytes, true};
  }
  static MutationResult create(void* p, u64 parent, Name name, NodeKind kind, CreatedNode& out) {
    auto& s = *static_cast<Script*>(p); s.touch(); ++s.creates;
    u64 key = s.add(parent, std::string(name.bytes, name.length), kind); auto& n = s.node(key);
    ++n.pins; out = {key, n.stat}; s.effect(); return {Status::Ok, true};
  }
  static MutationResult truncate(void* p, u64 key, u64 length) {
    auto& s = *static_cast<Script*>(p); s.touch(); ++s.truncates;
    auto& n = s.node(key); n.data.resize((u32)length); n.stat.size = length; s.effect(); return {Status::Ok, true};
  }
  static MutationResult remove(void* p, u64 parent, Name name, NodeKind) {
    auto& s = *static_cast<Script*>(p); s.touch(); ++s.removes;
    for (u32 i = 0; i < s.entries.size(); ++i) {
      if (s.entries[i].parent == parent && s.entries[i].name == std::string(name.bytes, name.length)) {
        --s.node(s.entries[i].key).stat.links; s.entries.erase(s.entries.begin() + i); s.effect(); return {Status::Ok, true};
      }
    }
    assert(false); return {Status::Corrupt, false};
  }
  static MutationResult rename(void* p, u64 from, Name old, u64 to, Name name) {
    auto& s = *static_cast<Script*>(p); s.touch(); ++s.renames;
    auto* e = s.entry(from, old); assert(e && !s.entry(to, name));
    s.node(e->key).parent = to; e->parent = to; e->name.assign(name.bytes, name.length); s.effect(); return {Status::Ok, true};
  }
  static Status stage(void* p, u64 parent, u64, const BackendStat& attrs, CreatedNode& out) {
    auto& s = *static_cast<Script*>(p); s.touch(); ++s.stages;
    if (s.stage_error != Status::Ok) { return s.stage_error; }
    u64 key = s.add(parent, "", NodeKind::Regular); auto& n = s.node(key);
    n.stat = attrs; ++n.pins; out = {key, n.stat}; s.effect(); return Status::Ok;
  }
  static MutationResult publish(void* p, u64 parent, Name name, u64 key) {
    auto& s = *static_cast<Script*>(p); s.touch(); ++s.publications;
    auto* old = s.entry(parent, name);
    if (old) { --s.node(old->key).stat.links; old->key = key; }
    else { s.entries.push_back({parent, key, std::string(name.bytes, name.length)}); }
    ++s.node(key).stat.links; s.effect(); return {s.error_publish ? Status::Io : Status::Ok, true};
  }
  static CommitResult commit(void* p, u64, u64) {
    auto& s = *static_cast<Script*>(p); s.touch(); ++s.commits;
    return {s.commit_error, s.commit_error == Status::Ok ? 0x100000000ull + s.commits : 0};
  }
  static Status iterate(void* p, u64 parent, u64 cursor, BackendEntry& out, DirectoryStep& step, DirectoryScanBudget& budget) {
    auto& s = *static_cast<Script*>(p); s.touch();
    if (s.error_directory && cursor) { return Status::Io; }
    for (u32 i = (u32)cursor; i < s.entries.size(); ++i) {
      if (!budget.take()) { return Status::Again; }
      const auto& e = s.entries[i]; if (e.parent != parent) { continue; }
      out = {}; out.object_key = e.key; out.next_cookie = i + 1; out.kind = s.node(e.key).stat.kind;
      out.name_length = (u32)e.name.size(); std::memcpy(out.name, e.name.data(), out.name_length); step = DirectoryStep::Entry; return Status::Ok;
    }
    if (!budget.take()) { return Status::Again; }
    step = DirectoryStep::End; return Status::Ok;
  }
};
static BackendOps operations() {
  BackendOps ops{}; ops.root = Script::root; ops.load = Script::load; ops.forget = Script::forget;
  ops.stat = Script::stat; ops.lookup = Script::lookup; ops.parent = Script::parent; ops.iterate = Script::iterate;
  ops.read_at = Script::read; ops.write_at = Script::write; ops.create = Script::create; ops.truncate = Script::truncate;
  ops.remove = Script::remove; ops.rename = Script::rename; ops.stage = Script::stage; ops.publish = Script::publish; ops.commit = Script::commit;
  return ops;
}
#endif
