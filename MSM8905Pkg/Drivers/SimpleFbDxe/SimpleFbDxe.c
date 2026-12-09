/* SimpleFbDxe: SPI ST7789 panel framebuffer and console */

#include <PiDxe.h>
#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/DebugLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleTextOut.h>
#include <Protocol/DevicePath.h>
#include <Library/BaseLib.h>
#include <Library/FrameBufferBltLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>

#include <Library/MsmQupSpiLib.h>

#include "SimpleFbDxe.h"
#include "SpiPanel.h"

/* Minimal UART output so the boot can be observed on the serial port. */
VOID
FbUartPuts (
  IN CONST CHAR8  *Text
  )
{
  UINT32  Spin;

  while (*Text != 0) {
    for (Spin = 0; Spin < 200000; Spin++) {
      if ((MmioRead32 (0x78AF0A4) & (1U << 3)) != 0) {
        break;
      }
    }
    MmioWrite32 (0x78AF040, 1);
    MmioWrite32 (0x78AF0A8, (3U << 8));
    MmioWrite32 (0x78AF100, (UINT8)*Text++);
  }
}

VOID
FbUartHex (
  IN UINT32  Value
  )
{
  STATIC CONST CHAR8  Hex[] = "0123456789ABCDEF";
  CHAR8               Out[11];
  UINTN               Index;

  Out[0] = '0';
  Out[1] = 'x';
  for (Index = 0; Index < 8; Index++) {
    Out[2 + Index] = Hex[(Value >> ((7 - Index) * 4)) & 0xF];
  }
  Out[10] = 0;
  FbUartPuts (Out);
}

/* VenHw device path so the GOP handle carries a usable device path. */
typedef struct {
  VENDOR_DEVICE_PATH  DisplayDevicePath;
  EFI_DEVICE_PATH     EndDevicePath;
} DISPLAY_DEVICE_PATH;

STATIC DISPLAY_DEVICE_PATH  mDisplayDevicePath = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      {
        (UINT8)(sizeof (VENDOR_DEVICE_PATH)),
        (UINT8)((sizeof (VENDOR_DEVICE_PATH)) >> 8),
      }
    },
    EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    {
      sizeof (EFI_DEVICE_PATH_PROTOCOL),
      0
    }
  }
};

STATIC FRAME_BUFFER_CONFIGURE  *mFrameBufferBltLibConfigure;
STATIC UINTN                    mFrameBufferBltLibConfigureSize;

UINT32                gFbBaseAddress = 0x86C00000;
UINT32                gFbWidth       = 240;
UINT32                gFbHeight      = 320;
UINT32                gFbSize        = 240 * 320 * 2;

STATIC EFI_EVENT         mAutoFlushEvent;
STATIC volatile BOOLEAN  mAutoFlushBusy;

STATIC
EFI_STATUS
EFIAPI
DisplayQueryMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL          *This,
  IN  UINT32                                ModeNumber,
  OUT UINTN                                 *SizeOfInfo,
  OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  **Info
  )
{
  EFI_STATUS  Status;

  Status = gBS->AllocatePool (
                  EfiBootServicesData,
                  sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION),
                  (VOID **)Info
                  );
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  *SizeOfInfo = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  CopyMem (*Info, This->Mode->Info, sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION));

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DisplaySetMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL  *This,
  IN  UINT32                        ModeNumber
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DisplayBlt (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL       *This,
  IN  EFI_GRAPHICS_OUTPUT_BLT_PIXEL      *BltBuffer,   OPTIONAL
  IN  EFI_GRAPHICS_OUTPUT_BLT_OPERATION  BltOperation,
  IN  UINTN                              SourceX,
  IN  UINTN                              SourceY,
  IN  UINTN                              DestinationX,
  IN  UINTN                              DestinationY,
  IN  UINTN                              Width,
  IN  UINTN                              Height,
  IN  UINTN                              Delta         OPTIONAL
  )
{
  RETURN_STATUS  Status;
  EFI_TPL        Tpl;

  /*
   * Raise to TPL_NOTIFY so a timer based event (cursor blink, auto-flush) cannot
   * observe a half-updated framebuffer.
   */
  Tpl = gBS->RaiseTPL (TPL_NOTIFY);
  Status = FrameBufferBlt (
             mFrameBufferBltLibConfigure,
             BltBuffer,
             BltOperation,
             SourceX, SourceY,
             DestinationX, DestinationY, Width, Height,
             Delta
             );
  gBS->RestoreTPL (Tpl);

  WriteBackInvalidateDataCacheRange (
    (VOID *)This->Mode->FrameBufferBase,
    This->Mode->FrameBufferSize
    );

  if (!RETURN_ERROR (Status)) {
    /* The panel is pushed by the auto-flush timer / TextOut, not here. */
    SpiPanelMarkDirty ();
  }

  return RETURN_ERROR (Status) ? EFI_INVALID_PARAMETER : EFI_SUCCESS;
}

STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL  mDisplay = {
  DisplayQueryMode,
  DisplaySetMode,
  DisplayBlt,
  NULL
};

STATIC
VOID
EFIAPI
FbAutoFlushNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mAutoFlushBusy || SpiPanelIsTxBusy ()) {
    return;
  }
  mAutoFlushBusy = TRUE;

  /*
   * ConSplitterDxe replaces gST->ConOut once it binds, and the minimal BDS never
   * signals ReadyToBoot, so this timer is the reliable place to take the console
   * back. Without it Shell output goes to a splitter with no usable device.
   */
  SpiTextOutReclaimConOut ();

  if (SpiPanelIsDirty ()) {
    FbUartPuts ("  autoflush dirty -> flush#");
    FbUartHex (SpiPanelGetFlushSeq () + 1);
    FbUartPuts ("\r\n");
  }
  SpiPanelFlushIfDirty ();
  mAutoFlushBusy = FALSE;
}

STATIC
VOID
FbEnableAutoFlush (
  IN UINT32  PeriodMs
  )
{
  EFI_STATUS  Status;

  if (mAutoFlushEvent == NULL) {
    Status = gBS->CreateEvent (
                    EVT_TIMER | EVT_NOTIFY_SIGNAL,
                    TPL_CALLBACK,
                    FbAutoFlushNotify,
                    NULL,
                    &mAutoFlushEvent
                    );
    if (EFI_ERROR (Status)) {
      FbUartPuts ("  autoflush create fail status=");
      FbUartHex (Status);
      FbUartPuts ("\r\n");
      return;
    }
  }

  if (PeriodMs == 0) {
    Status = gBS->SetTimer (mAutoFlushEvent, TimerCancel, 0);
  } else {
    Status = gBS->SetTimer (
                    mAutoFlushEvent,
                    TimerPeriodic,
                    (UINT64)PeriodMs * 1000ULL
                    );
  }

  FbUartPuts ("  autoflush ");
  if (PeriodMs == 0) {
    FbUartPuts ("off");
  } else {
    FbUartPuts ("on(ms=");
    FbUartHex (PeriodMs);
    FbUartPuts (")");
  }
  FbUartPuts (" status=");
  FbUartHex (Status);
  FbUartPuts ("\r\n");
}

EFI_STATUS
EFIAPI
SimpleFbDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  DisplayHandle;
  UINT32      FrameBufferAddress;
  UINT32      FrameBufferSize;
  UINT32      LineLength;

  DisplayHandle = NULL;
  Status        = EFI_SUCCESS;

  /* The panel framebuffer is the RAM buffer owned by the SPI driver. */
  FrameBufferAddress = (UINT32)(UINTN)SpiPanelGetBuffer ();
  LineLength         = 240 * 2;
  FrameBufferSize    = LineLength * 320;

  if (FrameBufferAddress == 0) {
    FbUartPuts ("  invalid framebuffer\r\n");
    return EFI_DEVICE_ERROR;
  }

  Status = gBS->AllocatePool (
                  EfiBootServicesData,
                  sizeof (EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE),
                  (VOID **)&mDisplay.Mode
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }
  ZeroMem (mDisplay.Mode, sizeof (EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE));

  Status = gBS->AllocatePool (
                  EfiBootServicesData,
                  sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION),
                  (VOID **)&mDisplay.Mode->Info
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }
  ZeroMem (mDisplay.Mode->Info, sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION));

  mDisplay.Mode->MaxMode                   = 1;
  mDisplay.Mode->Mode                      = 0;
  mDisplay.Mode->Info->Version             = 0;
  mDisplay.Mode->Info->HorizontalResolution = 240;
  mDisplay.Mode->Info->VerticalResolution   = 320;
  mDisplay.Mode->Info->PixelsPerScanLine    = 240;
  mDisplay.Mode->Info->PixelFormat          = PixelBitMask;
  mDisplay.Mode->Info->PixelInformation.RedMask      = 0xF800;
  mDisplay.Mode->Info->PixelInformation.GreenMask    = 0x07E0;
  mDisplay.Mode->Info->PixelInformation.BlueMask     = 0x001F;
  mDisplay.Mode->Info->PixelInformation.ReservedMask = 0;
  mDisplay.Mode->SizeOfInfo      = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  mDisplay.Mode->FrameBufferBase = FrameBufferAddress;
  mDisplay.Mode->FrameBufferSize = FrameBufferSize;

  gFbBaseAddress = FrameBufferAddress;
  gFbWidth       = 240;
  gFbHeight      = 320;
  gFbSize        = FrameBufferSize;

  Status = FrameBufferBltConfigure (
             (VOID *)(UINTN)mDisplay.Mode->FrameBufferBase,
             mDisplay.Mode->Info,
             mFrameBufferBltLibConfigure,
             &mFrameBufferBltLibConfigureSize
             );
  if (Status == RETURN_BUFFER_TOO_SMALL) {
    mFrameBufferBltLibConfigure = AllocatePool (mFrameBufferBltLibConfigureSize);
    if (mFrameBufferBltLibConfigure != NULL) {
      Status = FrameBufferBltConfigure (
                 (VOID *)(UINTN)mDisplay.Mode->FrameBufferBase,
                 mDisplay.Mode->Info,
                 mFrameBufferBltLibConfigure,
                 &mFrameBufferBltLibConfigureSize
                 );
    }
  }
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  FbUartPuts ("\r\nSimpleFbDxe: fb=");
  FbUartHex (FrameBufferAddress);
  FbUartPuts (" size=");
  FbUartHex (FrameBufferSize);
  FbUartPuts ("\r\n");
  /* Absolute arch-timer value at a line that reliably reaches the log. */
  FbUartPuts ("[boot] cnt0=");
  FbUartHex ((UINT64)GetPerformanceCounter ());
  FbUartPuts ("\r\n");

  if (FixedPcdGetBool (PcdMaskSpis)) {
    UINT32  Index;

    /*
     * Write-only on purpose: reading a gated GIC block hangs the AXI bus on
     * this SoC, so only disable the SPI banks and report progress around it.
     */
    FbUartPuts ("[gic] mask start\r\n");
    for (Index = 1; Index < 32; Index++) {
      MmioWrite32 (0x0B00180 + Index * 4, 0xFFFFFFFF);
    }

    FbUartPuts ("[gic] masked\r\n");
  }

  if (FixedPcdGet32 (PcdBootDelaySeconds) != 0) {
    UINT64  DelayStart;
    UINT32  DelaySecond;

    DelayStart = GetPerformanceCounter ();
    for (DelaySecond = 1; DelaySecond <= FixedPcdGet32 (PcdBootDelaySeconds); DelaySecond++) {
      while (GetTimeInNanoSecond (GetPerformanceCounter () - DelayStart) <
             ((UINT64)DelaySecond * 1000000000ULL))
      {
      }

      FbUartPuts ("[delay] t=");
      FbUartHex ((UINT64)DelaySecond);
      FbUartPuts (" cnt=");
      FbUartHex ((UINT64)GetPerformanceCounter ());
      FbUartPuts ("\r\n");
    }
  }


  Status = gBS->InstallMultipleProtocolInterfaces (
                  &DisplayHandle,
                  &gEfiDevicePathProtocolGuid,
                  &mDisplayDevicePath,
                  &gEfiGraphicsOutputProtocolGuid,
                  &mDisplay,
                  NULL
                  );
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  /*
   * QUP SPI stage 1 probe: bring the BLSP1 QUP4 controller up (clocks and
   * register init only, no pin mux or data path yet) and report whether it
   * answers. The panel still uses the bit-bang link until this passes.
   */
  if (MsmQupSpiInit ()) {
    FbUartPuts ("  qup spi: init ok hwver=");
    FbUartHex (MsmQupSpiHwVersion ());
    FbUartPuts (" state=");
    FbUartHex (MsmQupSpiState ());
    FbUartPuts ("\r\n");
  } else {
    FbUartPuts ("  qup spi: init FAILED\r\n");
  }

  /*
   * Stage 2 probe: mux the pads to the QUP SPI function and push a single
   * ST7789 NOP (0x00) through the hardware controller. SpiPanelInit() below
   * puts the pads back into GPIO mode for the bit-bang link, so the working
   * display path is unaffected.
   */
  if (MsmQupSpiInit ()) {
    CONST UINT8  Nop = 0x00;

    MsmQupSpiConfigurePins ();
    if (MsmQupSpiWrite (&Nop, 1)) {
      FbUartPuts ("  qup spi: nop write ok op=");
      FbUartHex (MsmQupSpiOperational ());
      FbUartPuts (" err=");
      FbUartHex (MsmQupSpiErrorFlags ());
      FbUartPuts ("\r\n");
    } else {
      FbUartPuts ("  qup spi: nop write FAILED\r\n");
    }
  }

  /* Bring up the panel and replay the captured ST7789 initialisation. */
  SpiPanelInit ();
  FbUartPuts ("  spi panel init complete\r\n");

  /* Draw one frame so the SPI link (QUP or bit-bang) is visibly exercised. */
  SpiPanelDrawTestPattern ();
  FbUartPuts ("  spi panel test pattern sent\r\n");

  if (FixedPcdGetBool (PcdBusyHeartbeat)) {
    STATIC CONST UINT16  Cycle[6] = { 0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000, 0xFFE0 };
    UINT64  Start;
    UINT32  Step;
    UINT32  Steps;
    UINT64  PeriodNs;

    /*
     * Timeline probe: 0.2 s resolution beats one line per second, which cannot
     * tell "N seconds after some phase" from "absolute time".
     */
    Steps    = FixedPcdGetBool (PcdTimelineProbe) ? 300 : 60;
    PeriodNs = FixedPcdGetBool (PcdTimelineProbe) ? 200000000ULL : 1000000000ULL;

    FbUartPuts ("[busy] colour cycle start\r\n");
    FbUartPuts ("[tl] panel init done cnt=");
    FbUartHex ((UINT64)GetPerformanceCounter ());
    FbUartPuts ("\r\n");
    FbUartPuts ("[tl] test pattern sent cnt=");
    FbUartHex ((UINT64)GetPerformanceCounter ());
    FbUartPuts ("\r\n");

    Start = GetPerformanceCounter ();
    for (Step = 1; Step <= Steps; Step++) {
      while (GetTimeInNanoSecond (GetPerformanceCounter () - Start) <
             (PeriodNs * Step))
      {
      }

      SpiPanelFillColour (Cycle[Step % 6]);
      SpiPanelFlushNow ();

      FbUartPuts ("[busy] t=");
      FbUartHex (Step);
      FbUartPuts (" cnt=");
      FbUartHex ((UINT64)GetPerformanceCounter ());
      FbUartPuts ("\r\n");
    }
  }

  /*
   * Self-drawn SimpleTextOut: GraphicsConsoleDxe cannot be connected on this
   * platform, so the panel becomes the system console directly. The first
   * screenful comes from BDS/Shell text.
   */
  SimpleFbInstallSpiTextOut ();
  FbEnableAutoFlush (500);
  FbUartPuts ("  textout ready\r\n");

  return EFI_SUCCESS;
}