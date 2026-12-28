/** @file
  Persistent boot-attempt guard, adapted from the OnePlus Pad 2 Pro (erhai) project's
  boot/guard/boot_guard.h.  Two 4 KiB CRC-protected slots live in the unused part of the
  1 GiB reserve at the end of userdata (512 MiB before the partition end, inside the
  1024 MiB reserve but clear of the 256 MiB export + 32 MiB log windows).  The UEFI menu
  increments the payload counter before every kernel handoff; the macOS kernel clears it
  once WindowServer presents frames (NativeUfs.cpp native_ufs_boot_guard_clear()).

  Copyright (c) 2026, UniXNU contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "Internal.h"

#include <Protocol/BlockIo.h>
#include "BootGuard.h"

//
// 512 MiB before the end of the userdata partition, in bytes.  NativeUfs.cpp uses the
// same constant (GUARD_FROM_END_BLOCKS = 0x20000000 / 4096).
//
#define UNIXNU_GUARD_FROM_END_BYTES  (512ULL << 20)
#define UNIXNU_GUARD_SLOT_BYTES      4096U
#define UNIXNU_GUARD_PART_NAME       "userdata"

STATIC EFI_BLOCK_IO_PROTOCOL  *mGuardDisk;
STATIC UINTN                  mGuardSlotLba;
STATIC UINTN                  mGuardSlotBlocks;
STATIC BOOLEAN                mGuardResolved;
STATIC BOOLEAN                mGuardAvailable;
STATIC struct boot_guard_io   mGuardIo;

STATIC
BOOLEAN
GuardFindUserData (
  VOID
  )
{
  EFI_STATUS           Status;
  EFI_HANDLE           *Handles = NULL;
  UINTN                Count = 0;
  UINTN                Index;
  BOOLEAN              FoundNvram = FALSE;
  EFI_BLOCK_IO_PROTOCOL *NvramDisk = NULL;
  UINTN                NvramStart = 0;
  BOOLEAN              FoundUd = FALSE;
  EFI_BLOCK_IO_PROTOCOL *UdDisk = NULL;
  UINTN                UdSlotLba = 0;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || Handles == NULL) {
    return FALSE;
  }

  for (Index = 0; Index < Count; Index++) {
    EFI_BLOCK_IO_PROTOCOL  *W = NULL;
    UINT8                  *Hdr = NULL;
    UINT8                  *Ent = NULL;
    UINTN                  Bs;
    UINT32                 Npe, EntrySize;
    UINT64                 Pelba;
    UINTN                  EntryBytes;

    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&W)) ||
        W == NULL || W->Media == NULL || W->Media->LogicalPartition || !W->Media->MediaPresent ||
        W->Media->BlockSize < 128 || W->Media->BlockSize > 4096) {
      continue;
    }
    Bs = W->Media->BlockSize;
    if ((UNIXNU_GUARD_SLOT_BYTES % Bs) != 0) {
      continue;
    }
    Hdr = AllocateZeroPool (Bs);
    if (Hdr == NULL || EFI_ERROR (W->ReadBlocks (W, W->Media->MediaId, 1ULL, Bs, Hdr)) ||
        CompareMem (Hdr, "EFI PART", 8) != 0) {
      if (Hdr != NULL) FreePool (Hdr);
      continue;
    }
    Npe       = ReadUnaligned32 (Hdr + 80);
    EntrySize = ReadUnaligned32 (Hdr + 84);
    Pelba     = ReadUnaligned64 (Hdr + 72);
    FreePool (Hdr);
    Hdr = NULL;
    if (EntrySize != 128 || Npe == 0 || Npe > 128) {
      continue;
    }
    EntryBytes = (UINTN)(((UINT64)Npe * EntrySize + Bs - 1) / Bs * Bs);
    Ent = AllocatePool (EntryBytes);
    if (Ent == NULL || EFI_ERROR (W->ReadBlocks (W, W->Media->MediaId, Pelba, EntryBytes, Ent))) {
      if (Ent != NULL) FreePool (Ent);
      continue;
    }
    for (UINT32 J = 0; J < Npe; J++) {
      UINT8   *E = Ent + (UINTN)J * EntrySize;
      UINT64  StartLba = ReadUnaligned64 (E + 32);
      UINT64  EndLba   = ReadUnaligned64 (E + 40);
      UINT64  TotalBlocks = EndLba >= StartLba ? EndLba - StartLba + 1 : 0;
      STATIC CONST UINT8 NvramName[24] = {
        'm',0,'a',0,'c',0,'o',0,'s',0,'_',0,'n',0,'v',0,'r',0,'a',0,'m',0,0,0
      };
      STATIC CONST UINT8 UdName[18] = {
        'u',0,'s',0,'e',0,'r',0,'d',0,'a',0,'t',0,'a',0,0,0
      };
      if (!FoundNvram && TotalBlocks >= (UNIXNU_GUARD_SLOT_BYTES / Bs) * 2 &&
          CompareMem (E + 56, NvramName, sizeof (NvramName)) == 0) {
        FoundNvram = TRUE;
        NvramDisk = W;
        NvramStart = (UINTN)StartLba;
      }
      if (!FoundUd && TotalBlocks > (UINTN)(UNIXNU_GUARD_FROM_END_BYTES / Bs) + (UNIXNU_GUARD_SLOT_BYTES / Bs) * 2 &&
          CompareMem (E + 56, UdName, sizeof (UdName)) == 0) {
        FoundUd = TRUE;
        UdDisk = W;
        UdSlotLba = (UINTN)(EndLba + 1 - (UNIXNU_GUARD_FROM_END_BYTES / Bs));
      }
    }
    FreePool (Ent);
    if (FoundNvram && FoundUd) break;
  }

  if (Handles != NULL) {
    FreePool (Handles);
  }
  if (FoundNvram) {
    mGuardDisk = NvramDisk;
    mGuardSlotLba = NvramStart;
    mGuardSlotBlocks = UNIXNU_GUARD_SLOT_BYTES / NvramDisk->Media->BlockSize;
    UniXNULog ("guard: using macos_nvram partition");
    return TRUE;
  }
  if (FoundUd) {
    mGuardDisk = UdDisk;
    mGuardSlotLba = UdSlotLba;
    mGuardSlotBlocks = UNIXNU_GUARD_SLOT_BYTES / UdDisk->Media->BlockSize;
    UniXNULog ("guard: using userdata reserve (no macos_nvram partition)");
    return TRUE;
  }
  return FALSE;
}

STATIC
int
GuardIoRead (
  VOID         *Ctx,
  unsigned     Slot,
  boot_guard_u8 Record[BOOT_GUARD_RECORD_BYTES]
  )
{
  UINT8       *Buffer;
  EFI_STATUS  Status;

  if (Ctx == NULL || Slot >= BOOT_GUARD_SLOTS || mGuardDisk == NULL) {
    return -1;
  }
  Buffer = AllocateZeroPool (UNIXNU_GUARD_SLOT_BYTES);
  if (Buffer == NULL) {
    return -1;
  }
  Status = mGuardDisk->ReadBlocks (
             mGuardDisk,
             mGuardDisk->Media->MediaId,
             mGuardSlotLba + (UINTN)Slot * mGuardSlotBlocks,
             UNIXNU_GUARD_SLOT_BYTES,
             Buffer
             );
  if (!EFI_ERROR (Status)) {
    CopyMem (Record, Buffer, BOOT_GUARD_RECORD_BYTES);
  }
  FreePool (Buffer);
  return EFI_ERROR (Status) ? -1 : 0;
}

STATIC
int
GuardIoWrite (
  VOID         *Ctx,
  unsigned     Slot,
  const boot_guard_u8 Record[BOOT_GUARD_RECORD_BYTES]
  )
{
  UINT8       *Buffer;
  EFI_STATUS  Status;

  if (Ctx == NULL || Slot >= BOOT_GUARD_SLOTS || mGuardDisk == NULL || mGuardDisk->Media->ReadOnly) {
    return -1;
  }
  Buffer = AllocateZeroPool (UNIXNU_GUARD_SLOT_BYTES);
  if (Buffer == NULL) {
    return -1;
  }
  CopyMem (Buffer, Record, BOOT_GUARD_RECORD_BYTES);
  Status = mGuardDisk->WriteBlocks (
             mGuardDisk,
             mGuardDisk->Media->MediaId,
             mGuardSlotLba + (UINTN)Slot * mGuardSlotBlocks,
             UNIXNU_GUARD_SLOT_BYTES,
             Buffer
             );
  if (!EFI_ERROR (Status)) {
    mGuardDisk->FlushBlocks (mGuardDisk);
  }
  FreePool (Buffer);
  return EFI_ERROR (Status) ? -1 : 0;
}

STATIC
struct boot_guard_io *
GuardIo (
  VOID
  )
{
  if (!mGuardResolved) {
    mGuardResolved  = TRUE;
    mGuardAvailable = GuardFindUserData ();
    mGuardIo.read   = GuardIoRead;
    mGuardIo.write  = GuardIoWrite;
    mGuardIo.ctx    = mGuardAvailable ? (VOID *)(UINTN)1 : NULL;
    UniXNULog (
      "guard: %a",
      mGuardAvailable ? "userdata slots found" : "unavailable (booting without attempt tracking)"
      );
  }
  return mGuardAvailable ? &mGuardIo : NULL;
}

VOID
UniXNUGuardNoteAttempt (
  IN BOOLEAN  Linux
  )
{
  struct boot_guard_io    *Io = GuardIo ();
  struct boot_guard_state St;
  struct boot_guard       G;
  int                     Rc;

  if (Io == NULL) {
    return;
  }
  boot_guard_load (Io, &St);
  G = St.g;
  G.launcher = 0;
  if (Linux) {
    G.linux_os = boot_guard_inc (G.linux_os);
  } else {
    G.boot_bin = boot_guard_inc (G.boot_bin);
  }
  Rc = boot_guard_store (Io, &St, &G);
  UniXNULog (
    "guard: attempt %a -> boot_bin %u macos %u linux %u (rc %d)",
    Linux ? "linux" : "xnu",
    (UINT32)G.boot_bin,
    (UINT32)G.macos,
    (UINT32)G.linux_os,
    Rc
    );
}

BOOLEAN
UniXNUGuardAutoBootBlocked (
  VOID
  )
{
  struct boot_guard_io    *Io = GuardIo ();
  struct boot_guard_state St;
  UINT32                  Count;

  if (Io == NULL) {
    return FALSE;
  }
  boot_guard_load (Io, &St);
  Count = St.g.boot_bin;
  if (Count < BOOT_GUARD_MAX_ATTEMPTS) {
    return FALSE;
  }
  UniXNULog ("guard: payload failed %u consecutive attempts, auto-boot blocked", Count);
  return TRUE;
}
