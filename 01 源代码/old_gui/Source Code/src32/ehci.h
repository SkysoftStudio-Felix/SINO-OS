#pragma once
#include "types.h"
int ehci_init(u32 pci,u32 base);
u32 ehci_state(void);
int ehci_reset(void);
int ehci_control(u8 *setup,u8 *data,u32 bytes);
int ehci_bulk(int input,u32 endpoint,u32 toggle,u8 *data,u32 bytes);
