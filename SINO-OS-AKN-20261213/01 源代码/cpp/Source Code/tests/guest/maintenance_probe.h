#ifndef SINO_MAINTENANCE_PROBE_H
#define SINO_MAINTENANCE_PROBE_H
namespace maintenanceprobe {
volatile bool stop;
volatile u8* noise;
volatile u32 touched;
volatile u8* changingCache;
int invalidate(void*) {
  while (!stop) {
    require(AnonLock((void*)changingCache) == S_OK, "lock indexed candidate");
    Yield(0);
    require(AnonUnlock((void*)changingCache) == S_OK, "unlock indexed candidate");
    ++touched; Yield(0);
  }
  return 0;
}
int churn(void*) {
  for (u32 i = 0; i < 4096 && !stop; ++i) {
    noise[i * PageBytes] = (u8)i;
    touched = i + 1;
    Yield(0);
  }
  while (!stop) { Yield(0); }
  return 0;
}
int main(const char* mode) {
  const bool sparse = streq(mode, "budget-sparse"), changing = streq(mode, "budget-churn");
  const bool fair = streq(mode, "budget-fair");
  const bool invalid = streq(mode, "budget-invalid");
  require(sparse || changing || fair || invalid, "known maintenance probe mode");
  const u32 pages = sparse ? 65536 : changing ? 1536 : 512;
  volatile u8* cache = reserve(pages);
  if (sparse) {
    cache[0] = cache[1024 * PageBytes] = cache[8192 * PageBytes] = cache[(pages - 1) * PageBytes] = 0x5a;
  } else {
    for (u32 i = 0; i < pages; ++i) { cache[i * PageBytes] = (u8)i; }
  }
  require(AnonSetPurgeable((void*)cache, true) == S_OK, "maintenance cache index");
  int helper = 0;
  if (changing || fair) {
    noise = reserve(4096);
    if (fair) { noise[0] = 1; }
    helper = sino::thread::create(churn);
    require(helper > 0, "maintenance concurrent mapping worker");
  }
  if (invalid) {
    changingCache = reserve(1536);
    for (u32 i = 0; i < 1536; ++i) { changingCache[i * PageBytes] = (u8)i; }
    require(AnonSetPurgeable((void*)changingCache, true) == S_OK, "mutable competing candidate");
    helper = sino::thread::create(invalidate);
    require(helper > 0, "candidate invalidation worker");
  }
  logNumber("BUDGET READY ", pages);
  const u32 begin = StreamTicks();
  while (AnonQuery((void*)cache) != S_CHANGED) {
    require(StreamTicks() - begin < 800, "candidate must progress despite other VMA faults");
    Yield(0);
  }
  stop = true;
  if (helper) {
    ThreadResult result;
    require(sino::thread::join(helper, &result, 100) == S_OK && !result.code && touched,
            "unrelated ready thread progressed during maintenance");
  }
  if (invalid) {
    require(AnonQuery((void*)changingCache) == S_OK && changingCache[PageBytes] == 1,
            "unstable candidate retains data while the stable range is reclaimed");
  }
  logNumber("BUDGET CHURN ", touched);
  Log("BUDGET PASS "); Log(mode); Log("\n");
  return 0;
}
}
#endif
