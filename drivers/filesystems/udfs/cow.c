/*
 * PROJECT:     ReactOS UDF File System Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Copy-on-write checkpoints for the UDF 2.50 metadata partition
 * COPYRIGHT:   Copyright 2026 Fuad Amin Ishtiak
 */

#include "udffs.h"

#define UDF_BUG_CHECK_ID UDF_FILE_UDF_INFO

/* Locking: Vcb->CowResource is taken shared for metadata reads and
 * exclusive for metadata writes, checkpoints and start/stop. It is always
 * the innermost lock: it is taken inside the sector I/O layer, so nothing
 * else may be acquired while it is held. BitMapResource1, when needed, is
 * taken before it or after it is released. */

static VOID
CowLock(PVCB Vcb, BOOLEAN Exclusive)
{
    BOOLEAN acquired = FALSE;
    KeEnterCriticalRegion();
    _SEH2_TRY
    {
        acquired = Exclusive ? ExAcquireResourceExclusiveLite(&Vcb->CowResource, TRUE)
                             : ExAcquireResourceSharedLite(&Vcb->CowResource, TRUE);
    }
    _SEH2_FINALLY
    {
        if (!acquired)
            KeLeaveCriticalRegion();
    }
    _SEH2_END;
    if (!acquired)
        ExRaiseStatus(STATUS_CANT_WAIT);
}

static VOID
CowUnlock(PVCB Vcb)
{
    ExReleaseResourceLite(&Vcb->CowResource);
    KeLeaveCriticalRegion();
}

static __inline BOOLEAN
CowStale(PUDF_COW Cow, uint32 Unit)
{
    return (Cow->Stale[Unit >> 3] >> (Unit & 7)) & 1;
}

/* Metadata block reached through home address Lba, or LBA_OUT_OF_EXTENT.
 * RunEnd receives the home address just past the containing extent. */
static uint32
CowHomeToLbn(PUDF_COW Cow, uint32 Lba, uint32 *RunEnd, BOOLEAN *Mirror)
{
    uint32 i;

    for (i = 0; i < Cow->MainRuns; i++)
    {
        PUDF_COW_RUN r = &Cow->Main[i];
        if (Lba >= r->Lba[0] && Lba - r->Lba[0] < r->Blocks)
        {
            *RunEnd = r->Lba[0] + r->Blocks;
            *Mirror = FALSE;
            return r->Lbn + (Lba - r->Lba[0]);
        }
    }
    for (i = 0; Cow->Duplicated && i < Cow->MirrorRuns; i++)
    {
        PUDF_COW_RUN r = &Cow->Mirror[i];
        if (Lba >= r->Lba[0] && Lba - r->Lba[0] < r->Blocks)
        {
            *RunEnd = r->Lba[0] + r->Blocks;
            *Mirror = TRUE;
            return r->Lbn + (Lba - r->Lba[0]);
        }
    }
    return LBA_OUT_OF_EXTENT;
}

/* Physical address of metadata block Lbn in Region; Avail receives the
 * blocks left in that extent. */
static uint32
CowLbnToPhys(PUDF_COW Cow, BOOLEAN Mirror, uint8 Region, uint32 Lbn, uint32 *Avail)
{
    PUDF_COW_RUN runs = (Mirror && Cow->Duplicated) ? Cow->Mirror : Cow->Main;
    uint32 count = (Mirror && Cow->Duplicated) ? Cow->MirrorRuns : Cow->MainRuns;
    uint32 i;

    for (i = 0; i < count; i++)
    {
        if (Lbn >= runs[i].Lbn && Lbn - runs[i].Lbn < runs[i].Blocks)
        {
            *Avail = runs[i].Blocks - (Lbn - runs[i].Lbn);
            return runs[i].Lba[Region] + (Lbn - runs[i].Lbn);
        }
    }
    *Avail = 0;
    return LBA_OUT_OF_EXTENT;
}

/* Half-open ranges; widen before adding so even a corrupt on-disk run
 * cannot wrap and hide an overlap. */
static BOOLEAN
CowRangesOverlap(uint32 First, uint32 Count, uint32 Other, uint32 OtherCount)
{
    return Count && OtherCount &&
           (ULONGLONG)First < (ULONGLONG)Other + OtherCount &&
           (ULONGLONG)Other < (ULONGLONG)First + Count;
}

static BOOLEAN
CowInRuns(PUDF_COW Cow, uint32 Lba, uint32 Count)
{
    uint32 i, r;

    for (i = 0; i < Cow->MainRuns; i++)
        for (r = 0; r < 2; r++)
            if (CowRangesOverlap(Lba, Count, Cow->Main[i].Lba[r], Cow->Main[i].Blocks))
                return TRUE;
    for (i = 0; Cow->Duplicated && i < Cow->MirrorRuns; i++)
        for (r = 0; r < 2; r++)
            if (CowRangesOverlap(Lba, Count, Cow->Mirror[i].Lba[r], Cow->Mirror[i].Blocks))
                return TRUE;
    return FALSE;
}

/* Check the entire request before any metadata image or disk sector is
 * modified. A home range above Limit has no independent checkpoint copy. */
static NTSTATUS
CowCheckHomeRange(PUDF_COW Cow, uint32 Lba, uint32 Count, BOOLEAN Write, BOOLEAN *Touches)
{
    uint32 i, copy;
    ULONGLONG end = (ULONGLONG)Lba + Count;

    *Touches = FALSE;
    for (copy = 0; copy < (Cow->Duplicated ? 2u : 1u); copy++)
    {
        PUDF_COW_RUN runs = copy ? Cow->Mirror : Cow->Main;
        uint32 runCount = copy ? Cow->MirrorRuns : Cow->MainRuns;
        for (i = 0; i < runCount; i++)
        {
            PUDF_COW_RUN run = &runs[i];
            ULONGLONG last;
            if (Write && run->Lba[1] != run->Lba[0] &&
                CowRangesOverlap(Lba, Count, run->Lba[1], run->Blocks))
                return STATUS_FILE_CORRUPT_ERROR;
            if (!CowRangesOverlap(Lba, Count, run->Lba[0], run->Blocks))
                continue;
            *Touches = TRUE;
            last = (ULONGLONG)run->Lbn + min(end, (ULONGLONG)run->Lba[0] + run->Blocks) -
                   run->Lba[0];
            if (last > Cow->MetadataBlocks || (Write && last > Cow->Limit))
                return STATUS_FILE_CORRUPT_ERROR;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
CowRaw(PIRP_CONTEXT IrpContext, PVCB Vcb, uint32 Lba, uint32 Blocks, PVOID Buffer, BOOLEAN Write)
{
    NTSTATUS status;
    if (Vcb->SectorShift >= 31 || Vcb->SectorSize != (1UL << Vcb->SectorShift) ||
        !Blocks || Blocks > MAXULONG - Lba || Blocks > (MAXULONG >> Vcb->SectorShift))
        return STATUS_INVALID_PARAMETER;
    status = UDFReadWriteSectorsDirect(IrpContext,
                                       Vcb,
                                       ((LONGLONG)Lba) << Vcb->SectorShift,
                                       Blocks << Vcb->SectorShift,
                                       Buffer,
                                       Write);
    return status == STATUS_PENDING ? STATUS_IO_DEVICE_ERROR : status;
}

/* Read or write metadata blocks [Lbn, Lbn + Count) in one region. */
static NTSTATUS
CowRegionIo(PIRP_CONTEXT IrpContext,
            PVCB Vcb,
            PUDF_COW Cow,
            BOOLEAN Mirror,
            uint8 Region,
            uint32 Lbn,
            uint32 Count,
            int8 *Buffer,
            BOOLEAN Write)
{
    NTSTATUS status;
    uint32 lba, avail, n;

    while (Count)
    {
        lba = CowLbnToPhys(Cow, Mirror, Region, Lbn, &avail);
        if (lba == LBA_OUT_OF_EXTENT || !avail)
            return STATUS_FILE_CORRUPT_ERROR;
        n = min(avail, Count);
        status = CowRaw(IrpContext, Vcb, lba, n, Buffer, Write);
        if (!NT_SUCCESS(status))
            return status;
        Lbn += n;
        Count -= n;
        Buffer += ((SIZE_T)n) << Vcb->SectorShift;
    }
    return STATUS_SUCCESS;
}

static uint32
CowUnitCount(PUDF_COW Cow, uint32 Unit)
{
    uint32 first = Unit * Cow->UnitBlocks;
    return min(Cow->UnitBlocks, Cow->MetadataBlocks - first);
}

static NTSTATUS
CowLoadUnit(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_COW Cow, uint32 Unit, int8 *Buffer)
{
    RtlZeroMemory(Buffer, Cow->UnitBytes);
    return CowRegionIo(IrpContext,
                       Vcb,
                       Cow,
                       FALSE,
                       Cow->Region,
                       Unit * Cow->UnitBlocks,
                       CowUnitCount(Cow, Unit),
                       Buffer,
                       FALSE);
}

/* Write one unit image to Region, main copy and (if separate) mirror. */
static NTSTATUS
CowStoreUnit(PIRP_CONTEXT IrpContext,
             PVCB Vcb,
             PUDF_COW Cow,
             uint32 Unit,
             uint8 Region,
             int8 *Buffer)
{
    uint32 first = Unit * Cow->UnitBlocks, count = CowUnitCount(Cow, Unit);
    NTSTATUS status;

    status = CowRegionIo(IrpContext, Vcb, Cow, FALSE, Region, first, count, Buffer, TRUE);
    if (NT_SUCCESS(status) && Cow->Duplicated)
        status = CowRegionIo(IrpContext, Vcb, Cow, TRUE, Region, first, count, Buffer, TRUE);
    return status;
}

/* All three paths (start, widen, commit) must agree on whether a
 * metadata FE fits in one sector. Use the actual descriptor format of
 * each file, including the nonduplicated mirror. */
static BOOLEAN
CowPartRangeValid(PVCB Vcb, uint32 Lba, uint32 Blocks)
{
    uint32 ref = Vcb->MetadataPhysRef, root, length;
    if (ref >= Vcb->PartitionMaps || ref > 0xffff || !Blocks || !Lba ||
        Vcb->SectorSize != 512 || Vcb->SectorShift != 9)
        return FALSE;
    root = Vcb->Partitions[ref].PartitionRoot;
    length = Vcb->Partitions[ref].PartitionLen;
    return length <= MAXULONG - root && Lba >= root && Lba - root < length &&
           Blocks <= length - (Lba - root);
}

static BOOLEAN
CowFeLayout(PVCB Vcb, PUDF_FILE_INFO FileInfo, uint32 Count, uint32 *AdSize)
{
    PUDF_DATALOC_INFO dloc;
    uint32 feLen, fixed, attributes, size;
    uint16 mode;

    if (!FileInfo || !(dloc = FileInfo->Dloc) || !dloc->FileEntry ||
        !dloc->FELoc.Mapping || !CowPartRangeValid(Vcb, dloc->FELoc.Mapping[0].extLocation, 1) ||
        Count > UDF_COW_MAX_RUNS)
        return FALSE;
    feLen = dloc->FileEntryLen;
    if (feLen < sizeof(FILE_ENTRY) || feLen > Vcb->SectorSize)
        return FALSE;
    if (dloc->FileEntry->tagIdent == TID_FILE_ENTRY)
    {
        fixed = sizeof(FILE_ENTRY);
        attributes = ((PFILE_ENTRY)dloc->FileEntry)->lengthExtendedAttr;
    }
    else if (dloc->FileEntry->tagIdent == TID_EXTENDED_FILE_ENTRY &&
             feLen >= sizeof(EXTENDED_FILE_ENTRY))
    {
        fixed = sizeof(EXTENDED_FILE_ENTRY);
        attributes = ((PEXTENDED_FILE_ENTRY)dloc->FileEntry)->lengthExtendedAttr;
    }
    else
        return FALSE;
    if (attributes != feLen - fixed)
        return FALSE;
    mode = ((PFILE_ENTRY)dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK;
    if (mode != ICB_FLAG_AD_SHORT && mode != ICB_FLAG_AD_LONG)
        return FALSE;
    size = mode == ICB_FLAG_AD_SHORT ? sizeof(SHORT_AD) : sizeof(LONG_AD);
    if (Count * size > Vcb->SectorSize - feLen)
        return FALSE;
    if (AdSize)
        *AdSize = size;
    return TRUE;
}

/* Rewrite a Metadata (Mirror) File entry so its allocation descriptors
 * point to Region. One sector: this is the commit. */
static NTSTATUS
CowWriteFe(PIRP_CONTEXT IrpContext,
           PVCB Vcb,
           PUDF_FILE_INFO FileInfo,
           PUDF_COW_RUN Runs,
           uint32 Count,
           uint8 Region)
{
    PUDF_DATALOC_INFO dloc;
    uint32 feLen, lba, physRef = Vcb->MetadataPhysRef, adSize, i;
    int8 *sector, *ad;
    NTSTATUS status;

    if (!Count || Region > 1 || !CowFeLayout(Vcb, FileInfo, Count, &adSize))
        return STATUS_FILE_CORRUPT_ERROR;
    dloc = FileInfo->Dloc;
    feLen = dloc->FileEntryLen;
    lba = dloc->FELoc.Mapping[0].extLocation;
    for (i = 0; i < Count; i++)
        if (!CowPartRangeValid(Vcb, Runs[i].Lba[Region], Runs[i].Blocks) ||
            Runs[i].Blocks > (UDF_EXTENT_LENGTH_MASK >> Vcb->SectorShift))
            return STATUS_FILE_CORRUPT_ERROR;
    sector = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
    if (!sector)
        return STATUS_INSUFFICIENT_RESOURCES;
    _SEH2_TRY
    {
        RtlZeroMemory(sector, Vcb->SectorSize);
        RtlCopyMemory(sector, dloc->FileEntry, feLen);
        ad = sector + feLen;
        for (i = 0; i < Count; i++, ad += adSize)
        {
            uint32 pos = UDFPhysLbaToPart(Vcb, physRef, Runs[i].Lba[Region]);
            if (adSize == sizeof(SHORT_AD))
            {
                PSHORT_AD s = (PSHORT_AD)ad;
                s->extLength = Runs[i].Blocks << Vcb->SectorShift;
                s->extPosition = pos;
            }
            else
            {
                PLONG_AD l = (PLONG_AD)ad;
                l->extLength = Runs[i].Blocks << Vcb->SectorShift;
                l->extLocation.logicalBlockNum = pos;
                l->extLocation.partitionReferenceNum = (uint16)physRef;
            }
        }
        if (dloc->FileEntry->tagIdent == TID_FILE_ENTRY)
            ((PFILE_ENTRY)sector)->lengthAllocDescs = Count * adSize;
        else
            ((PEXTENDED_FILE_ENTRY)sector)->lengthAllocDescs = Count * adSize;
        UDFSetUpTag(Vcb,
                    (tag *)sector,
                    (uint16)(feLen + Count * adSize),
                    UDFPhysLbaToPart(Vcb, physRef, lba),
                    0);
        status = CowRaw(IrpContext, Vcb, lba, 1, sector, TRUE);
    }
    _SEH2_FINALLY
    {
        MyFreePool__(sector);
    }
    _SEH2_END;
    return status;
}

/* A failed metadata commit can leave either FE pointing to either region.
 * Keep both allocations and fail subsequent checkpoint/flush requests. */
VOID
UDFCowFail(IN PVCB Vcb, IN NTSTATUS Status)
{
    if (NT_SUCCESS(Status))
        Status = STATUS_IO_DEVICE_ERROR;
    InterlockedCompareExchange(&Vcb->CowFailureStatus, Status, STATUS_SUCCESS);
    Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
}

NTSTATUS
UDFCowFailureStatus(IN PVCB Vcb)
{
    return (NTSTATUS)InterlockedCompareExchange(&Vcb->CowFailureStatus, 0, 0);
}

/* Point both Metadata File entries to Region. */
static NTSTATUS
CowCommit(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_COW Cow, uint8 Region)
{
    NTSTATUS status;

    status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
    if (!NT_SUCCESS(status))
        return status;
    status = CowWriteFe(IrpContext, Vcb, Vcb->MetadataFileInfo, Cow->Main, Cow->MainRuns, Region);
    if (NT_SUCCESS(status))
        status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
    if (!NT_SUCCESS(status))
    {
        UDFCowFail(Vcb, status);
        return status;
    }
    /* From here the main copy is committed; a failed mirror update leaves
     * the mirror one checkpoint behind, which the main copy overrides. */
    Cow->Region = Region;
    status = Cow->Duplicated ? CowWriteFe(IrpContext,
                                          Vcb,
                                          Vcb->MetadataMirrorFileInfo,
                                          Cow->Mirror,
                                          Cow->MirrorRuns,
                                          Region)
                             : CowWriteFe(IrpContext,
                                          Vcb,
                                          Vcb->MetadataMirrorFileInfo,
                                          Cow->Main,
                                          Cow->MainRuns,
                                          Region);
    if (NT_SUCCESS(status))
        status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
    if (!NT_SUCCESS(status))
        UDFCowFail(Vcb, status);
    return status;
}

/*
 * Sector I/O hook. Returns FALSE when the request does not touch the
 * metadata area, so the caller handles it as before.
 */
BOOLEAN
UDFCowIo(IN PIRP_CONTEXT IrpContext,
         IN PVCB Vcb,
         IN LONGLONG StartingOffset,
         IN ULONG ByteCount,
         IN PVOID Buffer,
         IN BOOLEAN IsWrite,
         OUT NTSTATUS *Status)
{
    PUDF_COW cow;
    NTSTATUS status = STATUS_SUCCESS;
    uint32 lba, count, i, n, lbn, unit, offset, runEnd, end, dummy;
    BOOLEAN mirror, touches = FALSE, mutated = FALSE;
    int8 *p, *image = NULL;
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
    LARGE_INTEGER start, finish, frequency;
    uint32 dirtyUnits = 0;
#endif

    if (!Vcb->Cow || !ByteCount)
        return FALSE;
    if (Vcb->SectorShift >= 31 || Vcb->SectorSize != (1UL << Vcb->SectorShift) ||
        StartingOffset < 0 || ((StartingOffset | ByteCount) & (Vcb->SectorSize - 1)) ||
        (ULONGLONG)(StartingOffset >> Vcb->SectorShift) > MAXULONG)
    {
        *Status = STATUS_INVALID_PARAMETER;
        return TRUE;
    }
    lba = (uint32)(StartingOffset >> Vcb->SectorShift);
    count = ByteCount >> Vcb->SectorShift;
    if (count > MAXULONG - lba)
    {
        *Status = STATUS_INVALID_PARAMETER;
        return TRUE;
    }

#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
    start = KeQueryPerformanceCounter(&frequency);
#endif
    CowLock(Vcb, IsWrite);
    _SEH2_TRY
    {
        cow = Vcb->Cow;
        if (cow)
        {
            status = CowCheckHomeRange(cow, lba, count, IsWrite, &touches);
            if (IsWrite && NT_SUCCESS(status))
            {
                status = UDFCowFailureStatus(Vcb);
                if (NT_SUCCESS(status) && FlagOn(Vcb->VcbState,
                                                VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD))
                    status = STATUS_MEDIA_WRITE_PROTECTED;
            }
            /* A non-metadata write must not bypass sticky COW failure. */
            if (!NT_SUCCESS(status))
                touches = TRUE;
            if (touches && NT_SUCCESS(status))
            {
                for (i = 0; i < count && NT_SUCCESS(status); i += n)
                {
                    p = (int8 *)Buffer + (((SIZE_T)i) << Vcb->SectorShift);
                    lbn = CowHomeToLbn(cow, lba + i, &runEnd, &mirror);
                    if (lbn == LBA_OUT_OF_EXTENT)
                    {
                        for (n = 1; i + n < count &&
                                    CowHomeToLbn(cow, lba + i + n, &dummy, &mirror) == LBA_OUT_OF_EXTENT;
                             n++)
                            ;
                        if (IsWrite)
                            mutated = TRUE;
                        status = CowRaw(IrpContext, Vcb, lba + i, n, p, IsWrite);
                        continue;
                    }
                    unit = lbn / cow->UnitBlocks;
                    offset = lbn % cow->UnitBlocks;
                    end = min(cow->UnitBlocks - offset, runEnd - (lba + i));
                    end = min(end, count - i);
                    n = min(end, cow->MetadataBlocks - lbn);
                    if (!n || unit >= cow->Units)
                    {
                        status = STATUS_FILE_CORRUPT_ERROR;
                        break;
                    }
                    if (IsWrite)
                    {
                        if (!cow->Buffer[unit])
                        {
                            image = (int8 *)MyAllocatePool__(NonPagedPool, cow->UnitBytes);
                            if (!image)
                            {
                                status = STATUS_INSUFFICIENT_RESOURCES;
                                break;
                            }
                            if (offset || n != CowUnitCount(cow, unit))
                                status = CowLoadUnit(IrpContext, Vcb, cow, unit, image);
                            else
                                RtlZeroMemory(image, cow->UnitBytes);
                            if (!NT_SUCCESS(status))
                                break;
                            mutated = TRUE;
                            cow->Buffer[unit] = image;
                            image = NULL;
                            cow->Dirty[unit >> 3] |= (uint8)(1 << (unit & 7));
                            cow->DirtyUnits++;
                        }
                        mutated = TRUE;
                        RtlCopyMemory(cow->Buffer[unit] + (((SIZE_T)offset) << Vcb->SectorShift),
                                      p,
                                      ((SIZE_T)n) << Vcb->SectorShift);
                    }
                    else if (cow->Buffer[unit])
                    {
                        RtlCopyMemory(p,
                                      cow->Buffer[unit] + (((SIZE_T)offset) << Vcb->SectorShift),
                                      ((SIZE_T)n) << Vcb->SectorShift);
                    }
                    else
                    {
                        status = CowRegionIo(IrpContext, Vcb, cow, mirror, cow->Region, lbn, n, p, FALSE);
                    }
                }

                if (IsWrite && NT_SUCCESS(status) &&
                    (cow->DirtyUnits >= UDF_COW_DIRTY_KICK ||
                     (IrpContext && FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH))))
                    KeSetEvent(&cow->Wake, IO_NO_INCREMENT, FALSE);
            }
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
            dirtyUnits = cow->DirtyUnits;
#endif
        }
    }
    _SEH2_FINALLY
    {
        if (image)
            MyFreePool__(image);
        /* A partially buffered operation must not later be checkpointed. */
        if (mutated && (_SEH2_AbnormalTermination() || !NT_SUCCESS(status)))
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        CowUnlock(Vcb);
    }
    _SEH2_END;
    if (!touches)
        return FALSE;
    *Status = status;
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
    finish = KeQueryPerformanceCounter(NULL);
    UDFPrint(("UDF COW metadata %s: lba=%08lx blocks=%lu dirty_units=%lu "
              "ticks=%I64d frequency=%I64d status=%08lx\n",
              IsWrite ? "write" : "read",
              lba,
              count,
              dirtyUnits,
              finish.QuadPart - start.QuadPart,
              frequency.QuadPart,
              status));
#endif
    return TRUE;
}

/* All maps have passed the core release preflight. Compare rounded physical
 * reservations, ignoring sparse descriptors which do not own sectors. */
static BOOLEAN
CowFreeListOverlaps(PVCB Vcb, PUDF_COW_FREE List, PEXTENT_MAP Map)
{
    PUDF_COW_FREE node;
    uint32 i, j, blocks, otherBlocks;

    for (i = 0; Map[i].extLength & UDF_EXTENT_LENGTH_MASK; i++)
    {
        if ((Map[i].extLength >> 30) == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
            continue;
        blocks = ((Map[i].extLength & UDF_EXTENT_LENGTH_MASK) + Vcb->SectorSize - 1) >> Vcb->SectorShift;
        for (node = List; node; node = node->Next)
        {
            for (j = 0; node->Map[j].extLength & UDF_EXTENT_LENGTH_MASK; j++)
            {
                if ((node->Map[j].extLength >> 30) == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                    continue;
                otherBlocks = ((node->Map[j].extLength & UDF_EXTENT_LENGTH_MASK) + Vcb->SectorSize - 1) >> Vcb->SectorShift;
                if (CowRangesOverlap(Map[i].extLocation, blocks, node->Map[j].extLocation, otherBlocks))
                    return TRUE;
            }
        }
    }
    return FALSE;
}

/* Called with BitMapResource1 held from the core free routine. Keeps the
 * blocks allocated until a checkpoint no longer refers to them. */
BOOLEAN
UDFCowDeferFree(IN PVCB Vcb, IN PEXTENT_MAP Map)
{
    PUDF_COW cow = Vcb->Cow;
    PUDF_COW_FREE node;
    uint32 n;

    if (!NT_SUCCESS(UDFCowFailureStatus(Vcb)))
        return TRUE;
    if (!cow)
        return FALSE;
    /* Only the exact map selected by CowApplyFrees may bypass deferral.
     * Consume authorization before bitmap mutation can invoke callbacks. */
    if (cow->ApplyThread == PsGetCurrentThread() && cow->ApplyMap == Map)
    {
        cow->ApplyMap = NULL;
        return FALSE;
    }
    for (n = 0; Map[n].extLength & UDF_EXTENT_LENGTH_MASK; n++)
        ;
    if (!n)
        return TRUE;
    /* Do not admit a second owner for sectors already waiting to be
     * released. Retiring remains visible while TRIM runs without the
     * bitmap resource. A duplicate is corruption, not an immediate free. */
    if (CowFreeListOverlaps(Vcb, cow->Pending, Map) ||
        CowFreeListOverlaps(Vcb, cow->Waiting, Map) ||
        CowFreeListOverlaps(Vcb, cow->Retiring, Map))
    {
        UDFCowFail(Vcb, STATUS_FILE_CORRUPT_ERROR);
        return TRUE;
    }
    node = n > (((SIZE_T)-1) - MY_HEAP_ALIGN - sizeof(UDF_COW_FREE)) / sizeof(EXTENT_MAP)
               ? NULL
               : (PUDF_COW_FREE)MyAllocatePool__(NonPagedPool,
                                                 sizeof(UDF_COW_FREE) + n * sizeof(EXTENT_MAP));
    if (!node)
    {
        /* Returning FALSE would immediately free blocks still referenced
         * by the last durable checkpoint. Retain them even without a node. */
        UDFCowFail(Vcb, STATUS_INSUFFICIENT_RESOURCES);
        return TRUE;
    }
    RtlCopyMemory(node->Map, Map, (n + 1) * sizeof(EXTENT_MAP));
    node->Map[n].extLength = 0;
    node->Map[n].extLocation = 0;
    node->Next = cow->Pending;
    cow->Pending = node;
    return TRUE;
}

#define UDF_COW_TRIM_RANGES 256

typedef struct _UDF_COW_TRIM
{
    DEVICE_MANAGE_DATA_SET_ATTRIBUTES Header;
    DEVICE_DATA_SET_RANGE Ranges[UDF_COW_TRIM_RANGES];
} UDF_COW_TRIM, *PUDF_COW_TRIM;

static VOID
CowTrim(PVCB Vcb, PUDF_COW Cow, PUDF_COW_FREE List)
{
    PUDF_COW_TRIM request;
    PUDF_COW_FREE node;
    uint32 count = 0, i, lba, len;
    NTSTATUS status;
    IO_STATUS_BLOCK iosb;

    if (Cow->TrimUnsupported || !List || Vcb->SectorShift >= 31 ||
        Vcb->SectorSize != (1UL << Vcb->SectorShift))
        return;
    request = (PUDF_COW_TRIM)MyAllocatePool__(NonPagedPool, sizeof(UDF_COW_TRIM));
    if (!request)
        return;
    _SEH2_TRY
    {
        for (node = List; node; node = node->Next)
        {
            for (i = 0; node->Map[i].extLength & UDF_EXTENT_LENGTH_MASK; i++)
            {
                if ((node->Map[i].extLength >> 30) == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                    continue;
                lba = node->Map[i].extLocation;
                len = (node->Map[i].extLength & UDF_EXTENT_LENGTH_MASK) >> Vcb->SectorShift;
                /* Freed metadata blocks share the metadata area; only data
                 * blocks outside it are handed back to the device. */
                if (!len || len > MAXULONG - lba ||
                    (node->Map[i].extLength >> 30) == EXTENT_NEXT_EXTENT_ALLOCDESC ||
                    ((node->Map[i].extLength & UDF_EXTENT_LENGTH_MASK) & (Vcb->SectorSize - 1)) ||
                    !CowPartRangeValid(Vcb, lba, len) || CowInRuns(Cow, lba, len))
                    continue;
                if (count == UDF_COW_TRIM_RANGES)
                    break;
                request->Ranges[count].StartingOffset = ((LONGLONG)lba) << Vcb->SectorShift;
                request->Ranges[count].LengthInBytes = ((ULONGLONG)len) << Vcb->SectorShift;
                count++;
            }
        }
        if (count)
        {
            RtlZeroMemory(&request->Header, sizeof(request->Header));
            request->Header.Size = sizeof(request->Header);
            request->Header.Action = DeviceDsmAction_Trim;
            request->Header.DataSetRangesOffset = FIELD_OFFSET(UDF_COW_TRIM, Ranges);
            request->Header.DataSetRangesLength = count * sizeof(DEVICE_DATA_SET_RANGE);
            status = UDFPerformDevIoCtrl(IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES,
                                         Vcb->TargetDeviceObject,
                                         request,
                                         request->Header.DataSetRangesOffset +
                                             request->Header.DataSetRangesLength,
                                         NULL,
                                         0,
                                         TRUE,
                                         &iosb);
            if (status == STATUS_INVALID_DEVICE_REQUEST || status == STATUS_NOT_SUPPORTED ||
                status == STATUS_NOT_IMPLEMENTED || status == STATUS_INVALID_PARAMETER)
                Cow->TrimUnsupported = TRUE;
        }
    }
    _SEH2_FINALLY
    {
        MyFreePool__(request);
    }
    _SEH2_END;
}

static VOID
CowFreeList(PUDF_COW_FREE List)
{
    while (List)
    {
        PUDF_COW_FREE next = List->Next;
        MyFreePool__(List);
        List = next;
    }
}

static VOID
CowApplyFrees(PVCB Vcb, PUDF_COW Cow, PUDF_COW_FREE List)
{
    PUDF_COW_FREE node;

    BOOLEAN held = FALSE, applying = FALSE, dispose = Cow == NULL;

    if (!List)
        return;
    /* TRIM must finish while these blocks are still reserved. Once the
     * bitmap is released, a different file may immediately reuse them. */
    _SEH2_TRY
    {
        if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY))
            UDFCowFail(Vcb, STATUS_MEDIA_WRITE_PROTECTED);
        if (Cow && NT_SUCCESS(UDFCowFailureStatus(Vcb)))
            CowTrim(Vcb, Cow, List);
        held = UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
        if (!held)
            UDFCowFail(Vcb, STATUS_CANT_WAIT);
        else if (Cow && Cow->Retiring != List)
            UDFCowFail(Vcb, STATUS_FILE_CORRUPT_ERROR);
        else
        {
            /* The bitmap lock serializes removal of this owner with all
             * subsequent deferrals and physical allocation. */
            dispose = TRUE;
            if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY))
                UDFCowFail(Vcb, STATUS_MEDIA_WRITE_PROTECTED);
        }
        if (held && dispose && NT_SUCCESS(UDFCowFailureStatus(Vcb)))
        {
            if (Cow)
            {
                Cow->ApplyThread = PsGetCurrentThread();
                applying = TRUE;
            }
            for (node = List; node && NT_SUCCESS(UDFCowFailureStatus(Vcb)); node = node->Next)
            {
                if (Cow)
                    Cow->ApplyMap = node->Map;
                UDFMarkSpaceAsXXXNoProtect(Vcb, 0, node->Map, AS_DISCARDED);
                /* A successful release must consume its authorization. */
                if (Cow && Cow->ApplyMap)
                    UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
                if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY))
                    UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
            }
        }
    }
    _SEH2_FINALLY
    {
        if (applying)
        {
            Cow->ApplyMap = NULL;
            Cow->ApplyThread = NULL;
        }
        if (_SEH2_AbnormalTermination())
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        if (held)
        {
            if (Cow && dispose)
                Cow->Retiring = NULL;
            UDFReleaseResource(&(Vcb->BitMapResource1));
        }
        /* Never replay a partially executed bitmap free. If the bitmap
         * lock was not acquired, retain the published list for final owner
         * destruction; the sticky error prevents another checkpoint. */
        if (dispose)
            CowFreeList(List);
    }
    _SEH2_END;
}

static PUDF_COW_FREE
CowJoin(PUDF_COW_FREE A, PUDF_COW_FREE B)
{
    PUDF_COW_FREE tail = A;
    if (!A)
        return B;
    while (tail->Next)
        tail = tail->Next;
    tail->Next = B;
    return A;
}

static NTSTATUS
CowPrepareAlt(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_COW Cow);

/* Write all changed units to the other region and switch to it. */
static NTSTATUS
CowCheckpointLocked(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_COW Cow, BOOLEAN IntegrityReady)
{
    uint8 target = Cow->Region ^ 1;
    int8 *scratch;
    uint32 u, byte, bit;
    uint8 pending;
    NTSTATUS status = STATUS_SUCCESS;

    status = UDFCowFailureStatus(Vcb);
    if (!NT_SUCCESS(status))
        return status;
    if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD))
        return STATUS_MEDIA_WRITE_PROTECTED;
    if (!Cow->DirtyUnits)
        return STATUS_SUCCESS;
    if (!Cow->AltOnDisk)
    {
        /* A new dirty unit may have arrived after the outer preflight. */
        if (!IntegrityReady)
            return STATUS_CANT_WAIT;
        status = CowPrepareAlt(IrpContext, Vcb, Cow);
        if (!NT_SUCCESS(status))
            return status;
    }
    scratch = (int8 *)MyAllocatePool__(NonPagedPool, Cow->UnitBytes);
    if (!scratch)
        return STATUS_INSUFFICIENT_RESOURCES;
    _SEH2_TRY
    {
        for (byte = 0; byte < (Cow->Units + 7) / 8 && NT_SUCCESS(status); byte++)
        {
            pending = Cow->Dirty[byte] | Cow->Stale[byte];
            if (!pending)
                continue;
            for (bit = 0; bit < 8 && NT_SUCCESS(status); bit++)
            {
                int8 *image;

                if (!(pending & (1 << bit)))
                    continue;
                u = byte * 8 + bit;
                if (u >= Cow->Units)
                    break;
                image = Cow->Buffer[u];
                if (!image)
                {
                    status = CowLoadUnit(IrpContext, Vcb, Cow, u, scratch);
                    image = scratch;
                }
                if (NT_SUCCESS(status))
                    status = CowStoreUnit(IrpContext, Vcb, Cow, u, target, image);
            }
        }
    }
    _SEH2_FINALLY
    {
        MyFreePool__(scratch);
    }
    _SEH2_END;
    if (NT_SUCCESS(status))
        status = CowCommit(IrpContext, Vcb, Cow, target);
    if (Cow->Region != target)
        return status; // nothing committed; the changes stay buffered
    /* The old region now lags exactly by the units written from memory. */
    RtlZeroMemory(Cow->Stale, (Cow->Units + 7) / 8);
    for (byte = 0; byte < (Cow->Units + 7) / 8; byte++)
    {
        pending = Cow->Dirty[byte];
        for (bit = 0; bit < 8; bit++)
        {
            if (!(pending & (1 << bit)))
                continue;
            u = byte * 8 + bit;
            if (u >= Cow->Units)
                break;
            if (!Cow->Buffer[u])
                continue;
            Cow->Stale[u >> 3] |= (uint8)(1 << (u & 7));
            MyFreePool__(Cow->Buffer[u]);
            Cow->Buffer[u] = NULL;
        }
    }
    RtlZeroMemory(Cow->Dirty, (Cow->Units + 7) / 8);
    Cow->DirtyUnits = 0;
    Cow->Checkpoints++;
    InterlockedIncrement(&Vcb->CowDataEpoch);
    return status;
}

static NTSTATUS
CowCheckpointCore(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN BOOLEAN ApplyAllFrees)
{
    PUDF_COW cow = Vcb->Cow;
    PUDF_COW_FREE ready, pending, *link;
    ULONG previousCheckpoint;
    NTSTATUS status;
    BOOLEAN integrityReady = FALSE;
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
    LARGE_INTEGER start, finish, frequency;
    uint32 dirtyUnits;
#endif

    status = UDFCowFailureStatus(Vcb);
    if (!NT_SUCCESS(status) || !cow)
        return status;
    if (!ExIsResourceAcquiredExclusiveLite(&Vcb->VcbResource))
        return STATUS_CANT_WAIT;
    if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD))
        return STATUS_MEDIA_WRITE_PROTECTED;
    /* The integrity OPEN transition can acquire BitMapResource1 and issue
     * ordinary sector I/O. Never initiate it under CowResource. */
    if (!cow->AltOnDisk && cow->DirtyUnits)
    {
        status = UDFOpenIntegrityForWrite(IrpContext, Vcb, FALSE);
        if (status == STATUS_PENDING)
            status = STATUS_IO_DEVICE_ERROR;
        if (!NT_SUCCESS(status))
            return status;
        integrityReady = TRUE;
    }
    /* Keep both cohorts attached until a completed checkpoint. With the
     * VCB held exclusive, deferrals can only prepend to Pending. Snapshot
     * its old head so a newly deferred prefix never ages prematurely. */
    if (!UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE))
        return STATUS_CANT_WAIT;
    if (cow->Retiring)
    {
        UDFReleaseResource(&(Vcb->BitMapResource1));
        return STATUS_CANT_WAIT;
    }
    ready = cow->Waiting;
    pending = cow->Pending;
    UDFReleaseResource(&(Vcb->BitMapResource1));

#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
    start = KeQueryPerformanceCounter(&frequency);
#endif
    CowLock(Vcb, TRUE);
    _SEH2_TRY
    {
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
        dirtyUnits = cow->DirtyUnits;
#endif
        previousCheckpoint = cow->Checkpoints;
        status = CowCheckpointLocked(IrpContext, Vcb, cow, integrityReady);
        if (status == STATUS_PENDING)
        {
            status = STATUS_IO_DEVICE_ERROR;
            UDFCowFail(Vcb, status);
        }
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
        finish = KeQueryPerformanceCounter(NULL);
#endif
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination())
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        CowUnlock(Vcb);
    }
    _SEH2_END;

#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
    UDFPrint(("UDF COW checkpoint: dirty_units=%lu apply_all_frees=%u "
              "ticks=%I64d frequency=%I64d status=%08lx\n",
              dirtyUnits,
              ApplyAllFrees,
              finish.QuadPart - start.QuadPart,
              frequency.QuadPart,
              status));
#endif
    UNREFERENCED_PARAMETER(ApplyAllFrees);
    if (NT_SUCCESS(status))
        status = UDFCowFailureStatus(Vcb);
    if (!NT_SUCCESS(status) || cow->Checkpoints == previousCheckpoint)
        return status;

    /* Failure to reacquire leaves both lists attached. A later successful
     * checkpoint can safely age them; this only delays space reclamation. */
    if (!UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE))
        return STATUS_CANT_WAIT;
    _SEH2_TRY
    {
        status = UDFCowFailureStatus(Vcb);
        if (NT_SUCCESS(status))
        {
            for (link = &cow->Pending; *link && *link != pending; link = &(*link)->Next)
                ;
            if (*link != pending || cow->Waiting != ready || cow->Retiring)
            {
                status = STATUS_FILE_CORRUPT_ERROR;
                UDFCowFail(Vcb, status);
            }
            else
            {
                *link = NULL;
                cow->Waiting = pending;
                cow->Retiring = ready;
            }
        }
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&(Vcb->BitMapResource1));
    }
    _SEH2_END;
    if (!NT_SUCCESS(status))
        return status;
    CowApplyFrees(Vcb, cow, ready);
    return UDFCowFailureStatus(Vcb);
}

/*
 * Take the volume resource exclusive so no create, delete, rename or
 * cleanup is half done when the checkpoint records the metadata. Every
 * such operation holds that resource while it writes. Never blocks: a
 * blocked waiter would deadlock with UDFCowStop called by an owner, so it
 * polls, and skips this checkpoint if quiescence cannot be obtained.
 */
static BOOLEAN
CowQuiesce(PVCB Vcb, PUDF_COW Cow)
{
    LARGE_INTEGER delay;
    ULONG i;

    delay.QuadPart = -10LL * 1000 * 20;
    for (i = 0; i < UDF_COW_QUIESCE_TRIES; i++)
    {
        if (ExAcquireResourceExclusiveLite(&Vcb->VcbResource, FALSE))
            return TRUE;
        if (Cow && Cow->Stop)
            return FALSE;
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }
    return FALSE;
}

static VOID NTAPI
CowThread(PVOID Context)
{
    PVCB Vcb = (PVCB)Context;
    PUDF_COW cow = Vcb->Cow;
    LARGE_INTEGER timeout;
    struct IRP_CONTEXT irpContext;
    BOOLEAN held;

    timeout.QuadPart = -10LL * 1000 * 1000 * UDF_COW_INTERVAL_SEC;
    for (;;)
    {
        KeWaitForSingleObject(&cow->Wake, Executive, KernelMode, FALSE, &timeout);
        if (cow->Stop)
            break;
        if (Vcb->VcbCondition != VcbMounted ||
            FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD) ||
            (!cow->DirtyUnits && !cow->Pending && !cow->Waiting))
            continue;
        RtlZeroMemory(&irpContext, sizeof(irpContext));
        irpContext.NodeIdentifier.NodeTypeCode = UDF_NODE_TYPE_IRP_CONTEXT;
        irpContext.NodeIdentifier.NodeByteSize = sizeof(irpContext);
        irpContext.MajorFunction = IRP_MJ_FLUSH_BUFFERS;
        irpContext.Vcb = Vcb;
        irpContext.Flags = IRP_CONTEXT_FLAG_ON_STACK | IRP_CONTEXT_FLAG_WAIT;
        KeEnterCriticalRegion();
        held = CowQuiesce(Vcb, cow);
        _SEH2_TRY
        {
            _SEH2_TRY
            {
                // The preliminary mounted check is only a hint. A final
                // dismount may detach the VPB before we obtain VcbResource.
                if (held && !cow->Stop && Vcb->VcbCondition == VcbMounted &&
                    Vcb->Vpb && !FlagOn(Vcb->VcbState,
                        VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD))
                {
                    irpContext.RealDevice = Vcb->Vpb->RealDevice;
                    (VOID) UDFCowCheckpoint(&irpContext, Vcb, FALSE);
                }
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                UDFCowFail(Vcb, _SEH2_GetExceptionCode());
            }
            _SEH2_END;
        }
        _SEH2_FINALLY
        {
            if (held)
                ExReleaseResourceLite(&Vcb->VcbResource);
            KeLeaveCriticalRegion();
        }
        _SEH2_END;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/*
 * Make everything written so far durable, for a flush request. Call it
 * without holding the volume resource when possible, so the checkpoint
 * waits for other operations to finish their writes.
 */
NTSTATUS
UDFCowSync(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
    NTSTATUS status;
    BOOLEAN held = FALSE;

    status = UDFCowFailureStatus(Vcb);
    if (!NT_SUCCESS(status) || !Vcb->Cow)
        return status;
    KeEnterCriticalRegion();
    if (!ExIsResourceAcquiredExclusiveLite(&Vcb->VcbResource))
    {
        if (ExIsResourceAcquiredSharedLite(&Vcb->VcbResource))
        {
            KeLeaveCriticalRegion();
            return STATUS_CANT_WAIT;
        }
        held = ExAcquireResourceExclusiveLite(&Vcb->VcbResource, TRUE);
        if (!held)
        {
            KeLeaveCriticalRegion();
            return STATUS_CANT_WAIT;
        }
    }
    _SEH2_TRY
    {
        status = UDFCowCheckpoint(IrpContext, Vcb, FALSE);
    }
    _SEH2_FINALLY
    {
        if (held)
            ExReleaseResourceLite(&Vcb->VcbResource);
        KeLeaveCriticalRegion();
    }
    _SEH2_END;
    return status;
}

static NTSTATUS
CowStopThread(PUDF_COW Cow)
{
    NTSTATUS status;

    if (!Cow->Thread)
        return STATUS_SUCCESS;
    InterlockedExchange(&Cow->Stop, 1);
    KeSetEvent(&Cow->Wake, IO_NO_INCREMENT, FALSE);
    /* Only a completed wait proves that the worker no longer owns Cow.
     * Keep the handle and owner on refusal; final teardown may retry. */
    status = ZwWaitForSingleObject(Cow->Thread, FALSE, NULL);
    if (status != STATUS_SUCCESS)
        return NT_SUCCESS(status) ? STATUS_IO_DEVICE_ERROR : status;
    status = ZwClose(Cow->Thread);
    if (status != STATUS_SUCCESS)
        return NT_SUCCESS(status) ? STATUS_IO_DEVICE_ERROR : status;
    Cow->Thread = NULL;
    return STATUS_SUCCESS;
}

static VOID
CowFree(PUDF_COW Cow)
{
    uint32 u;

    if (Cow->Buffer)
    {
        for (u = 0; u < Cow->Units; u++)
            if (Cow->Buffer[u])
                MyFreePool__(Cow->Buffer[u]);
        MyFreePool__(Cow->Buffer);
    }
    if (Cow->Dirty)
        MyFreePool__(Cow->Dirty);
    if (Cow->Stale)
        MyFreePool__(Cow->Stale);
    for (u = 0; u < Cow->AltMapCount; u++)
        MyFreePool__(Cow->AltMaps[u]);
    CowFreeList(Cow->Pending);
    CowFreeList(Cow->Waiting);
    CowFreeList(Cow->Retiring);
    MyFreePool__(Cow);
}

/* Build the extent list of a Metadata (Mirror) File; FALSE if this layout
 * cannot be committed with one FE sector. */
static BOOLEAN
CowBuildRuns(PVCB Vcb, PUDF_FILE_INFO FileInfo, PUDF_COW_RUN Runs, uint32 *Count)
{
    PEXTENT_MAP map;
    uint32 i, j, lbn = 0;

    if (!CowFeLayout(Vcb, FileInfo, 0, NULL) || !(map = FileInfo->Dloc->DataLoc.Mapping))
        return FALSE;
    for (i = 0; map[i].extLength & UDF_EXTENT_LENGTH_MASK; i++)
    {
        uint32 bytes = map[i].extLength & UDF_EXTENT_LENGTH_MASK;
        uint32 blocks = bytes >> Vcb->SectorShift;
        if (i == UDF_COW_MAX_RUNS || (map[i].extLength >> 30) != EXTENT_RECORDED_ALLOCATED ||
            (bytes & (Vcb->SectorSize - 1)) || blocks > MAXULONG - lbn ||
            !CowPartRangeValid(Vcb, map[i].extLocation, blocks))
            return FALSE;
        for (j = 0; j < i; j++)
            if (CowRangesOverlap(map[i].extLocation, blocks, Runs[j].Lba[0], Runs[j].Blocks))
                return FALSE;
        Runs[i].Lbn = lbn;
        Runs[i].Blocks = blocks;
        Runs[i].Lba[0] = map[i].extLocation;
        Runs[i].Lba[1] = 0;
        lbn += blocks;
    }
    if (!i || !CowFeLayout(Vcb, FileInfo, i, NULL))
        return FALSE;
    *Count = i;
    return TRUE;
}

/* Mark Blocks at Lba allocated in the on-disk space bitmap now, so the
 * second region is never seen as free once a commit refers to it. */
static NTSTATUS
CowMarkOnDisk(PIRP_CONTEXT IrpContext, PVCB Vcb, uint32 Lba, uint32 Blocks, int8 *Sector)
{
    uint32 ref = Vcb->MetadataPhysRef;
    uint32 root, length, bitmap, bitmapLba, bit, last = ~0u;
    NTSTATUS status = STATUS_SUCCESS;
    PSPACE_BITMAP_DESC desc;

    if (ref >= Vcb->PartitionMaps || Vcb->SectorSize != 512 || Vcb->SectorShift != 9)
        return STATUS_FILE_CORRUPT_ERROR;
    root = Vcb->Partitions[ref].PartitionRoot;
    length = Vcb->Partitions[ref].PartitionLen;
    bitmap = Vcb->Partitions[ref].UspaceBitmap;
    if (!Blocks || Lba < root || length > MAXULONG - root || bitmap >= length ||
        Lba - root >= length || Blocks > length - (Lba - root))
        return STATUS_FILE_CORRUPT_ERROR;
    bit = Lba - root;
    if ((sizeof(SPACE_BITMAP_DESC) + ((bit + Blocks - 1) >> 3)) / Vcb->SectorSize >= length - bitmap)
        return STATUS_FILE_CORRUPT_ERROR;
    bitmapLba = root + bitmap;
    status = CowRaw(IrpContext, Vcb, bitmapLba, 1, Sector, FALSE);
    if (!NT_SUCCESS(status))
        return status;
    desc = (PSPACE_BITMAP_DESC)Sector;
    if (!UDFTaggedSectorValid(Vcb, Sector, bitmap) || desc->descTag.tagIdent != TID_SPACE_BITMAP_DESC ||
        desc->descTag.descCRCLength > sizeof(SPACE_BITMAP_DESC) - sizeof(tag) ||
        desc->numOfBits > length || bit >= desc->numOfBits || Blocks > desc->numOfBits - bit ||
        desc->numOfBytes < ((ULONGLONG)desc->numOfBits + 7) / 8 ||
        ((bit + Blocks - 1) >> 3) >= desc->numOfBytes ||
        ((ULONGLONG)sizeof(SPACE_BITMAP_DESC) + desc->numOfBytes + Vcb->SectorSize - 1) /
            Vcb->SectorSize > length - bitmap)
        return STATUS_FILE_CORRUPT_ERROR;
    /* The first sector is already in memory. Only write it if a target
     * bit lies there; no rewrite of the header for a later-sector range. */
    if ((sizeof(SPACE_BITMAP_DESC) + (bit >> 3)) / Vcb->SectorSize == 0)
        last = bitmapLba;

    for (; Blocks; Blocks--, bit++)
    {
        uint32 byte = sizeof(SPACE_BITMAP_DESC) + (bit >> 3);
        uint32 sector = bitmapLba + byte / Vcb->SectorSize;
        if (sector != last)
        {
            if (last != ~0u)
            {
                status = CowRaw(IrpContext, Vcb, last, 1, Sector, TRUE);
                if (!NT_SUCCESS(status))
                    return status;
            }
            status = CowRaw(IrpContext, Vcb, sector, 1, Sector, FALSE);
            if (!NT_SUCCESS(status))
                return status;
            last = sector;
        }
        Sector[byte % Vcb->SectorSize] &= (uint8) ~(1 << (bit & 7));
    }
    if (last != ~0u)
        status = CowRaw(IrpContext, Vcb, last, 1, Sector, TRUE);
    return status;
}

/*
 * Before the first commit that points into the second region: open the
 * integrity record (so a crash makes the next mount check the volume and
 * give the unused region back) and mark the second region in use in the
 * on-disk space bitmap.
 */
static NTSTATUS
CowPrepareAlt(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_COW Cow)
{
    NTSTATUS status = STATUS_SUCCESS;
    int8 *sector;
    uint32 i;

    if (Cow->BitmapUsable)
    {
        sector = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
        if (!sector)
            return STATUS_INSUFFICIENT_RESOURCES;
        _SEH2_TRY
        {
            for (i = 0;
                 i < Cow->MainRuns + (Cow->Duplicated ? Cow->MirrorRuns : 0) && NT_SUCCESS(status);
                 i++)
            {
                PUDF_COW_RUN run = i < Cow->MainRuns ? &Cow->Main[i] : &Cow->Mirror[i - Cow->MainRuns];
                if (run->Lbn < Cow->Limit && run->Lba[1] != run->Lba[0])
                    status = CowMarkOnDisk(IrpContext, Vcb, run->Lba[1], run->Blocks, sector);
            }
        }
        _SEH2_FINALLY
        {
            MyFreePool__(sector);
        }
        _SEH2_END;
        if (!NT_SUCCESS(status))
        {
            UDFCowFail(Vcb, status);
            return status;
        }
    }
    status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
    if (NT_SUCCESS(status))
        Cow->AltOnDisk = TRUE;
    return status;
}

/* Blocks the second region takes from the free space (reported as free,
 * since the region only holds a copy of the metadata). */
uint32
UDFCowReservedBlocks(IN PVCB Vcb)
{
    uint32 blocks;

    CowLock(Vcb, FALSE);
    blocks = Vcb->Cow ? Vcb->Cow->AltBlocks : 0;
    CowUnlock(Vcb);
    return blocks;
}

/* Split the run containing Limit so every run lies wholly below or above
 * it; runs above it keep a single (home) location. */
static BOOLEAN
CowSplitRuns(PUDF_COW_RUN Runs, uint32 *Count, uint32 Limit)
{
    uint32 i;

    for (i = 0; i < *Count; i++)
    {
        PUDF_COW_RUN r = &Runs[i];
        if (Limit > r->Lbn && Limit - r->Lbn < r->Blocks)
        {
            uint32 head = Limit - r->Lbn;
            if (*Count == UDF_COW_MAX_RUNS)
                return FALSE;
            RtlMoveMemory(&Runs[i + 2], &Runs[i + 1], (*Count - i - 1) * sizeof(UDF_COW_RUN));
            Runs[i + 1].Lbn = Limit;
            Runs[i + 1].Blocks = r->Blocks - head;
            Runs[i + 1].Lba[0] = r->Lba[0] + head;
            r->Blocks = head;
            (*Count)++;
            break;
        }
    }
    for (i = 0; i < *Count; i++)
        if (Runs[i].Lbn >= Limit)
            Runs[i].Lba[1] = Runs[i].Lba[0];
    return TRUE;
}

/* First metadata block past the last one in use. */
static uint32
CowUsedEnd(PVCB Vcb, uint32 Blocks)
{
    uint32 b = Blocks;

    while (b)
    {
        if (!(b & 7) && b >= 8 && Vcb->MetadataBitmap[(b >> 3) - 1] == 0xFF)
        {
            b -= 8;
            continue;
        }
        if (!(Vcb->MetadataBitmap[(b - 1) >> 3] & (1 << ((b - 1) & 7))))
            break;
        b--;
    }
    return b;
}

static uint32
CowPickLimit(PVCB Vcb, PUDF_COW Cow, uint32 MinLimit)
{
    uint32 used, limit, headroom;

    used = CowUsedEnd(Vcb, Cow->MetadataBlocks);
    limit = max(used, MinLimit);
    headroom = max((uint32)UDF_COW_HEADROOM, limit / 4);
    if (limit > Cow->MetadataBlocks - min(headroom, Cow->MetadataBlocks))
        return Cow->MetadataBlocks;
    limit += headroom;
    limit = (limit + Cow->UnitBlocks - 1) / Cow->UnitBlocks * Cow->UnitBlocks;
    return min(limit, Cow->MetadataBlocks);
}

/* BitMapResource1 is held. Do not scan a stale or short bitmap, and
 * do not publish another COW region on a failed or retired volume. */
static NTSTATUS
CowLayoutStatus(PVCB Vcb, uint32 Blocks)
{
    NTSTATUS status = UDFCowFailureStatus(Vcb);
    if (!NT_SUCCESS(status))
        return status;
    if (Vcb->VcbCondition != VcbMounted ||
        FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD))
        return STATUS_MEDIA_WRITE_PROTECTED;
    if (!Blocks || Blocks != Vcb->MetadataBitCount || !Vcb->MetadataBitmap ||
        Blocks / 8 + (Blocks % 8 != 0) > Vcb->MetadataBitmapByteCount)
        return STATUS_FILE_CORRUPT_ERROR;
    return STATUS_SUCCESS;
}

/* These maps still describe private reservations. Never retry release
 * after a sticky failure or an exception in allocation/physical I/O. */
static VOID
CowDiscardPrivateMaps(PVCB Vcb, PEXTENT_MAP *Maps, uint32 Count)
{
    uint32 i;
    for (i = 0; i < Count && NT_SUCCESS(UDFCowFailureStatus(Vcb)) &&
                !FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD); i++)
        UDFMarkSpaceAsXXX(Vcb, 0, Maps[i], AS_DISCARDED);
}

static NTSTATUS
CowStartEx(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN uint32 MinLimit)
{
    PUDF_COW cow;
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    uint32 i, u, ref, align;
    BOOLEAN bitmapHeld = FALSE, cowHeld = FALSE, published = FALSE;
    BOOLEAN reservationStarted = FALSE;
    HANDLE thread;
    OBJECT_ATTRIBUTES attributes;
    BOOLEAN bitmapUsable;

    ref = Vcb->MetadataPhysRef;
    if (!NT_SUCCESS(UDFCowFailureStatus(Vcb)))
        return UDFCowFailureStatus(Vcb);
    if (!Vcb->Partitions || Vcb->Cow || Vcb->VcbCondition != VcbMounted ||
        FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD) ||
        !Vcb->MetadataFileInfo || !Vcb->MetadataMirrorFileInfo || !Vcb->MetadataBitmap ||
        Vcb->SectorSize != 512 || Vcb->SectorShift != 9 || Vcb->CDR_Mode ||
        Vcb->SparingTable || ref >= Vcb->PartitionMaps || !Vcb->MetadataBitCount ||
        Vcb->Partitions[ref].PartitionLen > MAXULONG - Vcb->Partitions[ref].PartitionRoot)
        return STATUS_NOT_SUPPORTED;
    bitmapUsable = Vcb->Partitions[ref].UspaceBitmap != 0xFFFFFFFF &&
                   Vcb->Partitions[ref].UspaceBitmap < Vcb->Partitions[ref].PartitionLen;

    cow = (PUDF_COW)MyAllocatePool__(NonPagedPool, sizeof(UDF_COW));
    if (!cow)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(cow, sizeof(UDF_COW));
    _SEH2_TRY
    {
        cow->Duplicated = (Vcb->MetadataFlags & UDF_METADATA_DUPLICATED) != 0;
        if (!CowBuildRuns(Vcb, Vcb->MetadataFileInfo, cow->Main, &cow->MainRuns) ||
            (cow->Duplicated
                 ? !CowBuildRuns(Vcb, Vcb->MetadataMirrorFileInfo, cow->Mirror, &cow->MirrorRuns)
                 : !CowFeLayout(Vcb, Vcb->MetadataMirrorFileInfo, cow->MainRuns, NULL)))
            goto fail;
        if (cow->Duplicated)
            for (i = 0; i < cow->MainRuns; i++)
                for (u = 0; u < cow->MirrorRuns; u++)
                    if (CowRangesOverlap(cow->Main[i].Lba[0], cow->Main[i].Blocks,
                                         cow->Mirror[u].Lba[0], cow->Mirror[u].Blocks))
                        goto fail;
        cow->MetadataBlocks = Vcb->MetadataBitCount;
        if (cow->Main[cow->MainRuns - 1].Lbn + cow->Main[cow->MainRuns - 1].Blocks <
            cow->MetadataBlocks ||
            (cow->Duplicated &&
             cow->Mirror[cow->MirrorRuns - 1].Lbn + cow->Mirror[cow->MirrorRuns - 1].Blocks <
                 cow->MetadataBlocks) || cow->MetadataBlocks > MAXULONG - UDF_COW_UNIT_BLOCKS)
            goto fail;
        cow->UnitBlocks = UDF_COW_UNIT_BLOCKS;
        cow->UnitBytes = UDF_COW_UNIT_BLOCKS << Vcb->SectorShift;

        /* Cover the blocks in use plus headroom, not the whole area. */
        if (!UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE))
        {
            status = STATUS_CANT_WAIT;
            goto fail;
        }
        bitmapHeld = TRUE;
        status = CowLayoutStatus(Vcb, cow->MetadataBlocks);
        if (!NT_SUCCESS(status))
            goto fail;
        cow->Limit = CowPickLimit(Vcb, cow, MinLimit);
        UDFReleaseResource(&(Vcb->BitMapResource1));
        bitmapHeld = FALSE;
        status = STATUS_NOT_SUPPORTED;
        if (!CowSplitRuns(cow->Main, &cow->MainRuns, cow->Limit) ||
            (cow->Duplicated && !CowSplitRuns(cow->Mirror, &cow->MirrorRuns, cow->Limit)))
            goto fail;
        if (!CowFeLayout(Vcb, Vcb->MetadataFileInfo, cow->MainRuns, NULL) ||
            !CowFeLayout(Vcb, Vcb->MetadataMirrorFileInfo,
                         cow->Duplicated ? cow->MirrorRuns : cow->MainRuns, NULL))
            goto fail;
        cow->Units = (cow->MetadataBlocks + cow->UnitBlocks - 1) / cow->UnitBlocks;
        cow->Buffer = (int8 **)MyAllocatePool__(NonPagedPool, cow->Units * sizeof(int8 *));
        if (cow->Buffer)
            RtlZeroMemory(cow->Buffer, cow->Units * sizeof(int8 *));
        cow->Dirty = (uint8 *)MyAllocatePool__(NonPagedPool, (cow->Units + 7) / 8);
        cow->Stale = (uint8 *)MyAllocatePool__(NonPagedPool, (cow->Units + 7) / 8);
        if (!cow->Buffer || !cow->Dirty || !cow->Stale)
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
            goto fail;
        }
        RtlZeroMemory(cow->Dirty, (cow->Units + 7) / 8);
        RtlZeroMemory(cow->Stale, (cow->Units + 7) / 8);

        /* The second region is marked in use on disk only when the first
         * checkpoint is about to use it (CowPrepareAlt), so mounting and
         * closing a volume without changes leaves its bitmap untouched. */
        cow->BitmapUsable = bitmapUsable;

        /* Second region: one aligned run per extent, the same size. */
        align = Vcb->MetadataAlignUnit ? Vcb->MetadataAlignUnit : 1;
        for (i = 0; i < cow->MainRuns + (cow->Duplicated ? cow->MirrorRuns : 0); i++)
        {
            PUDF_COW_RUN run = i < cow->MainRuns ? &cow->Main[i] : &cow->Mirror[i - cow->MainRuns];
            if (run->Lbn >= cow->Limit)
                continue;
            reservationStarted = TRUE;
            status = UDFAllocAlignedRun(IrpContext,
                                        Vcb,
                                        run->Blocks,
                                        align,
                                        &run->Lba[1],
                                        &cow->AltMaps[cow->AltMapCount]);
            if (status == STATUS_PENDING)
            {
                UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
                status = STATUS_IO_DEVICE_ERROR;
            }
            if (!NT_SUCCESS(status))
                goto fail;
            cow->AltMapCount++;
            cow->AltBlocks += run->Blocks;
            status = UDFCowFailureStatus(Vcb);
            if (!NT_SUCCESS(status))
                goto fail;
        }

        /* The second region holds nothing yet: the first checkpoint copies
         * every unit up to the last block in use. Free blocks below it are
         * copied too, since a damaged bitmap can show a block in use as free. */
        KeInitializeEvent(&cow->Wake, SynchronizationEvent, FALSE);
        if (!UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE))
        {
            status = STATUS_CANT_WAIT;
            goto fail;
        }
        bitmapHeld = TRUE;
        status = CowLayoutStatus(Vcb, cow->MetadataBlocks);
        if (!NT_SUCCESS(status))
            goto fail;
        CowLock(Vcb, TRUE);
        cowHeld = TRUE;
        status = CowLayoutStatus(Vcb, cow->MetadataBlocks);
        if (!NT_SUCCESS(status))
            goto fail;
        if (Vcb->Cow)
        {
            status = STATUS_CANT_WAIT;
            goto fail;
        }
        /* Compute the stale units from the same snapshot used to publish.
         * Allocations since reservation must not escape the initial copy. */
        {
            uint32 used = CowUsedEnd(Vcb, cow->MetadataBlocks);
            uint32 usedUnits = (used + cow->UnitBlocks - 1) / cow->UnitBlocks;
            if (used > cow->Limit)
            {
                status = STATUS_RETRY;
                goto fail;
            }
            for (u = 0; u < usedUnits && u < cow->Units; u++)
                cow->Stale[u >> 3] |= (uint8)(1 << (u & 7));
        }
        InterlockedIncrement(&Vcb->CowDataEpoch);
        Vcb->Cow = cow;
        published = TRUE;
        CowUnlock(Vcb);
        cowHeld = FALSE;
        UDFReleaseResource(&(Vcb->BitMapResource1));
        bitmapHeld = FALSE;

        InitializeObjectAttributes(&attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
        status = PsCreateSystemThread(&thread, SYNCHRONIZE, &attributes, NULL, NULL, CowThread, Vcb);
        if (NT_SUCCESS(status))
            cow->Thread = thread;
        if (!NT_SUCCESS(status))
        {
            /* Without the thread, checkpoints still run on every flush. */
            cow->Thread = NULL;
            status = STATUS_SUCCESS;
        }
        UDFPrint(("UDF COW: on, %lu of %lu metadata blocks in %lu+%lu extents\n",
                  (ULONG)cow->Limit,
                  (ULONG)cow->MetadataBlocks,
                  (ULONG)cow->MainRuns,
                  (ULONG)cow->MirrorRuns));
        status = STATUS_SUCCESS;

fail:
        ;
    }
    _SEH2_FINALLY
    {
        if (cowHeld)
            CowUnlock(Vcb);
        if (bitmapHeld)
            UDFReleaseResource(&(Vcb->BitMapResource1));
        if (_SEH2_AbnormalTermination() && (reservationStarted || published))
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        if (!published)
        {
            _SEH2_TRY
            {
                CowDiscardPrivateMaps(Vcb, cow->AltMaps, cow->AltMapCount);
            }
            _SEH2_FINALLY
            {
                if (_SEH2_AbnormalTermination())
                    UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
                CowFree(cow);
            }
            _SEH2_END;
            UDFPrint(("UDF COW: not used for this volume (%lx)\n", status));
        }
    }
    _SEH2_END;
    return NT_SUCCESS(UDFCowFailureStatus(Vcb)) ? status : UDFCowFailureStatus(Vcb);
}

static NTSTATUS
CowStartCore(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
    NTSTATUS status;
    int tries;

    for (tries = 0; tries < 3; tries++)
    {
        status = CowStartEx(IrpContext, Vcb, 0);
        if (status != STATUS_RETRY)
            break;
    }
    return status;
}

/* Metadata allocations must stay below this while copy-on-write is on.
 * Called with BitMapResource1 held. */
uint32
UDFCowMetadataLimit(IN PVCB Vcb)
{
    PUDF_COW cow = Vcb->Cow;
    return cow ? cow->Limit : Vcb->MetadataBitCount;
}

/*
 * Cover more of the metadata area without stopping: give the next part a
 * second region too. That part holds only free blocks (allocations stay
 * below Limit), so nothing has to be copied; the next commit records the
 * new extents. FALSE when the layout has no room for more extents.
 */
static BOOLEAN
CowWidenInPlace(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_COW Cow, uint32 Want)
{
    UDF_COW_RUN main[UDF_COW_MAX_RUNS], mirror[UDF_COW_MAX_RUNS];
    PEXTENT_MAP maps[2 * UDF_COW_MAX_RUNS];
    uint32 mainRuns, mirrorRuns, limit, oldLimit, oldCount, i, mapCount = 0, added = 0;
    BOOLEAN oldAltOnDisk, oldBitmapUsable;
    int8 *sector = NULL;
    BOOLEAN ok = FALSE, bitmapHeld = FALSE, cowHeld = FALSE;
    BOOLEAN reservationStarted = FALSE;
    NTSTATUS status;

    _SEH2_TRY
    {
        if (!UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE))
            goto done;
        bitmapHeld = TRUE;
        if (Vcb->Cow != Cow)
            goto done;
        status = CowLayoutStatus(Vcb, Cow->MetadataBlocks);
        if (!NT_SUCCESS(status))
        {
            if (status == STATUS_FILE_CORRUPT_ERROR)
                UDFCowFail(Vcb, status);
            goto done;
        }
        limit = CowPickLimit(Vcb, Cow, Want);
        CowLock(Vcb, FALSE);
        cowHeld = TRUE;
        oldLimit = Cow->Limit;
        oldCount = Cow->AltMapCount;
        oldAltOnDisk = Cow->AltOnDisk;
        oldBitmapUsable = Cow->BitmapUsable;
        RtlCopyMemory(main, Cow->Main, sizeof(main));
        RtlCopyMemory(mirror, Cow->Mirror, sizeof(mirror));
        mainRuns = Cow->MainRuns;
        mirrorRuns = Cow->MirrorRuns;
        CowUnlock(Vcb);
        cowHeld = FALSE;
        UDFReleaseResource(&(Vcb->BitMapResource1));
        bitmapHeld = FALSE;
        if (limit <= oldLimit)
            goto done;

        if (!CowSplitRuns(main, &mainRuns, limit) ||
            (Cow->Duplicated && !CowSplitRuns(mirror, &mirrorRuns, limit)) ||
            oldCount + mainRuns + mirrorRuns > 2 * UDF_COW_MAX_RUNS)
            goto done;
        if (!CowFeLayout(Vcb, Vcb->MetadataFileInfo, mainRuns, NULL) ||
            !CowFeLayout(Vcb, Vcb->MetadataMirrorFileInfo,
                         Cow->Duplicated ? mirrorRuns : mainRuns, NULL))
            goto done;
        sector = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
        if (!sector)
            goto done;

        for (i = 0; i < mainRuns + (Cow->Duplicated ? mirrorRuns : 0); i++)
        {
            PUDF_COW_RUN run = i < mainRuns ? &main[i] : &mirror[i - mainRuns];
            uint32 align = Vcb->MetadataAlignUnit ? Vcb->MetadataAlignUnit : 1;
            if (run->Lbn < oldLimit || run->Lbn >= limit)
                continue;
            reservationStarted = TRUE;
            status =
                UDFAllocAlignedRun(IrpContext, Vcb, run->Blocks, align, &run->Lba[1], &maps[mapCount]);
            if (status == STATUS_PENDING)
                UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
            if (status == STATUS_PENDING || !NT_SUCCESS(status))
                goto done;
            mapCount++;
            added += run->Blocks;
            if (!NT_SUCCESS(UDFCowFailureStatus(Vcb)))
                goto done;
            if (oldAltOnDisk && oldBitmapUsable)
            {
                status = CowMarkOnDisk(IrpContext, Vcb, run->Lba[1], run->Blocks, sector);
                if (status == STATUS_PENDING || !NT_SUCCESS(status))
                {
                    UDFCowFail(Vcb, status);
                    goto done;
                }
            }
        }

        if (!UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE))
            goto done;
        bitmapHeld = TRUE;
        if (Vcb->Cow != Cow)
            goto done;
        status = CowLayoutStatus(Vcb, Cow->MetadataBlocks);
        if (!NT_SUCCESS(status))
        {
            if (status == STATUS_FILE_CORRUPT_ERROR)
                UDFCowFail(Vcb, status);
            goto done;
        }
        CowLock(Vcb, TRUE);
        cowHeld = TRUE;
        status = CowLayoutStatus(Vcb, Cow->MetadataBlocks);
        if (!NT_SUCCESS(status) || Vcb->Cow != Cow || Cow->Limit != oldLimit ||
            Cow->AltMapCount != oldCount || Cow->AltOnDisk != oldAltOnDisk ||
            Cow->BitmapUsable != oldBitmapUsable || added > MAXULONG - Cow->AltBlocks)
            goto done;
        RtlCopyMemory(Cow->Main, main, sizeof(main));
        RtlCopyMemory(Cow->Mirror, mirror, sizeof(mirror));
        Cow->MainRuns = mainRuns;
        Cow->MirrorRuns = mirrorRuns;
        for (i = 0; i < mapCount; i++)
            Cow->AltMaps[Cow->AltMapCount++] = maps[i];
        Cow->AltBlocks += added;
        mapCount = 0;
        Cow->Limit = limit;
        CowUnlock(Vcb);
        cowHeld = FALSE;
        UDFReleaseResource(&(Vcb->BitMapResource1));
        bitmapHeld = FALSE;
        UDFPrint(("UDF COW: now covering %lu metadata blocks\n", (ULONG)limit));
        ok = TRUE;
done:
        ;
    }
    _SEH2_FINALLY
    {
        if (cowHeld)
            CowUnlock(Vcb);
        if (bitmapHeld)
            UDFReleaseResource(&(Vcb->BitMapResource1));
        if (_SEH2_AbnormalTermination() && reservationStarted)
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        _SEH2_TRY
        {
            CowDiscardPrivateMaps(Vcb, maps, mapCount);
        }
        _SEH2_FINALLY
        {
            if (_SEH2_AbnormalTermination())
                UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
            for (i = 0; i < mapCount; i++)
                MyFreePool__(maps[i]);
            if (sector)
                MyFreePool__(sector);
        }
        _SEH2_END;
    }
    _SEH2_END;
    return ok;
}

static NTSTATUS CowStopCore(PIRP_CONTEXT IrpContext, PVCB Vcb);

/* Cover at least Blocks more metadata blocks: in place when possible,
 * otherwise by rebuilding the second region. */
static NTSTATUS
CowWidenCore(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN uint32 Blocks)
{
    PUDF_COW cow = Vcb->Cow;
    uint32 want;
    NTSTATUS status;
    int tries;

    status = UDFCowFailureStatus(Vcb);
    if (!NT_SUCCESS(status) || !cow)
        return status;
    if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD))
        return STATUS_MEDIA_WRITE_PROTECTED;
    if (cow->Limit > cow->MetadataBlocks)
    {
        UDFCowFail(Vcb, STATUS_FILE_CORRUPT_ERROR);
        return STATUS_FILE_CORRUPT_ERROR;
    }
    want = cow->Limit + min(Blocks, cow->MetadataBlocks - cow->Limit);
    if (CowWidenInPlace(IrpContext, Vcb, cow, want))
        return UDFCowFailureStatus(Vcb);
    status = UDFCowFailureStatus(Vcb);
    if (!NT_SUCCESS(status))
        return status;
    if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD))
        return STATUS_MEDIA_WRITE_PROTECTED;
    status = CowStopCore(IrpContext, Vcb);
    if (status == STATUS_PENDING || (NT_SUCCESS(status) && Vcb->Cow))
    {
        UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        return STATUS_IO_DEVICE_ERROR;
    }
    if (!NT_SUCCESS(status))
        return status;
    for (tries = 0; tries < 3; tries++)
    {
        status = CowStartEx(IrpContext, Vcb, want);
        if (status != STATUS_RETRY)
            break;
    }
    /* Without copy-on-write the allocation proceeds over the whole area,
     * unless a failed transition has quarantined the volume. */
    return UDFCowFailureStatus(Vcb);
}

/*
 * Commit what is buffered, move the disk back to the home region, free the
 * second region and turn copy-on-write off. Used before a full volume
 * flush and before the Metadata File grows, since both rewrite its FEs.
 */
static NTSTATUS
CowStopCore(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
    PUDF_COW cow = Vcb->Cow;
    PUDF_COW_FREE all = NULL;
    NTSTATUS status;
    int8 *scratch;
    uint32 u, i;

    status = UDFCowFailureStatus(Vcb);
    if (!NT_SUCCESS(status) || !cow)
        return status;
    if (!ExIsResourceAcquiredExclusiveLite(&Vcb->VcbResource) ||
        ExIsResourceAcquiredSharedLite(&Vcb->BitMapResource1) || cow->Retiring)
        return STATUS_CANT_WAIT;
    status = CowStopThread(cow);
    if (!NT_SUCCESS(status))
    {
        UDFCowFail(Vcb, status);
        return status;
    }

    status = CowCheckpointCore(IrpContext, Vcb, FALSE);
    if (status == STATUS_PENDING)
    {
        UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        return STATUS_IO_DEVICE_ERROR;
    }
    if (!NT_SUCCESS(status))
        return status;

    scratch = NULL;
    CowLock(Vcb, TRUE);
    _SEH2_TRY
    {
        if (Vcb->Cow != cow)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            UDFCowFail(Vcb, status);
        }
        else if (cow->Region != 0)
        {
            scratch = (int8 *)MyAllocatePool__(NonPagedPool, cow->UnitBytes);
            status = scratch ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
            for (u = 0; u < cow->Units && NT_SUCCESS(status); u++)
            {
                if (!CowStale(cow, u))
                    continue;
                status = CowLoadUnit(IrpContext, Vcb, cow, u, scratch);
                if (NT_SUCCESS(status))
                    status = CowStoreUnit(IrpContext, Vcb, cow, u, 0, scratch);
            }
            if (NT_SUCCESS(status))
                status = CowCommit(IrpContext, Vcb, cow, 0);
        }
        if (NT_SUCCESS(status) && cow->Region != 0)
            status = STATUS_UNSUCCESSFUL;
    }
    _SEH2_FINALLY
    {
        if (scratch)
            MyFreePool__(scratch);
        if (_SEH2_AbnormalTermination())
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        CowUnlock(Vcb);
    }
    _SEH2_END;
    if (!NT_SUCCESS(status))
        return status;

    if (!UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE))
        return STATUS_CANT_WAIT;
    _SEH2_TRY
    {
        CowLock(Vcb, TRUE);
        _SEH2_TRY
        {
            /* Recheck identity before dereferencing the saved owner. A paging
             * or recursive writer may also have buffered metadata while the
             * COW lock was dropped. Do not discard it during the handoff. */
            status = UDFCowFailureStatus(Vcb);
            if (Vcb->Cow != cow)
            {
                status = STATUS_FILE_CORRUPT_ERROR;
                UDFCowFail(Vcb, status);
            }
            if (NT_SUCCESS(status) && (cow->DirtyUnits || cow->Region != 0 || cow->Retiring ||
                                      FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD)))
                status = STATUS_CANT_WAIT;
            if (NT_SUCCESS(status))
            {
                all = CowJoin(cow->Waiting, cow->Pending);
                cow->Waiting = cow->Pending = NULL;
                Vcb->Cow = NULL;
            }
        }
        _SEH2_FINALLY
        {
            CowUnlock(Vcb);
        }
        _SEH2_END;
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&(Vcb->BitMapResource1));
    }
    _SEH2_END;
    if (!NT_SUCCESS(status))
        return status;

    _SEH2_TRY
    {
        CowApplyFrees(Vcb, NULL, all);
        for (i = 0; i < cow->AltMapCount && NT_SUCCESS(UDFCowFailureStatus(Vcb)); i++)
            UDFMarkSpaceAsXXX(Vcb, 0, cow->AltMaps[i], AS_DISCARDED);
        UDFPrint(("UDF COW: off after %lu checkpoints, %lu file data blocks moved\n",
                  (ULONG)cow->Checkpoints,
                  (ULONG)cow->DataBlocksMoved));
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination())
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        CowFree(cow);
    }
    _SEH2_END;
    return UDFCowFailureStatus(Vcb);
}

/* The paging callback already owns an FCB resource. Waiting for a
 * checkpoint while holding it is not a proven safe lock order. The
 * experimental gate uses nonblocking admission on both sides instead.
 * Positive values count ordinary paging writes; -1 denotes a transition.
 * Internal bitmap and paging-file I/O do not participate (the former may
 * be issued by the checkpoint, the latter cannot change UDF mappings). */
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
BOOLEAN
UDFCowPagingEnter(IN PVCB Vcb)
{
    LONG count;
    for (;;)
    {
        count = InterlockedCompareExchange(&Vcb->CowPagingGate, 0, 0);
        if (count < 0 || count == MAXLONG)
            return FALSE;
        if (InterlockedCompareExchange(&Vcb->CowPagingGate, count + 1, count) == count)
            return TRUE;
    }
}

VOID
UDFCowPagingLeave(IN PVCB Vcb)
{
    LONG count = InterlockedDecrement(&Vcb->CowPagingGate);
    ASSERT(count >= 0);
    UNREFERENCED_PARAMETER(count);
}

static BOOLEAN
CowTryTransition(IN PVCB Vcb)
{
    return InterlockedCompareExchange(&Vcb->CowPagingGate, -1, 0) == 0;
}

static VOID
CowEndTransition(IN PVCB Vcb)
{
    LONG previous = InterlockedCompareExchange(&Vcb->CowPagingGate, 0, -1);
    ASSERT(previous == -1);
    UNREFERENCED_PARAMETER(previous);
}
#endif

/* Keep the gate around a complete transition including retirement of
 * deferred reservations. Stop/widen call their nested cores directly. */
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
typedef enum _COW_TRANSITION
{
    CowTransitionCheckpoint,
    CowTransitionStart,
    CowTransitionWiden,
    CowTransitionStop
} COW_TRANSITION;

static NTSTATUS
CowRunTransition(PIRP_CONTEXT IrpContext, PVCB Vcb, COW_TRANSITION Operation, ULONG Argument)
{
    NTSTATUS status = STATUS_INVALID_PARAMETER;
    BOOLEAN held = Operation == CowTransitionStart ? Vcb->MetadataFileInfo != NULL : Vcb->Cow != NULL;

    if (held && !CowTryTransition(Vcb))
        return STATUS_CANT_WAIT;
    _SEH2_TRY
    {
        switch (Operation)
        {
            case CowTransitionCheckpoint:
                status = CowCheckpointCore(IrpContext, Vcb, Argument != 0);
                break;
            case CowTransitionStart:
                status = CowStartCore(IrpContext, Vcb);
                break;
            case CowTransitionWiden:
                status = CowWidenCore(IrpContext, Vcb, Argument);
                break;
            case CowTransitionStop:
                status = CowStopCore(IrpContext, Vcb);
                break;
        }
    }
    _SEH2_FINALLY
    {
        if (held)
            CowEndTransition(Vcb);
    }
    _SEH2_END;
    return status;
}
#endif

NTSTATUS
UDFCowCheckpoint(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN BOOLEAN ApplyAllFrees)
{
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
    return CowRunTransition(IrpContext, Vcb, CowTransitionCheckpoint, ApplyAllFrees);
#else
    return CowCheckpointCore(IrpContext, Vcb, ApplyAllFrees);
#endif
}

NTSTATUS
UDFCowStart(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
    return CowRunTransition(IrpContext, Vcb, CowTransitionStart, 0);
#else
    return CowStartCore(IrpContext, Vcb);
#endif
}

NTSTATUS
UDFCowWiden(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN uint32 Blocks)
{
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
    return CowRunTransition(IrpContext, Vcb, CowTransitionWiden, Blocks);
#else
    return CowWidenCore(IrpContext, Vcb, Blocks);
#endif
}

NTSTATUS
UDFCowStop(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
    return CowRunTransition(IrpContext, Vcb, CowTransitionStop, 0);
#else
    return CowStopCore(IrpContext, Vcb);
#endif
}

/* Metadata growth changes the physical layout while COW is stopped.
 * Hold one experimental gate admission across stop, growth and restart,
 * including when no COW instance exists. The nested cores must not try
 * to acquire the same gate. The caller owns MetadataGrowResource. */
NTSTATUS
UDFCowGrowMetadata(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN uint32 Blocks,
                   IN NTSTATUS (*Grow)(PIRP_CONTEXT, PVCB, uint32))
{
    NTSTATUS status = STATUS_DISK_FULL;
    BOOLEAN cowWasOn;
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
    if (!CowTryTransition(Vcb))
        return STATUS_CANT_WAIT;
#endif
    _SEH2_TRY
    {
        cowWasOn = Vcb->Cow != NULL;
        if (cowWasOn)
        {
            status = CowStopCore(IrpContext, Vcb);
            if (status == STATUS_PENDING || (NT_SUCCESS(status) && Vcb->Cow))
            {
                status = STATUS_IO_DEVICE_ERROR;
                UDFCowFail(Vcb, status);
            }
            if (!NT_SUCCESS(status))
                goto growth_done;
            status = UDFCowFailureStatus(Vcb);
            if (!NT_SUCCESS(status))
                goto growth_done;
        }
        status = Grow(IrpContext, Vcb, Blocks);
        if (status == STATUS_PENDING)
        {
            status = STATUS_IO_DEVICE_ERROR;
            UDFCowFail(Vcb, status);
        }
        // A clean restart refusal leaves the ordinary home layout usable,
        // as before. Preserve the growth result, but not a sticky failure.
        if (cowWasOn && !(Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
        {
            NTSTATUS restart = CowStartCore(IrpContext, Vcb);
            if (restart == STATUS_PENDING)
                UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        }
    growth_done:
        // A persistent media failure must not be reported as ENOSPC or
        // a clean optional restart refusal, even if growth already failed.
        {
            NTSTATUS failure = UDFCowFailureStatus(Vcb);
            if (!NT_SUCCESS(failure))
                status = failure;
        }
    }
    _SEH2_FINALLY
    {
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
        CowEndTransition(Vcb);
#endif
    }
    _SEH2_END;
    return status;
}

/* Final volume teardown: VcbResource is exclusive and callbacks have
 * been drained by the caller. Serialize removal with the guarded I/O and
 * deferred-free readers as in CowStopCore. */
VOID
UDFCowTeardown(IN PVCB Vcb)
{
    PUDF_COW cow = Vcb->Cow;
    NTSTATUS status;

    if (!cow)
        return;
    status = CowStopThread(cow);
    if (!NT_SUCCESS(status))
    {
        UDFCowFail(Vcb, status);
        ExRaiseStatus(status);
    }
    if (!UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE))
        ExRaiseStatus(STATUS_CANT_WAIT);
    _SEH2_TRY
    {
        CowLock(Vcb, TRUE);
        _SEH2_TRY
        {
            if (Vcb->Cow != cow)
            {
                UDFCowFail(Vcb, STATUS_FILE_CORRUPT_ERROR);
                ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
            }
            Vcb->Cow = NULL;
        }
        _SEH2_FINALLY
        {
            CowUnlock(Vcb);
        }
        _SEH2_END;
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&(Vcb->BitMapResource1));
    }
    _SEH2_END;
    CowFree(cow);
}

/*
 * File data copy-on-write.
 */

/* Rebuild Old so the selected blocks of [First, First + Count) come from
 * New, in order. In mixed mode all covered blocks become recorded; sparse
 * blocks have no old physical owner to retire. Freed receives the replaced
 * allocated blocks. Both
 * outputs are terminated mappings allocated here. Pure, so it can be
 * tested on the host. */
static NTSTATUS
CowBuildRelocatedMap(PEXTENT_MAP Old,
                     uint32 OldCount,
                     uint32 HintIndex,
                     uint32 HintFirst,
                     uint32 First,
                     uint32 Count,
                     PEXTENT_MAP New,
                     uint32 RelocatedExtentCount,
                     BOOLEAN ReplaceMixed,
                     uint32 BSh,
                     PEXTENT_MAP *Result,
                     PEXTENT_MAP FreedMap,
                     uint32 *ResultCount,
                     uint32 *ResultHintIndex,
                     uint32 *ResultHintFirst)
{
    uint32 newCount, i, out = 0, freed = 0, nr = 0, nrUsed = 0;
    SIZE_T resultCapacity, maxEntries = (MAXULONG - MY_HEAP_ALIGN) / sizeof(EXTENT_MAP);
    uint32 pos = HintFirst, end = First + Count;
    BOOLEAN hintSet = FALSE;
    PEXTENT_MAP res;

    for (newCount = 0; New[newCount].extLength & UDF_EXTENT_LENGTH_MASK; newCount++)
        ;
    /* Each relocated old extent can add at most a prefix and suffix. New
     * allocation runs may be split at those extent boundaries. */
    if (OldCount > maxEntries - 2 || newCount > maxEntries - 2 - OldCount ||
        RelocatedExtentCount > (maxEntries - 2 - OldCount - newCount) / 2)
        return STATUS_INSUFFICIENT_RESOURCES;
    resultCapacity = (SIZE_T)OldCount + 2 * (SIZE_T)RelocatedExtentCount + newCount + 2;
    res = (PEXTENT_MAP)MyAllocatePool__(NonPagedPool,
                                        resultCapacity * sizeof(EXTENT_MAP));
    if (!res)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (HintIndex)
    {
        RtlCopyMemory(res, Old, HintIndex * sizeof(EXTENT_MAP));
        out = HintIndex;
    }

    for (i = HintIndex; i < OldCount; i++)
    {
        uint32 bytes = Old[i].extLength & UDF_EXTENT_LENGTH_MASK;
        uint32 flags = Old[i].extLength & ~UDF_EXTENT_LENGTH_MASK;
        uint32 blocks = (bytes + (1 << BSh) - 1) >> BSh;
        uint32 s = pos, e = pos + blocks, a, b, left;

        pos = e;
        if (!hintSet && e > First)
        {
            *ResultHintIndex = out;
            *ResultHintFirst = s;
            hintSet = TRUE;
        }
        if (s >= end)
        {
            /* The remaining mapping is unchanged; copy it without per-entry
             * relocation checks. Include the old terminator in the copy. */
            RtlCopyMemory(res + out, Old + i, (OldCount - i + 1) * sizeof(EXTENT_MAP));
            out += OldCount - i;
            break;
        }
        if (e <= First || s >= end ||
            (!ReplaceMixed && flags != (EXTENT_RECORDED_ALLOCATED << 30)))
        {
            res[out++] = Old[i];
            continue;
        }
        a = max(s, First);
        b = min(e, end);
        if (a > s)
        {
            res[out].extLocation = Old[i].extLocation;
            res[out++].extLength = ((a - s) << BSh) | flags;
        }
        if ((flags >> 30) != EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        {
            FreedMap[freed].extLocation = Old[i].extLocation + (a - s);
            FreedMap[freed++].extLength = (b - a) << BSh;
        }
        /* bytes of this extent inside the range (a short tail stays short) */
        left = min(bytes, (b - s) << BSh) - ((a - s) << BSh);
        while (left)
        {
            uint32 have = ((New[nr].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh) - nrUsed;
            uint32 take = min(have << BSh, left);
            uint32 used = (take + (1 << BSh) - 1) >> BSh;
            res[out].extLocation = New[nr].extLocation + nrUsed;
            res[out++].extLength = take; // recorded
            nrUsed += used;
            left -= take;
            if (nrUsed == ((New[nr].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh))
            {
                nr++;
                nrUsed = 0;
            }
        }
        if (b < e)
        {
            res[out].extLocation = (flags >> 30) == EXTENT_NOT_RECORDED_NOT_ALLOCATED
                                   ? 0 : Old[i].extLocation + (b - s);
            res[out++].extLength = (bytes - ((b - s) << BSh)) | flags;
        }
    }
    if (!hintSet)
    {
        *ResultHintIndex = OldCount;
        *ResultHintFirst = pos;
    }
    /* Keep the terminator and any trailing mapping entries. */
    res[out] = Old[OldCount];
    FreedMap[freed].extLocation = 0;
    FreedMap[freed].extLength = 0;
    *ResultCount = out;
    *Result = res;
    return STATUS_SUCCESS;
}

static BOOLEAN
CowDataEligible(PVCB Vcb, PFCB Fcb)
{
    PUDF_FILE_INFO fi = Fcb->FileInfo;
    PUDF_DATALOC_INFO dloc;

    if (!Vcb->Cow || !fi || !(dloc = fi->Dloc) || !dloc->DataLoc.Mapping || dloc->DataLoc.Offset ||
        !dloc->FileEntry || Fcb == Vcb->VolumeDasdFcb ||
        FlagOn(Fcb->FcbState, UDF_FCB_DIRECTORY | UDF_FCB_EMBEDDED_DATA | UDF_FCB_PAGING_FILE) ||
        /* a new file has no committed old contents to keep */
        FlagOn(dloc->FE_Flags, UDF_FE_FLAG_NEW_UNPUBLISHED) ||
        (((PFILE_ENTRY)dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK) == ICB_FLAG_AD_IN_ICB)
        return FALSE;
    return TRUE;
}

static BOOLEAN
CowDataRangeIsPrivate(PVCB Vcb, PUDF_DATALOC_INFO Dloc, uint32 First, uint32 Count)
{
    PUDF_COW_PRIVATE_RANGE *link = (PUDF_COW_PRIVATE_RANGE *)&Dloc->CowDataPrivate;
    PUDF_COW_PRIVATE_RANGE range;
    ULONG checkpoints = (ULONG)InterlockedCompareExchange(&Vcb->CowDataEpoch, 0, 0);

    while ((range = *link) != NULL)
    {
        if (checkpoints != range->Checkpoint)
        {
            *link = range->Next;
            MyFreePool__(range);
            continue;
        }
        if (First >= range->First && First - range->First <= range->Count &&
            Count <= range->Count - (First - range->First))
            return TRUE;
        link = &range->Next;
    }
    return FALSE;
}

/* Check the private allocation before handing it to the map builder.
 * Its runs must describe exactly the requested recorded-sector coverage.
 * A malformed reservation is not safe to pass back to the bitmap either. */
static BOOLEAN
CowReservationValid(PEXTENT_MAP Map, uint32 Count, uint32 Shift,
                    uint32 Start, uint32 Limit)
{
    uint32 i, remaining = Count, mask = (1UL << Shift) - 1;
    for (i = 0; Map[i].extLength & UDF_EXTENT_LENGTH_MASK; i++)
    {
        uint32 bytes = Map[i].extLength & UDF_EXTENT_LENGTH_MASK;
        uint32 blocks = bytes >> Shift;
        if ((Map[i].extLength >> 30) != EXTENT_NOT_RECORDED_ALLOCATED ||
            (bytes & mask) || !blocks || blocks > remaining ||
            !Map[i].extLocation || Map[i].extLocation < Start || Map[i].extLocation >= Limit ||
            blocks > Limit - Map[i].extLocation)
            return FALSE;
        remaining -= blocks;
    }
    return !remaining && !Map[i].extLength && !Map[i].extLocation;
}

/* On a clean failure the existing COW deferred-free protocol owns the
 * private reservation. On an ambiguous failure, keep the sectors reserved
 * and retire only the transient descriptors. Never replay a failed mark. */
static VOID
CowAbortRelocation(PVCB Vcb, PEXTENT_MAP Reservation, PUDF_COW_FREE Node,
                   PEXTENT_MAP Prepared, BOOLEAN ReleaseReservation)
{
    _SEH2_TRY
    {
        if (Reservation && ReleaseReservation && NT_SUCCESS(UDFCowFailureStatus(Vcb)) &&
            !(Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
        {
            UDFMarkSpaceAsXXX(Vcb, 0, Reservation, AS_DISCARDED);
            if (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY)
                UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        }
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination())
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        if (Reservation)
            MyFreePool__(Reservation);
        if (Node)
            MyFreePool__(Node);
        if (Prepared)
            MyFreePool__(Prepared);
    }
    _SEH2_END;
}

/*
 * Called with the paging resource held exclusive, before a non-cached
 * write of [Offset, Offset + Length). Moves the recorded part of that range
 * to new blocks so the write does not overwrite data the last checkpoint
 * still points to. Returns the replaced blocks, to be handed to
 * UDFCowRelocateDone after the write. NULL with success means nothing
 * needed relocation; a failed reservation must never authorize in-place
 * overwrite of data still owned by the previous checkpoint.
 */
PUDF_COW_FREE
UDFCowRelocateData(IN PIRP_CONTEXT IrpContext,
                   IN PVCB Vcb,
                   IN PFCB Fcb,
                   IN LONGLONG Offset,
                   IN ULONG Length,
                   OUT NTSTATUS *RelocateStatus,
                   OUT PUDF_COW_RELOCATION Rollback OPTIONAL)
{
    PUDF_DATALOC_INFO dloc;
    PUDF_COW cow;
    PEXTENT_MAP map, newMap = NULL;
    EXTENT_INFO alloc = {0};
    PUDF_COW_FREE node = NULL;
    PUDF_COW_PRIVATE_RANGE privateRange = NULL;
    uint32 first, count, need = 0, freedCount = 0, pos, i, ref, BSh = Vcb->SectorShift;
    uint32 mixedBlocks = 0, mixedRuns = 0;
    uint32 mapCount, hintIndex, hintFirst, resultCount, resultHintIndex, resultHintFirst;
    uint32 cacheIndex, cacheFirst;
    ULONG relocationEpoch;
    NTSTATUS status;
    BOOLEAN haveHint, cacheable, alignedMap, cacheCursorSet;
    BOOLEAN prepared = FALSE, releaseReservation = FALSE;
    BOOLEAN replaceMixed = FALSE, mixedValid = TRUE;
    EXTENT_INFO packed = {0};

    *RelocateStatus = STATUS_SUCCESS;
    if (!Length || !CowDataEligible(Vcb, Fcb))
        return NULL;
    if (BSh >= 31 || Vcb->SectorSize > 0xffff ||
        Vcb->SectorSize != (1UL << BSh) || Offset < 0 ||
        (Offset & (Vcb->SectorSize - 1)) ||
        (ULONGLONG)(Offset >> BSh) > MAXULONG ||
        (ULONGLONG)Length > (ULONGLONG)(MAXLONGLONG - Offset))
    {
        *RelocateStatus = STATUS_INVALID_PARAMETER;
        return NULL;
    }
    dloc = Fcb->FileInfo->Dloc;
    map = dloc->DataLoc.Mapping;
    first = (uint32)(Offset >> BSh);
    count = (uint32)(((ULONGLONG)Length + Vcb->SectorSize - 1) >> BSh);
    if (!count || count > MAXULONG - first)
    {
        *RelocateStatus = STATUS_INVALID_PARAMETER;
        return NULL;
    }
    /* The private shortcut is safe only while a caller holds the VCB
     * against checkpoint publication. Paging writes do not hold it. */
    if (Rollback && CowDataRangeIsPrivate(Vcb, dloc, first, count))
        return NULL;

    haveHint = dloc->CowDataHintMapping == map &&
               dloc->CowDataHintIndex <= dloc->CowDataHintCount &&
               !(map[dloc->CowDataHintCount].extLength & UDF_EXTENT_LENGTH_MASK);
    if (haveHint)
    {
        mapCount = dloc->CowDataHintCount;
        hintIndex = dloc->CowDataHintIndex;
        hintFirst = dloc->CowDataHintFirst;
    }
    else
    {
        mapCount = 0;
        hintIndex = 0;
        hintFirst = 0;
    }
    cacheable = alignedMap = TRUE;
    if (first < hintFirst)
    {
        /* Keep the cached map count, but restart the cursor at the beginning. */
        hintIndex = 0;
        hintFirst = 0;
    }
    cacheIndex = mapCount;
    cacheFirst = hintFirst;
    cacheCursorSet = FALSE;

    /* How much recorded data the range covers; data kept inside the
     * metadata area (old layouts) is left alone. */
    status = STATUS_SUCCESS;
    CowLock(Vcb, FALSE);
    _SEH2_TRY
    {
        cow = Vcb->Cow;
        if (!cow)
        {
            status = STATUS_CANT_WAIT;
            goto scan_done;
        }
        relocationEpoch = (ULONG)InterlockedCompareExchange(&Vcb->CowDataEpoch, 0, 0);
        pos = hintFirst;
        for (i = hintIndex;
             haveHint ? i < mapCount : (map[i].extLength & UDF_EXTENT_LENGTH_MASK) != 0;
             i++)
        {
            uint32 bytes = map[i].extLength & UDF_EXTENT_LENGTH_MASK;
            uint32 blocks = (uint32)(((ULONGLONG)bytes + Vcb->SectorSize - 1) >> BSh);
            uint32 s = pos, e, type = map[i].extLength >> 30;
            if (!blocks || blocks > MAXULONG - pos)
            {
                status = STATUS_FILE_CORRUPT_ERROR;
                goto scan_done;
            }
            e = pos + blocks;
            if (!haveHint)
                mapCount++;
            pos = e;
            if (!cacheCursorSet && e > first)
            {
                cacheIndex = i;
                cacheFirst = s;
                cacheCursorSet = TRUE;
            }
            if (bytes & (Vcb->SectorSize - 1))
                cacheable = alignedMap = FALSE;
            if (!haveHint && type != EXTENT_RECORDED_ALLOCATED)
                cacheable = FALSE;
            if (e <= first || s >= first + count)
            {
                if (haveHint && e >= first + count)
                    break;
                continue;
            }
            if (type != EXTENT_RECORDED_ALLOCATED)
            {
                // Only a fully locked aligned request may replace mixed runs.
                // Validate all old physical owners before reserving any blocks.
                if (Rollback && !(Length & (Vcb->SectorSize - 1)))
                {
                    if (type == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                        mixedValid = mixedValid && !map[i].extLocation;
                    else if (type == EXTENT_NOT_RECORDED_ALLOCATED)
                        mixedValid = mixedValid && map[i].extLocation &&
                            blocks - 1 <= MAXULONG - map[i].extLocation &&
                            !CowInRuns(cow, map[i].extLocation, blocks);
                    else
                        mixedValid = FALSE;
                    mixedBlocks += min(e, first + count) - max(s, first);
                    mixedRuns++;
                }
                continue;
            }
            if (!map[i].extLocation || blocks - 1 > MAXULONG - map[i].extLocation)
            {
                status = STATUS_FILE_CORRUPT_ERROR;
                goto scan_done;
            }
            if (CowInRuns(cow, map[i].extLocation, blocks))
            {
                /* Legacy data inside the metadata area is not supported by
                 * direct noncached COW relocation. A mixed map must not cause
                 * the rest of the request to overwrite committed data in place. */
                status = STATUS_NOT_SUPPORTED;
                goto scan_done;
            }
            need += min(e, first + count) - max(s, first);
            freedCount++;
            if (haveHint && e >= first + count)
                break;
        }
    scan_done:
        ;
    }
    _SEH2_FINALLY
    {
        CowUnlock(Vcb);
    }
    _SEH2_END;
    if (!NT_SUCCESS(status))
    {
        *RelocateStatus = status;
        return NULL;
    }
    if (i == mapCount && !cacheCursorSet)
    {
        cacheIndex = mapCount;
        cacheFirst = pos;
    }
    if (cacheable)
    {
        dloc->CowDataHintMapping = map;
        dloc->CowDataHintCount = mapCount;
        dloc->CowDataHintIndex = cacheIndex;
        dloc->CowDataHintFirst = cacheFirst;
    }
    else
    {
        UDFCowDataHintInvalidate(dloc);
    }
    if (Rollback && alignedMap && !(Length & (Vcb->SectorSize - 1)) && mixedBlocks)
    {
        if (!mixedValid || need + mixedBlocks != count)
        {
            *RelocateStatus = STATUS_FILE_CORRUPT_ERROR;
            return NULL;
        }
        // Replacing the entire range avoids a subsequent sparse allocation
        // or unrecorded-to-recorded conversion changing the installed map.
        // The original unrecorded sectors stay owned by the old map until
        // FE publication, exactly like previously recorded sectors.
        replaceMixed = TRUE;
        need += mixedBlocks;
        freedCount += mixedRuns; // upper bound, includes sparse descriptors
    }
    if (!need)
        return NULL;

    if (freedCount > (((SIZE_T)-1) - MY_HEAP_ALIGN - sizeof(UDF_COW_FREE)) / sizeof(EXTENT_MAP))
    {
        *RelocateStatus = STATUS_INSUFFICIENT_RESOURCES;
        return NULL;
    }
    ref = Vcb->MetadataPhysRef;
    _SEH2_TRY
    {
        status = UDFAllocFreeExtent(IrpContext,
                                    Vcb,
                                    ((int64)need) << BSh,
                                    UDFPartStart(Vcb, ref),
                                    UDFPartEnd(Vcb, ref),
                                    &alloc,
                                    dloc->DataLoc.Flags);
        if (status == STATUS_PENDING ||
            (alloc.Mapping && !CowReservationValid(alloc.Mapping, need, BSh,
                                                  UDFPartStart(Vcb, ref), UDFPartEnd(Vcb, ref))))
        {
            UDFCowFail(Vcb, STATUS_FILE_CORRUPT_ERROR);
            *RelocateStatus = STATUS_FILE_CORRUPT_ERROR;
            goto relocation_prepared;
        }
        releaseReservation = TRUE;
        if (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY)
        {
            UDFCowFail(Vcb, NT_SUCCESS(status) ? STATUS_IO_DEVICE_ERROR : status);
            *RelocateStatus = UDFCowFailureStatus(Vcb);
            goto relocation_prepared;
        }
        if (!NT_SUCCESS(status) || !alloc.Mapping || alloc.Length != ((int64)need << BSh))
        {
            *RelocateStatus = NT_SUCCESS(status) ? STATUS_FILE_CORRUPT_ERROR : status;
            goto relocation_prepared;
        }
        node = (PUDF_COW_FREE)MyAllocatePool__(NonPagedPool,
                                               sizeof(UDF_COW_FREE) + freedCount * sizeof(EXTENT_MAP));
        if (!node)
        {
            *RelocateStatus = STATUS_INSUFFICIENT_RESOURCES;
            goto relocation_prepared;
        }
        node->Next = NULL;
        status = CowBuildRelocatedMap(map,
                                      mapCount,
                                      hintIndex,
                                      hintFirst,
                                      first,
                                      count,
                                      alloc.Mapping,
                                      freedCount,
                                      replaceMixed,
                                      BSh,
                                      &newMap,
                                      node->Map,
                                      &resultCount,
                                      &resultHintIndex,
                                      &resultHintFirst);
        if (!NT_SUCCESS(status))
        {
            *RelocateStatus = status;
            goto relocation_prepared;
        }
        // Pack only the private map. A failed pool allocation leaves it intact.
        packed = dloc->DataLoc;
        packed.Mapping = newMap;
        UDFPackMapping(Vcb, &packed);
        if (packed.Mapping != newMap)
        {
            newMap = packed.Mapping;
            cacheable = FALSE;
        }
        // Optional hint allocation must happen before switching the mapping.
        if (Rollback && alignedMap && need == count && !(Length & (Vcb->SectorSize - 1)))
            privateRange = (PUDF_COW_PRIVATE_RANGE)MyAllocatePool__(NonPagedPool, sizeof(*privateRange));
        /* Reservation preparation may issue I/O and cannot hold CowResource.
         * Refuse an obsolete layout before handing the new map to the writer.
         * The caller still needs its file/volume serialization until write
         * completion; this check alone is not a paging-write rundown gate. */
        CowLock(Vcb, TRUE);
        _SEH2_TRY
        {
            if (Vcb->Cow != cow ||
                (ULONG)InterlockedCompareExchange(&Vcb->CowDataEpoch, 0, 0) != relocationEpoch)
                *RelocateStatus = STATUS_CANT_WAIT;
            else
            {
                status = UDFCowFailureStatus(Vcb);
                if (!NT_SUCCESS(status))
                    *RelocateStatus = status;
                else
                {
                    cow->DataBlocksMoved += need;
                    prepared = TRUE;
                }
            }
        }
        _SEH2_FINALLY
        {
            CowUnlock(Vcb);
        }
        _SEH2_END;
    relocation_prepared:
        ;
    }
    _SEH2_FINALLY
    {
        if (!prepared)
        {
            if (_SEH2_AbnormalTermination())
                UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
            if (privateRange)
                MyFreePool__(privateRange);
            CowAbortRelocation(Vcb, alloc.Mapping, node, packed.Mapping ? packed.Mapping : newMap, releaseReservation);
        }
    }
    _SEH2_END;
    if (!prepared)
        return NULL;
    /* The installed range must be fully recorded and sector-aligned.
     * For an admitted mixed write all touched sectors now belong to the
     * private reservation; undo needs no legacy allocation journal. */
    if (Rollback && alignedMap && need == count && !(Length & (Vcb->SectorSize - 1)))
    {
        Rollback->OldMapping = map;
        Rollback->Reservation = alloc.Mapping;
        Rollback->BuiltGeneration = dloc->CowDataGenBuilt;
        Rollback->Checkpoint = relocationEpoch;
    }
    else
    {
        MyFreePool__(alloc.Mapping);
    }

    /* Switch the mapping; the new generation makes the next file entry
     * flush rebuild its allocation descriptors. */
    dloc->DataLoc.Mapping = newMap;
    if (!Rollback || !Rollback->OldMapping)
        MyFreePool__(map);
    if (Rollback && Rollback->OldMapping)
        Rollback->InstalledMapping = dloc->DataLoc.Mapping;
    if (cacheable && dloc->DataLoc.Mapping == newMap)
    {
        dloc->CowDataHintMapping = newMap;
        dloc->CowDataHintCount = resultCount;
        dloc->CowDataHintIndex = resultHintIndex;
        dloc->CowDataHintFirst = resultHintFirst;
    }
    else
    {
        UDFCowDataHintInvalidate(dloc);
    }
    if (privateRange)
    {
        PUDF_COW_PRIVATE_RANGE *link = (PUDF_COW_PRIVATE_RANGE *)&dloc->CowDataPrivate;
        PUDF_COW_PRIVATE_RANGE old;
        uint32 end = first + count;

        while ((old = *link) != NULL)
        {
            uint32 oldEnd = old->First + old->Count;
            if (old->First < end && first < oldEnd)
            {
                *link = old->Next;
                MyFreePool__(old);
            }
            else
            {
                link = &old->Next;
            }
        }
        privateRange->First = first;
        privateRange->Count = count;
        privateRange->Checkpoint = relocationEpoch;
        privateRange->Next = dloc->CowDataPrivate;
        dloc->CowDataPrivate = privateRange;
    }
    node->Gen = InterlockedIncrement((PLONG)&dloc->CowDataGen);
    dloc->DataLoc.Modified = TRUE;
    dloc->AllocLoc.Modified = TRUE;
    return node;
}

/* Queue the blocks a relocation replaced on the file until its entry is
 * written with the new mapping. */
VOID
UDFCowRelocateDone(IN PVCB Vcb,
                   IN PUDF_DATALOC_INFO Dloc,
                   IN PUDF_COW_FREE Old,
                   IN PUDF_COW_RELOCATION Rollback,
                   IN BOOLEAN Completed,
                   IN BOOLEAN CanUndo,
                   IN NTSTATUS Status)
{
    KIRQL irql;

    if (!Old)
        return;
    if (!Completed)
    {
        UDFCowDataForgetPrivate(Dloc);
        if (CanUndo && Rollback && Rollback->OldMapping && Vcb->Cow &&
            NT_SUCCESS(UDFCowFailureStatus(Vcb)) &&
            (ULONG)InterlockedCompareExchange(&Vcb->CowDataEpoch, 0, 0) == Rollback->Checkpoint &&
            Dloc->DataLoc.Mapping == Rollback->InstalledMapping &&
            Dloc->CowDataGen == Old->Gen &&
            Dloc->CowDataGenBuilt == Rollback->BuiltGeneration)
        {
            /* No FE publication or other mapping change occurred. Restore
             * the original map before retiring the replacement reservation.
             * Keep the generation monotonic and force a descriptor rebuild. */
            Dloc->DataLoc.Mapping = Rollback->OldMapping;
            Dloc->DataLoc.Modified = Dloc->AllocLoc.Modified = TRUE;
            UDFCowDataHintInvalidate(Dloc);
            MyFreePool__(Rollback->InstalledMapping);
            Rollback->OldMapping = Rollback->InstalledMapping = NULL;
            _SEH2_TRY
            {
                UDFMarkSpaceAsXXX(Vcb, 0, Rollback->Reservation, AS_DISCARDED);
                if (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY)
                    UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
            }
            _SEH2_FINALLY
            {
                if (_SEH2_AbnormalTermination())
                    UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
                MyFreePool__(Rollback->Reservation);
                Rollback->Reservation = NULL;
                MyFreePool__(Old);
            }
            _SEH2_END;
            return;
        }
        /* A mixed or interrupted write, or an unexpected intervening
         * publication, cannot be undone by restoring a pointer. */
        UDFCowFail(Vcb, Status);
    }
    if (Rollback && Rollback->OldMapping)
    {
        MyFreePool__(Rollback->OldMapping);
        MyFreePool__(Rollback->Reservation);
        Rollback->OldMapping = Rollback->InstalledMapping = Rollback->Reservation = NULL;
    }
    KeAcquireSpinLock(&Vcb->CowDataLock, &irql);
    Old->Next = Dloc->CowDataFrees;
    Dloc->CowDataFrees = Old;
    KeReleaseSpinLock(&Vcb->CowDataLock, irql);
}

static VOID
CowReleaseDataFrees(PVCB Vcb, PUDF_DATALOC_INFO Dloc, BOOLEAN All)
{
    PUDF_COW_FREE ready = NULL, keep = NULL, node, next;
    KIRQL irql;

    KeAcquireSpinLock(&Vcb->CowDataLock, &irql);
    for (node = Dloc->CowDataFrees; node; node = next)
    {
        next = node->Next;
        if (All || (ULONG)((ULONG)Dloc->CowDataGenBuilt - (ULONG)node->Gen) < 0x80000000UL)
        {
            node->Next = ready;
            ready = node;
        }
        else
        {
            node->Next = keep;
            keep = node;
        }
    }
    Dloc->CowDataFrees = keep;
    /* An eligible generation cannot release blocks also claimed by an
     * unpublished generation. The nodes and their inline maps are nonpaged;
     * inspect the retained list while its links are protected. Avoid this
     * scan when there are no retained generations. */
    if (keep && NT_SUCCESS(UDFCowFailureStatus(Vcb)))
    {
        for (node = ready; node; node = node->Next)
        {
            if (CowFreeListOverlaps(Vcb, keep, node->Map))
            {
                UDFCowFail(Vcb, STATUS_FILE_CORRUPT_ERROR);
                break;
            }
        }
    }
    KeReleaseSpinLock(&Vcb->CowDataLock, irql);
    /* With copy-on-write on these wait two checkpoints in cow.c. A
     * bitmap exception must neither leak the detached list nor replay it. */
    _SEH2_TRY
    {
        if (ready && FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY))
            UDFCowFail(Vcb, STATUS_MEDIA_WRITE_PROTECTED);
        /* Validate the complete detached per-file cohort before any
         * immediate bitmap release (including after COW has stopped). */
        for (node = ready; node && NT_SUCCESS(UDFCowFailureStatus(Vcb)); node = node->Next)
        {
            if (CowFreeListOverlaps(Vcb, node->Next, node->Map))
                UDFCowFail(Vcb, STATUS_FILE_CORRUPT_ERROR);
        }
        for (node = ready; node && NT_SUCCESS(UDFCowFailureStatus(Vcb)); node = node->Next)
        {
            UDFMarkSpaceAsXXX(Vcb, 0, node->Map, AS_DISCARDED);
            if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY))
                UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        }
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination())
            UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
        CowFreeList(ready);
    }
    _SEH2_END;
}

/* The file entry was written; release what its mapping no longer uses. */
VOID
UDFCowDataFeWritten(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    CowReleaseDataFrees(Vcb, Dloc, FALSE);
}

VOID
UDFCowDataForgetPrivate(IN PUDF_DATALOC_INFO Dloc)
{
    PUDF_COW_PRIVATE_RANGE range, next;

    for (range = Dloc->CowDataPrivate; range; range = next)
    {
        next = range->Next;
        MyFreePool__(range);
    }
    Dloc->CowDataPrivate = NULL;
}

VOID
UDFCowDataHintInvalidate(IN PUDF_DATALOC_INFO Dloc)
{
    Dloc->CowDataHintMapping = NULL;
}

/* The in-memory file is going away. A modified entry has been written by
 * now (or the file was deleted), so nothing points to these blocks. */
VOID
UDFCowDataDlocGone(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    _SEH2_TRY
    {
        CowReleaseDataFrees(Vcb, Dloc, TRUE);
    }
    _SEH2_FINALLY
    {
        UDFCowDataForgetPrivate(Dloc);
    }
    _SEH2_END;
}

/* Last owner is gone, but no completed FE or unlink proves these old
 * reservations reusable. Release bookkeeping only, including private hints. */
BOOLEAN
UDFCowDataDiscardState(IN PUDF_DATALOC_INFO Dloc)
{
    BOOLEAN uncertain = Dloc->CowDataFrees != NULL;
    CowFreeList(Dloc->CowDataFrees);
    Dloc->CowDataFrees = NULL;
    UDFCowDataForgetPrivate(Dloc);
    return uncertain;
}
