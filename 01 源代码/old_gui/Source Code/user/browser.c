#include "netui.h"
#include "netlib.h"

enum { URL=192, LINES=450, VISIBLE=16, LINKS=64 };
static char input[URL], target[URL], current[URL], trail[8][URL];
static char response[49152], lines[LINES][76], links[LINKS][URL], status[80];
static int refs[LINES], count, top, depth, total, selected=1;
static volatile int busy, cancel;
static int length;
static const char *error;

static int lower(int c) { return c>='A' && c<='Z' ? c+32 : c; }
static int starts(const char *s,const char *prefix) {
  while (*prefix) if (lower(*s++)!=lower(*prefix++)) return 0;
  return 1;
}
static char *find(char *s,const char *part) {
  for (;*s;s++) if (starts(s,part)) return s;
  return 0;
}
static void append(char *s,const char *tail) { copy(s+strlen(s),tail); }

int tls_get(int,const char*,const char*,char*,int,volatile int*);
/* Optional, read-only DNS overrides supplied by the boot image. */
static u32 hosts_lookup(const char *host) {
  char map[512];
  int n=Read("/boot/hosts.cfg",map,sizeof(map)-1);
  if (n<=0) return 0;
  map[n]=0;
  for (char *p=map;*p;) {
    char *line=p;
    while (*p && *p!='\n' && *p!='\r') p++;
    if (*p) *p++=0;
    char *sep=find(line," ");
    if (!sep || line[0]=='#') continue;
    *sep++=0;
    if (streq(line,host)) return parse_ipv4(sep);
  }
  return 0;
}
/* target is immutable until the worker posts its result. */
static const char *fetch(void) {
  char host[128], authority[136], request[448]="GET ";
  const char *p=target;
  int secure=starts(p,"https://");
  if (secure) p+=8;
  else if (starts(p,"http://")) p+=7;
  const char *bad=T("地址无效","Invalid address");
  const char *start=p;
  while ((*p>='0' && *p<='9') || (lower(*p)>='a' && lower(*p)<='z') ||
         *p=='.' || *p=='-') p++;
  if (p==start || p-start>=128) return bad;
  memcpy(host,start,p-start);
  host[p-start]=0;
  if (secure && (parse_ipv4(host) || host[0]=='.' || host[p-start-1]=='.' || find(host,"..")))
    return T("HTTPS 需要域名","HTTPS requires a DNS name");
  int port=secure?443:80;
  if (*p==':') {
    p++;
    port=0;
    while (*p>='0' && *p<='9') {
      port=port*10+(*p++-'0');
      if (port>65535) return bad;
    }
    if (!port) return bad;
  }
  if (p-start>=136 || (*p && *p!='/' && *p!='?')) return bad;
  memcpy(authority,start,p-start);
  authority[p-start]=0;
  for (const char *s=p;*s;s++) if ((u8)*s<=32 || (u8)*s>=127) return bad;
  if (*p!='/') append(request,"/");
  append(request,p);
  append(request," HTTP/1.0\r\nHost: ");
  append(request,authority);
  append(request,"\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n");
  NetState net={0};
  api(SYS_NET_STATE,(u32)&net,sizeof(net),0);
  u32 ip=streq(host,"localhost") ? NET_LOOPBACK : parse_ipv4(host);
  if (ip!=NET_LOOPBACK && (!net.link || !net.address)) return T("网络未连接","Network unavailable");
  if (!ip) ip=hosts_lookup(host);
  if (!ip && (!net.dns || DnsResolveAt(host,&ip,net.dns)<0)) return T("域名解析失败","DNS lookup failed");
  if (cancel) return "";
  int fd=socket(NET_TCP);
  if (fd<0) return T("无法创建连接","Socket unavailable");
  int r;
  u32 begin=Tick();
  while ((r=connect_addr(fd,ip,port))==S_AGAIN && !cancel && Tick()-begin<400) Yield(1);
  const char *err=T("连接失败或超时","Connection failed or timed out");
  if (secure && !cancel && !r) {
    int bytes=tls_get(fd,host,request,response,sizeof(response)-1,&cancel);
    Close(fd);
    if (bytes==S_DENIED) return T("证书验证失败","Certificate rejected");
    if (bytes==S_AGAIN) return T("HTTPS 需要安全随机源","Secure random source unavailable");
    if (bytes==S_INVALID) return T("请检查时钟和根证书","Check clock and trust store");
    if (bytes<=0) return T("TLS 连接失败或传输中断","TLS failed or interrupted");
    length=bytes;
    response[length]=0;
    return 0;
  }
  if (!cancel && !r && send(fd,request,strlen(request))==(int)strlen(request)) {
    length=0;
    u32 last=Tick();
    while (!cancel && Tick()-last<400 && Tick()-begin<1800) {
      int left=sizeof(response)-1-length;
      if (!left) { err=0; break; }
      r=recv(fd,response+length,left>1024?1024:left);
      if (r==S_AGAIN) { Yield(1); continue; }
      if (r<=0) { if (!r && length) err=0; break; }
      last=Tick();
      length+=r;
    }
    response[length]=0;
  }
  Close(fd);
  return err;
}
static void worker(void) {
  for (;;) {
    if (busy==1) {
      error=fetch();
      __asm__ volatile("" ::: "memory");
      busy=2;
    }
    Yield(2);
  }
}

static void resolve(char *out,const char *href) {
  out[0]=0;
  if (!*href || *href=='#') return;
  if (starts(href,"http://") || starts(href,"https://")) {
    if (strlen(href)<URL) copy(out,href);
    return;
  }
  for (const char *s=href;*s && *s!='/';s++) if (*s==':') return;
  int secure=starts(current,"https://");
  const char *base=current+(secure?8:starts(current,"http://")?7:0);
  int n=0,dir=0;
  if (!starts(href,"//")) {
    while (base[n] && base[n]!='?' && base[n]!='/') n++;
    dir=n;
    if (*href!='/') {
      while (base[n] && base[n]!='?') {
        if (base[n]=='/') dir=n;
        n++;
      }
    }
  } else href+=2;
  int prefix=secure?8:0;
  if (prefix+dir+strlen(href)+2>=URL) return;
  if (secure) copy(out,"https://");
  memcpy(out+prefix,base,dir);
  out[prefix+dir]=0;
  if (dir && *href!='/') append(out,"/");
  append(out,href);
}
static int link(char *tag) {
  if (total>=LINKS) return -1;
  char *p=find(tag,"href");
  if (!p) return -1;
  p+=4;
  while (*p==' ') p++;
  if (*p!='=') return -1;
  p++;
  while (*p==' ') p++;
  int quote=(*p=='"' || *p==39)?*p++:' ';
  char *end=p;
  while (*end && *end!=quote) end++;
  *end=0;
  resolve(links[total],p);
  return links[total][0]?total++:-1;
}
static void render(char *s,int html) {
  int ref=-1,n=0,space=0;
  count=total=top=0;
  char *end=s+strlen(s);
  while (s<end && count<LINES) {
    if (html && *s=='<') {
      char *close=find(s,">");
      if (!close) break;
      *close=0;
      char *tag=s+1;
      s=close+1;
      const char *skip=starts(tag,"script")?"</script>":starts(tag,"style")?"</style>":
                       (starts(tag,"head ") || streq(tag,"head") || streq(tag,"HEAD"))?"</head>":0;
      if (skip) {
        char *after=find(s,skip);
        if (!after) break;
        s=after+strlen(skip);
        continue;
      }
      int anchor=starts(tag,"a ") || starts(tag,"/a");
      if (anchor || starts(tag,"br") || starts(tag,"p") || starts(tag,"/p") ||
          starts(tag,"h") || starts(tag,"/h") || starts(tag,"li") ||
          starts(tag,"div") || starts(tag,"/div") || starts(tag,"tr")) {
        if (n) { count++; n=0; }
        if (anchor) ref=starts(tag,"a ")?link(tag):-1;
      }
      continue;
    }
    if ((u8)*s<=32) {
      if (!html && *s=='\n' && n) { count++; n=0; }
      s++; space=1; continue;
    }
    int bytes=glyph((u8*)s,end-s);
    const char *value=s;
    if (!bytes) { s++; continue; }
    if (html && *s=='&') {
      const char *keys[]={"&amp;","&lt;","&gt;","&quot;","&nbsp;","&#39;"};
      const char *values[]={"&","<",">","\""," ","'"};
      for (int i=0;i<6;i++) if (starts(s,keys[i])) {
        value=values[i]; s+=strlen(keys[i])-1; break;
      }
    }
    if (n+space+bytes>74) { n=0; if (++count==LINES) break; }
    if (space && n) lines[count][n++]=' ';
    space=0;
    refs[count]=ref;
    memcpy(lines[count]+n,value,bytes);
    n+=bytes;
    lines[count][n]=0;
    s+=bytes;
  }
  if (n) count++;
}
static int unchunk(char *s) {
  char *out=s,*end=response+length;
  while (s<end) {
    char *e=find(s,"\r\n");
    if (!e || e==s) return 0;
    int size=0;
    for (char *p=s;p<e && *p!=';';p++) {
      int c=lower(*p);
      if (c>='0' && c<='9') size=size*16+c-'0';
      else if (c>='a' && c<='f') size=size*16+c-'a'+10;
      else return 0;
      if (size>49152) return 0;
    }
    if (!size) { *out=0; return 1; }
    s=e+2;
    if (end-s<size+2 || !starts(s+size,"\r\n")) return 0;
    while (size--) *out++=*s++;
    s+=2;
  }
  return 0;
}
static void result(void) {
  if (cancel || error) { copy(status,cancel?T("已停止","Stopped"):error); return; }
  char *body=find(response,"\r\n\r\n");
  if (!body || !starts(response,"HTTP/1.") || body-response<12) {
    copy(status,T("无效的 HTTP 响应","Invalid HTTP response")); return;
  }
  *body=0;
  body+=4;
  if (find(response,"\r\nContent-Encoding:") && !find(response,"Content-Encoding: identity")) {
    copy(status,T("不支持压缩网页","Unsupported content encoding")); return;
  }
  if (find(response,"Transfer-Encoding: chunked") && !unchunk(body)) {
    copy(status,T("分块响应不完整","Incomplete chunked response")); return;
  }
  copy(current,target);
  memcpy(status,response,12);
  status[12]=0;
  append(status,"   ");
  number(length,status+strlen(status));
  append(status,starts(current,"https://")?" bytes   TLS 1.2":" bytes   HTTP");
  char *redirect=find(response,"\r\nLocation:");
  if (response[9]=='3' && redirect) {
    redirect+=11;
    while (*redirect==' ') redirect++;
    char *end=find(redirect,"\r\n");
    if (end) *end=0;
    count=1; top=0; refs[0]=0; total=1;
    resolve(links[0],redirect);
    if (!links[0][0]) refs[0]=-1;
    if (starts(current,"https://") && !starts(links[0],"https://")) {
      refs[0]=-1;
      copy(lines[0],T("已阻止不安全的重定向","Blocked insecure redirect"));
    } else copy(lines[0],T("点击这里打开重定向地址","Click to follow redirect"));
  } else render(body,!find(response,"Content-Type: text/plain"));
  if (length==(int)sizeof(response)-1 || count==LINES) append(status,T("  已截断","  truncated"));
  char metric[64]="BROWSER HTTP bytes=";
  number(length,metric+strlen(metric));
  append(metric," rows=");
  number(count,metric+strlen(metric));
  append(metric,"\n");
  Log(metric);
}
static void go(const char *url,int remember) {
  if (!*url || busy) return;
  copy(target,url);
  char *hash=find(target,"#");
  if (hash) *hash=0;
  if (remember && current[0] && !streq(current,target) &&
      (!depth || !streq(current,trail[depth-1]))) {
    if (depth==8) {
      for (int i=1;i<8;i++) copy(trail[i-1],trail[i]);
      depth--;
    }
    copy(trail[depth++],current);
  }
  copy(input,target);
  selected=1; cancel=0;
  copy(status,T("正在加载…","Loading..."));
  __asm__ volatile("" ::: "memory");
  busy=1;
}
static int draw(int w) {
  ui_begin(&scene);
  ui_fill(&scene,2,30,636,418,0xeff3f7);
  ui_button(&scene,10,39,60,T("后退","Back"));
  field(78,39,474,input,1,selected);
  ui_button(&scene,560,39,70,busy?T("停止","Stop"):T("转到","Go"));
  ui_fill(&scene,10,76,620,324,PAPER);
  for (int i=0;i<VISIBLE && top+i<count;i++)
    ui_mono_clip(&scene,22,80+i*20,590,lines[top+i],refs[top+i]>=0?BLUE:INK);
  ui_mono_clip(&scene,16,416,464,status,INK);
  ui_button(&scene,488,410,68,T("上页","PgUp"));
  ui_button(&scene,562,410,68,T("下页","PgDn"));
  return Scene(w,&scene);
}
int main(void) {
  lang=UiLanguage();
  int w=Window(T("SINO 浏览器","SINO Browser"),640,450);
  if (w<0 || api(SYS_THREAD,(u32)worker,0,0)<0) return 1;
  copy(input,"example.com");
  copy(status,T("支持 HTTP 和 HTTPS (TLS 1.2)","HTTP and HTTPS (TLS 1.2)"));
  copy(lines[0],T("输入域名或 IP 地址，按回车打开。","Enter a hostname or IP address and press Enter."));
  copy(lines[1],T("蓝色文字是链接。滚轮或方向键可滚动。","Click blue links. Scroll with arrows or the mouse wheel."));
  refs[0]=refs[1]=-1; count=2;
  int dirty=1;
  for (;;) {
    if (busy==2) {
      __asm__ volatile("" ::: "memory");
      result(); busy=0; dirty=1;
    }
    UiEvent e;
    while (Event(&e)==S_OK) {
      int k=e.type==MSG_KEY?e.key:0;
      if (e.type==MSG_CLOSE) return 0;
      if (busy) {
        if (k==27 || ui_hit(&e,560,39,70,26)) cancel=1;
        continue;
      }
      if (k==13 || ui_hit(&e,560,39,70,26)) go(input,1);
      else if (ui_hit(&e,78,39,474,26) || k==27) selected=1;
      else if (ui_hit(&e,10,39,60,26) && depth) go(trail[--depth],0);
      else if (ui_hit(&e,10,80,620,320)) {
        int i=top+(e.y-80)/20;
        if (i<count && refs[i]>=0) go(links[refs[i]],1);
      } else if (e.type==MSG_SCROLL) top-=e.key;
      else if (k==0x148) top--;
      else if (k==0x150) top++;
      else if (k==0x149 || ui_hit(&e,488,410,68,26)) top-=VISIBLE-1;
      else if (k==0x151 || ui_hit(&e,562,410,68,26)) top+=VISIBLE-1;
      else if (!edit(e,input,URL,&selected,0)) continue;
      if (top>count-VISIBLE) top=count-VISIBLE;
      if (top<0) top=0;
      dirty=1;
    }
    if (dirty && draw(w)<0) return 1;
    dirty=0;
    Yield(1);
  }
}
