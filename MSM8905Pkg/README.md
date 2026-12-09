# MSM8905Pkg framework

This package is a separate MSM8905-oriented framework cloned from the
repository's MSM8909 package. It preserves the existing EDK2 drivers and
build layout so that SoC-specific work can be done incrementally.

The copied register definitions are only a starting point. Before booting on
hardware, replace and verify the platform data for the target device:

- `Include/Platform/iomap.h`
- `Include/Platform/irqs.h`
- `Include/Platform/clock.h`
- `Library/QcomPlatformClockInitLib/msm8905-clock.c`
- `Include/Configuration/DeviceMemoryMap.h`
- the PCD values in `Devices/template.dsc`
- the device tree and ACPI tables

`Devices/gl24a71.dsc` contains the confirmed dual-core, 512 MiB, 240 x 320
candidate values extracted from the target's stock boot image. See
`PORTING-EVIDENCE.md` for the evidence and unresolved work.

`Devices/gl24a71.dtb` is the stock GL24A71 MP device tree extracted from the
target (a copy of `device_specific/gl24a71-mp.dtb`), not a mainline device
tree. It identifies as `MSM8905-PM8909 512MB MTP GL24A71 MP` (`msm-id 0x14b`,
board `0x00300008`/`0x00000100`).

`Devices/template.dsc` is intentionally a placeholder. It must not be used
for destructive flashing or hardware boot testing until the target's DDR,
PMIC, GPIO, clock, SDCC and framebuffer values have been confirmed.
## Display

GL24A71 drives a **240 x 320 RGB565 SPI panel (ST7789-family controller)**,
not a DSI panel and not an MDP scanout path. The display stack is therefore:

- `Drivers/SimpleFbDxe/SpiPanel.c` - bit-bang SPI link (CLK GPIO19,
  MOSI GPIO16, CS GPIO18, DC GPIO110). Sends the vendor init sequence captured
  from the stock bootloader, then whole 153,600-byte frames. A frame must hold
  CS low for 20 ms after the last data byte before releasing it.
- `Drivers/SimpleFbDxe/SimpleFbDxe.c` - GOP over a RAM framebuffer plus a
  500 ms auto-flush timer; GOP BLTs only mark the buffer dirty.
- `Drivers/SimpleFbDxe/SpiTextOut.c` - self-contained
  `EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL` (40 x 22 characters of 6 x 14 cells, font
  from `Resources/font5x12.h`). It takes over `gST->ConOut` and reclaims it
  from ConSplitter in the timer callback.

GraphicsConsoleDxe is deliberately not connected: controller connect hangs on
this platform.
