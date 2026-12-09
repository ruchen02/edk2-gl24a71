/** @file
  Minimal polled driver for the BLSP1 QUP4 SPI controller (MSM8905).

  Ported from lk2nd's platform/msm_shared/spi_qup.c. The interrupt driven
  transfer path and the LK kernel glue are removed: this library only brings the
  controller up (AHB + SPI apps clocks, QUP/SPI register init) and lets the
  caller push bytes synchronously.

  Stage 1 (this file) only prepares the clocks and initialises the QUP/SPI
  registers, so the caller can verify that the block is reachable and clocked
  before any pin muxing or data transfer is attempted.

  Copyright (c) 2026, the MSM8905 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/LKEnvLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Chipset/qup.h>
#include <Chipset/blsp_qup.h>
#include <Chipset/gsbi.h>
#include <Platform/iomap.h>

#define QUP_SPI_BLSP_ID  1
#define QUP_SPI_QUP_ID   4

#define QUP_SPI_BASE     BLSP_QUP_BASE (QUP_SPI_BLSP_ID, QUP_SPI_QUP_ID)

/* GCC BLSP1 QUP4 SPI apps root clock generator fields. */
#define GCC_RCG_CMD_ROOT_EN       0x1
#define GCC_RCG_CFG_SRC_SEL_SHIFT 8
#define GCC_RCG_CFG_SRC_CXO       1      /* 19.2 MHz always-on crystal */
#define GCC_RCG_CFG_SRC_DIV_SHIFT 0

#define QUP_CLK_BRANCH_EN         0x1

STATIC BOOLEAN  mQupClocksOn;

/**
  Enable the BLSP1 AHB clock and the QUP4 SPI apps clock.
**/
STATIC
VOID
QupSpiClockEnable (
  VOID
  )
{
  UINT32  Value;

  /* BLSP1 AHB branch (register clock for the BLSP slave blocks). */
  Value = MmioRead32 (BLSP1_AHB_CBCR);
  MmioWrite32 (BLSP1_AHB_CBCR, Value | QUP_CLK_BRANCH_EN);

  /* QUP4 SPI apps root generator: source CXO, divider 1. */
  MmioWrite32 (
    GCC_BLSP1_QUP4_SPI_CFG_RCGR,
    (GCC_RCG_CFG_SRC_CXO << GCC_RCG_CFG_SRC_SEL_SHIFT) |
      (0 << GCC_RCG_CFG_SRC_DIV_SHIFT)
    );
  MmioWrite32 (GCC_BLSP1_QUP4_SPI_APPS_CMD_RCGR, GCC_RCG_CMD_ROOT_EN);

  /* Branch enable for the generated QUP4 SPI apps clock. */
  Value = MmioRead32 (GCC_BLSP1_QUP4_SPI_APPS_CBCR);
  MmioWrite32 (GCC_BLSP1_QUP4_SPI_APPS_CBCR, Value | QUP_CLK_BRANCH_EN);

  mQupClocksOn = TRUE;
}

STATIC
BOOLEAN
QupWaitStateValid (
  VOID
  )
{
  UINTN  Retries;

  Retries = 0xFFFF;
  while (--Retries != 0) {
    if ((MmioRead32 (QUP_SPI_BASE + QUP_STATE) & QUP_STATE_VALID) != 0) {
      return TRUE;
    }

    MicroSecondDelay (1);
  }

  return FALSE;
}

STATIC
BOOLEAN
QupSetState (
  IN UINT32  State
  )
{
  UINT32  Current;

  if (!QupWaitStateValid ()) {
    return FALSE;
  }

  Current = MmioRead32 (QUP_SPI_BASE + QUP_STATE);
  if (((Current & QUP_STATE_MASK) == QUP_PAUSE_STATE) &&
      (State == QUP_RESET_STATE))
  {
    /* Pause -> reset needs two writes of the clear bits. */
    MmioWrite32 (QUP_SPI_BASE + QUP_STATE, QUP_STATE_CLEAR_BITS);
    MmioWrite32 (QUP_SPI_BASE + QUP_STATE, QUP_STATE_CLEAR_BITS);
  } else {
    MmioWrite32 (
      QUP_SPI_BASE + QUP_STATE,
      (Current & ~QUP_STATE_MASK) | State
      );
  }

  return QupWaitStateValid ();
}

/**
  Initialise the QUP and SPI mini-core registers for SPI mode.

  @retval TRUE   The controller answered and reached the reset state.
  @retval FALSE  The controller did not respond (clocks or reset failed).
**/
BOOLEAN
EFIAPI
MsmQupSpiInit (
  VOID
  )
{
  if (!mQupClocksOn) {
    QupSpiClockEnable ();
  }

  if (!QupSetState (QUP_RESET_STATE)) {
    return FALSE;
  }

  MmioWrite32 (QUP_SPI_BASE + QUP_SW_RESET, 0x1);
  if (!QupWaitStateValid ()) {
    return FALSE;
  }

  if (!QupSetState (QUP_RESET_STATE)) {
    return FALSE;
  }

  MmioWrite32 (QUP_SPI_BASE + QUP_CONFIG, 0x0);
  MmioWrite32 (QUP_SPI_BASE + QUP_IO_MODES, 0x0);
  MmioWrite32 (QUP_SPI_BASE + QUP_OPERATIONAL, 0xFFF0);
  MmioWrite32 (QUP_SPI_BASE + QUP_ERROR_FLAGS, 0x7E);
  MmioWrite32 (QUP_SPI_BASE + QUP_TEST_CTRL, 0x0);
  MmioWrite32 (QUP_SPI_BASE + QUP_OPERATIONAL_MASK, 0x0);
  MmioWrite32 (QUP_SPI_BASE + QUP_MX_INPUT_CNT, 0x0);
  MmioWrite32 (QUP_SPI_BASE + QUP_MX_OUTPUT_CNT, 0x1);
  MmioWrite32 (QUP_SPI_BASE + QUP_MX_READ_CNT, 0x0);

  /* SPI mini-core: SPI mode, CS0, clock idle high, force CS off. */
  MmioWrite32 (QUP_SPI_BASE + QUP_CONFIG, 0x0);

  return TRUE;
}

/**
  Read the QUP hardware version register.

  @return Raw content of QUP_HW_VERSION.
**/
UINT32
EFIAPI
MsmQupSpiHwVersion (
  VOID
  )
{
  return MmioRead32 (QUP_SPI_BASE + QUP_HW_VERSION);
}

/**
  Read the QUP state register.

  @return Raw content of QUP_STATE.
**/
UINT32
EFIAPI
MsmQupSpiState (
  VOID
  )
{
  return MmioRead32 (QUP_SPI_BASE + QUP_STATE);
}

/* ---- Stage 2: pin mux and block-mode transfers ------------------------- */

/* SPI mini-core registers (platform/msm_shared/include/spi_qup.h in lk2nd). */
#define SPI_CONFIG                 0x0300
#define SPI_IO_CONTROL             0x0304
#define SPI_ERROR_FLAGS_EN         0x0020
#define SPI_DEASSERT_WAIT          0x0310

#define SPI_IO_C_NO_TRI_STATE      BIT(0)
#define SPI_IO_C_MX_CS_MODE        BIT(8)
#define SPI_IO_C_CS_SELECT_CS0     (0 << 2)
#define SPI_IO_C_CLK_IDLE_HIGH     BIT(10)
#define SPI_IO_C_FORCE_CS          BIT(11)

/* QUP IO modes: block mode for both directions. */
#define QUP_IO_MODES_BLOCK_BOTH    ((1U << OUTPUT_MODE_SHIFT) | (1U << INPUT_MODE_SHIFT))

#define TLMM_GPIO_CFG(gpio)        (TLMM_BASE_ADDR + 0x1000U * (gpio))

/* func 1 = BLSP1 QUP4 SPI, 16 mA drive, no pull, output disabled as GPIO. */
#define TLMM_SPI_FUNC_CFG          ((1U << 2) | (7U << 6))

STATIC BOOLEAN mQupConfigured;

/**
  Mux MOSI/MISO/CS/CLK (GPIO16..19) to the BLSP1 QUP4 SPI function.
**/
VOID
EFIAPI
MsmQupSpiConfigurePins (
  VOID
  )
{
  MmioWrite32 (TLMM_GPIO_CFG (16), TLMM_SPI_FUNC_CFG);
  MmioWrite32 (TLMM_GPIO_CFG (17), TLMM_SPI_FUNC_CFG);
  MmioWrite32 (TLMM_GPIO_CFG (19), TLMM_SPI_FUNC_CFG);
}

STATIC
VOID
QupSpiRegisterInit (
  VOID
  )
{
  MmioWrite32 (QUP_SPI_BASE + QUP_CONFIG, QUP_CONFIG_SPI_MODE);
  MmioWrite32 (QUP_SPI_BASE + SPI_CONFIG, 0);

  MmioWrite32 (
    QUP_SPI_BASE + SPI_IO_CONTROL,
    SPI_IO_C_NO_TRI_STATE | SPI_IO_C_CS_SELECT_CS0 | SPI_IO_C_CLK_IDLE_HIGH
    );
  MmioWrite32 (QUP_SPI_BASE + SPI_ERROR_FLAGS_EN, 0);
  MmioWrite32 (QUP_SPI_BASE + SPI_DEASSERT_WAIT, 0);
}

STATIC
BOOLEAN
QupSpiIoConfigBlock (
  IN UINT32  Length
  )
{
  UINT32  IoModes;
  UINT32  Config;

  if (!QupSetState (QUP_RESET_STATE)) {
    return FALSE;
  }

  QupSpiRegisterInit ();

  MmioWrite32 (QUP_SPI_BASE + QUP_MX_OUTPUT_CNT, Length);
  MmioWrite32 (QUP_SPI_BASE + QUP_MX_INPUT_CNT, 0);
  MmioWrite32 (QUP_SPI_BASE + QUP_MX_READ_CNT, 0);
  MmioWrite32 (QUP_SPI_BASE + QUP_MX_WRITE_CNT, 0);

  IoModes = MmioRead32 (QUP_SPI_BASE + QUP_IO_MODES);
  IoModes &= ~(INPUT_MODE_MASK | OUTPUT_MODE_MASK);
  IoModes |= QUP_IO_MODES_BLOCK_BOTH;
  IoModes |= QUP_IO_MODES_OUTPUT_BIT_SHIFT_EN;
  MmioWrite32 (QUP_SPI_BASE + QUP_IO_MODES, IoModes);

  Config = QUP_CONFIG_SPI_MODE | QUP_CONFIG_NO_INPUT | 7 /* 1 byte words */;
  MmioWrite32 (QUP_SPI_BASE + QUP_CONFIG, Config);

  MmioWrite32 (QUP_SPI_BASE + QUP_OPERATIONAL_MASK, 0);
  return TRUE;
}

STATIC
UINT32
QupSpiFifoWriteFrom (
  IN  CONST UINT8  *Buffer,
  IN  UINT32       Length,
  IN  UINT32       Written
  )
{
  UINT32  Index;
  UINT32  Word;
  UINT32  Operational;
  UINT32  Count;

  /* Fill the output FIFO as far as it accepts data. */
  Count = 0;
  while (Written < Length) {
    Operational = MmioRead32 (QUP_SPI_BASE + QUP_OPERATIONAL);
    if ((Operational & QUP_OP_OUT_FIFO_FULL) != 0) {
      break;
    }

    Word  = Buffer[Written];
    Word |= (Written + 1 < Length) ? ((UINT32)Buffer[Written + 1] << 8) : 0;
    Word |= (Written + 2 < Length) ? ((UINT32)Buffer[Written + 2] << 16) : 0;
    Word |= (Written + 3 < Length) ? ((UINT32)Buffer[Written + 3] << 24) : 0;
    MmioWrite32 (QUP_SPI_BASE + QUP_OUTPUT_FIFO_BASE, Word);

    for (Index = 0; (Index < 4) && (Written < Length); Index++) {
      Written++;
    }

    Count += 4;
  }

  return Written;
}

/**
  One QUP block transfer, capped by the caller to a manageable size.
**/
STATIC
BOOLEAN
QupTransferChunk (
  IN CONST UINT8  *Buffer,
  IN UINT32       Length
  )
{
  UINTN   Retries;
  UINT32  Written;
  UINT32  Before;
  UINT32  Operational;

  if (!QupSpiIoConfigBlock (Length)) {
    return FALSE;
  }

  if (!QupSetState (QUP_RUN_STATE)) {
    return FALSE;
  }

  Retries = 0xFFFF;
  while (--Retries != 0) {
    if (MmioRead32 (QUP_SPI_BASE + QUP_MX_OUTPUT_CNT) ==
        MmioRead32 (QUP_SPI_BASE + QUP_MX_OUTPUT_CNT_CURRENT))
    {
      break;
    }
  }

  Written = 0;
  Retries = 0xFFFFF;
  while ((Written < Length) && (--Retries != 0)) {
    if (!QupSetState (QUP_PAUSE_STATE)) {
      return FALSE;
    }

    Before  = Written;
    Written = QupSpiFifoWriteFrom (Buffer, Length, Written);

    if (!QupSetState (QUP_RUN_STATE)) {
      return FALSE;
    }

    if (Written == Before) {
      MicroSecondDelay (10);
    }
  }

  Retries = 0xFFFFF;
  while (--Retries != 0) {
    Operational = MmioRead32 (QUP_SPI_BASE + QUP_OPERATIONAL);
    if ((Operational & QUP_OP_OUT_FIFO_NOT_EMPTY) == 0) {
      break;
    }

    MicroSecondDelay (1);
  }

  QupSetState (QUP_RESET_STATE);
  return (Written == Length);
}

/**
  Write bytes out of the SPI link, chunked so each block transfer stays small.
**/
BOOLEAN
EFIAPI
MsmQupSpiWrite (
  IN CONST UINT8  *Buffer,
  IN UINT32       Length
  )
{
  UINT32  Offset;
  UINT32  Chunk;
  BOOLEAN Ok;

  if ((Buffer == NULL) || (Length == 0)) {
    return FALSE;
  }

  if (!mQupConfigured) {
    MsmQupSpiConfigurePins ();
    mQupConfigured = TRUE;
  }

  Offset = 0;
  while (Offset < Length) {
    Chunk = ((Length - Offset) > 4096) ? 4096 : (Length - Offset);
    Ok    = QupTransferChunk (Buffer + Offset, Chunk);
    DEBUG ((
      DEBUG_ERROR,
      "qup: chunk off=%d len=%d ok=%d op=0x%x state=0x%x\n",
      Offset,
      Chunk,
      (UINT32)Ok,
      MmioRead32 (QUP_SPI_BASE + QUP_OPERATIONAL),
      MmioRead32 (QUP_SPI_BASE + QUP_STATE)
      ));
    Offset += Chunk;

    if (!Ok) {
      return FALSE;
    }
  }

  return TRUE;
}

UINT32
EFIAPI
MsmQupSpiOperational (
  VOID
  )
{
  return MmioRead32 (QUP_SPI_BASE + QUP_OPERATIONAL);
}

UINT32
EFIAPI
MsmQupSpiErrorFlags (
  VOID
  )
{
  return MmioRead32 (QUP_SPI_BASE + QUP_ERROR_FLAGS);
}
