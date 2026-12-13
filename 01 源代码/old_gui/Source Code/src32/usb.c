#include "kernel.h"
#include "usb.h"
#include "ehci.h"
#include "klog.h"
#include "mm/page.h"
#include "lib/kstring.h"

/* One UHCI queue head per root port. Only the desktop loop and synchronous
   disk operations switch the active software context, never interrupt handlers. */
typedef struct { volatile u32 link,status,token,buffer; } TD;
typedef struct {
  volatile u32 horizontal,element;
  u32 reserved[2];
  TD td[20];
  u8 setup[8],data[128],report[8],previous[8],bulk[512];
} Queue;
typedef struct {
  Queue *schedule;
  u16 reg;
  u32 slow,addr,ep,bit,packet_size,type,bytes;
  u32 input,output,in_bit,out_bit,capacity,serial;
  u32 since;
  int pending,failed;
} Device;
static Device ports[3], *active, *storage;
static int high(void) { return active==&ports[2]; }
static u16 io;
static u32 last;
static int disk_start(void);
enum { ACTIVE=1u<<23, ERRORS=0x760000, END=1, IN=0x69, OUT=0xe1, SETUP=0x2d };
static void delay(u32 n) {
  u32 begin=ticks;
  while (ticks-begin<n) halt();
}
static void write32(u16 reg,u32 value) {
  __asm__ volatile("outl %0,%1"::"a"(value),"Nd"(reg):"memory");
}
static u32 config(u32 dev,u32 reg) {
  write32(0xcf8,dev|reg);
  u32 v;
  __asm__ volatile("inl %1,%0":"=a"(v):"Nd"((u16)0xcfc));
  return v;
}
_Static_assert(sizeof(Queue)<=4096,"UHCI queue page");
static void descriptor(int n,u32 pid,u32 ep,u32 data1,u8 *buf,u32 bytes) {
  TD *td=&active->schedule->td[n];
  td->link=END;
  td->status=ACTIVE|active->slow|(3u<<27)|2047;
  td->token=pid|(active->addr<<8)|(ep<<15)|(data1<<19)|(((bytes-1)&2047)<<21);
  td->buffer=(u32)buf;
  if (n) active->schedule->td[n-1].link=(u32)td|4;
}
static void publish(void) {
  __asm__ volatile("":::"memory");
  active->schedule->element=(u32)active->schedule->td;
}
static int control(u8 type,u8 request,u16 value,u16 index,u16 length) {
  if (length>sizeof(active->schedule->data)) return 0;
  u8 setup[8]={type,request,value,value>>8,index,index>>8,length,length>>8};
  memcpy(active->schedule->setup,setup,8);
  if (high()) return ehci_control(active->schedule->setup,active->schedule->data,length);
  descriptor(0,SETUP,0,0,active->schedule->setup,8);
  int n=1;
  for (int i=0;i<length;i+=(int)active->packet_size,n++)
    descriptor(n,IN,0,n&1,active->schedule->data+i,(u32)(length-i)<active->packet_size?(u32)(length-i):active->packet_size);
  descriptor(n,(type&128)?OUT:IN,0,1,0,0);
  publish();
  u32 start=ticks;
  while (!(active->schedule->element&END) && ticks-start<12) halt();
  if (!(active->schedule->element&END)) return 0;
  for (int i=0;i<=n;i++) {
    u32 status=active->schedule->td[i].status;
    if (status&(ERRORS|ACTIVE)) return 0;
    if ((status&2047)!=(active->schedule->td[i].token>>21)) return 0;
  }
  return 1;
}
static int enumerate(void) {
  if (high()) {
    if (!ehci_reset()) return 0;
  } else {
    outw(active->reg,0x200);
    delay(6);
    outw(active->reg,0);
    delay(2);
    outw(active->reg,0x0e);
    delay(2);
    u16 state=inw(active->reg);
    if ((state&5)!=5) return 0;
    active->slow=(state&0x100)?1u<<26:0;
  }
  if (!control(128,6,0x100,0,8)) return 0;
  active->packet_size=active->schedule->data[7];
  if (active->packet_size!=8 && active->packet_size!=16 && active->packet_size!=32 && active->packet_size!=64) return 0;
  u32 assigned=1+(u32)(active-ports);
  if (!control(0,5,assigned,0,0)) return 0;
  active->addr=assigned;
  delay(1);
  if (!control(128,6,0x200,0,9)) return 0;
  int size=active->schedule->data[2]+256*active->schedule->data[3];
  if (size<9 || size>128 || !control(128,6,0x200,0,size)) return 0;
  int iface=-1;
  u8 configuration=active->schedule->data[5];
  for (int i=0;i+2<=size;) {
    u8 *d=active->schedule->data+i;
    if (d[0]<2 || i+d[0]>size) return 0;
    if (d[1]==4) {
      iface=-1;
      if (d[0]>=9 && !d[3]) {
        if (!high() && d[5]==3 && d[6]==1 && (d[7]==1 || d[7]==2)) {
          iface=d[2]; active->type=d[7];
        } else if (!active->slow && d[5]==8 && d[6]==6 && d[7]==80) {
          iface=d[2]; active->type=3; active->input=active->output=0;
        }
      }
    }
    if (iface>=0 && d[1]==5 && d[0]>=7 && (d[2]&15)) {
      if (active->type==3 && (d[3]&3)==2 && (d[4]+256*d[5])==(high()?512:64)) {
        if (d[2]&128) active->input=d[2]&15; else active->output=d[2]&15;
        if (active->input && active->output) break;
      } else if (active->type!=3 && !d[5] && (d[2]&128) && (d[3]&3)==3 && d[4]>=(active->type==1?8:3)) {
        active->ep=d[2]&15;
        active->bytes=d[4]>8?8:d[4];
        break;
      }
    }
    i+=d[0];
  }
  if (iface<0 || !control(0,9,configuration,0,0)) return 0;
  if (active->type==3) return active->input && active->output && disk_start();
  return active->ep && control(0x21,11,0,iface,0);
}
static void arm(void) {
  descriptor(0,IN,active->ep,active->bit,active->schedule->report,active->bytes);
  publish();
}
static int connected(void) {
  /* A sticky connection change also invalidates a rapidly replaced device. */
  return high()?ehci_state()==5:(inw(active->reg)&7)==5;
}
static void attach(void) {
  u16 reg=active->reg;
  Queue *schedule=active->schedule;
  memset(active,0,sizeof(*active));
  active->reg=reg;
  active->schedule=schedule;
  active->packet_size=8;
  if (!enumerate() || !connected() || (active->type==3 && storage)) {
    pr_debug("USB enumeration failed address/type/td/port: ");
    pr_debug_hex(active->addr); pr_debug_hex(active->type);
    pr_debug_hex(active->schedule->td[0].status); pr_debug_hex(high()?ehci_state():inw(active->reg));
    pr_debug("\n");
    active->schedule->element=END;
    if (!high()) outw(active->reg,0x0a);
    active->type=active->capacity=0;
    active->failed=1;
    return;
  }
  if (active->type==3) {
    storage=active;
    pr_debug(high()?"USB EHCI high-speed disk ready\n":"USB UHCI read-only disk ready\n");
    return;
  }
  pr_debug(active->type==2?"USB UHCI mouse ready\n":"USB UHCI boot keyboard ready\n");
  arm();
}
static void uhci_init(void) {
  for (u32 dev=0x80000000;dev<0x80010000;dev+=256) {
    u32 id=config(dev,0);
    if (id!=0x70208086 && id!=0x71128086) continue;
    u32 bar=config(dev,0x20);
    if (!(bar&1) || bar<0x100 || bar>0xffe1) continue;
    io=bar&~31u;
    u16 command=config(dev,4);
    outw(0xcfc,command|5);
    /* Disable legacy keyboard emulation before handing the schedule to UHCI. */
    config(dev,0xc0);
    outw(0xcfc,0);
    outw(io,0);
    delay(1);
    outw(io,2);
    delay(1);
    if (inw(io)&2) return;
    u32 *frames=page_alloc_run(3);
    if (!frames) return;
    for (int i=0;i<2;i++) {
      active=&ports[i];
      active->reg=io+16+2*i;
      active->schedule=(Queue*)(frames+1024*(i+1));
      active->schedule->horizontal=i?END:((u32)(frames+2048)|2);
      active->schedule->element=END;
    }
    for (int i=0;i<1024;i++) frames[i]=(u32)ports[0].schedule|2;
    outw(io+4,0);
    outw(io+6,0);
    write32(io+8,(u32)frames);
    outw(io,0xc1);
    for (int i=0;i<2;i++) {
      active=&ports[i];
      if (inw(active->reg)&1) attach();
    }
    return;
  }
}
void usb_init(void) {
  uhci_init();
  for (u32 dev=0x80000000;dev<0x80010000;dev+=256) {
    if ((config(dev,8)>>8)!=0x0c0320) continue;
    u32 bar=config(dev,0x10);
    if (!(bar&~15u) || (bar&3) || ((bar&4) && config(dev,0x14))) continue;
    u16 cmd=config(dev,4);
    outw(0xcfc,cmd|6);
    if (!ehci_init(dev,bar&~15u)) return;
    active=&ports[2];
    active->schedule=page_alloc();
    if (active->schedule && (ehci_state()&1)) attach();
    return;
  }
}
static void emit(u8 usage,int up) {
  static const u8 map[]={
    0,0,0,0,30,48,46,32,18,33,34,35,23,36,37,38,50,49,24,25,16,19,31,20,22,47,17,45,21,44,
    2,3,4,5,6,7,8,9,10,11,28,1,14,15,57,12,13,26,27,43,43,39,40,41,51,52,53,58,
    59,60,61,62,63,64,65,66,67,68,87,88,0,0,0,82,71,73,83,79,81,77,75,80,72,
    69,53,55,74,78,28,79,80,81,75,76,77,71,72,73,82,83
  };
  if (usage>=sizeof(map) || !map[usage]) return;
  if ((usage>=73 && usage<=82) || usage==84 || usage==88) keyboard_enqueue(0xe0);
  keyboard_enqueue(map[usage]|up);
}
static int contains(u8 *report,u8 code) {
  for (int i=2;i<8;i++) if (report[i]==code) return 1;
  return 0;
}
static void update(void) {
  static const u8 modifiers[]={29,42,56,0,29,54,56,0};
  u8 *old=active->schedule->previous,*now=active->schedule->report;
  if (active->type==2) {
    static int moved;
    if (!moved && (now[1] || now[2])) {
      moved=1;
      pr_debug("USB mouse movement\n");
    }
    cli();
    mouse_emit(mouse_x+(i8)now[1],mouse_y+(i8)now[2],now[0]&7,0);
    sti();
    return;
  }
  if (contains(now,1)) return;
  static int first=1;
  if (first && now[2]) {
    first=0;
    pr_debug("USB HID input active\n");
  }
  cli();
  for (int i=2;i<8;i++) if (old[i] && !contains(now,old[i])) emit(old[i],128);
  for (int i=0;i<8;i++) if (modifiers[i] && ((old[0]^now[0])&(1<<i))) {
    if (i==4 || i==6) keyboard_enqueue(0xe0);
    keyboard_enqueue(modifiers[i]|((now[0]&(1<<i))?0:128));
  }
  for (int i=2;i<8;i++) if (now[i] && !contains(old,now[i])) emit(now[i],0);
  memcpy(old,now,8);
  sti();
}
static void detach(void) {
  int old_kind=active->type;
  if (storage==active) storage=0;
  active->schedule->element=END;
  if (!high()) outw(active->reg,0x0a);
  delay(1); /* retire any DMA fetched before the unlink */
  if (old_kind==1 || old_kind==2) {
    memset(active->schedule->report,0,8);
    update();
  }
  Queue *saved=active->schedule;
  u16 reg=active->reg;
  memset(active,0,sizeof(*active));
  active->schedule=saved;
  active->reg=reg;
  memset(active->schedule->previous,0,8);
  if (old_kind) pr_debug(high()?"USB EHCI device removed\n":"USB UHCI device removed\n");
}
static void poll_one(void) {
  u16 state=high()?ehci_state():inw(active->reg);
  if (active->type && ((state&7)!=5 || (active->type==3 && !active->capacity))) {
    detach();
    return;
  }
  if (!active->type) {
    if (!(state&1) || (state&2)) {
      if ((state&2) && !high()) outw(active->reg,0x0a);
      active->failed=active->pending=0;
      return;
    }
    if (active->failed) return;
    if (!active->pending) {active->pending=1;active->since=ticks;return;}
    if (ticks-active->since>=10) attach();
    return;
  }
  if (active->type==3 || !(active->schedule->element&END)) return;
  __asm__ volatile("":::"memory");
  u32 status=active->schedule->td[0].status;
  if (!(status&(ACTIVE|ERRORS)) && (status&2047)>=(active->type==2?2u:7u) && (status&2047)<active->bytes) {
    active->bit^=1;
    update();
  }
  arm();
}

int usb_poll(void) {
  if (ticks==last) return 0;
  last=ticks;
  int changed=0;
  for (int i=0;i<3;i++) {
    if (!ports[i].schedule) continue;
    Device *old=storage;
    active=&ports[i];
    poll_one();
    if (old!=storage) changed=1;
  }
  return changed;
}

/* Bulk-only transport. A synchronous transfer can run inside int 80h with
   interrupts masked, so use the UHCI frame counter and a bounded poll. */
static int bulk(int input,u32 length) {
  u32 *bit=input?&active->in_bit:&active->out_bit;
  if (high()) {
    if (!ehci_bulk(input,input?active->input:active->output,*bit,active->schedule->bulk,length)) return 0;
    *bit^=1;
    return 1;
  }
  u32 n=(length+63)/64;
  for (u32 i=0;i<n;i++) {
    u32 bytes=length-i*64;
    descriptor(i,input?IN:OUT,input?active->input:active->output,*bit^(i&1),active->schedule->bulk+i*64,bytes>64?64:bytes);
  }
  publish();
  u16 start=inw(io+6);
  for (u32 i=0;!(active->schedule->element&END);i++) {
    if (i>=2000000 || ((inw(io+6)-start)&2047)>150) {
      active->schedule->element=END; active->capacity=0; return 0;
    }
  }
  __asm__ volatile("":::"memory");
  for (u32 i=0;i<n;i++) {
    u32 status=active->schedule->td[i].status;
    if ((status&(ACTIVE|ERRORS)) || (status&2047)!=(active->schedule->td[i].token>>21)) return 0;
  }
  *bit^=n&1;
  return 1;
}
static int command(u8 op,u32 lba,u8 *dst,u32 bytes) {
  volatile u32 *cb=(volatile u32*)active->schedule->bulk;
  memset(active->schedule->bulk,0,31);
  cb[0]=0x43425355; cb[1]=++active->serial; cb[2]=bytes;
  u8 *p=active->schedule->bulk;
  p[12]=op==0x2a?0:128; p[14]=op==3?6:10; p[15]=op;
  if (op==0x28 || op==0x2a) {
    for (int i=0;i<4;i++) p[17+i]=(u8)(lba>>(24-8*i));
    p[23]=1;
  } else if (op==3) p[19]=18;
  if (!bulk(0,31)) return 0;
  if (op==0x2a) {
    memcpy(p,dst,bytes);
    if (!bulk(0,bytes)) return 0;
  } else {
    if (!bulk(1,bytes)) {
      /* No data phase on a failed SCSI command: an early CSW is a
         completed IN transaction, but never valid sector data. */
      if (!high() && bytes<=64 && (active->schedule->td[0].status&(ACTIVE|ERRORS|2047))==12 &&
          cb[0]==0x53425355 && cb[1]==active->serial) active->in_bit^=1;
      return 0;
    }
    memcpy(dst,p,bytes);
  }
  if (!bulk(1,13)) return 0;
  if (cb[0]!=0x53425355 || cb[1]!=active->serial || cb[2] || p[12]) {
    pr_debug("USB SCSI status/residue ");pr_debug_hex(p[12]);pr_debug_hex(cb[2]);pr_debug("\n");
    return 0;
  }
  return 1;
}
static int disk_start(void) {
  u8 info[18];
  int ready=0;
  for (int attempt=0;attempt<3;attempt++) {
    command(3,0,info,18);
    if (command(0x25,0,info,8)) {ready=1;break;}
    if (!connected()) break;
    delay(5);
  }
  if (!ready) {pr_debug("USB read capacity failed\n");return 0;}
  if (info[4] || info[5] || info[6]!=2 || info[7]) return 0;
  active->capacity=1+((u32)info[0]<<24 | (u32)info[1]<<16 | (u32)info[2]<<8 | info[3]);
  return active->capacity!=0;
}
static int transfer(u8 op,u32 lba,u8 *data) {
  if (!storage) return 0;
  active=storage;
  if (lba>=active->capacity) return 0;
  if (!connected()) {active->capacity=0;return 0;}
  if (command(op,lba,data,512) && connected()) return 1;
  /* A failed transfer may leave bulk toggles out of sync. Revoke this
     mount before another syscall can issue a command, then re-enumerate. */
  active->capacity=0;
  return 0;
}
int usb_write(u32 lba,const u8 *src) { return transfer(0x2a,lba,(u8*)src); }
u32 usb_sectors(void) { return storage?storage->capacity:0; }
int usb_read(u32 lba,u8 *dst) { return transfer(0x28,lba,dst); }
