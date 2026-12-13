# Boot image capacity

The system boot payload is a 2.88 MB FAT12 image, 2949120 bytes and 5760
512-byte sectors. `src32/boot-layout.h` defines the shared layout. C includes it,
build32.ps1 passes its definitions to NASM, and tools/boot-layout.js reads it for
the image builders. The ISO uses El Torito media type 3, with its README placed
after the complete payload.

The layout uses two sectors per cluster, nine sectors per FAT, two FAT copies,
224 root entries and 769 reserved sectors. FAT12 cluster count stays below 4085.
The BIOS geometry is 36 sectors per track and two heads. The loader reads in
18-sector chunks and copies the entire image to physical address 0x200000.
A compile-time assertion in `src32/boot-ramdisk.h` keeps the image below the
physical page allocator's starting address.

The first stage loads reserved sectors 1..768 at physical 0x10000. Its 4 KiB
loader is followed by the kernel at 0x11000, with up to 380 KiB ending at
0x70000, where the loader's bounce buffer begins. NASM checks that the reserved
load cannot cross that boundary. build-image32.js derives kernel capacity from
the reserved-sector count and actual loader length, rather than a second fixed
kernel-size constant. The complete image remains 2.88 MB; increasing this bound
would require changing the loader memory layout, not just the size check.

`src32/fs/boot_fat12.cpp` derives cluster bytes and declared volume size from the
BPB and checks them against the reserved RAM image. Whole-file and range reads
use that cluster size. VFS mounts the files read-only under `/boot`.
