#include "open_file.h"
#include "internal.h"
#include "../api.h"
#include "../mm/kmalloc.h"

// Explicitly start C++ member lifetimes in the reserved kernel allocation.
// This tagged placement form requires no host <new> or allocation runtime.
namespace { struct OpenStorage {}; }
void* operator new(decltype(sizeof(0)), void* storage, OpenStorage) noexcept { return storage; }

namespace vfs {
namespace detail {
struct OpenFileAccess {
  static bool rights(BindingKind kind, u32 maximum) {
    if (kind == BindingKind::Directory) { return directory_rights(maximum) == Status::Ok; }
    if (kind == BindingKind::File) { return file_authority(maximum, Operation::Stat) == Status::Ok; }
    return kind == BindingKind::Stage && maximum && !(maximum & ~(FS_READ | FS_WRITE | FS_COMMIT));
  }
  static Status allocate(BindingKind kind, u32 maximum, OpenCleanup& cleanup, CloseNotice notice, OpenFile*& out) {
    if (out || !rights(kind, maximum)) { return Status::Invalid; }
    bool any = cleanup.context || cleanup.step || cleanup.finish || cleanup.failed;
    if (any && (!cleanup.context || !cleanup.step || !cleanup.finish || !cleanup.failed)) { return Status::Invalid; }
    void* storage = kzalloc(sizeof(OpenFile));
    if (!storage) { return Status::NoMemory; }
    auto* file = new (storage, OpenStorage{}) OpenFile{};
    file->kind_ = kind; file->phase_ = OpenPhase::Reserved; file->maximum_ = maximum;
    file->cleanup_ = cleanup; file->notice_ = notice; file->error_ = Status::Ok;
    cleanup = {}; out = file; return Status::Ok;
  }
  static Status reservation(OpenFile& f, u32 handle, ReservedOpen& out) {
    if (f.phase_ != OpenPhase::Reserved) { return Status::Closed; }
    if (!handle || handle > 0x7fffffffu || out.token || out.file || out.directory || out.staging || out.handle) { return Status::Invalid; }
    if (f.file_.valid() || !directory_authority_empty(f.directory_) || Access::data(f.stage_).valid() ||
        Access::parent(Access::observation(f.stage_)).valid()) { return Status::Invalid; }
    out = {&f, handle, &f.file_, &f.directory_, &f.stage_}; return Status::Ok;
  }
  static bool publish(OpenFile& f) {
    if (f.phase_ != OpenPhase::Reserved) { return false; }
    const NodeRef* node = nullptr;
    if (f.kind_ == BindingKind::Directory) {
      AuthorityContext context;
      if (authority_context(f.directory_, f.maximum_, context) != Status::Ok ||
          authority_node(context, Operation::Stat, node) != Status::Ok) { return false; }
    } else { node = f.kind_ == BindingKind::File ? &f.file_ : &Access::data(f.stage_); }
    if (!node || !node->valid() || Access::get(*node)->kind !=
        (f.kind_ == BindingKind::Directory ? NodeKind::Directory : NodeKind::Regular)) { return false; }
    f.observed_change_ = Access::get(*node)->change; f.phase_ = OpenPhase::Live; return true;
  }
  static Status binding(OpenFile& f, u32 held, void* lease, RequestBinding& out) {
    if (f.phase_ != OpenPhase::Live) { return Status::BadHandle; }
    if (!lease || out.lease || out.directory || out.file || out.staging) { return Status::Invalid; }
    if (!rights(f.kind_, held) || (held & ~f.maximum_)) { return Status::BadHandle; }
    out = {f.kind_, held, &f.directory_, &f.file_, &f.stage_, lease}; return Status::Ok;
  }
  static Status observe(OpenFile& f, u32 held, const NodeRef*& node, u64& change) {
    if (f.phase_ != OpenPhase::Live || f.kind_ != BindingKind::File ||
        file_authority(held, Operation::Stat) != Status::Ok || (held & ~f.maximum_)) { return Status::BadHandle; }
    f.observed_change_ = Access::get(f.file_)->change; node = &f.file_; change = f.observed_change_; return Status::Ok;
  }
  static void close(OpenFile* f) {
    if (!f || f->phase_ == OpenPhase::Closing) { return; }
    bool visible = f->phase_ == OpenPhase::Live;
    f->phase_ = OpenPhase::Closing;
    f->directory_.maximum_ = 0; // Revoke a borrowed directory view before notification.
    CloseNotice notice = f->notice_; f->notice_ = {};
    if (visible && notice.notify) { notice.notify(notice.context); }
  }
  static bool references(OpenFile& f, mm::MaintenanceBudget& budget) {
    while (f.reference_cursor_ < 6) {
      if (!budget.available(2)) { return false; }
      budget.take(mm::MaintenanceWork::Validate);
      if (f.reference_cursor_ == 2) {
        if (f.directory_.directory_.mount.valid()) {
          budget.take(mm::MaintenanceWork::Reference); release(f.directory_.directory_.mount);
        }
      } else {
        NodeRef* ref = nullptr;
        switch (f.reference_cursor_) {
          case 0: ref = &f.file_; break;
          case 1: ref = &f.directory_.directory_.node; break;
          case 3: ref = &Access::parent(Access::observation(f.stage_)); break;
          case 4: ref = &Access::target(Access::observation(f.stage_)); break;
          case 5: ref = &Access::data(f.stage_); break;
          default: break;
        }
        if (ref && ref->valid()) { budget.take(mm::MaintenanceWork::Reference); release(*ref); }
      }
      ++f.reference_cursor_;
    }
    return true;
  }
  static bool step(OpenFile*& owned, u32& cursor, mm::MaintenanceBudget& budget, Status& error) {
    if (!owned) { return true; }
    OpenFile& f = *owned; close(&f); error = f.error_;
    // Phase 0: bulk resources. Each invocation either consumes the shared
    // allowance, makes paid cursor progress, completes, or reports one error.
    if (f.release_phase_ == 0) {
      if (f.cleanup_.context) {
        if (!budget.take(mm::MaintenanceWork::Validate)) { return false; }
        u32 before = cursor, used = budget.used;
        CleanupProgress result = f.cleanup_.step(f.cleanup_.context, cursor, budget);
        bool moved = cursor > before && budget.used > used;
        bool yield = result.needed && result.needed < mm::MaintenanceBudget::Turn && !budget.available(result.needed);
        if (result.status == Status::Ok && (cursor < before ||
            (!result.done && !moved && !yield) || (cursor != before && budget.used == used))) {
          result.status = Status::Corrupt;
        }
        if (result.status != Status::Ok) {
          f.error_ = result.status; error = result.status; f.release_phase_ = 1;
        } else if (!result.done) { return false; }
        else { f.release_phase_ = 2; }
      } else { f.release_phase_ = 3; }
    }
    // Phase 1: no retry after failure. The reserved record owns independent pins
    // before this bounded transfer; keep our pins until the transfer completes.
    if (f.release_phase_ == 1) {
      if (!budget.take(mm::MaintenanceWork::Reference)) { return false; }
      OpenCleanup job = f.cleanup_; f.cleanup_ = {}; f.release_phase_ = 3;
      job.failed(job.context, f.error_);
    }
    // Phase 2: successful fixed-size context disposal, never a bulk destructor.
    if (f.release_phase_ == 2) {
      if (!budget.take(mm::MaintenanceWork::Unmap)) { return false; }
      OpenCleanup job = f.cleanup_; f.cleanup_ = {}; f.release_phase_ = 3;
      job.finish(job.context);
    }
    if (f.release_phase_ == 3) {
      if (!references(f, budget)) { return false; }
      f.release_phase_ = 4;
    }
    if (!budget.take(mm::MaintenanceWork::Unmap)) { return false; }
    error = f.error_; owned = nullptr; kfree(&f); return true;
  }
};
}
Status allocate_open_file(BindingKind kind, u32 maximum, OpenCleanup& cleanup, CloseNotice notice, OpenFile*& out) {
  return detail::OpenFileAccess::allocate(kind, maximum, cleanup, notice, out);
}
Status open_file_reservation(OpenFile& file, u32 handle, ReservedOpen& out) {
  return detail::OpenFileAccess::reservation(file, handle, out);
}
bool publish_open_file(OpenFile& file) { return detail::OpenFileAccess::publish(file); }
Status open_file_binding(OpenFile& file, u32 held, void* lease, RequestBinding& out) {
  return detail::OpenFileAccess::binding(file, held, lease, out);
}
Status observe_open_file(OpenFile& file, u32 held, const NodeRef*& node, u64& change) {
  return detail::OpenFileAccess::observe(file, held, node, change);
}
void close_open_file(OpenFile* file) { detail::OpenFileAccess::close(file); }
bool release_open_file_step(OpenFile*& file, u32& cursor, mm::MaintenanceBudget& budget, Status& error) {
  return detail::OpenFileAccess::step(file, cursor, budget, error);
}
}
