#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "../../../src32/vfs/authority.h"
#include "../../../src32/vfs/internal.h"
#include "../../../src32/mm/kmalloc.h"
#include "../../../src32/api.h"
using namespace vfs;
using namespace vfs::detail;
static u32 allocations, allocation_calls;
static bool fail_allocation;
extern "C" void* kzalloc(u32 bytes) {
  ++allocation_calls;
  if (fail_allocation) { return nullptr; }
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
static PathView view(const char* text) { return {text, (u32)std::strlen(text)}; }
static void absolute(const char* text, PathRef& out) { OK(resolve(ResolveMode::KernelAbsolute, nullptr, view(text), out)); }
static NodeStat metadata(const NodeRef& ref) { NodeStat result{}; OK(stat(ref, result)); return result; }
struct Script {
  struct Inode { BackendStat attrs; u64 parent; u32 pins; std::string data; };
  struct Entry { u64 parent, key; std::string name; };
  std::vector<Inode> nodes{{{NodeKind::Directory, 0, 777, 888, 0, 1, 0, 0, 0}, 1, 0, ""}};
  std::vector<Entry> entries;
  u32 calls = 0, reads = 0, writes = 0, creates = 0, renames = 0;
  static u64 key(u32 index) { return index == 1 ? 1 : 0x100000000ull + index; }
  Inode& inode(u64 key_value) {
    u32 index = (u32)key_value;
    assert(index && index <= nodes.size() && key(index) == key_value); return nodes[index - 1];
  }
  u64 add(u64 parent, const std::string& name, NodeKind kind = NodeKind::Directory, const std::string& text = "") {
    nodes.push_back({{kind, (u64)text.size(), 777, 888, 0, 1, 0, 0, 0}, parent, 0, text});
    u64 value = key((u32)nodes.size()); entries.push_back({parent, value, name}); return value;
  }
  void alias(u64 parent, const std::string& name, u64 value) {
    entries.push_back({parent, value, name}); ++inode(value).attrs.links;
  }
  Entry* entry(u64 parent, Name name) {
    for (auto& e : entries) {
      if (e.parent == parent && e.name.size() == name.length && std::memcmp(e.name.data(), name.bytes, name.length) == 0) { return &e; }
    }
    return nullptr;
  }
  static Status root(void* p, u64& out) { ++static_cast<Script*>(p)->calls; out = 1; return Status::Ok; }
  static Status stat(void* p, u64 value, BackendStat& out) {
    auto& s = *static_cast<Script*>(p); ++s.calls; out = s.inode(value).attrs;
    out.allocated_bytes = s.inode(value).data.size(); return Status::Ok;
  }
  static Status load(void* p, u64 value, BackendStat& out) {
    auto& s = *static_cast<Script*>(p); ++s.inode(value).pins; return stat(p, value, out);
  }
  static void forget(void* p, u64 value) { auto& n = static_cast<Script*>(p)->inode(value); assert(n.pins); --n.pins; }
  static Status lookup(void* p, u64 parent, Name name, u64& out) {
    auto& s = *static_cast<Script*>(p); ++s.calls; auto* e = s.entry(parent, name);
    if (!e) { return Status::NotFound; }
    out = e->key; return Status::Ok;
  }
  static Status parent(void* p, u64 value, u64& out) {
    auto& s = *static_cast<Script*>(p); ++s.calls; out = s.inode(value).parent; return Status::Ok;
  }
  static IoResult read(void* p, u64 value, u64 offset, void* data, u32 bytes) {
    auto& s = *static_cast<Script*>(p); ++s.reads; ++s.calls; const auto& n = s.inode(value);
    assert(offset + bytes <= n.data.size()); std::memcpy(data, n.data.data() + (u32)offset, bytes); return {Status::Ok, bytes};
  }
  static WriteResult write(void* p, u64 value, u64 offset, const void* data, u32 bytes) {
    auto& s = *static_cast<Script*>(p); ++s.writes; ++s.calls; auto& n = s.inode(value);
    if (offset + bytes > 1024) { return {Status::FileTooLarge, 0, false}; }
    if (offset + bytes > n.data.size()) { n.data.resize((u32)offset + bytes, 0); }
    std::memcpy(&n.data[(u32)offset], data, bytes); n.attrs.size = n.data.size(); return {Status::Ok, bytes, true};
  }
  static MutationResult create(void* p, u64 parent, Name name, NodeKind kind, CreatedNode& out) {
    auto& s = *static_cast<Script*>(p); ++s.creates; ++s.calls;
    u64 value = s.add(parent, std::string(name.bytes, name.length), kind);
    auto& n = s.inode(value); n.attrs.uid = n.attrs.gid = 0; n.attrs.mode = kind == NodeKind::Regular ? 0644 : 0755;
    ++n.pins; out = {value, n.attrs}; return {Status::Ok, true};
  }
  static MutationResult rename(void* p, u64 from, Name old, u64 to, Name name) {
    auto& s = *static_cast<Script*>(p); ++s.renames; ++s.calls;
    auto* e = s.entry(from, old); assert(e && !s.entry(to, name));
    s.inode(e->key).parent = to; e->parent = to; e->name.assign(name.bytes, name.length); return {Status::Ok, true};
  }
};
static BackendOps operations() {
  BackendOps result{};
  result.root = Script::root; result.load = Script::load; result.forget = Script::forget;
  result.stat = Script::stat; result.lookup = Script::lookup; result.parent = Script::parent;
  result.read_at = Script::read; result.write_at = Script::write;
  result.create = Script::create; result.rename = Script::rename; return result;
}
struct Backend {
  Script script;
  BackendOps ops = operations();
  MountRef mount;
  explicit Backend(bool readonly = false) { OK(register_backend(ops, &script, readonly, mount)); }
  ~Backend() {
    if (Access::get(mount)->attached) { OK(detach_mount(mount)); }
    OK(unregister_backend(mount));
    for (const auto& n : script.nodes) { assert(!n.pins); }
  }
};
struct Fixture {
  Backend backend;
  PathRef root;
  Fixture() { OK(attach_root(backend.mount)); OK(namespace_root(root)); }
  ~Fixture() { release(root); }
};
static void bind_at(const char* path, u32 rights, DirectoryAuthority& out) {
  PathRef location; absolute(path, location); OK(bind_directory_authority(location, rights, out)); release(location);
}
static void superuser() {
  Fixture f; auto& s = f.backend.script;
  const u64 work = s.add(1, "work"), sub = s.add(work, "sub");
  const u64 value = s.add(sub, "file", NodeKind::Regular, "safe");
  PathRef location; absolute("/work", location); DirectoryAuthority object;
  EXPECT(grant_workspace_root(location, 0, FS_RIGHTS, object), Status::Denied);
  OK(grant_workspace_root(location, CAP_HOME, FS_RIGHTS, object)); release(location);
  AuthorityContext context; OK(authority_context(object, FS_RIGHTS, context));
  const u32 calls = s.calls, allocated = allocation_calls;
  fail_allocation = true;
  for (Operation op : {Operation::Lookup, Operation::Stat, Operation::Iterate, Operation::ReadAt,
       Operation::WriteAt, Operation::Create, Operation::Remove, Operation::Truncate,
       Operation::Stage, Operation::Publish, Operation::Commit}) { OK(authorize(context, op)); }
  fail_allocation = false; assert(s.calls == calls && allocation_calls == allocated);
  PathRef file; OK(authority_resolve(context, view("sub/file"), FS_READ | FS_WRITE, file));
  const auto before = metadata(file.node); char bytes[4]{};
  assert(before.uid == 777 && before.gid == 888 && before.mode == 0);
  OK(file_authority(FS_READ | FS_WRITE, Operation::ReadAt));
  auto result = read_at(file.node, 0, bytes, 4); OK(result.status); assert(result.bytes == 4 && std::memcmp(bytes, "safe", 4) == 0);
  OK(file_authority(FS_READ | FS_WRITE, Operation::WriteAt)); result = write_at(file.node, 0, "S", 1); OK(result.status);
  const auto after = metadata(file.node);
  assert(after.uid == before.uid && after.gid == before.gid && after.mode == before.mode && after.change > before.change);
  ParentPath target; OK(authority_parent(context, view("new"), Operation::Create, target));
  NodeReservation reserved; NodeRef created;
  OK(reserve_node(target.parent.node, NodeKind::Regular, reserved)); OK(create(target, NodeKind::Regular, reserved, created));
  const auto fresh = metadata(created); assert(fresh.uid == 0 && fresh.gid == 0 && fresh.mode == 0644);
  assert(s.inode(value).attrs.mode == 0); release(created); release(target);
  release(object); // Owned file rights are fixed; do not consult its old parent grant.
  EXPECT(authorize(context, Operation::ReadAt), Status::BadHandle);
  OK(file_authority(FS_READ, Operation::ReadAt)); result = read_at(file.node, 0, bytes, 4); OK(result.status);
  assert(std::memcmp(bytes, "Safe", 4) == 0); release(file);
}
static void delegation() {
  Fixture f; auto& s = f.backend.script;
  const u64 work = s.add(1, "work"), ancestor = s.add(work, "a"), child = s.add(ancestor, "child");
  s.add(child, "file", NodeKind::Regular, "x"); s.add(1, "away");
  const u64 external = s.add(1, "outside", NodeKind::Regular, "secret"); s.alias(work, "inside", external);
  DirectoryAuthority object, subobject, destination;
  bind_at("/work", FS_RIGHTS, object); bind_at("/away", FS_RIGHTS, destination);
  AuthorityContext source, destination_context, reduced, delegated;
  OK(authority_context(object, FS_RIGHTS, source)); OK(authority_context(destination, FS_RIGHTS, destination_context));
  const u32 calls = s.calls, allocs = allocation_calls;
  const u32 node_refs = Access::get(f.root.node)->refs.value;
  fail_allocation = true;
  OK(attenuate_authority(source, FS_READ | FS_LOOKUP, reduced));
  OK(delegate_authority(source, FS_READ | FS_LOOKUP, delegated));
  assert(source.shares_directory(reduced) && source.shares_directory(delegated));
  assert(!(delegated.rights() & FS_DELEGATE));
  EXPECT(delegate_authority(delegated, FS_READ, reduced), Status::BadHandle);
  EXPECT(attenuate_authority(delegated, FS_WRITE, reduced), Status::BadHandle);
  EXPECT(delegation_rights(FS_RIGHTS, 0), Status::Invalid);
  EXPECT(delegation_rights(FS_RIGHTS, 0x100), Status::Invalid);
  EXPECT(delegation_rights(FS_READ | FS_LOOKUP, FS_READ), Status::BadHandle);
  OK(delegate_authority(source, FS_READ | FS_LOOKUP | FS_DELEGATE, reduced));
  OK(delegate_authority(reduced, FS_READ, delegated)); assert(source.shares_directory(delegated));
  fail_allocation = false;
  assert(s.calls == calls && allocation_calls == allocs && Access::get(f.root.node)->refs.value == node_refs);
  OK(open_directory_authority(source, view("a/child"), FS_READ | FS_LOOKUP, subobject));
  AuthorityContext subcontext; OK(authority_context(subobject, FS_READ | FS_LOOKUP, subcontext));
  PathRef result;
  EXPECT(authority_resolve(subcontext, view(".."), 0, result), Status::Denied);
  EXPECT(authority_resolve(subcontext, view("../../a/child"), 0, result), Status::Denied);
  ParentPath from, to;
  OK(authorize_rename(source, destination_context));
  OK(authority_parent(source, view("a"), Operation::Remove, from));
  OK(authority_parent(destination_context, view("moved"), Operation::Create, to));
  OK(rename(from, to)); assert(s.renames == 1); release(from); release(to);
  OK(authority_resolve(subcontext, view("file"), FS_READ, result)); release(result);
  EXPECT(authority_resolve(subcontext, view("../.."), 0, result), Status::Denied);
  absolute("/away/moved/child/file", result); release(result);
  OK(authority_resolve(source, view("inside"), FS_READ, result)); assert(metadata(result.node).identity.object_key == external); release(result);
  EXPECT(authority_resolve(source, view("../outside"), FS_READ, result), Status::Denied);
  const u64 mountpoint = s.add(work, "mnt"); (void)mountpoint;
  absolute("/work/mnt", result); Backend mounted; mounted.script.add(1, "data", NodeKind::Regular, "m");
  OK(attach_mount(mounted.mount, result)); release(result);
  DirectoryAuthority mount_object; OK(open_directory_authority(source, view("mnt"), FS_READ | FS_LOOKUP, mount_object));
  AuthorityContext mount_context; OK(authority_context(mount_object, FS_READ | FS_LOOKUP, mount_context));
  EXPECT(authority_resolve(mount_context, view(".."), 0, result), Status::Denied);
  OK(authority_resolve(source, view("mnt/.."), 0, result)); assert(metadata(result.node).identity.object_key == work); release(result);
  release(mount_object); release(subobject); release(destination); release(object);
}
static void layers() {
  Fixture f; auto& s = f.backend.script;
  const u64 work = s.add(1, "work"); s.add(work, "file", NodeKind::Regular, "x");
  DirectoryAuthority object; bind_at("/work", FS_RIGHTS, object);
  AuthorityContext full, limited; OK(authority_context(object, FS_RIGHTS, full));
  OK(authority_context(object, FS_READ, limited));
  const u32 calls = s.calls, allocs = allocation_calls;
  PathRef result;
  EXPECT(authority_resolve(limited, {nullptr, ~0u}, 0, result), Status::BadHandle);
  EXPECT(authorize(limited, Operation::WriteAt), Status::BadHandle);
  EXPECT(authorize(limited, Operation::Iterate), Status::BadHandle); OK(authorize(limited, Operation::Stat));
  EXPECT(authorize(full, Operation::Root), Status::Invalid); EXPECT(authorize(full, Operation::Rename), Status::Invalid);
  assert(s.calls == calls && allocation_calls == allocs);
  for (const auto& item : std::vector<std::pair<u32, Operation>>{
       {FS_LOOKUP, Operation::Lookup}, {FS_ENUM, Operation::Iterate}, {FS_READ, Operation::ReadAt},
       {FS_WRITE, Operation::WriteAt}, {FS_LOOKUP | FS_CREATE, Operation::Create},
       {FS_LOOKUP | FS_REMOVE, Operation::Remove}, {FS_COMMIT, Operation::Commit},
       {FS_LOOKUP | FS_CREATE | FS_WRITE, Operation::Stage}}) {
    OK(authority_context(object, item.first, limited)); OK(authorize(limited, item.second));
    AuthorityContext missing; OK(authority_context(object, FS_DELEGATE, missing)); EXPECT(authorize(missing, item.second), Status::BadHandle);
  }
  EXPECT(file_authority(FS_READ, Operation::WriteAt), Status::BadHandle);
  EXPECT(file_authority(FS_READ | FS_DELEGATE, Operation::ReadAt), Status::BadHandle);
  OK(authority_resolve(full, view("file"), FS_WRITE, result));
  f.backend.ops.write_at = nullptr; OK(authorize(full, Operation::WriteAt));
  EXPECT(operation_status(result.node, Operation::WriteAt), Status::NotSupported);
  EXPECT(write_at(result.node, 0, "q", 1).status, Status::NotSupported); assert(!s.writes);
  f.backend.ops.write_at = Script::write; release(result);
  s.add(1, "ro"); absolute("/ro", result); Backend readonly(true);
  readonly.script.add(1, "file", NodeKind::Regular, "r"); OK(attach_mount(readonly.mount, result)); release(result);
  DirectoryAuthority ro_object; bind_at("/ro", FS_RIGHTS, ro_object);
  AuthorityContext ro; OK(authority_context(ro_object, FS_RIGHTS, ro));
  OK(authority_resolve(ro, view("file"), FS_READ | FS_WRITE, result)); OK(authorize(ro, Operation::WriteAt));
  readonly.ops.write_at = nullptr;
  EXPECT(operation_status(result.node, Operation::WriteAt), Status::ReadOnly);
  EXPECT(write_at(result.node, 0, "q", 1).status, Status::ReadOnly); assert(!readonly.script.writes);
  release(result); release(ro_object);
  const u64 system = s.add(1, "system"), console = s.add(system, "console.snx", NodeKind::Regular, "code");
  s.add(system, "gsh.snx", NodeKind::Regular, "shell"); s.add(system, "other.snx", NodeKind::Regular, "fake");
  s.add(system, "foreign");
  PathRef configured; absolute("/system", configured); SystemSource trusted;
  OK(configure_system_source(configured, view("console.snx"), trusted)); release(configured);
  OK(resolve_system_program(trusted, view("gsh.snx"), SystemProgram::Program, result)); release(result);
  OK(resolve_system_program(trusted, view("console.snx"), SystemProgram::ConsoleHost, result));
  assert(metadata(result.node).uid == 777 && metadata(result.node).mode == 0); release(result);
  EXPECT(resolve_system_program(trusted, view("other.snx"), SystemProgram::ConsoleHost, result), Status::Denied);
  EXPECT(resolve_system_program(trusted, view("../system/console.snx"), SystemProgram::ConsoleHost, result), Status::Denied);
  absolute("/system/foreign", result); Backend fake;
  const u64 forged = fake.script.add(1, "console.snx", NodeKind::Regular, "fake");
  fake.script.inode(forged).attrs.uid = fake.script.inode(forged).attrs.gid = 0;
  fake.script.inode(forged).attrs.mode = 04755;
  OK(attach_mount(fake.mount, result)); release(result);
  EXPECT(resolve_system_program(trusted, view("foreign/console.snx"), SystemProgram::Program, result), Status::Denied);
  EXPECT(resolve_system_program(trusted, view("foreign/console.snx"), SystemProgram::ConsoleHost, result), Status::Denied);
  DirectoryAuthority ordinary; bind_at("/system/foreign", FS_RIGHTS, ordinary);
  AuthorityContext application; OK(authority_context(ordinary, FS_RIGHTS, application));
  OK(authority_resolve(application, view("console.snx"), FS_READ, result)); assert(metadata(result.node).identity.object_key == forged);
  release(result); release(ordinary);
  absolute("/system/console.snx", result); assert(metadata(result.node).identity.object_key == console);
  OK(write_at(result.node, 0, "C", 1).status); release(result);
  EXPECT(resolve_system_program(trusted, view("console.snx"), SystemProgram::ConsoleHost, result), Status::Changed);
  assert(!result.node.valid()); release(trusted); release(trusted); release(object);
}
int main() {
  superuser(); assert(!allocations); std::puts("PASS vfs.authority.superuser");
  delegation(); assert(!allocations); std::puts("PASS vfs.authority.delegation");
  layers(); assert(!allocations); std::puts("PASS vfs.authority.layers");
  assert(!registry.namespace_root);
}
