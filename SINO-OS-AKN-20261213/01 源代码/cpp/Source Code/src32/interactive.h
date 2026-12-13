#ifndef SINO_INTERACTIVE_ABI_H
#define SINO_INTERACTIVE_ABI_H
#include "api.h"
#ifdef __cplusplus
extern "C" {
#endif
#define TERM_INTERRUPT 7u
enum { IX_SHELL = 3, IX_COMMAND = 4, IX_READTOOLS = 5, IX_WRITETOOLS = 6 };
#define IX_BOOTTOOLS 7u
#define IX_BOOTCOPY 8u
enum { IX_START = 12, IX_REQUEST, IX_SUBMIT, IX_RESULT, IX_FINISH };
#define IX_RESULT_BLOCK 0x80000000u /* extra: flag | timeout ticks */
typedef struct {
  u32 size, version, program, id, argc, bytes, rights;
  u32 offsets[16];
  char argv[1024];
} InteractiveSpec;
typedef struct {
  u32 size, version, id;
  i32 status;
  ProcessCompletion completion;
} InteractiveResult;
static_assert(sizeof(InteractiveSpec) == 1116, "interactive request ABI");
static_assert(sizeof(InteractiveResult) == 48, "interactive result ABI");
#ifdef __cplusplus
}
#endif
#endif
