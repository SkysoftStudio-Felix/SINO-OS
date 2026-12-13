/* x64 firmware adapter for SINO's 32-bit low-memory boot ABI. */
typedef unsigned long long U;
typedef unsigned int D;
typedef unsigned short W;
typedef unsigned char B;
typedef U (*Call)(U,...);
typedef struct { D version,x,y,format,masks[4],stride; } Info;
typedef struct { D count,current; Info *info; U size,base,bytes; } Mode;
typedef struct { Call query,set,blt; Mode *mode; } Gop;
typedef struct { D type,pad; U base,virt,pages,attr; } Desc;
typedef struct { U start,length; D kind,enabled; } Range;
static B guid[]={0xde,0xa9,0x42,0x90,0xdc,0x23,0x38,0x4a,0x96,0xfb,0x7a,0xde,0xd0,0x80,0x51,0x6a};
static B map[131072] __attribute__((aligned(16)));
B handoff[8192] __attribute__((aligned(16)));
extern B image_start[], image_end[];
extern void enter32(void);
static void trace(const char *s) {
  while (*s) __asm__ volatile("outb %0,$0xe9"::"a"(*s++));
}
static int video(Call *bs) {
  Gop *g;
  if(bs[37]((U)guid,0,&g)) return 0;
  for(D i=0;i<g->mode->count;i++) {
    U n; Info *info;
    if(g->query((U)g,i,&n,&info)) continue;
    int ok=info->x==1024 && info->y==768 && info->format==1;
    bs[6]((U)info);
    if(!ok || g->set((U)g,i)) continue;
    Mode *m=g->mode;
    U pitch=(U)m->info->stride*4;
    if(pitch<4096 || pitch>65535 || m->bytes<pitch*768 ||
       m->base<0x4000000 || m->base>0x100000000ull-pitch*768) return 0;
    B *v=handoff+0x1800;
    *(W*)(v+16)=pitch; *(W*)(v+18)=1024; *(W*)(v+20)=768;
    v[25]=32; v[27]=6; v[31]=v[33]=v[35]=8; v[32]=16; v[34]=8;
    *(D*)(v+40)=m->base;
    return 1;
  }
  return 0;
}
static int layout(U bytes,U step) {
  Range *r=(Range*)(handoff+0x1000);
  D n=0;
  if(step<sizeof(Desc) || bytes%step) return 0;
  for(U i=0;i<bytes;i+=step) {
    Desc *d=(Desc*)(map+i);
    if(d->type!=7 && (d->type<1 || d->type>4)) continue;
    if(d->base>=0x40000000 || (d->attr>>63)) continue;
    U end=d->base+d->pages*4096;
    if(end>0x40000000) end=0x40000000;
    if(n && r[n-1].start+r[n-1].length==d->base)
      r[n-1].length=end-r[n-1].start;
    else if(n<32) r[n++]=(Range){d->base,end-d->base,1,1};
  }
  *(W*)(handoff+0xf00)=n;
  *(D*)(handoff+0xf0c)=0x49464555;
  int low=0,ram=0,high=0;
  for(D i=0;i<n;i++) {
    U end=r[i].start+r[i].length;
    low|=r[i].start<=0x4000 && end>=0x80000;
    ram|=r[i].start<=0x100000 && end>=0x800000;
    high|=r[i].start<=0x900000 && end>=0x3800000;
  }
  return low && ram && high;
}
U efi_main(U handle,B *st) {
  Call *bs=(Call*)(*(B**)(st+96)+24);
  trace("SINO UEFI x64\n");
  if((U)image_start<0x3800000 || (U)image_end>=0xffffffff ||
     (U)handoff>0xffffdfff || !video(bs)) {
    trace("UEFI unsupported placement or GOP\n"); return (1ull<<63)|3;
  }
  for(int attempt=0;attempt<2;attempt++) {
    U bytes=sizeof map,key,step; D version;
    if(bs[4]((U)&bytes,map,&key,&step,&version) || !layout(bytes,step)) {
      trace("UEFI incompatible memory map\n"); return (1ull<<63)|9;
    }
    if(!bs[26](handle,key)) enter32();
  }
  return (1ull<<63)|2;
}
