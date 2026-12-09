#!/bin/bash
# Build the lk2nd + UEFI merged boot-partition image and its Firehose XML.
#
# Layout written to `boot` at offset 0 (see lk2nd LK2ND_PARTITION_SIZE):
#   [0 .. 512 KiB)      lk2nd.img
#   [512 KiB .. end)    packaged UEFI boot image
#
# Overrides (all optional):
#   LK2ND=...  UEFI=...  OUT=...  XML=...  START_SECTOR=...
#
# Defaults match how this tree is laid out on the WSL build host.
set -e

cd "$(dirname "$0")/.." || exit 1

exec python3 scripts/gl24a71_merge_lk2nd.py \
  --lk2nd "${LK2ND:-$PWD/workspace/lk2nd-msm8905.img}" \
  --uefi  "${UEFI:-$PWD/workspace/gl24a71-uefi-v2.img}" \
  --out   "${OUT:-$PWD/workspace/gl24a71-lk2nd-uefi.img}" \
  ${XML:+--xml "$XML"} \
  ${START_SECTOR:+--start-sector "$START_SECTOR"} \
  "$@"
