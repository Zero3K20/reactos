////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*

 Module Name: VerfySup.cpp

 Abstract:

    This module implements the UDF verification routines.

 Environment:

    Kernel mode only

*/

#include "udffs.h"

// define the file specific bug-check id
#define UDF_BUG_CHECK_ID UDF_FILE_VERIFY_FS_CONTROL

BOOLEAN
UDFMarkDevForVerifyIfVcbMounted(IN PVCB Vcb)

/*++

Routine Description:

    This routine checks to see if the specified Vcb is currently mounted on
    the device or not.  If it is,  it sets the verify flag on the device, if
    not then the state is noted in the Vcb.

Arguments:

    Vcb - This is the volume to check.

Return Value:

    TRUE if the device has been marked for verify here,  FALSE otherwise.

--*/
{
    BOOLEAN Marked = FALSE;
    KIRQL SavedIrql;

    IoAcquireVpbSpinLock(&SavedIrql);

#pragma prefast(suppress : 28175,                                                                  \
                "this is a filesystem driver, touching the size member is allowed")
    if (Vcb->Vpb == Vcb->Vpb->RealDevice->Vpb)
    {

        SetFlag(Vcb->Vpb->RealDevice->Flags, DO_VERIFY_VOLUME);
        Marked = TRUE;
    }
    else
    {

        //  Flag this to avoid the VPB spinlock in future passes.

        SetFlag(Vcb->VcbState, VCB_STATE_VPB_NOT_ON_DEVICE);
    }

    IoReleaseVpbSpinLock(SavedIrql);

    return Marked;
}

/*
Routine Description:
    This routine checks that the current Vcb is valid and currently mounted
    on the device.  It will raise on an error condition.
    We check whether the volume needs verification and the current state
    of the Vcb.
Arguments:

    Vcb - This is the volume to verify.
*/

VOID
UDFVerifyVcb(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
    NTSTATUS Status = STATUS_SUCCESS;
    IO_STATUS_BLOCK Iosb;
    ULONG MediaChangeCount = 0;
    BOOLEAN ForceVerify = FALSE;
    BOOLEAN DevMarkedForVerify;

    ASSERT(ExIsResourceAcquiredExclusiveLite(&Vcb->VcbResource) ||
           ExIsResourceAcquiredSharedLite(&Vcb->VcbResource));

    // Fail immediately if the volume is in the progress of being dismounted
    // or has been marked invalid.

    if ((Vcb->VcbCondition == VcbInvalid) || ((Vcb->VcbCondition == VcbDismountInProgress) &&
                                              (IrpContext->MajorFunction != IRP_MJ_CREATE)))
    {

        if (FlagOn(Vcb->VcbState, VCB_STATE_DISMOUNT_IN_PROGRESS))
        {

            UDFRaiseStatus(IrpContext, STATUS_VOLUME_DISMOUNTED);
        }

        UDFRaiseStatus(IrpContext, STATUS_FILE_INVALID);
    }

    // A detached VCB has no VPB to verify. Fail before touching the device.
    if (!Vcb->Vpb || !Vcb->Vpb->RealDevice)
        UDFRaiseStatus(IrpContext, STATUS_VOLUME_DISMOUNTED);

    //  Capture the real device verify state.

    DevMarkedForVerify = UDFRealDevNeedsVerify(Vcb->Vpb->RealDevice);

    if (FlagOn(Vcb->VcbState, VCB_STATE_REMOVABLE_MEDIA) && !DevMarkedForVerify)
    {

        //  If the media is removable and the verify volume flag in the
        //  device object is not set then we want to ping the device
        //  to see if it needs to be verified.

        if (Vcb->VcbCondition != VcbMountInProgress)
        {

            Status = UDFPerformDevIoCtrl((Vcb->Vpb->RealDevice->DeviceType == FILE_DEVICE_CD_ROM
                                              ? IOCTL_CDROM_CHECK_VERIFY
                                              : IOCTL_DISK_CHECK_VERIFY),
                                         Vcb->TargetDeviceObject,
                                         NULL,
                                         0,
                                         &MediaChangeCount,
                                         sizeof(ULONG),
                                         FALSE,
                                         &Iosb);

            if (Iosb.Information != sizeof(ULONG))
            {

                //  Be safe about the count in case the driver didn't fill it in

                MediaChangeCount = 0;
            }

            // There are four cases when we want to do a verify.  These are the
            // first three.
            //
            // 1. We are mounted,  and the device has become empty
            // 2. The device has returned verify required (=> DO_VERIFY_VOL flag is
            //    set, but could be due to hardware condition)
            // 3. Media change count doesn't match the one in the Vcb

            if (((Vcb->VcbCondition == VcbMounted) && UDFIsRawDevice(Status)) ||
                (Status == STATUS_VERIFY_REQUIRED) ||
                (NT_SUCCESS(Status) && (Vcb->MediaChangeCount != MediaChangeCount)))
            {

                //  If we are currently the volume on the device then it is our
                //  responsibility to set the verify flag.  If we're not on the device,
                //  then we shouldn't touch the flag.

                if (!FlagOn(Vcb->VcbState, VCB_STATE_VPB_NOT_ON_DEVICE))
                {

                    DevMarkedForVerify = UDFMarkDevForVerifyIfVcbMounted(Vcb);
                }

                ForceVerify = TRUE;

                // NOTE that we no longer update the media change count here. We
                // do so only when we've actually completed a verify at a particular
                // change count value.
            }
        }

        // This is the 4th verify case.

        // We ALWAYS force CREATE requests on unmounted volumes through the
        // verify path.  These requests could have been in limbo between
        // IoCheckMountedVpb and us when a verify/mount took place and caused
        // a completely different fs/volume to be mounted.  In this case the
        // checks above may not have caught the condition,  since we may already
        // have verified (wrong volume) and decided that we have nothing to do.
        // We want the requests to be re routed to the currently mounted volume,
        // since they were directed at the 'drive',  not our volume.

        if (NT_SUCCESS(Status) && !ForceVerify && !DevMarkedForVerify &&
            (IrpContext->MajorFunction == IRP_MJ_CREATE))
        {

            PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(IrpContext->Irp);

            ForceVerify = (IrpSp->FileObject->RelatedFileObject == NULL) &&
                          ((Vcb->VcbCondition == VcbDismountInProgress) ||
                           (Vcb->VcbCondition == VcbNotMounted));

            //
            // Note that we don't touch the device verify flag here.  It required
            // it would have been caught and set by the first set of checks.
            //
        }
    }

    // Raise the verify / error if neccessary.

    if (ForceVerify || DevMarkedForVerify || !NT_SUCCESS(Status))
    {

        IoSetHardErrorOrVerifyDevice(IrpContext->Irp, Vcb->Vpb->RealDevice);

        if (ForceVerify || DevMarkedForVerify)
        {
            Status = STATUS_VERIFY_REQUIRED;
        }

        UDFRaiseStatus(IrpContext, Status);
    }

    // Based on the condition of the Vcb we'll either return to our
    // caller or raise an error condition

    switch (Vcb->VcbCondition)
    {

        case VcbNotMounted:

            IoSetHardErrorOrVerifyDevice(IrpContext->Irp, Vcb->Vpb->RealDevice);

            UDFRaiseStatus(IrpContext, STATUS_WRONG_VOLUME);
            break;

        case VcbInvalid:
        case VcbDismountInProgress:

            if (FlagOn(Vcb->VcbState, VCB_STATE_DISMOUNT_IN_PROGRESS))
            {

                UDFRaiseStatus(IrpContext, STATUS_VOLUME_DISMOUNTED);
            }
            else
            {

                UDFRaiseStatus(IrpContext, STATUS_FILE_INVALID);
            }
            break;

        case VcbMounted:
        case VcbMountInProgress:
            break;
    }
} // end UDFVerifyVcb()

// The owner slots are authoritative even before mount reference charges.
static BOOLEAN
UDFResidualStreamsPending(PVCB Vcb)
{
    return (BOOLEAN)(Vcb->ResidualStreamClosed || Vcb->ResidualStreamFailed ||
                     Vcb->NonAllocFileInfo || Vcb->UniqueIDMapFileInfo ||
                     Vcb->VatFileInfo || Vcb->MetadataBitmapFileInfo ||
                     Vcb->MetadataMirrorFileInfo || Vcb->MetadataFileInfo ||
                     Vcb->SysSDirFileInfo || Vcb->ByIdFileInfo);
}

/*

Routine Description:
    This routine performs the verify volume operation.  It is responsible for
    either completing of enqueuing the input Irp.

Arguments:
    Irp - Supplies the Irp to process

Return Value:

    NTSTATUS - The return status for the operation

--*/
NTSTATUS
UDFVerifyVolume(IN PIRP_CONTEXT IrpContext, IN PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PVPB Vpb = IrpSp->Parameters.VerifyVolume.Vpb;
    PVCB Vcb = &((PVOLUME_DEVICE_OBJECT)IrpSp->Parameters.VerifyVolume.DeviceObject)->Vcb;
    PVCB NewVcb = NULL;
    IO_STATUS_BLOCK Iosb;
    ULONG MediaChangeCount = 0;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN ReleaseVcb = FALSE;
    DISK_GEOMETRY DiskGeometry;
    PERESOURCE VerifyResources[7];
    ULONG InitializedResources = 0;
    BOOLEAN LogicalProbe = FALSE;
    BOOLEAN PublishVerification = FALSE;

    PAGED_CODE();

    // We check that we are talking to a Cdrom or HDD device.

    ASSERT(Vpb->RealDevice->DeviceType == FILE_DEVICE_CD_ROM ||
           Vpb->RealDevice->DeviceType == FILE_DEVICE_DISK);

    ASSERT(FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT));

    // Update the real device in the IrpContext from the Vpb.  There was no available
    // file object when the IrpContext was created.

    IrpContext->RealDevice = Vpb->RealDevice;

    // Acquire the global resource to synchronise against mounts and teardown,
    // finally clause releases.

    UDFAcquireUdfData(IrpContext);

    _SEH2_TRY
    {

        UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
        ReleaseVcb = TRUE;

        if (Vcb->VcbCondition == VcbDismountInProgress || Vcb->VcbCondition == VcbInvalid)
        {

            try_return(Status = STATUS_WRONG_VOLUME);
        }

        // Do not accumulate abandoned verification graphs on repeated IRPs.
        if (Vcb->FailedVerifyProbe)
            try_return(Status = STATUS_FILE_CORRUPT_ERROR);

        // Check if the real device still needs to be verified.  If it doesn't
        // then obviously someone beat us here and already did the work
        // so complete the verify irp with success.  Otherwise reenable
        // the real device and get to work.

        if (!FlagOn(Vpb->RealDevice->Flags, DO_VERIFY_VOLUME))
        {

            UDFPrint(("UDFVerifyVolume: RealDevice has already been verified\n"));
            try_return(Status = STATUS_SUCCESS);
        }

        // Verify that there is a disk here.

        Status = UDFPerformDevIoCtrl((Vpb->RealDevice->DeviceType == FILE_DEVICE_CD_ROM
                                          ? IOCTL_CDROM_CHECK_VERIFY
                                          : IOCTL_DISK_CHECK_VERIFY),
                                     Vcb->TargetDeviceObject,
                                     NULL,
                                     0,
                                     &MediaChangeCount,
                                     sizeof(ULONG),
                                     TRUE,
                                     &Iosb);

        if (!NT_SUCCESS(Status))
        {

            // If we will allow a raw mount then return WRONG_VOLUME to
            // allow the volume to be mounted by raw.

            if (FlagOn(IrpSp->Flags, SL_ALLOW_RAW_MOUNT))
            {

                UDFPrint(("UDFVerifyVolume: STATUS_WRONG_VOLUME (1)\n"));
                Status = STATUS_WRONG_VOLUME;
            }

            try_return(Status);
        }

        if (Iosb.Information != sizeof(ULONG))
        {

            // Be safe about the count in case the driver didn't fill it in
            MediaChangeCount = 0;
        }

        // Verify that the device actually saw a change. If the driver does not
        // support the MCC, then we must verify the volume in any case.
        if (Vcb->VcbCondition != VcbMounted || MediaChangeCount == 0 ||
            (Vcb->MediaChangeCount != MediaChangeCount))
        {

            UDFPrint(("UDFVerifyVolume: compare\n"));

            NewVcb = (PVCB)MyAllocatePool__(NonPagedPool, sizeof(struct VCB));
            if (!NewVcb)
                try_return(Status = STATUS_INSUFFICIENT_RESOURCES);
            RtlZeroMemory(NewVcb, sizeof(struct VCB));

            NewVcb->TargetDeviceObject = Vcb->TargetDeviceObject;
            NewVcb->Vpb = Vpb;
            NewVcb->NodeIdentifier.NodeTypeCode = UDF_NODE_TYPE_VCB;
            NewVcb->NodeIdentifier.NodeByteSize = sizeof(struct VCB);
            NewVcb->FsDeviceType = Vcb->FsDeviceType;
            SetFlag(NewVcb->VcbState, VCB_STATE_VERIFY_ONLY);

            // FatVerifyVolume rereads geometry. The mount initializer normally
            // supplies SectorSize/Shift; a zeroed probe VCB has neither.
            Status = UDFPerformDevIoCtrl((Vpb->RealDevice->DeviceType == FILE_DEVICE_CD_ROM
                                             ? IOCTL_CDROM_GET_DRIVE_GEOMETRY
                                             : IOCTL_DISK_GET_DRIVE_GEOMETRY),
                                         NewVcb->TargetDeviceObject, NULL, 0,
                                         &DiskGeometry, sizeof(DiskGeometry), TRUE, &Iosb);
            if (!NT_SUCCESS(Status))
                try_return(Status);
            if (Iosb.Information < sizeof(DiskGeometry) || !DiskGeometry.BytesPerSector ||
                !IS_ALIGNED_POWER_OF_2(DiskGeometry.BytesPerSector) ||
                DiskGeometry.BytesPerSector > MAX_SECTOR_SIZE)
                try_return(Status = STATUS_WRONG_VOLUME);
            NewVcb->SectorSize = DiskGeometry.BytesPerSector;
            NewVcb->SectorShift = UDFHighBit(DiskGeometry.BytesPerSector);

            // Same initialization/unwind order as UDFInitializeVCB, without
            // publishing a second mounted VCB or changing the live VPB.
            VerifyResources[0] = &NewVcb->VcbResource;
            VerifyResources[1] = &NewVcb->BitMapResource1;
            VerifyResources[2] = &NewVcb->MetadataGrowResource;
            VerifyResources[3] = &NewVcb->CowResource;
            VerifyResources[4] = &NewVcb->DlocResource;
            VerifyResources[5] = &NewVcb->DlocResource2;
            VerifyResources[6] = &NewVcb->PreallocResource;
            while (InitializedResources < RTL_NUMBER_OF(VerifyResources))
            {
                Status = ExInitializeResourceLite(VerifyResources[InitializedResources]);
                if (!NT_SUCCESS(Status))
                    try_return(Status);
                ++InitializedResources;
            }
            KeInitializeSpinLock(&NewVcb->CowDataLock);
            ExInitializeFastMutex(&NewVcb->VcbMutex);
            ExInitializeFastMutex(&NewVcb->FcbTableMutex);

            // Set the removable media flag based on the real device's
            // characteristics
            if (Vpb->RealDevice->Characteristics & FILE_REMOVABLE_MEDIA)
            {

                SetFlag(NewVcb->VcbState, VCB_STATE_REMOVABLE_MEDIA);
            }

            Status = UDFGetDiskInfo(IrpContext, NewVcb->TargetDeviceObject, NewVcb);
            if (!NT_SUCCESS(Status))
                try_return(Status);
            // Prevent modification attempts durring Verify
            NewVcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY | VCB_STATE_MEDIA_WRITE_PROTECT;
            // Compare physical parameters (phase 1)
            UDFPrint(("UDFVerifyVolume: Modified=%d\n", Vcb->Modified));
            Status = UDFCompareVcb(IrpContext, Vcb, NewVcb, TRUE);
            if (!NT_SUCCESS(Status))
                try_return(Status);

            LogicalProbe = TRUE;
            UDFAcquireResourceExclusive(&NewVcb->BitMapResource1, TRUE);
            _SEH2_TRY
            {
                Status = UDFGetDiskInfoAndVerify(IrpContext, NewVcb->TargetDeviceObject, NewVcb);
            }
            _SEH2_FINALLY
            {
                UDFReleaseResource(&NewVcb->BitMapResource1);
            }
            _SEH2_END;
            if (!NT_SUCCESS(Status))
            {
                // Raw media has no filesystem identity to verify. Force a
                // fresh mount instead of attaching old handles to new media.
                if (Status == STATUS_UNRECOGNIZED_VOLUME)
                    Status = STATUS_WRONG_VOLUME;
                try_return(Status);
            }

            // Keep the probe unpublished and not mounted through cleanup.
            // Compare logical parameters (phase 2)
            UDFPrint(("UDFVerifyVolume: Modified=%d\n", Vcb->Modified));
            Status = UDFCompareVcb(IrpContext, Vcb, NewVcb, FALSE);
            if (!NT_SUCCESS(Status))
                try_return(Status);

        }

        UDFPrint(("UDFVerifyVolume: compared\n"));
        PublishVerification = TRUE;

    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        // Capture outer abnormal termination before entering nested SEH.
        BOOLEAN Verified = PublishVerification && !_SEH2_AbnormalTermination();

        _SEH2_TRY
        {
            // Never mark a dismounting/invalid VCB mounted or not mounted
            // just because an obsolete verify IRP reached this path.
            if (Status == STATUS_WRONG_VOLUME && ReleaseVcb &&
                Vcb->VcbCondition != VcbDismountInProgress && Vcb->VcbCondition != VcbInvalid)
                Vcb->VcbCondition = VcbNotMounted;

            if (NewVcb)
            {
                // Publish only an internal quarantine owner, not a mount.
                // If close or cleanup raises, keep its graph and resources
                // reachable and leave the original volume unverified.
                Vcb->FailedVerifyProbe = NewVcb;
                if (LogicalProbe)
                    UDFCloseResidual(IrpContext, NewVcb);

                if (UDFResidualStreamsPending(NewVcb))
                {
                    if (NT_SUCCESS(Status))
                        Status = STATUS_FILE_CORRUPT_ERROR;
                }
                else
                {
                    UDFCleanupVCB(NewVcb);
                    while (InitializedResources)
                    {
                        NTSTATUS DeleteStatus = ExDeleteResourceLite(
                            VerifyResources[InitializedResources - 1]);
                        if (!NT_SUCCESS(DeleteStatus))
                        {
                            if (NT_SUCCESS(Status))
                                Status = DeleteStatus;
                            break;
                        }
                        --InitializedResources;
                    }
                    if (!InitializedResources)
                    {
                        MyFreePool__(NewVcb);
                        Vcb->FailedVerifyProbe = NULL;
                    }
                }
            }
            // FatVerifyVolume: publish the new media counter and clear the
            // verify bit only after comparison and temporary teardown succeed.
            if (Verified && NT_SUCCESS(Status))
            {
                if (!(Vcb->VcbState & VCB_STATE_LOCKED))
                    Vcb->VcbCondition = VcbMounted;
                Vcb->MediaChangeCount = MediaChangeCount;
                ClearFlag(Vpb->RealDevice->Flags, DO_VERIFY_VOLUME);
            }
        }
        _SEH2_FINALLY
        {
            if (ReleaseVcb)
                UDFReleaseVcb(IrpContext, Vcb);
            UDFReleaseUdfData(IrpContext);
        }
        _SEH2_END;
    }
    _SEH2_END;

    // Complete the request if no exception.

    UDFCompleteRequest(IrpContext, Irp, Status);

    return Status;
} // end UDFVerifyVolume ()

/*
Routine Description:

    This routines performs an IoVerifyVolume operation and takes the
    appropriate action.  If the verify is successful then we send the originating
    Irp off to an Ex Worker Thread.  This routine is called from the exception handler.
    No file system resources are held when this routine is called.

Arguments:

    Irp - The irp to send off after all is well and done.
    Device - The real device needing verification.

*/
NTSTATUS
UDFPerformVerify(IN PIRP_CONTEXT IrpContext, IN PIRP Irp, IN PDEVICE_OBJECT DeviceToVerify)
{

    PVCB Vcb;
    NTSTATUS Status = STATUS_SUCCESS;
    PIO_STACK_LOCATION IrpSp;
    PFILE_OBJECT FileObject;
    BOOLEAN AbsoluteOpen, AllowRawMount;

    PAGED_CODE();
    if (!IrpContext || !Irp || !DeviceToVerify)
        return STATUS_INVALID_PARAMETER;

    // A recursive mount/verify would deadlock on the I/O manager's device lock.
    if (IrpContext->MajorFunction == IRP_MJ_FILE_SYSTEM_CONTROL &&
        (IrpContext->MinorFunction == IRP_MN_MOUNT_VOLUME ||
         IrpContext->MinorFunction == IRP_MN_VERIFY_VOLUME))
        return UDFFsdPostRequest(IrpContext, Irp);

    IrpSp = IoGetCurrentIrpStackLocation(Irp);
    FileObject = IrpSp->FileObject;
    AbsoluteOpen = IrpContext->MajorFunction == IRP_MJ_CREATE && FileObject &&
                   FileObject->RelatedFileObject == NULL;
    AllowRawMount = AbsoluteOpen && FileObject->FileName.Length == 0;
    Vcb = &CONTAINING_RECORD(IrpSp->DeviceObject, struct VOLUME_DEVICE_OBJECT, DeviceObject)->Vcb;

    _SEH2_TRY
    {
        // FatPerformVerify lets the I/O manager serialize verification even
        // if another request has already cleared DO_VERIFY_VOLUME. Only an
        // absolute DASD open may allow mounting the RAW filesystem.
        Status = IoVerifyVolume(DeviceToVerify, AllowRawMount);
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

        // Unlike FastFAT, UDF can delete a VCB during deferred worker
        // rundown. Find it under the global lock before taking its resource.
        UDFAcquireUdfData(IrpContext);
        _SEH2_TRY
        {
            PLIST_ENTRY Link;
            BOOLEAN Present = FALSE, Dismount = FALSE;

            for (Link = UdfData.VcbQueue.Flink; Link != &UdfData.VcbQueue; Link = Link->Flink)
            {
                if (CONTAINING_RECORD(Link, struct VCB, VcbLinks) == Vcb)
                {
                    Present = TRUE;
                    break;
                }
            }

            if (Present)
            {
                UDFAcquireVcbShared(IrpContext, Vcb, FALSE);
                _SEH2_TRY
                {
                    // Use a stable volume condition to interpret IoVerifyVolume.
                    if (Status == STATUS_WRONG_VOLUME && Vcb->VcbCondition == VcbMounted)
                        Status = STATUS_SUCCESS;
                    else if (Status == STATUS_SUCCESS && Vcb->VcbCondition != VcbMounted)
                        Status = STATUS_WRONG_VOLUME;

                    Dismount = Vcb->VcbCondition != VcbMounted &&
                               Vcb->VcbCondition != VcbMountInProgress &&
                               Vcb->VcbReference <= Vcb->VcbResidualReference;
                }
                _SEH2_FINALLY
                {
                    UDFReleaseVcb(IrpContext, Vcb);
                }
                _SEH2_END;

                if (Dismount)
                    UDFCheckForDismount(IrpContext, Vcb, FALSE);
            }
            else if (Status == STATUS_SUCCESS)
                Status = STATUS_WRONG_VOLUME;
        }
        _SEH2_FINALLY
        {
            UDFReleaseUdfData(IrpContext);
        }
        _SEH2_END;

        // As in FastFAT, an absolute create is redirected to the volume
        // currently mounted on the real device, never reposted to the old VCB.
        if (AbsoluteOpen && (Status == STATUS_SUCCESS || Status == STATUS_WRONG_VOLUME))
        {
            Irp->IoStatus.Information = IO_REMOUNT;
            UDFCompleteRequest(IrpContext, Irp, STATUS_REPARSE);
            Status = STATUS_REPARSE;
            Irp = NULL;
            IrpContext = NULL;
        }
        else
        {
            // IoVerifyVolume should not return VERIFY_REQUIRED. Avoid recursive
            // verification if a lower driver nevertheless returns it.
            if (Status == STATUS_VERIFY_REQUIRED)
                Status = STATUS_IO_DEVICE_ERROR;

            if (!NT_SUCCESS(Status))
            {
                if (IoIsErrorUserInduced(Status))
                    IoSetHardErrorOrVerifyDevice(Irp, DeviceToVerify);
                UDFNormalizeAndRaiseStatus(IrpContext, Status);
            }

            Status = UDFFsdPostRequest(IrpContext, Irp);
        }
    }
    _SEH2_EXCEPT(UDFExceptionFilter(IrpContext, _SEH2_GetExceptionInformation()))
    {
        Status = UDFProcessException(IrpContext, Irp, _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    return Status;

} // end UDFPerformVerify()

/*

Routine Description:

    This routine is called to check if a volume is ready for dismount.  This
    occurs when only file system references are left on the volume.

    If the dismount is not currently underway and the user reference count
    has gone to zero then we can begin the dismount.

    If the dismount is in progress and there are no references left on the
    volume (we check the Vpb for outstanding references as well to catch
    any create calls dispatched to the file system) then we can delete
    the Vcb.

Arguments:

    Vcb - Vcb for the volume to try to dismount.

*/
/* Adapted from FastFAT's final VPB ownership handoff. Caller holds the
 * VPB spinlock and has established that our reference is the last one.
 * Both immediate and deferred dismount must disconnect the old VPB. */
static VOID
UDFDetachFinalVpb(PVCB Vcb, PVPB OldVpb)
{
    ASSERT(OldVpb->ReferenceCount == 1);
    OldVpb->ReferenceCount--;
    OldVpb->DeviceObject = NULL;
    ClearFlag(OldVpb->Flags, VPB_MOUNTED | VPB_LOCKED | VPB_DIRECT_WRITES_ALLOWED);
    if (OldVpb->RealDevice->Vpb == OldVpb)
        Vcb->Vpb = NULL; // I/O manager owns the attached VPB.
}

// FatCheckForDismount requires all open references to be gone. UDF also
// has separately allocated internal FCBs and an identity table.
static BOOLEAN
UDFCanDeleteVcb(PVCB Vcb)
{
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
    if (InterlockedCompareExchange(&Vcb->CowPagingGate, 0, 0) != 0)
        return FALSE;
#endif
    return (BOOLEAN)(!UDFVolumeHasPostedRequests(Vcb) &&
                     Vcb->VcbReference == 0 && Vcb->VcbCleanup == 0 &&
                     Vcb->VcbUserReference == 0 && !Vcb->FailedVerifyProbe &&
                     !Vcb->FcbDetachFailed && !Vcb->MountReferenceHeld &&
                     !Vcb->MountInProgressReferenceHeld && !Vcb->MetadataReferenceHeld &&
                     !Vcb->RootReferenceHeld && !Vcb->DasdReferenceHeld &&
                     !UDFResidualStreamsPending(Vcb) &&
                     !Vcb->RootIndexFcb &&
                     !Vcb->VolumeDasdFcb && RtlNumberGenericTableElements(&Vcb->FcbTable) == 0);
}

static BOOLEAN
UDFCanCloseResidual(PVCB Vcb)
{
#if defined(UDFS_EXPERIMENTAL_COW_PAGING_GATE) && UDFS_EXPERIMENTAL_COW_PAGING_GATE
    if (InterlockedCompareExchange(&Vcb->CowPagingGate, 0, 0) != 0)
        return FALSE;
#endif
    return (BOOLEAN)(!UDFVolumeHasPostedRequests(Vcb) && !Vcb->FcbDetachFailed &&
                     Vcb->VcbCleanup == 0 &&
                     Vcb->VcbReference == Vcb->VcbResidualReference &&
                     Vcb->VcbUserReference == Vcb->VcbResidualUserReference);
}

// Both initial and deferred dismount must perform the VPB handoff. If
// residual teardown raised before the initial swap, a later scan can
// still transfer the spare without repeating the uncertain close.
static BOOLEAN
UDFTryDismountVpb(PVCB Vcb)
{
    PVPB OldVpb = Vcb->Vpb;
    BOOLEAN FinalReference;
    KIRQL SavedIrql;

    ASSERT_EXCLUSIVE_VCB(Vcb);
    ASSERT_LOCKED_VCB(Vcb);
    if (!OldVpb)
        return FALSE;

    // Inspect the paged FCB table at low IRQL, before the VPB lock.
    FinalReference = UDFCanDeleteVcb(Vcb);
    IoAcquireVpbSpinLock(&SavedIrql);
    FinalReference = (BOOLEAN)(OldVpb->ReferenceCount == 1 && FinalReference);
    // Recheck posted admission under its queue lock and close it together
    // with the optional paging gate before making VPB retirement final.
    if (FinalReference)
        FinalReference = UDFTryClosePostedAdmission(Vcb);

    if (FinalReference)
    {
        UDFDetachFinalVpb(Vcb, OldVpb);
    }
    else if (OldVpb->RealDevice->Vpb == OldVpb && Vcb->SwapVpb)
    {
        // Transfer our spare to the I/O manager only once. Retain the
        // old VPB and its reference until all outstanding users close.
        PVPB SwapVpb = Vcb->SwapVpb;
        SwapVpb->Type = IO_TYPE_VPB;
        SwapVpb->Size = sizeof(VPB);
        SwapVpb->RealDevice = OldVpb->RealDevice;
        SwapVpb->Flags = FlagOn(OldVpb->Flags, VPB_REMOVE_PENDING);
        SwapVpb->RealDevice->Vpb = SwapVpb;
        Vcb->SwapVpb = NULL;
    }
    IoReleaseVpbSpinLock(SavedIrql);
    return FinalReference;
}

BOOLEAN
UDFCheckForDismount(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN BOOLEAN Force)
{
    ASSERT_EXCLUSIVE_CDDATA;
    UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);
    return UDFCheckForDismountHeld(IrpContext, Vcb, Force);
}

/* Consume one exclusive VCB acquisition on every exit, including a
 * destructive teardown exception. Callers already holding the resource
 * must transfer it, not acquire recursively before final deletion. */
BOOLEAN
UDFCheckForDismountHeld(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN BOOLEAN Force)
{
    BOOLEAN UnlockVcb = FALSE;
    BOOLEAN VcbPresent = TRUE;

    ASSERT_IRP_CONTEXT(IrpContext);
    ASSERT_VCB(Vcb);
    ASSERT_EXCLUSIVE_CDDATA;
    ASSERT_EXCLUSIVE_VCB(Vcb);

    _SEH2_TRY
    {
        // FatCheckForDismount: leave a healthy volume alone unless forced.
        if (Vcb->VcbCondition == VcbMounted && !Force)
            try_return(NOTHING);

        UDFFspClose(Vcb);
        // A forced dismount can leave user handles alive. Defer teardown
        // of its internal streams until their counted closes have drained.
        if (Vcb->VcbCondition == VcbDismountInProgress && UDFCanCloseResidual(Vcb))
            UDFCloseResidual(IrpContext, Vcb);
        UDFLockVcb(IrpContext, Vcb);
        UnlockVcb = TRUE;

        if (Vcb->VcbCondition != VcbDismountInProgress)
        {
            if (Vcb->VcbUserReference <= Vcb->VcbResidualUserReference || Force)
            {
                UDFUnlockVcb(IrpContext, Vcb);
                UnlockVcb = FALSE;
                UDFDismountVcb(IrpContext, Vcb, &VcbPresent);
            }
        }
        else if (UDFTryDismountVpb(Vcb))
        {
            UDFUnlockVcb(IrpContext, Vcb);
            UnlockVcb = FALSE;
            // The VPB is already detached; the VCB resource may be
            // destroyed by this call even if final deletion raises.
            VcbPresent = FALSE;
            UDFDeleteVCB(IrpContext, Vcb);
        }

    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        if (UnlockVcb)
            UDFUnlockVcb(IrpContext, Vcb);
        if (VcbPresent)
            UDFReleaseVcb(IrpContext, Vcb);
    }
    _SEH2_END;

    return VcbPresent;
} // end UDFCheckForDismountHeld()

/*

Routine Description:

    This routine is called when all of the user references to a volume are
    gone.  We will initiate all of the teardown any system resources.

    If all of the references to this volume are gone at the end of this routine
    then we will complete the teardown of this Vcb and mark the current Vpb
    as not mounted.  Otherwise we will allocated a new Vpb for this device
    and keep the current Vpb attached to the Vcb.

Arguments:

    Vcb - Vcb for the volume to dismount.

Return Value:

    VcbPresent - TRUE while the caller still owns the VCB resource;
                 FALSE once final deletion consumes it.

*/
VOID
UDFDismountVcb(PIRP_CONTEXT IrpContext, IN PVCB Vcb, OUT PBOOLEAN VcbPresent)
{
    *VcbPresent = TRUE;
    ASSERT_EXCLUSIVE_CDDATA;
    ASSERT_EXCLUSIVE_VCB(Vcb);

    // Publish dismount before releasing internal references. The global
    // and VCB resources are held exclusive throughout this transition.
    ASSERT(Vcb->VcbCondition != VcbDismountInProgress);
    Vcb->VcbCondition = VcbDismountInProgress;
    SetFlag(Vcb->VcbState, VCB_STATE_DISMOUNT_IN_PROGRESS);

    // Never hold the VCB mutex across residual close or cache teardown.
    if (UDFCanCloseResidual(Vcb))
        UDFCloseResidual(IrpContext, Vcb);

    UDFLockVcb(IrpContext, Vcb);
    _SEH2_TRY
    {
        *VcbPresent = !UDFTryDismountVpb(Vcb);
    }
    _SEH2_FINALLY
    {
        UDFUnlockVcb(IrpContext, Vcb);
    }
    _SEH2_END;

    // Once detached, deletion consumes the VCB resource even if it raises.
    // Publish that fact through the caller-owned flag before entering it.
    if (!*VcbPresent)
        UDFDeleteVCB(IrpContext, Vcb);
} // end UDFDismountVcb()

/* FastFAT FatVerifyVolume compares geometry, serial and label, not
 * the address of the newly allocated boot-sector data. UDF has two
 * discovery stages and separately allocated partition maps. */
NTSTATUS
UDFCompareVcb(IN PIRP_CONTEXT IrpContext, IN PVCB OldVcb, IN PVCB NewVcb, IN BOOLEAN PhysicalOnly)
{
    USHORT RefPartNum;

    PAGED_CODE();
    ASSERT_IRP_CONTEXT(IrpContext);

    if (!OldVcb->SectorSize || OldVcb->SectorSize != NewVcb->SectorSize ||
        OldVcb->SectorShift != NewVcb->SectorShift ||
        OldVcb->SessionStartLba != NewVcb->SessionStartLba)
        return STATUS_WRONG_VOLUME;

    // Optical media can grow during recording. Only compare fixed disk capacity.
    if (OldVcb->TargetDeviceObject->DeviceType == FILE_DEVICE_DISK &&
        OldVcb->SessionEndLba != NewVcb->SessionEndLba)
        return STATUS_WRONG_VOLUME;

    // UDFGetDiskInfo does not load any partition maps or fileset descriptors.
    if (PhysicalOnly)
        return STATUS_SUCCESS;

    if (!OldVcb->PartitionMaps || OldVcb->PartitionMaps != NewVcb->PartitionMaps ||
        !OldVcb->Partitions || !NewVcb->Partitions ||
        OldVcb->SerialNumber != NewVcb->SerialNumber ||
        OldVcb->PhSerialNumber != NewVcb->PhSerialNumber ||
        OldVcb->VolCreationTime != NewVcb->VolCreationTime ||
        OldVcb->RootLbAddr.logicalBlockNum != NewVcb->RootLbAddr.logicalBlockNum ||
        OldVcb->RootLbAddr.partitionReferenceNum != NewVcb->RootLbAddr.partitionReferenceNum ||
        OldVcb->SysStreamLbAddr.logicalBlockNum != NewVcb->SysStreamLbAddr.logicalBlockNum ||
        OldVcb->SysStreamLbAddr.partitionReferenceNum != NewVcb->SysStreamLbAddr.partitionReferenceNum)
        return STATUS_WRONG_VOLUME;

    // Compare fields, not raw struct bytes (padding is not an on-disk identity).
    for (RefPartNum = 0; RefPartNum < OldVcb->PartitionMaps; ++RefPartNum)
    {
        PUDFPartMap OldPart = &OldVcb->Partitions[RefPartNum];
        PUDFPartMap NewPart = &NewVcb->Partitions[RefPartNum];
        if (OldPart->PartitionNum != NewPart->PartitionNum ||
            OldPart->VolumeSeqNum != NewPart->VolumeSeqNum ||
            OldPart->PartitionType != NewPart->PartitionType ||
            OldPart->PartitionRoot != NewPart->PartitionRoot ||
            OldPart->PartitionLen != NewPart->PartitionLen ||
            OldPart->AccessType != NewPart->AccessType ||
            OldPart->UspaceBitmap != NewPart->UspaceBitmap ||
            OldPart->FspaceBitmap != NewPart->FspaceBitmap)
            return STATUS_WRONG_VOLUME;
    }

    // A pending in-memory label change is not yet the on-disk identity.
    if (!OldVcb->VolIdentChanged &&
        (OldVcb->VolIdent.Length != NewVcb->VolIdent.Length ||
         (OldVcb->VolIdent.Length &&
          (!OldVcb->VolIdent.Buffer || !NewVcb->VolIdent.Buffer ||
           !RtlEqualMemory(OldVcb->VolIdent.Buffer, NewVcb->VolIdent.Buffer,
                           OldVcb->VolIdent.Length)))))
        return STATUS_WRONG_VOLUME;

    return STATUS_SUCCESS;
} // end UDFCompareVcb()

/* Adapted from FatVerifyOperationIsLegal in the supplied FastFAT
 * verfysup.c (Microsoft Corporation, 1989-2000). Keep paging, information,
 * close and MDL completion operations legal after cleanup. */
static NTSTATUS
UDFCheckOperationAfterCleanup(PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp;
    PFILE_OBJECT FileObject;

    if (!Irp)
        return STATUS_SUCCESS;

    IrpSp = IoGetCurrentIrpStackLocation(Irp);
    FileObject = IrpSp->FileObject;
    if (!FileObject || !FlagOn(FileObject->Flags, FO_CLEANUP_COMPLETE))
        return STATUS_SUCCESS;

    if (FlagOn(Irp->Flags, IRP_PAGING_IO) ||
        IrpSp->MajorFunction == IRP_MJ_CLOSE ||
        IrpSp->MajorFunction == IRP_MJ_SET_INFORMATION ||
        IrpSp->MajorFunction == IRP_MJ_QUERY_INFORMATION ||
        ((IrpSp->MajorFunction == IRP_MJ_READ ||
          IrpSp->MajorFunction == IRP_MJ_WRITE) &&
         FlagOn(IrpSp->MinorFunction, IRP_MN_COMPLETE)))
        return STATUS_SUCCESS;

    return STATUS_FILE_CLOSED;
}

NTSTATUS
UDFVerifyFcbOperation(IN PIRP_CONTEXT IrpContext OPTIONAL, IN PFCB Fcb, IN PCCB Ccb)
{
    PVCB Vcb = Fcb->Vcb;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(Ccb);

    // Adapt FatVerifyFcb / FatQuickVerifyVcb. Never acquire the VCB here:
    // most callers own the main FCB resource and paging callers cannot
    // invert the VCB->FCB lock order. The full UDF volume verify is separate.
    if (FlagOn(Vcb->VcbState, VCB_STATE_DISMOUNT_IN_PROGRESS) ||
        !Vcb->Vpb || !Vcb->Vpb->RealDevice)
        Status = STATUS_VOLUME_DISMOUNTED;
    else if (UDFRealDevNeedsVerify(Vcb->Vpb->RealDevice))
        Status = STATUS_VERIFY_REQUIRED;
    else if (Vcb->VcbCondition == VcbNotMounted)
        Status = STATUS_WRONG_VOLUME;
    else if (Vcb->VcbCondition != VcbMounted && Vcb->VcbCondition != VcbMountInProgress)
        Status = STATUS_FILE_INVALID;
    else if (FlagOn(Fcb->FcbState, UDF_FCB_NEEDS_VERIFICATION | UDF_FCB_NOT_FOUND_ON_MEDIA))
        Status = STATUS_FILE_INVALID;
    else if (FlagOn(Fcb->FcbState, UDF_FCB_DELETED) &&
             (!IrpContext || !IrpContext->Irp ||
              !FlagOn(IrpContext->Irp->Flags, IRP_PAGING_IO)))
        Status = STATUS_FILE_INVALID;

    if (NT_SUCCESS(Status) && IrpContext)
        Status = UDFCheckOperationAfterCleanup(IrpContext->Irp);

    // Fast I/O has no IRP context: return failure so the caller falls back
    // to dispatch. IRP callers expect this routine to raise on failure.
    if (!NT_SUCCESS(Status) && IrpContext)
    {
        if (IrpContext->Irp && (Status == STATUS_VERIFY_REQUIRED || Status == STATUS_WRONG_VOLUME))
            IoSetHardErrorOrVerifyDevice(IrpContext->Irp, Vcb->Vpb->RealDevice);
        UDFRaiseStatus(IrpContext, Status);
    }
    return Status;
}

BOOLEAN
CdMarkDevForVerifyIfVcbMounted(_Inout_ PVCB Vcb)

/*++

Routine Description:

    This routine checks to see if the specified Vcb is currently mounted on
    the device or not.  If it is,  it sets the verify flag on the device, if
    not then the state is noted in the Vcb.

Arguments:

    Vcb - This is the volume to check.

Return Value:

    TRUE if the device has been marked for verify here,  FALSE otherwise.

--*/

{
    BOOLEAN Marked = FALSE;
    KIRQL SavedIrql;

    IoAcquireVpbSpinLock(&SavedIrql);

#pragma prefast(suppress : 28175, "this is a filesystem driver, touching the vpb is allowed")
    if (Vcb->Vpb->RealDevice->Vpb == Vcb->Vpb)
    {

        UDFMarkRealDevForVerify(Vcb->Vpb->RealDevice);
        Marked = TRUE;
    }
    else
    {

        //
        //  Flag this to avoid the VPB spinlock in future passes.
        //

        SetFlag(Vcb->VcbState, VCB_STATE_VPB_NOT_ON_DEVICE);
    }

    IoReleaseVpbSpinLock(SavedIrql);

    return Marked;
}
