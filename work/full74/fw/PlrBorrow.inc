// SPDX-License-Identifier: BSD-2-Clause-Patent
// The ramdisk DXE owns the contiguous packed file. Parse it in place and
// only copy Mach-O segments to the final window after a successful claim.
STATIC EFI_STATUS
PlrBorrowKernel (EFI_HANDLE Volume, CONST CHAR16 *Path, CONST UINT8 **Data, UINTN *Size)
{
  STATIC EFI_GUID Id = PLR_BORROW_GUID;
  PLR_BORROW *View = NULL;
  EFI_BLOCK_IO_PROTOCOL *Disk = NULL;
  EFI_STATUS Status;
  UINT8 Digest[32];
  if (!Volume || !Path || !Data || !Size) return EFI_INVALID_PARAMETER;
  *Data = NULL;
  *Size = 0;
  if (StrCmp(Path,L"\\EFI\\UniXNU\\Payloads\\kernel.macho") != 0) return EFI_NOT_FOUND;
  Status = gBS->HandleProtocol (Volume, &Id, (VOID **)&View);
  if (EFI_ERROR(Status) || !View) return EFI_NOT_FOUND;
  Status = gBS->HandleProtocol (Volume, &gEfiBlockIoProtocolGuid,(VOID **)&Disk);
  if (EFI_ERROR(Status) || !Disk || !Disk->Media || !Disk->Media->MediaPresent ||
      !Disk->Media->ReadOnly || Disk->Media->RemovableMedia || Disk->Media->LogicalPartition ||
      Disk->Media->LastBlock != 262143 || Disk->Media->BlockSize != 512 ||
      View->Version != 1 || View->Bytes != 0x08000000ULL ||
      View->Base < 0xa8000000ULL || View->Base > 0xb8000000ULL - View->Bytes ||
      !View->Length || View->Length > View->Bytes || (View->Offset & 511) ||
      View->Offset > View->Bytes - View->Length) return EFI_COMPROMISED_DATA;
  CONST UINT8 *At = (CONST UINT8 *)(UINTN)(View->Base + View->Offset);
  UINTN Bytes = (UINTN)View->Length;
  if (!PlrDigest(At,Bytes,Digest) || CompareMem(Digest,View->Sha256,32))
    return EFI_COMPROMISED_DATA;
  *Data = At;
  *Size = Bytes;
  return EFI_SUCCESS;
}
