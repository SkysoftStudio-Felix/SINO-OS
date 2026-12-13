# OS interface

The user ABI provides discovery, strict process policy, completion records and
thread-level blocking waits. See the contracts for [bounded CLI](bounded-cli.md),
[file objects](file-objects.md), [pipe streams](stream-pipes.md) and
[text sessions](terminal-sessions.md). The Ring 3 [Shell](user-shell.md)
uses text sessions through the [console frontend](text-console.md).
The SNX loader accepts version 2. The policy test pins the original 47 syscall
numbers independently of the executable format. Negative errors and the
whole-file Write success value of zero follow the syscall ABI.

## Versioned read-only queries

`QuerySystemInfo(SystemInfo*)` calls SYS_SYSTEM_INFO (0x12f).
`QueryStartInfo(StartInfo*)` calls SYS_START_INFO (0x130).
Registers: EBX = output address, ECX = capacity in bytes, EDX = 0 (reserved).
Both return 0 on success, S_INVALID on insufficient capacity, invalid/wrong-rights
output or nonzero reserved flags. Failure leaves output unchanged. On success,
only the defined structure is written; any capacity beyond it remains untouched.
Older kernels return S_INVALID for these unknown calls. Both policies may query.
The zero-flags v1 calls retain these fixed sizes; a future larger version needs
an explicit selector or new call, not a larger minimum for existing callers.

All fields below are little-endian u32, in listed order, aligned to four bytes.
`size` is the bytes returned, `version` is 1, and reserved output fields are zero.

SystemInfo (48 bytes): size, version, features, ticks_hz, max_processes,
max_threads, max_handles, max_objects, max_file, image_bytes, stack_bytes, reserved.
Current values after the first three fields: 100, 64, 4, 24, 256, 65536, 16777216,
16384, 0. Limits describe current hard maxima, not available capacity or a promise
that allocation will succeed. ticks_hz is the current PIT frequency.

StartInfo (24 bytes): size, version, policy, caps, features, reserved. This is a
query of immutable launch policy and current granted capability bits, not an
input request. It does not change the launch page or expose kernel pointers.
Arguments()/Executable() still use the original immutable startup strings.
CliInfo provides structured arguments through a separate query.

Feature bits: SYSTEM_INFO=1, STRICT_POLICY=2, START_INFO=4, COMPLETION=8,
BOUNDED_RUN=16, FILE_OBJECTS=32, PIPES=64, TERMINALS=128, CALENDAR=256,
WORKSPACE=512, LINE_EDIT=1024, ANON_MEMORY=2048, ANON_LAZY=4096, SNX_V2=8192,
THREAD_WAIT=16384.
`FEATURE_EVENT_WAIT=32768` advertises explicit blocking manual-reset event waits.
`FEATURE_THREAD_JOIN=65536` advertises argument-bearing threads and join/detach.
`FEATURE_RECLAIM=131072` advertises per-process reclaim priority queries and updates.
`FEATURE_PROCESS_GROUP=262144` advertises reclaim groups and the self-query.
`FEATURE_PURGEABLE=524288` advertises discardable anonymous regions and pins.
`FEATURE_MPROTECT=1048576` advertises anonymous mapping protection.
`FEATURE_MPROTECT_RANGE=2097152` extends protection to page-aligned subranges.
`FEATURE_ANON_UNMAP_RANGE=4194304` advertises partial anonymous unmap.
The current feature mask is 8388607. Clients detect features by testing individual bits.
These indicate implemented mechanisms, not grants to use every mechanism.
Unknown feature bits must not be interpreted as authority. Unknown syscalls
return S_INVALID. Add future syscall IDs before `SYS_CALL_END`, currently `0x15d`.
Strict policy remains a default-deny allowlist.

## Reclaim priority

The kernel starts compatibility processes at 200 and independent strict
processes at 400. The trusted boot console host starts at -800. Interactive
clients with terminal-bound `CliInfo` have score 0 in the foreground and 200
after giving it up. The terminal changes those scores as part of its existing
foreground handoff. Higher scores are preferred for reclaim during critical
memory pressure. CPU scheduling is independent of the score. See [memory watermarks](mm-access.md#物理页水位与匿名回收).

`SYS_RECLAIM_PRIORITY=0x156` applies to the calling process. Compatibility
callers need at least one granted capability bit. Restricted or capability-free
callers receive `S_DENIED` before argument or output validation.

| Operation | EBX | ECX | EDX | Result |
| --- | --- | --- | --- | --- |
| `Query` | 0 | Writable pointer to an `i32` | 0 | Writes the signed score and returns `S_OK` |
| `Set` | 1 | New score, 0 through 400 | 0 | Returns `S_OK` for an equal or higher score, `S_DENIED` for a lower in-range score |

Invalid selectors, reserved arguments, output ranges or scores return
`S_INVALID`. Query uses the standard checked user copy and may return `S_NOMEM`
if preparing an anonymous output page fails. The SDK exposes
`QueryReclaimPriority` and `SetReclaimPriority`. Existing ABI layouts are
unchanged.

## Process groups

`SYS_PROCESS_GROUP=0x157` returns the caller's positive group ID. EBX, ECX and
EDX must be zero. Both strict and compatibility processes can use the query
through `ProcessGroup()` in the SDK. Nonzero arguments return `S_INVALID`.

Independent launches use their full PID as the group ID. This includes ordinary
and tracked spawn, host-managed runs, and each new interactive session root.
Runs launched with `SYS_RUN_START` inherit the caller's group and start at the
caller's reclaim score plus 100, clamped to 0–400. Interactive commands inherit
the requesting shell's group and keep the terminal's foreground scoring rules.

Group IDs remain stable if the original process exits. Full PID generations keep
remaining group members separate from later occupants of the same process slot.
Membership affects memory reclaim only. Ordinary termination and cancellation use
the existing process and object rules, and completion records remain independent.
See [memory watermarks](mm-access.md#物理页水位与匿名回收).

## Thread-level waiting

### Manual-reset events

Legacy `SYS_EVENT_WAIT=0x115` remains a nonblocking query: read right 1 is
required; clear returns S_AGAIN and set returns S_OK. Its unused arguments
retain their legacy behavior. `SYS_EVENT_SET` requires write right 2; a nonzero
value sets the state and broadcasts queued event waiters, while zero resets it.
Success does not consume or reset the event.

`SYS_EVENT_WAIT_BLOCK=0x151` uses EBX=owned event handle, ECX=timeout in ticks
(0..60000, zero means indefinite), EDX=0. Invalid timeout/reserved arguments
return S_INVALID before handle lookup. Invalid, stale, wrong-type or non-readable
handles return S_BADHANDLE. A pre-set event returns S_OK immediately. Otherwise
only the calling thread parks using the common generation-keyed wait queue.
Strict and compatibility callers may use this local mechanism; no cross-process
handle lookup or new delegation is provided. Old syscall numbers and query
structure layouts are unchanged.

Notification permits a retry under the waiting process's address space. Reset
before retry causes the wait to resume with its original deadline. Expiry is
checked before retry, returns S_TIMEOUT and does not alter the event. Closing
the exact local waiting handle completes that wait with S_BADHANDLE, including
an already-notified wait; closing another duplicate does not cancel it.
Exit, cancellation and faults revoke all associated queue/timer membership.

The C++ SDK exposes `sino::event::create`, `set`, `query`, `wait(handle, timeout=0)`
and `available` in sdk.h. `available` checks FEATURE_EVENT_WAIT; `wait` is one
kernel call and has no polling fallback on older kernels.

### Other blocking mechanisms

`FEATURE_THREAD_WAIT` advertises opt-in blocking for pipe transfer, terminal
I/O, owned completion results and the interactive broker result. The SDK
exposes `StreamReadBlocking` and `StreamWriteBlocking` for pipes and
terminal byte transfers, `TerminalReadBlocking` for direct terminal byte
reads, `TerminalWaitInput` for event or byte readiness, and `WaitProcess`
and `WaitRun` for completion records. The timeout range is 0..60000 guest
ticks. Explicit blocking calls use zero for an indefinite wait. The
`stream.h` bounded helpers use zero for an immediate attempt.

The scheduler parks the calling thread and retries a signaled operation under
that thread's address space. Finite waits retain their deadline across retries.
See the [pipe](stream-pipes.md#opt-in-blocking-pipe-calls),
[terminal](terminal-sessions.md#blocking-byte-reads), and
[broker](interactive-runs.md) contracts for their selectors and wake conditions.

## Argument-bearing threads and join/detach

Call numbers `0x111` and `0x112` are reserved and unimplemented. The initial main
thread has no joinable TID. The thread calls below are available to strict
processes and operate within the calling process.

| Call | Registers / result |
| --- | --- |
| THREAD_CREATE=0x152 | EBX=ThreadCreateSpec pointer, ECX=24, EDX=0; positive TID or S_* |
| THREAD_JOIN=0x153 | EBX=TID, ECX=ThreadResult pointer; EDX>=16 for nonblocking join, or EDX=THREAD_JOIN_BLOCK_FLAG=1 and ESI=timeout for blocking join |
| THREAD_DETACH=0x154 | EBX=TID, ECX=EDX=0 |
| THREAD_EXIT_CODE=0x155 | EBX=signed 32-bit code, ECX=EDX=0; does not return on success |

ThreadCreateSpec consists of six u32 fields: size=24, version=1, entry,
argument, trampoline, flags. ThreadCreateFlags is a u32 enum class: Joinable=0,
Detached=1; unknown flags are rejected. Entry and trampoline must point past the
SNX header into a mapped, read-only user page of the caller's executable Image VMA.
Argument is opaque; the kernel does not
dereference it. Invalid pointers, sizes, versions or reserved values fail
before publishing a thread. Stack preparation or record-allocation failure
rolls back pages and does not consume a TID.

For exclusive stack top T, the kernel prepares `[T-12]=0`, `[T-8]=entry`,
`[T-4]=argument`, then starts at the supplied trampoline with ESP=T-12. The
current compiler contract requires 4-byte alignment. The SDK's C ABI
`sino_thread_start` calls `int entry(void*)`, sends its return value to
THREAD_EXIT_CODE, and terminates the process with an error if that syscall
unexpectedly returns. Each stack has 16 KiB of mapped space and a 16 KiB Guard
VMA directly below it with zero permissions and no page-table mappings.

ThreadResult consists of size=16, version=1, tid and signed code. Both blocking
and nonblocking join consume a completed result exactly once, only after the
entire output has been validated and copied. Live nonblocking join returns
S_AGAIN without changing output or claiming the target. Blocking timeout
is 0..60000 ticks, zero indefinite; timeout returns S_TIMEOUT without consuming
the result. Expiry takes precedence over retry, including for a thread that was
notified before its deadline but has not yet retried the operation.

Only one blocked join consumer may claim a target. Other join attempts or
detach return S_BUSY while that claim exists. A timed-out, canceled or failed
join releases the claim; output is revalidated on retry, so unmapping it does
not lose the target's result. Self-join and joining an active detached target
return S_INVALID. Stale, foreign, consumed or invalid TIDs return S_BADHANDLE.
Detaching a live joinable target discards its future join obligation; detaching
an exited target consumes its record. Repeated detach of a live detached target
is S_INVALID; after reclamation the old TID is stale.

Joinable exit immediately releases the stack and guard ranges and retains an EXITED record
in its thread slot, backed by one private THREAD Object. It retains no extra
user handle. The record competes for the existing global Object quota and is
freed by successful join, detach, or process reclamation. Detached exit
reclaims the slot directly. Records count against the fixed slot quota but
not as live execution: the last live thread ends the process even if records
remain, with its explicit exit code. SYS_EXIT
still ends the whole process. Exit, kill and fault cleanup revoke all claims,
queues, timers, records and mappings.

TIDs are positive `(generation << 3) | (slot + 1)`, with a global nonwrapping
28-bit generation and three low slot bits. Slot zero remains reserved for the
main thread; the three worker slots are reusable after join/detach. Generation
is assigned only at publication, and exhaustion returns S_LIMIT. The token
is resolved only in the current process; this does not promise unlimited
generation reuse or enlarge the 64-process / 4-thread limits.

SDK namespace `sino::thread` provides `create`, `query`, `join`, `detach`, `exit`
and `available`. `query` is a nonblocking join and consumes success, not a peek.
`create` uses the SDK trampoline and defaults to Joinable; `join` defaults to
an indefinite wait. No polling fallback or POSIX compatibility layer is added.

## Anonymous memory

`FEATURE_ANON_MEMORY` advertises anonymous mapping. Both strict and compatibility
processes may use it for their own address space. With `FEATURE_ANON_LAZY`, a
successful map reserves virtual addresses and charges the per-process quota.
Each page gets private zero-filled backing on first access. Kernels advertising
only `FEATURE_ANON_MEMORY` allocate and zero the entire mapping up front.

- `SYS_ANON_MAP` (`0x14e`) takes the requested byte count in EBX. The kernel
  rounds up to 4096 bytes and chooses a page-aligned base in
  `[0x80030000, 0xFF800000)` first, then in `[0x40000000, 0x80000000)`
  while avoiding the loaded image. `[0x80000000, 0x80030000)` stays reserved
  for arguments and all potential thread stacks even when slots are unused.
  EAX contains that nonzero base on success. EAX
  values `0xffffffe0` through `0xffffffff` encode errors `-32` through `-1`.
  A successful address may use bit 31. Keep user space below the reserved
  encodings when changing the address layout.
- `SYS_ANON_UNMAP` (`0x14f`) takes the original allocation base in EBX and
  releases every remaining fragment of that allocation, returning `S_OK`.
  A released address may be reused by a later map.
- Both calls require ECX and EDX to be zero. Invalid inputs, including zero
  map size, rounding overflow, and unknown or interior unmap addresses, return
  `S_INVALID`. The default per-address-space policy permits 128 live allocations and 512 anonymous
  fragments. Allocation records have independent 64-bit identities; these limits
  are policy values rather than representation limits. `ANON_MAX_BYTES` is the
  ABI request bound, 3,212,836,864 bytes (`USER_END - USER_BASE`).
  `ANON_PREFERRED_BYTES` separately describes the 2,138,898,432-byte preferred area.
  Total reserved and resident anonymous pages have separate policy limits,
  each defaulting to the layout's anonymous-page capacity. A request must fit
  in one allowed contiguous gap; the fixed argument/stack area still divides
  the space. Allocation, reservation, gap, fragment or VMA metadata exhaustion
  returns `S_LIMIT`. Whole-allocation release requires no new metadata allocation.

SDK `AnonMap` returns raw `u32` bits. `AnonMapStatus` returns `S_OK` for a
successful result or the decoded error, including reserved encodings. When it
returns `S_OK`, use the original bits as the address. `AnonUnmap` returns an
ordinary signed status. Use these APIs for page-aligned reservations or page
protection. The SDK heap provides
16-byte-aligned allocations. Small allocations share slabs, and large allocations
have independent anonymous mappings. Retained empty slabs occupy reserved virtual space.
A large allocation also needs room for its heap header.

- `malloc` returns null for a zero size or a reservation failure. The bytes it
  returns may contain previous contents.
- `calloc` returns null for zero size, multiplication overflow or reservation
  failure. On success it zeroes the requested bytes.
- `realloc(NULL, n)` allocates. `realloc(p, 0)` releases `p` and returns null.
  If the requested size fits the existing capacity, the pointer stays in place.
  Moving growth preserves the existing bytes. Failed reservation preserves the
  original allocation.
- `malloc_size` returns the size-class capacity for a live small allocation or
  the recorded payload size for a live large allocation. A null pointer returns zero.
- `free(NULL)` is a no-op. Pass live SDK heap allocation addresses to `free` and
  `realloc`. A freed address may remain mapped while its slab is in the heap cache.

The heap serializes metadata across threads. Callers coordinate concurrent access
to, resizing of, and release of the same allocation. Pages get backing on first
touch, so physical exhaustion may fault during zeroing or copying as well as during
later use. Process teardown reclaims the remaining regions on exit or fault.

Syscall user-buffer preparation checks the
entire requested range for read or write permission before reading or writing
it. Nested request pointers are prepared before operations consume input, write
files, or publish handles or results. Bounded strings are read through their
first NUL, including a NUL at the end of a mapped page. An invalid range returns
`S_INVALID`. With lazy mappings, syscall preparation validates the full range
before allocating missing pages. Eligible preparation-only calls may suspend
for bounded page or page-table recovery before returning `S_NOMEM`; calls without
restart admission keep their existing error contract. Object waits keep the same
absolute deadline, object generation and join consumer claim across this memory
substage, relinquish notification tickets, and recheck conditions after recovery.
Reaching the anonymous resident-page policy limit returns `S_LIMIT` immediately
and does not enter physical-memory recovery. Preparation failure does not
consume input, modify the file or write output.
See [memory recovery admission](mm-access.md#系统调用恢复准入).
Any pages already prepared remain owned by the mapping and are reclaimed on
unmap or exit. If first touch still cannot be satisfied after any eligible
reclaim retry, the process exits with `PROCESS_FAULTED`, vector 14. Protection violations
and references outside live regions follow the usual fault path. Program images,
argument pages and thread stacks still receive backing at creation.

### Anonymous mapping protection

`FEATURE_MPROTECT=1048576` advertises `SYS_MPROTECT=0x15b` for both policies.
EBX is the base, ECX is the byte count and EDX is 1 (read) or 3 (read/write).
Kernels with `FEATURE_MPROTECT_RANGE` accept any page-aligned base and nonzero
page-multiple length covering live pages of one anonymous allocation. On kernels
with only `FEATURE_MPROTECT`, pass the original base and full rounded length.
The SDK exposes `sino::mprotect` and `MemoryProtection`.

Success returns `S_OK`, including an unchanged permission. A range that crosses
a hole or allocation boundary, or includes discardable, locked or purged pages,
returns `S_INVALID`. The kernel splits fragments as needed and coalesces adjacent
fragments of the same allocation when their permissions match. Fragment budget
or metadata exhaustion returns `S_LIMIT` and leaves the mapping intact.
Protection and unmap transactions validate and reserve metadata before commit,
with the whole address space gated across batches. Commit does not allocate.
Only the initiating thread receives the final syscall result; sibling threads
may resume first and observe the committed permissions.
Protection preserves contents, reservation size and residency. Resident and lazy
pages follow the same write permission. A prohibited user write faults with
vector 14. Syscall buffer preparation rejects prohibited output before consuming
input.

### Partial anonymous unmap

`FEATURE_ANON_UNMAP_RANGE` advertises `SYS_ANON_UNMAP_RANGE=0x15c` for both
policies. Pass the page-aligned base in EBX, a nonzero page-multiple length in
ECX and zero in EDX. The SDK exposes `AnonUnmapRange(base, bytes)`.
The range must lie within a permitted anonymous layout interval and contain only contiguous
ordinary anonymous pages of one allocation. A hole, another allocation,
the original base page, or discardable, locked or purged pages cause `S_INVALID`.
Fragment budget or metadata exhaustion returns `S_LIMIT` and preserves the mapping.

Success returns `S_OK`, frees the backing pages present in the range and releases
the range's virtual quota. A subsequent first-fit allocation can reuse the hole
independently. `AnonUnmap` on the original base releases the remaining fragments
of the original allocation. When a blocked read retries, it checks the current
mapping and its write permission. A hole or read-only replacement yields
`S_INVALID` and leaves input queued. A writable replacement can receive it.

### Discardable anonymous memory

Both policies may manage their own anonymous regions. All operations take the
original allocation base in EBX and require EDX to be zero.

| Syscall | ECX | SDK |
| --- | --- | --- |
| `SYS_ANON_PURGEABLE=0x158` | 0 clears the designation, 1 marks discardable, 2 queries contents | `AnonSetPurgeable(base, enabled)`, `AnonQuery(base)` |
| `SYS_ANON_LOCK=0x159` | 0 | `AnonLock(base)` |
| `SYS_ANON_UNLOCK=0x15a` | 0 | `AnonUnlock(base)` |

Marking requires a single writable fragment. The first mark leaves the region
unlocked. Locks are counted across threads,
and any outstanding lock prevents pressure-driven discard. Locking or
unlocking a regular region, an unmatched unlock, invalid arguments, and
unknown or interior bases return `S_INVALID`. A lock at the 65535 limit
returns `S_LIMIT`. Clearing the designation or unmapping a locked region
returns `S_BUSY`.

`AnonQuery` returns `S_OK` for content that has not been discarded and
`S_CHANGED` after discard. Residency is still lazy. Discard retains the
reservation and quota charge, and later accesses get fresh zero pages. The
loss status persists across new page allocations and across clearing the
designation. To use a cache, lock before checking and reading it. If the
query returns `S_CHANGED`, rebuild the cache under the lock and mark it again
to acknowledge the rebuild. Marking an already discardable, discarded region
while unlocked returns `S_BUSY`. Threads coordinate their own data writes and
hold the lock through any syscall that uses the cache buffer.

## SNX image layout and physical pool

SNX v2 uses the magic `0x31584e53`, a 32-byte header and link base
`0x40000000`. The header's `abi` field must be 2. Other versions return
`S_INVALID` before reserving a process slot. The on-disk file limit is 64 KiB.
`memory_bytes` may reach 16 MiB, including BSS, as reported by
`SystemInfo.image_bytes`.

The loader places the read-only argument and executable strings at
`0x80000000` and the main stack top at `0x80010000`. Worker stacks and their
adjacent guards use first-fit in `[0x80010000, 0x80030000)`. Anonymous allocation
prefers the region after the stacks through the supervisor KMAP boundary, and
falls back below the fixed argument address. The entire argument/stack window
stays reserved independently of which thread stacks currently exist. The repository linker script emits
version 2 for each application and probe.

The kernel publishes E820 RAM above 64 MiB after switching to its formal
supervisor page tables. The identity window ends at 1 GiB, where SNX user
addresses begin. Pages marked unavailable, boot reserves and allocator metadata
stay outside the pool. Development, release and acceptance VMs default to 4096 MiB
and one virtual CPU, verified with QMP. Non-PAE manages only usable pages below
4 GiB. ShellBridge-only read-only probes inject allocation failures
for their own page directories; ordinary kernels contain no injection backend.

## Trusted selection and old application compatibility

PROCESS_COMPAT=0 retains existing behavior. ShellBridge `run` without `-s` selects compatibility policy; the boot Shell and
interactive tools use strict policy. Compatibility caps=0 applications retain their old public read APIs;
caps=0 alone must not be described as a confidentiality sandbox.

PROCESS_STRICT=1 is selected only by trusted kernel launch code through
process_launch_strict(path, args). It grants caps=0. ShellBridge exposes `run -s native.snx [argument]` to select strict launch.
Its `run native.snx [argument]` selects compatibility launch. Policy cannot be selected by filenames, manifests,
argument strings or writable copies of an executable. The normal SNX loader
still validates the resolved image; the strict entry has no legacy Ring 0
executable fallback. A launch response still reports creation, not final exit.

The strict syscall allowlist is defined by `strict_call` in
`src32/task/process.cpp`. It includes public queries, local process and thread
operations, Event, anonymous memory, and explicitly authorized objects.
Directory, file, staging, pipe, completion and stream operations require the
corresponding handle rights. `SYS_TERMINAL` also checks session authority,
including denial of CREATE for strict callers. RunSpecV2 allows a compatibility
launcher to pass an attenuated directory grant to a strict child. RunSpecV3
allows the launcher to bind explicit pipe endpoints to the child's stdio.
Pointer, object-type and resource checks apply to both policies.

All other known calls return S_DENIED before any operation-specific side effect
or user-buffer access: path reads/listing/writes, Sync, Spawn, Kill, process
enumeration, named Lease, networking and OpenPath. Strict policy denies RunStart,
Spawn and SpawnTracked, including launches through aliases or writable copies.

The strict policy confines processes launched with `PROCESS_STRICT`.
Directory access depends on explicitly granted handles.

## Completion objects

IDs: SYS_SPAWN_TRACKED=0x131, SYS_PROCESS_RESULT=0x132,
SYS_PROCESS_CANCEL=0x133. Query structures use the fixed v1 sizes below.
The global completion pool is PROCESS_COMPLETIONS=64; it shares the existing
256-object and 24-local-handle budgets. S_LIMIT reports full records, objects,
handles or execution slots; S_NOMEM reports page allocation failure.

`SpawnTracked(path, arguments)` is a narrow compatibility-launcher API, not
SpawnEx. EBX is an absolute path, ECX a NUL-terminated string of at most 255 bytes
(or null for empty), EDX must be zero. Success returns an owned OBJ_PROCESS
handle with WAIT=1 and CANCEL=2. It always launches a strict caps=0 child, with
no inherited handles, streams or file grants. Strict callers receive S_DENIED.
The legacy Spawn and Shell run results are unchanged. A manifest or argv cannot
select compatibility policy for the child.

Inputs are copied before side effects; completion/object/observer slots are
reserved before image allocation. A failed launch rolls back both ownership
references and all partially allocated execution resources. No child is
published before all fallible setup has succeeded. The execution reference is
attached before making the process runnable; fault/exit needs no new allocation.

`GetProcessResult(handle, ProcessCompletion*)`: EBX=handle, ECX=output,
EDX=capacity (at least 32). WAIT rights and correct object type are required,
otherwise S_BADHANDLE. An invalid output or short capacity returns S_INVALID.
While running or awaiting cleanup, S_AGAIN leaves output unchanged. Success
copies exactly 32 bytes and leaves any tail untouched. Results are repeatable,
not consumed by one reader; duplicated WAIT handles observe the same result.

The kernel supports opt-in blocking for SYS_PROCESS_RESULT and SYS_RUN_RESULT. Keep the
handle in EBX and the output address in ECX, set EDX to `RESULT_BLOCK_FLAG` (1),
and put the timeout in ESI. This selector implies the fixed v1 output size
(32 bytes for SYS_PROCESS_RESULT or 48 bytes for SYS_RUN_RESULT). All valid
capacities continue to select the nonblocking mode.

The timeout accepts 0..60000 guest ticks, with zero selecting an indefinite
wait. If the result is pending, the calling thread sleeps until publication or
its deadline. On wake the kernel revalidates the handle and output range before
copying. Wait expiry returns S_TIMEOUT and leaves the output and child intact.
Closing the exact local handle from a sibling thread returns S_BADHANDLE to the
waiter. A duplicate handle remains a separate observer.

ProcessCompletion contains eight 32-bit fields, in order: size=32, version=1,
pid, reason, signed code, vector, reserved[0]=0, reserved[1]=0. Reasons:

| Reason | Value | code | vector |
| --- | --- | --- | --- |
| PROCESS_EXITED | 1 | signed program return/Exit value | 0 |
| PROCESS_FAULTED | 2 | 0 | CPU exception vector |
| PROCESS_CANCELED | 3 | 0 | 0 |
| PROCESS_KILLED | 4 | 0 | 0 |

Thus Exit(-14) and page fault 14 are different. The last live thread's
THREAD_EXIT_CODE records a normal exit with the supplied code. Old ProcessInfo
retains its legacy code representation.

`CancelProcess(handle)` requires CANCEL rights; EBX=handle, ECX=EDX=0.
Reserved flags return S_INVALID. Cancellation marks only the bound running
child for termination; cleanup happens in process_step. Repeated cancellation
and cancellation after completion return 0. The first terminal event wins:
neither late cancellation nor old Kill overwrites a prior exit/fault/kill.
PIDs are opaque positive integers, `(generation << 7) | (slot + 1)`:
64 slots, a persistent nonwrapping 24-bit generation per slot, and zero reserved.
A failed launch reservation does not consume a PID. A slot becomes reusable only
after execution resources, wait nodes and ownership are released. Historical
completion records retain their original full PID; they never rebind a reused slot.
At the last generation the slot retires; unavailable slots return `S_LIMIT`.
Object generations are independent 32-bit per-object-slot counters. Handles keep
`(cookie << 8) | (slot + 1)`, with 23-bit cookies allocated globally per low-byte
slot and balanced across eligible free slots. Neither table teardown nor PID reuse
resets these counters. See [identifier lifetime](identifier-lifetime.md) for budgets.

No CAP_MANAGE or arbitrary PID control is granted by this API.

Publication of completion occurs after owned handles, image pages, page tables
and kernel/thread stacks, including nested object destruction, are reclaimed.
Cleanup is incremental; failed startup may return before its unpublished slot
is reclaimed, without consuming a PID generation. Address-space maintenance
may delay resuming an object wait; its original deadline remains absolute,
and notifications never copy into a gated address space.
The small immutable record survives
execution-slot reuse, until its last observer closes. Handles retain the
existing generation/cookie checks; PID is diagnostic, not observation authority.

Closing an observer, normal observer exit or observer fault does not cancel a
running child. The child owns one execution reference, released after cleanup;
if no observers remain the record then disappears automatically. A running
orphan still consumes a slot/record until it terminates. Completed records with
observers cannot be silently evicted: a full pool rejects new tracked launches.
Untracked old launches do not consume completion records. Job supervision and
disconnect cancellation are part of managed runs.

Nonblocking result queries return S_AGAIN while pending. The SDK uses explicit
blocking waits; the kernel retains saved user registers and wait metadata rather
than suspending a C++ call stack or retaining unchecked user pointers.
ShellBridge `run` reports creation.
The v2 managed protocol reports the final result and captures.

## Verification

Run repository-root `regression.ps1 -Suite policy`. The poltest.snx probe executes in actual
CPL3, checks fixed wire layouts, output canaries, invalid capacities/flags,
readonly/guard-page output, every denied legacy entry, meaningful private-file
and deputy requests, spawn downgrade routes, local events/rights/threads and
immutable policy. The host checks actual completion/fault counters, PID cleanup,
resource recovery and a subsequent compatibility launch. Select other affected
interfaces according to the [module guide](../tests/TESTING.md).

SYS_CALENDAR=0x14b provides a versioned 32-byte read-only RTC calendar query in both policies. See [shell-tools.md](shell-tools.md) for the ABI and failure rules.

SYS_WORKSPACE=0x14c is restricted to the kernel-started console host. SYS_DIRECTORY_COMMIT=0x14d requires an owned directory handle with COMMIT. See [workspace-shell.md](workspace-shell.md).

## Native text console

SYS_CONSOLE=0x150 is restricted to the conhost process created by the trusted kernel boot entry. Strict processes, writable copies and ordinary launches of conhost receive S_DENIED. EBX=0 reads one decoded PS/2 key (ECX=EDX=0, zero means no input). EBX=1 presents a ConsoleFrame at ECX with EDX=sizeof(ConsoleFrame). The kernel validates the complete read buffer and cursor before writing 2000 VGA cells. Cursor 2000 hides the caret. EBX=2 waits for console work with a 24-byte ConsoleWaitRequest at ECX and EDX=24. See [text-console.md](text-console.md).

用户缓冲区准备、部分匿名页驻留与复制失败的内核契约见 [mm-access.md](mm-access.md)。
