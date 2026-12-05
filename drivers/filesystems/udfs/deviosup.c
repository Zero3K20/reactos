////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*************************************************************************
*
* File: deviosup.cpp
*
* Module: UDF File System Driver (Kernel mode execution only)
*
* Description:
*   Non-cached I/O support.  Builds arrays of disk runs from extent
*   mappings and dispatches them to the lower driver, reusing the
*   original IRP where possible to avoid bounce-buffer overhead.
*
*************************************************************************/

#include "udffs.h"

#define BugCheckFileId (UDFS_BUG_CHECK_DEVIOSUP)

// -----------------------------------------------------------------------
//  Sector arithmetic helpers (match the reference driver style)
// -----------------------------------------------------------------------

#define UdfSectorAlign(V, L) (((LONGLONG)(L) + ((V)->SectorSize - 1)) & ~((LONGLONG)(V)->SectorSize - 1))
#define UdfSectorTruncate(V, L) ((L) & ~((V)->SectorSize - 1))
#define UdfLlSectorTruncate(V, L) (((LONGLONG)(L)) & ~(((LONGLONG)(V)->SectorSize) - 1))
#define UdfSectorOffset(V, L) ((ULONG)((L) & ((V)->SectorSize - 1)))
#define UdfSectorSize(V) ((V)->SectorSize)

// -----------------------------------------------------------------------
//  Forward declarations
// -----------------------------------------------------------------------

/* Request-local resume point for the existing indexed UDF extent walker.
 * Like FastFAT's run lookup, sequential I/O should not rescan earlier runs.
 * The caller holds the mapping stable; never publish this hint in the FCB. */
typedef struct _UDF_RUN_LOOKUP_HINT
{
    PEXTENT_MAP Mapping;
    ULONG Index;
    ULONG FirstBlock;
} UDF_RUN_LOOKUP_HINT, *PUDF_RUN_LOOKUP_HINT;

static BOOLEAN
UDFLookupAllocation(_In_ PIRP_CONTEXT IrpContext,
                    _In_ PFCB Fcb,
                    _In_ LONGLONG FileOffset,
                    _In_ ULONG MaximumByteCount,
                    _Out_ PLONGLONG DiskOffset,
                    _Out_ PULONG ByteCount,
                    _Inout_opt_ PUDF_RUN_LOOKUP_HINT Hint);

static BOOLEAN
UDFPrepareBuffers(_In_ PIRP_CONTEXT IrpContext,
                  _In_ PIRP Irp,
                  _In_ PFCB Fcb,
                  _In_opt_ PVOID UserBuffer,
                  _In_ ULONG UserBufferOffset,
                  _In_ LONGLONG StartingOffset,
                  _In_ ULONG ByteCount,
                  _In_opt_ PIO_RUN FirstLookup,
                  _Inout_ PIO_RUN IoRuns,
                  _In_ ULONG RunCapacity,
                  _Out_ PULONG RunCount,
                  _Out_ PULONG ThisByteCount,
                  _Out_ PBOOLEAN SparseRuns,
                  _Inout_opt_ PUDF_RUN_LOOKUP_HINT Hint);

static VOID
UDFSingleAsync(_In_ PIRP_CONTEXT IrpContext, _In_ LONGLONG ByteOffset, _In_ ULONG ByteCount);

static VOID
UDFMultipleAsync(_In_ PIRP_CONTEXT IrpContext, _In_ ULONG RunCount, _In_ PIO_RUN IoRuns);

static VOID
UDFWaitSync(_In_ PIRP_CONTEXT IrpContext);

static BOOLEAN
UDFFinishBuffers(_In_ PIRP_CONTEXT IrpContext,
                 _In_ PIO_RUN IoRuns,
                 _In_ ULONG RunCount,
                 _In_ BOOLEAN FinalCleanup);

static NTSTATUS
UDFConvertToRecorded(_In_ PIRP_CONTEXT IrpContext,
                     _In_ PFCB Fcb,
                     _In_ LONGLONG StartingOffset,
                     _In_ ULONG ByteCount);

IO_COMPLETION_ROUTINE UDFSingleSyncCompletionRoutine;
IO_COMPLETION_ROUTINE UDFSingleAsyncCompletionRoutine;
IO_COMPLETION_ROUTINE UDFMultiSyncCompletionRoutine;
IO_COMPLETION_ROUTINE UDFMultiAsyncCompletionRoutine;

// -----------------------------------------------------------------------
//  Public entry points
// -----------------------------------------------------------------------

/* FastFAT passes a single recorded run directly to the lower driver.
 * Its MDL already describes the locked pages; a CPU mapping is unnecessary. */
static NTSTATUS
UDFIssueSingleRun(PIRP_CONTEXT IrpContext, LONGLONG DiskOffset, ULONG ByteCount)
{
    BOOLEAN Wait = BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

    ASSERT(IrpContext->IoContext != NULL);
    // A recursive acquisition or stack context cannot be handed to an
    // asynchronous completion. Match the multiple-run admission policy.
    if (!Wait && (!FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO) ||
                  FlagOn(IrpContext->Flags, UDF_IRP_CONTEXT_NOT_TOP_LEVEL)))
        return STATUS_CANT_WAIT;

    UDFSingleAsync(IrpContext, DiskOffset, ByteCount);
    if (Wait)
    {
        UDFWaitSync(IrpContext);
        return IrpContext->Irp->IoStatus.Status;
    }

    // The completion routine owns the IRP and the allocated I/O context.
    IrpContext->IoContext = NULL;
    ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO);
    return STATUS_PENDING;
}

/* Visible-volume bounds from FatCommonRead and FatCommonWrite.  The
 * caller holds the appropriate volume/file resource and has validated
 * the signed offset. Extended DASD accesses are left to the lower device.
 * A zero-byte successful write beyond the visible volume follows FastFAT. */
NTSTATUS
UDFClampDasdTransfer(PFCB Fcb, PCCB Ccb, LONGLONG StartingOffset,
                     PULONG ByteCount, BOOLEAN IsWrite)
{
    LONGLONG VolumeSize = Fcb->Header.FileSize.QuadPart;

    if (StartingOffset < 0 || *ByteCount > MAXLONGLONG - StartingOffset)
        return STATUS_INVALID_PARAMETER;
    if (!Ccb)
        return STATUS_INVALID_PARAMETER;

    if (!FlagOn(Ccb->Flags, CCB_FLAG_ALLOW_EXTENDED_DASD_IO))
    {
        if (StartingOffset >= VolumeSize)
        {
            *ByteCount = 0;
            return IsWrite ? STATUS_SUCCESS : STATUS_END_OF_FILE;
        }
        if (*ByteCount > VolumeSize - StartingOffset)
            *ByteCount = (ULONG)(VolumeSize - StartingOffset);
    }

    return STATUS_SUCCESS;
}

/* An ordinary fixed-media conversion write is synchronous, under the
 * caller's exclusive paging resource. Use the existing extent writer so
 * newly allocated data remains logically zero until the disk write succeeds.
 * Special media retain their existing dispatch path until their relocation
 * and checkpoint semantics have been validated. */
static BOOLEAN
UDFCanWriteUnrecordedSynchronously(PIRP_CONTEXT IrpContext, PFCB Fcb)
{
    PVCB Vcb = Fcb->Vcb;
    return Vcb->TargetDeviceObject && Vcb->TargetDeviceObject->DeviceType == FILE_DEVICE_DISK &&
           !Vcb->Cow && !Vcb->CDR_Mode && !Vcb->Vat && !Vcb->SparingTable &&
           !Vcb->MetadataFileInfo && !Vcb->MetadataMirrorFileInfo &&
           !Vcb->MetadataBitmapFileInfo &&
           !FlagOn(Vcb->VcbState, VCB_STATE_REMOVABLE_MEDIA | VCB_STATE_PACKET_RUNOUT_FIXUP) &&
           !FlagOn(Fcb->FcbState, UDF_FCB_PAGING_FILE | UDF_FCB_DIRECTORY) &&
           !FlagOn(IrpContext->Flags, UDF_IRP_CONTEXT_NOT_TOP_LEVEL);
}

static NTSTATUS
UDFWriteUnrecordedSynchronously(PIRP_CONTEXT IrpContext, PFCB Fcb,
                                LONGLONG StartingOffset, ULONG ByteCount,
                                PVOID Buffer)
{
    PIRP Irp = IrpContext->Irp;
    SIZE_T Written = 0;
    NTSTATUS Status;

    Irp->IoStatus.Information = 0;
    _SEH2_TRY
    {
        Status = UDFWriteExtent(IrpContext, Fcb->Vcb,
                                &Fcb->FileInfo->Dloc->DataLoc,
                                StartingOffset, ByteCount, FALSE,
                                (PCHAR)Buffer, &Written);
        if (Status == STATUS_PENDING || (NT_SUCCESS(Status) && Written != ByteCount))
            Status = STATUS_IO_DEVICE_ERROR;
    }
    _SEH2_FINALLY
    {
        UDFUnlockCallersBuffer(IrpContext, Irp, Buffer);
    }
    _SEH2_END;
    Irp->IoStatus.Status = Status;
    if (NT_SUCCESS(Status))
        Irp->IoStatus.Information = ByteCount;
    return Status;
}

/*************************************************************************
*
* Function: UDFNonCachedIo()
*
* Description:
*   Perform non-cached I/O (read or write) by building IO_RUN arrays
*   from the file's extent mapping and dispatching them to the lower
*   driver.  Direction is determined from IrpContext->MajorFunction.
*
*   For a single aligned contiguous extent the original IRP is reused
*   directly (UDFSingleAsync).  For fragmented or unaligned extents
*   associated IRPs with partial MDLs are used (UDFMultipleAsync).
*
*************************************************************************/

NTSTATUS
UDFNonCachedIo(_In_ PIRP_CONTEXT IrpContext,
               _In_ PFCB Fcb,
               _In_ LONGLONG StartingOffset,
               _In_ ULONG ByteCount)
{
    NTSTATUS Status = STATUS_SUCCESS;

    struct UDF_IO_RUN StackIoRuns[UDF_MAX_PARALLEL_IOS];
    PIO_RUN IoRuns = StackIoRuns;
    ULONG RunCapacity = UDF_MAX_PARALLEL_IOS;
    ULONG RecordedWriteRuns = 0;
    BOOLEAN LastWriteRunContinues = FALSE;
    ULONG RunCount = 0;
    ULONG CleanupRunCount = 0;
    struct UDF_IO_RUN FirstLookup;
    PIO_RUN FirstLookupPtr = NULL;
    UDF_RUN_LOOKUP_HINT LookupHint = {NULL, 0, 0};

    ULONG UserBufferOffset = 0;
    LONGLONG CurrentOffset = StartingOffset;
    ULONG RemainingByteCount;
    ULONG ThisByteCount;

    BOOLEAN Unaligned;
    BOOLEAN SparseRuns = FALSE;
    BOOLEAN FlushIoBuffers = FALSE;
    BOOLEAN FirstPass = TRUE;
    BOOLEAN AllowLargeRunArray = FALSE;
    BOOLEAN IsWrite = (IrpContext->MajorFunction == IRP_MJ_WRITE);

    // Like the common FastFAT read/write paths, empty transfers need no MDL.
    if (!ByteCount)
    {
        IrpContext->Irp->IoStatus.Information = 0;
        return STATUS_SUCCESS;
    }

    //  Validate preconditions. The existing I/O engine operates on one MDL.
    if (!IrpContext->Irp->MdlAddress || ByteCount > MmGetMdlByteCount(IrpContext->Irp->MdlAddress))
        return STATUS_INVALID_USER_BUFFER;
    if (StartingOffset < 0 || ByteCount > MAXLONGLONG - StartingOffset ||
        Fcb->Vcb->SectorShift >= 32 || !Fcb->Vcb->SectorSize ||
        Fcb->Vcb->SectorSize != (1UL << Fcb->Vcb->SectorShift))
        return STATUS_INVALID_PARAMETER;

    // UDF writes publish metadata after the disk transfer. The caller
    // must wait; never transfer a write's ownership to an async callback.
    if (IsWrite && !FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT))
        return STATUS_CANT_WAIT;

    // FatSingleAsync/FatMultipleAsync only bypass lower-stack verification
    // when requested. Ordinary nonpaging reads must not read stale media
    // after the filesystem's initial verify check. Keep the existing UDF
    // bypass for writes, paging I/O and raw DASD (formatting/recovery).
    ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_OVERRIDE_VERIFY);
    if (IsWrite || FlagOn(IrpContext->Irp->Flags, IRP_PAGING_IO) ||
        Fcb == Fcb->Vcb->VolumeDasdFcb)
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_OVERRIDE_VERIFY);

    // I/O when (volume offset == device offset) must be sector aligned.
    if (Fcb == Fcb->Vcb->VolumeDasdFcb)
    {
        if (UdfSectorOffset(Fcb->Vcb, StartingOffset) || UdfSectorOffset(Fcb->Vcb, ByteCount))
        {
            return STATUS_INVALID_PARAMETER;
        }
        IrpContext->Vcb = Fcb->Vcb;

        return UDFIssueSingleRun(IrpContext, StartingOffset, ByteCount);
    }

    //  For writes with a sub-sector tail (e.g. paging I/O truncated to
    //  FileSize), round up to a full sector.  The MDL covers whole pages
    //  and MM zero-fills beyond FileSize, so the extra bytes are zeros.

    if (IsWrite && UdfSectorOffset(Fcb->Vcb, ByteCount))
    {
        if (!FlagOn(IrpContext->Irp->Flags, IRP_PAGING_IO) ||
            ByteCount > MAXULONG - (Fcb->Vcb->SectorSize - 1))
            return STATUS_INVALID_PARAMETER;
        ByteCount = UdfSectorAlign(Fcb->Vcb, ByteCount);
        if (ByteCount > MmGetMdlByteCount(IrpContext->Irp->MdlAddress) ||
            ByteCount > MAXLONGLONG - StartingOffset)
            return STATUS_INVALID_USER_BUFFER;
    }

    // FastFAT checks the complete requested allocation range before I/O.
    // The UDF extent walker addresses logical blocks with 32-bit indexes.
    // Reject a range crossing that domain before any batch is dispatched.
    // Raw DASD offsets above are not subject to this file-mapping limit.
    if ((ULONGLONG)((StartingOffset + ByteCount - 1) >> Fcb->Vcb->SectorShift) > MAXULONG)
        return STATUS_INVALID_PARAMETER;
    RemainingByteCount = ByteCount;

    //  Get the data extent info.

    PUDF_FILE_INFO FileInfo = Fcb->FileInfo;
    if (!FileInfo || !FileInfo->Dloc)
    {
        return STATUS_DRIVER_INTERNAL_ERROR;
    }

    PEXTENT_INFO ExtInfo = &FileInfo->Dloc->DataLoc;

    //  Embedded (in-ICB) data must be handled by the caller before
    //  reaching this point.  Assert that we have a real disk mapping.

    if (ExtInfo->Offset != 0 || ExtInfo->Mapping == NULL)
        return STATUS_FILE_CORRUPT_ERROR;

    PVCB Vcb = Fcb->Vcb;
    IrpContext->Vcb = Vcb;

    // FatNonCachedIo looks up the first run before building associated IRPs.
    // A recorded aligned read can bypass both the CPU mapping and run array.
    // Keep a partial recorded lookup for the existing batch builder.
    if (!IsWrite && ByteCount &&
        UDFLookupAllocation(IrpContext, Fcb, StartingOffset, ByteCount,
                            &FirstLookup.DiskOffset, &FirstLookup.DiskByteCount,
                            &LookupHint))
    {
        if (FirstLookup.DiskByteCount >= ByteCount &&
            !UdfSectorOffset(Vcb, FirstLookup.DiskOffset) &&
            !UdfSectorOffset(Vcb, ByteCount))
            return UDFIssueSingleRun(IrpContext, FirstLookup.DiskOffset, ByteCount);

        FirstLookupPtr = &FirstLookup;
    }

    // FatNonCachedIo uses the locked MDL directly for recorded transfers.
    // Ordinary UDF writes already validate the CPU mapping in CommonWrite.
    // Paging-file writes use only recorded blocks. Retain a mapping check
    // before extent conversion, not before every recorded transfer.

    //
    // For writes, pre-scan the complete range before dispatch. On ordinary
    // media a conversion-required write uses the synchronous extent writer;
    // recorded-only requests retain the MDL run path.
    //

    if (IsWrite)
    {
        if (UdfSectorOffset(Vcb, StartingOffset))
            return STATUS_INVALID_PARAMETER;

        LONGLONG ScanOffset = StartingOffset;
        ULONG ScanRemaining = ByteCount;
        BOOLEAN NeedConversion = FALSE;
        LONGLONG DiskOffset;
        ULONG CurrentByteCount;
        ULONGLONG PreviousDiskEnd = 0;
        BOOLEAN PreviousRecorded = FALSE;

        while (ScanRemaining != 0)
        {

            BOOLEAN Recorded =
                UDFLookupAllocation(IrpContext, Fcb, ScanOffset, ScanRemaining,
                                    &DiskOffset, &CurrentByteCount, &LookupHint);

            if (CurrentByteCount > ScanRemaining)
            {
                CurrentByteCount = ScanRemaining;
            }

            // A failed extension can leave a cached paging write past the
            // last extent.  UDFLookupAllocation then returns zero bytes;
            // without this check the pre-scan repeats the same offset forever.
            if (CurrentByteCount == 0)
            {
                IrpContext->Irp->IoStatus.Information = 0;
                IrpContext->Irp->IoStatus.Status = STATUS_DISK_FULL;
                return STATUS_DISK_FULL;
            }

            // Validate all write run boundaries before issuing any I/O or
            // converting extents. The run builder cannot bounce a write.
            if (UdfSectorOffset(Vcb, CurrentByteCount) ||
                (Recorded && UdfSectorOffset(Vcb, DiskOffset)))
                return STATUS_FILE_CORRUPT_ERROR;

            if (!Recorded)
            {
                // FatNonCachedIo requires allocation to exist before I/O.
                // Paging files must not allocate or change extents here.
                if (FlagOn(Fcb->FcbState, UDF_FCB_PAGING_FILE))
                    return STATUS_FILE_CORRUPT_ERROR;
                NeedConversion = TRUE;
                PreviousRecorded = FALSE;
            }
            else
            {
                // FatNonCachedIo sizes its run array using the allocation
                // lookup indexes. The UDF write preflight already sees every
                // translated run; count only physical discontinuities, with
                // the same adjacency rule as the aligned run builder.
                // Saturate at the maximum batch capacity. Use unsigned
                // arithmetic for the exclusive physical end.
                LastWriteRunContinues = PreviousRecorded &&
                    (ULONGLONG)DiskOffset == PreviousDiskEnd;
                if (!LastWriteRunContinues && RecordedWriteRuns < UDF_MAX_ASYNC_IOS)
                    ++RecordedWriteRuns;
                PreviousDiskEnd = (ULONGLONG)DiskOffset + CurrentByteCount;
                PreviousRecorded = TRUE;
                if (ScanRemaining == ByteCount)
                {
                    FirstLookup.DiskOffset = DiskOffset;
                    FirstLookup.DiskByteCount = CurrentByteCount;
                    FirstLookupPtr = &FirstLookup;
                }
                if (ScanRemaining == ByteCount && CurrentByteCount == ScanRemaining)
                {
                    // FatNonCachedIo's direct path also applies to an
                    // already recorded write. No CPU access is needed here.
                    if (!UdfSectorOffset(Vcb, DiskOffset) &&
                        !UdfSectorOffset(Vcb, ByteCount))
                        return UDFIssueSingleRun(IrpContext, DiskOffset, ByteCount);
                }
            }

            ScanRemaining -= CurrentByteCount;
            ScanOffset += CurrentByteCount;
        }

        LookupHint.Mapping = NULL;
        // FatNonCachedIo directly issues a single physically contiguous run.
        // On ordinary recorded media, adjacent UDF descriptors can describe
        // that same run. The preflight checked every constituent boundary.
        // Keep special media and paging/recursive writes on the old path.
        if (!NeedConversion && RecordedWriteRuns == 1 && FirstLookupPtr &&
            !FlagOn(IrpContext->Irp->Flags, IRP_PAGING_IO) &&
            !FlagOn(IrpContext->Flags, UDF_IRP_CONTEXT_NOT_TOP_LEVEL) &&
            !Vcb->Cow && !Vcb->CDR_Mode && !Vcb->Vat && !Vcb->SparingTable &&
            !FlagOn(Vcb->VcbState, VCB_STATE_PACKET_RUNOUT_FIXUP) &&
            !FlagOn(Fcb->FcbState, UDF_FCB_PAGING_FILE))
            return UDFIssueSingleRun(IrpContext, FirstLookup.DiskOffset, ByteCount);
        if (NeedConversion)
        {
            // Allocation conversion can replace the mapping; discard any
            // previously captured disk address before rebuilding the runs.
            PVOID Buffer;
            FirstLookupPtr = NULL;
            ASSERT(!UdfSectorOffset(Vcb, ByteCount));
            Buffer = UDFMapUserBuffer(IrpContext->Irp);
            if (!Buffer)
                return STATUS_INVALID_USER_BUFFER;

            if (UDFCanWriteUnrecordedSynchronously(IrpContext, Fcb))
                return UDFWriteUnrecordedSynchronously(IrpContext, Fcb,
                                                      StartingOffset, ByteCount, Buffer);

            Status = UDFConvertToRecorded(IrpContext, Fcb, StartingOffset, ByteCount);

            if (!NT_SUCCESS(Status))
            {
                return Status;
            }
        }
    }

    //  The caller must have set up the IoContext before calling us.
    //  (Stack-allocated for sync, pool-allocated for async.)

    BOOLEAN Wait = BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

    ASSERT(IrpContext->IoContext != NULL);

    _SEH2_TRY
    {
        // FatNonCachedIo uses a stack array for small requests and a larger
        // allocation for larger ones. Waiting nonpaging recorded transfers
        // can reduce the number of synchronous batches. For writes, the
        // prepass cleared FirstLookupPtr if any allocation needed conversion.
        // Preserve the smaller write batches on UDF-specific remapped,
        // packet, sequential-write and copy-on-write media.
        AllowLargeRunArray = Wait && FirstLookupPtr != NULL &&
            !FlagOn(IrpContext->Irp->Flags, IRP_PAGING_IO) &&
            !FlagOn(IrpContext->Flags, UDF_IRP_CONTEXT_NOT_TOP_LEVEL) &&
            (!IsWrite || (!Vcb->Cow && !Vcb->CDR_Mode && !Vcb->Vat &&
                          !Vcb->SparingTable &&
                          !FlagOn(Vcb->VcbState, VCB_STATE_PACKET_RUNOUT_FIXUP) &&
                          !FlagOn(Fcb->FcbState, UDF_FCB_PAGING_FILE)));
#if defined(UDFS_EXPERIMENTAL_ASYNC_MULTI_READ) && UDFS_EXPERIMENTAL_ASYNC_MULTI_READ
        if (!Wait && !IsWrite &&
            FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO) &&
            !FlagOn(IrpContext->Flags, UDF_IRP_CONTEXT_NOT_TOP_LEVEL))
            AllowLargeRunArray = TRUE;
#endif
        // Reads have not scanned their full mapping. A sector count is an
        // upper bound for aligned reads. Recorded writes already have a
        // capped physical run count from the mandatory allocation preflight.
        if (AllowLargeRunArray && Vcb->SectorSize &&
            !UdfSectorOffset(Vcb, StartingOffset) &&
            !UdfSectorOffset(Vcb, ByteCount))
        {
            ULONG Capacity = IsWrite ? RecordedWriteRuns : ByteCount / Vcb->SectorSize;
            // The builder stops as soon as the last slot is filled, before
            // looking up another adjacent descriptor. Reserve one spare
            // slot if the final run spans descriptors, unless at the cap.
            if (IsWrite && LastWriteRunContinues && Capacity < UDF_MAX_ASYNC_IOS)
                ++Capacity;
            if (Capacity > UDF_MAX_ASYNC_IOS)
                Capacity = UDF_MAX_ASYNC_IOS;
            if (Capacity > RunCapacity)
            {
                PIO_RUN AllocatedRuns = (PIO_RUN)ExAllocatePoolWithTag(
                    PagedPool, Capacity * sizeof(*IoRuns), TAG_IO_RUNS);
                if (AllocatedRuns)
                {
                    IoRuns = AllocatedRuns;
                    RunCapacity = Capacity;
                }
            }
        }

        //
        //  Loop while there are more bytes to transfer.
        //

        do
        {

            //
            //  Build the next batch of I/O runs from extent mapping.
            //

            Unaligned = UDFPrepareBuffers(IrpContext,
                                          IrpContext->Irp,
                                          Fcb,
                                          NULL,
                                          UserBufferOffset,
                                          CurrentOffset,
                                          RemainingByteCount,
                                          FirstLookupPtr,
                                          IoRuns,
                                          RunCapacity,
                                          &CleanupRunCount,
                                          &ThisByteCount,
                                          &SparseRuns,
                                          &LookupHint);
            FirstLookupPtr = NULL;

            RunCount = CleanupRunCount;

            // Sparse data has been zeroed by the CPU, not by the device.
            if (SparseRuns)
                FlushIoBuffers = TRUE;

            // A batch with no recorded runs covers the remaining request.
            if (RunCount == 0)
            {
                ASSERT(ThisByteCount == RemainingByteCount);
                break;
            }

            //
            //  If the entire request fits in a single aligned run and this
            //  is the first (and only) pass, we can reuse the original IRP.
            //

            if (RunCount == 1 && !Unaligned && !SparseRuns && FirstPass &&
                ThisByteCount == RemainingByteCount)
            {

                // No bounce buffers or associated IRPs to release.
                CleanupRunCount = 0;
                Status = UDFIssueSingleRun(IrpContext, IoRuns[0].DiskOffset,
                                           IoRuns[0].DiskByteCount);

                _SEH2_LEAVE;
            }

            //
            // FastFAT can issue a complete array of associated IRPs without
            // waiting. Only admit one fully recorded, aligned read batch:
            // no CPU copy, subsequent batch or UDF metadata publication may
            // remain after ownership moves to the completion routines.
            // With verify repost enabled, the completion path explicitly
            // consumes the children before retrying or completing the master.
            if (!Wait)
            {
#if defined(UDFS_EXPERIMENTAL_ASYNC_MULTI_READ) && UDFS_EXPERIMENTAL_ASYNC_MULTI_READ
                if (!IsWrite && FirstPass && !Unaligned && !SparseRuns &&
                    ThisByteCount == RemainingByteCount &&
                    FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO) &&
                    !FlagOn(IrpContext->Flags, UDF_IRP_CONTEXT_NOT_TOP_LEVEL))
                {
                    // Keep CleanupRunCount intact until every child has been
                    // allocated and dispatched; allocation failures unwind it.
                    UDFMultipleAsync(IrpContext, RunCount, IoRuns);
                    CleanupRunCount = 0;
                    IrpContext->IoContext = NULL;
                    ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO);
                    Status = STATUS_PENDING;
                    _SEH2_LEAVE;
                }
#endif
                UDFRaiseStatus(IrpContext, STATUS_CANT_WAIT);
            }

            UDFMultipleAsync(IrpContext, RunCount, IoRuns);

            //
            //  Wait for all associated IRPs to complete.
            //

            UDFWaitSync(IrpContext);

            Status = IrpContext->Irp->IoStatus.Status;

            if (!NT_SUCCESS(Status))
            {

                _SEH2_LEAVE;
            }

            //
            //  Post-I/O: copy data from scratch/aux buffers to user buffer
            //  (reads only — unaligned sectors need partial-sector extraction).
            //

            if (Unaligned)
            {
                // A copy can raise after modifying part of the caller buffer.
                FlushIoBuffers = TRUE;
                UDFFinishBuffers(IrpContext, IoRuns, RunCount, FALSE);
            }

            CleanupRunCount = 0;

            //
            //  Advance to the next batch.
            //

            RemainingByteCount -= ThisByteCount;
            CurrentOffset += ThisByteCount;
            UserBufferOffset += ThisByteCount;

            FirstPass = FALSE;

        } while (RemainingByteCount != 0);

        //
        //  All bytes transferred — update the master IRP.
        //

        IrpContext->Irp->IoStatus.Status = STATUS_SUCCESS;
        IrpContext->Irp->IoStatus.Information = ByteCount;

    }
    _SEH2_FINALLY
    {

        //
        //  Perform final cleanup on the IoRuns if necessary.
        //

        if (CleanupRunCount != 0)
        {

            UDFFinishBuffers(IrpContext, IoRuns, CleanupRunCount, TRUE);
        }
        // The completion callbacks never use the run array. All children
        // have their own MDL and stack location before the first dispatch.
        if (IoRuns != StackIoRuns)
            ExFreePoolWithTag(IoRuns, TAG_IO_RUNS);

        // Flush CPU-written data even when a later run fails, a copy raises,
        // or the request must be posted. SparseRuns also covers an exception
        // before UDFPrepareBuffers returns. Async dispatch admits neither
        // sparse nor bounce runs, so these flags are false after ownership
        // of the IRP is transferred to a completion routine.
        if (FlushIoBuffers || SparseRuns)
            KeFlushIoBuffers(IrpContext->Irp->MdlAddress, !IsWrite, FALSE);
    }
    _SEH2_END;

    return Status;
}

// -----------------------------------------------------------------------
//  Local support routines
// -----------------------------------------------------------------------

/*************************************************************************
*
* Function: UDFLookupAllocation()
*
* Description:
*   Wrapper around UDFExtentOffsetToLba — maps a file byte offset
*   to a disk byte offset and contiguous byte count.
*   Returns TRUE if the extent is recorded, FALSE if sparse/unrecorded.
*
*************************************************************************/

static BOOLEAN
UDFLookupAllocation(_In_ PIRP_CONTEXT IrpContext,
                    _In_ PFCB Fcb,
                    _In_ LONGLONG FileOffset,
                    _In_ ULONG MaximumByteCount,
                    _Out_ PLONGLONG DiskOffset,
                    _Out_ PULONG ByteCount,
                    _Inout_opt_ PUDF_RUN_LOOKUP_HINT Hint)
{
    PVCB Vcb = Fcb->Vcb;
    PUDF_FILE_INFO FileInfo = Fcb->FileInfo;
    PEXTENT_INFO ExtInfo = &FileInfo->Dloc->DataLoc;
    PEXTENT_MAP Extent = ExtInfo->Mapping;
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;

    uint32 SectorOff, Flags, Index;
    SIZE_T AvailLength;

    uint32 Lba;

    if (Vcb->SectorShift >= 32 || !Vcb->SectorSize ||
        Vcb->SectorSize != (1UL << Vcb->SectorShift) ||
        FileOffset < 0 || (ULONGLONG)(FileOffset >> Vcb->SectorShift) > MAXULONG)
        ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
    if (!Extent || !(Extent->extLength & UDF_EXTENT_LENGTH_MASK))
        ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);

    // Reuse the indexed walker only while the same mapping is stable.
    // The original walker handles backward offsets by restarting itself.
    if (Hint && Hint->Mapping == Extent)
    {
        Lba = UDFExtentOffsetToLbaFrom(Vcb, Extent, FileOffset,
                                       Hint->Index, Hint->FirstBlock,
                                       &SectorOff, &AvailLength, &Flags, &Index);
    }
    else if (IrpContext->MajorFunction == IRP_MJ_WRITE && Vcb->Cow &&
        Dloc->CowDataHintMapping == Extent &&
        Dloc->CowDataHintIndex <= Dloc->CowDataHintCount &&
        !(Extent[Dloc->CowDataHintCount].extLength & UDF_EXTENT_LENGTH_MASK))
    {
        Lba = UDFExtentOffsetToLbaFrom(Vcb,
                                       Extent,
                                       FileOffset,
                                       Dloc->CowDataHintIndex,
                                       Dloc->CowDataHintFirst,
                                       &SectorOff,
                                       &AvailLength,
                                       &Flags,
                                       &Index);
    }
    else
    {
        Lba = UDFExtentOffsetToLba(Vcb,
                                   Extent,
                                   FileOffset,
                                   &SectorOff,
                                   &AvailLength,
                                   &Flags,
                                   &Index);
    }

    if (Lba == LBA_OUT_OF_EXTENT)
    {

        //  Past end of extent — treat as unrecorded.

        *DiskOffset = 0;
        *ByteCount = 0;
        return FALSE;
    }

    // Save the start of the descriptor, not the end of the physical run:
    // relocation and partial sectors can split a descriptor into many runs.
    // Derive the first block from the *unclipped* extent length returned by
    // the existing walker. Reject unusable hints instead of altering lookup.
    if (Hint)
    {
        ULONG ExtentLength = Extent[Index].extLength & UDF_EXTENT_LENGTH_MASK;
        Hint->Mapping = NULL;
        if (AvailLength <= ExtentLength &&
            FileOffset >= (LONGLONG)(ExtentLength - AvailLength))
        {
            LONGLONG First = FileOffset - (LONGLONG)(ExtentLength - AvailLength);
            if (!UdfSectorOffset(Vcb, First) &&
                (ULONGLONG)(First >> Vcb->SectorShift) <= MAXULONG)
            {
                Hint->Index = Index;
                Hint->FirstBlock = (ULONG)(First >> Vcb->SectorShift);
                Hint->Mapping = Extent;
            }
        }
    }

    // FatNonCachedIo bounds each allocation run to the remaining request.
    // Do it before UDF relocation so a small I/O never walks the whole extent.
    AvailLength = min(AvailLength, (SIZE_T)MaximumByteCount);
    if (!AvailLength)
        ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
    *ByteCount = (ULONG)AvailLength;

    if (Flags != EXTENT_RECORDED_ALLOCATED)
    {

        //  Unrecorded / not-allocated — sparse.

        *DiskOffset = 0;
        return FALSE;
    }

    //  Apply sector relocation (sparing table / VAT).

    uint32 BlockCount = (uint32)(((ULONGLONG)AvailLength + SectorOff +
                                 Vcb->SectorSize - 1) >> Vcb->SectorShift);

    // The relocation helpers use 32-bit sector arithmetic, including the
    // exclusive end of the range. Do not pass a wrapped range to them.
    if (!BlockCount || SectorOff >= Vcb->SectorSize || BlockCount > MAXULONG - Lba)
        ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);

    // FatNonCachedIo needs only the first contiguous physical run. The
    // original UDFRelocateSectors constructs an entire temporary extent
    // array, even though this caller discards every fragment after the first.
    // Reuse its existing relocation predicate and per-sector translator;
    // do not allocate a mapping or translate sectors after a discontinuity.
    if (Vcb->SparingTable)
    {
        ULONG PacketSize = Vcb->SparingBlockSize;
        if (!PacketSize || (PacketSize & (PacketSize - 1)))
            ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
    }
    else if (Vcb->Vat)
    {
        ULONG Root;
        // The original predicate scans the VAT up to NWA, not VatCount.
        // The allocated VAT has FSBM_BitCount entries (UDFLoadVAT).
        if (!Vcb->Partitions || Vcb->VatPartNdx >= Vcb->PartitionMaps ||
            Vcb->VatCount > Vcb->FSBM_BitCount)
            ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
        Root = Vcb->Partitions[Vcb->VatPartNdx].PartitionRoot;
        if (Lba >= Root && Lba < Vcb->NWA)
        {
            ULONG VatBlocks = min(BlockCount, Vcb->NWA - Lba);
            if (Lba - Root >= Vcb->FSBM_BitCount ||
                VatBlocks > Vcb->FSBM_BitCount - (Lba - Root))
                ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
        }
    }
    if (UDFAreSectorsRelocated(Vcb, Lba, BlockCount))
    {
        ULONG FirstLba = UDFRelocateSector(Vcb, Lba);
        ULONG LastLba = FirstLba;
        ULONG RunBlocks = 1;
        ULONGLONG RelocatedLength;

        if (FirstLba == MAXULONG)
            ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
        while (RunBlocks < BlockCount)
        {
            ULONG NextLba = UDFRelocateSector(Vcb, Lba + RunBlocks);
            if (LastLba == MAXULONG || NextLba != LastLba + 1)
                break;
            LastLba = NextLba;
            ++RunBlocks;
        }
        RelocatedLength = (ULONGLONG)RunBlocks << Vcb->SectorShift;
        Lba = FirstLba;
        *ByteCount = (ULONG)min((ULONGLONG)AvailLength,
                               RelocatedLength - SectorOff);
    }

    // A FastFAT-style physical run must be contiguous after *all* UDF
    // translations. UDFFixFPAddress inserts seven sectors per packet.
    // Stop at a packet boundary (or the start of the fixup region), rather
    // than letting a single lower IRP cross the link/runout sectors.
    if (FlagOn(Vcb->VcbState, VCB_STATE_PACKET_RUNOUT_FIXUP))
    {
        ULONG PacketSize;
        ULONGLONG PacketBytes;

        if (Lba < 0x20)
            PacketBytes = ((ULONGLONG)(0x20 - Lba) << Vcb->SectorShift);
        else
        {
            if (!Vcb->TrackMap || Vcb->LastReadTrack > Vcb->LastTrackNum)
                ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
            PacketSize = Vcb->TrackMap[Vcb->LastReadTrack].PacketSize;
            if (!PacketSize || PacketSize > MAXULONG - 7 ||
                (ULONGLONG)(Lba / PacketSize) * (PacketSize + 7) +
                    Lba % PacketSize > MAXULONG)
                ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
            PacketBytes = ((ULONGLONG)(PacketSize - Lba % PacketSize) << Vcb->SectorShift);
        }
        if (PacketBytes <= SectorOff)
            ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
        *ByteCount = (ULONG)min((ULONGLONG)*ByteCount, PacketBytes - SectorOff);
    }

    Lba = UDFFixFPAddress(Vcb, Lba);
    if (((ULONGLONG)*ByteCount + SectorOff - 1) >> Vcb->SectorShift > MAXULONG - Lba)
        ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);

    //  Recorded extent — compute the disk byte offset including
    //  any sub-sector offset.

    *DiskOffset = (((LONGLONG)Lba) << Vcb->SectorShift) + SectorOff;

    return TRUE;
}

/*************************************************************************
*
* Function: UDFConvertToRecorded()
*
* Description:
*   Pre-pass for writes: converts NOT_RECORDED_NOT_ALLOCATED and
*   NOT_RECORDED_ALLOCATED extents in the given range to
*   RECORDED_ALLOCATED so that direct I/O dispatch can proceed.
*
*   The caller must ensure the write range is fully sector-aligned
*   (no partial-sector zero padding is performed here).
*
*   Note: this may reallocate the extent mapping (ExtInfo->Mapping).
*
*************************************************************************/

static NTSTATUS
UDFConvertToRecorded(_In_ PIRP_CONTEXT IrpContext,
                     _In_ PFCB Fcb,
                     _In_ LONGLONG StartingOffset,
                     _In_ ULONG ByteCount)
{
    NTSTATUS Status;
    PVCB Vcb = Fcb->Vcb;
    PEXTENT_INFO ExtInfo = &Fcb->FileInfo->Dloc->DataLoc;
    PEXTENT_MAP Extent;

    LONGLONG CurrentOffset = StartingOffset;
    ULONG Remaining = ByteCount;
    ULONG StartIndex = 0, StartBlock = 0;
    uint32 SectorOff, Flags, Index, Lba;
    SIZE_T AvailLength;
    ULONG ThisByteCount;

    // Like FastFAT's allocation preconditions, reject an invalid range
    // before marking blocks recorded. Paging-file setup also calls here.
    if (!Remaining)
        return STATUS_SUCCESS;
    if (Vcb->SectorShift >= 32 || !Vcb->SectorSize ||
        Vcb->SectorSize != (1UL << Vcb->SectorShift) ||
        StartingOffset < 0 || ByteCount > MAXLONGLONG - StartingOffset ||
        UdfSectorOffset(Vcb, StartingOffset) || UdfSectorOffset(Vcb, ByteCount) ||
        (ULONGLONG)((StartingOffset + ByteCount - 1) >> Vcb->SectorShift) > MAXULONG)
        return STATUS_INVALID_PARAMETER;

    while (Remaining != 0)
    {
        Extent = ExtInfo->Mapping;
        if (!Extent || !(Extent->extLength & UDF_EXTENT_LENGTH_MASK))
            return STATUS_FILE_CORRUPT_ERROR;

        // Resume only after a completely consumed, unchanged descriptor.
        // Both allocation helpers may merge/split entries, even in place.
        if (StartIndex)
            Lba = UDFExtentOffsetToLbaFrom(Vcb, Extent, CurrentOffset,
                                           StartIndex, StartBlock, &SectorOff,
                                           &AvailLength, &Flags, &Index);
        else
            Lba = UDFExtentOffsetToLba(Vcb, Extent, CurrentOffset, &SectorOff,
                                       &AvailLength, &Flags, &Index);

        if (Lba == LBA_OUT_OF_EXTENT || !AvailLength || SectorOff ||
            AvailLength > (Extent[Index].extLength & UDF_EXTENT_LENGTH_MASK))
            return STATUS_FILE_CORRUPT_ERROR;

        ThisByteCount = (ULONG)min(AvailLength, (SIZE_T)Remaining);
        if (UdfSectorOffset(Vcb, ThisByteCount))
            return STATUS_FILE_CORRUPT_ERROR;

        if (Flags == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        {
            StartIndex = StartBlock = 0;
            Status = UDFMarkNotAllocatedAsAllocated(IrpContext, Vcb,
                                                    CurrentOffset, ThisByteCount,
                                                    ExtInfo);
            if (Status == STATUS_PENDING)
                return STATUS_IO_DEVICE_ERROR;
            if (!NT_SUCCESS(Status))
                return Status;

            // The allocator can replace or split the descriptor. Re-read
            // the mapping before marking any newly allocated bytes recorded.
            Extent = ExtInfo->Mapping;
            if (!Extent || !(Extent->extLength & UDF_EXTENT_LENGTH_MASK) ||
                UDFExtentOffsetToLba(Vcb, Extent, CurrentOffset, &SectorOff,
                                     &AvailLength, &Flags, &Index) == LBA_OUT_OF_EXTENT ||
                !AvailLength || SectorOff ||
                AvailLength > (Extent[Index].extLength & UDF_EXTENT_LENGTH_MASK) ||
                Flags == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                return STATUS_FILE_CORRUPT_ERROR;
            ThisByteCount = (ULONG)min(AvailLength, (SIZE_T)ThisByteCount);
            if (UdfSectorOffset(Vcb, ThisByteCount))
                return STATUS_FILE_CORRUPT_ERROR;
        }

        if (Flags == EXTENT_NOT_RECORDED_ALLOCATED)
        {
            StartIndex = StartBlock = 0;
            Status = UDFMarkAllocatedAsRecorded(Vcb, CurrentOffset, ThisByteCount, ExtInfo);
            if (Status == STATUS_PENDING)
                return STATUS_IO_DEVICE_ERROR;
            if (!NT_SUCCESS(Status))
                return Status;
        }
        else if (Flags == EXTENT_RECORDED_ALLOCATED)
        {
            // A full recorded descriptor requires no metadata change.
            // This is the same sequential indexed walker used by the I/O
            // run builder; no new allocation index is maintained.
            if (ThisByteCount == AvailLength && ThisByteCount < Remaining)
            {
                StartIndex = Index + 1;
                StartBlock = (ULONG)((CurrentOffset + ThisByteCount) >> Vcb->SectorShift);
            }
            else
                StartIndex = StartBlock = 0;
        }
        else
            return STATUS_FILE_CORRUPT_ERROR;

        Remaining -= ThisByteCount;
        CurrentOffset += ThisByteCount;
    }

    return STATUS_SUCCESS;
}

/*************************************************************************
*
* Function: UDFPrepareBuffers()
*
* Description:
*   Builds the IO_RUN array for the next batch of I/O.  Maps file
*   offsets to disk offsets, handles sparse extents (zeroing the user
*   buffer), aligned extents (using the user buffer directly), and
*   unaligned extents (using allocated intermediate buffers).
*
*   Returns TRUE if any unaligned entries were added.
*
*************************************************************************/

static BOOLEAN
UDFPrepareBuffers(_In_ PIRP_CONTEXT IrpContext,
                  _In_ PIRP Irp,
                  _In_ PFCB Fcb,
                  _In_opt_ PVOID UserBuffer,
                  _In_ ULONG UserBufferOffset,
                  _In_ LONGLONG StartingOffset,
                  _In_ ULONG ByteCount,
                  _In_opt_ PIO_RUN FirstLookup,
                  _Inout_ PIO_RUN IoRuns,
                  _In_ ULONG RunCapacity,
                  _Out_ PULONG RunCount,
                  _Out_ PULONG ThisByteCount,
                  _Out_ PBOOLEAN SparseRuns,
                  _Inout_opt_ PUDF_RUN_LOOKUP_HINT Hint)
{
    PVCB Vcb = Fcb->Vcb;

    BOOLEAN Recorded;
    BOOLEAN FoundUnaligned = FALSE;
    PIO_RUN ThisIoRun = IoRuns;

    ULONG RemainingByteCount = ByteCount;
    LONGLONG CurrentFileOffset = StartingOffset;

    PVOID CurrentUserBuffer = UserBuffer;
    ULONG CurrentUserBufferOffset = UserBufferOffset;

    LONGLONG DiskOffset;
    ULONG CurrentByteCount;

    *RunCount = 0;
    *ThisByteCount = 0;
    *SparseRuns = FALSE;

    //
    //  Loop while there are more bytes to process and available
    //  entries in the IoRun array.
    //

    while (TRUE)
    {

        // A coalesced or sparse descriptor can leave this slot reusable.
        // Clear it before recording ownership for exception cleanup.
        RtlZeroMemory(ThisIoRun, sizeof(*ThisIoRun));
        *RunCount += 1;

        //
        //  Map the current file offset to a disk offset.
        //

        if (FirstLookup)
        {
            Recorded = TRUE;
            DiskOffset = FirstLookup->DiskOffset;
            CurrentByteCount = FirstLookup->DiskByteCount;
            FirstLookup = NULL;
        }
        else
        {
            Recorded = UDFLookupAllocation(IrpContext,
                                           Fcb,
                                           CurrentFileOffset,
                                           RemainingByteCount,
                                           &DiskOffset,
                                           &CurrentByteCount, Hint);
        }

        //
        //  Limit to the data requested.
        //

        if (CurrentByteCount > RemainingByteCount)
        {
            CurrentByteCount = RemainingByteCount;
        }

        // Every run must advance the request.  A zero-length lookup here
        // would otherwise loop forever for both reads and writes.
        if (CurrentByteCount == 0)
        {
            ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
        }

        // Only CPU-side zeroing or partial-sector extraction needs a
        // system mapping. The MDL's original virtual address is sufficient
        // for IoBuildPartialMdl, as in FatMultipleAsync.
        BOOLEAN NeedsBounce = Recorded &&
            (UdfSectorOffset(Vcb, DiskOffset) ||
             UdfSectorOffset(Vcb, CurrentUserBufferOffset) ||
             (UdfSectorOffset(Vcb, CurrentByteCount) && CurrentByteCount < UdfSectorSize(Vcb)));

        if (!Recorded || NeedsBounce)
        {
            // Writes must have recorded aligned runs; paging files cannot
            // contain sparse mappings. Do not map an invalid request.
            if (IrpContext->MajorFunction == IRP_MJ_WRITE ||
                (!Recorded && FlagOn(Fcb->FcbState, UDF_FCB_PAGING_FILE)))
                ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
            if (NeedsBounce && !FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT))
                UDFRaiseStatus(IrpContext, STATUS_CANT_WAIT);

            if (!CurrentUserBuffer)
            {
                PVOID Base = UDFMapUserBuffer(Irp);
                if (!Base)
                    UDFRaiseStatus(IrpContext, STATUS_INVALID_USER_BUFFER);
                CurrentUserBuffer = Add2Ptr(Base, CurrentUserBufferOffset, PVOID);
            }
        }
        ThisIoRun->UserBuffer = CurrentUserBuffer;

        //
        //  Handle unrecorded (sparse) data.
        //

        if (!Recorded)
        {
            *RunCount -= 1;

            *SparseRuns = TRUE;
            RtlZeroMemory(CurrentUserBuffer, CurrentByteCount);

            //
            //  Handle unaligned transfers.
            //
            //  Unaligned if:
            //    - Disk offset not sector-aligned, OR
            //    - Buffer offset not sector-aligned, OR
            //    - Byte count not sector-aligned AND less than one sector
            //
        }
        else if (NeedsBounce)
        {

            //
            //  Unaligned I/O requires synchronous operation.
            //

            ThisIoRun->TransferBufferOffset = UdfSectorOffset(Vcb, DiskOffset);

            ThisIoRun->DiskOffset = UdfLlSectorTruncate(Vcb, DiskOffset);

            // FatNonCachedNonAlignedRead uses a separate nonpaged intermediate
            // buffer, sized for at least one complete sector. Never borrow
            // bytes from the caller's output buffer for physical sector I/O.
            ULONG BufferSize = max((ULONG)PAGE_SIZE, Vcb->SectorSize);
            CurrentByteCount = min(CurrentByteCount,
                                   BufferSize - ThisIoRun->TransferBufferOffset);
            ThisIoRun->TransferByteCount = CurrentByteCount;
            ThisIoRun->DiskByteCount = (ULONG)UdfSectorAlign(
                Vcb, (LONGLONG)ThisIoRun->TransferBufferOffset + CurrentByteCount);

            ThisIoRun->TransferBuffer =
                FsRtlAllocatePoolWithTag(NonPagedPool, BufferSize, TAG_IO_BUFFER);
            ThisIoRun->TransferMdl =
                IoAllocateMdl(ThisIoRun->TransferBuffer, BufferSize, FALSE, FALSE, NULL);
            ThisIoRun->TransferVirtualAddress = ThisIoRun->TransferBuffer;

            if (ThisIoRun->TransferMdl == NULL)
                ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);

            MmBuildMdlForNonPagedPool(ThisIoRun->TransferMdl);

            FoundUnaligned = TRUE;

            //
            //  Aligned transfer — use the user's buffer and MDL directly.
            //
        }
        else
        {

            CurrentByteCount = UdfSectorTruncate(Vcb, CurrentByteCount);

            ThisIoRun->DiskOffset = DiskOffset;
            ThisIoRun->DiskByteCount = CurrentByteCount;

            ThisIoRun->TransferBuffer = CurrentUserBuffer;
            ThisIoRun->TransferMdl = Irp->MdlAddress;
            ThisIoRun->TransferVirtualAddress =
                Add2Ptr(MmGetMdlVirtualAddress(Irp->MdlAddress),
                        CurrentUserBufferOffset, PVOID);

            // FastFAT's MCB lookup returns contiguous physical runs. UDF
            // may describe the same run with several adjacent descriptors.
            // Merge only adjacent aligned pieces of the original MDL, after
            // relocation. Never merge across sparse or intermediate data.
            if (*RunCount > 1)
            {
                PIO_RUN Previous = ThisIoRun - 1;
                if (!Previous->TransferByteCount &&
                    Previous->TransferMdl == Irp->MdlAddress &&
                    DiskOffset >= Previous->DiskOffset &&
                    DiskOffset - Previous->DiskOffset == Previous->DiskByteCount &&
                    ThisIoRun->TransferVirtualAddress ==
                        Add2Ptr(Previous->TransferVirtualAddress,
                                Previous->DiskByteCount, PVOID))
                {
                    Previous->DiskByteCount += CurrentByteCount;
                    --*RunCount;
                }
            }
        }

        //
        //  Update position and check termination conditions.
        //

        RemainingByteCount -= CurrentByteCount;

        *ThisByteCount += CurrentByteCount;

        if (RemainingByteCount == 0 || *RunCount == RunCapacity)
        {
            break;
        }

        ThisIoRun = IoRuns + *RunCount;
        if (CurrentUserBuffer)
            CurrentUserBuffer = Add2Ptr(CurrentUserBuffer, CurrentByteCount, PVOID);
        CurrentUserBufferOffset += CurrentByteCount;
        CurrentFileOffset += CurrentByteCount;
    }

    return FoundUnaligned;
}

/*************************************************************************
*
* Function: UDFFinishBuffers()
*
* Description:
*   Post-I/O processing for unaligned transfers.  Copies data from
*   intermediate buffers to the final user buffer position and frees
*   allocated MDLs, buffers and undispatched associated IRPs.
*
*   Returns TRUE if any data was copied (caller should flush I/O buffers).
*
*************************************************************************/

static BOOLEAN
UDFFinishBuffers(_In_ PIRP_CONTEXT IrpContext,
                 _In_ PIO_RUN IoRuns,
                 _In_ ULONG RunCount,
                 _In_ BOOLEAN FinalCleanup)
{
    BOOLEAN FlushIoBuffers = FALSE;
    ULONG RemainingEntries = RunCount;
    if (RunCount == 0)
        return FALSE;
    PIO_RUN ThisIoRun = &IoRuns[RunCount - 1];

    while (RemainingEntries != 0)
    {

        // Release any unsent child's partial MDL before the source MDL
        // and intermediate buffer it describes (FatMultipleAsync unwind).
        //
        //  Clean up any associated IRP that was allocated but
        //  not yet sent (error path).
        //

        if (ThisIoRun->SavedIrp != NULL)
        {

            if (ThisIoRun->SavedIrp->MdlAddress != NULL)
            {
                IoFreeMdl(ThisIoRun->SavedIrp->MdlAddress);
            }

            IoFreeIrp(ThisIoRun->SavedIrp);
            ThisIoRun->SavedIrp = NULL;
        }

        //
        //  Handle unaligned transfers (TransferByteCount != 0).
        //

        if (ThisIoRun->TransferByteCount != 0)
        {

            if (!FinalCleanup)
            {

                RtlCopyMemory(ThisIoRun->UserBuffer,
                              Add2Ptr(ThisIoRun->TransferBuffer,
                                      ThisIoRun->TransferBufferOffset, PVOID),
                              ThisIoRun->TransferByteCount);

                FlushIoBuffers = TRUE;
            }

            //
            //  Free any MDL and buffer we allocated (not the original Irp's).
            //

            if (ThisIoRun->TransferMdl != IrpContext->Irp->MdlAddress)
            {

                if (ThisIoRun->TransferMdl != NULL)
                {
                    IoFreeMdl(ThisIoRun->TransferMdl);
                    ThisIoRun->TransferMdl = NULL;
                }

                if (ThisIoRun->TransferBuffer != NULL)
                {
                    ExFreePoolWithTag(ThisIoRun->TransferBuffer, TAG_IO_BUFFER);
                    ThisIoRun->TransferBuffer = NULL;
                }
            }
        }

        if (--RemainingEntries != 0)
            --ThisIoRun;
    }

    return FlushIoBuffers;
}

/*************************************************************************
*
* Function: UDFSingleAsync()
*
* Description:
*   Sends a single contiguous aligned read/write by reusing the
*   original IRP.  Sets up a completion routine and dispatches
*   to the lower driver.
*
*************************************************************************/

static VOID
UDFSingleAsync(_In_ PIRP_CONTEXT IrpContext, _In_ LONGLONG ByteOffset, _In_ ULONG ByteCount)
{
    PIO_STACK_LOCATION IrpSp;
    PIO_COMPLETION_ROUTINE CompletionRoutine;

    //
    //  Pick the right completion routine based on whether the caller
    //  can wait.  Sync signals the event; async releases resources
    //  and completes the IRP.
    //

    if (FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT))
    {

        CompletionRoutine = UDFSingleSyncCompletionRoutine;
    }
    else
    {

        NTSTATUS Status = UDFReferenceDirectRequest(
            IoGetCurrentIrpStackLocation(IrpContext->Irp)->DeviceObject,
            IrpContext->MajorFunction, NULL, FALSE, &IrpContext->IoContext->DirectVolume);
        if (!NT_SUCCESS(Status))
            ExRaiseStatus(Status);
        CompletionRoutine = UDFSingleAsyncCompletionRoutine;
    }

    IrpContext->IoContext->ExpectedByteCount = ByteCount;
#if defined(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST) && UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST
    // FatSingleAsync snapshots the initiating context's verification policy.
    IrpContext->IoContext->IrpContextFlags = IrpContext->Flags;
#endif
    IoSetCompletionRoutine(IrpContext->Irp,
                           CompletionRoutine,
                           IrpContext->IoContext,
                           TRUE,
                           TRUE,
                           TRUE);

    //
    //  Set up the next stack location for the lower driver.
    //

    IrpSp = IoGetNextIrpStackLocation(IrpContext->Irp);

    IrpSp->MajorFunction = IrpContext->MajorFunction;
    IrpSp->Parameters.Read.Length = ByteCount;
    IrpSp->Parameters.Read.ByteOffset.QuadPart = ByteOffset;
    IrpSp->Flags = 0;
    if (FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_OVERRIDE_VERIFY))
        SetFlag(IrpSp->Flags, SL_OVERRIDE_VERIFY_VOLUME);
    if (IrpContext->MajorFunction == IRP_MJ_WRITE &&
        FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH))
    {
        IrpSp->Flags |= SL_WRITE_THROUGH;
    }

    //
    //  FatSingleAsync transfers both resources before issuing the IRP.
    if (!FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT) &&
        FlagOn(IrpContext->IoContext->ResourceThreadId, 3))
    {
        PUDF_IO_CONTEXT Context = IrpContext->IoContext;
        if (Context->Resource)
            ExSetResourceOwnerPointer(Context->Resource, (PVOID)Context->ResourceThreadId);
        if (Context->Resource2)
            ExSetResourceOwnerPointer(Context->Resource2, (PVOID)Context->ResourceThreadId);
    }

    //  Issue the I/O request.
    (VOID) IoCallDriver(IrpContext->Vcb->TargetDeviceObject, IrpContext->Irp);
}

/*************************************************************************
*
* Function: UDFMultipleAsync()
*
* Description:
*   Sends multiple I/O runs using associated IRPs with partial MDLs.
*   Each associated IRP is dispatched to the lower driver.
*   The completion routine tracks them and signals when all are done.
*
*************************************************************************/

static VOID
UDFMultipleAsync(_In_ PIRP_CONTEXT IrpContext, _In_ ULONG RunCount, _In_ PIO_RUN IoRuns)
{
    PIO_STACK_LOCATION IrpSp;
    PMDL Mdl;
    PIRP Irp;
    PIRP MasterIrp;
    ULONG UnwindRunCount;
    PUDF_IO_CONTEXT Context = IrpContext->IoContext;
    PDEVICE_OBJECT TargetDevice = IrpContext->Vcb->TargetDeviceObject;
    BOOLEAN Wait = BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

    MasterIrp = IrpContext->Irp;
    ASSERT(Wait || Context->AllocatedContext);

    //
    //  Phase 1: Allocate associated IRPs and build partial MDLs.
    //  If any allocation fails, UDFFinishBuffers will clean up
    //  the ones already created (via SavedIrp).
    //

    for (UnwindRunCount = 0; UnwindRunCount < RunCount; UnwindRunCount++)
    {

        IoRuns[UnwindRunCount].SavedIrp = Irp =
            IoMakeAssociatedIrp(MasterIrp,
                                (CCHAR)(TargetDevice->StackSize + 1));

        if (Irp == NULL)
        {

            IrpContext->Irp->IoStatus.Information = 0;
            ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
        }

        //
        //  Allocate and build a partial MDL for the request.
        //

        // FatMultipleAsync uses the I/O manager's checked MDL allocator.
        // Do not bypass the target kernel's MDL-size limit with MmCreateMdl.
        Mdl = IoAllocateMdl(IoRuns[UnwindRunCount].TransferVirtualAddress,
                            IoRuns[UnwindRunCount].DiskByteCount,
                            FALSE, FALSE, Irp);
        if (!Mdl)
        {
            MasterIrp->IoStatus.Information = 0;
            ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
        }

        IoBuildPartialMdl(IoRuns[UnwindRunCount].TransferMdl,
                          Mdl,
                          IoRuns[UnwindRunCount].TransferVirtualAddress,
                          IoRuns[UnwindRunCount].DiskByteCount);

        //
        //  Get the first IRP stack location in the associated IRP.
        //

        IoSetNextIrpStackLocation(Irp);
        IrpSp = IoGetCurrentIrpStackLocation(Irp);

        IrpSp->MajorFunction = IrpContext->MajorFunction;
        IrpSp->Parameters.Read.Length = IoRuns[UnwindRunCount].DiskByteCount;
        IrpSp->Parameters.Read.ByteOffset.QuadPart = IoRuns[UnwindRunCount].DiskOffset;

        //
        //  Set the completion routine.
        //

        IoSetCompletionRoutine(Irp,
                               Wait ? UDFMultiSyncCompletionRoutine : UDFMultiAsyncCompletionRoutine,
                               Context,
                               TRUE,
                               TRUE,
                               TRUE);

        //
        //  Set up the next stack location for the disk driver.
        //

        IrpSp = IoGetNextIrpStackLocation(Irp);

        IrpSp->MajorFunction = IrpContext->MajorFunction;
        IrpSp->Parameters.Read.Length = IoRuns[UnwindRunCount].DiskByteCount;
        IrpSp->Parameters.Read.ByteOffset.QuadPart = IoRuns[UnwindRunCount].DiskOffset;
        IrpSp->Flags = 0;
        if (FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_OVERRIDE_VERIFY))
            SetFlag(IrpSp->Flags, SL_OVERRIDE_VERIFY_VOLUME);
        if (IrpContext->MajorFunction == IRP_MJ_WRITE &&
            FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH))
        {
            IrpSp->Flags |= SL_WRITE_THROUGH;
        }
    }

    //
    //  Initialise the I/O context counters.
    //

    // Reserve only after all child allocations succeed, before dispatch
    // can complete inline. A refusal leaves every child in SavedIrp for
    // the caller's existing unwind.
    if (!Wait)
    {
        NTSTATUS Status = UDFReferenceDirectRequest(
            IoGetCurrentIrpStackLocation(MasterIrp)->DeviceObject,
            IrpContext->MajorFunction, NULL, FALSE, &Context->DirectVolume);
        if (!NT_SUCCESS(Status))
            ExRaiseStatus(Status);
    }
    Context->IrpCount = RunCount;
    Context->MasterIrp = MasterIrp;
    Context->Status = STATUS_SUCCESS;

    if (Wait)
    {
        // Existing synchronous callback consumes its own child IRPs.
        MasterIrp->AssociatedIrp.IrpCount = 1;
    }
    else
    {
#if defined(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST) && UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST
        // As in the synchronous path, keep automatic associated-IRP
        // completion disabled. The final callback owns the master only
        // after every child and partial MDL has been explicitly retired.
        MasterIrp->AssociatedIrp.IrpCount = 1;
        Context->IrpContextFlags = IrpContext->Flags;
#else
        // FatMultipleAsync: the I/O manager consumes the children and
        // completes the master only after every child has completed.
        MasterIrp->AssociatedIrp.IrpCount = RunCount;
#endif
        MasterIrp->IoStatus.Status = STATUS_SUCCESS;
        IoMarkIrpPending(MasterIrp);
        if (FlagOn(Context->ResourceThreadId, 3))
        {
            if (Context->Resource)
                ExSetResourceOwnerPointer(Context->Resource, (PVOID)Context->ResourceThreadId);
            if (Context->Resource2)
                ExSetResourceOwnerPointer(Context->Resource2, (PVOID)Context->ResourceThreadId);
        }
    }

    //
    //  Phase 2: Dispatch all associated IRPs.
    //

    for (UnwindRunCount = 0; UnwindRunCount < RunCount; UnwindRunCount++)
    {

        Irp = IoRuns[UnwindRunCount].SavedIrp;
        IoRuns[UnwindRunCount].SavedIrp = NULL;

        // The last child may complete inline and release the master and
        // Context. Do not access either after issuing any child.
        (VOID) IoCallDriver(TargetDevice, Irp);
    }
}

/*************************************************************************
*
* Function: UDFWaitSync()
*
* Description:
*   Waits for the completion of one or more I/O requests started by
*   UDFSingleAsync or UDFMultipleAsync.
*
*************************************************************************/

static VOID
UDFWaitSync(_In_ PIRP_CONTEXT IrpContext)
{
    KeWaitForSingleObject(&IrpContext->IoContext->SyncEvent, Executive, KernelMode, FALSE, NULL);

    KeClearEvent(&IrpContext->IoContext->SyncEvent);
}

// -----------------------------------------------------------------------
//  Completion routines
// -----------------------------------------------------------------------

/*************************************************************************
*
* Function: UDFSingleSyncCompletionRoutine()
*
* Description:
*   Completion routine for a single synchronous I/O (UDFSingleAsync).
*   Zeros Information on error, signals the event.
*
*************************************************************************/

/* Share the existing UDF short-transfer policy across the FastFAT-style
 * completion paths. The lower driver must transfer the full physical run. */
static VOID
UDFCheckTransferCompletion(PIRP Irp, ULONG ExpectedByteCount)
{
    if (Irp->IoStatus.Status == STATUS_PENDING ||
        (NT_SUCCESS(Irp->IoStatus.Status) &&
         Irp->IoStatus.Information != ExpectedByteCount))
        Irp->IoStatus.Status = STATUS_IO_DEVICE_ERROR;
    if (!NT_SUCCESS(Irp->IoStatus.Status))
        Irp->IoStatus.Information = 0;
}

NTSTATUS
NTAPI
UDFSingleSyncCompletionRoutine(_In_ PDEVICE_OBJECT DeviceObject,
                               _In_ PIRP Irp,
                               _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    UDFCheckTransferCompletion(Irp, ((PUDF_IO_CONTEXT)Context)->ExpectedByteCount);

    KeSetEvent(&((PUDF_IO_CONTEXT)Context)->SyncEvent, 0, FALSE);

    return STATUS_MORE_PROCESSING_REQUIRED;
}

/*************************************************************************
*
* Function: UDFSingleAsyncCompletionRoutine()
*
* Description:
*   Completion routine for a single asynchronous I/O (UDFSingleAsync).
*   Sets Information, marks the IRP pending, releases the FCB resource,
*   and frees the IoContext.  The I/O manager will complete the IRP.
*
*************************************************************************/

/* Common final asynchronous result and resource release. This runs once,
 * either for the original IRP or for the last associated completion. */
static VOID
UDFFinishAsyncIo(PIRP Irp, PUDF_IO_CONTEXT IoContext)
{
    if (NT_SUCCESS(Irp->IoStatus.Status))
    {
        Irp->IoStatus.Information = IoContext->RequestedByteCount;
        if (!FlagOn(Irp->Flags, IRP_PAGING_IO) && IoContext->FileObject)
            SetFlag(IoContext->FileObject->Flags,
                    IoGetCurrentIrpStackLocation(Irp)->MajorFunction == IRP_MJ_READ ?
                    FO_FILE_FAST_IO_READ : FO_FILE_MODIFIED);
    }
    else
        Irp->IoStatus.Information = 0;

    if (IoContext->Resource2)
        ExReleaseResourceForThreadLite(IoContext->Resource2, IoContext->ResourceThreadId);
    if (IoContext->Resource)
        ExReleaseResourceForThreadLite(IoContext->Resource, IoContext->ResourceThreadId);

    if (IoContext->AllocatedContext)
        ExFreePoolWithTag(IoContext, 0);
}

#if defined(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST) && UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST
/* FatSingleAsyncCompletionRoutine reposts top-level VERIFY_REQUIRED IRPs
 * after releasing the old I/O context. UDF's post path is pageable and
 * assumes a critical region, so only attempt this at PASSIVE_LEVEL.
 * The incoming request already owns its locked MDL; a new FSP context
 * performs verification and retries synchronously in the existing path. */
static BOOLEAN
UDFTryRepostAsyncVerify(PIRP Irp, ULONG ContextFlags)
{
    PIRP_CONTEXT RetryContext = NULL;
    BOOLEAN Posted = FALSE;

    if (Irp->IoStatus.Status != STATUS_VERIFY_REQUIRED ||
        FlagOn(ContextFlags, UDF_IRP_CONTEXT_NOT_TOP_LEVEL |
                            IRP_CONTEXT_FLAG_OVERRIDE_VERIFY) ||
        FlagOn(Irp->Flags, IRP_PAGING_IO) || Irp->Cancel ||
        KeGetCurrentIrql() != PASSIVE_LEVEL || !Irp->MdlAddress ||
        IoGetCurrentIrpStackLocation(Irp)->MajorFunction != IRP_MJ_READ)
        return FALSE;

    FsRtlEnterFileSystem();
    _SEH2_TRY
    {
        RetryContext = UDFCreateIrpContext(Irp, TRUE);
        if (RetryContext)
        {
            // The original admission was top-level. The completion thread
            // may have an unrelated marker; do not inherit it on retry.
            ClearFlag(RetryContext->Flags, UDF_IRP_CONTEXT_NOT_TOP_LEVEL);
            Posted = (UDFFsdPostRequest(RetryContext, Irp) == STATUS_PENDING);
        }
    }
    _SEH2_EXCEPT(UDFExceptionFilter(RetryContext, _SEH2_GetExceptionInformation()))
    {
        // As with FastFAT, if allocation/pre-post fails, return the original
        // verification failure. A successfully queued IRP belongs to FSP.
        Posted = FALSE;
    }
    _SEH2_END;
    if (!Posted && RetryContext)
    {
        ClearFlag(RetryContext->Flags, IRP_CONTEXT_FLAG_MORE_PROCESSING);
        UDFCleanupIrpContext(RetryContext, FALSE);
    }
    FsRtlExitFileSystem();
    return Posted;
}
#endif

NTSTATUS
NTAPI
UDFSingleAsyncCompletionRoutine(_In_ PDEVICE_OBJECT DeviceObject,
                                _In_ PIRP Irp,
                                _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    PUDF_IO_CONTEXT IoContext = (PUDF_IO_CONTEXT)Context;
    PVOLUME_DEVICE_OBJECT DirectVolume = IoContext->DirectVolume;
    NTSTATUS CompletionStatus = STATUS_SUCCESS;
#if defined(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST) && UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST
    ULONG ContextFlags = IoContext->IrpContextFlags;
#endif

    UNREFERENCED_PARAMETER(DeviceObject);
    UDFCheckTransferCompletion(Irp, IoContext->ExpectedByteCount);
    IoMarkIrpPending(Irp);
    UDFFinishAsyncIo(Irp, IoContext);
#if defined(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST) && UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST
    if (UDFTryRepostAsyncVerify(Irp, ContextFlags))
        CompletionStatus = STATUS_MORE_PROCESSING_REQUIRED;
#endif
    // Keep admission open across verification repost; the queued request
    // takes over before we drop this reference. Completion may run at DPC
    // level; the last owner only queues the pageable dismount scan.
    UDFDereferenceDirectRequest(DirectVolume, TRUE);
    return CompletionStatus;
}

/* With verify repost disabled, use FastFAT's associated-IRP ownership.
 * With repost enabled, use the synchronous path's explicit child disposal
 * so there can be no remaining lower-stack ownership at master retry.
 * The shared context count protects publication of the master result. */
NTSTATUS
NTAPI
UDFMultiAsyncCompletionRoutine(_In_ PDEVICE_OBJECT DeviceObject,
                               _In_ PIRP Irp,
                               _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    PUDF_IO_CONTEXT IoContext = (PUDF_IO_CONTEXT)Context;

    UNREFERENCED_PARAMETER(DeviceObject);
    UDFCheckTransferCompletion(Irp, IoGetCurrentIrpStackLocation(Irp)->Parameters.Read.Length);
    if (!NT_SUCCESS(Irp->IoStatus.Status))
    {
#if defined(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST) && UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST
        NTSTATUS previous = InterlockedCompareExchange(&IoContext->Status,
                                                       Irp->IoStatus.Status, STATUS_SUCCESS);
        // A verification request must not hide an independent hard error.
        if (previous == STATUS_VERIFY_REQUIRED && Irp->IoStatus.Status != STATUS_VERIFY_REQUIRED)
            InterlockedCompareExchange(&IoContext->Status, Irp->IoStatus.Status, STATUS_VERIFY_REQUIRED);
#else
        InterlockedCompareExchange(&IoContext->Status, Irp->IoStatus.Status, STATUS_SUCCESS);
#endif
    }

#if defined(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST) && UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST
    // Retire the partial MDL before decrementing the private count. No
    // child can still reference the original MDL when the master is retried.
    IoFreeMdl(Irp->MdlAddress);
    IoFreeIrp(Irp);
#endif
    if (InterlockedDecrement(&IoContext->IrpCount) == 0)
    {
        PIRP MasterIrp = IoContext->MasterIrp;
        PVOLUME_DEVICE_OBJECT DirectVolume = IoContext->DirectVolume;
#if defined(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST) && UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST
        ULONG ContextFlags = IoContext->IrpContextFlags;
        MasterIrp->AssociatedIrp.IrpCount = 0;
#endif
        MasterIrp->IoStatus.Status = IoContext->Status;
        UDFFinishAsyncIo(MasterIrp, IoContext);
#if defined(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST) && UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST
        if (!UDFTryRepostAsyncVerify(MasterIrp, ContextFlags))
            IoCompleteRequest(MasterIrp, IO_DISK_INCREMENT);
#endif
        UDFDereferenceDirectRequest(DirectVolume, TRUE);
    }
#if defined(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST) && UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST
    return STATUS_MORE_PROCESSING_REQUIRED;
#else
    return STATUS_SUCCESS;
#endif
}

/*************************************************************************
*
* Function: UDFMultiSyncCompletionRoutine()
*
* Description:
*   Completion routine for associated IRPs (UDFMultipleAsync).
*   Records the first error, frees the MDL and IRP, and signals
*   the event when all associated IRPs have completed.
*
*************************************************************************/

NTSTATUS
NTAPI
UDFMultiSyncCompletionRoutine(_In_ PDEVICE_OBJECT DeviceObject,
                              _In_ PIRP Irp,
                              _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    PUDF_IO_CONTEXT IoContext = (PUDF_IO_CONTEXT)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    //
    //  Record the first error.
    //

    /* Our own stack retains this run's physical length while the lower
     * stack is used by the target device. Runs can complete out of order. */
    UDFCheckTransferCompletion(Irp, IoGetCurrentIrpStackLocation(Irp)->Parameters.Read.Length);
    if (!NT_SUCCESS(Irp->IoStatus.Status))
        InterlockedCompareExchange(&IoContext->Status, Irp->IoStatus.Status, STATUS_SUCCESS);

    //
    //  Free the MDL and IRP — IoCompleteRequest won't do this
    //  because we return STATUS_MORE_PROCESSING_REQUIRED.
    //

    IoFreeMdl(Irp->MdlAddress);
    IoFreeIrp(Irp);

    if (InterlockedDecrement(&IoContext->IrpCount) == 0)
    {

        //
        //  All associated IRPs done — propagate status to master.
        //

        IoContext->MasterIrp->IoStatus.Status = IoContext->Status;
        if (!NT_SUCCESS(IoContext->Status))
            IoContext->MasterIrp->IoStatus.Information = 0;
        KeSetEvent(&IoContext->SyncEvent, 0, FALSE);
    }

    return STATUS_MORE_PROCESSING_REQUIRED;
}

/*

 Function: UDFPerformDevIoCtrl()

 Description:
    UDF FSD will invoke this rotine to send IOCTL's to physical
    device

 Return Value: STATUS_SUCCESS/Error

*/
NTSTATUS
UDFPerformDevIoCtrl(IN ULONG IoControlCode,
                    IN PDEVICE_OBJECT DeviceObject,
                    IN PVOID InputBuffer,
                    IN ULONG InputBufferLength,
                    OUT PVOID OutputBuffer,
                    IN ULONG OutputBufferLength,
                    IN BOOLEAN OverrideVerify,
                    OUT PIO_STATUS_BLOCK Iosb OPTIONAL)
{
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;
    IO_STATUS_BLOCK LocalIosb;
    PIO_STATUS_BLOCK IosbToUse = &LocalIosb;

    PAGED_CODE();

    // Check if the user gave us an Iosb.

    if (ARGUMENT_PRESENT(Iosb))
    {

        IosbToUse = Iosb;
    }

    IosbToUse->Status = STATUS_PENDING;
    IosbToUse->Information = 0;

    // Initialize the event.

    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    // Attempt to allocate the IRP.  If unsuccessful, raise
    // STATUS_INSUFFICIENT_RESOURCES.

    Irp = IoBuildDeviceIoControlRequest(IoControlCode,
                                        DeviceObject,
                                        InputBuffer,
                                        InputBufferLength,
                                        OutputBuffer,
                                        OutputBufferLength,
                                        FALSE,
                                        &Event,
                                        IosbToUse);

    if (!Irp)
    {
        IosbToUse->Status = STATUS_INSUFFICIENT_RESOURCES;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (OverrideVerify)
    {

        SetFlag(IoGetNextIrpStackLocation(Irp)->Flags, SL_OVERRIDE_VERIFY_VOLUME);
    }

    Status = IoCallDriver(DeviceObject, Irp);

    // We check for device not ready by first checking Status
    // and then if status pending was returned, the Iosb status
    // value.

    if (Status == STATUS_PENDING)
    {

        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IosbToUse->Status;
    }
    else if (NT_SUCCESS(Status))
    {
        // A completed request must also have a terminal I/O status.
        Status = IosbToUse->Status;
    }

    // The stack event and IOSB belong to this synchronous call. Never
    // expose a pending completion or an impossible successful output size.
    if (Status == STATUS_PENDING ||
        (NT_SUCCESS(Status) && IosbToUse->Information > OutputBufferLength))
    {
        Status = STATUS_IO_DEVICE_ERROR;
        IosbToUse->Information = 0;
    }
    if (IosbToUse->Status == STATUS_PENDING)
        IosbToUse->Information = 0;
    IosbToUse->Status = Status;
    return Status;
} // end UDFPerformDevIoCtrl()

/*************************************************************************
*
* Paging file support. Its blocks are recorded once, when its size is set,
* so that paging writes never change metadata; its paging I/O then goes
* straight to those blocks without taking any file system lock, as the
* memory manager may page while other threads hold them.
*
*************************************************************************/

NTSTATUS
UDFPreparePagingFile(_In_ PIRP_CONTEXT IrpContext, _In_ PFCB Fcb)
{
    LONGLONG offset = 0, size = Fcb->Header.FileSize.QuadPart;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG chunk;

    // FastFAT requires the entire paging file to be addressable before
    // issuing paging I/O. Reject an unsupported range before changing
    // any of the chunks, not when the last chunk reaches conversion.
    if (Fcb->Vcb->SectorShift >= 32 || !Fcb->Vcb->SectorSize ||
        Fcb->Vcb->SectorSize != (1UL << Fcb->Vcb->SectorShift) || size < 0 ||
        size > MAXLONGLONG - (Fcb->Vcb->SectorSize - 1))
        return STATUS_INVALID_PARAMETER;
    size = UdfSectorAlign(Fcb->Vcb, size);
    if (size && (ULONGLONG)((size - 1) >> Fcb->Vcb->SectorShift) > MAXULONG)
        return STATUS_INVALID_PARAMETER;
    UDFAcquirePagingIoExclusive(IrpContext, Fcb);
    _SEH2_TRY
    {
        while (offset < size && NT_SUCCESS(status))
        {
            chunk = (ULONG)min(size - offset, (LONGLONG)(64 * 1024 * 1024));
            status = UDFConvertToRecorded(IrpContext, Fcb, offset, chunk);
            if (status == STATUS_PENDING)
                status = STATUS_IO_DEVICE_ERROR;
            if (NT_SUCCESS(status))
                offset += chunk;
        }
    }
    _SEH2_FINALLY
    {
        UDFReleasePagingIo(IrpContext, Fcb);
    }
    _SEH2_END;
    if (NT_SUCCESS(status))
        status = UDFFlushFile__(IrpContext, Fcb->Vcb, Fcb->FileInfo, 0);
    return status == STATUS_PENDING ? STATUS_IO_DEVICE_ERROR : status;
}

NTSTATUS
UDFPagingFileIo(_In_ PIRP_CONTEXT IrpContext,
                _In_ PFCB Fcb,
                _In_ LONGLONG StartingOffset,
                _In_ ULONG ByteCount)
{
    struct UDF_IO_CONTEXT ioContext;
    LONGLONG size = Fcb->Header.FileSize.QuadPart;
    ULONG RequestedByteCount = ByteCount;
    ULONG LogicalByteCount;
    NTSTATUS status;

    IrpContext->Irp->IoStatus.Information = 0;
    if (Fcb->Vcb->SectorShift >= 32 || !Fcb->Vcb->SectorSize ||
        Fcb->Vcb->SectorSize != (1UL << Fcb->Vcb->SectorShift) || size < 0)
        return STATUS_INVALID_PARAMETER;
    if (StartingOffset < 0 || StartingOffset >= size || !ByteCount)
        return StartingOffset < 0 ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
    LogicalByteCount = (ULONG)min((LONGLONG)ByteCount, size - StartingOffset);
    if (LogicalByteCount > MAXULONG - (Fcb->Vcb->SectorSize - 1))
        return STATUS_INVALID_PARAMETER;
    ByteCount = UdfSectorAlign(Fcb->Vcb, LogicalByteCount);
    if (ByteCount > RequestedByteCount)
        return STATUS_INVALID_PARAMETER;
    if (UdfSectorOffset(Fcb->Vcb, StartingOffset) || UdfSectorOffset(Fcb->Vcb, ByteCount))
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&ioContext, sizeof(ioContext));
    KeInitializeEvent(&ioContext.SyncEvent, NotificationEvent, FALSE);
    IrpContext->IoContext = &ioContext;
    ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO);
    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    _SEH2_TRY
    {
        status = UDFNonCachedIo(IrpContext, Fcb, StartingOffset, ByteCount);
    }
    _SEH2_FINALLY
    {
        // Never leave the IRP context referring to expired stack storage.
        IrpContext->IoContext = NULL;
    }
    _SEH2_END;
    if (status == STATUS_PENDING ||
        (NT_SUCCESS(status) && IrpContext->Irp->IoStatus.Information != ByteCount))
        status = STATUS_IO_DEVICE_ERROR;
    IrpContext->Irp->IoStatus.Information = NT_SUCCESS(status) ? LogicalByteCount : 0;
    return status;
}

/* Adapted from the supplied FastFAT FatNonCachedIo buffer/run accounting
 * (Microsoft Corporation, 1989-2000). The UDF bitmap has exactly one MCB
 * run, installed at stream construction; keep physical UDF I/O so integrity,
 * sparing and metadata mirror ordering are preserved. */
NTSTATUS
UDFBitmapPagingIo(PIRP_CONTEXT IrpContext, PFCB Fcb,
                  LONGLONG StartingOffset, ULONG ByteCount)
{
    PIRP Irp = IrpContext->Irp;
    PVCB Vcb = Fcb->Vcb;
    BOOLEAN IsWrite = (IrpContext->MajorFunction == IRP_MJ_WRITE);
    LONGLONG Vbn, Psn, SectorCount;
    LONGLONG AllocationSize = Fcb->Header.AllocationSize.QuadPart;
    ULONG Sectors;
    PVOID Buffer;
    NTSTATUS Status;
    SIZE_T WrittenBytes = 0;

    PAGED_CODE();
    Irp->IoStatus.Information = 0;
    if (!ByteCount)
        return STATUS_SUCCESS;

    // Do not round a transfer beyond the caller's buffer. Cache Manager
    // paging I/O may include sector padding up to AllocationSize, not beyond.
    if (Vcb->SectorShift >= 32 || !Vcb->SectorSize ||
        Vcb->SectorSize != (1UL << Vcb->SectorShift) || StartingOffset < 0 ||
        StartingOffset > AllocationSize || ByteCount > AllocationSize - StartingOffset ||
        UdfSectorOffset(Vcb, StartingOffset) || UdfSectorOffset(Vcb, ByteCount))
        return STATUS_INVALID_PARAMETER;

    Vbn = StartingOffset >> Vcb->SectorShift;
    Sectors = ByteCount >> Vcb->SectorShift;
    if (!Sectors || !FsRtlLookupLargeMcbEntry(&Vcb->BitmapMcb, Vbn, &Psn,
                                             &SectorCount, NULL, NULL, NULL) ||
        Psn < 0 || Psn > MAXULONG || SectorCount < Sectors ||
        Sectors - 1 > MAXULONG - Psn)
        return STATUS_NONEXISTENT_SECTOR;

    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    Status = UDFLockUserBuffer(IrpContext, ByteCount,
                               IsWrite ? IoReadAccess : IoWriteAccess);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Irp->MdlAddress || ByteCount > MmGetMdlByteCount(Irp->MdlAddress))
        return STATUS_INVALID_USER_BUFFER;
    Buffer = UDFMapUserBuffer(Irp);
    if (!Buffer)
        return STATUS_INVALID_USER_BUFFER;

    _SEH2_TRY
    {
        if (IsWrite)
        {
            Status = UDFWriteSectors(IrpContext, Vcb, TRUE, (ULONG)Psn,
                                     Sectors, FALSE, (PCHAR)Buffer, &WrittenBytes);
            if (NT_SUCCESS(Status) && WrittenBytes != ByteCount)
                Status = STATUS_IO_DEVICE_ERROR;
        }
        else
        {
            // UDFReadSectors already rejects short lower-device transfers.
            Status = UDFReadSectors(IrpContext, Vcb, FALSE, (ULONG)Psn,
                                    Sectors, FALSE, (PCHAR)Buffer);
        }
    }
    _SEH2_FINALLY
    {
        UDFUnlockCallersBuffer(IrpContext, Irp, Buffer);
    }
    _SEH2_END;
    if (Status == STATUS_PENDING)
        Status = STATUS_IO_DEVICE_ERROR;
    if (NT_SUCCESS(Status))
        Irp->IoStatus.Information = ByteCount;
    return Status;
}

/* Adapted from the supplied FastFAT source (Microsoft Corporation, 1989-2000). */
/*************************************************************************
*
* Function: UDFMapUserBuffer()
*
* Description:
*   Obtain a pointer to the caller's buffer.
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: STATUS_SUCCESS/Error
*
*************************************************************************/
PVOID
UDFMapUserBuffer(PIRP Irp)
{
    PAGED_CODE();

    // If there is no Mdl, then we must be in the Fsd, and we can simply
    // return the UserBuffer field from the Irp.

    if (Irp->MdlAddress == NULL)
    {

        return Irp->UserBuffer;
    }
    else
    {

        PVOID Address =
            MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority | MdlMappingNoExecute);

        if (Address == NULL)
        {

            ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
        }

        return Address;
    }

} // end UDFMapUserBuffer()

/*************************************************************************
*
* Function: UDFLockUserBuffer()
*
* Description:
*   Obtain a MDL that describes the buffer. Lock pages for I/O
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: STATUS_SUCCESS/Error
*
*************************************************************************/
NTSTATUS
UDFLockUserBuffer(PIRP_CONTEXT IrpContext, ULONG BufferLength, LOCK_OPERATION LockOperation)
{
    NTSTATUS RC = STATUS_SUCCESS;
    PMDL Mdl = NULL;

    PAGED_CODE();

    ASSERT_IRP_CONTEXT(IrpContext);
    ASSERT_IRP(IrpContext->Irp);

    // Is a MDL already present in the IRP
    if (!IrpContext->Irp->MdlAddress)
    {

        // FatLockUserBuffer: IoAllocateMdl attaches the checked allocation
        // to the IRP. Respect the target kernel's representable MDL size.
        Mdl = IoAllocateMdl(IrpContext->Irp->UserBuffer, BufferLength,
                            FALSE, FALSE, IrpContext->Irp);
        if (!Mdl)
            return STATUS_INSUFFICIENT_RESOURCES;

        // Probe and lock the pages described by the MDL
        // We could encounter an exception doing so, swallow the exception
        // NOTE: The exception could be due to an unexpected (from our
        // perspective), invalidation of the virtual addresses that comprise
        // the passed in buffer

        _SEH2_TRY
        {

            MmProbeAndLockPages(Mdl, IrpContext->Irp->RequestorMode, LockOperation);

            IrpContext->Irp->MdlAddress = Mdl;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {

            NTSTATUS Status = _SEH2_GetExceptionCode();

            IoFreeMdl(Mdl);
            IrpContext->Irp->MdlAddress = NULL;
            // FatLockUserBuffer preserves expected exceptions. UDFS callers
            // consume NTSTATUS rather than requiring the helper to raise.
            RC = FsRtlIsNtstatusExpected(Status) ? Status : STATUS_INVALID_USER_BUFFER;
        }
        _SEH2_END;
    }

    if (NT_SUCCESS(RC) && (!IrpContext->Irp->MdlAddress ||
        BufferLength > MmGetMdlByteCount(IrpContext->Irp->MdlAddress)))
        RC = STATUS_INVALID_USER_BUFFER;

    return (RC);
} // end UDFLockUserBuffer()

