#include "request-support.h"
// This codec is deliberately not the future ABI. Only normalized requests and
// a small output stamp are used; every business operation runs production code.
struct Encoded {
  u32 magic, status, handle, bytes;
  u64 cursor, key, change;
  u32 published, durable;
};
static_assert(sizeof(RequestSpec) <= RequestHeaderMax && sizeof(Encoded) <= sizeof(RequestSpec));
struct Slot {
  bool active = false, reserved = false;
  u32 handle = 0, rights = 0, leases = 0;
  BindingKind kind = BindingKind::File;
  NodeRef file;
  DirectoryAuthority directory;
  Stage staging;
};
struct Fixture {
  static constexpr u32 Header = 256, Path = 1024, Second = 2048, Data = 4096, Output = 8192;
  Script script;
  BackendOps ops = operations();
  MountRef mount;
  Slot slots[12];
  std::vector<u8> memory = std::vector<u8>(16384, 0xa5);
  RequestInput input{RequestKind::Read, 258, {Header, sizeof(RequestSpec)}, {}};
  RequestSpec spec;
  RequestAdapter adapter{this, prepare, copy_path, decode, encode, acquire, drop, reserve, cancel, publish};
  u32 next_handle = 257, prep_calls = 0, fail_segment = 0, acquire_calls = 0, reserve_calls = 0;
  u32 active_leases = 0, active_reservations = 0, output_calls = 0, baseline_calls = 0;
  bool reserve_failure = false, decode_nomem = false, metadata_failure = false;
  Status prep_failure = Status::NoMemory;
  u64 work, file;
  Fixture() {
    work = script.add(1, "work", NodeKind::Directory);
    file = script.add(work, "file", NodeKind::Regular, "original");
    script.add(work, "source", NodeKind::Regular, "source"); script.add(work, "empty", NodeKind::Directory);
    OK(register_backend(ops, &script, false, mount)); OK(attach_root(mount));
    PathRef root; OK(resolve(ResolveMode::KernelAbsolute, nullptr, view("/work"), root));
    auto& d = slots[0]; d.active = true; d.handle = next_handle++; d.kind = BindingKind::Directory; d.rights = FS_RIGHTS;
    OK(bind_directory_authority(root, FS_RIGHTS, d.directory)); release(root);
    auto& f = slots[1]; f.active = true; f.handle = next_handle++; f.kind = BindingKind::File; f.rights = FS_READ | FS_WRITE;
    OK(resolve(ResolveMode::KernelAbsolute, nullptr, view("/work/file"), root));
    Access::set(f.file, Access::get(root.node)); Access::set<Node>(root.node, nullptr); release(root);
    text(Path, "file"); text(Second, "renamed"); std::memcpy(&memory[Data], "DATA", 4);
  }
  ~Fixture() {
    forbid_allocation = fail_allocation = false; script.allowed = true;
    assert(!active_leases && !active_reservations);
    for (auto& slot : slots) { assert(!slot.leases && !slot.reserved); release(slot.file); release(slot.directory); release(slot.staging); }
    OK(detach_mount(mount)); OK(unregister_backend(mount));
    for (const auto& n : script.nodes) { assert(!n.pins); }
  }
  void text(u32 address, const char* s) { std::memcpy(&memory[address], s, std::strlen(s) + 1); }
  Slot& stage_slot(bool published = false) {
    auto& slot = slots[2]; assert(!slot.active); slot.active = true; slot.kind = BindingKind::Stage;
    slot.handle = next_handle++; slot.rights = FS_READ | FS_WRITE | FS_COMMIT;
    AuthorityContext context; OK(authority_context(slots[0].directory, FS_RIGHTS, context)); ParentPath target;
    OK(authority_parent(context, view("staged"), Operation::Stage, target));
    OK(vfs::stage(target, Expectation::Absent, nullptr, 0, slot.staging)); release(target);
    auto r = write_at(slot.staging, 0, "private", 7); OK(r.status);
    if (published) { OK(vfs::publish(slot.staging)); } return slot;
  }
  RequestOutcome run() {
    assert(!active_leases && !active_reservations); prep_calls = acquire_calls = reserve_calls = output_calls = 0;
    std::memcpy(&memory[Header], &spec, sizeof(spec)); baseline_calls = script.calls; script.allowed = false;
    RequestOutcome out = execute_request(input, adapter);
    forbid_allocation = false; script.allowed = true;
    assert(!active_leases && !active_reservations); return out;
  }
  static Fixture& self(void* p) { return *static_cast<Fixture*>(p); }
  Status segment() {
    assert(!script.allowed && !active_leases && !active_reservations && script.calls == baseline_calls);
    ++prep_calls; return prep_calls == fail_segment ? prep_failure : Status::Ok;
  }
  static Status prepare(void* p, UserRegion r, UserAccess access, void*& out) {
    auto& f = self(p); Status status = f.segment(); if (status != Status::Ok) { return status; }
    if ((u64)r.address + r.bytes > f.memory.size()) { return Status::Invalid; }
    if (r.address == Header) {
      bool inout = f.input.kind == RequestKind::DirectoryRead || f.input.kind == RequestKind::Stat ||
          f.input.kind == RequestKind::Publish || f.input.kind == RequestKind::Commit;
      assert(access == (inout ? UserAccess::ReadWrite : UserAccess::Read));
    } else if (r.address == Data) { assert(access == (f.input.kind == RequestKind::Write ? UserAccess::Read : UserAccess::Write)); }
    else { assert(access == UserAccess::Write); }
    out = &f.memory[r.address]; return Status::Ok;
  }
  static Status copy_path(void* p, u32 address, char* out, u32 cap, u32& length) {
    auto& f = self(p); Status status = f.segment(); if (status != Status::Ok) { return status; }
    for (u32 i = 0; i < cap; ++i) {
      if ((u64)address + i >= f.memory.size()) { return Status::Invalid; }
      out[i] = (char)f.memory[address + i]; if (!out[i]) { length = i; return Status::Ok; }
    }
    return Status::NameTooLong;
  }
  static Status decode(void* p, const RequestInput& input, const void* header, RequestSpec& out) {
    auto& f = self(p); assert(!f.script.allowed);
    if (f.decode_nomem) { return Status::NoMemory; }
    if (input.header.bytes != sizeof(RequestSpec)) { return Status::Invalid; }
    std::memcpy(&out, header, sizeof(out)); return Status::Ok;
  }
  static void encode(void* p, RequestKind, const RequestOutcome& result, void* out, u32 bytes) {
    auto& f = self(p); assert(f.script.allowed && bytes >= sizeof(Encoded)); ++f.output_calls;
    Encoded encoded{0x1234abcd, (u32)result.status, result.opened_handle, result.bytes,
      result.directory.cursor, result.publication.identity.object_key, result.publication.published_change,
      result.publication.published ? 1u : 0u, result.publication.durable ? 1u : 0u};
    std::memcpy(out, &encoded, sizeof(encoded));
  }
  static Status acquire(void* p, u32 handle, RequestBinding& out) {
    auto& f = self(p); f.script.allowed = true; ++f.acquire_calls;
    for (auto& slot : f.slots) {
      if (slot.active && slot.handle == handle) {
        ++slot.leases; ++f.active_leases;
        out = {slot.kind, slot.rights, &slot.directory, &slot.file, &slot.staging, &slot}; return Status::Ok;
      }
    }
    return Status::BadHandle;
  }
  static void drop(void* p, RequestBinding& binding) {
    auto& f = self(p); auto& slot = *static_cast<Slot*>(binding.lease);
    assert(slot.leases && f.active_leases); --slot.leases; --f.active_leases; binding = {};
  }
  static Status reserve(void* p, BindingKind kind, u32 rights, ReservedOpen& out) {
    auto& f = self(p); ++f.reserve_calls;
    assert(f.script.allowed && f.script.calls == f.baseline_calls); // Before even lookup.
    if (f.reserve_failure) { return Status::NoMemory; }
    for (auto& slot : f.slots) {
      if (!slot.active && !slot.reserved) {
        slot.reserved = true; ++f.active_reservations; slot.kind = kind; slot.rights = rights; slot.handle = f.next_handle++;
        out = {&slot, slot.handle, &slot.file, &slot.directory, &slot.staging};
        if (f.metadata_failure) { fail_allocation = true; } // Fail the real walker allocation, after preparation.
        return Status::Ok;
      }
    }
    return Status::Limit;
  }
  static void cancel(void* p, ReservedOpen& r) {
    auto& f = self(p); auto& slot = *static_cast<Slot*>(r.token); assert(slot.reserved);
    release(slot.file); release(slot.directory); release(slot.staging); slot.reserved = false;
    --f.active_reservations; r = {};
  }
  static void publish(void* p, ReservedOpen& r) {
    auto& f = self(p); auto& slot = *static_cast<Slot*>(r.token); assert(slot.reserved && !slot.active);
    slot.active = true; slot.reserved = false; --f.active_reservations; r = {};
  }
};
enum class Scenario {
  Open, Create, Mkdir, Truncate, Read, Write, Append, StageRead, StageWrite,
  StatFile, StatDirectory, StatStage, Directory, DirectoryInOut, Remove, Rmdir, Rename, StageAbsent, StagePresent, Publish, Commit
};
static const Scenario scenarios[] = {Scenario::Open, Scenario::Create, Scenario::Mkdir, Scenario::Truncate,
  Scenario::Read, Scenario::Write, Scenario::Append, Scenario::StageRead, Scenario::StageWrite,
  Scenario::StatFile, Scenario::StatDirectory, Scenario::StatStage, Scenario::Directory, Scenario::DirectoryInOut,
  Scenario::Remove, Scenario::Rmdir, Scenario::Rename, Scenario::StageAbsent, Scenario::StagePresent, Scenario::Publish, Scenario::Commit};
static void configure(Fixture& f, Scenario scenario) {
  f.spec.output = {Fixture::Output, sizeof(Encoded)};
  switch (scenario) {
    case Scenario::Open: case Scenario::Create: case Scenario::Mkdir: case Scenario::Truncate:
      f.input.kind = RequestKind::Open; f.input.handle = 257; f.spec.path = Fixture::Path; f.spec.rights = FS_READ | FS_WRITE;
      if (scenario == Scenario::Create || scenario == Scenario::Mkdir) {
        f.text(Fixture::Path, "new"); f.spec.flags = flags(RequestFlag::Create);
      }
      if (scenario == Scenario::Mkdir) { f.spec.flags |= flags(RequestFlag::Directory); f.spec.rights = FS_LOOKUP | FS_ENUM; }
      if (scenario == Scenario::Truncate) { f.spec.flags = flags(RequestFlag::Truncate); } break;
    case Scenario::Read: case Scenario::Write: case Scenario::Append: case Scenario::StageRead: case Scenario::StageWrite:
      f.input.kind = scenario == Scenario::Read || scenario == Scenario::StageRead ? RequestKind::Read : RequestKind::Write;
      f.spec.data = {Fixture::Data, 4};
      if (scenario == Scenario::Append) { f.spec.flags = flags(RequestFlag::Append); }
      if (scenario == Scenario::StageRead || scenario == Scenario::StageWrite) { f.input.handle = f.stage_slot().handle; } break;
    case Scenario::StatFile: case Scenario::StatDirectory: case Scenario::StatStage:
      f.input.kind = RequestKind::Stat;
      if (scenario == Scenario::StatDirectory) { f.input.handle = 257; }
      if (scenario == Scenario::StatStage) { f.input.handle = f.stage_slot().handle; } break;
    case Scenario::Directory: case Scenario::DirectoryInOut:
      f.input.kind = RequestKind::DirectoryRead; f.input.handle = 257; f.spec.data = {Fixture::Data, 128};
      if (scenario == Scenario::DirectoryInOut) { f.spec.output = f.input.header; } break;
    case Scenario::Remove: case Scenario::Rmdir:
      f.input.kind = RequestKind::Remove; f.input.handle = 257; f.spec.path = Fixture::Path;
      if (scenario == Scenario::Rmdir) { f.text(Fixture::Path, "empty"); f.spec.flags = flags(RequestFlag::Directory); } break;
    case Scenario::Rename:
      f.input.kind = RequestKind::Rename; f.input.handle = 257; f.spec.second_handle = 257;
      f.spec.path = Fixture::Path; f.text(Fixture::Path, "source"); f.spec.second_path = Fixture::Second; break;
    case Scenario::StageAbsent: case Scenario::StagePresent:
      f.input.kind = RequestKind::Stage; f.input.handle = 257; f.spec.path = Fixture::Path;
      if (scenario == Scenario::StageAbsent) { f.text(Fixture::Path, "staged"); f.spec.flags = flags(RequestFlag::Absent); }
      else { NodeStat meta{}; OK(stat(f.slots[1].file, meta)); f.spec.observed_handle = 258; f.spec.expected_change = meta.change; } break;
    case Scenario::Publish: case Scenario::Commit:
      f.input.kind = scenario == Scenario::Publish ? RequestKind::Publish : RequestKind::Commit;
      f.input.handle = f.stage_slot(scenario == Scenario::Commit).handle; break;
  }
  f.script.guard_effect = true;
}
static void exactly_once(const Fixture& f, Scenario scenario) {
  const auto& s = f.script;
  if (scenario == Scenario::Create || scenario == Scenario::Mkdir) { assert(s.creates == 1); }
  if (scenario == Scenario::Truncate) { assert(s.truncates == 1); }
  if (scenario == Scenario::Write || scenario == Scenario::Append) { assert(s.writes == 1); }
  if (scenario == Scenario::Read || scenario == Scenario::StageRead) { assert(s.reads == 1); }
  if (scenario == Scenario::StageWrite) { assert(s.writes == 2); } // One fixture initialization write.
  if (scenario == Scenario::Remove || scenario == Scenario::Rmdir) { assert(s.removes == 1); }
  if (scenario == Scenario::Rename) { assert(s.renames == 1); }
  if (scenario == Scenario::StageAbsent || scenario == Scenario::StagePresent) { assert(s.stages == 1); }
  if (scenario == Scenario::Publish) { assert(s.publications == 1); }
  if (scenario == Scenario::Commit) { assert(s.commits == 1 && s.publications == 1); }
}
static void before_effects() {
  for (auto scenario : scenarios) {
    u32 segments;
    { Fixture f; configure(f, scenario); auto r = f.run(); OK(r.status); assert(r.retry == RetryPoint::None); segments = f.prep_calls; exactly_once(f, scenario); }
    for (u32 failure = 1; failure <= segments; ++failure) {
      Fixture f; configure(f, scenario); u32 base = f.script.calls, allocated = allocations;
      f.fail_segment = failure; auto r = f.run(); EXPECT(r.status, Status::NoMemory);
      assert(r.retry == RetryPoint::UserPreparation && !r.execution_started && f.script.calls == base);
      assert(f.prep_calls == failure && !f.acquire_calls && !f.reserve_calls && !f.output_calls && allocations == allocated);
      f.fail_segment = 0; r = f.run(); OK(r.status); assert(r.execution_started && r.retry == RetryPoint::None);
      assert(f.prep_calls == segments && f.output_calls == 1); exactly_once(f, scenario);
    }
  }
  { Fixture f; configure(f, Scenario::Create); fail_allocation = true; auto r = f.run(); fail_allocation = false;
    EXPECT(r.status, Status::NoMemory); assert(r.retry == RetryPoint::None && !f.acquire_calls && !f.script.creates); }
  for (auto scenario : {Scenario::Create, Scenario::Mkdir, Scenario::Truncate, Scenario::StageAbsent}) {
    Fixture f; configure(f, scenario); f.reserve_failure = true; u32 base = f.script.calls; auto r = f.run();
    EXPECT(r.status, Status::NoMemory); assert(r.retry == RetryPoint::None && r.execution_started && f.script.calls == base);
  }
  { Fixture f; configure(f, Scenario::Create); f.metadata_failure = true; u32 base = f.script.calls;
    auto r = f.run(); fail_allocation = false; EXPECT(r.status, Status::NoMemory);
    assert(r.retry == RetryPoint::None && r.execution_started && f.acquire_calls == 1 && f.reserve_calls == 1);
    assert(f.script.calls == base && !f.script.creates && !f.output_calls); }
  { Fixture f; configure(f, Scenario::Write); f.script.write_error = Status::NoMemory; auto r = f.run();
    EXPECT(r.status, Status::NoMemory); assert(r.retry == RetryPoint::None && f.script.writes == 1 && !f.output_calls); }
  { Fixture f; configure(f, Scenario::StageAbsent); f.script.stage_error = Status::NoMemory; auto r = f.run();
    EXPECT(r.status, Status::NoMemory); assert(r.retry == RetryPoint::None && f.script.stages == 1 && !f.output_calls); }
  { Fixture f; configure(f, Scenario::Read); f.decode_nomem = true; auto r = f.run();
    EXPECT(r.status, Status::NoMemory); assert(r.retry == RetryPoint::None && !f.acquire_calls); }
}
static void preparation_failure(Fixture& f) {
  f.fail_segment = 2; auto r = f.run(); EXPECT(r.status, Status::NoMemory);
  assert(r.retry == RetryPoint::UserPreparation && !f.acquire_calls); f.fail_segment = 0;
}
static void revalidate() {
  { Fixture f; configure(f, Scenario::Read); preparation_failure(f);
    f.slots[1].active = false; release(f.slots[1].file); u32 base = f.script.calls; auto r = f.run(); EXPECT(r.status, Status::BadHandle);
    assert(f.script.calls == base && !f.output_calls); }
  { Fixture f; configure(f, Scenario::Write); preparation_failure(f); f.slots[1].rights = FS_READ;
    u32 base = f.script.calls; auto r = f.run(); EXPECT(r.status, Status::BadHandle); assert(f.script.calls == base); }
  { Fixture f; configure(f, Scenario::Directory); preparation_failure(f); f.slots[0].rights = FS_LOOKUP;
    u32 base = f.script.calls; auto r = f.run(); EXPECT(r.status, Status::BadHandle); assert(f.script.calls == base); }
  { Fixture f; configure(f, Scenario::Rename); preparation_failure(f);
    f.spec.second_handle = 0xdead; u32 base = f.script.calls; auto r = f.run(); EXPECT(r.status, Status::BadHandle); assert(f.script.calls == base); }
  { Fixture f; configure(f, Scenario::Open); preparation_failure(f);
    f.text(Fixture::Path, "source"); f.spec.path = Fixture::Second; f.text(Fixture::Second, "source");
    auto r = f.run(); OK(r.status); Slot* opened = nullptr;
    for (auto& s : f.slots) { if (s.active && s.handle == r.opened_handle) { opened = &s; } }
    assert(opened && Access::get(opened->file)->key != f.file); }
  { Fixture f; configure(f, Scenario::StageAbsent); preparation_failure(f);
    f.script.add(f.work, "staged", NodeKind::Regular, "raced"); auto r = f.run(); EXPECT(r.status, Status::Changed);
    assert(!f.script.stages && !f.output_calls); }
  { Fixture f; configure(f, Scenario::StagePresent); preparation_failure(f);
    auto changed = write_at(f.slots[1].file, 0, "x", 1); OK(changed.status); forbid_allocation = false;
    auto r = f.run(); EXPECT(r.status, Status::Changed); assert(!f.script.stages && !f.output_calls); }
  { Fixture f; configure(f, Scenario::StagePresent); preparation_failure(f); f.slots[1].handle += 256;
    u32 base = f.script.calls; auto r = f.run(); EXPECT(r.status, Status::BadHandle); assert(f.script.calls == base); }
  { Fixture f; configure(f, Scenario::StageAbsent); preparation_failure(f); f.slots[0].rights &= ~FS_CREATE;
    u32 base = f.script.calls; auto r = f.run(); EXPECT(r.status, Status::BadHandle); assert(f.script.calls == base); }
  { Fixture f; configure(f, Scenario::Publish); preparation_failure(f); f.slots[2].rights = FS_COMMIT;
    u32 base = f.script.calls; auto r = f.run(); EXPECT(r.status, Status::BadHandle); assert(f.script.calls == base && !f.output_calls); }
  { Fixture f; configure(f, Scenario::StageAbsent); f.slots[0].rights &= ~FS_COMMIT;
    auto r = f.run(); OK(r.status); u32 handle = r.opened_handle;
    f.input.kind = RequestKind::Publish; f.input.handle = handle; f.spec = {}; f.spec.output = {Fixture::Output, sizeof(Encoded)};
    r = f.run(); OK(r.status); u32 base = f.script.calls;
    f.input.kind = RequestKind::Commit; std::memset(&f.memory[Fixture::Output], 0xa5, sizeof(Encoded));
    r = f.run(); EXPECT(r.status, Status::BadHandle); assert(f.script.calls == base && !f.script.commits && !f.output_calls); }
}
static Encoded encoded(const Fixture& f, u32 address = Fixture::Output) {
  Encoded out{}; std::memcpy(&out, &f.memory[address], sizeof(out)); return out;
}
static void output_contract() {
  for (u32 invalid = 0; invalid < 8; ++invalid) {
    Fixture f; configure(f, invalid >= 4 ? Scenario::Directory : Scenario::Read); Status want = Status::Invalid;
    switch (invalid) {
      case 0: f.spec.data = {0xfffffff0u, 32}; break;
      case 1: f.spec.data = {0, 4}; break;
      case 2: f.spec.data.bytes = IoMax + 1; want = Status::Limit; break;
      case 3: f.spec.offset = ~0ull - 2; want = Status::FileTooLarge; break;
      case 4: f.spec.data.address = Fixture::Header; break;
      case 5: f.spec.output = {Fixture::Data + 1, sizeof(Encoded)}; break;
      case 6: f.spec.output = {Fixture::Header + 1, sizeof(Encoded)}; break;
      case 7: f.spec.output = {0xfffffff0u, 32}; break;
    }
    u32 base = f.script.calls; auto r = f.run(); EXPECT(r.status, want);
    assert(r.retry == RetryPoint::None && !f.acquire_calls && f.script.calls == base && !f.output_calls);
  }
  { Fixture f; configure(f, Scenario::Read); f.spec.data = {16000, 1000}; u32 base = f.script.calls;
    auto r = f.run(); EXPECT(r.status, Status::Invalid); assert(!f.acquire_calls && f.script.calls == base); }
  { Fixture f; configure(f, Scenario::Read); f.script.error_read = true; auto r = f.run(); EXPECT(r.status, Status::Io);
    assert(r.retry == RetryPoint::None && f.script.reads == 1 && !f.output_calls && std::memcmp(&f.memory[Fixture::Data], "orig", 4) == 0);
    assert(encoded(f).magic == 0xa5a5a5a5u); }
  for (auto scenario : {Scenario::Directory, Scenario::DirectoryInOut}) {
    Fixture f; configure(f, scenario); f.script.error_directory = true; auto r = f.run(); EXPECT(r.status, Status::Io);
    assert(r.retry == RetryPoint::None && !f.output_calls && f.memory[Fixture::Data] != (u8)'D');
    if (scenario == Scenario::DirectoryInOut) { RequestSpec after{}; std::memcpy(&after, &f.memory[Fixture::Header], sizeof(after)); assert(after.cursor == f.spec.cursor); }
    else { assert(encoded(f).magic == 0xa5a5a5a5u); }
  }
  { Fixture f; configure(f, Scenario::Publish); f.script.error_publish = true; auto r = f.run(); EXPECT(r.status, Status::Io);
    auto out = encoded(f); assert(r.retry == RetryPoint::None && f.script.publications == 1 && out.published && !out.durable);
    f.script.guard_effect = false; r = f.run(); OK(r.status); assert(f.script.publications == 1); }
  { Fixture f; configure(f, Scenario::Commit); f.script.commit_error = Status::Io; auto r = f.run(); EXPECT(r.status, Status::Io);
    auto out = encoded(f); assert(r.retry == RetryPoint::None && f.script.commits == 1 && out.published && !out.durable);
    f.script.commit_error = Status::Ok; r = f.run(); OK(r.status); assert(encoded(f).durable); }
  { Fixture f; configure(f, Scenario::Directory); f.ops.iterate = nullptr; auto r = f.run(); EXPECT(r.status, Status::NotSupported); assert(!f.output_calls); }
  { Fixture f; configure(f, Scenario::Open); f.text(Fixture::Path, "file");
    // A copied path can alias output; it is no longer consulted at publication.
    f.spec.output = {Fixture::Path, sizeof(Encoded)}; auto r = f.run(); OK(r.status); assert(encoded(f, Fixture::Path).handle == r.opened_handle); }
}
int main() {
  before_effects(); assert(!allocations); std::puts("PASS vfs.prepare.before-effects");
  revalidate(); assert(!allocations); std::puts("PASS vfs.prepare.revalidate");
  output_contract(); assert(!allocations); std::puts("PASS vfs.prepare.output-contract");
}
