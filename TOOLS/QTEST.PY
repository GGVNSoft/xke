#!/usr/bin/env python3
"""QEMU scenario tests for Xeno (run: python3 TOOLS/QTEST.PY [name ...]).

Boots XENO.IMG under OVMF with the devices each scenario needs, drives
the serial console and checks the log for the markers that prove the
stage works.  The scenarios cover the USB stack (four keyboards, a
mouse, mass storage, a hub, hotplug, two controllers), the filesystem,
the GRFX desktop (start, screenshot content, quit) and the ACPI
commands down to the S5 poweroff that must end QEMU with status 0.

Everything the run needs is created on the fly: the disk images are
copies of the built XENO.IMG, the USB stick is a fresh FAT32 volume.
Logs and screenshots land next to the images in the work directory
($XENO_TEST_TMP, default /tmp/opencode/run).
"""
import json
import os
import shutil
import socket
import subprocess
import sys
import time

XENO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMG_SRC = os.path.join(XENO, "XENO.IMG")
WORK = os.environ.get("XENO_TEST_TMP", "/tmp/opencode/run")
BIOS = "/usr/share/edk2/x64/OVMF.4m.fd"
USB_IMG = os.path.join(WORK, "usb.img")
BOOT_TIMEOUT = 90

FORBID = [b"=== EXCEPTION ===", b"Xeno: halted", b"Unknown command"]


class Fail(Exception):
    pass


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class Qmp:
    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), 5)
        self.s.settimeout(5)
        self.buf = b""
        self._read_obj()                       # greeting
        self.cmd("qmp_capabilities")

    def _read_obj(self):
        while True:
            i = self.buf.find(b"\n")
            if i >= 0:
                line, self.buf = self.buf[:i], self.buf[i + 1:]
                if line.strip():
                    return json.loads(line)
            d = self.s.recv(65536)
            if not d:
                raise Fail("qmp: connection closed")
            self.buf += d

    def cmd(self, name, **args):
        msg = {"execute": name}
        if args:
            msg["arguments"] = args
        self.s.sendall(json.dumps(msg).encode() + b"\n")
        while True:
            obj = self._read_obj()
            if "error" in obj:
                raise Fail("qmp %s: %s" % (name, obj["error"]))
            if "return" in obj:
                return obj["return"]


class Scenario:
    def __init__(self, name):
        self.name = name
        self.img = os.path.join(WORK, name + ".img")
        self.log = os.path.join(WORK, name + ".log")
        self.buf = b""
        self.s = None
        self.fail = None
        self.dump = None

    def connect_serial(self, port, deadline):
        while time.time() < deadline:
            try:
                self.s = socket.create_connection(("127.0.0.1", port), 2)
                self.s.settimeout(0.5)
                return True
            except OSError:
                time.sleep(0.2)
        return False

    def pump(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            try:
                d = self.s.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                break
            if not d:
                break
            self.buf += d
            if len(self.buf) > 1 << 20:
                self.buf = self.buf[-(1 << 19):]

    def wait_for(self, pat, timeout):
        end = time.time() + timeout
        while pat not in self.buf and time.time() < end:
            self.pump(min(0.5, max(0.05, end - time.time())))
        return pat in self.buf

    def need(self, pat, timeout=15):
        if not self.wait_for(pat, timeout):
            raise Fail("missing marker %r" % pat)

    def need_new(self, pat, pos, timeout=15):
        """Like need(), but only looks at output produced after `pos`."""
        end = time.time() + timeout
        while pat not in self.buf[pos:] and time.time() < end:
            self.pump(min(0.5, max(0.05, end - time.time())))
        if pat not in self.buf[pos:]:
            raise Fail("missing marker %r after hotplug" % pat)

    def forbid(self, pat):
        if pat in self.buf:
            raise Fail("forbidden marker %r" % pat)

    def send(self, text):
        self.s.sendall(text.encode())

    def count(self, pat):
        return self.buf.count(pat)


def make_usb_img():
    os.makedirs(WORK, exist_ok=True)
    if os.path.exists(USB_IMG):
        return
    subprocess.run(["qemu-img", "create", "-f", "raw", USB_IMG, "64M"],
                   check=True, capture_output=True)
    subprocess.run(["mkfs.vfat", USB_IMG], check=True, capture_output=True)
    hello = os.path.join(WORK, "hello.txt")
    with open(hello, "w") as f:
        f.write("hello from usb\n")
    subprocess.run(["mcopy", "-i", USB_IMG, hello, "::HELLO.TXT"],
                   check=True, capture_output=True)


# ---- scenario checks -------------------------------------------------------

def sc_kbd4(sc, qmp, proc):
    if sc.count(b" connected, speed=") < 4:
        raise Fail("only %d ports connected, want 4" % sc.count(b" connected, speed="))
    if sc.count(b"USB keyboard found") < 4:
        raise Fail("only %d keyboards found, want 4" % sc.count(b"USB keyboard found"))


def sc_mouse1(sc, qmp, proc):
    sc.need(b"USB mouse found")


def sc_msc1(sc, qmp, proc):
    sc.need(b"USB-MSC disk registered")
    sc.need(b": FAT32")


def sc_fs1(sc, qmp, proc):
    sc.need(b": FAT32")
    sc.send("ls /\n")
    sc.need(b"SYSX")


def sc_hub1(sc, qmp, proc):
    sc.need(b"hub: ")
    sc.need(b"USB keyboard found")        # behind the hub


def sc_hotplug1(sc, qmp, proc):
    sc.need(b"no USB keyboard")          # nothing attached yet
    pos = len(sc.buf)
    qmp.cmd("device_add", driver="usb-kbd", id="hotkbd")
    sc.need_new(b"connected late", pos, 20)
    sc.need_new(b"USB keyboard found", pos, 15)


def sc_multi1(sc, qmp, proc):
    if sc.count(b"max_ports =") < 2:
        raise Fail("only %d xHCI controllers reported" % sc.count(b"max_ports ="))
    sc.need(b"USB keyboard found")


def _ppm_colors(path):
    """Distinct colors in a QEMU screendump PPM, sampled every 17th pixel."""
    with open(path, "rb") as f:
        data = f.read()
    parts = data.split(b"\n", 3)
    if len(parts) < 4 or parts[0] != b"P6":
        raise Fail("bad ppm dump %s" % path)
    pix = parts[3]
    colors = set()
    for i in range(0, len(pix) - 2, 51):
        colors.add(pix[i:i + 3])
    return len(colors)


def sc_grfx1(sc, qmp, proc):
    before = os.path.join(WORK, "grfx1-before.ppm")
    after = os.path.join(WORK, "grfx1-after.ppm")
    qmp.cmd("screendump", filename=before)
    sc.send("grfx\n")
    time.sleep(4)
    sc.pump(1)
    sc.forbid(b"grfx: ")
    sc.forbid(b"Unknown command")
    qmp.cmd("screendump", filename=after)
    cb = _ppm_colors(before)
    ca = _ppm_colors(after)
    if ca < cb + 30:
        raise Fail("desktop adds no colors (%d -> %d)" % (cb, ca))


def sc_grfx2(sc, qmp, proc):
    sc.send("grfx\n")
    time.sleep(3)
    sc.pump(1)
    sc.forbid(b"grfx: ")
    esc = [{"type": "key", "data": {"down": True,
                                    "key": {"type": "qcode", "data": "esc"}}},
           {"type": "key", "data": {"down": False,
                                    "key": {"type": "qcode", "data": "esc"}}}]
    qmp.cmd("input-send-event", events=esc)
    time.sleep(2)
    sc.pump(1)
    sc.send("ls /\n")                    # the shell must be back
    sc.need(b"SYSX")


def sc_acpi1(sc, qmp, proc):
    sc.send("acpi\n")
    sc.need(b"pm1a_cnt= 0x")
    sc.need(b"s5 slp_typa")
    sc.send("battery\n")
    sc.need(b"battery: no PNP0C0A device")
    sc.send("poweroff\n")
    sc.need(b"powering off...")
    for _ in range(60):
        if proc.poll() is not None:
            break
        time.sleep(0.5)
    rc = proc.poll()
    if rc is None:
        raise Fail("still running after poweroff")
    if rc != 0:
        raise Fail("poweroff exit code %d" % rc)
    print("    run: exited %d" % rc)


XHCI = ["-device", "qemu-xhci"]

SCENARIOS = [
    ("kbd4", XHCI + ["-device", "usb-kbd"] * 4, sc_kbd4),
    ("mouse1", XHCI + ["-device", "usb-mouse"], sc_mouse1),
    ("msc1", XHCI + ["-drive", "if=none,id=usbdisk,format=raw,file=" + USB_IMG,
                     "-device", "usb-storage,drive=usbdisk"], sc_msc1),
    ("fs1", [], sc_fs1),
    ("hub1", XHCI + ["-device", "usb-hub", "-device", "usb-kbd,port=1.1"], sc_hub1),
    ("hotplug1", XHCI, sc_hotplug1),
    ("multi1", ["-device", "qemu-xhci,id=xhc0", "-device", "qemu-xhci,id=xhc1",
                "-device", "usb-kbd"], sc_multi1),
    ("grfx1", [], sc_grfx1),
    ("grfx2", [], sc_grfx2),
    ("acpi1", [], sc_acpi1),
]


def run(name, devices, check):
    sc = Scenario(name)
    shutil.copyfile(IMG_SRC, sc.img)
    sp, qp = free_port(), free_port()
    cmd = ["qemu-system-x86_64", "-bios", BIOS,
           "-drive", "format=raw,file=%s,if=ide,cache=writethrough" % sc.img,
           "-m", "256M", "-vga", "std", "-display", "none",
           "-serial", "tcp:127.0.0.1:%d,server=on,wait=off" % sp,
           "-qmp", "tcp:127.0.0.1:%d,server=on,wait=off" % qp,
           "-no-reboot", "-boot", "order=c",
           "-d", "int"] + devices        # fault EIP lands in the log
    with open(sc.log, "wb") as lf:
        proc = subprocess.Popen(cmd, stdout=lf, stderr=subprocess.STDOUT)
    qmp = None
    t0 = time.time()
    try:
        if not sc.connect_serial(sp, time.time() + 15):
            raise Fail("serial connect failed")
        try:
            qmp = Qmp(qp)
        except Exception as e:                  # noqa: BLE001
            print("    (qmp connect failed: %r)" % e, flush=True)
            qmp = None
        if not sc.wait_for(b"Xeno shell ready", BOOT_TIMEOUT):
            raise Fail("boot timeout, no 'Xeno shell ready'")
        for f in FORBID:
            sc.forbid(f)
        check(sc, qmp, proc)
    except Fail as e:
        sc.fail = str(e)
        rc = proc.poll()
        if rc is not None:
            sc.fail += " [qemu exited, code %s]" % rc
        if qmp is not None:
            dump = os.path.join(WORK, name + "-fail.ppm")
            try:
                qmp.cmd("screendump", filename=dump)
                sc.dump = dump
            except Exception as e2:              # noqa: BLE001
                print("    (screendump failed: %r)" % e2, flush=True)
    except Exception as e:                       # noqa: BLE001
        sc.fail = "harness error: %r" % e
    finally:
        if sc.s:
            try:
                sc.s.close()
            except OSError:
                pass
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(10)
            except subprocess.TimeoutExpired:
                proc.kill()
        if os.path.exists(sc.img):
            os.unlink(sc.img)
        with open(sc.log + ".serial", "wb") as f:
            f.write(sc.buf)
    sc.elapsed = time.time() - t0
    return sc


def main():
    only = sys.argv[1:] or None
    os.makedirs(WORK, exist_ok=True)
    if not os.path.exists(IMG_SRC):
        print("no XENO.IMG - run make first")
        return 2
    make_usb_img()
    results = []
    for name, devices, check in SCENARIOS:
        if only and name not in only:
            continue
        print("=== %s ===" % name, flush=True)
        sc = run(name, devices, check)
        status = "FAIL: " + sc.fail if sc.fail else "PASS"
        print("    %s (%.0fs)" % (status, sc.elapsed), flush=True)
        if sc.dump:
            print("    screen: %s" % sc.dump, flush=True)
        results.append((name, sc.fail))
    print("\n==== summary ====")
    bad = 0
    for name, fail in results:
        print("%-9s %s" % (name, "FAIL: " + fail if fail else "ok"))
        bad += bool(fail)
    print("%d/%d passed" % (len(results) - bad, len(results)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
