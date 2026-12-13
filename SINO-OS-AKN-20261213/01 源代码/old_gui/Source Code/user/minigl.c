#include "minigl.h"
#include "../src32/api.h"

typedef struct {
  int x, y, z, s, t;
  u32 color;
} Vertex;

static struct {
  u32 *color;
  u16 *depth;
  int width, height, vx, vy, vw, vh;
  int drawing, count, depth_test;
  u32 clear_color, current_color;
  const u32 *texels;
  int tw, th, texture, lighting, s, t, light;
  Vertex vertices[3];
} gl = {.current_color = 0xffffffu, .light = 255};

static int min(int a, int b) { return a < b ? a : b; }
static int max(int a, int b) { return a > b ? a : b; }
static u32 rgb(u8 r, u8 g, u8 b) { return ((u32)r << 16) | ((u32)g << 8) | b; }

void glViewport(int x, int y, int width, int height) {
  if (gl.drawing || x < 0 || y < 0 || x > gl.width || y > gl.height ||
      width < 0 || height < 0 || width > gl.width - x || height > gl.height - y)
    return;
  gl.vx = x;
  gl.vy = gl.height - y - height;
  gl.vw = width;
  gl.vh = height;
}
void sino_gl_target(u32 *color, u16 *depth, int width, int height) {
  gl.drawing = gl.count = 0;
  gl.color = color;
  gl.depth = depth;
  int valid = color && depth && width > 0 && width <= (int)WINDOW_PIXELS_MAX_WIDTH &&
              height > 0 && height <= (int)WINDOW_PIXELS_MAX_HEIGHT;
  gl.width = valid ? width : 0;
  gl.height = valid ? height : 0;
  glViewport(0, 0, gl.width, gl.height);
}
static u8 channel(i32 value) {
  return (u8)(min(GL_FIXED_ONE, max(0, value)) * 255 / GL_FIXED_ONE);
}
void glClearColorx(i32 r, i32 g, i32 b, i32 a) {
  (void)a;
  if (!gl.drawing)
    gl.clear_color = rgb(channel(r), channel(g), channel(b));
}
void glClear(u32 mask) {
  if (gl.drawing)
    return;
  int size = gl.width * gl.height;
  if (mask & GL_COLOR_BUFFER_BIT)
    for (int i = 0; i < size; i++)
      gl.color[i] = gl.clear_color;
  if (mask & GL_DEPTH_BUFFER_BIT)
    for (int i = 0; i < size; i++)
      gl.depth[i] = 1023;
}
static void capability(u32 cap,int value) {
  if (gl.drawing) return;
  if (cap==GL_DEPTH_TEST) gl.depth_test=value;
  if (cap==GL_TEXTURE_2D) gl.texture=value;
  if (cap==GL_LIGHTING) gl.lighting=value;
}
void glEnable(u32 cap) { capability(cap,1); }
void glDisable(u32 cap) { capability(cap,0); }
int sino_gl_texture(const u32 *pixels,int width,int height) {
  if (gl.drawing || !pixels || width<1 || height<1 || width>256 || height>256) return 0;
  gl.texels=pixels;
  gl.tw=width;
  gl.th=height;
  return 1;
}
static int unit(i32 n) { return min(GL_FIXED_ONE,max(0,n)); }
void glTexCoord2x(i32 s,i32 t) {
  gl.s=unit(s)*1024/GL_FIXED_ONE;
  gl.t=unit(t)*1024/GL_FIXED_ONE;
}
void glNormal3x(i32 x,i32 y,i32 z) {
  (void)x; (void)y;
  gl.light=64+191*(-max(-GL_FIXED_ONE,min(0,z)))/GL_FIXED_ONE;
}
static u32 modulate(u32 a,u32 b) {
  return rgb(((a>>16)&255)*((b>>16)&255)/255,
             ((a>>8)&255)*((b>>8)&255)/255,(a&255)*(b&255)/255);
}
void glBegin(u32 mode) {
  if (!gl.drawing && mode == GL_TRIANGLES) {
    gl.count = 0;
    gl.drawing = 1;
  }
}
void glEnd(void) { gl.drawing = 0; }
void glColor4ub(u8 r, u8 g, u8 b, u8 a) {
  (void)a;
  gl.current_color = rgb(r, g, b);
}

static int edge(Vertex a, Vertex b, int x, int y) {
  return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
}
static int inclusive(Vertex a, Vertex b) {
  return a.y > b.y || (a.y == b.y && a.x < b.x);
}
static void triangle(Vertex a, Vertex b, Vertex c) {
  int area = edge(a, b, c.x, c.y);
  if (!area)
    return;
  u32 color = c.color;
  int textured = gl.texture && gl.texels;
  if (area < 0) {
    Vertex swap = b;
    b = c;
    c = swap;
    area = -area;
  }

  /* Doubled coordinates sample at pixel centers. The top-left rule
     gives shared edges to exactly one of the two adjacent triangles. */
  int left = max(gl.vx, min(a.x, min(b.x, c.x)) / 2);
  int right = min(gl.vx + gl.vw, (max(a.x, max(b.x, c.x)) + 1) / 2);
  int top = max(gl.vy, min(a.y, min(b.y, c.y)) / 2);
  int bottom = min(gl.vy + gl.vh, (max(a.y, max(b.y, c.y)) + 1) / 2);
  int ab = inclusive(a, b) ? 0 : 1;
  int bc = inclusive(b, c) ? 0 : 1;
  int ca = inclusive(c, a) ? 0 : 1;
  for (int y = top; y < bottom; y++) {
    int row = y * gl.width;
    int u = edge(b, c, 2 * left + 1, 2 * y + 1);
    int v = edge(c, a, 2 * left + 1, 2 * y + 1);
    int w = edge(a, b, 2 * left + 1, 2 * y + 1);
    for (int x = left; x < right; x++) {
      if (u >= bc && v >= ca && w >= ab) {
        int i = row + x;
        int visible=1;
        if (gl.depth_test) {
          u16 depth = (u16)((u * a.z + v * b.z + w * c.z) / area);
          visible=depth<gl.depth[i];
          if (visible) gl.depth[i]=depth;
        }
        if (visible && textured) {
          /* Q10 bounds each weighted sum by 1024 * 640 * 400. */
          int s=(u*a.s+v*b.s+w*c.s)/area;
          int t=(u*a.t+v*b.t+w*c.t)/area;
          int tx=min(gl.tw-1,s*gl.tw/1024);
          int ty=min(gl.th-1,t*gl.th/1024);
          gl.color[i]=modulate(color,gl.texels[ty*gl.tw+tx]);
        } else if (visible) gl.color[i]=color;
      }
      u += 2 * (b.y - c.y);
      v += 2 * (c.y - a.y);
      w += 2 * (a.y - b.y);
    }
  }
}

void glVertex3x(i32 x, i32 y, i32 z) {
  if (!gl.drawing || !gl.color || !gl.depth)
    return;
  /* This subset expects pretransformed clip-space coordinates with w=1. */
  enum {ONE = GL_FIXED_ONE};
  gl.vertices[gl.count++] = (Vertex){
    2 * gl.vx + gl.vw * (ONE + max(-ONE, min(ONE, x))) / ONE,
    2 * gl.vy + gl.vh * (ONE - max(-ONE, min(ONE, y))) / ONE,
    1023 * (ONE + max(-ONE, min(ONE, z))) / (2 * ONE),
    gl.s, gl.t,
    gl.lighting?modulate(gl.current_color,rgb(gl.light,gl.light,gl.light)):gl.current_color
  };
  if (gl.count == 3) {
    triangle(gl.vertices[0], gl.vertices[1], gl.vertices[2]);
    gl.count = 0;
  }
}
