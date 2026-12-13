#pragma once
#include "socket.h"
#include "ipv4.h"

static UiScene scene;
static int lang;
#define T(zh,en) (lang ? en : zh)
#define INK 0x23364a
#define BLUE 0x145aa2
#define PAPER 0xffffff

static void field(int x,int y,int width,const char *s,int focus,int selected) {
  ui_fill(&scene,x,y,width,26,focus ? BLUE : 0xabb7c6);
  ui_fill(&scene,x+1,y+1,width-2,24,selected ? 0xd4e7fc : PAPER);
  int max=(width-16)/7;
  if ((int)strlen(s)>max) {
    s+=strlen(s)-max;
    while (((u8)*s&192)==128) s++;
  }
  char text[80];
  copy(text,s);
  if (focus && !selected) copy(text+strlen(text),"|");
  ui_mono_clip(&scene,x+6,y+5,width-10,text,INK);
}

static int edit(UiEvent e,char *s,int limit,int *selected,int unicode) {
  if (e.type!=MSG_KEY && e.type!=MSG_TEXT) return 0;
  int n=strlen(s);
  if (e.type==MSG_KEY && e.key==1) { *selected=1; return 1; }
  if (e.type==MSG_KEY && e.key==8) {
    s[*selected || !n ? 0 : text_previous(s,n)]=0;
  } else {
    if (e.key<32 || e.key==127 || (e.key>=128 && (!unicode || e.type!=MSG_TEXT))) return 0;
    char bytes[4];
    int count=text_encode(e.key,bytes);
    if (*selected) n=0;
    if (n+count>=limit) return 0;
    memcpy(s+n,bytes,count);
    s[n+count]=0;
  }
  *selected=0;
  return 1;
}

/* Return the length of one printable, canonical UTF-8 character. */
static int glyph(const u8 *s,int left) {
  if (!left || *s<32 || *s==127) return 0;
  if (*s<128) return 1;
  if (*s<194 || *s>244) return 0;
  int n=*s<224 ? 2 : *s<240 ? 3 : 4;
  if (left<n) return 0;
  for (int i=1;i<n;i++) if ((s[i]&192)!=128) return 0;
  if ((*s==224 && s[1]<160) || (*s==237 && s[1]>=160) ||
      (*s==240 && s[1]<144) || (*s==244 && s[1]>=144)) return 0;
  return n;
}
