////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*************************************************************************
*
* File: Write.cpp
*
* Module: UDF File System Driver (Kernel mode execution only)
*
* Description:
*   Contains code to handle the "Write" dispatch entry point.
*
*************************************************************************/

#include "udffs.h"

// define the file specific bug-check id
#define UDF_BUG_CHECK_ID UDF_FILE_WRITE

/*************************************************************************
*
* Function: UDFCommonWrite()
*
* Description:
*   The actual work is performed here. This routine may be invoked in one'
*   of the two possible contexts:
*   (a) in the context of a system worker thread
*   (b) in the context of the original caller
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: STATUS_SUCCESS/Error
*
*************************************************************************/
/* FatCommonWrite checks write protection after verifying the volume.
 * Preserve UDF's distinct read-only and dirty-volume error statuses. */
static NTSTATUS
UDFCheckUserWriteVolume(PVCB Vcb, BOOLEAN PagingIo)
{
    NTSTATUS Status = UDFVolumeWriteFailureStatus(Vcb);
    if (!NT_SUCCESS(Status))
        return Status;
    if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY))
    {
        if (FlagOn(Vcb->VcbState, VCB_STATE_MEDIA_WRITE_PROTECT))
            return STATUS_MEDIA_WRITE_PROTECTED;
        if (PagingIo)
            return STATUS_FILE_INVALID;
        return FlagOn(Vcb->VcbState, VCB_STATE_MOUNTED_DIRTY) ?
            STATUS_VOLUME_DIRTY : STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

static BOOLEAN
UDFWriteSizeTupleValid(PFCB Fcb)
{
    return Fcb->Header.ValidDataLength.QuadPart >= 0 &&
           Fcb->Header.FileSize.QuadPart >= Fcb->Header.ValidDataLength.QuadPart &&
           Fcb->Header.AllocationSize.QuadPart >= Fcb->Header.FileSize.QuadPart;
}

/* FatCommonWrite posts before extending EOF/VDL when it cannot wait.
 * UDF does not implement FAT's allocation rollback: a retry must not
 * follow an append or cache initialization that changed file state. */
static BOOLEAN
UDFCachedWriteNeedsWait(PFILE_OBJECT FileObject, PFCB Fcb,
                        LONGLONG StartingOffset, ULONG ByteCount,
                        BOOLEAN WriteToEOF, BOOLEAN WriteThrough)
{
    return WriteToEOF || WriteThrough || !FileObject->PrivateCacheMap ||
        StartingOffset < 0 || StartingOffset > Fcb->Header.ValidDataLength.QuadPart ||
        ByteCount > Fcb->Header.ValidDataLength.QuadPart - StartingOffset;
}

NTSTATUS
UDFCommonWrite(PIRP_CONTEXT IrpContext, PIRP Irp)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    LONGLONG StartingOffset;
    ULONG ByteCount;
    ULONG TruncatedLength;
    SIZE_T NumberBytesWritten = 0;
    PFILE_OBJECT FileObject = NULL;
    TYPE_OF_OPEN TypeOfOpen;
    PFCB Fcb = NULL;
    PCCB Ccb = NULL;
    PVCB Vcb = NULL;
    PVOID SystemBuffer = NULL;

    LONGLONG ASize;
    LONGLONG OldVDL;

    BOOLEAN PagingIoResourceAcquired = FALSE;
    BOOLEAN MainResourceAcquired = FALSE;
    BOOLEAN VcbAcquired = FALSE;
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
    BOOLEAN CowPagingHeld = FALSE;
#endif

    BOOLEAN Wait = FALSE;
    BOOLEAN PagingIo = FALSE;
    BOOLEAN NonCachedIo = FALSE;
    BOOLEAN SynchronousIo = FALSE;
    BOOLEAN IsLazyWriteThread = FALSE;
    BOOLEAN WriteToEOF = FALSE;
    BOOLEAN ZeroBlock = FALSE;
    BOOLEAN ZeroBlockDone = FALSE;
    BOOLEAN PreviouslyNoReplay;
    struct UDF_IO_CONTEXT LocalIoContext;

    // Examine our input parameters to determine if this is noncached and/or
    // a paging io operation.

    Wait = BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    PagingIo = FlagOn(Irp->Flags, IRP_PAGING_IO);
    NonCachedIo = FlagOn(Irp->Flags, IRP_NOCACHE);
    SynchronousIo = FlagOn(IrpSp->FileObject->Flags, FO_SYNCHRONOUS_IO);

    FileObject = IrpSp->FileObject;

    // Extract and decode the file object.

    TypeOfOpen = UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb);

    if (TypeOfOpen != UserFileOpen && TypeOfOpen != UserVolumeOpen &&
        (TypeOfOpen != StreamFileOpen || !NonCachedIo || !PagingIo))
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_DEVICE_REQUEST);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    Vcb = Fcb->Vcb;

    StartingOffset = IrpSp->Parameters.Write.ByteOffset.QuadPart;
    ByteCount = IrpSp->Parameters.Write.Length;
    Irp->IoStatus.Information = 0;

    // FatCommonWrite: only the all-ones offset requests an append.
    // Resolve it under the main FCB resource, not before acquisition.
    WriteToEOF = (StartingOffset == -1);
    if (ByteCount == 0)
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }
    if ((WriteToEOF && (PagingIo || TypeOfOpen != UserFileOpen)) ||
        (!WriteToEOF && (StartingOffset < 0 || ByteCount > MAXLONGLONG - StartingOffset)))
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    // FatCommonWrite's MDL preparation is a separate path. UDF has no
    // equivalent integrity/extent transaction, so reject before deferral,
    // bitmap/raw dispatch or any metadata mutation. Completion is dispatched
    // separately by UDFDispatchRequest.
    if (FlagOn(IrpContext->MinorFunction, IRP_MN_MDL))
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    // Raw volume access must never enter cache-manager write deferral.
    if (TypeOfOpen == UserVolumeOpen)
        NonCachedIo = TRUE;

    // Handle bitmap internal stream PagingIo (generated by Cache Manager flush)
    // Must be before ASSERT_CCB — bitmap stream has no Ccb.

    if (TypeOfOpen == StreamFileOpen && PagingIo &&
        Fcb->FcbNonpaged == &Vcb->BitmapNonpaged)
    {
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY);
        Status = UDFBitmapPagingIo(IrpContext, Fcb, StartingOffset, ByteCount);
        Status = UDFNormalizeWriteRetryStatus(IrpContext->Flags, Status);
        if (!NT_SUCCESS(Status))
            Irp->IoStatus.Information = 0;
        UDFCompleteRequest(IrpContext, Irp, Status);
        return Status;
    }

    ASSERT_CCB(Ccb);
    ASSERT_FCB(Fcb);
    ASSERT_VCB(Vcb);

    // Check if this volume has already been shut down.  If it has, fail
    // this write request.

    if (FlagOn(Vcb->VcbState, VCB_STATE_SHUTDOWN))
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_TOO_LATE);
        return STATUS_TOO_LATE;
    }

    if (TypeOfOpen != UserVolumeOpen)
    {
        Status = UDFCheckUserWriteVolume(Vcb, PagingIo);
        if (!NT_SUCCESS(Status))
        {
            UDFCompleteRequest(IrpContext, Irp, Status);
            return Status;
        }
    }

    // Paging file writes go straight to its recorded blocks, with no locks.
    if (PagingIo && TypeOfOpen == UserFileOpen && FlagOn(Fcb->FcbState, UDF_FCB_PAGING_FILE))
    {

        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY);
        Status = UDFPagingFileIo(IrpContext,
                                 Fcb,
                                 IrpSp->Parameters.Write.ByteOffset.QuadPart,
                                 IrpSp->Parameters.Write.Length);
        Status = UDFNormalizeWriteRetryStatus(IrpContext->Flags, Status);
        if (!NT_SUCCESS(Status))
            Irp->IoStatus.Information = 0;
        UDFCompleteRequest(IrpContext, Irp, Status);
        return Status;
    }

    // If this is async paging io then check if we are being called by the mapped page writer.
    // Convert it back to synchronous if not.

    if (!Wait && PagingIo)
    {

        Wait = TRUE;
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    }

    // UDF's noncached write path is synchronous. Post before changing
    // allocation, valid-data length or on-disk integrity state.
    if (NonCachedIo && !Wait)
        return UDFFsdPostRequest(IrpContext, Irp);

    // Resolve a nonwaiting append only in the waiting worker. Retrying an
    // append after publishing EOF could otherwise select a different offset.
    if (WriteToEOF && !Wait)
        return UDFFsdPostRequest(IrpContext, Irp);

    // See if we have to defer the write.

    if (!NonCachedIo &&
        !CcCanIWrite(FileObject,
                     ByteCount,
                     (BOOLEAN)(Wait && !BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_IN_FSP)),
                     BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_DEFERRED_WRITE)))
    {

        BOOLEAN Retrying = BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_DEFERRED_WRITE);

        UDFPrePostIrp(IrpContext, Irp);

        Status = UDFReserveDeferredWrite(IrpContext);
        if (!NT_SUCCESS(Status))
        {
            // PrePostIrp already marked this request pending.
            Irp->IoStatus.Information = 0;
            UDFCompleteRequest(IrpContext, Irp, Status);
            return STATUS_PENDING;
        }
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_DEFERRED_WRITE);

        // Do not touch either context after handing ownership to Cc.
        CcDeferWrite(FileObject, UDFDeferredWriteCallBack, IrpContext, Irp, ByteCount, Retrying);
        return STATUS_PENDING;
    }

    _SEH2_TRY
    {
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
        // Do not wait or repost with a Cache Manager-owned FCB resource.
        // Reject before any write mutation if a COW transition is active.
        if (PagingIo && TypeOfOpen != UserVolumeOpen)
        {
            CowPagingHeld = UDFCowPagingEnter(Vcb);
            if (!CowPagingHeld)
                try_return(Status = STATUS_DEVICE_BUSY);
        }
#endif

        // **********
        // Is this a write of the volume itself ?
        // **********
        if (Fcb == Fcb->Vcb->VolumeDasdFcb)
        {
            if (!Wait)
                try_return(Status = STATUS_PENDING);

            // FatCommonWrite checks visible-volume bounds. Preserve UDF's
            // stronger policy of requiring a locked volume for raw writes.
            UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
            VcbAcquired = TRUE;
            if (FlagOn(Vcb->VcbState, VCB_STATE_SHUTDOWN))
                try_return(Status = STATUS_TOO_LATE);
            if (!(Vcb->VcbState & VCB_STATE_LOCKED) ||
                Vcb->VolumeLockFileObject != FileObject)
                try_return(Status = STATUS_ACCESS_DENIED);

            // FatCommonWrite verifies a raw handle unless it initiated a
            // dismount or FORMAT UNIT. Keep UDF's stricter volume-lock policy.
            if (FlagOn(FileObject->Flags, FO_CLEANUP_COMPLETE))
                try_return(Status = STATUS_FILE_CLOSED);
            if (!FlagOn(Ccb->Flags, CCB_FLAG_DISMOUNT_ON_CLOSE | CCB_FLAG_SENT_FORMAT_UNIT))
                UDFVerifyFcbOperation(IrpContext, Fcb, Ccb);

            Status = UDFClampDasdTransfer(Fcb, Ccb, StartingOffset, &ByteCount, TRUE);
            if (!NT_SUCCESS(Status) || ByteCount == 0)
                try_return(Status);

            // UDFReadWriteSectors uses 32-bit logical sector addresses.
            // Do not silently round or wrap them on extended DASD writes.
            if ((StartingOffset & (Vcb->SectorSize - 1)) || (ByteCount & (Vcb->SectorSize - 1)) ||
                ((StartingOffset + ByteCount - 1) >> Vcb->SectorShift) > MAXULONG)
                try_return(Status = STATUS_INVALID_PARAMETER);

            // Probe before flushing or changing media identity.
            if (!NT_SUCCESS(Status = UDFLockUserBuffer(IrpContext, ByteCount, IoReadAccess)))
                try_return(Status);
            SystemBuffer = UDFMapUserBuffer(Irp);
            if (!SystemBuffer)
                try_return(Status = STATUS_INVALID_USER_BUFFER);

            // I dislike writing to mounted media too, but M$ has another
            // point of view...
            if (Vcb->VcbCondition == VcbMounted)
            {
                // flush system cache
                Status = UDFFlushVolume(IrpContext, Vcb, 0);
                if (!NT_SUCCESS(Status))
                    try_return(Status);
            }

            /* A raw writer can replace FE bytes outside their Dloc owner.
             * Conservatively disable cleanup coalescing until remount. */
            SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY);
            InterlockedExchange(&Vcb->DirectoryFECheckpointDisabled, TRUE);
            // Make sure, that volume will never be quick-remounted
            // It is very important for ChkUdf utility.
            Vcb->SerialNumber--;
            // Perform actual Write
            Status = UDFReadWriteSectors(IrpContext,
                                         Vcb,
                                         StartingOffset,
                                         ByteCount,
                                         TRUE,
                                         SystemBuffer,
                                         TRUE);
            NumberBytesWritten = NT_SUCCESS(Status) ? ByteCount : 0;
            UDFUnlockCallersBuffer(IrpContext, Irp, SystemBuffer);
            try_return(Status);
        }

        /* A full volume flush owns the VCB exclusively through its CLOSED
         * LVID commit. Block new user writes before taking any FCB lock;
         * paging writes are drained by that flush and may arrive with an FCB
         * resource already held by Cache Manager. */
        if (!PagingIo)
        {
            UDFAcquireVcbShared(IrpContext, Vcb, FALSE);
            VcbAcquired = TRUE;
            // Shutdown or a read-only transition may have occurred while
            // this request waited for the VCB resource.
            if (FlagOn(Vcb->VcbState, VCB_STATE_SHUTDOWN))
                try_return(Status = STATUS_TOO_LATE);
            Status = UDFCheckUserWriteVolume(Vcb, FALSE);
            if (!NT_SUCCESS(Status))
                try_return(Status);
        }

        TruncatedLength = ByteCount;

        // Serialize append offset selection with other extensions, following
        // FatCommonWrite. UDF's raw volume path above is separate.
        if (WriteToEOF)
        {
            // Never attempt a recursive shared-to-exclusive upgrade.
            if (ExIsResourceAcquiredSharedLite(&Fcb->FcbNonpaged->FcbResource) &&
                !ExIsResourceAcquiredExclusiveLite(&Fcb->FcbNonpaged->FcbResource))
                try_return(Status = STATUS_CANT_WAIT);
            UDFAcquireFcbExclusive(IrpContext, Fcb, FALSE);
            MainResourceAcquired = TRUE;
            StartingOffset = Fcb->Header.FileSize.QuadPart;
            if (StartingOffset < 0 || ByteCount > MAXLONGLONG - StartingOffset)
                try_return(Status = STATUS_DISK_FULL);
        }

        // Determine if we were called by the lazywriter.

        IsLazyWriteThread = (Fcb->LazyWriteThread == PsGetCurrentThread());

        // Acquire the appropriate FCB resource
        if (PagingIo)
        {

            // For PagingIo: FcbResource already acquired by UDFAcqLazyWrite/UDFFastIoAcqModWrite
            // callback before this function is called

            Wait = TRUE;

            if (Fcb->FcbState & UDF_FCB_EMBEDDED_DATA)
            {
                ASSERT_EXCLUSIVE_FCB(Fcb);
            }
            else
            {
                ASSERT_SHARED_FCB(Fcb);
            }

            ASSERT(NonCachedIo);
        }
        else
        {
            // FastFAT serializes noncached writes against cache coherency.
            // UDF can initialize a cache map during a shared cached write,
            // so stabilize the section state with exclusive main ownership.
            if (NonCachedIo)
            {
                if (!MainResourceAcquired)
                {
                    if (ExIsResourceAcquiredSharedLite(&Fcb->FcbNonpaged->FcbResource) &&
                        !ExIsResourceAcquiredExclusiveLite(&Fcb->FcbNonpaged->FcbResource))
                        try_return(Status = STATUS_CANT_WAIT);
                    if (!UDFAcquireResourceExclusive(&Fcb->FcbNonpaged->FcbResource, Wait))
                        try_return(Status = STATUS_PENDING);
                    MainResourceAcquired = TRUE;
                }
            }
            else
            {
                if (!MainResourceAcquired)
                {
                    UDF_CHECK_PAGING_IO_RESOURCE(Fcb);
                    // CcCopyWrite may synchronously flush this same file through
                    // UDFFastIoAcqCcFlush. Embedded data shares its ICB sector
                    // with metadata, so that callback requires the FCB exclusive.
                    // Holding it shared here would deadlock on a recursive upgrade.
                    if (Fcb->FcbState & UDF_FCB_EMBEDDED_DATA)
                    {
                        if (ExIsResourceAcquiredSharedLite(&Fcb->FcbNonpaged->FcbResource) &&
                            !ExIsResourceAcquiredExclusiveLite(&Fcb->FcbNonpaged->FcbResource))
                            try_return(Status = STATUS_CANT_WAIT);
                        if (!UDFAcquireResourceExclusive(&Fcb->FcbNonpaged->FcbResource, Wait))
                        {
                            try_return(Status = STATUS_PENDING);
                        }
                    }
                    else
                    {
                        if (!UDFAcquireResourceShared(&Fcb->FcbNonpaged->FcbResource, Wait))
                        {
                            try_return(Status = STATUS_PENDING);
                        }
                        // Recheck under the lock in case the storage mode changed
                        // while we waited. Never upgrade a held shared resource.
                        if (Fcb->FcbState & UDF_FCB_EMBEDDED_DATA)
                        {
                            UDFReleaseResource(&Fcb->FcbNonpaged->FcbResource);
                            if (ExIsResourceAcquiredSharedLite(&Fcb->FcbNonpaged->FcbResource) &&
                                !ExIsResourceAcquiredExclusiveLite(&Fcb->FcbNonpaged->FcbResource))
                                try_return(Status = STATUS_CANT_WAIT);
                            if (!UDFAcquireResourceExclusive(&Fcb->FcbNonpaged->FcbResource, Wait))
                            {
                                try_return(Status = STATUS_PENDING);
                            }
                        }
                    }
                    MainResourceAcquired = TRUE;
                }
            }
        }

        // Check the size tuple before any cached-write admission decision.
        // The main resource stabilizes EOF against ordinary extensions.
        if (!PagingIo && TypeOfOpen == UserFileOpen && !UDFWriteSizeTupleValid(Fcb))
            try_return(Status = STATUS_FILE_CORRUPT_ERROR);

        if (!NonCachedIo && !Wait &&
            UDFCachedWriteNeedsWait(FileObject, Fcb, StartingOffset, ByteCount,
                                    WriteToEOF,
                                    BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH)))
            try_return(Status = STATUS_PENDING);

        // FastFAT rechecks file size/VDL after acquiring the resource and
        // takes exclusive ownership for extension. Keep UDF's paging-writer
        // callback ownership; ordinary cached in-range writes can remain shared.
        if (!PagingIo && MainResourceAcquired &&
            !ExIsResourceAcquiredExclusiveLite(&Fcb->FcbNonpaged->FcbResource) &&
            StartingOffset + ByteCount > Fcb->Header.ValidDataLength.QuadPart)
        {
            UDFReleaseFcb(IrpContext, Fcb);
            MainResourceAcquired = FALSE;
            if (ExIsResourceAcquiredSharedLite(&Fcb->FcbNonpaged->FcbResource))
                try_return(Status = STATUS_CANT_WAIT);
            UDFAcquireFcbExclusive(IrpContext, Fcb, FALSE);
            MainResourceAcquired = TRUE;
            // The size tuple may have changed while main ownership was dropped.
            if (TypeOfOpen == UserFileOpen && !UDFWriteSizeTupleValid(Fcb))
                try_return(Status = STATUS_FILE_CORRUPT_ERROR);
        }

        // Paging I/O cannot extend file size. Prune under resource ownership.
        if (PagingIo)
        {
            if (StartingOffset >= Fcb->Header.FileSize.QuadPart)
                try_return(Status = STATUS_SUCCESS);
            if (ByteCount > Fcb->Header.FileSize.QuadPart - StartingOffset)
                TruncatedLength = (ULONG)(Fcb->Header.FileSize.QuadPart - StartingOffset);
        }

        if (!Ccb || !FlagOn(Ccb->Flags, CCB_FLAG_DISMOUNT_ON_CLOSE))
        {

            UDFVerifyFcbOperation(IrpContext, Fcb, Ccb);
        }

        // FastFAT checks byte-range locks after stabilizing the FCB.
        if (!PagingIo && TypeOfOpen == UserFileOpen &&
            !FsRtlCheckLockForWriteAccess(&Fcb->FileLock, Irp))
            try_return(Status = STATUS_FILE_LOCK_CONFLICT);

        // FatCommonWrite rejects unaligned noncached writes. Paging I/O may
        // have a short logical EOF tail, but its original buffer must be aligned.
        if (NonCachedIo &&
            ((StartingOffset & (Vcb->SectorSize - 1)) || (ByteCount & (Vcb->SectorSize - 1))))
            try_return(Status = STATUS_INVALID_PARAMETER);

        // FatCommonWrite validates and maps the caller's buffer before
        // publishing a larger file size or changing allocation. UDF does
        // not have FAT's allocation/EOF rollback transaction.
        if (NonCachedIo)
        {
            Status = UDFLockUserBuffer(IrpContext, ByteCount, IoReadAccess);
            if (!NT_SUCCESS(Status))
                try_return(Status);
        }
        if (Irp->MdlAddress && ByteCount > MmGetMdlByteCount(Irp->MdlAddress))
            try_return(Status = STATUS_INVALID_USER_BUFFER);
        SystemBuffer = UDFMapUserBuffer(Irp);
        if (!SystemBuffer)
            try_return(Status = STATUS_INVALID_USER_BUFFER);

        // FatCommonWrite flushes/purges after acquiring the main resource,
        // including append. Keep the range bounded by the request; the
        // Cache Manager may hold the page containing the old EOF.
        if (!PagingIo && NonCachedIo && Fcb->FcbNonpaged->SegmentObject.DataSectionObject)
        {
            IO_STATUS_BLOCK FlushStatus;
            ASSERT_EXCLUSIVE_FCB(Fcb);
            CcFlushCache(&Fcb->FcbNonpaged->SegmentObject,
                         (PLARGE_INTEGER)&StartingOffset, TruncatedLength, &FlushStatus);
            if (!NT_SUCCESS(FlushStatus.Status))
                try_return(Status = FlushStatus.Status);

            // Wait for earlier paging I/O before discarding cached pages.
            UDFAcquirePagingIoExclusive(IrpContext, Fcb);
            PagingIoResourceAcquired = TRUE;
            if (!CcPurgeCacheSection(&Fcb->FcbNonpaged->SegmentObject,
                                     (PLARGE_INTEGER)&StartingOffset, TruncatedLength, FALSE))
                try_return(Status = STATUS_PURGE_FAILED);
        }

        /* Recorded-file and cached writes can bypass UDFWriteData entirely.
         * Persist OPEN LVID before accepting either route. */
        if (!Wait && (!Vcb->Modified || Vcb->IntegrityType == INTEGRITY_TYPE_CLOSE ||
                      InterlockedCompareExchange(&Vcb->IntegrityOpenPending, 0, 0)))
            try_return(Status = STATUS_PENDING);
        Status = UDFOpenIntegrityForWrite(IrpContext, Vcb, FALSE);
        if (!NT_SUCCESS(Status))
            try_return(Status);

        //  Here is the deal with ValidDataLength and FileSize:
        //
        //  Rule 1: PagingIo is never allowed to extend file size.
        //
        //  Rule 2: Only the top level requestor may extend Valid
        //          Data Length.  This may be paging IO, as when a
        //          a user maps a file, but will never be as a result
        //          of cache lazy writer writes since they are not the
        //          top level request.
        //
        //  Rule 3: If, using Rules 1 and 2, we decide we must extend
        //          file size or valid data, we take the Fcb exclusive.

        // Check whether the current request will extend the file size,
        // or the valid data length (if the FSD supports the concept of a
        // valid data length associated with the file stream). In either case,
        // inform the Cache Manager at this time using CcSetFileSizes() about
        // the new file length. Note that real FSD implementations will have to
        // first allocate enough on-disk space at this point (before they
        // inform the Cache Manager about the new size) to ensure that the write
        // will subsequently not fail due to lack of disk space.

        OldVDL = Fcb->Header.ValidDataLength.QuadPart;
        ZeroBlock = (StartingOffset > OldVDL);

        if (!PagingIo && !IsLazyWriteThread)
        {

            BOOLEAN ExtendFS;

            ExtendFS = (StartingOffset + TruncatedLength > Fcb->Header.FileSize.QuadPart);

            if (WriteToEOF || ZeroBlock || ExtendFS)
            {
                // we are extending the file;

                if (!Wait)
                    try_return(Status = STATUS_PENDING);
                //                CanWait = TRUE;

                if (!PagingIoResourceAcquired)
                {
                    UDFAcquirePagingIoExclusive(IrpContext, Fcb);
                    PagingIoResourceAcquired = TRUE;
                }

                if (ExtendFS)
                {
                    if (StartingOffset + TruncatedLength > MAXLONGLONG - (Vcb->SectorSize - 1))
                        try_return(Status = STATUS_DISK_FULL);
                    // The engine may change allocation before returning or raising.
                    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY);
                    Status = UDFResizeFile__(IrpContext,
                                             Vcb,
                                             Fcb->FileInfo,
                                             StartingOffset + TruncatedLength);

                    if (!NT_SUCCESS(Status))
                    {
                        try_return(Status);
                    }
                    // ... and inform the Cache Manager about it

                    Fcb->Header.FileSize.QuadPart = StartingOffset + TruncatedLength;

                    if (Fcb->Header.AllocationSize.QuadPart <
                        (LONGLONG)LlSectorAlign(Vcb, Fcb->Header.FileSize.QuadPart))
                    {

                        Fcb->Header.AllocationSize.QuadPart =
                            LlSectorAlign(Vcb, Fcb->Header.FileSize.QuadPart);
                    }
                    // The UDF resize is already committed in memory. Unlike
                    // FastFAT, this path has no rollback transaction: publish
                    // the mutation before cache callbacks or data I/O can fail.
                    SetFlag(FileObject->Flags, FO_FILE_SIZE_CHANGED | FO_FILE_MODIFIED);
                    Fcb->NtReqFCBFlags |= UDF_NTREQ_FCB_MODIFIED;
                }

                UDFReleasePagingIo(IrpContext, Fcb);
                PagingIoResourceAcquired = FALSE;

                if (CcIsFileCached(FileObject))
                {
                    if (ExtendFS)
                    {
                        MmPrint(("    CcSetFileSizes()\n"));
                        CcSetFileSizes(FileObject, (PCC_FILE_SIZES)&Fcb->Header.AllocationSize);
                    }
                    // Attempt to zero the newly added fragment;
                    // do not publish successful data if zeroing fails.
                    // This should be done to inform cache manager
                    // that given extent has no cached data
                    // (Otherwise, CM sometimes thinks that it has)
                    if (ZeroBlock)
                    {
                        Fcb->NtReqFCBFlags |= UDF_NTREQ_FCB_MODIFIED;
                        ThPrint(("    UDFZeroData(1)\n"));
                        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY);
                        if (!UDFZeroData(Vcb, FileObject, OldVDL, StartingOffset - OldVDL, Wait))
                            try_return(Status = Wait ? STATUS_INVALID_PARAMETER : STATUS_PENDING);
                        ZeroBlockDone = TRUE;
                    }
                }
            }
        }

        // Branch here for cached vs non-cached I/O

        if (!NonCachedIo)
        {

            // The caller wishes to perform cached I/O. Initiate caching if
            // this is the first cached I/O operation using this file object

            if (!FileObject->PrivateCacheMap)
            {

                // This is the first cached I/O operation. You must ensure
                // that the FCB Header contains valid sizes at this time

                UDFInitializeFileCacheMap(IrpContext, FileObject, Fcb, TRUE);
            }

            if (ZeroBlock && !ZeroBlockDone)
            {
                ThPrint(("    UDFZeroData(2)\n"));
                SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY);
                if (!UDFZeroData(Vcb, FileObject, OldVDL, StartingOffset - OldVDL, Wait))
                    try_return(Status = Wait ? STATUS_INVALID_PARAMETER : STATUS_PENDING);
            }

            // MDL preparation was rejected before any mutation above.
            Fcb->NtReqFCBFlags |= UDF_NTREQ_FCB_MODIFIED;
            // A returned FALSE with Wait=FALSE explicitly means no copy.
            // An exception is not such a guarantee: retain the guard then.
            PreviouslyNoReplay = BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY);
            SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY);
            if (!CcCopyWrite(FileObject,
                             (PLARGE_INTEGER)&StartingOffset,
                             TruncatedLength,
                             Wait,
                             SystemBuffer))
            {
                if (!Wait && !PreviouslyNoReplay)
                    ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY);
                // CcCopyWrite with Wait=TRUE must complete or raise. Never
                // replay a possibly already extended append on a false return.
                try_return(Status = Wait ? STATUS_UNSUCCESSFUL : STATUS_PENDING);
            }

            UDFUnlockCallersBuffer(IrpContext, Irp, SystemBuffer);
            Status = STATUS_SUCCESS;
            NumberBytesWritten = TruncatedLength;
            try_return(Status);
        }
        else
        {

            MmPrint(("    Write NonCachedIo\n"));

            // If there is a valid-data gap not already handled above,
            // do not silently ignore CcZeroData's inability to zero it.
            if (!IsLazyWriteThread && ZeroBlock && !ZeroBlockDone)
            {
                // CcZeroData can invoke paging callbacks; do not hold the
                // paging resource while asking it to zero cached data.
                if (PagingIoResourceAcquired && !PagingIo)
                {
                    UDFReleasePagingIo(IrpContext, Fcb);
                    PagingIoResourceAcquired = FALSE;
                }
                SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY);
                if (!UDFZeroData(Vcb, FileObject, OldVDL, StartingOffset - OldVDL, Wait))
                    try_return(Status = STATUS_INVALID_PARAMETER);
            }

            Fcb->NtReqFCBFlags |= UDF_NTREQ_FCB_MODIFIED;

            // Acquire PagingIoResource exclusive to serialize with
            // UDFMarkAllocatedAsRecorded which may free and replace
            // ExtInfo->Mapping during NOT_RECORDED -> RECORDED conversion.
            // Without this, a concurrent UDFResizeExtent (holding PagingIoResource
            // exclusive for file extension) can use a stale Mapping pointer
            // that was freed by our UDFMarkAllocatedAsRecorded call.
            if (!PagingIoResourceAcquired)
            {
                UDFAcquirePagingIoExclusive(IrpContext, Fcb);
                PagingIoResourceAcquired = TRUE;
            }

            // A paging request may have waited on its paging resource while
            // a different writer failed the integrity transition or checkpoint.
            Status = UDFCheckUserWriteVolume(Vcb, PagingIo);
            if (!NT_SUCCESS(Status))
                try_return(Status);

            // Both embedded writes and extent/COW writes may mutate data
            // before a lower failure or exception. Never replay past here.
            SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY);
            if (Fcb->FcbState & UDF_FCB_EMBEDDED_DATA)
            {

                //  In-ICB (embedded) data — write via extent walker
                //  (data lives inside the ICB sector, no disk extent to dispatch).

                Status = UDFWriteFile__(IrpContext,
                                        Vcb,
                                        Fcb->FileInfo,
                                        StartingOffset,
                                        TruncatedLength,
                                        FALSE,
                                        (PCHAR)SystemBuffer,
                                        &NumberBytesWritten);
                UDFUnlockCallersBuffer(IrpContext, Irp, SystemBuffer);
            }
            else
            {

                //
                //  Initialize the IoContext for the write (always synchronous).
                //

                IrpContext->IoContext = &LocalIoContext;
                ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO);

                RtlZeroMemory(&LocalIoContext, sizeof(struct UDF_IO_CONTEXT));

                KeInitializeEvent(&LocalIoContext.SyncEvent, NotificationEvent, FALSE);

                /* File data copy-on-write: put recorded data being
                 * overwritten in new blocks (cow.c). */
                {
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
                    LARGE_INTEGER phaseStart, phaseEnd, frequency;
                    LONGLONG relocationTicks, dataIoTicks, feTicks = 0;
                    BOOLEAN relocated, feAttempted = FALSE;
                    LONG relocationGen;
#endif
                    NTSTATUS feStatus = STATUS_SUCCESS;
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
                    phaseStart = KeQueryPerformanceCounter(&frequency);
#endif
                    BOOLEAN DataWriteCompleted = FALSE;
                    BOOLEAN UncertainCompletion = FALSE;
                    PUDF_COW_FREE Replaced;
                    UDF_COW_RELOCATION Rollback = {0};
                    Status = STATUS_SUCCESS;
                    Replaced = Vcb->Cow ? UDFCowRelocateData(IrpContext,
                                                               Vcb,
                                                               Fcb,
                                                               StartingOffset,
                                                               TruncatedLength,
                                                               &Status,
                                                               !PagingIo && VcbAcquired && MainResourceAcquired &&
                                                               ExIsResourceAcquiredExclusiveLite(&Fcb->FcbNonpaged->FcbResource) &&
                                                               ExIsResourceAcquiredExclusiveLite(&Fcb->FcbNonpaged->FcbPagingIoResource) &&
                                                               !FlagOn(IrpContext->Flags, UDF_IRP_CONTEXT_NOT_TOP_LEVEL)
                                                                   ? &Rollback : NULL)
                                        : NULL;
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
                    phaseEnd = KeQueryPerformanceCounter(NULL);
                    relocationTicks = phaseEnd.QuadPart - phaseStart.QuadPart;
                    dataIoTicks = 0;
                    relocated = Replaced != NULL;
                    relocationGen = relocated ? Replaced->Gen : 0;
                    phaseStart = phaseEnd;
#endif
                    _SEH2_TRY
                    {
                        if (NT_SUCCESS(Status))
                        {
                            Status = UDFNonCachedIo(IrpContext, Fcb, StartingOffset, TruncatedLength);
                            if (Replaced && NT_SUCCESS(Status))
                            {
                                ULONG ExpectedByteCount = TruncatedLength;
                                // The noncached engine rounds a paging EOF tail
                                // to a whole sector; its completion is physical,
                                // while CommonWrite reports only logical bytes.
                                if (PagingIo && TruncatedLength <= MAXULONG - (Vcb->SectorSize - 1))
                                    ExpectedByteCount = (TruncatedLength + Vcb->SectorSize - 1) & ~(Vcb->SectorSize - 1);
                                // A pending or over-reported synchronous transfer
                                // cannot authorize either replay or pointer undo.
                                UncertainCompletion = Status == STATUS_PENDING ||
                                    Irp->IoStatus.Information > ExpectedByteCount;
                                if (UncertainCompletion || Irp->IoStatus.Information < ExpectedByteCount)
                                    Status = STATUS_IO_DEVICE_ERROR;
                            }
                            DataWriteCompleted = NT_SUCCESS(Status) && Status != STATUS_PENDING;
                        }
                    }
                    _SEH2_FINALLY
                    {
                        UDFCowRelocateDone(Vcb, Fcb->FileInfo->Dloc, Replaced,
                                           &Rollback, DataWriteCompleted,
                                           !_SEH2_AbnormalTermination() && !NT_SUCCESS(Status) &&
                                           !UncertainCompletion, Status);
                        IrpContext->IoContext = NULL;
                    }
                    _SEH2_END;
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
                    phaseEnd = KeQueryPerformanceCounter(NULL);
                    dataIoTicks = phaseEnd.QuadPart - phaseStart.QuadPart;
#endif
                    /* Keep replaced blocks allocated until the latest
                     * mapping is published. Batch ordinary writes; preserve
                     * immediate publication for write-through requests.
                     * Only take the main resource if it cannot block while
                     * the paging resource is held. */
                    if (Replaced && DataWriteCompleted &&
                        (FlagOn(FileObject->Flags, FO_WRITE_THROUGH) ||
                         FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH) ||
                         (ULONG)(Fcb->FileInfo->Dloc->CowDataGen -
                                 Fcb->FileInfo->Dloc->CowDataGenBuilt) >= UDF_COW_FE_BATCH))
                    {
                        PERESOURCE Main = &Fcb->FcbNonpaged->FcbResource;
                        BOOLEAN Taken = FALSE;
                        KeEnterCriticalRegion();
                        // FastFAT unwinds acquired resources even if a
                        // metadata operation raises. Do not release an
                        // acquisition belonging to our caller.
                        _SEH2_TRY
                        {
                            BOOLEAN Owned = ExIsResourceAcquiredExclusiveLite(Main) != 0;
                            Taken = !Owned && !ExIsResourceAcquiredSharedLite(Main) &&
                                    ExAcquireResourceExclusiveLite(Main, FALSE);
                            if (Owned || Taken)
                            {
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
                                phaseStart = KeQueryPerformanceCounter(NULL);
                                feAttempted = TRUE;
#endif
                                feStatus = UDFFlushFE(IrpContext, Vcb, Fcb->FileInfo,
                                        UDFGetRefPartNumByPhysLba(Vcb,
                                            Fcb->FileInfo->Dloc->FELoc.Mapping[0].extLocation));
                                if (feStatus == STATUS_PENDING)
                                    feStatus = STATUS_IO_DEVICE_ERROR;
                                if (!NT_SUCCESS(feStatus))
                                    Status = feStatus;
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
                                phaseEnd = KeQueryPerformanceCounter(NULL);
                                feTicks = phaseEnd.QuadPart - phaseStart.QuadPart;
#endif
                            }
                        }
                        _SEH2_FINALLY
                        {
                            if (Taken)
                                ExReleaseResourceLite(Main);
                            KeLeaveCriticalRegion();
                        }
                        _SEH2_END;
                    }
#if UDF_COW_DIAGNOSTICS && defined(UDF_DBG)
                    if (Vcb->Cow)
                    {
                        UDFPrint(("UDF COW write: offset=%I64x length=%lu relocated=%u gen=%ld "
                                  "relocate_ticks=%I64d data_ticks=%I64d fe_attempted=%u "
                                  "fe_ticks=%I64d frequency=%I64d "
                                  "io_status=%08lx fe_status=%08lx\n",
                                  StartingOffset,
                                  TruncatedLength,
                                  relocated,
                                  relocationGen,
                                  relocationTicks,
                                  dataIoTicks,
                                  feAttempted,
                                  feTicks,
                                  frequency.QuadPart,
                                  Status,
                                  feStatus));
                    }
#endif
                }
                IrpContext->IoContext = NULL;
                // A paging write may transfer sector padding internally.
                // Report at most the logical request length, like FastFAT.
                NumberBytesWritten = NT_SUCCESS(Status) ?
                    min((ULONG_PTR)TruncatedLength, Irp->IoStatus.Information) : 0;
            }

            // Recorded DMA transfers need no post-I/O CPU buffer flush.
            // The embedded write path above still performs CPU copies.
            ASize = UDFGetFileAllocationSize(Vcb, Fcb->FileInfo);
            UDFSetFileSizeInDirNdx(Vcb, Fcb->FileInfo, &ASize);

            try_return(Status);
        }

    try_exit:
        Status = UDFNormalizeWriteRetryStatus(IrpContext->Flags, Status);
        // FatCommonWrite publishes successful size/VDL changes in the
        // protected body. CcSetFileSizes can raise; the unwind must still run.
        if (NT_SUCCESS(Status) && Status != STATUS_PENDING)
        {
            // Preserve the modified flag even if cache-size notification
            // fails after data has already been written.
            if (!PagingIo && NumberBytesWritten)
                SetFlag(FileObject->Flags, FO_FILE_MODIFIED);

            if (NumberBytesWritten && !IsLazyWriteThread &&
                TypeOfOpen != UserVolumeOpen &&
                StartingOffset + (LONGLONG)NumberBytesWritten > Fcb->Header.ValidDataLength.QuadPart)
            {
                Fcb->Header.ValidDataLength.QuadPart = min(Fcb->Header.FileSize.QuadPart,
                    StartingOffset + (LONGLONG)NumberBytesWritten);

                // Paging writes retain UDF's mapped-writer VDL policy.
                // Only nonpaging noncached writes notify the Cache Manager.
                if (!PagingIo && NonCachedIo && CcIsFileCached(FileObject))
                    CcSetFileSizes(FileObject, (PCC_FILE_SIZES)&Fcb->Header.AllocationSize);
            }

            if (SynchronousIo && !PagingIo)
                FileObject->CurrentByteOffset.QuadPart = StartingOffset + NumberBytesWritten;
        }

    }
    _SEH2_FINALLY
    {
        // The COW relocation and cache callbacks may raise before the inner
        // I/O finally block is entered. Never leave a stack pointer behind.
        if (IrpContext->IoContext == &LocalIoContext)
            IrpContext->IoContext = NULL;

        if (Irp != NULL)
        {
            Irp->IoStatus.Information = NT_SUCCESS(Status) && Status != STATUS_PENDING &&
                !AbnormalTermination() ? NumberBytesWritten : 0;
            if (!AbnormalTermination())
                Irp->IoStatus.Status = Status;
        }

#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
        if (CowPagingHeld)
            UDFCowPagingLeave(Vcb);
#endif

        // Release any resources acquired here ...

        if (PagingIoResourceAcquired)
        {
            UDFReleasePagingIo(IrpContext, Fcb);
        }

        if (MainResourceAcquired)
        {
            UDFReleaseFcb(IrpContext, Fcb);
        }

        if (VcbAcquired)
        {
            UDFReleaseVcb(IrpContext, Vcb);
        }
    }
    _SEH2_END; // end of "__finally" processing

    // Post IRP if required

    if (Status == STATUS_PENDING || Status == STATUS_CANT_WAIT)
    {

        Status = UDFFsdPostRequest(IrpContext, Irp);
    }
    else
    {

        UDFCompleteRequest(IrpContext, Irp, Status);
    }

    UDFPrint(("\n"));
    return (Status);
} // end UDFCommonWrite()

/*************************************************************************
*
* Function: UDFDeferredWriteCallBack()
*
* Description:
*   Invoked by the cache manager in the context of a worker thread.
*   Typically, you can simply post the request at this point (just
*   as you would have if the original request could not block) to
*   perform the write in the context of a system worker thread.
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: None
*
*************************************************************************/
VOID NTAPI
UDFDeferredWriteCallBack(IN PVOID Context1, // Should be IrpContext
                         IN PVOID Context2  // Should be Irp
)
{
    UDFPrint(("UDFDeferredWriteCallBack\n"));
    // We should typically simply post the request to our internal
    // queue of posted requests (just as we would if the original write
    // could not be completed because the caller could not block).
    // Once we post the request, return from this routine. The write
    // will then be retried in the context of a system worker thread
    UDFAddToWorkque((PIRP_CONTEXT)Context1, (PIRP)Context2);

} // end UDFDeferredWriteCallBack()
