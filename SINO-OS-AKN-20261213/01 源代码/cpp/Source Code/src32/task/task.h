#ifndef SINO_TASK_H
#define SINO_TASK_H
#include "../api.h"
#include "../interactive.h"
#include "../kernel.h"
#include "../object.h"
#ifdef __cplusplus
extern "C" {
#endif
extern volatile u32 user_switch_out;
extern u32 process_faults, process_switches, process_exits;
void process_init(void);
int process_launch_console(void);
int process_launch(const char *, u32);
int process_launch_args(const char *, u32, const char *);
/* Trusted kernel launch only. No user syscall can select compatibility mode. */
int process_launch_strict(const char *, const char *);
int process_workspace_frontend(u32);
int process_desktop_run(u32, u32, const DesktopRun*);
void process_completion_release(int);
void process_stream_release(int);
void process_pipe_wake(const Object*);
/* Trusted kernel entry points; the user syscall validates all pointers first. */
int process_run_start(Handle *, const RunSpec *);
int process_run_start_directory(Handle *, const RunSpec *, u32, u32);
int process_run_start_bound(Handle *, const RunSpec *, u32, u32, const u32 *);
int process_run_result(Handle *, u32, RunResult *);
int process_run_read(Handle *, u32, u32, u32, void *, u32);
int process_cancel_owned(Handle *, u32);
Handle* process_terminal_target(Handle*,u32,u32*);
Handle* process_interactive_handles(u32);
int process_terminal_cancel(u32);
int process_interactive_result(Handle*,u32,ProcessCompletion*);
void process_run_limits(RunLimits *);
int process_list(ProcessInfo *, u32);
int process_alive(u32);
int process_kill(u32, i32);
void process_step(void);
int process_interrupt(Frame *);
void process_tests(void);
#ifdef __cplusplus
}
namespace mm { struct AddressSpace; }
namespace task {
void handleClosed(Handle* table, u32 handle, u32 object);
// Borrow the current process's VMA tree while its address space stays bound.
mm::AddressSpace* userAddressSpace(const u32* pd);
int prepareUserPage(u32* pd, u32 page, bool write);
void terminalForeground(u32 pid, bool foreground);
int interactiveStart(Handle* owner, const InteractiveSpec* spec, int directory,
                     void* session, u32 shellPid, u32* pid);
}
#endif
#endif
