/** @file
  Bit-bang SPI driver for the ST7789 240x320 RGB565 panel.

  The panel sits behind a 4-wire SPI link driven from TLMM pads (no QUP): CLK on
  GPIO19, MOSI on GPIO16, CS on GPIO18, DC on GPIO110. Pixels are pushed as a
  full frame; the only timing requirement that matters is holding CS low for
  20 ms after the last data byte before releasing it.
**/

#include <Uefi.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>

#include "SimpleFbDxe.h"
#include <Library/MsmQupSpiLib.h>

#include "SpiPanel.h"

#define TLMM_BASE  0x1000000

/* Pins. */
#define BB_MOSI    16
#define BB_CS      18
#define BB_CLK     19
#define BB_DC      110

/* Half clock period in ns (~2 MHz). 100 ns hangs the panel, 250 ns is solid. */
#define BB_HALF_NS    250

/* Re-issue SWRESET + the init sequence at most this often between frames. */
#define RESYNC_MIN_NS  10000000000ULL

STATIC UINT8   mSpiFb[240 * 320 * 2];
STATIC BOOLEAN mSpiReady = FALSE;
STATIC UINT32  mBbHalfNs;
STATIC UINT64  mBbHalfTicks = 1;
STATIC UINT32  mBbMosiLevel;
STATIC UINT64  mLastResyncTick;
STATIC UINT32  mFlushSeq;
STATIC volatile BOOLEAN  mSpiTxBusy;
STATIC volatile BOOLEAN  mDirty;
STATIC BOOLEAN mUseQup;
STATIC UINT64  mFlushStartTick;
STATIC UINT32  mFlushCount;
STATIC UINT8   mQupFrame[240 * 320 * 2];

STATIC
EFI_TPL
SpiTxBegin (
  VOID
  )
{
  EFI_TPL  Tpl;

  Tpl = gBS->RaiseTPL (TPL_NOTIFY);
  mSpiTxBusy = TRUE;
  return Tpl;
}

STATIC
VOID
SpiTxEnd (
  IN EFI_TPL  Tpl
  )
{
  mSpiTxBusy = FALSE;
  gBS->RestoreTPL (Tpl);
}

STATIC
VOID
SpiBusyDelayUs (
  IN UINTN  Microseconds
  )
{
  UINT64  Start;
  UINT64  WaitNs;
  UINT64  Guard;
  UINT64  MaxGuard;

  Start    = GetPerformanceCounter ();
  WaitNs   = (UINT64)Microseconds * 1000ULL;
  MaxGuard = ((UINT64)Microseconds * 400ULL) + 20000ULL;
  for (Guard = 0; Guard < MaxGuard; Guard++) {
    if (GetTimeInNanoSecond (GetPerformanceCounter () - Start) >= WaitNs) {
      return;
    }
  }
}

STATIC
VOID
GpioConfig (
  IN UINT32  Gpio,
  IN UINT32  Func,
  IN UINT32  Pull,
  IN UINT32  Drive,
  IN UINT32  Disable
  )
{
  UINT32  Value;

  Value = (Pull & 0x3) | ((Func & 0xF) << 2) |
          ((Drive & 0x7) << 6) | ((Disable & 0x1) << 9);
  MmioWrite32 (TLMM_BASE + Gpio * 0x1000, Value);
}

STATIC
VOID
BbOut (
  IN UINT32  Gpio,
  IN UINT32  Value
  )
{
  MmioWrite32 (TLMM_BASE + 0x4 + Gpio * 0x1000, Value);
  if (Gpio == BB_MOSI) {
    mBbMosiLevel = Value;
  }
}

/* Convert the half period into timer ticks once per rate change. */
STATIC
VOID
BbSetHalfNs (
  IN UINT32  HalfNs
  )
{
  UINT64  Freq;
  UINT64  Ticks;

  mBbHalfNs = HalfNs;
  Freq      = GetPerformanceCounterProperties (NULL, NULL);
  if (Freq == 0) {
    Freq = 1;
  }
  Ticks = (Freq * (UINT64)HalfNs + 999999999ULL) / 1000000000ULL;
  if (Ticks == 0) {
    Ticks = 1;
  }
  mBbHalfTicks = Ticks;
}

/* Single-compare half period; the guard only fires if the counter stops. */
STATIC
inline
VOID
BbWaitHalfClock (
  VOID
  )
{
  UINT64  Target;
  UINT32  Guard;

  Target = GetPerformanceCounter () + mBbHalfTicks;
  for (Guard = 0; Guard < 200000; Guard++) {
    if (GetPerformanceCounter () >= Target) {
      return;
    }
  }
}

/* mode 0: data set first, rising edge samples, CLK idles low. */
STATIC
VOID
BbByte (
  IN UINT8  Value
  )
{
  UINT8   Mask;
  UINT32  Level;

  for (Mask = 0x80; Mask != 0; Mask = (UINT8)(Mask >> 1)) {
    Level = ((Value & Mask) != 0) ? 2U : 0U;
    if (Level != mBbMosiLevel) {
      MmioWrite32 (TLMM_BASE + 0x4 + BB_MOSI * 0x1000, Level);
      mBbMosiLevel = Level;
    }
    MmioWrite32 (TLMM_BASE + 0x4 + BB_CLK * 0x1000, 2);
    BbWaitHalfClock ();
    MmioWrite32 (TLMM_BASE + 0x4 + BB_CLK * 0x1000, 0);
    BbWaitHalfClock ();
  }
}

STATIC
VOID
BbPinsInit (
  VOID
  )
{
  if (!mUseQup) {
    GpioConfig (BB_MOSI, 0, 0, 3, 1);
    GpioConfig (BB_CLK,  0, 0, 3, 1);
  }

  GpioConfig (BB_CS,   0, 0, 3, 1);
  GpioConfig (BB_DC,   0, 0, 3, 1);

  BbOut (BB_MOSI, 0);
  BbOut (BB_CS,   2);   /* deasserted */
  BbOut (BB_CLK,  0);
  BbOut (BB_DC,   0);   /* command */
}

STATIC
VOID
BbSendCmd (
  IN UINT8        Command,
  IN CONST UINT8  *Params,
  IN UINT32       ParamCount
  )
{
  UINT32  Index;

  BbOut (BB_DC, 0);
  if (mUseQup) {
    MsmQupSpiWrite (&Command, 1);
  } else {
    BbByte (Command);
  }

  if (ParamCount != 0) {
    BbOut (BB_DC, 2);
    if (mUseQup) {
      MsmQupSpiWrite (Params, ParamCount);
    } else {
      for (Index = 0; Index < ParamCount; Index++) {
        BbByte (Params[Index]);
      }
    }
  }
}

typedef struct {
  UINT8  Command;
  UINT8  ParamCount;
  UINT8  Params[4];
} BB_INIT_ITEM;

/* ST7789 initialisation decoded from a working ABOOT SPI capture. */
STATIC CONST BB_INIT_ITEM  mDecodedInit[] = {
  { 0xFE, 0, { 0 } },
  { 0xEF, 0, { 0 } },
  { 0x36, 1, { 0x48 } },
  { 0x3A, 1, { 0x05 } },
  { 0xA4, 2, { 0x44, 0x44 } },
  { 0xA5, 2, { 0x42, 0x42 } },
  { 0xAA, 2, { 0x88, 0x88 } },
  { 0xE8, 2, { 0x11, 0x0B } },
  { 0xE3, 2, { 0x01, 0x10 } },
  { 0xFF, 1, { 0x61 } },
  { 0xAC, 1, { 0x00 } },
  { 0xAE, 1, { 0x2B } },
  { 0xAD, 1, { 0x33 } },
  { 0xAF, 1, { 0x55 } },
  { 0xA6, 2, { 0x2A, 0x2A } },
  { 0xA7, 2, { 0x2B, 0x2B } },
  { 0xA8, 2, { 0x18, 0x18 } },
  { 0xA9, 2, { 0x2A, 0x2A } }
};

/* Full cold start: the captured sequence plus sleep-out and display-on. */
STATIC
VOID
BbInitPanel (
  VOID
  )
{
  UINT32  Index;

  BbOut (BB_CS, 0);          /* one CS assertion for the whole sequence */
  for (Index = 0; Index < sizeof (mDecodedInit) / sizeof (mDecodedInit[0]); Index++) {
    BbSendCmd (
      mDecodedInit[Index].Command,
      mDecodedInit[Index].ParamCount != 0 ? mDecodedInit[Index].Params : NULL,
      mDecodedInit[Index].ParamCount
      );
  }
  BbSendCmd (0x11, NULL, 0);          /* sleep out */
  SpiBusyDelayUs (120000);
  BbSendCmd (0x29, NULL, 0);          /* display on */
  SpiBusyDelayUs (50000);

  BbOut (BB_CS, 2);
  BbOut (BB_DC, 0);
  BbOut (BB_CLK, 0);
}

VOID
SpiPanelFlushFull (
  VOID
  )
{
  STATIC CONST UINT8  CasParams[4] = { 0x00, 0x00, 0x00, 0xEF };
  STATIC CONST UINT8  RasParams[4] = { 0x00, 0x00, 0x01, 0x3F };
  UINT32   Offset;
  UINT32   Chunk;
  UINT32   Len;
  UINT32   Index;
  UINT8   *Ptr;
  EFI_TPL  Tpl;

  if (mSpiTxBusy) {
    return;
  }

  Tpl = SpiTxBegin ();

  BbPinsInit ();
  BbOut (BB_CS, 2);
  SpiBusyDelayUs (5000);
  BbOut (BB_CLK, 0);
  BbOut (BB_DC, 0);

  /*
   * Re-issue the panel initialisation occasionally so a long session cannot
   * drift into an undefined state. Skipped most of the time because it costs
   * ~300 ms.
   */
  if (mFlushSeq != 0) {
    UINT64  Now;

    Now = GetPerformanceCounter ();
    if ((mLastResyncTick == 0) ||
        (GetTimeInNanoSecond (Now - mLastResyncTick) >= RESYNC_MIN_NS)) {
      BbInitPanel ();
      mLastResyncTick = GetPerformanceCounter ();
    }
  }
  mFlushSeq++;

  /* Address window covering the whole panel, then start the RAM write. */
  BbOut (BB_CS, 0);
  BbOut (BB_DC, 0);
  SpiBusyDelayUs (10);
  BbSendCmd (0x2A, CasParams, 4);
  BbSendCmd (0x2B, RasParams, 4);
  BbSendCmd (0x2C, NULL, 0);
  BbOut (BB_DC, 2);          /* data phase */
  mFlushStartTick = GetPerformanceCounter ();

  Offset = 0;
  Ptr    = mSpiFb;
  Len    = (UINT32)sizeof (mSpiFb);
  if (mUseQup) {
    /*
     * Hardware path: byte-swap the RGB565 buffer once (the panel wants MSB
     * first) and push the whole frame through the QUP FIFO.
     */
    for (Index = 0; Index < (UINT32)sizeof (mSpiFb); Index += 2) {
      mQupFrame[Index]     = Ptr[Index + 1];
      mQupFrame[Index + 1] = Ptr[Index];
    }

    MsmQupSpiWrite (mQupFrame, (UINT32)sizeof (mSpiFb));
  } else {
    while (Len != 0) {
      Chunk = (Len > 8192) ? 8192 : Len;
      for (Index = 0; Index < Chunk; Index += 2) {
        /* Buffer is RGB565 little-endian; the panel wants MSB first. */
        BbByte (Ptr[1]);
        BbByte (Ptr[0]);
        Ptr += 2;
      }
      Offset += Chunk;
      Len    -= Chunk;
      /* Let timer events run between slices. */
      SpiBusyDelayUs (1000);
    }
  }

  /*
   * The one timing rule that makes the panel latch the frame: keep CS asserted
   * for 20 ms after the last byte.
   */
  SpiBusyDelayUs (20000);
  SpiBusyDelayUs (5000);
  BbOut (BB_CS, 2);
  BbOut (BB_DC, 0);
  BbOut (BB_CLK, 0);

  mFlushCount++;
  if ((mFlushCount % 8) == 0) {
    UINT64  ElapsedNs;

    ElapsedNs = GetTimeInNanoSecond (GetPerformanceCounter () - mFlushStartTick);
    FbUartPuts ("  spi frame: ");
    if (ElapsedNs / 1000000 >= 100) {
      FbUartHex ((UINT32)(ElapsedNs / 1000000));
      FbUartPuts (" ms");
    } else {
      FbUartHex ((UINT32)(ElapsedNs / 1000));
      FbUartPuts (".x us-ish");
    }

    FbUartPuts (mUseQup ? " (qup)\r\n" : " (bit-bang)\r\n");
  }

  SpiTxEnd (Tpl);
}


/**
  Fill the panel with colour bars and push one frame.

  Used to verify the SPI link end to end: the frame goes through whichever
  path (QUP or bit-bang) SpiPanelInit() selected.
**/
VOID
SpiPanelDrawTestPattern (
  VOID
  )
{
  UINT32   X;
  UINT32   Y;
  UINT16  *Pixel;
  UINT16   Colour;
  STATIC CONST UINT16  Bars[6] = {
    0xF800, /* red */
    0x07E0, /* green */
    0x001F, /* blue */
    0xFFFF, /* white */
    0x0000, /* black */
    0xFFE0  /* yellow */
  };

  Pixel = (UINT16 *)mSpiFb;
  for (Y = 0; Y < 320; Y++) {
    for (X = 0; X < 240; X++) {
      Colour = Bars[X / 40];
      *Pixel++ = Colour;
    }
  }

  SpiPanelFlushNow ();
}


/**
  Fill the whole panel with one colour.

  @param[in] Colour  RGB565 value.
**/
VOID
SpiPanelFillColour (
  IN UINT16  Colour
  )
{
  UINT32   Index;
  UINT16  *Pixel;

  Pixel = (UINT16 *)mSpiFb;
  for (Index = 0; Index < (240U * 320U); Index++) {
    *Pixel++ = Colour;
  }
}

EFI_STATUS
SpiPanelInit (
  VOID
  )
{
  BbSetHalfNs (BB_HALF_NS);

  /* Prefer the hardware QUP SPI link and fall back to bit-bang if it fails. */
  mUseQup = MsmQupSpiInit ();
  if (mUseQup) {
    MsmQupSpiConfigurePins ();
  }

  BbPinsInit ();
  mBbMosiLevel = 0;
  BbInitPanel ();

  mSpiReady     = TRUE;
  mFlushSeq     = 0;
  mLastResyncTick = 0;

  FbUartPuts (mUseQup ? "  spi panel init: QUP4 SPI clk=GPIO19 mosi=GPIO16 cs=GPIO18 dc=GPIO110\r\n"
                        : "  spi panel init: bit-bang clk=GPIO19 mosi=GPIO16 cs=GPIO18 dc=GPIO110\r\n");
  return EFI_SUCCESS;
}

VOID
SpiPanelFlushNow (
  VOID
  )
{
  SpiPanelFlushFull ();
}

VOID
SpiPanelMarkDirty (
  VOID
  )
{
  mDirty = TRUE;
}

BOOLEAN
SpiPanelIsDirty (
  VOID
  )
{
  return mDirty;
}

BOOLEAN
SpiPanelIsTxBusy (
  VOID
  )
{
  return mSpiTxBusy;
}

UINT32
SpiPanelGetFlushSeq (
  VOID
  )
{
  return mFlushSeq;
}

BOOLEAN
SpiPanelFlushIfDirty (
  VOID
  )
{
  if (!mSpiReady || !mDirty || mSpiTxBusy) {
    return FALSE;
  }
  mDirty = FALSE;
  SpiPanelFlushFull ();
  return TRUE;
}

VOID *
SpiPanelGetBuffer (
  VOID
  )
{
  return mSpiFb;
}