#pragma once
#include "types.h"
void usb_init(void);
int usb_poll(void);
u32 usb_sectors(void);
int usb_read(u32,u8*);
int usb_write(u32,const u8*);
void keyboard_enqueue(u8 scan);
