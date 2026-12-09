# MSM8905 GL24A71 evidence

## Confirmed firmware evidence

The following values were read from the target's eMMC through Firehose and
extracted from the stock Android boot image:

| Item | Confirmed value |
| --- | --- |
| SoC ID | `0x14b` |
| CPU | Two ARM Cortex-A7 cores |
| PMIC | PM8909 |
| DDR | 512 MiB, base `0x80000000` |
| GCC | `0x01800000`, compatible with `qcom,gcc-8909` |
| GIC | distributor `0x0b000000`, CPU interface `0x0b002000` |
| QTimer frame | `0x0b021000` |
| TLMM | `0x01000000`, size `0x00300000` |
| SPMI PMIC arbiter | `0x0200f000`; controller regions start at `0x02000000` |
| eMMC SDHC1 | `0x07824000` controller, `0x07824900` host |
| SDHC2 | `0x07864000` controller, `0x07864900` host |
| UART 0 | `0x078af000` |
| UART 1 | `0x078b0000` |
| MDP3 | `0x01a00000` |
| Panel link | 4-wire SPI, ST7789-family controller (`spi@78b9000`, BLSP1 QUP4/5) |
| Panel geometry | 240 x 320, RGB565 (16 bpp), 30 fps |
| Panel control pads | DC GPIO110, reset GPIO25, TE GPIO24, backlight GPIO1 |
| SPI pads | CLK GPIO19, MOSI GPIO16, MISO GPIO17, CS GPIO18 |

The stock DTBs contain these MSM8905 board candidates:

- board `0x00300008`, revision `0x00000100`: GL24A71 MP
- board `0x00300008`, revision `0x00000101`: GL24A71 EVT
- board `0x00310008`, revision `0x00000100`: GL24A71-O
- board `0x00320008`, revision `0x00000100`: GL24A71 UN

The exact active board ID was not present in the extracted `devinfo`
partition, so the final DT variant still needs to be selected from live
SMEM/LK output.

## Device tree

The firmware embeds the stock GL24A71 MP device tree as
`MSM8905Pkg/Devices/gl24a71.dtb`. It is a byte-for-byte copy of
`device_specific/gl24a71-mp.dtb`, which was extracted from the target's stock
boot image. Its identity was verified against the hardware evidence:

```text
model      "Qualcomm Technologies, Inc. MSM8905-PM8909 512MB MTP GL24A71 MP"
msm-id     0x14b
board-id   0x00300008 / 0x00000100
cpus       two arm,cortex-a7
```

`FdtDxe` publishes this DTB unchanged through the UEFI FDT configuration
table. An earlier placeholder DTB (a mainline Samsung Galaxy E5 / MSM8916
tree) was removed because it described the wrong SoC and board.

The stock DTB is a downstream (vendor-format) device tree. Booting a mainline
Linux kernel still requires a mainline MSM8905/GL24A71 DTS; that is separate
follow-up work.

## Known reserved regions

The 512 MiB DT profile reserves:

```text
0x86c00000 + 0x00c00000  continuous splash
0x87c00000 + 0x00400000  external image (includes SMEM at 0x87d00000)
0x88000000 + 0x04900000  modem/ADSP
0x8c900000 + 0x00500000  peripheral
```

`Include/Configuration/DeviceMemoryMap.h` was replaced with the matching
512 MiB map and now covers `0x80000000` to `0xa0000000`; the previous 1 GiB
map that reached `0xc0000000` is gone.

## Display bring-up result

The stock bootloader reports a DSI panel on the kernel command line
(`mdss_mdp3.panel=1:dsi:0:qcom,mdss_dsi_ili9488_hvga_video:1:none`), but the
board is actually wired to an **SPI** panel. A logic-analyser capture of the
stock boot showed a single 4-wire SPI link with no DSI clock/data lanes, and
the frame window commands address 0..239 x 0..319.

The vendor init sequence was recovered by decoding that capture (CLK, MOSI and
DC channels), and it is what `SpiPanel.c` replays. It is **not** the sequence in
`lk2nd/dev/gcdb/display/include/panel_st7789v2_*_spi_cmd.h`:

```text
FE
EF
36 -> 48
3A -> 05
A4 -> 44 44
A5 -> 42 42
AA -> 88 88
E8 -> 11 0B
E3 -> 01 10
FF -> 61
AC -> 00
AE -> 2B
AD -> 33
AF -> 55
A6 -> 2A 2A
A7 -> 2B 2B
A8 -> 18 18
A9 -> 2A 2A
2A -> 00 00 00 EF    (CASET 0..239)
2B -> 00 00 01 3F    (RASET 0..319)
2C                   (RAMWR, pixel data follows)
```

Two timing rules are required and were both found by experiment:

1. **Hold CS low for 20 ms after the last pixel byte** before releasing it.
   Without this the controller silently drops the frame and the panel keeps
   showing its previous content.
2. The panel needs the init sequence replayed before a frame whose previous
   transfer is more than ~10 s old (`SpiPanel.c` resync gate).

`EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL` is provided by `SpiTextOut.c`. ConSplitterDxe
replaces `gST->ConOut` after the driver installs its own instance, so the
500 ms auto-flush callback reclaims it. The UEFI Shell then renders over the
bit-bang link.

### Open issues

1. `GraphicsConsoleDxe` hangs when its controller is connected on this
   platform, so the GOP is never bound to it; the self-drawn text output above
   is used instead.
2. Panel ID (`0x04`) cannot be read back: every read returns either 0x00 (QUP)
   or 0xFF (bit-bang with pull-up), i.e. the module never drives MISO. Panel
   identification therefore relies on the captured init sequence.
3. Full-frame refresh costs ~1 s (153,600 B at the ~2 MHz the bit-bang link
   reaches in a DEBUG build). Dirty-rectangle transfers would cut this to
   tens of milliseconds but are not implemented.
4. The device sometimes resets about 11 s after power-on with no UEFI-visible
   cause; the APPS watchdog is already disabled (`CTL = 0`) and the reset also
   happens during a pure delay loop with no SPI activity, so it is not tied to
   the display driver.

## Remaining hardware work

1. Boot a mainline kernel: the embedded DTB is the vendor GL24A71 description;
   a mainline MSM8905 DTS is still needed.
2. Replace the inherited MSM8909 ACPI tables. `DSDT.aml` still reports OEM
   table ID `MSM8909`; it is a placeholder, not target evidence.
3. Add an MSM8905 PM8909 implementation; the inherited PM8x41 naming must
   not be treated as compatibility evidence.
4. Confirm the active board ID if other GL24A71 variants (EVT/GL24A71-O/UN)
   are to be supported; the embedded DTB covers board `0x00300008` revision
   `0x00000100` (MP).

The GL24A71 memory map, dual-core configuration and 0x0b021000 QTimer are
wired into `Devices/gl24a71.dsc`. The package builds, packages as an Android
boot image, and brings up the SPI panel plus a UEFI Shell console. The
embedded device tree is the stock GL24A71 MP DTB.

