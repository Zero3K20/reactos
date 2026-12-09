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

/* Metadata block reached through home address Lba, or LBA_OUT_OF_EXTENT.
 * RunEnd receives the home address just past the containing extent. */
static uint32
CowHomeToLbn(PUDF_COW Cow, uint32 Lba, uint32 *RunEnd, BOOLEAN *Mirror)
{
    PUDF_EXTENT_NODE node;
    uint32 blocks, home;

    for (node = UDFExtentTreeFirst(&Cow->MainMap[0]); node; node = UDFExtentTreeNext(node))
    {
        blocks = (node->Extent.extLength & UDF_EXTENT_LENGTH_MASK) >> Cow->SectorShift;
        home = node->Extent.extLocation;
        if (Lba >= home && Lba - home < blocks)
        {
            *RunEnd = home + blocks;
            *Mirror = FALSE;
            return (uint32)(node->LogicalOffset >> Cow->SectorShift) + (Lba - home);
        }
    }
    for (node = Cow->Duplicated ? UDFExtentTreeFirst(&Cow->MirrorMap[0]) : NULL;
         node;
         node = UDFExtentTreeNext(node))
    {
        blocks = (node->Extent.extLength & UDF_EXTENT_LENGTH_MASK) >> Cow->SectorShift;
        home = node->Extent.extLocation;
        if (Lba >= home && Lba - home < blocks)
        {
            *RunEnd = home + blocks;
            *Mirror = TRUE;
            return (uint32)(node->LogicalOffset >> Cow->SectorShift) + (Lba - home);
        }
    }
    return LBA_OUT_OF_EXTENT;
}

/* Physical address of metadata block Lbn in Region; Avail receives the
 * blocks left in that extent. */
static uint32
CowLbnToPhys(PUDF_COW Cow, BOOLEAN Mirror, uint8 Region, uint32 Lbn, uint32 *Avail)
{
    PUDF_EXTENT_TREE tree = (Mirror && Cow->Duplicated) ? Cow->MirrorMap : Cow->MainMap;
    PUDF_EXTENT_NODE node;
    uint64 logical = ((uint64)Lbn) << Cow->SectorShift;

    node = UDFExtentTreeFind(&tree[Region], logical);
    if (!node)
    {
        *Avail = 0;
        return LBA_OUT_OF_EXTENT;
    }
    *Avail = ((node->Extent.extLength & UDF_EXTENT_LENGTH_MASK) -
              (uint32)(logical - node->LogicalOffset)) >> Cow->SectorShift;
    return node->Extent.extLocation + (uint32)((logical - node->LogicalOffset) >> Cow->SectorShift);
}

static BOOLEAN
CowInRuns(PUDF_COW Cow, uint32 Lba)
{
    PUDF_EXTENT_NODE node;
    uint32 region, blocks;

    for (region = 0; region < 2; region++)
    {
        for (node = UDFExtentTreeFirst(&Cow->MainMap[region]); node;
             node = UDFExtentTreeNext(node))
        {
            blocks = (node->Extent.extLength & UDF_EXTENT_LENGTH_MASK) >> Cow->SectorShift;
            if (Lba >= node->Extent.extLocation && Lba - node->Extent.extLocation < blocks)
                return TRUE;
        }
        if (Cow->Duplicated)
        {
            for (node = UDFExtentTreeFirst(&Cow->MirrorMap[region]); node;
                 node = UDFExtentTreeNext(node))
            {
                blocks = (node->Extent.extLength & UDF_EXTENT_LENGTH_MASK) >> Cow->SectorShift;
                if (Lba >= node->Extent.extLocation && Lba - node->Extent.extLocation < blocks)
                    return TRUE;
            }
        }
    }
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

/* Rewrite a Metadata (Mirror) File entry so its allocation descriptors
 * point to Region. One sector: this is the commit. */
static NTSTATUS
CowWriteFe(PIRP_CONTEXT IrpContext,
           PVCB Vcb,
           PUDF_FILE_INFO FileInfo,
           PUDF_EXTENT_TREE Map,
           uint32 Count)
{
    PUDF_DATALOC_INFO dloc = FileInfo->Dloc;
    PUDF_EXTENT_NODE Node;
    uint32 feLen = dloc->FileEntryLen, lba = UDFFeExtentAt(&dloc->FELoc, 0)->extLocation;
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
    for (i = 0, Node = UDFExtentTreeFirst(Map); i < Count && Node;
         i++, Node = UDFExtentTreeNext(Node), ad += adSize)
    {
        uint32 blocks = (Node->Extent.extLength & UDF_EXTENT_LENGTH_MASK) >> Vcb->SectorShift;
        uint32 physLba = UDFPhysLbaToPart(Vcb, physRef, Node->Extent.extLocation);
        if (allocMode == ICB_FLAG_AD_SHORT)
        {
            PSHORT_AD s = (PSHORT_AD)ad;
            s->extLength = blocks << Vcb->SectorShift;
            s->extPosition = physLba;
        }
        else
        {
            PLONG_AD l = (PLONG_AD)ad;
            l->extLength = blocks << Vcb->SectorShift;
            l->extLocation.logicalBlockNum = physLba;
            l->extLocation.partitionReferenceNum = (uint16)physRef;
        }
    }
    if (i != Count || Node)
    {
        MyFreePool__(sector);
        return STATUS_FILE_CORRUPT_ERROR;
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
    status = CowWriteFe(IrpContext,
                        Vcb,
                        Vcb->MetadataFileInfo,
                        &Cow->MainMap[Region],
                        Cow->MainMap[Region].Count);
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
                                          &Cow->MirrorMap[Region],
                                          Cow->MirrorMap[Region].Count)
                             : CowWriteFe(IrpContext,
                                          Vcb,
                                          Vcb->MetadataMirrorFileInfo,
                                          &Cow->MainMap[Region],
                                          Cow->MainMap[Region].Count);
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
    uint32 lba, count, i, n, lbn, unit, offset, runEnd, end, dummy;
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
        for (i = 0; i < count && !touches; i++)
            touches = CowHomeToLbn(cow, lba + i, &runEnd, &mirror) != LBA_OUT_OF_EXTENT;
    }
    if (!touches)
    {
        CowUnlock(Vcb);
        return FALSE;
    }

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
            status = CowRaw(IrpContext, Vcb, lba + i, n, p, IsWrite);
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
NTSTATUS
UDFCowDeferFree(IN PVCB Vcb, IN PEXTENT_MAP Map)
{
    PUDF_COW cow = Vcb->Cow;
    PUDF_COW_FREE node;
    NTSTATUS status;

    if (!cow || cow->ApplyThread == PsGetCurrentThread())
        return STATUS_NOT_SUPPORTED;
    if (!(Map[0].extLength & UDF_EXTENT_LENGTH_MASK))
        return STATUS_SUCCESS;
    node = (PUDF_COW_FREE)MyAllocatePool__(NonPagedPool, sizeof(UDF_COW_FREE));
    if (!node)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(node, sizeof(*node));
    status = UDFExtentTreeFromMapping(Map, &node->Map);
    if (!NT_SUCCESS(status))
    {
        MyFreePool__(node);
        return status;
    }
    node->Next = cow->Pending;
    cow->Pending = node;
    return STATUS_SUCCESS;
}

NTSTATUS
UDFCowDeferFreeTree(IN PVCB Vcb, IN PUDF_EXTENT_TREE Tree, IN ULONG FirstIndex)
{
    PUDF_COW cow = Vcb->Cow;
    PUDF_COW_FREE node;
    PUDF_EXTENT_NODE source;
    uint64 logicalOffset = 0;
    ULONG index = 0;
    NTSTATUS status = STATUS_SUCCESS;

    if (!cow || !Tree || cow->ApplyThread == PsGetCurrentThread())
        return STATUS_NOT_SUPPORTED;
    if (FirstIndex >= Tree->Count)
        return STATUS_SUCCESS;
    node = (PUDF_COW_FREE)MyAllocatePool__(NonPagedPool, sizeof(UDF_COW_FREE));
    if (!node)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(node, sizeof(*node));
    UDFExtentTreeInitialize(&node->Map);
    for (source = UDFExtentTreeFirst(Tree); source; source = UDFExtentTreeNext(source), index++)
    {
        PUDF_EXTENT_NODE copy;
        if (index < FirstIndex)
            continue;
        copy = UDFExtentTreeAllocateNode();
        if (!copy)
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        copy->LogicalOffset = logicalOffset;
        copy->Extent = source->Extent;
        if (!UDFExtentTreeInsert(&node->Map, copy))
        {
            UDFExtentTreeFreeNode(copy);
            status = STATUS_DATA_ERROR;
            break;
        }
        logicalOffset += copy->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
    }
    if (!NT_SUCCESS(status))
    {
        UDFExtentTreeDestroy(&node->Map);
        MyFreePool__(node);
        return status;
    }
    if (!node->Map.Count)
    {
        MyFreePool__(node);
        return STATUS_SUCCESS;
    }
    node->Next = cow->Pending;
    cow->Pending = node;
    return STATUS_SUCCESS;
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
    uint32 count = 0, lba, len;
    NTSTATUS status;
    IO_STATUS_BLOCK iosb;

    if (Cow->TrimUnsupported || !List)
        return;
    request = (PUDF_COW_TRIM)MyAllocatePool__(NonPagedPool, sizeof(UDF_COW_TRIM));
    if (!request)
        return;
    for (node = List; node; node = node->Next)
    {
        PUDF_EXTENT_NODE extent;
        for (extent = UDFExtentTreeFirst(&node->Map); extent; extent = UDFExtentTreeNext(extent))
        {
            if ((extent->Extent.extLength >> 30) == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                continue;
            lba = extent->Extent.extLocation;
            len = (extent->Extent.extLength & UDF_EXTENT_LENGTH_MASK) >> Vcb->SectorShift;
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
        UDFExtentTreeDestroy(&List->Map);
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
    if (Cow)
        CowTrim(Vcb, Cow, List);
    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    if (Cow)
        Cow->ApplyThread = PsGetCurrentThread();
    for (node = List; node; node = node->Next)
        UDFMarkExtentTreeSpaceNoProtect(Vcb, &node->Map, AS_DISCARDED);
    if (Cow)
        Cow->ApplyThread = NULL;
    UDFReleaseResource(&(Vcb->BitMapResource1));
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
CowPrepareAlt(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_COW Cow);

/* Write all changed units to the other region and switch to it. */
static NTSTATUS
CowCheckpointLocked(PIRP_CONTEXT IrpContext, PVCB Vcb, PUDF_COW Cow)
{
    uint8 target = Cow->Region ^ 1;
    int8 *scratch;
    uint32 u;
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
    scratch = (int8 *)MyAllocatePool__(NonPagedPool, Cow->UnitBytes);
    if (!scratch)
        return STATUS_INSUFFICIENT_RESOURCES;
    for (u = 0; u < Cow->Units && NT_SUCCESS(status); u++)
    {
        int8 *image = Cow->Buffer[u];
        if (!image && !CowStale(Cow, u))
            continue;
        if (!image)
        {
            status = CowLoadUnit(IrpContext, Vcb, Cow, u, scratch);
            image = scratch;
        }
        if (NT_SUCCESS(status))
            status = CowStoreUnit(IrpContext, Vcb, Cow, u, target, image);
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
    PUDF_COW cow = Vcb->Cow;
    PUDF_COW_FREE ready;
    NTSTATUS status;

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

    if (!Vcb->Cow)
        return STATUS_SUCCESS;
    KeEnterCriticalRegion();
    if (!ExIsResourceAcquiredSharedLite(&Vcb->VcbResource))
    {
        ExAcquireResourceExclusiveLite(&Vcb->VcbResource, TRUE);
        held = TRUE;
    }
    status = UDFCowCheckpoint(IrpContext, Vcb, FALSE);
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
    for (u = 0; u < 2; u++)
    {
        UDFExtentTreeDestroy(&Cow->MainMap[u]);
        UDFExtentTreeDestroy(&Cow->MirrorMap[u]);
    }
    for (u = 0; u < Cow->AltMapCount; u++)
        UDFExtentTreeDestroy(&Cow->AltMaps[u]);
    CowFreeList(Cow->Pending);
    CowFreeList(Cow->Waiting);
    MyFreePool__(Cow);
}

/* Build the extent list of a Metadata (Mirror) File; FALSE if this layout
 * cannot be committed with one FE sector. */
static BOOLEAN
CowBuildRuns(PVCB Vcb, PUDF_FILE_INFO FileInfo, PUDF_COW_RUN Runs, uint32 *Count)
{
    PUDF_EXTENT_NODE Node;
    uint16 allocMode = ((PFILE_ENTRY)FileInfo->Dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK;
    uint32 adSize, i, lbn = 0;

    if (!UDFDataExtentHasMapping(&FileInfo->Dloc->DataLoc) ||
        !UDFFeExtentHasMapping(&FileInfo->Dloc->FELoc) ||
        (allocMode != ICB_FLAG_AD_SHORT && allocMode != ICB_FLAG_AD_LONG))
        return FALSE;
    adSize = allocMode == ICB_FLAG_AD_SHORT ? sizeof(SHORT_AD) : sizeof(LONG_AD);
    for (i = 0, Node = UDFExtentTreeFirst(&FileInfo->Dloc->DataLoc.Mapping);
         Node;
         i++, Node = UDFExtentTreeNext(Node))
    {
        uint32 bytes = Node->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
        if (i == UDF_COW_MAX_RUNS ||
            (Node->Extent.extLength >> 30) != EXTENT_RECORDED_ALLOCATED ||
            (bytes & (Vcb->SectorSize - 1)) || !Node->Extent.extLocation)
            return FALSE;
        Runs[i].Lbn = lbn;
        Runs[i].Blocks = bytes >> Vcb->SectorShift;
        Runs[i].Lba[0] = Node->Extent.extLocation;
        Runs[i].Lba[1] = 0;
        lbn += Runs[i].Blocks;
    }
    *Count = i;
    return i && FileInfo->Dloc->FileEntryLen + i * adSize <= Vcb->SectorSize;
}

static NTSTATUS
CowTreeFromRuns(PVCB Vcb,
                PUDF_COW_RUN Runs,
                uint32 Count,
                uint32 Region,
                PUDF_EXTENT_TREE Tree)
{
    uint32 i;

    UDFExtentTreeInitialize(Tree);
    for (i = 0; i < Count; i++)
    {
        PUDF_EXTENT_NODE Node = UDFExtentTreeAllocateNode();
        if (!Node)
        {
            UDFExtentTreeDestroy(Tree);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        Node->LogicalOffset = ((uint64)Runs[i].Lbn) << Vcb->SectorShift;
        Node->Extent.extLocation = Runs[i].Lba[Region];
        Node->Extent.extLength = Runs[i].Blocks << Vcb->SectorShift;
        if (!UDFExtentTreeInsert(Tree, Node))
        {
            UDFExtentTreeFreeNode(Node);
            UDFExtentTreeDestroy(Tree);
            return STATUS_DATA_ERROR;
        }
    }
    return STATUS_SUCCESS;
}

static BOOLEAN
CowTreesToRuns(PUDF_COW Cow,
               PUDF_EXTENT_TREE Maps,
               PUDF_COW_RUN Runs,
               uint32 *Count)
{
    PUDF_EXTENT_NODE A = UDFExtentTreeFirst(&Maps[0]);
    PUDF_EXTENT_NODE B = UDFExtentTreeFirst(&Maps[1]);
    uint32 i = 0;

    while (A && B && i < UDF_COW_MAX_RUNS)
    {
        uint32 bytes = A->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
        if (A->LogicalOffset != B->LogicalOffset ||
            bytes != (B->Extent.extLength & UDF_EXTENT_LENGTH_MASK) ||
            (A->LogicalOffset & ((1u << Cow->SectorShift) - 1)) ||
            (bytes & ((1u << Cow->SectorShift) - 1)))
            return FALSE;
        Runs[i].Lbn = (uint32)(A->LogicalOffset >> Cow->SectorShift);
        Runs[i].Blocks = bytes >> Cow->SectorShift;
        Runs[i].Lba[0] = A->Extent.extLocation;
        Runs[i].Lba[1] = B->Extent.extLocation;
        i++;
        A = UDFExtentTreeNext(A);
        B = UDFExtentTreeNext(B);
    }
    if (A || B || i != Maps[0].Count || i != Maps[1].Count)
        return FALSE;
    *Count = i;
    return i != 0;
}

static NTSTATUS
CowBuildMapPair(PVCB Vcb,
                PUDF_COW_RUN Runs,
                uint32 Count,
                PUDF_EXTENT_TREE Maps)
{
    NTSTATUS Status;

    UDFExtentTreeInitialize(&Maps[0]);
    UDFExtentTreeInitialize(&Maps[1]);
    Status = CowTreeFromRuns(Vcb, Runs, Count, 0, &Maps[0]);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = CowTreeFromRuns(Vcb, Runs, Count, 1, &Maps[1]);
    if (!NT_SUCCESS(Status))
        UDFExtentTreeDestroy(&Maps[0]);
    return Status;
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

    status = UDFOpenIntegrityForWrite(IrpContext, Vcb, FALSE);
    if (!NT_SUCCESS(status))
        return status;
    if (Cow->BitmapUsable)
    {
        sector = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
        if (!sector)
            return STATUS_INSUFFICIENT_RESOURCES;
        {
            PUDF_EXTENT_TREE maps[2] = { Cow->MainMap, Cow->Duplicated ? Cow->MirrorMap : NULL };
            uint32 m;
            for (m = 0; m < RTL_NUMBER_OF(maps) && NT_SUCCESS(status); m++)
            {
                PUDF_EXTENT_NODE node;
                if (!maps[m])
                    continue;
                for (node = UDFExtentTreeFirst(&maps[m][1]); node && NT_SUCCESS(status);
                     node = UDFExtentTreeNext(node))
                {
                    PUDF_EXTENT_NODE home =
                        UDFExtentTreeFind(&maps[m][0], node->LogicalOffset);
                    uint32 lbn = (uint32)(node->LogicalOffset >> Cow->SectorShift);
                    uint32 blocks =
                        (node->Extent.extLength & UDF_EXTENT_LENGTH_MASK) >> Cow->SectorShift;
                    if (!home)
                    {
                        status = STATUS_FILE_CORRUPT_ERROR;
                        break;
                    }
                    if (lbn < Cow->Limit && node->Extent.extLocation != home->Extent.extLocation)
                        status = CowMarkOnDisk(IrpContext,
                                               Vcb,
                                               node->Extent.extLocation,
                                               blocks,
                                               sector);
                }
            }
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
    UDF_COW_RUN mainRunsArray[UDF_COW_MAX_RUNS], mirror[UDF_COW_MAX_RUNS];
    uint32 mainRuns = 0, mirrorRuns = 0;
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
    for (i = 0; i < 2; i++)
    {
        UDFExtentTreeInitialize(&cow->MainMap[i]);
        UDFExtentTreeInitialize(&cow->MirrorMap[i]);
    }
    cow->Duplicated = (Vcb->MetadataFlags & UDF_METADATA_DUPLICATED) != 0;
    cow->SectorShift = Vcb->SectorShift;
    if (!CowBuildRuns(Vcb, Vcb->MetadataFileInfo, mainRunsArray, &mainRuns) ||
        (cow->Duplicated
             ? !CowBuildRuns(Vcb, Vcb->MetadataMirrorFileInfo, mirror, &mirrorRuns)
             : Vcb->MetadataMirrorFileInfo->Dloc->FileEntryLen + mainRuns * sizeof(LONG_AD) >
                   Vcb->SectorSize))
        goto fail;
    cow->MetadataBlocks = Vcb->MetadataBitCount;
    if (mainRunsArray[mainRuns - 1].Lbn + mainRunsArray[mainRuns - 1].Blocks <
        cow->MetadataBlocks)
        goto fail;
    cow->UnitBlocks = UDF_COW_UNIT_BLOCKS;
    cow->UnitBytes = UDF_COW_UNIT_BLOCKS << Vcb->SectorShift;

    /* Cover the blocks in use plus headroom, not the whole area. */
    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    cow->Limit = CowPickLimit(Vcb, cow, MinLimit);
    UDFReleaseResource(&(Vcb->BitMapResource1));
    if (!CowSplitRuns(mainRunsArray, &mainRuns, cow->Limit) ||
        (cow->Duplicated && !CowSplitRuns(mirror, &mirrorRuns, cow->Limit)))
        goto fail;
    adSize = (((PFILE_ENTRY)Vcb->MetadataFileInfo->Dloc->FileEntry)->icbTag.flags &
              ICB_FLAG_ALLOC_MASK) == ICB_FLAG_AD_SHORT
                 ? sizeof(SHORT_AD)
                 : sizeof(LONG_AD);
    if (Vcb->MetadataFileInfo->Dloc->FileEntryLen + mainRuns * adSize > Vcb->SectorSize ||
        Vcb->MetadataMirrorFileInfo->Dloc->FileEntryLen +
                (cow->Duplicated ? mirrorRuns : mainRuns) * sizeof(LONG_AD) >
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
    for (i = 0; i < mainRuns + (cow->Duplicated ? mirrorRuns : 0); i++)
    {
        PUDF_COW_RUN run = i < mainRuns ? &mainRunsArray[i] : &mirror[i - mainRuns];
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

    status = CowBuildMapPair(Vcb, mainRunsArray, mainRuns, cow->MainMap);
    if (!NT_SUCCESS(status))
        goto fail;
    if (cow->Duplicated)
        status = CowBuildMapPair(Vcb, mirror, mirrorRuns, cow->MirrorMap);
    else
    {
        UDFExtentTreeDestroy(&cow->MirrorMap[0]);
        UDFExtentTreeDestroy(&cow->MirrorMap[1]);
        status = STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(status))
        goto fail;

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
              (ULONG)cow->MainMap[0].Count,
              (ULONG)cow->MirrorMap[0].Count));
    return STATUS_SUCCESS;

fail:
    for (i = 0; i < cow->AltMapCount; i++)
        UDFMarkExtentTreeSpace(Vcb, &cow->AltMaps[i], AS_DISCARDED);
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
    UDF_COW_RUN mainRunsArray[UDF_COW_MAX_RUNS], mirror[UDF_COW_MAX_RUNS];
    UDF_EXTENT_TREE maps[2 * UDF_COW_MAX_RUNS];
    UDF_EXTENT_TREE newMain[2], newMirror[2];
    uint32 mainRuns = 0, mirrorRuns = 0, limit, i, mapCount = 0, adSize, added = 0;
    int8 *sector = NULL;
    BOOLEAN ok = FALSE;
    NTSTATUS status;

    for (i = 0; i < RTL_NUMBER_OF(maps); i++)
        UDFExtentTreeInitialize(&maps[i]);
    for (i = 0; i < 2; i++)
    {
        UDFExtentTreeInitialize(&newMain[i]);
        UDFExtentTreeInitialize(&newMirror[i]);
    }

    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    limit = CowPickLimit(Vcb, Cow, Want);
    UDFReleaseResource(&(Vcb->BitMapResource1));
    if (limit <= Cow->Limit)
        goto done;

    CowLock(Vcb, FALSE);
    ok = CowTreesToRuns(Cow, Cow->MainMap, mainRunsArray, &mainRuns) &&
         (!Cow->Duplicated || CowTreesToRuns(Cow, Cow->MirrorMap, mirror, &mirrorRuns));
    CowUnlock(Vcb);
    if (!ok)
    {
        ok = FALSE;
        goto done;
    }
    ok = FALSE;

    if (!CowSplitRuns(mainRunsArray, &mainRuns, limit) ||
        (Cow->Duplicated && !CowSplitRuns(mirror, &mirrorRuns, limit)) ||
        Cow->AltMapCount + mainRuns + mirrorRuns > 2 * UDF_COW_MAX_RUNS)
        goto done;
    adSize = (((PFILE_ENTRY)Vcb->MetadataFileInfo->Dloc->FileEntry)->icbTag.flags &
              ICB_FLAG_ALLOC_MASK) == ICB_FLAG_AD_SHORT
                 ? sizeof(SHORT_AD)
                 : sizeof(LONG_AD);
    if (Vcb->MetadataFileInfo->Dloc->FileEntryLen + mainRuns * adSize > Vcb->SectorSize ||
        Vcb->MetadataMirrorFileInfo->Dloc->FileEntryLen +
                (Cow->Duplicated ? mirrorRuns : mainRuns) * sizeof(LONG_AD) >
            Vcb->SectorSize)
        goto done;
    sector = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
    if (!sector)
        goto done;

    for (i = 0; i < mainRuns + (Cow->Duplicated ? mirrorRuns : 0); i++)
    {
        PUDF_COW_RUN run = i < mainRuns ? &mainRunsArray[i] : &mirror[i - mainRuns];
        uint32 align = Vcb->MetadataAlignUnit ? Vcb->MetadataAlignUnit : 1;
        if (run->Lbn < Cow->Limit || run->Lbn >= limit)
            continue;
        status = UDFAllocAlignedRun(IrpContext, Vcb, run->Blocks, align, &run->Lba[1], &maps[mapCount]);
        if (!NT_SUCCESS(status))
            goto done;
        mapCount++;
        added += run->Blocks;
        if (Cow->AltOnDisk && Cow->BitmapUsable &&
            !NT_SUCCESS(CowMarkOnDisk(IrpContext, Vcb, run->Lba[1], run->Blocks, sector)))
            goto done;
    }

    status = CowBuildMapPair(Vcb, mainRunsArray, mainRuns, newMain);
    if (!NT_SUCCESS(status))
        goto done;
    if (Cow->Duplicated)
    {
        status = CowBuildMapPair(Vcb, mirror, mirrorRuns, newMirror);
        if (!NT_SUCCESS(status))
            goto done;
    }

    UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
    CowLock(Vcb, TRUE);
    for (i = 0; i < 2; i++)
    {
        UDFExtentTreeDestroy(&Cow->MainMap[i]);
        Cow->MainMap[i] = newMain[i];
        UDFExtentTreeInitialize(&newMain[i]);
        UDFExtentTreeDestroy(&Cow->MirrorMap[i]);
        Cow->MirrorMap[i] = newMirror[i];
        UDFExtentTreeInitialize(&newMirror[i]);
    }
    for (i = 0; i < mapCount; i++)
    {
        Cow->AltMaps[Cow->AltMapCount++] = maps[i];
        UDFExtentTreeInitialize(&maps[i]);
    }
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
        UDFMarkExtentTreeSpace(Vcb, &maps[i], AS_DISCARDED);
        UDFExtentTreeDestroy(&maps[i]);
    }
    for (i = 0; i < 2; i++)
    {
        UDFExtentTreeDestroy(&newMain[i]);
        UDFExtentTreeDestroy(&newMirror[i]);
    }
    if (sector)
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
        UDFMarkExtentTreeSpace(Vcb, &cow->AltMaps[i], AS_DISCARDED);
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

/* Rebuild Old so the recorded blocks of [First, First + Count) come from
 * New, in order. Freed receives the old blocks that were replaced. */
static NTSTATUS
CowTreeAppend(PUDF_EXTENT_TREE Tree, uint64 *LogicalOffset, uint32 Lba, uint32 Length)
{
    PUDF_EXTENT_NODE Node;

    if (!Length)
        return STATUS_SUCCESS;
    Node = UDFExtentTreeAllocateNode();
    if (!Node)
        return STATUS_INSUFFICIENT_RESOURCES;
    Node->LogicalOffset = *LogicalOffset;
    Node->Extent.extLocation = Lba;
    Node->Extent.extLength = Length;
    if (!UDFExtentTreeInsert(Tree, Node))
    {
        UDFExtentTreeFreeNode(Node);
        return STATUS_DATA_ERROR;
    }
    *LogicalOffset += Length & UDF_EXTENT_LENGTH_MASK;
    return STATUS_SUCCESS;
}

static NTSTATUS
CowBuildRelocatedMap(PUDF_EXTENT_TREE Old,
                     uint32 First,
                     uint32 Count,
                     PUDF_EXTENT_TREE New,
                     uint32 BSh,
                     PUDF_EXTENT_TREE Result,
                     PUDF_EXTENT_TREE Freed)
{
    PUDF_EXTENT_NODE oldNode, newNode;
    uint32 nrUsed = 0, pos = 0, end = First + Count;
    uint64 resultOffset = 0, freedOffset = 0;
    NTSTATUS status;

    UDFExtentTreeInitialize(Result);
    UDFExtentTreeInitialize(Freed);
    newNode = UDFExtentTreeFirst(New);
    for (oldNode = UDFExtentTreeFirst(Old); oldNode; oldNode = UDFExtentTreeNext(oldNode))
    {
        uint32 bytes = oldNode->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
        uint32 flags = oldNode->Extent.extLength & ~UDF_EXTENT_LENGTH_MASK;
        uint32 blocks = (bytes + (1 << BSh) - 1) >> BSh;
        uint32 s = pos, e = pos + blocks, a, b, left;

        pos = e;
        if (e <= First || s >= end || flags != (EXTENT_RECORDED_ALLOCATED << 30))
        {
            status = CowTreeAppend(Result,
                                   &resultOffset,
                                   oldNode->Extent.extLocation,
                                   oldNode->Extent.extLength);
            if (!NT_SUCCESS(status))
                goto fail;
            continue;
        }
        a = max(s, First);
        b = min(e, end);
        if (a > s)
        {
            status = CowTreeAppend(Result,
                                   &resultOffset,
                                   oldNode->Extent.extLocation,
                                   ((a - s) << BSh) | flags);
            if (!NT_SUCCESS(status))
                goto fail;
        }
        status = CowTreeAppend(Freed,
                               &freedOffset,
                               oldNode->Extent.extLocation + (a - s),
                               (b - a) << BSh);
        if (!NT_SUCCESS(status))
            goto fail;

        left = min(bytes, (b - s) << BSh) - ((a - s) << BSh);
        while (left)
        {
            if (!newNode)
            {
                status = STATUS_DATA_ERROR;
                goto fail;
            }
            uint32 newBlocks =
                (newNode->Extent.extLength & UDF_EXTENT_LENGTH_MASK) >> BSh;
            if (nrUsed >= newBlocks)
            {
                status = STATUS_DATA_ERROR;
                goto fail;
            }
            uint32 have = newBlocks - nrUsed;
            uint32 take = min(have << BSh, left);
            uint32 used = (take + (1 << BSh) - 1) >> BSh;
            status = CowTreeAppend(Result,
                                   &resultOffset,
                                   newNode->Extent.extLocation + nrUsed,
                                   take);
            if (!NT_SUCCESS(status))
                goto fail;
            nrUsed += used;
            left -= take;
            if (nrUsed == newBlocks)
            {
                nrUsed = 0;
                newNode = UDFExtentTreeNext(newNode);
            }
        }
        if (b < e)
        {
            status = CowTreeAppend(Result,
                                   &resultOffset,
                                   oldNode->Extent.extLocation + (b - s),
                                   (bytes - ((b - s) << BSh)) | flags);
            if (!NT_SUCCESS(status))
                goto fail;
        }
    }
    return STATUS_SUCCESS;

fail:
    UDFExtentTreeDestroy(Result);
    UDFExtentTreeDestroy(Freed);
    return status;
}

static BOOLEAN
CowDataEligible(PVCB Vcb, PFCB Fcb)
{
    PUDF_FILE_INFO fi = Fcb->FileInfo;
    PUDF_DATALOC_INFO dloc;

    if (!Vcb->Cow || !fi || !(dloc = fi->Dloc) ||
        !UDFDataExtentHasMapping(&dloc->DataLoc) || dloc->DataLoc.Offset ||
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
 * UDFCowRelocateDone after the write, or NULL when nothing moved. The
 * status output distinguishes that no-op from a relocation failure.
 */
PUDF_COW_FREE
UDFCowRelocateData(IN PIRP_CONTEXT IrpContext,
                   IN PVCB Vcb,
                   IN PFCB Fcb,
                   IN LONGLONG Offset,
                   IN ULONG Length,
                   OUT PNTSTATUS RelocationStatus)
{
    PUDF_DATALOC_INFO dloc;
    PUDF_EXTENT_NODE mapNode;
    UDF_EXTENT_TREE allocTree, newTree, freedTree;
    PUDF_COW_FREE node;
    uint32 first, count, need = 0, pos = 0, ref, BSh = Vcb->SectorShift;
    NTSTATUS status;

    *RelocationStatus = STATUS_SUCCESS;
    if (!Length || (Offset & (Vcb->SectorSize - 1)) || !CowDataEligible(Vcb, Fcb))
        return NULL;
    dloc = Fcb->FileInfo->Dloc;
    first = (uint32)(Offset >> BSh);
    count = (Length + Vcb->SectorSize - 1) >> BSh;
    UDFExtentTreeInitialize(&allocTree);
    UDFExtentTreeInitialize(&newTree);
    UDFExtentTreeInitialize(&freedTree);

    /* How much recorded data the range covers; data kept inside the
     * metadata area (old layouts) is left alone. */
    for (mapNode = UDFExtentTreeFirst(&dloc->DataLoc.Mapping);
         mapNode;
         mapNode = UDFExtentTreeNext(mapNode))
    {
        uint32 bytes = mapNode->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
        uint32 blocks = (bytes + Vcb->SectorSize - 1) >> BSh;
        uint32 s = pos, e = pos + blocks;
        pos = e;
        if (e <= first || s >= first + count ||
            (mapNode->Extent.extLength >> 30) != EXTENT_RECORDED_ALLOCATED)
            continue;
        if (!mapNode->Extent.extLocation ||
            CowInRuns(Vcb->Cow, mapNode->Extent.extLocation) ||
            CowInRuns(Vcb->Cow, mapNode->Extent.extLocation + blocks - 1))
        {
            *RelocationStatus = STATUS_DATA_ERROR;
            return NULL;
        }
        need += min(e, first + count) - max(s, first);
    }
    if (!need)
        return NULL;

    ref = Vcb->MetadataPhysRef;
    status = UDFAllocFreeExtentTree(IrpContext,
                                    Vcb,
                                    ((int64)need) << BSh,
                                    UDFPartStart(Vcb, ref),
                                    UDFPartEnd(Vcb, ref),
                                    &allocTree,
                                    dloc->DataLoc.Flags);
    if (!NT_SUCCESS(status) || !allocTree.Count)
    {
        *RelocationStatus = NT_SUCCESS(status) ? STATUS_DISK_FULL : status;
        return NULL;
    }
    status = CowBuildRelocatedMap(&dloc->DataLoc.Mapping,
                                  first,
                                  count,
                                  &allocTree,
                                  BSh,
                                  &newTree,
                                  &freedTree);
    if (!NT_SUCCESS(status))
    {
        UDFMarkExtentTreeSpace(Vcb, &allocTree, AS_DISCARDED);
        UDFExtentTreeDestroy(&allocTree);
        *RelocationStatus = status;
        return NULL;
    }
    node = (PUDF_COW_FREE)MyAllocatePool__(NonPagedPool, sizeof(UDF_COW_FREE));
    if (!node)
    {
        UDFMarkExtentTreeSpace(Vcb, &allocTree, AS_DISCARDED);
        UDFExtentTreeDestroy(&allocTree);
        UDFExtentTreeDestroy(&newTree);
        UDFExtentTreeDestroy(&freedTree);
        *RelocationStatus = STATUS_INSUFFICIENT_RESOURCES;
        return NULL;
    }
    RtlZeroMemory(node, sizeof(*node));
    node->Map = freedTree;
    UDFExtentTreeInitialize(&freedTree);
    node->Next = NULL;

    /* Switch the mapping; the new generation makes the next file entry
     * flush rebuild its allocation descriptors. */
    UDFExtentTreeDestroy(&dloc->DataLoc.Mapping);
    dloc->DataLoc.Mapping = newTree;
    UDFExtentTreeInitialize(&newTree);
    UDFExtentTreeDestroy(&allocTree);
    UDFPackDataExtent(Vcb, &dloc->DataLoc);
    node->Gen = InterlockedIncrement((PLONG)&dloc->CowDataGen);
    dloc->DataLoc.Modified = TRUE;
    dloc->AllocLoc.Modified = TRUE;
    if (Vcb->Cow)
        Vcb->Cow->DataBlocksMoved += need;
    return node;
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
        UDFMarkExtentTreeSpace(Vcb, &node->Map, AS_DISCARDED);
        UDFExtentTreeDestroy(&node->Map);
        MyFreePool__(node);
    }
}

/* The file entry was written; release what its mapping no longer uses. */
VOID
UDFCowDataFeWritten(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    CowReleaseDataFrees(Vcb, Dloc, FALSE);
}

/* The in-memory file is going away. A modified entry has been written by
 * now (or the file was deleted), so nothing points to these blocks. */
VOID
UDFCowDataDlocGone(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    CowReleaseDataFrees(Vcb, Dloc, TRUE);
}
