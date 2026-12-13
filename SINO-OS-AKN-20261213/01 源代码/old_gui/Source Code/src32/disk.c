/* Bounded, LBA28 ATA PIO. Only explicitly enumerated IDE disks are writable. */
#include "disk.h"
#include "boot-layout.h"
#include "storage.h"
#include "lib/kstring.h"
Disk disks[4];
static u16 port(int d) {
  return d < 2 ? 0x1f0 : 0x170;
}
static void delay(int d) {
  u16 p = d < 2 ? 0x3f6 : 0x376;
  for (int i = 0; i < 4; i++)
    (void)inb(p);
}
static int wait(int d, int data) {
  u16 p = port(d);
  for (u32 n = 0; n < 8000000; n++) {
    u8 s = inb(p + 7);
    if (!s || s == 255)
      return 0;
    if (!(s & 128)) {
      if (data && (s & 0x21))
        return 0; /* A command may begin/finish only after DRQ is clear; BSY
alone does not establish that the previous PIO data phase has completed. */
      if (data ? (s & 8) : !(s & 8))
        return 1;
    }
  }
  return 0;
}
static void select(int d, u32 lba) {
  u16 p = port(d);
  outb(p + 6, (u8)(0xe0 | ((d & 1) << 4) | ((lba >> 24) & 15)));
  delay(d);
}
void disk_init(void) {
  for (int d = 0; d < 4; d++) {
    u16 p = port(d);
    disks[d].present = 0;
    outb(p + 6, (u8)(0xa0 | ((d & 1) << 4)));
    delay(d);
    outb(p + 2, 0);
    outb(p + 3, 0);
    outb(p + 4, 0);
    outb(p + 5, 0);
    outb(p + 7, 0xec);
    if (!wait(d, 1))
      continue;
    u16 words[256];
    u16 *to = words;
    u32 count = 256;
    __asm__ volatile("rep insw" : "+D"(to), "+c"(count) : "d"(p) : "memory");
    delay(d);
    u32 sectors = words[60] | ((u32)words[61] << 16);
    if (!sectors)
      continue;
    if (sectors > 0x10000000)
      sectors = 0x10000000;
    disks[d].present = 1;
    disks[d].sectors = sectors;
    for (int i = 0; i < 20; i++) {
      disks[d].model[i * 2] = (char)(words[27 + i] >> 8);
      disks[d].model[i * 2 + 1] = (char)words[27 + i];
    }
    disks[d].model[40] = 0;
    for (int i = 39; i >= 0 && disks[d].model[i] == ' '; i--)
      disks[d].model[i] = 0;
  }
}
static int transfer(int d, u32 lba, u8 *buffer, int write) {
  if (d < 0 || d >= 4 || !disks[d].present || lba >= disks[d].sectors)
    return 0;
  u16 p = port(d);
  select(d, lba);
  if (!wait(d, 0))
    return 0;
  outb(p + 2, 1);
  outb(p + 3, (u8)lba);
  outb(p + 4, (u8)(lba >> 8));
  outb(p + 5, (u8)(lba >> 16));
  outb(p + 7, write ? 0x30 : 0x20);
  if (!wait(d, 1))
    return 0;
  u32 count = 256;
  if (write) {
    const u8 *from = buffer;
    __asm__ volatile("rep outsw" : "+S"(from), "+c"(count) : "d"(p) : "memory");
  } else
    __asm__ volatile("rep insw"
                     : "+D"(buffer), "+c"(count)
                     : "d"(p)
                     : "memory");
  delay(d);
  return wait(d, 0) && !(inb(p + 7) & 0x21);
}
int disk_read(int d, u32 lba, u8 *to) {
  return transfer(d, lba, to, 0);
}
int disk_write(int d, u32 lba, const u8 *from) {
  return transfer(d, lba, (u8 *)from, 1);
}
int disk_flush(int d) {
  if (d < 0 || d >= 4 || !disks[d].present)
    return 0;
  select(d, 0);
  if (!wait(d, 0))
    return 0;
  outb(port(d) + 7, 0xe7);
  return wait(d, 0) && !(inb(port(d) + 7) & 0x21);
}

#include "usb.h"
#include "block_ro.h"
#include "klog.h"
static VolumeInfo entries[VOLUME_MAX];
static u32 count;
static u32 write_end[VOLUME_MAX],write_begin[VOLUME_MAX];
/* The launcher supplies this exact IDE slave model only for a private copy.
   Decline ambiguous maps, extended containers and any disk used for home. */
static int isolated(const u8 *mbr,u32 part,u32 start,u32 length,u32 size) {
  for (u32 j=0;j<4;j++) {
    const u8 *p=mbr+446+16*j;
    if (part==j || !p[4]) continue;
    u32 a,n;
    memcpy(&a,p+8,4); memcpy(&n,p+12,4);
    if (p[4]==0xee || p[4]==5 || p[4]==15 || p[4]==0x85 ||
        !a || a>=size || !n || n>size-a || (a<start+length && start<a+n)) return 0;
  }
  return 1;
}
static void allow_copy(VolumeInfo *v,const u8 *b) {
  u32 total;
  memcpy(&total,b+32,4);
  u32 reserved=b[14]+256u*b[15];
  if (v->disk!=1 || (storage_ready && storage_disk==1) ||
      !streq(disks[1].model,"SINO-FAT-EXPORT") || total>v->sectors ||
      reserved<2 || total<=reserved || b[19] || b[20] || b[40] || b[41] || b[42] || b[43]) return;
  v->flags|=VOLUME_EXCHANGE;
  write_begin[v-entries]=reserved;
  write_end[v-entries]=total;
}
static int sector(u32 disk,u32 lba,u8 *to) {
  if (disk>=RO_FIRST) return block_ro_read(disk,lba,to);
  return disk==4?usb_read(lba,to):disk_read(disk,lba,to);
}
static int fat_boot(const u8 *s) {
  return s[510]==85 && s[511]==170 && s[11]==0 && s[12]==2 &&
    s[13] && !(s[13]&(s[13]-1)) && s[13]<=128 && (s[14] || s[15]) &&
    s[16]>=1 && s[16]<=2 && !s[17] && !s[18] && !s[22] && !s[23] &&
    (s[36] || s[37] || s[38] || s[39]) && (s[0]==0xeb || s[0]==0xe9);
}
/* GPT 1.0, 128-byte records. Validate before publishing any child volume.
   Keep the sector scratch off the kernel stack. */
static u8 gpt_sector[512],gpt_boot[512];
static struct {u32 start,last,index;} partitions[128];
static u32 crc_step(u32 crc,const u8 *buf,u32 len) {
  for (u32 i=0;i<len;i++) {
    crc^=buf[i];
    for (int j=0;j<8;j++) crc=(crc>>1)^(0xedb88320u & (0u-(crc&1)));
  }
  return crc;
}
static u32 le(const u8 *p) {
  u32 n;
  memcpy(&n,p,4);
  return n;
}
static int scan_gpt(VolumeInfo *disk,int backup) {
  u32 size=disk->sectors,d=disk->disk;
  if (size<68) return 0;
  u32 here=backup?size-1:1;
  u8 *h=gpt_sector;
  if (!sector(d,here,h) || le(h)!=0x20494645 || le(h+4)!=0x54524150 ||
      le(h+8)!=65536 || le(h+12)<92 || le(h+12)>512 || le(h+20) ||
      le(h+24)!=here || le(h+28) || le(h+32)!=(backup?1:size-1) ||
      le(h+36) || le(h+44) || le(h+52) || le(h+76) || le(h+84)!=128) return 0;
  u32 checksum=le(h+16);
  memset(h+16,0,4);
  if (~crc_step(~0u,h,le(h+12))!=checksum) return 0;
  u32 first=le(h+40),last=le(h+48),table=le(h+72),n=le(h+80),want=le(h+88);
  if (!n || n>128 || first<34 || first>last || last>=size-33 || table<2 ||
      table>size-1-(n+3)/4 || (backup?table<=last:table+(n+3)/4>first)) return 0;
  u32 crc=~0u,items=0;
  for (u32 i=0;i<n;i++) {
    if (!(i%4)) {
      if (!sector(d,table+i/4,h)) return 0;
      crc=crc_step(crc,h,n-i<4?(n-i)*128:512);
    }
    u8 *p=h+(i%4)*128;
    if (!(le(p)|le(p+4)|le(p+8)|le(p+12))) continue;
    u32 a=le(p+32),b=le(p+40);
    if (le(p+36) || le(p+44) || a<first || b>last || a>b) return 0;
    for (u32 j=0;j<items;j++)
      if (a<=partitions[j].last && b>=partitions[j].start) return 0;
    partitions[items].start=a;
    partitions[items].last=b;
    partitions[items++].index=i+1;
  }
  if (~crc!=want) return 0;
  pr_debug(backup?"GPT backup verified\n":"GPT primary verified\n");
  for (u32 j=0;j<items && count<VOLUME_MAX;j++) {
    u32 start=partitions[j].start,length=partitions[j].last-start+1;
    u32 flags=disk->flags;
    if (sector(d,start,gpt_boot) && fat_boot(gpt_boot) &&
        le(gpt_boot+32) && le(gpt_boot+32)<=length) {
      flags|=VOLUME_FAT32;
      pr_debug("FAT32 GPT partition detected\n");
    }
    entries[count++]=(VolumeInfo){.kind=VOLUME_GPT_PART,.disk=d,.part=partitions[j].index,
      .start=start,.sectors=length,.flags=flags};
  }
  return 1;
}
static u32 usb_base,generation=1;
static void scan_range(u32 first,u32 end) {
  for (u32 d=first;d<end;d++) {
    if (count>=VOLUME_MAX) break;
    Disk *device=d>=RO_FIRST?&read_disks[d-RO_FIRST].disk:d<4?&disks[d]:0;
    u32 size=!device?usb_sectors():device->present?device->sectors:0;
    if (!size) continue;
    u32 flags=d==4?VOLUME_USB:d>=RO_FIRST?read_disks[d-RO_FIRST].flags:0;
    if (storage_ready && storage_disk==(int)d && !storage_partition) flags|=VOLUME_DATA;
    VolumeInfo *disk=&entries[count++];
    *disk=(VolumeInfo){.kind=VOLUME_ATA,.disk=d,.sectors=size,.flags=flags};
    if (device) memcpy(disk->model,device->model,sizeof(disk->model));
    else memcpy(disk->model,"USB Mass Storage",17);
    u8 mbr[512],boot[512];
    if ((flags&VOLUME_DATA) || !sector(d,0,mbr) || mbr[510]!=85 || mbr[511]!=170) continue;
    int protective=0;
    for (int j=0;j<4;j++) if (mbr[450+j*16]==0xee) protective=1;
    if (protective && !fat_boot(mbr)) {
      disk->flags|=VOLUME_GPT;
      if (!scan_gpt(disk,0) && !scan_gpt(disk,1)) pr_debug("GPT rejected\n");
      continue;
    }
    if (fat_boot(mbr)) {
      disk->flags|=VOLUME_FAT32;
      allow_copy(disk,mbr);
      /* USB still requires the dedicated image. */
      const char marker[]="SINO-XFER-1";
      int match=size==81920 && d==4 && mbr[13]==1 && mbr[14]==32 &&
        !mbr[15] && mbr[16]==1 && mbr[36]==128 && mbr[37]==2 &&
        !mbr[38] && !mbr[39] && mbr[44]==2 && !mbr[45] && !mbr[46] && !mbr[47];
      for (u32 i=0;i<sizeof(marker)-1;i++) if (mbr[71+i]!=(u8)marker[i]) match=0;
      if (match) disk->flags|=VOLUME_EXCHANGE;
      pr_debug("FAT32 whole volume detected\n");
      continue;
    }
    for (u32 i=0;i<4 && count<VOLUME_MAX;i++) {
      const u8 *p=mbr+446+i*16;
      u32 start,sectors;
      memcpy(&start,p+8,4); memcpy(&sectors,p+12,4);
      if (!p[4] || !start || start>=size || !sectors || sectors>size-start) continue;
      u32 f=flags;
      if (storage_ready && storage_disk==(int)d && storage_partition==start) f|=VOLUME_DATA;
      else if ((p[4]==11 || p[4]==12 || p[4]==27 || p[4]==28) &&
               sector(d,start,boot) && fat_boot(boot)) {
        f|=VOLUME_FAT32;
        pr_debug("FAT32 partition detected\n");
      }
      entries[count++]=(VolumeInfo){.kind=VOLUME_MBR,.disk=d,.part=i+1,
        .start=start,.sectors=sectors,.type=p[4],.flags=f};
      if ((f&VOLUME_FAT32) && (p[4]==11 || p[4]==12) && isolated(mbr,i,start,sectors,size))
        allow_copy(&entries[count-1],boot);
    }
  }
}
void disk_scan(void) {
  count=0;
  entries[count++] = (VolumeInfo){.kind=VOLUME_BOOT, .sectors=BOOT_SECTORS};
  entries[count++] = (VolumeInfo){.kind=VOLUME_HOME, .flags=storage_ready ? VOLUME_DATA : 0};
  scan_range(0,4);
  block_ro_init();
  scan_range(RO_FIRST,RO_FIRST+RO_COUNT);
  usb_base=count;
  scan_range(4,5);
}
void disk_refresh_usb(void) {
  generation++;
  count=usb_base;
  scan_range(4,5);
  pr_debug(usb_sectors()?"USB volumes refreshed\n":"USB volumes removed\n");
}
u32 disk_generation(void) { return generation; }
int disk_current(u32 id,u32 epoch) {
  return id<count && (id<usb_base || (epoch==generation && usb_sectors()));
}
u32 disk_volumes(VolumeInfo *out,u32 cap) {
  u32 n=count<cap?count:cap;
  while (n && (entries[n-1].flags&VOLUME_USB) && !usb_sectors()) n--;
  memcpy(out,entries,n*sizeof(*out));
  return n;
}
int volume_read(u32 id,u32 offset,u8 *out) {
  if (id>=count || !(entries[id].flags&VOLUME_FAT32)) return S_DENIED;
  VolumeInfo *v=&entries[id];
  if (offset>=v->sectors) return S_INVALID;
  return sector(v->disk,v->start+offset,out)?0:S_IO;
}

int exchange_write(u32 id,u32 offset,const u8 *data) {
  if (id>=count || !(entries[id].flags&VOLUME_EXCHANGE)) return S_DENIED;
  VolumeInfo *v=&entries[id];
  if (v->disk==1) {
    if (offset<write_begin[id] || offset>=write_end[id]) return S_DENIED;
    return disk_write(1,v->start+offset,data) && disk_flush(1)?S_OK:S_IO;
  }
  if (v->disk!=4 || offset<32 || offset>=v->sectors || usb_sectors()!=v->sectors) return S_DENIED;
  return usb_write(offset,data)?S_OK:S_IO;
}
