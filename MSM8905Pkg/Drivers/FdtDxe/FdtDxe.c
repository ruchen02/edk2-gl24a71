/** @file
  Install the platform device tree as the UEFI FDT configuration table.

  The DTB lives in the firmware volume as a raw section (see
  gDtPlatformDefaultDtbFileGuid). It is copied into pool memory and published
  through gFdtTableGuid without modification. The embedded DTB is the stock
  GL24A71 MP device tree extracted from the target boot image; it is published
  unchanged so Linux sees the vendor hardware description.

  Copyright (c) 2026, the MSM8905 port contributors

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#include <Guid/Fdt.h>

#define FDT_MAGIC        0xD00DFEEDU
#define FDT_TOTAL_SIZE   4                /* offsetof (fdt_header, totalsize) */

STATIC
VOID
FdtPuts (
  IN CONST CHAR8  *Text
  )
{
  UINT32  Spin;

  while (*Text != 0) {
    for (Spin = 0; Spin < 200000; Spin++) {
      if ((MmioRead32 (0x78AF0A4) & (1U << 2)) != 0) {
        break;
      }
    }
    MmioWrite32 (0x78AF040, 1);
    MmioWrite32 (0x78AF0A8, (3U << 8));
    MmioWrite32 (0x78AF100, (UINT8)*Text++);
  }
}

/**
  Entry point: locate the embedded DTB and publish it as the FDT table.

  @param  ImageHandle  Image handle of this driver.
  @param  SystemTable  Pointer to the EFI System Table.

  @retval EFI_SUCCESS  The FDT table was installed.
  @retval Others       The DTB was not found or could not be installed.
**/
EFI_STATUS
EFIAPI
FdtDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  VOID        *Dtb;
  UINTN       DtbSize;
  VOID        *DtbCopy;
  UINT32      Magic;
  UINT32      TotalSize;

  Dtb     = NULL;
  DtbSize = 0;

  Status = GetSectionFromAnyFv (
             &gDtPlatformDefaultDtbFileGuid,
             EFI_SECTION_RAW,
             0,
             &Dtb,
             &DtbSize
             );
  if (EFI_ERROR (Status)) {
    FdtPuts ("[FdtDxe] F\r\n");
    return Status;
  }

  /* All FDT header fields are big-endian. */
  Magic = SwapBytes32 (*(UINT32 *)Dtb);
  if (Magic != FDT_MAGIC) {
    FdtPuts ("[FdtDxe] M\r\n");
    return EFI_NOT_FOUND;
  }

  TotalSize = SwapBytes32 (*(UINT32 *)((UINT8 *)Dtb + FDT_TOTAL_SIZE));
  if ((TotalSize == 0) || (TotalSize > DtbSize)) {
    FdtPuts ("[FdtDxe] S\r\n");
    return EFI_NOT_FOUND;
  }

  /* The OS reads this long after ExitBootServices, so keep our own copy. */
  DtbCopy = AllocateCopyPool (TotalSize, Dtb);
  if (DtbCopy == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = gBS->InstallConfigurationTable (&gFdtTableGuid, DtbCopy);
  if (EFI_ERROR (Status)) {
    FdtPuts ("[FdtDxe] I\r\n");
    return Status;
  }

  FdtPuts ("[FdtDxe] K\r\n");
  return EFI_SUCCESS;
}
