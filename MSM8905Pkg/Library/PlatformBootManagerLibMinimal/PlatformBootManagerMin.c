/** @file
  Minimal platform boot manager hooks for the SPI-panel console bring-up.

  The stock platform boot manager connects USB hubs/keyboards and touches
  hardware that is not ready yet, which blocks the boot before BDS reports
  anything. This instance does the bare minimum and starts the internal UEFI
  Shell so its output reaches the SPI panel console.

  Copyright (c) 2026, the MSM8905 port contributors

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/LKEnvLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/DxeServicesLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Guid/ConsoleOutDevice.h>
#include <Guid/FileInfo.h>
#include <Protocol/BlockIo.h>
#include <Protocol/QcomPm8x41.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextOut.h>

/*
 * Minimal device path (VenHw + End) handed to LoadImage. Without a device path
 * the Shell cannot resolve its own image path and asserts during init.
 */
STATIC CONST UINT8  mShellDevicePath[] = {
  0x01, 0x04, 0x14, 0x00,                                   /* VenHw, len 20 */
  0x14, 0x9C, 0x2B, 0x5F, 0x3E, 0x7D, 0x61, 0x4A,
  0x9B, 0x8E, 0x2C, 0x4D, 0x5E, 0x6F, 0x7A, 0x81,
  0x7F, 0xFF, 0x04, 0x00                                    /* End */
};

/* Serial console instance, remembered for diagnostics only. */
STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *mSerialTextOut;
STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL   *mSerialTextIn;

STATIC
EFI_STATUS
BmAttachShellDevicePath (
  IN EFI_HANDLE  ImageHandle
  );

STATIC
VOID
BmPuts (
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

STATIC
VOID
BmHex (
  IN UINT64  Value
  )
{
  STATIC CONST CHAR8  Hex[] = "0123456789ABCDEF";
  CHAR8               Out[19];
  UINTN               Index;

  Out[0] = '0';
  Out[1] = 'x';
  for (Index = 0; Index < 16; Index++) {
    Out[2 + Index] = Hex[(Value >> ((15 - Index) * 4)) & 0xF];
  }
  Out[18] = 0;
  BmPuts (Out);
}

/**
  Load an executable image straight out of the firmware volume and start it.

  Used for the internal UEFI Shell, which is a plain FFS file rather than a
  boot option, so EfiBootManagerRefreshAllBootOption never produces an entry
  for it.

  @retval EFI_SUCCESS  The image was located and started.
  @retval Others       The image could not be started.
**/
STATIC
EFI_STATUS
BmStartShellFromFv (
  VOID
  )
{
  VOID        *FileBuffer;
  UINTN       FileSize;
  EFI_HANDLE  ImageHandle;
  EFI_STATUS  Status;

  FileBuffer = NULL;
  FileSize   = 0;

  Status = GetSectionFromAnyFv (
             &gUefiShellFileGuid,
             EFI_SECTION_PE32,
             0,
             &FileBuffer,
             &FileSize
             );
  if (EFI_ERROR (Status)) {
    BmPuts ("[BmMinimal] Shell PE32 not found in FV\r\n");
    return Status;
  }

  BmPuts ("[BmMinimal] Shell image found, loading\r\n");

  ImageHandle = NULL;
  Status      = gBS->LoadImage (
                       FALSE,
                       gImageHandle,
                       NULL,
                       FileBuffer,
                       FileSize,
                       &ImageHandle
                       );
  if (EFI_ERROR (Status)) {
    BmPuts ("[BmMinimal] LoadImage failed\r\n");
    return Status;
  }

  BmAttachShellDevicePath (ImageHandle);

  BmPuts ("[BmMinimal] starting Shell\r\n");

  /*
   * Probe the console through ConOut itself, not through the debug UART sink:
   * if this line does not show up, the Shell has nowhere to print either.
   */
  if (gST->ConOut != NULL) {
    gST->ConOut->OutputString (
                   gST->ConOut,
                   L"[BmMinimal] ConOut probe: this line went through ConOut\r\n"
                   );
  }

  Status = gBS->StartImage (ImageHandle, NULL, NULL);
  BmPuts ("[BmMinimal] Shell exited\r\n");
  return Status;
}

/**
  Remember the serial Simple Text Out instance without installing it as ConOut.

  gST->ConOut belongs to the driver's SPI panel TextOut; ConSplitterDxe steals
  it once it binds and the SPI driver takes it back from its auto-flush timer.
**/
STATIC
VOID
BmBindSerialConsole (
  VOID
  )
{
  EFI_HANDLE                      *Handles;
  UINTN                           Count;
  UINTN                           Index;
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *TextOut;

  Handles = NULL;
  Count   = 0;

  if (EFI_ERROR (gBS->LocateHandleBuffer (
                       ByProtocol,
                       &gEfiConsoleOutDeviceGuid,
                       NULL,
                       &Count,
                       &Handles
                       )))
  {
    return;
  }

  for (Index = 0; Index < Count; Index++) {
    TextOut = NULL;
    if (!EFI_ERROR (gBS->HandleProtocol (
                          Handles[Index],
                          &gEfiSimpleTextOutProtocolGuid,
                          (VOID **)&TextOut
                          )) && (TextOut != NULL))
    {
      mSerialTextOut = TextOut;

      /* Grab the matching keyboard as well, so ConIn can be bound here once
       * instead of relying on a driver timer that may stop firing. */
      if (!EFI_ERROR (gBS->HandleProtocol (
                            Handles[Index],
                            &gEfiSimpleTextInProtocolGuid,
                            (VOID **)&mSerialTextIn
                            )))
      {
        BmPuts ("[BmMinimal] serial TextIn stored ");
        BmHex ((UINT64)(UINTN)mSerialTextIn);
        BmPuts ("\r\n");
      }

      BmPuts ("[BmMinimal] serial TextOut stored ");
      BmHex ((UINT64)(UINTN)mSerialTextOut);
      BmPuts (", ConOut left to SPI TextOut\r\n");
      break;
    }
  }

  if (Handles != NULL) {
    gBS->FreePool (Handles);
  }
}

/**
  Give the loaded Shell image a device handle with a device path.

  The Shell resolves its own image/file device paths during initialisation and
  asserts when the loaded image has no device handle.
**/
STATIC
EFI_STATUS
BmAttachShellDevicePath (
  IN EFI_HANDLE  ImageHandle
  )
{
  EFI_STATUS                 Status;
  EFI_HANDLE                 DeviceHandle;
  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage;

  DeviceHandle = NULL;
  Status       = gBS->InstallProtocolInterface (
                        &DeviceHandle,
                        &gEfiDevicePathProtocolGuid,
                        EFI_NATIVE_INTERFACE,
                        (VOID *)mShellDevicePath
                        );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->HandleProtocol (
                  ImageHandle,
                  &gEfiLoadedImageProtocolGuid,
                  (VOID **)&LoadedImage
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  LoadedImage->DeviceHandle = DeviceHandle;
  LoadedImage->FilePath     = (EFI_DEVICE_PATH_PROTOCOL *)mShellDevicePath;

  return EFI_SUCCESS;
}

/**
  Report how many SimpleFileSystem instances exist after storage is connected.
**/
STATIC
VOID
BmCountSimpleFs (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;

  Handles = NULL;
  Count   = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (
                       ByProtocol,
                       &gEfiSimpleFileSystemProtocolGuid,
                       NULL,
                       &Count,
                       &Handles
                       )))
  {
    BmPuts ("[BmMinimal] FS volumes: none\r\n");
    return;
  }

  BmPuts ("[BmMinimal] FS volumes: ");
  BmHex (Count);
  BmPuts ("\r\n");
  gBS->FreePool (Handles);
}

STATIC
VOID
BmConnectBlockDevices (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;
  UINTN       Index;
  EFI_STATUS  Status;

  Handles = NULL;
  Count   = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (
                       ByProtocol,
                       &gEfiBlockIoProtocolGuid,
                       NULL,
                       &Count,
                       &Handles
                       )))
  {
    return;
  }

  for (Index = 0; Index < Count; Index++) {
    BmPuts ("[BmMinimal] connecting block device ");
    BmHex (Index);
    BmPuts ("\r\n");
    Status = gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
    BmPuts ("[BmMinimal] connect status ");
    BmHex (Status);
    BmPuts ("\r\n");
  }

  gBS->FreePool (Handles);
}

/*
 * Look for an EFI application on every mounted FAT volume and start it.
 *
 * This is how the TF card gets booted without going through the Shell: the
 * card carries /EFI/BOOT/BOOTARM.EFI (GRUB arm-efi), which then reads
 * /EFI/BOOT/grub.cfg and loads the kernel.
 */
/*
 * Load an EFI application from an open file.
 *
 * The image is read into memory and loaded without a device path: loading it
 * straight from the file path makes DxeCore run the image-authentication path
 * check, which rejects anything on the SD card with EFI_SECURITY_VIOLATION.
 * The real file device path is attached to the loaded image afterwards so the
 * application can still locate its own configuration next to itself.
 */
STATIC
EFI_STATUS
BmLoadImageFromFile (
  IN  EFI_HANDLE         VolumeHandle,
  IN  EFI_FILE_PROTOCOL  *File,
  IN  CHAR16             *FilePath,
  OUT EFI_HANDLE         *ImageHandle
  )
{
  EFI_STATUS                 Status;
  UINTN                      InfoSize;
  UINTN                      FileSize;
  EFI_FILE_INFO              *Info;
  VOID                       *Buffer;
  EFI_DEVICE_PATH_PROTOCOL   *DevicePath;
  EFI_HANDLE                 DeviceHandle;
  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage;

  *ImageHandle = NULL;

  InfoSize = 0;
  Status   = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    return EFI_LOAD_ERROR;
  }

  Info = AllocatePool (InfoSize);
  if (Info == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (EFI_ERROR (Status)) {
    FreePool (Info);
    return Status;
  }

  FileSize = (UINTN)Info->FileSize;
  FreePool (Info);

  if ((FileSize == 0) || (FileSize > (16 * 1024 * 1024))) {
    return EFI_LOAD_ERROR;
  }

  Buffer = AllocatePool (FileSize);
  if (Buffer == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = File->Read (File, &FileSize, Buffer);
  if (EFI_ERROR (Status)) {
    FreePool (Buffer);
    return Status;
  }

  Status = gBS->LoadImage (FALSE, gImageHandle, NULL, Buffer, FileSize, ImageHandle);
  FreePool (Buffer);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  DevicePath = FileDevicePath (VolumeHandle, FilePath);
  if (DevicePath != NULL) {
    DeviceHandle = NULL;
    if (!EFI_ERROR (gBS->InstallProtocolInterface (
                           &DeviceHandle,
                           &gEfiDevicePathProtocolGuid,
                           EFI_NATIVE_INTERFACE,
                           DevicePath
                           )))
    {
      if (!EFI_ERROR (gBS->HandleProtocol (
                             *ImageHandle,
                             &gEfiLoadedImageProtocolGuid,
                             (VOID **)&LoadedImage
                             )))
      {
        LoadedImage->DeviceHandle = DeviceHandle;
        LoadedImage->FilePath     = DevicePath;
      }
    } else {
      FreePool (DevicePath);
    }
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS
BmBootFileFromAnyVolume (
  IN CHAR16  *FilePath
  )
{
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            Index;
  UINTN                            Candidate;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  EFI_HANDLE                       ImageHandle;
  EFI_STATUS                       Status;

  /*
   * The file may not be exactly where the spec puts it: people copy a whole
   * folder, or drop the loader at the root. Try the common spellings.
   */
  STATIC CONST CHAR16  *Candidates[] = {
    L"\\EFI\\BOOT\\BOOTARM.EFI",
    L"\\efi\\boot\\bootarm.efi",
    L"\\grubarm.efi",
    L"\\BOOTARM.EFI",
    L"\\tfcard\\EFI\\BOOT\\BOOTARM.EFI",
    NULL
  };

  Handles = NULL;
  Count   = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (
                       ByProtocol,
                       &gEfiSimpleFileSystemProtocolGuid,
                       NULL,
                       &Count,
                       &Handles
                       )))
  {
    BmPuts ("[BmMinimal] no file systems for autoboot\r\n");
    return EFI_NOT_FOUND;
  }

  Status = EFI_NOT_FOUND;

  for (Index = 0; Index < Count; Index++) {
    Root = NULL;

    if (EFI_ERROR (gBS->HandleProtocol (
                         Handles[Index],
                         &gEfiSimpleFileSystemProtocolGuid,
                         (VOID **)&FileSystem
                         )))
    {
      continue;
    }

    if (EFI_ERROR (FileSystem->OpenVolume (FileSystem, &Root))) {
      BmPuts ("[BmMinimal] volume ");
      BmHex (Index);
      BmPuts (": OpenVolume failed\r\n");
      continue;
    }

    for (Candidate = 0; Candidates[Candidate] != NULL; Candidate++) {
      File = NULL;
      if (EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Candidates[Candidate],
                                 EFI_FILE_MODE_READ, 0)))
      {
        continue;
      }

      BmPuts ("[BmMinimal] found autoboot image on volume ");
      BmHex (Index);
      BmPuts ("\r\n");

      Status = BmLoadImageFromFile (
                 Handles[Index],
                 File,
                 (CHAR16 *)Candidates[Candidate],
                 &ImageHandle
                 );
      File->Close (File);

      if (EFI_ERROR (Status)) {
        BmPuts ("[BmMinimal] autoboot LoadImage failed ");
        BmHex (Status);
        BmPuts ("\r\n");
        continue;
      }

      Root->Close (Root);
      BmPuts ("[BmMinimal] starting autoboot image\r\n");
      Status = gBS->StartImage (ImageHandle, NULL, NULL);
      BmPuts ("[BmMinimal] autoboot image returned ");
      BmHex (Status);
      BmPuts ("\r\n");
      gBS->FreePool (Handles);
      return Status;
    }

    BmPuts ("[BmMinimal] volume ");
    BmHex (Index);
    BmPuts (": no BOOTARM.EFI (tried \\EFI\\BOOT, \\grubarm.efi, \\tfcard\\EFI\\BOOT)\r\n");
    Root->Close (Root);
  }

  gBS->FreePool (Handles);
  return Status;
}

STATIC
VOID
BmDumpBlockDevices (
  VOID
  )
{
  EFI_HANDLE          *Handles;
  UINTN               Count;
  UINTN               Index;
  EFI_BLOCK_IO_PROTOCOL *BlockIo;
  EFI_BLOCK_IO_MEDIA  *Media;
  STATIC UINT8        Sector[512];
  EFI_STATUS          Status;

  Handles = NULL;
  Count   = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (
                       ByProtocol,
                       &gEfiBlockIoProtocolGuid,
                       NULL,
                       &Count,
                       &Handles
                       )))
  {
    return;
  }

  BmPuts ("[BmMinimal] block devices: ");
  BmHex (Count);
  BmPuts ("\r\n");

  for (Index = 0; Index < Count; Index++) {
    if (EFI_ERROR (gBS->HandleProtocol (
                         Handles[Index],
                         &gEfiBlockIoProtocolGuid,
                         (VOID **)&BlockIo
                         )))
    {
      continue;
    }

    Media = BlockIo->Media;
    BmPuts ("[BmMinimal]  blk ");
    BmHex (Index);
    BmPuts (" present=");
    BmHex (Media->MediaPresent);
    BmPuts (" removable=");
    BmHex (Media->RemovableMedia);
    BmPuts (" blksz=");
    BmHex (Media->BlockSize);
    BmPuts (" blocks=");
    BmHex ((UINT64)Media->LastBlock + 1);
    BmPuts ("\r\n");

    if (!Media->MediaPresent || (Media->BlockSize == 0) ||
        (Media->BlockSize > sizeof (Sector)))
    {
      continue;
    }

    ZeroMem (Sector, sizeof (Sector));
    Status = BlockIo->ReadBlocks (BlockIo, Media->MediaId, 0, sizeof (Sector), Sector);
    BmPuts ("[BmMinimal]   read0=");
    BmHex (Status);
    BmPuts (" sig=");
    BmHex (((UINT32)Sector[510] << 8) | Sector[511]);
    BmPuts (" head=");
    BmHex (((UINT32)Sector[0] << 24) | ((UINT32)Sector[1] << 16) |
           ((UINT32)Sector[2] << 8) | Sector[3]);
    BmPuts ("\r\n");

    /*
     * Probe a multi-block read as well: single-block reads can succeed while
     * the ADMA/multi-block path fails, which shows up as partition tables that
     * never appear.
     */
    if ((Media->BlockSize == 512) && (Media->LastBlock > 40)) {
      STATIC UINT8  MultiBuf[4096];

      ZeroMem (MultiBuf, sizeof (MultiBuf));
      Status = BlockIo->ReadBlocks (BlockIo, Media->MediaId, 2, sizeof (MultiBuf), MultiBuf);
      BmPuts ("[BmMinimal]   read8blk@2=");
      BmHex (Status);
      BmPuts ("\r\n");
    }
  }

  gBS->FreePool (Handles);
}

STATIC
VOID
BmLaunchShell (
  VOID
  )
{
  EFI_BOOT_MANAGER_LOAD_OPTION  *Options;
  EFI_BOOT_MANAGER_LOAD_OPTION  *Choice;
  UINTN                         Count;
  UINTN                         Index;

  /*
   * BDS would normally drive the boot order, but the default flow never gets to
   * launch anything on this platform, so look for an explicit Shell boot option
   * and otherwise start the Shell straight from the firmware volume.
   */
  EfiBootManagerRefreshAllBootOption ();

  Count   = 0;
  Options = NULL;
  Choice  = NULL;
  Options = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);

  for (Index = 0; Index < Count; Index++) {
    if ((Options[Index].Description != NULL) &&
        (StrStr (Options[Index].Description, L"Shell") != NULL))
    {
      Choice = &Options[Index];
      break;
    }
  }

  if (Choice != NULL) {
    BmPuts ("[BmMinimal] booting Shell from boot option\r\n");
    EfiBootManagerBoot (Choice);
    BmPuts ("[BmMinimal] boot option returned\r\n");
  } else {
    BmPuts ("[BmMinimal] no boot option; loading Shell from FV\r\n");
    BmStartShellFromFv ();
  }

  EfiBootManagerFreeLoadOptions (Options, Count);
}

/**
  Do platform specific init before the console is connected.
**/
VOID
EFIAPI
PlatformBootManagerBeforeConsole (
  VOID
  )
{
  BmPuts ("[BmMinimal] BeforeConsole\r\n");

  /*
   * The platform goes quiet a fixed number of seconds after boot. lk2nd survives
   * indefinitely, so this is very likely a watchdog that LK keeps happy and
   * EDK2 does not. Dump the APPS watchdog registers (no writes yet) so the
   * state is visible.
   */
  BmPuts ("[wdt] ctl=");
  BmHex ((UINT64)MmioRead32 (0x0B017004));
  BmPuts (" rst=");
  BmHex ((UINT64)MmioRead32 (0x0B017000));
  BmPuts (" sts=");
  BmHex ((UINT64)MmioRead32 (0x0B017008));
  BmPuts (" bark=");
  BmHex ((UINT64)MmioRead32 (0x0B017014));
  BmPuts (" bite=");
  BmHex ((UINT64)MmioRead32 (0x0B017018));
  BmPuts ("\r\n");

  /*
   * Make sure nothing can arm a firmware/hardware watchdog: the system was
   * seen going quiet a fixed number of seconds after boot.
   */
  if (!EFI_ERROR (gBS->SetWatchdogTimer (0, 0, 0, NULL))) {
    BmPuts ("[BmMinimal] watchdog disabled\r\n");
  }

  if (FixedPcdGetBool (PcdNoIrqHeartbeat)) {
    UINT64  Start;
    UINT32  Second;

    /*
     * Interrupt-free liveness test: with IRQs masked nothing can take an
     * exception path through the GIC, so a freeze here means the CPU or its
     * power/clock domain stopped, not the interrupt controller.
     */
    ArmDisableInterrupts ();
    BmPuts ("[noirq] ");
    Start = GetPerformanceCounter ();
    for (Second = 1; Second <= 60; Second++) {
      while (GetTimeInNanoSecond (GetPerformanceCounter () - Start) <
             ((UINT64)Second * 1000000000ULL))
      {
      }

      BmPuts (".");
    }

    BmPuts (" done\r\n");
    ArmEnableInterrupts ();
  }
}

/**
  Do platform specific init after the console is connected.
**/
VOID
EFIAPI
PlatformBootManagerAfterConsole (
  VOID
  )
{
  BmPuts ("[BmMinimal] AfterConsole\r\n");

  if (FixedPcdGetBool (PcdPmicWdProbe)) {
    QCOM_PM8X41_PROTOCOL  *Pmic;

    Pmic = NULL;
    if (EFI_ERROR (gBS->LocateProtocol (&gQcomPm8x41ProtocolGuid, NULL, (VOID **)&Pmic)) ||
        (Pmic == NULL) || (Pmic->pm8x41_reg_read == NULL))
    {
      BmPuts ("[pmic] protocol NOT available\r\n");
    } else {
      BmPuts ("[pmic] wd_s2_ctl2=");
      BmHex ((UINT64)Pmic->pm8x41_reg_read (0x857));
      BmPuts (" resin_s2_ctl=");
      BmHex ((UINT64)Pmic->pm8x41_reg_read (0x846));
      BmPuts (" s2_timer=");
      BmHex ((UINT64)Pmic->pm8x41_reg_read (0x845));
      BmPuts (" s1_timer=");
      BmHex ((UINT64)Pmic->pm8x41_reg_read (0x844));
      BmPuts (" pon_reason=");
      BmHex ((UINT64)Pmic->pm8x41_get_pon_reason ());
      BmPuts (" cold=");
      BmHex ((UINT64)Pmic->pm8x41_get_is_cold_boot ());
      BmPuts ("\r\n");

      /* Clear the stage-2 watchdog and read it back. */
      Pmic->pm8x41_reg_write (0x857, 0x0);
      BmPuts ("[pmic] wd_s2_ctl2 after clear=");
      BmHex ((UINT64)Pmic->pm8x41_reg_read (0x857));
      BmPuts ("\r\n");
    }
  }

  /* Debug aid: is an exception vector table installed, and are IRQs masked? */
  BmPuts ("[cpu] vbar=");
  BmHex ((UINT64)ArmReadVBar ());
  BmPuts ("\r\n");
  BmBindSerialConsole ();

  /*
   * ConSplitterDxe may have replaced gST->ConOut after every driver installed
   * its own instance. When the SPI panel console is disabled the UART copy is
   * the only one that can render, so bind it explicitly instead of leaving
   * ConOut pointing at whatever the splitter happened to produce.
   */
  if (!FixedPcdGetBool (PcdSpiPanelTextOut) && (mSerialTextOut != NULL)) {
    gST->ConOut = mSerialTextOut;
    gST->StdErr = mSerialTextOut;
    if (mSerialTextIn != NULL) {
      gST->ConIn = mSerialTextIn;
    }

    BmPuts ("[BmMinimal] ConOut bound to serial TextOut ");
    BmHex ((UINT64)(UINTN)gST->ConOut);
    BmPuts (" ConIn=");
    BmHex ((UINT64)(UINTN)gST->ConIn);
    BmPuts ("\r\n");
  } else {
    BmPuts ("[BmMinimal] ConOut left to driver console ");
    BmHex ((UINT64)(UINTN)gST->ConOut);
    BmPuts ("\r\n");
  }

  BmConnectBlockDevices ();
  BmPuts ("[BmMinimal] storage connected\r\n");
  BmDumpBlockDevices ();
  BmCountSimpleFs ();

  /* Prefer the TF card's /EFI/BOOT/BOOTARM.EFI (GRUB) over the Shell. */
  if (FixedPcdGetBool (PcdAutobootGrub)) {
    BmPuts ("[BmMinimal] looking for \\EFI\\BOOT\\BOOTARM.EFI\r\n");
    BmBootFileFromAnyVolume (L"\\EFI\\BOOT\\BOOTARM.EFI");
  } else {
    BmPuts ("[BmMinimal] autoboot disabled by PCD\r\n");
  }

  BmPuts ("[BmMinimal] launching Shell\r\n");
  BmLaunchShell ();
}

/**
  Callback that is invoked when a boot option times out.

  @param  TimeoutRemain  Remaining timeout in seconds.
**/
VOID
EFIAPI
PlatformBootManagerWaitCallback (
  IN UINT16  TimeoutRemain
  )
{
}

/**
  Called when no boot option could be booted.
**/
VOID
EFIAPI
PlatformBootManagerUnableToBoot (
  VOID
  )
{
  BmPuts ("[BmMinimal] UnableToBoot\r\n");
  BmLaunchShell ();
  CpuDeadLoop ();
}
