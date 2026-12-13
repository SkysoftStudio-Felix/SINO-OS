#include "audio.h"
#include "kernel.h"
#include "api.h"
#include "mm/page.h"
#include "lib/kstring.h"
#include "klog.h"

/* Intel 82801AA PCM out. Only kernel-owned physical addresses enter DMA.
   A stopped, single-entry descriptor list is reused for each block. */
static u16 mixer, pcm;
static u32 owner;
static u32 *list;
static u8 *buffer;

static u32 pci_read(u32 dev, u32 offset) {
  u32 value;
  __asm__ volatile("outl %0,%1" :: "a"(dev|offset), "Nd"((u16)0xcf8));
  __asm__ volatile("inl %1,%0" : "=a"(value) : "Nd"((u16)0xcfc));
  return value;
}

static int reset(void) {
  outb(pcm+11,0);
  outb(pcm+11,2);
  for (int i=0;i<10000;i++)
    if (!(inb(pcm+11)&2)) return S_OK;
  return S_IO;
}
void audio_init(void) {
  for (u32 dev=0x80000000;dev<0x80010000;dev+=256) {
    if (pci_read(dev,0)!=0x24158086) continue;
    u32 a=pci_read(dev,16), b=pci_read(dev,20);
    if (!(a&1) || !(b&1) || a<0x100 || b<0x100 || a>0xff01 || b>0xffc1) continue;
    list=page_alloc_run(17);
    if (!list) return;
    buffer=(u8*)list+4096;
    u16 command=(u16)pci_read(dev,4);
    outw(0xcfc,command|5);
    mixer=a&~3u;
    pcm=(b&~3u)+16;
    outw(mixer,0);
    outw(mixer+2,0);
    outw(mixer+0x18,0x0808);
    if (reset()<0) {
      page_free_run(list,17);
      pcm=0;
      return;
    }
    pr_debug("AUDIO AC97 PCM 48000 stereo ready\n");
    return;
  }
}
void audio_release(u32 pid) {
  if (pcm && owner && owner==pid) {
    reset();
    owner=0;
  }
}
int audio_command(u32 pid,u32 op,const void *samples,u32 bytes) {
  if (!pcm) return S_NOTFOUND;
  if (owner && (inw(pcm+6)&1)) owner=0;
  if (owner && owner!=pid) return S_BUSY;
  if (op==AUDIO_STATUS) return owner!=0;
  if (op==AUDIO_STOP) { audio_release(pid); return 0; }
  if (op!=AUDIO_PLAY || !bytes || bytes>65536 || bytes%4) return S_INVALID;
  if (owner) return S_BUSY;
  if (reset()<0) return S_IO;
  memcpy(buffer,samples,bytes);
  list[0]=(u32)buffer;
  list[1]=bytes/2;
  __asm__ volatile("outl %0,%1" :: "a"((u32)list), "Nd"(pcm) : "memory");
  outb(pcm+5,0);
  owner=pid;
  outb(pcm+11,1);
  return S_OK;
}
