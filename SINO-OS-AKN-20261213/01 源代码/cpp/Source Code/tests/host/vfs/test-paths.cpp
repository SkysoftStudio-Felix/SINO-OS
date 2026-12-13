#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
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
static PathView view(const std::string& text) { return {text.data(), (u32)text.size()}; }
static Status absolute(const std::string& text, PathRef& out) {
  return resolve(ResolveMode::KernelAbsolute, nullptr, view(text), out);
}
static Status beneath(const PathRef& anchor, const std::string& text, PathRef& out) {
  return resolve(ResolveMode::Beneath, &anchor, view(text), out);
}
static Status parent(const std::string& text, ParentPath& out) {
  return resolve_parent(ResolveMode::KernelAbsolute, nullptr, view(text), out);
}
static NodeStat metadata(const PathRef& path) { NodeStat result{}; OK(stat(path.node, result)); return result; }
struct Script {
  struct Inode { NodeKind kind; u64 parent; u32 pins; };
  struct Entry { u64 parent, key; std::string name; };
  std::vector<Inode> nodes{{NodeKind::Directory, 1, 0}};
  std::vector<Entry> entries;
  u32 lookups = 0, loads = 0, parents = 0, root_parents = 0;
  u32 fail_lookup = 0;
  u64 fail_load = 0;
  Status lookup_error = Status::Io, load_error = Status::Io, parent_error = Status::Ok;
  static u64 key(u32 index) { return index == 1 ? 1 : 0x100000000ull + index; }
  Inode& inode(u64 key_value) {
    u32 index = static_cast<u32>(key_value);
    assert(index && index <= nodes.size() && key(index) == key_value);
    return nodes[index - 1];
  }
  u64 add(u64 directory, const std::string& name, NodeKind kind = NodeKind::Directory) {
    nodes.push_back({kind, directory, 0});
    u64 value = key((u32)nodes.size()); entries.push_back({directory, value, name}); return value;
  }
  u32 pins() const { u32 count = 0; for (const auto& node : nodes) { count += node.pins; } return count; }
  static Status root(void*, u64& out) { out = 1; return Status::Ok; }
  static Status stat(void* p, u64 value, BackendStat& out) {
    auto& node = static_cast<Script*>(p)->inode(value);
    out = {node.kind, 0x100000019ull, 123, 456, 0, 1, 0, 0, 0}; return Status::Ok;
  }
  static Status load(void* p, u64 value, BackendStat& out) {
    auto& s = *static_cast<Script*>(p); ++s.loads;
    if (s.fail_load == value) { return s.load_error; }
    ++s.inode(value).pins; return stat(p, value, out);
  }
  static void forget(void* p, u64 value) {
    auto& node = static_cast<Script*>(p)->inode(value); assert(node.pins); --node.pins;
  }
  static Status lookup(void* p, u64 directory, Name name, u64& out) {
    auto& s = *static_cast<Script*>(p); ++s.lookups;
    assert(name.length && name.length <= NameMax && name.bytes[0] != '/');
    assert(!(name.length == 1 && name.bytes[0] == '.'));
    assert(!(name.length == 2 && name.bytes[0] == '.' && name.bytes[1] == '.'));
    if (s.lookups == s.fail_lookup) { return s.lookup_error; }
    for (const auto& entry : s.entries) {
      if (entry.parent == directory && entry.name.size() == name.length &&
          std::memcmp(entry.name.data(), name.bytes, name.length) == 0) {
        out = entry.key; return Status::Ok;
      }
    }
    return Status::NotFound;
  }
  static Status parent(void* p, u64 directory, u64& out) {
    auto& s = *static_cast<Script*>(p); ++s.parents;
    // No namespace ascent may use the mounted filesystem root's on-disk '..'.
    if (directory == 1) { ++s.root_parents; return Status::Corrupt; }
    if (s.parent_error != Status::Ok) { return s.parent_error; }
    out = s.inode(directory).parent; return Status::Ok;
  }
};
static BackendOps operations() {
  BackendOps result{};
  result.root = Script::root; result.load = Script::load; result.forget = Script::forget;
  result.stat = Script::stat; result.lookup = Script::lookup; result.parent = Script::parent;
  return result;
}
static const BackendOps ops = operations();
struct Backend {
  Script script;
  MountRef mount;
  Backend() { OK(register_backend(ops, &script, false, mount)); }
  ~Backend() {
    if (Access::get(mount)->attached) { OK(detach_mount(mount)); }
    OK(unregister_backend(mount)); assert(script.pins() == 0);
  }
};
struct Fixture {
  Backend backend;
  PathRef root;
  Fixture() { OK(attach_root(backend.mount)); OK(namespace_root(root)); }
  ~Fixture() { release(root); }
};
static void identity(const PathRef& path, const Backend& backend, u64 key) {
  const auto data = metadata(path);
  assert(data.identity.mount_id == mount_identity(backend.mount) && data.identity.object_key == key);
}
static void empty(const PathRef& path) { assert(!path.mount.valid() && !path.node.valid()); }

static void components() {
  Fixture f; auto& s = f.backend.script;
  const u64 dir = s.add(1, "dir"), sub = s.add(dir, "sub");
  const u64 data = s.add(sub, "data", NodeKind::Regular), file = s.add(1, "file", NodeKind::Regular);
  s.entries.push_back({1, file, "alias"}); s.add(1, "sym", NodeKind::Symlink);
  PathRef result, anchor, child;
  OK(absolute("/dir//./sub/../sub/data", result)); identity(result, f.backend, data); release(result);
  OK(absolute("/../../dir/", result)); identity(result, f.backend, dir); release(result);
  OK(absolute("////", result)); identity(result, f.backend, 1); release(result);
  for (const char* path : {"/file/", "/file/.", "/file/..", "/file/x", "/file//"}) {
    EXPECT(absolute(path, result), Status::NotDirectory); empty(result);
  }
  for (const char* path : {"/missing/child", "/dir/missing", "/dir/missing/"}) {
    EXPECT(absolute(path, result), Status::NotFound); empty(result);
  }
  EXPECT(absolute("relative", result), Status::Invalid);
  EXPECT(absolute("", result), Status::Invalid);
  EXPECT(absolute(std::string("/dir\0/sub", 9), result), Status::Invalid);
  EXPECT(absolute("/sym", result), Status::NotSupported);
  OK(absolute("/dir", anchor)); OK(beneath(anchor, ".", result)); identity(result, f.backend, dir); release(result);
  OK(beneath(anchor, "sub/..", result)); identity(result, f.backend, dir); release(result);
  for (const char* path : {"..", "../dir/sub", "sub/../../dir", "sub/../.."}) {
    EXPECT(beneath(anchor, path, result), Status::Denied); empty(result);
  }
  EXPECT(beneath(anchor, "/dir", result), Status::Invalid);
  OK(beneath(anchor, "sub", child)); EXPECT(beneath(child, "../sub", result), Status::Denied);
  ParentPath output;
  const u32 lookups = s.lookups;
  OK(parent("/dir/new/", output)); identity(output.parent, f.backend, dir);
  assert(output.name_length == 3 && std::memcmp(output.final_name, "new", 3) == 0 && output.require_directory);
  assert(s.lookups == lookups + 1); release(output);
  OK(parent("/dir/sub/../new", output)); identity(output.parent, f.backend, dir);
  assert(!output.require_directory); release(output);
  EXPECT(parent("/missing/new", output), Status::NotFound); empty(output.parent);
  EXPECT(parent("/file/new", output), Status::NotDirectory);
  EXPECT(parent("/", output), Status::Busy);
  EXPECT(parent("/dir/.", output), Status::Invalid);
  EXPECT(parent("/dir/..", output), Status::Invalid);
  EXPECT(parent("/file/.", output), Status::NotDirectory);
  OK(absolute("/alias", result)); identity(result, f.backend, file);
  EXPECT(absolute("/dir", result), Status::Invalid); identity(result, f.backend, file);
  release(result); release(anchor); release(child);
}
static void mounts() {
  Fixture f; auto& s = f.backend.script;
  const u64 container = s.add(1, "container"), covered = s.add(container, "mnt");
  s.add(covered, "old", NodeKind::Regular); s.add(covered, "hidden");
  PathRef cover, old_child, result, anchor, nested_cover;
  OK(absolute("/container/mnt", cover)); OK(absolute("/container/mnt/hidden", old_child));
  Backend child, grandchild, extra;
  const u64 fresh = child.script.add(1, "new", NodeKind::Regular);
  const u64 nest = child.script.add(1, "nest"); child.script.add(nest, "deep");
  const u64 grand_file = grandchild.script.add(1, "g", NodeKind::Regular);
  OK(attach_mount(child.mount, cover));
  EXPECT(attach_mount(extra.mount, cover), Status::Busy);
  EXPECT(attach_mount(extra.mount, old_child), Status::Busy);
  EXPECT(attach_mount(extra.mount, f.root), Status::Busy);
  EXPECT(attach_root(extra.mount), Status::Busy);
  EXPECT(unregister_backend(child.mount), Status::Busy);
  OK(absolute("/container/mnt/new", result)); identity(result, child, fresh); release(result);
  EXPECT(absolute("/container/mnt/old", result), Status::NotFound); empty(result);
  OK(absolute("/container/mnt/..", result)); identity(result, f.backend, container); release(result);
  OK(absolute("/container/mnt/../..", result)); identity(result, f.backend, 1); release(result);
  OK(absolute("/container/mnt", anchor)); EXPECT(beneath(anchor, "..", result), Status::Denied);
  OK(beneath(anchor, "nest/..", result)); identity(result, child, 1); release(result);
  EXPECT(namespace_change_status(anchor.node), Status::Busy);
  EXPECT(namespace_change_status(cover.node), Status::Busy);
  EXPECT(detach_mount(child.mount), Status::Busy);
  OK(absolute("/container/mnt/nest/deep", nested_cover)); OK(attach_mount(grandchild.mount, nested_cover));
  OK(absolute("/container/mnt/nest/deep/g", result)); identity(result, grandchild, grand_file); release(result);
  OK(absolute("/container/mnt/nest/deep/..", result)); identity(result, child, nest); release(result);
  OK(absolute("/container/mnt/nest/deep/../../..", result)); identity(result, f.backend, container); release(result);
  EXPECT(directory_move_status(anchor, f.root), Status::CrossDevice);
  assert(s.root_parents == 0 && child.script.root_parents == 0 && grandchild.script.root_parents == 0);
  release(cover); release(old_child); release(anchor); release(nested_cover);
}
static void names() {
  Fixture f; auto& s = f.backend.script;
  std::string a(254, 'x'), b = a; a += 'a'; b += 'b';
  const u64 first = s.add(1, a, NodeKind::Regular), second = s.add(1, b, NodeKind::Regular);
  const u64 upper = s.add(1, "Case", NodeKind::Regular), lower = s.add(1, "case", NodeKind::Regular);
  const std::string raw = std::string("raw\\:\x01") + (char)0xff;
  const u64 raw_key = s.add(1, raw, NodeKind::Regular);
  const u64 composed = s.add(1, "\xc3\xa9", NodeKind::Regular), decomposed = s.add(1, "e\xcc\x81", NodeKind::Regular);
  PathRef result;
  for (const auto& item : std::vector<std::pair<std::string, u64>>{
       {a, first}, {b, second}, {"Case", upper}, {"case", lower}, {raw, raw_key},
       {"\xc3\xa9", composed}, {"e\xcc\x81", decomposed}}) {
    OK(absolute("/" + item.first, result)); identity(result, f.backend, item.second); release(result);
  }
  ParentPath output;
  std::string input = "/" + a;
  OK(parent(input, output)); input.assign(input.size(), '?');
  assert(output.name_length == 255 && std::memcmp(output.final_name, a.data(), 255) == 0); release(output);
  u32 calls = s.lookups;
  EXPECT(absolute("/" + std::string(256, 'x'), result), Status::NameTooLong); assert(s.lookups == calls);
  EXPECT(parent("/" + std::string(256, 'x'), output), Status::NameTooLong);
  // The byte limit, not an arbitrary small directory depth, bounds the walker.
  u64 current = 1; std::string longest;
  for (u32 i = 0; i < 2046; ++i) { current = s.add(current, "a"); longest += "/a"; }
  current = s.add(current, "zz", NodeKind::Regular); longest += "/zz";
  assert(longest.size() == PathBytes - 1);
  OK(absolute(longest, result)); identity(result, f.backend, current); release(result);
  calls = s.lookups;
  EXPECT(absolute(longest + "/", result), Status::NameTooLong); assert(s.lookups == calls);
}
static void failure() {
  Fixture f; auto& s = f.backend.script;
  const u64 a = s.add(1, "a"), b = s.add(a, "b"), file = s.add(b, "file", NodeKind::Regular);
  const u64 destination = s.add(1, "dest");
  PathRef result;
  const u32 baseline = allocations;
  for (Status error : {Status::Io, Status::Corrupt, Status::NotSupported}) {
    s.fail_lookup = s.lookups + 2; s.lookup_error = error;
    EXPECT(absolute("/a/b/file", result), error); empty(result);
    assert(allocations == baseline && s.pins() == 1);
  }
  s.fail_lookup = 0; s.fail_load = b;
  for (Status error : {Status::NoMemory, Status::Io, Status::Corrupt}) {
    s.load_error = error; EXPECT(absolute("/a/b/file", result), error);
    assert(allocations == baseline && s.pins() == 1);
  }
  s.fail_load = 0;
  u32 before_calls = allocation_calls;
  OK(absolute("/a/b/file", result)); identity(result, f.backend, file); release(result);
  const u32 allocation_sites = allocation_calls - before_calls;
  assert(allocation_sites == 4); // Workspace and three newly loaded nodes.
  for (u32 point = 0; point < allocation_sites; ++point) {
    fail_allocation = (int)point;
    EXPECT(absolute("/a/b/file", result), Status::NoMemory); empty(result);
    fail_allocation = -1; assert(allocations == baseline && s.pins() == 1);
  }
  s.entries.push_back({a, a, "self"}); s.entries.push_back({b, a, "back"});
  EXPECT(absolute("/a/self", result), Status::Loop);
  EXPECT(absolute("/a/b/back", result), Status::Loop);
  assert(allocations == baseline && s.pins() == 1);
  PathRef source, grant, dest;
  OK(absolute("/a", source)); OK(absolute("/a/b", grant)); OK(absolute("/dest", dest));
  EXPECT(directory_move_status(source, grant), Status::Invalid);
  OK(namespace_change_status(source.node)); OK(directory_move_status(source, dest));
  NodeRef extra;
  OK(retain(source.node, extra)); EXPECT(namespace_change_status(source.node), Status::Busy);
  EXPECT(directory_move_status(source, dest), Status::Busy); release(extra);
  OK(retain(grant.node, extra)); EXPECT(namespace_change_status(grant.node), Status::Busy); release(extra);
  // Simulate the successful backend move. Existing descendant grant stays bound
  // to its own object; the new ancestor does not become accessible through '..'.
  s.inode(a).parent = destination;
  for (auto& entry : s.entries) {
    if (entry.key == a && entry.parent == 1) { entry.parent = destination; entry.name = "moved"; break; }
  }
  OK(beneath(grant, "file", result)); identity(result, f.backend, file); release(result);
  EXPECT(beneath(grant, "../..", result), Status::Denied);
  OK(absolute("/dest/moved/b", result)); identity(result, f.backend, b); release(result);
  const u64 c1 = s.add(1, "cycle1"), c2 = s.add(1, "cycle2");
  s.inode(c1).parent = c2; s.inode(c2).parent = c1;
  PathRef cycle;
  OK(absolute("/cycle1", cycle));
  const u32 parents = s.parents;
  EXPECT(directory_move_status(source, cycle), Status::Loop);
  assert(s.parents - parents == ParentWalkLimit);
  s.parent_error = Status::Io; EXPECT(directory_move_status(source, cycle), Status::Io);
  s.parent_error = Status::Ok;
  s.inode(c1).parent = file; EXPECT(directory_move_status(source, cycle), Status::Corrupt);
  s.inode(c1).parent = 0; EXPECT(directory_move_status(source, cycle), Status::Corrupt);
  release(cycle);
  u64 deepest = 1;
  for (u32 i = 0; i < ParentWalkLimit + 1; ++i) { deepest = s.add(deepest, "d"); }
  OK(path_for(*Access::get(f.backend.mount), deepest, cycle));
  EXPECT(directory_move_status(source, cycle), Status::Loop); release(cycle);
  release(source); release(grant); release(dest);
  assert(allocations == baseline && s.pins() == 1);
  // Attachment failure must not install a partial cover or retain its target.
  Backend child;
  OK(absolute("/dest", result)); const u32 mount_baseline = allocations;
  child.script.fail_load = 1; child.script.load_error = Status::Io;
  EXPECT(attach_mount(child.mount, result), Status::Io);
  assert(!Access::get(child.mount)->attached && allocations == mount_baseline);
  child.script.fail_load = 0; OK(attach_mount(child.mount, result));
  release(result);
}
int main() {
  components(); assert(allocations == 0); std::puts("PASS vfs.path.components");
  mounts(); assert(allocations == 0); std::puts("PASS vfs.path.mounts");
  names(); assert(allocations == 0); std::puts("PASS vfs.path.names");
  failure(); assert(allocations == 0); std::puts("PASS vfs.path.failure");
  assert(!registry.namespace_root);
}
