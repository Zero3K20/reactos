////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*

 File: Misc.cpp

 Module: UDF File System Driver (Kernel mode execution only)

 Description:
   This file contains some miscellaneous support routines.

*/

#include "udffs.h"
#define UDF_BUG_CHECK_ID UDF_FILE_MISC
#define FSP_PER_DEVICE_THRESHOLD (2)

_Requires_lock_held_(_Global_critical_region_) VOID
    UDFPrePostIrp(_Inout_ PIRP_CONTEXT IrpContext, _Inout_ PIRP Irp)

/*++

Routine Description:

    This routine performs any neccessary work before STATUS_PENDING is
    returned with the Fsd thread.  This routine is called within the
    filesystem and by the oplock package.

Arguments:

    Context - Pointer to the IrpContext to be queued to the Fsp

    Irp - I/O Request Packet.

Return Value:

    None.

--*/

{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    ASSERT_IRP_CONTEXT(IrpContext);
    ASSERT_IRP(Irp);

    // FatPrePostIrp drops stack I/O contexts before transferring the request
    // to another thread. Pool contexts remain owned by the IRP context.
    if (!FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO))
        IrpContext->IoContext = NULL;

    // Case on the type of the operation.

    switch (IrpContext->MajorFunction)
    {

        // The UDF create path has no oplock pre-post callback. Read/write
        // requests need locked user buffers unless they are MDL operations.
        case IRP_MJ_READ:

            if (IrpSp->Parameters.Read.Length != 0 &&
                !FlagOn(IrpContext->MinorFunction, IRP_MN_MDL))
            {

                Status = UDFLockUserBuffer(IrpContext, IrpSp->Parameters.Read.Length, IoWriteAccess);
            }

            break;

        case IRP_MJ_WRITE:

            if (IrpSp->Parameters.Write.Length != 0 &&
                !FlagOn(IrpContext->MinorFunction, IRP_MN_MDL))
            {

                Status = UDFLockUserBuffer(IrpContext, IrpSp->Parameters.Write.Length, IoReadAccess);
            }

            break;

            // We also need to check whether this is a query file operation.

        case IRP_MJ_DIRECTORY_CONTROL:

            if (IrpContext->MinorFunction == IRP_MN_QUERY_DIRECTORY)
            {

                Status = UDFLockUserBuffer(IrpContext,
                                           IrpSp->Parameters.QueryDirectory.Length,
                                           IoWriteAccess);
            }

            break;

        // FastFAT also locks the METHOD_NEITHER output buffer for these FSCTLs.
        case IRP_MJ_FILE_SYSTEM_CONTROL:
            if (IrpContext->MinorFunction == IRP_MN_USER_FS_REQUEST &&
                (IrpSp->Parameters.FileSystemControl.FsControlCode == FSCTL_GET_VOLUME_BITMAP ||
                 IrpSp->Parameters.FileSystemControl.FsControlCode == FSCTL_GET_RETRIEVAL_POINTERS))
            {
                // The input is not described by the output MDL. Preserve
                // it before leaving the requestor's address space.
                Status = UDFCaptureFsctlStart(IrpContext, Irp);
                if (NT_SUCCESS(Status))
                    Status = UDFLockUserBuffer(IrpContext,
                                               IrpSp->Parameters.FileSystemControl.OutputBufferLength,
                                               IoWriteAccess);
            }
            break;
    }

    // FastFAT's FatLockUserBuffer raises on failure. Adapt to the UDF
    // routine's NTSTATUS return; never queue a request with an unlocked buffer.
    if (!NT_SUCCESS(Status))
    {
        UDFRaiseStatus(IrpContext, Status);
    }

    // Cleanup the IrpContext for the post.

    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_MORE_PROCESSING);
    UDFCleanupIrpContext(IrpContext, TRUE);

    // Mark the Irp to show that we've already returned pending to the user.

    IoMarkIrpPending(Irp);

    return;
}

BOOLEAN
UDFVolumeHasPostedRequests(PVCB Vcb)
{
    PVOLUME_DEVICE_OBJECT Vdo = CONTAINING_RECORD(Vcb, struct VOLUME_DEVICE_OBJECT, Vcb);
    KIRQL SavedIrql;
    BOOLEAN Busy;

    KeAcquireSpinLock(&Vdo->OverflowQueueSpinLock, &SavedIrql);
    Busy = (BOOLEAN)(Vdo->PostedRequestCount != 0 || Vdo->OverflowQueueCount != 0 ||
                     Vdo->DeferredWriteCount != 0 || Vdo->DirectRequestCount != 0);
    KeReleaseSpinLock(&Vdo->OverflowQueueSpinLock, SavedIrql);
    return Busy;
}


/* Called only for the last VPB reference, under the VPB spinlock. The
 * queue lock serializes terminal admission with every enqueue. Never
 * acquire the VPB lock from a queue-lock holder. If experimental paging
 * admission is busy, neither gate is closed. */
BOOLEAN
UDFTryClosePostedAdmission(PVCB Vcb)
{
    PVOLUME_DEVICE_OBJECT Vdo = CONTAINING_RECORD(Vcb, struct VOLUME_DEVICE_OBJECT, Vcb);
    KIRQL SavedIrql;
    BOOLEAN Idle;

    KeAcquireSpinLock(&Vdo->OverflowQueueSpinLock, &SavedIrql);
    Idle = (BOOLEAN)(!Vdo->PostedAdmissionClosed && !Vdo->PostedRequestCount &&
                     !Vdo->OverflowQueueCount && !Vdo->DeferredWriteCount && !Vdo->DirectRequestCount);
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
    if (Idle)
        Idle = InterlockedCompareExchange(&Vcb->CowPagingGate, -2, 0) == 0;
#endif
    if (Idle)
        Vdo->PostedAdmissionClosed = TRUE;
    KeReleaseSpinLock(&Vdo->OverflowQueueSpinLock, SavedIrql);
    return Idle;
}


/* A foreground request may still be executing after a forced dismount
 * disconnects its VPB. Hold the same admission lock as final deletion.
 * Do not count teardown dispatches which must be allowed to retire the
 * volume themselves. FSCTL and device-control teardown retain their
 * existing global/VCB locking contracts. */
NTSTATUS
UDFReferenceDirectRequest(PDEVICE_OBJECT DeviceObject, UCHAR MajorFunction,
                          PFILE_OBJECT FileObject, BOOLEAN PagingIo,
                          PVOLUME_DEVICE_OBJECT *Volume)
{
    PVOLUME_DEVICE_OBJECT Vdo;
    KIRQL SavedIrql;
    NTSTATUS Status = STATUS_SUCCESS;

    *Volume = NULL;
    if (UdfDeviceIsFsdo(DeviceObject))
        return STATUS_SUCCESS;
    switch (MajorFunction)
    {
        case IRP_MJ_CREATE:
        case IRP_MJ_READ:
        case IRP_MJ_WRITE:
        case IRP_MJ_QUERY_INFORMATION:
        case IRP_MJ_SET_INFORMATION:
        case IRP_MJ_QUERY_VOLUME_INFORMATION:
        case IRP_MJ_SET_VOLUME_INFORMATION:
        case IRP_MJ_DIRECTORY_CONTROL:
        case IRP_MJ_FLUSH_BUFFERS:
        case IRP_MJ_LOCK_CONTROL:
            break;
        default:
            return STATUS_SUCCESS;
    }
    Vdo = (PVOLUME_DEVICE_OBJECT)DeviceObject;
    if (DeviceObject->Size != sizeof(struct VOLUME_DEVICE_OBJECT))
        return STATUS_INVALID_DEVICE_REQUEST;
    KeAcquireSpinLock(&Vdo->OverflowQueueSpinLock, &SavedIrql);
    if (Vdo->PostedAdmissionClosed)
    {
        // Synchronous cache-map uninitialization in UDFDeleteBitmapStream
        // may issue paging I/O to its private stream after terminal closure.
        // That teardown owns the stream until its cache callbacks drain.
        if (!PagingIo || !FileObject ||
            FileObject != Vdo->Vcb.BitmapStreamFileObject ||
            (MajorFunction != IRP_MJ_READ && MajorFunction != IRP_MJ_WRITE))
            Status = STATUS_VOLUME_DISMOUNTED;
    }
    else if (Vdo->DirectRequestCount == MAXULONG)
        Status = STATUS_INSUFFICIENT_RESOURCES;
    else
    {
        ObReferenceObject(&Vdo->DeviceObject);
        Vdo->DirectRequestCount++;
        *Volume = Vdo;
    }
    KeReleaseSpinLock(&Vdo->OverflowQueueSpinLock, SavedIrql);
    return Status;
}

/* The work item owns a device reference, not a VCB resource reference.
 * Membership is checked by the existing worker dismount scan. A new last
 * owner during the scan requests another pass under the same queue lock. */
static VOID NTAPI
UDFDirectRundownWorker(PVOID Context)
{
    PVOLUME_DEVICE_OBJECT Volume = (PVOLUME_DEVICE_OBJECT)Context;
    KIRQL SavedIrql;
    BOOLEAN Again;

    do
    {
        _SEH2_TRY
        {
            UDFRecheckPostedDismount(Volume);
        }
        _SEH2_EXCEPT(UDFExceptionFilter(NULL, _SEH2_GetExceptionInformation()))
        {
            // An IRP has already been completed. Retain any failed teardown
            // for a later scan; there is no request here to complete again.
            UDFPrint(("Direct dismount recheck failed: %08x\n", _SEH2_GetExceptionCode()));
        }
        _SEH2_END;
        KeAcquireSpinLock(&Volume->OverflowQueueSpinLock, &SavedIrql);
        Again = Volume->DirectRundownAgain;
        Volume->DirectRundownAgain = FALSE;
        if (!Again)
            Volume->DirectRundownQueued = FALSE;
        KeReleaseSpinLock(&Volume->OverflowQueueSpinLock, SavedIrql);
        // Once Queued is cleared, another caller may enqueue the same
        // (already dequeued) work item. Do not access it after this point.
    } while (Again);
    ObDereferenceObject(&Volume->DeviceObject);
}

VOID
UDFInitializeDirectRundown(PVOLUME_DEVICE_OBJECT Volume)
{
    Volume->DirectRequestCount = 0;
    Volume->DirectRundownQueued = Volume->DirectRundownAgain = FALSE;
    ExInitializeWorkItem(&Volume->DirectRundownWorkItem, UDFDirectRundownWorker, Volume);
}

VOID
UDFDereferenceDirectRequest(PVOLUME_DEVICE_OBJECT Volume, BOOLEAN Recheck)
{
    KIRQL SavedIrql;
    BOOLEAN Queue = FALSE;

    if (!Volume)
        return;
    KeAcquireSpinLock(&Volume->OverflowQueueSpinLock, &SavedIrql);
    ASSERT(Volume->DirectRequestCount != 0);
    Volume->DirectRequestCount--;
    // The condition is only a hint; the worker revalidates list membership
    // and resource ownership. Do not take a pageable lock in completion.
    if (Recheck && !Volume->DirectRequestCount && !Volume->PostedRequestCount &&
        !Volume->OverflowQueueCount && !Volume->DeferredWriteCount &&
        Volume->Vcb.VcbCondition != VcbMounted &&
        Volume->Vcb.VcbCondition != VcbMountInProgress)
    {
        if (Volume->DirectRundownQueued)
            Volume->DirectRundownAgain = TRUE;
        else
        {
            Volume->DirectRundownQueued = TRUE;
            Queue = TRUE;
        }
    }
    KeReleaseSpinLock(&Volume->OverflowQueueSpinLock, SavedIrql);
    if (Queue)
        ExQueueWorkItem(&Volume->DirectRundownWorkItem, CriticalWorkQueue);
    else
        ObDereferenceObject(&Volume->DeviceObject);
    // If queued, ownership of our device reference has moved to the worker.
}

/* Reserve before CcDeferWrite, which may invoke its callback inline. The
 * callback transfers this count and device reference to the worker queue
 * under the same lock that protects terminal dismount admission. */
NTSTATUS
UDFReserveDeferredWrite(PIRP_CONTEXT IrpContext)
{
    PVOLUME_DEVICE_OBJECT Vdo;
    KIRQL SavedIrql;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!IrpContext->Vcb || IrpContext->DeferredWriteReserved)
        return STATUS_INVALID_PARAMETER;
    Vdo = CONTAINING_RECORD(IrpContext->Vcb, struct VOLUME_DEVICE_OBJECT, Vcb);
    KeAcquireSpinLock(&Vdo->OverflowQueueSpinLock, &SavedIrql);
    if (Vdo->PostedAdmissionClosed)
        Status = STATUS_VOLUME_DISMOUNTED;
    else if (Vdo->DeferredWriteCount == MAXULONG)
        Status = STATUS_INSUFFICIENT_RESOURCES;
    else
    {
        ObReferenceObject(&Vdo->DeviceObject);
        Vdo->DeferredWriteCount++;
        IrpContext->DeferredWriteReserved = TRUE;
    }
    KeReleaseSpinLock(&Vdo->OverflowQueueSpinLock, SavedIrql);
    return Status;
}

/*************************************************************************
*
* Function: UDFAddToWorkque()
*
* Description:
*   Queue up a request for deferred processing (in the context of a system
*   worker thread). The caller must have locked the user buffer (if required)
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: None
*
*************************************************************************/
VOID
UDFAddToWorkque(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    PVOLUME_DEVICE_OBJECT Vdo;
    KIRQL SavedIrql;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    BOOLEAN Deferred = IrpContext->DeferredWriteReserved;

    // Count every posted volume IRP, including requests without FileObject.
    // A file-system control-device IRP has no VCB and uses the global queue.
    if (IrpContext->Vcb != NULL)
    {

        Vdo = CONTAINING_RECORD(IrpSp->DeviceObject, struct VOLUME_DEVICE_OBJECT, DeviceObject);

        // Check to see if this request should be sent to the overflow
        // queue.  If not, then send it off to an exworker thread.

        KeAcquireSpinLock(&Vdo->OverflowQueueSpinLock, &SavedIrql);

        // A reserved callback cannot race with terminal closure: its count
        // keeps admission open until this atomic transfer. Consume before
        // dispatch, since the worker may immediately defer the write again.
        if (Deferred)
        {
            ASSERT(Vdo->DeferredWriteCount && !Vdo->PostedAdmissionClosed);
            Vdo->DeferredWriteCount--;
            IrpContext->DeferredWriteReserved = FALSE;
        }

        if (Vdo->PostedAdmissionClosed)
        {
            // PrePostIrp already marked the IRP pending and cleared its
            // thread context. Do not touch retired VCB resources or queue
            // work. Complete outside the spinlock, including Cc callbacks.
            KeReleaseSpinLock(&Vdo->OverflowQueueSpinLock, SavedIrql);
            Irp->IoStatus.Information = 0;
            UDFCompleteRequest(IrpContext, Irp, STATUS_VOLUME_DISMOUNTED);
            if (Deferred)
                ObDereferenceObject(&Vdo->DeviceObject);
            return;
        }

        if (Vdo->PostedRequestCount > FSP_PER_DEVICE_THRESHOLD)
        {

            // We cannot currently respond to this IRP so we'll just enqueue it
            // to the overflow queue on the volume.

            InsertTailList(&Vdo->OverflowQueue, &IrpContext->WorkQueueItem.List);

            Vdo->OverflowQueueCount += 1;

            KeReleaseSpinLock(&Vdo->OverflowQueueSpinLock, SavedIrql);

            // An existing worker owns the overflow queue. Its reference
            // replaces the callback's independent device reference.
            if (Deferred)
                ObDereferenceObject(&Vdo->DeviceObject);
            return;
        }
        else
        {

            // We are going to send this Irp to an ex worker thread so up
            // the count.

            Vdo->PostedRequestCount += 1;

            // Keep the volume device extension alive until this worker has
            // drained its overflow queue, even if the last IRP dismounts it.
            if (!Deferred)
                ObReferenceObject(&Vdo->DeviceObject);

            KeReleaseSpinLock(&Vdo->OverflowQueueSpinLock, SavedIrql);
        }
    }

    // Send it off.....

#pragma prefast(suppress : 28155, "the function prototype is correct")
    ExInitializeWorkItem(&IrpContext->WorkQueueItem, UDFFspDispatch, IrpContext);

#pragma prefast(                                                                                   \
    suppress : 28159,                                                                              \
    "prefast believes this routine is obsolete, but it is ok for CDFS to continue using it")
    ExQueueWorkItem(&IrpContext->WorkQueueItem, CriticalWorkQueue);

    return;
} // end UDFAddToWorkque()

_Requires_lock_held_(_Global_critical_region_) NTSTATUS
    UDFFsdPostRequest(_Inout_ PIRP_CONTEXT IrpContext, _Inout_ PIRP Irp)

/*++

Routine Description:

    This routine enqueues the request packet specified by IrpContext to the
    work queue associated with the FileSystemDeviceObject.  This is a FSD
    routine.

Arguments:

    IrpContext - Pointer to the IrpContext to be queued to the Fsp.

    Irp - I/O Request Packet.

Return Value:

    STATUS_PENDING

--*/

{
    PAGED_CODE();

    ASSERT_IRP_CONTEXT(IrpContext);
    ASSERT_IRP(Irp);

    // Posting is a three step operation.  First lock down any buffers
    // in the Irp.  Next cleanup the IrpContext for the post and finally
    // add this to a workque.

    UDFPrePostIrp(IrpContext, Irp);

    UDFAddToWorkque(IrpContext, Irp);

    // And return to our caller

    return STATUS_PENDING;
}


