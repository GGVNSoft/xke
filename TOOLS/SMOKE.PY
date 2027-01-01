#!/usr/bin/env python3
"""Single QEMU smoke test for Xeno: clean boot + append + readback + no halt."""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import pexpect

ROOT = Path(__file__).resolve().parent.parent
IMAGE = ROOT / "XENO.IMG"
OVMF = os.environ.get("OVMF", "/usr/share/edk2/x64/OVMF.4m.fd")
PARTITION_OFFSET = 2048 * 512


def main() -> int:
    if not IMAGE.exists():
        print("smoke: XENO.IMG not found", file=sys.stderr)
        return 2

    with tempfile.TemporaryDirectory(prefix="xeno-smoke-") as tmp_name:
        tmp = Path(tmp_name)
        test_img = tmp / "XENO.IMG"
        output_file = tmp / "output.txt"
        shutil.copy2(IMAGE, test_img)

        child = pexpect.spawn(
            "qemu-system-x86_64",
            [
                "-bios", OVMF,
                "-drive", f"format=raw,file={test_img},if=ide,cache=writethrough",
                "-m", "256M",
                "-vga", "std",
                "-display", "none",
                "-serial", "stdio",
                "-monitor", "none",
                "-no-reboot",
                "-boot", "order=c",
            ],
            encoding="utf-8",
            codec_errors="replace",
            timeout=30,
        )
        transcript: list[str] = []
        try:
            child.expect("Xeno shell ready")
            transcript.append(child.before)
            child.send("append /smoke.txt one\r")
            time.sleep(0.3)
            child.send("append /smoke.txt two\r")
            time.sleep(0.3)
            child.send("cat /smoke.txt\r")
            time.sleep(0.5)
            transcript.append(child.before)
        except Exception as exc:
            print((child.before or "")[-12000:], file=sys.stderr)
            print(f"smoke FAIL: {exc}", file=sys.stderr)
            child.close(force=True)
            return 1
        finally:
            child.close(force=True)

        combined = "".join(transcript)
        if "EXCEPTION" in combined or "Xeno: halted" in combined:
            print(combined[-12000:], file=sys.stderr)
            print("smoke FAIL: kernel exception / halt", file=sys.stderr)
            return 1

        copy = subprocess.run(
            [
                "mcopy", "-o", "-i", f"{test_img}@@{PARTITION_OFFSET}",
                "::smoke.txt", str(output_file),
            ],
            check=False,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        if copy.returncode != 0:
            print(copy.stderr.decode("utf-8", "replace"), file=sys.stderr)
            print(combined[-12000:], file=sys.stderr)
            print("smoke FAIL: smoke.txt not found on FAT32", file=sys.stderr)
            return 1

        content = output_file.read_bytes()
        if content != b"onetwo":
            print(f"smoke FAIL: expected b'onetwo', got {content!r}", file=sys.stderr)
            print(combined[-12000:], file=sys.stderr)
            return 1

    print("smoke OK: clean boot + append + readback + no exception")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
