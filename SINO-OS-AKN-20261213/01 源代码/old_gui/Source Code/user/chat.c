#include "netui.h"

enum { PORT=41731, MAX_TEXT=60, ROWS=10 };
static NetState net;
static int fd=-1, typing, selected, rows, attempts;
static char peer[16], draft[MAX_TEXT+1], history[ROWS][80];
static u32 sources[ROWS], seen_ip[16], seen_id[16], cursor, retry, destination, serial;
static u8 packet[9+MAX_TEXT];
static int pending;
static const char *status;

#include "lan.h"
static void setup(void) {
  NetState state={0};
  api(SYS_NET_STATE,(u32)&state,sizeof(state),0);
  if (state.address==net.address && state.link==net.link && state.mask==net.mask && fd>=0) return;
  if (fd>=0) Close(fd);
  fd=-1;
  pending=0;
  net=state;
  status=T("等待网络地址","Waiting for network");
  if (!net.link || !net.address) return;
  SockAddress bindto={net.address,PORT,2};
  fd=socket(NET_UDP);
  if (fd<0 || api(SYS_BIND,fd,(u32)&bindto,0)<0) {
    if (fd>=0) Close(fd);
    fd=-1;
    status=T("端口不可用，请关闭其他聊天窗口","Port unavailable. Close other chat windows.");
    return;
  }
  status=T("仅限同一私有子网，消息未加密","Private subnet only. Messages are unencrypted.");
}
static void add(u32 ip,const char *s) {
  if (rows==ROWS) {
    for (int i=1;i<ROWS;i++) {
      copy(history[i-1],history[i]);
      sources[i-1]=sources[i];
    }
    rows--;
  }
  char *line=history[rows];
  sources[rows++]=ip;
  if (ip) format_ip(line,ip);
  else copy(line,T("我","Me"));
  copy(line+strlen(line),"  ");
  copy(line+strlen(line),s);
}
static int receive(void) {
  u8 data[NET_MSS+1];
  SockAddress from;
  int n=recvfrom(fd,data,NET_MSS,&from);
  if (n<8 || n>8+MAX_TEXT || !lan_peer(net,from.address) || from.port!=PORT ||
      data[0]!='S' || data[1]!='C' || data[2]!=1) return 0;
  u32 id;
  memcpy(&id,data+4,4);
  if (data[3]==1) {
    if (!pending || n!=8 || from.address!=destination || id!=serial) return 0;
    pending=0;
    add(0,(char*)packet+8);
    draft[0]=0;
    status=T("已送达","Delivered");
    Log("CHAT ACK\n");
    return 1;
  }
  if (data[3] || n==8) return 0;
  for (int i=8;i<n;) {
    int step=glyph(data+i,n-i);
    if (!step) return 0;
    i+=step;
  }
  data[3]=1;
  sendto(fd,data,8,&from);
  for (int i=0;i<16;i++)
    if (seen_ip[i]==from.address && seen_id[i]==id) return 0;
  seen_ip[cursor]=from.address;
  seen_id[cursor]=id;
  cursor=(cursor+1)%16;
  data[n]=0;
  add(from.address,(char*)data+8);
  Log("CHAT RX\n");
  if (!peer[0] && !typing) format_ip(peer,from.address);
  return 1;
}
static void submit(void) {
  if (pending) return;
  destination=parse_ipv4(peer);
  if (fd<0 || !lan_peer(net,destination)) {
    status=T("请输入同网段另一台电脑的私有 IP","Enter another private IP on this subnet");
    typing=0;
    selected=1;
    return;
  }
  typing=1;
  selected=0;
  if (!draft[0]) return;
  memcpy(packet,"SC\1\0",4);
  serial++;
  memcpy(packet+4,&serial,4);
  copy((char*)packet+8,draft);
  pending=8+strlen(draft);
  attempts=0;
  retry=Tick();
  status=T("等待对方确认…","Waiting for acknowledgement...");
}
static int draw(int w) {
  char ip[16];
  format_ip(ip,net.address);
  ui_begin(&scene);
  ui_fill(&scene,2,30,616,368,0xeff3f7);
  ui_text(&scene,16,44,T("对方 IP","Peer IP"));
  field(96,39,198,peer,!typing,!typing && selected);
  ui_text(&scene,351,44,T("本机 IP","My IP"));
  ui_mono(&scene,430,44,ip,BLUE);
  ui_fill(&scene,14,78,592,224,PAPER);
  if (!rows) {
    ui_text(&scene,28,105,T("输入对方 IP，按回车，再输入消息。","Enter a peer IP, press Enter, then type a message."));
    ui_text(&scene,28,136,T("点击收到的消息即可回复。","Click a received message to reply."));
  }
  for (int i=0;i<rows;i++)
    ui_mono_clip(&scene,22,85+i*21,576,history[i],sources[i]?INK:BLUE);
  field(14,316,490,draft,typing,typing && selected);
  ui_button(&scene,514,316,92,pending?"...":T("发送","Send"));
  ui_text(&scene,16,359,status);
  return Scene(w,&scene);
}
int main(void) {
  lang=UiLanguage();
  int w=Window(T("局域网聊天","LAN Chat"),620,400);
  if (w<0) return 1;
  setup();
  serial=Tick()*65537u;
  u32 check=Tick();
  int dirty=1;
  for (;;) {
    UiEvent e;
    while (Event(&e)==S_OK) {
      if (e.type==MSG_CLOSE || (e.type==MSG_KEY && e.key==27)) return 0;
      if (pending) continue;
      if (ui_hit(&e,96,39,198,26)) { typing=0; selected=1; }
      else if (ui_hit(&e,14,316,490,26)) { typing=1; selected=0; }
      else if (ui_hit(&e,14,85,592,rows*21)) {
        u32 ip=sources[(e.y-85)/21];
        if (ip) { format_ip(peer,ip); typing=1; selected=0; }
      } else if (e.type==MSG_KEY && e.key==9) { typing=!typing; selected=!typing; }
      else if (ui_hit(&e,514,316,92,26) || (e.type==MSG_KEY && e.key==13)) submit();
      else if (!edit(e,typing?draft:peer,typing?sizeof(draft):sizeof(peer),&selected,typing)) continue;
      dirty=1;
    }
    if (Tick()-check>=100) {
      check=Tick();
      int old=fd;
      u32 ip=net.address;
      setup();
      if (old!=fd || ip!=net.address) dirty=1;
    }
    if (fd>=0 && receive()) dirty=1;
    if (pending && (i32)(Tick()-retry)>=0) {
      if (attempts++>=5) {
        pending=0;
        status=T("未收到确认，按回车重试","No acknowledgement. Enter to retry.");
        dirty=1;
      } else {
        SockAddress to={destination,PORT,2};
        sendto(fd,packet,pending,&to);
        retry=Tick()+70;
      }
    }
    if (dirty && draw(w)<0) return 1;
    dirty=0;
    Yield(2);
  }
}
