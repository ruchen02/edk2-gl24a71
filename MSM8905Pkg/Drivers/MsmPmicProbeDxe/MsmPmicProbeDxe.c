/** @file
  Read (and clear) the PMIC stage-2 watchdog as soon as the PMIC protocol is up.

  The platform dies roughly 12 seconds into boot, long before the display
  driver's diagnostics finish, so this driver runs right after Pm8x41Dxe via a
  Depex on the PMIC protocol and dumps the watchdog registers immediately.

  Copyright (c) 2026, the MSM8905 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/LKEnvLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Protocol/QcomPm8x41.h>

STATIC
VOID
Puts (
  IN CONST CHAR8  *Text
  )
{
  UINTN  Length;

  Length = 0;
  while (Text[Length] != 0) {
    Length++;
  }

  SerialPortWrite ((UINT8 *)Text, Length);
}

STATIC
VOID
Hex (
  IN UINT32  Value
  )
{
  STATIC CONST CHAR8  Digits[] = "0123456789ABCDEF";
  CHAR8               Text[10];
  UINTN               Index;

  Text[0] = '0';
  Text[1] = 'x';
  for (Index = 0; Index < 8; Index++) {
    Text[2 + Index] = Digits[(Value >> (28 - 4 * Index)) & 0xF];
  }

  SerialPortWrite ((UINT8 *)Text, sizeof (Text));
}

STATIC
VOID
EFIAPI
PmicReadyNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  QCOM_PM8X41_PROTOCOL  *Pmic;
  EFI_STATUS            Status;
  UINT8                 WdS2;

  Pmic   = NULL;
  Status = gBS->LocateProtocol (&gQcomPm8x41ProtocolGuid, NULL, (VOID **)&Pmic);
  if (EFI_ERROR (Status) || (Pmic == NULL) || (Pmic->pm8x41_reg_read == NULL)) {
    return;
  }

  gBS->CloseEvent (Event);

  Puts ("[pmic2] protocol ready, reading\r\n");

  WdS2 = Pmic->pm8x41_reg_read (0x857);
  Puts ("[pmic2] first read returned\r\n");

  Puts ("[pmic2] wd_s2_ctl2=");
  Hex (WdS2);
  Puts (" resin_s2_ctl=");
  Hex (Pmic->pm8x41_reg_read (0x846));
  Puts (" s2_timer=");
  Hex (Pmic->pm8x41_reg_read (0x845));
  Puts (" s1_timer=");
  Hex (Pmic->pm8x41_reg_read (0x844));
  Puts ("\r\n");

  if (WdS2 != 0) {
    Pmic->pm8x41_reg_write (0x857, 0x0);
    Puts ("[pmic2] cleared, now=");
    Hex (Pmic->pm8x41_reg_read (0x857));
    Puts ("\r\n");
  } else {
    Puts ("[pmic2] watchdog already disabled\r\n");
  }
}

EFI_STATUS
EFIAPI
MsmPmicProbeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Event;
  VOID        *Registration;

  Puts ("[pmic2] entry\r\n");

  Status = gBS->CreateEvent (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  PmicReadyNotify,
                  NULL,
                  &Event
                  );
  if (EFI_ERROR (Status)) {
    Puts ("[pmic2] CreateEvent failed\r\n");
    return EFI_SUCCESS;
  }

  Status = gBS->RegisterProtocolNotify (
                  &gQcomPm8x41ProtocolGuid,
                  Event,
                  &Registration
                  );
  if (EFI_ERROR (Status)) {
    Puts ("[pmic2] RegisterProtocolNotify failed\r\n");
    return EFI_SUCCESS;
  }

  Puts ("[pmic2] waiting for pmic protocol\r\n");
  return EFI_SUCCESS;
}
