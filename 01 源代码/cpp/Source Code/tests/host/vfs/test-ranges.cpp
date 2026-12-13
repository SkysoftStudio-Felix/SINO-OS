#include "range-support.h"
static Name name(const char* text) { return {text, (u32)std::strlen(text)}; }
static void target(const char* text, ParentPath& out) {
  OK(resolve_parent(ResolveMode::KernelAbsolute, nullptr, {text, (u32)std::strlen(text)}, out));
}
static void open(const char* text, NodeRef& out) {
  PathRef path;
  OK(resolve(ResolveMode::KernelAbsolute, nullptr, {text, (u32)std::strlen(text)}, path));
  OK(retain(path.node, out)); release(path);
}
static NodeStat metadata(const NodeRef& ref) { NodeStat out{}; OK(stat(ref, out)); return out; }
static StageInfo info(const Stage& stage) { StageInfo out{}; OK(stage_info(stage, out)); return out; }
static void content(const NodeRef& file, const char* text, u64 offset = 0) {
  char buffer[64]{}; const u32 count = (u32)std::strlen(text); assert(count <= sizeof(buffer));
  IO(read_at(file, offset, buffer, count), Status::Ok, count); assert(std::memcmp(buffer, text, count) == 0);
}
static void large_offset() {
  Fixture f; auto& s = f.backend.script;
  const u64 value = s.add(1, "big"); s.inode(value).attrs.size = 0x200000064ull;
  const u64 offset = 0x100000005ull;
  for (u32 i = 0; i < 5; ++i) { s.inode(value).data[offset + i] = (u8)"hello"[i]; }
  NodeRef file; open("/big", file); const auto before = metadata(file);
  const u32 allocations_before = allocation_calls;
  content(file, "hello", offset); assert(s.last_offset == offset && s.last_bytes == 5);
  assert(allocation_calls == allocations_before && s.inode(value).data.size() == 5);
  IO(write_at(file, offset + 32, "X", 1), Status::Ok, 1);
  assert(metadata(file).identity == before.identity && metadata(file).change > before.change);
  char hole[4] = {1, 1, 1, 1}; IO(read_at(file, offset + 8, hole, 4), Status::Ok, 4);
  for (char byte : hole) { assert(byte == 0); }
  OK(truncate(file, 0x200000001ull)); assert(metadata(file).size == 0x200000001ull);
  IO(append(file, "!", 1), Status::Ok, 1); assert(s.last_offset == 0x200000001ull);
  assert(metadata(file).size == 0x200000002ull && s.inode(value).data.size() == 7);
  release(file);
}
static void bounds() {
  Fixture f; auto& s = f.backend.script;
  u64 value = s.add(1, "file", NodeKind::Regular, "0123456789"); NodeRef file; open("/file", file);
  char buffer[8]; std::memset(buffer, '?', sizeof(buffer));
  const u32 reads = s.reads, stats = s.stats, writes = s.writes;
  IO(read_at(file, ~0ull, nullptr, 0), Status::Ok, 0);
  IO(write_at(file, ~0ull, nullptr, 0), Status::Ok, 0); IO(append(file, nullptr, 0), Status::Ok, 0);
  assert(s.reads == reads && s.writes == writes && s.stats == stats);
  IO(read_at(file, ~0ull, buffer, 1), Status::FileTooLarge, 0);
  IO(write_at(file, ~0ull, buffer, 1), Status::FileTooLarge, 0);
  IO(read_at(file, 0, buffer, IoMax + 1), Status::Limit, 0);
  IO(write_at(file, 0, buffer, IoMax + 1), Status::Limit, 0);
  IO(read_at(file, 0, nullptr, 1), Status::Invalid, 0); IO(write_at(file, 0, nullptr, 1), Status::Invalid, 0);
  assert(s.reads == reads && s.writes == writes && s.stats == stats);
  IO(read_at(file, 10, buffer, 8), Status::Ok, 0); IO(read_at(file, 100, buffer, 8), Status::Ok, 0);
  assert(s.reads == reads);
  IO(read_at(file, 8, buffer, 8), Status::Ok, 2); assert(buffer[0] == '8' && buffer[1] == '9' && buffer[2] == '?');
  IO(read_at(f.root.node, 0, buffer, 1), Status::IsDirectory, 0);
  OK(truncate(file, ~0ull)); const u32 previous_writes = s.writes;
  IO(append(file, "x", 1), Status::FileTooLarge, 0); assert(s.writes == previous_writes);
  std::vector<u8> maximum(IoMax);
  s.inode(value).attrs.size = IoMax + 1; IO(read_at(file, 0, maximum.data(), IoMax), Status::Ok, IoMax);
  assert(s.last_bytes == IoMax); release(file);
}
static void errors() {
  Fixture f; auto& s = f.backend.script; s.add(1, "file", NodeKind::Regular, "ABCDEFGH");
  NodeRef file; open("/file", file); char buffer[8]{};
  s.short_read = 3; IO(read_at(file, 0, buffer, 8), Status::Ok, 3); assert(std::memcmp(buffer, "ABC", 3) == 0);
  s.short_read = ~0u; s.read_error = Status::Io; IO(read_at(file, 0, buffer, 8), Status::Io, 0);
  assert((u8)buffer[0] == 0xee); s.read_error = Status::Ok;
  s.overread = true; IO(read_at(file, 0, buffer, 8), Status::Corrupt, 0); s.overread = false;
  u64 change = metadata(file).change;
  s.write_error = Status::Io; IO(write_at(file, 0, "xyzz", 4), Status::Io, 0); assert(metadata(file).change == change);
  s.short_write = 2; IO(write_at(file, 0, "xyzz", 4), Status::Io, 2);
  assert(metadata(file).change > change); change = metadata(file).change;
  s.short_write = ~0u; s.write_error = Status::Ok; content(file, "xyCDEFGH");
  s.metadata_only = true; IO(write_at(file, 0, "q", 1), Status::Io, 0);
  assert(metadata(file).change > change); s.metadata_only = false; change = metadata(file).change;
  s.overwrite = true; IO(write_at(file, 0, "q", 1), Status::Corrupt, 0);
  assert(metadata(file).change > change); s.overwrite = false; change = metadata(file).change;
  s.truncate_error = Status::Io; EXPECT(truncate(file, 4), Status::Io);
  assert(metadata(file).change == change && metadata(file).size == 8);
  s.truncate_after = true; EXPECT(truncate(file, 4), Status::Io);
  assert(metadata(file).change > change && metadata(file).size == 4);
  s.truncate_error = Status::Ok; s.max_size = 12; change = metadata(file).change;
  EXPECT(truncate(file, 13), Status::FileTooLarge); assert(metadata(file).change == change);
  f.backend.ops.read_at = nullptr; IO(read_at(file, 0, buffer, 1), Status::NotSupported, 0);
  f.backend.ops.read_at = Script::read;
  Mount* mount = Access::get(f.backend.mount); const u64 saved = mount->changes.last;
  mount->changes.last = ~0ull; const u32 writes = s.writes;
  IO(write_at(file, 0, "x", 1), Status::Limit, 0); assert(s.writes == writes);
  mount->changes.last = saved; release(file);
}
static void mutations() {
  {
    Fixture f; auto& s = f.backend.script;
    s.add(1, "old", NodeKind::Regular, "OLD"); s.add(1, "exists");
    const u64 tree = s.add(1, "tree", NodeKind::Directory), kid = s.add(tree, "kid", NodeKind::Directory);
    s.add(kid, "f", NodeKind::Regular, "K"); s.add(1, "dest", NodeKind::Directory);
    ParentPath to, from; target("/created", to); NodeReservation reservation; NodeRef created;
    EXPECT(create(to, NodeKind::Regular, reservation, created), Status::Invalid); assert(s.creates == 0);
    fail_allocation = 0; EXPECT(reserve_node(f.root.node, NodeKind::Regular, reservation), Status::NoMemory);
    fail_allocation = -1; OK(reserve_node(f.root.node, NodeKind::Regular, reservation));
    const u32 calls = allocation_calls, loads = s.loads;
    fail_allocation = 0; OK(create(to, NodeKind::Regular, reservation, created)); fail_allocation = -1;
    assert(allocation_calls == calls && s.loads == loads && metadata(created).size == 0);
    fail_allocation = 0; OK(truncate(created, 7)); fail_allocation = -1;
    OK(reserve_node(f.root.node, NodeKind::Regular, reservation));
    EXPECT(create(to, NodeKind::Regular, reservation, created), Status::Invalid);
    release(created); EXPECT(create(to, NodeKind::Regular, reservation, created), Status::Exists);
    release(reservation); release(to);
    target("/old", from); target("/exists", to); EXPECT(rename(from, to), Status::Exists); assert(s.renames == 0);
    release(to); target("/renamed", to); OK(rename(from, to)); release(from); release(to);
    NodeRef file; open("/renamed", file); content(file, "OLD"); release(file);
    PathRef grant; OK(resolve(ResolveMode::KernelAbsolute, nullptr, {"/tree/kid", 9}, grant));
    target("/tree", from); target("/dest/moved", to); OK(rename(from, to)); release(from); release(to);
    PathRef result; EXPECT(resolve(ResolveMode::Beneath, &grant, {"../..", 5}, result), Status::Denied);
    OK(resolve(ResolveMode::Beneath, &grant, {"f", 1}, result)); release(result);
    target("/dest/moved", from); target("/dest/moved/kid/new", to);
    EXPECT(rename(from, to), Status::Invalid); release(to);
    EXPECT(remove(from, NodeKind::Directory), Status::NotEmpty);
    NodeRef direct; open("/dest/moved", direct); EXPECT(remove(from, NodeKind::Directory), Status::Busy);
    release(direct); release(from); release(grant);
    const u64 covered = s.add(1, "vol", NodeKind::Directory); (void)covered;
    OK(resolve(ResolveMode::KernelAbsolute, nullptr, {"/vol", 4}, result)); Backend child;
    OK(attach_mount(child.mount, result)); release(result);
    target("/renamed", from); target("/vol/new", to); EXPECT(rename(from, to), Status::CrossDevice);
    release(from); release(to); target("/vol", from); EXPECT(remove(from, NodeKind::Directory), Status::Busy); release(from);
    target("/uncertain", to); OK(reserve_node(f.root.node, NodeKind::Regular, reservation));
    const u64 prior = metadata(f.root.node).directory_change; s.create_after = Status::Io;
    EXPECT(create(to, NodeKind::Regular, reservation, created), Status::Io); assert(!created.valid());
    assert(metadata(f.root.node).directory_change > prior); s.create_after = Status::Ok;
    open("/uncertain", file); release(file); release(to);
  }
  {
    Fixture f(true); auto& s = f.backend.script; s.add(1, "file");
    NodeRef file; open("/file", file); ParentPath target_path; target("/file", target_path);
    IO(write_at(file, 0, "x", 1), Status::ReadOnly, 0); EXPECT(truncate(file, 1), Status::ReadOnly);
    EXPECT(remove(target_path, NodeKind::Regular), Status::ReadOnly);
    Stage stage; EXPECT(vfs::stage(target_path, Expectation::Present, &file, metadata(file).change, stage), Status::ReadOnly);
    assert(!s.writes && !s.truncates && !s.removes && !s.stages); release(file); release(target_path);
  }
  {
    Fixture f; ParentPath to; target("/file", to); NodeReservation reservation; NodeRef out;
    OK(reserve_node(f.root.node, NodeKind::Regular, reservation)); f.backend.ops.create = nullptr;
    EXPECT(create(to, NodeKind::Regular, reservation, out), Status::NotSupported);
    assert(!f.backend.script.creates); release(reservation); release(to);
  }
}
static void publish_identity() {
  Fixture f; auto& s = f.backend.script;
  const u64 old_key = s.add(1, "target", NodeKind::Regular, "OLD"); s.alias(1, "alias", old_key);
  s.inode(old_key).attrs.uid = 123; s.inode(old_key).attrs.gid = 456; s.inode(old_key).attrs.mode = 0;
  NodeRef old, alias; open("/target", old); open("/alias", alias); const auto original = metadata(old);
  ParentPath path; target("/target", path); Stage save;
  s.deny_after_stage = true;
  OK(vfs::stage(path, Expectation::Present, &old, original.change, save)); fail_allocation = -1; s.deny_after_stage = false;
  const auto private_info = info(save); auto attrs = s.inode(private_info.identity.object_key).attrs;
  assert(attrs.uid == 123 && attrs.gid == 456 && attrs.mode == 0 && s.observed_key == old_key);
  release(old); IO(write_at(save, 0, "NEW", 3), Status::Ok, 3); content(alias, "OLD");
  assert(metadata(alias).change == original.change);
  s.deny_after_publish = true; OK(publish(save)); fail_allocation = -1; s.deny_after_publish = false;
  NodeRef current; open("/target", current); content(current, "NEW"); content(alias, "OLD");
  assert(metadata(current).identity == private_info.identity && metadata(current).identity != original.identity);
  assert(metadata(alias).identity == original.identity && s.inode(old_key).attrs.links == 1);
  IO(write_at(save, 0, "x", 1), Status::Busy, 0); char byte;
  IO(read_at(save, 0, &byte, 1), Status::Busy, 0);
  const u32 publications = s.publications; OK(publish(save)); assert(s.publications == publications);
  f.backend.ops.commit = nullptr; EXPECT(commit(save), Status::NotSupported); f.backend.ops.commit = Script::commit;
  s.commit_error = Status::Io; EXPECT(commit(save), Status::Io); assert(!info(save).durable && info(save).published);
  s.commit_error = Status::Ok; OK(commit(save)); const u32 commits = s.commits;
  OK(commit(save)); assert(s.commits == commits && info(save).durable);
  const auto before = metadata(current);
  IO(write_at(current, 0, "M", 1), Status::Ok, 1); IO(append(current, "!", 1), Status::Ok, 1);
  assert(metadata(current).identity == before.identity && metadata(current).change > before.change);
  content(current, "MEW!"); content(alias, "OLD"); EXPECT(commit(save), Status::Changed); EXPECT(publish(save), Status::Changed);
  assert(info(save).durable && s.commits == commits); release(save); release(current); release(alias); release(path);
  target("/absent", path); Stage absent;
  OK(vfs::stage(path, Expectation::Absent, nullptr, 0, absent)); EXPECT(commit(absent), Status::Again);
  attrs = s.inode(info(absent).identity.object_key).attrs; assert(!attrs.uid && !attrs.gid && attrs.mode == 0644);
  s.publish_after = Status::Io; EXPECT(publish(absent), Status::Io); assert(info(absent).published && !info(absent).durable);
  s.publish_after = Status::Ok; OK(commit(absent)); release(absent); release(path);
  target("/discard", path); OK(vfs::stage(path, Expectation::Absent, nullptr, 0, absent));
  const u64 discarded = info(absent).identity.object_key; const u32 reads = s.reads, writes = s.writes;
  release(absent); release(absent); assert(s.inode(discarded).pending && s.reads == reads && s.writes == writes);
  NodeRef missing; EXPECT(lookup(f.root.node, name("discard"), missing), Status::NotFound); release(path);
  open("/target", old); s.inode(metadata(old).identity.object_key).extended = true; target("/target", path);
  EXPECT(vfs::stage(path, Expectation::Present, &old, metadata(old).change, absent), Status::NotSupported);
  release(old); release(path);
}
static void publish_open_target() {
  Fixture f; auto& s = f.backend.script;
  const u64 old_key = s.add(1, "target", NodeKind::Regular, "OLD");
  NodeRef reader, observed; open("/target", reader); open("/target", observed);
  ParentPath path; target("/target", path); Stage save;
  OK(vfs::stage(path, Expectation::Present, &observed, metadata(observed).change, save)); release(observed);
  IO(write_at(save, 0, "NEW", 3), Status::Ok, 3); OK(publish(save)); content(reader, "OLD");
  assert(!s.inode(old_key).attrs.links && s.inode(old_key).pins && !s.inode(old_key).pending);
  const u32 calls = allocation_calls, reads = s.reads, writes = s.writes, cleaned = s.cleaned;
  release(reader);
  assert(allocation_calls == calls && s.reads == reads && s.writes == writes && s.cleaned == cleaned);
  assert(s.inode(old_key).pending); s.drain(); assert(s.nodes[(u32)old_key - 1].reclaimed);
  release(save); open("/target", observed); const u64 change = metadata(observed).change;
  release(observed); EXPECT(vfs::stage(path, Expectation::Present, &observed, change, save), Status::BadHandle);
  open("/target", observed);
  OK(vfs::stage(path, Expectation::Present, &observed, metadata(observed).change, save));
  IO(write_at(observed, 0, "x", 1), Status::Ok, 1); const u32 publications = s.publications;
  EXPECT(publish(save), Status::Changed); assert(s.publications == publications && !info(save).published); release(save);
  Stage other;
  OK(vfs::stage(path, Expectation::Present, &observed, metadata(observed).change, save));
  OK(vfs::stage(path, Expectation::Present, &observed, metadata(observed).change, other));
  IO(write_at(other, 0, "B", 1), Status::Ok, 1); OK(publish(other));
  EXPECT(publish(save), Status::Changed); release(save); release(other); release(observed);
  open("/target", observed);
  OK(vfs::stage(path, Expectation::Present, &observed, metadata(observed).change, save));
  OK(remove(path, NodeKind::Regular)); NodeReservation reservation; NodeRef replacement;
  OK(reserve_node(f.root.node, NodeKind::Regular, reservation)); OK(create(path, NodeKind::Regular, reservation, replacement));
  assert(metadata(replacement).identity != metadata(observed).identity); EXPECT(publish(save), Status::Changed);
  release(save); release(observed); release(replacement);
  open("/target", observed); OK(vfs::stage(path, Expectation::Present, &observed, metadata(observed).change, save));
  f.backend.ops.publish = nullptr; EXPECT(publish(save), Status::NotSupported); f.backend.ops.publish = Script::publish;
  s.publish_before = Status::Io; EXPECT(publish(save), Status::Io); assert(!info(save).published);
  s.publish_before = Status::Ok; OK(publish(save)); release(save); release(observed); release(path);
  target("/race", path); OK(vfs::stage(path, Expectation::Absent, nullptr, 0, save));
  OK(reserve_node(f.root.node, NodeKind::Regular, reservation)); OK(create(path, NodeKind::Regular, reservation, replacement));
  release(replacement); const u32 before = s.publications;
  fail_allocation = 0; EXPECT(publish(save), Status::NoMemory); fail_allocation = -1;
  assert(s.publications == before && !info(save).published); EXPECT(publish(save), Status::Changed);
  release(save); release(path);
}
int main() {
  large_offset(); assert(!allocations); std::puts("PASS vfs.range.large-offset");
  bounds(); assert(!allocations); std::puts("PASS vfs.range.bounds");
  errors(); assert(!allocations); std::puts("PASS vfs.range.errors");
  mutations(); assert(!allocations); std::puts("PASS vfs.range.mutations");
  publish_identity(); assert(!allocations); std::puts("PASS vfs.range.publish-identity");
  publish_open_target(); assert(!allocations); std::puts("PASS vfs.range.publish-open-target");
  assert(!registry.namespace_root);
}
