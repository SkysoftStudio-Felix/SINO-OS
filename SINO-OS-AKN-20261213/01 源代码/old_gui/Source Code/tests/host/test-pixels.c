/* Host-only comparison against full nearest-neighbor redraws. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../src32/types.h"
typedef struct { int x,y,w,h; } Rect;
static void g_copy(u32 *dst,const u32 *src,u32 n) { memcpy(dst,src,n*sizeof(u32)); }
#define SINO_PIXEL_HOST
#include "../../src32/pixel_update.h"

enum { STRIDE=1024, HEIGHT=720 };
static u32 image[320*200],cache[320*200],output[HEIGHT*STRIDE],reference[HEIGHT*STRIDE];
static void compare(int width,int height,int w,int h) {
  Rect d={1,30,w,h};
  memset(output,0,sizeof(output));
  memset(reference,0,sizeof(reference));
  memset(cache,0,sizeof(cache));
  for(int i=0;i<width*height;i++) image[i]=i+1;
  for(int step=0;step<5;step++) {
    if(step==1) image[width*height-1]++;
    if(step==2) image[0]++;
    if(step==3) {
      image[width*height/3]++;
      image[width*height/2+width/2]++;
    }
    Rect r=pixel_update(cache,image,width,height,d);
    if(step==4) assert(!r.w && !r.h);
    assert(!memcmp(cache,image,width*height*sizeof(u32)));
    pixel_scale(output,STRIDE,cache,width,height,d,r);
    for(int y=0;y<h;y++)
      for(int x=0;x<w;x++)
        reference[(y+d.y)*STRIDE+x+d.x]=image[(y*height/h)*width+x*width/w];
    assert(!memcmp(reference,output,sizeof(output)));
  }
  printf("PASS %dx%d -> %dx%d with repeated frame and guard pixels\n",width,height,w,h);
}
int main(void) {
  compare(320,200,639,399);
  compare(320,200,213,137);
  compare(320,200,320,200);
  compare(1,2,998,683);
  compare(319,199,401,107);
  return 0;
}
