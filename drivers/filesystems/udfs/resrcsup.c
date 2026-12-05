/* Adapted from the supplied FastFAT source (Microsoft Corporation, 1989-2000). */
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

_Requires_lock_held_(_Global_critical_region_)
    _When_(Type == AcquireExclusive && return != FALSE, _Acquires_exclusive_lock_(*Resource))
        _When_(Type == AcquireShared && return != FALSE, _Acquires_shared_lock_(*Resource))
            _When_(Type == AcquireSharedStarveExclusive && return != FALSE,
                   _Acquires_shared_lock_(*Resource))
                _When_(IgnoreWait == FALSE, _Post_satisfies_(return == TRUE)) BOOLEAN
    UDFAcquireResource(_In_ PIRP_CONTEXT IrpContext,
                       _Inout_ PERESOURCE Resource,
                       _In_ BOOLEAN IgnoreWait,
                       _In_ enum TYPE_OF_ACQUIRE Type)

/*++

Routine Description:

    This is the single routine used to acquire file system resources.  It
    looks at the IgnoreWait flag to determine whether to try to acquire the
    resource without waiting.  Returning TRUE/FALSE to indicate success or
    failure.  Otherwise it is driven by the WAIT flag in the IrpContext and
    will raise CANT_WAIT on a failure.

Arguments:

    Resource - This is the resource to try and acquire.

    IgnoreWait - If TRUE then this routine will not wait to acquire the
        resource and will return a boolean indicating whether the resource was
        acquired.  Otherwise we use the flag in the IrpContext and raise
        if the resource is not acquired.

    Type - Indicates how we should try to get the resource.

Return Value:

    BOOLEAN - TRUE if the resource is acquired.  FALSE if not acquired and
        IgnoreWait is specified.  Otherwise we raise CANT_WAIT.

--*/

{
    BOOLEAN Wait = FALSE;
    BOOLEAN Acquired;
    PAGED_CODE();

    //  We look first at the IgnoreWait flag, next at the flag in the Irp
    // Context to decide how to acquire this resource.

    if (!IgnoreWait && FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT))
    {

        Wait = TRUE;
    }

    // Attempt to acquire the resource either shared or exclusively.

    switch (Type)
    {
        case AcquireExclusive:

#pragma prefast(suppress : 28137,                                                                  \
                "prefast believes Wait should be a constant, but this is ok for CDFS")
            Acquired = ExAcquireResourceExclusiveLite(Resource, Wait);
            break;

        case AcquireShared:

            Acquired = ExAcquireResourceSharedLite(Resource, Wait);
            break;

        case AcquireSharedStarveExclusive:

            Acquired = ExAcquireSharedStarveExclusive(Resource, Wait);
            break;

        default:
            Acquired = FALSE;
            NT_ASSERT(FALSE);
    }

    // If not acquired and the user didn't specifiy IgnoreWait then
    // raise CANT_WAIT.

    if (!Acquired && !IgnoreWait)
    {

        UDFRaiseStatus(IrpContext, STATUS_CANT_WAIT);
    }

    return Acquired;
}


#undef UDF_BUG_CHECK_ID
#define UDF_BUG_CHECK_ID UDF_FILE_FAST_IO

/* Cache Manager and modified-page callbacks have a paired lifetime, not
 * the lifetime of a single dispatch. Cache/MM keeps the FCB context valid
 * through the matching release. The private bitmap has a separate synchronous
 * cache-map rundown, including during construction before BitmapFcb is set. */
static PVOLUME_DEVICE_OBJECT
UDFCacheCallbackVolume(PFCB Fcb)
{
    if (Fcb->FcbNonpaged == &Fcb->Vcb->BitmapNonpaged)
        return NULL;
    return CONTAINING_RECORD(Fcb->Vcb, struct VOLUME_DEVICE_OBJECT, Vcb);
}

/* FsRtl invokes the filesystem's Fast I/O release for this acquire.
 * Keep one volume reference for the entire recursive exclusive ownership
 * interval. SyncTypeOther is a non-failable synchronization operation; if
 * terminal admission is already closed, retain its existing caller-owned
 * resource contract rather than introducing a failed acquire/extra release.
 * New mapped sections, unlike SyncTypeOther, can refuse admission. */
NTSTATUS
NTAPI
UDFFilterCallbackAcquireForCreateSection(IN PFS_FILTER_CALLBACK_DATA CallbackData,
                                         IN PVOID *CompletionContext)
{
    PFCB Fcb;
    PVOLUME_DEVICE_OBJECT Volume, Reference = NULL;
    BOOLEAN CreateSection, Acquired = FALSE, Published = FALSE;
    NTSTATUS Status = STATUS_FSFILTER_OP_COMPLETED_SUCCESSFULLY;

    PAGED_CODE();
    if (CompletionContext)
        *CompletionContext = NULL;
    if (!CallbackData ||
        CallbackData->Operation != FS_FILTER_ACQUIRE_FOR_SECTION_SYNCHRONIZATION ||
        CallbackData->SizeOfFsFilterCallbackData != sizeof(FS_FILTER_CALLBACK_DATA) ||
        !CallbackData->FileObject)
        return STATUS_INVALID_PARAMETER;

    CreateSection = CallbackData->Parameters.AcquireForSectionSynchronization.SyncType ==
                    SyncTypeCreateSection;
    Fcb = (PFCB)CallbackData->FileObject->FsContext;
    if (!Fcb || (Fcb->Header.NodeTypeCode != UDF_NODE_TYPE_DATA &&
                 Fcb->Header.NodeTypeCode != UDF_NODE_TYPE_INDEX) || !Fcb->Vcb)
        return STATUS_INVALID_PARAMETER;
    if (!Fcb->Header.Resource)
        return CreateSection ? STATUS_INVALID_PARAMETER : Status;

    Volume = UDFCacheCallbackVolume(Fcb);
    if (Volume)
    {
        NTSTATUS Admission = UDFReferenceDirectRequest(&Volume->DeviceObject,
                              IRP_MJ_READ, NULL, FALSE, &Reference);
        if (!NT_SUCCESS(Admission) && CreateSection)
            return Admission;
    }

    _SEH2_TRY
    {
        Acquired = ExAcquireResourceExclusiveLite(Fcb->Header.Resource, TRUE);
        if (!Acquired)
            Status = STATUS_CANT_WAIT;
        else if (Fcb->SectionSyncDepth == MAXULONG)
            Status = STATUS_INSUFFICIENT_RESOURCES;
        else
        {
            // Only the exclusive main-resource owner changes these fields.
            if (Reference && !Fcb->SectionSyncReferenced)
            {
                Fcb->SectionSyncReferenced = TRUE;
                Reference = NULL; // transfer into the paired release
            }
            Fcb->SectionSyncDepth++;
            Published = TRUE;
            if (CreateSection)
                Status = Fcb->ShareAccess.Writers ? STATUS_FILE_LOCKED_WITH_WRITERS :
                                                  STATUS_FILE_LOCKED_WITH_ONLY_READERS;
        }
    }
    _SEH2_FINALLY
    {
        if (Acquired && !Published)
            ExReleaseResourceLite(Fcb->Header.Resource);
        UDFDereferenceDirectRequest(Reference, TRUE);
    }
    _SEH2_END;
    return Status;
}

VOID NTAPI
UDFFastIoRelSection(IN PFILE_OBJECT FileObject)
{
    PFCB Fcb;
    PVOLUME_DEVICE_OBJECT Reference = NULL;
    PERESOURCE Resource;

    PAGED_CODE();
    if (!FileObject)
        return;
    Fcb = (PFCB)FileObject->FsContext;
    if (!Fcb || (Fcb->Header.NodeTypeCode != UDF_NODE_TYPE_DATA &&
                 Fcb->Header.NodeTypeCode != UDF_NODE_TYPE_INDEX))
        return;
    Resource = Fcb->Header.Resource;
    if (!Resource)
        return;
    NT_ASSERT(Fcb->SectionSyncDepth != 0);
    if (!Fcb->SectionSyncDepth)
        return;

    if (!--Fcb->SectionSyncDepth && Fcb->SectionSyncReferenced)
    {
        Reference = UDFCacheCallbackVolume(Fcb);
        Fcb->SectionSyncReferenced = FALSE;
    }
    ExReleaseResourceLite(Resource);
    // The FCB may be retired as soon as its main resource is released.
    UDFDereferenceDirectRequest(Reference, TRUE);
}

/* Reuse FastFAT's cache pre-acquisition pattern. UDF must acquire the
 * main resource, not FastFAT's paging resource: UDFCommonWrite relies on
 * that ownership and embedded file data requires exclusive access. */
static BOOLEAN
UDFAcquireCacheWriteResource(PFCB Fcb, BOOLEAN Wait)
{
    if (FlagOn(Fcb->FcbState, UDF_FCB_EMBEDDED_DATA))
        return ExAcquireResourceExclusiveLite(Fcb->Header.Resource, Wait);
    return ExAcquireResourceSharedLite(Fcb->Header.Resource, Wait);
}

static NTSTATUS
UDFAcquireCacheCallback(PFCB Fcb, BOOLEAN Write, BOOLEAN Wait)
{
    PVOLUME_DEVICE_OBJECT Volume, Reference = NULL;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN Acquired = FALSE;

    if (!Fcb || !Fcb->Vcb || !Fcb->Header.Resource)
        return STATUS_INVALID_PARAMETER;

    Volume = UDFCacheCallbackVolume(Fcb);
    if (Volume)
    {
        Status = UDFReferenceDirectRequest(&Volume->DeviceObject,
                                           Write ? IRP_MJ_WRITE : IRP_MJ_READ,
                                           NULL, FALSE, &Reference);
        if (!NT_SUCCESS(Status))
            return Status;
        NT_ASSERT(Reference == Volume);
    }

    _SEH2_TRY
    {
        Acquired = Write ? UDFAcquireCacheWriteResource(Fcb, Wait) :
                           ExAcquireResourceSharedLite(Fcb->Header.Resource, Wait);
        if (!Acquired)
            Status = STATUS_CANT_WAIT;
    }
    _SEH2_FINALLY
    {
        if (!Acquired)
            UDFDereferenceDirectRequest(Reference, TRUE);
    }
    _SEH2_END;
    return Status;
}

/* Capture all FCB fields before releasing the resource: a concurrent close
 * may retire the FCB as soon as the resource is released. */
static VOID
UDFReleaseCacheCallback(PFCB Fcb, PERESOURCE Resource)
{
    PVOLUME_DEVICE_OBJECT Volume = UDFCacheCallbackVolume(Fcb);
    ExReleaseResourceLite(Resource);
    UDFDereferenceDirectRequest(Volume, TRUE);
}

/*************************************************************************
*
* Function: UDFAcqLazyWrite()
*
* Description:
*   Not really a fast-io operation. Used by the NT Cache Mgr to acquire FSD
*   resources before performing a delayed write (write behind/lazy write)
*   operation.
*   NOTE: this function really must succeed since the Cache Manager will
*           typically ignore failure and continue on ...
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: TRUE/FALSE (Cache Manager does not tolerate FALSE well)
*
*************************************************************************/
BOOLEAN NTAPI
UDFAcqLazyWrite(IN PVOID Context, IN BOOLEAN Wait)
{
    PFCB Fcb = (PFCB)Context;

    if (!NT_SUCCESS(UDFAcquireCacheCallback(Fcb, TRUE, Wait)))
        return FALSE;

    ASSERT(!Fcb->LazyWriteThread);
    Fcb->LazyWriteThread = PsGetCurrentThread();
    ASSERT(IoGetTopLevelIrp() == NULL);
    IoSetTopLevelIrp((PIRP)FSRTL_CACHE_TOP_LEVEL_IRP);
    return TRUE;
} // end UDFAcqLazyWrite()

/*************************************************************************
*
* Function: UDFRelLazyWrite()
*
* Description:
*   Not really a fast-io operation. Used by the NT Cache Mgr to release FSD
*   resources after performing a delayed write (write behind/lazy write)
*   operation.
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: None
*
*************************************************************************/
VOID NTAPI
UDFRelLazyWrite(IN PVOID Context)
{
    PFCB Fcb = (PFCB)Context;

    ASSERT(Fcb->LazyWriteThread == PsGetCurrentThread());
    Fcb->LazyWriteThread = NULL;
    IoSetTopLevelIrp(NULL);
    UDFReleaseCacheCallback(Fcb, Fcb->Header.Resource);
} // end UDFRelLazyWrite()

/*************************************************************************
*
* Function: UDFAcqReadAhead()
*
* Description:
*   Not really a fast-io operation. Used by the NT Cache Mgr to acquire FSD
*   resources before performing a read-ahead operation.
*   NOTE: this function really must succeed since the Cache Manager will
*           typically ignore failure and continue on ...
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: TRUE/FALSE (Cache Manager does not tolerate FALSE well)
*
*************************************************************************/
BOOLEAN
NTAPI
UDFAcqReadAhead(IN PVOID Context, IN BOOLEAN Wait)
{
    PFCB Fcb = (PFCB)Context;

    PAGED_CODE();
    if (!NT_SUCCESS(UDFAcquireCacheCallback(Fcb, FALSE, Wait)))
        return FALSE;

    NT_ASSERT(IoGetTopLevelIrp() == NULL);
    IoSetTopLevelIrp((PIRP)FSRTL_CACHE_TOP_LEVEL_IRP);
    return TRUE;
} // end UDFAcqReadAhead()

/*************************************************************************
*
* Function: UDFRelReadAhead()
*
* Description:
*   Not really a fast-io operation. Used by the NT Cache Mgr to release FSD
*   resources after performing a read-ahead operation.
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: None
*
*************************************************************************/
VOID NTAPI
UDFRelReadAhead(IN PVOID Context)
{
    PFCB Fcb = (PFCB)Context;

    PAGED_CODE();
    NT_ASSERT(IoGetTopLevelIrp() == (PIRP)FSRTL_CACHE_TOP_LEVEL_IRP);
    IoSetTopLevelIrp(NULL);
    UDFReleaseCacheCallback(Fcb, Fcb->Header.Resource);
} // end UDFRelReadAhead()


/*************************************************************************
*
* Function: UDFFastIoAcqModWrite()
*
* Description:
*   Not really a fast-io operation. Used by the VMM to acquire FSD resources
*   before initiating a write operation via the Modified Page/Block Writer.
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: STATUS_SUCCESS/Error (__try not to return an error, will 'ya ? :-)
*
*************************************************************************/
NTSTATUS
NTAPI
UDFFastIoAcqModWrite(IN PFILE_OBJECT FileObject,
                     IN PLARGE_INTEGER EndingOffset,
                     OUT PERESOURCE *ResourceToRelease,
                     IN PDEVICE_OBJECT DeviceObject)
{
    NTSTATUS Status;
    PFCB Fcb;

    UNREFERENCED_PARAMETER(EndingOffset);
    UNREFERENCED_PARAMETER(DeviceObject);
    if (!ResourceToRelease)
        return STATUS_INVALID_PARAMETER;
    *ResourceToRelease = NULL;
    if (!FileObject)
        return STATUS_INVALID_PARAMETER;
    Fcb = (PFCB)FileObject->FsContext;

    Status = UDFAcquireCacheCallback(Fcb, TRUE, FALSE);
    if (NT_SUCCESS(Status))
        *ResourceToRelease = Fcb->Header.Resource;
    return Status;
} // end UDFFastIoAcqModWrite()

/* Match the resource returned by AcquireForModWrite. FsRtl calls the
 * registered release instead of its default resource-only release. */
NTSTATUS NTAPI
UDFFastIoRelModWrite(IN PFILE_OBJECT FileObject,
                     IN PERESOURCE ResourceToRelease,
                     IN PDEVICE_OBJECT DeviceObject)
{
    PFCB Fcb = (PFCB)FileObject->FsContext;

    UNREFERENCED_PARAMETER(DeviceObject);
    NT_ASSERT(ResourceToRelease == Fcb->Header.Resource);
    UDFReleaseCacheCallback(Fcb, ResourceToRelease);
    return STATUS_SUCCESS;
}

/*************************************************************************
*
* Function: UDFFastIoAcqCcFlush()
*
* Description:
*   Not really a fast-io operation. Used by the NT Cache Mgr to acquire FSD
*   resources before performing a CcFlush() operation on a specific file
*   stream.
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: STATUS_SUCCESS/Error
*
*************************************************************************/
NTSTATUS
NTAPI
UDFFastIoAcqCcFlush(IN PFILE_OBJECT FileObject, IN PDEVICE_OBJECT DeviceObject)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);
    NT_ASSERT(IoGetTopLevelIrp() != (PIRP)FSRTL_CACHE_TOP_LEVEL_IRP);
    if (!FileObject)
        return STATUS_INVALID_PARAMETER;
    Status = UDFAcquireCacheCallback((PFCB)FileObject->FsContext, TRUE, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    if (IoGetTopLevelIrp() == NULL)
        IoSetTopLevelIrp((PIRP)FSRTL_CACHE_TOP_LEVEL_IRP);
    return STATUS_SUCCESS;
} // end UDFFastIoAcqCcFlush()

/*************************************************************************
*
* Function: UDFFastIoRelCcFlush()
*
* Description:
*   Not really a fast-io operation. Used by the NT Cache Mgr to acquire FSD
*   resources before performing a CcFlush() operation on a specific file
*   stream.
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: STATUS_SUCCESS/Error
*
*************************************************************************/
NTSTATUS
NTAPI
UDFFastIoRelCcFlush(IN PFILE_OBJECT FileObject, IN PDEVICE_OBJECT DeviceObject)
{
    PFCB Fcb = (PFCB)FileObject->FsContext;

    UNREFERENCED_PARAMETER(DeviceObject);
    if (IoGetTopLevelIrp() == (PIRP)FSRTL_CACHE_TOP_LEVEL_IRP)
        IoSetTopLevelIrp(NULL);
    UDFReleaseCacheCallback(Fcb, Fcb->Header.Resource);
    return STATUS_SUCCESS;
} // end UDFFastIoRelCcFlush()


