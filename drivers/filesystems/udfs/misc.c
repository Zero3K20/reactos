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
// define the file specific bug-check id
#define UDF_BUG_CHECK_ID UDF_FILE_MISC

#define UDFFreeIoContext(IO) ExFreePoolWithTag((IO), 0)

/*************************************************************************
*
* Function: UDFExceptionFilter()
*
* Description:
*   This routines allows the driver to determine whether the exception
*   is an "allowed" exception i.e. one we should not-so-quietly consume
*   ourselves, or one which should be propagated onwards in which case
*   we will most likely bring down the machine.
*
*   This routine employs the services of FsRtlIsNtstatusExpected(). This
*   routine returns a BOOLEAN result. A RC of FALSE will cause us to return
*   EXCEPTION_CONTINUE_SEARCH which will probably cause a panic.
*   The FsRtl.. routine returns FALSE iff exception values are (currently) :
*       STATUS_DATATYPE_MISALIGNMENT    ||  STATUS_ACCESS_VIOLATION ||
*       STATUS_ILLEGAL_INSTRUCTION  ||  STATUS_INSTRUCTION_MISALIGNMENT
*
* Expected Interrupt Level (for execution) :
*
*  ?
*
* Return Value: EXCEPTION_EXECUTE_HANDLER/EXECEPTION_CONTINUE_SEARCH
*
*************************************************************************/
LONG
UDFExceptionFilter(PIRP_CONTEXT IrpContext, PEXCEPTION_POINTERS ExceptionPointer)
{
    NTSTATUS ExceptionCode;

    ASSERT_OPTIONAL_IRP_CONTEXT(IrpContext);

    ExceptionCode = ExceptionPointer->ExceptionRecord->ExceptionCode;

    // If the exception is STATUS_IN_PAGE_ERROR, get the I/O error code
    // from the exception record.

    if ((ExceptionCode == STATUS_IN_PAGE_ERROR) &&
        (ExceptionPointer->ExceptionRecord->NumberParameters >= 3))
    {

        ExceptionCode = (NTSTATUS)ExceptionPointer->ExceptionRecord->ExceptionInformation[2];
    }

    if (IrpContext)
    {
        IrpContext->ExceptionStatus = ExceptionCode;
    }

    // check if we should propagate this exception or not
    if (!(FsRtlIsNtstatusExpected(ExceptionCode)))
    {

        // better free up the IrpContext now ...
        if (IrpContext)
        {
            UDFPrint(("    UDF Driver internal error\n"));
            BrutePoint();
        }
        else
        {
            // we are not ok, propagate this exception.
            //  NOTE: we will bring down the machine ...
            //ReturnCode = EXCEPTION_CONTINUE_SEARCH;
            BrutePoint();
        }
    }

    return EXCEPTION_EXECUTE_HANDLER;
} // end UDFExceptionFilter()

/*************************************************************************
*
* Function: UDFExceptionHandler()
*
* Description:
*   One of the routines in the FSD or in the modules we invoked encountered
*   an exception. We have decided that we will "handle" the exception.
*   Therefore we will prevent the machine from a panic ...
*   You can do pretty much anything you choose to in your commercial
*   driver at this point to ensure a graceful exit. In the UDF
*   driver, We shall simply free up the IrpContext (if any), set the
*   error code in the IRP and complete the IRP at this time ...
*
* Expected Interrupt Level (for execution) :
*
*  ?
*
* Return Value: Error code
*
*************************************************************************/
_Requires_lock_held_(_Global_critical_region_) NTSTATUS
    UDFProcessException(_In_opt_ PIRP_CONTEXT IrpContext,
                        _Inout_ PIRP Irp,
                        _In_ NTSTATUS ExceptionCode)
{
    PDEVICE_OBJECT Device;
    PVPB Vpb;
    PETHREAD Thread;

    ASSERT_OPTIONAL_IRP_CONTEXT(IrpContext);
    ASSERT_IRP(Irp);

    // If there is not an irp context, then complete the request with the
    // current status code.

    if (!ARGUMENT_PRESENT(IrpContext))
    {

        UDFCompleteRequest(NULL, Irp, ExceptionCode);
        return ExceptionCode;
    }

    // Get the real exception status from the IrpContext.

    ExceptionCode = IrpContext->ExceptionStatus;
    IrpContext->ExceptionStatus = STATUS_SUCCESS;

    // A mutating write cannot be replayed by the CANT_WAIT dispatch loop
    // or the media-verification handler. The write's finally already
    // released its resources; direct paging paths also need zero bytes.
    if (FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_NO_REPLAY))
    {
        ExceptionCode = UDFNormalizeWriteRetryStatus(IrpContext->Flags, ExceptionCode);
        Irp->IoStatus.Information = 0;
    }

    // If this is an Mdl write request, then take care of the Mdl
    // here so that things get cleaned up properly.  Cc now leaves
    // the MDL in place so a filesystem can retry after clearing an
    // internal condition (FAT does not).

    if ((IrpContext->MajorFunction == IRP_MJ_WRITE) &&
        (FlagOn(IrpContext->MinorFunction, IRP_MN_COMPLETE_MDL) == IRP_MN_COMPLETE_MDL) &&
        (Irp->MdlAddress != NULL))
    {

        PIO_STACK_LOCATION LocalIrpSp = IoGetCurrentIrpStackLocation(Irp);

        CcMdlWriteAbort(LocalIrpSp->FileObject, Irp->MdlAddress);
        Irp->MdlAddress = NULL;
    }

    // Check if we are posting this request.  One of the following must be true
    // if we are to post a request.
    //
    //     - Status code is STATUS_CANT_WAIT and the request is asynchronous
    //         or we are forcing this to be posted.
    //
    //     - Status code is STATUS_VERIFY_REQUIRED and we are at APC level
    //         or higher, or within a guarded region.  Can't wait for IO in
    //         the verify path in this case.
    //
    // Set the MORE_PROCESSING flag in the IrpContext to keep if from being
    // deleted if this is a retryable condition.

    // Note that (children of) UDFFsdPostRequest can raise (Mdl allocation).

    _SEH2_TRY
    {

        if (ExceptionCode == STATUS_CANT_WAIT)
        {

            if (FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_FORCE_POST))
            {

                ExceptionCode = UDFFsdPostRequest(IrpContext, Irp);
            }
        }
        else if ((ExceptionCode == STATUS_VERIFY_REQUIRED) &&
                 FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_TOP_LEVEL) &&
                 (KeGetCurrentIrql() >= APC_LEVEL))
        {

            ExceptionCode = UDFFsdPostRequest(IrpContext, Irp);
        }
    }
    _SEH2_EXCEPT(UDFExceptionFilter(IrpContext, _SEH2_GetExceptionInformation()))
    {

        ExceptionCode = IrpContext->ExceptionStatus;
        IrpContext->ExceptionStatus = STATUS_SUCCESS;
    }
    _SEH2_END;

    // If we posted the request or our caller will retry then just return here.

    if ((ExceptionCode == STATUS_PENDING) || (ExceptionCode == STATUS_CANT_WAIT))
    {

        return ExceptionCode;
    }

    ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_MORE_PROCESSING);

    // Store this error into the Irp for posting back to the Io system.

    Irp->IoStatus.Status = ExceptionCode;

    // FatProcessException does not perform media verification or raise a
    // hard-error popup for a recursive filesystem request. The outer request
    // owns that decision. UDFS stores a private thread context rather than
    // FastFAT's raw top-level marker, so recover the saved Cache Manager marker.
    if (!FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_TOP_LEVEL) &&
        IoIsErrorUserInduced(ExceptionCode))
    {
        if (ExceptionCode == STATUS_VERIFY_REQUIRED &&
            IrpContext->TopLevel != NULL &&
            IrpContext->TopLevel->ThreadContext != NULL &&
            IrpContext->TopLevel->ThreadContext->SavedTopLevelIrp ==
                (PIRP)FSRTL_CACHE_TOP_LEVEL_IRP)
        {
            ExceptionCode = STATUS_FILE_LOCK_CONFLICT;
        }
        UDFCompleteRequest(IrpContext, Irp, ExceptionCode);
        return ExceptionCode;
    }

    if (IoIsErrorUserInduced(ExceptionCode))
    {

        // Check for the various error conditions that can be caused by,
        // and possibly resolved my the user.

        if (ExceptionCode == STATUS_VERIFY_REQUIRED)
        {

            // Now we are at the top level file system entry point.
            //
            // If we have already posted this request then the device to
            // verify is in the original thread.  Find this via the Irp.

            Device = IoGetDeviceToVerify(Irp->Tail.Overlay.Thread);
            IoSetDeviceToVerify(Irp->Tail.Overlay.Thread, NULL);

            //  If there is no device in that location then check in the
            //  current thread.
            if (Device == NULL)
            {

                Device = IoGetDeviceToVerify(PsGetCurrentThread());
                IoSetDeviceToVerify(PsGetCurrentThread(), NULL);

                ASSERT(Device != NULL);

                //  Let's not BugCheck just because the driver screwed up.
                if (Device == NULL)
                {

                    ExceptionCode = STATUS_DRIVER_INTERNAL_ERROR;

                    UDFCompleteRequest(IrpContext, Irp, ExceptionCode);

                    return ExceptionCode;
                }
            }

            UDFPrint(("  use UDFPerformVerify()\n"));
            //  UDFPerformVerify() will do the right thing with the Irp.
            //  If we return STATUS_CANT_WAIT then the current thread
            //  can retry the request.
            return UDFPerformVerify(IrpContext, Irp, Device);
        }

        // The other user induced conditions generate an error unless
        // they have been disabled for this request.

        if (FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_DISABLE_POPUPS))
        {

            UDFPrint(("  DISABLE_POPUPS, complete Irp and return\n"));

            UDFCompleteRequest(IrpContext, Irp, ExceptionCode);
            return ExceptionCode;
        }
        else
        {

            //  Generate a pop-up
            if (IoGetCurrentIrpStackLocation(Irp)->FileObject != NULL)
            {

                Vpb = IoGetCurrentIrpStackLocation(Irp)->FileObject->Vpb;
            }
            else
            {

                Vpb = NULL;
            }
            //  The device to verify is either in my thread local storage
            //  or that of the thread that owns the Irp.
            Thread = Irp->Tail.Overlay.Thread;
            Device = IoGetDeviceToVerify(Thread);

            if (Device == NULL)
            {

                Thread = PsGetCurrentThread();
                Device = IoGetDeviceToVerify(Thread);
                ASSERT(Device != NULL);

                //  Let's not BugCheck just because the driver screwed up.
                if (Device == NULL)
                {

                    UDFCompleteRequest(IrpContext, Irp, ExceptionCode);

                    return ExceptionCode;
                }
            }

            //  This routine actually causes the pop-up.  It usually
            //  does this by queuing an APC to the callers thread,
            //  but in some cases it will complete the request immediately,
            //  so it is very important to IoMarkIrpPending() first.

            IoMarkIrpPending(Irp);
            IoRaiseHardError(Irp, Vpb, Device);

            // We will be handing control back to the caller here, so
            // reset the saved device object.

            IoSetDeviceToVerify(Thread, NULL);

            // The Irp will be completed by Io or resubmitted.  In either
            // case we must clean up the IrpContext here.

            UDFCompleteRequest(IrpContext, NULL, STATUS_SUCCESS);
            return STATUS_PENDING;
        }
    }

    // If it was a normal request from IOManager then complete it

    UDFCompleteRequest(IrpContext, Irp, ExceptionCode);

    UDFPrint(("  return from exception handler with code %x\n", ExceptionCode));
    return (ExceptionCode);
} // end UDFExceptionHandler()

/*************************************************************************
*
* Function: UDFCreateCcb()
*
* Description:
*   Allocate a new CCB structure to represent an open on-disk object.
*   Also initialize the CCB structure to NULL.
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: A pointer to the CCB structure OR NULL.
*
*************************************************************************/
PCCB
UDFCreateCcb()
{
    PCCB NewCcb = NULL;

    NewCcb = (PCCB)ExAllocateFromPagedLookasideList(&UdfData.CcbLookasideList);

    if (!NewCcb)
    {
        return NULL;
    }

    // zero out the allocated memory block
    RtlZeroMemory(NewCcb, sizeof(struct CCB));

    // set up some fields ...
    NewCcb->NodeIdentifier.NodeTypeCode = UDF_NODE_TYPE_CCB;
    NewCcb->NodeIdentifier.NodeByteSize = sizeof(struct CCB);

    return NewCcb;
} // end UDFCreateCcb()

/*************************************************************************
*
* Function: UDFCreateIrpContext()
*
* Description:
*   The UDF FSD creates an IRP context for each request received. This
*   routine simply allocates (and initializes to NULL) a UDFIrpContext
*   structure.
*   Most of the fields in the context structure are then initialized here.
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: A pointer to the IrpContext structure OR NULL.
*
*************************************************************************/
_Ret_maybenull_ PIRP_CONTEXT
UDFCreateIrpContext(_In_ PIRP Irp, _In_ BOOLEAN Wait)
{
    ASSERT(Irp);

    PIRP_CONTEXT NewIrpContext = NULL;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);

    //  The only operations a filesystem device object should ever receive
    //  are create/teardown of fsdo handles and operations which do not
    //  occur in the context of fileobjects (i.e., mount).

    if (UdfDeviceIsFsdo(IrpSp->DeviceObject))
    {

        if (IrpSp->FileObject != NULL && IrpSp->MajorFunction != IRP_MJ_CREATE &&
            IrpSp->MajorFunction != IRP_MJ_CLEANUP && IrpSp->MajorFunction != IRP_MJ_CLOSE)
        {

            ExRaiseStatus(STATUS_INVALID_DEVICE_REQUEST);
        }

        NT_ASSERT(IrpSp->FileObject != NULL ||

                  (IrpSp->MajorFunction == IRP_MJ_FILE_SYSTEM_CONTROL &&
                   IrpSp->MinorFunction == IRP_MN_USER_FS_REQUEST &&
                   IrpSp->Parameters.FileSystemControl.FsControlCode == FSCTL_INVALIDATE_VOLUMES) ||

                  (IrpSp->MajorFunction == IRP_MJ_FILE_SYSTEM_CONTROL &&
                   IrpSp->MinorFunction == IRP_MN_MOUNT_VOLUME) ||

                  IrpSp->MajorFunction == IRP_MJ_SHUTDOWN);
    }

    NewIrpContext =
        (PIRP_CONTEXT)ExAllocateFromNPagedLookasideList(&UdfData.IrpContextLookasideList);

    if (NewIrpContext == NULL)
    {
        return NULL;
    }

    // zero out the allocated memory block
    RtlZeroMemory(NewIrpContext, sizeof(struct IRP_CONTEXT));

    // Set the proper node type code and node byte size
    NewIrpContext->NodeIdentifier.NodeTypeCode = UDF_NODE_TYPE_IRP_CONTEXT;
    NewIrpContext->NodeIdentifier.NodeByteSize = sizeof(struct IRP_CONTEXT);

    // Set the originating Irp field
    NewIrpContext->Irp = Irp;

    // Copy RealDevice for workque algorithms.  We will update this in the Mount or
    // Verify since they have no file objects to use here.

    if (IrpSp->FileObject != NULL)
    {

        NewIrpContext->RealDevice = IrpSp->FileObject->DeviceObject;
    }

    // FatCreateIrpContext carries a write-through handle's policy into every
    // request, including metadata operations. The stack flag is write-only.
    if (IrpSp->FileObject != NULL &&
        (BooleanFlagOn(IrpSp->FileObject->Flags, FO_WRITE_THROUGH) ||
         (IrpSp->MajorFunction == IRP_MJ_WRITE &&
          BooleanFlagOn(Irp->Flags, IRP_NOCACHE) && BooleanFlagOn(IrpSp->Flags, SL_WRITE_THROUGH))))
    {
        SetFlag(NewIrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH);
    }

    if (!UdfDeviceIsFsdo(IrpSp->DeviceObject))
    {

        NewIrpContext->Vcb = &((PVOLUME_DEVICE_OBJECT)IrpSp->DeviceObject)->Vcb;
    }

    //  Major/Minor Function codes
    NewIrpContext->MajorFunction = IrpSp->MajorFunction;
    NewIrpContext->MinorFunction = IrpSp->MinorFunction;

    // Set the wait parameter

    if (Wait)
    {

        SetFlag(NewIrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    }
    else
    {

        SetFlag(NewIrpContext->Flags, IRP_CONTEXT_FLAG_FORCE_POST);
    }

    // Are we top-level ? This information is used by the dispatching code
    // later (and also by the FSD dispatch routine)
    if (IoGetTopLevelIrp() != NULL && IoGetTopLevelIrp() != Irp)
    {
        // We are not top-level. Note this fact in the context structure
        SetFlag(NewIrpContext->Flags, UDF_IRP_CONTEXT_NOT_TOP_LEVEL);
    }

    return NewIrpContext;
} // end UDFCreateIrpContext()

VOID
UDFCleanupIrpContext(_In_ PIRP_CONTEXT IrpContext, _In_ BOOLEAN Post)

/*++

Routine Description:

    This routine is called to cleanup and possibly deallocate the Irp Context.
    If the request is being posted or this Irp Context is possibly on the
    stack then we only cleanup any auxilary structures.

Arguments:

    Post - TRUE if we are posting this request, FALSE if we are deleting
        or retrying this in the current thread.

Return Value:

    None.

--*/

{
    PAGED_CODE();

    // If we aren't doing more processing then deallocate this as appropriate.

    if (!FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_MORE_PROCESSING))
    {

        // If this context is the top level UDFS context then we need to
        // restore the top level thread context.

        if (IrpContext->ThreadContext != NULL)
        {

            UDFRestoreThreadContext(IrpContext);
        }

        // Deallocate the Io context if allocated.

        if (FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_ALLOC_IO) && IrpContext->IoContext != NULL)
        {

            UDFFreeIoContext(IrpContext->IoContext);
        }

        // Deallocate the IrpContext if not from the stack.

        if (!FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_ON_STACK))
        {

            ExFreeToNPagedLookasideList(&UdfData.IrpContextLookasideList, IrpContext);
        }

        // Clear the appropriate flags.
    }
    else if (Post)
    {

        // If this context is the top level CDFS context then we need to
        // restore the top level thread context.

        if (IrpContext->ThreadContext != NULL)
        {

            UDFRestoreThreadContext(IrpContext);
        }

        ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAGS_CLEAR_ON_POST);
    }
    else
    {

        ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAGS_CLEAR_ON_RETRY);
    }

    return;
}

typedef ULONG (*ptrUDFGetParameter)(IN PVCB Vcb, IN PCWSTR Name, IN ULONG DefValue);

VOID
UDFUpdateCompatOption(PVCB Vcb,
                      BOOLEAN Update,
                      BOOLEAN UseCfg,
                      PCWSTR Name,
                      ULONG Flag,
                      BOOLEAN Default)
{
    ptrUDFGetParameter UDFGetParameter = UDFGetRegParameter;

    if (UDFGetParameter(Vcb, Name, Update ? ((Vcb->CompatFlags & Flag) ? TRUE : FALSE) : Default))
    {
        Vcb->CompatFlags |= Flag;
    }
    else
    {
        Vcb->CompatFlags &= ~Flag;
    }
} // end UDFUpdateCompatOption()

VOID
UDFReadRegKeys(PVCB Vcb, BOOLEAN Update, BOOLEAN UseCfg)
{
    ptrUDFGetParameter UDFGetParameter = UDFGetRegParameter;

    // Timeouts for FreeSpaceBitMap & TheWholeDirTree flushes
    Vcb->BM_FlushPriod =
        UDFGetParameter(Vcb, UDF_BM_FLUSH_PERIOD_NAME, Update ? Vcb->BM_FlushPriod : 0);
    if (!Vcb->BM_FlushPriod)
    {
        Vcb->BM_FlushPriod = UDF_DEFAULT_BM_FLUSH_TIMEOUT;
    }
    else if (Vcb->BM_FlushPriod == (ULONG)-1)
    {
        Vcb->BM_FlushPriod = 0;
    }
    Vcb->Tree_FlushPriod =
        UDFGetParameter(Vcb, UDF_TREE_FLUSH_PERIOD_NAME, Update ? Vcb->Tree_FlushPriod : 0);
    if (!Vcb->Tree_FlushPriod)
    {
        Vcb->Tree_FlushPriod = UDF_DEFAULT_TREE_FLUSH_TIMEOUT;
    }
    else if (Vcb->Tree_FlushPriod == (ULONG)-1)
    {
        Vcb->Tree_FlushPriod = 0;
    }
    Vcb->SkipCountLimit =
        UDFGetParameter(Vcb, UDF_NO_UPDATE_PERIOD_NAME, Update ? Vcb->SkipCountLimit : 0);
    if (!Vcb->SkipCountLimit)
        Vcb->SkipCountLimit = -1;

    // The mimimum FileSize increment when we'll decide not to allocate
    // on-disk space.
    Vcb->SparseThreshold =
        UDFGetParameter(Vcb, UDF_SPARSE_THRESHOLD_NAME, Update ? Vcb->SparseThreshold : 0);
    if (!Vcb->SparseThreshold)
        Vcb->SparseThreshold = UDF_DEFAULT_SPARSE_THRESHOLD;

    // Should we update AttrFileTime on Attr changes
    UDFUpdateCompatOption(Vcb,
                          Update,
                          UseCfg,
                          UDF_UPDATE_TIMES_ATTR,
                          UDF_VCB_IC_UPDATE_ATTR_TIME,
                          FALSE);
    // Windows build tools use LastWriteTime to decide whether an output is
    // newer than its inputs.  This driver does not currently load per-volume
    // registry options (UDFGetRegParameter returns the default), so leaving
    // this disabled makes in-place writes retain their old timestamp.
    UDFUpdateCompatOption(Vcb,
                          Update,
                          UseCfg,
                          UDF_UPDATE_TIMES_MOD,
                          UDF_VCB_IC_UPDATE_MODIFY_TIME,
                          TRUE);
    // Should we update AccessFileTime on Exec & so on.
    UDFUpdateCompatOption(Vcb,
                          Update,
                          UseCfg,
                          UDF_UPDATE_TIMES_ACCS,
                          UDF_VCB_IC_UPDATE_ACCESS_TIME,
                          FALSE);
    // Should we update Archive bit
    UDFUpdateCompatOption(Vcb,
                          Update,
                          UseCfg,
                          UDF_UPDATE_ATTR_ARCH,
                          UDF_VCB_IC_UPDATE_ARCH_BIT,
                          FALSE);
    // Should we update Dir's Times & Attrs on Modify
    UDFUpdateCompatOption(Vcb,
                          Update,
                          UseCfg,
                          UDF_UPDATE_DIR_TIMES_ATTR_W,
                          UDF_VCB_IC_UPDATE_DIR_WRITE,
                          FALSE);
    // Should we update Dir's Times & Attrs on Access
    UDFUpdateCompatOption(Vcb,
                          Update,
                          UseCfg,
                          UDF_UPDATE_DIR_TIMES_ATTR_R,
                          UDF_VCB_IC_UPDATE_DIR_READ,
                          FALSE);
    // Should we allow user to change Access Time for unchanged Directory
    UDFUpdateCompatOption(Vcb,
                          Update,
                          UseCfg,
                          UDF_ALLOW_UPDATE_TIMES_ACCS_UCHG_DIR,
                          UDF_VCB_IC_UPDATE_UCHG_DIR_ACCESS_TIME,
                          FALSE);
    // Should we read LONG_ADs with invalid PartitionReferenceNumber
    // (generated by Nero Instant Burner)?
    UDFUpdateCompatOption(Vcb,
                          Update,
                          UseCfg,
                          UDF_INSTANT_COMPAT_ALLOC_DESCS,
                          UDF_VCB_IC_INSTANT_COMPAT_ALLOC_DESCS,
                          TRUE);

    // Should we ignore FO_SEQUENTIAL_ONLY
    UDFUpdateCompatOption(Vcb,
                          Update,
                          UseCfg,
                          UDF_IGNORE_SEQUENTIAL_IO,
                          UDF_VCB_IC_IGNORE_SEQUENTIAL_IO,
                          FALSE);

    if (!Update)
    {

        Vcb->NoFreeRelocationSpaceVolumeAction =
            (UCHAR)UDFGetParameter(Vcb, UDF_NO_SPARE_BEHAVIOR, UDF_PART_DAMAGED_RW);
        if (Vcb->NoFreeRelocationSpaceVolumeAction > 1)
        {
            Vcb->NoFreeRelocationSpaceVolumeAction = UDF_PART_DAMAGED_RW;
        }

        // Set dirty volume mount mode
        if (UDFGetParameter(Vcb, UDF_DIRTY_VOLUME_BEHAVIOR, UDF_PART_DAMAGED_RO))
        {
            Vcb->CompatFlags |= UDF_VCB_IC_DIRTY_RO;
        }
    }
    return;
} // end UDFReadRegKeys()

ULONG
UDFGetRegParameter(IN PVCB Vcb, IN PCWSTR Name, IN ULONG DefValue)
{
    return DefValue;
} // end UDFGetRegParameter()

VOID
UDFDeleteVCB(PIRP_CONTEXT IrpContext, PVCB Vcb)
{
    UDFPrint(("UDFDeleteVCB\n"));

    // FatCheckForDismount defers deletion until outstanding users drain.
    // Never wait for posted workers while holding the global/VCB resources.
    ASSERT(!UDFVolumeHasPostedRequests(Vcb));

#ifdef UDF_DBG
    _SEH2_TRY
    {
        if (!ExIsResourceAcquiredShared(&UdfData.GlobalDataResource))
        {
            UDFPrint(("UDF: attempt to access to not protected data\n"));
            UDFPrint(("UDF: UDFGlobalData\n"));
            BrutePoint();
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        BrutePoint();
    }
    _SEH2_END;
#endif

    _SEH2_TRY
    {
        // Remove the disconnected owner before destructive cleanup. A
        // failure cannot authorize another dismount scan to replay it.
        RemoveEntryList(&(Vcb->VcbLinks));
        // FatSyncUninitializeCacheMap: cache callbacks must finish while
        // the VCB's mapping and synchronization objects are still valid.
        UDFUnpinBitmapPage(Vcb);
        UDFDeleteBitmapStream(Vcb);
        UDFCowTeardown(Vcb);
        // UDFCleanupVCB may take DlocResource while freeing its cache.
        // FastFAT destroys associated objects before deleting their locks.
        UDFCleanupVCB(Vcb);
    }
    _SEH2_FINALLY
    {
        // Final VPB detachment consumed caller ownership. Do not delete an
        // acquired ERESOURCE or leave it held if cache teardown raises.
        UDFReleaseVcb(IrpContext, Vcb);
        // No request may continue using a disconnected, possibly partially
        // destroyed VCB, including an exceptional final-delete path.
        if (IrpContext && IrpContext->Vcb == Vcb)
            IrpContext->Vcb = NULL;
    }
    _SEH2_END;

    // If callback teardown raised, retain the detached volume instead of
    // destroying resources which may still be in use.
    UDFPrint(("UDF: Delete resources\n"));
    PERESOURCE Resources[] = {
        &Vcb->VcbResource, &Vcb->BitMapResource1, &Vcb->MetadataGrowResource,
        &Vcb->CowResource, &Vcb->DlocResource, &Vcb->DlocResource2,
        &Vcb->PreallocResource
    };
    ULONG ResourceCount = RTL_NUMBER_OF(Resources);
    while (ResourceCount)
    {
        NTSTATUS Status = UDFDeleteResource(Resources[--ResourceCount]);
        if (!NT_SUCCESS(Status))
        {
            // This is a terminal, detached owner, not a retryable volume.
            // Do not delete the device containing a still-live resource.
            ExRaiseStatus(STATUS_IO_DEVICE_ERROR);
        }
    }

    UDFPrint(("UDF: Cleanup VCB\n"));
    ASSERT(IsListEmpty(&(Vcb->NextNotifyIRP)));
    FsRtlNotifyUninitializeSync(&Vcb->NotifySync);

    // Chuck the backpocket Vpb we kept just in case.
    UDFFreePool((PVOID *)&Vcb->SwapVpb);

    // If there is a Vpb then we must delete it ourselves.
    UDFFreePool((PVOID *)&Vcb->Vpb);

    IoDeleteDevice((PDEVICE_OBJECT)CONTAINING_RECORD(Vcb, struct VOLUME_DEVICE_OBJECT, Vcb));

} // end UDFDeleteVCB()

VOID
UDFSetModified(IN PVCB Vcb)
{
    if (InterlockedIncrement((PLONG) & (Vcb->Modified)) & 0x80000000)
        Vcb->Modified = 2;
} // end UDFSetModified()

VOID
UDFPreClrModified(IN PVCB Vcb)
{
    Vcb->Modified = 1;
} // end UDFPreClrModified()

VOID
UDFClrModified(IN PVCB Vcb)
{
    UDFPrint(("ClrModified\n"));
    InterlockedDecrement((PLONG)&Vcb->Modified);
} // end UDFClrModified()

NTSTATUS
UDFToggleMediaEjectDisable(IN PVCB Vcb, IN BOOLEAN PreventRemoval)
{
    PREVENT_MEDIA_REMOVAL Prevent;
    NTSTATUS Status;

    ASSERT_EXCLUSIVE_VCB(Vcb);
    if (PreventRemoval == BooleanFlagOn(Vcb->VcbState, UDF_VCB_FLAGS_MEDIA_LOCKED))
        return STATUS_SUCCESS;

    Prevent.PreventMediaRemoval = PreventRemoval;
    Status = UDFPerformDevIoCtrl(IOCTL_DISK_MEDIA_REMOVAL,
                                 Vcb->TargetDeviceObject,
                                 &Prevent, sizeof(Prevent), NULL, 0, FALSE, NULL);
    if (NT_SUCCESS(Status))
    {
        if (PreventRemoval)
            SetFlag(Vcb->VcbState, UDF_VCB_FLAGS_MEDIA_LOCKED);
        else
            ClearFlag(Vcb->VcbState, UDF_VCB_FLAGS_MEDIA_LOCKED);
    }
    return Status;
}

/*++

Routine Description:

    This routine completes a Irp and cleans up the IrpContext.  Either or
    both of these may not be specified.

Arguments:

    Irp - Supplies the Irp being processed.

    Status - Supplies the status to complete the Irp with

Return Value:

    None.

--*/
VOID
UDFCompleteRequest(_Inout_opt_ PIRP_CONTEXT IrpContext OPTIONAL,
                   _Inout_opt_ PIRP Irp OPTIONAL,
                   _In_ NTSTATUS Status)
{
    ASSERT_OPTIONAL_IRP_CONTEXT(IrpContext);
    ASSERT_OPTIONAL_IRP(Irp);

    //  Cleanup the IrpContext if passed in here.

    if (ARGUMENT_PRESENT(IrpContext))
    {

        UDFCleanupIrpContext(IrpContext, FALSE);
    }

    //  If we have an Irp then complete the irp.

    if (ARGUMENT_PRESENT(Irp))
    {

        //  Clear the information field in case we have used this Irp
        //  internally.

        if (NT_ERROR(Status) && FlagOn(Irp->Flags, IRP_INPUT_OPERATION))
        {

            Irp->IoStatus.Information = 0;
        }

        Irp->IoStatus.Status = Status;

        AssertVerifyDeviceIrp(Irp);

        IoCompleteRequest(Irp, IO_DISK_INCREMENT);
    }

    return;
}

VOID
UDFSetThreadContext(_Inout_ PIRP_CONTEXT IrpContext, _In_ PTHREAD_CONTEXT ThreadContext)

/*++

Routine Description:

    This routine is called at each Fsd/Fsp entry point set up the IrpContext
    and thread local storage to track top level requests.  If there is
    not a Udfs context in the thread local storage then we use the input one.
    Otherwise we use the one already there.  This routine also updates the
    IrpContext based on the state of the top-level context.

    If the TOP_LEVEL flag in the IrpContext is already set when we are called
    then we force this request to appear top level.

Arguments:

    ThreadContext - Address on stack for local storage if not already present.

    ForceTopLevel - We force this request to appear top level regardless of
        any previous stack value.

Return Value:

    None

--*/

{
    PTHREAD_CONTEXT CurrentThreadContext;
    ULONG_PTR StackTop;
    ULONG_PTR StackBottom;

    PAGED_CODE();

    ASSERT_IRP_CONTEXT(IrpContext);

    //  Get the current top-level irp out of the thread storage.
    //  If NULL then this is the top-level request.

    CurrentThreadContext = (PTHREAD_CONTEXT)IoGetTopLevelIrp();

    if (CurrentThreadContext == NULL)
    {

        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_TOP_LEVEL);
    }

    // Initialize the input context unless we are using the current
    // thread context block.  We use the new block if our caller
    // specified this or the existing block is invalid.
    //
    // The following must be true for the current to be a valid Cdfs context.
    //
    //      Structure must lie within current stack.
    //      Address must be ULONG aligned.
    //      Cdfs signature must be present.
    //
    // If this is not a valid Cdfs context then use the input thread
    // context and store it in the top level context.

    // FastFAT already uses IoGetStackLimits, including on NT 5.x.
    // Avoid IoWithinStackLimits, which is unavailable on older kernels.
    IoGetStackLimits(&StackTop, &StackBottom);

#pragma warning(suppress : 6011) // Bug in PREFast around bitflag operations
    if (FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_TOP_LEVEL) ||
        (((ULONG_PTR)CurrentThreadContext < StackTop) ||
         (StackBottom < sizeof(struct THREAD_CONTEXT)) ||
         ((ULONG_PTR)CurrentThreadContext > StackBottom - sizeof(struct THREAD_CONTEXT)) ||
         FlagOn((ULONG_PTR)CurrentThreadContext, sizeof(PVOID) - 1) ||
         (CurrentThreadContext->Udfs != 0x53464444)))
    {

        ThreadContext->Udfs = 0x53464444;
        ThreadContext->SavedTopLevelIrp = (PIRP)CurrentThreadContext;
        ThreadContext->TopLevelIrpContext = IrpContext;
        IoSetTopLevelIrp((PIRP)ThreadContext);

        IrpContext->TopLevel = IrpContext;
        IrpContext->ThreadContext = ThreadContext;

        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_TOP_LEVEL_UDFS);

        //  Otherwise use the IrpContext in the thread context.
    }
    else
    {

        IrpContext->TopLevel = CurrentThreadContext->TopLevelIrpContext;
    }

    return;
}


#include "Include/regtools.c"
