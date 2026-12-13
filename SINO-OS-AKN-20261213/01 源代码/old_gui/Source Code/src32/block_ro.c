/* Polling PCI storage. No write, format or discard commands are exposed.
   DMA targets are kernel-owned identity-mapped pages, never syscall buffers. */
#include "block_ro.h"
#include "klog.h"
#include "mm/page.h"
#include "mm/paging.h"
#include "lib/kstring.h"

ReadDisk read_disks[RO_COUNT];
static u32 used;
static u32 pci(u32 dev,u32 offset) {
  u32 v;
  __asm__ volatile("outl %0,%1"::"a"(dev|offset),"Nd"((u16)0xcf8));
  __asm__ volatile("inl %1,%0":"=a"(v):"Nd"((u16)0xcfc));
  return v;
}
static volatile u32 *map_device(u32 dev,u32 reg,u32 va,u32 size) {
  u32 bar=pci(dev,reg),base=bar&~15u;
  if (!base || (bar&3) || (bar&4 && (reg==0x24 || pci(dev,reg+4)))) return 0;
  u32 offset=base&4095;
  volatile u32 *map=paging_map_boot_mmio(va,base-offset,size+offset);
  if (!map) return 0;
  u16 cmd=pci(dev,4);
  outw(0xcfc,cmd|6);
  return map+offset/4;
}
static int wait_bits(volatile u32 *p,u32 mask,u32 expected) {
  for (u32 i=0;i<2000000;i++) if ((*p&mask)==expected) return 1;
  return 0;
}
static void publish(u32 flags,u32 size,const u8 *model,int swap,
                    int (*read)(void*,u32,u8*),void *ctx) {
  if (!size || used==RO_COUNT) return;
  ReadDisk *r=&read_disks[used++];
  r->flags=flags;
  r->read=read;
  r->context=ctx;
  r->disk.present=1;
  r->disk.sectors=size;
  for (int j=0;j<40;j++) {
    u8 c=model[j^swap];
    r->disk.model[j]=c>=32 && c<127?c:' ';
  }
  for (int j=39;j>=0 && r->disk.model[j]==' ';j--) r->disk.model[j]=0;
  pr_debug(flags==VOLUME_AHCI?"AHCI read-only disk ":"NVMe read-only disk ");
  pr_debug(r->disk.model);pr_debug("\n");
}
int block_ro_read(u32 disk,u32 lba,u8 *out) {
  if (disk<RO_FIRST || disk-RO_FIRST>=used) return 0;
  ReadDisk *r=&read_disks[disk-RO_FIRST];
  return lba<r->disk.sectors && r->read(r->context,lba,out);
}

/* AHCI slot zero: command list at 0, FIS at 1024, table at 1280, data at 2048. */
typedef struct {volatile u32 *port; u32 *dma; int failed;} Sata;
static Sata sata[RO_COUNT];
static int ata_request(Sata *s,int identify,u32 lba) {
  volatile u32 *p=s->port;
  if (s->failed || p[14] || p[13] || !wait_bits(p+8,0x88,0)) return 0;
  u32 *list=s->dma,*table=list+320;
  memset(list,0,32);
  memset(table,0,144);
  list[0]=(1u<<16)|5;
  list[2]=(u32)table;
  table[0]=0x8027|((identify?0xecu:0x25u)<<16);
  if (!identify) {
    table[1]=(lba&0xffffff)|(1u<<30);
    table[2]=lba>>24;
    table[3]=1;
  }
  table[32]=(u32)(list+512);
  table[35]=511;
  p[4]=~0u;
  __asm__ volatile("":::"memory");
  p[14]=1;
  if (!wait_bits(p+14,1,0) || (p[4]&(1u<<30)) || (p[8]&1)) {
    s->failed=1;
    return 0;
  }
  __asm__ volatile("":::"memory");
  return list[1]==512;
}
static int sata_read(void *ctx,u32 lba,u8 *out) {
  Sata *s=ctx;
  if (!ata_request(s,0,lba)) return 0;
  memcpy(out,s->dma+512,512);
  return 1;
}
static void ahci_init(u32 dev) {
  volatile u32 *h=map_device(dev,0x24,0xe0800000,8192);
  if (!h || ((h[9]&1) && (h[10]&1))) return;
  h[1]=1u<<31;
  for (u32 i=0;i<32 && used<RO_COUNT;i++) {
    if (!(h[3]&(1u<<i))) continue;
    volatile u32 *p=h+64+32*i;
    if ((p[10]&15)!=3 || p[14] || p[13] || p[9]==0xeb140101) continue;
    p[5]=0;
    p[6]&=~1u;
    if (!wait_bits(p+6,1u<<15,0)) continue;
    p[6]&=~16u;
    if (!wait_bits(p+6,1u<<14,0)) continue;
    u32 *dma=page_alloc();
    if (!dma) break;
    p[0]=(u32)dma;p[1]=0;p[2]=(u32)(dma+256);p[3]=0;
    p[12]=~0u;
    p[6]|=16;
    p[6]|=1;
    Sata *s=&sata[used];
    *s=(Sata){p,dma,0};
    if (!ata_request(s,1,0)) continue;
    u16 *id=(u16*)(dma+512);
    if (!(id[83]&1024) || id[102] || id[103] ||
        ((id[106]&0xd000)==0x5000 && (id[117]!=256 || id[118]))) continue;
    publish(VOLUME_AHCI,id[100]|((u32)id[101]<<16),(u8*)(id+27),1,sata_read,s);
  }
}

/* NVMe: one admin pair and one I/O pair. Queue depth 8, one command in flight. */
typedef struct {u32 *sq;volatile u32 *cq;u32 tail,head,phase,cid;} Pair;
static struct {
  volatile u32 *reg;
  u32 *buffer,stride;
  Pair pair[2];
  int failed;
} nv;
static int submit(int id,u32 op,u32 ns,u32 addr,u32 cdw10,u32 cdw11) {
  if (nv.failed) return 0;
  Pair *q=&nv.pair[id];
  u32 *s=q->sq+16*q->tail;
  memset(s,0,64);
  q->cid=(q->cid+1)&65535;
  s[0]=op|(q->cid<<16);s[1]=ns;s[6]=addr;s[10]=cdw10;s[11]=cdw11;
  q->tail=(q->tail+1)&7;
  volatile u32 *bell=nv.reg+1024+2*id*nv.stride;
  __asm__ volatile("":::"memory");
  *bell=q->tail;
  volatile u32 *entry=q->cq+4*q->head;
  if (!wait_bits(entry+3,65536,q->phase<<16) || (entry[3]&65535)!=q->cid) {
    nv.failed=1;
    return 0;
  }
  u32 status=entry[3]>>17;
  q->head=(q->head+1)&7;
  if (!q->head) q->phase^=1;
  bell[nv.stride]=q->head;
  __asm__ volatile("":::"memory");
  return status==0;
}
static int nv_read(void *ctx,u32 lba,u8 *out) {
  if (!submit(1,2,(u32)ctx,(u32)nv.buffer,lba,0)) return 0;
  memcpy(out,nv.buffer,512);
  return 1;
}
static void nvme_init(u32 dev) {
  volatile u32 *r=map_device(dev,0x10,0xe0c00000,8192);
  if (!r || (r[0]&65535)<7 || (r[1]&15)>8 || (r[1]&0xf0000) || !(r[1]&32)) return;
  nv.reg=r;nv.stride=1u<<(r[1]&15);
  r[3]=~0u;
  r[5]=0;
  if (!wait_bits(r+7,1,0)) return;
  u32 *pages=page_alloc_run(5);
  if (!pages) return;
  for (int i=0;i<2;i++) nv.pair[i]=(Pair){pages+i*2048,pages+i*2048+1024,0,0,1,0};
  nv.buffer=pages+4096;
  r[9]=7|(7<<16);
  r[10]=(u32)pages;r[11]=0;r[12]=(u32)(pages+1024);r[13]=0;
  r[5]=1|(6<<16)|(4<<20);
  if (!wait_bits(r+7,3,1)) return;
  if (!submit(0,6,0,(u32)nv.buffer,1,0)) return;
  u8 model[40];
  memcpy(model,(u8*)nv.buffer+24,40);
  if (!submit(0,9,0,0,7,0) ||
      !submit(0,5,0,(u32)nv.pair[1].cq,(7<<16)|1,1) ||
      !submit(0,1,0,(u32)nv.pair[1].sq,(7<<16)|1,(1<<16)|1)) return;
  if (!submit(0,6,0,(u32)nv.buffer,2,0)) return;
  u32 ids[RO_COUNT];
  memcpy(ids,nv.buffer,sizeof(ids));
  for (u32 i=0;i<RO_COUNT && ids[i] && used<RO_COUNT;i++) {
    if (!submit(0,6,ids[i],(u32)nv.buffer,0,0)) continue;
    u8 *p=(u8*)nv.buffer;
    u32 fmt=p[26]&15;
    if (nv.buffer[1] || (p[26]&0x60) || fmt>p[25] ||
        (nv.buffer[32+fmt]&0xffffff)!=0x090000) continue;
    publish(VOLUME_NVME,nv.buffer[0],model,0,nv_read,(void*)ids[i]);
  }
}
void block_ro_init(void) {
  int sata_found=0,nv_found=0;
  for (u32 bus=0;bus<256 && !(sata_found && nv_found);bus++) {
    for (u32 slot=0;slot<32;slot++) for (u32 f=0;f<8;f++) {
      u32 dev=0x80000000|(bus<<16)|(slot<<11)|(f<<8);
      if (pci(dev,0)==~0u) {if (!f) break; continue;}
      u32 code=pci(dev,8)>>8;
      if (code==0x010601 && !sata_found) {sata_found=1;ahci_init(dev);}
      if (code==0x010802 && !nv_found) {nv_found=1;nvme_init(dev);}
      if (!f && !(pci(dev,12)&0x800000)) break;
    }
  }
}
