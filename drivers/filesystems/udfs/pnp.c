////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*************************************************************************
*
* File: Pnp.cpp
*
* Module: UDF File System Driver (Kernel mode execution only)
*
* Description:
*    This module implements the Plug and Play routines for UDF called by
*    the dispatch driver.
*
*************************************************************************/

#include "udffs.h"

// define the file specific bug-check id
#define UDF_BUG_CHECK_ID UDF_FILE_PNP

/* Adapted from the supplied FastFAT PnP routines (Microsoft Corporation,
 * 1989-2000). UDF has a separate VCB reference count and an inverted
 * UDFCheckForDismount return convention: TRUE means still present. */
static NTSTATUS UDFPnpQueryRemove(PIRP_CONTEXT IrpContext, PIRP Irp, PVCB Vcb);
static NTSTATUS UDFPnpRemove(PIRP_CONTEXT IrpContext, PIRP Irp, PVCB Vcb,
                            BOOLEAN Surprise);
NTSTATUS UDFPnpCancelRemove(PIRP_CONTEXT IrpContext, PIRP Irp, PVCB Vcb);

/*
    This is the common routine for doing PnP operations called
    by both the fsd and fsp threads

Arguments:

    Irp - Supplies the Irp to process

Return Value:

    NTSTATUS - The return status for the operation
 */
NTSTATUS
UDFCommonPnp(PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN PassThrough = FALSE;

    PIO_STACK_LOCATION IrpSp;

    PVOLUME_DEVICE_OBJECT OurDeviceObject;
    PVCB Vcb;

    PAGED_CODE();

    // Global lock object is acquired based on internal book-keeping
    _Analysis_suppress_lock_checking_(UdfData.GlobalDataResource);

    UDFPrint(("UDFCommonPnp\n"));

    // Get the current Irp stack location.
    IrpSp = IoGetCurrentIrpStackLocation(Irp);

    // Find our Vcb. This is tricky since we have no file object in the Irp.
    OurDeviceObject = (PVOLUME_DEVICE_OBJECT)IrpSp->DeviceObject;

    // IO holds a handle reference on our VDO and holds the device lock, which
    // syncs us against mounts/verifies.  However we hold no reference on the
    // volume, which may already have been torn down (and the Vpb freed), for
    // example by a force dismount. Check for this condition. We must hold this
    // lock until the pnp worker functions take additional locks/refs on the Vcb.

    UDFAcquireUdfData(IrpContext);

    // Make sure this device object really is big enough to be a volume device
    // object.  If it isn't, we need to get out before we try to reference some
    // field that takes us past the end of an ordinary device object.

#pragma prefast(suppress : 28175,                                                                  \
                "this is a filesystem driver, touching the size member is allowed")
    if (OurDeviceObject->DeviceObject.Size != sizeof(struct VOLUME_DEVICE_OBJECT) ||
        NodeType(&OurDeviceObject->Vcb) != UDF_NODE_TYPE_VCB)
    {

        // We were called with something we don't understand.

        Status = STATUS_INVALID_PARAMETER;
        UDFReleaseUdfData(IrpContext);
        UDFCompleteRequest(IrpContext, Irp, Status);
        return Status;
    }

    // Force all PnP operations to be synchronous.
    IrpContext->Flags |= IRP_CONTEXT_FLAG_WAIT;

    Vcb = &OurDeviceObject->Vcb;
    ASSERT_VCB(Vcb);

    //  Check that the Vcb hasn't already been deleted.  If so,  just pass the
    //  request through to the driver below,  we don't need to do anything.
    //

    if (NULL == Vcb->Vpb)
    {

        PassThrough = TRUE;
    }
    else
    {

        //
        //  Case on the minor code.
        //

        switch (IrpSp->MinorFunction)
        {

            case IRP_MN_QUERY_REMOVE_DEVICE:

                Status = UDFPnpQueryRemove(IrpContext, Irp, Vcb);
                break;

            case IRP_MN_SURPRISE_REMOVAL:

                Status = UDFPnpRemove(IrpContext, Irp, Vcb, TRUE);
                break;

            case IRP_MN_REMOVE_DEVICE:

                Status = UDFPnpRemove(IrpContext, Irp, Vcb, FALSE);
                break;

            case IRP_MN_CANCEL_REMOVE_DEVICE:

                Status = UDFPnpCancelRemove(IrpContext, Irp, Vcb);
                break;

            default:

                PassThrough = TRUE;
                break;
        }
    }

    if (PassThrough)
    {

        UDFReleaseUdfData(IrpContext);

        // Just pass the IRP on.  As we do not need to be in the
        // way on return, ellide ourselves out of the stack.

        IoSkipCurrentIrpStackLocation(Irp);

        Status = IoCallDriver(Vcb->TargetDeviceObject, Irp);

        // Cleanup our Irp Context.  The driver has completed the Irp.

        UDFCompleteRequest(IrpContext, NULL, STATUS_SUCCESS);
    }

    return Status;
}

/* Common FastFAT synchronous lower-stack forwarding sequence. Its
 * completion routine retains the IRP for the caller's dismount processing. */
static NTSTATUS
UDFPnpForwardSynchronous(PVCB Vcb, PIRP Irp)
{
    KEVENT Event;
    NTSTATUS Status;

    IoCopyCurrentIrpStackLocationToNext(Irp);
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoSetCompletionRoutine(Irp, UDFHijackCompletionRoutine, &Event, TRUE, TRUE, TRUE);
    Status = IoCallDriver(Vcb->TargetDeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        (VOID) KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Irp->IoStatus.Status;
    }
    else if (NT_SUCCESS(Status))
        Status = Irp->IoStatus.Status;
    // The completion routine retained the IRP. A pending final status
    // cannot authorize query-remove or be completed back to the caller.
    return Status == STATUS_PENDING ? STATUS_IO_DEVICE_ERROR : Status;
}

/* UDF's existing VCB reference, corresponding to FatPnpAdjustVpbRefCount. */
static VOID
UDFPnpAdjustVcbReference(PIRP_CONTEXT IrpContext, PVCB Vcb, LONG Delta)
{
    UDFLockVcb(IrpContext, Vcb);
    ASSERT(Delta > 0 || Vcb->VcbReference > 0);
    Vcb->VcbReference += Delta;
    UDFUnlockVcb(IrpContext, Vcb);
}

static NTSTATUS
UDFPnpQueryRemove(PIRP_CONTEXT IrpContext, PIRP Irp, PVCB Vcb)
{
    NTSTATUS Status;
    BOOLEAN GlobalHeld = TRUE;
    BOOLEAN VcbHeld = FALSE;
    BOOLEAN ReferenceHeld = FALSE;
    BOOLEAN VcbPresent = TRUE;

    PAGED_CODE();
    ASSERT_EXCLUSIVE_CDDATA;

    _SEH2_TRY
    {
        UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
        VcbHeld = TRUE;

        // Keep the VCB alive across UDFLockVolumeInternal's lazy-writer wait
        // and the subsequent drop/reacquire of the global and VCB locks.
        UDFPnpAdjustVcbReference(IrpContext, Vcb, 1);
        ReferenceHeld = TRUE;
        UDFReleaseUdfData(IrpContext);
        GlobalHeld = FALSE;

        Status = UDFLockVolumeInternal(IrpContext, Vcb, NULL);

        UDFReleaseVcb(IrpContext, Vcb);
        VcbHeld = FALSE;
        UDFAcquireUdfData(IrpContext);
        GlobalHeld = TRUE;
        UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
        VcbHeld = TRUE;

        UDFPnpAdjustVcbReference(IrpContext, Vcb, -1);
        ReferenceHeld = FALSE;

        if (NT_SUCCESS(Status))
        {
            // The lock-volume operation releases the VCB while waiting.
            // Check again after reacquiring in global/VCB order.
            if (!Vcb->Vpb || Vcb->VcbCondition != VcbMounted ||
                !FlagOn(Vcb->VcbState, VCB_STATE_LOCKED) ||
                Vcb->VolumeLockFileObject != NULL)
            {
                Status = STATUS_DEVICE_BUSY;
            }
            else
            {
                Status = UDFPnpForwardSynchronous(Vcb, Irp);
                if (NT_SUCCESS(Status))
                {
                    // The dismount checker consumes this acquisition even
                    // if terminal cleanup raises. Never release it twice.
                    VcbHeld = FALSE;
                    VcbPresent = UDFCheckForDismountHeld(IrpContext, Vcb, TRUE);
                    if (VcbPresent)
                    {
                        // Global ownership keeps the surviving VCB alive.
                        UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
                        VcbHeld = TRUE;
                        NT_ASSERT(Vcb->VcbCondition == VcbDismountInProgress);
                        if (Vcb->VcbReference != 0)
                            Status = STATUS_DEVICE_BUSY;
                    }
                }
            }
        }
    }
    _SEH2_FINALLY
    {
        // The temporary reference must be retired even if locking raises.
        // UDFLockVolumeInternal returns/unwinds with the VCB held.
        if (ReferenceHeld)
            UDFPnpAdjustVcbReference(IrpContext, Vcb, -1);
        if (VcbPresent && VcbHeld)
            UDFReleaseVcb(IrpContext, Vcb);
        if (GlobalHeld)
            UDFReleaseUdfData(IrpContext);
    }
    _SEH2_END;

    UDFCompleteRequest(IrpContext, Irp, Status);
    return Status;
}

/* Remove and surprise-remove share FastFAT's forward/dismount/finally
 * sequence. Preserve UDF's different system-lock invalidation policies. */
static NTSTATUS
UDFPnpRemove(PIRP_CONTEXT IrpContext, PIRP Irp, PVCB Vcb, BOOLEAN Surprise)
{
    NTSTATUS Status;
    BOOLEAN VcbHeld = FALSE;

    PAGED_CODE();
    ASSERT_EXCLUSIVE_CDDATA;

    _SEH2_TRY
    {
        UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
        VcbHeld = TRUE;

        if (Surprise || !NT_SUCCESS(UDFUnlockVolumeInternal(Vcb, NULL)))
        {
            UDFLockVcb(IrpContext, Vcb);
            if (Vcb->VcbCondition != VcbDismountInProgress)
                UDFUpdateVcbCondition(Vcb, VcbInvalid);
            UDFUnlockVcb(IrpContext, Vcb);
        }

        Status = UDFPnpForwardSynchronous(Vcb, Irp);
        VcbHeld = FALSE;
        UDFCheckForDismountHeld(IrpContext, Vcb, TRUE);
    }
    _SEH2_FINALLY
    {
        if (VcbHeld)
            UDFReleaseVcb(IrpContext, Vcb);
        UDFReleaseUdfData(IrpContext);
    }
    _SEH2_END;

    UDFCompleteRequest(IrpContext, Irp, Status);
    return Status;
}

_Requires_lock_held_(_Global_critical_region_)
    _Releases_nonreentrant_lock_(UdfData.GlobalDataResource) NTSTATUS
    UDFPnpCancelRemove(_Inout_ PIRP_CONTEXT IrpContext, _Inout_ PIRP Irp, _Inout_ PVCB Vcb)

/*++

Routine Description:

    This routine handles the PnP cancel remove operation.  This is our
    notification that a previously proposed remove (query) was eventually
    vetoed by a component.  The filesystem is responsible for cleaning up
    and getting ready for more IO.

Arguments:

    Irp - Supplies the Irp to process

    Vcb - Supplies the volume being removed.

Return Value:

    NTSTATUS - The return status for the operation

--*/

{
    NTSTATUS Status;
    BOOLEAN GlobalHeld = TRUE;
    BOOLEAN VcbHeld = FALSE;

    PAGED_CODE();

    ASSERT_EXCLUSIVE_CDDATA;

    // CANCEL - a previous QUERY has been rescinded as a result
    // of someone vetoing.  Since PnP cannot figure out who may
    // have gotten the QUERY (think about it: stacked drivers),
    // we must expect to deal with getting a CANCEL without having
    // seen the QUERY.

    // For UDFS, this is quite easy.  In fact, we can't get a
    // CANCEL if the underlying drivers succeeded the QUERY since
    // we disconnect the Vpb on our dismount initiation.  This is
    // actually pretty important because if PnP could get to us
    // after the disconnect we'd be thoroughly unsynchronized
    // with respect to the Vcb getting torn apart - merely referencing
    // the volume device object is insufficient to keep us intact.

    // FastFAT keeps the VCB held until the lower dispatch returns.
    _SEH2_TRY
    {
        UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
        VcbHeld = TRUE;
        UDFReleaseUdfData(IrpContext);
        GlobalHeld = FALSE;
        // Benign when no query-remove preceded this cancel.
        (VOID) UDFUnlockVolumeInternal(Vcb, NULL);
        IoSkipCurrentIrpStackLocation(Irp);
        Status = IoCallDriver(Vcb->TargetDeviceObject, Irp);
    }
    _SEH2_FINALLY
    {
        if (VcbHeld)
            UDFReleaseVcb(IrpContext, Vcb);
        if (GlobalHeld)
            UDFReleaseUdfData(IrpContext);
    }
    _SEH2_END;

    UDFCompleteRequest(IrpContext, NULL, STATUS_SUCCESS);

    return Status;
}

