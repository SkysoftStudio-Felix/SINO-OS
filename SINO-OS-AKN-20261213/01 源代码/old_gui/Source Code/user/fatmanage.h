#pragma once
/* Current-directory operations on opt-in FAT32 media. The mount owns
   sino.exchange until exit. The first implementation writes 8.3 names. */
enum Action { NEW_FILE, NEW_DIR, RENAME, REMOVE };
static int make_short(const char *text,u8 alias[11]) {
  memset(alias,' ',11);
  int n=0,dot=0;
  for (;*text;text++) {
    char c=*text;
    if (c=='.') {
      if (dot || !n || !text[1]) return 0;
      dot=1;n=8;continue;
    }
    if (c>='a' && c<='z') c-=32;
    if (n>=(dot?11:8) || !((c>='A' && c<='Z') || (c>='0' && c<='9') ||
        c=='_' || c=='-')) return 0;
    alias[n++]=c;
  }
  if (!n) return 0;
  char stem[9];
  int j=0;
  while (j<8 && alias[j]!=' ') {stem[j]=(char)alias[j];j++;}
  stem[j]=0;
  if (streq(stem,"CON") || streq(stem,"NUL") || streq(stem,"PRN") || streq(stem,"AUX")) return 0;
  if (j==4 && stem[3]>='1' && stem[3]<='9') {
    stem[3]=0;
    if (streq(stem,"COM") || streq(stem,"LPT")) return 0;
  }
  return 1;
}
static void set_cluster(u8 *p,u32 c) {
  p[26]=(u8)c; p[27]=(u8)(c>>8);
  p[20]=(u8)(c>>16); p[21]=(u8)(c>>24);
}
static int change_link(u32 c,u32 old,u32 value) {
  u32 lba=fat+c/128;
  cached=~0u;
  if (!valid(c) || !read_sector(lba,sector_data) || !mirror_ok(lba,sector_data)) return S_IO;
  u8 *p=sector_data+(c%128)*4;
  if ((dword(p)&0xfffffff)!=old) return S_CHANGED;
  store32(p,(dword(p)&0xf0000000)|value);
  if (fat_count==2 && !write_checked(lba+fat_stride,sector_data)) return S_IO;
  return write_checked(lba,sector_data)?S_OK:S_IO;
}
static int create_folder(u32 *result) {
  for (u32 c=2;c<limit;c++) {
    if (!(c%4096)) Yield(1);
    if (next(c)) continue;
    if (cached==~0u || !mirror_ok(cached,table)) return S_IO;
    for (u32 j=0;j<=depth;j++) if (dirs[j]==c) return S_INVALID;
    memset(sector_data,0,512);
    memcpy(sector_data,".          ",11);
    memcpy(sector_data+32,"..         ",11);
    sector_data[11]=sector_data[43]=16;
    set_cluster(sector_data,c);
    set_cluster(sector_data+32,depth?dirs[depth]:0);
    for (u32 i=0;i<spc;i++) {
      if (!write_checked(base+(c-2)*spc+i,sector_data)) return S_IO;
      if (!i) memset(sector_data,0,512);
    }
    *result=c;
    return change_link(c,0,0x0fffffff);
  }
  return S_LIMIT;
}
/* Validate the entire chain before unlinking. Never free a parent cluster,
   a cyclic chain or a directory with live child entries. */
static int check_chain(const Entry *e) {
  if (!e->dir && !e->size) return e->cluster?S_INVALID:S_OK;
  u32 c=e->cluster,count=0,bytes=spc*512,needed=e->size/bytes+(e->size%bytes!=0);
  int end=0;
  while (valid(c)) {
    if (count>=sizeof(chain)/sizeof(chain[0])) return S_LIMIT;
    for (u32 j=0;j<=depth;j++) if (c==dirs[j]) return S_INVALID;
    if (e->dir && !end) {
      for (u32 i=0;i<spc && !end;i++) {
        if (!read_sector(base+(c-2)*spc+i,sector_data)) return S_IO;
        for (int j=0;j<512;j+=32) {
          u8 *p=sector_data+j;
          if (!*p) {end=1;break;}
          if (*p==229) continue;
          if (!count && !i && (j==0 || j==32) && p[0]=='.' &&
              p[1]==(j?'.':' ') && (p[11]&16)) continue;
          return S_BUSY;
        }
      }
    }
    chain[count++]=c;
    u32 link=next(c);
    if (cached==~0u || !mirror_ok(cached,table)) return S_IO;
    if (link>=0xffffff8) return e->dir || count==needed?(int)count:S_INVALID;
    if (!(count%64)) Yield(1);
    c=link;
  }
  return S_INVALID;
}
static int manage_disk(enum Action action,const char *name,const char *content) {
  Entry *e=&files[selected];
  u8 alias[11];
  u32 lba=0;
  int slot=-1;
  if (writable()<0) return S_DENIED;
  if (action!=REMOVE) {
    if (!make_short(name,alias)) return S_INVALID;
    slot=directory_slot(&lba,name);
    if (slot<0 && !(action==RENAME && slot==S_LIMIT)) return slot;
  }
  if (action==NEW_FILE || action==NEW_DIR) {
    if (rows>=MAX_ENTRIES) return S_LIMIT;
    u8 *p=root_sector+slot;
    int append=!*p;
    memset(p,0,32);
    memcpy(p,alias,11);
    p[11]=action==NEW_DIR?16:32;
    if (action==NEW_DIR) {
      u32 cluster=0;
      int r=create_folder(&cluster);
      if (r<0) return r;
      set_cluster(p,cluster);
    }
    if (action==NEW_FILE && *content) {
      u32 length=strlen(content),cluster=0;
      memcpy(imported,content,length);
      int r=write_payload(length,&cluster);
      if (r<0) return r;
      set_cluster(p,cluster);
      store32(p+28,length);
    }
    if (append && slot<480) p[32]=0;
    return write_checked(lba,root_sector)?S_OK:S_IO;
  }
  if (e->has_lfn || (e->record[11]&15)) return S_DENIED;
  if (!read_sector(e->lba,root_sector)) return S_IO;
  u8 *p=root_sector+e->slot;
  for (int i=0;i<32;i++) if (e->record[i]!=p[i]) return S_CHANGED;
  if (action==RENAME) {
    memcpy(p,alias,11);
    p[12]=0;
    return write_checked(e->lba,root_sector)?S_OK:S_IO;
  }
  int n=check_chain(e);
  if (n<0) return n;
  p[0]=229;
  if (!write_checked(e->lba,root_sector)) return S_IO;
  for (int i=0;i<n;i++) {
    u32 link=next(chain[i]);
    if (i+1<n?link!=chain[i+1]:link<0xffffff8) return S_CHANGED;
    if (change_link(chain[i],link,0)<0) return S_IO;
    if (!(i%32)) Yield(1);
  }
  return S_OK;
}
static void manage(enum Action action) {
  char input[128],prompt[80];
  const char *title=action==NEW_FILE?T("文件名 (8.3)","File name (8.3)"):
    action==NEW_DIR?T("文件夹名 (8.3)","Folder name (8.3)"):
    action==RENAME?T("新名称 (8.3)","New name (8.3)"):T("确认删除 ","Delete ");
  copy(prompt,title);
  if (action==REMOVE) {
    if (files[selected].has_lfn) { status=T("长文件名受保护","Long name protected");return; }
    copy(prompt+strlen(prompt),files[selected].name);
    copy(prompt+strlen(prompt),"?");
  }
  if (!ui_dialog(window,&scene,prompt,input,action!=REMOVE)) return;
  char content[128]={0};
  if (action==NEW_FILE && !ui_dialog(window,&scene,
      T("输入文本，直接回车创建空文件","Enter text or press Enter for an empty file"),content,1)) return;
  int r=manage_disk(action,input,content);
  if (r==S_OK) {
    if (!list()) { exchange=0;status=T("请重新打开卷","Reopen volume");return; }
    for (int j=0;j<rows;j++) if (same_name(input,files[j].name)) {
      selected=j;first=(j/ROWS)*ROWS;break;
    }
    status=T("已保存","Saved");
    Log(action==NEW_FILE?"FAT32 created\n":action==NEW_DIR?"FAT32 mkdir\n":
        action==RENAME?"FAT32 renamed\n":"FAT32 removed\n");
  } else if (r==S_EXISTS) {status=T("名称已存在","Name exists");Log("FAT32 duplicate\n");}
  else if (r==S_BUSY) {status=T("文件夹非空","Folder not empty");Log("FAT32 not empty\n");}
  else if (r==S_CLOSED) status=T("已取消","Canceled");
  else if (r==S_LIMIT) status=T("空间或目录项不足，或文件链过长","No space, directory full or chain too long");
  else if (r==S_DENIED) status=T("保护项或长文件名，不能修改","Protected item or long name");
  else if (r==S_INVALID) status=T("请使用英文数字 8.3 名称，或检查文件链","Use an 8.3 name or check file chain");
  else {exchange=0;status=T("磁盘错误，已停用写入","Disk error. Writes disabled");}
}
