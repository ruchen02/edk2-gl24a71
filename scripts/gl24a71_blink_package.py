#!/usr/bin/env python3
import pathlib
import struct
import subprocess
import sys

root = pathlib.Path(sys.argv[1]).resolve()
out = pathlib.Path(sys.argv[2]).resolve()
blink = pathlib.Path(sys.argv[3]).resolve()
qcdt = pathlib.Path(sys.argv[4]).resolve()

header = bytearray(0x40)
for offset in range(0, 0x20, 4):
    struct.pack_into("<I", header, offset, 0xE1A00000)
struct.pack_into("<I", header, 0x20, 0xEA000006)
struct.pack_into("<I", header, 0x24, 0x016F2818)
struct.pack_into("<I", header, 0x2C, len(header) + blink.stat().st_size)
kernel = bytes(header) + blink.read_bytes()

out.mkdir(parents=True, exist_ok=True)
(out / "gl24a71-blink-kernel").write_bytes(kernel)
subprocess.run([
    sys.executable,
    str(root / "scripts" / "mkbootimg"),
    f"--kernel={out / 'gl24a71-blink-kernel'}",
    f"--qcdt={qcdt}",
    f"--output={out / 'gl24a71-blink.img'}",
    "--pagesize=2048",
    "--cmdline=EDK2 entrypoint blink test",
    "--base=0x80000000",
    "--kernel_offset=0x00008000",
    "--ramdisk_offset=0x01000000",
    "--second_offset=0x00F00000",
    "--tags_offset=0x00000100",
], check=True)
