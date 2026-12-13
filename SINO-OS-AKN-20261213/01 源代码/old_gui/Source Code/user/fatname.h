#pragma once
#include "sdk.h"

/* VFAT entries precede the short alias in descending sequence order. */
typedef struct {
  u16 units[260];
  u8 pending,sum;
  int count;
} FatName;

static void name_part(FatName *s,const u8 *p) {
  static const u8 positions[]={1,3,5,7,9,14,16,18,20,22,24,28,30};
  u8 seq=p[0]&31;
  if ((p[0]&0xa0) || !seq || seq>20 || p[12] || p[26] || p[27]) {
    s->count=0;
    return;
  }
  if (p[0]&64) {
    s->pending=seq;
    s->sum=p[13];
    s->count=seq*13;
  }
  if (!s->count || s->pending!=seq || s->sum!=p[13]) {
    s->count=0;
    return;
  }
  int at=13*(seq-1);
  for (int i=0;i<13;i++) {
    const u8 *v=p+positions[i];
    s->units[at+i]=v[0]|(v[1]<<8);
  }
  s->pending--;
}

static int long_name(const FatName *s,const u8 *alias,char out[768]) {
  if (!s->count || s->pending) return 0;
  u8 check=0;
  for (int i=0;i<11;i++) check=(u8)(((check>>1)|(check<<7))+alias[i]);
  if (check!=s->sum) return 0;
  int n=0;
  for (int i=0;i<s->count;i++) {
    u32 cp=s->units[i];
    if (!cp) {
      if (i<s->count-13) return 0;
      for (int j=i+1;j<s->count;j++) if (s->units[j]!=0xffff) return 0;
      break;
    }
    if (i>=255 || cp<32 || cp==0xffff || cp=='/' || cp=='\\' || cp==':') return 0;
    if (cp>=0xd800 && cp<=0xdfff) {
      if (cp>0xdbff || ++i>=s->count || i>=255) return 0;
      u32 lo=s->units[i];
      if (lo<0xdc00 || lo>0xdfff) return 0;
      cp=0x10000+((cp-0xd800)<<10)+(lo-0xdc00);
    }
    n+=text_encode(cp,out+n);
  }
  out[n]=0;
  return n && !streq(out,".") && !streq(out,"..");
}

static void entry_name(FatName *s,const u8 *p,char out[768]) {
  int ok=long_name(s,p,out);
  s->count=0;
  if (ok) return;
  int n=0;
  for (int i=0;i<11;i++) {
    u8 c=p[i];
    if (c==' ') continue;
    if (i==8) out[n++]='.';
    if ((p[12]&(i<8?8:16)) && c>='A' && c<='Z') c+='a'-'A';
    out[n++]=c>=32 && c<127 && c!='/' && c!='\\' && c!=':'?c:'?';
  }
  out[n]=0;
}

/* UI commands hold 79 bytes. Never split a code point at that boundary. */
static void name_label(UiScene *scene,int x,int y,int width,const char *name) {
  char label[80];
  int n=0;
  while (name[n] && n<75) n++;
  if (name[n]) {
    while (n && ((u8)name[n]&192)==128) n--;
    memcpy(label,name,n);
    copy(label+n,"...");
  } else copy(label,name);
  ui_mono_clip(scene,x,y,width,label,0x23384e);
}
