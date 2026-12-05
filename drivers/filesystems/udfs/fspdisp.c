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

/* Adapted from FatRemoveOverflowEntry in the supplied FastFAT fspdisp.c. */
static PVOID
UDFRemoveOverflowEntry(PVOLUME_DEVICE_OBJECT VolDo)
{
    PVOID Entry;
    KIRQL SavedIrql;

    KeAcquireSpinLock(&VolDo->OverflowQueueSpinLock, &SavedIrql);
    if (VolDo->OverflowQueueCount > 0)
    {
        VolDo->OverflowQueueCount -= 1;
        Entry = RemoveHeadList(&VolDo->OverflowQueue);
    }
    else
    {
        ASSERT(VolDo->PostedRequestCount > 0);
        VolDo->PostedRequestCount -= 1;
        Entry = NULL;
    }
    KeReleaseSpinLock(&VolDo->OverflowQueueSpinLock, SavedIrql);
    return Entry;
}

/* FastFAT's final-reference dismount check, extended to UDF's posted workers.
 * The worker still owns a device-object reference, not a live VCB reference.
 * Confirm membership under the global resource before touching VCB resources. */
VOID
UDFRecheckPostedDismount(PVOLUME_DEVICE_OBJECT VolDo)
{
    struct IRP_CONTEXT Context = {0};
    PLIST_ENTRY Link;
    BOOLEAN GlobalHeld = FALSE;

    if (UDFVolumeHasPostedRequests(&VolDo->Vcb))
        return;

    Context.NodeIdentifier.NodeTypeCode = UDF_NODE_TYPE_IRP_CONTEXT;
    Context.NodeIdentifier.NodeByteSize = sizeof(Context);
    Context.MajorFunction = IRP_MJ_CLOSE;
    Context.Flags = IRP_CONTEXT_FLAG_WAIT | IRP_CONTEXT_FLAG_ON_STACK;

    FsRtlEnterFileSystem();
    _SEH2_TRY
    {
        GlobalHeld = UDFAcquireUdfData(&Context);
        for (Link = GlobalHeld ? UdfData.VcbQueue.Flink : &UdfData.VcbQueue;
             Link != &UdfData.VcbQueue; Link = Link->Flink)
        {
            PVCB Vcb = CONTAINING_RECORD(Link, struct VCB, VcbLinks);
            if (Vcb == &VolDo->Vcb)
            {
                if (Vcb->VcbCondition != VcbMounted &&
                    Vcb->VcbCondition != VcbMountInProgress &&
                    !UDFVolumeHasPostedRequests(Vcb))
                {
                    Context.Vcb = Vcb;
                    Context.RealDevice = Vcb->Vpb ? Vcb->Vpb->RealDevice : NULL;
                    _SEH2_TRY
                    {
                        UDFCheckForDismount(&Context, Vcb, FALSE);
                    }
                    _SEH2_EXCEPT(UDFExceptionFilter(&Context, _SEH2_GetExceptionInformation()))
                    {
                        // No IRP remains to complete. Leave a failed dismount
                        // for the next normal volume scan, without retrying it here.
                        UDFPrint(("Posted dismount recheck failed: %08x\n", Context.ExceptionStatus));
                    }
                    _SEH2_END;
                }
                break;
            }
        }
    }
    _SEH2_FINALLY
    {
        if (GlobalHeld)
            UDFReleaseUdfData(&Context);
        FsRtlExitFileSystem();
    }
    _SEH2_END;
}

/*************************************************************************
*
* Function: UDFFspDispatch()
*
* Description:
*   The common dispatch routine invoked in the context of a system worker
*   thread. All we do here is pretty much case off the major function
*   code and invoke the appropriate FSD dispatch routine for further
*   processing.
*
* Expected Interrupt Level (for execution) :
*
*   IRQL PASSIVE_LEVEL
*
* Return Value: None
*
*************************************************************************/
VOID NTAPI
UDFFspDispatch(IN PVOID Context // actually is a pointer to IRPContext structure
)
{
    struct THREAD_CONTEXT ThreadContext = {0};
    PIRP_CONTEXT IrpContext = (PIRP_CONTEXT)Context;
    NTSTATUS Status;

    PIRP Irp = IrpContext->Irp;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);

    PVOLUME_DEVICE_OBJECT VolDo = NULL;

    // If this request has an associated volume device object, remember it.

    if (IrpContext->Vcb != NULL)
    {

        VolDo = CONTAINING_RECORD(IrpSp->DeviceObject, struct VOLUME_DEVICE_OBJECT, DeviceObject);
    }

    // Now case on the function code.  For each major function code,
    // either call the appropriate worker routine.  This routine that
    // we call is responsible for completing the IRP, and not us.
    // That way the routine can complete the IRP and then continue
    // post processing as required.  For example, a read can be
    // satisfied right away and then read can be done.
    //
    // We'll do all of the work within an exception handler that
    // will be invoked if ever some underlying operation gets into
    // trouble.

    while (TRUE)
    {
        PIRP SavedTopLevel = IoGetTopLevelIrp();

        // Set all the flags indicating we are in the Fsp.

        SetFlag(IrpContext->Flags, IRP_CONTEXT_FSP_FLAGS);

        FsRtlEnterFileSystem();

        UDFSetThreadContext(IrpContext, &ThreadContext);

        while (TRUE)
        {

            _SEH2_TRY
            {

                // Reinitialize for the next try at completing this
                // request.

                Status = IrpContext->ExceptionStatus = STATUS_SUCCESS;

                // Initialize the Io status field in the Irp.

                Irp->IoStatus.Status = STATUS_SUCCESS;
                Irp->IoStatus.Information = 0;

                // Case on the major irp code.

                Status = UDFDispatchRequest(IrpContext, Irp);
            }
            _SEH2_EXCEPT(UDFExceptionFilter(IrpContext, _SEH2_GetExceptionInformation()))
            {

                Status = UDFProcessException(IrpContext, Irp, _SEH2_GetExceptionCode());
            }
            _SEH2_END;

            // Break out of the loop if we didn't get CANT_WAIT.

            if (Status != STATUS_CANT_WAIT)
            {
                break;
            }

            // We are retrying this request.  Cleanup the IrpContext for the retry.

            SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_MORE_PROCESSING);
            UDFCleanupIrpContext(IrpContext, FALSE);
        }

        // FatFspDispatch explicitly restores its top-level marker.
        // UDF normally restores this during context cleanup/posting.
        IoSetTopLevelIrp(SavedTopLevel);
        FsRtlExitFileSystem();

        //  If there are any entries on this volume's overflow queue, service
        //  them.

        if (VolDo != NULL)
        {

            PVOID Entry = UDFRemoveOverflowEntry(VolDo);

            //
            //  There wasn't an entry, break out of the loop and return to
            //  the Ex Worker thread.
            //

            if (Entry == NULL)
            {

                break;
            }

            //
            //  Extract the IrpContext , Irp, set wait to TRUE, and loop.
            //

            IrpContext = CONTAINING_RECORD(Entry, struct IRP_CONTEXT, WorkQueueItem.List);

            Irp = IrpContext->Irp;
            IrpSp = IoGetCurrentIrpStackLocation(Irp);
            __analysis_assert(IrpSp != 0);

            continue;
        }

        break;
    }

    // Paired with the reference taken when starting this volume worker.
    if (VolDo != NULL)
    {
        _SEH2_TRY
        {
            UDFRecheckPostedDismount(VolDo);
        }
        _SEH2_FINALLY
        {
            ObDereferenceObject(&VolDo->DeviceObject);
        }
        _SEH2_END;
    }

    return;
} // end UDFFspDispatch()


