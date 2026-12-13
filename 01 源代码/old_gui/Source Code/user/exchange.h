#pragma once
/* File export. Reserve clusters after data verification, publish the directory entry last. */
static u8 root_sector[512],sector_data[512],verify_data[512];
static char export_path[128];
static int write_checked(u32 lba,const u8 *source) {
  if (api(SYS_EXCHANGE_WRITE,volume,lba,(u32)source)<0 || !read_sector(lba,verify_data)) return 0;
  for (int i=0;i<512;i++) if (source[i]!=verify_data[i]) return 0;
  return 1;
}
static void store32(u8 *p,u32 v) {
  for (int j=0;j<4;j++) p[j]=(u8)(v>>(8*j));
}
static u8 taken[10000];
static void remember(const char *name) {
  if (strlen(name)!=12) return;
  const char *pattern="SINO0000.BIN";
  int n=0;
  for (int j=0;j<12;j++) {
    char c=name[j];
    if (j>=4 && j<8) {
      if (c<'0' || c>'9') return;
      n=n*10+c-'0';
    } else if (c!=pattern[j] && !(c>='a' && c<='z' && c-32==pattern[j])) return;
  }
  taken[n]=1;
}
static int same_name(const char *a,const char *b) {
  while (*a && *b) {
    char x=*a++,y=*b++;
    if (x>='a' && x<='z') x-=32;
    if (y>='a' && y<='z') y-=32;
    if (x!=y) return 0;
  }
  return !*a && !*b;
}
static int directory_slot(u32 *lba,const char *wanted) {
  FatName lfn={0};
  char name[768];
  u32 cluster=dirs[depth],seen=0,free_lba=0;
  int free_slot=-1;
  memset(taken,0,sizeof(taken));
  while (valid(cluster)) {
    u32 link=next(cluster);
    if (!valid(link) && link<0xffffff8) return S_INVALID;
    for (u32 i=0;i<spc;i++) {
      if (++seen>256) return S_INVALID;
      *lba=base+(cluster-2)*spc+i;
      if (!read_sector(*lba,root_sector)) return S_IO;
      for (int j=0;j<512;j+=32) {
        u8 *p=root_sector+j;
        if (!*p) {
          if (lfn.count) return S_INVALID;
          if (free_slot>=0) goto reuse;
          /* Never expose stale directory records beyond the old terminator. */
          if (j==480 && (i+1<spc || valid(link))) {
            u32 after=i+1<spc?*lba+1:base+(link-2)*spc;
            if (!read_sector(after,sector_data) || sector_data[0]) return S_INVALID;
          }
          return j;
        }
        if (*p==229) {
          if (wanted && !lfn.count && free_slot<0) {free_slot=j;free_lba=*lba;}
          lfn.count=0;continue;
        }
        if (p[11]==15) {name_part(&lfn,p);continue;}
        if (long_name(&lfn,p,name)) {
          if (wanted && same_name(wanted,name)) return S_EXISTS;
          remember(name);
        }
        lfn.count=0;
        entry_name(&lfn,p,name);
        if (wanted && same_name(wanted,name)) return S_EXISTS;
        remember(name);
      }
    }
    cluster=link;
  }
  if (free_slot<0) return S_LIMIT;
reuse:
  *lba=free_lba;
  if (!read_sector(*lba,root_sector) || root_sector[free_slot]!=229) return S_CHANGED;
  return free_slot;
}
static int mirror_ok(u32 lba,const u8 *data) {
  if (fat_count==1) return 1;
  if (!read_sector(lba+fat_stride,verify_data)) return 0;
  for (int j=0;j<512;j++) if (verify_data[j]!=data[j]) return 0;
  return 1;
}
static int writable(void) {
  if (!exchange) return S_DENIED;
  cached=~0u;
  next(2);
  if (cached==~0u || (dword(table+4)&0xc000000)!=0xc000000 ||
      !mirror_ok(fat,table)) return S_INVALID;
  return S_OK;
}
/* Clusters are selected in increasing order. Grouping by FAT sector
   keeps fragmented writes bounded without requiring a contiguous extent. */
static int write_payload(u32 length,u32 *result) {
  u32 sectors=(length+511)/512,need=(sectors+spc-1)/spc,found=0;
  if (!length || length>DATA_FILE_MAX || need>sizeof(chain)/sizeof(chain[0])) return S_LIMIT;
  for (u32 c=2;c<limit && found<need;c++) {
    u32 value=next(c);
    if (cached==~0u) return S_IO;
    if (!value && !dword(table+4*(c%128))) {
      for (u32 j=0;j<=depth;j++) if (c==dirs[j]) return S_INVALID;
      if ((!found || chain[found-1]/128!=c/128) && !mirror_ok(cached,table)) return S_CHANGED;
      chain[found++]=c;
    }
    if (!(c%4096)) Yield(1);
  }
  if (found<need) return S_LIMIT;
  for (u32 i=0;i<sectors;i++) {
    u32 part=length-i*512;
    if (part>512) part=512;
    memset(sector_data,0,512);
    memcpy(sector_data,imported+i*512,part);
    if (!write_checked(base+(chain[i/spc]-2)*spc+i%spc,sector_data)) return S_IO;
    if (!(i%32)) {
      char label[64]= "FAT32   ";
      number(i+1,label+strlen(label));
      copy(label+strlen(label)," / ");
      number(sectors,label+strlen(label));
      ui_begin(&scene);
      ui_text(&scene,30,90,label);
      ui_text(&scene,30,150,T("正在校验，Esc 取消","Verifying. Esc cancels."));
      Scene(window,&scene);
      Yield(1);
      UiEvent ev;
      while (Event(&ev)==S_OK) {
        if (ev.type==MSG_CLOSE) closing=1;
        if (closing || (ev.type==MSG_KEY && ev.key==27)) return S_CLOSED;
      }
    }
  }
  /* Do not undo metadata after an ambiguous write failure. In that case
     unpublished clusters may remain allocated, but no live chain is reused. */
  cached=~0u;
  for (u32 i=0;i<need;) {
    u32 lba=fat+chain[i]/128;
    if (!read_sector(lba,sector_data) || !mirror_ok(lba,sector_data)) return S_IO;
    do {
      u8 *entry=sector_data+(chain[i]%128)*4;
      if (dword(entry)) return S_CHANGED;
      store32(entry,i+1==need?0x0fffffff:chain[i+1]);
      i++;
    } while (i<need && fat+chain[i]/128==lba);
    if (fat_count==2 && !write_checked(lba+fat_stride,sector_data)) return S_IO;
    if (!write_checked(lba,sector_data)) return S_IO;
  }
  *result=chain[0];
  return S_OK;
}
static int export_new(u32 length) {
  if (writable()<0 || !length || length>DATA_FILE_MAX) return S_DENIED;
  u32 root=0,start=0;
  int slot=directory_slot(&root,0);
  if (slot<0) return slot;
  char alias[]="SINO0000BIN";
  int number_id=1;
  while (number_id<10000 && taken[number_id]) number_id++;
  if (number_id==10000) return S_LIMIT;
  for (int j=7;j>=4;j--,number_id/=10) alias[j]='0'+number_id%10;
  int rc=write_payload(length,&start);
  if (rc<0) return rc;
  if (!read_sector(root,sector_data)) return S_IO;
  for (int i=0;i<512;i++) if (sector_data[i]!=root_sector[i]) return S_CHANGED;
  u8 *p=root_sector+slot;
  memset(p,0,32);
  memcpy(p,alias,11);
  p[11]=32;
  p[26]=(u8)start; p[27]=(u8)(start>>8);
  p[20]=(u8)(start>>16); p[21]=(u8)(start>>24);
  store32(p+28,length);
  if (slot<480) p[32]=0;
  if (!write_checked(root,root_sector)) return S_IO;
  alias[8]=0;
  copy(saved,alias);
  copy(saved+8,".BIN");
  Log("EXCHANGE verified\n");
  return S_OK;
}
static void export_prompt(void) {
  if (!ui_dialog(window,&scene,T("输入个人目录内的文件路径","Enter a file path under /home/user/"),export_path,1)) return;
  const char *prefix="/home/user/";
  for (int j=0;prefix[j];j++) if (export_path[j]!=prefix[j]) {
    status=T("路径必须以 /home/user/ 开头","Path must begin with /home/user/"); return;
  }
  for (int j=0;export_path[j];j++) if (export_path[j]=='\\' ||
      (export_path[j]=='.' && export_path[j+1]=='.')) {
    status=T("无效路径","Invalid path"); return;
  }
  int n=Read(export_path,imported,sizeof(imported));
  if (n<=0) { status=T("无法读取或文件为空","Missing or empty file"); return; }
  int r=export_new((u32)n);
  if (!r) { list(); status=saved; }
  else if (r==S_LIMIT) status=T("交换盘目录或空间不足","Directory or disk full");
  else if (r==S_CLOSED) status=T("已取消","Canceled");
  else {Log("EXCHANGE write failed\n");exchange=0; status=T("写入失败，请检查交换盘","Write failed. Check exchange disk.");}
}
