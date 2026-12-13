#include "minigl.h"
#include "sdk.h"

enum {MAX_WIDTH = WINDOW_PIXELS_MAX_WIDTH, MAX_HEIGHT = WINDOW_PIXELS_MAX_HEIGHT};
static u32 frame[MAX_WIDTH * MAX_HEIGHT];
static u16 depth[MAX_WIDTH * MAX_HEIGHT];

/* Q8 quarter-wave lookup. Integer transforms need no FPU context switches. */
static int sine(u32 phase) {
  static const i32 quarter[] = {
    0, 25, 50, 74, 98, 121, 142, 162, 181,
    198, 213, 226, 237, 245, 251, 255, 256
  };
  u32 index = phase & 15;
  if (phase & 16)
    index = 16 - index;
  return phase & 32 ? -quarter[index] : quarter[index];
}

static void cube(u32 phase) {
  static const u8 faces[][4] = {
    {0, 1, 3, 2}, {4, 5, 7, 6}, {0, 2, 6, 4},
    {1, 3, 7, 5}, {0, 1, 5, 4}, {2, 3, 7, 6}
  };
  static const u8 palette[][3] = {
    {239, 111, 108}, {160, 125, 236}, {87, 184, 255},
    {65, 202, 167}, {241, 176, 75}, {255, 218, 139}
  };
  static const u8 triangles[] = {0, 1, 2, 0, 2, 3};
  int sy = sine(phase), cy = sine(phase + 16);
  int sx = sine(phase / 2 + 8), cx = sine(phase / 2 + 24);
  i32 positions[8][3];
  for (int i = 0; i < 8; i++) {
    int x = i & 1 ? 100 : -100;
    int y = i & 2 ? 100 : -100;
    int z = i & 4 ? 100 : -100;
    int depth_yaw = (-x * sy + z * cy) / 256;
    positions[i][0] = x * cy + z * sy;
    positions[i][1] = y * cx - depth_yaw * sx;
    positions[i][2] = y * sx + depth_yaw * cx;
  }
  const int normal_z[]={-cy*cx,cy*cx,sy*cx,-sy*cx,-sx*256,sx*256};
  glBegin(GL_TRIANGLES);
  for (u32 face = 0; face < sizeof(faces) / sizeof(faces[0]); face++) {
    glNormal3x(0,0,normal_z[face]);
    glColor4ub(palette[face][0], palette[face][1], palette[face][2], 255);
    for (u32 i = 0; i < sizeof(triangles); i++) {
      const i32 *p = positions[faces[face][triangles[i]]];
      int corner=triangles[i];
      glTexCoord2x((corner==1 || corner==2)?GL_FIXED_ONE:0,corner>=2?GL_FIXED_ONE:0);
      glVertex3x(p[0], p[1], p[2]);
    }
  }
  glEnd();
}

int main(void) {
  int window = Window("OpenGL Demo", 500, 355);
  if (window < 0)
    return 1;
  int paused = 0, last_width = 0, last_height = 0;
  u32 last_phase = 128;
  u32 phase = 5;
  glClearColorx(4112, 6168, 8224, GL_FIXED_ONE);
  static u32 checker[64];
  for (int i=0;i<64;i++) checker[i]=((i^(i/8))&1)?0xffffff:0xadbacb;
  if (!sino_gl_texture(checker,8,8)) return 1;
  int textured=1,lit=1;
  glEnable(GL_TEXTURE_2D);
  glEnable(GL_LIGHTING);
  glEnable(GL_DEPTH_TEST);
  for (;;) {
    UiEvent event;
    while (Event(&event) == S_OK) {
      if (event.type == MSG_CLOSE || (event.type == MSG_KEY && event.key == 27))
        return 0;
      if ((event.type == MSG_TEXT || event.type == MSG_KEY) && event.key == ' ')
        paused = !paused;
      if (event.type==MSG_KEY || event.type==MSG_TEXT) {
        if (event.key=='t' || event.key=='T') {
          textured=!textured;
          if (textured) glEnable(GL_TEXTURE_2D); else glDisable(GL_TEXTURE_2D);
          last_phase=128;
        }
        if (event.key=='l' || event.key=='L') {
          lit=!lit;
          if (lit) glEnable(GL_LIGHTING); else glDisable(GL_LIGHTING);
          last_phase=128;
        }
      }
    }
    WindowSize size;
    if (GetWindowSize(window, &size) < 0)
      return 0;
    int width = (int)size.width - 2, height = (int)size.height - 31;
    if (width <= 0 || height <= 0)
      return 1;
    if (width > MAX_WIDTH) {
      height = height * MAX_WIDTH / width;
      width = MAX_WIDTH;
    }
    if (height > MAX_HEIGHT) {
      width = width * MAX_HEIGHT / height;
      height = MAX_HEIGHT;
    }
    if (phase != last_phase || width != last_width || height != last_height) {
      int side = width < height ? width : height;
      sino_gl_target(frame, depth, width, height);
      glViewport((width - side) / 2, (height - side) / 2, side, side);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      cube(phase);
      if (PresentPixels(window, (u32)width, (u32)height, frame) < 0)
        return 1;
      last_phase = phase;
      last_width = width;
      last_height = height;
    }
    if (!paused)
      phase = (phase + 1) & 127;
    Yield(7);
  }
}
