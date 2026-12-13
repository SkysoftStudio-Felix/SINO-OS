#pragma once
#include "disk.h"
enum { RO_FIRST=5, RO_COUNT=8 };
typedef struct {
  Disk disk;
  u32 flags;
  int (*read)(void *,u32,u8 *);
  void *context;
} ReadDisk;
extern ReadDisk read_disks[RO_COUNT];
void block_ro_init(void);
int block_ro_read(u32 disk,u32 lba,u8 *out);
