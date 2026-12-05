////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*************************************************************************
*
* File: DirCntrl.cpp
*
* Module: UDF File System Driver (Kernel mode execution only)
*
* Description:
*   Contains code to handle the "directory control" dispatch entry point.
*
*************************************************************************/

#include "udffs.h"

// define the file specific bug-check id
#define UDF_BUG_CHECK_ID UDF_FILE_DIR_CONTROL

/*
// Local support routine(s):
*/

#define UDF_FNM_FLAG_CAN_BE_8D3 0x01
#define UDF_FNM_FLAG_IGNORE_CASE 0x02
#define UDF_FNM_FLAG_CONTAINS_WC 0x04

NTSTATUS
UDFFindNextMatch(IN PVCB Vcb,
                 IN PDIR_INDEX_HDR hDirIndex,
                 IN PULONG CurrentNumber, // Must be modified
                 IN PUNICODE_STRING SearchPattern,
                 IN ULONG CcbFlags,
                 IN PHASH_ENTRY hashes,
                 OUT PDIR_INDEX_ITEM *_DirNdx);

NTSTATUS
NTAPI
UDFQueryDirectory(PIRP_CONTEXT IrpContext,
                  PIRP Irp,
                  PIO_STACK_LOCATION IrpSp,
                  PFILE_OBJECT FileObject,
                  PFCB Fcb,
                  PCCB Ccb);

NTSTATUS
NTAPI
UDFNotifyChangeDirectory(PIRP_CONTEXT IrpContext,
                         PIRP Irp,
                         PIO_STACK_LOCATION IrpSp,
                         PFILE_OBJECT FileObject,
                         PFCB Fcb,
                         PCCB Ccb);

/*************************************************************************
*
* Function: UDFCommonDirControl()
*
* Description:
*   The actual work is performed here. This routine may be invoked in one'
*   of the two possible contexts:
*   (a) in the context of a system worker thread
*   (b) in the context of the original caller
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
UDFCommonDirControl(PIRP_CONTEXT IrpContext, PIRP Irp)
{
    NTSTATUS RC = STATUS_SUCCESS;
    PIO_STACK_LOCATION IrpSp;
    PFILE_OBJECT FileObject = NULL;
    PFCB Fcb = NULL;
    PCCB Ccb = NULL;
    PVCB Vcb = NULL;

    PAGED_CODE();

    TmPrint(("UDFCommonDirControl: \n"));

    // Decode the user file object and fail this request if it is not
    // a user directory.

    IrpSp = IoGetCurrentIrpStackLocation(Irp);
    FileObject = IrpSp->FileObject;

    if (!FileObject || UDFDecodeFileObject(FileObject, &Fcb, &Ccb) != UserDirectoryOpen ||
        !Fcb || !Ccb)
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    Vcb = Fcb->Vcb;

    ASSERT_CCB(Ccb);
    ASSERT_FCB(Fcb);
    ASSERT_VCB(Vcb);

    // Validate the sent-in FCB
    if ((Fcb == Vcb->VolumeDasdFcb) || !(Fcb->FcbState & UDF_FCB_DIRECTORY))
    {

        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    // Get some of the parameters supplied to us
    switch (IrpSp->MinorFunction)
    {
        case IRP_MN_QUERY_DIRECTORY:

            RC = UDFQueryDirectory(IrpContext, Irp, IrpSp, FileObject, Fcb, Ccb);
            break;
        case IRP_MN_NOTIFY_CHANGE_DIRECTORY:

            RC = UDFNotifyChangeDirectory(IrpContext, Irp, IrpSp, FileObject, Fcb, Ccb);
            break;
        default:

            UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_DEVICE_REQUEST);
            RC = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    return (RC);
} // end UDFCommonDirControl()

/*************************************************************************
*
* Function: UDFInitializeEnumeration()
*
* Description:
*   Initialize the state for a directory enumeration.  This sets up the
*   search pattern in the CCB and determines the starting position.
*
* Return Value: STATUS_SUCCESS/Error
*
*************************************************************************/
NTSTATUS
UDFInitializeEnumeration(IN PIRP_CONTEXT IrpContext,
                         IN PIO_STACK_LOCATION IrpSp,
                         IN PVCB Vcb,
                         IN PFCB Fcb,
                         IN PCCB Ccb,
                         OUT PUNICODE_STRING *PtrSearchPattern,
                         OUT PHASH_ENTRY *CurHashes,
                         OUT PULONG NextMatch,
                         OUT PBOOLEAN ReturnNextEntry,
                         OUT PBOOLEAN ReturnSingleEntry,
                         OUT PBOOLEAN InitialQuery)
{
    PUNICODE_STRING FileName = IrpSp->Parameters.QueryDirectory.FileName;
    UNICODE_STRING SearchExpression = {0, 0, NULL};
    UNICODE_STRING InputName;
    HASH_ENTRY SearchHashes = {0};
    ULONG CcbFlags = 0;
    BOOLEAN RestartScan = BooleanFlagOn(IrpSp->Flags, SL_RESTART_SCAN);

    *CurHashes = NULL;
    *InitialQuery = FALSE;
    *ReturnSingleEntry = BooleanFlagOn(IrpSp->Flags, SL_RETURN_SINGLE_ENTRY);

    // FastFAT rebuilds the query template on the initial query or on a
    // restart with a nonempty replacement name. The caller holds the FCB
    // exclusively in either case; build the replacement before freeing the old one.
    if (!FlagOn(Ccb->Flags, UDF_CCB_ENUM_INITIALIZED) ||
        (RestartScan && FileName && FileName->Length != 0))
    {
        if (FileName && FileName->Buffer)
        {
            InputName = *FileName;
            // Preserve UDF's trailing-NUL compatibility without modifying the IRP.
            if (InputName.Length >= sizeof(WCHAR) &&
                !InputName.Buffer[InputName.Length / sizeof(WCHAR) - 1])
                InputName.Length -= sizeof(WCHAR);
            FileName = &InputName;
        }

        if (!FileName || !FileName->Buffer || FileName->Length == 0 ||
            UDFIsMatchAllMask(FileName, NULL))
        {
            SetFlag(CcbFlags, UDF_CCB_MATCH_ALL);
        }
        else
        {
            // Counted Unicode string, not a NUL-terminated FAT OEM name.
            SearchExpression.MaximumLength = FileName->Length;
            SearchExpression.Buffer = (PWCHAR)FsRtlAllocatePoolWithTag(
                PagedPool, SearchExpression.MaximumLength, TAG_SEARCH_EXPR);

            if (!SearchExpression.Buffer)
                return STATUS_INSUFFICIENT_RESOURCES;

            // Hash construction can raise on its own allocation failure.
            // Do not leak this unpublished replacement or disturb the old CCB.
            NTSTATUS Status = STATUS_SUCCESS;
            _SEH2_TRY
            {
                if (FlagOn(Ccb->Flags, CCB_FLAG_IGNORE_CASE))
                    Status = RtlUpcaseUnicodeString(&SearchExpression, FileName, FALSE);
                else
                {
                    SearchExpression.Length = FileName->Length;
                    RtlCopyMemory(SearchExpression.Buffer, FileName->Buffer, FileName->Length);
                }
                if (NT_SUCCESS(Status))
                {
                    if (FsRtlDoesNameContainWildCards(&SearchExpression))
                        SetFlag(CcbFlags, UDF_CCB_WILDCARD_PRESENT);
                    else
                        UDFBuildHashEntry(Vcb, &SearchExpression, &SearchHashes, HASH_POSIX | HASH_ULFN);
                    if (UDFCanNameBeA8dot3(&SearchExpression))
                        SetFlag(CcbFlags, UDF_CCB_CAN_BE_8_DOT_3);
                }
            }
            _SEH2_FINALLY
            {
                if (_SEH2_AbnormalTermination() || !NT_SUCCESS(Status))
                    MyFreePool__(SearchExpression.Buffer);
            }
            _SEH2_END;
            if (!NT_SUCCESS(Status))
                return Status;
        }

        *InitialQuery = !FlagOn(Ccb->Flags, UDF_CCB_ENUM_INITIALIZED);
        if (Ccb->SearchExpression.Buffer)
            MyFreePool__(Ccb->SearchExpression.Buffer);
        Ccb->SearchExpression = SearchExpression;
        ClearFlag(Ccb->Flags, UDF_CCB_MATCH_ALL | UDF_CCB_WILDCARD_PRESENT |
                  UDF_CCB_CAN_BE_8_DOT_3 | UDF_CCB_ENUM_RETURN_NEXT);
        if (SearchExpression.Buffer && !FlagOn(CcbFlags, UDF_CCB_WILDCARD_PRESENT))
            Ccb->hashes = SearchHashes;
        SetFlag(Ccb->Flags, CcbFlags | UDF_CCB_ENUM_INITIALIZED);
        Ccb->CurrentIndex = 0;
    }

    // Protect the position snapshot against other shared queries.
    UDFLockFcb(IrpContext, Fcb);

    //
    // Set up the search pattern pointer for the caller.
    //

    if (FlagOn(Ccb->Flags, UDF_CCB_MATCH_ALL))
    {
        *PtrSearchPattern = NULL;
    }
    else
    {
        *PtrSearchPattern = &Ccb->SearchExpression;
        if (!FlagOn(Ccb->Flags, UDF_CCB_WILDCARD_PRESENT))
        {
            *CurHashes = &Ccb->hashes;
        }
    }

    //
    // Determine the starting position.
    //

    if (FlagOn(IrpSp->Flags, SL_INDEX_SPECIFIED))
    {
        *NextMatch = IrpSp->Parameters.QueryDirectory.FileIndex;
        *ReturnNextEntry = FALSE;
    }
    else if (FlagOn(IrpSp->Flags, SL_RESTART_SCAN))
    {
        Ccb->CurrentIndex = 0;
        ClearFlag(Ccb->Flags, UDF_CCB_ENUM_RETURN_NEXT);
        *NextMatch = 0;
        *ReturnNextEntry = FALSE;
    }
    else
    {
        *NextMatch = Ccb->CurrentIndex;
        *ReturnNextEntry = BooleanFlagOn(Ccb->Flags, UDF_CCB_ENUM_RETURN_NEXT);
    }

    //
    // Unlock the Fcb.
    //

    UDFUnlockFcb(IrpContext, Fcb);

    return STATUS_SUCCESS;
} // end UDFInitializeEnumeration()

/*************************************************************************
*
* Function: UDFQueryDirectory()
*
* Description:
*   Query directory request.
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
UDFQueryDirectory(PIRP_CONTEXT IrpContext,
                  PIRP Irp,
                  PIO_STACK_LOCATION IrpSp,
                  PFILE_OBJECT FileObject,
                  PFCB Fcb,
                  PCCB Ccb)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Information = 0;

    ULONG LastEntry = 0;
    ULONG NextEntry = 0;

    PVCB Vcb = NULL;
    PUNICODE_STRING PtrSearchPattern;
    FILE_INFORMATION_CLASS FileInformationClass =
        IrpSp->Parameters.QueryDirectory.FileInformationClass;
    BOOLEAN ReturnSingleEntry = FALSE;
    PUCHAR UserBuffer = NULL;
    BOOLEAN FirstTimeQuery = FALSE;
    ULONG NextMatch = 0;
    ULONG BaseLength;
    ULONG FileNameBytes;
    ULONG UserBufferLength = IrpSp->Parameters.QueryDirectory.Length;
    PUNICODE_STRING InputName = IrpSp->Parameters.QueryDirectory.FileName;
    BOOLEAN UpdateCcb = TRUE;
    BOOLEAN ReturnNextEntry = FALSE;
    PUDF_FILE_INFO DirFileInfo = NULL;
    PDIR_INDEX_HDR hDirIndex = NULL;
    PFILE_BOTH_DIR_INFORMATION DirInformation = NULL;     // Returned from udf_info module
    PFILE_BOTH_DIR_INFORMATION BothDirInformation = NULL; // Pointer in callers buffer
    PFILE_NAMES_INFORMATION NamesInfo;
    PFILE_ID_BOTH_DIR_INFORMATION IdBothDirInfo = NULL;
    PFILE_ID_FULL_DIR_INFORMATION IdFullDirInfo = NULL;
    ULONG BytesRemainingInBuffer;
    PHASH_ENTRY cur_hashes = NULL;
    PDIR_INDEX_ITEM DirNdx;
    FILE_ID EntryFileId;

    PAGED_CODE();
    Irp->IoStatus.Information = 0;
    Vcb = Fcb->Vcb;
    ASSERT_VCB(Vcb);

    // FastFAT rejects malformed counted Unicode query templates.
    if (InputName && ((InputName->Length % sizeof(WCHAR)) ||
                      InputName->Length > InputName->MaximumLength ||
                      (InputName->Length && !InputName->Buffer)))
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    // Check if we support this search mode.  Also remember the size of the base part of
    // each of these structures.

    switch (FileInformationClass)
    {

        case FileDirectoryInformation:
            BaseLength = FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName[0]);
            break;
        case FileFullDirectoryInformation:
            BaseLength = FIELD_OFFSET(FILE_FULL_DIR_INFORMATION, FileName[0]);
            break;
        case FileNamesInformation:
            BaseLength = FIELD_OFFSET(FILE_NAMES_INFORMATION, FileName[0]);
            break;
        case FileBothDirectoryInformation:
            BaseLength = FIELD_OFFSET(FILE_BOTH_DIR_INFORMATION, FileName[0]);
            break;
        case FileIdBothDirectoryInformation:
            BaseLength = FIELD_OFFSET(FILE_ID_BOTH_DIR_INFORMATION, FileName[0]);
            break;
        case FileIdFullDirectoryInformation:
            BaseLength = FIELD_OFFSET(FILE_ID_FULL_DIR_INFORMATION, FileName[0]);
            break;
        default:

            UDFCompleteRequest(IrpContext, Irp, STATUS_INVALID_INFO_CLASS);
            return STATUS_INVALID_INFO_CLASS;
    }

    // FastFAT assumes the I/O manager supplies at least one base record.
    // Enforce that assumption before any subtraction or caller-buffer write.
    if (UserBufferLength < BaseLength)
    {
        UDFCompleteRequest(IrpContext, Irp, STATUS_INFO_LENGTH_MISMATCH);
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    // FastFAT takes exclusive access while replacing the query template.
    // Keep exclusive access through this UDF scan rather than downgrade: UDF's
    // existing cursor updates use the FCB mutex and UDF metadata is read in place.
    if (!FlagOn(Ccb->Flags, UDF_CCB_ENUM_INITIALIZED) ||
        FlagOn(IrpSp->Flags, SL_RESTART_SCAN))
        UDFAcquireFcbExclusive(IrpContext, Fcb, FALSE);
    else
        UDFAcquireFcbShared(IrpContext, Fcb, FALSE);

    _SEH2_TRY
    {
        UserBuffer = (PUCHAR)UDFMapUserBuffer(Irp);
        if (!UserBuffer)
            try_return(Status = STATUS_INVALID_USER_BUFFER);

        // Verify the Fcb is still good.

        UDFVerifyFcbOperation(IrpContext, Fcb, Ccb);

        DirFileInfo = Fcb->FileInfo;

        // Start by getting the initial state for the enumeration.  This will set up the Ccb with
        // the initial search parameters and let us know the starting offset in the directory
        // to search.

        Status = UDFInitializeEnumeration(IrpContext,
                                          IrpSp,
                                          Vcb,
                                          Fcb,
                                          Ccb,
                                          &PtrSearchPattern,
                                          &cur_hashes,
                                          &NextMatch,
                                          &ReturnNextEntry,
                                          &ReturnSingleEntry,
                                          &FirstTimeQuery);

        if (!NT_SUCCESS(Status))
        {

            try_return(Status);
        }

        // This is an additional verifying

        if (!UDFIsADirectory(DirFileInfo))
        {

            try_return(Status = STATUS_INVALID_PARAMETER);
        }

        hDirIndex = DirFileInfo->Dloc->DirIndex;

        if (!hDirIndex)
        {

            try_return(Status = STATUS_INVALID_PARAMETER);
        }

        Status = STATUS_SUCCESS;

        // Allocate buffer enough to save both DirInformation and FileName
        DirInformation =
            (PFILE_BOTH_DIR_INFORMATION)MyAllocatePool__(NonPagedPool,
                                                         sizeof(FILE_BOTH_DIR_INFORMATION) +
                                                             ((ULONG)UDF_NAME_LEN * sizeof(WCHAR)));

        if (!DirInformation)
        {
            try_return(Status = STATUS_INSUFFICIENT_RESOURCES);
        }

        // One final note though:
        // If we do not find a directory entry OR while searching we reach the
        // end of the directory, then the return code should be set as follows:

        // (a) If any files have been returned (i.e. ReturnSingleEntry was FALSE
        //       and we did find at least one match), then return STATUS_SUCCESS
        // (b) If no entry is being returned then:
        //       (i) If this is the first query i.e. FirstTimeQuery is TRUE
        //            then return STATUS_NO_SUCH_FILE
        //       (ii) Otherwise, return STATUS_NO_MORE_FILES

        while (TRUE)
        {

            // If the user had requested only a single match and we have
            // returned that, then we stop at this point.
            if ((NextEntry != 0) && ReturnSingleEntry)
            {
                try_return(Status);
            }

            // Advance past the previous match if we returned it.

            if (ReturnNextEntry)
            {
                if (NextMatch != MAXULONG)
                    NextMatch++;
            }

            if ((NextMatch < 2) && (Fcb->FcbState & UDF_FCB_ROOT_DIRECTORY))
            {
                NextMatch = 2;
            }

            // We call UDFFindNextMatch to look down the next matching dirent.

            Status = UDFFindNextMatch(Vcb,
                                      hDirIndex,
                                      &NextMatch,
                                      PtrSearchPattern,
                                      Ccb->Flags,
                                      cur_hashes,
                                      &DirNdx);

            // If we didn't receive next match, then we are at the end of the
            // directory.  If we have returned any files, we exit with
            // success, otherwise we return STATUS_NO_MORE_FILES.
            if (!NT_SUCCESS(Status))
            {
                if (NextEntry == 0)
                {
                    UpdateCcb = FALSE;
                    Status = FirstTimeQuery ? STATUS_NO_SUCH_FILE : STATUS_NO_MORE_FILES;
                }
                else
                {
                    // NextMatch already points past the last returned match.
                    ReturnNextEntry = FALSE;
                    Status = STATUS_SUCCESS;
                }
                try_return(Status);
            }

            Status = UDFFileDirInfoToNT(IrpContext, Vcb, DirNdx, DirInformation,
                                        FileInformationClass == FileNamesInformation);

            if (!NT_SUCCESS(Status))
            {

                // If we already have entries in the buffer, return them and
                // raise the error on the next call.  Otherwise propagate now.
                if (NextEntry != 0)
                {
                    ReturnNextEntry = FALSE;
                    Status = STATUS_SUCCESS;
                    try_return(Status);
                }
                try_return(Status);
            }

            if (FileInformationClass == FileIdBothDirectoryInformation ||
                FileInformationClass == FileIdFullDirectoryInformation)
            {
                uint32 PhysLba = UDFPartLbaToPhys(Vcb, &DirNdx->FileEntryLoc);
                uint32 PartitionRoot = UDFPartStart(Vcb, -2);

                if (PhysLba == LBA_OUT_OF_EXTENT || PhysLba < PartitionRoot)
                {
                    if (NextEntry != 0)
                    {
                        ReturnNextEntry = FALSE;
                        try_return(Status = STATUS_SUCCESS);
                    }
                    try_return(Status = STATUS_FILE_CORRUPT_ERROR);
                }

                /* The cached DirNdx->FileInfo may be absent.  The FID's ICB
                 * address still identifies this entry's FE, including after
                 * a cold remount.  Match UDFFirstOpenFile's directory bit. */
                EntryFileId = UDFMakePhysicalFileId(Vcb, PhysLba - PartitionRoot);
                if (DirInformation->FileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    SetFlag(EntryFileId.HighPart, FID_DIR_MASK);
            }
            DirInformation->FileIndex = NextMatch;
            FileNameBytes = DirInformation->FileNameLength;

            // FastFAT: truncate only the first name; defer a later record
            // in its entirety. Check bounds before subtracting unsigned offsets.
            if (NextEntry > UserBufferLength)
            {
                ReturnNextEntry = FALSE;
                try_return(Status = STATUS_SUCCESS);
            }

            BytesRemainingInBuffer = UserBufferLength - NextEntry;
            if (NextEntry != 0 &&
                (BytesRemainingInBuffer < BaseLength ||
                 FileNameBytes > BytesRemainingInBuffer - BaseLength))
            {
                ReturnNextEntry = FALSE;
                try_return(Status = STATUS_SUCCESS);
            }

            if (FileNameBytes > BytesRemainingInBuffer - BaseLength)
            {
                FileNameBytes = (BytesRemainingInBuffer - BaseLength) & ~(sizeof(WCHAR) - 1);
                Status = STATUS_BUFFER_OVERFLOW;
            }
            //  Protect access to the user buffer with an exception handler.
            //  Since (at our request) IO doesn't buffer these requests, we have
            //  to guard against a user messing with the page protection and other
            //  such trickery.

            _SEH2_TRY
            {
                // Zero only the record being returned and its preceding alignment
                // gap, as opposed to touching the entire output buffer.
                RtlZeroMemory(UserBuffer + Information, NextEntry - Information + BaseLength);

                switch (FileInformationClass)
                {
                    case FileBothDirectoryInformation:
                    case FileFullDirectoryInformation:
                    case FileIdBothDirectoryInformation:
                    case FileIdFullDirectoryInformation:
                    case FileDirectoryInformation:
                        BothDirInformation = (PFILE_BOTH_DIR_INFORMATION)(UserBuffer + NextEntry);
                        // These classes share the prefix through FileNameLength.
                        RtlCopyMemory(BothDirInformation, DirInformation,
                                      FIELD_OFFSET(FILE_BOTH_DIR_INFORMATION, EaSize));
                        BothDirInformation->FileIndex = NextMatch;
                        // FileNameLength describes the full name even on overflow.
                        if (FileInformationClass != FileDirectoryInformation)
                            BothDirInformation->EaSize = DirInformation->EaSize;
                        if (FileInformationClass == FileBothDirectoryInformation ||
                            FileInformationClass == FileIdBothDirectoryInformation)
                        {
                            BothDirInformation->ShortNameLength = DirInformation->ShortNameLength;
                            RtlCopyMemory(BothDirInformation->ShortName, DirInformation->ShortName,
                                          sizeof(BothDirInformation->ShortName));
                        }
                        break;

                    case FileNamesInformation:
                        NamesInfo = (PFILE_NAMES_INFORMATION)(UserBuffer + NextEntry);
                        NamesInfo->FileIndex = NextMatch;
                        NamesInfo->FileNameLength = DirInformation->FileNameLength;
                        break;

                    default:
                        break;
                }

                switch (FileInformationClass)
                {

                    case FileIdBothDirectoryInformation:
                        IdBothDirInfo = (PFILE_ID_BOTH_DIR_INFORMATION)(UserBuffer + NextEntry);
                        IdBothDirInfo->FileId = EntryFileId;
                        break;

                    case FileIdFullDirectoryInformation:
                        IdFullDirInfo = (PFILE_ID_FULL_DIR_INFORMATION)(UserBuffer + NextEntry);
                        IdFullDirInfo->FileId = EntryFileId;
                        break;

                    default:
                        break;
                }

                if (FileNameBytes)
                {
                    //  This is a Unicode name, we can copy the bytes directly.
                    RtlCopyMemory((PVOID)(UserBuffer + NextEntry + BaseLength),
                                  DirInformation->FileName,
                                  FileNameBytes);
                }

                Information = NextEntry + BaseLength + FileNameBytes;

                // ((..._INFORMATION)(PointerToPreviousEntryInBuffer))
                //     ->NextEntryOffset = NextEntry - LastEntry;
                *((PULONG)(UserBuffer + LastEntry)) = NextEntry - LastEntry;
                // A truncated first record is retried, not consumed (FastFAT).
                if (Status == STATUS_BUFFER_OVERFLOW)
                {
                    ReturnNextEntry = FALSE;
                    try_return(Status);
                }

                FirstTimeQuery = FALSE;
                LastEntry = NextEntry;
                ReturnNextEntry = TRUE;
                // The existing UDF alignment macro is 32-bit. Do not wrap
                // a maximal caller buffer back to offset zero.
                if (Information > MAXULONG - 7)
                    try_return(Status);
                NextEntry = UDFQuadAlign(Information);
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                //  We had a problem filling in the user's buffer, so stop
                //  and fail this request.
                Information = 0;
                UpdateCcb = FALSE;
                try_return(Status = _SEH2_GetExceptionCode());
            }
            _SEH2_END;
        }

    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {

        if (!_SEH2_AbnormalTermination() && UpdateCcb && !NT_ERROR(Status))
        {

            // Update the CCB to show the current state of the enumeration.

            UDFLockFcb(IrpContext, Fcb);

            Ccb->CurrentIndex = NextMatch;

            ClearFlag(Ccb->Flags, UDF_CCB_ENUM_RETURN_NEXT);

            if (ReturnNextEntry)
            {

                SetFlag(Ccb->Flags, UDF_CCB_ENUM_RETURN_NEXT);
            }

            UDFUnlockFcb(IrpContext, Fcb);
        }

        if (DirInformation)
            MyFreePool__(DirInformation);

        UDFReleaseFcb(IrpContext, Fcb);
    }
    _SEH2_END;

    Irp->IoStatus.Information = Information;

    UDFCompleteRequest(IrpContext, Irp, Status);

    return Status;
} // end UDFQueryDirectory()

/*
  Return: STATUS_NO_SUCH_FILE if no more files found
*/
NTSTATUS
UDFFindNextMatch(IN PVCB Vcb,
                 IN PDIR_INDEX_HDR hDirIndex,
                 IN PULONG CurrentNumber, // Must be modified in case, when we found next match
                 IN PUNICODE_STRING SearchPattern,
                 IN ULONG CcbFlags,
                 IN PHASH_ENTRY hashes,
                 OUT PDIR_INDEX_ITEM *_DirNdx)
{
    ULONG EntryNumber = (*CurrentNumber);
    PDIR_INDEX_ITEM DirNdx = NULL;
    *_DirNdx = NULL;
    for (; EntryNumber != MAXULONG && (DirNdx = UDFDirIndex(hDirIndex, EntryNumber)); EntryNumber++)
    {

        if (!DirNdx->FName.Buffer || UDFIsDeleted(DirNdx) ||
            FlagOn(DirNdx->FI_Flags, UDF_FI_FLAG_FI_INTERNAL))
        {

            continue;
        }

        if (hashes && (DirNdx->hashes.hLfn != hashes->hLfn) &&
            (DirNdx->hashes.hPosix != hashes->hPosix) &&
            (!FlagOn(CcbFlags, UDF_CCB_CAN_BE_8_DOT_3) ||
             ((DirNdx->hashes.hDos != hashes->hLfn) && (DirNdx->hashes.hDos != hashes->hPosix))))
        {

            continue;
        }

        if (UDFIsNameInExpression(Vcb,
                                  &DirNdx->FName,
                                  SearchPattern,
                                  NULL,
                                  BooleanFlagOn(CcbFlags, CCB_FLAG_IGNORE_CASE),
                                  BooleanFlagOn(CcbFlags, UDF_CCB_WILDCARD_PRESENT),
                                  BooleanFlagOn(CcbFlags, UDF_CCB_CAN_BE_8_DOT_3) &&
                                      !(DirNdx->FI_Flags & UDF_FI_FLAG_DOS),
                                  EntryNumber < 2,
                                  DirNdx))
        {

            break;
        }
    }

    if (EntryNumber != MAXULONG && DirNdx)
    {
        // Modify CurrentNumber to appropriate value
        *CurrentNumber = EntryNumber;
        *_DirNdx = DirNdx;
        return STATUS_SUCCESS;
    }
    else
    {
        // Do not modify CurrentNumber because we have not found next match entry
        return STATUS_NO_MORE_FILES;
    }
} // end UDFFindNextMatch()

/* FastFAT supplies a persistent full directory name to FsRtl. UDF's
 * existing LCB path builder is needed for opens that have no absolute name.
 * Called under VCB and FCB resources; the CCB owns any allocated name. */
static NTSTATUS
UDFGetNotifyName(PIRP_CONTEXT IrpContext, PFILE_OBJECT FileObject,
                 PFCB Fcb, PCCB Ccb, PUNICODE_STRING *Name)
{
    static UNICODE_STRING RootName = RTL_CONSTANT_STRING(L"\\");
    NTSTATUS Status;

    if (FlagOn(Fcb->FcbState, UDF_FCB_ROOT_DIRECTORY))
    {
        *Name = &RootName;
        return STATUS_SUCCESS;
    }

    if (Ccb->NotifyName.Buffer)
    {
        *Name = &Ccb->NotifyName;
        return STATUS_SUCCESS;
    }

    if (!FlagOn(Ccb->Flags, CCB_FLAG_HAS_RELATED_CCB | CCB_FLAG_OPEN_BY_ID |
                            CCB_FLAG_OPEN_RELATIVE_BY_ID) &&
        (!Ccb->Lcb || !FlagOn(Ccb->Lcb->Flags, UDF_LCB_FLAG_SHORT_NAME_CREATED)) &&
        FileObject->FileName.Buffer && FileObject->FileName.Length >= sizeof(WCHAR) &&
        FileObject->FileName.Buffer[0] == L'\\')
    {
        *Name = &FileObject->FileName;
        return STATUS_SUCCESS;
    }

    if (!Ccb->Lcb)
        return STATUS_INVALID_PARAMETER;

    Status = UDFBuildFullPathFromLcb(IrpContext, Ccb->Lcb, &Ccb->NotifyName, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Ccb->NotifyName.Buffer || Ccb->NotifyName.Length < sizeof(WCHAR) ||
        Ccb->NotifyName.Buffer[0] != L'\\')
    {
        if (Ccb->NotifyName.Buffer)
            ExFreePoolWithTag(Ccb->NotifyName.Buffer, 0);
        RtlZeroMemory(&Ccb->NotifyName, sizeof(Ccb->NotifyName));
        return STATUS_INVALID_PARAMETER;
    }

    *Name = &Ccb->NotifyName;
    return STATUS_SUCCESS;
}

/*************************************************************************
*
* Function: UDFNotifyChangeDirectory()
*
* Description:
*   Handle the notify request.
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
UDFNotifyChangeDirectory(PIRP_CONTEXT IrpContext,
                         PIRP Irp,
                         PIO_STACK_LOCATION IrpSp,
                         PFILE_OBJECT FileObject,
                         PFCB Fcb,
                         PCCB Ccb)
{
    BOOLEAN FcbAcquired = FALSE;
    PUNICODE_STRING NotifyName;
    NTSTATUS Status;

    // Always set the wait bit in the IrpContext so the initial wait can't fail.

    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

    // Acquire the Vcb shared.

    UDFAcquireVcbShared(IrpContext, IrpContext->Vcb, FALSE);

    _SEH2_TRY
    {

        // Verify the Vcb.

        UDFVerifyVcb(IrpContext, IrpContext->Vcb);

        // FatNotifyChangeDirectory verifies the directory under its exclusive
        // resource and rejects delete-pending watches. Retain UDF's outer
        // volume resource to preserve its VCB -> FCB lock order.
        UDFAcquireFcbExclusive(IrpContext, Fcb, FALSE);
        FcbAcquired = TRUE;
        UDFVerifyFcbOperation(IrpContext, Fcb, Ccb);
        if (FlagOn(Fcb->FcbState, UDF_FCB_DELETE_ON_CLOSE))
            UDFRaiseStatus(IrpContext, STATUS_DELETE_PENDING);

        Status = UDFGetNotifyName(IrpContext, FileObject, Fcb, Ccb, &NotifyName);
        if (!NT_SUCCESS(Status))
            UDFRaiseStatus(IrpContext, Status);

        // Call the Fsrtl package to process the request.  We cast the
        // unicode strings to ansi strings as the dir notify package
        // only deals with memory matching.

        FsRtlNotifyFullChangeDirectory(IrpContext->Vcb->NotifySync,
                                       &IrpContext->Vcb->NextNotifyIRP,
                                       (PVOID)Ccb,
                                       (PSTRING)NotifyName,
                                       BooleanFlagOn(IrpSp->Flags, SL_WATCH_TREE),
                                       FALSE,
                                       IrpSp->Parameters.NotifyDirectory.CompletionFilter,
                                       Irp,
                                       NULL,
                                       NULL);
    }
    _SEH2_FINALLY
    {

        if (FcbAcquired)
            UDFReleaseFcb(IrpContext, Fcb);

        // Release the Vcb.

        UDFReleaseVcb(IrpContext, IrpContext->Vcb);
    }
    _SEH2_END;

    //  Cleanup the IrpContext.
    UDFCompleteRequest(IrpContext, NULL, STATUS_SUCCESS);

    return STATUS_PENDING;
} // end UDFNotifyChangeDirectory()

VOID
UDFNotifyReportChange(PIRP_CONTEXT IrpContext,
                      PVCB Vcb,
                      PFCB Fcb,
                      ULONG Filter,
                      ULONG Action,
                      PLCB Lcb,
                      PFILE_OBJECT FileObject)
{
    USHORT TargetNameOffset = 0;
    UNICODE_STRING FullPath;
    BOOLEAN PathAllocated = FALSE;
    WCHAR RootChar;

    FullPath.Buffer = NULL;
    FullPath.Length = 0;
    FullPath.MaximumLength = 0;

    //
    // Acquire FcbResource shared for the duration of the notify.
    // Protects LCB chain and name buffers from concurrent teardown.
    //
    UDFAcquireFcbShared(IrpContext, Fcb, FALSE);

    _SEH2_TRY
    {

        // If no LCB provided, find first valid (non-deleted) one
        if (!Lcb)
        {
            if (!IsListEmpty(&Fcb->ParentLcbQueue))
            {
                PLIST_ENTRY ListEntry = Fcb->ParentLcbQueue.Flink;
                while (ListEntry != &Fcb->ParentLcbQueue)
                {
                    PLCB CandidateLcb = CONTAINING_RECORD(ListEntry, struct LCB, ChildFcbLinks);
                    if (!(CandidateLcb->Flags & UDF_LCB_FLAG_LINK_DELETED))
                    {
                        Lcb = CandidateLcb;
                        break;
                    }
                    ListEntry = ListEntry->Flink;
                }
            }
        }

        //
        // Build the full target name in the same namespace the registered
        // notify watches were keyed under. Prefer FileObject->FileName (the
        // absolute path from the volume root, stable and independent of LCB
        // chain state) unless the open cannot be trusted to carry one:
        //   - a relative open holds only the final component, no parent path
        //     (recorded as CCB_FLAG_HAS_RELATED_CCB on the CCB), and
        //   - a link with a generated short name is ambiguous.
        // For those, build the absolute path from the LCB chain instead.
        //
        // FsContext2 carries the type-of-open in its low bits; UDFDecodeFileObject
        // strips them and returns the real CCB (NULL for an unopened object).
        //
        PCCB Ccb = NULL;
        if (FileObject != NULL)
        {
            PFCB DecodedFcb = NULL;
            UDFDecodeFileObject(FileObject, &DecodedFcb, &Ccb);
        }
        BOOLEAN RelativeOpen =
            (Ccb != NULL && Ccb->NodeIdentifier.NodeTypeCode == UDF_NODE_TYPE_CCB &&
             FlagOn(Ccb->Flags, CCB_FLAG_HAS_RELATED_CCB | CCB_FLAG_OPEN_BY_ID |
                                CCB_FLAG_OPEN_RELATIVE_BY_ID));
        BOOLEAN ShortNameLink =
            (Lcb != NULL && FlagOn(Lcb->Flags, UDF_LCB_FLAG_SHORT_NAME_CREATED));

        if (FileObject && FileObject->FileName.Buffer &&
            FileObject->FileName.Length >= sizeof(WCHAR) &&
            FileObject->FileName.Buffer[0] == L'\\' && !RelativeOpen && !ShortNameLink)
        {
            FullPath = FileObject->FileName;
        }
        else if (Lcb)
        {
            NTSTATUS Status = UDFBuildFullPathFromLcb(NULL, Lcb, &FullPath, FALSE);
            if (NT_SUCCESS(Status))
            {
                PathAllocated = TRUE;
            }
        }

        // Fallback to root
        if (!FullPath.Buffer || FullPath.Length == 0)
        {
            /* A built but empty path is still allocated. */
            if (PathAllocated && FullPath.Buffer)
            {
                ExFreePoolWithTag(FullPath.Buffer, 0);
            }
            PathAllocated = FALSE;
            RootChar = L'\\';
            FullPath.Buffer = &RootChar;
            FullPath.Length = sizeof(WCHAR);
            FullPath.MaximumLength = sizeof(WCHAR);
            PathAllocated = FALSE;
            Lcb = NULL;
        }

        // TargetNameOffset: byte offset within FullPath to the final name component
        if (Lcb && Lcb->ExactCaseLinkName.Length > 0 &&
            FullPath.Length > Lcb->ExactCaseLinkName.Length)
        {
            TargetNameOffset = FullPath.Length - Lcb->ExactCaseLinkName.Length;
        }

        FsRtlNotifyFullReportChange(Vcb->NotifySync,
                                    &Vcb->NextNotifyIRP,
                                    (PSTRING)&FullPath,
                                    TargetNameOffset,
                                    NULL,
                                    NULL,
                                    Filter,
                                    Action,
                                    NULL);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        NOTHING;
    }
    _SEH2_END;

    UDFReleaseFcb(IrpContext, Fcb);

    if (PathAllocated && FullPath.Buffer)
    {
        ExFreePoolWithTag(FullPath.Buffer, 0);
    }
}
