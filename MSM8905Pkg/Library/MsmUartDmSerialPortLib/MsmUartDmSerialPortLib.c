/** @file
  Serial port library for the Qualcomm UARTDM block on MSM8905 (BLSP UART1).

  lk2nd configures the UART for 115200 8N1 before chain-loading UEFI, so this
  instance deliberately leaves the configuration alone and only transmits.

  Copyright (c) 2026, the MSM8905 port contributors

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/IoLib.h>
#include <Library/SerialPortLib.h>

#ifndef MSM_UART_DM_BASE
#define MSM_UART_DM_BASE  0x78AF000U
#endif

/* BLSP-based UARTDM register block (see lk2nd platform/msm_shared/include/uart_dm.h) */
#define UART_DM_MR1               0x000
#define UART_DM_MR2               0x004
#define UART_DM_NO_CHARS_FOR_TX   0x040
#define UART_DM_CR                0x0A8
#define UART_DM_SR                0x0A4
#define UART_DM_TF                0x100
#define UART_DM_DMRX              0x034
#define UART_DM_RF                0x140

#define UART_DM_SR_TXRDY          (1U << 2)
#define UART_DM_SR_TXEMT          (1U << 3)
#define UART_DM_SR_RXRDY          (1U << 0)
#define UART_DM_SR_OVERRUN        (1U << 4)

/* CR: general command 3 = reset TX_READY interrupt */
#define UART_DM_GCMD_RES_TX_RDY   (3U << 8)
/* CR channel commands: RESET_ERR_STAT(3) is (3 << 4) | (0 << 11). */
#define UART_DM_CMD_RESET_ERR     (3U << 4)
#define UART_DM_CR_RX_ENABLE      1U
/* Bytes per RX transfer, matching lk2nd's default; re-armed after this many. */
#define UART_DM_DMRX_DEFAULT      0x220U

/*
 * RX state. The word FIFO hands out four characters at a time and packs them
 * little endian (first character in bits 7:0), so characters are buffered and
 * shifted out one by one.
 */
STATIC BOOLEAN  mRxInitialized = FALSE;
STATIC UINT32   mRxWord        = 0;
STATIC UINT32   mRxRemaining   = 0;
STATIC UINT32   mRxArmedBytes  = 0;

STATIC
VOID
UartRxInitialize (
  VOID
  )
{
  if (mRxInitialized) {
    return;
  }

  /* The bootloader only set up the transmit side; enable the receiver here. */
  MmioWrite32 (MSM_UART_DM_BASE + UART_DM_CR, UART_DM_CR_RX_ENABLE);
  MmioWrite32 (MSM_UART_DM_BASE + UART_DM_DMRX, UART_DM_DMRX_DEFAULT);
  mRxArmedBytes  = 0;
  mRxInitialized = TRUE;
}




/**
  Initialize the serial device hardware.

  The UART is already running when UEFI starts, so nothing to do.

  @retval RETURN_SUCCESS   The serial device was initialized.
**/
RETURN_STATUS
EFIAPI
SerialPortInitialize (
  VOID
  )
{
  return RETURN_SUCCESS;
}

/**
  Write data to the serial device.

  @param  Buffer           The pointers to the data.
  @param  NumberOfBytes    The number of bytes to write.

  @return The number of bytes written.
**/
UINTN
EFIAPI
SerialPortWrite (
  IN UINT8  *Buffer,
  IN UINTN  NumberOfBytes
  )
{
  UINTN   Index;
  UINTN   WordIndex;
  UINTN   Words;
  UINTN   Lane;
  UINT32  Spin;
  UINT32  Sr;
  UINT32  Word;

  if ((Buffer == NULL) || (NumberOfBytes == 0)) {
    return 0;
  }

  /*
   * Mirrors lk2nd's uart_dm write path: wait for the whole FIFO to drain, then
   * program the transfer length once and push four-character words.
   *
   * Programming NO_CHARS_FOR_TX and the CR reset for *every* character (the
   * previous implementation) aborts the transfer mid-flight and silently drops
   * bytes whenever more than a few characters are queued in a row, which is
   * exactly what the Shell does.
   */
  for (Spin = 0; Spin < 1000000; Spin++) {
    Sr = MmioRead32 (MSM_UART_DM_BASE + UART_DM_SR);
    if ((Sr & UART_DM_SR_TXEMT) != 0) {
      break;
    }
  }

  MmioWrite32 (MSM_UART_DM_BASE + UART_DM_NO_CHARS_FOR_TX, (UINT32)NumberOfBytes);
  MmioWrite32 (MSM_UART_DM_BASE + UART_DM_CR, UART_DM_GCMD_RES_TX_RDY);

  Words = (NumberOfBytes + 3) / 4;
  Index = 0;

  for (WordIndex = 0; WordIndex < Words; WordIndex++) {
    Word = 0;
    for (Lane = 0; Lane < 4; Lane++) {
      if (Index < NumberOfBytes) {
        Word |= (UINT32)Buffer[Index++] << (8 * Lane);
      }
    }

    for (Spin = 0; Spin < 1000000; Spin++) {
      Sr = MmioRead32 (MSM_UART_DM_BASE + UART_DM_SR);
      if ((Sr & UART_DM_SR_TXRDY) != 0) {
        break;
      }
    }

    MmioWrite32 (MSM_UART_DM_BASE + UART_DM_TF, Word);
  }

  return NumberOfBytes;
}

/**
  Read data from the serial device.

  @param  Buffer           The pointers to the data.
  @param  NumberOfBytes    The number of bytes to read.

  @return The number of bytes read.
**/
UINTN
EFIAPI
SerialPortRead (
  OUT UINT8  *Buffer,
  IN  UINTN  NumberOfBytes
  )
{
  UINTN   Read;
  UINT32  Sr;
  UINT8   Char;

  if ((Buffer == NULL) || (NumberOfBytes == 0)) {
    return 0;
  }

  UartRxInitialize ();

  Read = 0;
  while (Read < NumberOfBytes) {
    if (mRxRemaining == 0) {
      Sr = MmioRead32 (MSM_UART_DM_BASE + UART_DM_SR);
      if ((Sr & UART_DM_SR_RXRDY) == 0) {
        break;
      }

      if ((Sr & UART_DM_SR_OVERRUN) != 0) {
        /* Clear the error status so reception can resume. */
        MmioWrite32 (MSM_UART_DM_BASE + UART_DM_CR, UART_DM_CMD_RESET_ERR);
      }

      mRxWord     = MmioRead32 (MSM_UART_DM_BASE + UART_DM_RF);
      mRxRemaining = 4;
      mRxArmedBytes += 4;
      if (mRxArmedBytes >= UART_DM_DMRX_DEFAULT) {
        /* Start a fresh RX transfer; the counter saturates at DMRX. */
        MmioWrite32 (MSM_UART_DM_BASE + UART_DM_DMRX, UART_DM_DMRX_DEFAULT);
        mRxArmedBytes = 0;
      }
    }

    Char = (UINT8)(mRxWord & 0xFF);
    mRxWord >>= 8;
    if (mRxRemaining != 0) {
      mRxRemaining--;
    }

    /* The FIFO pads short transfers with zeros; a console never sends NUL. */
    if (Char == 0) {
      continue;
    }

    Buffer[Read++] = Char;
  }

  return Read;
}

/**
  Poll the serial device for input.

  @retval TRUE   Data is available.
  @retval FALSE  No data is available.
**/
BOOLEAN
EFIAPI
SerialPortPoll (
  VOID
  )
{
  UartRxInitialize ();

  if (mRxRemaining != 0) {
    return TRUE;
  }

  return (MmioRead32 (MSM_UART_DM_BASE + UART_DM_SR) & UART_DM_SR_RXRDY) != 0;
}

/**
  Set the control bits on a serial device.

  @param  Control  Control bits.

  @retval RETURN_SUCCESS  The control bits were set.
**/
RETURN_STATUS
EFIAPI
SerialPortSetControl (
  IN UINT32  Control
  )
{
  return RETURN_SUCCESS;
}

/**
  Retrieve the status of the control bits on a serial device.

  @param  Control  The control bits.

  @retval RETURN_SUCCESS  The control bits were read.
**/
RETURN_STATUS
EFIAPI
SerialPortGetControl (
  OUT UINT32  *Control
  )
{
  *Control = 0;
  return RETURN_SUCCESS;
}

/**
  Set the baud rate, receive FIFO depth, transmit/receive time out, parity,
  data bits, and stop bits on a serial device.

  @retval RETURN_UNSUPPORTED  The requested attributes are not supported.
**/
RETURN_STATUS
EFIAPI
SerialPortSetAttributes (
  IN OUT UINT64              *BaudRate,
  IN OUT UINT32              *ReceiveFifoDepth,
  IN OUT UINT32              *Timeout,
  IN OUT EFI_PARITY_TYPE     *Parity,
  IN OUT UINT8               *DataBits,
  IN OUT EFI_STOP_BITS_TYPE  *StopBits
  )
{
  return RETURN_UNSUPPORTED;
}
