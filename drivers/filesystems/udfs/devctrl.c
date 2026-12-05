/* Adapted from the supplied FastFAT source (Microsoft Corporation, 1989-2000). */
////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*************************************************************************
*
* File: Devcntrl.cpp
*
* Module: UDF File System Driver (Kernel mode execution only)
*
* Description:
*   Contains code to handle the "Device IOCTL" dispatch entry point.
*
*************************************************************************/

#include "udffs.h"

// define the file specific bug-check id
#ifdef UDF_BUG_CHECK_ID
#undef UDF_BUG_CHECK_ID
#endif
#define UDF_BUG_CHECK_ID UDF_FILE_DEVICE_CONTROL

static BOOLEAN
UdfIsVolumeModifyingScsiOp(IN UCHAR OperationCode)
{
    switch (OperationCode)
    {
        case SCSIOP_BLANK:
        case SCSIOP_CLOSE_TRACK_SESSION:
        case SCSIOP_ERASE:
        case SCSIOP_FORMAT_UNIT:
        case SCSIOP_RESERVE_TRACK_RZONE:
        case SCSIOP_SYNCHRONIZE_CACHE:
        case SCSIOP_SET_READ_AHEAD:
        case SCSIOP_SEND_VOLUME_TAG:
        case SCSIOP_WRITE:
        case SCSIOP_WRITE6:
        case SCSIOP_WRITE12:
        case SCSIOP_WRITE_VERIFY:
            return TRUE;
        default:
            break;
    }

    return FALSE;
}

// Retained only for IRPs already marked pending before forwarding.
static NTSTATUS NTAPI
UDFDevCtrlCompletionRoutine(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);
    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);
    return STATUS_SUCCESS;
}

NTSTATUS
UDFCommonDevControl(PIRP_CONTEXT IrpContext, PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PCDB Cdb = NULL;
    PVCB Vcb;
    PFCB Fcb;
    PCCB Ccb;
    NTSTATUS Status;
    TYPE_OF_OPEN TypeOfOpen;
    ULONG IoControlCode;

    PAGED_CODE();

    // Extract and decode the file object.

    if (!IrpSp->FileObject)
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }
    TypeOfOpen = UDFDecodeFileObject(IrpSp->FileObject, &Fcb, &Ccb);

    // FatCommonDeviceControl rejects unsupported opens before dereferencing.
    // UDF additionally accepts file opens for the DVD-specific requests.
    if ((TypeOfOpen != UserVolumeOpen && TypeOfOpen != UserFileOpen) ||
        Fcb == NULL || Ccb == NULL)
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    Vcb = Fcb->Vcb;

    ASSERT_CCB(Ccb);
    ASSERT_FCB(Fcb);
    ASSERT_VCB(Vcb);

    IoControlCode = IrpSp->Parameters.DeviceIoControl.IoControlCode;

    if (TypeOfOpen == UserFileOpen)
    {

        UDF_CHECK_PAGING_IO_RESOURCE(Fcb);
        UDFAcquireFcbShared(IrpContext, Fcb, FALSE);

        _SEH2_TRY
        {

            UDFVerifyFcbOperation(IrpContext, Fcb, Ccb);

            switch (IoControlCode)
            {
                case IOCTL_STORAGE_SET_READ_AHEAD:
                    Status = STATUS_SUCCESS;
                    break;
                case IOCTL_DVD_READ_KEY:
                case IOCTL_DVD_SEND_KEY:
                case IOCTL_DVD_READ_STRUCTURE:
                    Status = STATUS_NOT_IMPLEMENTED;
                    break;
                default:
                    Status = STATUS_INVALID_PARAMETER;
                    break;
            }
        }
        _SEH2_FINALLY
        {

            UDFReleaseFcb(IrpContext, Fcb);
        }
        _SEH2_END;

        // As in FatCommonDeviceControl, complete only after releasing resources.
        UDFCompleteRequest(IrpContext, Irp, Status);
        return Status;
    }

    switch (IoControlCode)
    {
        case IOCTL_VOLSNAP_FLUSH_AND_HOLD_WRITES:
        {
            KEVENT EvWait;

            SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

            UDFFspClose(Vcb);

            UDFAcquireVcbExclusive(IrpContext, Vcb, FALSE);

            _SEH2_TRY
            {

                if (!(Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
                    UDFFlushVolume(IrpContext, Vcb, 0);

                KeInitializeEvent(&EvWait, NotificationEvent, FALSE);

                IoCopyCurrentIrpStackLocationToNext(Irp);

                IoSetCompletionRoutine(Irp, UDFHijackCompletionRoutine, &EvWait, TRUE, TRUE, TRUE);

                Status = IoCallDriver(Vcb->TargetDeviceObject, Irp);

                if (Status == STATUS_PENDING)
                {
                    KeWaitForSingleObject(&EvWait, Executive, KernelMode, FALSE, NULL);
                    Status = Irp->IoStatus.Status;
                }
            }
            _SEH2_FINALLY
            {

                UDFReleaseVcb(IrpContext, Vcb);
            }
            _SEH2_END;

            UDFCompleteRequest(IrpContext, Irp, Status);

            UDFPrint(("UDFCommonDevControl -> %08lx\n", Status));

            return Status;
        }

        case IOCTL_CDROM_DISK_TYPE:

            // Verify the Vcb in this case to detect if the volume has changed.

            UDFVerifyVcb(IrpContext, Vcb);

            // Check the size of the output buffer.

            if (!Irp->AssociatedIrp.SystemBuffer ||
                IrpSp->Parameters.DeviceIoControl.OutputBufferLength < sizeof(CDROM_DISK_DATA))
            {

                UDFCompleteRequest(IrpContext, Irp, STATUS_BUFFER_TOO_SMALL);
                return STATUS_BUFFER_TOO_SMALL;
            }

            ((PCDROM_DISK_DATA)Irp->AssociatedIrp.SystemBuffer)->DiskData = CDROM_DISK_DATA_TRACK;

            Irp->IoStatus.Information = sizeof(CDROM_DISK_DATA);
            UDFCompleteRequest(IrpContext, Irp, STATUS_SUCCESS);
            return STATUS_SUCCESS;

        case IOCTL_SCSI_PASS_THROUGH:
        case IOCTL_SCSI_PASS_THROUGH_DIRECT:
#if defined(IOCTL_SCSI_PASS_THROUGH_EX) && defined(IOCTL_SCSI_PASS_THROUGH_DIRECT_EX)
        case IOCTL_SCSI_PASS_THROUGH_EX:
        case IOCTL_SCSI_PASS_THROUGH_DIRECT_EX:
#endif

            //  If someone is issuing a format unit command underneath us, then make
            //  sure we mark the device as needing verification when they close their
            //  handle.

            if ((!FlagOn(IrpSp->FileObject->Flags, FO_FILE_MODIFIED) ||
                 !FlagOn(Ccb->Flags, CCB_FLAG_SENT_FORMAT_UNIT)) &&
                (Irp->AssociatedIrp.SystemBuffer != NULL))
            {

                Cdb = NULL;

                //  If this is a 32 bit application running on 64 bit then thunk the
                //  input structures to grab the Cdb.

#if defined(_WIN64)
                if (IoIs32bitProcess(Irp))
                {

                    if ((IrpSp->Parameters.DeviceIoControl.IoControlCode ==
                         IOCTL_SCSI_PASS_THROUGH) ||
                        (IrpSp->Parameters.DeviceIoControl.IoControlCode ==
                         IOCTL_SCSI_PASS_THROUGH_DIRECT))
                    {

                        if (IrpSp->Parameters.DeviceIoControl.InputBufferLength >=
                            sizeof(SCSI_PASS_THROUGH32))
                        {

                            Cdb = (PCDB)((PSCSI_PASS_THROUGH32)(Irp->AssociatedIrp.SystemBuffer))
                                      ->Cdb;
                        }
                    }
#if defined(IOCTL_SCSI_PASS_THROUGH_EX) && defined(IOCTL_SCSI_PASS_THROUGH_DIRECT_EX)
                    else
                    {

                        if (IrpSp->Parameters.DeviceIoControl.InputBufferLength >=
                            sizeof(SCSI_PASS_THROUGH32_EX))
                        {

                            Cdb = (PCDB)((PSCSI_PASS_THROUGH32_EX)(Irp->AssociatedIrp.SystemBuffer))
                                      ->Cdb;
                        }
                    }
#endif
                }
                else
                {
#endif
                    if ((IrpSp->Parameters.DeviceIoControl.IoControlCode ==
                         IOCTL_SCSI_PASS_THROUGH) ||
                        (IrpSp->Parameters.DeviceIoControl.IoControlCode ==
                         IOCTL_SCSI_PASS_THROUGH_DIRECT))
                    {

                        if (IrpSp->Parameters.DeviceIoControl.InputBufferLength >=
                            sizeof(SCSI_PASS_THROUGH))
                        {

                            Cdb =
                                (PCDB)((PSCSI_PASS_THROUGH)(Irp->AssociatedIrp.SystemBuffer))->Cdb;
                        }
                    }
#if defined(IOCTL_SCSI_PASS_THROUGH_EX) && defined(IOCTL_SCSI_PASS_THROUGH_DIRECT_EX)
                    else
                    {

                        if (IrpSp->Parameters.DeviceIoControl.InputBufferLength >=
                            sizeof(SCSI_PASS_THROUGH_EX))
                        {

                            Cdb = (PCDB)((PSCSI_PASS_THROUGH_EX)(Irp->AssociatedIrp.SystemBuffer))
                                      ->Cdb;
                        }
                    }
#endif

#if defined(_WIN64)
                }
#endif
                if (Cdb != NULL && UdfIsVolumeModifyingScsiOp(Cdb->AsByte[0]))
                {

                    if (Cdb->AsByte[0] == SCSIOP_BLANK || Cdb->AsByte[0] == SCSIOP_FORMAT_UNIT ||
                        Cdb->AsByte[0] == SCSIOP_CLOSE_TRACK_SESSION)
                    {

                        SetFlag(Ccb->Flags, CCB_FLAG_SENT_FORMAT_UNIT);
                    }

                    SetFlag(IrpSp->FileObject->Flags, FO_FILE_MODIFIED);
                }
            }

            break;

        case IOCTL_DISK_COPY_DATA:

            // We cannot allow this IOCTL to be sent unless the volume is locked,
            // since this IOCTL allows direct writing of data to the volume.
            // We do allow kernel callers to force access via a flag.  A handle that
            // issued a dismount can send this IOCTL as well.

            if (!FlagOn(Vcb->VcbState, VCB_STATE_LOCKED) &&
                !FlagOn(IrpSp->Flags, SL_FORCE_DIRECT_WRITE) &&
                !FlagOn(Ccb->Flags, CCB_FLAG_DISMOUNT_ON_CLOSE))
            {

                UDFCompleteRequest(IrpContext, Irp, STATUS_ACCESS_DENIED);
                UDFPrint(("UDFCommonDevControl -> %08lx\n", STATUS_ACCESS_DENIED));
                return STATUS_ACCESS_DENIED;
            }
            break;
    }

    // FastFAT skips its stack location on pure pass-through requests.
    // Posted requests have already marked this location pending; preserve
    // that state with the original copy/completion sequence in that case.
    if (FlagOn(IrpSp->Control, SL_PENDING_RETURNED))
    {
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, UDFDevCtrlCompletionRoutine, NULL, TRUE, TRUE, TRUE);
    }
    else
    {
        IoSkipCurrentIrpStackLocation(Irp);
    }

    Status = IoCallDriver(Vcb->TargetDeviceObject, Irp);
    UDFCompleteRequest(IrpContext, NULL, STATUS_SUCCESS);
    return Status;
}
