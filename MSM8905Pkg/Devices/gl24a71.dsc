[Defines]
  PLATFORM_NAME                  = MSM8905Pkg
  PLATFORM_GUID                  = 8b18be65-9d89-4098-8bc4-9ac8b405113e
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010019
  OUTPUT_DIRECTORY               = Build/$(PLATFORM_NAME)
  SUPPORTED_ARCHITECTURES        = ARM
  BUILD_TARGETS                  = DEBUG|RELEASE
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = MSM8905Pkg/MSM8905Pkg.fdf

!include MSM8905Pkg/MSM8905Pkg.dsc

[LibraryClasses.common]
  MsmQupSpiLib|MSM8905Pkg/Library/MsmQupSpiLib/MsmQupSpiLib.inf
  PlatformBootManagerLib|MSM8905Pkg/Library/PlatformBootManagerLibMinimal/PlatformBootManagerLibMinimal.inf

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
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x20000000
  gMSM8905PkgTokenSpaceGuid.PcdPreAllocatedMemorySize|0x00D00000
  gMSM8905PkgTokenSpaceGuid.PcdUefiMemPoolSize|0x03300000

  # The panel is a 240x320 RGB565 SPI ST7789 module, not a DSI panel, so there
  # is no scanout framebuffer in DDR: SimpleFbDxe allocates a RAM buffer and
  # pushes whole frames over the bit-bang SPI link. The inherited MipiFrameBuffer
  # PCDs are therefore unused here and intentionally left unset.
