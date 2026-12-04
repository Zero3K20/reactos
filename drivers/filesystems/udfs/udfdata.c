////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*************************************************************************
*
* File: Close.cpp
*
* Module: UDF File System Driver (Kernel mode execution only)
*
* Description:
*   Contains code to handle the "Close" dispatch entry point.
*
*************************************************************************/

#include "udffs.h"

typedef NTSTATUS (*PUDF_COMMON_DISPATCH)(PIRP_CONTEXT IrpContext, PIRP Irp);

static NTSTATUS
UDFFsdDispatch(_In_ PDEVICE_OBJECT DeviceObject,
               _Inout_ PIRP Irp,
               _In_ PUDF_COMMON_DISPATCH CommonDispatch)

/*++

Routine Description:

    This is the driver entry to all of the Fsd dispatch points.

    Each major function has its own entry point, which calls this routine
    with the corresponding common-operation handler.  This routine manages
    the IRP context, retry, and exception handling shared by those entry points.

    This routine allocates and initializes the IrpContext for this request as
    well as updating the top-level thread context as necessary.  We may loop
    in this routine if we need to retry the request for any reason.  The
    status code STATUS_CANT_WAIT is used to indicate this.  Suppose the disk
    in the drive has changed.  An Fsd request will proceed normally until it
    recognizes this condition.  STATUS_VERIFY_REQUIRED is raised at that point
    and the exception code will handle the verify and either return
    STATUS_CANT_WAIT or STATUS_PENDING depending on whether the request was
    posted.

Arguments:

    DeviceObject - Supplies the volume device object for this request

    Irp - Supplies the Irp being processed

Return Value:

    NTSTATUS - The FSD status for the IRP

--*/

{
    struct THREAD_CONTEXT ThreadContext = {0};
    PIRP_CONTEXT IrpContext = NULL;
    BOOLEAN Wait;

#ifdef UDF_SANITY
    PVOID PreviousTopLevel;
#endif

    NTSTATUS Status;

#if DBG

    KIRQL SaveIrql = KeGetCurrentIrql();

#endif

    ASSERT_OPTIONAL_IRP(Irp);

    UNREFERENCED_PARAMETER(DeviceObject);
    ASSERT(CommonDispatch != NULL);

    FsRtlEnterFileSystem();

#ifdef UDF_SANITY
    PreviousTopLevel = IoGetTopLevelIrp();
#endif

    // Loop until this request has been completed or posted.

    do
    {

        // Use a try-except to handle the exception cases.

        _SEH2_TRY
        {

            // If the IrpContext is NULL then this is the first pass through
            // this loop.

            if (IrpContext == NULL)
            {

                // Decide if this request is waitable an allocate the IrpContext.
                // If the file object in the stack location is NULL then this
                // is a mount which is always waitable.  Otherwise we look at
                // the file object flags.

                if (IoGetCurrentIrpStackLocation(Irp)->FileObject == NULL)
                {

                    Wait = TRUE;
                }
                else
                {

                    Wait = CanFsdWait(Irp);
                }

                IrpContext = UDFCreateIrpContext(Irp, Wait);
                if (IrpContext == NULL)
                {
                    Irp->IoStatus.Information = 0;
                    ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
                }

                // Update the thread context information.

                UDFSetThreadContext(IrpContext, &ThreadContext);

#ifdef UDF_SANITY
                NT_ASSERT(SafeNodeType(IrpContext->TopLevel) == UDF_NODE_TYPE_IRP_CONTEXT);
#endif

                // Otherwise cleanup the IrpContext for the retry.
            }
            else
            {

                // Set the MORE_PROCESSING flag to make sure the IrpContext
                // isn't inadvertently deleted here.  Then cleanup the
                // IrpContext to perform the retry.

                SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_MORE_PROCESSING);
                UDFCleanupIrpContext(IrpContext, FALSE);
            }

            Status = CommonDispatch(IrpContext, Irp);
        }
        _SEH2_EXCEPT(UDFExceptionFilter(IrpContext, _SEH2_GetExceptionInformation()))
        {

            Status = UDFProcessException(IrpContext, Irp, _SEH2_GetExceptionCode());
        }
        _SEH2_END;

    } while (Status == STATUS_CANT_WAIT);

#ifdef UDF_SANITY
    NT_ASSERT((PreviousTopLevel == IoGetTopLevelIrp()));
#endif

    FsRtlExitFileSystem();

    NT_ASSERT(SaveIrql == KeGetCurrentIrql());

    return Status;
}

static NTSTATUS
UDFDispatchRead(PIRP_CONTEXT IrpContext, PIRP Irp)
{
    if (FlagOn(IrpContext->MinorFunction, IRP_MN_COMPLETE))
        return UDFCompleteMdl(IrpContext, Irp);

    return UDFCommonRead(IrpContext, Irp);
}

static NTSTATUS
UDFDispatchWrite(PIRP_CONTEXT IrpContext, PIRP Irp)
{
    if (FlagOn(IrpContext->MinorFunction, IRP_MN_COMPLETE))
        return UDFCompleteMdl(IrpContext, Irp);

    return UDFCommonWrite(IrpContext, Irp);
}

#define UDF_DEFINE_FSD_DISPATCH(Name, CommonDispatch)                                            \
    NTSTATUS NTAPI Name(PDEVICE_OBJECT DeviceObject, PIRP Irp)                                  \
    {                                                                                            \
        return UDFFsdDispatch(DeviceObject, Irp, CommonDispatch);                               \
    }

UDF_DEFINE_FSD_DISPATCH(UDFFsdCreate, UDFCommonCreate)
UDF_DEFINE_FSD_DISPATCH(UDFFsdClose, UDFCommonClose)
UDF_DEFINE_FSD_DISPATCH(UDFFsdRead, UDFDispatchRead)
UDF_DEFINE_FSD_DISPATCH(UDFFsdWrite, UDFDispatchWrite)
UDF_DEFINE_FSD_DISPATCH(UDFFsdQueryInformation, UDFCommonQueryInfo)
UDF_DEFINE_FSD_DISPATCH(UDFFsdSetInformation, UDFCommonSetInfo)
UDF_DEFINE_FSD_DISPATCH(UDFFsdFlushBuffers, UDFCommonFlush)
UDF_DEFINE_FSD_DISPATCH(UDFFsdQueryVolumeInformation, UDFCommonQueryVolInfo)
UDF_DEFINE_FSD_DISPATCH(UDFFsdSetVolumeInformation, UDFCommonSetVolInfo)
UDF_DEFINE_FSD_DISPATCH(UDFFsdDirectoryControl, UDFCommonDirControl)
UDF_DEFINE_FSD_DISPATCH(UDFFsdFileSystemControl, UDFCommonFsControl)
UDF_DEFINE_FSD_DISPATCH(UDFFsdDeviceControl, UDFCommonDevControl)
UDF_DEFINE_FSD_DISPATCH(UDFFsdLockControl, UDFCommonLockControl)
UDF_DEFINE_FSD_DISPATCH(UDFFsdCleanup, UDFCommonCleanup)
UDF_DEFINE_FSD_DISPATCH(UDFFsdPnp, UDFCommonPnp)
UDF_DEFINE_FSD_DISPATCH(UDFFsdShutdown, UDFCommonShutdown)

#undef UDF_DEFINE_FSD_DISPATCH
