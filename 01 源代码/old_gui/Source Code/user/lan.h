#pragma once
static void format_ip(char *out,u32 ip) {
  out[0]=0;
  for (int i=24;i>=0;i-=8) {
    if (i<24) copy(out+strlen(out),".");
    number((ip>>i)&255,out+strlen(out));
  }
}
static int lan_peer(NetState net,u32 ip) {
  u32 host=ip&~net.mask;
  return net.link && net.address && net.mask && host && host!=~net.mask && ip!=net.address &&
         ((ip^net.address)&net.mask)==0 &&
         (ip>>24==10 || ip>>20==0xac1 || ip>>16==0xc0a8);
}
