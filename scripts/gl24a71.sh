#!/bin/bash
set -e

cd "$(dirname "$0")/.."
. ./scripts/build_common.sh

GCC5_ARM_PREFIX=arm-linux-gnueabi- build \
  -j"$(nproc)" -s -n 0 -a ARM -b DEBUG -t GCC5 \
  -p MSM8905Pkg/Devices/gl24a71.dsc

make -C BootShim UEFI_BASE=0x80200000 UEFI_SIZE=0x00100000
python3 scripts/gl24a71_v2_package.py \
  "$PWD" \
  "$WORKSPACE" \
  "$WORKSPACE/Build/MSM8905Pkg/DEBUG_GCC5/FV/MSM8905PKG_UEFI.fd" \
  BootShim/BootShim.bin \
  "$WORKSPACE/original-qcdt.bin"

echo "Firmware: $WORKSPACE/gl24a71-uefi-v2.img"
