#include "dhcp.h"
#include "kernel.h"
#include "klog.h"
#include "lib/kstring.h"
#include "net.h"

enum { DISCOVER = 1, OFFER, REQUEST, DECLINE, ACK, NAK };
enum { IDLE, SELECTING, REQUESTING, BOUND, REBINDING };
#define COOKIE 0x63825363u

typedef struct {
  u32 ip, server, mask, gateway, dns, lease;
  int message;
} Lease;

static struct {
  Lease offer, lease;
  u32 xid, retry, expire, renew;
  int state, attempts;
} dhcp;

static u32 read32(const u8 *p) {
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}
static void write32(u8 *p, u32 n) {
  p[0] = (u8)(n >> 24);
  p[1] = (u8)(n >> 16);
  p[2] = (u8)(n >> 8);
  p[3] = (u8)n;
}
static int due(u32 time) { return (i32)(ticks - time) >= 0; }

static void send_request(const u8 mac[6]) {
  u8 p[300] = {1, 1, 6, 0};
  write32(p + 4, dhcp.xid);
  p[10] = 0x80;
  memcpy(p + 28, mac, 6);
  write32(p + 236, COOKIE);
  u8 *opt = p + 240;
  *opt++ = 53;
  *opt++ = 1;
  *opt++ = dhcp.state == SELECTING ? DISCOVER : REQUEST;
  if (dhcp.state == REQUESTING) {
    *opt++ = 50;
    *opt++ = 4;
    write32(opt, dhcp.offer.ip);
    opt += 4;
    *opt++ = 54;
    *opt++ = 4;
    write32(opt, dhcp.offer.server);
    opt += 4;
  } else if (dhcp.state == REBINDING) {
    write32(p + 12, dhcp.lease.ip);
  }
  *opt++ = 55;
  *opt++ = 4;
  *opt++ = 1;
  *opt++ = 3;
  *opt++ = 6;
  *opt++ = 51;
  *opt = 255;
  dhcp.attempts++;
  dhcp.retry = ticks + (dhcp.state == REBINDING ? 500u : 200u);
  net_dhcp_send(p, sizeof(p));
}
static void restart(void) {
  dhcp.state = IDLE;
  dhcp.attempts = 0;
  dhcp.retry = ticks + 100;
  net_configure(0, 0, 0, 0);
}

void dhcp_poll(int link, const u8 mac[6]) {
  if (!link) {
    if (dhcp.state != IDLE)
      restart();
    return;
  }
  if (dhcp.state == BOUND || dhcp.state == REBINDING) {
    if (due(dhcp.expire)) {
      restart();
      return;
    }
    if (dhcp.state == BOUND && due(dhcp.renew)) {
      dhcp.state = REBINDING;
      dhcp.xid++;
      dhcp.retry = ticks;
    }
  }
  if (dhcp.state == BOUND || !due(dhcp.retry))
    return;
  if (dhcp.state == IDLE) {
    dhcp.state = SELECTING;
    dhcp.xid = (ticks * 1664525u) ^ read32(mac + 2);
  } else if ((dhcp.state == REQUESTING || dhcp.state == SELECTING) && dhcp.attempts >= 4) {
    restart();
    dhcp.retry = ticks + 500;
    return;
  }
  send_request(mac);
}

static int decode(const u8 *p, u32 size, Lease *lease) {
  lease->ip = read32(p + 16);
  for (u32 i = 240; i < size;) {
    u8 code = p[i++];
    if (!code)
      continue;
    if (code == 255)
      return lease->message && lease->server;
    if (i == size)
      return 0;
    u32 n = p[i++];
    if (n > size - i)
      return 0;
    if (code == 53 && n == 1) lease->message = p[i];
    if (code == 54 && n == 4) lease->server = read32(p + i);
    if (code == 51 && n == 4) lease->lease = read32(p + i);
    if (code ==  1 && n == 4) lease->mask = read32(p + i);
    if (code ==  3 && n >= 4 && n % 4 == 0) lease->gateway = read32(p + i);
    if (code ==  6 && n >= 4 && n % 4 == 0) lease->dns = read32(p + i);
    i += n;
  }
  return 0;
}
void dhcp_input(const u8 *p, u32 size, const u8 mac[6]) {
  if (dhcp.state == IDLE || dhcp.state == BOUND || size < 241 ||
      p[0] != 2 || p[1] != 1 || p[2] != 6 || read32(p + 4) != dhcp.xid ||
      read32(p + 236) != COOKIE)
    return;
  for (u32 i = 0; i < 6; i++)
    if (p[28 + i] != mac[i])
      return;
  Lease next = {0};
  if (!decode(p, size, &next))
    return;
  if (dhcp.state == SELECTING) {
    if (next.message != OFFER || !next.ip)
      return;
    dhcp.offer = next;
    dhcp.state = REQUESTING;
    dhcp.attempts = 0;
    send_request(mac);
    return;
  }
  if (dhcp.state == REQUESTING && dhcp.offer.server != next.server)
    return;
  if (next.message == NAK) {
    restart();
    return;
  }
  if (next.message != ACK)
    return;
  Lease previous = dhcp.state == REQUESTING ? dhcp.offer : dhcp.lease;
  if (!next.ip && dhcp.state == REBINDING) next.ip = previous.ip;
  if (!next.mask) next.mask = previous.mask;
  if (!next.gateway) next.gateway = previous.gateway;
  if (!next.dns) next.dns = previous.dns;
  if (!next.lease) next.lease = previous.lease;
  u32 host_bits = ~next.mask;
  if (!next.ip || (dhcp.state == REQUESTING && next.ip != dhcp.offer.ip) ||
      (next.ip >> 24) == 127 || !next.lease || !next.mask ||
      (host_bits & (host_bits + 1)) ||
      (next.gateway && ((next.ip ^ next.gateway) & next.mask)))
    return;
  u32 seconds = next.lease > 604800 ? 604800 : next.lease;
  dhcp.expire = ticks + seconds * 100;
  dhcp.renew = ticks + seconds * 87;
  dhcp.lease = next;
  dhcp.state = BOUND;
  net_configure(next.ip, next.mask, next.gateway, next.dns);
  pr_debug("NETWORK DHCP lease configured\n");
}
