#!/usr/bin/env python3
"""
Boot RexOS v0.4.0 GUI kernel in QEMU (-smp 4, FAT32 disk, Intel E1000 NIC,
1280x800x32bpp Bochs VBE), capture the live desktop screenshot, then open
Start Menu + type live search query "term" + open Quick Settings flyout via
real PS/2 QMP key events and capture the second live UX screenshot!
"""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
from PIL import Image


def qmp_cmd(f, cmd, args=None):
    payload = {"execute": cmd}
    if args is not None:
        payload["arguments"] = args
    f.write((json.dumps(payload) + "\n").encode())
    while True:
        line = f.readline().decode("utf-8", errors="replace").strip()
        if not line:
            return {}
        obj = json.loads(line)
        if "return" in obj or "error" in obj:
            return obj


def send_qkey(f, qcode):
    qmp_cmd(f, "send-key", {"keys": [{"type": "qcode", "data": qcode}]})
    time.sleep(0.08)


def capture_png(f, ppm_path, out_png):
    if os.path.exists(ppm_path):
        os.remove(ppm_path)
    resp = qmp_cmd(f, "screendump", {"filename": ppm_path})
    if not os.path.exists(ppm_path) or os.path.getsize(ppm_path) == 0:
        print(f"ERROR: screendump failed. QMP resp: {resp}", file=sys.stderr)
        sys.exit(1)
    img = Image.open(ppm_path)
    w, h = img.size
    img.save(out_png, "PNG")
    colors = img.getcolors(maxcolors=300000)
    unique_colors = len(colors) if colors is not None else 300000
    print(f"[SCREENSHOT] Captured {out_png} ({w}x{h}, unique_colors={unique_colors})")
    if w != 1280 or h != 800 or unique_colors < 200:
        print(f"ERROR: Invalid screenshot ({w}x{h}, colors={unique_colors})", file=sys.stderr)
        sys.exit(1)


def main():
    if len(sys.argv) < 3:
        print("usage: capture_screenshot.py <kernel.elf> <desktop.png> [ux.png] [disk.img]", file=sys.stderr)
        sys.exit(2)

    kernel_elf = sys.argv[1]
    out_desk   = sys.argv[2]
    out_ux     = sys.argv[3] if len(sys.argv) >= 4 else None
    disk_img   = sys.argv[4] if len(sys.argv) >= 5 else None

    with tempfile.TemporaryDirectory() as tmpdir:
        qmp_sock = os.path.join(tmpdir, "qmp.sock")
        ppm1 = os.path.join(tmpdir, "desk.ppm")
        ppm2 = os.path.join(tmpdir, "ux.ppm")

        cmd = [
            "qemu-system-x86_64",
            "-machine", "pc",
            "-cpu", "max",
            "-smp", "4",
            "-m", "256M",
            "-vga", "std",
            "-display", "none",
            "-no-reboot",
            "-serial", "stdio",
            "-netdev", "user,id=n0",
            "-device", "e1000,netdev=n0",
            "-qmp", f"unix:{qmp_sock},server,nowait",
            "-kernel", kernel_elf,
        ]
        if disk_img and os.path.exists(disk_img):
            cmd.extend(["-drive", f"file={disk_img},format=raw,if=ide"])

        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            ready = False
            deadline = time.time() + 30.0
            serial_lines = []
            while time.time() < deadline:
                line = proc.stdout.readline()
                if not line:
                    if proc.poll() is not None:
                        break
                    time.sleep(0.05)
                    continue
                serial_lines.append(line.rstrip())
                if "[REXDE] READY" in line:
                    ready = True
                    break

            if not ready:
                print("ERROR: Did not see [REXDE] READY on serial:", file=sys.stderr)
                for l in serial_lines[-30:]:
                    print("  ", l, file=sys.stderr)
                sys.exit(1)

            time.sleep(0.55)

            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.settimeout(10.0)
            s.connect(qmp_sock)
            f = s.makefile("rwb", buffering=0)
            _ = f.readline()
            qmp_cmd(f, "qmp_capabilities")

            capture_png(f, ppm1, out_desk)

            if out_ux:
                # Open Start Menu (F2), type live search query "term", and open Quick Settings (F3)
                send_qkey(f, "f2")
                for ch in ["t", "e", "r", "m"]:
                    send_qkey(f, ch)
                send_qkey(f, "f3")
                time.sleep(0.55)
                capture_png(f, ppm2, out_ux)

            s.close()
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    main()
