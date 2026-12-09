/** @file
  Self-drawn EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL for the SPI ST7789 panel.

  GraphicsConsoleDxe/ConnectController hangs on this platform, so the panel gets
  its own console implementation: characters are rendered from the shared
  font5x12 table straight into the RAM framebuffer and pushed with a throttled
  full-frame flush.
**/

#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/PcdLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>

#include "SimpleFbDxe.h"
#include "SpiPanel.h"

/* font5x12 is defined in Resources/font5x12.h and already linked in (see
 * FrameBufferSerialPortLib), so only reference it here. */
extern unsigned  font5x12[];

#define TO_WIDTH     240
#define TO_HEIGHT    320
#define TO_CELL_W    6
#define TO_CELL_H    14
#define TO_COLS      (TO_WIDTH / TO_CELL_W)    /* 40 */
#define TO_ROWS      22                        /* 22 * 14 = 308 <= 320 */
#define TO_FONT_W    5
#define TO_FONT_H    12

/* Minimum spacing between two full-frame transfers during text output. */
#define TO_FLUSH_NS  400000000ULL

STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  mSpiTextOut;
STATIC EFI_SIMPLE_TEXT_OUTPUT_MODE      mSpiTextOutMode;
STATIC EFI_HANDLE                       mSpiTextOutHandle;
STATIC BOOLEAN                          mToReclaimReported;
STATIC UINT16                          *mToFb;
STATIC UINT16                           mToFg = 0xFFFF;
STATIC UINT16                           mToBg = 0x0000;
STATIC UINT64                           mToLastFlush;

/* EFI colour index (0-15) to RGB565. */
STATIC CONST UINT16  mEfiTo565[16] = {
  0x0000,  /* black */
  0x001F,  /* blue */
  0x07E0,  /* green */
  0x07FF,  /* cyan */
  0xF800,  /* red */
  0xF81F,  /* magenta */
  0xFD20,  /* brown / yellow-ish */
  0xC618,  /* light gray */
  0x8410,  /* dark gray */
  0x5D9F,  /* light blue */
  0x87F0,  /* light green */
  0x87FF,  /* light cyan */
  0xFD10,  /* light red */
  0xFC1F,  /* light magenta */
  0xFFE0,  /* yellow */
  0xFFFF   /* white */
};

STATIC
VOID
ToFlush (
  IN BOOLEAN  Force
  )
{
  UINT64  Now;

  Now = GetPerformanceCounter ();
  if (!Force && (mToLastFlush != 0) &&
      (GetTimeInNanoSecond (Now - mToLastFlush) < TO_FLUSH_NS)) {
    SpiPanelMarkDirty ();
    return;
  }

  SpiPanelMarkDirty ();
  SpiPanelFlushNow ();
  mToLastFlush = GetPerformanceCounter ();
}

STATIC
VOID
ToDrawGlyph (
  IN UINT32  Col,
  IN UINT32  Row,
  IN UINT32  Ch
  )
{
  CONST UINT32  *Glyph;
  UINT32         Data;
  UINT32         Half;
  UINT32         Line;
  UINT32         Pixel;
  UINT32         BaseX;
  UINT32         BaseY;

  if ((Ch < 0x20) || (Ch > 0x7E)) {
    Ch = ' ';
  }

  Glyph = &font5x12[(Ch - 0x20) * 2];
  BaseX = Col * TO_CELL_W;
  BaseY = Row * TO_CELL_H;

  for (Half = 0; Half < 2; Half++) {
    Data = Glyph[Half];
    for (Line = 0; Line < TO_FONT_H / 2; Line++) {
      for (Pixel = 0; Pixel < TO_FONT_W; Pixel++) {
        mToFb[(BaseY + Half * 6 + Line) * TO_WIDTH + BaseX + Pixel] =
          ((Data & 1) != 0) ? mToFg : mToBg;
        Data >>= 1;
      }
    }
  }
  /* Fill the unused right column of the cell with the background colour. */
  for (Line = 0; Line < TO_CELL_H; Line++) {
    mToFb[(BaseY + Line) * TO_WIDTH + BaseX + TO_FONT_W] = mToBg;
  }
}

STATIC
VOID
ToClearCell (
  IN UINT32  Col,
  IN UINT32  Row
  )
{
  UINT32  Line;
  UINT32  BaseX;
  UINT32  BaseY;

  BaseX = Col * TO_CELL_W;
  BaseY = Row * TO_CELL_H;
  for (Line = 0; Line < TO_CELL_H; Line++) {
    mToFb[(BaseY + Line) * TO_WIDTH + BaseX]     = mToBg;
    mToFb[(BaseY + Line) * TO_WIDTH + BaseX + 1] = mToBg;
    mToFb[(BaseY + Line) * TO_WIDTH + BaseX + 2] = mToBg;
    mToFb[(BaseY + Line) * TO_WIDTH + BaseX + 3] = mToBg;
    mToFb[(BaseY + Line) * TO_WIDTH + BaseX + 4] = mToBg;
    mToFb[(BaseY + Line) * TO_WIDTH + BaseX + 5] = mToBg;
  }
}

STATIC
VOID
ToScroll (
  VOID
  )
{
  UINT32  LineBytes;
  UINT32  TextBytes;

  LineBytes = TO_CELL_H * TO_WIDTH * (UINT32)sizeof (UINT16);
  TextBytes = TO_CELL_H * TO_ROWS * TO_WIDTH * (UINT32)sizeof (UINT16);

  CopyMem (mToFb, (UINT8 *)mToFb + LineBytes, TextBytes - LineBytes);
  ZeroMem ((UINT8 *)mToFb + TextBytes - LineBytes, LineBytes);
  SpiPanelMarkDirty ();
}

STATIC
VOID
ToNewline (
  VOID
  )
{
  mSpiTextOutMode.CursorColumn = 0;
  if (mSpiTextOutMode.CursorRow + 1 >= TO_ROWS) {
    ToScroll ();
  } else {
    mSpiTextOutMode.CursorRow++;
  }
}

STATIC
EFI_STATUS
EFIAPI
ToReset (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          ExtendedVerification
  )
{
  if (mToFb != NULL) {
    ZeroMem (mToFb, TO_WIDTH * TO_HEIGHT * sizeof (UINT16));
  }
  mSpiTextOutMode.CursorColumn = 0;
  mSpiTextOutMode.CursorRow    = 0;
  /*
   * Only mark dirty: the caller nearly always writes text right after a reset,
   * and the trailing OutputString flush pushes the cleared screen with it. This
   * keeps consecutive-frame count (and the ~1.3 s cost) down.
   */
  SpiPanelMarkDirty ();
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
ToOutputString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  UINT32  Ch;

  if (String == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (mToFb == NULL) {
    return EFI_DEVICE_ERROR;
  }

  while (*String != 0) {
    Ch = (UINT32)*String++;

    switch (Ch) {
    case L'\r':
      mSpiTextOutMode.CursorColumn = 0;
      break;

    case L'\n':
      ToNewline ();
      /* Dirty only: one flush at the end of this OutputString covers the line. */
      SpiPanelMarkDirty ();
      break;

    case L'\b':
      if (mSpiTextOutMode.CursorColumn > 0) {
        mSpiTextOutMode.CursorColumn--;
        ToClearCell (mSpiTextOutMode.CursorColumn, mSpiTextOutMode.CursorRow);
        SpiPanelMarkDirty ();
      }
      break;

    default:
      ToDrawGlyph (
        mSpiTextOutMode.CursorColumn,
        mSpiTextOutMode.CursorRow,
        Ch
        );
      SpiPanelMarkDirty ();
      mSpiTextOutMode.CursorColumn++;
      if (mSpiTextOutMode.CursorColumn >= TO_COLS) {
        ToNewline ();
      }
      break;
    }
  }

  ToFlush (FALSE);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
ToTestString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  if (String == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  /* Every character is rendered (unsupported ones become blanks). */
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
ToQueryMode (
  IN  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN  UINTN                            ModeNumber,
  OUT UINTN                            *Columns,
  OUT UINTN                            *Rows
  )
{
  if (Columns == NULL || Rows == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (ModeNumber != 0) {
    return EFI_UNSUPPORTED;
  }
  *Columns = TO_COLS;
  *Rows    = TO_ROWS;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
ToSetMode (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            ModeNumber
  )
{
  if (ModeNumber > 0) {
    return EFI_UNSUPPORTED;
  }
  mSpiTextOutMode.Mode = 0;
  return ToReset (This, FALSE);
}

STATIC
EFI_STATUS
EFIAPI
ToSetAttribute (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Attribute
  )
{
  mSpiTextOutMode.Attribute = Attribute;
  mToFg = mEfiTo565[Attribute & 0x0F];
  mToBg = mEfiTo565[(Attribute >> 4) & 0x0F];
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
ToClearScreen (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This
  )
{
  return ToReset (This, FALSE);
}

STATIC
EFI_STATUS
EFIAPI
ToSetCursorPosition (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Column,
  IN UINTN                            Row
  )
{
  if ((Column >= TO_COLS) || (Row >= TO_ROWS)) {
    return EFI_UNSUPPORTED;
  }
  mSpiTextOutMode.CursorColumn = (INT32)Column;
  mSpiTextOutMode.CursorRow    = (INT32)Row;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
ToEnableCursor (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          Visible
  )
{
  mSpiTextOutMode.CursorVisible = Visible;
  return EFI_SUCCESS;
}

VOID
SpiTextOutForceFlush (
  VOID
  )
{
  if (mToFb != NULL) {
    ToFlush (TRUE);
  }
}

/*
 * The minimal BDS never signals ReadyToBoot, so the auto-flush timer callback is
 * the reliable place to take ConOut back from ConSplitterDxe. Report only the
 * first successful reclaim to keep the log readable.
 */
VOID
SpiTextOutReclaimConOut (
  VOID
  )
{
  if (!FixedPcdGetBool (PcdSpiPanelTextOut)) {
    return;
  }

  if ((gST->ConOut == &mSpiTextOut) && (gST->StdErr == &mSpiTextOut)) {
    return;
  }

  if (!mToReclaimReported) {
    mToReclaimReported = TRUE;
    FbUartPuts ("  conout reclaimed in timer (was=");
    FbUartHex ((UINT32)(UINTN)gST->ConOut);
    FbUartPuts (")\r\n");
  }
  gST->ConOut = &mSpiTextOut;
  gST->StdErr = &mSpiTextOut;
}

EFI_STATUS
SimpleFbInstallSpiTextOut (
  VOID
  )
{
  EFI_STATUS  Status;

  if (!FixedPcdGetBool (PcdSpiPanelTextOut)) {
    /* Console stays on the UART; the panel keeps working as a GOP surface. */
    FbUartPuts ("  spi textout disabled (ConOut stays on UART)\r\n");
    return EFI_SUCCESS;
  }

  mToFb            = (UINT16 *)SpiPanelGetBuffer ();
  mToLastFlush     = 0;

  if (mToFb == NULL) {
    FbUartPuts ("  spi textout: no framebuffer\r\n");
    return EFI_DEVICE_ERROR;
  }

  mSpiTextOut.Reset              = ToReset;
  mSpiTextOut.OutputString       = ToOutputString;
  mSpiTextOut.TestString         = ToTestString;
  mSpiTextOut.QueryMode          = ToQueryMode;
  mSpiTextOut.SetMode            = ToSetMode;
  mSpiTextOut.SetAttribute       = ToSetAttribute;
  mSpiTextOut.ClearScreen        = ToClearScreen;
  mSpiTextOut.SetCursorPosition  = ToSetCursorPosition;
  mSpiTextOut.EnableCursor       = ToEnableCursor;
  mSpiTextOut.Mode               = &mSpiTextOutMode;

  mSpiTextOutMode.MaxMode       = 1;
  mSpiTextOutMode.Mode          = 0;
  mSpiTextOutMode.Attribute     = EFI_LIGHTGRAY | EFI_BACKGROUND_BLACK;
  mSpiTextOutMode.CursorColumn  = 0;
  mSpiTextOutMode.CursorRow     = 0;
  mSpiTextOutMode.CursorVisible = FALSE;
  mToFg = mEfiTo565[EFI_LIGHTGRAY];
  mToBg = mEfiTo565[EFI_BACKGROUND_BLACK >> 4];

  /* Protocol instance is installed for discovery; ConOut is set directly. */
  Status = gBS->InstallProtocolInterface (
                  &mSpiTextOutHandle,
                  &gEfiSimpleTextOutProtocolGuid,
                  EFI_NATIVE_INTERFACE,
                  &mSpiTextOut
                  );
  if (EFI_ERROR (Status)) {
    FbUartPuts ("  spi textout install fail status=");
    FbUartHex (Status);
    FbUartPuts ("\r\n");
    return Status;
  }

  gST->ConOut = &mSpiTextOut;
  gST->StdErr = &mSpiTextOut;

  FbUartPuts ("  spi textout installed (ConOut=mSpiTextOut) cols=");
  FbUartHex (TO_COLS);
  FbUartPuts (" rows=");
  FbUartHex (TO_ROWS);
  FbUartPuts ("\r\n");

  return EFI_SUCCESS;
}
