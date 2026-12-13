#pragma once
#include "sdk.h"
static u32 parse_ipv4(const char *text) {
  u32 ip = 0;
  for (int part = 0; part < 4; part++) {
    u32 value = 0, digits = 0;
    while (*text >= '0' && *text <= '9') {
      value = value * 10 + (u32)(*text++ - '0');
      if (++digits > 3 || value > 255)
        return 0;
    }
    if (!digits || (part < 3 ? *text++ != '.' : *text != 0))
      return 0;
    ip = (ip << 8) | value;
  }
  return ip;
}

