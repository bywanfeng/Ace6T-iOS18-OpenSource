// SPDX-License-Identifier: BSD-2-Clause-Patent
// DXE owns allocations and code for as long as the vendor DXE clients run.
// We already have the PLR110 post-DDR blob. No XBL pointer or HOB survives
// fastboot boot. Publish Qualcomm's table on our own loaded image handle.
#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Protocol/DeviceTreeExtension.h>
#include <libfdt.h>
#include <DTBExtnLib.h>
#define PLR_PAINT
#include <PlrTrace.h>
#include <PlrUsbSid.h>
#include "QualcommProtocol.inc"
STATIC_ASSERT (sizeof(DTB_EXTN_PROTOCOL)==0x150, "macan DTB extension");
STATIC_ASSERT (OFFSET_OF(DTB_EXTN_PROTOCOL,FdtGetPropValuesOfNode)==0x58, "packed properties");
STATIC_ASSERT (OFFSET_OF(DTB_EXTN_PROTOCOL,FdtGetCacheOfSubnodes)==0x100, "subnode cache");
STATIC_ASSERT (OFFSET_OF(DTB_EXTN_PROTOCOL,FdtGetBoolProp)==0x90, "C.11 boolean");
STATIC_ASSERT (OFFSET_OF(DTB_EXTN_PROTOCOL,FdtGetUint32Prop)==0xa8, "C.11 word");
STATIC_ASSERT (OFFSET_OF(DTB_EXTN_PROTOCOL,FdtInitRootHandleForDriverByBlob)==0x148, "C.11 tail");
STATIC EFI_GUID DtbGuid=DTB_EXTN_PROTOCOL_GUID;
STATIC CONST UINT8 BoardTree[] __attribute__((aligned(8))) = {
#include "XblPostDdr.inc"
};

EFI_STATUS EFIAPI PlrBoardDtEntry(EFI_HANDLE Image,EFI_SYSTEM_TABLE *System) {
  VOID *old=NULL;
  EFI_STATUS status=gBS->LocateProtocol(&DtbGuid,NULL,&old);
  if(status==EFI_SUCCESS)return EFI_ALREADY_STARTED;
  if(status!=EFI_NOT_FOUND)return status;
  if(fdt_check_full(BoardTree,sizeof(BoardTree)) ||
     fdt_totalsize(BoardTree)!=sizeof(BoardTree) ||
     fdt_node_check_compatible(BoardTree,0,"qcom,molokai") ||
     fdt_path_offset(BoardTree,"/sw/mailbox/mailbox-config")<0 ||
     fdt_path_offset(BoardTree,"/sw/mailbox/channels/cpucp")<0)
    return EFI_COMPROMISED_DATA;
  INT32 rc=dtb_extn_set_blob_handle(BoardTree,sizeof(BoardTree),DTB_DEFAULT_BLOB_ID);
  if(rc) {
    PlrTrace(0,0x39,(UINT32)rc,0,0,0);
    return EFI_DEVICE_ERROR;
  }
  // APRIORI: before HALIOMMUDxe and UsbConfigDxe, read-only.
  if(PlrTraceValid())
    PLR_TRACE->usbPrior=PlrUsbRoutes(PLR_SID_REGS,PLR_TRACE->usbOccupied);
  DTB_EXTN_PROTOCOL *interface=PlrDtbMethods();
  status=gBS->InstallProtocolInterface(&Image,&DtbGuid,EFI_NATIVE_INTERFACE,interface);
  PlrTrace(0,0x38,status,interface->Version,sizeof(BoardTree),0);
  return status;
}
