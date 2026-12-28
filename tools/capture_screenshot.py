#!/usr/bin/env python3
"""
Boot RexOS GUI kernel in QEMU (-vga std, 1280x800x32bpp), capture the live
desktop screenshot, then send a real PS/2 Tab key via QMP to open the
frosted-glass Start Menu and capture a second live screenshot!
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
        print("usage: capture_screenshot.py <kernel.elf> <desktop.png> [startmenu.png]", file=sys.stderr)
        sys.exit(2)

    kernel_elf = sys.argv[1]
    out_desk = sys.argv[2]
    out_start = sys.argv[3] if len(sys.argv) >= 4 else None

    with tempfile.TemporaryDirectory() as tmpdir:
        qmp_sock = os.path.join(tmpdir, "qmp.sock")
        ppm1 = os.path.join(tmpdir, "desk.ppm")
        ppm2 = os.path.join(tmpdir, "start.ppm")

        cmd = [
            "qemu-system-x86_64",
            "-machine", "q35",
            "-cpu", "max",
            "-m", "256M",
            "-vga", "std",
            "-display", "none",
            "-no-reboot",
            "-serial", "stdio",
            "-qmp", f"unix:{qmp_sock},server,nowait",
            "-kernel", kernel_elf,
        ]
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            ready = False
            deadline = time.time() + 25.0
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

            time.sleep(0.45)

            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.settimeout(10.0)
            s.connect(qmp_sock)
            f = s.makefile("rwb", buffering=0)
            _ = f.readline()  # greeting
            qmp_cmd(f, "qmp_capabilities")

            capture_png(f, ppm1, out_desk)

            if out_start:
                # Send real PS/2 Tab key to open the frosted-glass Start Menu!
                qmp_cmd(f, "send-key", {"keys": [{"type": "qcode", "data": "tab"}]})
                time.sleep(0.6)
                capture_png(f, ppm2, out_start)

            s.close()
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    main()
