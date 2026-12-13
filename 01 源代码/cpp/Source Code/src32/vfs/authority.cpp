#include "authority.h"
#include "internal.h"
#include "../api.h"

namespace vfs {
namespace detail {
struct AuthorityAccess {
  static PathRef& path(DirectoryAuthority& a) { return a.directory_; }
  static const PathRef& path(const DirectoryAuthority& a) { return a.directory_; }
  static u32& maximum(DirectoryAuthority& a) { return a.maximum_; }
  static u32 maximum(const DirectoryAuthority& a) { return a.maximum_; }
  static const DirectoryAuthority*& object(AuthorityContext& c) { return c.object_; }
  static const DirectoryAuthority* object(const AuthorityContext& c) { return c.object_; }
  static u32& rights(AuthorityContext& c) { return c.rights_; }
  static DirectoryAuthority& directory(SystemSource& s) { return s.directory_; }
  static const DirectoryAuthority& directory(const SystemSource& s) { return s.directory_; }
  static NodeRef& console(SystemSource& s) { return s.console_; }
  static const NodeRef& console(const SystemSource& s) { return s.console_; }
  static u64& change(SystemSource& s) { return s.console_change_; }
  static u64 change(const SystemSource& s) { return s.console_change_; }
};
}
using namespace detail;
namespace {
Status object_status(const DirectoryAuthority& object) {
  if (directory_rights(AuthorityAccess::maximum(object)) != Status::Ok) { return Status::BadHandle; }
  Status status = inspect_path(AuthorityAccess::path(object));
  if (status != Status::Ok) { return status; }
  return Access::get(AuthorityAccess::path(object).node)->kind == NodeKind::Directory ? Status::Ok : Status::NotDirectory;
}
Status require(const AuthorityContext& context, u32 needed) {
  const DirectoryAuthority* object = AuthorityAccess::object(context);
  if (!object || directory_rights(context.rights()) != Status::Ok ||
      (context.rights() & ~AuthorityAccess::maximum(*object))) { return Status::BadHandle; }
  Status status = object_status(*object);
  if (status != Status::Ok) { return status; }
  return (context.rights() & needed) == needed ? Status::Ok : Status::BadHandle;
}
Status required_rights(Operation operation, u32& needed) {
  switch (operation) {
    case Operation::Lookup: needed = FS_LOOKUP; break;
    case Operation::Stat: needed = 0; break;
    case Operation::Iterate: needed = FS_ENUM; break;
    case Operation::ReadAt: needed = FS_READ; break;
    case Operation::WriteAt: case Operation::Truncate: needed = FS_WRITE; break;
    case Operation::Create: needed = FS_LOOKUP | FS_CREATE; break;
    case Operation::Remove: needed = FS_LOOKUP | FS_REMOVE; break;
    case Operation::Stage: case Operation::Publish: needed = FS_LOOKUP | FS_CREATE | FS_WRITE; break;
    case Operation::Commit: needed = FS_COMMIT; break;
    // Root is kernel configuration; rename has two different authority sides.
    default: return Status::Invalid;
  }
  return Status::Ok;
}
}
Status directory_rights(u32 requested) {
  return requested && !(requested & ~FS_RIGHTS) ? Status::Ok : Status::Invalid;
}
Status delegation_rights(u32 held, u32 requested) {
  Status status = directory_rights(requested);
  if (status != Status::Ok) { return status; }
  if (directory_rights(held) != Status::Ok || !(held & FS_DELEGATE) || (requested & ~held)) {
    return Status::BadHandle;
  }
  return Status::Ok;
}
Status bind_directory_authority(const PathRef& location, u32 maximum, DirectoryAuthority& out) {
  if (AuthorityAccess::path(out).node.valid() || AuthorityAccess::path(out).mount.valid() ||
      AuthorityAccess::maximum(out)) { return Status::Invalid; }
  Status status = directory_rights(maximum);
  if (status == Status::Ok) { status = inspect_path(location); }
  if (status != Status::Ok) { return status; }
  if (Access::get(location.node)->kind != NodeKind::Directory) { return Status::NotDirectory; }
  status = retain(location, AuthorityAccess::path(out));
  if (status == Status::Ok) { AuthorityAccess::maximum(out) = maximum; }
  return status;
}
Status grant_workspace_root(const PathRef& root, u32 caps, u32 requested, DirectoryAuthority& out) {
  if (!(caps & CAP_HOME)) { return Status::Denied; }
  return bind_directory_authority(root, requested, out);
}
bool directory_authority_empty(const DirectoryAuthority& object) {
  const PathRef& path = AuthorityAccess::path(object);
  return !path.node.valid() && !path.mount.valid() && !AuthorityAccess::maximum(object);
}
Status adopt_directory_authority(PathRef& path, u32 maximum, DirectoryAuthority& out) {
  if (!directory_authority_empty(out)) { return Status::Invalid; }
  Status status = directory_rights(maximum);
  if (status == Status::Ok) { status = inspect_path(path); }
  if (status != Status::Ok) { return status; }
  if (Access::get(path.node)->kind != NodeKind::Directory) { return Status::NotDirectory; }
  take_path(path, AuthorityAccess::path(out)); AuthorityAccess::maximum(out) = maximum;
  return Status::Ok;
}
Status authority_node(const AuthorityContext& context, Operation operation, const NodeRef*& out) {
  Status status = authorize(context, operation);
  if (status == Status::Ok) { out = &AuthorityAccess::path(*AuthorityAccess::object(context)).node; }
  return status;
}
Status authority_context(const DirectoryAuthority& object, u32 rights, AuthorityContext& out) {
  Status status = directory_rights(rights);
  if (status == Status::Ok) { status = object_status(object); }
  if (status != Status::Ok) { return status; }
  if (rights & ~AuthorityAccess::maximum(object)) { return Status::BadHandle; }
  AuthorityAccess::object(out) = &object; AuthorityAccess::rights(out) = rights; return Status::Ok;
}
Status attenuate_authority(const AuthorityContext& source, u32 requested, AuthorityContext& out) {
  Status status = directory_rights(requested);
  if (status == Status::Ok) { status = require(source, requested); }
  if (status != Status::Ok) { return status; }
  AuthorityAccess::object(out) = AuthorityAccess::object(source);
  AuthorityAccess::rights(out) = requested; return Status::Ok;
}
Status delegate_authority(const AuthorityContext& source, u32 requested, AuthorityContext& out) {
  Status status = require(source, 0);
  if (status == Status::Ok) { status = delegation_rights(source.rights(), requested); }
  if (status != Status::Ok) { return status; }
  AuthorityAccess::object(out) = AuthorityAccess::object(source);
  AuthorityAccess::rights(out) = requested; return Status::Ok;
}
Status authorize(const AuthorityContext& context, Operation operation) {
  u32 needed = 0;
  Status status = required_rights(operation, needed);
  return status == Status::Ok ? require(context, needed) : status;
}
Status authorize_rename(const AuthorityContext& source, const AuthorityContext& destination) {
  Status status = require(source, FS_LOOKUP | FS_REMOVE);
  return status == Status::Ok ? require(destination, FS_LOOKUP | FS_CREATE) : status;
}
Status file_authority(u32 held, Operation operation) {
  if (!held || (held & ~(FS_READ | FS_WRITE))) { return Status::BadHandle; }
  u32 needed = 0;
  if (operation == Operation::ReadAt) { needed = FS_READ; }
  else if (operation == Operation::WriteAt || operation == Operation::Truncate) { needed = FS_WRITE; }
  else if (operation != Operation::Stat) { return Status::BadHandle; }
  return (held & needed) == needed ? Status::Ok : Status::BadHandle;
}
Status authority_resolve(const AuthorityContext& context, PathView path, u32 requested, PathRef& out) {
  if (requested & ~FS_RIGHTS) { return Status::Invalid; }
  Status status = require(context, FS_LOOKUP | requested);
  if (status != Status::Ok) { return status; }
  return resolve(ResolveMode::Beneath, &AuthorityAccess::path(*AuthorityAccess::object(context)), path, out);
}
Status authority_parent(const AuthorityContext& context, PathView path, Operation operation, ParentPath& out) {
  Status status = authorize(context, operation);
  if (status == Status::Ok) { status = require(context, FS_LOOKUP); }
  if (status != Status::Ok) { return status; }
  return resolve_parent(ResolveMode::Beneath, &AuthorityAccess::path(*AuthorityAccess::object(context)), path, out);
}
Status open_directory_authority(const AuthorityContext& source, PathView path, u32 requested, DirectoryAuthority& out) {
  Status status = directory_rights(requested);
  if (status != Status::Ok) { return status; }
  if (AuthorityAccess::path(out).node.valid() || AuthorityAccess::path(out).mount.valid() ||
      AuthorityAccess::maximum(out)) { return Status::Invalid; }
  PathRef result;
  status = authority_resolve(source, path, requested, result);
  if (status != Status::Ok) { return status; }
  status = bind_directory_authority(result, requested, out); release(result); return status;
}
void release(DirectoryAuthority& object) {
  release(AuthorityAccess::path(object)); AuthorityAccess::maximum(object) = 0;
}
Status configure_system_source(const PathRef& directory, PathView console, SystemSource& out) {
  if (AuthorityAccess::console(out).valid()) { return Status::Invalid; }
  Status status = bind_directory_authority(directory, FS_READ | FS_LOOKUP, AuthorityAccess::directory(out));
  if (status != Status::Ok) { return status; }
  PathRef program;
  status = resolve(ResolveMode::Beneath, &directory, console, program);
  if (status == Status::Ok && Access::get(program.mount) != Access::get(directory.mount)) { status = Status::Denied; }
  if (status == Status::Ok && Access::get(program.node)->kind != NodeKind::Regular) { status = Status::NotSupported; }
  if (status == Status::Ok) { status = retain(program.node, AuthorityAccess::console(out)); }
  if (status == Status::Ok) { AuthorityAccess::change(out) = Access::get(program.node)->change; }
  release(program);
  if (status != Status::Ok) { release(out); }
  return status;
}
Status resolve_system_program(const SystemSource& source, PathView path, SystemProgram role, PathRef& out) {
  if (out.mount.valid() || out.node.valid()) { return Status::Invalid; }
  if (role != SystemProgram::Program && role != SystemProgram::ConsoleHost) { return Status::Invalid; }
  if (!AuthorityAccess::console(source).valid()) { return Status::BadHandle; }
  AuthorityContext context;
  Status status = authority_context(AuthorityAccess::directory(source), FS_READ | FS_LOOKUP, context);
  if (status != Status::Ok) { return status; }
  PathRef result;
  status = authority_resolve(context, path, FS_READ, result);
  if (status == Status::Ok && Access::get(result.mount) !=
      Access::get(AuthorityAccess::path(AuthorityAccess::directory(source)).mount)) { status = Status::Denied; }
  if (status == Status::Ok && Access::get(result.node)->kind != NodeKind::Regular) { status = Status::NotSupported; }
  if (status == Status::Ok && role == SystemProgram::ConsoleHost) {
    if (Access::get(result.node) != Access::get(AuthorityAccess::console(source))) { status = Status::Denied; }
    else if (Access::get(result.node)->change != AuthorityAccess::change(source)) { status = Status::Changed; }
  }
  if (status == Status::Ok) { take_path(result, out); }
  release(result); return status;
}
void release(SystemSource& source) {
  release(AuthorityAccess::console(source)); release(AuthorityAccess::directory(source)); AuthorityAccess::change(source) = 0;
}
}
