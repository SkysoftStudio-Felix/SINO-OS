#pragma once
#include "types.h"
#ifndef SINO_PIXEL_HOST
#include "lib/kstring.h"
#endif

/* Rect and g_copy are supplied by the framebuffer backend. */
static inline Rect pixel_update(u32 *cache, const u32 *src, int width, int height, Rect dest) {
  int left = width, right = 0, top = height, bottom = 0;
  for (int y = 0; y < height; y++, cache += width, src += width) {
    int a = 0, b = width;
    while (a < width && cache[a] == src[a]) a++;
    if (a == width) continue;
    while (b > a && cache[b-1] == src[b-1]) b--;
    memcpy(cache + a, src + a, (b - a) * sizeof(u32));
    if (a < left) left = a;
    if (b > right) right = b;
    if (y < top) top = y;
    bottom = y + 1;
  }
  if (!right) return (Rect){0};
  /* Inverse of floor(x * width / dest.w), with an exclusive end. */
  left = (left * dest.w + width - 1) / width;
  right = (right * dest.w + width - 1) / width;
  top = (top * dest.h + height - 1) / height;
  bottom = (bottom * dest.h + height - 1) / height;
  return (Rect){dest.x + left, dest.y + top, right - left, bottom - top};
}

static inline void pixel_scale(u32 *target, int stride, const u32 *src, int width,
                        int height, Rect dest, Rect region) {
  if (region.w <= 0 || region.h <= 0) return;
  int step = width / dest.w, rem = width % dest.w;
  int offset = (region.x - dest.x) * width;
  int start = offset / dest.w, phase = offset % dest.w;
  int previous = -1;
  for (int y = region.y; y < region.y + region.h; y++) {
    int sy = (y - dest.y) * height / dest.h;
    u32 *out = target + y * stride + region.x;
    if (sy == previous) {
      g_copy(out, out - stride, region.w);
      continue;
    }
    previous = sy;
    const u32 *row = src + sy * width;
    int index = start, fraction = phase;
    for (int x = 0; x < region.w; x++) {
      out[x] = row[index];
      index += step;
      fraction += rem;
      if (fraction >= dest.w) {
        fraction -= dest.w;
        index++;
      }
    }
  }
}
