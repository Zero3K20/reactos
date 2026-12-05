////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*************************************************************************
*
* File: Read.cpp
*
* Module: UDF File System Driver (Kernel mode execution only)
*
* Description:
*   Contains code to handle the "Read" dispatch entry point.
*
*************************************************************************/

#include "udffs.h"

// The Bug check file id for this module

#define BugCheckFileId (UDFS_BUG_CHECK_READ)

//  This macro just puts a nice little try-except around RtlZeroMemory

#define SafeZeroMemory(AT, BYTE_COUNT)                                                             \
    {                                                                                              \
        _SEH2_TRY                                                                                  \
        {                                                                                          \
            RtlZeroMemory((AT), (BYTE_COUNT));                                                     \
        }                                                                                          \
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)                                                    \
        {                                                                                          \
            UDFRaiseStatus(IrpContext, STATUS_INVALID_USER_BUFFER);                                \
        }                                                                                          \
        _SEH2_END;                                                                                 \
    }

/*************************************************************************
*
* Function: UDFCommonRead()
*
* Description:
*   The actual work is performed here. This routine may be invoked in one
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
NTSTATUS
UDFCommonRead(PIRP_CONTEXT IrpContext, PIRP Irp)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    LONGLONG StartingOffset;
    LONGLONG ByteRange;
    ULONG ReadLength;
    ULONG ByteCount;
    ULONG ReadByteCount;
    ULONG TransferByteCount;
    ULONG NumberBytesRead = 0;
    LONGLONG FileSize;
    TYPE_OF_OPEN TypeOfOpen;
    PFCB Fcb = NULL;
    PCCB Ccb = NULL;
    PVCB Vcb = NULL;
    BOOLEAN FcbAcquired = FALSE;
    BOOLEAN PagingIoResourceAcquired = FALSE;
    PVOID SystemBuffer = NULL;
    struct UDF_IO_CONTEXT LocalIoContext;

    BOOLEAN Wait;
    BOOLEAN PagingIo;
    BOOLEAN NonCachedIo;
    BOOLEAN SynchronousIo;

    PAGED_CODE();

    // Decode the file object and verify we support read on this.  It
    // must be a user file, stream file or volume file (for a data disk).

    TypeOfOpen = UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb);

    if ((TypeOfOpen == UnopenedFileObject) || (TypeOfOpen == UserDirectoryOpen))
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_DEVICE_REQUEST);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    Vcb = Fcb->Vcb;

    StartingOffset = IrpSp->Parameters.Read.ByteOffset.QuadPart;
    ReadLength = ByteCount = IrpSp->Parameters.Read.Length;
    Irp->IoStatus.Information = 0;

    // FatCommonRead: finish empty I/O before mapping buffers. UDF supports
    // 64-bit offsets; validate before computing the end of the range.
    if (ByteCount == 0)
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }
    if (StartingOffset < 0 || ByteCount > MAXLONGLONG - StartingOffset)
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }
    ByteRange = StartingOffset + ByteCount;

    // Examine our input parameters to determine if this is noncached and/or
    // a paging io operation.

    Wait = BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    PagingIo = FlagOn(Irp->Flags, IRP_PAGING_IO);
    NonCachedIo = FlagOn(Irp->Flags, IRP_NOCACHE);

    if (!Wait && PagingIo)
    {

        Wait = TRUE;
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    }

    // FatCommonRead requires a waiting thread for CcMdlRead. Do not
    // perform MDL preparation through a noncached or raw-volume route.
    if (FlagOn(IrpContext->MinorFunction, IRP_MN_MDL))
    {
        if (NonCachedIo || PagingIo || TypeOfOpen != UserFileOpen)
        {
            UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
            return STATUS_INVALID_PARAMETER;
        }
        if (!Wait)
            return UDFFsdPostRequest(IrpContext, Irp);
    }

    // Paging file reads go straight to its recorded blocks, with no locks.
    if (PagingIo && TypeOfOpen == UserFileOpen && FlagOn(Fcb->FcbState, UDF_FCB_PAGING_FILE))
    {

        Status = UDFPagingFileIo(IrpContext,
                                 Fcb,
                                 IrpSp->Parameters.Read.ByteOffset.QuadPart,
                                 IrpSp->Parameters.Read.Length);
        UDFCompleteRequest(IrpContext, Irp, Status);
        return Status;
    }

    // Handle bitmap internal stream PagingIo (generated by Cache Manager)
    // Must be before ASSERT_CCB — bitmap stream has no Ccb.

    if (TypeOfOpen == StreamFileOpen && PagingIo &&
        Fcb->FcbNonpaged == &Vcb->BitmapNonpaged)
    {
        Status = UDFBitmapPagingIo(IrpContext, Fcb, StartingOffset, ByteCount);
        UDFCompleteRequest(IrpContext, Irp, Status);
        return Status;
    }

    ASSERT_CCB(Ccb);
    ASSERT_FCB(Fcb);
    ASSERT_VCB(Vcb);

    SynchronousIo = FlagOn(IrpSp->FileObject->Flags, FO_SYNCHRONOUS_IO);

    // Make sure that Dasd access is always non-cached.

    if (TypeOfOpen == UserVolumeOpen)
    {

        NonCachedIo = TRUE;
    }

    _SEH2_TRY
    {

        // Acquire the appropriate FCB resource shared

        if (PagingIo)
        {

            Wait = TRUE;
            UDFAcquireFcbSharedStarveExclusive(IrpContext, Fcb, FALSE);
            FcbAcquired = TRUE;

            // Prevent potential UAFs when iterating DataLoc.Mapping.
            UDFAcquireResourceShared(&Fcb->FcbNonpaged->FcbPagingIoResource, TRUE);
            PagingIoResourceAcquired = TRUE;
        }
        else
        {

            // Try to acquire the FCB MainResource shared

            if (TypeOfOpen == UserFileOpen && NonCachedIo &&
                Fcb->FcbNonpaged->SegmentObject.DataSectionObject)
            {

                IO_STATUS_BLOCK FlushStatus;
                BOOLEAN MainAlreadyExclusive;

                if (!Wait)
                    try_return(Status = STATUS_CANT_WAIT);

                // We hold the main resource exclusive here because the flush
                // may generate a recursive write in this thread.

                // Do not upgrade a recursively held shared resource.
                MainAlreadyExclusive = ExIsResourceAcquiredExclusiveLite(Fcb->Header.Resource);
                if ((ExIsResourceAcquiredSharedLite(Fcb->Header.Resource) && !MainAlreadyExclusive) ||
                    (ExIsResourceAcquiredSharedLite(Fcb->Header.PagingIoResource) &&
                     !ExIsResourceAcquiredExclusiveLite(Fcb->Header.PagingIoResource)))
                    try_return(Status = STATUS_CANT_WAIT);
                UDFAcquireFcbExclusive(IrpContext, Fcb, FALSE);
                FcbAcquired = TRUE;

                // FastFAT verifies the operation as part of acquiring the
                // FCB before flushing cached data for a noncached read.
                UDFVerifyFcbOperation(IrpContext, Fcb, Ccb);

                CcFlushCache(&Fcb->FcbNonpaged->SegmentObject,
                             (PLARGE_INTEGER)&StartingOffset,
                             ReadLength,
                             &FlushStatus);

                // Do not reuse the caller's transfer count for cache flush.
                if (!NT_SUCCESS(Status = FlushStatus.Status))
                {

                    try_return(Status);
                }

                // FatCommonRead waits for outstanding paging writes after
                // flushing. UDF's flush callbacks can themselves acquire the
                // paging resource, so take the barrier only after CcFlushCache.
                UDFAcquirePagingIoExclusive(IrpContext, Fcb);
                UDFReleasePagingIo(IrpContext, Fcb);
                // Never downgrade an exclusive acquisition owned by a recursive caller.
                if (!MainAlreadyExclusive)
                    UDFConvertExclusiveToSharedLite(&Fcb->FcbNonpaged->FcbResource);
            }
            else
            {

                UDFAcquireFcbShared(IrpContext, Fcb, FALSE);
                FcbAcquired = TRUE;
            }

            if (NonCachedIo)
            {
                if (!UDFAcquireResourceShared(&Fcb->FcbNonpaged->FcbPagingIoResource, Wait))
                {
                    try_return(Status = STATUS_CANT_WAIT);
                }
                else
                {
                    PagingIoResourceAcquired = TRUE;
                }
            }
        }

        // FastFAT permits DASD access from the handle that dismounted
        // or formatted the volume, but not from a cleaned user handle.
        if (TypeOfOpen == UserVolumeOpen && !PagingIo &&
            FlagOn(IrpSp->FileObject->Flags, FO_CLEANUP_COMPLETE))
            try_return(Status = STATUS_FILE_CLOSED);

        if ((TypeOfOpen != UserVolumeOpen) || (NULL == Ccb) ||
            !FlagOn(Ccb->Flags, CCB_FLAG_DISMOUNT_ON_CLOSE | CCB_FLAG_SENT_FORMAT_UNIT))
        {

            UDFVerifyFcbOperation(IrpContext, Fcb, Ccb);
        }

        // If this is a user request then verify the oplock and filelock state.

        if (!PagingIo && TypeOfOpen == UserFileOpen)
        {

            if (!FsRtlCheckLockForReadAccess(&Fcb->FileLock, Irp))
            {

                try_return(Status = STATUS_FILE_LOCK_CONFLICT);
            }
        }

        // Capture the file size under the advanced header mutex.

        ExAcquireFastMutex(Fcb->Header.FastMutex);

        // Capture current file size

        FileSize = Fcb->Header.FileSize.QuadPart;

        ExReleaseFastMutex(Fcb->Header.FastMutex);

        ByteCount = ReadLength;

        // Check request beyond end of file if this is not a read on a volume
        // handle marked for extended DASD IO.

        if (TypeOfOpen == UserVolumeOpen)
        {
            Status = UDFClampDasdTransfer(Fcb, Ccb, StartingOffset, &ByteCount, FALSE);
            if (!NT_SUCCESS(Status))
                try_return(Status);
            if ((StartingOffset & (Vcb->SectorSize - 1)) || (ByteCount & (Vcb->SectorSize - 1)))
                try_return(Status = STATUS_INVALID_PARAMETER);
        }
        else
        {

            // Complete the request if it begins beyond the end of file.

            if (StartingOffset >= FileSize)
            {

                try_return(Status = STATUS_END_OF_FILE);
            }

            // Truncate the read if it extends beyond the end of the file.

            if (ByteRange > FileSize)
            {

                ByteCount = (ULONG)(FileSize - StartingOffset);
            }
        }

        // Handle the non-cached read first.

        if (NonCachedIo)
        {

            if (TypeOfOpen != UserVolumeOpen && (Fcb->FcbState & UDF_FCB_EMBEDDED_DATA))
            {

                //  In-ICB (embedded) data — read via extent walker
                //  (data lives inside the ICB sector, no disk extent to dispatch).

                if (!Wait)
                {
                    try_return(Status = STATUS_CANT_WAIT);
                }

                Status = UDFLockUserBuffer(IrpContext, ByteCount, IoWriteAccess);
                if (!NT_SUCCESS(Status))
                {
                    try_return(Status);
                }

                SystemBuffer = UDFMapUserBuffer(Irp);
                if (!SystemBuffer)
                {
                    try_return(Status = STATUS_INVALID_USER_BUFFER);
                }

                // FatCommonRead: never expose bytes beyond valid data.
                // The embedded-data branch bypasses the recorded-run path.
                ULONG ValidBytes = 0;
                if (StartingOffset < Fcb->Header.ValidDataLength.QuadPart)
                    ValidBytes = (ULONG)min((LONGLONG)ByteCount,
                        Fcb->Header.ValidDataLength.QuadPart - StartingOffset);
                Status = STATUS_SUCCESS;
                if (ValidBytes)
                    Status = UDFReadFile__(IrpContext, Vcb, Fcb->FileInfo,
                                           StartingOffset, ValidBytes, FALSE,
                                           (PCHAR)SystemBuffer);
                if (NT_SUCCESS(Status))
                {
                    if (ByteCount > ValidBytes)
                        SafeZeroMemory((PUCHAR)SystemBuffer + ValidBytes, ByteCount - ValidBytes);
                    NumberBytesRead = ByteCount;
                }

                UDFUnlockCallersBuffer(IrpContext, Irp, SystemBuffer);
                try_return(Status);
            }

            // FatNonCachedNonAlignedRead transfers only the requested range
            // to the caller, using an intermediate buffer for partial sectors.
            // Do not round a logical read past EOF or VDL in the user's MDL.
            ReadByteCount = ByteCount;
            if (((StartingOffset | ReadByteCount) & (Vcb->SectorSize - 1)) && !Wait)
                try_return(Status = STATUS_CANT_WAIT);

            Status = UDFLockUserBuffer(IrpContext, ReadLength, IoWriteAccess);
            if (!NT_SUCCESS(Status))
            {
                try_return(Status);
            }

            // FatCommonRead: transfer only the recorded-data prefix and
            // zero the rest. Partial sectors are copied from an intermediate
            // buffer, never transferred directly past VDL.
            LARGE_INTEGER ValidDataLength = Fcb->Header.ValidDataLength;
            ULONG ValidBytes = ByteCount;
            TransferByteCount = ReadByteCount;

            // DASD is physical media, not a file data stream. Do not apply
            // file VDL zeroing to extended raw-volume reads.
            if (TypeOfOpen != UserVolumeOpen &&
                StartingOffset + ByteCount > ValidDataLength.QuadPart)
            {
                // Only the zero-fill path needs a CPU mapping here. Map
                // before issuing any recorded-prefix I/O so it cannot fail
                // after the disk transfer has completed.
                if (!Wait && StartingOffset < ValidDataLength.QuadPart)
                    try_return(Status = STATUS_CANT_WAIT);
                SystemBuffer = UDFMapUserBuffer(Irp);
                if (!SystemBuffer)
                    try_return(Status = STATUS_INVALID_USER_BUFFER);

                if (StartingOffset >= ValidDataLength.QuadPart)
                {
                    SafeZeroMemory(SystemBuffer, ReadByteCount);
                    NumberBytesRead = ByteCount;
                    UDFUnlockCallersBuffer(IrpContext, Irp, SystemBuffer);
                    try_return(STATUS_SUCCESS);
                }

                ValidBytes = (ULONG)(ValidDataLength.QuadPart - StartingOffset);
                TransferByteCount = ValidBytes;
            }

            Irp->IoStatus.Information = TransferByteCount;

            //
            //  Initialize the IoContext for the read.
            //  If there is a context pointer, we need to make sure it was
            //  allocated and not a stale stack pointer.
            //

            if (IrpContext->IoContext == NULL ||
                !FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO))
            {

                if (Wait)
                {

                    IrpContext->IoContext = &LocalIoContext;
                    ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO);
                }
                else
                {

                    IrpContext->IoContext =
                        (PUDF_IO_CONTEXT)FsRtlAllocatePoolWithTag(NonPagedPool,
                                                                  sizeof(struct UDF_IO_CONTEXT),
                                                                  TAG_IO_CONTEXT);
                    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO);
                }
            }

            RtlZeroMemory(IrpContext->IoContext, sizeof(struct UDF_IO_CONTEXT));

            IrpContext->IoContext->AllocatedContext =
                BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO);

            if (Wait)
            {

                KeInitializeEvent(&IrpContext->IoContext->SyncEvent, NotificationEvent, FALSE);
            }
            else
            {

                // FatCommonRead transfers asynchronous resource ownership to
                // a tagged context pointer so the requesting thread may exit.
                IrpContext->IoContext->ResourceThreadId = ((ULONG_PTR)IrpContext->IoContext) | 3;
                IrpContext->IoContext->Resource = &Fcb->FcbNonpaged->FcbResource;
                IrpContext->IoContext->Resource2 = PagingIoResourceAcquired ?
                    &Fcb->FcbNonpaged->FcbPagingIoResource : NULL;
                IrpContext->IoContext->FileObject = IrpSp->FileObject;
                IrpContext->IoContext->RequestedByteCount = ByteCount;
            }

            Status = UDFNonCachedIo(IrpContext, Fcb, StartingOffset, TransferByteCount);

            //
            //  If the request went async, the completion routine will
            //  finish everything — don't touch the IRP or release the FCB.
            //

            if (Status == STATUS_PENDING)
            {

                Irp = NULL;
                FcbAcquired = FALSE;
                PagingIoResourceAcquired = FALSE;
                try_return(Status);
            }

            //
            //  Sync or error — clear the stack IoContext pointer so it
            //  doesn't dangle.  Pool-allocated contexts are freed by
            //  UDFCleanupIrpContext via ALLOC_IO flag.
            //

            if (!FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO))
            {

                IrpContext->IoContext = NULL;
            }

            // A scheduling result from the single-run admission check is
            // not a disk failure. Preserve it for the common post path.
            if (Status == STATUS_CANT_WAIT)
            {
                Irp->IoStatus.Information = 0;
                try_return(Status);
            }

            if (!NT_SUCCESS(Status))
            {

                NumberBytesRead = 0;
                Irp->IoStatus.Information = 0;

                //  Surface user-induced errors (e.g. media removed)
                //  so the I/O manager can pop the right dialog.

                if (IoIsErrorUserInduced(Status))
                {
                    IoSetHardErrorOrVerifyDevice(Irp, Vcb->Vpb->RealDevice);
                }

                // FatCommonRead raises VERIFY_REQUIRED so the top-level
                // exception handler can verify/repost. Do not replay a raw
                // volume request (a formatting handle can bypass verify).
                if (Status == STATUS_VERIFY_REQUIRED && TypeOfOpen == UserFileOpen)
                    UDFRaiseStatus(IrpContext, Status);

                Status = FsRtlNormalizeNtstatus(Status, STATUS_UNEXPECTED_IO_ERROR);
            }
            else
            {

                // Zero only the logical portion beyond VDL.
                if (ReadByteCount > ValidBytes)
                {
                    SafeZeroMemory((PUCHAR)SystemBuffer + ValidBytes, ReadByteCount - ValidBytes);
                    UDFUnlockCallersBuffer(IrpContext, Irp, SystemBuffer);
                }
                NumberBytesRead = ByteCount;
            }
            // The noncached engine flushes its own CPU copies. Direct DMA
            // needs no additional CPU mapping or caller-buffer flush here.

            try_return(Status);

        }
        else
        {

            // Handle the cached case.  Start by initializing the private
            // cache map.

            if (IrpSp->FileObject->PrivateCacheMap == NULL)
            {

                // Now initialize the cache map.

                UDFInitializeFileCacheMap(IrpContext, IrpSp->FileObject, Fcb, TRUE);
            }

            //  Read from the cache if this is not an Mdl read.

            if (!FlagOn(IrpContext->MinorFunction, IRP_MN_MDL))
            {

                // If we are in the Fsp now because we had to wait earlier,
                // we must map the user buffer, otherwise we can use the
                // user's buffer directly.

                if (Irp->MdlAddress && ByteCount > MmGetMdlByteCount(Irp->MdlAddress))
                    try_return(Status = STATUS_INVALID_USER_BUFFER);
                SystemBuffer = UDFMapUserBuffer(Irp);
                if (!SystemBuffer)
                    try_return(Status = STATUS_INVALID_USER_BUFFER);

                // Now try to do the copy.

                if (!CcCopyRead(IrpSp->FileObject,
                                (PLARGE_INTEGER)&StartingOffset,
                                ByteCount,
                                Wait,
                                SystemBuffer,
                                &Irp->IoStatus))
                {

                    try_return(Status = STATUS_CANT_WAIT);
                }

                // If the call didn't succeed, raise the error status

                if (!NT_SUCCESS(Irp->IoStatus.Status))
                {

                    UDFNormalizeAndRaiseStatus(IrpContext, Irp->IoStatus.Status);
                }

                Status = Irp->IoStatus.Status;

                //  Otherwise perform the MdlRead operation.
            }
            else
            {

                CcMdlRead(IrpSp->FileObject,
                          (PLARGE_INTEGER)&StartingOffset,
                          ByteCount,
                          &Irp->MdlAddress,
                          &Irp->IoStatus);

                Status = Irp->IoStatus.Status;
            }

            NumberBytesRead = NT_SUCCESS(Status) ? Irp->IoStatus.Information : 0;

            try_return(Status);
        }

    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        // A raised noncached read must not leave a stack address in a
        // context that the exception handler may reuse or repost.
        if (IrpContext->IoContext == &LocalIoContext)
            IrpContext->IoContext = NULL;

        // A failing buffer map or lower I/O must not expose the tentative
        // transfer length to the exception handler. A pending IRP is no
        // longer ours and must never be touched.
        if (Irp && _SEH2_AbnormalTermination())
            Irp->IoStatus.Information = 0;

        if (PagingIoResourceAcquired)
        {

            UDFReleaseResource(&Fcb->FcbNonpaged->FcbPagingIoResource);
        }

        if (FcbAcquired)
        {

            UDFReleaseFcb(IrpContext, Fcb);
        }

    }
    _SEH2_END; // end of "__finally" processing

    // Post the request if we got CANT_WAIT.

    if (Status == STATUS_CANT_WAIT)
    {

        Status = UDFFsdPostRequest(IrpContext, Irp);
    }
    else if (Status == STATUS_PENDING)
    {

        //  The async completion routine will finish the IRP.
        //  Clean up the IrpContext (restore thread context etc.)
        //  but don't touch the IRP — it belongs to the completion routine.

        UDFCompleteRequest(IrpContext, NULL, STATUS_PENDING);
    }
    else
    {

        // For synchronous I/O, the FSD must maintain the current byte offset
        // Do not do this however, if I/O is marked as paging-io

        if (SynchronousIo && !PagingIo && NT_SUCCESS(Status))
        {

            IrpSp->FileObject->CurrentByteOffset.QuadPart = StartingOffset + NumberBytesRead;
        }

        // If the read completed successfully and this was not a paging-io
        // operation, set a flag in the CCB that indicates that a read was
        // performed and that the file time should be updated at cleanup
        if (NT_SUCCESS(Status) && !PagingIo)
        {
            IrpSp->FileObject->Flags |= FO_FILE_FAST_IO_READ;
        }

        Irp->IoStatus.Information = NT_SUCCESS(Status) ? NumberBytesRead : 0;

        UDFCompleteRequest(IrpContext, Irp, Status);
    }

    return Status;
} // end UDFCommonRead()

/*************************************************************************
*
* Function: UDFUnlockCallersBuffer()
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
UDFUnlockCallersBuffer(PIRP_CONTEXT IrpContext, PIRP Irp, PVOID SystemBuffer)
{
    UNREFERENCED_PARAMETER(IrpContext);
    UNREFERENCED_PARAMETER(SystemBuffer);
    ASSERT(Irp);

    // The I/O manager owns MDL unlocking on IRP completion. Only flush
    // hardware caches here for transfers involving CPU copies.
    if (Irp->MdlAddress)
        KeFlushIoBuffers(Irp->MdlAddress,
                         IoGetCurrentIrpStackLocation(Irp)->MajorFunction == IRP_MJ_READ,
                         FALSE);
    return STATUS_SUCCESS;
} // end UDFUnlockCallersBuffer()
