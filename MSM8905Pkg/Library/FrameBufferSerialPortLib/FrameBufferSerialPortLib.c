#include <PiDxe.h>
#include <Library/TimerLib.h>

#include <Library/ArmLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/HobLib.h>
#include <Library/IoLib.h>
#include <Library/SerialPortLib.h>

#include <Resources/font5x12.h>
#include <Resources/FbColor.h>

#include "FrameBufferSerialPortLib.h"

// 1000000 = 1s
//  500000 = 0.5s
//  100000 = 0.1s
UINTN delay = 50; // 0.03s

FBCON_POSITION m_Position;
FBCON_POSITION m_MaxPosition;
FBCON_COLOR m_Color;
BOOLEAN m_Initialized = FALSE;
STATIC BOOLEAN mGc9305Initialized = FALSE;

UINTN gWidth = FixedPcdGet32(PcdMipiFrameBufferWidth);
// Reserve half screen for output
UINTN gHeight = FixedPcdGet32(PcdMipiFrameBufferHeight);
UINTN gBpp = FixedPcdGet32(PcdMipiFrameBufferPixelBpp);

#define GC9305_QUP_BASE       0x078B9000
#define GC9305_BACKLIGHT_GPIO 1
#define GC9305_BACKLIGHT_ALT_GPIO 37
#define GC9305_BACKLIGHT_PM660_GPIO 60
#define GC9305_RESET_GPIO     25
#define GC9305_SPI_FIRST_GPIO 16
#define GC9305_SPI_CS_GPIO    18
#define GC9305_DC_GPIO        110
#define TLMM_BASE             0x01000000
#define TLMM_GPIO_CTL_SIZE    0x10
#define TLMM_GPIO_CTL_OFFSET  0x1000
#define TLMM_GPIO_IO_OFFSET   0x1004
#define GPIO_OUT_BIT          1

#define QUP_CONFIG            0x000
#define QUP_STATE             0x004
#define QUP_IO_MODES          0x008
#define QUP_SW_RESET          0x00C
#define QUP_OPERATIONAL       0x018
#define QUP_ERROR_FLAGS       0x01C
#define QUP_ERROR_FLAGS_EN    0x020
#define QUP_TEST_CTRL         0x024
#define QUP_OPERATIONAL_MASK  0x028
#define QUP_MX_OUTPUT_CNT     0x100
#define QUP_MX_OUTPUT_CURRENT 0x104
#define QUP_OUTPUT_FIFO       0x110
#define QUP_MX_WRITE_CNT      0x150
#define QUP_MX_READ_CNT       0x208
#define SPI_IO_CONTROL        0x304
#define SPI_DEASSERT_WAIT     0x310

#define QUP_STATE_VALID       BIT2
#define QUP_STATE_MASK        3
#define QUP_STATE_CLEAR_BITS  2
#define QUP_RUN_STATE         1
#define QUP_RESET_STATE       0
#define QUP_PAUSE_STATE       3
#define QUP_CONFIG_SPI_MODE   BIT8
#define QUP_CONFIG_NO_INPUT   BIT7
#define QUP_OUT_SERVICE_FLAG  BIT8
#define QUP_OUT_FIFO_FULL     BIT6
#define QUP_OUTPUT_BLOCK      (1 << 10)
#define QUP_INPUT_BLOCK       (1 << 12)
#define QUP_OUTPUT_BIT_SHIFT  BIT16

#define SPI_NO_TRI_STATE      BIT0
#define SPI_MX_CS_MODE        BIT8
#define SPI_CLK_IDLE_HIGH     BIT10
#define SPI_FORCE_CS          BIT11
#define SPI_MAX_CHUNK         0xFFF8
#define SPI_TIMEOUT           0xFFFFF

// Module-used internal routine
void FbConPutCharWithFactor
(
	char c,
	int type,
	unsigned scale_factor
);

void FbConDrawglyph
(
	char *pixels,
	unsigned stride,
	unsigned bpp,
	unsigned *glyph,
	unsigned scale_factor
);

void FbConReset(void);
void FbConScrollUp(void);
void FbConFlush(void);

STATIC VOID Gc9305ConfigureIo(VOID);
STATIC VOID Gc9305ConfigureGpio(UINTN Gpio, UINTN Function, UINTN DriveStrength);
STATIC EFI_STATUS Gc9305SpiWriteChunk(
  CONST UINT8 *Buffer,
  UINTN Length,
  UINTN BytesPerWord
  );

STATIC
VOID
Gc9305SetGpio (
  IN UINTN  Gpio,
  IN UINTN  Data
  )
{
  UINT32 Io = MmioRead32(
    TLMM_BASE + TLMM_GPIO_IO_OFFSET +
    TLMM_GPIO_CTL_SIZE * Gpio
    );
  Io = Data ? Io | BIT1 : Io & ~BIT1;
  MmioWrite32(
    TLMM_BASE + TLMM_GPIO_IO_OFFSET +
    TLMM_GPIO_CTL_SIZE * Gpio,
    Io
    );
}

typedef struct {
  UINT8 Length;
  UINT8 DelayMs;
  UINT8 Data[7];
} GC9305_COMMAND;

STATIC CONST GC9305_COMMAND mGc9305OnCommands[] = {
  {1, 0, {0xFE}},
  {1, 0, {0xEF}},
  {2, 0, {0x36, 0x48}},
  {2, 0, {0x3A, 0x05}},
  {2, 0, {0x35, 0x00}},
  {3, 0, {0x44, 0x00, 0x14}},
  {3, 0, {0xA4, 0x44, 0x44}},
  {3, 0, {0xA5, 0x42, 0x42}},
  {3, 0, {0xAA, 0x88, 0x88}},
  {3, 0, {0xE8, 0x12, 0x40}},
  {3, 0, {0xE3, 0x01, 0x10}},
  {2, 0, {0xFF, 0x61}},
  {2, 0, {0xAC, 0x00}},
  {3, 0, {0xA6, 0x2A, 0x2A}},
  {3, 0, {0xA7, 0x2B, 0x2B}},
  {3, 0, {0xA8, 0x18, 0x18}},
  {3, 0, {0xA9, 0x2A, 0x2A}},
  {2, 0, {0xAD, 0x33}},
  {2, 0, {0xAF, 0x55}},
  {2, 0, {0xAE, 0x2B}},
  {5, 0, {0x2A, 0x00, 0x00, 0x00, 0xEF}},
  {5, 0, {0x2B, 0x00, 0x00, 0x01, 0x3F}},
  {1, 0, {0x2C}},
  {7, 0, {0xF0, 0x02, 0x02, 0x00, 0x08, 0x0C, 0x10}},
  {7, 0, {0xF1, 0x01, 0x00, 0x00, 0x14, 0x1D, 0x0E}},
  {7, 0, {0xF2, 0x10, 0x09, 0x37, 0x04, 0x04, 0x48}},
  {7, 0, {0xF3, 0x10, 0x0B, 0x3F, 0x05, 0x05, 0x4E}},
  {7, 0, {0xF4, 0x0D, 0x19, 0x17, 0x1D, 0x1E, 0x0F}},
  {7, 0, {0xF5, 0x06, 0x12, 0x13, 0x1A, 0x1B, 0x0F}},
  {1, 120, {0x11}},
  {1, 50, {0x29}},
  {1, 0, {0x2C}},
};

STATIC
EFI_STATUS
Gc9305PanelOn (
  VOID
  )
{
  UINTN Index;
  CONST GC9305_COMMAND *Command;
  EFI_STATUS Status;

  Gc9305ConfigureIo();
  Gc9305ConfigureGpio(GC9305_RESET_GPIO, 0, 2);
  MmioOr32(
    TLMM_BASE + TLMM_GPIO_CTL_OFFSET +
    TLMM_GPIO_CTL_SIZE * GC9305_RESET_GPIO,
    BIT9
    );
  Gc9305SetGpio(GC9305_RESET_GPIO, TRUE);
  MicroSecondDelay(20000);
  Gc9305SetGpio(GC9305_RESET_GPIO, FALSE);
  MicroSecondDelay(2000);
  Gc9305SetGpio(GC9305_RESET_GPIO, TRUE);
  MicroSecondDelay(20000);
  for (Index = 0; Index < ARRAY_SIZE(mGc9305OnCommands); Index++) {
    Command = &mGc9305OnCommands[Index];
    Gc9305SetGpio(GC9305_DC_GPIO, FALSE);
    Status = Gc9305SpiWriteChunk(Command->Data, 1, 1);
    if (EFI_ERROR(Status)) {
      return Status;
    }
    if (Command->Length > 1) {
      Gc9305SetGpio(GC9305_DC_GPIO, TRUE);
      Status = Gc9305SpiWriteChunk(
        Command->Data + 1,
        Command->Length - 1,
        1
        );
      if (EFI_ERROR(Status)) {
        return Status;
      }
    }
    if (Command->DelayMs != 0) {
      MicroSecondDelay(Command->DelayMs * 1000);
    }
  }
  return EFI_SUCCESS;
}

STATIC
VOID
Gc9305ConfigureGpio (
  IN UINTN Gpio,
  IN UINTN Function,
  IN UINTN DriveStrength
  )
{
  UINTN  Address = TLMM_BASE + TLMM_GPIO_CTL_OFFSET +
    TLMM_GPIO_CTL_SIZE * Gpio;
  UINT32 Value = MmioRead32(Address);

  Value &= ~((0xFULL << 2) | (0x7UL << 6) | 0x3UL);
  Value |= (Function << 2);
  Value |= ((DriveStrength / 2 - 1) << 6);
  MmioWrite32(Address, Value);
}

STATIC
VOID
Gc9305ConfigureIo (
  VOID
  )
{
  UINTN Timeout = SPI_TIMEOUT;

  MmioOr32(0x01845004, BIT10);
  MmioWrite32(0x0180602C, 0);
  MmioWrite32(0x01806030, 0);
  MmioWrite32(0x01806034, 0);
  MmioWrite32(0x01806028, 0x11F);
  MmioOr32(0x01806024, BIT0);
  while ((MmioRead32(0x01806024) & BIT0) != 0 && Timeout--) ;

  MmioOr32(0x01801008, BIT0);
  MmioOr32(0x0180601C, BIT0);
  Timeout = SPI_TIMEOUT;
  while ((MmioRead32(0x0180601C) & BIT31) != 0 && Timeout--) ;

  Gc9305ConfigureGpio(GC9305_SPI_FIRST_GPIO, 1, 12);
  Gc9305ConfigureGpio(GC9305_SPI_FIRST_GPIO + 1, 1, 12);
  Gc9305ConfigureGpio(GC9305_SPI_CS_GPIO, 1, 2);
  Gc9305ConfigureGpio(GC9305_SPI_FIRST_GPIO + 3, 1, 12);
  Gc9305ConfigureGpio(GC9305_DC_GPIO, 0, 8);
  Gc9305ConfigureGpio(GC9305_BACKLIGHT_GPIO, 0, 2);
  Gc9305ConfigureGpio(GC9305_BACKLIGHT_ALT_GPIO, 0, 2);
  Gc9305ConfigureGpio(GC9305_BACKLIGHT_PM660_GPIO, 0, 2);
  MmioOr32(
    TLMM_BASE + TLMM_GPIO_CTL_OFFSET +
    TLMM_GPIO_CTL_SIZE * GC9305_DC_GPIO,
    BIT9
    );
  MmioOr32(
    TLMM_BASE + TLMM_GPIO_CTL_OFFSET +
    TLMM_GPIO_CTL_SIZE * GC9305_BACKLIGHT_GPIO,
    BIT9
    );
  MmioOr32(
    TLMM_BASE + TLMM_GPIO_CTL_OFFSET +
    TLMM_GPIO_CTL_SIZE * GC9305_BACKLIGHT_ALT_GPIO,
    BIT9
    );
  MmioOr32(
    TLMM_BASE + TLMM_GPIO_CTL_OFFSET +
    TLMM_GPIO_CTL_SIZE * GC9305_BACKLIGHT_PM660_GPIO,
    BIT9
    );
  Gc9305SetGpio(GC9305_DC_GPIO, TRUE);
  Gc9305SetGpio(GC9305_BACKLIGHT_GPIO, TRUE);
  Gc9305SetGpio(GC9305_BACKLIGHT_ALT_GPIO, TRUE);
  Gc9305SetGpio(GC9305_BACKLIGHT_PM660_GPIO, TRUE);
}

STATIC
VOID
Gc9305SetState (
  IN UINT32 State
  )
{
  UINT32 Value;
  UINTN Timeout = SPI_TIMEOUT;

  while ((MmioRead32(GC9305_QUP_BASE + QUP_STATE) & QUP_STATE_VALID) == 0 &&
    Timeout--) ;
  if (Timeout == 0) {
    return;
  }
  Value = MmioRead32(GC9305_QUP_BASE + QUP_STATE);
  if ((Value & QUP_STATE_MASK) == QUP_PAUSE_STATE &&
      State == QUP_RESET_STATE) {
    MmioWrite32(GC9305_QUP_BASE + QUP_STATE, QUP_STATE_CLEAR_BITS);
    MmioWrite32(GC9305_QUP_BASE + QUP_STATE, QUP_STATE_CLEAR_BITS);
  } else {
    MmioWrite32(
      GC9305_QUP_BASE + QUP_STATE,
      (Value & ~QUP_STATE_MASK) | State
      );
  }
  Timeout = SPI_TIMEOUT;
  while ((MmioRead32(GC9305_QUP_BASE + QUP_STATE) & QUP_STATE_VALID) == 0 &&
    Timeout--) ;
}

STATIC
EFI_STATUS
Gc9305SpiWriteChunk (
  IN CONST UINT8  *Buffer,
  IN UINTN         Length,
  IN UINTN         BytesPerWord
  )
{
  UINTN  Offset = 0;
  UINT32 Operational;
  UINTN  Timeout;

  Gc9305SetState(QUP_RESET_STATE);
  MmioWrite32(GC9305_QUP_BASE + QUP_SW_RESET, 1);
  Gc9305SetState(QUP_RESET_STATE);

  MmioWrite32(GC9305_QUP_BASE + QUP_CONFIG, QUP_CONFIG_SPI_MODE);
  MmioWrite32(
    GC9305_QUP_BASE + SPI_IO_CONTROL,
    SPI_NO_TRI_STATE | SPI_MX_CS_MODE |
    SPI_CLK_IDLE_HIGH | SPI_FORCE_CS
    );
  MmioWrite32(GC9305_QUP_BASE + QUP_OPERATIONAL, 0xFFF0);
  MmioWrite32(GC9305_QUP_BASE + QUP_ERROR_FLAGS, 0x7E);
  MmioWrite32(GC9305_QUP_BASE + QUP_TEST_CTRL, 0);
  MmioWrite32(GC9305_QUP_BASE + QUP_OPERATIONAL_MASK, 0);
  MmioWrite32(GC9305_QUP_BASE + 0x0200, 0);
  MmioWrite32(GC9305_QUP_BASE + QUP_MX_READ_CNT, 0);
  MmioWrite32(GC9305_QUP_BASE + SPI_DEASSERT_WAIT, 0);
  MmioWrite32(
    GC9305_QUP_BASE + QUP_MX_OUTPUT_CNT,
    Length / BytesPerWord
    );
  MmioWrite32(GC9305_QUP_BASE + QUP_MX_WRITE_CNT, 0);
  MmioWrite32(
    GC9305_QUP_BASE + QUP_IO_MODES,
    QUP_OUTPUT_BLOCK | QUP_INPUT_BLOCK | QUP_OUTPUT_BIT_SHIFT
    );
  MmioWrite32(
    GC9305_QUP_BASE + QUP_CONFIG,
    QUP_CONFIG_SPI_MODE | QUP_CONFIG_NO_INPUT |
    ((BytesPerWord * 8) - 1)
    );

  Gc9305SetGpio(GC9305_DC_GPIO, TRUE);
  Gc9305SetState(QUP_RUN_STATE);

  Timeout = SPI_TIMEOUT;
  while (MmioRead32(GC9305_QUP_BASE + QUP_MX_OUTPUT_CURRENT) == 0 &&
    Timeout--) ;
  if (Timeout == 0) {
    return EFI_TIMEOUT;
  }
  Timeout = SPI_TIMEOUT;
  while (MmioRead32(GC9305_QUP_BASE + QUP_MX_OUTPUT_CURRENT) != 0 &&
    Timeout--) {
    Operational = MmioRead32(GC9305_QUP_BASE + QUP_OPERATIONAL);
    MmioWrite32(
      GC9305_QUP_BASE + QUP_OPERATIONAL,
      Operational & ~QUP_OUT_SERVICE_FLAG
      );
    Gc9305SetState(QUP_PAUSE_STATE);
    Timeout = SPI_TIMEOUT;
    while (Offset < Length &&
      (MmioRead32(GC9305_QUP_BASE + QUP_OPERATIONAL) &
        QUP_OUT_FIFO_FULL) == 0 &&
      Timeout--) {
      UINT32 Word = 0;
      UINTN Byte;
      for (Byte = 0; Byte < BytesPerWord; Byte++) {
        Word |= (UINT32)Buffer[Offset + Byte] << (Byte * 8);
      }
      MmioWrite32(GC9305_QUP_BASE + QUP_OUTPUT_FIFO, Word);
      Offset += BytesPerWord;
    }
    if (Timeout == 0 && Offset < Length) {
      return EFI_TIMEOUT;
    }
    Gc9305SetState(QUP_RUN_STATE);
  }
  if (Timeout == 0) {
    return EFI_TIMEOUT;
  }

  Gc9305SetState(QUP_RESET_STATE);
  return Offset == Length ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

STATIC
VOID
Gc9305Flush (
  VOID
  )
{
  CONST UINT8 *Framebuffer =
    (CONST UINT8 *)(UINTN)FixedPcdGet32(PcdMipiFrameBufferAddress);
  UINTN Length = gWidth * gHeight * (gBpp / 8);
  UINTN Offset = 0;
  UINTN Chunk;

  Gc9305ConfigureIo();
  while (Offset < Length) {
    Chunk = MIN(SPI_MAX_CHUNK, Length - Offset);
    if ((Chunk & 1) != 0) {
      Chunk--;
    }
    if (Gc9305SpiWriteChunk(Framebuffer + Offset, Chunk, 2) != EFI_SUCCESS) {
      return;
    }
    Offset += Chunk;
  }
}

RETURN_STATUS
EFIAPI
SerialPortInitialize
(
	VOID
)
{
	UINTN InterruptState = 0;

	// Prevent dup initialization
	if (m_Initialized) return RETURN_SUCCESS;

	// Interrupt Disable
	InterruptState = ArmGetInterruptState();
	ArmDisableInterrupts();

	// Reset console. GC9305 initialization is intentionally deferred until
	// the console actually receives output, avoiding an early boot deadlock.
	FbConReset();

	// Set flag
	m_Initialized = TRUE;

	if (InterruptState) ArmEnableInterrupts();
	return RETURN_SUCCESS;
}

void ResetFb(void)
{
	// Clear current screen.
	char* Pixels = (void*)FixedPcdGet32(PcdMipiFrameBufferAddress);
	UINTN BgColor = FB_BGRA8888_BLACK;

	// Set to black color.
	for (UINTN i = 0; i < gWidth; i++)
	{
		for (UINTN j = 0; j < gHeight; j++)
		{
			BgColor = FB_BGRA8888_BLACK;
			// Set pixel bit
			for (UINTN p = 0; p < (gBpp / 8); p++)
			{
				*Pixels = (unsigned char)BgColor;
				BgColor = BgColor >> 8;
				Pixels++;
			}
		}
	}
}

void FbConReset(void)
{
	// Reset position.
	m_Position.x = 0;
	m_Position.y = 0;

	// Calc max position.
	m_MaxPosition.x = gWidth / (FONT_WIDTH + 1);
	m_MaxPosition.y = (gHeight - 1) / FONT_HEIGHT;

	// Reset color.
	m_Color.Foreground = FB_BGRA8888_WHITE;
	m_Color.Background = FB_BGRA8888_BLACK;
}

void FbConPutCharWithFactor
(
	char c,
	int type,
	unsigned scale_factor
)
{
	char* Pixels;

	if (!m_Initialized) return;

paint:

	if ((unsigned char)c > 127) return;

	if ((unsigned char)c < 32)
	{
		if (c == '\n')
		{
			goto newline;
		}
		else if (c == '\r')
		{
			m_Position.x = 0;
			return;
		}
		else
		{
			return;
		}
	}

	// Save some space
	if (m_Position.x == 0 && (unsigned char)c == ' ' &&
		type != FBCON_SUBTITLE_MSG &&
		type != FBCON_TITLE_MSG)
		return;

	BOOLEAN intstate = ArmGetInterruptState();
	ArmDisableInterrupts();

	Pixels = (void*)FixedPcdGet32(PcdMipiFrameBufferAddress);
	Pixels += m_Position.y * ((gBpp / 8) * FONT_HEIGHT * gWidth);
	Pixels += m_Position.x * scale_factor * ((gBpp / 8) * (FONT_WIDTH + 1));

	FbConDrawglyph(
		Pixels,
		gWidth,
		(gBpp / 8),
		font5x12 + (c - 32) * 2,
		scale_factor);

	m_Position.x++;

	if (m_Position.x >= (int)(m_MaxPosition.x / scale_factor)) goto newline;

	if (intstate) ArmEnableInterrupts();
	return;

newline:
	//  delay....
	MicroSecondDelay( delay ); 

	m_Position.y += scale_factor;
	m_Position.x = 0;
	if (m_Position.y >= m_MaxPosition.y - scale_factor)
	{
		ResetFb();
		FbConFlush();
		m_Position.y = 0;

		if (intstate) ArmEnableInterrupts();
		goto paint;
	}
	else
	{
		FbConFlush();
		if (intstate) ArmEnableInterrupts();
	}

}

void FbConDrawglyph
(
	char *pixels,
	unsigned stride,
	unsigned bpp,
	unsigned *glyph,
	unsigned scale_factor
)
{
	char *bg_pixels = pixels;
	unsigned x, y, i, j, k;
	unsigned data, temp;
	unsigned int fg_color = m_Color.Foreground;
	unsigned int bg_color = m_Color.Background;
	stride -= FONT_WIDTH * scale_factor;

	for (y = 0; y < FONT_HEIGHT / 2; ++y)
	{
		for (i = 0; i < scale_factor; i++)
		{
			for (x = 0; x < FONT_WIDTH; ++x)
			{
				for (j = 0; j < scale_factor; j++)
				{
					bg_color = m_Color.Background;
					for (k = 0; k < bpp; k++)
					{
						*bg_pixels = (unsigned char)bg_color;
						bg_color = bg_color >> 8;
						bg_pixels++;
					}
				}
			}
			bg_pixels += (stride * bpp);
		}
	}

	for (y = 0; y < FONT_HEIGHT / 2; ++y)
	{
		for (i = 0; i < scale_factor; i++)
		{
			for (x = 0; x < FONT_WIDTH; ++x)
			{
				for (j = 0; j < scale_factor; j++)
				{
					bg_color = m_Color.Background;
					for (k = 0; k < bpp; k++)
					{
						*bg_pixels = (unsigned char)bg_color;
						bg_color = bg_color >> 8;
						bg_pixels++;
					}
				}
			}
			bg_pixels += (stride * bpp);
		}
	}

	data = glyph[0];
	for (y = 0; y < FONT_HEIGHT / 2; ++y)
	{
		temp = data;
		for (i = 0; i < scale_factor; i++)
		{
			data = temp;
			for (x = 0; x < FONT_WIDTH; ++x)
			{
				if (data & 1)
				{
					for (j = 0; j < scale_factor; j++)
					{
						fg_color = m_Color.Foreground;
						for (k = 0; k < bpp; k++)
						{
							*pixels = (unsigned char)fg_color;
							fg_color = fg_color >> 8;
							pixels++;
						}
					}
				}
				else
				{
					for (j = 0; j < scale_factor; j++)
					{
						pixels = pixels + bpp;
					}
				}
				data >>= 1;
			}
			pixels += (stride * bpp);
		}
	}

	data = glyph[1];
	for (y = 0; y < FONT_HEIGHT / 2; ++y)
	{
		temp = data;
		for (i = 0; i < scale_factor; i++)
		{
			data = temp;
			for (x = 0; x < FONT_WIDTH; ++x)
			{
				if (data & 1)
				{
					for (j = 0; j < scale_factor; j++)
					{
						fg_color = m_Color.Foreground;
						for (k = 0; k < bpp; k++)
						{
							*pixels = (unsigned char)fg_color;
							fg_color = fg_color >> 8;
							pixels++;
						}
					}
				}
				else
				{
					for (j = 0; j < scale_factor; j++)
					{
						pixels = pixels + bpp;
					}
				}
				data >>= 1;
			}
			pixels += (stride * bpp);
		}
	}
}

/* TODO: Take stride into account */
void FbConScrollUp(void)
{
	unsigned short *dst = (void*)FixedPcdGet32(PcdMipiFrameBufferAddress);
	unsigned short *src = dst + (gWidth * FONT_HEIGHT);
	unsigned count = gWidth * (gHeight - FONT_HEIGHT);

	while (count--)
	{
		*dst++ = *src++;
	}

	count = gWidth * FONT_HEIGHT;
	while (count--)
	{
		*dst++ = m_Color.Background;
	}

	FbConFlush();
}

void FbConFlush(void)
{
	unsigned total_x, total_y;
	unsigned bytes_per_bpp;

	total_x = gWidth;
	total_y = gHeight;
	bytes_per_bpp = (gBpp / 8);

	WriteBackInvalidateDataCacheRange(
		(void*)FixedPcdGet32(PcdMipiFrameBufferAddress),
		(total_x * total_y * bytes_per_bpp)
	);
}

EFI_STATUS
EFIAPI
Gc9305InitializeAndFlush (
  VOID
  )
{
  EFI_STATUS Status;

  if (mGc9305Initialized) {
    Gc9305Flush();
    return EFI_SUCCESS;
  }
  Status = Gc9305PanelOn();
  if (!EFI_ERROR(Status)) {
    mGc9305Initialized = TRUE;
    Gc9305Flush();
  }
  return Status;
}

UINTN
EFIAPI
SerialPortWrite
(
	IN UINT8     *Buffer,
	IN UINTN     NumberOfBytes
)
{
	UINT8* CONST Final = &Buffer[NumberOfBytes];
	UINTN  InterruptState = ArmGetInterruptState();
	ArmDisableInterrupts();

	while (Buffer < Final)
	{
		FbConPutCharWithFactor(*Buffer++, FBCON_COMMON_MSG, SCALE_FACTOR);
	}

	if (InterruptState) ArmEnableInterrupts();
	return NumberOfBytes;
}

UINTN
EFIAPI
SerialPortWriteCritical
(
	IN UINT8     *Buffer,
	IN UINTN     NumberOfBytes
)
{
	UINT8* CONST Final = &Buffer[NumberOfBytes];
	UINTN  CurrentForeground = m_Color.Foreground;
	UINTN  InterruptState = ArmGetInterruptState();

	ArmDisableInterrupts();
	m_Color.Foreground = FB_BGRA8888_YELLOW;

	while (Buffer < Final)
	{
		FbConPutCharWithFactor(*Buffer++, FBCON_COMMON_MSG, SCALE_FACTOR);
	}

	m_Color.Foreground = CurrentForeground;

	if (InterruptState) ArmEnableInterrupts();
	return NumberOfBytes;
}

UINTN
EFIAPI
SerialPortRead
(
	OUT UINT8     *Buffer,
	IN  UINTN     NumberOfBytes
)
{
	return 0;
}

BOOLEAN
EFIAPI
SerialPortPoll
(
	VOID
)
{
	return FALSE;
}

RETURN_STATUS
EFIAPI
SerialPortSetControl
(
	IN UINT32 Control
)
{
	return RETURN_UNSUPPORTED;
}

RETURN_STATUS
EFIAPI
SerialPortGetControl
(
	OUT UINT32 *Control
)
{
	return RETURN_UNSUPPORTED;
}

RETURN_STATUS
EFIAPI
SerialPortSetAttributes
(
	IN OUT UINT64             *BaudRate,
	IN OUT UINT32             *ReceiveFifoDepth,
	IN OUT UINT32             *Timeout,
	IN OUT EFI_PARITY_TYPE    *Parity,
	IN OUT UINT8              *DataBits,
	IN OUT EFI_STOP_BITS_TYPE *StopBits
)
{
	return RETURN_UNSUPPORTED;
}

UINTN SerialPortFlush(VOID)
{
	return 0;
}

VOID
EnableSynchronousSerialPortIO(VOID)
{
	// Already synchronous
}
