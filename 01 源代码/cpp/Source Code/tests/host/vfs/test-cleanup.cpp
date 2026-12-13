#include "request-support.h"
#include "../../../src32/vfs/open_file.h"

struct Counters;
struct ResourceJob {
  static constexpr u32 Capacity = 513;
  void* buffers[Capacity];
  u32 count, fail_at, calls;
  bool broken;
  NodeRef node;
  MountRef mount;
  Counters* counters;
};
struct Counters { u32 freed = 0, finished = 0, failed = 0; Status error = Status::Ok; ResourceJob* repair = nullptr; };
static CleanupProgress resource_step(void* context, u32& cursor, mm::MaintenanceBudget& budget) {
  auto& job = *static_cast<ResourceJob*>(context); ++job.calls;
  if (job.broken) { return {Status::Ok, false}; }
  while (cursor < job.count + 2) {
    if (cursor == job.fail_at) {
      if (!budget.take(mm::MaintenanceWork::Validate)) { return {Status::Ok, false, 1}; }
      return {Status::Io, false};
    }
    if (!budget.available(2)) { return {Status::Ok, false, 2}; }
    budget.take(mm::MaintenanceWork::Validate);
    if (cursor < job.count) {
      assert(job.buffers[cursor]); budget.take(mm::MaintenanceWork::Unmap);
      kfree(job.buffers[cursor]); job.buffers[cursor] = nullptr; ++job.counters->freed;
    } else if (cursor == job.count) {
      if (job.node.valid()) { budget.take(mm::MaintenanceWork::Reference); release(job.node); }
    } else if (job.mount.valid()) { budget.take(mm::MaintenanceWork::Reference); release(job.mount); }
    ++cursor;
  }
  return {Status::Ok, true};
}
static void resource_finish(void* context) {
  auto* job = static_cast<ResourceJob*>(context); assert(!job->node.valid() && !job->mount.valid());
  ++job->counters->finished; kfree(job);
}
static void resource_failed(void* context, Status error) {
  auto* job = static_cast<ResourceJob*>(context); auto& c = *job->counters;
  assert(!c.repair); ++c.failed; c.error = error; c.repair = job;
}
static OpenCleanup reserve_resources(Counters& counters, u32 count, const PathRef* pin = nullptr) {
  assert(count <= ResourceJob::Capacity);
  auto* job = static_cast<ResourceJob*>(kzalloc(sizeof(ResourceJob))); assert(job);
  job->count = count; job->fail_at = ~0u; job->counters = &counters;
  for (u32 i = 0; i < count; ++i) { job->buffers[i] = kzalloc(32); assert(job->buffers[i]); }
  if (pin) { OK(retain(pin->node, job->node)); OK(retain(pin->mount, job->mount)); }
  return {job, resource_step, resource_finish, resource_failed};
}
static void repair(Counters& c, u32& cursor) {
  assert(c.repair); auto* job = c.repair; job->fail_at = ~0u; job->broken = false;
  mm::MaintenanceStats stats{}; mm::MaintenanceBudget budget{};
  bool done = false;
  for (u32 round = 0; !done; ++round) {
    assert(round < 100); budget.begin(stats); budget.turn();
    auto result = resource_step(job, cursor, budget); OK(result.status); done = result.done; budget.finish();
  }
  c.repair = nullptr; resource_finish(job);
}
// Only an Object/Handle adapter: all lookup/create/I/O/publication and open
// lifetime transitions run production code. Pending entries emulate the existing
// Object job owner and are stepped explicitly, without another normal scheduler.
struct Harness {
  struct Entry { OpenFile* payload = nullptr; u32 rights = 0, leases = 0, users = 1, cursor = 0; bool visible = false; Status error = Status::Ok; };
  Script script;
  BackendOps ops = operations();
  MountRef mount;
  Entry entries[10];
  u8 memory[1024]{};
  RequestSpec spec;
  OpenCleanup next_cleanup;
  u32 notices = 0, leases = 0;
  bool fail_reservation = false;
  RequestAdapter adapter{this, prepare, copy_path, decode, nullptr, acquire, drop, reserve, cancel, publish};
  Harness() {
    script.add(1, "work", NodeKind::Directory); script.add(2, "file", NodeKind::Regular, "abc");
    OK(register_backend(ops, &script, false, mount)); OK(attach_root(mount));
    auto& e = entries[0]; OpenCleanup empty;
    OK(allocate_open_file(BindingKind::Directory, FS_RIGHTS, empty, {this, notified}, e.payload));
    e.rights = FS_RIGHTS; ReservedOpen reserved; OK(open_file_reservation(*e.payload, 1, reserved));
    PathRef root; OK(resolve(ResolveMode::KernelAbsolute, nullptr, view("/work"), root));
    OK(bind_directory_authority(root, FS_RIGHTS, *reserved.directory)); release(root);
    assert(publish_open_file(*e.payload)); e.visible = true;
  }
  ~Harness() {
    forbid_allocation = fail_allocation = false; assert(!leases && !next_cleanup.context);
    close_all(); drain(); OK(detach_mount(mount)); OK(unregister_backend(mount));
    for (auto& n : script.nodes) { assert(!n.pins); }
  }
  static void notified(void* p) { ++static_cast<Harness*>(p)->notices; }
  static Status prepare(void* p, UserRegion region, UserAccess, void*& out) {
    auto& h = *static_cast<Harness*>(p); assert(!h.leases);
    if ((u64)region.address + region.bytes > sizeof(h.memory)) { return Status::Invalid; }
    out = h.memory + region.address; return Status::Ok;
  }
  static Status copy_path(void* p, u32 address, char* out, u32 cap, u32& length) {
    auto& h = *static_cast<Harness*>(p); assert(!h.leases);
    for (u32 i = 0; i < cap; ++i) {
      if ((u64)address + i >= sizeof(h.memory)) { return Status::Invalid; }
      out[i] = (char)h.memory[address + i]; if (!out[i]) { length = i; return Status::Ok; }
    }
    return Status::NameTooLong;
  }
  static Status decode(void*, const RequestInput& in, const void* bytes, RequestSpec& out) {
    if (in.header.bytes != sizeof(out)) { return Status::Invalid; }
    std::memcpy(&out, bytes, sizeof(out)); return Status::Ok;
  }
  static Status acquire(void* p, u32 handle, RequestBinding& out) {
    auto& h = *static_cast<Harness*>(p);
    if (!handle || handle > 10 || !h.entries[handle - 1].visible) { return Status::BadHandle; }
    auto& e = h.entries[handle - 1];
    Status status = open_file_binding(*e.payload, e.rights, &e, out);
    if (status == Status::Ok) { ++e.leases; ++h.leases; } return status;
  }
  static void drop(void* p, RequestBinding& binding) {
    auto& h = *static_cast<Harness*>(p); auto& e = *static_cast<Entry*>(binding.lease);
    assert(e.leases && h.leases); --e.leases; --h.leases; binding = {};
  }
  static Status reserve(void* p, BindingKind kind, u32 rights, ReservedOpen& out) {
    auto& h = *static_cast<Harness*>(p);
    for (u32 i = 1; i < 10; ++i) {
      auto& e = h.entries[i]; if (e.payload) { continue; }
      if (h.fail_reservation) { fail_allocation = true; }
      Status status = allocate_open_file(kind, rights, h.next_cleanup, {&h, notified}, e.payload);
      fail_allocation = false;
      if (status != Status::Ok) { return status; }
      e.rights = rights; e.users = 1; e.cursor = 0; e.error = Status::Ok;
      status = open_file_reservation(*e.payload, i + 1, out); out.token = &e; return status;
    }
    return Status::Limit;
  }
  static void cancel(void*, ReservedOpen& r) {
    auto& e = *static_cast<Entry*>(r.token); assert(!e.visible); close_open_file(e.payload); r = {};
  }
  static void publish(void*, ReservedOpen& r) {
    auto& e = *static_cast<Entry*>(r.token); assert(publish_open_file(*e.payload)); e.visible = true; r = {};
  }
  RequestOutcome run(RequestKind kind, u32 handle) {
    std::memcpy(memory + 16, &spec, sizeof(spec));
    return execute_request({kind, handle, {16, sizeof(spec)}, {}}, adapter);
  }
  u32 open(const char* path = "file", u32 extra = 0, u32 rights = FS_READ | FS_WRITE) {
    spec = {}; spec.path = 256; spec.rights = rights; spec.flags = extra;
    std::strcpy((char*)memory + 256, path); auto result = run(RequestKind::Open, 1); OK(result.status); return result.opened_handle;
  }
  void close(u32 handle) {
    auto& e = entries[handle - 1]; assert(e.payload && !e.leases);
    if (e.users && !--e.users) { e.visible = false; close_open_file(e.payload); }
  }
  void close_all() {
    for (auto& e : entries) { if (e.payload) { assert(!e.leases); e.visible = false; close_open_file(e.payload); } }
  }
  void drain() {
    mm::MaintenanceStats stats{}; mm::MaintenanceBudget budget{};
    for (u32 round = 0; ; ++round) {
      assert(round < 100); bool pending = false; budget.begin(stats); budget.turn();
      for (auto& e : entries) {
        if (e.payload && e.payload->phase() == OpenPhase::Closing) {
          pending |= !release_open_file_step(e.payload, e.cursor, budget, e.error);
        }
      }
      budget.finish(); if (!pending) { break; }
    }
  }
  RequestBinding borrow(u32 handle) { RequestBinding b; OK(acquire(this, handle, b)); return b; }
};
static void logical_close() {
  Harness h;
  u32 first = h.open(), second = h.open();
  auto a = h.borrow(first), b = h.borrow(first), independent = h.borrow(second);
  assert(a.file == b.file && a.file != independent.file && Access::get(*a.file) == Access::get(*independent.file));
  const NodeRef* observed = nullptr; u64 change = 0;
  OK(observe_open_file(*h.entries[first - 1].payload, FS_READ, observed, change));
  assert(observed == a.file && change == h.entries[first - 1].payload->observed_change());
  OK(append(*a.file, "d", 1).status); char text[4]{}; OK(read_at(*independent.file, 0, text, 4).status);
  assert(std::memcmp(text, "abcd", 4) == 0); u64 changed = 0;
  OK(observe_open_file(*h.entries[second - 1].payload, FS_READ, observed, changed)); assert(changed > change);
  Harness::drop(&h, independent); Harness::drop(&h, a); Harness::drop(&h, b);
  auto& e = h.entries[first - 1]; e.users = 2;
  u32 calls = h.script.calls, allocated = allocation_calls, notices = h.notices;
  forbid_allocation = true; h.close(first); assert(e.payload->phase() == OpenPhase::Live && h.notices == notices);
  h.close(first); close_open_file(e.payload); assert(e.payload->phase() == OpenPhase::Closing && h.notices == notices + 1);
  assert(h.script.calls == calls && allocation_calls == allocated);
  RequestBinding stale; EXPECT(open_file_binding(*e.payload, FS_READ, &e, stale), Status::BadHandle);
  assert(!publish_open_file(*e.payload)); ReservedOpen late; EXPECT(open_file_reservation(*e.payload, 7, late), Status::Closed);
  forbid_allocation = false;
  h.spec = {}; h.spec.data = {512, 1}; EXPECT(h.run(RequestKind::Read, first).status, Status::BadHandle);
  // A closed stage cannot be acquired for publication, even before its backing
  // node is physically released by the shared maintenance budget.
  h.spec = {}; h.spec.path = 256; h.spec.flags = flags(RequestFlag::Absent); std::strcpy((char*)h.memory + 256, "save");
  auto staged = h.run(RequestKind::Stage, 1); OK(staged.status); u32 sh = staged.opened_handle;
  u32 publishes = h.script.publications; h.close(sh); RequestBinding closed;
  EXPECT(Harness::acquire(&h, sh, closed), Status::BadHandle); assert(!publish_open_file(*h.entries[sh - 1].payload));
  assert(h.script.publications == publishes);
  // Closing a directory also invalidates a borrowed AuthorityContext immediately.
  auto root = h.borrow(1); AuthorityContext context; OK(authority_context(*root.directory, FS_RIGHTS, context));
  Harness::drop(&h, root); h.close(1); EXPECT(authorize(context, Operation::Lookup), Status::BadHandle);
  h.drain(); u32 cursor = 0; Status error = Status::Ok; mm::MaintenanceStats stats{}; mm::MaintenanceBudget budget{};
  budget.begin(stats); budget.turn(); assert(release_open_file_step(e.payload, cursor, budget, error) && !e.payload && !budget.used);
}
static void budgeted_release() {
  Harness h; Counters counts;
  h.next_cleanup = reserve_resources(counts, ResourceJob::Capacity);
  u32 handle = h.open(); auto& e = h.entries[handle - 1]; h.close(handle);
  const u32 base = allocations, calls = allocation_calls, backend_calls = h.script.calls;
  mm::MaintenanceStats stats{}; mm::MaintenanceBudget budget{}; Status error = Status::Ok;
  u32 rounds = 0; bool done = false;
  forbid_allocation = true;
  while (!done) {
    assert(rounds++ < 100); budget.begin(stats); budget.turn();
    // Another maintenance lane already spent seven units from this same turn.
    assert(budget.take(mm::MaintenanceWork::Owner, 7));
    u32 freed = counts.freed; done = release_open_file_step(e.payload, e.cursor, budget, error);
    assert(budget.used <= budget.stop && budget.used <= mm::MaintenanceBudget::Turn);
    assert(counts.freed - freed <= (budget.used - 7) / 2);
    if (!done) { assert(e.payload && e.payload->phase() == OpenPhase::Closing); close_open_file(e.payload); }
    budget.finish();
  }
  forbid_allocation = false; OK(error);
  assert(rounds > 10 && counts.freed == ResourceJob::Capacity && counts.finished == 1 && !counts.failed);
  assert(allocations + ResourceJob::Capacity + 2 <= base && allocation_calls == calls && h.script.calls == backend_calls);
  assert(stats.total[(u32)mm::MaintenanceWork::Unmap] == ResourceJob::Capacity + 2);
  assert(stats.total[(u32)mm::MaintenanceWork::Reference] == 1);
  // A full shared round cannot be refilled by the file lane. Nothing advances.
  OpenFile* empty = nullptr; OpenCleanup attachment;
  OK(allocate_open_file(BindingKind::File, FS_READ, attachment, {}, empty));
  u32 cursor = 0; budget.begin(stats); budget.turn(); assert(budget.take(mm::MaintenanceWork::Owner, 64));
  assert(!release_open_file_step(empty, cursor, budget, error) && cursor == 0 && budget.used == 64);
  while (empty) { budget.begin(stats); budget.turn(); release_open_file_step(empty, cursor, budget, error); }
}
static void failure() {
  Harness h; Counters cancelled;
  OpenCleanup owned = reserve_resources(cancelled, 2); void* original = owned.context;
  OpenFile* file = nullptr; fail_allocation = true;
  EXPECT(allocate_open_file(BindingKind::File, FS_READ, owned, {}, file), Status::NoMemory);
  fail_allocation = false; assert(!file && owned.context == original && !cancelled.finished);
  OK(allocate_open_file(BindingKind::File, FS_READ, owned, {&h, Harness::notified}, file)); assert(!owned.context);
  u32 notices = h.notices, allocated = allocation_calls, calls = h.script.calls;
  forbid_allocation = true; close_open_file(file); close_open_file(file);
  assert(h.notices == notices && allocation_calls == allocated && h.script.calls == calls); forbid_allocation = false;
  u32 cursor = 0; Status error = Status::Ok; mm::MaintenanceStats stats{}; mm::MaintenanceBudget budget{};
  while (file) { budget.begin(stats); budget.turn(); release_open_file_step(file, cursor, budget, error); }
  assert(cancelled.freed == 2 && cancelled.finished == 1 && !cancelled.failed);
  // Failure before a create has no visible namespace effect. The executor's
  // cancel uses exactly the same close + subsequent release_step ownership.
  h.spec = {}; h.spec.path = 256; h.spec.rights = FS_READ | FS_WRITE; h.spec.flags = flags(RequestFlag::Create);
  std::strcpy((char*)h.memory + 256, "created");
  calls = h.script.calls; h.fail_reservation = true; auto result = h.run(RequestKind::Open, 1); h.fail_reservation = false;
  EXPECT(result.status, Status::NoMemory); assert(!h.script.creates && h.script.calls == calls && result.execution_started);
  h.spec.flags = 0; std::strcpy((char*)h.memory + 256, "missing");
  result = h.run(RequestKind::Open, 1); EXPECT(result.status, Status::NotFound); h.drain();
  // Failed resource cleanup transfers the remaining owned job, with independent
  // node/mount pins, then lets the original Object job complete once.
  PathRef pin; OK(resolve(ResolveMode::KernelAbsolute, nullptr, view("/work/file"), pin));
  u64 instance = Access::get(pin.node)->instance; Counters failed;
  h.next_cleanup = reserve_resources(failed, 4, &pin); release(pin);
  auto* job = static_cast<ResourceJob*>(h.next_cleanup.context); job->fail_at = 1;
  u32 handle = h.open(); auto& e = h.entries[handle - 1]; h.close(handle);
  allocated = allocation_calls; forbid_allocation = true;
  budget.begin(stats); budget.turn(); budget.stop = 3;
  assert(!release_open_file_step(e.payload, e.cursor, budget, e.error) && e.cursor == 1);
  budget.begin(stats); budget.turn(); budget.stop = 2; // Error fits; failure handoff does not.
  assert(!release_open_file_step(e.payload, e.cursor, budget, e.error)); EXPECT(e.error, Status::Io);
  assert(!failed.repair && e.payload && job->node.valid() && Access::get(job->node)->instance == instance);
  budget.begin(stats); budget.turn(); assert(release_open_file_step(e.payload, e.cursor, budget, e.error));
  assert(!e.payload && failed.failed == 1 && failed.repair == job && job->calls == 2 && allocation_calls == allocated);
  forbid_allocation = false;
  h.close_all(); h.drain(); EXPECT(detach_mount(h.mount), Status::Busy);
  assert(job->node.valid() && job->mount.valid() && h.script.node(3).pins == 1);
  repair(failed, e.cursor); assert(failed.freed == 4 && failed.finished == 1 && failed.failed == 1);
  // A no-progress adapter is terminal Corrupt, rather than a permanent queue.
  Counters broken; OpenCleanup bad = reserve_resources(broken, 1); auto* bad_job = static_cast<ResourceJob*>(bad.context); bad_job->broken = true;
  OK(allocate_open_file(BindingKind::File, FS_READ, bad, {}, file)); cursor = 0;
  budget.begin(stats); budget.turn(); assert(release_open_file_step(file, cursor, budget, error));
  EXPECT(error, Status::Corrupt); assert(broken.failed == 1 && bad_job->calls == 1); repair(broken, cursor);
}
int main() {
  logical_close(); assert(!allocations); std::puts("PASS vfs.cleanup.logical-close");
  budgeted_release(); assert(!allocations); std::puts("PASS vfs.cleanup.budget");
  failure(); assert(!allocations); std::puts("PASS vfs.cleanup.failure");
}
