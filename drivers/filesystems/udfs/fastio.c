////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*************************************************************************
*
* File: Fastio.cpp
*
* Module: UDF File System Driver (Kernel mode execution only)
*
* Description:
*   Contains code to handle the various "fast-io" calls.
*
*************************************************************************/

#include "udffs.h"

// define the file specific bug-check id
#define UDF_BUG_CHECK_ID UDF_FILE_FAST_IO

/*************************************************************************
*
* Function: UDFFastIoCheckIfPossible()
*
* Description:
*   To fast-io or not to fast-io, that is the question ...
*   This routine helps the I/O Manager determine whether the FSD wishes
*   to permit fast-io on a specific file stream.
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: TRUE/FALSE
*
*************************************************************************/
/* Derived from FastFAT fatdata.c (Microsoft Corporation, 1989-2000). */
BOOLEAN
NTAPI
UDFFastIoCheckIfPossible (
    IN PFILE_OBJECT FileObject,
    IN PLARGE_INTEGER FileOffset,
    IN ULONG Length,
    IN BOOLEAN Wait,
    IN ULONG LockKey,
    IN BOOLEAN CheckForReadOperation,
    OUT PIO_STATUS_BLOCK IoStatus,
    IN PDEVICE_OBJECT DeviceObject
    )

/*++

Routine Description:

    This routine checks if fast i/o is possible for a read/write operation

Arguments:

    FileObject - Supplies the file object used in the query

    FileOffset - Supplies the starting byte offset for the read/write operation

    Length - Supplies the length, in bytes, of the read/write operation

    Wait - Indicates if we can wait

    LockKey - Supplies the lock key

    CheckForReadOperation - Indicates if this is a check for a read or write
        operation

    IoStatus - Receives the status of the operation if our return value is
        FastIoReturnError

Return Value:

    BOOLEAN - TRUE if fast I/O is possible and FALSE if the caller needs
        to take the long route.

--*/

{
    PFCB Fcb = NULL;
    PCCB Ccb = NULL;
    PVOLUME_DEVICE_OBJECT Volume = NULL;
    BOOLEAN Acquired = FALSE;
    BOOLEAN Result = FALSE;
    LARGE_INTEGER LargeLength;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(IoStatus);
    UNREFERENCED_PARAMETER(Wait);
    if (!FileObject || !DeviceObject)
        return FALSE;

    FsRtlEnterFileSystem();
    _SEH2_TRY
    {
        if (!NT_SUCCESS(UDFReferenceDirectRequest(DeviceObject,
                CheckForReadOperation ? IRP_MJ_READ : IRP_MJ_WRITE,
                FileObject, FALSE, &Volume)) || !Volume)
            _SEH2_LEAVE;
        if (UDFDecodeFileObject(FileObject, &Fcb, &Ccb) != UserFileOpen ||
            !Fcb || !Ccb)
            _SEH2_LEAVE;

        // This callback may be entered with other file resources held.
        // Refuse Fast I/O instead of adding a new blocking lock dependency.
        Acquired = ExAcquireResourceSharedLite(Fcb->Header.Resource, FALSE);
        if (!Acquired || FlagOn(FileObject->Flags, FO_CLEANUP_COMPLETE) ||
            !NT_SUCCESS(UDFVerifyFcbOperation(NULL, Fcb, Ccb)))
            _SEH2_LEAVE;

        LargeLength.QuadPart = Length;
        if (CheckForReadOperation)
            Result = FsRtlFastCheckLockForRead(&Fcb->FileLock, FileOffset,
                         &LargeLength, LockKey, FileObject, PsGetCurrentProcess());
        else if (!FlagOn(Fcb->Vcb->VcbState,
                         VCB_STATE_MEDIA_WRITE_PROTECT | VCB_STATE_VOLUME_READ_ONLY))
            Result = FsRtlFastCheckLockForWrite(&Fcb->FileLock, FileOffset,
                         &LargeLength, LockKey, FileObject, PsGetCurrentProcess());
    }
    _SEH2_FINALLY
    {
        if (Acquired)
            ExReleaseResourceLite(Fcb->Header.Resource);
        FsRtlExitFileSystem();
        UDFDereferenceDirectRequest(Volume, TRUE);
    }
    _SEH2_END;
    return Result;
}

#if defined(UDFS_EXPERIMENTAL_FAST_READ) && UDFS_EXPERIMENTAL_FAST_READ
/* Keep the original read-only gate unless the separately opted-in writable
 * path is compiled. The normal read path also holds the main FCB resource,
 * not the VCB resource. Do not reverse VCB -> FCB lock ordering here. */
static BOOLEAN
UDFFastReadVolumeAllowed(PVCB Vcb)
{
    if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY))
        return TRUE;
#if defined(UDFS_EXPERIMENTAL_FAST_READ_WRITABLE) && UDFS_EXPERIMENTAL_FAST_READ_WRITABLE
    return !Vcb->CDR_Mode && !Vcb->Vat && !Vcb->SparingTable &&
        !FlagOn(Vcb->VcbState, VCB_STATE_MEDIA_WRITE_PROTECT |
                               VCB_STATE_REMOVABLE_MEDIA | VCB_STATE_PACKET_RUNOUT_FIXUP);
#else
    return FALSE;
#endif
}

/* FastFAT fatinit.c registers FsRtlCopyRead directly. UDF
 * needs a conservative admission gate until its metadata/cache invariants
 * have been exercised in the kernel. Do not create a cache map here. */
BOOLEAN NTAPI
UDFFastReadCached(IN PFILE_OBJECT FileObject,
                  IN PLARGE_INTEGER FileOffset,
                  IN ULONG Length,
                  IN BOOLEAN Wait,
                  IN ULONG LockKey,
                  OUT PVOID Buffer,
                  OUT PIO_STATUS_BLOCK IoStatus,
                  IN PDEVICE_OBJECT DeviceObject)
{
    PFCB Fcb = NULL;
    PVOLUME_DEVICE_OBJECT Volume = NULL;
    PCCB Ccb;
    BOOLEAN Result = FALSE;
    BOOLEAN Acquired = FALSE;

    PAGED_CODE();
    if (!FileObject || !DeviceObject || !Length || FileOffset->QuadPart < 0 ||
        IoGetTopLevelIrp() != NULL)
        return FALSE;

    FsRtlEnterFileSystem();
    _SEH2_TRY
    {
        if (!NT_SUCCESS(UDFReferenceDirectRequest(DeviceObject, IRP_MJ_READ,
                                                  FileObject, FALSE, &Volume)) || !Volume)
            _SEH2_LEAVE;
        if (UDFDecodeFileObject(FileObject, &Fcb, &Ccb) != UserFileOpen || !Fcb || !Ccb)
            _SEH2_LEAVE;

        // As in FastFAT's information queries, verify while holding the
        // main resource. FsRtlCopyRead may recursively acquire it shared.
        Acquired = ExAcquireResourceSharedLite(Fcb->Header.Resource, Wait);
        if (Acquired &&
            Fcb->Vcb->VcbCondition == VcbMounted &&
            UDFFastReadVolumeAllowed(Fcb->Vcb) &&
            !FlagOn(Fcb->Vcb->VcbState, VCB_STATE_SHUTDOWN |
                                       VCB_STATE_DISMOUNT_IN_PROGRESS | VCB_STATE_LOCKED |
                                       VCB_STATE_MOUNTED_DIRTY | UDF_VCB_FLAGS_DEAD) &&
            !Fcb->Vcb->Cow &&
            !FlagOn(Fcb->FcbState, UDF_FCB_DIRECTORY | UDF_FCB_EMBEDDED_DATA | UDF_FCB_PAGING_FILE) &&
            !FlagOn(FileObject->Flags, FO_CLEANUP_COMPLETE | FO_NO_INTERMEDIATE_BUFFERING) &&
            Fcb->Header.IsFastIoPossible != FastIoIsNotPossible &&
            FileObject->ReadAccess && FileObject->PrivateCacheMap && CcIsFileCached(FileObject) &&
            Fcb->Header.ValidDataLength.QuadPart <= Fcb->Header.FileSize.QuadPart &&
            Fcb->Header.FileSize.QuadPart <= Fcb->Header.AllocationSize.QuadPart &&
            FileOffset->QuadPart < Fcb->Header.ValidDataLength.QuadPart &&
            Length <= Fcb->Header.ValidDataLength.QuadPart - FileOffset->QuadPart &&
            UDFFastIoCheckIfPossible(FileObject, FileOffset, Length, Wait, LockKey,
                                     TRUE, IoStatus, DeviceObject))
        {
            Result = FsRtlCopyRead(FileObject, FileOffset, Length, Wait,
                                   LockKey, Buffer, IoStatus, DeviceObject);
        }
    }
    _SEH2_FINALLY
    {
        if (Acquired)
            ExReleaseResourceLite(Fcb->Header.Resource);
        FsRtlExitFileSystem();
        UDFDereferenceDirectRequest(Volume, TRUE);
    }
    _SEH2_END;
    return Result;
}
#endif

#if defined(UDFS_EXPERIMENTAL_FAST_WRITE) && UDFS_EXPERIMENTAL_FAST_WRITE
/* FastFAT registers FsRtlCopyWrite. UDF must hold the volume shared
 * across admission and copy so a full flush cannot close the integrity
 * descriptor between them. Never extend EOF/VDL or initialize a cache
 * map here. Use only the already-open, completed integrity generation. */
static BOOLEAN
UDFFastWriteVolumeAllowed(PVCB Vcb)
{
    return Vcb->VcbCondition == VcbMounted && Vcb->Modified &&
        Vcb->IntegrityType == INTEGRITY_TYPE_OPEN &&
        !InterlockedCompareExchange(&Vcb->IntegrityOpenPending, 0, 0) &&
        !Vcb->CDR_Mode && !Vcb->Vat && !Vcb->SparingTable && !Vcb->Cow &&
        !FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | VCB_STATE_MEDIA_WRITE_PROTECT |
                               VCB_STATE_REMOVABLE_MEDIA | VCB_STATE_PACKET_RUNOUT_FIXUP |
                               VCB_STATE_SHUTDOWN | VCB_STATE_DISMOUNT_IN_PROGRESS |
                               VCB_STATE_LOCKED | VCB_STATE_MOUNTED_DIRTY | UDF_VCB_FLAGS_DEAD);
}

BOOLEAN NTAPI
UDFFastWriteCached(IN PFILE_OBJECT FileObject,
                   IN PLARGE_INTEGER FileOffset,
                   IN ULONG Length,
                   IN BOOLEAN Wait,
                   IN ULONG LockKey,
                   IN PVOID Buffer,
                   OUT PIO_STATUS_BLOCK IoStatus,
                   IN PDEVICE_OBJECT DeviceObject)
{
    PFCB Fcb = NULL;
    PVOLUME_DEVICE_OBJECT Volume = NULL;
    PCCB Ccb;
    PVCB Vcb = NULL;
    BOOLEAN Result = FALSE, VcbAcquired = FALSE, FcbAcquired = FALSE;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(Wait);
    if (!FileObject || !DeviceObject || !Length || FileOffset->QuadPart < 0 ||
        IoGetTopLevelIrp() != NULL)
        return FALSE;

    FsRtlEnterFileSystem();
    _SEH2_TRY
    {
        if (!NT_SUCCESS(UDFReferenceDirectRequest(DeviceObject, IRP_MJ_WRITE,
                                                  FileObject, FALSE, &Volume)) || !Volume)
            _SEH2_LEAVE;
        if (UDFDecodeFileObject(FileObject, &Fcb, &Ccb) != UserFileOpen || !Fcb || !Ccb)
            _SEH2_LEAVE;
        Vcb = Fcb->Vcb;

        // Best-effort only, even for waiting callers: no dirty-page throttling
        // wait under the volume or main resource. Fall back to common write.
        VcbAcquired = ExAcquireResourceSharedLite(&Vcb->VcbResource, FALSE);
        if (VcbAcquired && UDFFastWriteVolumeAllowed(Vcb) &&
            !ExIsResourceAcquiredSharedLite(Fcb->Header.Resource))
            FcbAcquired = ExAcquireResourceExclusiveLite(Fcb->Header.Resource, FALSE);
        if (FcbAcquired && UDFFastWriteVolumeAllowed(Vcb) &&
            !FlagOn(Fcb->FcbState, UDF_FCB_DIRECTORY | UDF_FCB_EMBEDDED_DATA |
                                  UDF_FCB_PAGING_FILE | UDF_FCB_READ_ONLY |
                                  UDF_FCB_DELETE_ON_CLOSE | UDF_FCB_DELETED) &&
            !FlagOn(FileObject->Flags, FO_CLEANUP_COMPLETE | FO_NO_INTERMEDIATE_BUFFERING |
                                      FO_WRITE_THROUGH) &&
            Fcb->Header.IsFastIoPossible != FastIoIsNotPossible &&
            FileObject->WriteAccess && FileObject->PrivateCacheMap && CcIsFileCached(FileObject) &&
            Fcb->Header.ValidDataLength.QuadPart <= Fcb->Header.FileSize.QuadPart &&
            Fcb->Header.FileSize.QuadPart <= Fcb->Header.AllocationSize.QuadPart &&
            FileOffset->QuadPart < Fcb->Header.ValidDataLength.QuadPart &&
            Length <= Fcb->Header.ValidDataLength.QuadPart - FileOffset->QuadPart &&
            UDFFastIoCheckIfPossible(FileObject, FileOffset, Length, FALSE, LockKey,
                                     FALSE, IoStatus, DeviceObject))
        {
            // A cache copy can raise after mutation; keep the conservative
            // UDF writeback indication just as in UDFCommonWrite.
            Fcb->NtReqFCBFlags |= UDF_NTREQ_FCB_MODIFIED;
            Result = FsRtlCopyWrite(FileObject, FileOffset, Length, FALSE,
                                    LockKey, Buffer, IoStatus, DeviceObject);
            if (Result && NT_SUCCESS(IoStatus->Status) && IoStatus->Information)
                SetFlag(FileObject->Flags, FO_FILE_MODIFIED);
        }
    }
    _SEH2_FINALLY
    {
        if (FcbAcquired)
            ExReleaseResourceLite(Fcb->Header.Resource);
        if (VcbAcquired)
            ExReleaseResourceLite(&Vcb->VcbResource);
        FsRtlExitFileSystem();
        UDFDereferenceDirectRequest(Volume, TRUE);
    }
    _SEH2_END;
    return Result;
}
#endif

/*
 */
FAST_IO_POSSIBLE
NTAPI
UDFIsFastIoPossible(IN PFCB Fcb)
{
    if (Fcb->Vcb->VcbCondition != VcbMounted ||
        FlagOn(Fcb->FcbState, UDF_FCB_DIRECTORY | UDF_FCB_DELETED | UDF_FCB_NOT_FOUND_ON_MEDIA |
                              UDF_FCB_NEEDS_VERIFICATION) ||
        !NT_SUCCESS(UDFVerifyFcbOperation(NULL, Fcb, NULL)) ||
        Fcb == Fcb->Vcb->VolumeDasdFcb)
    {
        return FastIoIsNotPossible;
    }

    if (FsRtlAreThereCurrentFileLocks(&Fcb->FileLock) ||
        FlagOn(Fcb->Vcb->VcbState, VCB_STATE_MEDIA_WRITE_PROTECT | VCB_STATE_VOLUME_READ_ONLY))
    {
        return FastIoIsQuestionable;
    }

    return FastIoIsPossible;
} // end UDFIsFastIoPossible()

/*
 * Common resource/verification sequence from FatFastQueryBasicInfo,
 * FatFastQueryStdInfo and FatFastQueryNetworkOpenInfo.  Keep the UDF
 * information producers; only the routing and ownership are shared.
 */
static BOOLEAN
UDFFastQueryInformation(PFILE_OBJECT FileObject,
                        BOOLEAN Wait,
                        PVOID Buffer,
                        PIO_STATUS_BLOCK IoStatus,
                        FILE_INFORMATION_CLASS InformationClass,
                        LONG Length,
                        PDEVICE_OBJECT DeviceObject)
{
    BOOLEAN Result = FALSE;
    BOOLEAN FcbAcquired = FALSE;
    TYPE_OF_OPEN TypeOfOpen;
    PFCB Fcb = NULL;
    PVOLUME_DEVICE_OBJECT Volume = NULL;
    PCCB Ccb;
    NTSTATUS Status;
    LONG Remaining = Length;

    PAGED_CODE();
    if (!FileObject || !DeviceObject)
        return FALSE;
    FsRtlEnterFileSystem();
    _SEH2_TRY
    {
        if (!NT_SUCCESS(UDFReferenceDirectRequest(DeviceObject, IRP_MJ_QUERY_INFORMATION,
                                                  FileObject, FALSE, &Volume)) || !Volume)
            _SEH2_LEAVE;
        TypeOfOpen = UDFDecodeFileObject(FileObject, &Fcb, &Ccb);
        if ((TypeOfOpen != UserFileOpen && TypeOfOpen != UserDirectoryOpen) ||
            !Fcb || !Ccb)
            _SEH2_LEAVE;
        ASSERT_FCB(Fcb);
        ASSERT_CCB(Ccb);
        FcbAcquired = ExAcquireResourceSharedLite(Fcb->Header.Resource, Wait);
        if (FcbAcquired && Fcb->Vcb->VcbCondition == VcbMounted &&
            !FlagOn(FileObject->Flags, FO_CLEANUP_COMPLETE) &&
            !FlagOn(Fcb->FcbState, UDF_FCB_DELETED | UDF_FCB_NOT_FOUND_ON_MEDIA) &&
            NT_SUCCESS(UDFVerifyFcbOperation(NULL, Fcb, Ccb)))
        {
            switch (InformationClass)
            {
                case FileBasicInformation:
                    Status = UDFGetBasicInformation(FileObject, Fcb, Buffer, &Remaining);
                    break;
                case FileStandardInformation:
                    Status = UDFGetStandardInformation(Fcb, Buffer, &Remaining);
                    break;
                case FileNetworkOpenInformation:
                    Status = UDFGetNetworkInformation(Fcb, Buffer, &Remaining);
                    break;
                default:
                    Status = STATUS_INVALID_PARAMETER;
                    break;
            }
            Result = (Status == STATUS_SUCCESS);
            IoStatus->Status = Status;
            IoStatus->Information = Result ? Length : 0;
        }
    }
    _SEH2_FINALLY
    {
        if (FcbAcquired)
            UDFReleaseFcb(NULL, Fcb);
        FsRtlExitFileSystem();
        UDFDereferenceDirectRequest(Volume, TRUE);
    }
    _SEH2_END;
    return Result;
}

BOOLEAN
NTAPI
UDFFastIoQueryBasicInfo(IN PFILE_OBJECT FileObject,
                       IN BOOLEAN Wait,
                       OUT PFILE_BASIC_INFORMATION Buffer,
                       OUT PIO_STATUS_BLOCK IoStatus,
                       IN PDEVICE_OBJECT DeviceObject)
{
    return UDFFastQueryInformation(FileObject, Wait, Buffer, IoStatus,
                                   FileBasicInformation, sizeof(FILE_BASIC_INFORMATION), DeviceObject);
}

BOOLEAN
NTAPI
UDFFastIoQueryStdInfo(IN PFILE_OBJECT FileObject,
                       IN BOOLEAN Wait,
                       OUT PFILE_STANDARD_INFORMATION Buffer,
                       OUT PIO_STATUS_BLOCK IoStatus,
                       IN PDEVICE_OBJECT DeviceObject)
{
    return UDFFastQueryInformation(FileObject, Wait, Buffer, IoStatus,
                                   FileStandardInformation, sizeof(FILE_STANDARD_INFORMATION), DeviceObject);
}

BOOLEAN
NTAPI
UDFFastIoQueryNetInfo(IN PFILE_OBJECT FileObject,
                       IN BOOLEAN Wait,
                       OUT PFILE_NETWORK_OPEN_INFORMATION Buffer,
                       OUT PIO_STATUS_BLOCK IoStatus,
                       IN PDEVICE_OBJECT DeviceObject)
{
    return UDFFastQueryInformation(FileObject, Wait, Buffer, IoStatus,
                                   FileNetworkOpenInformation, sizeof(FILE_NETWORK_OPEN_INFORMATION), DeviceObject);
}

