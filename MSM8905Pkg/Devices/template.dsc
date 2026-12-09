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

[PcdsFixedAtBuild.common]
  # Replace these values with the target MSM8905 device's verified layout.
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x40000000

  # Replace with the target panel's framebuffer geometry and format.
  gMSM8905PkgTokenSpaceGuid.PcdMipiFrameBufferWidth|720
  gMSM8905PkgTokenSpaceGuid.PcdMipiFrameBufferHeight|1280
  gMSM8905PkgTokenSpaceGuid.PcdMipiFrameBufferVisibleWidth|720
  gMSM8905PkgTokenSpaceGuid.PcdMipiFrameBufferVisibleHeight|1280
  gMSM8905PkgTokenSpaceGuid.PcdMipiFrameBufferPixelBpp|32
