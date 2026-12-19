/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include "Guids.inc"

CHAR8 *gEfiCallerBaseName = "DarwinBoot";
CONST UINT32 _gUefiDriverRevision = EFI_2_00_SYSTEM_TABLE_REVISION;
/* The module registers its own unload callback after installation. */
CONST UINT8 _gDriverUnloadImageCount = 0;

EFI_STATUS EFIAPI DarwinBootEntry(EFI_HANDLE, EFI_SYSTEM_TABLE *);
EFI_STATUS EFIAPI UefiBootServicesTableLibConstructor(EFI_HANDLE, EFI_SYSTEM_TABLE *);
EFI_STATUS EFIAPI UefiRuntimeServicesTableLibConstructor(EFI_HANDLE, EFI_SYSTEM_TABLE *);
EFI_STATUS EFIAPI UefiLibConstructor(EFI_HANDLE, EFI_SYSTEM_TABLE *);
RETURN_STATUS EFIAPI BaseDebugLibSerialPortConstructor(VOID);

/* Standalone, volatile log for early DEBUG/ASSERT output, no service calls.
   Written by the boot processor only. It does not claim a physical UART. */
struct {
  UINT8 signature[8];
  UINT64 total;
  UINT8 bytes[16384];
} volatile PlrTrace = { "PLRDBG01", 0, {0} };

RETURN_STATUS EFIAPI SerialPortInitialize(VOID) {
  PlrTrace.total = 0;
  for (UINTN i=0; i<sizeof PlrTrace.bytes; ++i) { PlrTrace.bytes[i]=0; }
  return RETURN_SUCCESS;
}

UINTN EFIAPI SerialPortWrite(UINT8 *buf, UINTN n) {
  if (!buf) { return 0; }
  for (UINTN i=0; i<n; ++i) {
    UINT64 offset = PlrTrace.total;
    PlrTrace.bytes[offset % sizeof PlrTrace.bytes] = buf[i];
    PlrTrace.total = offset + 1;
  }
  return n;
}

static EFI_STATUS Init;
VOID EFIAPI ProcessLibraryConstructorList(EFI_HANDLE image, EFI_SYSTEM_TABLE *table) {
  Init = BaseDebugLibSerialPortConstructor();
  if (EFI_ERROR(Init)) { return; }
  if (!image || !table || !table->RuntimeServices || !table->BootServices || !table->BootServices->LocateProtocol ||
      !table->BootServices->HandleProtocol || !table->BootServices->InstallMultipleProtocolInterfaces ||
      !table->BootServices->UninstallMultipleProtocolInterfaces || !table->BootServices->AllocatePool ||
      !table->BootServices->FreePool) {
    Init = EFI_INVALID_PARAMETER;
    return;
  }
  Init = UefiBootServicesTableLibConstructor(image,table);
  if (!EFI_ERROR(Init)) { Init = UefiRuntimeServicesTableLibConstructor(image,table); }
  if (!EFI_ERROR(Init)) { Init = UefiLibConstructor(image,table); }
}

VOID EFIAPI ProcessLibraryDestructorList(EFI_HANDLE image, EFI_SYSTEM_TABLE *table) {
  if (gImageHandle==image && gST==table) {
    gRT = NULL;
    gBS = NULL;
    gST = NULL;
    gImageHandle = NULL;
  }
  Init = EFI_NOT_STARTED;
}

EFI_STATUS EFIAPI ProcessModuleEntryPointList(EFI_HANDLE image, EFI_SYSTEM_TABLE *table) {
  if (EFI_ERROR(Init)) { return Init; }
  DEBUG ((DEBUG_ERROR, "PLR110: registering UniXNU loader\n"));
  return DarwinBootEntry(image,table);
}

EFI_STATUS EFIAPI ProcessModuleUnloadList(EFI_HANDLE image) {
  /* No INF UNLOAD_IMAGE. Never report an unload if still registered. */
  return (image && image==gImageHandle) ? EFI_UNSUPPORTED : EFI_INVALID_PARAMETER;
}
