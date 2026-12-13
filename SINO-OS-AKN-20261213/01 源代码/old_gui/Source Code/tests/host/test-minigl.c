#include "../../user/minigl.h"
#include <assert.h>
#include <stdio.h>
enum { Q=GL_FIXED_ONE };
static const u32 texture[]={0xff0000,0x00ff00,0x0000ff,0xffffff};
static u32 frame[16];
static u16 depth[16];
static void quad(int z) {
  static const int corners[]={0,1,2,2,1,3};
  glBegin(GL_TRIANGLES);
  for (int i=0;i<6;i++) {
    int x=corners[i]&1,y=corners[i]>>1;
    glTexCoord2x(x*Q,y*Q);
    glVertex3x(x?Q:-Q,y?-Q:Q,z);
  }
  glEnd();
}
int main(void) {
  sino_gl_target(frame,depth,4,4);
  assert(sino_gl_texture(texture,2,2));
  assert(!sino_gl_texture(texture,257,1));
  assert(!sino_gl_texture(0,1,1));
  puts("PASS texture dimensions and null input");
  glEnable(GL_TEXTURE_2D);
  quad(0);
  for (int i=0;i<16;i++) assert(frame[i]==texture[(i/8)*2+(i%4)/2]);
  puts("PASS UV interpolation and shared edges");
  glEnable(GL_LIGHTING);
  glNormal3x(0,0,Q);
  quad(0);
  assert(frame[0]==0x400000 && frame[15]==0x404040);
  puts("PASS ambient light");
  glNormal3x(0,0,-Q);
  glEnable(GL_DEPTH_TEST);
  glClear(GL_DEPTH_BUFFER_BIT);
  quad(-Q);
  glDisable(GL_TEXTURE_2D);
  glColor4ub(12,34,56,255);
  quad(0);
  assert(frame[0]==0xff0000 && frame[15]==0xffffff);
  puts("PASS directional light and occlusion");
  glDisable(GL_LIGHTING);
  glDisable(GL_DEPTH_TEST);
  quad(0);
  for (int i=0;i<16;i++) assert(frame[i]==0x0c2238);
  puts("PASS flat color fallback");
  return 0;
}
