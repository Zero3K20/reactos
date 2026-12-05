/*++
Copyright (c) 1989-2000 Microsoft Corporation

Derived from the supplied FastFAT lockctrl.c; adapted for the UDF FCB,
file-object decoder, and request lifecycle.

UDFS portions: Copyright (C) Alexander Telyatnikov, Ivan Keliukh,
Yegor Anchishkin, SKIF Software (1999-2013), Kiev, Ukraine.
Original UDFS file released under GPLv2 in June 2015.
--*/
#include "udffs.h"

BOOLEAN
NTAPI
UDFFastLock (
    IN PFILE_OBJECT FileObject,
    IN PLARGE_INTEGER FileOffset,
    IN PLARGE_INTEGER Length,
    PEPROCESS ProcessId,
    ULONG Key,
    BOOLEAN FailImmediately,
    BOOLEAN ExclusiveLock,
    OUT PIO_STATUS_BLOCK IoStatus,
    IN PDEVICE_OBJECT DeviceObject
    )

/*++

Routine Description:

    This is a call back routine for doing the fast lock call.

Arguments:

    FileObject - Supplies the file object used in this operation

    FileOffset - Supplies the file offset used in this operation

    Length - Supplies the length used in this operation

    ProcessId - Supplies the process ID used in this operation

    Key - Supplies the key used in this operation

    FailImmediately - Indicates if the request should fail immediately
        if the lock cannot be granted.

    ExclusiveLock - Indicates if this is a request for an exclusive or
        shared lock

    IoStatus - Receives the Status if this operation is successful

Return Value:

    BOOLEAN - TRUE if this operation completed and FALSE if caller
        needs to take the long route.

--*/

{
    BOOLEAN Results = FALSE;
    PFCB Fcb = NULL;
    PVOLUME_DEVICE_OBJECT Volume = NULL;
    BOOLEAN Acquired = FALSE;
    PCCB Ccb;

    PAGED_CODE();
    if (!FileObject || !DeviceObject)
        return FALSE;

    FsRtlEnterFileSystem();
    _SEH2_TRY {
        if (!NT_SUCCESS(UDFReferenceDirectRequest(DeviceObject, IRP_MJ_LOCK_CONTROL,
                                                  FileObject, FALSE, &Volume)) || !Volume)
            _SEH2_LEAVE;
        IoStatus->Information = 0;
        if (UDFDecodeFileObject(FileObject, &Fcb, &Ccb) != UserFileOpen || !Fcb || !Ccb) {
            IoStatus->Status = STATUS_INVALID_PARAMETER;
            Results = TRUE;
            _SEH2_LEAVE;
        }
        Acquired = ExAcquireResourceSharedLite(Fcb->Header.Resource, TRUE);
        if (!Acquired)
            _SEH2_LEAVE;

        // A cleaned handle or invalid FCB must take the IRP path, where
        // FatVerifyOperationIsLegal-style checks report the actual error.
        if (FlagOn(FileObject->Flags, FO_CLEANUP_COMPLETE) ||
            !NT_SUCCESS(UDFVerifyFcbOperation(NULL, Fcb, Ccb)))
            _SEH2_LEAVE;

        //
        //  Now call the FsRtl routine to do the actual processing of the
        //  Lock request
        //

#ifdef _MSC_VER
#pragma prefast( suppress:28159, "prefast indicates this API is obsolete but it is ok for fastfat to continue using it" )
#endif
        Results = FsRtlFastLock( &Fcb->FileLock,
                                 FileObject,
                                 FileOffset,
                                 Length,
                                 ProcessId,
                                 Key,
                                 FailImmediately,
                                 ExclusiveLock,
                                 IoStatus,
                                 NULL,
                                 FALSE );

        if (Results) {

            //
            //  Set the flag indicating if Fast I/O is possible
            //

            Fcb->Header.IsFastIoPossible = UDFIsFastIoPossible( Fcb );
        }

    } _SEH2_FINALLY {

        //
        //  Release the Fcb, and return to our caller
        //

        if (Acquired)
            ExReleaseResourceLite(Fcb->Header.Resource);
        FsRtlExitFileSystem();
        UDFDereferenceDirectRequest(Volume, TRUE);

    } _SEH2_END;

    return Results;
}


BOOLEAN
NTAPI
UDFFastUnlockSingle (
    IN PFILE_OBJECT FileObject,
    IN PLARGE_INTEGER FileOffset,
    IN PLARGE_INTEGER Length,
    PEPROCESS ProcessId,
    ULONG Key,
    OUT PIO_STATUS_BLOCK IoStatus,
    IN PDEVICE_OBJECT DeviceObject
    )

/*++

Routine Description:

    This is a call back routine for doing the fast unlock single call.

Arguments:

    FileObject - Supplies the file object used in this operation

    FileOffset - Supplies the file offset used in this operation

    Length - Supplies the length used in this operation

    ProcessId - Supplies the process ID used in this operation

    Key - Supplies the key used in this operation

    Status - Receives the Status if this operation is successful

Return Value:

    BOOLEAN - TRUE if this operation completed and FALSE if caller
        needs to take the long route.

--*/

{
    BOOLEAN Results = FALSE;
    PFCB Fcb = NULL;
    PVOLUME_DEVICE_OBJECT Volume = NULL;
    PCCB Ccb;

    PAGED_CODE();
    if (!FileObject || !DeviceObject)
        return FALSE;

    FsRtlEnterFileSystem();
    _SEH2_TRY {
        if (!NT_SUCCESS(UDFReferenceDirectRequest(DeviceObject, IRP_MJ_LOCK_CONTROL,
                                                  FileObject, FALSE, &Volume)) || !Volume)
            _SEH2_LEAVE;
        IoStatus->Information = 0;
        if (UDFDecodeFileObject(FileObject, &Fcb, &Ccb) != UserFileOpen || !Fcb || !Ccb) {
            IoStatus->Status = STATUS_INVALID_PARAMETER;
            Results = TRUE;
            _SEH2_LEAVE;
        }


        //
        //  Now call the FsRtl routine to do the actual processing of the
        //  Lock request.  The call will always succeed.
        //

        Results = TRUE;
        IoStatus->Status = FsRtlFastUnlockSingle( &Fcb->FileLock,
                                                  FileObject,
                                                  FileOffset,
                                                  Length,
                                                  ProcessId,
                                                  Key,
                                                  NULL,
                                                  FALSE );

        //
        //  Set the flag indicating if Fast I/O is possible
        //

        Fcb->Header.IsFastIoPossible = UDFIsFastIoPossible( Fcb );

    } _SEH2_FINALLY {

        //
        //  Release the Fcb, and return to our caller
        //

        FsRtlExitFileSystem();
        UDFDereferenceDirectRequest(Volume, TRUE);

    } _SEH2_END;

    return Results;
}


BOOLEAN
NTAPI
UDFFastUnlockAll (
    IN PFILE_OBJECT FileObject,
    PEPROCESS ProcessId,
    OUT PIO_STATUS_BLOCK IoStatus,
    IN PDEVICE_OBJECT DeviceObject
    )

/*++

Routine Description:

    This is a call back routine for doing the fast unlock all call.

Arguments:

    FileObject - Supplies the file object used in this operation

    ProcessId - Supplies the process ID used in this operation

    Status - Receives the Status if this operation is successful

Return Value:

    BOOLEAN - TRUE if this operation completed and FALSE if caller
        needs to take the long route.

--*/

{
    BOOLEAN Results = FALSE;
    PFCB Fcb = NULL;
    PVOLUME_DEVICE_OBJECT Volume = NULL;
    BOOLEAN Acquired = FALSE;
    PCCB Ccb;

    PAGED_CODE();
    if (!FileObject || !DeviceObject)
        return FALSE;

    FsRtlEnterFileSystem();
    _SEH2_TRY {
        if (!NT_SUCCESS(UDFReferenceDirectRequest(DeviceObject, IRP_MJ_LOCK_CONTROL,
                                                  FileObject, FALSE, &Volume)) || !Volume)
            _SEH2_LEAVE;
        IoStatus->Information = 0;
        if (UDFDecodeFileObject(FileObject, &Fcb, &Ccb) != UserFileOpen || !Fcb || !Ccb) {
            IoStatus->Status = STATUS_INVALID_PARAMETER;
            Results = TRUE;
            _SEH2_LEAVE;
        }
        Acquired = ExAcquireResourceSharedLite(Fcb->Header.Resource, TRUE);
        if (!Acquired)
            _SEH2_LEAVE;

        //
        //  Now call the FsRtl routine to do the actual processing of the
        //  Lock request.  The call will always succeed.
        //

        Results = TRUE;
        IoStatus->Status = FsRtlFastUnlockAll( &Fcb->FileLock,
                                               FileObject,
                                               ProcessId,
                                               NULL );

        //
        //  Set the flag indicating if Fast I/O is possible
        //

        Fcb->Header.IsFastIoPossible = UDFIsFastIoPossible( Fcb );

    } _SEH2_FINALLY {

        //
        //  Release the Fcb, and return to our caller
        //

        if (Acquired)
            ExReleaseResourceLite(Fcb->Header.Resource);

        FsRtlExitFileSystem();
        UDFDereferenceDirectRequest(Volume, TRUE);

    } _SEH2_END;

    return Results;
}


BOOLEAN
NTAPI
UDFFastUnlockAllByKey (
    IN PFILE_OBJECT FileObject,
    PVOID ProcessId,
    ULONG Key,
    OUT PIO_STATUS_BLOCK IoStatus,
    IN PDEVICE_OBJECT DeviceObject
    )

/*++

Routine Description:

    This is a call back routine for doing the fast unlock all by key call.

Arguments:

    FileObject - Supplies the file object used in this operation

    ProcessId - Supplies the process ID used in this operation

    Key - Supplies the key used in this operation

    Status - Receives the Status if this operation is successful

Return Value:

    BOOLEAN - TRUE if this operation completed and FALSE if caller
        needs to take the long route.

--*/

{
    BOOLEAN Results = FALSE;
    PFCB Fcb = NULL;
    PVOLUME_DEVICE_OBJECT Volume = NULL;
    BOOLEAN Acquired = FALSE;
    PCCB Ccb;

    PAGED_CODE();
    if (!FileObject || !DeviceObject)
        return FALSE;

    FsRtlEnterFileSystem();
    _SEH2_TRY {
        if (!NT_SUCCESS(UDFReferenceDirectRequest(DeviceObject, IRP_MJ_LOCK_CONTROL,
                                                  FileObject, FALSE, &Volume)) || !Volume)
            _SEH2_LEAVE;
        IoStatus->Information = 0;
        if (UDFDecodeFileObject(FileObject, &Fcb, &Ccb) != UserFileOpen || !Fcb || !Ccb) {
            IoStatus->Status = STATUS_INVALID_PARAMETER;
            Results = TRUE;
            _SEH2_LEAVE;
        }
        Acquired = ExAcquireResourceSharedLite(Fcb->Header.Resource, TRUE);
        if (!Acquired)
            _SEH2_LEAVE;

        //
        //  Now call the FsRtl routine to do the actual processing of the
        //  Lock request.  The call will always succeed.
        //

        Results = TRUE;
        IoStatus->Status = FsRtlFastUnlockAllByKey( &Fcb->FileLock,
                                                    FileObject,
                                                    (PEPROCESS)ProcessId,
                                                    Key,
                                                    NULL );

        //
        //  Set the flag indicating if Fast I/O is possible
        //

        Fcb->Header.IsFastIoPossible = UDFIsFastIoPossible( Fcb );

    } _SEH2_FINALLY {

        //
        //  Release the Fcb, and return to our caller
        //

        if (Acquired)
            ExReleaseResourceLite(Fcb->Header.Resource);

        FsRtlExitFileSystem();
        UDFDereferenceDirectRequest(Volume, TRUE);

    } _SEH2_END;

    return Results;
}


_Requires_lock_held_(_Global_critical_region_)
NTSTATUS
NTAPI
UDFCommonLockControl(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PIO_STACK_LOCATION IrpSp;
    TYPE_OF_OPEN TypeOfOpen;
    PFCB Fcb;
    PCCB Ccb;

    PAGED_CODE();

    IrpSp = IoGetCurrentIrpStackLocation(Irp);
    TypeOfOpen = UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb);
    if (TypeOfOpen != UserFileOpen)
    {
        Irp->IoStatus.Information = 0;
        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    // FastFAT waits only when the request permits waiting; otherwise post.
    if (!ExAcquireResourceSharedLite(Fcb->Header.Resource,
                                     BooleanFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT)))
    {
        return UDFFsdPostRequest(IrpContext, Irp);
    }

    _SEH2_TRY
    {
        // Preserve the UDF-specific verification hook. The supplied UDFS
        // has no oplock implementation, so no FastFAT oplock request is sent.
        Status = UDFVerifyFcbOperation(IrpContext, Fcb, Ccb);
        if (!NT_SUCCESS(Status))
        {
            UDFRaiseStatus(IrpContext, Status);
        }
        Status = FsRtlProcessFileLock(&Fcb->FileLock, Irp, NULL);
        Fcb->Header.IsFastIoPossible = UDFIsFastIoPossible(Fcb);
    }
    _SEH2_FINALLY
    {
        ExReleaseResourceLite(Fcb->Header.Resource);
        if (!_SEH2_AbnormalTermination())
        {
            // FsRtlProcessFileLock owns the IRP, even when it pends.
            UDFCompleteRequest(IrpContext, NULL, STATUS_SUCCESS);
        }
    }
    _SEH2_END;

    return Status;
}
