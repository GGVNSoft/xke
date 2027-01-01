# Xeno

![version](https://img.shields.io/badge/version-1.0.1-blue)

**Xeno** — small x86-64 operating-system tree. It starts from the perfectly
small **microXKE QOSv2** core and removes generated disk images, object files,
backups, duplicate drivers, and shell test clutter.

Xeno has only an **x86-64** kernel. Kernel, drivers, filesystem, runtime, and
applications are built for 64-bit; there is no separate legacy 32-bit operating
system or alternative architecture build. Boot is **UEFI x64**, not a real-mode
or protected-mode BIOS loader.

## Version

**1.0.1** — the shell reports it in `about`, HTTP sends
`User-Agent: Xeno/1.0.1`, SSH identifies as `SSH-2.0-Xeno_1.0.1`, and the
release is tagged `v1.0.1`. The number lives in `INCLUDE/VERSION.H`.

Release 1.0.1 is the *real hardware* release: the xHCI registers are now
mapped uncached (they were write-back, so the first command never reached the
controller and the USB stack looked dead), ports and hub children are
rescanned after the boot walk for devices that are still powering up, and
mass storage is brought up patiently, with retries and a serial trace that
names the step which stopped answering.

## Build

Required on Linux x86-64:

```sh
fasm                         # Xeno x64 interrupt assembly
gcc                          # Xeno -m64 kernel
x86_64-w64-mingw32-gcc       # UEFI PE32+ x64 bootloader
x86_64-w64-mingw32-ld        # EFI linking
binutils                     # objcopy + ELF64 linking
python3
xxd
mtools                       # mcopy + mmd
dosfstools                   # mkfs.vfat
OVMF                         # UEFI x64 firmware
qemu-system-x86_64           # optional, for run/test
pexpect                      # test only
```

```sh
make clean
make
```

Output: `XENO.IMG`, an MBR + FAT32 + `EFI/BOOT/BOOTX64.EFI` +
`KERNEL.BIN` boot image. The UEFI loader reads `KERNEL.BIN`, supplies GOP
framebuffer information, builds an identity map, and enters Xeno in Long Mode.

Run:

```sh
make run
```

Test (one QEMU smoke test; no scattered `.sh` tests):

```sh
make test
```

The test checks clean boot, `append`, `cat`, no `Xeno: halted`, and no
`EXCEPTION`. Build products, backups, generated `BUILD/FONT_DATA.C`, logs, and
temporary images are ignored. Commits replace `.bak` files; `git checkout` /
`git revert` recovers earlier versions.

## Shell

```text
help clear echo color about lspci xhci kbd msc nvme disks mem
mount fsinfo vfs ls tree cat stat cd pwd mkdir rmdir rm touch mv cp
write append run uptime sleep reboot ps date
xdrv <driver.sys> xdrvlist
ping [a.b.c.d] netinfo httpget httptext
login logout whoami users g0vadd
```

FAT32 is read/write at `/`; RAMFS is mounted at `/tmp`.
`append <file> <text>` preserves existing bytes and appends text.

Graphical commands were dropped from the shell: `explorer`, `icons`,
`g0vlogon` and `wm` only work with a framebuffer and printed
`graphics not initialized` on a serial TTY boot. `exec`, `hello` and
`diamond` were dropped as dead weight. The graphical subsystems remain in
the kernel behind the `int 0x80` `SYS_GUI` gate.

## Explorer, folders, G0VLogon

- `tree [path] [depth]` prints a clean recursive directory tree (depth 1..4).
- `g0vadd <user> <password>`, `login <user> <password>`, `logout`, `whoami`,
  and `users` provide a small persistent `/ETC/passwd` + `/ETC/shadow` login
  database. First boot creates `root` / `root`. Passwords are protected only by
  a simple Xeno hash, **not** hardened cryptographic password storage.
- Built-in icon kinds are selected by extension; no binary backup clutter.
- New FAT32 images contain `DOCUMENTS`, `DOWNLOADS`, `PICTURES`, `MUSIC`,
  `VIDEOS`, `APPS`, `SYSTEM`, `TMP`, `XKE`, `SYSX`, `SYSX/DRIVERS`,
  `XKE/SYSX`, `XKE/SYSX/DRIVERS`, `XKE/ASSETS`, `XKE/ASSETS/ICONS`, and
  XKE-style `XKE/SYSTEM`, `XKE/APPS`, `XKE/HOME`, `XKE/DOCUMENTS`,
  `XKE/DOWNLOADS`, `XKE/PICTURES`.

## Network

Xeno includes an IPv4 **ARP / ICMP / UDP / TCP** stack, `ping`, `netinfo`,
`httpget`, `httptext`, DNS A resolution, and HTTP/1.0 GET. `httptext` strips
HTML tags, comments, scripts, styles and entities to plain console text, as in
the original Xenolith HTML helper. Defaults match QEMU user networking
(`10.0.2.15`, gateway `10.0.2.2`, DNS `10.0.2.3`). Dotted-IPv4 HTTP works
independently; DNS `httpget http://example.com/` is implemented.

Controller support:

- **Intel E1000**: 82540EM, 82543GC, 82574L, I210, I211, polling TX/RX;
- **Realtek RTL8139**: polling TX/RX;
- **RTL8125 / RTL8126**: PCI discovery only; TX/RX backend not implemented;
- other NICs are not silently claimed.

HTTPS, Wi-Fi, driver hot-plug, packet checksum offload, and non-IPv4 DNS
records are not part of this clean baseline.

## Graphics / window manager

Xeno has a software window manager on top of the UEFI GOP framebuffer:
movable windows, desktop icons, a mouse cursor, a taskbar and a live FPS
counter. It is a kernel subsystem entered through the `int 0x80` `SYS_GUI`
gate (ops `GUI_EXPLORER`, `GUI_ICONS`, `GUI_G0VLOGON`, `GUI_WM`); no shell
command starts it any more. Assets are loaded
from FAT32 `MEDIA/`: BMP (wallpaper/avatar), QOI icons, ICO icons and a raw
RGBA cursor. PS/2 mouse reports are polled; arrow keys also move the cursor.
The renderer is software-based (no NVIDIA modeset/acceleration), so it works
with any UEFI GOP video card, including NVIDIA.

## XDRV / SYSX drivers

Xeno has an **XDRV ABI v3 x86-64** loader for position-independent `.SYS`
modules. It uses a 128-byte `XDRV` header, `DriverEntry`, per-driver image and
BSS, serial/kprintf, port I/O, MMIO, PCI reads + enable, NIC registration,
timer, shell registration, shell output. Drivers are loaded with `xdrv <path.sys>`, listed with
`xdrvlist`, and autoloaded from **`/SYSX/DRIVERS/*.SYS`** when FAT32 is
mounted. `.SYS`, **SYSX**, and **XKE**-style driver trees are supported; no
legacy x86-only driver ABI is retained.

Original Xenolith XDRV driver sources can be rebuilt as PIC x86-64 XDRV
modules if they do not require unavailable kernel services.

## Source layout

```text
ARCH/X64       interrupts, IDT, machine I/O
BOOT/UEFI      UEFI x64 BOOTX64.EFI → Xeno Long Mode
DRIVERS        block, PCI, PS/2, USB xHCI/MSC, NVMe
FS             FAT32 + VFS + RAMFS
HAL            serial, video, PIC, PIT, CMOS RTC
KERNEL         core, scheduler, ELF64 + XDRV loaders, TCP/DNS/HTTP/HTML net
LIB            string / printf
UI             console + shell
FONT           PSF font
TOOLS          FAT32/UEFI image builder + single smoke test
samples        simple x86-64 ELF64 program
```

## Provenance

Derived from `microXKE-QOSv2` in this workspace. Original research trees are
not part of this repository. See `samples/README.md` for the ELF64 sample ABI.
