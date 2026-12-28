#!/usr/bin/env python3
"""Boot RexOS GUI ELF in QEMU with -vga std, wait for [REXDE] READY, capture QMP screendump -> PNG."""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
from PIL import Image

def main():
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} <kernel.elf> <out.png>", file=sys.stderr)
        sys.exit(1)

    kernel_elf = sys.argv[1]
    out_png    = sys.argv[2]
    os.makedirs(os.path.dirname(os.path.abspath(out_png)), exist_ok=True)

    with tempfile.TemporaryDirectory() as td:
        qmp_sock = os.path.join(td, "qmp.sock")
        ppm_path = os.path.join(td, "screen.ppm")

        cmd = [
            "qemu-system-x86_64",
            "-machine", "q35",
            "-cpu", "max",
            "-m", "256M",
            "-vga", "std",
            "-display", "none",
            "-serial", "stdio",
            "-qmp", f"unix:{qmp_sock},server=on,wait=off",
            "-no-reboot",
            "-kernel", kernel_elf,
        ]
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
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
                print("ERROR: Did not see [REXDE] READY on serial. Output:", file=sys.stderr)
                for l in serial_lines[-30:]:
                    print("  ", l, file=sys.stderr)
                sys.exit(1)

            # Give QEMU display pipeline a short beat to flush LFB
            time.sleep(0.35)

            # Connect QMP socket and issue screendump
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.settimeout(10.0)
            s.connect(qmp_sock)
            f = s.makefile("rwb", buffering=0)
            greeting = f.readline()
            f.write((json.dumps({"execute": "qmp_capabilities"}) + "\n").encode())
            _ = f.readline()
            f.write((json.dumps({"execute": "screendump", "arguments": {"filename": ppm_path}}) + "\n").encode())
            resp = f.readline().decode("utf-8", errors="replace").strip()
            s.close()

            if not os.path.exists(ppm_path) or os.path.getsize(ppm_path) == 0:
                print(f"ERROR: screendump failed. QMP resp: {resp}", file=sys.stderr)
                sys.exit(1)

            img = Image.open(ppm_path)
            w, h = img.size
            img.save(out_png, "PNG")

            # Verify non-blank rich pixel variance
            colors = img.getcolors(maxcolors=200000)
            unique_colors = len(colors) if colors is not None else 200000
            print(f"[SCREENSHOT] Captured {out_png} ({w}x{h}, unique_colors={unique_colors})")
            if w != 1024 or h != 768 or unique_colors < 10:
                print(f"ERROR: Invalid screenshot dimensions ({w}x{h}) or low variance ({unique_colors})", file=sys.stderr)
                sys.exit(1)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()

if __name__ == "__main__":
    main()
