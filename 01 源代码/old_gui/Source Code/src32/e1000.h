#ifndef SINO_E1000_H
#define SINO_E1000_H
#include "types.h"
int e1000_init(void);
int e1000_link(void);
int e1000_send(const u8 *,u32);
int e1000_receive(u8 *,u32);
const u8 *e1000_mac(void);
#endif
