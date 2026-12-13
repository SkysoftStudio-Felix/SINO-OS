#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include "../../../src32/vfs/internal.h"
#include "../../../src32/mm/kmalloc.h"
#include "../../../src32/api.h"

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
#define STATUS_PAIR(name, code) static_assert(static_cast<i32>(Status::name) == code, "status mapping")
STATUS_PAIR(Ok, S_OK); STATUS_PAIR(Invalid, S_INVALID); STATUS_PAIR(NoMemory, S_NOMEM);
STATUS_PAIR(Denied, S_DENIED); STATUS_PAIR(NotFound, S_NOTFOUND); STATUS_PAIR(Busy, S_BUSY);
STATUS_PAIR(Again, S_AGAIN); STATUS_PAIR(Io, S_IO); STATUS_PAIR(Limit, S_LIMIT);
STATUS_PAIR(BadHandle, S_BADHANDLE); STATUS_PAIR(Exists, S_EXISTS); STATUS_PAIR(Changed, S_CHANGED);
STATUS_PAIR(Closed, S_CLOSED); STATUS_PAIR(Timeout, S_TIMEOUT); STATUS_PAIR(NoSpace, S_NOSPC);
STATUS_PAIR(NotSupported, S_NOTSUPPORTED); STATUS_PAIR(CrossDevice, S_CROSSDEV);
STATUS_PAIR(ReadOnly, S_READONLY); STATUS_PAIR(NotDirectory, S_NOTDIR); STATUS_PAIR(IsDirectory, S_ISDIR);
STATUS_PAIR(NotEmpty, S_NOTEMPTY); STATUS_PAIR(NameTooLong, S_NAMETOOLONG); STATUS_PAIR(Corrupt, S_CORRUPT);
STATUS_PAIR(FileTooLarge, S_FILETOOLARGE); STATUS_PAIR(Loop, S_LOOP);
#undef STATUS_PAIR

static constexpr u64 key(u32 index) { return index == 1 ? 1 : 0x100000000ull + index; }
struct Script {
  u64 binding = key(2);
  u32 loads = 0, forgets = 0, calls = 0, pins[256]{};
  Status root_error = Status::Ok, load_error = Status::Ok;
  Status lookup_error = Status::Ok, stat_error = Status::Ok;
  static u32 index(u64 value) {
    u32 i = static_cast<u32>(value);
    assert(i > 0 && i < 256 && key(i) == value); return i;
  }
  static Status root(void* p, u64& out) {
    auto& s = *static_cast<Script*>(p); ++s.calls;
    if (s.root_error != Status::Ok) { return s.root_error; }
    out = 1; return Status::Ok;
  }
  static Status metadata(void* p, u64 value, BackendStat& out) {
    auto& s = *static_cast<Script*>(p); ++s.calls;
    if (s.stat_error != Status::Ok) { return s.stat_error; }
    out = {value == 1 ? NodeKind::Directory : NodeKind::Regular,
           0x200000017ull, 123, 456, 0, 2, 7, 8, 9};
    return Status::Ok;
  }
  static Status load(void* p, u64 value, BackendStat& out) {
    auto& s = *static_cast<Script*>(p); ++s.loads;
    if (s.load_error != Status::Ok) { return s.load_error; }
    Status status = metadata(p, value, out);
    if (status == Status::Ok) { ++s.pins[index(value)]; }
    return status;
  }
  static void forget(void* p, u64 value) {
    auto& s = *static_cast<Script*>(p); ++s.forgets;
    assert(s.pins[index(value)]); --s.pins[index(value)];
  }
  static Status lookup(void* p, u64 directory, Name name, u64& out) {
    auto& s = *static_cast<Script*>(p); ++s.calls; assert(directory == 1);
    if (s.lookup_error != Status::Ok) { return s.lookup_error; }
    if (name.length == 1 && (name.bytes[0] == 'a' || name.bytes[0] == 'b')) {
      if (!s.binding) { return Status::NotFound; }
      out = s.binding; return Status::Ok;
    }
    u32 index = 0;
    for (u32 i = 0; i < name.length; ++i) {
      if (name.bytes[i] < '0' || name.bytes[i] > '9') { return Status::NotFound; }
      index = index * 10 + static_cast<u32>(name.bytes[i] - '0');
      if (index >= 256) { return Status::NotFound; }
    }
    if (index < 2) { return Status::NotFound; }
    out = key(index); return Status::Ok;
  }
};
static const BackendOps ops = {Script::root, Script::load, Script::forget,
                              Script::metadata, Script::lookup};
static Name name(const char* value) { return {value, static_cast<u32>(std::strlen(value))}; }
static void ok(Status status) { assert(status == Status::Ok); }
static NodeStat metadata(const NodeRef& ref) { NodeStat result{}; ok(stat(ref, result)); return result; }
struct Fixture {
  Script script;
  MountRef mount;
  NodeRef directory;
  explicit Fixture(bool readonly = false) {
    ok(register_backend(ops, &script, readonly, mount)); ok(root(mount, directory));
  }
  ~Fixture() {
    release(directory); ok(unregister_backend(mount));
    for (u32 pin : script.pins) { assert(pin == 0); }
    assert(allocations == 0);
  }
};

static void aliases() {
  Fixture f;
  // Per-open state belongs to callers; the inode has no cursor/name/rights.
  struct Open { NodeRef node; u64 position = 0; u32 rights = 1; } a, b;
  ok(lookup(f.directory, name("a"), a.node)); ok(lookup(f.directory, name("b"), b.node));
  const auto first = metadata(a.node), second = metadata(b.node);
  assert(first.identity == second.identity && first.instance == second.instance && first.change == second.change);
  assert(first.identity.object_key == key(2) && first.size > 0xffffffffull);
  assert(first.uid == 123 && first.gid == 456 && first.mode == 0);
  a.position = 0x100000001ull; a.rights = 2;
  assert(b.position == 0 && b.rights == 1 && f.script.loads == 2);
  ChangeTicket ticket;
  ok(prepare_change(a.node, ChangeKind::Content, ticket));
  finish_change(ticket, false);
  assert(metadata(b.node).change == first.change);
  ok(prepare_change(a.node, ChangeKind::Content, ticket));
  finish_change(ticket, true);
  assert(metadata(b.node).change > first.change);
  auto parent = metadata(f.directory);
  assert(parent.directory_change != parent.change);
  ok(prepare_change(f.directory, ChangeKind::Content, ticket)); finish_change(ticket, true);
  assert(metadata(f.directory).directory_change == parent.directory_change);
  ok(prepare_change(f.directory, ChangeKind::DirectoryEntries, ticket)); finish_change(ticket, true);
  assert(metadata(f.directory).directory_change > parent.directory_change);
  assert(operation_status(a.node, Operation::WriteAt) == Status::NotSupported);
  assert(operation_status(a.node, Operation::Publish) == Status::NotSupported);
  assert(operation_status(a.node, static_cast<Operation>(99)) == Status::Invalid);
  PathRef position, duplicate;
  ok(retain(f.mount, position.mount)); ok(retain(a.node, position.node));
  const u32 calls = f.script.calls, allocs = allocation_calls;
  ok(retain(position, duplicate)); release(duplicate); release(position);
  assert(calls == f.script.calls && allocs == allocation_calls);
  release(a.node); release(b.node);
  // The mount limit must not become a 128-node or 128-file limit.
  NodeRef many[160];
  for (u32 i = 0; i < 160; ++i) {
    char text[16]; std::snprintf(text, sizeof(text), "%u", i + 2);
    ok(lookup(f.directory, name(text), many[i]));
  }
  for (auto& ref : many) { release(ref); }
}
static void lifetime() {
  Fixture f;
  NodeRef a, held;
  ok(lookup(f.directory, name("a"), a)); const auto before = metadata(a);
  ok(retain(a, held));
  assert(unregister_backend(f.mount) == Status::Busy);
  const u32 calls = f.script.calls, allocs = allocation_calls;
  release(a); assert(f.script.pins[2] == 1);
  release(held); release(held);
  assert(f.script.pins[2] == 0 && calls == f.script.calls && allocs == allocation_calls);
  ok(lookup(f.directory, name("a"), a)); const auto after = metadata(a);
  assert(before.identity == after.identity && before.instance != after.instance && before.change != after.change);
  release(a);
  MountRef mount;
  ok(register_backend(ops, &f.script, false, mount)); const u64 first = mount_identity(mount);
  ok(unregister_backend(mount)); ok(register_backend(ops, &f.script, false, mount));
  assert(mount_identity(mount) > first && mount_identity(mount) != mount_identity(f.mount));
  ok(unregister_backend(mount));
}
static void failure() {
  Script script; MountRef mount;
  fail_allocation = 0;
  assert(register_backend(ops, &script, false, mount) == Status::NoMemory);
  assert(!mount.valid() && allocations == 0);
  fail_allocation = -1; script.root_error = Status::Io;
  assert(register_backend(ops, &script, false, mount) == Status::Io);
  assert(!mount.valid() && allocations == 0);
  script.root_error = Status::Ok;
  ok(register_backend(ops, &script, false, mount));
  NodeRef directory, a;
  for (Status failure : {Status::NoMemory, Status::Io, Status::Corrupt}) {
    script.load_error = failure;
    assert(root(mount, directory) == failure && allocations == 1 && !directory.valid());
  }
  script.load_error = Status::Ok; ok(root(mount, directory)); const u32 baseline = allocations;
  fail_allocation = 0;
  assert(lookup(directory, name("a"), a) == Status::NoMemory);
  assert(allocations == baseline && !a.valid() && script.pins[2] == 0);
  fail_allocation = -1; script.load_error = Status::Io;
  assert(lookup(directory, name("a"), a) == Status::Io && allocations == baseline);
  script.load_error = Status::Ok; ok(lookup(directory, name("a"), a));
  const auto before = metadata(a); NodeStat output = before;
  script.stat_error = Status::Io; assert(stat(a, output) == Status::Io);
  assert(output.identity == before.identity && output.change == before.change);
  script.stat_error = Status::Ok;
  release(a); release(directory); ok(unregister_backend(mount)); assert(allocations == 0);
  // Last-slot failure rolls back; a released mount slot is reusable, ID is not.
  MountRef mounts[MountCapacity], extra;
  for (auto& ref : mounts) { ok(register_backend(ops, &script, false, ref)); }
  assert(register_backend(ops, &script, false, extra) == Status::Limit && !extra.valid());
  const auto id = mount_identity(mounts[0]); ok(unregister_backend(mounts[0]));
  ok(register_backend(ops, &script, false, extra)); assert(mount_identity(extra) > id);
  ok(unregister_backend(extra));
  for (auto& ref : mounts) { if (ref.valid()) { ok(unregister_backend(ref)); } }
  assert(allocations == 0);
}
static void exhaustion() {
  Sequence small; u64 value = 77;
  ok(small.take(2, value, 3)); assert(value == 1);
  ok(small.take(1, value, 3)); assert(value == 3);
  assert(small.take(1, value, 3) == Status::Limit && small.last == 3 && value == 3);
  Sequence full; full.last = ~0ull - 1;
  assert(full.take(2, value) == Status::Limit && full.last == ~0ull - 1);
  ok(full.take(1, value)); assert(value == ~0ull);
  assert(full.take(1, value) == Status::Limit && full.last == ~0ull);
  ReferenceCount refs;
  ok(refs.retain(2)); ok(refs.retain(2));
  assert(refs.retain(2) == Status::Limit && refs.value == 2);
  Fixture f; NodeRef a, extra;
  ok(lookup(f.directory, name("a"), a)); Node* node = Access::get(a);
  node->refs.value = ~0u;
  assert(retain(a, extra) == Status::Limit && !extra.valid());
  assert(lookup(f.directory, name("b"), extra) == Status::Limit && !extra.valid());
  node->refs.value = 1;
  PathRef position, duplicate;
  ok(retain(f.mount, position.mount)); ok(retain(a, position.node));
  node->refs.value = ~0u;
  const u32 path_mount_refs = Access::get(f.mount)->refs.value;
  assert(retain(position, duplicate) == Status::Limit);
  assert(!duplicate.mount.valid() && !duplicate.node.valid());
  assert(Access::get(f.mount)->refs.value == path_mount_refs);
  node->refs.value = 2; release(position);
  Mount* mount = Access::get(f.mount); const u32 mount_refs = mount->refs.value;
  MountRef other;
  mount->refs.value = ~0u; assert(retain(f.mount, other) == Status::Limit && !other.valid());
  mount->refs.value = mount_refs;
  const u64 saved_mounts = registry.mounts.last, saved_instances = registry.instances.last;
  registry.mounts.last = ~0ull;
  assert(register_backend(ops, &f.script, false, other) == Status::Limit);
  registry.mounts.last = saved_mounts;
  registry.instances.last = ~0ull;
  const u32 baseline = allocations;
  assert(lookup(f.directory, name("3"), extra) == Status::Limit);
  assert(allocations == baseline && f.script.pins[3] == 0);
  registry.instances.last = saved_instances;
  const auto before = metadata(a), parent = metadata(f.directory);
  const u64 saved_changes = mount->changes.last;
  mount->changes.last = ~0ull - 1;
  ChangeTicket ticket;
  assert(prepare_change(f.directory, ChangeKind::DirectoryEntries, ticket) == Status::Limit);
  assert(metadata(f.directory).directory_change == parent.directory_change);
  ok(prepare_change(a, ChangeKind::Content, ticket)); finish_change(ticket, true);
  assert(metadata(a).change == ~0ull);
  assert(prepare_change(a, ChangeKind::Content, ticket) == Status::Limit);
  assert(lookup(f.directory, name("3"), extra) == Status::Limit && allocations == baseline);
  assert(metadata(a).instance == before.instance);
  mount->changes.last = saved_changes; release(a);
}
static void observation() {
  Fixture f; NodeRef file;
  ok(lookup(f.directory, name("a"), file)); const auto before = metadata(file);
  Observation stage;
  assert(observe(f.directory, name("a"), Expectation::Present, &f.directory,
                 metadata(f.directory).change, stage) == Status::IsDirectory);
  ok(observe(f.directory, name("a"), Expectation::Present, &file, before.change, stage));
  release(file); assert(f.script.pins[2] == 1);
  ok(check_observation(stage)); // Actual publish dispatch is added in range I/O.
  const u32 calls = f.script.calls, allocs = allocation_calls;
  release(stage); release(stage);
  assert(f.script.pins[2] == 0 && f.script.calls == calls && allocation_calls == allocs);
  assert(check_observation(stage) == Status::BadHandle);
  f.script.binding = 0;
  ok(observe(f.directory, name("a"), Expectation::Absent, nullptr, 0, stage));
  ok(check_observation(stage)); f.script.binding = key(3);
  assert(check_observation(stage) == Status::Changed); release(stage);
  assert(observe(f.directory, name("a"), Expectation::Absent, nullptr, 0, stage) == Status::Changed);
}
static void guard_change() {
  Fixture f; NodeRef file;
  ok(lookup(f.directory, name("a"), file)); auto original = metadata(file);
  Observation stage;
  ok(observe(f.directory, name("a"), Expectation::Present, &file, original.change, stage));
  ChangeTicket change;
  ok(prepare_change(file, ChangeKind::Content, change)); finish_change(change, true);
  assert(check_observation(stage) == Status::Changed); release(stage);
  original = metadata(file);
  for (u32 mode = 0; mode < 2; ++mode) {
    ok(observe(f.directory, name("a"), Expectation::Present, &file, original.change, stage));
    f.script.binding = mode ? 0 : key(3);
    assert(check_observation(stage) == Status::Changed);
    if (mode) { f.script.binding = key(4); assert(check_observation(stage) == Status::Changed); }
    release(stage); f.script.binding = key(2);
  }
  f.script.lookup_error = Status::Io;
  assert(observe(f.directory, name("a"), Expectation::Present, &file, original.change, stage) == Status::Io);
  f.script.lookup_error = Status::Ok;
  ok(observe(f.directory, name("a"), Expectation::Present, &file, original.change, stage));
  f.script.lookup_error = Status::Corrupt;
  assert(check_observation(stage) == Status::Corrupt);
  f.script.lookup_error = Status::Ok; release(stage);
  // Parent retain failure after lookup must not leak the temporary target.
  auto* node = Access::get(file);
  auto* parent = Access::get(f.directory); u32 refs = parent->refs.value;
  parent->refs.value = ~0u;
  assert(observe(f.directory, name("a"), Expectation::Present, &file, original.change, stage) == Status::Limit);
  assert(node->refs.value == 1); parent->refs.value = refs;
  release(file);
  assert(observe(f.directory, name("a"), Expectation::Present, &file, original.change, stage) == Status::BadHandle);
  ok(lookup(f.directory, name("a"), file));
  assert(observe(f.directory, name("a"), Expectation::Present, &file, original.change, stage) == Status::Changed);
  release(file);
  // Missing callbacks remain unsupported; readonly wins before dispatch.
  release(f.directory); ok(unregister_backend(f.mount));
  ok(register_backend(ops, &f.script, true, f.mount)); ok(root(f.mount, f.directory));
  const u32 calls = f.script.calls;
  assert(operation_status(f.directory, Operation::Stage) == Status::ReadOnly);
  assert(operation_status(f.directory, Operation::WriteAt) == Status::ReadOnly);
  assert(observe(f.directory, name("a"), Expectation::Absent, nullptr, 0, stage) == Status::ReadOnly);
  assert(f.script.calls == calls);
}
int main() {
  aliases(); std::puts("PASS vfs.reference.aliases");
  lifetime(); std::puts("PASS vfs.reference.lifetime");
  failure(); std::puts("PASS vfs.reference.failure");
  exhaustion(); std::puts("PASS vfs.reference.exhaustion");
  observation(); std::puts("PASS vfs.reference.observation");
  guard_change(); std::puts("PASS vfs.reference.guard-change");
  assert(allocations == 0);
}
