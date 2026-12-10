[Defines]
  PLATFORM_NAME                  = MSM8905Pkg
  PLATFORM_GUID                  = 8b18be65-9d89-4098-8bc4-9ac8b405113e
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010019
  OUTPUT_DIRECTORY               = Build/$(PLATFORM_NAME)
  SUPPORTED_ARCHITECTURES        = ARM
  BUILD_TARGETS                  = DEBUG|RELEASE
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = MSM8905Pkg/MSM8905Pkg-serial.fdf

!include MSM8905Pkg/MSM8905Pkg.dsc

# Re-applied after the include because MSM8905Pkg.dsc sets its own
# OUTPUT_DIRECTORY; a later [Defines] block wins. Keeping the serial-console FD
# in its own directory means it can coexist with the panel-console one instead
# of overwriting it.
[Defines]
  OUTPUT_DIRECTORY               = Build/$(PLATFORM_NAME)Timer19
  FLASH_DEFINITION               = MSM8905Pkg/MSM8905Pkg-serial.fdf

[LibraryClasses.common]
  MsmQupSpiLib|MSM8905Pkg/Library/MsmQupSpiLib/MsmQupSpiLib.inf
  PlatformBootManagerLib|MSM8905Pkg/Library/PlatformBootManagerLibMinimal/PlatformBootManagerLibMinimal.inf
  # TerminalDxe/SerialDxe are DXE drivers, so they need the real UART rather
  # than the Null SerialPortLib the base package maps for that module type.
  SerialPortLib|MSM8905Pkg/Library/MsmUartDmSerialPortLib/MsmUartDmSerialPortLib.inf

[LibraryClasses.common.SEC]
  # Send PrePi debug output to the UART that lk2nd brings up instead of the
  # framebuffer or the null serial instance.
  SerialPortLib|MSM8905Pkg/Library/MsmUartDmSerialPortLib/MsmUartDmSerialPortLib.inf

[LibraryClasses.common.UEFI_APPLICATION]
  # Applications (e.g. the Shell) should be able to report diagnostics on UART.
  SerialPortLib|MSM8905Pkg/Library/MsmUartDmSerialPortLib/MsmUartDmSerialPortLib.inf

[LibraryClasses.common.DXE_CORE]
  # DxeCore reports its own progress; route that to the same UART.
  SerialPortLib|MSM8905Pkg/Library/MsmUartDmSerialPortLib/MsmUartDmSerialPortLib.inf

[PcdsFixedAtBuild.common]
  # Serial-console variant: do not install the SPI panel text console and do not
  # take gST->ConOut away from the UART. The panel still works as a GOP surface,
  # it just has no text console of its own.
  gMSM8905PkgTokenSpaceGuid.PcdSpiPanelTextOut|FALSE
  # Only one arch-timer PPI: the virt/sec PPIs assert but the handler only
  # clears CNTP, which caused a multi-kHz interrupt storm.
  gArmTokenSpaceGuid.PcdArmArchTimerIntrNum|0x13
  gArmTokenSpaceGuid.PcdArmArchTimerVirtIntrNum|0x00
  gArmTokenSpaceGuid.PcdArmArchTimerSecIntrNum|0x00
  gArmTokenSpaceGuid.PcdArmArchTimerHypIntrNum|0x00
  # Instrumented GIC: log IRQ IDs; stay in the Shell so the countdown is visible.
  gMSM8905PkgTokenSpaceGuid.PcdAutobootGrub|FALSE

  # The debug console is a polled UART; printing the full DXE trace on every
  # boot both slows startup down badly and perturbs time-sensitive drivers.
  # Keep only error output.
  gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x80000000

  # The MMU attribute switch used for image protection is not complete on this
  # platform yet; enabling it makes runtime drivers abort while loading.
  gEfiMdeModulePkgTokenSpaceGuid.PcdImageProtectionPolicy|0x0
  gEfiMdeModulePkgTokenSpaceGuid.PcdDxeNxMemoryProtectionPolicy|0x0

  # MSM8905 GL24A71 boot DTBs describe a 512 MB DDR layout.
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000
  # SPMI/PMIC arbiter on this SoC is v2 (hw version register reads 0x20010000).
  gQcomTokenSpaceGuid.PcdSpmiVersion|2
  gQcomTokenSpaceGuid.PcdPmicArbCoreAddress|0x200F000
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x20000000
  gMSM8905PkgTokenSpaceGuid.PcdPreAllocatedMemorySize|0x00D00000
  gMSM8905PkgTokenSpaceGuid.PcdUefiMemPoolSize|0x03300000
