[Defines]
  PLATFORM_NAME                  = MSM8905Pkg
  PLATFORM_GUID                  = 8b18be65-9d89-4098-8bc4-9ac8b405113e
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010019
  OUTPUT_DIRECTORY               = Build/$(PLATFORM_NAME)Serial
  SUPPORTED_ARCHITECTURES        = ARM
  BUILD_TARGETS                  = DEBUG|RELEASE
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = MSM8905Pkg/MSM8905Pkg-serial.fdf

!include MSM8905Pkg/MSM8905Pkg.dsc

# Re-applied after the include; a later [Defines] block wins.
[Defines]
  OUTPUT_DIRECTORY               = Build/$(PLATFORM_NAME)NoTimers
  FLASH_DEFINITION               = MSM8905Pkg/MSM8905Pkg-serial.fdf

[LibraryClasses.common]
  PlatformBootManagerLib|MSM8905Pkg/Library/PlatformBootManagerLibMinimal/PlatformBootManagerLibMinimal.inf
  SerialPortLib|MSM8905Pkg/Library/MsmUartDmSerialPortLib/MsmUartDmSerialPortLib.inf

[LibraryClasses.common.SEC]
  SerialPortLib|MSM8905Pkg/Library/MsmUartDmSerialPortLib/MsmUartDmSerialPortLib.inf

[LibraryClasses.common.UEFI_APPLICATION]
  SerialPortLib|MSM8905Pkg/Library/MsmUartDmSerialPortLib/MsmUartDmSerialPortLib.inf

[LibraryClasses.common.DXE_CORE]
  SerialPortLib|MSM8905Pkg/Library/MsmUartDmSerialPortLib/MsmUartDmSerialPortLib.inf

[PcdsFixedAtBuild.common]
  # Diagnostic build: serial console without any of its polling timers.
  # Input runs entirely through the EVT_NOTIFY_WAIT event.
  gMSM8905PkgTokenSpaceGuid.PcdSpiPanelTextOut|FALSE
  gMSM8905PkgTokenSpaceGuid.PcdAutobootGrub|TRUE
  gMSM8905PkgTokenSpaceGuid.PcdSerialConsoleTimers|FALSE

  gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x80000000

  gEfiMdeModulePkgTokenSpaceGuid.PcdImageProtectionPolicy|0x0
  gEfiMdeModulePkgTokenSpaceGuid.PcdDxeNxMemoryProtectionPolicy|0x0

  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x20000000
  gMSM8905PkgTokenSpaceGuid.PcdPreAllocatedMemorySize|0x00D00000
  gMSM8905PkgTokenSpaceGuid.PcdUefiMemPoolSize|0x03300000
