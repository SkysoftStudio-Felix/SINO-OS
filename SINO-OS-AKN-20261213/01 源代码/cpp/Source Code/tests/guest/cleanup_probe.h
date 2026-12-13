#ifndef SINO_CLEANUP_PROBE_H
#define SINO_CLEANUP_PROBE_H
namespace cleanupprobe {
static const char* Feed = "/home/user/.cleanup-feed";
volatile u8* output;
volatile bool entered;
u32 timeout;
int reader(void*) {
  entered = true;
  return TerminalReadBlocking(TerminalCurrent(), (void*)output, 1, timeout);
}
int child(const char* mode, int directory = 0) {
  if (streq(mode, "cleanup-dense")) {
    volatile u8* dense = reserve(4096);
    for (u32 i = 0; i < 4096; ++i) { dense[i * PageBytes] = (u8)i; }
    volatile u8* sparse = reserve(65536); sparse[0] = sparse[65535 * PageBytes] = 1;
    PipePair pipes[4];
    for (auto& pair : pipes) { require(PipeCreate(64, &pair) == S_OK, "cleanup owned pipe"); }
    static char bytes[PageBytes];
    const char* names[] = {"cleanup-stage-a", "cleanup-stage-b", "cleanup-stage-c"};
    for (const char* name : names) {
      int file = FileStage(directory, name, 0);
      require(file > 0, "cleanup owned staging object");
      for (u32 i = 0; i < 16; ++i) { require(FileWriteAt(file, i * PageBytes, bytes, PageBytes) == (int)PageBytes, "staging page"); }
    }
    Log("CLEANUP DENSE EXIT\n"); return 0;
  }
  if (streq(mode, "cleanup-gate") || streq(mode, "cleanup-timeout")) {
    int terminal;
    while ((terminal = TerminalCurrent()) <= 0) { Yield(1); }
    require(TerminalMode(terminal, 0) == S_OK, "cleanup gate raw terminal");
    output = reserve(1); output[0] = 0x7c;
    logNumber("CLEANUP OUTPUT ", (u32)output);
    timeout = streq(mode, "cleanup-timeout") ? 10 : 0;
    const int worker = sino::thread::create(reader);
    require(worker > 0, "gated terminal reader");
    while (!entered) { Yield(0); }
    volatile u8* cache = reserve(256);
    for (u32 i = 0; i < 256; ++i) { cache[i * PageBytes] = (u8)i; }
    require(AnonSetPurgeable((void*)cache, true) == S_OK, "gated live cache");
    Log("CLEANUP GATE READY\n");
    while (AnonQuery((void*)cache) != S_CHANGED) { Yield(1); }
    ThreadResult result;
    require(sino::thread::join(worker, &result, 1000) == S_OK, "join gated waiter");
    if (timeout) {
      char byte;
      require(result.code == S_TIMEOUT && output[0] == 0x7c && TerminalRead(terminal, &byte, 1) == 1 && byte == 'Q',
              "timeout preserves output and queued input across gate");
    } else { require(result.code == 1 && output[0] == 'Q', "notification transfers only after gate opens"); }
    require(AnonQuery((void*)cache) == S_CHANGED, "purge publishes complete invalidation");
    Log("CLEANUP GATE PASS\n"); return 0;
  }
  volatile u8* cache = reserve(256);
  for (u32 i = 0; i < 256; ++i) { cache[i * PageBytes] = (u8)i; }
  require(AnonSetPurgeable((void*)cache, true) == S_OK, "cancelable cache");
  Log("CLEANUP CANCEL READY\n"); hold();
}
int start(const char* mode, int directory = 0) {
  const u32 offset = 0;
  RunSpecV2 spec{};
  spec.run = RunSpec{sizeof(spec), 2, 0, (u32)"/boot/reclaim.snx", 1, strlen(mode) + 1,
    (u32)mode, (u32)&offset, 0, 0, 0, 0};
  spec.directory = directory; spec.directory_rights = directory ? FS_RIGHTS : 0;
  return StartRunWithDirectory(&spec);
}
int parent(const char* mode) {
  const bool dense = streq(mode, "cleanup-dense-parent");
  const int directory = dense ? GrantDirectory("/home/user", FS_RIGHTS) : 0;
  require(!dense || directory > 0, "cleanup parent authority");
  const int terminal = dense ? 0 : TerminalCreate(80, 25);
  const int childHandle = start(dense ? "cleanup-dense" : streq(mode, "cleanup-timeout-parent") ? "cleanup-timeout" : "cleanup-gate", directory);
  require(childHandle > 0, "start cleanup child");
  if (!dense) {
    require(terminal > 0 && TerminalForeground(terminal, childHandle) > 0, "gated foreground child");
    char byte;
    while (Read(Feed, &byte, 1) == S_NOTFOUND) { Yield(0); }
    require(TerminalFeed(terminal, TERM_TEXT, "Q", 1, 0) == S_OK, "feed another address space during commit");
    Log("CLEANUP FEED\n");
  }
  RunResult result;
  require(WaitRun(childHandle, &result, 5000) == S_OK && result.completion.reason == PROCESS_EXITED &&
          result.completion.code == 0 && Close(childHandle) == S_OK, "completion waits for cleanup");
  if (dense) {
    PipePair pairs[8];
    for (auto& pair : pairs) { require(PipeCreate(16, &pair) == S_OK, "completion returns every pipe quota"); }
    for (auto& pair : pairs) { require(Close(pair.read) == S_OK && Close(pair.write) == S_OK, "release quota probe"); }
    require(Close(directory) == S_OK, "close cleanup authority");
  } else { require(Close(terminal) == S_OK, "close cleanup terminal"); }
  Log("CLEANUP PARENT PASS\n"); return 0;
}
int main(const char* mode) {
  if (streq(mode, "cleanup-dense-parent") || streq(mode, "cleanup-gate-parent") || streq(mode, "cleanup-timeout-parent")) { return parent(mode); }
  return child(mode, StartDirectory());
}
}
#endif
