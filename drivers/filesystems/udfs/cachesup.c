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

/* FatInitializeCacheMap / FatCommonRead / FatCommonWrite: do not hand
 * inconsistent file sizes to the Cache Manager. UDF uses 64-bit sizes. */
VOID
UDFInitializeFileCacheMap(PIRP_CONTEXT IrpContext, PFILE_OBJECT FileObject,
                          PFCB Fcb, BOOLEAN ReadAhead)
{
    PAGED_CODE();

    if (Fcb->Header.ValidDataLength.QuadPart < 0 ||
        Fcb->Header.FileSize.QuadPart < Fcb->Header.ValidDataLength.QuadPart ||
        Fcb->Header.AllocationSize.QuadPart < Fcb->Header.FileSize.QuadPart)
    {
        UDFRaiseStatus(IrpContext, STATUS_FILE_CORRUPT_ERROR);
        return;
    }

    CcInitializeCacheMap(FileObject,
                         (PCC_FILE_SIZES)&Fcb->Header.AllocationSize,
                         FALSE,
                         &UdfData.CacheMgrCallBacks,
                         Fcb);

    if (ReadAhead)
        CcSetReadAheadGranularity(FileObject, READ_AHEAD_GRANULARITY);
}

/* Adapted from the supplied FastFAT source (Microsoft Corporation, 1989-2000). */
#define BugCheckFileId (UDFS_BUG_CHECK_READ)
/*************************************************************************
*
* Function: UDFCompleteMdl()
*
* Description:
*   Tell Cache Manager to release MDL (and possibly flush).
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: None.
*
*************************************************************************/

NTSTATUS
UDFCompleteMdl(PIRP_CONTEXT IrpContext, PIRP Irp)
{
    PFILE_OBJECT FileObject;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PAGED_CODE();

    // Do completion processing.

    FileObject = IrpSp->FileObject;

    switch (IrpContext->MajorFunction)
    {

        case IRP_MJ_READ:

            CcMdlReadComplete(FileObject, Irp->MdlAddress);
            break;

        case IRP_MJ_WRITE:

            ASSERT(FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT));
            CcMdlWriteComplete(FileObject, &IrpSp->Parameters.Write.ByteOffset, Irp->MdlAddress);

            Irp->IoStatus.Status = STATUS_SUCCESS;

            break;

        default:

            UDFBugCheck(IrpContext->MajorFunction, 0, 0);
    }

    // Mdl is now deallocated.

    Irp->MdlAddress = NULL;

    // Complete the request and exit right away.

    UDFCompleteRequest(IrpContext, Irp, STATUS_SUCCESS);

    return STATUS_SUCCESS;
}

/* FatZeroData from the supplied FastFAT cachesup.c (Microsoft Corporation,
 * 1989-2000). Keep its sector-rounded CcZeroData policy, with the 64-bit
 * arithmetic needed by UDF. Do not impose FAT's 4 GiB limit. */
BOOLEAN
UDFZeroData(IN PVCB Vcb,
            IN PFILE_OBJECT FileObject,
            IN LONGLONG StartingZero,
            IN LONGLONG ByteCount,
            IN BOOLEAN CanWait)
{
    LARGE_INTEGER ZeroStart;
    LARGE_INTEGER BeyondZeroEnd;
    LONGLONG SectorMask = (LONGLONG)Vcb->SectorSize - 1;

    PAGED_CODE();

    if (Vcb->SectorShift >= 32 || !Vcb->SectorSize ||
        Vcb->SectorSize != (1UL << Vcb->SectorShift) ||
        StartingZero < 0 || ByteCount < 0 ||
        ByteCount > MAXLONGLONG - StartingZero ||
        StartingZero + ByteCount > MAXLONGLONG - SectorMask)
        return FALSE;

    ZeroStart.QuadPart = (StartingZero + SectorMask) & ~SectorMask;
    BeyondZeroEnd.QuadPart = (StartingZero + ByteCount + SectorMask) & ~SectorMask;

    if (ZeroStart.QuadPart == BeyondZeroEnd.QuadPart)
        return TRUE;

    return CcZeroData(FileObject, &ZeroStart, &BeyondZeroEnd, CanWait);
}
