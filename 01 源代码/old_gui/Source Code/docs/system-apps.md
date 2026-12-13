# SINO desktop devices and tasks

Open Files (F1) and choose Applications. In a writable terminal (F2), use the commands below.

## Sound

Run `run /boot/sound.snx`. Press Space for the tune, 1–8 for notes, + or - for the next note's gain, and Esc to stop. The optional argument is an absolute path to a short PCM WAV, e.g. `run /boot/sound.snx /home/user/test.wav`. The file must fit 64 KiB including headers and contain signed 16-bit stereo PCM at 48000 Hz. No resampling, recording or software mixing.

The Intel 8086:2415 AC97 driver uses one PCM output DMA descriptor and a 64 KiB kernel bounce buffer. AudioPlay accepts 4-byte-aligned frame lengths, AudioStatus returns 1 during playback, 0 when idle or a negative error. AudioStop and process cleanup stop the owner's playback. Strict processes have no audio grant. The Windows QEMU launcher uses DirectSound. The test uses QEMU's WAV backend.

## Task Manager

Run `run /boot/tasks.snx`. The list covers Ring 3 processes, not kernel windows. It refreshes every half second. Rows show PID, live threads, blocked threads, mapped user pages in KiB and cumulative thread dispatches. Dispatch counts are not CPU percentages. Use arrows or click to select, Enter to request termination, Enter again to confirm, or Esc to cancel. Unsaved edits can be lost.

Only the read-only tasks boot program in compatibility mode receives the management grant at launch. SYS_TASK_STATS leaves the legacy ProcessInfo layout intact. The scheduler visits each slot at most once per desktop loop and dispatches up to four ready threads, stopping when the timer has advanced. With two or more runnable threads the time slice is one tick. Otherwise it is two ticks. The physical page allocator keeps a lowest-free-page hint, lowered when previously allocated pages are released. A readiness bitmap filters idle threads. Process metadata is allocated from one zeroed page per live process and reclaimed at teardown. Capacity is eight processes, four threads each.

## USB keyboard, mouse and disk

For an opt-in QEMU keyboard add `-device piix3-usb-uhci,id=uhci -device usb-kbd,bus=uhci.0,usb_version=1`. The driver initializes the first PIIX3/4 UHCI controller on bus zero with two independent root ports. Attach a keyboard and a storage device concurrently or replace either device after boot. Replace usb-kbd with usb-mouse for relative motion and three buttons. For a disk use -drive file=flash.img,if=none,id=flash,format=raw,readonly=on -device usb-storage,bus=uhci.0,drive=flash,removable=on. For USB 2.0 high-speed storage choose -device usb-ehci,id=ehci and bus=ehci.0 instead. The driver supports one bulk-only disk across both controllers, 512-byte sectors, 64-byte full-speed or 512-byte high-speed endpoints. Removing a disk revokes its generation, refreshes This Computer and invalidates existing FAT32 windows. Reopen after attaching a replacement. Never unplug during writes. No hubs, EHCI HID, wheel, xHCI or physical hardware validation. The ordinary launcher retains PS/2.

## FAT32

In Files → This Computer open a volume marked FAT32 RO. The read-only viewer decodes VFAT long names, validates the sequence and short-name checksum, and falls back to the 8.3 alias on malformed entries. UTF-8 text is wrapped by line, with replacement characters for invalid input. Names longer than the UI label are clipped. Select with arrow keys and Enter. Up/Down scroll within a 512-byte sector. Left/Right page through the text. Home/End seek to the first/last sector, Esc cancels long seeks and Backspace returns. Ctrl+S imports files up to 1 MiB into Documents. Non-hidden .txt or .TXT names shorter than 32 UTF-8 bytes are retained when available. Other files and collisions use the next available Import-N.bin (1–100). Ordinary external volumes stay read-only. Imports are never launched automatically.

Supported layouts are whole disks and MBR primary partitions on ATA or USB. The inventory is cached at boot. A detached USB disk is removed on refresh. The viewer shows at most 256 entries per directory, scans at most 256 directory sectors, supports 32 directory levels, and indexes one cluster per 1024 clusters, covering FAT32’s 32-bit file-size range with a 32 KiB index. First random seeks scan the intervening FAT chain. It does not support GPT, automatic repair or general large-file writes. SINO home and LAN Share now support 1 MiB per file. Each home snapshot fits in 8191 sectors including metadata. A full snapshot causes atomic saves to roll back. An older 64 KiB-only build cannot restore snapshots containing larger files. Use separate disks for older builds.

Set SINO_ISO and run node tests/host/test-media.js from Source Code. The four checks cover a partitioned ATA fixture, a mouse report, a read-only USB disk and a writable USB exchange image with a 131073-byte import, cold restart and verified export. The disk checks compare a fragmented file page at byte 4718592 against an expected hash and check a cross-cluster Chinese filename, a duplicate import, an invalid long-name checksum and the imported UTF-8 payload on the destination disk.


## Verification

Build from the project root using dev.ps1 -BuildOnly. Set SINO_ISO to that run's SINO.iso and run `node tests/host/test-system-apps.js` from Source Code. Optional selectors sound, tasks and usb run one case each. The checks use private disks and inspect wave data or device/process logs. See network.md for LAN Share and the other network applications.

## Dedicated USB exchange disk

Create a new image with node tools/exchange-disk.js exchange.img. This tool refuses to replace an existing path. Use the USB storage launch arguments above with this image and readonly=off. Never attach a physical disk. The SINO-XFER-1 label and fixed geometry are a format convention, not authentication. Only attach trusted images.

Open This Computer → Exchange. The sample SAMPLE.TXT contains 131073 bytes. Open it and press Ctrl+S to save it in Documents. Press Backspace to return to the exchange root. Ctrl+E opens an export prompt. Enter the absolute local path /home/user/Documents/SAMPLE.TXT and press Enter. Export creates SINO0001.BIN and subsequent numbered files, never replacing an existing entry. Export selects free clusters in ascending order, including fragmented runs, in the current directory. It requires an ordinary file of 1 byte to 1 MiB and exclusive access. See [directory management](fat32-copy.md) for creation, rename and deletion limits. Data is verified before the FAT and directory are updated. A failed or interrupted metadata write can leave allocated clusters or require offline repair. The implementation does not guarantee power-loss safety.

## MiniGL

Run `run /boot/glcube.snx`. Space pauses, T toggles the checkerboard texture and L toggles lighting. The software renderer accepts one borrowed RGB888 texture up to 256 x 256. glTexCoord2x uses clamped Q16.16 UVs and nearest sampling with affine interpolation. Lighting is flat per triangle with ambient intensity 64/255 and a fixed directional source on the negative Z axis. Supply the transformed normal Z component to glNormal3x. This is a subset, without perspective correction or programmable shaders.

## SATA / NVMe and GPT

Start SATA NVMe.cmd opens two disposable QEMU snapshots and a separate persistent IDE home image. Open This Computer to view both disks and their partitions. The PCI drivers only probe the first AHCI and first NVMe controller, expose up to eight additional disks in total, and support 512-byte logical sectors, 32-bit sector counts and BAR addresses below 4 GiB. AHCI uses LBA48 DMA reads. NVMe uses one polling queue pair and up to the first eight active namespace IDs. These drivers cannot initialize a home volume or write sectors.

The GPT reader checks the protective MBR, header CRC, table CRC, usable bounds and overlaps before publishing partitions. A damaged primary can fall back to the backup. It accepts revision 1.0, up to 128 records of 128 bytes, subject to the existing 27-entry system inventory. FAT32 volumes support preview and import. Other filesystems are listed only. QEMU coverage does not certify physical hardware.
