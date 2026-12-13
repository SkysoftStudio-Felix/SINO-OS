#ifndef SINO_RANGE_PROBE_H
#define SINO_RANGE_PROBE_H
namespace rangeprobe {
constexpr u32 Pages = 2048;
const char* Feed = "/home/user/.range-feed";
volatile u8* output;
volatile bool entered;
u32 timeout;
int reader(void*) { entered = true; return TerminalReadBlocking(TerminalCurrent(), (void*)output, 1, timeout); }
int child(const char* mode) {
  auto* data = reserve(Pages);
  for (u32 i = 0; i < Pages; ++i) { data[i * PageBytes] = (u8)(i ^ 0x61); }
  if (streq(mode, "range-metadata")) {
    for (u32 i = 1; i < 16; i += 2) { require(sino::mprotect((void*)(data + i * PageBytes), PageBytes, MemoryProtection::Read) == S_OK, "prepare fragmented metadata exit"); }
  }
  const bool gate = streq(mode, "range-gate") || streq(mode, "range-timeout");
  int worker = 0, terminal = 0;
  if (gate) {
    while ((terminal = TerminalCurrent()) <= 0) { Yield(1); }
    require(TerminalMode(terminal, 0) == S_OK, "range raw terminal");
    output = reserve(1); output[0] = 0x7c; logNumber("RANGE OUTPUT ", (u32)output);
    timeout = streq(mode, "range-timeout") ? 100 : 0;
    worker = sino::thread::create(reader); require(worker > 0, "range gate waiter");
    while (!entered) { Yield(0); }
  }
  Log("RANGE READY\n"); Yield(20);
  if (streq(mode, "range-unmap")) { require(AnonUnmap((void*)data) == S_OK, "large unmap commit"); }
  else if (streq(mode, "range-rollback")) {
    require(sino::mprotect((void*)(data + PageBytes), (Pages - 2) * PageBytes, MemoryProtection::Read) == S_LIMIT,
            "prepare allocation failure rolls back");
    for (u32 i = 0; i < Pages; ++i) { require(data[i * PageBytes] == (u8)(i ^ 0x61), "rollback retains original data"); data[i * PageBytes] ^= 1; }
    Log("RANGE ROLLBACK PASS\n"); return 0;
  } else {
    require(sino::mprotect((void*)data, Pages * PageBytes, MemoryProtection::Read) == S_OK &&
            QueryStartInfo((StartInfo*)data) == S_INVALID, "protection publishes only after complete");
    for (u32 i = 0; i < Pages; ++i) { require(data[i * PageBytes] == (u8)(i ^ 0x61), "range operation preserves contents"); }
  }
  if (gate) {
    ThreadResult result;
    require(sino::thread::join(worker, &result, 1000) == S_OK, "gated read joins after commit");
    if (timeout) {
      char byte;
      require(result.code == S_TIMEOUT && output[0] == 0x7c && TerminalRead(terminal, &byte, 1) == 1 && byte == 'Q',
              "original deadline expires while the range gate is closed");
    } else { require(result.code == 1 && output[0] == 'Q', "notification transfers after range commit"); }
    Log("RANGE GATE PASS\n");
  }
  Log("RANGE PASS\n"); return 0;
}
int parent(const char* mode) {
  const char* childMode = streq(mode, "range-timeout-parent") ? "range-timeout" : "range-gate";
  const u32 offset = 0;
  RunSpec spec{sizeof(spec), 1, 0, (u32)"/boot/reclaim.snx", 1, strlen(childMode) + 1,
              (u32)childMode, (u32)&offset, 0, 0, 0, 0};
  const int terminal = TerminalCreate(80, 25), handle = StartRun(&spec);
  require(terminal > 0 && handle > 0 && TerminalForeground(terminal, handle) > 0, "range child foreground");
  char byte;
  while (Read(Feed, &byte, 1) == S_NOTFOUND) { Yield(0); }
  require(TerminalFeed(terminal, TERM_TEXT, "Q", 1, 0) == S_OK, "notify gated range from another address space");
  Log("RANGE FED\n");
  RunResult result;
  require(WaitRun(handle, &result, 5000) == S_OK && result.completion.reason == PROCESS_EXITED && result.completion.code == 0 &&
          Close(handle) == S_OK && Close(terminal) == S_OK, "range child completes after cleanup");
  Log("RANGE PARENT PASS\n"); return 0;
}
int main(const char* mode) {
  require(streq(mode, "range-gate-parent") || streq(mode, "range-timeout-parent") ||
          streq(mode, "range-gate") || streq(mode, "range-timeout") || streq(mode, "range-rollback") ||
          streq(mode, "range-cancel") || streq(mode, "range-unmap") || streq(mode, "range-metadata"), "known range probe mode");
  if (streq(mode, "range-gate-parent") || streq(mode, "range-timeout-parent")) { return parent(mode); }
  return child(mode);
}
}
#endif
