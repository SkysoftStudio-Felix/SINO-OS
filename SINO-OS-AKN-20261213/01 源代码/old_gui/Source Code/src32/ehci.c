/* EHCI asynchronous control and high-speed bulk transfers. Only one
   directly attached disk. No periodic schedule or transaction translators. */
#include "ehci.h"
#include "kernel.h"
#include "lib/kstring.h"
#include "mm/page.h"
#include "mm/paging.h"
#include "klog.h"

enum { CMD=0, STATUS=1, INTR=2, FRAME=3, SEGMENT=4, ASYNC=6, CONFIG=16, PORT=17 };
enum { RUN=1, RESET=2, ENABLE=32, HALTED=4096, RUNNING=32768, ACTIVE=128 };
typedef struct {
  volatile u32 next,alt,token,buffer[5];
} Transfer;
typedef struct {
  volatile u32 link,endpoint,cap,current;
  Transfer overlay;
  u32 padding[4];
  Transfer td[3];
} Schedule;
_Static_assert(sizeof(Transfer)==32 && sizeof(Schedule)==160,"EHCI descriptor layout");
static Schedule *queue;
static volatile u32 *op;
static u32 ports,selected,address;
static int dead;
static int wait_reg(int index,u32 mask,u32 wanted) {
  for (u32 i=0;i<2000000;i++) if ((op[index]&mask)==wanted) return 1;
  return 0;
}
static void delay(u32 duration) {
  u32 start=ticks;
  while (ticks-start<duration) halt();
}
int ehci_init(u32 pci,u32 base) {
  volatile u32 *caps=paging_map_boot_mmio(0xe0400000u,base&~4095u,4096);
  if (!caps) return 0;
  caps+=(base&4095u)/4;
  u32 offset=caps[0]&255;
  ports=caps[1]&15;
  if ((caps[0]>>16)!=0x100 || offset<16 || (offset&3) || !ports ||
      (base&4095u)+offset+(PORT+ports)*4>4096) return 0;
  /* Leave firmware-controlled controllers alone. */
  u32 ext=(caps[2]>>8)&255;
  if (ext>=64 && !(ext&3)) {
    u32 v;
    __asm__ volatile("outl %0,%1"::"a"(pci|ext),"Nd"((u16)0xcf8));
    __asm__ volatile("inl %1,%0":"=a"(v):"Nd"((u16)0xcfc));
    if ((v&255)==1 && (v&65536)) return 0;
  }
  op=caps+offset/4;
  op[INTR]=0;
  op[CMD]=0;
  if (!wait_reg(STATUS,HALTED,HALTED)) return 0;
  op[CMD]=RESET;
  if (!wait_reg(CMD,RESET,0)) return 0;
  queue=page_alloc();
  if (!queue) return 0;
  if (caps[2]&1) op[SEGMENT]=0;
  op[CMD]=RUN;
  if (!wait_reg(STATUS,HALTED,0)) return 0;
  op[CONFIG]=1;
  for (u32 i=0;i<ports;i++) op[PORT+i]=0x1000;
  delay(3);
  selected=ports;
  pr_debug("USB EHCI controller ready\n");
  return 1;
}
u32 ehci_state(void) {
  if (!queue || dead) return 0;
  if (selected==ports) {
    for (u32 i=0;i<ports;i++) if (op[PORT+i]&1) {selected=i;break;}
    if (selected==ports) return 0;
  }
  u32 state=op[PORT+selected];
  if (!(state&1)) selected=ports;
  else if (state&2) op[PORT+selected]=0x1002;
  return state&7;
}
int ehci_reset(void) {
  if (dead || selected==ports) return 0;
  address=0;
  op[PORT+selected]=0x1102;
  delay(6);
  op[PORT+selected]=0x1000;
  delay(2);
  return (op[PORT+selected]&7)==5;
}
static void prepare(int i,u32 pid,u32 toggle,u8 *buf,u32 n) {
  Transfer *t=&queue->td[i];
  t->next=t->alt=1;
  t->buffer[0]=(u32)buf;
  t->token=(toggle<<31)|(n<<16)|(3<<10)|(pid<<8)|ACTIVE;
  if (i) queue->td[i-1].next=(u32)t;
}
static int run(u32 ep,u32 packet,int last) {
  if (dead || selected==ports || (op[PORT+selected]&7)!=5) return 0;
  queue->link=(u32)queue|2;
  queue->endpoint=address|(ep<<8)|(2<<12)|(1<<14)|(1<<15)|(packet<<16);
  queue->cap=1u<<30;
  queue->current=0;
  memset(&queue->overlay,0,sizeof(queue->overlay));
  queue->overlay.next=(u32)queue->td;
  queue->overlay.alt=1;
  __asm__ volatile("":::"memory");
  op[ASYNC]=(u32)queue;
  op[CMD]=RUN|ENABLE;
  u32 start=op[FRAME];
  for (u32 i=0;i<4000000;i++) {
    if (!(queue->td[last].token&ACTIVE) || (queue->overlay.token&64) ||
        ((op[FRAME]-start)&0x3fff)>1600) break;
  }
  op[CMD]=RUN;
  if (!wait_reg(STATUS,RUNNING,0)) {
    op[CMD]=0;
    dead=1;
    return 0;
  }
  __asm__ volatile("":::"memory");
  for (int i=0;i<=last;i++) if (queue->td[i].token&0x7fff00fc) return 0;
  return 1;
}
int ehci_control(u8 *setup,u8 *data,u32 bytes) {
  if (dead || bytes>128) return 0;
  prepare(0,2,0,setup,8);
  if (bytes) prepare(1,1,1,data,bytes);
  prepare(bytes?2:1,!(setup[0]&128),1,0,0);
  if (!run(0,64,bytes?2:1)) return 0;
  if (setup[1]==5) address=setup[2];
  return 1;
}
int ehci_bulk(int input,u32 endpoint,u32 toggle,u8 *data,u32 bytes) {
  if (dead || !bytes || bytes>512) return 0;
  prepare(0,input,toggle,data,bytes);
  return run(endpoint,512,0);
}
