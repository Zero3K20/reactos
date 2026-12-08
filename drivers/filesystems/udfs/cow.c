/*
 * PROJECT:     ReactOS UDF File System Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Copy-on-write checkpoints for the UDF 2.50 metadata partition
 * COPYRIGHT:   Copyright 2026 Fuad Amin Ishtiak
 */

#include "udffs.h"

#define UDF_BUG_CHECK_ID UDF_FILE_UDF_INFO

#define UDF_COW_BATCH_BYTES (256 * 1024)

/* Locking: Vcb->CowResource is taken shared for metadata reads and
 * exclusive for metadata writes, checkpoints and start/stop. It is always
 * the innermost lock: it is taken inside the sector I/O layer, so nothing
 * else may be acquired while it is held. BitMapResource1, when needed, is
 * taken before it or after it is released. */

static VOID
CowLock(PVCB Vcb, BOOLEAN Exclusive)
{
    KeEnterCriticalRegion();
    if (Exclusive)
        ExAcquireResourceExclusiveLite(&Vcb->CowResource, TRUE);
    else
        ExAcquireResourceSharedLite(&Vcb->CowResource, TRUE);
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

/* Find the metadata run at or following Lba. RunEnd receives the home
 * address just past a containing extent. */
static BOOLEAN
CowNextHome(PUDF_COW Cow,
            uint32 Lba,
            uint32 *NextHome,
            uint32 *Lbn,
            uint32 *RunEnd,
            BOOLEAN *Mirror)
{
    PUDF_COW_RUN runs[2] = {Cow->Main, Cow->Mirror};
    uint32 counts[2] = {Cow->MainRuns, Cow->Duplicated ? Cow->MirrorRuns : 0};
    uint32 r, i, next = LBA_OUT_OF_EXTENT;

    for (r = 0; r < 2; r++)
    {
        for (i = 0; i < counts[r]; i++)
        {
            PUDF_COW_RUN run = &runs[r][i];
            if (Lba >= run->Lba[0] && Lba - run->Lba[0] < run->Blocks)
            {
                *NextHome = Lba;
                *RunEnd = run->Lba[0] + run->Blocks;
                *Mirror = (BOOLEAN)(r != 0);
                *Lbn = run->Lbn + (Lba - run->Lba[0]);
                return TRUE;
            }
            if (run->Lba[0] > Lba && run->Lba[0] < next)
                next = run->Lba[0];
        }
    }
    *Lbn = LBA_OUT_OF_EXTENT;
    *RunEnd = 0;
    *Mirror = FALSE;
    *NextHome = next;
    return FALSE;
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

static BOOLEAN
CowInRuns(PUDF_COW Cow, uint32 Lba)
{
    uint32 i, r;

    for (i = 0; i < Cow->MainRuns; i++)
        for (r = 0; r < 2; r++)
            if (Lba >= Cow->Main[i].Lba[r] && Lba - Cow->Main[i].Lba[r] < Cow->Main[i].Blocks)
                return TRUE;
    for (i = 0; Cow->Duplicated && i < Cow->MirrorRuns; i++)
        for (r = 0; r < 2; r++)
            if (Lba >= Cow->Mirror[i].Lba[r] && Lba - Cow->Mirror[i].Lba[r] < Cow->Mirror[i].Blocks)
                return TRUE;
    return FALSE;
}

static NTSTATUS
CowRaw(PIRP_CONTEXT IrpContext, PVCB Vcb, uint32 Lba, uint32 Blocks, PVOID Buffer, BOOLEAN Write)
{
    return UDFReadWriteSectorsDirect(IrpContext,
                                     Vcb,
                                     ((LONGLONG)Lba) << Vcb->SectorShift,
                                     Blocks << Vcb->SectorShift,
                                     Buffer,
                                     Write);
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
        if (lba == LBA_OUT_OF_EXTENT)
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

/* Write a contiguous range of unit images to Region and its mirror. */
static NTSTATUS
CowStoreUnits(PIRP_CONTEXT IrpContext,
              PVCB Vcb,
              PUDF_COW Cow,
              uint32 FirstUnit,
              uint32 UnitCount,
              uint8 Region,
              int8 *Buffer)
{
    uint32 first = FirstUnit * Cow->UnitBlocks;
    uint32 count = min(UnitCount * Cow->UnitBlocks, Cow->MetadataBlocks - first);
    NTSTATUS status;

    status = CowRegionIo(IrpContext, Vcb, Cow, FALSE, Region, first, count, Buffer, TRUE);
    if (NT_SUCCESS(status) && Cow->Duplicated)
        status = CowRegionIo(IrpContext, Vcb, Cow, TRUE, Region, first, count, Buffer, TRUE);
    return status;
}

static NTSTATUS
CowStoreUnit(PIRP_CONTEXT IrpContext,
             PVCB Vcb,
             PUDF_COW Cow,
             uint32 Unit,
             uint8 Region,
             int8 *Buffer)
{
    return CowStoreUnits(IrpContext, Vcb, Cow, Unit, 1, Region, Buffer);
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
    PUDF_DATALOC_INFO dloc = FileInfo->Dloc;
    uint32 feLen = dloc->FileEntryLen, lba = dloc->FELoc.Mapping[0].extLocation;
    uint32 physRef = Vcb->MetadataPhysRef, adSize, i;
    uint16 allocMode = ((PFILE_ENTRY)dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK;
    int8 *sector;
    int8 *ad;
    NTSTATUS status;

    adSize = allocMode == ICB_FLAG_AD_SHORT ? sizeof(SHORT_AD) : sizeof(LONG_AD);
    if (feLen + Count * adSize > Vcb->SectorSize)
        return STATUS_FILE_CORRUPT_ERROR;
    sector = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
    if (!sector)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(sector, Vcb->SectorSize);
    RtlCopyMemory(sector, dloc->FileEntry, feLen);
    ad = sector + feLen;
    for (i = 0; i < Count; i++, ad += adSize)
    {
        uint32 pos = UDFPhysLbaToPart(Vcb, physRef, Runs[i].Lba[Region]);
        if (allocMode == ICB_FLAG_AD_SHORT)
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
    MyFreePool__(sector);
    return status;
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
    if (!NT_SUCCESS(status))
        return status;
    status = UDFBarrierFlushDevice(Vcb->TargetDeviceObject);
    if (!NT_SUCCESS(status))
        return status;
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
        Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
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
    uint32 lba, count, i = 0, n, lbn, unit, offset, runEnd, end, nextHome;
    BOOLEAN mirror, touches = FALSE, kick;
    int8 *p;

    if (!Vcb->Cow || ((StartingOffset | ByteCount) & (Vcb->SectorSize - 1)) || !ByteCount)
        return FALSE;
    lba = (uint32)(StartingOffset >> Vcb->SectorShift);
    count = ByteCount >> Vcb->SectorShift;

    CowLock(Vcb, IsWrite);
    cow = Vcb->Cow;
    if (cow)
    {
        BOOLEAN inRun =
            CowNextHome(cow, lba, &nextHome, &lbn, &runEnd, &mirror);
        touches = inRun || nextHome < lba + count;
    }
    if (!touches)
    {
        CowUnlock(Vcb);
        return FALSE;
    }

    while (i < count && NT_SUCCESS(status))
    {
        p = (int8 *)Buffer + (((SIZE_T)i) << Vcb->SectorShift);
        if (!CowNextHome(cow, lba + i, &nextHome, &lbn, &runEnd, &mirror))
        {
            n = nextHome == LBA_OUT_OF_EXTENT
                    ? count - i
                    : min(count - i, nextHome - (lba + i));
            status = CowRaw(IrpContext, Vcb, lba + i, n, p, IsWrite);
            i += n;
            continue;
        }
        unit = lbn / cow->UnitBlocks;
        offset = lbn % cow->UnitBlocks;
        end = min(cow->UnitBlocks - offset, runEnd - (lba + i));
        end = min(end, count - i);
        n = min(end, cow->MetadataBlocks - lbn);
        if (!n)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            break;
        }
        n = min(n, runEnd - (lba + i));
        if (IsWrite)
        {
            if (!cow->Buffer[unit])
            {
                int8 *image = (int8 *)MyAllocatePool__(NonPagedPool, cow->UnitBytes);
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
                {
                    MyFreePool__(image);
                    break;
                }
                cow->Buffer[unit] = image;
                cow->DirtyUnits++;
            }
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
        i += n;
    }

    kick = IsWrite && (cow->DirtyUnits >= UDF_COW_DIRTY_KICK ||
                       (IrpContext && FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH)));
    if (kick)
        KeSetEvent(&cow->Wake, IO_NO_INCREMENT, FALSE);
    CowUnlock(Vcb);
    *Status = status;
    return TRUE;
}

/* Called with BitMapResource1 held from the core free routine. Keeps the
 * blocks allocated until a checkpoint no longer refers to them. */
BOOLEAN
UDFCowDeferFree(IN PVCB Vcb, IN PEXTENT_MAP Map)
{
    PUDF_COW cow = Vcb->Cow;
    PUDF_COW_FREE node;
    uint32 n;

    if (!cow || cow->ApplyThread == PsGetCurrentThread())
        return FALSE;
    for (n = 0; Map[n].extLength & UDF_EXTENT_LENGTH_MASK; n++)
        ;
    if (!n)
        return TRUE;
    node = (PUDF_COW_FREE)MyAllocatePool__(NonPagedPool,
                                           sizeof(UDF_COW_FREE) + n * sizeof(EXTENT_MAP));
    if (!node)
        return FALSE;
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

    if (Cow->TrimUnsupported || !List)
        return;
    request = (PUDF_COW_TRIM)MyAllocatePool__(NonPagedPool, sizeof(UDF_COW_TRIM));
    if (!request)
        return;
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
            if (!len || CowInRuns(Cow, lba) || CowInRuns(Cow, lba + len - 1))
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
    MyFreePool__(request);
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

    if (!List)
        return;
    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    if (Cow)
        Cow->ApplyThread = PsGetCurrentThread();
    for (node = List; node; node = node->Next)
        UDFMarkSpaceAsXXXNoProtect(Vcb, 0, node->Map, AS_DISCARDED);
    if (Cow)
        Cow->ApplyThread = NULL;
    UDFReleaseResource(&(Vcb->BitMapResource1));
    if (Cow)
        CowTrim(Vcb, Cow, List);
    CowFreeList(List);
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
CowFlushDirtyFes(PIRP_CONTEXT IrpContext, PVCB Vcb)
{
    NTSTATUS status;
    KIRQL irql;

    /* FE writes use CowResource themselves, so drain before taking it. */
    if (!ExIsResourceAcquiredExclusiveLite(&Vcb->VcbResource))
        return STATUS_CANT_WAIT;

    KeAcquireSpinLock(&Vcb->CowDataLock, &irql);
    if (IsListEmpty(&Vcb->CowDirtyFcbList))
    {
        KeReleaseSpinLock(&Vcb->CowDataLock, irql);
        return STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&Vcb->CowDataLock, irql);
    if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD))
        return STATUS_MEDIA_WRITE_PROTECTED;

    for (;;)
    {
        PLIST_ENTRY entry;
        PFCB fcb;

        KeAcquireSpinLock(&Vcb->CowDataLock, &irql);
        if (IsListEmpty(&Vcb->CowDirtyFcbList))
        {
            KeReleaseSpinLock(&Vcb->CowDataLock, irql);
            return STATUS_SUCCESS;
        }
        entry = RemoveHeadList(&Vcb->CowDirtyFcbList);
        InitializeListHead(entry);
        KeReleaseSpinLock(&Vcb->CowDataLock, irql);

        fcb = CONTAINING_RECORD(entry, struct FCB, CowDirtyFcbLinks);
        if (!fcb->FileInfo || !fcb->FileInfo->Dloc ||
            !fcb->FileInfo->Dloc->FELoc.Mapping)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
        }
        else
        {
            UDFAcquireFcbExclusive(IrpContext, fcb, TRUE);
            status = UDFFlushFE(IrpContext,
                                Vcb,
                                fcb->FileInfo,
                                UDFGetRefPartNumByPhysLba(
                                    Vcb,
                                    fcb->FileInfo->Dloc->FELoc.Mapping[0].extLocation));
            UDFReleaseFcb(IrpContext, fcb);
        }
        if (!NT_SUCCESS(status))
        {
            KeAcquireSpinLock(&Vcb->CowDataLock, &irql);
            InsertHeadList(&Vcb->CowDirtyFcbList, entry);
            KeReleaseSpinLock(&Vcb->CowDataLock, irql);
            return status;
        }
    }
}

static NTSTATUS
CowPrepareAlt(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_COW Cow);

/* Write all changed units to the other region and switch to it. */
static NTSTATUS
CowCheckpointLocked(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_COW Cow)
{
    uint8 target = Cow->Region ^ 1;
    int8 *scratch;
    uint32 u, first, units, batchUnits;
    NTSTATUS status = STATUS_SUCCESS;

    if (!Cow->DirtyUnits)
        return STATUS_SUCCESS;
    if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD))
        return STATUS_MEDIA_WRITE_PROTECTED;
    if (!Cow->AltOnDisk)
    {
        status = CowPrepareAlt(IrpContext, Vcb, Cow);
        if (!NT_SUCCESS(status))
            return status;
    }
    batchUnits = max(1, UDF_COW_BATCH_BYTES / Cow->UnitBytes);
    scratch = (int8 *)MyAllocatePool__(NonPagedPool, (SIZE_T)batchUnits * Cow->UnitBytes);
    if (!scratch)
        return STATUS_INSUFFICIENT_RESOURCES;
    for (u = 0; u < Cow->Units && NT_SUCCESS(status);)
    {
        if (!Cow->Buffer[u] && !CowStale(Cow, u))
        {
            u++;
            continue;
        }

        first = u;
        units = 0;
        while (u < Cow->Units && units < batchUnits &&
               (Cow->Buffer[u] || CowStale(Cow, u)))
        {
            int8 *image = Cow->Buffer[u];
            int8 *destination = scratch + ((SIZE_T)units * Cow->UnitBytes);
            if (image)
                RtlCopyMemory(destination, image, Cow->UnitBytes);
            else
                status = CowLoadUnit(IrpContext, Vcb, Cow, u, destination);
            if (!NT_SUCCESS(status))
                break;
            u++;
            units++;
        }
        if (NT_SUCCESS(status))
            status = CowStoreUnits(IrpContext, Vcb, Cow, first, units, target, scratch);
    }
    MyFreePool__(scratch);
    if (NT_SUCCESS(status))
        status = CowCommit(IrpContext, Vcb, Cow, target);
    if (Cow->Region != target)
        return status; // nothing committed; the changes stay buffered
    /* The old region now lags exactly by the units written from memory. */
    RtlZeroMemory(Cow->Stale, (Cow->Units + 7) / 8);
    for (u = 0; u < Cow->Units; u++)
    {
        if (Cow->Buffer[u])
        {
            Cow->Stale[u >> 3] |= (uint8)(1 << (u & 7));
            MyFreePool__(Cow->Buffer[u]);
            Cow->Buffer[u] = NULL;
        }
    }
    Cow->DirtyUnits = 0;
    Cow->Checkpoints++;
    return status;
}

NTSTATUS
UDFCowCheckpoint(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN BOOLEAN ApplyAllFrees)
{
    PUDF_COW cow;
    PUDF_COW_FREE ready;
    NTSTATUS status;

    if (ExIsResourceAcquiredExclusiveLite(&Vcb->VcbResource))
    {
        status = CowFlushDirtyFes(IrpContext, Vcb);
        if (!NT_SUCCESS(status))
            return status;
    }
    cow = Vcb->Cow;
    if (!cow)
        return STATUS_SUCCESS;
    /* A free waits until the checkpoint after the one that follows it, so
     * the sector write that dropped the reference is committed first. */
    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    ready = cow->Waiting;
    if (ApplyAllFrees)
    {
        ready = CowJoin(ready, cow->Pending);
        cow->Waiting = NULL;
    }
    else
    {
        cow->Waiting = cow->Pending;
    }
    cow->Pending = NULL;
    UDFReleaseResource(&(Vcb->BitMapResource1));

    CowLock(Vcb, TRUE);
    status = CowCheckpointLocked(IrpContext, Vcb, cow);
    CowUnlock(Vcb);

    if (NT_SUCCESS(status))
    {
        CowApplyFrees(Vcb, cow, ready);
    }
    else
    {
        UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
        cow->Waiting = CowJoin(ready, cow->Waiting);
        UDFReleaseResource(&(Vcb->BitMapResource1));
    }
    return status;
}

/*
 * Take the volume resource exclusive so no create, delete, rename or
 * cleanup is half done when the checkpoint records the metadata. Every
 * such operation holds that resource while it writes. Never blocks: a
 * blocked waiter would deadlock with UDFCowStop called by an owner, so it
 * polls, and after about three seconds of constant activity it gives up
 * and checkpoints anyway (the old behaviour) rather than never committing.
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
        irpContext.RealDevice = Vcb->Vpb->RealDevice;
        irpContext.Flags = IRP_CONTEXT_FLAG_ON_STACK | IRP_CONTEXT_FLAG_WAIT;
        KeEnterCriticalRegion();
        held = CowQuiesce(Vcb, cow);
        if (!cow->Stop)
            (VOID) UDFCowCheckpoint(&irpContext, Vcb, FALSE);
        if (held)
            ExReleaseResourceLite(&Vcb->VcbResource);
        KeLeaveCriticalRegion();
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

    KeEnterCriticalRegion();
    if (ExIsResourceAcquiredSharedLite(&Vcb->VcbResource) &&
        !ExIsResourceAcquiredExclusiveLite(&Vcb->VcbResource))
    {
        status = STATUS_CANT_WAIT;
    }
    else
    {
        if (!ExIsResourceAcquiredExclusiveLite(&Vcb->VcbResource))
        {
            ExAcquireResourceExclusiveLite(&Vcb->VcbResource, TRUE);
            held = TRUE;
        }
        status = UDFCowCheckpoint(IrpContext, Vcb, FALSE);
    }
    if (held)
        ExReleaseResourceLite(&Vcb->VcbResource);
    KeLeaveCriticalRegion();
    return status;
}

static VOID
CowStopThread(PUDF_COW Cow)
{
    if (!Cow->Thread)
        return;
    InterlockedExchange(&Cow->Stop, 1);
    KeSetEvent(&Cow->Wake, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(Cow->Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Cow->Thread);
    Cow->Thread = NULL;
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
    if (Cow->Stale)
        MyFreePool__(Cow->Stale);
    for (u = 0; u < Cow->AltMapCount; u++)
        MyFreePool__(Cow->AltMaps[u]);
    CowFreeList(Cow->Pending);
    CowFreeList(Cow->Waiting);
    MyFreePool__(Cow);
}

/* Build the extent list of a Metadata (Mirror) File; FALSE if this layout
 * cannot be committed with one FE sector. */
static BOOLEAN
CowBuildRuns(PVCB Vcb, PUDF_FILE_INFO FileInfo, PUDF_COW_RUN Runs, uint32 *Count)
{
    PEXTENT_MAP map = FileInfo->Dloc->DataLoc.Mapping;
    uint16 allocMode = ((PFILE_ENTRY)FileInfo->Dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK;
    uint32 adSize, i, lbn = 0;

    if (!map || !FileInfo->Dloc->FELoc.Mapping ||
        (allocMode != ICB_FLAG_AD_SHORT && allocMode != ICB_FLAG_AD_LONG))
        return FALSE;
    adSize = allocMode == ICB_FLAG_AD_SHORT ? sizeof(SHORT_AD) : sizeof(LONG_AD);
    for (i = 0; map[i].extLength & UDF_EXTENT_LENGTH_MASK; i++)
    {
        uint32 bytes = map[i].extLength & UDF_EXTENT_LENGTH_MASK;
        if (i == UDF_COW_MAX_RUNS || (map[i].extLength >> 30) != EXTENT_RECORDED_ALLOCATED ||
            (bytes & (Vcb->SectorSize - 1)) || !map[i].extLocation)
            return FALSE;
        Runs[i].Lbn = lbn;
        Runs[i].Blocks = bytes >> Vcb->SectorShift;
        Runs[i].Lba[0] = map[i].extLocation;
        Runs[i].Lba[1] = 0;
        lbn += Runs[i].Blocks;
    }
    *Count = i;
    return i && FileInfo->Dloc->FileEntryLen + i * adSize <= Vcb->SectorSize;
}

/* Mark Blocks at Lba allocated in the on-disk space bitmap now, so the
 * second region is never seen as free once a commit refers to it. */
static NTSTATUS
CowMarkOnDisk(PIRP_CONTEXT IrpContext, PVCB Vcb, uint32 Lba, uint32 Blocks, int8 *Sector)
{
    uint32 ref = Vcb->MetadataPhysRef;
    uint32 root = Vcb->Partitions[ref].PartitionRoot;
    uint32 bitmapLba = root + Vcb->Partitions[ref].UspaceBitmap;
    uint32 bit = Lba - root, last = ~0u;
    NTSTATUS status = STATUS_SUCCESS;

    for (; Blocks; Blocks--, bit++)
    {
        uint32 byte = 24 + (bit >> 3);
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
    NTSTATUS status;
    int8 *sector;
    uint32 i;

    status = UDFOpenIntegrityForWrite(IrpContext, Vcb, FALSE);
    if (!NT_SUCCESS(status))
        return status;
    if (Cow->BitmapUsable)
    {
        sector = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
        if (!sector)
            return STATUS_INSUFFICIENT_RESOURCES;
        for (i = 0;
             i < Cow->MainRuns + (Cow->Duplicated ? Cow->MirrorRuns : 0) && NT_SUCCESS(status);
             i++)
        {
            PUDF_COW_RUN run = i < Cow->MainRuns ? &Cow->Main[i] : &Cow->Mirror[i - Cow->MainRuns];
            if (run->Lbn < Cow->Limit && run->Lba[1] != run->Lba[0])
                status = CowMarkOnDisk(IrpContext, Vcb, run->Lba[1], run->Blocks, sector);
        }
        MyFreePool__(sector);
        if (!NT_SUCCESS(status))
            return status;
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
    PUDF_COW cow = Vcb->Cow;
    return cow ? cow->AltBlocks : 0;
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

static NTSTATUS
CowStartEx(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN uint32 MinLimit)
{
    PUDF_COW cow;
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    uint32 i, u, ref, align, adSize;
    int8 *sector = NULL;
    HANDLE thread;
    BOOLEAN bitmapUsable;

    ref = Vcb->MetadataPhysRef;
    if (Vcb->Cow || Vcb->VcbCondition != VcbMounted ||
        FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD) ||
        !Vcb->MetadataFileInfo || !Vcb->MetadataMirrorFileInfo || !Vcb->MetadataBitmap ||
        Vcb->SectorSize != 512 || Vcb->CDR_Mode || Vcb->SparingTable || ref >= Vcb->PartitionMaps ||
        !Vcb->MetadataBitCount)
        return STATUS_NOT_SUPPORTED;
    bitmapUsable = Vcb->Partitions[ref].UspaceBitmap != 0xFFFFFFFF &&
                   Vcb->Partitions[ref].UspaceBitmap < Vcb->Partitions[ref].PartitionLen;

    cow = (PUDF_COW)MyAllocatePool__(NonPagedPool, sizeof(UDF_COW));
    if (!cow)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(cow, sizeof(UDF_COW));
    cow->Duplicated = (Vcb->MetadataFlags & UDF_METADATA_DUPLICATED) != 0;
    if (!CowBuildRuns(Vcb, Vcb->MetadataFileInfo, cow->Main, &cow->MainRuns) ||
        (cow->Duplicated
             ? !CowBuildRuns(Vcb, Vcb->MetadataMirrorFileInfo, cow->Mirror, &cow->MirrorRuns)
             : Vcb->MetadataMirrorFileInfo->Dloc->FileEntryLen + cow->MainRuns * sizeof(LONG_AD) >
                   Vcb->SectorSize))
        goto fail;
    cow->MetadataBlocks = Vcb->MetadataBitCount;
    if (cow->Main[cow->MainRuns - 1].Lbn + cow->Main[cow->MainRuns - 1].Blocks <
        cow->MetadataBlocks)
        goto fail;
    cow->UnitBlocks = UDF_COW_UNIT_BLOCKS;
    cow->UnitBytes = UDF_COW_UNIT_BLOCKS << Vcb->SectorShift;

    /* Cover the blocks in use plus headroom, not the whole area. */
    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    cow->Limit = CowPickLimit(Vcb, cow, MinLimit);
    UDFReleaseResource(&(Vcb->BitMapResource1));
    if (!CowSplitRuns(cow->Main, &cow->MainRuns, cow->Limit) ||
        (cow->Duplicated && !CowSplitRuns(cow->Mirror, &cow->MirrorRuns, cow->Limit)))
        goto fail;
    adSize = (((PFILE_ENTRY)Vcb->MetadataFileInfo->Dloc->FileEntry)->icbTag.flags &
              ICB_FLAG_ALLOC_MASK) == ICB_FLAG_AD_SHORT
                 ? sizeof(SHORT_AD)
                 : sizeof(LONG_AD);
    if (Vcb->MetadataFileInfo->Dloc->FileEntryLen + cow->MainRuns * adSize > Vcb->SectorSize ||
        Vcb->MetadataMirrorFileInfo->Dloc->FileEntryLen +
                (cow->Duplicated ? cow->MirrorRuns : cow->MainRuns) * sizeof(LONG_AD) >
            Vcb->SectorSize)
        goto fail;
    cow->Units = (cow->MetadataBlocks + cow->UnitBlocks - 1) / cow->UnitBlocks;
    cow->Buffer = (int8 **)MyAllocatePool__(NonPagedPool, cow->Units * sizeof(int8 *));
    cow->Stale = (uint8 *)MyAllocatePool__(NonPagedPool, (cow->Units + 7) / 8);
    sector = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
    if (!cow->Buffer || !cow->Stale || !sector)
    {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto fail;
    }
    RtlZeroMemory(cow->Buffer, cow->Units * sizeof(int8 *));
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
        status = UDFAllocAlignedRun(IrpContext,
                                    Vcb,
                                    run->Blocks,
                                    align,
                                    &run->Lba[1],
                                    &cow->AltMaps[cow->AltMapCount]);
        if (!NT_SUCCESS(status))
            goto fail;
        cow->AltMapCount++;
        cow->AltBlocks += run->Blocks;
    }

    /* The second region holds nothing yet: the first checkpoint copies
     * every unit up to the last block in use. Free blocks below it are
     * copied too, since a damaged bitmap can show a block in use as free. */
    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    {
        uint32 usedUnits =
            (CowUsedEnd(Vcb, cow->MetadataBlocks) + cow->UnitBlocks - 1) / cow->UnitBlocks;
        for (u = 0; u < usedUnits && u < cow->Units; u++)
            cow->Stale[u >> 3] |= (uint8)(1 << (u & 7));
    }
    UDFReleaseResource(&(Vcb->BitMapResource1));

    KeInitializeEvent(&cow->Wake, SynchronizationEvent, FALSE);
    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    /* Something may have been allocated past Limit before COW was on. */
    if (CowUsedEnd(Vcb, cow->MetadataBlocks) > cow->Limit)
    {
        UDFReleaseResource(&(Vcb->BitMapResource1));
        status = STATUS_RETRY;
        goto fail;
    }
    CowLock(Vcb, TRUE);
    Vcb->Cow = cow;
    CowUnlock(Vcb);
    UDFReleaseResource(&(Vcb->BitMapResource1));

    status = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, CowThread, Vcb);
    if (NT_SUCCESS(status))
    {
        status = ObReferenceObjectByHandle(thread,
                                           THREAD_ALL_ACCESS,
                                           NULL,
                                           KernelMode,
                                           &cow->Thread,
                                           NULL);
        ZwClose(thread);
    }
    if (!NT_SUCCESS(status))
    {
        /* Without the thread, checkpoints still run on every flush. */
        cow->Thread = NULL;
        status = STATUS_SUCCESS;
    }
    MyFreePool__(sector);
    UDFPrint(("UDF COW: on, %lu of %lu metadata blocks in %lu+%lu extents\n",
              (ULONG)cow->Limit,
              (ULONG)cow->MetadataBlocks,
              (ULONG)cow->MainRuns,
              (ULONG)cow->MirrorRuns));
    return STATUS_SUCCESS;

fail:
    for (i = 0; i < cow->AltMapCount; i++)
        UDFMarkSpaceAsXXX(Vcb, 0, cow->AltMaps[i], AS_DISCARDED);
    if (sector)
        MyFreePool__(sector);
    UDFPrint(("UDF COW: not used for this volume (%lx)\n", status));
    CowFree(cow);
    return status;
}

NTSTATUS
UDFCowStart(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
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
    uint32 mainRuns, mirrorRuns, limit, i, mapCount = 0, adSize, added = 0;
    int8 *sector;
    BOOLEAN ok = FALSE;
    NTSTATUS status;

    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    limit = CowPickLimit(Vcb, Cow, Want);
    UDFReleaseResource(&(Vcb->BitMapResource1));
    if (limit <= Cow->Limit)
        return FALSE;

    CowLock(Vcb, FALSE);
    RtlCopyMemory(main, Cow->Main, sizeof(main));
    RtlCopyMemory(mirror, Cow->Mirror, sizeof(mirror));
    mainRuns = Cow->MainRuns;
    mirrorRuns = Cow->MirrorRuns;
    CowUnlock(Vcb);

    if (!CowSplitRuns(main, &mainRuns, limit) ||
        (Cow->Duplicated && !CowSplitRuns(mirror, &mirrorRuns, limit)) ||
        Cow->AltMapCount + mainRuns + mirrorRuns > 2 * UDF_COW_MAX_RUNS)
        return FALSE;
    adSize = (((PFILE_ENTRY)Vcb->MetadataFileInfo->Dloc->FileEntry)->icbTag.flags &
              ICB_FLAG_ALLOC_MASK) == ICB_FLAG_AD_SHORT
                 ? sizeof(SHORT_AD)
                 : sizeof(LONG_AD);
    if (Vcb->MetadataFileInfo->Dloc->FileEntryLen + mainRuns * adSize > Vcb->SectorSize ||
        Vcb->MetadataMirrorFileInfo->Dloc->FileEntryLen +
                (Cow->Duplicated ? mirrorRuns : mainRuns) * sizeof(LONG_AD) >
            Vcb->SectorSize)
        return FALSE;
    sector = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
    if (!sector)
        return FALSE;

    for (i = 0; i < mainRuns + (Cow->Duplicated ? mirrorRuns : 0); i++)
    {
        PUDF_COW_RUN run = i < mainRuns ? &main[i] : &mirror[i - mainRuns];
        uint32 align = Vcb->MetadataAlignUnit ? Vcb->MetadataAlignUnit : 1;
        if (run->Lbn < Cow->Limit || run->Lbn >= limit)
            continue;
        status =
            UDFAllocAlignedRun(IrpContext, Vcb, run->Blocks, align, &run->Lba[1], &maps[mapCount]);
        if (!NT_SUCCESS(status))
            goto done;
        mapCount++;
        added += run->Blocks;
        if (Cow->AltOnDisk && Cow->BitmapUsable &&
            !NT_SUCCESS(CowMarkOnDisk(IrpContext, Vcb, run->Lba[1], run->Blocks, sector)))
            goto done;
    }

    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    CowLock(Vcb, TRUE);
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
    UDFReleaseResource(&(Vcb->BitMapResource1));
    UDFPrint(("UDF COW: now covering %lu metadata blocks\n", (ULONG)limit));
    ok = TRUE;
done:
    for (i = 0; i < mapCount; i++)
    {
        UDFMarkSpaceAsXXX(Vcb, 0, maps[i], AS_DISCARDED);
        MyFreePool__(maps[i]);
    }
    MyFreePool__(sector);
    return ok;
}

/* Cover at least Blocks more metadata blocks: in place when possible,
 * otherwise by rebuilding the second region. */
NTSTATUS
UDFCowWiden(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN uint32 Blocks)
{
    PUDF_COW cow = Vcb->Cow;
    uint32 want;
    NTSTATUS status;
    int tries;

    if (!cow)
        return STATUS_SUCCESS;
    want = cow->Limit + Blocks;
    if (CowWidenInPlace(IrpContext, Vcb, cow, want))
        return STATUS_SUCCESS;
    status = UDFCowStop(IrpContext, Vcb);
    if (!NT_SUCCESS(status))
        return status;
    for (tries = 0; tries < 3; tries++)
    {
        status = CowStartEx(IrpContext, Vcb, want);
        if (status != STATUS_RETRY)
            break;
    }
    /* Without copy-on-write the allocation proceeds over the whole area. */
    return STATUS_SUCCESS;
}

/*
 * Commit what is buffered, move the disk back to the home region, free the
 * second region and turn copy-on-write off. Used before a full volume
 * flush and before the Metadata File grows, since both rewrite its FEs.
 */
NTSTATUS
UDFCowStop(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
    PUDF_COW cow = Vcb->Cow;
    PUDF_COW_FREE all;
    NTSTATUS status;
    int8 *scratch;
    uint32 u, i;

    if (!cow)
        return STATUS_SUCCESS;
    if (ExIsResourceAcquiredExclusiveLite(&Vcb->BitMapResource1))
        return STATUS_CANT_WAIT;
    CowStopThread(cow);

    status = UDFCowCheckpoint(IrpContext, Vcb, FALSE);
    if (!NT_SUCCESS(status))
        return status;

    CowLock(Vcb, TRUE);
    if (cow->Region != 0)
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
        if (scratch)
            MyFreePool__(scratch);
        if (NT_SUCCESS(status))
            status = CowCommit(IrpContext, Vcb, cow, 0);
        if (cow->Region != 0)
        {
            CowUnlock(Vcb);
            return NT_SUCCESS(status) ? STATUS_UNSUCCESSFUL : status;
        }
    }
    CowUnlock(Vcb);

    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    CowLock(Vcb, TRUE);
    Vcb->Cow = NULL;
    CowUnlock(Vcb);
    all = CowJoin(cow->Waiting, cow->Pending);
    cow->Waiting = cow->Pending = NULL;
    UDFReleaseResource(&(Vcb->BitMapResource1));

    CowApplyFrees(Vcb, NULL, all);
    for (i = 0; i < cow->AltMapCount; i++)
        UDFMarkSpaceAsXXX(Vcb, 0, cow->AltMaps[i], AS_DISCARDED);
    UDFPrint(("UDF COW: off after %lu checkpoints, %lu file data blocks moved\n",
              (ULONG)cow->Checkpoints,
              (ULONG)cow->DataBlocksMoved));
    CowFree(cow);
    return status;
}

/* Volume teardown: no I/O is possible any more. */
VOID
UDFCowTeardown(IN PVCB Vcb)
{
    PUDF_COW cow = Vcb->Cow;

    if (!cow)
        return;
    CowStopThread(cow);
    Vcb->Cow = NULL;
    CowFree(cow);
}

/*
 * File data copy-on-write.
 */

static VOID
CowAppendMap(PEXTENT_MAP Map, uint32 *Count, EXTENT_MAP Entry, uint32 BSh)
{
    uint32 bytes = Entry.extLength & UDF_EXTENT_LENGTH_MASK;

    if (*Count)
    {
        PEXTENT_MAP previous = &Map[*Count - 1];
        uint32 previousBytes = previous->extLength & UDF_EXTENT_LENGTH_MASK;
        uint32 previousBlocks = previousBytes >> BSh;
        uint32 type = previous->extLength >> 30;

        if (type == (Entry.extLength >> 30) &&
            (Entry.extLocation == previous->extLocation + previousBlocks ||
             (!Entry.extLocation && !previous->extLocation &&
              type == EXTENT_NOT_RECORDED_NOT_ALLOCATED)) &&
            (uint64)previousBytes + bytes <= UDF_EXTENT_LENGTH_MASK)
        {
            previous->extLength += bytes;
            return;
        }
    }

    Map[(*Count)++] = Entry;
}

/* Rebuild Old so the recorded blocks of [First, First + Count) come from
 * New, in order. Result is written to a caller-provided spare mapping area;
 * Freed receives a terminated copy of the old blocks that were replaced. */
static NTSTATUS
CowBuildRelocatedMap(PEXTENT_MAP Old,
                     uint32 First,
                     uint32 Count,
                     PEXTENT_MAP New,
                     uint32 BSh,
                     PEXTENT_MAP Result,
                     uint32 ResultCapacity,
                     PEXTENT_MAP *Freed,
                     uint32 *ResultCount)
{
    uint32 oldCount, newCount, i, out = 0, freed = 0, nr = 0, nrUsed = 0;
    uint32 pos = 0, end = First + Count;
    PEXTENT_MAP fr;

    for (oldCount = 0; Old[oldCount].extLength & UDF_EXTENT_LENGTH_MASK; oldCount++)
        ;
    for (newCount = 0; New[newCount].extLength & UDF_EXTENT_LENGTH_MASK; newCount++)
        ;
    if (!newCount)
        return STATUS_FILE_CORRUPT_ERROR;
    fr = (PEXTENT_MAP)MyAllocatePool__(NonPagedPool, (oldCount + 1) * sizeof(EXTENT_MAP));
    if (!fr)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (i = 0; i < oldCount; i++)
    {
        uint32 bytes = Old[i].extLength & UDF_EXTENT_LENGTH_MASK;
        uint32 flags = Old[i].extLength & ~UDF_EXTENT_LENGTH_MASK;
        uint32 blocks = (bytes + (1 << BSh) - 1) >> BSh;
        uint32 s = pos, e = pos + blocks, a, b, left;

        pos = e;
        if (e <= First || s >= end || flags != (EXTENT_RECORDED_ALLOCATED << 30))
        {
            if (out >= ResultCapacity)
                goto too_small;
            CowAppendMap(Result, &out, Old[i], BSh);
            continue;
        }
        a = max(s, First);
        b = min(e, end);
        if (a > s)
        {
            EXTENT_MAP entry;
            entry.extLocation = Old[i].extLocation;
            entry.extLength = ((a - s) << BSh) | flags;
            if (out >= ResultCapacity)
                goto too_small;
            CowAppendMap(Result, &out, entry, BSh);
        }
        fr[freed].extLocation = Old[i].extLocation + (a - s);
        fr[freed++].extLength = (b - a) << BSh;
        /* bytes of this extent inside the range (a short tail stays short) */
        left = min(bytes, (b - s) << BSh) - ((a - s) << BSh);
        while (left)
        {
            uint32 have, take, used;
            EXTENT_MAP entry;

            if (nr >= newCount)
                goto corrupt;
            if (nrUsed >= ((New[nr].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh))
                goto corrupt;
            have = ((New[nr].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh) - nrUsed;
            take = min(have << BSh, left);
            used = (take + (1 << BSh) - 1) >> BSh;
            entry.extLocation = New[nr].extLocation + nrUsed;
            entry.extLength = take; // recorded
            if (out >= ResultCapacity)
                goto too_small;
            CowAppendMap(Result, &out, entry, BSh);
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
            EXTENT_MAP entry;
            entry.extLocation = Old[i].extLocation + (b - s);
            entry.extLength = (bytes - ((b - s) << BSh)) | flags;
            if (out >= ResultCapacity)
                goto too_small;
            CowAppendMap(Result, &out, entry, BSh);
        }
    }
    /* keep whatever follows the terminator (location of the last entry) */
    if (out >= ResultCapacity)
        goto too_small;
    Result[out] = Old[oldCount];
    fr[freed].extLocation = 0;
    fr[freed].extLength = 0;
    *Freed = fr;
    *ResultCount = out;
    return STATUS_SUCCESS;

too_small:
    MyFreePool__(fr);
    return STATUS_BUFFER_TOO_SMALL;

corrupt:
    MyFreePool__(fr);
    return STATUS_FILE_CORRUPT_ERROR;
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

/*
 * Called with the paging resource held exclusive, before a non-cached
 * write of [Offset, Offset + Length). Moves the recorded part of that range
 * to new blocks so the write does not overwrite data the last checkpoint
 * still points to. Returns the replaced blocks, to be handed to
 * UDFCowRelocateDone after the write, or NULL when nothing moved (the
 * write then goes in place as before).
 */
PUDF_COW_FREE
UDFCowRelocateData(IN PIRP_CONTEXT IrpContext,
                   IN PVCB Vcb,
                   IN PFCB Fcb,
                   IN LONGLONG Offset,
                   IN ULONG Length)
{
    PUDF_DATALOC_INFO dloc;
    PEXTENT_MAP map, newMap = NULL, freed = NULL;
    EXTENT_INFO alloc = {0};
    PUDF_COW_FREE node;
    uint32 first, count, end, need = 0, pos = 0, i, n, ref, fastIndex = MAXULONG;
    uint32 BSh = Vcb->SectorShift, fastLba = 0;
    uint32 oldCount, newCount, resultCapacity, resultCount;
    uint64 requiredCapacity;
    PEXTENT_MAP resultMap = NULL;
    BOOLEAN inPlace = FALSE;
    NTSTATUS status;

    if (!Length || Offset < 0 || (Offset & (Vcb->SectorSize - 1)) ||
        (uint64)(Offset >> BSh) > MAXULONG || !CowDataEligible(Vcb, Fcb))
        return NULL;
    dloc = Fcb->FileInfo->Dloc;
    map = dloc->DataLoc.Mapping;
    first = (uint32)(Offset >> BSh);
    count = (uint32)(((uint64)Length + Vcb->SectorSize - 1) >> BSh);
    if (count > MAXULONG - first)
        return NULL;
    end = first + count;

    /* How much recorded data the range covers; data kept inside the
     * metadata area (old layouts) is left alone. */
    for (i = 0; map[i].extLength & UDF_EXTENT_LENGTH_MASK; i++)
    {
        uint32 bytes = map[i].extLength & UDF_EXTENT_LENGTH_MASK;
        uint32 blocks = (bytes + Vcb->SectorSize - 1) >> BSh;
        uint32 s = pos, e = pos + blocks;
        pos = e;
        if (e <= first || s >= end ||
            (map[i].extLength >> 30) != EXTENT_RECORDED_ALLOCATED)
            continue;
        if (!map[i].extLocation || CowInRuns(Vcb->Cow, map[i].extLocation) ||
            CowInRuns(Vcb->Cow, map[i].extLocation + blocks - 1))
            return NULL;
        need += min(e, end) - max(s, first);
    }
    if (!need)
        return NULL;

    ref = Vcb->MetadataPhysRef;
    status = UDFAllocFreeExtent(IrpContext,
                                Vcb,
                                ((int64)need) << BSh,
                                UDFPartStart(Vcb, ref),
                                UDFPartEnd(Vcb, ref),
                                &alloc,
                                dloc->DataLoc.Flags);
    if (!NT_SUCCESS(status) || !alloc.Mapping)
    {
        if (alloc.Mapping)
            MyFreePool__(alloc.Mapping);
        return NULL; // no room for a copy: write in place
    }
    /*
     * A whole-extent overwrite with one equally sized replacement does not
     * change the map shape. Keep the existing mapping allocation and only
     * swap its physical address.
     */
    pos = 0;
    for (i = 0; map[i].extLength & UDF_EXTENT_LENGTH_MASK; i++)
    {
        uint32 bytes = map[i].extLength & UDF_EXTENT_LENGTH_MASK;
        uint32 blocks = (bytes + Vcb->SectorSize - 1) >> BSh;
        if (pos == first && pos + blocks == end &&
            (uint64)bytes == ((uint64)count << BSh) &&
            (map[i].extLength >> 30) == EXTENT_RECORDED_ALLOCATED)
        {
            fastIndex = i;
            break;
        }
        pos += blocks;
    }
    if (fastIndex != MAXULONG &&
        (uint64)(alloc.Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK) ==
            ((uint64)count << BSh) &&
        (alloc.Mapping[0].extLength >> 30) == EXTENT_RECORDED_ALLOCATED &&
        alloc.Mapping[1].extLength == 0)
    {
        freed = (PEXTENT_MAP)MyAllocatePool__(NonPagedPool, 2 * sizeof(EXTENT_MAP));
        if (freed)
        {
            freed[0] = map[fastIndex];
            freed[1].extLocation = 0;
            freed[1].extLength = 0;
            fastLba = alloc.Mapping[0].extLocation;
            newMap = map;
            inPlace = TRUE;
            status = STATUS_SUCCESS;
        }
        else
            status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else
    {
        for (oldCount = 0; map[oldCount].extLength & UDF_EXTENT_LENGTH_MASK; oldCount++)
            ;
        for (newCount = 0; alloc.Mapping[newCount].extLength & UDF_EXTENT_LENGTH_MASK;
             newCount++)
            ;
        requiredCapacity = (uint64)oldCount * 2 + newCount + 6;
        if (requiredCapacity > MAXULONG)
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
            goto relocation_failed;
        }

        if (dloc->DataLoc.MappedCapacity < requiredCapacity)
        {
            uint64 grownCapacity = max(requiredCapacity,
                                       max((uint64)16,
                                           (uint64)dloc->DataLoc.MappedCapacity * 2));
            PEXTENT_MAP grown;
            if (grownCapacity > MAXULONG ||
                grownCapacity * sizeof(EXTENT_MAP) > MAXULONG_PTR)
            {
                status = STATUS_INSUFFICIENT_RESOURCES;
                goto relocation_failed;
            }
            grown = (PEXTENT_MAP)MyAllocatePool__(
                NonPagedPool, (SIZE_T)grownCapacity * sizeof(EXTENT_MAP));
            if (!grown)
            {
                status = STATUS_INSUFFICIENT_RESOURCES;
                goto relocation_failed;
            }
            RtlCopyMemory(grown, map, (oldCount + 1) * sizeof(EXTENT_MAP));
            MyFreePool__(map);
            map = grown;
            dloc->DataLoc.Mapping = map;
            dloc->DataLoc.MappedCapacity = (uint32)grownCapacity;
        }

        resultCapacity = dloc->DataLoc.MappedCapacity - oldCount - 1;
        for (;;)
        {
            status = CowBuildRelocatedMap(map,
                                         first,
                                         count,
                                         alloc.Mapping,
                                         BSh,
                                         map + oldCount + 1,
                                         resultCapacity,
                                         &freed,
                                         &resultCount);
            if (status != STATUS_BUFFER_TOO_SMALL)
                break;

            if (dloc->DataLoc.MappedCapacity > MAXULONG / 2)
            {
                status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            {
                uint32 grownCapacity = dloc->DataLoc.MappedCapacity * 2;
                PEXTENT_MAP grown;
                if ((uint64)grownCapacity * sizeof(EXTENT_MAP) > MAXULONG_PTR)
                {
                    status = STATUS_INSUFFICIENT_RESOURCES;
                    break;
                }
                grown = (PEXTENT_MAP)MyAllocatePool__(
                    NonPagedPool, (SIZE_T)grownCapacity * sizeof(EXTENT_MAP));
                if (!grown)
                {
                    status = STATUS_INSUFFICIENT_RESOURCES;
                    break;
                }
                RtlCopyMemory(grown, map, (oldCount + 1) * sizeof(EXTENT_MAP));
                MyFreePool__(map);
                map = grown;
                dloc->DataLoc.Mapping = map;
                dloc->DataLoc.MappedCapacity = grownCapacity;
                resultCapacity = grownCapacity - oldCount - 1;
            }
        }
        if (NT_SUCCESS(status))
        {
            resultMap = map + oldCount + 1;
            newMap = map;
            inPlace = TRUE;
        }
    }
    if (!NT_SUCCESS(status))
        goto relocation_failed;
    for (n = 0; freed[n].extLength; n++)
        ;
    node = (PUDF_COW_FREE)MyAllocatePool__(NonPagedPool,
                                           sizeof(UDF_COW_FREE) + n * sizeof(EXTENT_MAP));
    if (!node)
    {
        UDFMarkSpaceAsXXX(Vcb, 0, alloc.Mapping, AS_DISCARDED);
        MyFreePool__(alloc.Mapping);
        if (newMap && newMap != map)
            MyFreePool__(newMap);
        MyFreePool__(freed);
        return NULL;
    }
    RtlCopyMemory(node->Map, freed, (n + 1) * sizeof(EXTENT_MAP));
    node->Next = NULL;
    MyFreePool__(freed);
    MyFreePool__(alloc.Mapping);

    if (resultMap)
        RtlMoveMemory(map, resultMap, (resultCount + 1) * sizeof(EXTENT_MAP));

    /* Switch the mapping; the new generation makes the next file entry
     * flush rebuild its allocation descriptors. */
    if (fastIndex != MAXULONG)
        map[fastIndex].extLocation = fastLba;
    dloc->DataLoc.Mapping = newMap;
    if (newMap != map)
    {
        MyFreePool__(map);
    }
    node->Gen = InterlockedIncrement((PLONG)&dloc->CowDataGen);
    dloc->DataLoc.Modified = TRUE;
    dloc->AllocLoc.Modified = TRUE;
    if (Vcb->Cow)
        Vcb->Cow->DataBlocksMoved += need;
    return node;

relocation_failed:
    UDFMarkSpaceAsXXX(Vcb, 0, alloc.Mapping, AS_DISCARDED);
    MyFreePool__(alloc.Mapping);
    if (newMap && newMap != map)
        MyFreePool__(newMap);
    if (freed)
        MyFreePool__(freed);
    return NULL;
}

/* Queue the blocks a relocation replaced on the file until its entry is
 * written with the new mapping. */
VOID
UDFCowRelocateDone(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc, IN PUDF_COW_FREE Old)
{
    KIRQL irql;

    if (!Old)
        return;
    KeAcquireSpinLock(&Vcb->CowDataLock, &irql);
    Old->Next = Dloc->CowDataFrees;
    Dloc->CowDataFrees = Old;
    KeReleaseSpinLock(&Vcb->CowDataLock, irql);
}

VOID
UDFCowMarkDataFeDirty(IN PVCB Vcb, IN PFCB Fcb)
{
    KIRQL irql;

    KeAcquireSpinLock(&Vcb->CowDataLock, &irql);
    if (IsListEmpty(&Fcb->CowDirtyFcbLinks))
        InsertTailList(&Vcb->CowDirtyFcbList, &Fcb->CowDirtyFcbLinks);
    KeReleaseSpinLock(&Vcb->CowDataLock, irql);
}

VOID
UDFCowRemoveDirtyDataFe(IN PVCB Vcb, IN PFCB Fcb)
{
    KIRQL irql;

    if (!Fcb)
        return;
    KeAcquireSpinLock(&Vcb->CowDataLock, &irql);
    if (!IsListEmpty(&Fcb->CowDirtyFcbLinks))
    {
        RemoveEntryList(&Fcb->CowDirtyFcbLinks);
        InitializeListHead(&Fcb->CowDirtyFcbLinks);
    }
    KeReleaseSpinLock(&Vcb->CowDataLock, irql);
}

static VOID
CowRemoveDirtyFcb(PVCB Vcb, PUDF_DATALOC_INFO Dloc)
{
    UDFCowRemoveDirtyDataFe(Vcb, Dloc->CommonFcb);
}

static VOID
CowReleaseDataFrees(PVCB Vcb, PUDF_DATALOC_INFO Dloc, BOOLEAN All)
{
    PUDF_COW_FREE ready = NULL, keep = NULL, node, next;
    KIRQL irql;

    if (!Dloc->CowDataFrees)
        return;
    KeAcquireSpinLock(&Vcb->CowDataLock, &irql);
    for (node = Dloc->CowDataFrees; node; node = next)
    {
        next = node->Next;
        if (All || node->Gen - Dloc->CowDataGenBuilt <= 0)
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
    KeReleaseSpinLock(&Vcb->CowDataLock, irql);
    /* With copy-on-write on these wait two checkpoints in cow.c. */
    for (node = ready; node; node = next)
    {
        next = node->Next;
        UDFMarkSpaceAsXXX(Vcb, 0, node->Map, AS_DISCARDED);
        MyFreePool__(node);
    }
}

/* The file entry was written; release what its mapping no longer uses. */
VOID
UDFCowDataFeWritten(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    CowRemoveDirtyFcb(Vcb, Dloc);
    CowReleaseDataFrees(Vcb, Dloc, FALSE);
}

/* The in-memory file is going away. A modified entry has been written by
 * now (or the file was deleted), so nothing points to these blocks. */
VOID
UDFCowDataDlocGone(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    CowRemoveDirtyFcb(Vcb, Dloc);
    CowReleaseDataFrees(Vcb, Dloc, TRUE);
}
