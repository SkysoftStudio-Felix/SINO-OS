#include "internal.h"

namespace vfs {
using namespace detail;
Status observe(const NodeRef& parent, Name name, Expectation expectation,
               const NodeRef* file, u64 expected_change, Observation& out) {
  if (Access::parent(out).valid() || Access::target(out).valid()) { return Status::Invalid; }
  if (expectation != Expectation::Present && expectation != Expectation::Absent) { return Status::Invalid; }
  Node* observed = nullptr;
  if (expectation == Expectation::Present) {
    observed = file ? Access::get(*file) : nullptr;
    if (!observed) { return Status::BadHandle; }
    if (observed->kind == NodeKind::Directory) { return Status::IsDirectory; }
    if (observed->kind != NodeKind::Regular) { return Status::NotSupported; }
    if (!expected_change) { return Status::Invalid; }
  } else if (file || expected_change) { return Status::Invalid; }
  Node* directory = Access::get(parent);
  if (!directory) { return Status::BadHandle; }
  if (directory->kind != NodeKind::Directory) { return Status::NotDirectory; }
  if (directory->mount->readonly) { return Status::ReadOnly; }
  Status status = valid_name(name);
  if (status != Status::Ok) { return status; }
  NodeRef current;
  status = lookup(parent, name, current);
  if (expectation == Expectation::Absent) {
    if (status == Status::Ok) { release(current); return Status::Changed; }
    if (status != Status::NotFound) { return status; }
  } else {
    if (status == Status::NotFound) { return Status::Changed; }
    if (status != Status::Ok) { return status; }
    Node* target = Access::get(current);
    bool matches = target == observed && target->change == expected_change;
    release(current);
    if (!matches) { return Status::Changed; }
  }
  status = retain(parent, Access::parent(out));
  if (status != Status::Ok) { return status; }
  if (observed) {
    status = retain(*file, Access::target(out));
    if (status != Status::Ok) { release(Access::parent(out)); return status; }
  }
  Access::name(out, name); Access::change(out) = expected_change;
  Access::expectation(out) = expectation;
  return Status::Ok;
}
Status check_observation(const Observation& observation) {
  const NodeRef& parent = Access::parent(observation);
  if (!parent.valid()) { return Status::BadHandle; }
  NodeRef current;
  Status status = lookup(parent, Access::name(observation), current);
  if (Access::expectation(observation) == Expectation::Absent) {
    if (status == Status::NotFound) { return Status::Ok; }
    if (status == Status::Ok) { release(current); return Status::Changed; }
    return status;
  }
  if (status == Status::NotFound) { return Status::Changed; }
  if (status != Status::Ok) { return status; }
  Node* target = Access::get(current);
  bool matches = target == Access::get(Access::target(observation)) && target->change == Access::change(observation);
  release(current);
  return matches ? Status::Ok : Status::Changed;
}
void release(Observation& observation) {
  release(Access::target(observation)); release(Access::parent(observation));
  Access::change(observation) = 0;
}
}
