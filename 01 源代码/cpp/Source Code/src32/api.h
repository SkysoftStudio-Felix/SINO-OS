#ifndef SINO_API_H
#define SINO_API_H
/* Values are shared with separately linked Ring 3 programs. */
#include "types.h"
#ifdef __cplusplus
extern "C" {
#endif
#define MAX_FILE 65536u
enum {
  S_OK = 0,
  S_INVALID = -1,
  S_NOMEM = -2,
  S_DENIED = -3,
  S_NOTFOUND = -4,
  S_BUSY = -5,
  S_AGAIN = -6,
  S_IO = -7,
  S_LIMIT = -8,
  S_BADHANDLE = -9,
  S_EXISTS = -10,
  S_CHANGED = -11,
  S_CLOSED = -12,
  S_TIMEOUT = -13,
  S_NOSPC = -14,
  S_NOTSUPPORTED = -15,
  S_CROSSDEV = -16,
  S_READONLY = -17,
  S_NOTDIR = -18,
  S_ISDIR = -19,
  S_NOTEMPTY = -20,
  S_NAMETOOLONG = -21,
  S_CORRUPT = -22,
  S_FILETOOLARGE = -23,
  S_LOOP = -24
};
/* SYS_ANON_MAP reserves the EAX encodings of -32 through -1 for errors. */
#define ANON_MAP_ERROR_BASE 0xffffffe0u
#ifdef __cplusplus
static_assert((u32)S_INVALID >= ANON_MAP_ERROR_BASE && (u32)S_NOMEM >= ANON_MAP_ERROR_BASE &&
  (u32)S_DENIED >= ANON_MAP_ERROR_BASE && (u32)S_NOTFOUND >= ANON_MAP_ERROR_BASE &&
  (u32)S_BUSY >= ANON_MAP_ERROR_BASE && (u32)S_AGAIN >= ANON_MAP_ERROR_BASE &&
  (u32)S_IO >= ANON_MAP_ERROR_BASE && (u32)S_LIMIT >= ANON_MAP_ERROR_BASE &&
  (u32)S_BADHANDLE >= ANON_MAP_ERROR_BASE && (u32)S_EXISTS >= ANON_MAP_ERROR_BASE &&
  (u32)S_CHANGED >= ANON_MAP_ERROR_BASE && (u32)S_CLOSED >= ANON_MAP_ERROR_BASE &&
  (u32)S_TIMEOUT >= ANON_MAP_ERROR_BASE && (u32)S_NOSPC >= ANON_MAP_ERROR_BASE &&
  (u32)S_NOTSUPPORTED >= ANON_MAP_ERROR_BASE && (u32)S_CROSSDEV >= ANON_MAP_ERROR_BASE &&
  (u32)S_READONLY >= ANON_MAP_ERROR_BASE && (u32)S_NOTDIR >= ANON_MAP_ERROR_BASE &&
  (u32)S_ISDIR >= ANON_MAP_ERROR_BASE && (u32)S_NOTEMPTY >= ANON_MAP_ERROR_BASE &&
  (u32)S_NAMETOOLONG >= ANON_MAP_ERROR_BASE && (u32)S_CORRUPT >= ANON_MAP_ERROR_BASE &&
  (u32)S_FILETOOLARGE >= ANON_MAP_ERROR_BASE && (u32)S_LOOP >= ANON_MAP_ERROR_BASE,
  "all status codes fit the mapping error range");
#endif
enum {
  SYS_EXIT = 0x100,
  SYS_YIELD,
  SYS_LOG,
  SYS_TICKS,
  SYS_WINDOW,
  SYS_SCENE,
  SYS_EVENT,
  SYS_CLOSE,
  SYS_READ,
  SYS_WRITE,
  SYS_MKDIR,
  SYS_REMOVE,
  SYS_LIST,
  SYS_SPAWN,
  SYS_KILL,
  SYS_PROCESSES,
  SYS_SYNC,
  /* 0x111 and 0x112 are unimplemented. */
  SYS_EVENT_CREATE = 0x113,
  SYS_EVENT_SET,
  SYS_EVENT_WAIT,
  SYS_LEASE,
  SYS_SOCKET,
  SYS_BIND,
  SYS_LISTEN,
  SYS_CONNECT,
  SYS_ACCEPT,
  SYS_SEND,
  SYS_RECV,
  SYS_NET_READY,
  SYS_NET_INFO,
  SYS_PING,
  SYS_SENDTO,
  SYS_RECVFROM,
  SYS_MOVE,
  SYS_CLIP_GET,
  SYS_CLIP_SET,
  SYS_WINDOW_POLICY,
  SYS_DUP,
  SYS_UI_LANGUAGE,
  SYS_WINDOW_TITLE,
  SYS_TIME,
  SYS_OPEN_PATH,
  SYS_FILE_CLIP,
  SYS_DROP_ZONES,
  SYS_WINDOW_SIZE,
  SYS_SYSTEM_INFO,
  SYS_START_INFO,
  SYS_SPAWN_TRACKED,
  SYS_PROCESS_RESULT,
  SYS_PROCESS_CANCEL,
  SYS_RUN_START,
  SYS_CLI_INFO,
  SYS_STREAM_READ,
  SYS_STREAM_WRITE,
  SYS_RUN_RESULT,
  SYS_RUN_READ,
  SYS_RUN_LIMITS,
  SYS_DIR_GRANT,
  SYS_START_DIRECTORY,
  SYS_OPEN_AT,
  SYS_FILE_READ_AT,
  SYS_FILE_WRITE_AT,
  SYS_FILE_STAT,
  SYS_DIR_READ,
  SYS_REMOVE_AT,
  SYS_RENAME_AT,
  SYS_FILE_STAGE,
  SYS_FILE_PUBLISH,
  SYS_FILE_COMMIT,
  SYS_PIPE_CREATE,
  SYS_STREAM_READY,
  SYS_PIPE_LIMITS,
  SYS_TERMINAL,
  SYS_CALENDAR,
  SYS_WORKSPACE,
  SYS_DIRECTORY_COMMIT,
  SYS_ANON_MAP,
  SYS_ANON_UNMAP,
  SYS_CONSOLE,
  SYS_EVENT_WAIT_BLOCK, /* EBX=owned event, ECX=timeout ticks, EDX=0. */
  SYS_THREAD_CREATE,
  SYS_THREAD_JOIN,
  SYS_THREAD_DETACH,
  SYS_THREAD_EXIT_CODE,
  SYS_RECLAIM_PRIORITY,
  SYS_PROCESS_GROUP,
  SYS_ANON_PURGEABLE,
  SYS_ANON_LOCK,
  SYS_ANON_UNLOCK,
  SYS_MPROTECT,
  SYS_ANON_UNMAP_RANGE,
  SYS_CALL_END /* Append future calls before this sentinel. */
};

enum { PROCESS_COMPAT = 0, PROCESS_STRICT = 1 };
enum class ReclaimPriorityOp : u32 { Query = 0, Set = 1 };
enum class AnonPurgeableOp : u32 { Clear = 0, Mark = 1, Query = 2 };

#define CONSOLE_COLUMNS 80u
#define CONSOLE_ROWS 25u
typedef struct { u32 cursor; u16 cells[CONSOLE_COLUMNS * CONSOLE_ROWS]; } ConsoleFrame;
enum class ConsoleOp : u32 { ReadKey = 0, Present = 1, Wait = 2 };
enum ConsoleInterest : u32 {
  CONSOLE_KEY = 1u << 0, CONSOLE_INPUT_RETRY = 1u << 1, CONSOLE_OUTPUT = 1u << 2,
  CONSOLE_REQUEST = 1u << 3, CONSOLE_SHELL_DONE = 1u << 4, CONSOLE_CHILD_DONE = 1u << 5,
  CONSOLE_INTERESTS = (1u << 6) - 1
};
struct ConsoleWaitRequest {
  u32 control, interests, shell, child, input_type, input_value;
};
static_assert(sizeof(ConsoleWaitRequest) == 24, "console wait ABI");
enum { FEATURE_SYSTEM_INFO = 1, FEATURE_STRICT_POLICY = 2, FEATURE_START_INFO = 4 };
#define FEATURE_COMPLETION 8u
#define FEATURE_BOUNDED_RUN 16u
#define FEATURE_FILE_OBJECTS 32u
#define FEATURE_PIPES 64u
#define FEATURE_TERMINALS 128u
#define FEATURE_CALENDAR 256u
#define FEATURE_WORKSPACE 512u
#define FEATURE_LINE_EDIT 1024u
#define FEATURE_ANON_MEMORY 2048u
#define FEATURE_ANON_LAZY 4096u
#define FEATURE_SNX_V2 8192u
#define FEATURE_THREAD_WAIT 16384u
#define FEATURE_EVENT_WAIT 32768u
#define FEATURE_THREAD_JOIN 65536u
#define FEATURE_RECLAIM 131072u
#define FEATURE_PROCESS_GROUP 262144u
#define FEATURE_MPROTECT 1048576u
#define FEATURE_MPROTECT_RANGE 2097152u
#define FEATURE_ANON_UNMAP_RANGE 4194304u
enum class MemoryProtection : u32 { Read = 1, ReadWrite = 3 };
#define FEATURE_PURGEABLE 524288u
enum class ThreadCreateFlags : u32 { Joinable = 0, Detached = 1 };
typedef struct {
  u32 size, version, entry, argument, trampoline, flags;
} ThreadCreateSpec;
typedef struct { u32 size, version, tid; i32 code; } ThreadResult;
#define THREAD_JOIN_BLOCK_FLAG 1u
static_assert(sizeof(ThreadCreateSpec) == 24, "thread create ABI");
static_assert(sizeof(ThreadResult) == 16, "thread result ABI");
#define SYSTEM_FEATURES (FEATURE_SYSTEM_INFO | FEATURE_STRICT_POLICY | FEATURE_START_INFO | FEATURE_COMPLETION | FEATURE_BOUNDED_RUN | FEATURE_FILE_OBJECTS | FEATURE_PIPES | FEATURE_TERMINALS | FEATURE_CALENDAR | FEATURE_WORKSPACE | FEATURE_LINE_EDIT | FEATURE_ANON_MEMORY | FEATURE_ANON_LAZY | FEATURE_SNX_V2 | FEATURE_THREAD_WAIT | FEATURE_EVENT_WAIT | FEATURE_THREAD_JOIN | FEATURE_RECLAIM | FEATURE_PROCESS_GROUP | FEATURE_PURGEABLE | FEATURE_MPROTECT | FEATURE_MPROTECT_RANGE | FEATURE_ANON_UNMAP_RANGE)
enum { TERM_CREATE=1, TERM_CURRENT, TERM_FOREGROUND, TERM_FEED, TERM_INFO,
       TERM_MODE, TERM_READ, TERM_WRITE, TERM_DRAIN, TERM_EVENT, TERM_READY };
enum { TERM_TEXT=1, TERM_KEY, TERM_EOF, TERM_HANGUP, TERM_CANCEL, TERM_RESIZE };
/* TERM_READ uses value=TERM_READ_BLOCK and extra=timeout for blocking reads. */
#define TERM_READ_BLOCK 1u
enum { TERM_LINE=1, TERM_ECHO=2 };
enum { TERM_EDIT=17, TERM_EDIT_VIEW, TERM_EDIT_STATUS, TERM_EDIT_ACK };
#define TERM_EDIT_BLOCK 1u /* extra, for TERM_EDIT and TERM_EDIT_STATUS */
enum { TERM_DESKTOP_RUN=21, TERM_WAIT_INPUT=22 };
enum { DESKTOP_RUN_APP=1, DESKTOP_RUN_STRICT, DESKTOP_KILL=5 };
typedef struct { char path[128], argument[256]; } DesktopRun;
typedef struct { u32 bytes,cursor,action,serial; char text[400]; } TerminalEdit;
typedef struct { u32 op, handle, buffer, bytes, value, extra; } TerminalRequest;
typedef struct { u32 size, version, width, height, mode, foreground, closed, reserved; } TerminalInfo;
typedef struct { u32 type, value, width, height; } TerminalEvent;
#define RUN_COUNT 8u
#define RUN_ARGC 16u
#define RUN_ARGS 1024u
#define RUN_BYTES 4096u
#define RUN_IO_MAX 65536u
#define RUN_TIMEOUT_MAX 60000u
typedef struct {
  u32 size, version, flags, path, argc, argv_bytes, argv, offsets;
  u32 input_bytes, input, timeout_ticks, reserved;
} RunSpec;
/* v1 stays 48 bytes. v2 adds one explicitly attenuated directory grant. */
typedef struct {
  RunSpec run;
  u32 directory, directory_rights, reserved[2];
} RunSpecV2;
/* v3 preserves v1/v2 and binds only explicitly named pipe endpoints to stdio. */
typedef struct {
  RunSpecV2 context;
  u32 in, out, err, reserved;
} RunSpecV3;
#define PIPE_COUNT 8u
#define PIPE_BYTES 4096u
#define STREAM_WAIT_MAX 60000u
/* Pipe stream calls: set in EDX alongside the byte count; ESI is the timeout. */
#define STREAM_BLOCK_FLAG 0x80000000u
enum { STREAM_READABLE = 1, STREAM_WRITABLE = 2, STREAM_EOF = 4,
       STREAM_HANGUP = 8, STREAM_LIMIT = 16 };
typedef struct { u32 read, write; } PipePair;
typedef struct {
  u32 size, version, pipes, capacity, io_bytes, timeout_ticks, ready_flags, reserved;
} PipeLimits;

enum {
  FS_READ = 1, FS_WRITE = 2, FS_LOOKUP = 4, FS_ENUM = 8,
  FS_CREATE = 16, FS_REMOVE = 32, FS_COMMIT = 64, FS_DELEGATE = 128
};
#define FS_RIGHTS 255u
enum { OPEN_CREATE = 1, OPEN_EXCLUSIVE = 2, OPEN_TRUNCATE = 4,
       OPEN_DIRECTORY = 8 };
enum { FILE_REGULAR = 1, FILE_DIRECTORY = 2, FILE_STAGING = 3 };
typedef struct { u32 path, rights, flags; } OpenRequest;
typedef struct { u32 offset, buffer, bytes; } FileIo;
typedef struct {
  u32 size, version, kind, length, generation, revision, readonly, reserved;
} FileStat;
typedef struct { char name[32]; u32 length, dir, revision; } DirEntry;
/* version=0,cursor=0 begins enumeration. A changed version requires restart. */
typedef struct { u32 version, cursor, buffer, capacity, count, done; } DirPage;
// New-core directory ABI only; legacy DirPage/DirEntry remain unchanged.
#define DIRECTORY_V2_VERSION 2u
#define DIRECTORY_V2_NAME_MAX 255u
#define DIRECTORY_V2_IO_MAX 65536u
enum class DirectoryKindV2 : u8 { Unknown = 0, Regular = 1, Directory = 2, Symlink = 3, Other = 4 };
typedef struct {
  u32 size, version, buffer, capacity, used, count, done, reserved;
  u64 cursor;
} DirPageV2;
typedef struct {
  u64 object_key, next_cookie;
  u32 record_bytes;
  u16 name_bytes;
  u8 kind, reserved;
} DirEntryV2;
static_assert(sizeof(DirPageV2) == 40 && sizeof(DirEntryV2) == 24, "directory v2 ABI size");
static_assert(__builtin_offsetof(DirPageV2, size) == 0 && __builtin_offsetof(DirPageV2, version) == 4 &&
  __builtin_offsetof(DirPageV2, buffer) == 8 && __builtin_offsetof(DirPageV2, capacity) == 12 &&
  __builtin_offsetof(DirPageV2, used) == 16 && __builtin_offsetof(DirPageV2, count) == 20 &&
  __builtin_offsetof(DirPageV2, done) == 24 && __builtin_offsetof(DirPageV2, reserved) == 28 &&
  __builtin_offsetof(DirPageV2, cursor) == 32, "directory v2 page offsets");
static_assert(__builtin_offsetof(DirEntryV2, object_key) == 0 && __builtin_offsetof(DirEntryV2, next_cookie) == 8 &&
  __builtin_offsetof(DirEntryV2, record_bytes) == 16 && __builtin_offsetof(DirEntryV2, name_bytes) == 20 &&
  __builtin_offsetof(DirEntryV2, kind) == 22 && __builtin_offsetof(DirEntryV2, reserved) == 23,
  "directory v2 record offsets");
static_assert(((sizeof(DirEntryV2) + DIRECTORY_V2_NAME_MAX + 1 + 7) & ~7u) == 280, "directory v2 maximum record");
typedef struct { u32 source_dir, source_path, target_dir, target_path; } RenameSpec;
/* expected_revision=0 requires an absent target. Staging starts empty. */
typedef struct { u32 path, expected_revision; } StageSpec;
typedef struct {
  u32 size, version, published, revision, durable, generation;
  i32 status;
  u32 reserved;
} CommitInfo;
// New-core file ABI. Existing v1 structures above are unchanged.
#define FILE_V2_VERSION 2u
#define FILE_V2_NAME_MAX 255u
#define FILE_V2_PATH_BYTES 4096u
#define FILE_V2_IO_MAX 65536u
#define FILE_IO_APPEND 1u
#define FILE_STAGE_EXPECT_ABSENT 1u
typedef struct {
  u32 size, version;
  u64 offset;
  u32 buffer, bytes, flags, reserved;
} FileIoV2;
typedef struct {
  u32 size, version, kind, readonly;
  u64 length, allocated_bytes, mount_id, object_key, change;
} FileStatV2;
typedef struct {
  u32 size, version, path, expected_file;
  u64 expected_change;
  u32 flags, reserved;
} StageSpecV2;
typedef struct {
  u32 size, version, published, durable;
  u64 mount_id, object_key, change, commit_sequence;
  i32 status;
  u32 reserved;
} CommitInfoV2;
static_assert(sizeof(FileIoV2) == 32 && sizeof(FileStatV2) == 56 &&
  sizeof(StageSpecV2) == 32 && sizeof(CommitInfoV2) == 56, "file v2 ABI sizes");
#define SINO_FILE_OFFSET(type, field, offset) static_assert(__builtin_offsetof(type, field) == offset, "file v2 offset: " #type "." #field)
SINO_FILE_OFFSET(FileIoV2, size, 0); SINO_FILE_OFFSET(FileIoV2, version, 4);
SINO_FILE_OFFSET(FileIoV2, offset, 8); SINO_FILE_OFFSET(FileIoV2, buffer, 16);
SINO_FILE_OFFSET(FileIoV2, bytes, 20); SINO_FILE_OFFSET(FileIoV2, flags, 24); SINO_FILE_OFFSET(FileIoV2, reserved, 28);
SINO_FILE_OFFSET(FileStatV2, size, 0); SINO_FILE_OFFSET(FileStatV2, version, 4);
SINO_FILE_OFFSET(FileStatV2, kind, 8); SINO_FILE_OFFSET(FileStatV2, readonly, 12);
SINO_FILE_OFFSET(FileStatV2, length, 16); SINO_FILE_OFFSET(FileStatV2, allocated_bytes, 24);
SINO_FILE_OFFSET(FileStatV2, mount_id, 32); SINO_FILE_OFFSET(FileStatV2, object_key, 40); SINO_FILE_OFFSET(FileStatV2, change, 48);
SINO_FILE_OFFSET(StageSpecV2, size, 0); SINO_FILE_OFFSET(StageSpecV2, version, 4);
SINO_FILE_OFFSET(StageSpecV2, path, 8); SINO_FILE_OFFSET(StageSpecV2, expected_file, 12);
SINO_FILE_OFFSET(StageSpecV2, expected_change, 16); SINO_FILE_OFFSET(StageSpecV2, flags, 24); SINO_FILE_OFFSET(StageSpecV2, reserved, 28);
SINO_FILE_OFFSET(CommitInfoV2, size, 0); SINO_FILE_OFFSET(CommitInfoV2, version, 4);
SINO_FILE_OFFSET(CommitInfoV2, published, 8); SINO_FILE_OFFSET(CommitInfoV2, durable, 12);
SINO_FILE_OFFSET(CommitInfoV2, mount_id, 16); SINO_FILE_OFFSET(CommitInfoV2, object_key, 24);
SINO_FILE_OFFSET(CommitInfoV2, change, 32); SINO_FILE_OFFSET(CommitInfoV2, commit_sequence, 40);
SINO_FILE_OFFSET(CommitInfoV2, status, 48); SINO_FILE_OFFSET(CommitInfoV2, reserved, 52);
#undef SINO_FILE_OFFSET
typedef struct {
  u32 size, version, argc, in, out, err, argv_bytes, reserved;
  u32 offsets[RUN_ARGC];
  char bytes[RUN_ARGS];
} CliInfo;
typedef struct { u32 role, offset, buffer, capacity; } RunRead;
typedef struct {
  u32 size, version, runs, argc, argv_bytes, input_bytes, out_bytes, err_bytes;
  u32 io_bytes, timeout_ticks;
} RunLimits;
#define PROCESS_COMPLETIONS 64
/* RESULT calls select blocking with EDX=RESULT_BLOCK_FLAG and ESI=timeout. */
#define RESULT_BLOCK_FLAG 1u
enum { PROCESS_EXITED = 1, PROCESS_FAULTED, PROCESS_CANCELED, PROCESS_KILLED,
       PROCESS_OUTPUT_LIMIT, PROCESS_TIMEOUT };
enum { PROCESS_WAIT = 1, PROCESS_CANCEL = 2 };
typedef struct {
  u32 size, version, pid, reason;
  i32 code;
  u32 vector, reserved[2];
} ProcessCompletion;
typedef struct {
  ProcessCompletion completion;
  u32 input_bytes, out_bytes, err_bytes, incomplete;
} RunResult;
typedef struct {
  u32 size, version, features, ticks_hz;
  u32 max_processes, max_threads, max_handles, max_objects;
  u32 max_file, image_bytes, stack_bytes, reserved;
} SystemInfo;
typedef struct {
  u32 size, version, policy, caps, features, reserved;
} StartInfo;
enum { CAP_HOME = 1, CAP_NETWORK = 2, CAP_MANAGE = 4 };
typedef struct {
  u32 hour, minute, second;
} TimeOfDay;
typedef struct { u32 size, version, year, month, day, hour, minute, second; } CalendarTime;
typedef struct {
  u32 pid, state, threads, pages;
  char name[32];
  i32 exit_code;
} ProcessInfo;
typedef struct {
  char name[32];
  u32 size, dir;
} FileInfo;
#define USER_BASE 0x40000000u
#define SNX_ABI_VERSION 2u
#define SNX_V2_IMAGE_BYTES 0x1000000u
#define USER_ARGUMENTS 0x80000000u
#define USER_MAIN_STACK_TOP (USER_ARGUMENTS + 0x10000u)
#define USER_STACK_END (USER_ARGUMENTS + 0x30000u)
#define USER_END 0xff800000u
#define USER_DYNAMIC_BASE USER_STACK_END
#define USER_DYNAMIC_END USER_END
#define ANON_PREFERRED_BYTES (USER_DYNAMIC_END - USER_DYNAMIC_BASE)
#define ANON_MAX_BYTES (USER_END - USER_BASE)
#define ANON_MAX_REGIONS 128u
#define ANON_MAX_FRAGMENTS 512u
#ifdef __cplusplus
static_assert(USER_END <= ANON_MAP_ERROR_BASE, "user addresses must not overlap mapping errors");
static_assert(USER_BASE + SNX_V2_IMAGE_BYTES <= USER_ARGUMENTS && USER_STACK_END < USER_END,
              "user image, stacks, and anonymous window must fit");
#endif
#define NATIVE_MAGIC 0x31584e53u /* SNX1; deliberately not PE/Win32 */
typedef struct {
  u32 magic, abi, image_bytes, entry, data_offset, memory_bytes, reserved[2];
} NativeHeader;

static inline int native_header_valid(const NativeHeader* h, u32 file_bytes) {
  return h->magic == NATIVE_MAGIC && h->abi == SNX_ABI_VERSION &&
         h->image_bytes == file_bytes && h->entry >= sizeof(NativeHeader) &&
         h->entry < h->data_offset && h->data_offset <= h->image_bytes &&
         !(h->data_offset & 4095) && h->memory_bytes >= h->image_bytes &&
         h->memory_bytes <= SNX_V2_IMAGE_BYTES &&
         !h->reserved[0] && !h->reserved[1];
}
#ifdef __cplusplus
}
#endif
#endif
