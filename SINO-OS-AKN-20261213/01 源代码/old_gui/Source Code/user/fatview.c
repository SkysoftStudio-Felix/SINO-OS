/* FAT32 browser with opt-in exchange media. All sector arithmetic is relative to one volume. */
#include "sdk.h"
#include "fatname.h"
#include "file_text.h"
enum { ROWS=14, MAX_ENTRIES=256, LIMIT=32 };
typedef struct { char name[768]; u32 cluster,size,dir,lba,slot; u8 record[32],has_lfn; } Entry;
static Entry files[MAX_ENTRIES];
static u32 volume,spc,fat,base,limit,dirs[LIMIT],depth,page,chain[8192];
static int rows,first,selected,view,lang;
static u8 block[515],table[512];
static char preview[516][80];
static int preview_lines,scroll;
static void decode_page(u32 length);
static u32 cached=~0u,checkpoints,last_index,last_cluster;
static int closing,canceled;
static int window,local_file;
static int exchange;
static u32 fat_stride, fat_count;
static UiScene scene;
static u8 imported[DATA_FILE_MAX];
static char saved[96];
static const char *status;
#define T(z,e) (lang?e:z)

static u32 word(const u8 *p) { return p[0]+256u*p[1]; }
static u32 dword(const u8 *p) { return word(p)|(word(p+2)<<16); }
static int read_sector(u32 lba,u8 *out) {
  return api(SYS_VOLUME_READ,volume,lba,(u32)out)==0;
}
static int valid(u32 n) { return n>=2 && n<limit; }
static u32 next(u32 n) {
  if (!valid(n)) return 0;
  u32 sector=fat+n/128;
  if (sector!=cached) {
    cached=~0u;
    if (!read_sector(sector,table)) return 0;
    cached=sector;
  }
  return dword(table+4*(n%128))&0x0fffffff;
}
static int mount(void) {
  VolumeInfo volumes[VOLUME_MAX];
  int count=ListVolumes(volumes,VOLUME_MAX);
  if (count<0 || volume>=(u32)count || !read_sector(0,block)) return 0;
  exchange=(volumes[volume].flags&VOLUME_EXCHANGE)!=0;
  /* Keep directory positions stable while navigating or confirming deletion. */
  if (exchange && api(SYS_LEASE,(u32)"sino.exchange",0,0)<0) exchange=0;
  spc=block[13];
  u32 reserved=word(block+14),copies=block[16],length=dword(block+36),total=dword(block+32);
  if (total>volumes[volume].sectors || !spc || spc>128 || (spc&(spc-1)) || word(block+11)!=512 || !reserved ||
      !copies || copies>2 || !length || reserved>=total || length>(total-reserved)/copies) return 0;
  base=reserved+copies*length;
  u32 clusters=(total-base)/spc;
  if (clusters<65525 || clusters>0x0fffffee || length<(clusters+129)/128) return 0;
  limit=clusters+2;
  u32 flags=word(block+40),active=(flags&128)?flags&15:0;
  if (active>=copies) return 0;
  fat_stride=length; fat_count=copies;
  fat=reserved+active*length;
  dirs[0]=dword(block+44);
  return valid(dirs[0]);
}
static int list(void) {
  u32 cluster=dirs[depth],sectors=0;
  FatName lfn={0};
  cached=~0u;
  rows=selected=first=view=0;
  status=exchange?T("选中后回车打开   Ctrl+E 导出至当前目录","Select then Enter to open   Ctrl+E export here"):T("只读   回车打开   退格返回","Read only   Enter opens   Backspace returns");
  while (valid(cluster)) {
    for (u32 i=0;i<spc;i++) {
      if (++sectors>256 || !read_sector(base+(cluster-2)*spc+i,block)) return 0;
      for (int j=0;j<512;j+=32) {
        u8 *p=block+j;
        if (!*p) return 1;
        if (*p==229 || *p=='.') { lfn.count=0; continue; }
        if (p[11]==15) { name_part(&lfn,p); continue; }
        if (p[11]&8) { lfn.count=0; continue; }
        if (rows==MAX_ENTRIES) { status=T("只显示前 256 项","First 256 entries only"); return 1; }
        Entry *e=&files[rows++];
        e->lba=base+(cluster-2)*spc+i;
        e->slot=j;
        e->has_lfn=lfn.count!=0;
        memcpy(e->record,p,32);
        entry_name(&lfn,p,e->name);
        e->size=dword(p+28);
        e->cluster=(word(p+20)<<16)|word(p+26);
        e->dir=p[11]&16;
      }
    }
    cluster=next(cluster);
    if (cluster>=0xffffff8) return 1;
  }
  return 0;
}
#include "exchange.h"
#include "fatmanage.h"
static int load(u32 pos) {
  Entry *e=&files[selected];
  if (pos>=e->size) return 0;
  if (local_file) {
    u32 bytes=e->size-pos;
    if (bytes>sizeof(block)) bytes=sizeof(block);
    memcpy(block,imported+pos,bytes);
    page=pos;
    view=1;
    decode_page(bytes);
    status=T("只读预览   左右翻页   Home / End","Read only   Left / Right   Home / End");
    return 1;
  }
  if (!valid(e->cluster)) return 0;
  u32 index=pos/512/spc;
  /* One checkpoint per 1024 clusters covers every FAT32 file in 32 KiB.
     The last position makes forward sequential reads constant time. */
  if (index>=limit-2) return 0;
  u32 slot=index/1024;
  if (slot>=checkpoints) slot=checkpoints-1;
  u32 at=slot*1024,cluster=chain[slot];
  if (last_index>=at && last_index<=index) { at=last_index; cluster=last_cluster; }
  u32 since=api(SYS_TICKS,0,0,0);
  while (at<index) {
    cluster=next(cluster);
    if (!valid(cluster)) return 0;
    at++;
    if (!(at%1024) && at/1024==checkpoints) chain[checkpoints++]=cluster;
    if (!(at%128)) {
      Yield(1);
      u32 now=api(SYS_TICKS,0,0,0);
      if (now-since>=25) {
        since=now;
        char message[64]="FAT32   ";
        number(at,message+strlen(message));
        copy(message+strlen(message)," / ");
        number(index,message+strlen(message));
        ui_begin(&scene);
        ui_text(&scene,26,100,message);
        ui_text(&scene,26,144,T("正在定位，按 Esc 取消","Seeking. Esc cancels."));
        Scene(window,&scene);
      }
      UiEvent ev;
      while (Event(&ev)==S_OK) {
        if (ev.type==MSG_CLOSE) closing=1;
        if (closing || (ev.type==MSG_KEY && ev.key==27)) { canceled=1; return 0; }
      }
    }
  }
  if (!read_sector(base+(cluster-2)*spc+(pos/512)%spc,block)) return 0;
  last_index=index;
  last_cluster=cluster;
  page=pos;
  view=1;
  u32 remain=e->size-pos,bytes=remain>512?512:remain;
  /* Finish a UTF-8 code point that starts on this page. */
  if (remain>512 && block[511]>=128) {
    u32 next_cluster=cluster,within=pos/512%spc+1;
    if (within==spc) { within=0; next_cluster=next(cluster); }
    u8 tail[512];
    if (valid(next_cluster) && read_sector(base+(next_cluster-2)*spc+within,tail)) {
      u32 n=remain-512>3?3:remain-512;
      memcpy(block+512,tail,n);
      bytes+=n;
    }
  }
  decode_page(bytes);
  status=T("按左右键翻页   Home / End   退格返回","Left / Right pages   Home / End   Backspace returns");
  if (pos>=65536 && e->size-pos<=512) {
    u32 hash=2166136261u;
    for (u32 i=0;i<512 && i<e->size-pos;i++) hash=(hash^block[i])*16777619u;
    char metric[48]="FAT32 page hash ";
    number(hash,metric+strlen(metric));
    copy(metric+strlen(metric),"\n");
    Log(metric);
  }
  return 1;
}
typedef struct { u32 at,end; } Reader;
static int read_byte(void *context) {
  Reader *r=context;
  return r->at<r->end?block[r->at++]:-1;
}
static void decode_page(u32 length) {
  FileText decoder={0};
  Reader input={0,length};
  int n=0,columns=0;
  scroll=preview_lines=0;
  if (page) while (input.at<length && input.at<3 && (block[input.at]&192)==128) input.at++;
  while (input.at<512 || decoder.has_saved) {
    if (!decoder.has_saved && input.at<length && block[input.at]=='\r') {
      input.at++;
      continue;
    }
    u32 cp;
    if (file_text_next(&decoder,read_byte,&input,&cp)!=1) break;
    if (cp==0xfeff) continue;
    if (cp=='\t') cp=' ';
    int width=cp<128?1:3;
    char encoded[4];
    int bytes=text_encode(cp,encoded);
    if (cp=='\n' || n+bytes>76 || columns+width>72) {
      preview[preview_lines++][n]=0;
      n=columns=0;
      if (cp=='\n') continue;
    }
    memcpy(preview[preview_lines]+n,encoded,bytes);
    n+=bytes;
    columns+=width;
  }
  if (n) preview[preview_lines++][n]=0;
}
static void import_file(void) {
  Entry *e=&files[selected];
  if (e->size>DATA_FILE_MAX) { status=T("导入上限为 1 MiB","Import limit: 1 MiB"); return; }
  u32 old=page;
  for (u32 pos=0;pos<e->size;pos+=512) {
    if (!load(pos)) {
      view=0; status=T("读取失败，未保存","Read failed. Nothing saved."); return;
    }
    memcpy(imported+pos,block,e->size-pos>512?512:e->size-pos);
    if (!(pos%16384)) Yield(1);
  }
  if (!load(old)) { view=0; status=T("读取失败","Read error"); return; }
  int r=S_EXISTS;
  /* Only give text documents a native extension. Other formats stay inert. */
  u32 len=strlen(e->name);
  if (len>4 && len<32 && e->name[0]!='.' &&
      (streq(e->name+len-4,".txt") || streq(e->name+len-4,".TXT"))) {
    copy(saved,"/home/user/Documents/");
    copy(saved+strlen(saved),e->name);
    r=CreateAtomic(saved,imported,e->size);
  }
  for (u32 i=1;i<=100 && r==S_EXISTS;i++) {
    copy(saved,"/home/user/Documents/Import-");
    number(i,saved+strlen(saved));
    copy(saved+strlen(saved),".bin");
    r=CreateAtomic(saved,imported,e->size);
  }
  status=r<0?T("无法保存，请检查数据盘","Save failed. Check the data disk."):saved;
  if (!r) Log("FAT32 import saved\n");
}
static void line(int x,int y,const char *t) { ui_mono(&scene,x,y,t,0x23384e); }
static void value(int x,int y,u32 v) { char b[12]; number(v,b); line(x,y,b); }
static int draw(int w) {
  ui_begin(&scene);
  ui_fill(&scene,2,30,596,385,0xeef3f8);
  ui_button(&scene,14,40,78,T("返回","Back"));
  ui_button(&scene,390,40,94,T("上一页","Previous"));
  ui_button(&scene,490,40,94,T("下一页","Next"));
  ui_fill(&scene,14,76,570,286,0xffffff);
  if (view) {
    Entry *e=&files[selected];
    if (!local_file && e->size<=DATA_FILE_MAX) ui_button(&scene,28,302,245,T("导入文稿 (Ctrl+S)","Import to Documents  Ctrl+S"));
    name_label(&scene,24,272,530,e->name);
    line(108,45,"UTF-8");
    value(215,45,page);
    line(288,45,"/");
    value(304,45,e->size);
    for (int j=0;j<8 && scroll+j<preview_lines;j++)
      ui_mono_clip(&scene,25,86+j*23,540,preview[scroll+j],0x23384e);
    if (preview_lines>8) {
      value(456,310,scroll+1); line(493,310,"/"); value(512,310,preview_lines);
    }
  } else {
    if (exchange) {
      ui_button(&scene,108,40,156,T("导出 Ctrl+E","Export Ctrl+E"));
      line(276,45,"Level"); value(330,45,depth);
      ui_button(&scene,14,365,130,T("新建文件","New file"));
      ui_button(&scene,150,365,150,T("新建文件夹","New folder"));
      ui_button(&scene,306,365,136,T("重命名","Rename"));
      ui_button(&scene,448,365,136,T("删除","Delete"));
    }
    else { line(112,45,"FAT32   /   Level"); value(256,45,depth); }
    if (!rows) ui_text(&scene,32,100,T("空目录","Empty directory"));
    for (int i=first;i<rows && i<first+ROWS;i++) {
      int y=79+(i-first)*20;
      if (i==selected) ui_fill(&scene,16,y,566,20,0xcce2fa);
      name_label(&scene,26,y,375,files[i].name);
      if (files[i].dir) line(412,y,"<DIR>");
      else value(412,y,files[i].size);
    }
  }
  ui_text(&scene,16,exchange&&!view?397:376,status);
  return Scene(w,&scene);
}
int main(void) {
  lang=UiLanguage();
  const char *arg=Arguments();
  local_file=*arg=='/';
  if (local_file) {
    int n=Read(arg,imported,sizeof(imported));
    if (n<=0) return 1;
    files[0].size=(u32)n;
    copy(files[0].name,arg);
    arg="";
  }
  while (*arg>='0'  && *arg<='9') {
    volume=volume*10+*arg++-'0';
    if (volume>=VOLUME_MAX) return 1;
  }
  if (*arg) return 1;
  int w=window=Window(local_file?T("文件预览","File Preview"):"FAT32",600,430);
  if (w<0) return 1;
  int ok=local_file?load(0):mount() && list();
  if (!ok) status=T("无法读取此卷","Volume unavailable");
  else if (local_file) Log("LOCAL preview ready\n");
  else { Log("FAT32 ready\n"); Log(exchange?"FAT32 export enabled\n":"FAT32 read-only\n"); }
  int dirty=1;
  for (;;) {
    if (closing) return 0;
    if (ok && !local_file && api(SYS_VOLUMES,0,volume,1)==S_CHANGED) {
      ok=exchange=view=rows=0;
      api(SYS_LEASE,(u32)"sino.exchange",1,0);
      status=T("设备已移除，请重新打开磁盘","Device removed. Reopen the disk.");
      Log("FAT32 mount invalidated\n");
      dirty=1;
    }
    if (dirty && draw(w)<0) return 1;
    dirty=0;
    UiEvent e;
    while (Event(&e)==S_OK) {
      int k=e.type==MSG_KEY?e.key:0;
      if (e.type==MSG_CLOSE || k==27) return 0;
      if (!ok) continue;
      int step=(k==0x14d || k==0x151 || ui_hit(&e,490,40,94,26))?1:
               (k==0x14b || k==0x149 || ui_hit(&e,390,40,94,26))?-1:0;
      if (e.type==MSG_SCROLL) step=e.key>0?1:-1;
      int success=1;
      if (k==8 || ui_hit(&e,14,40,78,26)) {
        if (local_file) return 0;
        if (view) { view=0; status=T("只读","Read only"); }
        else if (depth) { depth--; success=list(); }
        else return 0;
      } else if (view) {
        if (!local_file && (k==19 || (files[selected].size<=DATA_FILE_MAX && ui_hit(&e,28,302,245,26)))) {
          import_file();
          dirty=1;
          continue;
        }
        if (k==0x148 || k==0x150) {
          if (k==0x148 && scroll) scroll--;
          if (k==0x150 && scroll+8<preview_lines) scroll++;
          dirty=1;
          continue;
        }
        if (step>0 && scroll+8<preview_lines) { scroll+=8; dirty=1; continue; }
        if (step<0 && scroll) { scroll=scroll>8?scroll-8:0; dirty=1; continue; }
        u32 target=page;
        if (k==0x147) target=0;
        else if (k==0x14f) target=(files[selected].size-1)&~511u;
        else if (step<0 && page) target-=512;
        else if (step>0 && files[selected].size-page>512) target+=512;
        else continue;
        canceled=0;
        success=load(target);
        if (success && (step<0 || k==0x14f) && preview_lines>8) scroll=preview_lines-8;
        if (closing) return 0;
        if (canceled) { success=1; status=T("已取消","Canceled"); }
      } else if (exchange && (k==14 || ui_hit(&e,14,365,130,26))) {
        manage(NEW_FILE);
      } else if (exchange && (k==6 || ui_hit(&e,150,365,150,26))) {
        manage(NEW_DIR);
      } else if (exchange && rows && (k==18 || ui_hit(&e,306,365,136,26))) {
        manage(RENAME);
      } else if (exchange && rows && (k==4 || k==0x153 || ui_hit(&e,448,365,136,26))) {
        manage(REMOVE);
      } else if (exchange && (k==5 || ui_hit(&e,108,40,156,26))) {
        export_prompt();
      } else if (rows && (k==13 || ui_hit(&e,14,79,570,ROWS*20))) {
        if (!k) {
          int i=first+(e.y-79)/20;
          if (i>=rows) continue;
          if (exchange && selected!=i) { selected=i; dirty=1; continue; }
          selected=i;
        }
        Entry *v=&files[selected];
        if (v->dir && depth+1<LIMIT) { dirs[++depth]=v->cluster; success=list(); }
        else if (v->dir) status=T("目录层级过深","Depth limit");
        else if (!v->size) status=T("空文件","Empty file");
        else { chain[0]=last_cluster=v->cluster; checkpoints=1; last_index=0; success=load(0); }
      } else if (rows && (step || k==0x148 || k==0x150)) {
        selected+=step?step*ROWS:k==0x148?-1:1;
        if (selected<0) selected=0;
        if (selected>=rows) selected=rows-1;
        if (selected<first) first=selected;
        if (selected>=first+ROWS) first=selected-ROWS+1;
      } else continue;
      if (!success) { status=T("读取失败，请检查卷或文件链","Read error. Check volume or cluster chain."); view=0; }
      dirty=1;
    }
    Yield(1);
  }
}
