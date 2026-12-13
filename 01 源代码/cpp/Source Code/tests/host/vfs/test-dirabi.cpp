#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <set>
#include "../../../src32/vfs/directory.h"
#include "../../../src32/vfs/internal.h"
#include "../../../user/directory_v2.h"
using namespace vfs;
using namespace vfs::detail;
namespace sdk = sino::directory_v2;
static u32 allocations, allocation_calls;
static bool forbid_allocation;
extern "C" void* kzalloc(u32 bytes) {
  assert(!forbid_allocation); ++allocation_calls; void* out = std::calloc(1, bytes); if (out) { ++allocations; } return out;
}
extern "C" void kfree(void* p) { if (p) { assert(allocations); --allocations; std::free(p); } }
static void expect(int actual, int wanted, int line) {
  if (actual != wanted) { std::fprintf(stderr, "line %d: got=%d want=%d\n", line, actual, wanted); std::abort(); }
}
#define EXPECT(expr, status) expect((int)(expr), (int)(status), __LINE__)
#define OK(expr) EXPECT((expr), 0)
struct Script {
  struct Record { u64 start, end, key; std::string name; NodeKind kind; bool live; };
  std::vector<Record> records;
  u32 loads = 0, stats = 0, pins = 0, calls = 0;
  u32 again = 0;
  u64 io_at = ~0ull, holes_end = 0;
  enum class Broken { None, Backward, Name, Kind, Uncharged, Step, Yield } broken = Broken::None;
  void add(const std::string& name, NodeKind kind = NodeKind::Unknown, u64 span = 32) {
    u64 start = records.empty() ? 0 : records.back().end;
    records.push_back({start, start + span, 0x100000001ull + records.size(), name, kind, true});
  }
  static Status root(void*, u64& key) { key = 1; return Status::Ok; }
  static Status stat(void* p, u64 key, BackendStat& out) {
    auto& s = *static_cast<Script*>(p); assert(key == 1); ++s.stats;
    out = {NodeKind::Directory, 0, 0, 0, 0755, 1}; return Status::Ok;
  }
  static Status load(void* p, u64 key, BackendStat& out) {
    auto& s = *static_cast<Script*>(p); ++s.loads; ++s.pins; return stat(p, key, out);
  }
  static void forget(void* p, u64 key) { auto& s = *static_cast<Script*>(p); assert(key == 1 && s.pins); --s.pins; }
  static Status iterate(void* p, u64 key, u64 cookie, BackendEntry& out, DirectoryStep& step, DirectoryScanBudget& budget) {
    auto& s = *static_cast<Script*>(p); assert(key == 1); ++s.calls;
    if (s.again) { --s.again; return Status::Again; }
    if (cookie >= s.io_at) { return Status::Io; }
    if (s.broken == Broken::Uncharged) { step = DirectoryStep::End; return Status::Ok; }
    auto yield = [&]() { out.next_cookie = cookie; step = DirectoryStep::Yield; return Status::Ok; };
    if (!budget.take()) { return yield(); }
    if (s.holes_end) {
      step = cookie < s.holes_end ? DirectoryStep::Skip : DirectoryStep::End;
      out.next_cookie = cookie + 1; return Status::Ok;
    }
    // Bounded, charged search. After a record merge, a cookie inside that record
    // skips to its end. This simulates ext2's recovery boundary, not disk parsing.
    u32 low = 0, high = (u32)s.records.size();
    while (low < high) {
      if (!budget.take()) { return yield(); }
      u32 middle = low + (high - low) / 2;
      if (s.records[middle].end <= cookie) { low = middle + 1; } else { high = middle; }
    }
    if (low == s.records.size()) { step = DirectoryStep::End; return Status::Ok; }
    const auto& r = s.records[low];
    if (cookie < r.start) { step = DirectoryStep::Skip; out.next_cookie = r.start; return Status::Ok; }
    if (!r.live || cookie != r.start) { step = DirectoryStep::Skip; out.next_cookie = r.end; return Status::Ok; }
    out = {}; out.object_key = r.key; out.next_cookie = r.end; out.kind = r.kind;
    out.name_length = (u32)r.name.size(); assert(out.name_length <= NameMax);
    std::memcpy(out.name, r.name.data(), out.name_length); step = DirectoryStep::Entry;
    if (s.broken == Broken::Backward) { out.next_cookie = cookie; }
    if (s.broken == Broken::Name) { out.name[0] = '/'; }
    if (s.broken == Broken::Kind) { out.kind = static_cast<NodeKind>(99); }
    if (s.broken == Broken::Step) { step = static_cast<DirectoryStep>(99); }
    if (s.broken == Broken::Yield) { step = DirectoryStep::Yield; out.next_cookie = cookie; }
    return Status::Ok;
  }
};
struct Fixture {
  static constexpr u32 Header = 19, Data = 129;
  Script script;
  BackendOps ops{};
  MountRef mount;
  DirectoryAuthority authority;
  std::vector<u8> memory = std::vector<u8>(Data + IoMax + 32, 0xa5);
  RequestAdapter adapter{this, prepare, nullptr, decode, encode, acquire, drop, nullptr, nullptr, nullptr};
  u32 rights = FS_ENUM, prepares = 0, fail_prepare = 0, acquired = 0, encoded = 0;
  RequestOutcome last;
  Fixture() {
    ops.root = Script::root; ops.stat = Script::stat; ops.load = Script::load; ops.forget = Script::forget; ops.iterate = Script::iterate;
    OK(register_backend(ops, &script, true, mount)); OK(attach_root(mount));
    PathRef root; OK(namespace_root(root)); OK(bind_directory_authority(root, FS_RIGHTS, authority)); release(root);
  }
  ~Fixture() {
    assert(!acquired); release(authority); OK(detach_mount(mount)); OK(unregister_backend(mount)); assert(!script.pins);
  }
  DirPageV2 page(u32 capacity, u64 cursor = 0) const { return {sizeof(DirPageV2), DIRECTORY_V2_VERSION, Data, capacity, 0, 0, 0, 0, cursor}; }
  static Status prepare(void* p, UserRegion r, UserAccess access, void*& out) {
    auto& f = *static_cast<Fixture*>(p); assert(!f.acquired); ++f.prepares;
    if (f.prepares == f.fail_prepare) { return Status::NoMemory; }
    assert(access == (r.address == Header ? UserAccess::ReadWrite : UserAccess::Write));
    if ((u64)r.address + r.bytes > f.memory.size()) { return Status::Invalid; }
    out = &f.memory[r.address]; return Status::Ok;
  }
  static Status decode(void*, const RequestInput& in, const void* bytes, RequestSpec& out) { return decode_directory_request(in, bytes, out); }
  static void encode(void* p, RequestKind kind, const RequestOutcome& out, void* bytes, u32 count) {
    assert(kind == RequestKind::DirectoryRead); ++static_cast<Fixture*>(p)->encoded; encode_directory_result(out, bytes, count);
  }
  static Status acquire(void* p, u32 handle, RequestBinding& out) {
    auto& f = *static_cast<Fixture*>(p); if (handle != 1) { return Status::BadHandle; }
    ++f.acquired; out = {BindingKind::Directory, f.rights, &f.authority, nullptr, nullptr, &f}; return Status::Ok;
  }
  static void drop(void* p, RequestBinding& out) { auto& f = *static_cast<Fixture*>(p); assert(f.acquired); --f.acquired; out = {}; }
  int call(DirPageV2& page, u32 header_bytes = sizeof(DirPageV2)) {
    std::memcpy(&memory[Header], &page, sizeof(page)); prepares = encoded = 0;
    u32 allocation_before = allocation_calls; forbid_allocation = true;
    last = execute_request({RequestKind::DirectoryRead, 1, {Header, header_bytes}, {}}, adapter);
    forbid_allocation = false; assert(allocation_calls == allocation_before);
    if (last.status == Status::Ok) { std::memcpy(&page, &memory[Header], sizeof(page)); }
    return (int)last.status;
  }
  bool untouched(const DirPageV2& before) const { return std::memcmp(&before, &memory[Header], sizeof(before)) == 0; }
  std::vector<std::string> names(const DirPageV2& page, u64 previous = 0) {
    sdk::Iterator iterator; OK(iterator.reset(page, &memory[Data], page.capacity, previous)); sdk::EntryView entry{};
    std::vector<std::string> result;
    while (iterator.next(entry)) { result.emplace_back(entry.name, entry.name_bytes); }
    OK(iterator.status()); return result;
  }
};
static void layout() {
  static_assert(sizeof(DirPage) == 24 && sizeof(DirEntry) == 44, "legacy unchanged");
  static_assert(sizeof(DirPageV2) == 40 && sizeof(DirEntryV2) == 24);
  Fixture f; std::string raw("x\\:\1", 4), long_name(255, 'z'); f.script.add(long_name); f.script.add(raw, NodeKind::Regular);
  auto page = f.page(512); OK(f.call(page)); assert(page.done && page.count == 2 && page.used == 312);
  assert(f.names(page) == (std::vector<std::string>{long_name, raw}));
  sdk::EntryView value{}; OK(sdk::entry(&f.memory[Fixture::Data], page.used, value));
  assert(value.kind == DirectoryKindV2::Unknown && value.object_key > 0xffffffffull && value.record_bytes == 280);
  const auto valid = std::vector<u8>(f.memory.begin() + Fixture::Data, f.memory.begin() + Fixture::Data + page.used);
  for (u32 bad = 0; bad < 17; ++bad) {
    std::memcpy(&f.memory[Fixture::Data], valid.data(), valid.size()); DirPageV2 broken = page;
    u8* data = &f.memory[Fixture::Data];
    switch (bad) {
      case 0: data[16] = 0; break; // Bad record size.
      case 1: data[20] = 0; data[21] = 0; break;
      case 2: data[22] = 99; break;
      case 3: data[23] = 1; break;
      case 4: data[24] = 0; break;
      case 5: data[24] = '/'; break;
      case 6: data[279] = 1; break; // NUL.
      case 7: data[311] = 1; break; // Second record padding.
      case 8: broken.count = 1; break;
      case 9: ++broken.used; break;
      case 10: broken.capacity = 1; break;
      case 11: broken.done = 2; break;
      case 12: broken.reserved = 1; break;
      case 13: broken.version = 1; break;
      case 14: broken.cursor = 0; break;
      case 15: std::memset(data, 0, 8); break;
      case 16: std::memset(data + 8, 0, 8); break;
    }
    sdk::Iterator iterator; EXPECT(iterator.reset(broken, data, page.capacity, 0), S_CORRUPT); assert(!iterator.next(value));
  }
  for (u32 bad = 0; bad < 6; ++bad) {
    auto request = f.page(512);
    if (bad == 0) { request.version = 1; }
    if (bad == 1) { --request.size; }
    if (bad == 2) { request.reserved = 1; }
    if (bad == 3) { request.buffer = Fixture::Header + 1; }
    if (bad == 4) { request.capacity = IoMax + 1; }
    u32 calls = f.script.calls; auto before = request;
    EXPECT(f.call(request, bad == 5 ? sizeof(DirPage) : sizeof(DirPageV2)), bad == 4 ? S_LIMIT : S_INVALID);
    assert(f.script.calls == calls && f.untouched(before) && !f.encoded);
  }
}
static void paging() {
  { Fixture f; auto page = f.page(0); OK(f.call(page)); assert(page.done && !page.used && !page.count && !page.cursor); }
  for (u32 length : {1u, 7u, 255u}) {
    Fixture f; std::string name(length, 'a'); f.script.add(name, NodeKind::Regular); u32 bytes = sdk::record_bytes(length);
    auto short_page = f.page(bytes - 1); auto before = short_page; EXPECT(f.call(short_page), S_LIMIT);
    assert(f.untouched(before) && !f.encoded && !short_page.cursor);
    auto exact = f.page(bytes); OK(f.call(exact)); assert(exact.done && exact.used == bytes && exact.count == 1);
    assert(f.names(exact) == std::vector<std::string>{name});
  }
  { Fixture f; f.script.add("a"); f.script.add("b"); auto page = f.page(63); OK(f.call(page));
    assert(!page.done && page.count == 1 && page.cursor == 32); assert(f.names(page) == std::vector<std::string>{"a"});
    u64 previous = page.cursor; OK(f.call(page)); assert(page.done && page.count == 1 && f.names(page, previous) == std::vector<std::string>{"b"}); }
  for (u32 capacity : {96u, IoMax}) {
    Fixture f; for (u32 i = 0; i < 1000; ++i) { f.script.add("file" + std::to_string(i)); }
    auto page = f.page(capacity); std::set<std::string> seen; u32 batches = 0, stats = f.script.stats, loads = f.script.loads;
    do {
      assert(batches++ < 1001); u64 previous = page.cursor;
      OK(sdk::read_page([&](DirPageV2& p) { return f.call(p); }, page, &f.memory[Fixture::Data], capacity));
      for (const auto& name : f.names(page, previous)) { assert(seen.insert(name).second); }
    } while (!page.done);
    assert(seen.size() == 1000 && batches > 1 && f.script.stats == stats && f.script.loads == loads && allocations == 2);
  }
  { Fixture f; f.script.add("wide", NodeKind::Unknown, 0x100000020ull); auto page = f.page(32); OK(f.call(page));
    assert(page.done && page.cursor == 0x100000020ull); sdk::EntryView value{};
    OK(sdk::entry(&f.memory[Fixture::Data], page.used, value)); assert(value.next_cookie == page.cursor && value.object_key == 0x100000001ull); }
}
static void mutations() {
  { Fixture f; f.script.add("a"); f.script.add("b"); f.script.add("c");
    auto page = f.page(32); OK(f.call(page)); assert(page.cursor == 32 && f.names(page) == std::vector<std::string>{"a"});
    // Remove b and merge its slot into a while the old cookie points inside it.
    f.script.records[0].end = 64; f.script.records.erase(f.script.records.begin() + 1); f.script.add("new");
    u64 previous = page.cursor; OK(f.call(page)); assert(f.names(page, previous) == std::vector<std::string>{"c"});
    previous = page.cursor; OK(f.call(page)); assert(page.done && f.names(page, previous) == std::vector<std::string>{"new"}); }
  { Fixture f; f.script.holes_end = 9000; auto page = f.page(32); u32 batches = 0;
    do { u64 previous = page.cursor; OK(f.call(page)); assert(page.done || page.cursor > previous); assert(!page.count && !page.used); ++batches; } while (!page.done);
    assert(batches == 3 && f.script.calls == 9001); }
  { Fixture f; f.script.add("a"); auto page = f.page(32); f.script.again = 2; u32 calls = f.script.calls;
    OK(sdk::read_page([&](DirPageV2& p) { return f.call(p); }, page, &f.memory[Fixture::Data], 32));
    assert(page.done && f.script.calls >= calls + 3);
    auto request = f.page(32); auto before = request; f.script.again = 5; calls = f.script.calls;
    EXPECT(sdk::read_page([&](DirPageV2& p) { return f.call(p); }, request, &f.memory[Fixture::Data], 32), S_AGAIN);
    assert(f.script.calls == calls + 3 && std::memcmp(&request, &before, sizeof(request)) == 0 && f.untouched(before)); }
  { Fixture f; f.script.add("a"); f.script.add("b"); f.script.io_at = 32; auto page = f.page(128); auto before = page;
    EXPECT(f.call(page), S_IO); assert(f.untouched(before) && !f.encoded && f.memory[Fixture::Data] != 0xa5 && f.last.retry == RetryPoint::None); }
  for (auto broken : {Script::Broken::Backward, Script::Broken::Name, Script::Broken::Kind,
       Script::Broken::Uncharged, Script::Broken::Step, Script::Broken::Yield}) {
    Fixture f; f.script.add("a"); f.script.broken = broken; auto page = f.page(32); auto before = page;
    EXPECT(f.call(page), S_CORRUPT); assert(f.untouched(before) && !f.encoded && f.script.calls == 1);
  }
  { Fixture f; f.script.add("a"); auto page = f.page(32); auto before = page; f.fail_prepare = 2;
    EXPECT(f.call(page), S_NOMEM); assert(!f.script.calls && f.untouched(before) && f.last.retry == RetryPoint::UserPreparation);
    f.fail_prepare = 0; OK(f.call(page)); assert(page.done); }
  { Fixture f; f.script.add("a"); auto page = f.page(32); f.rights = FS_LOOKUP;
    EXPECT(f.call(page), S_BADHANDLE); assert(!f.script.calls); }
  { Fixture f; auto request = f.page(32); auto before = request; u32 calls = 0;
    EXPECT(sdk::read_page([&](DirPageV2& p) { ++calls; p.cursor = 99; return S_IO; }, request, &f.memory[Fixture::Data], 32), S_IO);
    assert(calls == 1 && std::memcmp(&request, &before, sizeof(request)) == 0); }
}
int main() {
  layout(); assert(!allocations); std::puts("PASS vfs.dirabi.layout");
  paging(); assert(!allocations); std::puts("PASS vfs.dirabi.paging");
  mutations(); assert(!allocations); std::puts("PASS vfs.dirabi.mutations");
}
