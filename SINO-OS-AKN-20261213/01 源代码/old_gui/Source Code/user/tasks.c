#include "sdk.h"

#define T(zh,en) (lang ? en : zh)
static UiScene scene;
static TaskStats rows[8];
static int lang,count,confirm;
static u32 selected,ending;
static const char *notice;

static int index_of(u32 pid) {
  for (int i=0;i<count;i++) if (rows[i].info.pid==pid) return i;
  return -1;
}
static int refresh(void) {
  count=api(SYS_TASK_STATS,0,(u32)rows,8);
  if (count<0) return count;
  if (ending && index_of(ending)<0) {
    Log("TASK MANAGER process removed\n");
    ending=0;
    notice=T("进程已结束","Task ended");
  }
  if (index_of(selected)<0) {
    selected=0;
    confirm=0;
  }
  return count;
}
static void value(int x,int y,u32 n,u32 color) {
  char s[12];
  number(n,s);
  ui_mono(&scene,x,y,s,color);
}
static void action(void) {
  int i=index_of(selected);
  if (i<0 || rows[i].self || rows[i].info.state!=1) {
    notice=T("请选择其他正在运行的进程","Select another running process");
    return;
  }
  if (!confirm) { confirm=1; return; }
  int r=api(SYS_KILL,selected,0,0);
  notice=r<0 ? T("无法结束进程","Could not end task") : T("已请求结束进程","Termination requested");
  if (r==0) {
    ending=selected;
    Log("TASK MANAGER termination accepted: ");
    Log(rows[i].info.name);
    Log("\n");
  }
  selected=0;
  confirm=0;
  refresh();
}
static int draw(int w) {
  ui_begin(&scene);
  ui_fill(&scene,2,30,626,368,0xeff3f7);
  ui_fill(&scene,12,42,606,264,0xffffff);
  ui_fill(&scene,12,42,606,30,0xd9e4ef);
  ui_text(&scene,20,47,T("进程","Process"));
  ui_text(&scene,228,47,"PID");
  ui_text(&scene,294,47,T("线程","Threads"));
  ui_text(&scene,371,47,T("阻塞","Blocked"));
  ui_text(&scene,451,47,T("内存 KiB","RAM KiB"));
  ui_text(&scene,539,47,T("调度次数","Runs"));
  for (int i=0;i<count;i++) {
    ProcessInfo *p=&rows[i].info;
    int y=73+i*29;
    int focus=p->pid==selected;
    u32 color=focus?0xffffff:rows[i].self?0x176aa0:0x223649;
    if (focus) ui_fill(&scene,12,y,606,28,0x245e99);
    ui_mono_clip(&scene,20,y+6,196,p->name,color);
    value(228,y+6,p->pid,color);
    value(294,y+6,p->threads,color);
    value(371,y+6,rows[i].waiting,color);
    value(451,y+6,p->pages*4,color);
    value(539,y+6,rows[i].dispatches,color);
  }
  ui_text(&scene,16,316,confirm?T("强制结束所选进程？未保存的数据会丢失。","Force quit the selected task? Unsaved data will be lost."):notice);
  ui_text(&scene,16,356,T("用户进程","User tasks"));
  value(122,357,count,0x245e99);
  ui_button(&scene,336,350,116,confirm?T("取消","Cancel"):T("刷新","Refresh"));
  ui_button(&scene,462,350,156,confirm?T("确认结束","Force quit"):T("结束任务","End task"));
  return Scene(w,&scene);
}
int main(void) {
  lang=UiLanguage();
  int w=Window(T("任务管理器","Task Manager"),630,400);
  if (w<0 || refresh()<0) return 1;
  notice=T("按进程 ID 选择，蓝色文字表示本窗口","Selection follows PID. Blue text marks this window.");
  int dirty=1;
  u32 last=0;
  for (;;) {
    UiEvent e;
    while (Event(&e)==S_OK) {
      int k=e.type==MSG_KEY?e.key:0;
      if (e.type==MSG_CLOSE) return 0;
      if (k==27 || ui_hit(&e,336,350,116,26)) {
        confirm=0;
        refresh();
      } else if (k==13 || ui_hit(&e,462,350,156,26)) action();
      else if (k==0x148 || k==0x150 || ui_hit(&e,12,73,606,count*29)) {
        int i=index_of(selected);
        if (k==0x148) i=i<=0?count-1:i-1;
        else if (k==0x150) i=i+1>=count?0:i+1;
        else i=(e.y-73)/29;
        if (i>=0 && i<count) selected=rows[i].info.pid;
        confirm=0;
        notice=T("回车结束任务，Esc 取消","Enter to end task, Esc to cancel");
      } else continue;
      dirty=1;
    }
    u32 now=api(SYS_TICKS,0,0,0);
    if (now-last>=50) {
      if (refresh()<0) return 1;
      last=now;
      dirty=1;
    }
    if (dirty && draw(w)<0) return 1;
    dirty=0;
    Yield(3);
  }
}
