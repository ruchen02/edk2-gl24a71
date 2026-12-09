#!/usr/bin/env python3
"""Merge lk2nd and a packaged UEFI boot image into one image for the boot partition.

GL24A71 / msm8909 uses lk2nd's partition split: the `boot` partition holds

    [0 .. 512 KiB)        lk2nd.img      (virtual partition "lk2nd")
    [512 KiB .. end)      actual boot image (virtual partition "boot")

so a single write at offset 0 of `boot` installs both stages at once. This
script builds that blob, checks both halves, and emits the Firehose rawprogram
XML that writes it.

The two inputs must already be Android boot images ("ANDROID!" header):
  * lk2nd - built by lk2nd itself (build-lk2nd-msmXXXX/lk2nd.img)
  * UEFI  - package the EDK2 FD first with scripts/gl24a71_v2_package.py;
            a raw *fd file is not a boot image and is rejected on purpose.

Example:
  python3 scripts/gl24a71_merge_lk2nd.py \
      --lk2nd workspace/lk2nd-msm8905.img \
      --uefi  workspace/gl24a71-uefi-v2.img \
      --out   workspace/gl24a71-lk2nd-uefi.img
"""

import argparse
import hashlib
import pathlib
import struct
import sys

LK2ND_SLOT = 512 * 1024          # lk2nd's virtual partition size, see lk2nd config.h
SECTOR = 512
ANDROID_MAGIC = b"ANDROID!"
BOOT_PART_START_SECTOR = 396384  # GL24A71 boot partition start (from the stock flash)


def read_boot_image(path, role):
    data = path.read_bytes()
    if len(data) < 0x800 or data[:8] != ANDROID_MAGIC:
        raise SystemExit(
            "%s (%s) is not an Android boot image (no 'ANDROID!' header).\n"
            "Package the EDK2 FD with scripts/gl24a71_v2_package.py first."
            % (role, path)
        )
    kernel_size, ramdisk_size, page_size = struct.unpack_from("<I", data, 8)[0], \
        struct.unpack_from("<I", data, 16)[0], struct.unpack_from("<I", data, 36)[0]
    if page_size == 0 or page_size > 0x10000:
        raise SystemExit("%s (%s) has an implausible page size %d" % (role, path, page_size))

    # where the loaded image actually ends: header + page-aligned kernel + ramdisk
    def pages(n):
        return ((n + page_size - 1) // page_size) * page_size

    content_end = page_size + pages(kernel_size) + pages(ramdisk_size)
    return {
        "data": data,
        "path": path,
        "role": role,
        "kernel_size": kernel_size,
        "ramdisk_size": ramdisk_size,
        "page_size": page_size,
        "content_end": content_end,
    }


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lk2nd", default="workspace/lk2nd-msm8905.img",
                    help="lk2nd boot image (default: workspace/lk2nd-msm8905.img)")
    ap.add_argument("--uefi", default="workspace/gl24a71-uefi-v2.img",
                    help="packaged UEFI boot image (default: workspace/gl24a71-uefi-v2.img)")
    ap.add_argument("--out", default="workspace/gl24a71-lk2nd-uefi.img",
                    help="merged output image")
    ap.add_argument("--xml", default=None,
                    help="rawprogram XML path (default: rawprogram0-<out stem>.xml next to --out)")
    ap.add_argument("--start-sector", type=int, default=BOOT_PART_START_SECTOR,
                    help="boot partition start sector (default: %d)" % BOOT_PART_START_SECTOR)
    ap.add_argument("--quiet", action="store_true", help="only print the result lines")
    args = ap.parse_args()

    lk_path = pathlib.Path(args.lk2nd).expanduser().resolve()
    ue_path = pathlib.Path(args.uefi).expanduser().resolve()
    out_path = pathlib.Path(args.out).expanduser().resolve()
    xml_path = pathlib.Path(args.xml).expanduser().resolve() if args.xml else \
        out_path.with_name("rawprogram0-%s.xml" % out_path.stem)

    for p in (lk_path, ue_path):
        if not p.is_file():
            raise SystemExit("missing input: %s" % p)
    if out_path in (lk_path, ue_path):
        raise SystemExit("refusing to overwrite an input file: %s" % out_path)

    lk = read_boot_image(lk_path, "lk2nd")
    ue = read_boot_image(ue_path, "UEFI")

    # lk2nd must fit inside its 512 KiB slot, otherwise it would run into the
    # second stage that this script is about to place behind it.
    if lk["content_end"] > LK2ND_SLOT:
        raise SystemExit(
            "lk2nd content (%d B) does not fit in its %d B slot"
            % (lk["content_end"], LK2ND_SLOT))

    stage1 = lk["data"].ljust(LK2ND_SLOT, b"\x00")
    blob = stage1 + ue["data"]
    if len(blob) % SECTOR:
        # keep the Firehose sector count exact
        blob = blob.ljust((len(blob) + SECTOR - 1) // SECTOR * SECTOR, b"\x00")

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(blob)

    # ---- verify what actually landed on disk ----
    check = out_path.read_bytes()
    lk_len = len(lk["data"])
    problems = []
    if len(check) != len(blob):
        problems.append("size mismatch after write")
    if check[:lk_len] != lk["data"]:
        problems.append("stage 1 (lk2nd) does not match its input")
    if check[lk_len:LK2ND_SLOT] != b"\x00" * (LK2ND_SLOT - lk_len):
        problems.append("pad area is not all zero")
    if check[LK2ND_SLOT:LK2ND_SLOT + len(ue["data"])] != ue["data"]:
        problems.append("stage 2 (UEFI) does not match its input")
    if len(check) % SECTOR:
        problems.append("output is not a whole number of sectors")
    if problems:
        out_path.unlink(missing_ok=True)
        raise SystemExit("verification failed: " + "; ".join(problems))

    sectors = len(check) // SECTOR
    digest = sha256(check)

    # ---- Firehose rawprogram entry ----
    xml_path.parent.mkdir(parents=True, exist_ok=True)
    xml_path.write_text(
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        "<data>\n"
        '  <program SECTOR_SIZE_IN_BYTES="%d" file_sector_offset="0" filename="%s"'
        ' label="boot" num_partition_sectors="%d" physical_partition_number="0"'
        ' start_sector="%d" />\n'
        "</data>\n" % (SECTOR, out_path.name, sectors, args.start_sector)
    )

    if not args.quiet:
        print("lk2nd  : %s (%d B, kernel %d, ramdisk %d, needs %d of %d)"
              % (lk_path, len(lk["data"]), lk["kernel_size"], lk["ramdisk_size"],
                 lk["content_end"], LK2ND_SLOT))
        print("uefi   : %s (%d B, kernel %d)" % (ue_path, len(ue["data"]), ue["kernel_size"]))
    print("merged : %s" % out_path)
    print("         %d B = %d sectors x %d" % (len(check), sectors, SECTOR))
    print("         lk2nd @ 0, uefi @ 0x%x (%d)" % (LK2ND_SLOT, LK2ND_SLOT))
    print("         sha256 %s" % digest)
    print("xml    : %s" % xml_path)
    print("         boot start_sector %d -> byte offset 0x%x"
          % (args.start_sector, args.start_sector * SECTOR))

    # minimum partition size, so the caller can check before flashing
    print("note   : boot partition must be at least %d B (%d sectors)"
          % (len(check), sectors))
    return 0


if __name__ == "__main__":
    sys.exit(main())
