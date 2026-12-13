#include "internal.h"
#include "../mm/kmalloc.h"

namespace vfs {
using namespace detail;
namespace detail {
Status parent_path(const PathRef& source, PathRef& out) {
  Status status = inspect_path(source);
  if (status != Status::Ok) { return status; }
  const PathRef* base = &source;
  Node* node = Access::get(base->node);
  if (node->kind != NodeKind::Directory) { return Status::NotDirectory; }
  if (node->key == node->mount->root_key) {
    if (node->mount == registry.namespace_root) { return retain(source, out); }
    base = &node->mount->covered;
    status = inspect_path(*base);
    if (status != Status::Ok) { return Status::Corrupt; }
    node = Access::get(base->node);
  }
  Mount& mount = *node->mount;
  if (!mount.ops->parent) { return Status::NotSupported; }
  u64 key = 0;
  status = mount.ops->parent(mount.context, node->key, key);
  if (status != Status::Ok) { return status; }
  if (key == node->key) { return Status::Loop; }
  status = path_for(mount, key, out);
  if (status != Status::Ok) { return status; }
  if (Access::get(out.node)->kind != NodeKind::Directory) { release(out); return Status::Corrupt; }
  return Status::Ok;
}
Status visible_path(const PathRef& source) {
  PathRef current;
  Status status = retain(source, current);
  if (status != Status::Ok) { return status; }
  for (u32 steps = 0; steps < ParentWalkLimit; ++steps) {
    if (covering_mount(current)) { status = Status::Busy; break; }
    Node* node = Access::get(current.node);
    if (node->mount == registry.namespace_root && node->key == node->mount->root_key) {
      status = Status::Ok; break;
    }
    PathRef next;
    status = parent_path(current, next);
    if (status != Status::Ok) { break; }
    release(current); take_path(next, current);
    status = Status::Loop;
  }
  release(current); return status;
}
}
namespace {
// This frame stores ownership only. Components borrow the caller's prepared
// path bytes for this synchronous request, never for a deferred cleanup task.
struct WalkFrame { PathRef path; };
struct Walk {
  WalkFrame* frames;
  u32 used, capacity;
  ResolveMode mode;
};
void clear(Walk& walk) {
  while (walk.used) { release(walk.frames[--walk.used].path); }
  kfree(walk.frames); walk.frames = nullptr;
}
Status validate(PathView path, u32& components) {
  if (!path.bytes || !path.length) { return Status::Invalid; }
  if (path.length >= PathBytes) { return Status::NameTooLong; }
  components = 0;
  u32 component_bytes = 0;
  for (u32 i = 0; i < path.length; ++i) {
    if (!path.bytes[i]) { return Status::Invalid; }
    if (path.bytes[i] == '/') { component_bytes = 0; }
    else if (++component_bytes > NameMax) { return Status::NameTooLong; }
    if (path.bytes[i] != '/' && (!i || path.bytes[i - 1] == '/')) { ++components; }
  }
  return Status::Ok;
}
Status begin(ResolveMode mode, const PathRef* anchor, u32 components, Walk& walk) {
  if (mode != ResolveMode::KernelAbsolute && mode != ResolveMode::Beneath) { return Status::Invalid; }
  if (mode == ResolveMode::KernelAbsolute) {
    if (anchor) { return Status::Invalid; }
  } else {
    if (!anchor) { return Status::BadHandle; }
    Status status = inspect_path(*anchor);
    if (status != Status::Ok) { return status; }
    if (Access::get(anchor->node)->kind != NodeKind::Directory) { return Status::NotDirectory; }
  }
  // At most 2048 components fit in 4095 bytes. Allocate only the actual request
  // depth bound, so even a maximum path never consumes the 32 KiB entry stack.
  walk.capacity = components + 1;
  walk.frames = static_cast<WalkFrame*>(kzalloc(walk.capacity * sizeof(WalkFrame)));
  if (!walk.frames) { return Status::NoMemory; }
  walk.mode = mode;
  Status status = mode == ResolveMode::KernelAbsolute ? namespace_root(walk.frames[0].path) :
      retain(*anchor, walk.frames[0].path);
  if (status != Status::Ok) { clear(walk); return status; }
  walk.used = 1;
  status = follow_mounts(walk.frames[0].path);
  if (status != Status::Ok) { clear(walk); }
  return status;
}
bool dot(Name name) { return name.length == 1 && name.bytes[0] == '.'; }
bool dotdot(Name name) { return name.length == 2 && name.bytes[0] == '.' && name.bytes[1] == '.'; }
Status step(Walk& walk, Name name) {
  PathRef& current = walk.frames[walk.used - 1].path;
  if (Access::get(current.node)->kind != NodeKind::Directory) { return Status::NotDirectory; }
  if (dot(name)) { return Status::Ok; }
  if (dotdot(name)) {
    if (walk.used == 1) { return walk.mode == ResolveMode::Beneath ? Status::Denied : Status::Ok; }
    release(walk.frames[--walk.used].path); return Status::Ok;
  }
  if (walk.used == walk.capacity) { return Status::Loop; }
  PathRef next;
  Status status = lookup(current.node, name, next.node);
  if (status != Status::Ok) { return status; }
  status = retain(current.mount, next.mount);
  if (status == Status::Ok) { status = follow_mounts(next); }
  if (status != Status::Ok) { release(next); return status; }
  Node* child = Access::get(next.node);
  // Symlink traversal is not implemented; do not mistake it for ENOENT or a
  // directory. A separate readlink/follow mechanism can be introduced later.
  if (child->kind == NodeKind::Symlink) { release(next); return Status::NotSupported; }
  if (child->kind == NodeKind::Directory) {
    for (u32 i = 0; i < walk.used; ++i) {
      if (same_path(next, walk.frames[i].path)) { release(next); return Status::Loop; }
    }
  }
  take_path(next, walk.frames[walk.used++].path); return Status::Ok;
}
Status walk_path(ResolveMode mode, const PathRef* anchor, PathView path,
                 PathRef* result, ParentPath* parent) {
  u32 components = 0;
  Status status = validate(path, components);
  if (status != Status::Ok) { return status; }
  if (mode == ResolveMode::KernelAbsolute && path.bytes[0] != '/') { return Status::Invalid; }
  if (mode == ResolveMode::Beneath && path.bytes[0] == '/') { return Status::Invalid; }
  Walk walk{};
  status = begin(mode, anchor, components, walk);
  if (status != Status::Ok) { return status; }
  u32 cursor = 0;
  bool final_parent = false;
  while (cursor < path.length) {
    while (cursor < path.length && path.bytes[cursor] == '/') { ++cursor; }
    if (cursor == path.length) { break; }
    u32 start = cursor;
    while (cursor < path.length && path.bytes[cursor] != '/') { ++cursor; }
    Name name{path.bytes + start, cursor - start};
    u32 after = cursor;
    while (after < path.length && path.bytes[after] == '/') { ++after; }
    if (parent && after == path.length) {
      PathRef& current = walk.frames[walk.used - 1].path;
      if (Access::get(current.node)->kind != NodeKind::Directory) { status = Status::NotDirectory; break; }
      status = valid_name(name);
      if (status != Status::Ok) { break; }
      take_path(current, parent->parent);
      for (u32 i = 0; i < name.length; ++i) { parent->final_name[i] = name.bytes[i]; }
      parent->name_length = name.length; parent->require_directory = cursor < path.length;
      final_parent = true; break;
    }
    status = step(walk, name);
    if (status != Status::Ok) { break; }
    cursor = after;
  }
  if (status == Status::Ok) {
    if (parent) {
      if (!final_parent) { status = Status::Busy; } // Namespace root has no mutable final name.
    } else {
      PathRef& current = walk.frames[walk.used - 1].path;
      if (path.bytes[path.length - 1] == '/' && Access::get(current.node)->kind != NodeKind::Directory) {
        status = Status::NotDirectory;
      } else { take_path(current, *result); }
    }
  }
  clear(walk); return status;
}
}
Status validate_path(PathView path) { u32 components = 0; return validate(path, components); }
Status resolve(ResolveMode mode, const PathRef* anchor, PathView path, PathRef& out) {
  if (out.mount.valid() || out.node.valid()) { return Status::Invalid; }
  return walk_path(mode, anchor, path, &out, nullptr);
}
Status resolve_parent(ResolveMode mode, const PathRef* anchor, PathView path, ParentPath& out) {
  if (out.parent.mount.valid() || out.parent.node.valid() || out.name_length) { return Status::Invalid; }
  return walk_path(mode, anchor, path, nullptr, &out);
}
void release(ParentPath& parent) {
  release(parent.parent); parent.name_length = 0; parent.require_directory = false;
}
Status namespace_change_status(const NodeRef& ref) {
  Node* node = Access::get(ref);
  if (!node) { return Status::BadHandle; }
  if (node->key == node->mount->root_key) { return Status::Busy; }
  for (Mount* mount : registry.slots) {
    if (mount && mount->attached && Access::get(mount->covered.node) == node) { return Status::Busy; }
  }
  if (node->kind == NodeKind::Directory && node->refs.value > 1) { return Status::Busy; }
  return Status::Ok;
}
Status directory_move_status(const PathRef& source, const PathRef& destination) {
  Status status = inspect_path(source);
  if (status != Status::Ok) { return status; }
  status = inspect_path(destination);
  if (status != Status::Ok) { return status; }
  if (Access::get(source.mount) != Access::get(destination.mount)) { return Status::CrossDevice; }
  if (Access::get(source.node)->kind != NodeKind::Directory ||
      Access::get(destination.node)->kind != NodeKind::Directory) { return Status::NotDirectory; }
  if (same_path(source, destination)) { return Status::Invalid; }
  status = namespace_change_status(source.node);
  if (status != Status::Ok) { return status; }
  PathRef current;
  status = retain(destination, current);
  if (status != Status::Ok) { return status; }
  for (u32 steps = 0; steps < ParentWalkLimit; ++steps) {
    if (same_path(source, current)) { status = Status::Invalid; break; }
    Node* node = Access::get(current.node);
    if (node->mount == registry.namespace_root && node->key == node->mount->root_key) {
      status = Status::Ok; break;
    }
    PathRef next;
    status = parent_path(current, next);
    if (status != Status::Ok) { break; }
    release(current); take_path(next, current); status = Status::Loop;
  }
  release(current); return status;
}
}
