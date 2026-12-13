#ifndef SINO_DISK_H
#define SINO_DISK_H
#include "kernel.h"
#include "api.h"
typedef struct {
  int present;
  u32 sectors;
  char model[41];
} Disk;
extern Disk disks[4];
void disk_init(void);
void disk_scan(void);
void disk_refresh_usb(void);
u32 disk_generation(void);
int disk_current(u32,u32);
int exchange_write(u32,u32,const u8*);
int volume_read(u32,u32,u8*);
u32 disk_volumes(VolumeInfo *, u32);
int disk_read(int, u32, u8 *);
int disk_write(int, u32, const u8 *);
int disk_flush(int);
#endif
