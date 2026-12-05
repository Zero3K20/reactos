////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*

 Module Name: FsCntrl.cpp

 Abstract:

    Contains code to handle the "File System IOCTL" dispatch entry point.

 Environment:

    Kernel mode only

*/

#include "udffs.h"

// define the file specific bug-check id
#define UDF_BUG_CHECK_ID UDF_FILE_FS_CONTROL

PDIR_INDEX_HDR
UDFDirIndexAlloc(IN uint_di i);

NTSTATUS
UDFAllowExtendedDasdIo(_In_ PIRP_CONTEXT IrpContext, _In_ PIRP Irp);

NTSTATUS
UDFInvalidateVolumes(_In_ PIRP_CONTEXT IrpContext, _In_ PIRP Irp);

/*
 Function: UDFCommonFsControl()

 Description:
    The actual work is performed here.

 Expected Interrupt Level (for execution) :
  IRQL_PASSIVE_LEVEL (invocation at higher IRQL will cause execution
    to be deferred to a worker thread context)

 Return Value: STATUS_SUCCESS/Error
*/

NTSTATUS
UDFCommonFsControl(PIRP_CONTEXT IrpContext, PIRP Irp)
{
    NTSTATUS Status;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);

    PAGED_CODE();

    // We know this is a file system control so we'll case on the
    // minor function, and call a internal worker routine to complete
    // the irp.

    UDFPrint(("\nUDFCommonFSControl\n\n"));

    switch (IrpSp->MinorFunction)
    {
        case IRP_MN_USER_FS_REQUEST:
            UDFPrint(("  UDFFSControl: UserFsReq request ....\n"));

            Status = UDFUserFsCtrlRequest(IrpContext, Irp);
            break;
        case IRP_MN_MOUNT_VOLUME:

            UDFPrint(("  UDFFSControl: MOUNT_VOLUME request ....\n"));

            Status = UDFMountVolume(IrpContext, Irp);
            break;
        case IRP_MN_VERIFY_VOLUME:

            UDFPrint(("  UDFFSControl: VERIFY_VOLUME request ....\n"));

            Status = UDFVerifyVolume(IrpContext, Irp);
            break;
        default:

            UDFPrintErr(("  UDFFSControl: STATUS_INVALID_DEVICE_REQUEST MinorFunction %x\n",
                         (IrpSp)->MinorFunction));
            UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_DEVICE_REQUEST);
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    return Status;
} // end UDFCommonFSControl()

/*
Routine Description:
    This is the common routine for implementing the user's requests made
    through NtFsControlFile.

Arguments:
    Irp - Supplies the Irp being processed

Return Value:
    NTSTATUS - The return status for the operation

*/
NTSTATUS
UDFUserFsCtrlRequest(PIRP_CONTEXT IrpContext, PIRP Irp)
{
    NTSTATUS RC;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);

#ifdef UDF_METADATA_BATCH_DIAGNOSTICS
    if (IrpSp->Parameters.FileSystemControl.FsControlCode ==
        CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 0x8e2, METHOD_BUFFERED, FILE_READ_ACCESS))
    {
        PFCB fcb;
        PCCB ccb;
        NTSTATUS status;

        Irp->IoStatus.Information = 0;

        if (UDFDecodeFileObject(IrpSp->FileObject, &fcb, &ccb) != UserVolumeOpen)
        {
            status = STATUS_INVALID_PARAMETER;
        }
        else if (!Irp->AssociatedIrp.SystemBuffer ||
                 IrpSp->Parameters.FileSystemControl.OutputBufferLength <
                     sizeof(fcb->Vcb->DirectoryAppendDiag))
        {
            status = STATUS_BUFFER_TOO_SMALL;
        }
        else
        {
            PVCB vcb = fcb->Vcb;
            PULONG values = Irp->AssociatedIrp.SystemBuffer;

            UDFAcquireVcbExclusive(IrpContext, vcb, FALSE);
            RtlCopyMemory(values, vcb->DirectoryAppendDiag, sizeof(vcb->DirectoryAppendDiag));
            values[0] = 1;
            values[1] = InterlockedCompareExchange(&vcb->DirectoryAppendBytes, 0, 0);
            UDFReleaseVcb(IrpContext, vcb);
            Irp->IoStatus.Information = sizeof(vcb->DirectoryAppendDiag);
            status = STATUS_SUCCESS;
        }

        UDFCompleteRequest(IrpContext, Irp, status);
        return status;
    }

    if (IrpSp->Parameters.FileSystemControl.FsControlCode ==
        CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 0x8e1, METHOD_BUFFERED, FILE_READ_ACCESS))
    {
        PFCB fcb, next;
        PCCB ccb;
        NTSTATUS status;
        PVOID restart = NULL;
        PULONG values;

        Irp->IoStatus.Information = 0;

        if (UDFDecodeFileObject(IrpSp->FileObject, &fcb, &ccb) != UserVolumeOpen)
        {
            status = STATUS_INVALID_PARAMETER;
        }
        else if (!Irp->AssociatedIrp.SystemBuffer ||
                 IrpSp->Parameters.FileSystemControl.OutputBufferLength <
                     sizeof(fcb->Vcb->MetadataBatchDiag))
        {
            status = STATUS_BUFFER_TOO_SMALL;
        }
        else
        {
            PVCB vcb = fcb->Vcb;

            UDFAcquireVcbExclusive(IrpContext, vcb, FALSE);
            values = Irp->AssociatedIrp.SystemBuffer;
            RtlCopyMemory(values, vcb->MetadataBatchDiag, sizeof(vcb->MetadataBatchDiag));
            RtlZeroMemory(values + 48, 16 * sizeof(ULONG));
            values[58] = vcb->MetadataBatchDiag[58]; // successful batched FIDs, not an FCB snapshot
            UDFLockFcbTable(IrpContext, vcb);
            UDFLockVcb(IrpContext, vcb);

            while ((next = UDFGetNextFcb(IrpContext, vcb, &restart)))
            {
                BOOLEAN queued = InterlockedCompareExchange(&next->MetadataCloseQueued, 0, 0) != 0;
                BOOLEAN isNew = next->FileInfo && next->FileInfo->Dloc &&
                                (next->FileInfo->Dloc->FE_Flags & UDF_FE_FLAG_NEW_UNPUBLISHED);

                values[48]++;

                if (queued)
                {
                    values[49]++;
                }

                if (isNew)
                {
                    values[50]++;

                    if (queued)
                    {
                        values[51]++;
                    }
                    if (queued && next->FcbReference == 1)
                    {
                        values[52]++;
                    }
                    if (UDFNewFileCacheable(vcb, next->FileInfo))
                    {
                        values[53]++;
                        if (queued)
                        {
                            values[54]++;
                        }
                    }
                    if (next->FcbReference == 1)
                    {
                        values[55]++;
                    }
                    if (next->FcbReference > 1)
                    {
                        values[56]++;
                    }
                    if (next->FcbCleanup)
                    {
                        values[57]++;
                    }
                    if (UDFGetFileNameLinkCount(next->FileInfo) == 1)
                    {
                        values[59]++;
                    }
                }
            }

            UDFUnlockVcb(IrpContext, vcb);
            UDFUnlockFcbTable(IrpContext, vcb);

            /* Global queue values are approximate, not a locked transaction. */
            values[60] = UdfData.DelayedCloseCount;
            values[61] = UdfData.MaxDelayedCloseCount;
            values[62] = UdfData.MinDelayedCloseCount;
            values[63] = UdfData.FspCloseActive;
            UDFReleaseVcb(IrpContext, vcb);
            Irp->IoStatus.Information = sizeof(vcb->MetadataBatchDiag);
            status = STATUS_SUCCESS;
        }

        UDFCompleteRequest(IrpContext, Irp, status);
        return status;
    }
#endif

    //  Case on the control code.
    switch (IrpSp->Parameters.FileSystemControl.FsControlCode)
    {

        case FSCTL_INVALIDATE_VOLUMES:

            RC = UDFInvalidateVolumes(IrpContext, Irp);
            break;

        case FSCTL_IS_VOLUME_DIRTY:

            RC = UDFIsVolumeDirty(IrpContext, Irp);
            break;

        case FSCTL_ALLOW_EXTENDED_DASD_IO:

            RC = UDFAllowExtendedDasdIo(IrpContext, Irp);
            break;

        case FSCTL_DISMOUNT_VOLUME:

            RC = UDFDismountVolume(IrpContext, Irp);
            break;

        case FSCTL_IS_VOLUME_MOUNTED:

            RC = UDFIsVolumeMounted(IrpContext, Irp);
            break;

        case FSCTL_LOCK_VOLUME:

            RC = UDFLockVolume(IrpContext, Irp);
            break;

        case FSCTL_UNLOCK_VOLUME:

            RC = UDFUnlockVolume(IrpContext, Irp);
            break;

        case FSCTL_IS_PATHNAME_VALID:

            RC = UDFIsPathnameValid(IrpContext, Irp);
            break;

        case FSCTL_GET_VOLUME_BITMAP:

            UDFPrint(("UDFUserFsCtrlRequest: FSCTL_GET_VOLUME_BITMAP\n"));
            RC = UDFGetVolumeBitmap(IrpContext, Irp);
            break;

        case FSCTL_GET_RETRIEVAL_POINTERS:

            UDFPrint(("UDFUserFsCtrlRequest: FSCTL_GET_RETRIEVAL_POINTERS\n"));
            RC = UDFGetRetrievalPointers(IrpContext, Irp);
            break;

        //  We don't support any of the known or unknown requests.
        default:

            UDFPrintErr(("UDFUserFsCtrlRequest: STATUS_INVALID_DEVICE_REQUEST for %x\n",
                         IrpSp->Parameters.FileSystemControl.FsControlCode));

            UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_DEVICE_REQUEST);
            RC = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    return RC;

} // end UDFUserFsCtrlRequest()

/*
Routine Description:
    This is the common routine for implementing the mount requests

Arguments:
    Irp - Supplies the Irp being processed

Return Value:
    NTSTATUS - The return status for the operation

*/
NTSTATUS
NTAPI
UDFMountVolume(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    NTSTATUS RC;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_OBJECT DeviceObjectWeTalkTo = IrpSp->Parameters.MountVolume.DeviceObject;
    PVPB Vpb = IrpSp->Parameters.MountVolume.Vpb;
    PVCB Vcb = NULL;
    PVOLUME_DEVICE_OBJECT VolDo = NULL;
    IO_STATUS_BLOCK Iosb;
    ULONG MediaChangeCount = 0;
    DEVICE_TYPE FsDeviceType;
    BOOLEAN RestoreDoVerify = FALSE;
    BOOLEAN RemovableMedia = TRUE;
    BOOLEAN SetDoVerifyOnFail;
    BOOLEAN VcbAcquired = FALSE;
    BOOLEAN DeviceNotTouched = TRUE;
    DISK_GEOMETRY DiskGeometry;

    ASSERT(IrpSp);
    UDFPrint(("\n !!! UDFMountVolume\n"));

    PDEVICE_OBJECT RealDevice = Vpb->RealDevice;

    SetDoVerifyOnFail = UDFRealDevNeedsVerify(RealDevice);

    if (FlagOn(DeviceObjectWeTalkTo->Characteristics, FILE_FLOPPY_DISKETTE))
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_UNRECOGNIZED_VOLUME);
        return STATUS_UNRECOGNIZED_VOLUME;
    }

    //  If we've shutdown disallow further mounts.

    if (FlagOn(UdfData.Flags, UDF_DATA_FLAGS_SHUTDOWN))
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_SYSTEM_SHUTDOWN);
        return STATUS_SYSTEM_SHUTDOWN;
    }

    RemovableMedia = FlagOn(DeviceObjectWeTalkTo->Characteristics, FILE_REMOVABLE_MEDIA);

    if (DeviceObjectWeTalkTo->DeviceType == FILE_DEVICE_CD_ROM)
    {
        FsDeviceType = FILE_DEVICE_CD_ROM_FILE_SYSTEM;
    }
    else
    {
        FsDeviceType = FILE_DEVICE_DISK_FILE_SYSTEM;
    }

    //  Do a CheckVerify here to lift the MediaChange ticker from the driver
    RC = UDFPerformDevIoCtrl((RealDevice->DeviceType == FILE_DEVICE_CD_ROM
                                  ? IOCTL_CDROM_CHECK_VERIFY
                                  : IOCTL_DISK_CHECK_VERIFY),
                             DeviceObjectWeTalkTo,
                             NULL,
                             0,
                             &MediaChangeCount,
                             sizeof(ULONG),
                             TRUE,
                             &Iosb);

    if (!NT_SUCCESS(RC))
    {

        UDFCompleteRequest(IrpContext, Irp, RC);
        return RC;
    }

    if (Iosb.Information != sizeof(MediaChangeCount))
        MediaChangeCount = 0;

    RC = UDFPerformDevIoCtrl((RealDevice->DeviceType == FILE_DEVICE_CD_ROM
                                  ? IOCTL_CDROM_GET_DRIVE_GEOMETRY
                                  : IOCTL_DISK_GET_DRIVE_GEOMETRY),
                             DeviceObjectWeTalkTo,
                             NULL,
                             0,
                             &DiskGeometry,
                             sizeof(DISK_GEOMETRY),
                             TRUE,
                             &Iosb);

    if (NT_SUCCESS(RC) && Iosb.Information != sizeof(DiskGeometry))
        RC = STATUS_IO_DEVICE_ERROR;
    if (!NT_SUCCESS(RC))
    {

        UDFCompleteRequest(IrpContext, Irp, RC);
        return RC;
    }

    // Acquire the global resource to do mount operations.

    UDFAcquireUdfData(IrpContext);

    _SEH2_TRY
    {

        // Recheck after serializing with shutdown.
        if (FlagOn(UdfData.Flags, UDF_DATA_FLAGS_SHUTDOWN))
            try_return(RC = STATUS_SYSTEM_SHUTDOWN);

        UDFScanForDismountedVcb(IrpContext);

        if (!DiskGeometry.BytesPerSector || !IS_ALIGNED_POWER_OF_2(DiskGeometry.BytesPerSector))
        {

            try_return(RC = STATUS_DRIVER_INTERNAL_ERROR);
        }

        if (DiskGeometry.BytesPerSector > MAX_SECTOR_SIZE)
        {

            try_return(RC = STATUS_UNRECOGNIZED_VOLUME);
        }

        // Now before we can initialize the Vcb we need to set up the
        // Get our device object and alignment requirement.
        // Device extension == VCB
        UDFPrint(("UDFMountVolume: create device\n"));
        RC = IoCreateDevice(UdfData.DriverObject,
                            sizeof(struct VOLUME_DEVICE_OBJECT) - sizeof(DEVICE_OBJECT),
                            NULL,
                            FsDeviceType,
                            0,
                            FALSE,
                            (PDEVICE_OBJECT *)&VolDo);

        if (!NT_SUCCESS(RC))
            try_return(RC);

        // Our alignment requirement is the larger of the processor alignment requirement
        // already in the volume device object and that in the DeviceObjectWeTalkTo
        if (DeviceObjectWeTalkTo->AlignmentRequirement > VolDo->DeviceObject.AlignmentRequirement)
        {
            VolDo->DeviceObject.AlignmentRequirement = DeviceObjectWeTalkTo->AlignmentRequirement;
        }

        // We must initialize the stack size in our device object before
        // the following reads, because the I/O system has not done it yet.

        VolDo->DeviceObject.StackSize = (CCHAR)(DeviceObjectWeTalkTo->StackSize + 1);

        // Initialize the overflow queue for the volume

        VolDo->OverflowQueueCount = 0;
        InitializeListHead(&VolDo->OverflowQueue);

        VolDo->PostedRequestCount = 0;
        VolDo->DeferredWriteCount = 0;
        VolDo->PostedAdmissionClosed = FALSE;
        KeInitializeSpinLock(&VolDo->OverflowQueueSpinLock);
        UDFInitializeDirectRundown(VolDo);

        // device object field in the VPB to point to our new volume device
        // object.
        Vpb->DeviceObject = (PDEVICE_OBJECT)VolDo;

        // Initialize the Vcb.  This routine will raise on an allocation
        // failure.

        UDFInitializeVCB(IrpContext,
                         &VolDo->Vcb,
                         DeviceObjectWeTalkTo,
                         Vpb,
                         &DiskGeometry,
                         MediaChangeCount);

        ClearFlag(VolDo->DeviceObject.Flags, DO_DEVICE_INITIALIZING);

        //  Show that we initialized the Vcb and can cleanup with the Vcb.

        Vcb = &VolDo->Vcb;
        VolDo = NULL;
        Vpb = NULL;

        // Store the Vcb in the IrpContext as we didn't have one before.

        IrpContext->Vcb = Vcb;

        UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
        VcbAcquired = TRUE;

        // Let's reference the Vpb to make sure we are the one to
        // have the last dereference.
        Vcb->Vpb->ReferenceCount++;

        Vcb->MediaChangeCount = MediaChangeCount;
        Vcb->FsDeviceType = FsDeviceType;

        // Clear the verify bit for the start of mount.
        UDFMarkRealDevVerifyOk(Vcb->Vpb->RealDevice);

        DeviceNotTouched = FALSE;
        RC = UDFGetDiskInfo(IrpContext, DeviceObjectWeTalkTo, Vcb);
        if (!NT_SUCCESS(RC))
            try_return(RC);

        //     ****  Read registry settings  ****
        UDFReadRegKeys(Vcb, FALSE, FALSE);

        // Check and, only for the verified bounded class, repair an unclean
        // disk before loading its bitmap/LVID into the VCB. A failed ordered
        // commit must abort this mount so stale allocation state is not used.
        RC = UDFRecoverDirtyVolumeBeforeLoad(IrpContext, Vcb);
        if (!NT_SUCCESS(RC))
            try_return(RC);

        Vcb->MountPhErrorCount = 0;

        UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
        _SEH2_TRY
        {
            RC = UDFGetDiskInfoAndVerify(IrpContext, DeviceObjectWeTalkTo, Vcb);
        }
        _SEH2_FINALLY
        {
            UDFReleaseResource(&(Vcb->BitMapResource1));
        }
        _SEH2_END;

        ASSERT(!Vcb->Modified);

        if (!NT_SUCCESS(RC))
        {

            try_return(RC);
        }
        else
        {
            Vcb->MountPhErrorCount = -1;

            // Complete mount operations: create root FCB
            UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
            _SEH2_TRY
            {
                RC = UDFCompleteMount(IrpContext, Vcb);
            }
            _SEH2_FINALLY
            {
                UDFReleaseResource(&(Vcb->BitMapResource1));
            }
            _SEH2_END;
            if (!NT_SUCCESS(RC))
            {
                // The common mount unwind drops only references actually charged.
                try_return(RC);
            }
        }

        if ((Vcb->TargetDeviceObject->DeviceType == FILE_DEVICE_DISK) &&
            (UDFPerformDevIoCtrl(IOCTL_DISK_IS_WRITABLE,
                                 Vcb->TargetDeviceObject,
                                 NULL,
                                 0,
                                 NULL,
                                 0,
                                 TRUE,
                                 NULL) == STATUS_MEDIA_WRITE_PROTECTED))
        {
            Vcb->VcbState |= VCB_STATE_MEDIA_WRITE_PROTECT;
        }

        if ((Vcb->VcbState & VCB_STATE_MEDIA_WRITE_PROTECT))
        {
            UDFPrint(("UDFMountVolume: RO mount\n"));
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        }

        if ((Vcb->origIntegrityType == INTEGRITY_TYPE_OPEN) && (Vcb->CDR_Mode == 0))
        {
            UDFPrint(("UDFMountVolume: volume is dirty, Read Only mount\n"));
            Vcb->VcbState |= VCB_STATE_MOUNTED_DIRTY | VCB_STATE_VOLUME_READ_ONLY;
        }

        Vcb->Vpb->SerialNumber = Vcb->PhSerialNumber;
        // FastFAT bounds the VPB label to its fixed storage. Keep the full UDF label in VolIdent.
        Vcb->Vpb->VolumeLabelLength = Vcb->VolIdent.Length;
        if (Vcb->Vpb->VolumeLabelLength > sizeof(Vcb->Vpb->VolumeLabel))
            Vcb->Vpb->VolumeLabelLength = (USHORT)sizeof(Vcb->Vpb->VolumeLabel);
        if (Vcb->Vpb->VolumeLabelLength)
            RtlCopyMemory(Vcb->Vpb->VolumeLabel, Vcb->VolIdent.Buffer,
                          Vcb->Vpb->VolumeLabelLength);

        // The new mount is complete.  Remove the additional references on this
        // Vcb and the device we are mounted on top of.

        ASSERT(Vcb->MountInProgressReferenceHeld);
        Vcb->MountInProgressReferenceHeld = FALSE;
        InterlockedDecrement((PLONG)&Vcb->VcbReference);
        NT_ASSERT(Vcb->VcbReference == Vcb->VcbResidualReference);
        NT_ASSERT(Vcb->VcbResidualReference == UDFS_BASE_RESIDUAL_REFERENCE);
        NT_ASSERT(Vcb->VcbResidualUserReference == UDFS_BASE_RESIDUAL_USER_REFERENCE);

        Vcb->VcbCondition = VcbMounted;

        // Metadata copy-on-write checkpoints (cow.c), writable volumes only.
        if (!(Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
            (VOID) UDFCowStart(IrpContext, Vcb);

        Vcb->TotalAllocUnits = UDFGetTotalSpace(Vcb);
        Vcb->FreeAllocUnits = UDFGetFreeSpace(Vcb);

        //  The new mount is complete.
        UDFReleaseResource(&(Vcb->VcbResource));
        VcbAcquired = FALSE;
        Vcb = NULL;

        RC = STATUS_SUCCESS;

    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {

        BOOLEAN MountFailed = _SEH2_AbnormalTermination() || !NT_SUCCESS(RC);
        BOOLEAN VcbPresent = TRUE;

        _SEH2_TRY
        {
            if (MountFailed)
            {

                // If we didn't complete the mount then cleanup any remaining structures.
                if (Vpb && VolDo && Vpb->DeviceObject == (PDEVICE_OBJECT)VolDo)
                {
                    Vpb->DeviceObject = NULL;
                }

                if (Vcb)
                {
                    // Restore the verify bit.
                    if (RestoreDoVerify)
                    {
                        Vcb->Vpb->RealDevice->Flags |= DO_VERIFY_VOLUME;
                    }
                    // Make sure there is no Vcb since it could go away
                    if (VcbAcquired && Vcb->MountInProgressReferenceHeld)
                    {
                        Vcb->MountInProgressReferenceHeld = FALSE;
                        InterlockedDecrement((PLONG)&Vcb->VcbReference);
                    }
                    // A failed initial acquire cannot authorize teardown.
                    if (VcbAcquired)
                        UDFDismountVcb(IrpContext, Vcb, &VcbPresent);
                }
                else if (VolDo)
                {
                    IoDeleteDevice((PDEVICE_OBJECT)VolDo);
                }
            }

            //  If we are not mounting the device,  then set the verify bit again.

            if (MountFailed && SetDoVerifyOnFail)
            {

                UDFMarkRealDevForVerify(RealDevice);
            }

        }
        _SEH2_FINALLY
        {
            if (VcbPresent && VcbAcquired)
                UDFReleaseVcb(IrpContext, Vcb);
            UDFReleaseUdfData(IrpContext);
        }
        _SEH2_END;
    }
    _SEH2_END;

    //  Now send mount notification.
    if (NT_SUCCESS(RC))
    {

        PFILE_OBJECT FileObject = IoCreateStreamFileObject(NULL, RealDevice);
        if (FileObject)
        {
            FsRtlNotifyVolumeEvent(FileObject, FSRTL_VOLUME_MOUNT);
            ObDereferenceObject(FileObject);
        }
    }

    // Complete the request if no exception.
    UDFCompleteRequest(IrpContext, Irp, RC);

    UDFPrint(("UDFMountVolume: final RC = %x\n", RC));
    return RC;

} // end UDFMountVolume()

// A residual stream close consumes the FI reference before it writes metadata.
// Keep the owner published on failure; a retry must not close it twice.
BOOLEAN
UDFCloseResidualStream(PIRP_CONTEXT IrpContext, PVCB Vcb,
                       PUDF_FILE_INFO *Slot, ULONG Bit)
{
    PUDF_FILE_INFO FileInfo = *Slot;
    ULONG CleanupResult;
    // An interrupted open can have consumed a reference before publishing
    // its output pointer. A NULL slot does not override that uncertainty.
    if (FlagOn(Vcb->ResidualStreamFailed, Bit))
        return FALSE;
    if (!FileInfo)
        return TRUE;

    if (!FlagOn(Vcb->ResidualStreamClosed, Bit))
    {
        // Also latch exceptions: the close may already have consumed
        // the reference when it raises. Never guess at its ownership.
        SetFlag(Vcb->ResidualStreamClosed, Bit);
        SetFlag(Vcb->ResidualStreamFailed, Bit);
        NTSTATUS Status = UDFCloseFile__(IrpContext, Vcb, FileInfo);
        if (!NT_SUCCESS(Status) || Status == STATUS_PENDING)
            return FALSE;
        ClearFlag(Vcb->ResidualStreamFailed, Bit);
    }
    // A cleanup exception can occur after destructive changes. Only an
    // explicit refusal is retryable, not an interrupted cleanup or free.
    SetFlag(Vcb->ResidualStreamFailed, Bit);
    CleanupResult = UDFCleanUpFile__(Vcb, FileInfo);
    if (!(CleanupResult & UDF_FREE_FILEINFO))
    {
        ClearFlag(Vcb->ResidualStreamFailed, Bit);
        return FALSE;
    }
    MyFreePool__(FileInfo);
    *Slot = NULL;
    ClearFlag(Vcb->ResidualStreamClosed, Bit);
    ClearFlag(Vcb->ResidualStreamFailed, Bit);
    return TRUE;
}

VOID
UDFCloseResidual(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
    PFCB Fcb;
    const ULONG RootCloseBit = 128;

    // The root has a counted FCB hold as well as an engine FI reference.
    // A failed close may have consumed only the latter. Never replay it.
    if (FlagOn(Vcb->ResidualStreamFailed, RootCloseBit) || Vcb->FcbDetachFailed ||
        Vcb->ByIdFileInfo ||
        FlagOn(Vcb->ResidualStreamClosed | Vcb->ResidualStreamFailed, UDF_RESIDUAL_BY_ID))
        return;

    // FatDeleteVcb drops each internal owner's reference exactly once.
    // Preserve UDF's stream order and keep the mount hold until all are gone.
    if (!UDFCloseResidualStream(IrpContext, Vcb, &Vcb->NonAllocFileInfo, 1) ||
        !UDFCloseResidualStream(IrpContext, Vcb, &Vcb->UniqueIDMapFileInfo, 2) ||
        !UDFCloseResidualStream(IrpContext, Vcb, &Vcb->VatFileInfo, 4))
        return;

    if (!UDFReleaseMetadata(IrpContext, Vcb))
        return;
    if (!UDFCloseResidualStream(IrpContext, Vcb, &Vcb->SysSDirFileInfo, 64))
        return;
    if (Vcb->MetadataReferenceHeld)
    {
        Vcb->MetadataReferenceHeld = FALSE;
        Vcb->VcbResidualReference--;
        InterlockedDecrement((PLONG)&Vcb->VcbReference);
    }

    Fcb = Vcb->RootIndexFcb;
    if (Fcb != NULL)
    {
        BOOLEAN RemovedFcb = FALSE;
        BOOLEAN CloseSucceeded = TRUE;
        if (!UDFAcquireFcbExclusive(IrpContext, Fcb, FALSE))
            return;
        _SEH2_TRY
        {
            if (Vcb->RootReferenceHeld)
            {
                // Retain the counted root hold until the engine close has
                // completed. Other FCB teardown paths must not remove it
                // while close completion is uncertain.
                SetFlag(Vcb->ResidualStreamFailed, RootCloseBit);
                NTSTATUS Status = UDFCloseFile__(IrpContext, Vcb, Fcb->FileInfo);
                CloseSucceeded = NT_SUCCESS(Status) && Status != STATUS_PENDING;
                if (CloseSucceeded)
                {
                    UDFLockVcb(IrpContext, Vcb);
                    Vcb->RootReferenceHeld = FALSE;
                    Vcb->VcbResidualReference--;
                    UDFDecrementReferenceCounts(IrpContext, Fcb, 1, 0);
                    // This cleanup count is internal, not charged to the VCB.
                    ASSERT(Fcb->FcbCleanup != 0);
                    Fcb->FcbCleanup--;
                    UDFUnlockVcb(IrpContext, Vcb);
                    ClearFlag(Vcb->ResidualStreamFailed, RootCloseBit);
                }
            }
            if (CloseSucceeded)
                UDFTeardownStructures(IrpContext, Fcb, FALSE, &RemovedFcb);
        }
        _SEH2_FINALLY
        {
            if (!RemovedFcb)
                UDFReleaseFcb(IrpContext, Fcb);
        }
        _SEH2_END;
        // Do not drop the remaining residual holds until the root is
        // actually retired. A clean refusal can retry without closing twice.
        if (!CloseSucceeded || Vcb->FcbDetachFailed || Vcb->RootIndexFcb)
            return;
    }

    Fcb = Vcb->VolumeDasdFcb;
    if (Fcb != NULL)
    {
        BOOLEAN DeleteFcb;
        if (!UDFAcquireFcbExclusive(IrpContext, Fcb, FALSE))
            return;
        UDFLockVcb(IrpContext, Vcb);
        if (Vcb->DasdReferenceHeld)
        {
            Vcb->DasdReferenceHeld = FALSE;
            Vcb->VcbResidualReference--;
            Vcb->VcbResidualUserReference--;
            UDFDecrementReferenceCounts(IrpContext, Fcb, 1, 1);
        }
        DeleteFcb = (BOOLEAN)(Fcb->FcbReference == 0 && Fcb->FcbCleanup == 0 &&
                              Fcb->FcbUserReference == 0);
        UDFUnlockVcb(IrpContext, Vcb);
        UDFReleaseFcb(IrpContext, Fcb);
        if (DeleteFcb)
            UDFDeleteFcb(IrpContext, Fcb);
        else
            return;
    }

    if (Vcb->MountReferenceHeld)
    {
        Vcb->MountReferenceHeld = FALSE;
        Vcb->VcbResidualReference--;
        InterlockedDecrement((PLONG)&Vcb->VcbReference);
    }
    ASSERT(Vcb->VcbResidualReference == 0);
    ASSERT(Vcb->VcbResidualUserReference == 0);
} // end UDFCloseResidual()

VOID
UDFCleanupVCB(IN PVCB Vcb)
{
    // Teardown bitmap cache stream (per-page mode) or free NonPagedPool buffer (legacy)
    UDFUnpinBitmapPage(Vcb);
    UDFDeleteBitmapStream(Vcb);

    // The final delete and verify-probe owners both contain exceptions.
    // Do not swallow partial cleanup and then free live synchronization.
    UDFAbandonCachedAllocations(Vcb);
    UDFReleaseDeletePrefreeRecords(Vcb);
    UDFReleaseDlocList(Vcb);

    MyFreeMemoryAndPointer(Vcb->Partitions);
    MyFreeMemoryAndPointer(Vcb->LVid);
    MyFreeMemoryAndPointer(Vcb->Vat);
    MyFreeMemoryAndPointer(Vcb->SparingTable);

    if (Vcb->FSBM_Bitmap)
    {
        DbgFreePool(Vcb->FSBM_Bitmap);
        Vcb->FSBM_Bitmap = NULL;
    }

    if (Vcb->BSBM_Bitmap)
    {
        DbgFreePool(Vcb->BSBM_Bitmap);
        Vcb->BSBM_Bitmap = NULL;
    }
#ifdef UDF_TRACK_ONDISK_ALLOCATION_OWNERS
    if (Vcb->FSBM_Bitmap_owners)
    {
        DbgFreePool(Vcb->FSBM_Bitmap_owners);
        Vcb->FSBM_Bitmap_owners = NULL;
    }
#endif //UDF_TRACK_ONDISK_ALLOCATION_OWNERS
    if (Vcb->FSBM_OldBitmap)
    {
        DbgFreePool(Vcb->FSBM_OldBitmap);
        Vcb->FSBM_OldBitmap = NULL;
    }

    MyFreeMemoryAndPointer(Vcb->VolIdent.Buffer);

    if (Vcb->ZBuffer)
    {
        DbgFreePool(Vcb->ZBuffer);
        Vcb->ZBuffer = NULL;
    }

    if (Vcb->fZBuffer)
    {
        DbgFreePool(Vcb->fZBuffer);
        Vcb->fZBuffer = NULL;
    }

    MyFreeMemoryAndPointer(Vcb->TrackMap);

} // end UDFCleanupVCB()

/*

Routine Description:

    This routine walks through the list of Vcb's looking for any which may
    now be deleted.  They may have been left on the list because there were
    outstanding references.

Arguments:

Return Value:

    None

*/
VOID
UDFScanForDismountedVcb(IN PIRP_CONTEXT IrpContext)
{
    PVCB Vcb;
    PLIST_ENTRY Link;

    // Walk through all of the Vcb's attached to the global data.
    Link = UdfData.VcbQueue.Flink;

    while (Link != &(UdfData.VcbQueue))
    {

        Vcb = CONTAINING_RECORD(Link, struct VCB, VcbLinks);

        // Move to the next link now since the current Vcb may be deleted.
        Link = Link->Flink;

        // If dismount is already underway then check if this Vcb can
        // go away.
        if ((Vcb->VcbCondition == VcbDismountInProgress) || (Vcb->VcbCondition == VcbInvalid) ||
            ((Vcb->VcbCondition == VcbNotMounted) &&
             (Vcb->VcbReference <= Vcb->VcbResidualReference)))
        {

            UDFCheckForDismount(IrpContext, Vcb, FALSE);
        }
    }

    return;
} // end UDFScanForDismountedVcb()

/*
Routine Description:
    This routine determines if a volume is currently mounted.

Arguments:
    Irp - Supplies the Irp to process

Return Value:
    NTSTATUS - The return status for the operation

*/
NTSTATUS
UDFIsVolumeMounted(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PFCB Fcb;
    PCCB Ccb;
    PVCB Vcb;

    PAGED_CODE();

    UDFPrint(("UDFIsVolumeMounted\n"));

    // Decode the file object.

    if (UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb) == UnopenedFileObject || !Fcb)
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }
    Vcb = Fcb->Vcb;

    ASSERT_CCB(Ccb);
    ASSERT_FCB(Fcb);
    ASSERT_VCB(Vcb);

    // Disable PopUps, we want to return any error.
    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_DISABLE_POPUPS);
    UDFAcquireVcbShared(IrpContext, Vcb, FALSE);
    _SEH2_TRY
    {
        UDFVerifyVcb(IrpContext, Vcb);
    }
    _SEH2_FINALLY
    {
        UDFReleaseVcb(IrpContext, Vcb);
    }
    _SEH2_END;

    UDFCompleteRequest(IrpContext, Irp, STATUS_SUCCESS);

    return STATUS_SUCCESS;
} // end UDFIsVolumeMounted()

/*
    This routine determines if pathname is valid path for UDF Filesystem
    We always succeed this request.

Arguments:
    Irp - Supplies the Irp to process

Return Value:
    NTSTATUS - The return status for the operation
*/
NTSTATUS
UDFIsPathnameValid(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    PAGED_CODE();

    UDFCompleteRequest(IrpContext, Irp, STATUS_SUCCESS);
    return STATUS_SUCCESS;
} // end UDFIsPathnameValid()

/*
    This routine performs the actual unlock volume operation.
    The volume must be held exclusive by the caller.

Arguments:
    Vcb - The volume being locked.
    FileObject - File corresponding to the handle locking the volume.  If this
        is not specified, a system lock is assumed.

Return Value:
    NTSTATUS - The return status for the operation
    Attempting to remove a system lock that did not exist is OK.
*/
NTSTATUS
UDFUnlockVolumeInternal(IN PVCB Vcb, IN PFILE_OBJECT FileObject OPTIONAL)
{
    KIRQL SavedIrql;
    NTSTATUS Status = STATUS_NOT_LOCKED;

    IoAcquireVpbSpinLock(&SavedIrql);

    if (Vcb->Vpb && FlagOn(Vcb->Vpb->Flags, VPB_LOCKED) && FileObject == Vcb->VolumeLockFileObject)
    {

        // This one locked it, unlock the volume
        ClearFlag(Vcb->Vpb->Flags, VPB_LOCKED | VPB_DIRECT_WRITES_ALLOWED);
        ClearFlag(Vcb->VcbState, VCB_STATE_LOCKED);
        Vcb->VolumeLockFileObject = NULL;

        Status = STATUS_SUCCESS;
    }

    IoReleaseVpbSpinLock(SavedIrql);

    return Status;
} // end UDFUnlockVolumeInternal()

/*
    This routine performs the lock volume operation.  It is responsible for
    either completing of enqueuing the input Irp.
Arguments:
    Irp - Supplies the Irp to process
Return Value:
    NTSTATUS - The return status for the operation
*/
NTSTATUS
UDFLockVolume(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    NTSTATUS Status;
    PVCB Vcb;
    PFCB Fcb;
    PCCB Ccb;

    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);

    PAGED_CODE();

    // Decode the file object, the only type of opens we accept are
    // user volume opens.

    if (UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb) != UserVolumeOpen)
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);

        return STATUS_INVALID_PARAMETER;
    }

    Vcb = Fcb->Vcb;

    ASSERT_CCB(Ccb);
    ASSERT_FCB(Fcb);
    ASSERT_VCB(Vcb);

    // Send our notification so that folks that like to hold handles on
    // volumes can get out of the way.

    FsRtlNotifyVolumeEvent(IrpSp->FileObject, FSRTL_VOLUME_LOCK);

    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

    UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);

    _SEH2_TRY
    {

        // Verify the Vcb.

        UDFVerifyVcb(IrpContext, Vcb);

        Status = UDFLockVolumeInternal(IrpContext, Vcb, IrpSp->FileObject);
    }
    _SEH2_FINALLY
    {

        // Release the Vcb.

        UDFReleaseVcb(IrpContext, Vcb);

        if (_SEH2_AbnormalTermination() || !NT_SUCCESS(Status))
        {

            FsRtlNotifyVolumeEvent(IrpSp->FileObject, FSRTL_VOLUME_LOCK_FAILED);
        }
    }
    _SEH2_END;

    // Complete the request if there haven't been any exceptions.

    UDFCompleteRequest(IrpContext, Irp, Status);
    return Status;
} // end UDFLockVolume()

NTSTATUS
UDFPurgeVolume(_In_ PIRP_CONTEXT IrpContext, _In_ PVCB Vcb)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PVOID RestartKey = NULL;
    PFCB NextFcb = NULL, ThisFcb = NULL;

    ASSERT_EXCLUSIVE_VCB(Vcb);
    UDFFspClose(Vcb);

    // FatPurgeReferencedFileObjects obtains the next node before purging
    // the current one. UDF pins both nodes because its identity table can
    // lose entries during recursive closes.
    _SEH2_TRY
    {
        while (TRUE)
        {
            UDFLockFcbTable(IrpContext, Vcb);
            UDFLockVcb(IrpContext, Vcb);
            NextFcb = UDFGetNextFcb(IrpContext, Vcb, &RestartKey);
            if (NextFcb)
                NextFcb->FcbReference += 1;
            UDFUnlockVcb(IrpContext, Vcb);
            UDFUnlockFcbTable(IrpContext, Vcb);

            if (ThisFcb)
            {
                BOOLEAN RemovedFcb = FALSE;
                // The enumeration hold remains until main is acquired.
                UDF_CHECK_PAGING_IO_RESOURCE(ThisFcb);
                UDFAcquireFcbExclusive(IrpContext, ThisFcb, FALSE);
                UDFLockVcb(IrpContext, Vcb);
                ThisFcb->FcbReference -= 1;
                UDFUnlockVcb(IrpContext, Vcb);
                _SEH2_TRY
                {
                    UDFTeardownStructures(IrpContext, ThisFcb, FALSE, &RemovedFcb);
                }
                _SEH2_FINALLY
                {
                    if (!RemovedFcb)
                        UDFReleaseFcb(IrpContext, ThisFcb);
                    // The reference was consumed, even on a raised teardown.
                    ThisFcb = NULL;
                }
                _SEH2_END;
            }

            if (!NextFcb)
                break;
            ThisFcb = NextFcb;
            NextFcb = NULL;

            // FastFAT flushes image sections before purging data sections.
            // Keep the first failure but still visit all remaining streams.
            if (ThisFcb->FcbNonpaged->SegmentObject.ImageSectionObject &&
                !MmFlushImageSection(&ThisFcb->FcbNonpaged->SegmentObject, MmFlushForWrite))
                Status = STATUS_UNABLE_TO_DELETE_SECTION;

            if (ThisFcb->FcbNonpaged->SegmentObject.DataSectionObject &&
                !CcPurgeCacheSection(&ThisFcb->FcbNonpaged->SegmentObject, NULL, 0, FALSE))
                Status = STATUS_UNABLE_TO_DELETE_SECTION;
        }
    }
    _SEH2_FINALLY
    {
        // FatForceCacheMiss-style unwind. These references were never
        // consumed by teardown if a purge or resource acquisition raised.
        if (ThisFcb || NextFcb)
        {
            UDFLockVcb(IrpContext, Vcb);
            if (ThisFcb)
                ThisFcb->FcbReference -= 1;
            if (NextFcb)
                NextFcb->FcbReference -= 1;
            UDFUnlockVcb(IrpContext, Vcb);
        }
    }
    _SEH2_END;

    return Status;
}

_Requires_lock_held_(_Global_critical_region_) _Requires_lock_held_(Vcb->VcbResource) NTSTATUS
    UDFLockVolumeInternal(_In_ PIRP_CONTEXT IrpContext,
                          _Inout_ PVCB Vcb,
                          _In_opt_ PFILE_OBJECT FileObject)

/*++

Routine Description:

    This routine performs the actual lock volume operation.  It will be called
    by anyone wishing to try to protect the volume for a long duration.  PNP
    operations are such a user.

    The volume must be held exclusive by the caller.

Arguments:

    Vcb - The volume being locked.

    FileObject - File corresponding to the handle locking the volume.  If this
        is not specified, a system lock is assumed.

Return Value:

    NTSTATUS - The return status for the operation

--*/

{
    NTSTATUS Status;
    KIRQL SavedIrql;
    NTSTATUS FinalStatus = (FileObject ? STATUS_ACCESS_DENIED : STATUS_DEVICE_BUSY);
    ULONG RemainingUserReferences = (FileObject ? 1 : 0);

    ASSERT_EXCLUSIVE_VCB(Vcb);

    // FastFAT rejects outstanding handles before costly flush/purge.
    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    if (!Vcb->Vpb || Vcb->VcbCondition != VcbMounted ||
        FlagOn(Vcb->VcbState, VCB_STATE_LOCKED) ||
        Vcb->VcbCleanup != RemainingUserReferences)
        return FinalStatus;

    //
    //  The cleanup count for the volume only reflects the fileobject that
    //  will lock the volume.  Otherwise, we must fail the request.
    //
    //  Since the only cleanup is for the provided fileobject, we will try
    //  to get rid of all of the other user references.  If there is only one
    //  remaining after the purge then we can allow the volume to be locked.
    //

    Status = UDFFlushVolume(IrpContext, Vcb, 0);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    Status = UDFPurgeVolume(IrpContext, Vcb);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    //
    //  Now back out of our synchronization and wait for the lazy writer
    //  to finish off any lazy closes that could have been outstanding.
    //
    //  Since we purged, we know that the lazy writer will issue all
    //  possible lazy closes in the next tick - if we hadn't, an otherwise
    //  unopened file with a large amount of dirty data could have hung
    //  around for a while as the data trickled out to the disk.
    //
    //  This is even more important now since we send notification to
    //  alert other folks that this style of check is about to happen so
    //  that they can close their handles.  We don't want to enter a fast
    //  race with the lazy writer tearing down his references to the file.
    //

    UDFReleaseVcb(IrpContext, Vcb);

    _SEH2_TRY
    {
        Status = CcWaitForCurrentLazyWriterActivity();
    }
    _SEH2_FINALLY
    {
        // Keep the caller's VCB ownership contract on abnormal unwind too.
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
        UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {

        return Status;
    }

    if (!Vcb->Vpb || Vcb->VcbCondition != VcbMounted ||
        FlagOn(Vcb->VcbState, VCB_STATE_LOCKED) ||
        Vcb->VcbCleanup != RemainingUserReferences)
        return FinalStatus;

    UDFFspClose(Vcb);

    /* Purge and delayed closes can write metadata after the first full
     * flush. A successful volume lock must leave their LVID generation
     * closed and durable as well. */
    if (Vcb->Modified)
    {
        if (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY)
            return STATUS_IO_DEVICE_ERROR;
        Status = UDFFlushVolume(IrpContext, Vcb, 0);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    //
    //  If the volume is already explicitly locked then fail.  We use the
    //  Vpb locked flag as an 'explicit lock' flag in the same way as Fat.
    //

    IoAcquireVpbSpinLock(&SavedIrql);

    if (Vcb->Vpb && Vcb->VcbCondition == VcbMounted &&
        !FlagOn(Vcb->VcbState, VCB_STATE_LOCKED) &&
        !FlagOn(Vcb->Vpb->Flags, VPB_LOCKED) &&
        (Vcb->VcbCleanup == RemainingUserReferences) &&
        (Vcb->VcbUserReference == Vcb->VcbResidualUserReference + RemainingUserReferences))
    {

        SetFlag(Vcb->VcbState, VCB_STATE_LOCKED);
        SetFlag(Vcb->Vpb->Flags, VPB_LOCKED);
        Vcb->VolumeLockFileObject = FileObject;
        FinalStatus = STATUS_SUCCESS;
    }

    IoReleaseVpbSpinLock(SavedIrql);

    return FinalStatus;
}

/*
    This routine performs the unlock volume operation.  It is responsible for
    either completing of enqueuing the input Irp.
Arguments:
    Irp - Supplies the Irp to process
Return Value:
    NTSTATUS - The return status for the operation
*/
NTSTATUS
UDFUnlockVolume(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    NTSTATUS Status;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PVCB Vcb;
    PFCB Fcb;
    PCCB Ccb;

    PAGED_CODE();

    // Decode the file object, the only type of opens we accept are
    // user volume opens.

    if (UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb) != UserVolumeOpen)
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    Vcb = Fcb->Vcb;

    ASSERT_CCB(Ccb);
    ASSERT_FCB(Fcb);
    ASSERT_VCB(Vcb);

    // Acquire the volume resource exclusive
    UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);

    _SEH2_TRY
    {
        // Unlock does not require a valid mounted VCB.
        Status = UDFUnlockVolumeInternal(Vcb, IrpSp->FileObject);

        /* The lock's volume flush turned copy-on-write off; the volume is in
         * normal use again. */
        if (NT_SUCCESS(Status) && !Vcb->Cow && Vcb->VcbCondition == VcbMounted &&
            !FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD))
            (VOID) UDFCowStart(IrpContext, Vcb);
    }
    _SEH2_FINALLY
    {
        UDFReleaseVcb(IrpContext, Vcb);
    }
    _SEH2_END;

    // Send notification that the volume is avaliable.
    if (NT_SUCCESS(Status))
    {

        FsRtlNotifyVolumeEvent(IrpSp->FileObject, FSRTL_VOLUME_UNLOCK);
    }

    //  Complete the request if there haven't been any exceptions.

    UDFCompleteRequest(IrpContext, Irp, Status);

    return Status;
} // end UDFUnlockVolume()

/*
    This routine performs the dismount volume operation.  It is responsible for
    either completing of enqueuing the input Irp.  We only dismount a volume which
    has been locked.  The intent here is that someone has locked the volume (they are the
    only remaining handle).  We set the verify bit here and the user will close his handle.
    We will dismount a volume with no user's handles in the verify path.
Arguments:
    Irp - Supplies the Irp to process
Return Value:
    NTSTATUS - The return status for the operation
*/
NTSTATUS
UDFDismountVolume(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    NTSTATUS Status = STATUS_UNSUCCESSFUL;
    BOOLEAN VcbHeld = FALSE;
    KIRQL SavedIrql;

    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PVCB Vcb;
    PFCB Fcb;
    PCCB Ccb;

    // Decode the file object, the only type of opens we accept are
    // user volume opens.

    if (UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb) != UserVolumeOpen)
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    Vcb = Fcb->Vcb;

    ASSERT_CCB(Ccb);
    ASSERT_FCB(Fcb);
    ASSERT_VCB(Vcb);

    // FatDismountVolume avoids a spurious dismount notification for an
    // already invalid volume; repeat the check under synchronization.
    if (Vcb->VcbCondition != VcbMounted)
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_VOLUME_DISMOUNTED);
        return STATUS_VOLUME_DISMOUNTED;
    }

    // Send dismount notification.

    FsRtlNotifyVolumeEvent(IrpSp->FileObject, FSRTL_VOLUME_DISMOUNT);

    // Make this request waitable.

    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT | IRP_CONTEXT_FLAG_ALLOW_MEDIA_EJECT);

    // Acquire exclusive access to the Vcb,  and take the global resource to
    // sync. against mounts,  verifies etc.

    UDFAcquireUdfData(IrpContext);
    _SEH2_TRY
    {
        UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
        VcbHeld = TRUE;

        if (Vcb->VcbCondition != VcbMounted || !Vcb->Vpb)
            try_return(Status = STATUS_VOLUME_DISMOUNTED);

        Status = UDFFlushVolume(IrpContext, Vcb, 0);
        if (!NT_SUCCESS(Status))
            try_return(Status);

        UDFLockVcb(IrpContext, Vcb);
        UDFUpdateVcbCondition(Vcb, VcbInvalid);
        SetFlag(Vcb->VcbState, VCB_STATE_DISMOUNT_IN_PROGRESS);
        UDFUnlockVcb(IrpContext, Vcb);

        // As in FatDismountVolume, defer physical teardown until close.
        SetFlag(Ccb->Flags, CCB_FLAG_DISMOUNT_ON_CLOSE);

        IoAcquireVpbSpinLock(&SavedIrql);
        SetFlag(Vcb->Vpb->Flags, VPB_DIRECT_WRITES_ALLOWED);
        IoReleaseVpbSpinLock(SavedIrql);
        Status = STATUS_SUCCESS;

    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        BOOLEAN Failed = _SEH2_AbnormalTermination() ||
                         (!NT_SUCCESS(Status) && Status != STATUS_VOLUME_DISMOUNTED);
#if (NTDDI_VERSION >= NTDDI_WIN8)
        FsRtlDismountComplete(Vcb->TargetDeviceObject,
                             Failed && NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status);
#endif
        if (VcbHeld)
            UDFReleaseVcb(IrpContext, Vcb);
        UDFReleaseUdfData(IrpContext);

        if (Failed)
            FsRtlNotifyVolumeEvent(IrpSp->FileObject, FSRTL_VOLUME_DISMOUNT_FAILED);
    }
    _SEH2_END;

    UDFCompleteRequest(IrpContext, Irp, Status);
    return Status;
} // end UDFDismountVolume()

/*

    This routine returns the volume allocation bitmap.

        Input = the STARTING_LCN_INPUT_BUFFER data structure is passed in
            through the input buffer.
        Output = the VOLUME_BITMAP_BUFFER data structure is returned through
            the output buffer.

    We return as much as the user buffer allows starting the specified input
    LCN (trucated to a byte).  If there is no input buffer, we start at zero.

Arguments:

    Irp - Supplies the Irp being processed.

Return Value:

    NTSTATUS - The return status for the operation.

 */
/* FatGetVolumeBitmap returns the requested portion relative to an
 * aligned starting LCN. UDF's free-space bits have opposite polarity to
 * VOLUME_BITMAP_BUFFER (one means allocated in the FSCTL result). Use byte
 * stores: the caller's output length need not be a multiple of ULONG. */
static VOID
UDFCopyVolumeBitmap(PVCB Vcb, ULONG StartingCluster, ULONG BitCount, PUCHAR Buffer)
{
    // FastFAT copies bitmap windows by byte. UDF stores one for free,
    // so invert each byte and clear unused bits in the last byte.
    while (BitCount)
    {
        PUCHAR Source;
        ULONG RunBits = BitCount;
        ULONG Bytes, i;

        if (Vcb->BitmapFcb)
        {
            ULONG Offset;
            UDFPinBitmapPage(Vcb, StartingCluster);
            if (!Vcb->BitmapRtl.Buffer || StartingCluster < Vcb->BitmapPageStartLbn)
                ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
            Offset = StartingCluster - Vcb->BitmapPageStartLbn;
            if (Offset >= Vcb->BitmapPageBitCount || (Offset & 7))
                ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
            RunBits = min(RunBits, Vcb->BitmapPageBitCount - Offset);
            Source = (PUCHAR)Vcb->BitmapRtl.Buffer + Offset / 8;
        }
        else
        {
            Source = (PUCHAR)Vcb->FSBM_Bitmap + StartingCluster / 8;
        }

        // Only the last run may end with a partial byte.
        if (RunBits < BitCount && (RunBits & 7))
            ExRaiseStatus(STATUS_FILE_CORRUPT_ERROR);
        Bytes = RunBits / 8 + (RunBits % 8 != 0);
        for (i = 0; i < Bytes; i++)
            Buffer[i] = (UCHAR)~Source[i];
        if (RunBits & 7)
            Buffer[Bytes - 1] &= (UCHAR)((1u << (RunBits & 7)) - 1);

        StartingCluster += RunBits;
        Buffer += Bytes;
        BitCount -= RunBits;
    }
}

/* FastFAT snapshots the METHOD_NEITHER input before using the output.
 * UDF verification can post either query: keep that snapshot in the IRP
 * context so a worker never probes the original process's address. Both
 * STARTING_LCN_INPUT_BUFFER and STARTING_VCN_INPUT_BUFFER contain one
 * LARGE_INTEGER at offset zero. */
NTSTATUS
UDFCaptureFsctlStart(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PVOID Input = IrpSp->Parameters.FileSystemControl.Type3InputBuffer;
    NTSTATUS Status = STATUS_SUCCESS;

    if (IrpContext->FsctlStartCaptured)
        return STATUS_SUCCESS;
    if (IrpSp->Parameters.FileSystemControl.InputBufferLength < sizeof(LARGE_INTEGER))
        return STATUS_BUFFER_TOO_SMALL;
    if (!Input || FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_IN_FSP))
        return STATUS_INVALID_USER_BUFFER;

    _SEH2_TRY
    {
        if (Irp->RequestorMode != KernelMode)
            ProbeForRead(Input, sizeof(LARGE_INTEGER), sizeof(UCHAR));
        RtlCopyMemory(&IrpContext->FsctlStartingCluster, Input, sizeof(LARGE_INTEGER));
        IrpContext->FsctlStartCaptured = TRUE;
    }
    _SEH2_EXCEPT(Irp->RequestorMode != KernelMode ? EXCEPTION_EXECUTE_HANDLER
                                                  : EXCEPTION_CONTINUE_SEARCH)
    {
        Status = _SEH2_GetExceptionCode();
        Status = FsRtlIsNtstatusExpected(Status) ? Status : STATUS_INVALID_USER_BUFFER;
    }
    _SEH2_END;
    return Status;
}

NTSTATUS
UDFGetVolumeBitmap(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PFCB Fcb;
    PCCB Ccb;
    PVCB Vcb;
    ULONG InputBufferLength, OutputBufferLength;
    ULONG TotalClusters, StartingCluster, DesiredClusters, BytesToCopy, BitCount;
    LARGE_INTEGER StartingLcn;
    PVOLUME_BITMAP_BUFFER OutputBuffer;
    BOOLEAN VcbAcquired = FALSE, BitmapAcquired = FALSE;

    // FastFAT processes these METHOD_NEITHER requests synchronously.
    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    Irp->IoStatus.Information = 0;

    if (UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb) != UserVolumeOpen || !Ccb)
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }
    Vcb = Fcb->Vcb;
    InputBufferLength = IrpSp->Parameters.FileSystemControl.InputBufferLength;
    OutputBufferLength = IrpSp->Parameters.FileSystemControl.OutputBufferLength;

    _SEH2_TRY
    {
        if (InputBufferLength < sizeof(STARTING_LCN_INPUT_BUFFER) ||
            OutputBufferLength < sizeof(VOLUME_BITMAP_BUFFER))
            try_return(Status = STATUS_BUFFER_TOO_SMALL);

        Status = UDFCaptureFsctlStart(IrpContext, Irp);
        if (!NT_SUCCESS(Status))
            try_return(Status);
        StartingLcn = IrpContext->FsctlStartingCluster;

        Status = UDFLockUserBuffer(IrpContext, OutputBufferLength, IoWriteAccess);
        if (!NT_SUCCESS(Status))
            try_return(Status);
        OutputBuffer = (PVOLUME_BITMAP_BUFFER)UDFMapUserBuffer(Irp);
        if (!OutputBuffer)
            try_return(Status = STATUS_INVALID_USER_BUFFER);

        // FatGetVolumeBitmap stabilizes the volume. UDF's cached bitmap
        // has shared mutable pin state, so also take its allocation resource.
        UDFAcquireVcbShared(IrpContext, Vcb, FALSE);
        VcbAcquired = TRUE;
        UDFVerifyFcbOperation(IrpContext, Fcb, Ccb);
        UDFAcquireResourceExclusive(&Vcb->BitMapResource1, TRUE);
        BitmapAcquired = TRUE;

        TotalClusters = Vcb->FSBM_BitCount;
        if (StartingLcn.HighPart || StartingLcn.LowPart >= TotalClusters)
            try_return(Status = STATUS_INVALID_PARAMETER);
        if (!Vcb->BitmapFcb && !Vcb->FSBM_Bitmap)
            try_return(Status = STATUS_FILE_CORRUPT_ERROR);

        StartingCluster = StartingLcn.LowPart & ~7u;
        DesiredClusters = TotalClusters - StartingCluster;
        OutputBufferLength -= FIELD_OFFSET(VOLUME_BITMAP_BUFFER, Buffer);

        // Avoid overflow in the round-up and in the final partial byte.
        BytesToCopy = DesiredClusters / 8 + (DesiredClusters % 8 != 0);
        Status = STATUS_SUCCESS;
        if (OutputBufferLength < BytesToCopy)
        {
            BytesToCopy = OutputBufferLength;
            Status = STATUS_BUFFER_OVERFLOW;
        }
        BitCount = (ULONG)min((ULONGLONG)DesiredClusters, (ULONGLONG)BytesToCopy * 8);

        OutputBuffer->StartingLcn.QuadPart = StartingCluster;
        OutputBuffer->BitmapSize.QuadPart = DesiredClusters;
        UDFCopyVolumeBitmap(Vcb, StartingCluster, BitCount, OutputBuffer->Buffer);
        Irp->IoStatus.Information = FIELD_OFFSET(VOLUME_BITMAP_BUFFER, Buffer) + BytesToCopy;

    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        if (BitmapAcquired)
        {
            UDFUnpinBitmapPage(Vcb);
            UDFReleaseResource(&Vcb->BitMapResource1);
        }
        if (VcbAcquired)
            UDFReleaseVcb(IrpContext, Vcb);
    }
    _SEH2_END;

    UDFCompleteRequest(IrpContext, Irp, Status);
    return Status;
} // end UDFGetVolumeBitmap()

NTSTATUS
UDFGetRetrievalPointers(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    NTSTATUS RC;

    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PUDF_FILE_INFO FileInfo;

    ULONG InputBufferLength;
    ULONG OutputBufferLength;

    PRETRIEVAL_POINTERS_BUFFER OutputBuffer;

    LARGE_INTEGER StartingVcn;
    int64 AllocationSize, Offset, Remaining;
    BOOLEAN FcbAcquired = FALSE, PagingAcquired = FALSE;

    PCCB Ccb;
    PFCB Fcb;
    PVCB Vcb;
    TYPE_OF_OPEN TypeOfOpen;

    PEXTENT_INFO ExtInfo;
    PEXTENT_MAP Mapping;
    ULONG MaxExtents, i, Lba, SectorOffset, Flags, Index;
    SIZE_T AvailLength;
    ULONG LBS;
    ULONG LBSh;

    UDFPrint(("UDFGetRetrievalPointers\n"));

    // Make this a synchronous IRP because we need access to the input buffer and
    // this Irp is marked METHOD_NEITHER.

    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

    TypeOfOpen = UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb);

    if ((TypeOfOpen != UserFileOpen) && (TypeOfOpen != UserDirectoryOpen))
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    Vcb = Fcb->Vcb;

    ASSERT_CCB(Ccb);
    ASSERT_FCB(Fcb);
    ASSERT_VCB(Vcb);

    if (!Ccb)
    {

        UDFPrintErr(("  !Ccb\n"));
        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    //  Get the input and output buffer lengths and pointers.
    //  Initialize some variables.
    InputBufferLength = IrpSp->Parameters.FileSystemControl.InputBufferLength;
    OutputBufferLength = IrpSp->Parameters.FileSystemControl.OutputBufferLength;

    _SEH2_TRY
    {

        Irp->IoStatus.Information = 0;
        //  Check for a minimum length on the input and ouput buffers.
        if ((InputBufferLength < sizeof(STARTING_VCN_INPUT_BUFFER)) ||
            (OutputBufferLength < sizeof(RETRIEVAL_POINTERS_BUFFER)))
        {

            try_return(RC = STATUS_BUFFER_TOO_SMALL);
        }

        RC = UDFCaptureFsctlStart(IrpContext, Irp);
        if (!NT_SUCCESS(RC))
            try_return(RC);
        StartingVcn = IrpContext->FsctlStartingCluster;

        RC = UDFLockUserBuffer(IrpContext, OutputBufferLength, IoWriteAccess);
        if (!NT_SUCCESS(RC))
            try_return(RC);
        OutputBuffer = (PRETRIEVAL_POINTERS_BUFFER)UDFMapUserBuffer(Irp);
        if (!OutputBuffer)
            try_return(RC = STATUS_INVALID_USER_BUFFER);

        // FatGetRetrievalPointers verifies the FCB under resource ownership.
        // UDF's extent mapping can also be replaced by paging writes.
        UDFAcquireFcbShared(IrpContext, Fcb, FALSE);
        FcbAcquired = TRUE;
        UDFVerifyFcbOperation(IrpContext, Fcb, Ccb);
        UDFAcquireResourceShared(Fcb->Header.PagingIoResource, TRUE);
        PagingAcquired = TRUE;

        FileInfo = Fcb->FileInfo;

        if (!FileInfo || !FileInfo->Dloc)
        {
            try_return(RC = STATUS_OBJECT_NAME_NOT_FOUND);
        }

        AllocationSize = UDFGetFileAllocationSize(Vcb, FileInfo);

        LBS = Vcb->SectorSize;
        LBSh = Vcb->SectorShift;

        if (LBSh >= 32 || !LBS || LBS != (1UL << LBSh))
            try_return(RC = STATUS_FILE_CORRUPT_ERROR);
        if (StartingVcn.QuadPart < 0 || AllocationSize < 0 ||
            StartingVcn.QuadPart >= (AllocationSize >> LBSh))
        {

            try_return(RC = STATUS_END_OF_FILE);
        }

        // Like FatGetRetrievalPointers, fill the bounded output array
        // directly from the existing mapping. Do not allocate a temporary
        // extent array sized by the caller's output buffer.
        ExtInfo = &FileInfo->Dloc->DataLoc;
        Mapping = ExtInfo->Mapping;
        Offset = StartingVcn.QuadPart << LBSh;
        if (!Mapping)
            try_return(RC = STATUS_INVALID_PARAMETER);
        if (Offset >= ExtInfo->Length)
            try_return(RC = STATUS_END_OF_FILE);
        if (!(Mapping->extLength & UDF_EXTENT_LENGTH_MASK) ||
            Offset > MAXLONGLONG - ExtInfo->Offset)
            try_return(RC = STATUS_FILE_CORRUPT_ERROR);
        Remaining = ExtInfo->Length - Offset;
        Offset += ExtInfo->Offset;
        if ((ULONGLONG)(Offset >> LBSh) > MAXULONG)
            try_return(RC = STATUS_FILE_CORRUPT_ERROR);

        MaxExtents = (OutputBufferLength - FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, Extents[0])) /
                     (sizeof(LARGE_INTEGER) * 2);
        Lba = UDFExtentOffsetToLba(Vcb, Mapping, Offset, &SectorOffset,
                                   &AvailLength, &Flags, &Index);
        if (Lba == LBA_OUT_OF_EXTENT)
            try_return(RC = STATUS_END_OF_FILE);
        Mapping += Index;

        OutputBuffer->StartingVcn = StartingVcn;
        for (i = 0; i < MaxExtents; i++)
        {
            LONGLONG Bytes, Clusters;

            if (!AvailLength || AvailLength > (Mapping->extLength & UDF_EXTENT_LENGTH_MASK))
                try_return(RC = STATUS_FILE_CORRUPT_ERROR);
            Bytes = min((LONGLONG)AvailLength, Remaining);
            Clusters = (Bytes + LBS - 1) >> LBSh;
            if (StartingVcn.QuadPart > MAXLONGLONG - Clusters)
                try_return(RC = STATUS_FILE_CORRUPT_ERROR);

            // Preserve UDFS's existing unrecorded-allocation indicator in
            // the high 32 bits. Use the actual extent flag, rather than
            // interpreting the high bit of a valid 32-bit physical LBA.
            if (Flags == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                OutputBuffer->Extents[i].Lcn.QuadPart = -1;
            else if (Flags == EXTENT_NOT_RECORDED_ALLOCATED)
            {
                OutputBuffer->Extents[i].Lcn.LowPart = Lba;
                OutputBuffer->Extents[i].Lcn.HighPart = 0x80000000;
            }
            else if (Flags == EXTENT_RECORDED_ALLOCATED)
                OutputBuffer->Extents[i].Lcn.QuadPart = Lba;
            else
                try_return(RC = STATUS_FILE_CORRUPT_ERROR);

            StartingVcn.QuadPart += Clusters;
            OutputBuffer->Extents[i].NextVcn = StartingVcn;
            Remaining -= Bytes;
            if (!Remaining || i + 1 == MaxExtents)
            {
                ++i;
                break;
            }

            // The UDF extent walker already provides sequential traversal.
            // Check the terminator before asking for the next fragment.
            ++Mapping;
            if (!(Mapping->extLength & UDF_EXTENT_LENGTH_MASK))
                try_return(RC = STATUS_FILE_CORRUPT_ERROR);
            Lba = UDFNextExtentToLba(Vcb, Mapping, &AvailLength, &Flags, &Index);
            if (Lba == LBA_OUT_OF_EXTENT)
                try_return(RC = STATUS_FILE_CORRUPT_ERROR);
        }

        OutputBuffer->ExtentCount = i;
        Irp->IoStatus.Information =
            FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, Extents[0]) + i * sizeof(LARGE_INTEGER) * 2;
        RC = Remaining ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;

    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {

        if (PagingAcquired)
            UDFReleasePagingIo(IrpContext, Fcb);
        if (FcbAcquired)
            UDFReleaseFcb(IrpContext, Fcb);
    }
    _SEH2_END;

    UDFCompleteRequest(IrpContext, Irp, RC);

    return RC;
} // end UDFGetRetrievalPointers()

NTSTATUS
UDFIsVolumeDirty(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    PULONG VolumeState;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PCCB Ccb;
    PFCB Fcb;
    PVCB Vcb;

    PAGED_CODE();
    Irp->IoStatus.Information = 0;

    // Get a pointer to the output buffer.

    if (Irp->AssociatedIrp.SystemBuffer != NULL)
    {

        VolumeState = (PULONG)Irp->AssociatedIrp.SystemBuffer;
    }
    else if (Irp->MdlAddress != NULL)
    {
        VolumeState = (PULONG)MmGetSystemAddressForMdlSafe(Irp->MdlAddress, LowPagePriority);
        if (VolumeState == NULL)
        {
            UDFCompleteRequest(IrpContext, Irp, STATUS_INSUFFICIENT_RESOURCES);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        if (MmGetMdlByteCount(Irp->MdlAddress) < sizeof(ULONG))
        {
            UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
            return STATUS_INVALID_PARAMETER;
        }
    }
    else
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_USER_BUFFER);
        return STATUS_INVALID_USER_BUFFER;
    }

    // Make sure the output buffer is large enough and then initialize
    // the answer to be that the volume isn't dirty.

    if (IrpSp->Parameters.FileSystemControl.OutputBufferLength < sizeof(ULONG))
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    *VolumeState = 0;

    if (UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb) != UserVolumeOpen)
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);

        return STATUS_INVALID_PARAMETER;
    }

    Vcb = Fcb->Vcb;

    ASSERT_CCB(Ccb);
    ASSERT_FCB(Fcb);
    ASSERT_VCB(Vcb);

    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_DISABLE_POPUPS);
    UDFAcquireVcbShared(IrpContext, Vcb, FALSE);
    NTSTATUS Status = STATUS_SUCCESS;
    _SEH2_TRY
    {
        if (Vcb->VcbCondition != VcbMounted || !Vcb->Vpb)
            Status = STATUS_VOLUME_DISMOUNTED;
        else
        {
            UDFVerifyVcb(IrpContext, Vcb);
            // Keep UDF LVID semantics instead of FAT's dirty bits.
            if (Vcb->origIntegrityType == INTEGRITY_TYPE_OPEN)
                SetFlag(*VolumeState, VOLUME_IS_DIRTY);
            Irp->IoStatus.Information = sizeof(ULONG);
        }
    }
    _SEH2_FINALLY
    {
        UDFReleaseVcb(IrpContext, Vcb);
    }
    _SEH2_END;

    UDFCompleteRequest(IrpContext, Irp, Status);
    return Status;

} // end UDFIsVolumeDirty()

NTSTATUS
UDFAllowExtendedDasdIo(_In_ PIRP_CONTEXT IrpContext, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PFCB Fcb;
    PCCB Ccb;

    // Extract and decode the file object and check for type of open.

    if (UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb) != UserVolumeOpen)
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    SetFlag(Ccb->Flags, CCB_FLAG_ALLOW_EXTENDED_DASD_IO);

    UDFCompleteRequest(IrpContext, Irp, STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

/* FatInvalidateVolumes detaches the current VPB while holding the
 * exclusive VCB and the VPB spinlock. Keep UDF's state mutex and its
 * existing invalid-volume close/eject processing. */
static NTSTATUS
UDFInvalidateVcb(PIRP_CONTEXT IrpContext, PVCB Vcb, PDEVICE_OBJECT DeviceToMarkBad)
{
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL SavedIrql;

    ASSERT_EXCLUSIVE_VCB(Vcb);
    UDFLockVcb(IrpContext, Vcb);
    IoAcquireVpbSpinLock(&SavedIrql);
    if (DeviceToMarkBad->Vpb == Vcb->Vpb)
    {
        PVPB NewVpb = Vcb->SwapVpb;
        if (NewVpb && FlagOn(Vcb->Vpb->Flags, VPB_MOUNTED))
        {
            RtlZeroMemory(NewVpb, sizeof(VPB));
            NewVpb->Type = IO_TYPE_VPB;
            NewVpb->Size = sizeof(VPB);
            NewVpb->RealDevice = DeviceToMarkBad;
            NewVpb->Flags = FlagOn(Vcb->Vpb->Flags, VPB_REMOVE_PENDING);
            DeviceToMarkBad->Vpb = NewVpb;
            Vcb->SwapVpb = NULL;
        }
        else
        {
            Status = STATUS_INVALID_DEVICE_STATE;
        }
    }
    if (NT_SUCCESS(Status))
    {
        SetFlag(Vcb->VcbState, VCB_STATE_VPB_NOT_ON_DEVICE);
        if (Vcb->VcbCondition != VcbDismountInProgress)
            UDFUpdateVcbCondition(Vcb, VcbInvalid);
    }
    IoReleaseVpbSpinLock(SavedIrql);
    UDFUnlockVcb(IrpContext, Vcb);
    return Status;
}

NTSTATUS
UDFInvalidateVolumes(_In_ PIRP_CONTEXT IrpContext, _In_ PIRP Irp)
{
    NTSTATUS Status;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    LUID TcbPrivilege = {SE_TCB_PRIVILEGE, 0};
    HANDLE Handle;
    PVCB Vcb;
    PLIST_ENTRY Links;
    PFILE_OBJECT FileToMarkBad;
    PDEVICE_OBJECT DeviceToMarkBad;
    BOOLEAN GlobalHeld = FALSE;

    PAGED_CODE();
    Irp->IoStatus.Information = 0;

    if (!SeSinglePrivilegeCheck(TcbPrivilege, Irp->RequestorMode))
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_PRIVILEGE_NOT_HELD);
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    // The input is METHOD_BUFFERED; validate the native/WOW64 size.
    if (!Irp->AssociatedIrp.SystemBuffer)
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }
#ifdef _WIN64
    if (IoIs32bitProcess(Irp))
    {
        if (IrpSp->Parameters.FileSystemControl.InputBufferLength != sizeof(UINT32))
        {
            UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
            return STATUS_INVALID_PARAMETER;
        }
        Handle = LongToHandle(*(UINT32 *)Irp->AssociatedIrp.SystemBuffer);
    }
    else
#endif
    {
        if (IrpSp->Parameters.FileSystemControl.InputBufferLength != sizeof(HANDLE))
        {
            UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
            return STATUS_INVALID_PARAMETER;
        }
        Handle = *(HANDLE *)Irp->AssociatedIrp.SystemBuffer;
    }

    // Unlike the older donor, do not interpret a user handle as a kernel handle.
    Status = ObReferenceObjectByHandle(Handle, 0, *IoFileObjectType,
                                       Irp->RequestorMode, (PVOID *)&FileToMarkBad, NULL);
    if (!NT_SUCCESS(Status))
    {
        UDFCompleteRequest(IrpContext, Irp, Status);
        return Status;
    }

    // Keep the referenced file object (and hence its device) alive until
    // the walk is finished. Release it outside filesystem resources.
    DeviceToMarkBad = FileToMarkBad->DeviceObject;
    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_FORCE_POST);

    _SEH2_TRY
    {
        UDFAcquireUdfData(IrpContext);
        GlobalHeld = TRUE;
        Links = UdfData.VcbQueue.Flink;
        while (Links != &UdfData.VcbQueue)
        {
            NTSTATUS VolumeStatus;
            Vcb = CONTAINING_RECORD(Links, struct VCB, VcbLinks);
            Links = Links->Flink;
            if (!Vcb->Vpb || Vcb->Vpb->RealDevice != DeviceToMarkBad)
                continue;

            // FastFAT acquires the VCB before modifying its VPB or condition.
            UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
            _SEH2_TRY
            {
                VolumeStatus = UDFInvalidateVcb(IrpContext, Vcb, DeviceToMarkBad);
                if (NT_SUCCESS(VolumeStatus))
                {
                    // UDF's flush skips disk writes on invalid volumes, but
                    // drains delayed closes. Retain the existing UDF policy.
                    VolumeStatus = UDFFlushVolume(IrpContext, Vcb, 0);
                    {
                        NTSTATUS EjectStatus = UDFToggleMediaEjectDisable(Vcb, FALSE);
                        if (NT_SUCCESS(VolumeStatus))
                            VolumeStatus = EjectStatus;
                    }
                }
                if (NT_SUCCESS(Status) && !NT_SUCCESS(VolumeStatus))
                    Status = VolumeStatus;
            }
            _SEH2_FINALLY
            {
                UDFReleaseVcb(IrpContext, Vcb);
            }
            _SEH2_END;
        }
        UDFScanForDismountedVcb(IrpContext);
    }
    _SEH2_FINALLY
    {
        if (GlobalHeld)
            UDFReleaseUdfData(IrpContext);
        ObDereferenceObject(FileToMarkBad);
    }
    _SEH2_END;

    UDFCompleteRequest(IrpContext, Irp, Status);
    return Status;
} // end UDFInvalidateVolumes()
