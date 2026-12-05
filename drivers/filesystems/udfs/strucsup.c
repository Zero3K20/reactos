#include "udffs.h"

// The Bug check file id for this module

#define BugCheckFileId (UDFS_BUG_CHECK_STRUCSUP)

typedef struct _FCB_TABLE_ELEMENT
{

    FILE_ID FileId;
    PFCB Fcb;

} FCB_TABLE_ELEMENT, *PFCB_TABLE_ELEMENT;

/* FatDeleteFcb removes only the FCB it owns. In UDF the generic table
 * is keyed by FileId, so validate the entry before removing it. Caller
 * holds FcbTableMutex and VcbMutex. */
static BOOLEAN
UDFDeleteFcbTable(PIRP_CONTEXT IrpContext, PFCB Fcb)
{
    FCB_TABLE_ELEMENT Key;
    PFCB_TABLE_ELEMENT Entry;

    UNREFERENCED_PARAMETER(IrpContext);
    ASSERT_LOCKED_VCB(Fcb->Vcb);
    Key.FileId = Fcb->FileId;
    Entry = (PFCB_TABLE_ELEMENT)RtlLookupElementGenericTable(&Fcb->Vcb->FcbTable, &Key);
    if (!Entry || Entry->Fcb != Fcb)
        return FALSE;

    return RtlDeleteElementGenericTable(&Fcb->Vcb->FcbTable, &Key);
}

//
// Publish a fully initialized FCB only after the table owns its entry.
// The caller holds the VCB mutex and (except during mount) FcbTableMutex.
// Like FastFAT's construction unwind, failure must leave no published FCB.
//
NTSTATUS
UDFInsertFcbIntoTable(_In_ PIRP_CONTEXT IrpContext, _In_ PFCB Fcb)
{
    FCB_TABLE_ELEMENT Key;
    PFCB_TABLE_ELEMENT Entry;
    BOOLEAN NewElement;

    UNREFERENCED_PARAMETER(IrpContext);
    ASSERT_LOCKED_VCB(Fcb->Vcb);
    ASSERT(!FlagOn(Fcb->FcbState, FCB_STATE_IN_FCB_TABLE));

    Key.FileId = Fcb->FileId;
    Key.Fcb = Fcb;
    Entry = (PFCB_TABLE_ELEMENT)RtlInsertElementGenericTable(&Fcb->Vcb->FcbTable,
                                                            &Key,
                                                            sizeof(Key),
                                                            &NewElement);
    if (Entry == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    // Never replace a different live FCB on a duplicate key.
    if (!NewElement && Entry->Fcb != Fcb)
        return STATUS_OBJECT_NAME_COLLISION;

    SetFlag(Fcb->FcbState, FCB_STATE_IN_FCB_TABLE);
    return STATUS_SUCCESS;
}

static inline PFCB_NONPAGED
UDFAllocateFcbNonpaged()
{
    return (PFCB_NONPAGED)ExAllocateFromNPagedLookasideList(&UdfData.UDFNonPagedFcbLookasideList);
}

// Like FatAllocateFcb, ordinary files and directories share one
// fixed-size paged allocation. The internal bitmap stream remains nonpaged.
static inline PFCB
UDFAllocateFileFcb(VOID)
{
    return (PFCB)ExAllocatePoolWithTag(PagedPool, sizeof(struct FCB), TAG_FCB);
}

static inline PFCB
UDFAllocateBitmapFcb(VOID)
{
    return (PFCB)ExAllocatePoolWithTag(NonPagedPool, sizeof(struct FCB), TAG_FCB);
}

static inline VOID
UDFDeallocateFcbNonpaged(PFCB_NONPAGED FcbNonpaged)
{
    ExFreeToNPagedLookasideList(&UdfData.UDFNonPagedFcbLookasideList, FcbNonpaged);
}

static inline VOID
UDFDeallocateFileFcb(PFCB Fcb)
{
    ExFreePoolWithTag(Fcb, TAG_FCB);
}

PFCB_NONPAGED
UDFCreateFcbNonpaged(_In_ PIRP_CONTEXT IrpContext)

/*++

Routine Description:

    This routine is called to create and initialize the non-paged portion
    of an Fcb.

Arguments:

Return Value:

    PFCB_NONPAGED - Pointer to the created nonpaged Fcb.  NULL if not created.

--*/

{
    PFCB_NONPAGED FcbNonpaged;
    NTSTATUS Status;

    PAGED_CODE();

    //  Allocate the non-paged pool and initialize the various
    //  synchronization objects.

    FcbNonpaged = UDFAllocateFcbNonpaged();
    if (!FcbNonpaged)
        UDFRaiseStatus(IrpContext, STATUS_INSUFFICIENT_RESOURCES);

    RtlZeroMemory(FcbNonpaged, sizeof(struct FCB_NONPAGED));

    FcbNonpaged->NodeTypeCode = UDF_NODE_TYPE_FCB_NONPAGED;
    FcbNonpaged->NodeByteSize = sizeof(struct FCB_NONPAGED);

    Status = ExInitializeResourceLite(&FcbNonpaged->FcbPagingIoResource);
    if (!NT_SUCCESS(Status))
    {
        UDFDeallocateFcbNonpaged(FcbNonpaged);
        UDFRaiseStatus(IrpContext, Status);
    }
    Status = ExInitializeResourceLite(&FcbNonpaged->FcbResource);
    if (!NT_SUCCESS(Status))
    {
        ExDeleteResourceLite(&FcbNonpaged->FcbPagingIoResource);
        UDFDeallocateFcbNonpaged(FcbNonpaged);
        UDFRaiseStatus(IrpContext, Status);
    }
    ExInitializeFastMutex(&FcbNonpaged->FcbMutex);
    ExInitializeFastMutex(&FcbNonpaged->AdvancedFcbHeaderMutex);
    ExInitializeFastMutex(&FcbNonpaged->FcbFastMutex);

    return FcbNonpaged;
}

VOID
UDFDeleteFcbNonpaged(_In_ PIRP_CONTEXT IrpContext, _In_ PFCB_NONPAGED FcbNonpaged)

/*++

Routine Description:

    This routine is called to cleanup the non-paged portion of an Fcb.

Arguments:

    FcbNonpaged - Structure to clean up.

Return Value:

    None

--*/

{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(IrpContext);

    ExDeleteResourceLite(&FcbNonpaged->FcbResource);
    ExDeleteResourceLite(&FcbNonpaged->FcbPagingIoResource);

    UDFDeallocateFcbNonpaged(FcbNonpaged);

    return;
}

VOID
UDFDeleteFcb(_In_opt_ PIRP_CONTEXT IrpContext, _In_ PFCB Fcb)

/*++

Routine Description:

    This routine is called to cleanup and deallocate an Fcb.  We know there
    are no references remaining.  We cleanup any auxilary structures and
    deallocate this Fcb.

    NOTE: Caller should remove FCB from FcbTable before calling this routine
    (typically done by UDFTeardownStructures while holding VCB lock).
    FCB should NOT be in FcbTable when this is called - either it was removed
    by TeardownStructures, or it was never inserted (error path in create).

Arguments:

    IrpContext - Optional IrpContext.

    Fcb - This is the Fcb to deallocate.

Return Value:

    None

--*/

{
    PAGED_CODE();

    UDFPrint(("UDFDeleteFcb: %x\n", Fcb));

    ASSERT_FCB(Fcb);

    // Sanity check the counts.

    NT_ASSERT(Fcb->FcbCleanup == 0);
    NT_ASSERT(Fcb->FcbReference == 0);

    // FCB must NOT be in FcbTable - either TeardownStructures removed it,
    // or it was never inserted (error path before UDFInsertFcbIntoTable).
    NT_ASSERT(!FlagOn(Fcb->FcbState, FCB_STATE_IN_FCB_TABLE));
    NT_ASSERT(!Fcb->MetadataCloseQueued);

    // LCB queues must be empty - all LCBs should be removed during teardown
    NT_ASSERT(IsListEmpty(&Fcb->ParentLcbQueue));
    NT_ASSERT(IsListEmpty(&Fcb->ChildLcbQueue));

    // NOTE: FCB no longer stores FCBName - all names are stored in LCB.
    // No FCBName cleanup needed.

    // Release any Filter Context structures associated with this FCB.
    // Only if FCB was fully initialized (Header.Resource is set by
    // UDFInitializeFCB).

    if (Fcb->Header.Resource)
    {
        FsRtlTeardownPerStreamContexts(&Fcb->Header);
    }

    // FastFAT: tear down the embedded lock before freeing the FCB.
    FsRtlUninitializeFileLock(&Fcb->FileLock);

    // Delete non-paged portion (resources + dealloc).

    UDFDeleteFcbNonpaged(IrpContext, Fcb->FcbNonpaged);

    // Now do the type specific structures.

    switch (Fcb->Header.NodeTypeCode)
    {

        case UDF_NODE_TYPE_INDEX:

            if (Fcb == Fcb->Vcb->RootIndexFcb)
            {

                Fcb->Vcb->RootIndexFcb = NULL;
            }

            break;

        case UDF_NODE_TYPE_DATA:

            if (Fcb == Fcb->Vcb->VolumeDasdFcb)
            {

                Fcb->Vcb->VolumeDasdFcb = NULL;
            }

            break;
    }

    UDFDeallocateFileFcb(Fcb);

    // The counted close has already removed the corresponding VCB hold.
    // A root FCB does not own a user reference; never subtract one here.

    return;
}

/*
    This routine walks through the tree to RootDir & kills all unreferenced
    structures using LCB-based parent traversal.

    StartingFcb must be acquired exclusively by caller.
    This function will acquire locks for parent FCBs as needed.

    The algorithm:
    1. If FcbReference != 0, break (FCB still in use)
    2. Walk ParentLcbQueue to find LCBs with Reference == 0
    3. For each such LCB: remove it and decrement parent's FcbReference/FileInfo->RefCount
    4. If parent's FcbReference goes to 0, recursively tear down parent
    5. Delete the FCB when all LCBs are processed
 */
/* The caller owns the child and its real parent exclusively, with the
 * identity and prefix still published. Never replay an uncertain unlink. */
static NTSTATUS
UDFTeardownDeleteParent(PIRP_CONTEXT IrpContext, PFCB Fcb)
{
    PVCB Vcb = Fcb->Vcb;
    PUDF_FILE_INFO FileInfo = Fcb->FileInfo;
    NTSTATUS Status = UDFVolumeWriteFailureStatus(Vcb);
    NTSTATUS CloseStatus;
    BOOLEAN Completed = FALSE;

    if (!NT_SUCCESS(Status))
        return Status;
    if (FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY))
        return STATUS_MEDIA_WRITE_PROTECTED;
    if (FlagOn(Fcb->FcbState, UDF_FCB_DELETED))
    {
        ClearFlag(Fcb->FcbState, UDF_FCB_TEARDOWN_DELETE_PENDING);
        return STATUS_SUCCESS;
    }

    _SEH2_TRY
    {
        UDFReferenceFile__(FileInfo);
        Status = UDFUnlinkFile__(IrpContext, Vcb, FileInfo, TRUE);
        if (Status == STATUS_PENDING)
            Status = STATUS_IO_DEVICE_ERROR;
        if (NT_SUCCESS(Status))
            SetFlag(Fcb->FcbState, UDF_FCB_DELETED);
        else if (Status != STATUS_CANNOT_DELETE)
            UDFLatchDeleteFailure(Vcb, Status);

        // Exactly one successful reference acquisition, exactly one close.
        CloseStatus = UDFCloseFile__(IrpContext, Vcb, FileInfo);
        if (CloseStatus == STATUS_PENDING)
            CloseStatus = STATUS_IO_DEVICE_ERROR;
        if (!NT_SUCCESS(CloseStatus))
        {
            UDFLatchDeleteFailure(Vcb, CloseStatus);
            if (NT_SUCCESS(Status))
                Status = CloseStatus;
        }
        else if (NT_SUCCESS(Status) || Status == STATUS_CANNOT_DELETE)
        {
            // Some lower delete paths latch failure independently of the
            // returned status. Never clear the quarantine in that case.
            NTSTATUS VolumeStatus = UDFVolumeWriteFailureStatus(Vcb);
            if (NT_SUCCESS(VolumeStatus) &&
                FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY))
                VolumeStatus = STATUS_MEDIA_WRITE_PROTECTED;
            if (NT_SUCCESS(VolumeStatus))
                ClearFlag(Fcb->FcbState, UDF_FCB_TEARDOWN_DELETE_PENDING);
            else if (NT_SUCCESS(Status))
                Status = VolumeStatus;
        }
        Completed = TRUE;
    }
    _SEH2_FINALLY
    {
        // A raising unlink or close may already have modified the disk or
        // consumed the reference. Do not guess or attempt another close.
        if (!Completed)
            UDFLatchDeleteFailure(Vcb, STATUS_IO_DEVICE_ERROR);
    }
    _SEH2_END;
    return Status;
}

_Requires_lock_held_(_Global_critical_region_) VOID UDFTeardownStructures(
    _In_ PIRP_CONTEXT IrpContext,
    _Inout_ PFCB StartingFcb,
    _In_ BOOLEAN Recursive, // TRUE if this is a recursive call (for hard links)
    _Out_ PBOOLEAN RemovedStartingFcb)
{
    PVCB Vcb = StartingFcb->Vcb;
    PFCB CurrentFcb = StartingFcb;
    PFCB ParentFcb = NULL;
    PLCB Lcb;
    PLIST_ENTRY ListLinks;

    BOOLEAN Delete = FALSE;
    BOOLEAN AcquiredCurrentFcb = FALSE;
    BOOLEAN Abort = FALSE;
    BOOLEAN Removed;
    BOOLEAN VcbLocked = FALSE;
    BOOLEAN FcbTableLocked = FALSE;
    BOOLEAN DetachInProgress = FALSE;
    BOOLEAN DetachedCommonFcb = FALSE;

    AdPrint(("UDFTeardownStructures, StartingFcb %p %s\n",
             StartingFcb,
             Recursive ? "Recursive" : "Flat"));

    ASSERT_EXCLUSIVE_FCB(StartingFcb);

    *RemovedStartingFcb = FALSE;

    //
    // If this is not an intentionally recursive call we need to check if this
    // is a layered close and we're already in another instance of teardown.
    //
    if (!Recursive)
    {
        if (FlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_IN_TEARDOWN))
        {
            return;
        }
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_IN_TEARDOWN);
    }

    _SEH2_TRY
    {

        //
        // Loop until we find an Fcb we can't remove.
        //
        do
        {
            /* A deferred parent delete still needs its FE on disk before
             * the last prefix and FCB-table owner are detached. */
            BOOLEAN FinalFlushPending;

            // An interrupted destructive cleanup cannot safely be replayed.
            if (FlagOn(CurrentFcb->FcbState, FCB_STATE_DETACHING))
                break;

            Delete = Delete || FlagOn(CurrentFcb->FcbState, UDF_FCB_TEARDOWN_DELETE_PENDING);
            FinalFlushPending = CurrentFcb->FileInfo &&
                !(CurrentFcb->FcbState & UDF_FCB_DELETED);

            //
            // If the reference count is non-zero then break.
            //
            if (CurrentFcb->FcbReference != 0 || CurrentFcb->FcbCleanup != 0 ||
                CurrentFcb->FcbUserReference != 0)
            {
                break;
            }

            // FatDeleteFcb requires all underlings to be gone. UDF's
            // extra close queue and FI ownership must also be clear before
            // destroying any name links, not just at final table removal.
            if (!IsListEmpty(&CurrentFcb->ChildLcbQueue) ||
                CurrentFcb->MetadataCloseQueued ||
                !CurrentFcb->FileInfo || CurrentFcb->FileInfo->Fcb != CurrentFcb ||
                CurrentFcb->FileInfo->OpenCount || CurrentFcb->FileInfo->RefCount)
            {
                break;
            }

            if (CurrentFcb->FileInfo->Dloc &&
                FlagOn(CurrentFcb->FileInfo->Dloc->FE_Flags, UDF_FE_FLAG_FREE_DEFERRED) &&
                FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY))
                break;

            if (Delete)
                SetFlag(CurrentFcb->FcbState, UDF_FCB_TEARDOWN_DELETE_PENDING);

            //
            // It looks like we have a candidate for removal here.  We
            // will need to walk the list of prefixes (LCBs) and delete them
            // from their parents.  If it turns out that we have multiple
            // parents of this Fcb (hard links), we are going to recursively
            // teardown on each of these.
            //
            for (ListLinks = CurrentFcb->ParentLcbQueue.Flink;
                 ListLinks != &CurrentFcb->ParentLcbQueue;)
            {

                Lcb = CONTAINING_RECORD(ListLinks, struct LCB, ChildFcbLinks);

                ASSERT(Lcb->NodeIdentifier.NodeTypeCode == UDF_NODE_TYPE_LCB);

                //
                // We advance the pointer now because we will be toasting this guy,
                // invalidating whatever is here.
                //
                ListLinks = ListLinks->Flink;

                //
                // We may have multiple parents through hard links.  If the previous parent we
                // dealt with is not the parent of this new Lcb, lets do some work.
                //
                if (ParentFcb != Lcb->ParentFcb)
                {

                    //
                    // We need to deal with the previous parent.  It may now be the case that
                    // we deleted the last child reference and it wants to go away at this point.
                    //
                    if (ParentFcb)
                    {
                        //
                        // It should never be the case that we have to recurse
                        // more than one level on
                        // any teardown since no cross-linkage of directories is possible.
                        //
                        ASSERT(!Recursive);

                        Removed = FALSE;
                        _SEH2_TRY
                        {
                            UDFTeardownStructures(IrpContext, ParentFcb, TRUE, &Removed);
                        }
                        _SEH2_FINALLY
                        {
                            // A recursive teardown can release its starting FCB.
                            // Never release that resource a second time.
                            if (!Removed)
                            {
                                UDFReleaseFcb(IrpContext, ParentFcb);
                            }
                            ParentFcb = NULL;
                        }
                        _SEH2_END;
                    }

                    //
                    // Get this new parent Fcb to work on.
                    //
                    // Never treat a refused acquisition as an owned parent.
                    // Normally the non-IgnoreWait wrapper raises CANT_WAIT.
                    if (!UDFAcquireFcbExclusive(IrpContext, Lcb->ParentFcb, FALSE))
                    {
                        Abort = TRUE;
                        break;
                    }
                    ParentFcb = Lcb->ParentFcb;
                }

                /* A deferred parent delete needs the real parent locked and
                 * the name/table identity intact. Do not guess which FID
                 * to unlink for an ambiguous hard-link owner. */
                if (Delete)
                {
                    if (CurrentFcb->ParentLcbQueue.Flink != &Lcb->ChildFcbLinks ||
                        ListLinks != &CurrentFcb->ParentLcbQueue ||
                        !CurrentFcb->FileInfo->Dloc || !CurrentFcb->FileInfo->ParentFile ||
                        CurrentFcb->FileInfo->ParentFile->Fcb != ParentFcb)
                    {
                        Abort = TRUE;
                        break;
                    }
                    UDFLockVcb(IrpContext, Vcb);
                    VcbLocked = TRUE;
                    if (Lcb->Reference || CurrentFcb->FcbReference || CurrentFcb->FcbCleanup ||
                        CurrentFcb->FcbUserReference || !CurrentFcb->FileInfo ||
                        CurrentFcb->FileInfo->Fcb != CurrentFcb || !CurrentFcb->FileInfo->Dloc ||
                        CurrentFcb->FileInfo->OpenCount || CurrentFcb->FileInfo->RefCount)
                    {
                        Abort = TRUE;
                        break;
                    }
                    UDFUnlockVcb(IrpContext, Vcb);
                    VcbLocked = FALSE;
                    if (UDFDirectoryAppendPending(CurrentFcb->FileInfo) ||
                        FlagOn(CurrentFcb->FileInfo->Dloc->FE_Flags, UDF_FE_FLAG_CACHED_DATA_PENDING) ||
                        !NT_SUCCESS(UDFVolumeWriteFailureStatus(Vcb)))
                    {
                        Abort = TRUE;
                        break;
                    }
                }

                /* The old late flush ran with this parent FCB acquired.
                 * Preserve that lock ordering, but write before detaching
                 * the first name link so a failure still has a retry owner.
                 * VcbMutex is not held during the metadata I/O. */
                if (FinalFlushPending)
                {
                    NTSTATUS FlushStatus = UDFFlushFile__(IrpContext, Vcb, CurrentFcb->FileInfo, 0);
                    if (!NT_SUCCESS(FlushStatus) || FlushStatus == STATUS_PENDING)
                    {
                        UDFReleaseFcb(IrpContext, ParentFcb);
                        ParentFcb = NULL;
                        Abort = TRUE;
                        break;
                    }
                    FinalFlushPending = FALSE;
                }

                if (Delete)
                {
                    UDFLockVcb(IrpContext, Vcb);
                    VcbLocked = TRUE;
                    if (Lcb->Reference || CurrentFcb->FcbReference || CurrentFcb->FcbCleanup ||
                        CurrentFcb->FcbUserReference || !CurrentFcb->FileInfo ||
                        CurrentFcb->FileInfo->Fcb != CurrentFcb || !CurrentFcb->FileInfo->Dloc ||
                        CurrentFcb->FileInfo->OpenCount || CurrentFcb->FileInfo->RefCount ||
                        !IsListEmpty(&CurrentFcb->ChildLcbQueue) || CurrentFcb->MetadataCloseQueued ||
                        !UDFCanRetireFileOwner(Vcb, CurrentFcb->FileInfo, CurrentFcb))
                    {
                        Abort = TRUE;
                        break;
                    }
                    UDFUnlockVcb(IrpContext, Vcb);
                    VcbLocked = FALSE;
                    if (!NT_SUCCESS(UDFTeardownDeleteParent(IrpContext, CurrentFcb)))
                    {
                        Abort = TRUE;
                        break;
                    }
                    Delete = FALSE;
                }

                // Keep the prefix retry owner until the append generation
                // has drained. This helper can wait: call outside VcbMutex.
                if (UDFDirectoryAppendPending(CurrentFcb->FileInfo))
                {
                    Abort = TRUE;
                    break;
                }

                //
                // Lock the Vcb so we can look at references.
                //
                UDFLockVcb(IrpContext, Vcb);
                VcbLocked = TRUE;

                //
                // Now check that the reference counts on the Lcb are zero.
                //
                if (Lcb->Reference != 0 || CurrentFcb->FcbReference != 0 ||
                    CurrentFcb->FcbCleanup != 0 || CurrentFcb->FcbUserReference != 0 ||
                    !IsListEmpty(&CurrentFcb->ChildLcbQueue) ||
                    CurrentFcb->MetadataCloseQueued || !CurrentFcb->FileInfo ||
                    CurrentFcb->FileInfo->Fcb != CurrentFcb ||
                    CurrentFcb->FileInfo->OpenCount || CurrentFcb->FileInfo->RefCount ||
                    !UDFCanRetireStreamOwner(CurrentFcb->FileInfo, CurrentFcb) ||
                    !UDFCanRetireFileOwner(Vcb, CurrentFcb->FileInfo, CurrentFcb) ||
                    (CurrentFcb->FileInfo->Dloc &&
                     (FlagOn(CurrentFcb->FileInfo->Dloc->FE_Flags, UDF_FE_FLAG_CACHED_DATA_PENDING) ||
                      (FlagOn(CurrentFcb->FileInfo->Dloc->FE_Flags, UDF_FE_FLAG_FREE_DEFERRED) &&
                       FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY)))))
                {
                    //
                    // A create is interested in getting in here, so we should
                    // stop right now.
                    //
                    UDFUnlockVcb(IrpContext, Vcb);
                    VcbLocked = FALSE;
                    UDFReleaseFcb(IrpContext, ParentFcb);
                    ParentFcb = NULL;
                    Abort = TRUE;
                    break;
                }

                //
                // Now remove this prefix and drop the references to the parent.
                //
                ASSERT(Lcb->ChildFcb == CurrentFcb);
                ASSERT(Lcb->ParentFcb == ParentFcb);

                AdPrint(("UDFTeardownStructures, removing Lcb %p P %p <-> C %p\n",
                         Lcb,
                         ParentFcb,
                         CurrentFcb));

                //
                // Remove LCB from queues (this frees the LCB)
                //
                UDFRemovePrefix(IrpContext, Lcb);

                //
                // Decrement parent's references,
                // parent refs were incremented in UDFAcquirePrefix when LCB was created)
                //
                NTSTATUS ParentCloseStatus = STATUS_SUCCESS;
                if (ParentFcb->FileInfo)
                {
                    ParentCloseStatus = UDFCloseFile__(IrpContext, Vcb, ParentFcb->FileInfo);
                }
                // A returned close consumes the FI reference even on a
                // writeback error. Balance the LCB's FCB hold once only.
                InterlockedDecrement((PLONG)&ParentFcb->FcbReference);

                UDFUnlockVcb(IrpContext, Vcb);
                VcbLocked = FALSE;
                if (!NT_SUCCESS(ParentCloseStatus) || ParentCloseStatus == STATUS_PENDING)
                {
                    Abort = TRUE;
                    break;
                }
            }

            //
            // Now really leave if we have to.
            //
            if (Abort || Delete)
            {
                // No usable parent prefix: retain the pending owner.
                break;
            }

            /* Root/internal FCBs may have no parent LCB.  Their old final
             * flush also ran without a parent lock. */
            if (FinalFlushPending)
            {
                NTSTATUS FlushStatus = UDFFlushFile__(IrpContext, Vcb, CurrentFcb->FileInfo, 0);
                if (!NT_SUCCESS(FlushStatus) || FlushStatus == STATUS_PENDING)
                    break;
            }

            // UDFDirectoryAppendPending takes its own resource. Do not
            // wait for it under the FCB table or VCB mutex.
            if (CurrentFcb->FileInfo && UDFDirectoryAppendPending(CurrentFcb->FileInfo))
                break;

            //
            // Now make the final check.
            // Lock ordering: FcbTableMutex (outer) before VcbMutex (inner).
            //
            UDFLockFcbTable(IrpContext, Vcb);
            FcbTableLocked = TRUE;
            UDFLockVcb(IrpContext, Vcb);
            VcbLocked = TRUE;

            if (CurrentFcb->FcbReference != 0 || CurrentFcb->FcbCleanup != 0 ||
                CurrentFcb->FcbUserReference != 0)
            {
                //
                // Nope, nothing more to do.  Stop right now.
                //
                UDFUnlockVcb(IrpContext, Vcb);
                VcbLocked = FALSE;
                UDFUnlockFcbTable(IrpContext, Vcb);
                FcbTableLocked = FALSE;

                // Parent release is centralized in the finally block.
                break;
            }

            //
            // This Fcb is toast.  Remove it from the Fcb Table as appropriate and delete.
            // Must happen under the same lock hold where FcbReference==0 was verified,
            // because create.cpp can increment FcbReference under VcbMutex without FCB exclusive.
            //
            // Match UDFCleanUpFile__'s early refusal conditions before
            // removing the published identity. Do not detach another FCB's FI.
            if (!IsListEmpty(&CurrentFcb->ChildLcbQueue) ||
                CurrentFcb->MetadataCloseQueued ||
                !CurrentFcb->FileInfo || CurrentFcb->FileInfo->Fcb != CurrentFcb ||
                CurrentFcb->FileInfo->OpenCount || CurrentFcb->FileInfo->RefCount ||
                !UDFCanRetireStreamOwner(CurrentFcb->FileInfo, CurrentFcb) ||
                !UDFCanRetireFileOwner(Vcb, CurrentFcb->FileInfo, CurrentFcb) ||
                (CurrentFcb->FileInfo->Dloc &&
                 FlagOn(CurrentFcb->FileInfo->Dloc->FE_Flags, UDF_FE_FLAG_CACHED_DATA_PENDING)))
            {
                break;
            }

            if (CurrentFcb->FileInfo->Dloc &&
                FlagOn(CurrentFcb->FileInfo->Dloc->FE_Flags, UDF_FE_FLAG_FREE_DEFERRED) &&
                FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY))
                break;

            // Retain the table entry as a tombstone until FI cleanup has
            // finished. A concurrent lookup must not create a second FCB
            // for this FileId while the old namespace owner is retiring.
            if (FlagOn(CurrentFcb->FcbState, FCB_STATE_IN_FCB_TABLE) &&
                UDFLookupFcbTable(IrpContext, Vcb, CurrentFcb->FileId) != CurrentFcb)
                break;

            SetFlag(CurrentFcb->FcbState, FCB_STATE_DETACHING);
            DetachInProgress = TRUE;
            DetachedCommonFcb = CurrentFcb->FileInfo->Dloc &&
                                CurrentFcb->FileInfo->Dloc->CommonFcb == CurrentFcb;
            CurrentFcb->FileInfo->Fcb = NULL;
            if (DetachedCommonFcb)
                CurrentFcb->FileInfo->Dloc->CommonFcb = NULL;

            UDFUnlockVcb(IrpContext, Vcb);
            VcbLocked = FALSE;
            UDFUnlockFcbTable(IrpContext, Vcb);
            FcbTableLocked = FALSE;

            if (CurrentFcb->FileInfo)
            {

                if (CurrentFcb->FcbState & UDF_FCB_DELETED)
                {
                    // File is already deleted - clear Modified flags without flushing to disk.
                    // The deletion was already written in cleanup.cpp via UDFUnlinkFile__.
                    // Any pending modifications are irrelevant for deleted files.
                    PUDF_FILE_INFO FileInfo = CurrentFcb->FileInfo;
                    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;
                    if (Dloc)
                    {
                        Dloc->FE_Flags &= ~UDF_FE_FLAG_FE_MODIFIED;
                        Dloc->DataLoc.Modified = FALSE;
                        Dloc->DataLoc.Flags &= ~EXTENT_FLAG_PREALLOCATED;
                        Dloc->AllocLoc.Modified = FALSE;
                        Dloc->FELoc.Modified = FALSE;
                    }
                    // Also clear FI_Modified flag in parent's DirIndex
                    if (FileInfo->ParentFile && FileInfo->ParentFile->Dloc)
                    {
                        PDIR_INDEX_ITEM DirNdx =
                            UDFDirIndex(FileInfo->ParentFile->Dloc->DirIndex, FileInfo->Index);
                        if (DirNdx)
                        {
                            DirNdx->FI_Flags &= ~UDF_FI_FLAG_FI_MODIFIED;
                        }
                    }
                }

                // check if we should try to delete Parent for the next time
                if (CurrentFcb->FcbState & UDF_FCB_DELETE_PARENT)
                {
                    Delete = TRUE;
                }

                // FILEINFO and DLOC have separate lifetimes.  Cleanup can
                // detach this FileInfo while retaining a Dloc shared by other
                // links.  That still releases this FCB; restoring its already
                // detached FileInfo would leave a NULL Dloc for a later close.
                ULONG CleanupResult = UDFCleanUpFile__(Vcb, CurrentFcb->FileInfo);
                if (CleanupResult & UDF_FREE_FILEINFO)
                {

                    // FI cleanup has consumed the namespace ownership. Now
                    // remove the tombstone under the publication locks. On
                    // refusal retain it and quarantine the volume; never
                    // republish an FI whose Dloc may already be gone.
                    UDFLockFcbTable(IrpContext, Vcb);
                    FcbTableLocked = TRUE;
                    UDFLockVcb(IrpContext, Vcb);
                    VcbLocked = TRUE;
                    if (CurrentFcb->FcbReference || CurrentFcb->FcbCleanup ||
                        CurrentFcb->FcbUserReference)
                        break;
                    if (FlagOn(CurrentFcb->FcbState, FCB_STATE_IN_FCB_TABLE))
                    {
                        if (!UDFDeleteFcbTable(IrpContext, CurrentFcb))
                            break;
                        ClearFlag(CurrentFcb->FcbState, FCB_STATE_IN_FCB_TABLE);
                    }
                    UDFUnlockVcb(IrpContext, Vcb);
                    VcbLocked = FALSE;
                    UDFUnlockFcbTable(IrpContext, Vcb);
                    FcbTableLocked = FALSE;

                    AdPrint(("UDFTeardownStructures, deleting Fcb %p\n", CurrentFcb));

                    // Release the exclusive FCB lock before deleting the FCB.
                    PFCB FcbToFree = CurrentFcb;
                    PUDF_FILE_INFO FileInfoToFree = FcbToFree->FileInfo;
                    FcbToFree->ParentFcb = NULL;
                    UDFReleaseFcb(IrpContext, FcbToFree);
                    if (FcbToFree == StartingFcb)
                    {
                        *RemovedStartingFcb = TRUE;
                    }
                    CurrentFcb = NULL;
                    AcquiredCurrentFcb = FALSE;
                    UDFDeleteFcb(IrpContext, FcbToFree);
                    MyFreePool__(FileInfoToFree);
                    DetachInProgress = FALSE;

                    // Move to the parent Fcb, transferring its acquired lock.
                    CurrentFcb = ParentFcb;
                    ParentFcb = NULL;
                    AcquiredCurrentFcb = TRUE;
                }
                else
                {
                    // Cleanup refused: retain the tombstone and restore
                    // backpointers under the same publication locks. The
                    // finally block quarantines this potentially partial FI.
                    UDFLockFcbTable(IrpContext, Vcb);
                    FcbTableLocked = TRUE;
                    UDFLockVcb(IrpContext, Vcb);
                    VcbLocked = TRUE;
                    if (!CurrentFcb->FileInfo->Fcb)
                        CurrentFcb->FileInfo->Fcb = CurrentFcb;
                    if (DetachedCommonFcb && CurrentFcb->FileInfo->Dloc &&
                        !CurrentFcb->FileInfo->Dloc->CommonFcb)
                    {
                        CurrentFcb->FileInfo->Dloc->CommonFcb = CurrentFcb;
                    }

                    // StartingFcb remains owned by the caller. Do not report
                    // removal just because cleanup could not detach FileInfo.
                    break;
                }
            }
            else
            {
                // No deletion: keep the caller's starting resource held.
                break;
            }

        } while (CurrentFcb != NULL);
    }
    _SEH2_FINALLY
    {

        //
        // If the table/FI removal or final free was interrupted, the
        // VCB must not be destroyed just because the table is empty.
        // Never dereference CurrentFcb here: deletion may have freed it.
        if (DetachInProgress)
        {
            Vcb->FcbDetachFailed = TRUE;
            UDFLatchDeleteFailure(Vcb, STATUS_IO_DEVICE_ERROR);
        }
        // FatCommonClose-style resource unwind, in reverse acquisition order.
        if (VcbLocked)
        {
            UDFUnlockVcb(IrpContext, Vcb);
        }
        if (FcbTableLocked)
        {
            UDFUnlockFcbTable(IrpContext, Vcb);
        }
        if (ParentFcb != NULL)
        {
            UDFReleaseFcb(IrpContext, ParentFcb);
        }

        // Release the current Fcb if we have acquired it.
        //
        if (AcquiredCurrentFcb && (CurrentFcb != NULL))
        {
            UDFReleaseFcb(IrpContext, CurrentFcb);
        }

        //
        // Clear the teardown flag.
        //
        if (!Recursive)
        {
            ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_IN_TEARDOWN);
        }
    }
    _SEH2_END;

    AdPrint(("UDFTeardownStructures, RemovedStartingFcb -> %c\n", *RemovedStartingFcb ? 'T' : 'F'));

} // end UDFTeardownStructures()

PFCB
UDFLookupFcbTable(_In_ PIRP_CONTEXT IrpContext, _In_ PVCB Vcb, _In_ FILE_ID FileId)

/*++

Routine Description:

    This routine will look through the Fcb table looking for a matching
    entry.

Arguments:

    Vcb - Vcb for this volume.

    FileId - This is the key value to use for the search.

Return Value:

    PFCB - A pointer to the matching entry or NULL otherwise.

--*/

{
    FCB_TABLE_ELEMENT Key;
    PFCB_TABLE_ELEMENT Hit;
    PFCB ReturnFcb = NULL;

    PAGED_CODE();

    Key.FileId = FileId;

    Hit = (PFCB_TABLE_ELEMENT)RtlLookupElementGenericTable(&Vcb->FcbTable, &Key);

    if (Hit != NULL)
    {

        ReturnFcb = Hit->Fcb;
    }

    return ReturnFcb;

    UNREFERENCED_PARAMETER(IrpContext);
}

PFCB
UDFGetNextFcb(_In_ PIRP_CONTEXT IrpContext, _In_ PVCB Vcb, _In_ PVOID *RestartKey)

/*++

Routine Description:

    This routine will enumerate through all of the Fcb's in the Fcb table.

Arguments:

    Vcb - Vcb for this volume.

    RestartKey - This value is used by the table package to maintain
        its position in the enumeration.  It is initialized to NULL
        for the first search.

Return Value:

    PFCB - A pointer to the next fcb or NULL if the enumeration is
        completed

--*/

{
    PFCB Fcb;

    PAGED_CODE();

    UNREFERENCED_PARAMETER(IrpContext);

    // Lookup retains retiring identities to prevent duplicate publication;
    // enumeration must not pin or dereference a partially retired FI.
    do
    {
        PFCB_TABLE_ELEMENT Entry = (PFCB_TABLE_ELEMENT)
            RtlEnumerateGenericTableWithoutSplaying(&Vcb->FcbTable, RestartKey);
        if (!Entry)
            return NULL;
        Fcb = Entry->Fcb;
    } while (FlagOn(Fcb->FcbState, FCB_STATE_DETACHING));

    return Fcb;
}

/*************************************************************************
*
* Function: UDFCreateFcb()
*
* Description:
*   Allocate a new FCB structure to represent an open on-disk object.
*   Also initialize the FCB structure to NULL.
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: A pointer to the FCB structure OR NULL.
*
*************************************************************************/

PFCB
UDFCreateFcb(_In_ PIRP_CONTEXT IrpContext,
             _In_ FILE_ID FileId,
             _In_ NODE_TYPE_CODE NodeTypeCode,
             _Out_opt_ PBOOLEAN FcbExisted)

/*++

Routine Description:

    This routine is called to find the Fcb for the given FileId.  We will
    look this up first in the Fcb table and if not found we will create
    an Fcb.  We don't initialize it or insert it into the FcbTable in this
    routine.

    This routine is called while the Vcb is locked.

Arguments:

    FileId - This is the Id for the target Fcb.

    NodeTypeCode - Node type for this Fcb if we need to create.

    FcbExisted - If specified, we store whether the Fcb existed.

Return Value:

    PFCB - The Fcb found in the table or created if needed.

--*/

{
    PFCB NewFcb = NULL;
    PFILE_LOCK UnwindFileLock = NULL;
    BOOLEAN LocalFcbExisted;
    BOOLEAN AllocatedFcb = FALSE;

    PAGED_CODE();

    _SEH2_TRY
    {
        _SEH2_TRY
        {

            // Use the local boolean if one was not passed in.

            if (!ARGUMENT_PRESENT(FcbExisted))
            {

                FcbExisted = &LocalFcbExisted;
            }

            // Maybe this is already in the table.

            NewFcb = UDFLookupFcbTable(IrpContext, IrpContext->Vcb, FileId);

            // If not then create the Fcb is requested by our caller.

            if (NewFcb == NULL)
            {

                // FatAllocateFcb uses the same full-sized object for both
                // FCB and DCB. Preserve UDF's distinct node type values.
                if (NodeTypeCode != UDF_NODE_TYPE_INDEX && NodeTypeCode != UDF_NODE_TYPE_DATA)
                    UDFBugCheck(0, 0, 0);
                NewFcb = UDFAllocateFileFcb();
                if (!NewFcb)
                    UDFRaiseStatus(IrpContext, STATUS_INSUFFICIENT_RESOURCES);
                AllocatedFcb = TRUE;
                RtlZeroMemory(NewFcb, sizeof(struct FCB));
                NewFcb->NodeIdentifier.NodeByteSize = sizeof(struct FCB);

                // Now do the common initialization.

                NewFcb->NodeIdentifier.NodeTypeCode = NodeTypeCode;

                NewFcb->Vcb = IrpContext->Vcb;
                NewFcb->FileId = FileId;

                // A failed root-directory open can delete this FCB before
                // UDFInitializeFCB.  Its teardown requires valid empty queues.
                InitializeListHead(&NewFcb->ParentLcbQueue);
                InitializeListHead(&NewFcb->ChildLcbQueue);

                //  Now create the non-paged section object.

                NewFcb->FcbNonpaged = UDFCreateFcbNonpaged(IrpContext);

                // FastFAT initializes the record once at FCB construction.
                FsRtlInitializeFileLock(&NewFcb->FileLock, NULL, NULL);
                UnwindFileLock = &NewFcb->FileLock;

                *FcbExisted = FALSE;
            }
            else
            {

                *FcbExisted = TRUE;
            }
        }
        _SEH2_FINALLY
        {

            if (_SEH2_AbnormalTermination() && AllocatedFcb)
            {

                if (UnwindFileLock != NULL)
                    FsRtlUninitializeFileLock(UnwindFileLock);

                if (NewFcb && NewFcb->FcbNonpaged)
                {

                    UDFDeleteFcbNonpaged(IrpContext, NewFcb->FcbNonpaged);
                }

                // One matching paged-pool deallocator for both node types.
                if (NewFcb)
                    UDFDeallocateFileFcb(NewFcb);
            }
        }
        _SEH2_END;

    }
    _SEH2_EXCEPT(_SEH2_GetExceptionCode() == STATUS_INSUFFICIENT_RESOURCES ?
                 EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        // The public callers use a NULL result for resource exhaustion.
        // Do not leave a raised status in the context after handling it.
        IrpContext->ExceptionStatus = STATUS_SUCCESS;
        *FcbExisted = FALSE;
        NewFcb = NULL;
    }
    _SEH2_END;

    return NewFcb;
}

/*************************************************************************
*
* Function: UDFInitializeFCB()
*
* Description:
*   Initialize a new FCB structure and also the sent-in file object
*   (if supplied)
*
* Expected Interrupt Level (for execution) :
*
*  IRQL_PASSIVE_LEVEL
*
* Return Value: None
*
*************************************************************************/
NTSTATUS
UDFInitializeFCB(IN PFCB Fcb,    // FCB structure to be initialized
                 IN PVCB Vcb,    // logical volume (VCB) pointer
                 IN ULONG Flags) // is this a file/directory, etc.
{
    ASSERT_LOCKED_VCB(Vcb);

    // Fill NT required Fcb part

    ASSERT(!Fcb->Header.Resource);
    Fcb->Header.Resource = &Fcb->FcbNonpaged->FcbResource;
    Fcb->Header.PagingIoResource = &Fcb->FcbNonpaged->FcbPagingIoResource;
    FsRtlSetupAdvancedHeader(&Fcb->Header, &Fcb->FcbNonpaged->AdvancedFcbHeaderMutex);

    Fcb->FcbState = Flags;

    // NOTE: FCB is NOT added to FcbTable here.
    // Caller is responsible for calling UDFInsertFcbIntoTable after
    // FCB is fully initialized.

    // initialize the various list heads
    InitializeListHead(&Fcb->ParentLcbQueue);
    InitializeListHead(&Fcb->ChildLcbQueue);

    // Splay tree roots for fast child lookup by name
    Fcb->ExactCaseRoot = NULL;
    Fcb->IgnoreCaseRoot = NULL;
    Fcb->ShortNameRoot = NULL;

    Fcb->FcbReference = 0;
    Fcb->FcbCleanup = 0;

    // Initialize file name cache synchronization
    Fcb->FcbLockThread = NULL;
    Fcb->FcbLockCount = 0;

    Fcb->Vcb = Vcb;

    return STATUS_SUCCESS;
} // end UDFInitializeFCB()

RTL_GENERIC_COMPARE_RESULTS
NTAPI /* ReactOS Change: GCC Does not support STDCALL by default */
UDFFcbTableCompare(_In_ PRTL_GENERIC_TABLE FcbTable, _In_ PVOID Fid1, _In_ PVOID Fid2)

/*++

Routine Description:

    This routine is the Cdfs compare routine called by the generic table package.
    If will compare the two File Id values and return a comparison result.

Arguments:

    FcbTable - This is the table being searched.

    Fid1 - First key value.

    Fid2 - Second key value.

Return Value:

    RTL_GENERIC_COMPARE_RESULTS - The results of comparing the two
        input structures

--*/

{
    FILE_ID Id1, Id2;
    PAGED_CODE();

    Id1 = *((FILE_ID UNALIGNED *)Fid1);
    Id2 = *((FILE_ID UNALIGNED *)Fid2);

    if (Id1.QuadPart < Id2.QuadPart)
    {

        return GenericLessThan;
    }
    else if (Id1.QuadPart > Id2.QuadPart)
    {

        return GenericGreaterThan;
    }
    else
    {

        return GenericEqual;
    }

    UNREFERENCED_PARAMETER(FcbTable);
}

PVOID
NTAPI /* ReactOS Change: GCC Does not support STDCALL by default */
UDFAllocateFcbTable(_In_ PRTL_GENERIC_TABLE FcbTable, _In_ CLONG ByteSize)

/*++

Routine Description:

    This is a generic table support routine to allocate memory

Arguments:

    FcbTable - Supplies the generic table being used

    ByteSize - Supplies the number of bytes to allocate

Return Value:

    PVOID - Returns a pointer to the allocated data

--*/

{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(FcbTable);

    // RtlInsertElementGenericTable uses NULL to report allocation failure.
    // FsRtlAllocatePoolWithTag raises instead, bypassing that status path.
    return ExAllocatePoolWithTag(PagedPool, ByteSize, TAG_FCB_TABLE);
}

VOID NTAPI /* ReactOS Change: GCC Does not support STDCALL by default */
UDFDeallocateFcbTable(_In_ PRTL_GENERIC_TABLE FcbTable,
                      _In_ __drv_freesMem(Mem) _Post_invalid_ PVOID Buffer)
/*++

Routine Description:

    This is a generic table support routine that deallocates memory

Arguments:

    FcbTable - Supplies the generic table being used

    Buffer - Supplies the buffer being deallocated

Return Value:

    None.

--*/

{
    PAGED_CODE();

    UDFFreePool(&Buffer);

    UNREFERENCED_PARAMETER(FcbTable);
}

/*************************************************************************
*
* Function: UDFInitializeVCB()
*
* Description:
*   Perform the initialization for a VCB structure.
*
* Expected Interrupt Level (for execution) :
*
*   IRQL PASSIVE_LEVEL
*
* Return Value: status
*
*************************************************************************/
VOID
UDFInitializeVCB(_In_ PIRP_CONTEXT IrpContext,
                 _Inout_ PVCB Vcb,
                 _In_ PDEVICE_OBJECT TargetDeviceObject,
                 _In_ PVPB Vpb,
                 _In_ PDISK_GEOMETRY DiskGeometry,
                 _In_ ULONG MediaChangeCount)
{
    // Track only initialized resources for FastFAT-style abnormal unwind.
    PERESOURCE Resources[] = {
        &Vcb->VcbResource, &Vcb->BitMapResource1, &Vcb->MetadataGrowResource,
        &Vcb->CowResource, &Vcb->DlocResource, &Vcb->DlocResource2,
        &Vcb->PreallocResource
    };
    ULONG InitializedResources = 0;
    NTSTATUS Status;

    PAGED_CODE();

    // We start by first zeroing out all of the VCB, this will guarantee
    // that any stale data is wiped clean.

    RtlZeroMemory(Vcb, sizeof(struct VCB));

    // Set the proper node type code and node byte size.

    Vcb->NodeIdentifier.NodeTypeCode = UDF_NODE_TYPE_VCB;
    Vcb->NodeIdentifier.NodeByteSize = sizeof(struct VCB);

    // Initialize the notify sync mutex. FsRtlNotifyInitializeSync can raise.

    FsRtlNotifyInitializeSync(&Vcb->NotifySync);

    _SEH2_TRY
    {

        while (InitializedResources < RTL_NUMBER_OF(Resources))
        {
            Status = ExInitializeResourceLite(Resources[InitializedResources]);
            if (!NT_SUCCESS(Status))
                UDFRaiseStatus(IrpContext, Status);
            ++InitializedResources;
        }
        KeInitializeSpinLock(&Vcb->CowDataLock);
        ExInitializeFastMutex(&Vcb->VcbMutex);
        ExInitializeFastMutex(&Vcb->FcbTableMutex);

        // Initialize the generic Fcb Table.

        RtlInitializeGenericTable(&Vcb->FcbTable,
                                  (PRTL_GENERIC_COMPARE_ROUTINE)UDFFcbTableCompare,
                                  (PRTL_GENERIC_ALLOCATE_ROUTINE)UDFAllocateFcbTable,
                                  (PRTL_GENERIC_FREE_ROUTINE)UDFDeallocateFcbTable,
                                  NULL);

        // Pick up a VPB right now so we know we can pull this filesystem stack
        // off of the storage stack on demand.  This can raise - if it does,
        // uninitialize the notify structures before returning.

        Vcb->SwapVpb = (PVPB)FsRtlAllocatePoolWithTag(NonPagedPoolNx, sizeof(VPB), TAG_VPB);

        RtlZeroMemory(Vcb->SwapVpb, sizeof(VPB));

        // We know the target device object.
        // Note that this is not neccessarily a pointer to the actual
        // physical/virtual device on which the logical volume should
        // be mounted. This is actually a pointer to either the actual
        // (real) device or to any device object that may have been
        // attached to it. Any IRPs that we send down should be sent to this
        // device object. However, the "real" physical/virtual device object
        // on which we perform our mount operation can be determined from the
        // RealDevice field in the VPB sent to us.
        Vcb->TargetDeviceObject = TargetDeviceObject;

        // We also have the VPB pointer. This was obtained from the
        // Parameters.MountVolume.Vpb field in the current I/O stack location
        // for the mount IRP.
        Vcb->Vpb = Vpb;

        //  Set the removable media flag based on the real device's
        //  characteristics
        if (Vpb->RealDevice->Characteristics & FILE_REMOVABLE_MEDIA)
        {

            Vcb->VcbState |= VCB_STATE_REMOVABLE_MEDIA;
        }

        // Initialize the list anchor (head) for some lists in this VCB.
        InitializeListHead(&Vcb->NextNotifyIRP);

        // Intilize FCB for this VCB

        // Refererence the Vcb for two reasons.  The first is a reference
        // that prevents the Vcb from going away on the last close unless
        // dismount has already occurred.  The second is to make sure
        // we don't go into the dismount path on any error during mount
        // until we get to the Mount cleanup.

        Vcb->VcbResidualReference = 1; // mount lifetime hold
        Vcb->VcbResidualUserReference = 0;

        Vcb->VcbReference = 2;
        Vcb->MountReferenceHeld = TRUE;
        Vcb->MountInProgressReferenceHeld = TRUE;

        // Create a stream file object for this volume.
        //Vcb->PtrStreamFileObject = IoCreateStreamFileObject(NULL,
        //                                            Vcb->Vpb->RealDevice);
        //ASSERT(Vcb->PtrStreamFileObject);

        // Initialize some important fields in the newly created file object.
        //Vcb->PtrStreamFileObject->FsContext = (PVOID)Vcb;
        //Vcb->PtrStreamFileObject->FsContext2 = NULL;
        //Vcb->PtrStreamFileObject->SectionObjectPointer = &(Vcb->SectionObject);

        //Vcb->PtrStreamFileObject->Vpb = PtrVPB;

        // Insert this Vcb record on the CdData.VcbQueue.

        ASSERT_EXCLUSIVE_CDDATA;
        InsertTailList(&(UdfData.VcbQueue), &(Vcb->VcbLinks));

        // Initialize caching for the stream file object.
        //CcInitializeCacheMap(Vcb->PtrStreamFileObject, (PCC_FILE_SIZES)(&(Vcb->AllocationSize)),
        //                            TRUE,       // We will use pinned access.
        //                            &(UDFGlobalData.CacheMgrCallBacks), Vcb);

        Vcb->SectorSize = DiskGeometry->BytesPerSector;
        Vcb->SectorShift = UDFHighBit(DiskGeometry->BytesPerSector);
        Vcb->MediaChangeCount = MediaChangeCount;
    }
    _SEH2_FINALLY
    {

        if (_SEH2_AbnormalTermination())
        {

            UDFFreePool((PVOID *)&Vcb->SwapVpb);
            while (InitializedResources != 0)
                ExDeleteResourceLite(Resources[--InitializedResources]);
            FsRtlNotifyUninitializeSync(&Vcb->NotifySync);
        }
    }
    _SEH2_END;
} // end UDFInitializeVCB()

// Publish the directory owner before opening it. A failure after Dloc
// attachment is not a normal closeable reference (the engine may still
// own initialization state). Only an isolated returned failure is freed.
static NTSTATUS
UDFOpenMountDirectory(PIRP_CONTEXT IrpContext, PVCB Vcb, lb_addr *Location,
                      PUDF_FILE_INFO *Slot, ULONG Bit)
{
    NTSTATUS Status;
    PUDF_FILE_INFO FileInfo;

    if (*Slot || FlagOn(Vcb->ResidualStreamClosed | Vcb->ResidualStreamFailed, Bit))
        return STATUS_FILE_CORRUPT_ERROR;
    FileInfo = (PUDF_FILE_INFO)MyAllocatePool__(NonPagedPool, sizeof(UDF_FILE_INFO));
    if (!FileInfo)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(FileInfo, sizeof(UDF_FILE_INFO));
    *Slot = FileInfo;
    SetFlag(Vcb->ResidualStreamClosed, Bit);
    SetFlag(Vcb->ResidualStreamFailed, Bit);
    Status = UDFOpenRootFile__(IrpContext, Vcb, Location, FileInfo);
    if (Status == STATUS_PENDING)
        return STATUS_IO_DEVICE_ERROR;
    if (!NT_SUCCESS(Status))
    {
        if (FileInfo->Dloc || FileInfo->RefCount || FileInfo->OpenCount)
            return Status;
        MyFreePool__(FileInfo);
        *Slot = NULL;
    }
    ClearFlag(Vcb->ResidualStreamClosed, Bit);
    ClearFlag(Vcb->ResidualStreamFailed, Bit);
    return Status;
}

// UDFOpenFile__ can publish a partial FI before returning an error, or
// consume an existing reference before publishing it on success. Do not
// reuse the slot for an alternate name unless the prior lookup was empty.
static NTSTATUS
UDFOpenMountStream(PIRP_CONTEXT IrpContext, PVCB Vcb, PUNICODE_STRING Name,
                   PUDF_FILE_INFO Directory, PUDF_FILE_INFO *Slot, ULONG Bit)
{
    NTSTATUS Status;

    if (*Slot || FlagOn(Vcb->ResidualStreamClosed | Vcb->ResidualStreamFailed, Bit))
        return STATUS_FILE_CORRUPT_ERROR;
    SetFlag(Vcb->ResidualStreamClosed, Bit);
    SetFlag(Vcb->ResidualStreamFailed, Bit);
    Status = UDFOpenFile__(IrpContext, Vcb, FALSE, TRUE, Name, Directory, Slot, NULL);
    if (Status == STATUS_PENDING)
        return STATUS_IO_DEVICE_ERROR;
    if (NT_SUCCESS(Status) && !*Slot)
        return STATUS_FILE_CORRUPT_ERROR;
    if (!NT_SUCCESS(Status) && *Slot)
        return Status == STATUS_OBJECT_NAME_NOT_FOUND ? STATUS_FILE_CORRUPT_ERROR : Status;
    ClearFlag(Vcb->ResidualStreamClosed, Bit);
    ClearFlag(Vcb->ResidualStreamFailed, Bit);
    return Status;
}

NTSTATUS
UDFCompleteMount(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb)
{
    NTSTATUS Status;
    UNICODE_STRING LocalPath;
    ULONG LastSector = 0;
    BOOLEAN UnlockVcb = FALSE;
    FILE_ID FileId;
    RtlZeroMemory(&FileId, sizeof(FILE_ID));

    PAGED_CODE();

    UDFPrint(("UDFCompleteMount:\n"));

    // Use a try-finally to facilitate cleanup.

    _SEH2_TRY
    {

        Vcb->ZBuffer =
            (PCHAR)DbgAllocatePoolWithTag(NonPagedPool, max(Vcb->SectorSize, PAGE_SIZE), 'zNWD');

        if (!Vcb->ZBuffer)
        {

            try_return(Status = STATUS_INSUFFICIENT_RESOURCES);
        }

        RtlZeroMemory(Vcb->ZBuffer, Vcb->SectorSize);

        // Create the root index and reference it in the Vcb.

        Vcb->RootIndexFcb = UDFCreateFcb(IrpContext, FileId, UDF_NODE_TYPE_INDEX, NULL);

        if (!Vcb->RootIndexFcb)
        {

            try_return(Status = STATUS_INSUFFICIENT_RESOURCES);
        }

        //  Create the File id by hand for this Fcb.

        Vcb->RootIndexFcb->FileId = UdfGetFidFromLbAddr(Vcb->RootLbAddr);
        SetFlag(Vcb->RootIndexFcb->FileId.HighPart, FID_DIR_MASK);

        UDFPrint(("UDFCompleteMount: open Root Dir\n"));
        Status = UDFOpenMountDirectory(IrpContext, Vcb, &Vcb->RootLbAddr,
                                       &Vcb->RootIndexFcb->FileInfo, 128);
        if (!NT_SUCCESS(Status))
        {
            if (!FlagOn(Vcb->ResidualStreamFailed, 128))
            {
                SetFlag(Vcb->ResidualStreamFailed, 128);
                UDFDeleteFcb(IrpContext, Vcb->RootIndexFcb);
                ClearFlag(Vcb->ResidualStreamFailed, 128);
            }
            try_return(Status);
        }

        // Protect the opened reference until FCB publication and its counted
        // hold complete. An exception here leaves an owned, quarantined root.
        SetFlag(Vcb->ResidualStreamFailed, 128);
        Vcb->RootIndexFcb->FileInfo->Fcb = Vcb->RootIndexFcb;

        if (!Vcb->RootIndexFcb->FileInfo->Dloc->CommonFcb)
        {
            Vcb->RootIndexFcb->FileInfo->Dloc->CommonFcb = Vcb->RootIndexFcb;
        }

        UDFLockVcb(IrpContext, Vcb);
        UnlockVcb = TRUE;

        Status =
            UDFInitializeFCB(Vcb->RootIndexFcb, Vcb, UDF_FCB_ROOT_DIRECTORY | UDF_FCB_DIRECTORY);

        if (NT_SUCCESS(Status))
            Status = UDFInsertFcbIntoTable(IrpContext, Vcb->RootIndexFcb);
        if (!NT_SUCCESS(Status))
        {
            PUDF_FILE_INFO FileInfo = Vcb->RootIndexFcb->FileInfo;
            PFCB Fcb = Vcb->RootIndexFcb;

            FileInfo->Fcb = NULL;
            if (FileInfo->Dloc->CommonFcb == Fcb)
                FileInfo->Dloc->CommonFcb = NULL;
            // No system FCB reference has been charged yet. Keep its owner
            // published until the FI close and cleanup actually succeed.
            UDFUnlockVcb(IrpContext, Vcb);
            UnlockVcb = FALSE;

            ClearFlag(Vcb->ResidualStreamFailed, 128);
            if (UDFCloseResidualStream(IrpContext, Vcb, &Fcb->FileInfo, 128))
            {
                SetFlag(Vcb->ResidualStreamFailed, 128);
                UDFDeleteFcb(IrpContext, Fcb);
                ClearFlag(Vcb->ResidualStreamFailed, 128);
            }
            else
                SetFlag(Vcb->ResidualStreamFailed, 128);
            try_return(Status);
        }

        // this is a part of UDF_RESIDUAL_REFERENCE
        UDFIncrementReferenceCounts(IrpContext, Vcb->RootIndexFcb, 1, 0);
        Vcb->RootReferenceHeld = TRUE;
        Vcb->VcbResidualReference++;
        Vcb->RootIndexFcb->FcbCleanup = 1;
        ClearFlag(Vcb->ResidualStreamFailed, 128);

        UDFGetFileXTime(Vcb->RootIndexFcb->FileInfo,
                        &(Vcb->RootIndexFcb->CreationTime.QuadPart),
                        &(Vcb->RootIndexFcb->LastAccessTime.QuadPart),
                        &(Vcb->RootIndexFcb->ChangeTime.QuadPart),
                        &(Vcb->RootIndexFcb->LastWriteTime.QuadPart));

        if (Vcb->SysStreamLbAddr.logicalBlockNum)
        {
            Status = UDFOpenMountDirectory(IrpContext, Vcb, &Vcb->SysStreamLbAddr,
                                           &Vcb->SysSDirFileInfo, 64);
            if (!NT_SUCCESS(Status))
                try_return(Status);
            Vcb->SysSDirFileInfo->Dloc->DataLoc.Flags |= EXTENT_FLAG_VERIFY;
        }

        // Some media put the non-allocatable space stream in the root.
        // Only a clean name miss permits trying an alternate location.
        RtlInitUnicodeString(&LocalPath, UDF_FN_NON_ALLOCATABLE);
        Status = UDFOpenMountStream(IrpContext, Vcb, &LocalPath,
                                    Vcb->RootIndexFcb->FileInfo, &Vcb->NonAllocFileInfo, 1);
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
        {
            RtlInitUnicodeString(&LocalPath, UDF_FN_NON_ALLOCATABLE_2);
            Status = UDFOpenMountStream(IrpContext, Vcb, &LocalPath,
                                        Vcb->RootIndexFcb->FileInfo, &Vcb->NonAllocFileInfo, 1);
        }
        if (NT_SUCCESS(Status))
        {
            UDFMarkSpaceAsXXX(Vcb, Vcb->NonAllocFileInfo->Dloc,
                              Vcb->NonAllocFileInfo->Dloc->DataLoc.Mapping, AS_USED);
            UDFDirIndex(UDFGetDirIndexByFileInfo(Vcb->NonAllocFileInfo),
                        Vcb->NonAllocFileInfo->Index)->FI_Flags |= UDF_FI_FLAG_FI_INTERNAL;
        }
        else if (Status == STATUS_OBJECT_NAME_NOT_FOUND && Vcb->SysSDirFileInfo)
        {
            RtlInitUnicodeString(&LocalPath, UDF_SN_NON_ALLOCATABLE);
            Status = UDFOpenMountStream(IrpContext, Vcb, &LocalPath,
                                        Vcb->SysSDirFileInfo, &Vcb->NonAllocFileInfo, 1);
            if (NT_SUCCESS(Status))
                UDFMarkSpaceAsXXX(Vcb, Vcb->NonAllocFileInfo->Dloc,
                                  Vcb->NonAllocFileInfo->Dloc->DataLoc.Mapping, AS_USED);
        }
        if (!NT_SUCCESS(Status) && Status != STATUS_OBJECT_NAME_NOT_FOUND)
            try_return(Status);

        if (Vcb->SysSDirFileInfo)
        {
            RtlInitUnicodeString(&LocalPath, UDF_SN_UID_MAPPING);
            Status = UDFOpenMountStream(IrpContext, Vcb, &LocalPath,
                                        Vcb->SysSDirFileInfo, &Vcb->UniqueIDMapFileInfo, 2);
            if (!NT_SUCCESS(Status) && Status != STATUS_OBJECT_NAME_NOT_FOUND)
                try_return(Status);
        }
        Status = STATUS_SUCCESS;

        // clear Modified flags. It was not real modify, just
        // bitmap construction
        Vcb->BitmapModified = FALSE;
        //Vcb->Modified = FALSE;
        UDFPreClrModified(Vcb);
        UDFClrModified(Vcb);
        // this is a part of UDF_RESIDUAL_REFERENCE
        InterlockedIncrement((PLONG)&Vcb->VcbReference);
        Vcb->MetadataReferenceHeld = TRUE;
        Vcb->VcbResidualReference++;

        // Start initializing the fields contained in the Header.

        // DisAllow fast-IO for now.
        //    RootFcb->Header->IsFastIoPossible = FastIoIsNotPossible;
        Vcb->RootIndexFcb->Header.IsFastIoPossible = FastIoIsPossible;

        // Initialize the MainResource and PagingIoResource pointers in
        // the CommonFCBHeader structure to point to the ERESOURCE structures we
        // have allocated and already initialized above.
        //    RootFcb->Header.Resource = &RootFcb->MainResource;
        //    RootFcb->Header.PagingIoResource = &RootFcb->PagingIoResource;

        // Initialize the file size values here.
        Vcb->RootIndexFcb->Header.AllocationSize.QuadPart = 0;
        Vcb->RootIndexFcb->Header.FileSize.QuadPart = 0;

        // The following will disable ValidDataLength support.
        //    RootFcb->Header.ValidDataLength.QuadPart = 0x7FFFFFFFFFFFFFFFI64;
        Vcb->RootIndexFcb->Header.ValidDataLength.QuadPart = 0;

        if (!NT_SUCCESS(Status))
            try_return(Status);

        ASSERT(!Vcb->Modified);

        UDFUnlockVcb(IrpContext, Vcb);
        UnlockVcb = FALSE;

        //  Now do the volume dasd Fcb.  Create this and reference it in the Vcb.

        UDFLockVcb(IrpContext, Vcb);
        UnlockVcb = TRUE;

        Vcb->VolumeDasdFcb = UDFCreateFcb(IrpContext, FileId, UDF_NODE_TYPE_DATA, NULL);
        if (Vcb->VolumeDasdFcb == NULL)
            try_return(Status = STATUS_INSUFFICIENT_RESOURCES);

        UDFIncrementReferenceCounts(IrpContext, Vcb->VolumeDasdFcb, 1, 1);
        Vcb->DasdReferenceHeld = TRUE;
        Vcb->VcbResidualReference++;
        Vcb->VcbResidualUserReference++;
        UDFUnlockVcb(IrpContext, Vcb);
        UnlockVcb = FALSE;

        // Iterate through all partitions in the Pcb structure to find the
        // highest sector number (LastSector) occupied by any physical partition.
        // If the end of the current partition exceeds the current LastSector,
        // update LastSector. This determines the upper boundary of space used on the device.

        for (USHORT RefPartNum = 0; RefPartNum < Vcb->PartitionMaps; RefPartNum++)
        {

            if ((Vcb->Partitions[RefPartNum].PartitionType == UDF_TYPE1_MAP15 ||
                 Vcb->Partitions[RefPartNum].PartitionType == UDF_SPARABLE_MAP15) &&
                Vcb->Partitions[RefPartNum].PartitionRoot +
                        Vcb->Partitions[RefPartNum].PartitionLen >
                    LastSector)
            {

                LastSector = Vcb->Partitions[RefPartNum].PartitionRoot +
                             Vcb->Partitions[RefPartNum].PartitionLen;
            }
        }

        if ((Vcb->SessionEndLba + 1 > LastSector) && !Vcb->CDR_Mode)
        {
            LastSector = Vcb->SessionEndLba + 1;
        }

        Vcb->VolumeDasdFcb->Header.FileSize.QuadPart = LlBytesFromSectors(Vcb, LastSector);

        Vcb->VolumeDasdFcb->Header.AllocationSize.QuadPart =
            Vcb->VolumeDasdFcb->Header.ValidDataLength.QuadPart =
                Vcb->VolumeDasdFcb->Header.FileSize.QuadPart;

        // Point to the resource.

        Vcb->VolumeDasdFcb->Header.Resource = &Vcb->VolumeDasdFcb->FcbNonpaged->FcbResource;
        Vcb->VolumeDasdFcb->Header.PagingIoResource =
            &Vcb->VolumeDasdFcb->FcbNonpaged->FcbPagingIoResource;

        // TODO: use VolumeDasdFcb ?????

        FsRtlSetupAdvancedHeader(&Vcb->VolumeDasdFcb->Header,
                                 &Vcb->VolumeDasdFcb->FcbNonpaged->AdvancedFcbHeaderMutex);

        // Mark the Fcb as initialized.

        SetFlag(Vcb->VolumeDasdFcb->FcbState, FCB_STATE_INITIALIZED);

    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {

        if (_SEH2_AbnormalTermination())
        {

            UDFFreePool((PVOID *)&Vcb->ZBuffer);

            // Vcb->VolumeDasdFcb
        }

        if (UnlockVcb)
        {
            UDFUnlockVcb(IrpContext, Vcb);
        }
    }
    _SEH2_END;

    return Status;
} // end UDFCompleteMount()

/*
  Function: UDFDeleteCcb()

  Description:
    Cleanup and deallocate a previously allocated structure.

  Expected Interrupt Level (for execution) :

   IRQL_PASSIVE_LEVEL

  Return Value: None

*/
VOID
UDFDeleteCcb(PCCB Ccb)
{
    ASSERT_CCB(Ccb);

    if (Ccb->SearchExpression.Buffer != NULL)
    {

        UDFFreePool((PVOID *)&Ccb->SearchExpression.Buffer);
    }

    if (Ccb->NotifyName.Buffer)
        ExFreePoolWithTag(Ccb->NotifyName.Buffer, 0);

    ExFreeToPagedLookasideList(&UdfData.CcbLookasideList, Ccb);
} // end UDFDeleteCcb()

/*
  Function: UDFCreateBitmapStream()

  Description:
    Creates an internal stream FCB and FileObject for the free space bitmap.
    This allows bitmap data to be cached via CcPinRead/CcSetDirtyPinnedData.
    The MCB maps stream offsets to physical disk sectors where the bitmap resides.

  Arguments:
    Vcb         - Volume control block
    BitmapPsn   - Physical sector number where bitmap starts on disk
    BitmapLength - Total length of bitmap data on disk in bytes
                   (including SPACE_BITMAP_DESC header)

  Return Value:
    NTSTATUS
*/
/* FatSyncUninitializeCacheMap: wait for Cc before releasing its context.
 * Unlike FAT's directory stream, a UDF bitmap must not be truncated here.
 * Caller must have unpinned all bitmap BCBs and stopped new bitmap users. */
static VOID
UDFSyncUninitializeBitmapCacheMap(PFILE_OBJECT FileObject)
{
    CACHE_UNINITIALIZE_EVENT UninitializeCompleteEvent;
    NTSTATUS WaitStatus;

    PAGED_CODE();
    KeInitializeEvent(&UninitializeCompleteEvent.Event, SynchronizationEvent, FALSE);
    CcUninitializeCacheMap(FileObject, NULL, &UninitializeCompleteEvent);
    WaitStatus = KeWaitForSingleObject(&UninitializeCompleteEvent.Event,
                                       Executive, KernelMode, FALSE, NULL);
    NT_ASSERT(WaitStatus == STATUS_SUCCESS);
    UNREFERENCED_PARAMETER(WaitStatus);
}

NTSTATUS
UDFCreateBitmapStream(IN PIRP_CONTEXT IrpContext,
                      IN PVCB Vcb,
                      IN ULONG BitmapPsn,
                      IN ULONG BitmapLength)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PFCB Fcb = NULL;
    PFILE_OBJECT FileObject = NULL;
    PFCB_NONPAGED FcbNonpaged = &Vcb->BitmapNonpaged;
    ULONG BitmapSectors;
    LARGE_INTEGER FileSize;
    BOOLEAN MainInitialized = FALSE, PagingInitialized = FALSE;
    BOOLEAN HeaderInitialized = FALSE, McbInitialized = FALSE;
    BOOLEAN Published = FALSE;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(IrpContext);
    NT_ASSERT(!Vcb->BitmapFcb && !Vcb->BitmapStreamFileObject);
    // Verification uses the existing legacy bitmap reader; never attach a
    // cache stream to an unpublished VCB on the live device stack.
    if (FlagOn(Vcb->VcbState, VCB_STATE_VERIFY_ONLY))
        return STATUS_NOT_SUPPORTED;
    if (!BitmapLength || !Vcb->SectorSize ||
        BitmapLength > MAXULONG - (Vcb->SectorSize - 1))
        return STATUS_INVALID_PARAMETER;

    BitmapSectors = (BitmapLength + Vcb->SectorSize - 1) >> Vcb->SectorShift;
    if (!BitmapSectors || BitmapSectors - 1 > MAXULONG - BitmapPsn)
        return STATUS_INVALID_PARAMETER;
    FileSize.QuadPart = (LONGLONG)BitmapSectors << Vcb->SectorShift;

    // FatOpenDirectoryFile / FatCreateFcb: publish only after construction;
    // unwind each successfully initialized object if any later step fails.
    _SEH2_TRY
    {
        Fcb = UDFAllocateBitmapFcb();
        if (!Fcb)
            try_return(Status = STATUS_INSUFFICIENT_RESOURCES);
        RtlZeroMemory(Fcb, sizeof(struct FCB));
        RtlZeroMemory(FcbNonpaged, sizeof(struct FCB_NONPAGED));
        FcbNonpaged->NodeTypeCode = UDF_NODE_TYPE_FCB_NONPAGED;
        FcbNonpaged->NodeByteSize = sizeof(struct FCB_NONPAGED);

        Status = ExInitializeResourceLite(&FcbNonpaged->FcbResource);
        if (!NT_SUCCESS(Status))
            try_return(Status);
        MainInitialized = TRUE;
        Status = ExInitializeResourceLite(&FcbNonpaged->FcbPagingIoResource);
        if (!NT_SUCCESS(Status))
            try_return(Status);
        PagingInitialized = TRUE;
        ExInitializeFastMutex(&FcbNonpaged->FcbMutex);
        ExInitializeFastMutex(&FcbNonpaged->AdvancedFcbHeaderMutex);
        ExInitializeFastMutex(&FcbNonpaged->FcbFastMutex);

        Fcb->NodeIdentifier.NodeTypeCode = UDF_NODE_TYPE_DATA;
        Fcb->NodeIdentifier.NodeByteSize = sizeof(struct FCB);
        Fcb->FcbNonpaged = FcbNonpaged;
        Fcb->Vcb = Vcb;
        Fcb->Header.Resource = &FcbNonpaged->FcbResource;
        Fcb->Header.PagingIoResource = &FcbNonpaged->FcbPagingIoResource;
        Fcb->Header.IsFastIoPossible = FastIoIsNotPossible;
        FsRtlSetupAdvancedHeader(&Fcb->Header, &FcbNonpaged->AdvancedFcbHeaderMutex);
        HeaderInitialized = TRUE;
        InitializeListHead(&Fcb->ParentLcbQueue);
        InitializeListHead(&Fcb->ChildLcbQueue);
        Fcb->Header.AllocationSize = FileSize;
        Fcb->Header.FileSize.QuadPart = BitmapLength;
        Fcb->Header.ValidDataLength.QuadPart = BitmapLength;

        FsRtlInitializeLargeMcb(&Vcb->BitmapMcb, PagedPool);
        McbInitialized = TRUE;
        if (!FsRtlAddLargeMcbEntry(&Vcb->BitmapMcb, 0, BitmapPsn, BitmapSectors))
            try_return(Status = STATUS_INSUFFICIENT_RESOURCES);

        FileObject = IoCreateStreamFileObjectLite(NULL, Vcb->Vpb->RealDevice);
        if (!FileObject)
            try_return(Status = STATUS_INSUFFICIENT_RESOURCES);
        FileObject->ReadAccess = TRUE;
        FileObject->WriteAccess = FALSE;
        FileObject->DeleteAccess = FALSE;
        UDFSetFileObject(FileObject, StreamFileOpen, Fcb, NULL);
        FileObject->SectionObjectPointer = &FcbNonpaged->SegmentObject;

        CcInitializeCacheMap(FileObject,
                             (PCC_FILE_SIZES)&Fcb->Header.AllocationSize,
                             TRUE, &UdfData.CacheMgrCallBacks, Fcb);
        // Preserve UDF checkpoint ordering: no lazy bitmap writeback.
        CcSetAdditionalCacheAttributes(FileObject, FALSE, TRUE);

        Vcb->BitmapFcb = Fcb;
        Vcb->BitmapStreamFileObject = FileObject;
        Vcb->BitmapBcb = NULL;
        Published = TRUE;
    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        if (!Published)
        {
            if (FileObject)
            {
                if (FileObject->PrivateCacheMap)
                    UDFSyncUninitializeBitmapCacheMap(FileObject);
                UDFSetFileObject(FileObject, UnopenedFileObject, NULL, NULL);
                ObDereferenceObject(FileObject);
            }
            if (McbInitialized)
                FsRtlUninitializeLargeMcb(&Vcb->BitmapMcb);
            if (HeaderInitialized)
                FsRtlTeardownPerStreamContexts(&Fcb->Header);
            if (PagingInitialized)
                ExDeleteResourceLite(&FcbNonpaged->FcbPagingIoResource);
            if (MainInitialized)
                ExDeleteResourceLite(&FcbNonpaged->FcbResource);
            if (Fcb)
                ExFreePoolWithTag(Fcb, TAG_FCB);
        }
    }
    _SEH2_END;
    return Status;
} // end UDFCreateBitmapStream()

/*
  Function: UDFDeleteBitmapStream()

  Description:
    Tears down the bitmap cache stream created by UDFCreateBitmapStream.
    Purges cache, uninitializes cache map, and releases all resources.

  Arguments:
    Vcb - Volume control block

  Return Value:
    None
*/
VOID
UDFDeleteBitmapStream(IN PVCB Vcb)
{
    PFILE_OBJECT StreamFileObject;

    PAGED_CODE();

    if (!Vcb->BitmapFcb)
    {
        return;
    }

    Vcb->PhysicalFreeCountValid = FALSE;
    UDFPrint(("UDFDeleteBitmapStream\n"));

    // Purge cache and uninitialize cache map

    CcPurgeCacheSection(&Vcb->BitmapNonpaged.SegmentObject, NULL, 0, FALSE);
    UDFSyncUninitializeBitmapCacheMap(Vcb->BitmapStreamFileObject);
    // The privately owned stream has no user CCB or counted close.
    StreamFileObject = Vcb->BitmapStreamFileObject;
    Vcb->BitmapStreamFileObject = NULL;
    UDFSetFileObject(StreamFileObject, UnopenedFileObject, NULL, NULL);

    // Withdraw the terminal paging exception before releasing the object.
    ObDereferenceObject(StreamFileObject);

    // Cleanup MCB

    FsRtlUninitializeLargeMcb(&Vcb->BitmapMcb);

    FsRtlTeardownPerStreamContexts(&Vcb->BitmapFcb->Header);

    // Cleanup resources (nonpaged is inline in VCB, don't free struct)

    ExDeleteResourceLite(&Vcb->BitmapNonpaged.FcbResource);
    ExDeleteResourceLite(&Vcb->BitmapNonpaged.FcbPagingIoResource);

    // Free the FCB

    ExFreePoolWithTag(Vcb->BitmapFcb, TAG_FCB);
    Vcb->BitmapFcb = NULL;

} // end UDFDeleteBitmapStream()
