#include "netui.h"
#include "lan.h"

/* Stop-and-wait datagrams, little endian. No remote filenames are used for I/O. */
enum { PORT=41732, BLOCK=480, OFFER=1, NEXT, DATA, DONE, REFUSE };
enum { IDLE, ASK, SENDING, RECEIVING };
typedef struct {
  u32 magic,op,id,size,crc,offset;
  u8 data[BLOCK];
} Packet;
#define MAGIC 0x31465353u
#define HEADER (sizeof(Packet)-BLOCK)
static NetState net;
static int fd=-1,mode,focus,selected,tries,accepted;
static char peer[16],path[128]="/home/user/welcome.txt",remote[16],name[32],saved[64];
static u8 file[DATA_FILE_MAX];
static u32 nonce,seq,size,crc,offset,ip,deadline,done_ip,done_id,done_crc,done_size;
static const char *status;

static u32 checksum(u32 n) {
  u32 c=~0u;
  for (u32 i=0;i<n;i++) {
    c^=file[i];
    for (int j=0;j<8;j++) c=(c>>1)^((0u-(c&1))&0xedb88320u);
  }
  return ~c;
}
static void send_packet(Packet *p,u32 address,u32 bytes) {
  SockAddress to={address,PORT,2};
  sendto(fd,p,HEADER+bytes,&to);
}
static void transmit(u32 op) {
  Packet out={MAGIC,op,seq,size,crc,offset,{0}};
  u32 bytes=0;
  if (op==OFFER) {
    bytes=strlen(name);
    memcpy(out.data,name,bytes);
  } else if (op==DATA) {
    bytes=size-offset;
    if (bytes>BLOCK) bytes=BLOCK;
    memcpy(out.data,file+offset,bytes);
  }
  send_packet(&out,ip,bytes);
  deadline=Tick()+(op==OFFER?100:40);
}
static void cancel(const char *reason) {
  if (mode) transmit(REFUSE);
  mode=IDLE;
  status=reason;
}
static void setup(void) {
  NetState next={0};
  api(SYS_NET_STATE,(u32)&next,sizeof(next),0);
  if (fd>=0 && next.address==net.address && next.link==net.link && next.mask==net.mask) return;
  if (fd>=0) Close(fd);
  fd=-1;
  mode=IDLE;
  net=next;
  status=T("等待网络地址","Waiting for network");
  if (!net.link || !net.address) return;
  SockAddress bindto={net.address,PORT,2};
  fd=socket(NET_UDP);
  if (fd<0 || api(SYS_BIND,fd,(u32)&bindto,0)<0) {
    if (fd>=0) Close(fd);
    fd=-1;
    status=T("端口不可用","Port unavailable");
    return;
  }
  status=T("仅在可信网络使用，文件未加密","Trusted LAN only. Files are unencrypted.");
}
static void start(void) {
  ip=parse_ipv4(peer);
  if (fd<0 || !lan_peer(net,ip)) {
    status=T("请输入同网段的私有 IP","Enter another private address on this subnet");
    focus=0; selected=1;
    return;
  }
  const char *base=path;
  for (const char *s=path;*s;s++) if (*s=='/') base=s+1;
  int n=Read(path,file,sizeof(file));
  if (n<=0 || !*base || strlen(base)>=sizeof(name)) {
    status=T("请选择可读的非空文件，最大 1 MiB","Select a readable nonempty file up to 1 MiB");
    return;
  }
  saved[0]=0;
  copy(name,base);
  size=n;
  seq=++nonce;
  if (!seq) seq=++nonce;
  offset=0;
  crc=checksum(size);
  tries=0;
  accepted=0;
  mode=SENDING;
  status=T("等待对方接收","Waiting for acceptance");
  transmit(OFFER);
}
static void finish(void) {
  if (checksum(size)!=crc) { cancel(T("校验失败","Checksum mismatch")); return; }
  /* A local, non-executable name. Exclusive create and disk commit are one syscall. */
  int r=S_EXISTS;
  for (int i=0;i<100 && r==S_EXISTS;i++) {
    copy(saved,"/home/user/Documents/LAN-");
    number(seq+i,saved+strlen(saved));
    copy(saved+strlen(saved),".bin");
    r=CreateAtomic(saved,file,size);
  }
  if (r<0) { cancel(T("保存失败，请检查数据盘","Save failed. Check the data disk.")); return; }
  done_ip=ip; done_id=seq; done_crc=crc; done_size=size;
  transmit(DONE);
  mode=IDLE;
  status=T("校验通过，已保存","Verified and saved");
  Log("SHARE SAVED\n");
}
static int receive(void) {
  Packet p;
  SockAddress from;
  int n=recvfrom(fd,&p,sizeof(p),&from);
  if (n<(int)HEADER || p.magic!=MAGIC || from.port!=PORT || !lan_peer(net,from.address) ||
      !p.size || p.size>DATA_FILE_MAX || !p.id) return 0;
  u32 bytes=(u32)n-HEADER;
  if (from.address==done_ip && p.id==done_id && p.size==done_size && p.crc==done_crc) {
    if (p.op==DATA) { p.op=DONE; p.offset=p.size; send_packet(&p,from.address,0); }
    return 0;
  }
  if (mode==IDLE && p.op==OFFER && bytes && bytes<sizeof(name)) {
    for (u32 i=0;i<bytes;) {
      int k=glyph(p.data+i,bytes-i);
      if (!k || p.data[i]=='/' || p.data[i]=='\\') return 0;
      i+=k;
    }
    saved[0]=0;
    memcpy(name,p.data,bytes); name[bytes]=0;
    seq=p.id; ip=from.address; size=p.size; crc=p.crc; offset=0;
    format_ip(remote,ip);
    mode=ASK;
    deadline=Tick()+3000;
    status=T("收到文件请求，请确认来源后接收","Incoming file. Verify the sender before accepting.");
    Log("SHARE OFFER\n");
    return 1;
  }
  if (!mode || from.address!=ip || seq!=p.id || crc!=p.crc || size!=p.size) return 0;
  if (p.op==REFUSE) {
    mode=IDLE; status=T("对方取消或保存失败","Peer cancelled or could not save"); return 1;
  }
  if (mode==SENDING && p.op==NEXT && !bytes && p.offset<size &&
      (p.offset==offset || (accepted && offset+BLOCK==p.offset && offset+BLOCK<size))) {
    accepted=1;
    offset=p.offset;
    tries=0;
    status=T("正在发送","Sending");
    transmit(DATA);
    return 1;
  }
  if (mode==SENDING && accepted && p.op==DONE && !bytes && p.offset==size && size-offset<=BLOCK) {
    mode=IDLE; status=T("对方已确认保存","Peer confirmed save");
    Log("SHARE DONE\n");
    return 1;
  }
  if (mode==RECEIVING && p.op==DATA) {
    if (p.offset!=offset || bytes!=(size-offset>BLOCK?BLOCK:size-offset)) return 0;
    memcpy(file+offset,p.data,bytes);
    offset+=bytes;
    tries=0;
    if (offset==size) finish();
    else transmit(NEXT);
    return 1;
  }
  return 0;
}
static int draw(int w) {
  char address[16],progress[48];
  format_ip(address,net.address);
  ui_begin(&scene);
  ui_fill(&scene,2,30,606,300,0xeff3f7);
  ui_text(&scene,16,46,T("本机 IP","My IP"));
  ui_mono(&scene,122,46,address,BLUE);
  ui_text(&scene,16,89,T("对方 IP","Peer IP"));
  field(120,84,466,mode==ASK || mode==RECEIVING?remote:peer,!mode&&!focus,!mode&&!focus&&selected);
  ui_text(&scene,16,129,T("文件","File"));
  field(120,124,466,mode?name:path,!mode&&focus,!mode&&focus&&selected);
  ui_text(&scene,16,170,status);
  if (mode) {
    number(offset,progress); copy(progress+strlen(progress)," / ");
    number(size,progress+strlen(progress)); copy(progress+strlen(progress)," bytes");
    ui_mono(&scene,16,200,progress,INK);
    ui_fill(&scene,16,230,568,5,0xc3d1df);
    if (offset) ui_fill(&scene,16,230,568*offset/size,5,BLUE);
  } else ui_mono(&scene,16,201,saved[0]?saved:"/home/user/Documents/LAN-*.bin",BLUE);
  ui_text(&scene,16,271,T("最大 1 MiB","Max 1 MiB"));
  if (!mode || mode==ASK) ui_button(&scene,328,264,122,mode?T("接收 ^Y","Accept ^Y"):T("发送","Send"));
  ui_button(&scene,462,264,124,mode?T("取消","Cancel"):T("关闭","Close"));
  return Scene(w,&scene);
}
int main(void) {
  lang=UiLanguage();
  int w=Window(T("局域网文件传输","LAN Share"),610,332);
  if (w<0) return 1;
  setup();
  nonce=Tick()*65537u;
  u32 last=Tick();
  int dirty=1;
  for (;;) {
    UiEvent e;
    while (Event(&e)==S_OK) {
      int key=e.type==MSG_KEY?e.key:0;
      if (e.type==MSG_CLOSE || key==27 || ui_hit(&e,462,264,124,26)) {
        if (mode) cancel(T("已取消","Cancelled"));
        else return 0;
        if (e.type==MSG_CLOSE) return 0;
      } else if (mode==ASK && (key==25 || ui_hit(&e,328,264,122,26))) {
        mode=RECEIVING; tries=0;
        status=T("正在接收","Receiving");
        transmit(NEXT);
      } else if (mode) continue;
      else if (ui_hit(&e,120,84,466,26)) { focus=0; selected=1; }
      else if (ui_hit(&e,120,124,466,26) || key==9) { focus=key==9?!focus:1; selected=1; }
      else if (key==13 || ui_hit(&e,328,264,122,26)) start();
      else if (!edit(e,focus?path:peer,focus?sizeof(path):sizeof(peer),&selected,focus)) continue;
      dirty=1;
    }
    if (Tick()-last>=100) { last=Tick(); setup(); dirty=1; }
    if (fd>=0 && receive()) dirty=1;
    if (mode && (i32)(Tick()-deadline)>=0) {
      if (mode==ASK || ++tries>=(mode==SENDING && !accepted?30:10)) {
        cancel(T("传输超时","Transfer timed out")); dirty=1;
      } else transmit(mode==RECEIVING?NEXT:accepted?DATA:OFFER);
    }
    if (dirty && draw(w)<0) return 1;
    dirty=0;
    Yield(1);
  }
}
