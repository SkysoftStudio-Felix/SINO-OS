#ifndef SINO_TEST_VFS_SDK_SUPPORT_H
#define SINO_TEST_VFS_SDK_SUPPORT_H
#include "range-support.h"
#include "../../../src32/vfs/abi.h"
#include "../../../src32/vfs/open_file.h"
#include "../../../user/file_v2.h"
namespace sdk = sino::file_v2;
#define STATUS(expr, wanted) expect((Status)(expr), (Status)(wanted), __LINE__)
struct Harness {
  struct Region { u32 address, bytes; const void* pointer; };
  struct Slot {
    OpenFile* payload = nullptr;
    u32 handle = 0, rights = 0, leases = 0, cursor = 0;
    bool visible = false;
    Status error = Status::Ok;
  };
  Fixture base;
  Backend* extra = nullptr;
  std::vector<Region> regions;
  Slot slots[64];
  u32 next_address = 0x10000, next_handle = 1, prepares = 0, fail_prepare = 0, acquired = 0;
  RequestOutcome last;
  RequestLayout layout = RequestLayout::Shared;
  bool corrupt_directory = false;
  RequestAdapter adapter{this, prepare, copy_path, decode, encode, acquire, drop, reserve, cancel, publish};
  sdk::Client<Harness> client{*this};
  Harness() {
    OpenCleanup cleanup;
    OK(allocate_open_file(BindingKind::Directory, FS_RIGHTS, cleanup, {}, slots[0].payload));
    slots[0].handle = next_handle++; slots[0].rights = FS_RIGHTS;
    ReservedOpen storage; OK(open_file_reservation(*slots[0].payload, 1, storage));
    OK(bind_directory_authority(base.root, FS_RIGHTS, *storage.directory));
    assert(publish_open_file(*slots[0].payload)); slots[0].visible = true;
  }
  ~Harness() {
    assert(!acquired); fail_allocation = -1;
    for (auto& slot : slots) { if (slot.payload) { close_open_file(slot.payload); slot.visible = false; } }
    drain(); delete extra;
  }
  Script& script() { return base.backend.script; }
  u32 calls() const {
    const auto& s = base.backend.script;
    return s.loads + s.stats + s.reads + s.writes + s.creates + s.removes + s.renames + s.lookups + s.parents +
        s.truncates + s.stages + s.publications + s.commits + s.iterations;
  }
  u32 address(const void* pointer, u32 bytes) {
    if (!pointer) { return 0; }
    if (!bytes) { bytes = (u32)std::strlen((const char*)pointer) + 1; }
    for (auto& r : regions) {
      if (r.pointer == pointer) {
        if (bytes > r.bytes) { r.address = next_address; next_address += (bytes + 31) & ~15u; }
        r.bytes = bytes; return r.address;
      }
    }
    u32 address = next_address; next_address += (bytes + 31) & ~15u;
    regions.push_back({address, bytes, pointer}); return address;
  }
  void* mapped(u32 address, u32 bytes) {
    for (const auto& r : regions) {
      if (address >= r.address && (u64)address + bytes <= (u64)r.address + r.bytes) {
        return (u8*)r.pointer + address - r.address;
      }
    }
    return nullptr;
  }
  int call(u32 syscall, u32 a, u32 b, u32 c) {
    if (syscall == SYS_CLOSE) {
      for (const auto& slot : slots) {
        if (slot.visible && slot.handle == a) { close((int)a); return S_OK; }
      }
      return S_BADHANDLE;
    }
    RequestInput input{}; prepares = 0;
    Status status = file_request(syscall, a, b, c, input, layout);
    if (status != Status::Ok) { return (int)status; }
    if (layout == RequestLayout::Legacy) { return S_NOTSUPPORTED; }
    last = execute_request(input, adapter);
    int result = file_result(input.kind, last); assert(!acquired); drain();
    if (corrupt_directory && syscall == SYS_DIR_READ && result == S_OK) {
      auto* page = static_cast<DirPageV2*>(mapped(b, sizeof(DirPageV2)));
      if (page && page->count) {
        auto* bytes = static_cast<u8*>(mapped(page->buffer, page->used));
        assert(bytes); std::memset(bytes + 16, 0, 4); // Malformed record from transport.
      }
    }
    return result;
  }
  static Status prepare(void* p, UserRegion region, UserAccess access, void*& out) {
    auto& h = *static_cast<Harness*>(p); assert(!h.acquired); ++h.prepares;
    if (h.fail_prepare == h.prepares) { return Status::NoMemory; }
    assert(access == UserAccess::Read || access == UserAccess::Write || access == UserAccess::ReadWrite);
    out = h.mapped(region.address, region.bytes); return out ? Status::Ok : Status::Invalid;
  }
  static Status copy_path(void* p, u32 address, char* out, u32 cap, u32& length) {
    auto& h = *static_cast<Harness*>(p); assert(!h.acquired); ++h.prepares;
    if (h.fail_prepare == h.prepares) { return Status::NoMemory; }
    for (u32 i = 0; i < cap; ++i) {
      auto* byte = static_cast<const char*>(h.mapped(address + i, 1));
      if (!byte) { return Status::Invalid; }
      out[i] = *byte; if (!out[i]) { length = i; return Status::Ok; }
    }
    return Status::NameTooLong;
  }
  static Status decode(void*, const RequestInput& input, const void* bytes, RequestSpec& out) { return decode_file_request(input, bytes, out); }
  static void encode(void*, RequestKind kind, const RequestOutcome& result, void* out, u32 bytes) { encode_file_result(kind, result, out, bytes); }
  static Status acquire(void* p, u32 handle, RequestBinding& out) {
    auto& h = *static_cast<Harness*>(p);
    for (auto& slot : h.slots) {
      if (slot.visible && slot.handle == handle) {
        Status status = open_file_binding(*slot.payload, slot.rights, &slot, out);
        if (status == Status::Ok) { ++slot.leases; ++h.acquired; } return status;
      }
    }
    return Status::BadHandle;
  }
  static void drop(void* p, RequestBinding& out) {
    auto& h = *static_cast<Harness*>(p); auto& slot = *static_cast<Slot*>(out.lease);
    assert(h.acquired && slot.leases); --h.acquired; --slot.leases; out = {};
  }
  static Status reserve(void* p, BindingKind kind, u32 rights, ReservedOpen& out) {
    auto& h = *static_cast<Harness*>(p);
    for (auto& slot : h.slots) {
      if (slot.payload) { continue; }
      OpenCleanup cleanup; OK(allocate_open_file(kind, rights, cleanup, {}, slot.payload));
      slot.handle = h.next_handle++; slot.rights = rights; slot.cursor = 0;
      Status status = open_file_reservation(*slot.payload, slot.handle, out); out.token = &slot; return status;
    }
    return Status::Limit;
  }
  static void cancel(void*, ReservedOpen& reservation) {
    auto& slot = *static_cast<Slot*>(reservation.token); assert(!slot.visible); close_open_file(slot.payload); reservation = {};
  }
  static void publish(void*, ReservedOpen& reservation) {
    auto& slot = *static_cast<Slot*>(reservation.token); assert(publish_open_file(*slot.payload)); slot.visible = true; reservation = {};
  }
  static Status iterate(void* p, u64 directory, u64 cookie, BackendEntry& out, DirectoryStep& step, DirectoryScanBudget& budget) {
    auto& s = *static_cast<Script*>(p); ++s.iterations;
    for (u32 i = (u32)cookie; i < s.entries.size(); ++i) {
      if (!budget.take()) { out.next_cookie = cookie; step = DirectoryStep::Yield; return Status::Ok; }
      const auto& entry = s.entries[i];
      if (!entry.used || entry.parent != directory) { continue; }
      out = {}; out.object_key = entry.key; out.next_cookie = i + 1; out.kind = s.inode(entry.key).attrs.kind;
      out.name_length = (u32)entry.name.size(); assert(out.name_length <= NameMax);
      std::memcpy(out.name, entry.name.data(), out.name_length); step = DirectoryStep::Entry; return Status::Ok;
    }
    if (!budget.take()) { out.next_cookie = cookie; step = DirectoryStep::Yield; return Status::Ok; }
    step = DirectoryStep::End; return Status::Ok;
  }
  void drain() {
    mm::MaintenanceStats stats{}; mm::MaintenanceBudget budget{};
    for (u32 round = 0; ; ++round) {
      assert(round < 100); budget.begin(stats); budget.turn(); bool pending = false;
      for (auto& slot : slots) {
        if (slot.payload && slot.payload->phase() == OpenPhase::Closing) {
          pending |= !release_open_file_step(slot.payload, slot.cursor, budget, slot.error);
        }
      }
      if (!pending) { break; }
    }
  }
  void close(int handle) {
    for (auto& slot : slots) {
      if (slot.visible && slot.handle == (u32)handle) { assert(!slot.leases); slot.visible = false; close_open_file(slot.payload); drain(); return; }
    }
    assert(false);
  }
  int open(const std::string& path, u32 rights = FS_READ | FS_WRITE, u32 flags = 0) {
    int handle = client.open(1, path.c_str(), rights, flags); assert(handle > 0); return handle;
  }
  FileStatV2 metadata(int handle) { FileStatV2 result{}; STATUS(client.stat(handle, &result), S_OK); return result; }
  int mount_extra(bool readonly) {
    assert(!extra); extra = new Backend(readonly); script().add(1, "mnt", NodeKind::Directory);
    PathRef point; OK(resolve(ResolveMode::KernelAbsolute, nullptr, {"/mnt", 4}, point));
    OK(attach_mount(extra->mount, point)); release(point);
    return open("mnt", FS_RIGHTS, OPEN_DIRECTORY);
  }
};
#endif
