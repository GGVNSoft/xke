#!/usr/bin/env python3
"""Build XENO.IMG: MBR + FAT32 + UEFI/BOOTX64.EFI + XKERNEL.BIN + FASM.

Minimal image layout:
    /EFI/BOOT/BOOTX64.EFI
    /SYSX/XENO64/XKERNEL.BIN   the kernel the loader boots and repairs
    /SYSX/BIN/FASM.ELF      flat assembler (xeno64 port)
    /SYSX/BIN/*.INC         self-hosting includes (flat)
    /SYSX/BIN/FASM.ASM      flat source (backslashes stripped) for self-host
"""
from __future__ import annotations

import argparse
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

PART_START_LBA = 2048
DISK_SIZE_MB = 256
SECTOR = 512
PARTITION_TYPE_FAT32_LBA = 0x0C


def run(cmd: list[str]) -> None:
    print("$", " ".join(cmd))
    r = subprocess.run(cmd)
    if r.returncode != 0:
        print(f"command failed: {' '.join(cmd)}", file=sys.stderr)
        raise SystemExit(1)


def mmd_quiet(part_img, path):
    """mmd, silently ignore 'already exists' errors.

    -D s makes mtools skip the clash instead of prompting: on a tty
    'mmd' asks 'a)utorename ... q)uit' for an existing directory and
    loops on EOF, which would hang the build forever.
    """
    subprocess.run(["mmd", "-D", "s", "-i", str(part_img), "::" + path],
                   capture_output=True, stdin=subprocess.DEVNULL)

def make_mbr() -> bytearray:
    sector = bytearray(SECTOR)
    part_offset = 446
    part_size_lba = DISK_SIZE_MB * (1024 * 1024 // SECTOR) - PART_START_LBA
    p = bytearray(16)
    p[0] = 0x80
    p[1:4] = b"\xFE\xFF\xFF"
    p[4] = PARTITION_TYPE_FAT32_LBA
    p[5:8] = b"\xFE\xFF\xFF"
    p[8:12] = struct.pack("<I", PART_START_LBA)
    p[12:16] = struct.pack("<I", part_size_lba)
    sector[part_offset:part_offset + 16] = p
    sector[510:512] = b"\x55\xAA"
    return sector


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--efi", required=True, help="BOOTX64.EFI")
    ap.add_argument("--kernel", required=True, help="KERNEL.BIN")
    ap.add_argument("--fasm-elf", help="FASM.ELF (compiler binary)")
    ap.add_argument("--fasm-src", help="FASM source dir (has *.inc and xeno64/*)")
    ap.add_argument("--userlib", help="userspace libc.a")
    ap.add_argument("--usercrt1", help="crt1.o")
    ap.add_argument("--userlib-includes", nargs="*", default=[],
                    help="libc headers to install")
    ap.add_argument("--tcc-elf", help="TCC.ELF (compiler binary)")
    ap.add_argument("--tcc-libtcc1", help="LIBTCC1.A (runtime)")
    ap.add_argument("--tcc-selfhost", help="TCC source dir (self-hosting)")
    ap.add_argument("--xedit-elf", help="XEDIT.ELF (text editor binary)")
    ap.add_argument("--xfw-elf", help="XFW.ELF (file viewer binary)")
    ap.add_argument("--xcp-elf", help="XCP.ELF (calculator binary)")
    ap.add_argument("--settings-elf", help="SETTINGS.ELF (settings tool binary)")
    ap.add_argument("-o", "--output", required=True, help="XENO.IMG")
    ap.add_argument("--tls-ca", help="optional DER root CA file")
    ap.add_argument("--label", default="XENO")
    args = ap.parse_args()

    efi = Path(args.efi)
    kernel = Path(args.kernel)
    out = Path(args.output)
    if not efi.is_file():
        print(f"missing EFI: {efi}", file=sys.stderr); return 1
    if not kernel.is_file():
        print(f"missing kernel: {kernel}", file=sys.stderr); return 1
    for tool in ("mkfs.vfat", "mcopy", "mmd"):
        if shutil.which(tool) is None:
            print(f"{tool} not found (install mtools + dosfstools)", file=sys.stderr)
            return 1

    fasm_elf = Path(args.fasm_elf) if args.fasm_elf else None
    fasm_src = Path(args.fasm_src) if args.fasm_src else None
    if fasm_elf and not fasm_elf.is_file():
        print(f"missing FASM.ELF: {fasm_elf}", file=sys.stderr); return 1
    if fasm_src and not fasm_src.is_dir():
        print(f"missing FASM src: {fasm_src}", file=sys.stderr); return 1

    with tempfile.TemporaryDirectory(prefix="xeno-image-") as tmp_name:
        tmp = Path(tmp_name)
        part_img = tmp / "xeno-fat32.img"
        total = DISK_SIZE_MB * 1024 * 1024
        part_size = total - PART_START_LBA * SECTOR

        with part_img.open("wb") as f:
            f.truncate(part_size)

        run(["mkfs.vfat", "-F", "32", "-S", "512", "-n", args.label, str(part_img)])

        # UEFI + kernel — required
        run(["mmd", "-i", str(part_img), "::EFI"])
        run(["mmd", "-i", str(part_img), "::EFI/BOOT"])
        run(["mcopy", "-i", str(part_img), str(efi), "::EFI/BOOT/BOOTX64.EFI"])
        # the kernel lives under /SYSX/XENO64; the loader repairs exactly
        # this path, so the directory has to exist even without --fasm-*
        run(["mmd", "-i", str(part_img), "::SYSX"])
        run(["mmd", "-i", str(part_img), "::SYSX/XENO64"])
        run(["mcopy", "-i", str(part_img), str(kernel), "::SYSX/XENO64/XKERNEL.BIN"])

        # boot screen pictures, read by the loader
        run(["mmd", "-i", str(part_img), "::INBV"])
        for pic in sorted(Path("BOOT/INBV").glob("xenolith_*.bmp")):
            run(["mcopy", "-i", str(part_img), str(pic), f"::INBV/{pic.name}"])

        # FASM: /SYSX/BIN/ — compiler + self-hosting sources
        if fasm_elf or fasm_src:
            mmd_quiet(part_img, "SYSX")
            mmd_quiet(part_img, "SYSX/BIN")

        if fasm_elf:
            run(["mcopy", "-i", str(part_img), str(fasm_elf), "::SYSX/BIN/FASM.ELF"])

        if fasm_src:
            copied = 0
            # 14 common includes (version.inc, errors.inc, ...)
            for inc in sorted(fasm_src.glob("*.inc")):
                run(["mcopy", "-i", str(part_img), str(inc),
                     f"::SYSX/BIN/{inc.name.upper()}"])
                copied += 1
            # system.inc + modes.inc (from xeno64/)
            for inc in sorted((fasm_src / "xeno64").glob("*.inc")):
                run(["mcopy", "-i", str(part_img), str(inc),
                     f"::SYSX/BIN/{inc.name.upper()}"])
                copied += 1
            print(f"FASM: {copied} include files")

            # FASM.ASM — flat copy (..\ stripped, so includes resolve flat)
            fasm_asm = fasm_src / "xeno64" / "fasm.asm"
            if fasm_asm.is_file():
                flat = tmp / "FASM.ASM"
                content = fasm_asm.read_bytes().replace(b"..\\", b"")
                flat.write_bytes(content)
                run(["mcopy", "-i", str(part_img), str(flat),
                     "::SYSX/BIN/FASM.ASM"])
                print(f"FASM: FASM.ASM flat ({len(content)} bytes)")

        # Userspace libc: /SYSX/LIB/TCC/
        userlib = Path(args.userlib) if args.userlib else None
        usercrt1 = Path(args.usercrt1) if args.usercrt1 else None
        userincs = [Path(p) for p in args.userlib_includes] if args.userlib_includes else []

        if userlib or usercrt1 or userincs:
            run(["mmd", "-i", str(part_img), "::SYSX/LIB"])
            run(["mmd", "-i", str(part_img), "::SYSX/LIB/TCC"])
            run(["mmd", "-i", str(part_img), "::SYSX/LIB/TCC/INCLUDE"])

        if userlib:
            run(["mcopy", "-i", str(part_img), str(userlib),
                 "::SYSX/LIB/TCC/LIBC.A"])
            print(f"libc.a: {userlib.stat().st_size} bytes")
        if usercrt1:
            run(["mcopy", "-i", str(part_img), str(usercrt1),
                 "::SYSX/LIB/TCC/CRT1.O"])
            print(f"crt1.o: {usercrt1.stat().st_size} bytes")
        # Ensure INCLUDE/SYS exists if any header lives under sys/
        has_sys = any('sys/' in str(h).replace('\\', '/').lower()
                      or h.parent.name == 'sys'
                      for h in userincs)
        if has_sys:
            run(["mmd", "-i", str(part_img), "::SYSX/LIB/TCC/INCLUDE/SYS"])
            print("INCLUDE/SYS created")

        for h in userincs:
            if not h.is_file():
                continue
            is_sys = ('sys/' in str(h).replace('\\', '/').lower()
                      or h.parent.name == 'sys')
            if is_sys:
                dst = f"::SYSX/LIB/TCC/INCLUDE/SYS/{h.name.upper()}"
            else:
                dst = f"::SYSX/LIB/TCC/INCLUDE/{h.name.lower()}"
            run(["mcopy", "-i", str(part_img), str(h), dst])
        if userincs:
            print(f"libc includes: {len(userincs)} headers")

        # TCC: /SYSX/BIN/TCC.ELF + /SYSX/LIB/TCC/LIBTCC1.A
        # NOTE: SYSX, SYSX/BIN, SYSX/LIB, SYSX/LIB/TCC already created by
        # the FASM and userlib blocks above — no mmd needed here.
        tcc_elf = Path(args.tcc_elf) if args.tcc_elf else None
        tcc_libtcc1 = Path(args.tcc_libtcc1) if args.tcc_libtcc1 else None
        if tcc_elf and tcc_elf.is_file():
            run(["mcopy", "-i", str(part_img), str(tcc_elf),
                 "::SYSX/BIN/TCC.ELF"])
            print(f"TCC.ELF: {tcc_elf.stat().st_size} bytes")
        if tcc_libtcc1 and tcc_libtcc1.is_file():
            run(["mcopy", "-i", str(part_img), str(tcc_libtcc1),
                 "::SYSX/LIB/TCC/LIBTCC1.A"])
            print(f"LIBTCC1.A: {tcc_libtcc1.stat().st_size} bytes")

        # crti.o / crtn.o — empty .init/.fini stubs for TCC linker
        tcc_lib_dir = Path("KERNEL/XPROGS/TCC/lib/build")
        for name in ("crti.o", "crtn.o"):
            f = tcc_lib_dir / name
            if f.is_file():
                run(["mcopy", "-i", str(part_img), str(f),
                     f"::SYSX/LIB/TCC/{name.upper()}"])
                print(f"{name}: {f.stat().st_size} bytes")

        # HELLO.C — sample C source for TCC test
        hello_c = Path("samples/HELLO_TCC.C")
        if hello_c.is_file():
            run(["mcopy", "-i", str(part_img), str(hello_c), "::HELLO.C"])
            print(f"HELLO.C: {hello_c.stat().st_size} bytes")

        # TCC selfhost sources: /SYSX/TCCSRC/
        tcc_selfhost = Path(args.tcc_selfhost) if args.tcc_selfhost else None
        if tcc_selfhost and tcc_selfhost.is_dir():
            run(["mmd", "-i", str(part_img), "::SYSX/TCCSRC"])
            copied_sh = 0
            for f in sorted(tcc_selfhost.glob("*")):
                if f.is_file():
                    run(["mcopy", "-i", str(part_img), str(f),
                         f"::SYSX/TCCSRC/{f.name.upper()}"])
                    copied_sh += 1
            print(f"TCCSRC: {copied_sh} files")

        xedit_elf = Path(args.xedit_elf) if args.xedit_elf else None
        if xedit_elf and xedit_elf.is_file():
            run(["mcopy", "-i", str(part_img), str(xedit_elf),
                 "::SYSX/BIN/XEDIT.ELF"])
            print(f"XEDIT.ELF: {xedit_elf.stat().st_size} bytes")

        xfw_elf = Path(args.xfw_elf) if args.xfw_elf else None
        if xfw_elf and xfw_elf.is_file():
            run(["mcopy", "-i", str(part_img), str(xfw_elf),
                 "::SYSX/BIN/XFW.ELF"])
            print(f"XFW.ELF: {xfw_elf.stat().st_size} bytes")

        xcp_elf = Path(args.xcp_elf) if args.xcp_elf else None
        if xcp_elf and xcp_elf.is_file():
            run(["mcopy", "-i", str(part_img), str(xcp_elf),
                 "::SYSX/BIN/XCP.ELF"])
            print(f"XCP.ELF: {xcp_elf.stat().st_size} bytes")

        settings_elf = Path(args.settings_elf) if args.settings_elf else None
        if settings_elf and settings_elf.is_file():
            run(["mcopy", "-i", str(part_img), str(settings_elf),
                 "::SYSX/BIN/SETTINGS.ELF"])
            print(f"SETTINGS.ELF: {settings_elf.stat().st_size} bytes")

        if args.tls_ca:
            ca_p = Path(args.tls_ca)
            if ca_p.is_file():
                mmd_quiet(part_img, "SYSX/ETC")
                run(["mcopy", "-i", str(part_img), str(ca_p), "::SYSX/ETC/CA.DER"])

        # GRFX: icons of both styles, xenolith marks and wallpapers
        media = Path("MEDIA")
        for d in ("SYSX/MEDIA", "SYSX/MEDIA/ICONS", "SYSX/MEDIA/WALLP"):
            mmd_quiet(part_img, d)
        for src, dst in (("ICONS/1995", "ICONS/1995"), ("ICONS/2009", "ICONS/2009"),
                         ("ICONS/xenomarks", "ICONS/XENO"), ("WALLP", "WALLP")):
            mmd_quiet(part_img, f"SYSX/MEDIA/{dst}")
            for pic in sorted((media / src).glob("*.qoi")):
                run(["mcopy", "-i", str(part_img), str(pic),
                     f"::SYSX/MEDIA/{dst}/{pic.name}"])

        # Console fonts — /SYSX/FONT/ — for future dynamic loading.
        # These are copies of FONT/*.psf (registry has 5 embedded in
        # KERNEL.BIN; the full set is here so `font load <path>` can be
        # added later without touching image layout).
        fonts_dir = Path("FONT")
        if fonts_dir.is_dir():
            mmd_quiet(part_img, "SYSX/FONT")
            n_psf = 0
            for psf in sorted(fonts_dir.glob("*.psf")):
                run(["mcopy", "-i", str(part_img), str(psf),
                     f"::SYSX/FONT/{psf.name}"])
                n_psf += 1
            print(f"FONT: {n_psf} psf files -> /SYSX/FONT/")

        # Assemble final image
        with out.open("wb") as f:
            f.write(make_mbr())
            f.seek(PART_START_LBA * SECTOR)
            with part_img.open("rb") as p:
                shutil.copyfileobj(p, f)
            f.truncate(total)

    sz = out.stat().st_size
    print(f"wrote {out} ({sz} bytes, {sz // 1024 // 1024} MiB)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
