/** @file
  Simple Text Output protocol backed by the UART.

  The framebuffer console cannot be observed on this platform, so this driver
  publishes a console device on the serial port and also points the system
  console at it, so BDS and the UEFI Shell talk to the UART.

  Copyright (c) 2026, the MSM8905 port contributors

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Guid/ConsoleInDevice.h>
#include <Guid/ConsoleOutDevice.h>
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/TimerLib.h>
#include <Platform/iomap.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextOut.h>

/* Qualcomm UARTDM block (BLSP UART1) already configured by the bootloader. */
#define SERIAL_UART_BASE           0x78AF000U
#define SERIAL_UART_NO_CHARS       (SERIAL_UART_BASE + 0x040)
#define SERIAL_UART_SR             (SERIAL_UART_BASE + 0x0A4)
#define SERIAL_UART_CR             (SERIAL_UART_BASE + 0x0A8)
#define SERIAL_UART_TF             (SERIAL_UART_BASE + 0x100)

#define SERIAL_UART_SR_TXRDY       (1U << 2)
#define SERIAL_UART_SR_TXEMT       (1U << 3)
#define SERIAL_UART_GCMD_RES_TXRDY (3U << 8)

/* Receiver side (BLSP UARTDM): word FIFO, little-endian character packing. */
#define SERIAL_UART_DMRX           (SERIAL_UART_BASE + 0x034)
#define SERIAL_UART_RF             (SERIAL_UART_BASE + 0x140)
#define SERIAL_UART_SR_RXRDY       (1U << 0)
#define SERIAL_UART_SR_OVERRUN     (1U << 4)
#define SERIAL_UART_CMD_RESET_ERR  (3U << 4)   /* CR channel command 3 */
#define SERIAL_UART_CR_RX_ENABLE   1U
#define SERIAL_UART_DMRX_DEFAULT   0x220U

STATIC BOOLEAN  mRxInitialized = FALSE;
STATIC UINT32   mRxWord        = 0;
STATIC UINT32   mRxRemaining   = 0;
STATIC UINT32   mRxArmedBytes  = 0;

STATIC
VOID
SerialRxInitialize (
  VOID
  )
{
  if (mRxInitialized) {
    return;
  }

  /* The bootloader only configured transmit; enable the receiver here. */
  MmioWrite32 (SERIAL_UART_CR, SERIAL_UART_CR_RX_ENABLE);
  MmioWrite32 (SERIAL_UART_DMRX, SERIAL_UART_DMRX_DEFAULT);
  mRxArmedBytes  = 0;
  mRxInitialized = TRUE;
}

STATIC
BOOLEAN
SerialGetByte (
  OUT UINT8  *Byte
  )
{
  UINT32  Sr;
  UINT8   Char;

  SerialRxInitialize ();

  while (TRUE) {
    if (mRxRemaining == 0) {
      Sr = MmioRead32 (SERIAL_UART_SR);
      if ((Sr & SERIAL_UART_SR_RXRDY) == 0) {
        return FALSE;
      }

      if ((Sr & SERIAL_UART_SR_OVERRUN) != 0) {
        MmioWrite32 (SERIAL_UART_CR, SERIAL_UART_CMD_RESET_ERR);
      }

      mRxWord      = MmioRead32 (SERIAL_UART_RF);
      mRxRemaining = 4;
      mRxArmedBytes += 4;
      if (mRxArmedBytes >= SERIAL_UART_DMRX_DEFAULT) {
        MmioWrite32 (SERIAL_UART_DMRX, SERIAL_UART_DMRX_DEFAULT);
        mRxArmedBytes = 0;
      }
    }

    Char = (UINT8)(mRxWord & 0xFF);
    mRxWord >>= 8;
    mRxRemaining--;

    /* Short transfers are zero padded; a keyboard never sends NUL. */
    if (Char != 0) {
      *Byte = Char;
      return TRUE;
    }
  }
}

STATIC EFI_EVENT  mReadyToBootEvent = NULL;

STATIC
VOID
SerialOut (
  IN CONST CHAR8  *Text,
  IN UINTN        Length
  )
{
  /*
   * Use the shared SerialPortLib implementation: it is the same code path the
   * debug prints use, which is known to deliver long lines intact.
   */
  SerialPortWrite ((UINT8 *)Text, Length);
}

STATIC
EFI_STATUS
EFIAPI
SerialTextOutReset (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

/* Text grid the driver reports to the Shell; kept in sync with the ANSI output. */
#define SERIAL_TEXT_COLS  80
#define SERIAL_TEXT_ROWS  25

STATIC UINTN  mCursorColumn = 0;
STATIC UINTN  mCursorRow    = 0;

/* Defined up here because the output routines keep it in sync. */
STATIC EFI_SIMPLE_TEXT_OUTPUT_MODE  mSerialTextOutMode = {
  1,      // MaxMode
  0,      // Mode
  0,      // Attribute
  0,      // CursorColumn
  0,      // CursorRow
  FALSE   // CursorVisible
};

STATIC
VOID
SerialOutDecimal (
  IN UINTN  Value
  )
{
  CHAR8  Digits[4];
  UINTN  Count;

  Count = 0;
  do {
    Digits[Count++] = (CHAR8)('0' + (Value % 10));
    Value /= 10;
  } while ((Value != 0) && (Count < sizeof (Digits)));

  while (Count > 0) {
    SerialOut (&Digits[--Count], 1);
  }
}

STATIC
VOID
SerialOutCursorMove (
  IN UINTN  Column,
  IN UINTN  Row
  )
{
  STATIC CONST CHAR8  Prefix[] = { 0x1B, '[' };

  SerialOut (Prefix, sizeof (Prefix));
  SerialOutDecimal (Row + 1);
  SerialOut (";", 1);
  SerialOutDecimal (Column + 1);
  SerialOut ("H", 1);
}

STATIC
EFI_STATUS
EFIAPI
SerialTextOutOutputString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  CHAR8   Buffer[128];
  UINTN   Index;
  UINTN   Count;
  CHAR16  Char;

  if (String == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  /*
   * Self-healing console: ConSplitterDxe forwards calls to this instance while
   * still being gST->ConOut, and its differential screen updates turn long
   * lines into fragments. Whenever we get a call, take ConOut back so the next
   * Shell write reaches this driver directly.
   */
  if (!FixedPcdGetBool (PcdSpiPanelTextOut) && (gST->ConOut != This)) {
    gST->ConOut = This;
    gST->StdErr = This;
  }

  Index = 0;
  Count = 0;

  while ((Char = String[Index++]) != 0) {
    if (Char == L'\r') {
      mCursorColumn = 0;
      /*
       * A CR that is part of a CRLF pair is not emitted: the LF branch already
       * writes "\r\n". Emitting both produced "\r\r\n" on the wire.
       */
      if (String[Index] != L'\n') {
        Buffer[Count++] = '\r';
      }
    } else if (Char == L'\n') {
      mCursorColumn = 0;
      if (++mCursorRow >= SERIAL_TEXT_ROWS) {
        mCursorRow = SERIAL_TEXT_ROWS - 1;
      }

      Buffer[Count++] = '\r';
      Buffer[Count++] = '\n';
    } else if (Char == 0x08) {
      if (mCursorColumn != 0) {
        mCursorColumn--;
      }

      Buffer[Count++] = '\b';
    } else {
      /*
       * No software line wrapping: the terminal already wraps at its own
       * column count, so adding a CRLF here would shift every following line
       * down and turn long rows (device paths, map output) into mush.
       */
      Buffer[Count++] = (Char < 0x80) ? (CHAR8)Char : '?';
      if (++mCursorColumn >= SERIAL_TEXT_COLS) {
        mCursorColumn = SERIAL_TEXT_COLS - 1;
      }
    }

    if (Count >= (sizeof (Buffer) - 4)) {
      SerialOut (Buffer, Count);
      Count = 0;
    }
  }

  if (Count != 0) {
    SerialOut (Buffer, Count);
  }

  mSerialTextOutMode.CursorColumn = mCursorColumn;
  mSerialTextOutMode.CursorRow    = mCursorRow;

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SerialTextOutTestString (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN CHAR16                           *String
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SerialTextOutQueryMode (
  IN  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN  UINTN                            ModeNumber,
  OUT UINTN                            *Columns,
  OUT UINTN                            *Rows
  )
{
  if (ModeNumber != 0) {
    return EFI_UNSUPPORTED;
  }

  *Columns = 80;
  *Rows    = 25;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SerialTextOutSetMode (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            ModeNumber
  )
{
  return (ModeNumber == 0) ? EFI_SUCCESS : EFI_UNSUPPORTED;
}

STATIC
EFI_STATUS
EFIAPI
SerialTextOutSetAttribute (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Attribute
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SerialTextOutClearScreen (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This
  )
{
  /* ANSI: erase display, home cursor. */
  STATIC CONST CHAR8  Clear[] = { 0x1B, '[', '2', 'J', 0x1B, '[', 'H' };

  SerialOut (Clear, sizeof (Clear));
  mCursorColumn                   = 0;
  mCursorRow                      = 0;
  mSerialTextOutMode.CursorColumn = 0;
  mSerialTextOutMode.CursorRow    = 0;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SerialTextOutSetCursorPosition (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN UINTN                            Column,
  IN UINTN                            Row
  )
{
  if ((Column >= SERIAL_TEXT_COLS) || (Row >= SERIAL_TEXT_ROWS)) {
    return EFI_UNSUPPORTED;
  }

  SerialOutCursorMove (Column, Row);
  mCursorColumn                   = Column;
  mCursorRow                      = Row;
  mSerialTextOutMode.CursorColumn = Column;
  mSerialTextOutMode.CursorRow    = Row;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SerialTextOutEnableCursor (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *This,
  IN BOOLEAN                          Visible
  )
{
  /* ANSI: show/hide cursor. */
  STATIC CONST CHAR8  Show[] = { 0x1B, '[', '?', '2', '5', 'h' };
  STATIC CONST CHAR8  Hide[] = { 0x1B, '[', '?', '2', '5', 'l' };

  if (Visible) {
    SerialOut (Show, sizeof (Show));
  } else {
    SerialOut (Hide, sizeof (Hide));
  }

  mSerialTextOutMode.CursorVisible = Visible;
  return EFI_SUCCESS;
}


STATIC EFI_EVENT  mKeyEvent = NULL;
STATIC EFI_EVENT  mKeyPollTimer = NULL;
STATIC EFI_EVENT  mConOutTimer = NULL;

/*
 * Received bytes are collected by the poll timer into a small ring buffer so
 * that every byte can be logged while still being delivered to the console
 * consumer (GRUB, the Shell, ...).
 */
#define RX_RING_SIZE 128
STATIC UINT8   mRing[RX_RING_SIZE];
STATIC UINT32  mRingHead;
STATIC UINT32  mRingTail;

STATIC
VOID
SerialOutStr (
  IN CONST CHAR8  *Text
  )
{
  SerialOut (Text, AsciiStrLen (Text));
}


STATIC
VOID
SerialOutHex8 (
  IN UINT8  Value
  );

STATIC
VOID
SerialOutHex8 (
  IN UINT8  Value
  )
{
  STATIC CONST CHAR8  Digits[] = "0123456789ABCDEF";
  CHAR8               Text[2];

  Text[0] = Digits[(Value >> 4) & 0xF];
  Text[1] = Digits[Value & 0xF];
  SerialOut (Text, 2);
}

STATIC
BOOLEAN
SerialRingPop (
  OUT UINT8  *Value
  )
{
  if (mRingHead == mRingTail) {
    return FALSE;
  }

  *Value     = mRing[mRingTail];
  mRingTail  = (mRingTail + 1) % RX_RING_SIZE;
  return TRUE;
}


/* Tentative definitions; the initialised instances live further down. */
STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  mSerialTextOut;
STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL   mSerialTextIn;

/**
  Take ConOut back from ConSplitterDxe.

  The splitter redraws by moving the cursor and rewriting only the cells that
  changed, which is meant for a real screen. On a UART that shows up as
  overlapping text and floods of blank lines, so when the SPI panel console is
  disabled the Shell must talk to this driver directly.
**/
STATIC
VOID
EFIAPI
SerialConsoleReclaimNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (!FixedPcdGetBool (PcdSpiPanelTextOut) && (gST->ConOut != &mSerialTextOut)) {
    gST->ConOut = &mSerialTextOut;
    gST->StdErr = &mSerialTextOut;
  }

  /*
   * ConSplitterDxe also replaces ConIn with its own aggregate, whose
   * WaitForKey never becomes ready when its members are not polled. Point it
   * straight at the UART keyboard so applications can actually read keys.
   */
  if (!FixedPcdGetBool (PcdSpiPanelTextOut) && (gST->ConIn != &mSerialTextIn)) {
    gST->ConIn = &mSerialTextIn;
  }
}

/**
  Wait-for-key notify: called by gBS->WaitForEvent on our WaitForKey event, so
  the UART can be polled exactly when a consumer is actually waiting for a key.
  This path does not depend on any timer firing.
**/
STATIC
VOID
EFIAPI
SerialKeyWaitNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT8   Byte;
  UINT32  Next;
  STATIC BOOLEAN WaitReported = FALSE;

  if (!WaitReported) {
    WaitReported = TRUE;
    SerialOut ("[k] wait-notify entered\r\n", 24);
  }

  while (SerialGetByte (&Byte)) {
    Next = (mRingHead + 1) % RX_RING_SIZE;
    if (Next != mRingTail) {
      mRing[mRingHead] = Byte;
      mRingHead        = Next;
    }
  }

  if (mRingHead != mRingTail) {
    gBS->SignalEvent (mKeyEvent);
  }
}

/**
  Poll the UART and signal WaitForKey when a byte is waiting.
**/
STATIC
VOID
ReassertSerialClocks (
  VOID
  )
{
  /*
   * Re-enable the GCC branches that feed the BLSP AHB bus, the UART apps clock
   * and the QUP4 SPI apps clock. If a boot-time clock vote expired, writing
   * these back restores console output and proves the CPU never stopped.
   */
  MmioWrite32 (BLSP1_AHB_CBCR, MmioRead32 (BLSP1_AHB_CBCR) | 0x1);
  MmioWrite32 (BLSP1_UART1_APPS_CBCR, MmioRead32 (BLSP1_UART1_APPS_CBCR) | 0x1);
  MmioWrite32 (GCC_BLSP1_QUP4_SPI_APPS_CBCR, MmioRead32 (GCC_BLSP1_QUP4_SPI_APPS_CBCR) | 0x1);
}

STATIC
VOID
EFIAPI
SerialKeyPollNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT8  Byte;
  UINT32 Next;
  STATIC BOOLEAN StatusShown = FALSE;
  STATIC UINT32  TickCount   = 0;

  /*
   * Heartbeat: proves the timer subsystem is still alive. A dot every second
   * shows exactly when the whole system stops scheduling.
   */
  TickCount++;
  if (FixedPcdGetBool (PcdReassertClocks)) {
    ReassertSerialClocks ();
  }

  if ((TickCount % 100) == 0) {
    SerialOut (".", 1);
  }

  if (!StatusShown) {
    StatusShown = TRUE;
    SerialOut ("[rx] uart status sr=0x", 22);
    SerialOutHex8 ((UINT8)(MmioRead32 (SERIAL_UART_SR) & 0xFF));
    SerialOut ("\r\n", 2);
  }

  /* Drain everything the UART has, log it, and queue it for the consumer. */
  while (SerialGetByte (&Byte)) {
    Next = (mRingHead + 1) % RX_RING_SIZE;
    if (Next != mRingTail) {
      mRing[mRingHead] = Byte;
      mRingHead        = Next;
    }

    SerialOut ("[rx] 0x", 7);
    SerialOutHex8 (Byte);
    SerialOut ("\r\n", 2);
  }

  if (mRingHead != mRingTail) {
    gBS->SignalEvent (mKeyEvent);
  }
}

STATIC
EFI_STATUS
EFIAPI
SerialTextInReset (
  IN EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  IN BOOLEAN                         ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

/**
  Translate one UART byte (plus a short ANSI escape sequence) into an EFI key.
**/
STATIC
EFI_STATUS
EFIAPI
SerialTextInReadKeyStroke (
  IN  EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  OUT EFI_INPUT_KEY                   *Key
  )
{
  UINT8  Byte;
  UINT8  Sequence[2];

  if (Key == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Key->ScanCode    = SCAN_NULL;
  Key->UnicodeChar = 0;

  if (!SerialRingPop (&Byte)) {
    /* Drain anything the timer has not picked up yet, then retry once. */
    UINT8   Extra;
    UINT32  Next;

    while (SerialGetByte (&Extra)) {
      Next = (mRingHead + 1) % RX_RING_SIZE;
      if (Next != mRingTail) {
        mRing[mRingHead] = Extra;
        mRingHead        = Next;
      }
    }

    if (!SerialRingPop (&Byte)) {
      return EFI_NOT_READY;
    }
  }

  if (Byte == 0x1B) {
    /* ESC [ A/B/C/D are the cursor keys the Shell uses. */
    if (SerialRingPop (&Sequence[0]) && (Sequence[0] == '[') &&
        SerialRingPop (&Sequence[1]))
    {
      switch (Sequence[1]) {
        case 'A':
          Key->ScanCode = SCAN_UP;
          return EFI_SUCCESS;
        case 'B':
          Key->ScanCode = SCAN_DOWN;
          return EFI_SUCCESS;
        case 'C':
          Key->ScanCode = SCAN_RIGHT;
          return EFI_SUCCESS;
        case 'D':
          Key->ScanCode = SCAN_LEFT;
          return EFI_SUCCESS;
        case 'H':
          Key->ScanCode = SCAN_HOME;
          return EFI_SUCCESS;
        case 'F':
          Key->ScanCode = SCAN_END;
          return EFI_SUCCESS;
        default:
          break;
      }
    }

    Key->UnicodeChar = 0x1B;
    return EFI_SUCCESS;
  }

  if ((Byte == 0x08) || (Byte == 0x7F)) {
    /* Both DEL and BS are reported as backspace. */
    Key->UnicodeChar = 0x08;
    return EFI_SUCCESS;
  }

  if ((Byte == 0x0D) || (Byte == 0x0A)) {
    Key->UnicodeChar = 0x0D;
    return EFI_SUCCESS;
  }

  Key->UnicodeChar = Byte;
  return EFI_SUCCESS;
}

STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL  mSerialTextIn = {
  SerialTextInReset,
  SerialTextInReadKeyStroke,
  &mKeyEvent
};

STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  mSerialTextOut = {
  SerialTextOutReset,
  SerialTextOutOutputString,
  SerialTextOutTestString,
  SerialTextOutQueryMode,
  SerialTextOutSetMode,
  SerialTextOutSetAttribute,
  SerialTextOutClearScreen,
  SerialTextOutSetCursorPosition,
  SerialTextOutEnableCursor,
  &mSerialTextOutMode
};

/**
  Bind the system console to the serial port once everyone else has finished.

  ConSplitter may install its own ConOut after this driver runs, so the pointer
  is re-applied right before BDS starts.

  @param  Event    The ReadyToBoot event.
  @param  Context  Unused.
**/
STATIC
VOID
EFIAPI
SerialTextOutReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gST->ConOut = &mSerialTextOut;
  gST->StdErr = &mSerialTextOut;
  SerialOut ("[SerialTextOutDxe] ConOut bound to UART\r\n", 41);
}

/**
  Entry point of the driver.

  @param  ImageHandle  Image handle of this driver.
  @param  SystemTable  Pointer to the EFI System Table.

  @retval EFI_SUCCESS  The console device was published.
**/
EFI_STATUS
EFIAPI
SerialTextOutEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &ImageHandle,
                  &gEfiSimpleTextOutProtocolGuid,
                  &mSerialTextOut,
                  &gEfiSimpleTextInProtocolGuid,
                  &mSerialTextIn,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  /* Marker GUID with a NULL interface marks this handle as a console device. */
  Status = gBS->InstallProtocolInterface (
                  &ImageHandle,
                  &gEfiConsoleOutDeviceGuid,
                  EFI_NATIVE_INTERFACE,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  /*
   * GRUB (and ConSplitter) only recognise an input device that carries the
   * ConsoleInDevice marker GUID, so publish it as well; without it the console
   * looks output-only and nothing can ever read a keystroke.
   */
  Status = gBS->InstallProtocolInterface (
                  &ImageHandle,
                  &gEfiConsoleInDeviceGuid,
                  EFI_NATIVE_INTERFACE,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  gST->ConOut = &mSerialTextOut;
  gST->StdErr = &mSerialTextOut;
  gST->ConIn  = &mSerialTextIn;

  /*
   * The UART has no interrupt wired into the DXE core, so WaitForKey is
   * signalled from a 10 ms polling timer instead.
   */
  /*
   * WaitForKey is an EVT_NOTIFY_WAIT event: its notify runs when a consumer
   * waits on it and polls the UART directly, so keystrokes work even if the
   * periodic timer never fires.
   */
  gBS->CreateEvent (
         EVT_NOTIFY_WAIT,
         TPL_NOTIFY,
         SerialKeyWaitNotify,
         NULL,
         &mKeyEvent
         );

  if (FixedPcdGetBool (PcdSerialConsoleTimers)) {
    Status = gBS->CreateEvent (
                    EVT_TIMER | EVT_NOTIFY_SIGNAL,
                    TPL_CALLBACK,
                    SerialKeyPollNotify,
                    NULL,
                    &mKeyPollTimer
                    );
    SerialOutStr ("[rx] timer event status=0x");
    SerialOutHex8 ((UINT8)(Status & 0xFF));
    SerialOutStr ("\r\n");
    if (!EFI_ERROR (Status)) {
      Status = gBS->SetTimer (mKeyPollTimer, TimerPeriodic, 100000);
      SerialOutStr ("[rx] set timer status=0x");
      SerialOutHex8 ((UINT8)(Status & 0xFF));
      SerialOutStr ("\r\n");
    }
  }

  /*
   * ConSplitterDxe binds after the drivers install their consoles and replaces
   * gST->ConOut. Re-claim it periodically so the Shell keeps writing to the
   * sequential UART console instead of the splitter's screen emulation.
   */
  if (FixedPcdGetBool (PcdSerialConsoleTimers) &&
      !EFI_ERROR (gBS->CreateEvent (
                           EVT_TIMER | EVT_NOTIFY_SIGNAL,
                           TPL_CALLBACK,
                           SerialConsoleReclaimNotify,
                           NULL,
                           &mConOutTimer
                           )))
  {
    /* 20 ms: fast enough to win against the splitter on the next write. */
    gBS->SetTimer (mConOutTimer, TimerPeriodic, 200000);
  }

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  SerialTextOutReadyToBoot,
                  NULL,
                  &gEfiEventReadyToBootGuid,
                  &mReadyToBootEvent
                  );

  SerialOut ("[SerialTextOutDxe] console published\r\n", 38);

  return Status;
}
