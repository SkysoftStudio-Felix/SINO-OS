#ifndef SINO_VFS_INTERNAL_H
#define SINO_VFS_INTERNAL_H
#include "backend.h"

namespace vfs::detail {
struct Sequence {
  u64 last = 0;
  bool available(u32 count, u64 limit = ~0ull) const {
    return last <= limit && (u64)count <= limit - last;
  }
  Status take(u32 count, u64& first, u64 limit = ~0ull) {
    if (!count || !available(count, limit)) { return Status::Limit; }
    first = last + 1; last += count; return Status::Ok;
  }
};
struct ReferenceCount {
  u32 value = 0;
  Status retain(u32 limit = ~0u) {
    if (value >= limit) { return Status::Limit; }
    ++value; return Status::Ok;
  }
};
struct Node;
struct Mount {
  const BackendOps* ops;
  void* context;
  u64 id, root_key;
  Sequence changes;
  ReferenceCount refs;
  Node* nodes;
  u32 slot;
  bool readonly, attached;
  PathRef covered;
};
struct Node {
  Mount* mount;
  Node* previous;
  Node* next;
  u64 key, instance, change, directory_change;
  NodeKind kind;
  ReferenceCount refs;
  bool changing;
};
struct Registry {
  Mount* slots[MountCapacity];
  Sequence mounts, instances;
  Mount* namespace_root;
};
extern Registry registry;
struct Access {
  template<typename T> static T* get(const Reference<T>& ref) { return ref.pointer_; }
  template<typename T> static void set(Reference<T>& ref, T* pointer) { ref.pointer_ = pointer; }
  static NodeRef& node(ChangeTicket& t) { return t.node_; }
  static u64& change(ChangeTicket& t) { return t.change_; }
  static u64& directory(ChangeTicket& t) { return t.directory_; }
  static NodeRef& parent(Observation& o) { return o.parent_; }
  static const NodeRef& parent(const Observation& o) { return o.parent_; }
  static NodeRef& target(Observation& o) { return o.target_; }
  static const NodeRef& target(const Observation& o) { return o.target_; }
  static Name name(const Observation& o) { return {o.name_, o.length_}; }
  static void name(Observation& o, Name name) {
    for (u32 i = 0; i < name.length; ++i) { o.name_[i] = name.bytes[i]; }
    o.length_ = name.length;
  }
  static u64& change(Observation& o) { return o.change_; }
  static u64 change(const Observation& o) { return o.change_; }
  static Expectation& expectation(Observation& o) { return o.expectation_; }
  static Expectation expectation(const Observation& o) { return o.expectation_; }
  static Node*& reserved(NodeReservation& r) { return r.node_; }
  static Observation& observation(Stage& s) { return s.observation_; }
  static NodeRef& data(Stage& s) { return s.data_; }
  static const NodeRef& data(const Stage& s) { return s.data_; }
  static u64& published_change(Stage& s) { return s.published_change_; }
  static u64 published_change(const Stage& s) { return s.published_change_; }
  static u64& commit_sequence(Stage& s) { return s.commit_sequence_; }
  static u64 commit_sequence(const Stage& s) { return s.commit_sequence_; }
  static bool& published(Stage& s) { return s.published_; }
  static bool published(const Stage& s) { return s.published_; }
  static bool& durable(Stage& s) { return s.durable_; }
  static bool durable(const Stage& s) { return s.durable_; }
};
Status acquire(Mount&, u64 key, NodeRef&);
Status valid_name(Name);
bool valid_kind(NodeKind);
Status inspect_path(const PathRef&, bool require_attached = true);
Status path_for(Mount&, u64 key, PathRef&);
void take_path(PathRef& source, PathRef& empty_output);
bool same_path(const PathRef&, const PathRef&);
Mount* covering_mount(const PathRef&);
Status follow_mounts(PathRef&);
Status parent_path(const PathRef&, PathRef&);
Status visible_path(const PathRef&);
Status adopt_node(NodeReservation&, const CreatedNode&, NodeRef&);
}
#endif
