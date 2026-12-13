#ifndef SINO_MM_RANGE_H
#define SINO_MM_RANGE_H
#include "address_space.h"
#include "maintenance.h"
namespace mm {
struct RangeHooks {
  void* owner;
  void (*detaching)(void*, VmaNode&);
  void (*attached)(void*, VmaNode&);
};
// The caller owns the AddressSpace gate and dispatches this job under its budget.
void begin_range(AddressSpace& space, RangeRequest request, u32 initiator);
bool range_step(AddressSpace& space, MaintenanceBudget& budget, const RangeHooks& hooks);
bool range_abort_step(AddressSpace& space, MaintenanceBudget& budget);
void range_selftest();
}
#endif
