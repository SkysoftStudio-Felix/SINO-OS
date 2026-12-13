#ifndef SINO_DHCP_H
#define SINO_DHCP_H
#include "types.h"
void dhcp_poll(int link, const u8 mac[6]);
void dhcp_input(const u8 *packet, u32 bytes, const u8 mac[6]);
#endif
