#include "sdk.h"

#define T(zh,en) (lang ? en : zh)
static UiScene scene;
static u8 file[MAX_FILE];
static short pcm[32768];
static int lang,volume=50,active=-1,sequence,frames;
static const char *status;
static const char *notes[]={"C","D","E","F","G","A","B","C+"};
static const u32 frequencies[]={262,294,330,349,392,440,494,523};
static const int melody[]={0,2,4,7,4,2,0};

static u32 le(const u8 *p) {
  return p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);
}
static int tag(const u8 *p,const char *s) {
  return le(p)==le((const u8*)s);
}
static int wave(const char *path) {
  int n=Read(path,file,sizeof(file));
  if (n<44 || !tag(file,"RIFF") || !tag(file+8,"WAVE") || le(file+4)!=(u32)n-8) return 0;
  int ready=0;
  for (u32 i=12;i+8<=(u32)n;) {
    u8 *p=file+i;
    u32 size=le(p+4);
    if (size>(u32)n-i-8) return 0;
    if (tag(p,"fmt ")) {
      ready=size>=16 && le(p+8)==0x20001 && le(p+12)==48000 && le(p+20)==0x100004;
    } else if (ready && tag(p,"data") && size && !(size%4)) {
      for (u32 j=0;j<size/2;j++) {
        int v=(short)(p[8+2*j]|(p[9+2*j]<<8));
        pcm[j]=(short)(v*volume/100);
      }
      return size/4;
    }
    i+=8+size+(size&1);
  }
  return 0;
}
static void tone(int note) {
  int phase=0;
  frames=12000;
  for (int i=0;i<frames;i++) {
    phase+=frequencies[note];
    if (phase>=48000) phase-=48000;
    int value=(phase<24000?phase:48000-phase)-12000;
    int envelope=i<480?i:frames-i<1440?(frames-i)/3:480;
    pcm[i*2]=pcm[i*2+1]=(short)(value*envelope/480*volume/100);
  }
}
static void play(int note) {
  if (note>=0) tone(note);
  int r=AudioPlay(pcm,frames*4);
  if (r<0) {
    active=-1;
    sequence=0;
    status=r==S_BUSY?T("声卡正在使用","Device busy"):T("AC97 不可用","AC97 unavailable");
  } else {
    active=note;
    status=T("正在播放","Playing");
  }
}
static void stop(void) {
  AudioStop();
  active=-1;
  sequence=0;
  status=T("已停止","Stopped");
}
static int draw(int w) {
  ui_begin(&scene);
  ui_fill(&scene,2,30,536,276,0xeff3f7);
  ui_mono(&scene,18,46,"AC97    48 kHz    16-bit stereo",0x204768);
  ui_fill(&scene,16,76,508,88,0xffffff);
  for (int i=0;i<8;i++) {
    int x=22+i*63;
    ui_fill(&scene,x,82,55,76,i==active?0x2464a0:0xe3edf7);
    ui_mono(&scene,x+20,111,notes[i],i==active?0xffffff:0x173957);
  }
  ui_button(&scene,16,179,123,T("试听","Play tune"));
  ui_button(&scene,149,179,102,T("停止","Stop"));
  ui_button(&scene,282,179,48,"-");
  ui_button(&scene,476,179,48,"+");
  char v[12];
  number(volume,v);
  copy(v+strlen(v),"%");
  ui_mono(&scene,382,182,v,0x204768);
  ui_fill(&scene,342,201,122,4,0xc1ced9);
  ui_fill(&scene,342,201,122*volume/100,4,0x21649e);
  ui_text(&scene,18,224,status);
  ui_text(&scene,18,262,T("数字键 1 至 8 弹奏，空格试听，Esc 停止","Keys 1-8 play notes. Space plays a tune. Esc stops."));
  return Scene(w,&scene);
}
int main(void) {
  lang=UiLanguage();
  int w=Window(T("声音","Sound"),540,308);
  if (w<0) return 1;
  status=AudioStatus()==S_NOTFOUND?T("没有找到 AC97 声卡","AC97 not found"):T("就绪","Ready");
  if (*Arguments()) {
    frames=wave(Arguments());
    if (frames) play(-2);
    else status=T("无法读取或不支持该 WAV 文件","Cannot read this WAV format");
  }
  int dirty=1;
  for (;;) {
    UiEvent e;
    while (Event(&e)==S_OK) {
      if (e.type==MSG_CLOSE) { stop(); return 0; }
      int k=e.type==MSG_KEY?e.key:0;
      if (k==27 || ui_hit(&e,149,179,102,26)) stop();
      else if (k==' ' || ui_hit(&e,16,179,123,26)) {
        stop();
        sequence=1;
        play(melody[0]);
      } else if (k=='-' || ui_hit(&e,282,179,48,26)) {
        if (volume>=10) volume-=10;
      } else if (k=='+' || k=='=' || ui_hit(&e,476,179,48,26)) {
        if (volume<100) volume+=10;
      } else if ((k>='1' && k<='8') || ui_hit(&e,22,82,504,76)) {
        stop();
        play(k?k-'1':(e.x-22)/63);
      } else continue;
      dirty=1;
    }
    if (active!=-1 && AudioStatus()!=1) {
      if (sequence && sequence<7) play(melody[sequence++]);
      else { sequence=0; active=-1; status=T("播放完毕","Finished"); }
      dirty=1;
    }
    if (dirty && draw(w)<0) return 1;
    dirty=0;
    Yield(1);
  }
}
