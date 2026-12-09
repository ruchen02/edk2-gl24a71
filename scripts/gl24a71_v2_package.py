#!/usr/bin/env python3
import pathlib
import struct
import subprocess
import sys

ROOT = pathlib.Path(sys.argv[1]).resolve()
OUT = pathlib.Path(sys.argv[2]).resolve()
FD = pathlib.Path(sys.argv[3]).resolve()
BOOT_SHIM = pathlib.Path(sys.argv[4]).resolve()
QCDT = pathlib.Path(sys.argv[5]).resolve()

if not all(path.exists() for path in (FD, BOOT_SHIM, QCDT)):
    raise SystemExit("one or more packaging inputs are missing")

fd = FD.read_bytes()
shim = BOOT_SHIM.read_bytes()

#
# BootShim links the payload right after `_Payload`, but `objcopy -O binary`
# pads the last section, so the binary can be longer than the distance to that
# label. Appending the FD to the whole binary would shift it, and bootshim would
# then copy from the wrong address. Use the real `_Payload` offset instead.
#
payload_offset = len(shim)
shim_elf = BOOT_SHIM.with_suffix(".elf")
if shim_elf.exists():
    try:
        nm = subprocess.run(
            ["arm-linux-gnueabi-nm", str(shim_elf)],
            check=True, capture_output=True, text=True,
        ).stdout
        for line in nm.splitlines():
            parts = line.split()
            if len(parts) >= 3 and parts[2] == "_Payload":
                addr = int(parts[0], 16)
                # BootShim is linked at 0x80008000, but the ELF may be
                # zero-based; both forms give the distance from _start.
                if addr >= 0x80008000:
                    addr -= 0x80008000
                payload_offset = addr
                break
        else:
            raise SystemExit("could not find _Payload in BootShim.elf")
    except FileNotFoundError:
        pass

if payload_offset > len(shim):
    raise SystemExit("payload offset beyond end of BootShim.bin")
shim = shim[:payload_offset]

zimage = bytearray(0x40)
for offset in range(0, 0x20, 4):
    struct.pack_into("<I", zimage, offset, 0xE1A00000)

# Branch from 0x80008020 to the BootShim at 0x80008040.
struct.pack_into("<I", zimage, 0x20, 0xEA000006)
struct.pack_into("<I", zimage, 0x24, 0x016F2818)
struct.pack_into("<I", zimage, 0x28, 0)
payload_size = len(zimage) + len(shim) + len(fd)
struct.pack_into("<I", zimage, 0x2C, payload_size)
struct.pack_into("<I", zimage, 0x30, 0x04030201)
kernel = bytes(zimage) + shim + fd

OUT.mkdir(parents=True, exist_ok=True)
(OUT / "gl24a71-kernel-v2").write_bytes(kernel)

cmdline = (
    "console=ttyHSL0,115200,n8 androidboot.console=ttyHSL0 "
    "androidboot.hardware=qcom user_debug=31 msm_rtb.filter=0x3F "
    "ehci-hcd.park=3 androidboot.bootdevice=7824900.sdhci "
    "lpm_levels.sleep_disabled=1 earlyprintk"
)

subprocess.run(
    [
        sys.executable,
        str(ROOT / "scripts" / "mkbootimg"),
        f"--kernel={OUT / 'gl24a71-kernel-v2'}",
        f"--qcdt={QCDT}",
        f"--output={OUT / 'gl24a71-uefi-v2.img'}",
        "--pagesize=2048",
        f"--cmdline={cmdline}",
        "--base=0x80000000",
        "--kernel_offset=0x00008000",
        "--ramdisk_offset=0x01000000",
        "--second_offset=0x00F00000",
        "--tags_offset=0x00000100",
    ],
    check=True,
)
