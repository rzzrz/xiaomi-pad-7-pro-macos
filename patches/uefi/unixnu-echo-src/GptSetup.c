/** @file
  One-shot GPT setup for muyu: grow the LUN0 partition table to 128 entries, carve
  macos_nvram (8 MiB) and macos_esp (1016 MiB) out of the end of userdata, preserving
  every existing partition entry.  The carved area is exactly the 1 GiB tail reserve
  (1024 MiB) that NativeUfs keeps clear of the persistent Data store, so the store's
  absolute window is unchanged once the payload passes log-reserve=0 (the reserve the
  kernel subtracts from the new userdata end).  Adapted from the Fuxi 16-entry/128-entry
  growth approach and the OnePlus Pad 2 Pro macos_esp/macos_nvram layout.

  Copyright (c) 2026, UniXNU contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "Internal.h"
#include <Protocol/BlockIo.h>

#define GPT_ENTRY_SIZE          128u
#define GPT_ENTRIES_OLD         32u
#define GPT_ENTRIES_NEW         128u
#define GPT_ENTRY_BLOCKS        4u          /* 128 * 128 = 16384 = 4 * 4096 */
#define GPT_NVRAM_BLOCKS        2048u       /* 8 MiB */
#define GPT_TAIL_RESERVE_BLOCKS 262144u     /* 1 GiB: NativeUfs default log-reserve=1024 MiB */
#define GPT_ESP_BLOCKS          (GPT_TAIL_RESERVE_BLOCKS - GPT_NVRAM_BLOCKS) /* 1016 MiB */
#define GPT_PART_NAME_LEN       36u

STATIC UINT32
GptCrc32 (
  IN CONST UINT8  *Data,
  IN UINTN        Length
  )
{
  UINT32 Crc = 0xFFFFFFFFu;
  for (UINTN i = 0; i < Length; i++) {
    Crc ^= Data[i];
    for (unsigned b = 0; b < 8; b++) {
      Crc = (Crc >> 1) ^ (0xEDB88320u & (0u - (Crc & 1u)));
    }
  }
  return ~Crc;
}

STATIC
BOOLEAN
GptNameIs (
  IN CONST UINT8  *Entry,
  IN CONST CHAR8  *Name
  )
{
  UINTN Len = AsciiStrLen (Name);
  for (UINTN i = 0; i <= Len; i++) {
    UINT8 Want = (i < Len) ? (UINT8)Name[i] : 0;
    if (Entry[56 + 2*i] != Want || Entry[56 + 2*i + 1] != 0) {
      return FALSE;
    }
  }
  return TRUE;
}

STATIC
VOID
GptSetName (
  IN UINT8        *Entry,
  IN CONST CHAR8  *Name
  )
{
  UINTN Len = AsciiStrLen (Name);
  for (UINTN i = 0; i < GPT_PART_NAME_LEN; i++) {
    UINT16 c = (i < Len) ? (UINT16)(UINT8)Name[i] : 0;
    Entry[56 + 2*i]     = (UINT8)(c & 0xff);
    Entry[56 + 2*i + 1] = (UINT8)(c >> 8);
  }
}

STATIC
UINT32
GptHeaderCrc (
  IN UINT8  *Header,
  IN UINT32 HeaderSize
  )
{
  UINT8 Saved[4];
  CopyMem (Saved, Header + 16, 4);
  ZeroMem (Header + 16, 4);
  UINT32 Crc = GptCrc32 (Header, HeaderSize);
  CopyMem (Header + 16, Saved, 4);
  return Crc;
}

STATIC
EFI_STATUS
GptReadBlocks (
  IN  EFI_BLOCK_IO_PROTOCOL  *Disk,
  IN  UINT64                 Lba,
  IN  UINTN                  Bytes,
  OUT VOID                   *Buffer
  )
{
  EFI_STATUS Status = Disk->ReadBlocks (Disk, Disk->Media->MediaId, Lba, Bytes, Buffer);
  return Status;
}

STATIC
EFI_STATUS
GptWriteBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *Disk,
  IN UINT64                 Lba,
  IN UINTN                  Bytes,
  IN CONST VOID             *Buffer
  )
{
  EFI_STATUS Status = Disk->WriteBlocks (Disk, Disk->Media->MediaId, Lba, Bytes, (VOID *)Buffer);
  if (!EFI_ERROR (Status)) {
    Disk->FlushBlocks (Disk);
  }
  return Status;
}

//
// Fixed partition type / unique GUIDs (mixed endianness as stored by GPT).
//
STATIC CONST UINT8 mNvramType[16] = {
  0xa9, 0x56, 0x00, 0x7e, 0xbc, 0xc6, 0x77, 0x4a,
  0xbd, 0xba, 0xd5, 0x53, 0x5f, 0x1c, 0x82, 0x7b
};
STATIC CONST UINT8 mNvramUnique[16] = {
  0x4d, 0x55, 0x59, 0x55, 0x4e, 0x56, 0x52, 0x41,
  0x4d, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x31
};
STATIC CONST UINT8 mEspType[16] = {
  0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
  0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b
};
STATIC CONST UINT8 mEspUnique[16] = {
  0x4d, 0x55, 0x59, 0x55, 0x45, 0x53, 0x50, 0x30,
  0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x32
};

EFI_STATUS
UniXNUDoGptSetup (
  VOID
  )
{
  EFI_STATUS            Status;
  EFI_HANDLE            *Handles = NULL;
  UINTN                 HandleCount = 0;
  EFI_BLOCK_IO_PROTOCOL *Disk = NULL;
  UINTN                 Bs = 0;
  UINT8                 *PrimaryHdr = NULL;
  UINT8                 *BackupHdr = NULL;
  UINT8                 *OldEntries = NULL;
  UINT8                 *NewEntries = NULL;
  UINT8                 *BlockBuf = NULL;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR (Status) || Handles == NULL) {
    UniXNULog ("gptsetup: no block IO handles");
    return EFI_NOT_FOUND;
  }

  //
  // Locate the LUN holding the 32-entry GPT with the userdata partition.
  //
  for (UINTN h = 0; h < HandleCount && Disk == NULL; h++) {
    EFI_BLOCK_IO_PROTOCOL *W = NULL;
    UINT8 *Hdr = NULL;
    UINT8 *Entries = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[h], &gEfiBlockIoProtocolGuid, (VOID **)&W)) ||
        W == NULL || W->Media == NULL || W->Media->LogicalPartition || !W->Media->MediaPresent ||
        W->Media->BlockSize != 4096) {
      continue;
    }
    Hdr = AllocateZeroPool (4096);
    if (Hdr == NULL) {
      continue;
    }
    if (EFI_ERROR (W->ReadBlocks (W, W->Media->MediaId, 1, 4096, Hdr)) ||
        CompareMem (Hdr, "EFI PART", 8) != 0) {
      FreePool (Hdr);
      continue;
    }
    UINT32 NumEntries = ReadUnaligned32 (Hdr + 80);
    UINT32 EntrySize  = ReadUnaligned32 (Hdr + 84);
    UINT64 EntryLba   = ReadUnaligned64 (Hdr + 72);
    if (EntrySize != 128 || (NumEntries != 32 && NumEntries != 128)) {
      FreePool (Hdr);
      continue;
    }
    UINTN EntryBytes = (UINTN)NumEntries * 128;
    UINTN EntryRead  = ((EntryBytes + 4095) / 4096) * 4096;
    Entries = AllocateZeroPool (EntryRead);
    if (Entries == NULL || EFI_ERROR (W->ReadBlocks (W, W->Media->MediaId, EntryLba, EntryRead, Entries))) {
      if (Entries != NULL) FreePool (Entries);
      FreePool (Hdr);
      continue;
    }
    for (UINT32 i = 0; i < NumEntries; i++) {
      if (GptNameIs (Entries + (UINTN)i * 128, "userdata")) {
        Disk = W;
        PrimaryHdr = Hdr;
        OldEntries = Entries;
        Bs = 4096;
        UniXNULog ("gptsetup: found userdata GPT entries=%u on handle %u", NumEntries, (UINT32)h);
        break;
      }
    }
    if (Disk == NULL) {
      FreePool (Entries);
      FreePool (Hdr);
    }
  }
  if (Disk == NULL) {
    if (Handles != NULL) FreePool (Handles);
    UniXNULog ("gptsetup: userdata GPT not found");
    return EFI_NOT_FOUND;
  }
  FreePool (Handles);
  Handles = NULL;

  UINT32 OldNum     = ReadUnaligned32 (PrimaryHdr + 80);
  UINT64 AltLba     = ReadUnaligned64 (PrimaryHdr + 32);
  UINT64 LastUsable  = ReadUnaligned64 (PrimaryHdr + 48);
  UINT32 HeaderSize  = ReadUnaligned32 (PrimaryHdr + 12);
  UINT64 TotalBlocks = AltLba + 1;

  BackupHdr = AllocateZeroPool (4096);
  BlockBuf  = AllocateZeroPool (4096);
  NewEntries = AllocateZeroPool (GPT_ENTRIES_NEW * 128);
  if (BackupHdr == NULL || BlockBuf == NULL || NewEntries == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Done;
  }
  if (HeaderSize != 92 || Bs != 4096) {
    UniXNULog ("gptsetup: unexpected header size %u or block size %u", HeaderSize, (UINT32)Bs);
    Status = EFI_UNSUPPORTED;
    goto Done;
  }
  Status = GptReadBlocks (Disk, AltLba, 4096, BackupHdr);
  if (EFI_ERROR (Status) || CompareMem (BackupHdr, "EFI PART", 8) != 0) {
    UniXNULog ("gptsetup: backup GPT header unreadable");
    Status = EFI_VOLUME_CORRUPTED;
    goto Done;
  }

  //
  // Find userdata and verify it currently runs to the last usable LBA.
  //
  UINT8 *UserEntry = NULL;
  BOOLEAN HaveNvram = FALSE, HaveEsp = FALSE;
  for (UINT32 i = 0; i < OldNum; i++) {
    UINT8 *E = OldEntries + (UINTN)i * 128;
    if (GptNameIs (E, "userdata")) UserEntry = E;
    if (GptNameIs (E, "macos_nvram")) HaveNvram = TRUE;
    if (GptNameIs (E, "macos_esp")) HaveEsp = TRUE;
  }
  if (UserEntry == NULL) {
    Status = EFI_VOLUME_CORRUPTED;
    goto Done;
  }
  UINT64 UdFirst = ReadUnaligned64 (UserEntry + 32);
  UINT64 UdLast  = ReadUnaligned64 (UserEntry + 40);

  if (HaveNvram && HaveEsp) {
    UniXNULog ("gptsetup: macos_esp/macos_nvram already present (userdata %llu..%llu)",
               (UINT64)UdFirst, (UINT64)UdLast);
    Status = EFI_SUCCESS;
    goto Done;
  }
  if (OldNum != GPT_ENTRIES_OLD || HaveNvram || HaveEsp) {
    UniXNULog ("gptsetup: unsupported existing state entries=%u nvram=%u esp=%u",
               OldNum, HaveNvram ? 1u : 0u, HaveEsp ? 1u : 0u);
    Status = EFI_UNSUPPORTED;
    goto Done;
  }

  //
  // Carve exactly the 1 GiB tail reserve: [NewUdLast+1 .. LastUsable] is 262144 blocks.
  // No 1 MiB rounding: the reserve itself is not 1 MiB-aligned at LastUsable, and
  // consuming fewer blocks would shift the Data store window (relative to partition end).
  //
  if (UdLast - UdFirst + 1 <= GPT_TAIL_RESERVE_BLOCKS + 2048) {
    UniXNULog ("gptsetup: userdata too small for tail reserve");
    Status = EFI_UNSUPPORTED;
    goto Done;
  }
  UINT64 NewUdLast  = LastUsable - GPT_TAIL_RESERVE_BLOCKS;
  UINT64 NvramStart = NewUdLast + 1;
  UINT64 NvramEnd   = NvramStart + GPT_NVRAM_BLOCKS - 1;
  UINT64 EspStart   = NvramEnd + 1;
  UINT64 EspEnd     = EspStart + GPT_ESP_BLOCKS - 1;
  if (EspEnd != LastUsable || NvramEnd >= EspStart || NewUdLast <= UdFirst ||
      UdLast != LastUsable) {
    UniXNULog ("gptsetup: layout refusal lastUsable=%llu ud=%llu..%llu esp=%llu..%llu nvram=%llu..%llu",
               (UINT64)LastUsable, (UINT64)UdFirst, (UINT64)UdLast,
               (UINT64)EspStart, (UINT64)EspEnd, (UINT64)NvramStart, (UINT64)NvramEnd);
    Status = EFI_VOLUME_CORRUPTED;
    goto Done;
  }
  UniXNULog ("gptsetup: new layout userdata %llu..%llu nvram %llu..%llu esp %llu..%llu (total %llu blocks)",
             (UINT64)UdFirst, (UINT64)NewUdLast, (UINT64)NvramStart, (UINT64)NvramEnd,
             (UINT64)EspStart, (UINT64)EspEnd, (UINT64)TotalBlocks);

  //
  // Build the new 128-entry array: copy all 32 entries, extend userdata, append nvram+esp.
  //
  CopyMem (NewEntries, OldEntries, GPT_ENTRIES_OLD * GPT_ENTRY_SIZE);
  UINT8 *NewUser = NULL;
  for (UINT32 i = 0; i < GPT_ENTRIES_OLD; i++) {
    if (GptNameIs (NewEntries + (UINTN)i * 128, "userdata")) NewUser = NewEntries + (UINTN)i * 128;
  }
  if (NewUser == NULL) {
    Status = EFI_VOLUME_CORRUPTED;
    goto Done;
  }
  CopyMem (NewUser + 40, &NewUdLast, 8);

  UINT8 *NvEntry = NewEntries + GPT_ENTRIES_OLD * GPT_ENTRY_SIZE;
  CopyMem (NvEntry, mNvramType, 16);
  CopyMem (NvEntry + 16, mNvramUnique, 16);
  CopyMem (NvEntry + 32, &NvramStart, 8);
  CopyMem (NvEntry + 40, &NvramEnd, 8);
  { UINT64 ZeroAttr = 0; CopyMem (NvEntry + 48, &ZeroAttr, 8); }
  GptSetName (NvEntry, "macos_nvram");

  UINT8 *EspEntry = NewEntries + (GPT_ENTRIES_OLD + 1) * GPT_ENTRY_SIZE;
  CopyMem (EspEntry, mEspType, 16);
  CopyMem (EspEntry + 16, mEspUnique, 16);
  CopyMem (EspEntry + 32, &EspStart, 8);
  CopyMem (EspEntry + 40, &EspEnd, 8);
  { UINT64 ZeroAttr = 0; CopyMem (EspEntry + 48, &ZeroAttr, 8); }
  GptSetName (EspEntry, "macos_esp");

  UINT32 EntriesCrc = GptCrc32 (NewEntries, GPT_ENTRIES_NEW * GPT_ENTRY_SIZE);

  //
  // Backup header/entries first.
  //
  /* write 4 blocks of backup entries through a 16 KiB buffer */
  {
    UINT8 *EntBuf = AllocateZeroPool (GPT_ENTRY_BLOCKS * 4096);
    if (EntBuf == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Done; }
    CopyMem (EntBuf, NewEntries, GPT_ENTRIES_NEW * GPT_ENTRY_SIZE);
    Status = GptWriteBlocks (Disk, TotalBlocks - 1 - GPT_ENTRY_BLOCKS, GPT_ENTRY_BLOCKS * 4096, EntBuf);
    if (!EFI_ERROR (Status)) {
      ZeroMem (EntBuf, GPT_ENTRY_BLOCKS * 4096);
      Status = GptReadBlocks (Disk, TotalBlocks - 1 - GPT_ENTRY_BLOCKS, GPT_ENTRY_BLOCKS * 4096, EntBuf);
      if (EFI_ERROR (Status) || CompareMem (EntBuf, NewEntries, GPT_ENTRIES_NEW * GPT_ENTRY_SIZE) != 0) {
        Status = EFI_DEVICE_ERROR;
      }
    }
    FreePool (EntBuf);
    if (EFI_ERROR (Status)) {
      UniXNULog ("gptsetup: backup entries write/verify failed: %r", Status);
      goto Done;
    }
  }

  {
    UINT8 *B = AllocateZeroPool (4096);
    if (B == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Done; }
    CopyMem (B, PrimaryHdr, HeaderSize);
    UINT64 MyLba = TotalBlocks - 1, Other = 1;
    UINT64 EntLba = TotalBlocks - 1 - GPT_ENTRY_BLOCKS;
    CopyMem (B + 24, &MyLba, 8);
    CopyMem (B + 32, &Other, 8);
    CopyMem (B + 72, &EntLba, 8);
    UINT32 NewNum = GPT_ENTRIES_NEW, NewSize = GPT_ENTRY_SIZE;
    CopyMem (B + 80, &NewNum, 4);
    CopyMem (B + 84, &NewSize, 4);
    CopyMem (B + 88, &EntriesCrc, 4);
    UINT32 Crc = GptHeaderCrc (B, HeaderSize);
    CopyMem (B + 16, &Crc, 4);
    Status = GptWriteBlocks (Disk, TotalBlocks - 1, 4096, B);
    if (!EFI_ERROR (Status)) {
      UINT8 *R = AllocateZeroPool (4096);
      if (R == NULL) { Status = EFI_OUT_OF_RESOURCES; }
      else {
        Status = GptReadBlocks (Disk, TotalBlocks - 1, 4096, R);
        if (EFI_ERROR (Status) || CompareMem (R, B, HeaderSize) != 0) Status = EFI_DEVICE_ERROR;
        FreePool (R);
      }
    }
    FreePool (B);
    if (EFI_ERROR (Status)) {
      UniXNULog ("gptsetup: backup header write/verify failed: %r", Status);
      goto Done;
    }
  }

  //
  // Primary entries then primary header last.
  //
  {
    UINT8 *EntBuf = AllocateZeroPool (GPT_ENTRY_BLOCKS * 4096);
    if (EntBuf == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Done; }
    CopyMem (EntBuf, NewEntries, GPT_ENTRIES_NEW * GPT_ENTRY_SIZE);
    Status = GptWriteBlocks (Disk, 2, GPT_ENTRY_BLOCKS * 4096, EntBuf);
    if (!EFI_ERROR (Status)) {
      ZeroMem (EntBuf, GPT_ENTRY_BLOCKS * 4096);
      Status = GptReadBlocks (Disk, 2, GPT_ENTRY_BLOCKS * 4096, EntBuf);
      if (EFI_ERROR (Status) || CompareMem (EntBuf, NewEntries, GPT_ENTRIES_NEW * GPT_ENTRY_SIZE) != 0) {
        Status = EFI_DEVICE_ERROR;
      }
    }
    FreePool (EntBuf);
    if (EFI_ERROR (Status)) {
      UniXNULog ("gptsetup: primary entries write/verify failed: %r", Status);
      goto Done;
    }
  }
  {
    UINT8 *P = AllocateZeroPool (4096);
    if (P == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Done; }
    CopyMem (P, PrimaryHdr, HeaderSize);
    UINT64 MyLba = 1;
    UINT64 EntLba = 2;
    CopyMem (P + 24, &MyLba, 8);
    CopyMem (P + 72, &EntLba, 8);
    UINT32 NewNum = GPT_ENTRIES_NEW, NewSize = GPT_ENTRY_SIZE;
    CopyMem (P + 80, &NewNum, 4);
    CopyMem (P + 84, &NewSize, 4);
    CopyMem (P + 88, &EntriesCrc, 4);
    /* keep AlternateLba = TotalBlocks-1 */
    CopyMem (P + 32, &AltLba, 8);
    UINT32 Crc = GptHeaderCrc (P, HeaderSize);
    CopyMem (P + 16, &Crc, 4);
    Status = GptWriteBlocks (Disk, 1, 4096, P);
    if (!EFI_ERROR (Status)) {
      UINT8 *R = AllocateZeroPool (4096);
      if (R == NULL) { Status = EFI_OUT_OF_RESOURCES; }
      else {
        Status = GptReadBlocks (Disk, 1, 4096, R);
        if (EFI_ERROR (Status) || CompareMem (R, P, HeaderSize) != 0) Status = EFI_DEVICE_ERROR;
        FreePool (R);
      }
    }
    FreePool (P);
    if (EFI_ERROR (Status)) {
      UniXNULog ("gptsetup: primary header write/verify failed: %r", Status);
      goto Done;
    }
  }

  UniXNULog ("GPT_SETUP_OK userdata_last=%llu macos_nvram=%llu..%llu macos_esp=%llu..%llu",
             (UINT64)NewUdLast, (UINT64)NvramStart, (UINT64)NvramEnd, (UINT64)EspStart, (UINT64)EspEnd);
  Status = EFI_SUCCESS;

Done:
  if (PrimaryHdr != NULL) FreePool (PrimaryHdr);
  if (BackupHdr != NULL) FreePool (BackupHdr);
  if (OldEntries != NULL) FreePool (OldEntries);
  if (NewEntries != NULL) FreePool (NewEntries);
  if (BlockBuf != NULL) FreePool (BlockBuf);
  return Status;
}
