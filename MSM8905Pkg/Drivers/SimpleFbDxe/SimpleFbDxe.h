/** @file
  Shared declarations for the SimpleFbDxe SPI panel driver.
**/

#ifndef SIMPLEFBDXE_H_
#define SIMPLEFBDXE_H_

#include <Uefi.h>

/*
 * Framebuffer geometry the GOP exposes. The SPI panel is 240x320 RGB565 and the
 * framebuffer is the RAM buffer owned by SpiPanel.c.
 */
extern UINT32  gFbBaseAddress;
extern UINT32  gFbWidth;
extern UINT32  gFbHeight;
extern UINT32  gFbSize;

VOID
FbUartPuts (
  IN CONST CHAR8  *Text
  );

VOID
FbUartHex (
  IN UINT32  Value
  );

/**
  Install the self-drawn EFI_SIMPLE_TEXT_OUTPUT instance for the SPI panel and
  make it the system ConOut/StdErr.
**/
EFI_STATUS
SimpleFbInstallSpiTextOut (
  VOID
  );

/**
  Force one full-frame flush of the text framebuffer.
**/
VOID
SpiTextOutForceFlush (
  VOID
  );

/**
  If ConSplitterDxe (or anything else) replaced gST->ConOut, point it back at
  the SPI panel TextOut. Reports only the first successful reclaim.
**/
VOID
SpiTextOutReclaimConOut (
  VOID
  );

#endif