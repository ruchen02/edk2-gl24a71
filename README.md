Attempt to create a minimal EDK2 for some MSM8909 devices

## Status
Boots to EFI shell, eMMC is working, the memory map is from WP target, ACPI from Lumia 650.

## Building
Tested on Ubuntu 22.04 and Ubuntu 24.04 (WSL2).

First, clone EDK2.

```
cd ..
git clone https://github.com/tianocore/edk2.git -b edk2-stable202405 --recursive
git clone https://github.com/tianocore/edk2-platforms.git
```

You should have all three directories side by side. If the EDK2 checkout and
build workspace live elsewhere, point the scripts at them:

```
EDK2_DIR=~/edk2 WORKSPACE=~/edk2-msm8905-build/workspace ./scripts/gl24a71.sh
```

Next, install dependencies:

20.04 or later:

```
sudo apt install build-essential uuid-dev iasl git nasm python3-distutils crossbuild-essential-armel
```

Also see [EDK2 website](https://github.com/tianocore/tianocore.github.io/wiki/Using-EDK-II-with-Native-GCC#Install_required_software_from_apt)

Then ./scripts/firstrun.sh

Finally, you can use one of the device scripts in the scripts folder to build your bootimg/thing.

Then fastboot boot uefi.img from lk2nd.

## GL24A71 (MSM8905) port notes

This tree carries a port for the **GL24A71** feature phone, also known as the
**UNNO F3** (MSM8905 / Snapdragon 210, 512 MiB RAM, PM8909, 240x320 SPI panel).

### Working

| Item | Notes |
| --- | --- |
| Serial console | `SerialTextOutDxe` drives the BLSP1 UART1 directly (TX/RX, ANSI cursor, line editing) |
| lk2nd display | `lk2nd` device tree now matches the stock panel name and uses the `ST7789V2_qvga_cmd` SPI table; the panel lights up |
| EDK2 QUP4 SPI panel | `MsmQupSpiLib` (ported from lk2nd `spi_qup.c`) drives the panel over the hardware QUP controller; full 153,600-byte frame in one block transfer |
| Storage | eMMC (slot 1) and the microSD card (slot 2, per-block reads) |
| SPMI/PMIC | `SpmiDxe` detects the v2 arbiter from the hardware version register; PMIC register access works |


### Panel variants — check the LCD FPC first

The QUP SPI driver only works with LCD panels manufactured by **Holitech**; the
manufacturer name is printed on the panel's FPC ribbon cable, so check it before
expecting QUP support.

On a Holitech panel both lk2nd and EDK2 can drive the display over the QUP
controller, which gives fast full-frame transfers. Panels from other
manufacturers can only be driven in bit-bang mode: the display still comes up
and remains usable, but frame updates are noticeably slower.

### Known issue: the platform freezes a fixed time after boot

The system stops roughly 10-12 seconds into EDK2 (Shell countdown freezes, all
timer callbacks stop). Evidence gathered so far:

- not an exception: the vector table is installed and the default handler prints,
  but nothing is printed;
- not a watchdog: APPS WDT `CTL` is 0, PMIC stage-2 watchdog reads 0, and lk2nd
  (which arms/feeds neither) survives indefinitely;
- not a driver: removing display, storage and the whole SoC driver group does not
  help;
- not a broken chainload path: `fastboot boot` reproduces it;
- **interrupt-related**: a busy loop with `ArmDisableInterrupts()` prints its full
  60-second heartbeat, while the same loop with interrupts enabled stops;
- reading or writing the GIC distributor after that point **hangs the AXI bus**
  (the device goes dark), so the GIC block appears to become inaccessible.


### Diagnostic switches

| PCD | Effect |
| --- | --- |
| `PcdSpiPanelTextOut` | use the SPI panel as the console |
| `PcdSerialConsoleTimers` | serial-console polling/heartbeat/reclaim timers |
| `PcdBusyHeartbeat` | colour-cycle heartbeat with timestamps |
| `PcdTimelineProbe` | 0.2 s boot timeline instead of 1 s |
| `PcdBootDelaySeconds` | shift the boot timeline by N seconds (control group) |
| `PcdNoIrqHeartbeat` | 60 s heartbeat with interrupts disabled |
| `PcdMaskSpis` | mask the GIC SPI banks |
| `PcdReassertClocks` | re-enable BLSP/UART clock branches on every heartbeat |
| `PcdPmicWdProbe` / `PcdMaskSpis` | PMIC/GIC register probing |

### Flashing

`scripts/gl24a71_merge_lk2nd.py` merges `lk2nd` (first 512 KiB of the `boot`
partition) with the UEFI boot image and emits the matching `rawprogram0-*.xml`
for QFIL/Firehose (`start_sector=396384`).

# Credits

- [sonic011gamer/edk2-msm8909](https://github.com/sonic011gamer/edk2-msm8909) — the
  MSM8909 EDK2 project this port is derived from: BootShim, the MSM8909Pkg
  platform code and the build scripts all originate there.

SimpleFbDxe screen driver is from imbushuo's [Lumia950XLPkg](https://github.com/WOA-Project/Lumia950XLPkg).
