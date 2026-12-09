/** @file
  Dump ARM32 exceptions over the UART.

  The platform was seen going completely quiet a couple of seconds after the
  Shell started: both the Shell countdown and every timer callback stop at the
  same moment. That looks like either an unhandled exception or a CPU stuck with
  interrupts disabled. This driver installs verbose exception handlers so an
  abort reports its type and the faulting PC instead of spinning silently.

  Copyright (c) 2026, the MSM8905 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/CpuExceptionHandlerLib.h>
#include <Library/DebugLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

STATIC CONST CHAR8 *mExceptionNames[16] = {
  "reset",
  "undefined instruction",
  "svc",
  "prefetch abort",
  "data abort",
  "hyp trap",
  "irq",
  "fiq",
  "?8", "?9", "?10", "?11", "?12", "?13", "?14", "?15"
};

STATIC
VOID
UartPuts (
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
UartHex (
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
MsmExceptionDumpHandler (
  IN EFI_EXCEPTION_TYPE  ExceptionType,
  IN EFI_SYSTEM_CONTEXT  SystemContext
  )
{
  UartPuts ("\r\n[exception] ");
  if ((UINTN)ExceptionType < 16) {
    UartPuts (mExceptionNames[ExceptionType]);
  }

  UartPuts (" type=");
  UartHex ((UINT32)ExceptionType);
  UartPuts (" pc=");
  UartHex ((UINT32)SystemContext.SystemContextArm->PC);
  UartPuts (" sp=");
  UartHex ((UINT32)SystemContext.SystemContextArm->SP);
  UartPuts (" lr=");
  UartHex ((UINT32)SystemContext.SystemContextArm->LR);
  UartPuts (" cpsr=");
  UartHex ((UINT32)SystemContext.SystemContextArm->CPSR);
  UartPuts ("\r\n");

  /* Stop here: continuing after a fault just produces another fault. */
  CpuDeadLoop ();
}

EFI_STATUS
EFIAPI
MsmExceptionDumpInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_EXCEPTION_TYPE  Type;

  UartPuts ("[exception] handlers installed\r\n");

  for (Type = 0; Type < 16; Type++) {
    RegisterExceptionHandler (Type, MsmExceptionDumpHandler);
  }

  return EFI_SUCCESS;
}
