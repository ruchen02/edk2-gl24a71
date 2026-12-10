
## RESOLVED (2026-12-10): architecture timer interrupt storm

The freeze was an interrupt storm, not a dead CPU or a broken GIC.

`TimerDxe` registers every architecture timer PPI it is given:
`PcdArmArchTimerIntrNum`, `PcdArmArchTimerVirtIntrNum`,
`PcdArmArchTimerSecIntrNum` and `PcdArmArchTimerHypIntrNum`. Its handler only
clears the **physical** timer (`CNTP`). This SoC raises the timer on PPI 19, so
enabling the virtual (19) and secure (29) PPIs created interrupts that were
never deactivated.

Per-ID IRQ accounting in `GicV2IrqInterruptHandler` showed the storm directly:

```
[irq] first id=19 total=0
[irq] first id=29 total=1
[irq] n=50944 last=19 cnt_last=38344      <- ~5 kHz before the freeze
```

Fix:

- `gArmTokenSpaceGuid.PcdArmArchTimerIntrNum|0x13` (PPI 19),
- `PcdArmArchTimerVirtIntrNum|0`, `PcdArmArchTimerSecIntrNum|0`,
  `PcdArmArchTimerHypIntrNum|0`,
- `ArmPkg/Drivers/TimerDxe/TimerDxe.c`: skip registration when the PCD is 0
  (`patches/edk2-timer-dxe-optional-ppi.patch`).

After the fix only interrupt 19 is registered, the Shell countdown runs 5 to 1
and the `Shell>` prompt stays alive.

### Why the earlier evidence was consistent

- the interrupt-free 60-second heartbeat survived because no timer interrupt was
  taken at all;
- masking the GIC or touching it looked like a bus hang because the CPU was
  already pinned in the handler at TPL_HIGH;
- removing drivers changed nothing because `TimerDxe` (EDK2 core) was the source.

# GL24A71 halt investigation — state as of 2026-12-09

## Symptom

EDK2 stops dead a fixed time after it starts. Shell countdown freezes at
"Press ESC in 2 seconds", all timer callbacks stop, screen stops updating
(in the bit-bang era the panel froze together with the UART, so the CPU core
really stops — it is not a dead console).

lk2nd itself survives >60 s (verified with the lk2nd-only image, EDK2 region
zeroed, `fastboot devices` still answering after 60 s).

## Evidence collected

| Test | Result |
| --- | --- |
| ARM exception vectors (VBAR) | `0x9FF635C0`, installed; DxeCore's DefaultExceptionHandlerLib linked — **no exception output ever** → not an exception |
| APPS watchdog `0x0B017000` polled every second | `ctl=0 sts=0 rst=0 bark=0xFFFFF bite=0`, **never changes** → not the APPS WDT |
| PMIC watchdog clear called from `BeforeConsole` | hung (SPMI not usable that early); reverted |
| Remove display driver (`SimpleFbDxe`) | still freezes |
| Remove serial-console timers (`PcdSerialConsoleTimers=FALSE`) | still freezes |
| Remove storage driver (`SdhciMMCHS`) | still freezes |
| Remove SOC group (GpioTlmm/Spmi/Pm8x41/Keypad/Clock/Bam/Fdt) | still freezes |
| Storage power IRQ removed from GIC | worse (init hangs), reverted |
| Interrupt-free busy loop (no timer events) | 4–8 dots then dead → not an interrupt problem |
| Colour cycle on panel via QUP + serial dots | screen and serial die together → CPU core stops |
| 6 s delay inserted in the display driver (control group) | death did **not** shift → the countdown is not "N seconds after EDK2 reaches that point" |

## Timing (arch timer = 19.2 MHz)

| Build | `cnt0` at display-driver start | death `cnt` |
| --- | --- | --- |
| baseline (delay 0) | 111,842,603 ≈ 5.83 s | 203,890,442 ≈ 10.62 s |
| delay 6 s | 111,555,413 ≈ 5.81 s | 188,417,185 ≈ 9.81 s (died during `[delay] t=4`) |

Death lands at **≈10 s of the counter** in both builds, with ~0.8 s jitter.
Because lk2nd survives, the counter is effectively re-referenced when EDK2
starts, so the killer is armed at EDK2 startup and fires ~10 s later no matter
what EDK2 does in between.

## Leading hypothesis

A watchdog / keep-alive that must be serviced periodically and that lk2nd
services (or never arms). Not the APPS WDT. The prime candidate is the PMIC
stage-2 watchdog: lk2nd calls `pm8x41_clear_pmic_watchdog()` in its
`target_init`, and EDK2 implements the same function in `Pm8x41Dxe` but **never
calls it**.

## Next experiments (in order)

1. `MsmKeepAliveDxe`: 1 s timer, Depex on `gQcomPm8x41Protocol`, calls
   `pm8x41_clear_pmic_watchdog()` each tick and prints `[keep] tick=N`.
   - survives past tick 10 → PMIC watchdog confirmed, turn it into a real
     periodic service;
   - still dies → try an SCM keep-alive (`gQcomScmProtocol`).
2. Anchor bisect: add a 15 s delay inside lk2nd before chain-loading EDK2.
   - dies inside lk2nd → armed before EDK2;
   - survives → armed by EDK2's earliest code (PrePi / BootShim).

## Diagnostic code currently in the tree

All of it is off by default or lives in separate FDF/DSC variants:

- `PcdBusyHeartbeat` (default FALSE) — colour cycle + timestamps in
  `SimpleFbDxe`.
- `PcdBootDelaySeconds` (default 0) — control-group delay in `SimpleFbDxe`.
- `[boot] cnt0=`, `[wdt]`, `[cpu] vbar=` prints in `SimpleFbDxe` /
  `PlatformBootManagerMin.c`.
- Variant builds: `gl24a71-serial`, `-serial-nogrub`, `-serial-notimers`,
  `-shell-notimer`, `-busy`, `-busy-delay`, `-nofb`, `-nosd`, `-nosoc`,
  `-minimal`.
- FDFs: `MSM8905Pkg-serial/-nogrub/-minimal/-nofb/-nosd/-nosoc.fdf`.

## Known-good builds (QUP serial console)

- merged `gl24a71-lk2nd-uefi-serial.img` — `18bb1d1e68aa445f4b3e6d77500608ff1c484e0d310ab33bbe7b7204c3bf9d4c`
- single `gl24a71-uefi-serial.img` — `0278119664c19087f097bbe5e990f49e9280c820a8fe21ebbe93b06a10cfa616`

Later builds added the QUP frame timing (`spi frame: … ms (qup)`), the colour
bars, and the diagnostics listed above.

## Watchdog survey: what lk2nd actually feeds (2026-12-09)

Conclusion: **lk2nd feeds nothing**. Every candidate is either compiled out or
only reachable from reboot/download paths.

| Candidate | Code location | Compiled in this build? | Called during a normal boot? |
| --- | --- | --- | --- |
| APPS watchdog (0x0B017000) | `platform/msm_shared/wdog.c` — `msm_wdog_init()` sets bark/bite `0x77FD3` ("10s"), enables `CTL` bit0, then a thread writes `RESET` every 1000 ms | **No**: guarded by `#if WDOG_SUPPORT`, and `WDOG_SUPPORT` is undefined in `build-lk2nd-msm8909/config.h` (also `ENABLE_WDOG_SUPPORT` is not set in `project/lk2nd-msm8909.mk`) | No |
| PMIC stage-2 watchdog (`PMIC_WD_RESET_S2_CTL2` = 0x857) | `dev/pmic/pm8x41/pm8x41.c:764` `pm8x41_clear_pmic_watchdog()` | Yes | **No**: the only caller is `target/msm8909/init.c:836` inside `set_download_mode()`, which runs on reboot/download paths only |
| `pm8x41_set_boot_done()` | `dev/pmic/pm8x41/pm8x41.c` | Yes | Only from `target_fastboot_init()` (entering fastboot) |
| `pm8x41_reset_configure()` (PON PS_HOLD reset) | `dev/pmic/pm8x41/pm8x41.c` | Yes | Only from reset/reboot paths (`pmic_reset_configure()`) |
| SCM `WDOG_DEBUG_DISABLE` | `platform/msm_shared/scm.c:1384` | Yes | Disables "secure wdog debug" once, only when not secure-boot |
| Charger watchdog (pmi8994 smbchg) | `dev/pmic/pmi8994/*` | Not used on this target | No |

`target_init()` for msm8909 calls neither `msm_wdog_init` nor
`pm8x41_clear_pmic_watchdog`; it only does `spmi_init`, keystatus, boot-config,
SD/eMMC init, optional vib, and verified-boot setup.

Handoff detail: `boot_linux()` jumps to a 32-bit payload with a **plain branch**
(`entry(0, machtype, tags)`); `scm_elexec_call()` is only used for ARM64
kernels, so no secure-monitor call happens when lk2nd starts EDK2.

### Consequence

Because lk2nd neither arms nor feeds any watchdog and still survives
indefinitely, the ~10 s killer cannot be a bootloader watchdog that EDK2 simply
forgot to feed. It must be armed inside EDK2's own startup (or by a hardware
block that only EDK2 powers up), which matches the control-group result that a
6 s delay inside EDK2 does not move the death point.

### Timing reinterpretation (control group)

Both runs are consistent with death at the **same absolute counter value**:

- baseline: last sample at 10.62 s, next (11.62 s) never printed;
- delay 6 s: last sample at 9.81 s, next (10.81 s) never printed.

The two intervals overlap at 10.62–10.81 s, so the delay did not shift the
death. Note this only rules out "N seconds after reaching that code"; it does
not by itself prove the counter is power-on referenced.
