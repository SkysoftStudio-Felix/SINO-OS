#include "kernel.h"
#include "api.h"
#include "e1000.h"
#include "klog.h"
#include "lib/kstring.h"
#include "mm/page.h"
#include "mm/paging.h"

/* Polling Intel 8254x adapter. VMware Workstation exposes 82545EM as e1000.
   DMA rings use identity-mapped physical pages from the kernel allocator. */
#define RING 8u
#define MMIO_VA 0xe0000000u
typedef struct PACKED {u32 address,high;u16 length,checksum;u8 status,errors;u16 special;} RxDesc;
typedef struct PACKED {u32 address,high;u16 length;u8 cso,command,status,css;u16 special;} TxDesc;
static volatile u32 *mmio;
static volatile RxDesc *rx;
static volatile TxDesc *tx;
static u8 *rx_buffer[RING],*tx_buffer[RING];
static u8 mac[6];
static u32 rx_next;

static u32 read_reg(u32 offset){return mmio[offset>>2];}
static void write_reg(u32 offset,u32 value){mmio[offset>>2]=value;}

static u32 pci_select(u32 bus, u32 slot, u32 function, u32 reg) {
    u32 address = 0x80000000u | (bus << 16) | (slot << 11) |
                  (function << 8) | reg;
    __asm__ volatile("outl %0,%1" :: "a"(address), "Nd"((u16)0xcf8));
    u32 value;
    __asm__ volatile("inl %1,%0" : "=a"(value) : "Nd"((u16)0xcfc));
    return value;
}

int e1000_init(void){
    u32 bus=0,slot=0,func=0,found=0;
    for(u32 b=0;b<256&&!found;b++)for(u32 s=0;s<32&&!found;s++)for(u32 f=0;f<8;f++){
        u32 id=pci_select(b,s,f,0);if((id&65535u)==0x8086u&&((id>>16)==0x100eu||(id>>16)==0x100fu)){
            bus=b;slot=s;func=f;found=1;break;
        }
        if(!f&&id==0xffffffffu)break;
    }
    if(!found){pr_debug("NETWORK e1000 absent; loopback remains available\n");return 0;}
    u32 bar = pci_select(bus, slot, func, 0x10);
    /* Some 82545 emulations expose a 64-bit BAR below 4 GiB. */
    u32 kind = bar & 7u, base = bar & ~15u;
    if ((kind != 0 && kind != 4) || !base || bar == 0xffffffffu ||
        (kind == 4 && pci_select(bus, slot, func, 0x14))) {
        pr_debug("NETWORK e1000 BAR invalid\n");
        return 0;
    }
    u32 command = pci_select(bus, slot, func, 4);
    /* Write only the command register; PCI status is write-one-to-clear. */
    outw(0xcfc, (u16)(command | 2u));
    mmio = paging_map_boot_mmio(MMIO_VA, base, 0x20000u);
    if (!mmio)
        return 0;
    write_reg(0x00d8, 0xffffffffu);
    (void)read_reg(0x00c0);
    write_reg(0x0000, read_reg(0x0000) | 0x40u);
    u32 low = read_reg(0x5400), high = read_reg(0x5404);
    if (!(high & 0x80000000u)) {
        /* Workstation can leave RAL/RAH uninitialized until the driver reads EEPROM. */
        u16 words[3];
        for (u32 i = 0; i < 3; i++) {
            write_reg(0x14, (i << 8) | 1);
            u32 tries = 10000, value;
            do {
                value = read_reg(0x14);
            } while (!(value & 0x10u) && --tries);
            if (!tries || value == 0xffffffffu) {
                pr_debug("NETWORK e1000 MAC unavailable\n");
                mmio = 0;
                return 0;
            }
            words[i] = (u16)(value >> 16);
        }
        low = words[0] | ((u32)words[1] << 16);
        high = words[2] | 0x80000000u;
        if ((!low && !(high & 0xffffu)) || (low & 1u)) {
            mmio = 0;
            return 0;
        }
        write_reg(0x5400, low);
        write_reg(0x5404, high);
    }
    u8 *dma = page_alloc_run(2 + 2 * RING);
    if (!dma) {
        mmio = 0;
        return 0;
    }
    for (u32 i = 0; i < 4; i++)
        mac[i] = (u8)(low >> (i * 8));
    mac[4] = (u8)high;
    mac[5] = (u8)(high >> 8);
    rx = (RxDesc*)dma;
    tx = (TxDesc*)(dma + 4096);
    for (u32 i = 0; i < RING; i++) {
        rx_buffer[i] = dma + (2 + i) * 4096;
        tx_buffer[i] = dma + (2 + RING + i) * 4096;
        rx[i].address = (u32)rx_buffer[i];
        tx[i].address = (u32)tx_buffer[i];
        tx[i].status = 1;
    }
    pci_select(bus, slot, func, 4);
    outw(0xcfc, (u16)(command | 6u));
    write_reg(0x0100,0);
    write_reg(0x2800,(u32)rx);write_reg(0x2804,0);write_reg(0x2808,RING*16);
    write_reg(0x2810,0);write_reg(0x2818,RING-1);
    write_reg(0x3800,(u32)tx);write_reg(0x3804,0);write_reg(0x3808,RING*16);
    write_reg(0x3810,0);write_reg(0x3818,0);
    write_reg(0x0410,0x0060200au);
    write_reg(0x0400,0x00400f0au);
    write_reg(0x0100,0x04008002u); /* enable, broadcast, strip Ethernet CRC */
    pr_debug("NETWORK e1000 8254x PCI DMA rings ready, polling enabled\n");
    return 1;
}
int e1000_link(void){return mmio&&((read_reg(0x0008)&2u)!=0);}
const u8 *e1000_mac(void){return mmio?mac:0;}
int e1000_send(const u8 *bytes,u32 size){
    if(!mmio)return S_IO;if(size<14||size>1514)return S_INVALID;
    u32 tail=read_reg(0x3818)&(RING-1);if(!(tx[tail].status&1u))return S_AGAIN;
    memcpy(tx_buffer[tail],bytes,size);tx[tail].length=(u16)size;tx[tail].command=0x0bu;tx[tail].status=0;
    __asm__ volatile("":::"memory");write_reg(0x3818,(tail+1)&(RING-1));return 0;
}
int e1000_receive(u8 *out,u32 cap){
    if(!mmio)return S_AGAIN;volatile RxDesc *d=&rx[rx_next];if(!(d->status&1u))return S_AGAIN;
    __asm__ volatile("" ::: "memory");
    u32 length=d->length;int result=S_IO;
    if(!(d->errors)&&((d->status&2u)!=0)&&length>=14&&length<=1514&&length<=cap){memcpy(out,rx_buffer[rx_next],length);result=(int)length;}
    d->status=0;__asm__ volatile("":::"memory");write_reg(0x2818,rx_next);
    rx_next=(rx_next+1)&(RING-1);return result;
}
