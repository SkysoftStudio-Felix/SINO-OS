#ifndef SINO_MINIGL_H
#define SINO_MINIGL_H
#include "../src32/types.h"

#define GL_TRIANGLES 0x0004u
#define GL_TEXTURE_2D 0x0de1u
#define GL_LIGHTING 0x0b50u
#define GL_DEPTH_TEST 0x0b71u
#define GL_DEPTH_BUFFER_BIT 0x0100u
#define GL_COLOR_BUFFER_BIT 0x4000u
#define GL_FIXED_ONE 65536

/* One context per application. Supply color and depth arrays of width * height. */
void sino_gl_target(u32 *color, u16 *depth, int width, int height);
void glViewport(int x, int y, int width, int height);
void glClearColorx(i32 red, i32 green, i32 blue, i32 alpha);
void glClear(u32 mask);
void glEnable(u32 capability);
void glDisable(u32 capability);
void glBegin(u32 mode);
void glEnd(void);
void glColor4ub(u8 red, u8 green, u8 blue, u8 alpha);
/* Borrow RGB888 texels until replaced. UV and unit normals use Q16.16.
   Lighting is ambient plus a directional source along negative Z. */
int sino_gl_texture(const u32 *pixels,int width,int height);
void glTexCoord2x(i32 s,i32 t);
void glNormal3x(i32 x,i32 y,i32 z);
void glVertex3x(i32 x, i32 y, i32 z);
#endif
