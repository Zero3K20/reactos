////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*
        Module name:

   udf_info.cpp

        Abstract:

   This file contains filesystem-specific routines
   for Directory tree & related structures support

*/

#include "udf.h"

#ifdef UDF_CHECK_UTIL
#include "..\namesup.h"
#else
#ifdef UDF_BUG_CHECK_ID
#undef UDF_BUG_CHECK_ID
#endif //UDF_BUG_CHECK_ID
#endif //UDF_CHECK_UTIL

#define UDF_BUG_CHECK_ID UDF_FILE_UDF_INFO_DIR

#define MEM_USDIRHASH_TAG "USDirHash"

#define UDF_DUMP_DIRTREE
#ifdef UDF_DUMP_DIRTREE
#define DirPrint(x) UDFPrint(x)
#else
#define DirPrint(x)                                                                                \
    {                                                                                              \
        ;                                                                                          \
    }
#endif

/*
    This routine initializes DirIndex array
 */
PDIR_INDEX_HDR
UDFDirIndexAlloc(IN uint_di i)
{
    uint_di j, k;
    PDIR_INDEX_HDR hDirNdx;
    PDIR_INDEX_ITEM *FrameList;

    if (!i)
        return NULL;

    j = i >> UDF_DIR_INDEX_FRAME_SH;
    i &= (UDF_DIR_INDEX_FRAME - 1);

    hDirNdx = (PDIR_INDEX_HDR)MyAllocatePoolTag__(UDF_DIR_INDEX_MT,
                                                  sizeof(DIR_INDEX_HDR) +
                                                      (j + (i != 0)) * sizeof(PDIR_INDEX_ITEM),
                                                  MEM_DIR_HDR_TAG);
    if (!hDirNdx)
        return NULL;
    RtlZeroMemory(hDirNdx, sizeof(DIR_INDEX_HDR));

    FrameList = (PDIR_INDEX_ITEM *)(hDirNdx + 1);
    for (k = 0; k < j; k++, FrameList++)
    {
        (*FrameList) =
            (PDIR_INDEX_ITEM)MyAllocatePoolTag__(UDF_DIR_INDEX_MT,
                                                 UDF_DIR_INDEX_FRAME * sizeof(DIR_INDEX_ITEM),
                                                 MEM_DIR_NDX_TAG);
        if (!(*FrameList))
        {
        free_hdi:
            // item pointet by FrameList is NULL, it could not be allocated
            while (k)
            {
                k--;
                FrameList--;
                MyFreePool__(*FrameList);
            }
            MyFreePool__(hDirNdx);
            return NULL;
        }
        RtlZeroMemory((*FrameList), UDF_DIR_INDEX_FRAME * sizeof(DIR_INDEX_ITEM));
    }
    if (i)
    {
        (*FrameList) =
            (PDIR_INDEX_ITEM)MyAllocatePoolTag__(UDF_DIR_INDEX_MT,
                                                 AlignDirIndex(i) * sizeof(DIR_INDEX_ITEM),
                                                 MEM_DIR_NDX_TAG);
        if (!(*FrameList))
            goto free_hdi;
        RtlZeroMemory((*FrameList), i * sizeof(DIR_INDEX_ITEM));
    }

    hDirNdx->FrameCount = j + (i != 0);
    hDirNdx->LastFrameCount = i ? i : UDF_DIR_INDEX_FRAME;

    return hDirNdx;
} // UDFDirIndexAlloc()

/*
    This routine releases DirIndex array
 */
void
UDFDirIndexFree(PDIR_INDEX_HDR hDirNdx)
{
    uint32 k;
    PDIR_INDEX_ITEM *FrameList;

    if (!hDirNdx)
        return;
    FrameList = (PDIR_INDEX_ITEM *)(hDirNdx + 1);
    for (k = 0; k < hDirNdx->FrameCount; k++, FrameList++)
    {
        if (*FrameList)
            MyFreePool__(*FrameList);
    }
    MyFreePool__(hDirNdx);
} // UDFDirIndexFree();

/*
    This routine grows DirIndex array
 */
NTSTATUS
UDFDirIndexGrow(IN PDIR_INDEX_HDR *_hDirNdx,
                IN uint_di d // increment
)
{
    PDIR_INDEX_HDR hDirNdx = *_hDirNdx;
    PDIR_INDEX_ITEM *FrameList;
    PDIR_INDEX_ITEM Tail, Replacement = NULL, OldLast;
    uint_di j, k, Last;

    if (!hDirNdx || d > UDF_DIR_INDEX_FRAME || !hDirNdx->FrameCount ||
        !hDirNdx->LastFrameCount || hDirNdx->LastFrameCount > UDF_DIR_INDEX_FRAME)
        return STATUS_INVALID_PARAMETER;
    k = hDirNdx->FrameCount;
    Last = hDirNdx->LastFrameCount;
    if ((uint64)(k - 1) * UDF_DIR_INDEX_FRAME + Last + d > (uint_di)~0U)
        return STATUS_INVALID_PARAMETER;
    if (!d)
        return STATUS_SUCCESS;
    FrameList = (PDIR_INDEX_ITEM *)(hDirNdx + 1);
    OldLast = FrameList[k - 1];
    if (!OldLast)
        return STATUS_INVALID_PARAMETER;
    j = Last + d;

    if (j <= UDF_DIR_INDEX_FRAME)
    {
        if (AlignDirIndex(j) != AlignDirIndex(Last) &&
            !MyReallocPool__((int8 *)OldLast,
                             AlignDirIndex(Last) * sizeof(DIR_INDEX_ITEM),
                             (int8 **)(&FrameList[k - 1]),
                             AlignDirIndex(j) * sizeof(DIR_INDEX_ITEM)))
            return STATUS_INSUFFICIENT_RESOURCES;
        RtlZeroMemory(&FrameList[k - 1][Last], d * sizeof(DIR_INDEX_ITEM));
        hDirNdx->LastFrameCount = j;
        return STATUS_SUCCESS;
    }

    // Stage both frames before changing the header. In particular, a
    // failed tail allocation must not publish the padded old frame as
    // live directory entries. This is the infrequent frame-boundary path.
    Tail = (PDIR_INDEX_ITEM)MyAllocatePoolTag__(UDF_DIR_INDEX_MT,
                                                AlignDirIndex(j - UDF_DIR_INDEX_FRAME) *
                                                    sizeof(DIR_INDEX_ITEM),
                                                MEM_DIR_NDX_TAG);
    if (!Tail)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Tail, (j - UDF_DIR_INDEX_FRAME) * sizeof(DIR_INDEX_ITEM));
    if (AlignDirIndex(Last) != UDF_DIR_INDEX_FRAME)
    {
        Replacement = (PDIR_INDEX_ITEM)MyAllocatePoolTag__(UDF_DIR_INDEX_MT,
                                                           UDF_DIR_INDEX_FRAME * sizeof(DIR_INDEX_ITEM),
                                                           MEM_DIR_NDX_TAG);
        if (!Replacement)
        {
            MyFreePool__(Tail);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlCopyMemory(Replacement, OldLast, Last * sizeof(DIR_INDEX_ITEM));
    }
    if (!MyReallocPool__((int8 *)hDirNdx,
                         sizeof(DIR_INDEX_HDR) + k * sizeof(PDIR_INDEX_ITEM),
                         (int8 **)(&hDirNdx),
                         sizeof(DIR_INDEX_HDR) + (k + 1) * sizeof(PDIR_INDEX_ITEM)))
    {
        if (Replacement)
            MyFreePool__(Replacement);
        MyFreePool__(Tail);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *_hDirNdx = hDirNdx;
    FrameList = (PDIR_INDEX_ITEM *)(hDirNdx + 1);
    if (Replacement)
    {
        FrameList[k - 1] = Replacement;
        MyFreePool__(OldLast);
    }
    if (Last < UDF_DIR_INDEX_FRAME)
        RtlZeroMemory(&FrameList[k - 1][Last], (UDF_DIR_INDEX_FRAME - Last) * sizeof(DIR_INDEX_ITEM));
    FrameList[k] = Tail;
    hDirNdx->LastFrameCount = j - UDF_DIR_INDEX_FRAME;
    hDirNdx->FrameCount = k + 1;
    return STATUS_SUCCESS;
} // end UDFDirIndexGrow()

/*
    Thisd routine truncates DirIndex array
 */
NTSTATUS
UDFDirIndexTrunc(IN PDIR_INDEX_HDR *_hDirNdx,
                 IN uint_di d // decrement
)
{
    PDIR_INDEX_HDR hDirNdx = *_hDirNdx;
    PDIR_INDEX_ITEM *FrameList;
    uint64 Total;
    uint_di Count, NewFrames, NewLast, i;

    if (!hDirNdx || !hDirNdx->FrameCount || !hDirNdx->LastFrameCount ||
        hDirNdx->LastFrameCount > UDF_DIR_INDEX_FRAME)
        return STATUS_INVALID_PARAMETER;
    Total = (uint64)(hDirNdx->FrameCount - 1) * UDF_DIR_INDEX_FRAME +
            hDirNdx->LastFrameCount;
    if (Total > (uint_di)~0U || Total < 2 || d > Total - 2)
        return STATUS_INVALID_PARAMETER; // retain dot and dot-dot
    if (!d)
        return STATUS_SUCCESS;
    Count = (uint_di)Total - d;
    NewFrames = ((Count - 1) >> UDF_DIR_INDEX_FRAME_SH) + 1;
    NewLast = ((Count - 1) & (UDF_DIR_INDEX_FRAME - 1)) + 1;
    FrameList = (PDIR_INDEX_ITEM *)(hDirNdx + 1);

    // Refuse to discard live names/owners or dirty FIDs. Do this before
    // releasing any frames; the caller must retire them first.
    for (i = Count; i < (uint_di)Total; ++i)
    {
        PDIR_INDEX_ITEM Entry = UDFDirIndex(hDirNdx, i);
        if (!Entry || Entry->FileInfo || Entry->FName.Buffer ||
            (Entry->FI_Flags & UDF_FI_FLAG_FI_MODIFIED))
            return STATUS_INVALID_PARAMETER;
    }
    for (i = NewFrames; i < hDirNdx->FrameCount; ++i)
    {
        MyFreePool__(FrameList[i]);
        FrameList[i] = NULL;
    }
    // Keep the surviving frame and header capacity. Growth copies only
    // the logical entries; a shrink cannot fail for lack of memory.
    hDirNdx->FrameCount = NewFrames;
    hDirNdx->LastFrameCount = NewLast;
    return STATUS_SUCCESS;
} // end UDFDirIndexTrunc()

/*
    This routine returns pointer to DirIndex item with index i.
 */
PDIR_INDEX_ITEM
UDFDirIndex(IN PDIR_INDEX_HDR hDirNdx, IN uint_di i)
{
    return UDFDirIndexGetFrame(hDirNdx,
                               i >> UDF_DIR_INDEX_FRAME_SH,
                               NULL,
                               NULL,
                               i & (UDF_DIR_INDEX_FRAME - 1));
}

/*
    This routine returns pointer to DirIndex'es frame & index inside it
    according to start Index parameter. It also initializes scan parameters
 */
PDIR_INDEX_ITEM
UDFDirIndexGetFrame(IN PDIR_INDEX_HDR hDirNdx,
                    IN uint32 Frame,
                    OUT uint32 *FrameLen,
                    OUT uint_di *Index,
                    IN uint_di Rel)
{
    uint32 Count;
    PDIR_INDEX_ITEM Items;
    if (!hDirNdx || Frame >= hDirNdx->FrameCount ||
        Frame > ((uint_di)~0U >> UDF_DIR_INDEX_FRAME_SH))
        return NULL;
    Count = (Frame < hDirNdx->FrameCount - 1) ? UDF_DIR_INDEX_FRAME : hDirNdx->LastFrameCount;
    if (Count > UDF_DIR_INDEX_FRAME || Rel >= Count)
        return NULL;
    Items = ((PDIR_INDEX_ITEM *)(hDirNdx + 1))[Frame];
    if (!Items)
        return NULL;
    if (Index)
        *Index = Frame * UDF_DIR_INDEX_FRAME + Rel;
    if (FrameLen)
        *FrameLen = Count;
    return Items + Rel;
} // end UDFDirIndexGetFrame()

/*
    This routine initializes indexes for optimized DirIndex scan
    according to start Index parameter
 */

BOOLEAN
UDFDirIndexInitScan(IN PUDF_FILE_INFO DirInfo, //
                    OUT PUDF_DIR_SCAN_CONTEXT Context,
                    IN uint_di Index)
{
    Context->DirInfo = DirInfo;
    Context->hDirNdx = (DirInfo && DirInfo->Dloc) ? DirInfo->Dloc->DirIndex : NULL;
    Context->Started = FALSE;
    Context->frame = Index >> UDF_DIR_INDEX_FRAME_SH;
    Context->j = Index & (UDF_DIR_INDEX_FRAME - 1);
    Context->i = Index;
    Context->d = 0;
    Context->DirNdx = UDFDirIndexGetFrame(Context->hDirNdx,
                                          Context->frame,
                                          &Context->d,
                                          &Context->i,
                                          Context->j);
    return Context->DirNdx != NULL;
} // end UDFDirIndexInitScan()

PDIR_INDEX_ITEM
UDFDirIndexScan(PUDF_DIR_SCAN_CONTEXT Context, PUDF_FILE_INFO *_FileInfo)
{
    PUDF_FILE_INFO FileInfo;
    PUDF_FILE_INFO ParFileInfo;

    if (Context->DirNdx && Context->Started)
    {
        if (++Context->j >= Context->d)
        {
            Context->j = 0;
            ++Context->frame;
            Context->DirNdx = UDFDirIndexGetFrame(Context->hDirNdx,
                                                  Context->frame,
                                                  &Context->d,
                                                  &Context->i,
                                                  Context->j);
        }
        else
        {
            ++Context->i;
            ++Context->DirNdx;
        }
    }
    Context->Started = TRUE;

    if (!Context->DirNdx)
    {
        if (_FileInfo)
            (*_FileInfo) = NULL;
        return NULL;
    }

    if (_FileInfo)
    {
        if ((FileInfo = Context->DirNdx->FileInfo))
        {
            if (FileInfo->ParentFile != Context->DirInfo)
            {
                ParFileInfo = UDFLocateParallelFI(Context->DirInfo, Context->i, FileInfo);
#ifdef UDF_DBG
                if (ParFileInfo->ParentFile != Context->DirInfo)
                {
                    BrutePoint();
                }
#endif // UDF_DBG
                FileInfo = ParFileInfo;
            }
        }
        (*_FileInfo) = FileInfo;
    }

    return (Context->DirNdx);
} // end UDFDirIndexScan()

/*
    This routine calculates hashes for directory search
 */
uint8
UDFBuildHashEntry(IN PVCB Vcb, IN PUNICODE_STRING Name, OUT PHASH_ENTRY hashes, IN uint8 Mask)
{
    UNICODE_STRING UName;
    WCHAR UpperBuffer[128];
    PWCHAR Allocated = NULL;
    BOOLEAN HashDos = FALSE;
    uint8 RetFlags = 0;
    NTSTATUS Status;
    uint32 UpperHash;

    if (!hashes)
        return 0;
    if (!Name || !Name->Buffer || !Name->Length)
    {
        RtlZeroMemory(hashes, sizeof(*hashes));
        return 0;
    }
    if (Name->Length % sizeof(WCHAR))
        ExRaiseStatus(STATUS_INVALID_PARAMETER);
    if (Mask & HASH_POSIX)
        hashes->hPosix = crc32((uint8 *)Name->Buffer, Name->Length);
    if (Mask & HASH_DOS)
    {
        hashes->hDos = 0;
        if ((Mask & HASH_KEEP_NAME) || !UDFNeedsShortName(Name))
        {
            RetFlags |= UDF_FI_FLAG_DOS;
            HashDos = Name->Length <= 13 * sizeof(WCHAR);
        }
    }
    if (!(Mask & HASH_ULFN) && !HashDos)
        return RetFlags;

    // Most components (and all legal 8.3 names) fit on the stack.
    // Compute the uppercased bytes once and share the hash for LFN/DOS.
    UName.Length = 0;
    UName.MaximumLength = Name->Length;
    UName.Buffer = UpperBuffer;
    if (Name->Length > sizeof(UpperBuffer))
    {
        Allocated = (PWCHAR)FsRtlAllocatePoolWithTag(NonPagedPool, Name->Length, TAG_FILE_NAME);
        if (!Allocated)
            ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
        UName.Buffer = Allocated;
    }
    _SEH2_TRY
    {
        Status = RtlUpcaseUnicodeString(&UName, Name, FALSE);
        if (!NT_SUCCESS(Status))
            ExRaiseStatus(Status);
        UpperHash = crc32((uint8 *)UName.Buffer, UName.Length);
        if (Mask & HASH_ULFN)
            hashes->hLfn = UpperHash;
        if (HashDos)
            hashes->hDos = UpperHash;
    }
    _SEH2_FINALLY
    {
        if (Allocated)
            ExFreePoolWithTag(Allocated, TAG_FILE_NAME);
    }
    _SEH2_END;
    return RetFlags;
} // UDFBuildHashEntry()

#ifdef UDF_CHECK_UTIL
uint32
UDFFindNextFI(IN int8 *buff, IN uint32 prevOffset, IN uint32 Length)
{
    PFILE_IDENT_DESC FileId;
    while (prevOffset + sizeof(FILE_IDENT_DESC) < Length)
    {
        prevOffset++;
        FileId = (PFILE_IDENT_DESC)(buff + prevOffset);
        if (FileId->descTag.tagIdent != TID_FILE_IDENT_DESC)
            continue;
        if (FileId->descTag.descVersion != 2 && FileId->descTag.descVersion != 3)
            continue;
        if (FileId->fileVersionNum != 1)
            continue;
        if (FileId->fileCharacteristics & (~0x1f))
            continue;
        if (prevOffset +
                ((FileId->lengthFileIdent + FileId->lengthOfImpUse + sizeof(FILE_IDENT_DESC) + 3) &
                 (~((uint32)3))) <=
            Length)
        {
            UDFPrint(("UDFFindNextFI OK: %x\n", prevOffset));
            return prevOffset;
        }
    }
    return 0;
} // end UDFFindNextFI()
#else //UDF_CHECK_UTIL
#define UDFFindNextFI(a, b, c) 0
#endif //UDF_CHECK_UTIL

/* A directory index is also used while mounting an unclean volume.  Never
 * construct a partial namespace by skipping a malformed FID: recovery must
 * see the complete stream or reject it.  Check lengths before reading the
 * variable part so a corrupt record cannot move the scan beyond the extent. */
static NTSTATUS
UDFValidateDirectoryFid(IN PVCB Vcb,
                        IN PEXTENT_INFO ExtInfo,
                        IN const int8 *Buffer,
                        IN uint32 Offset,
                        IN uint32 Length,
                        OUT uint32 *RecordLength)
{
    const FILE_IDENT_DESC *FileId;
    const uint8 *Bytes;
    uint32 RawLength, AlignedLength, PhysicalLba, ExpectedLocation, i;
    uint32 RefPartNum;
    uint8 Checksum = 0;

    if (Offset > Length || Length - Offset < sizeof(FILE_IDENT_DESC))
        return STATUS_FILE_CORRUPT_ERROR;
    FileId = (const FILE_IDENT_DESC *)(Buffer + Offset);
    Bytes = (const uint8 *)FileId;
    RawLength = sizeof(FILE_IDENT_DESC) + FileId->lengthOfImpUse + FileId->lengthFileIdent;
    AlignedLength = (RawLength + 3) & ~((uint32)3);
    if (AlignedLength > Length - Offset || FileId->descTag.tagIdent != TID_FILE_IDENT_DESC ||
        (FileId->descTag.descVersion != 2 && FileId->descTag.descVersion != 3) ||
        FileId->fileVersionNum != 1 || (FileId->fileCharacteristics & ~((uint8)0x1f)) ||
        FileId->descTag.descCRCLength < RawLength - sizeof(tag) ||
        FileId->descTag.descCRCLength > AlignedLength - sizeof(tag))
        return STATUS_FILE_CORRUPT_ERROR;

    for (i = 0; i < sizeof(tag); i++)
    {
        if (i != 4)
            Checksum += Bytes[i];
    }
    if (Checksum != FileId->descTag.tagChecksum ||
        UDFCrc((uint8 *)Bytes + sizeof(tag), FileId->descTag.descCRCLength, 0) !=
            FileId->descTag.descCRC)
        return STATUS_CRC_ERROR;

    PhysicalLba = UDFExtentOffsetToLba(Vcb, ExtInfo->Mapping, Offset, NULL, NULL, NULL, NULL);
    if (PhysicalLba == LBA_OUT_OF_EXTENT)
        return STATUS_FILE_CORRUPT_ERROR;
    RefPartNum = UDFGetRefPartNumByPhysLba(Vcb, PhysicalLba);
    if (RefPartNum >= Vcb->PartitionMaps)
        return STATUS_FILE_CORRUPT_ERROR;
    ExpectedLocation = UDFPhysLbaToPart(Vcb, RefPartNum, PhysicalLba);
    if (ExpectedLocation == LBA_OUT_OF_EXTENT || FileId->descTag.tagLocation != ExpectedLocation)
        return STATUS_FILE_CORRUPT_ERROR;

    *RecordLength = AlignedLength;
    return STATUS_SUCCESS;
}

/* Release only the private, unpublished index. The first two names are
 * borrowed literals; all other names are owned by the index. */
static void
UDFDiscardDirectoryIndex(PDIR_INDEX_HDR Index)
{
    PDIR_INDEX_ITEM Entry;
    uint_di i;
    for (i = 2; (Entry = UDFDirIndex(Index, i)); ++i)
    {
        if (Entry->FName.Buffer)
            MyFreePool__(Entry->FName.Buffer);
    }
    UDFDirIndexFree(Index);
}

/*
    This routine scans directory extent & builds index table for FileIdents
 */
NTSTATUS
UDFIndexDirectory(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN OUT PUDF_FILE_INFO FileInfo)
{
    PDIR_INDEX_HDR hDirNdx = NULL;
    PDIR_INDEX_ITEM DirNdx;
    PFILE_IDENT_DESC FileId;
    uint32 Offset = 0, RecordLength, Length, PartNum;
    uint_di Count = 0;
    NTSTATUS status;
    int8 *buff;
    PEXTENT_INFO ExtInfo;
    uint16 valueCRC;
    BOOLEAN Complete = FALSE;

    if (!FileInfo || !FileInfo->Dloc || FileInfo->Dloc->DirIndex)
        return STATUS_INVALID_PARAMETER;
    ValidateFileInfo(FileInfo);
    ExtInfo = &FileInfo->Dloc->DataLoc;
    if (ExtInfo->Length <= 0 || ExtInfo->Length > 0xffffffffu ||
        !FileInfo->Dloc->FELoc.Mapping || !FileInfo->Dloc->FELoc.Mapping[0].extLocation)
        return STATUS_FILE_CORRUPT_ERROR;
    Length = (uint32)ExtInfo->Length;
    buff = (int8 *)DbgAllocatePool(PagedPool, Length);
    if (!buff)
        return STATUS_INSUFFICIENT_RESOURCES;

    _SEH2_TRY
    {
        ExtInfo->Flags |= EXTENT_FLAG_ALLOC_SEQUENTIAL;
        status = UDFReadFile__(IrpContext, Vcb, FileInfo, 0, Length, FALSE, buff);
        if (status != STATUS_SUCCESS)
        {
            if (NT_SUCCESS(status))
                status = STATUS_IO_DEVICE_ERROR;
            _SEH2_LEAVE;
        }
        // Validate the entire immutable stream before allocating names.
        while (Offset < Length)
        {
            status = UDFValidateDirectoryFid(Vcb, ExtInfo, buff, Offset, Length, &RecordLength);
            if (!NT_SUCCESS(status))
                _SEH2_LEAVE;
            FileId = (PFILE_IDENT_DESC)(buff + Offset);
            // The on-disk parent FID is the first entry. Later parent
            // descriptors must not become borrowed-name ordinary entries.
            if ((!Count) != !!(FileId->fileCharacteristics & FILE_PARENT))
            {
                status = STATUS_FILE_CORRUPT_ERROR;
                _SEH2_LEAVE;
            }
            Offset += RecordLength;
            ++Count;
        }
        if (!Count || Count == (uint_di)~0U)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            _SEH2_LEAVE;
        }
        hDirNdx = UDFDirIndexAlloc(Count + 1);
        if (!hDirNdx)
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
            _SEH2_LEAVE;
        }
        hDirNdx->DIFlags |= (ExtInfo->Offset ? UDF_DI_FLAG_INIT_IN_ICB : 0);
        DirNdx = UDFDirIndex(hDirNdx, 0);
        PartNum = UDFGetRefPartNumByPhysLba(Vcb, FileInfo->Dloc->FELoc.Mapping[0].extLocation);
        if (PartNum >= Vcb->PartitionMaps || PartNum > 0xffffu)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            _SEH2_LEAVE;
        }
        DirNdx->FileEntryLoc.partitionReferenceNum = (uint16)PartNum;
        DirNdx->FileEntryLoc.logicalBlockNum =
            UDFPhysLbaToPart(Vcb, PartNum, FileInfo->Dloc->FELoc.Mapping[0].extLocation);
        if (DirNdx->FileEntryLoc.logicalBlockNum == LBA_OUT_OF_EXTENT)
        {
            status = STATUS_FILE_CORRUPT_ERROR;
            _SEH2_LEAVE;
        }
        DirNdx->FileCharacteristics =
            FileInfo->FileIdent ? FileInfo->FileIdent->fileCharacteristics : FILE_DIRECTORY;
        RtlInitUnicodeString(&DirNdx->FName, L".");
        DirNdx->FileInfo = FileInfo;
        DirNdx->FI_Flags |= UDF_FI_FLAG_KEEP_NAME |
            UDFBuildHashEntry(Vcb, &DirNdx->FName, &DirNdx->hashes, HASH_ALL | HASH_KEEP_NAME);

        Count = 1;
        Offset = 0;
        while (Offset < Length)
        {
            // Reuse the already validated lengths; no second CRC or
            // physical extent lookup on this private, unchanged image.
            FileId = (PFILE_IDENT_DESC)(buff + Offset);
            RecordLength = (sizeof(FILE_IDENT_DESC) + FileId->lengthOfImpUse +
                            FileId->lengthFileIdent + 3) & ~((uint32)3);
            DirNdx = UDFDirIndex(hDirNdx, Count);
            if (FileId->fileCharacteristics & FILE_DELETED)
                ++hDirNdx->DelCount;
            DirNdx->Length = RecordLength;
            if (Count == 1)
            {
                RtlInitUnicodeString(&DirNdx->FName, L"..");
                DirNdx->FileInfo = FileInfo->ParentFile ? FileInfo->ParentFile : FileInfo;
                DirNdx->FI_Flags |= UDF_FI_FLAG_KEEP_NAME |
                    UDFBuildHashEntry(Vcb, &DirNdx->FName, &DirNdx->hashes,
                                      HASH_ALL | HASH_KEEP_NAME);
            }
            else
            {
                status = UDFDecompressUnicode(&DirNdx->FName,
                                               ((uint8 *)(FileId + 1)) + FileId->lengthOfImpUse,
                                               FileId->lengthFileIdent, &valueCRC);
                // Deleted FIDs need not have a decodable name. Do not
                // confuse a genuine allocation failure with a deleted name.
                if (status == STATUS_FILE_CORRUPT_ERROR &&
                    (FileId->fileCharacteristics & FILE_DELETED))
                    status = STATUS_SUCCESS;
                if (!NT_SUCCESS(status))
                    _SEH2_LEAVE;
                UDFNormalizeFileName(&DirNdx->FName, valueCRC);
                if (!DirNdx->FName.Length && !(FileId->fileCharacteristics & FILE_DELETED))
                {
                    status = STATUS_FILE_CORRUPT_ERROR;
                    _SEH2_LEAVE;
                }
                DirNdx->FI_Flags |=
                    UDFBuildHashEntry(Vcb, &DirNdx->FName, &DirNdx->hashes, HASH_ALL);
                UDFLoadDirNdxShortName(DirNdx, FileId);
            }
            if ((FileId->fileCharacteristics & FILE_METADATA) || !DirNdx->FName.Length ||
                ((DirNdx->FName.Length >= sizeof(UDF_RESERVED_NAME_HDR) - sizeof(WCHAR)) &&
                 (RtlCompareMemory(DirNdx->FName.Buffer, UDF_RESERVED_NAME_HDR,
                                   sizeof(UDF_RESERVED_NAME_HDR) - sizeof(WCHAR)) ==
                  sizeof(UDF_RESERVED_NAME_HDR) - sizeof(WCHAR))))
                DirNdx->FI_Flags |= UDF_FI_FLAG_FI_INTERNAL;
            DirNdx->FileEntryLoc = FileId->icb.extLocation;
            DirNdx->FileCharacteristics = FileId->fileCharacteristics;
            DirNdx->Offset = Offset;
#ifdef UDF_CHECK_DISK_ALLOCATION
        if (!(FileId->fileCharacteristics & FILE_DELETED) &&
            (UDFPartLbaToPhys(Vcb, &(DirNdx->FileEntryLoc)) != LBA_OUT_OF_EXTENT) &&
            (Vcb->BitmapFcb ? UDFIsBitmapBitFree(Vcb,
                                                 UDFPartLbaToPhys(Vcb, &(DirNdx->FileEntryLoc)) -
                                                     Vcb->Partitions[0].PartitionRoot)
                            : UDFGetFreeBit(((uint32 *)(Vcb->FSBM_Bitmap)),
                                            UDFPartLbaToPhys(Vcb, &(DirNdx->FileEntryLoc)) -
                                                Vcb->Partitions[0].PartitionRoot)))
        {

            AdPrint(
                ("Ref to Discarded block %x\n", UDFPartLbaToPhys(Vcb, &(DirNdx->FileEntryLoc))));
            BrutePoint();
            FileId->fileCharacteristics |= FILE_DELETED;
        }
        else if (UDFPartLbaToPhys(Vcb, &(DirNdx->FileEntryLoc)) == LBA_OUT_OF_EXTENT)
        {
            AdPrint(("Ref to Invalid block %x\n", UDFPartLbaToPhys(Vcb, &(DirNdx->FileEntryLoc))));
            BrutePoint();
            FileId->fileCharacteristics |= FILE_DELETED;
        }
#endif // UDF_CHECK_DISK_ALLOCATION
            Offset += RecordLength;
            ++Count;
        }
        // Alias assignment needs the index, but it remains ours until
        // completion (the caller owns the Dloc initialization lock).
        FileInfo->Dloc->DirIndex = hDirNdx;
        UDFAssignMissingShortNames(Vcb, FileInfo);
        Complete = TRUE;
        status = STATUS_SUCCESS;
    }
    _SEH2_FINALLY
    {
        DbgFreePool(buff);
        if (!Complete)
        {
            if (FileInfo->Dloc->DirIndex == hDirNdx)
                FileInfo->Dloc->DirIndex = NULL;
            UDFDiscardDirectoryIndex(hDirNdx);
        }
    }
    _SEH2_END;
    return status;
} // end UDFIndexDirectory()

/* Retag owns the directory generation until the parent FE is serialized.
 * Combine only contiguous FID payloads inside this same call; never defer a
 * write beyond it or fill a gap from an unrelated/stale sector snapshot. */
#define UDF_RETAG_WINDOW_BYTES 16384
#define UDF_RETAG_WINDOW_FIDS 64

typedef struct _UDF_RETAG_WINDOW
{
    PDIR_INDEX_ITEM Entry[UDF_RETAG_WINDOW_FIDS];
    int8 Bytes[UDF_RETAG_WINDOW_BYTES];
} UDF_RETAG_WINDOW;

#ifdef UDF_METADATA_BATCH_DIAGNOSTICS
/* Private diagnostic only: OR reason bits, last FID offset/length and low32
 * logical length. Query runs after this single-thread workload completes. */
static void
UDFReTagFailureReason(PVCB Vcb, uint32 Reason, uint32 Offset, uint32 Length, int64 LogicalLength)
{
    LONG old, value;
    do
    {
        old = InterlockedCompareExchange(&Vcb->MetadataBatchDiag[26], 0, 0);
        value =
            (LONG)(((uint32)old & 0xffff) | Reason | ((Length > 0xffff ? 0xffff : Length) << 16));
    } while (InterlockedCompareExchange(&Vcb->MetadataBatchDiag[26], value, old) != old);
    InterlockedExchange(&Vcb->MetadataBatchDiag[18], (LONG)Offset);
    InterlockedExchange(&Vcb->MetadataBatchDiag[27], (LONG)LogicalLength);
}
/* Bits6..15 count owned pending FIDs, saturating at1023. Preserve the
 * existing low6reason OR and high16last-failure-length diagnostic fields. */
static void
UDFReTagCountPending(PVCB Vcb)
{
    LONG old, value;
    do
    {
        old = InterlockedCompareExchange(&Vcb->MetadataBatchDiag[26], 0, 0);
        if (((uint32)old & 0xffc0) == 0xffc0)
            return;
        value = old + 0x40;
    } while (InterlockedCompareExchange(&Vcb->MetadataBatchDiag[26], value, old) != old);
}
#else
#define UDFReTagFailureReason(v, r, o, l, n) ((void)0)
#define UDFReTagCountPending(v) ((void)0)
#endif

/* Directory indexes can reserve a named FID before its complete payload
 * reaches DataLoc.Length. Its owning FI remains responsible for publishing
 * it through UDFFlushFI (including FE-before-FID), not through retag reads
 * past EOF. Never accept a partially present record or an unowned hole. */
static BOOLEAN
UDFReTagOwnsUnwrittenFid(PUDF_FILE_INFO Directory, PDIR_INDEX_ITEM Entry)
{
    PUDF_FILE_INFO owner;
    PDIR_INDEX_HDR index = Directory->Dloc->DirIndex;
    uint_di frame, rel;
    if (Directory->Dloc->DataLoc.Length < 0 ||
        (uint64)Entry->Offset < (uint64)Directory->Dloc->DataLoc.Length ||
        !(Entry->FI_Flags & UDF_FI_FLAG_FI_MODIFIED) || !(owner = Entry->FileInfo) ||
        !owner->Dloc || !owner->ParentFile || owner->ParentFile->Dloc != Directory->Dloc ||
        !owner->FileIdent || owner->FileIdentLen != Entry->Length ||
        owner->FileIdentLen < sizeof(FILE_IDENT_DESC) || owner->FileIdentLen > 0xffff ||
        owner->Index < 2)
        return FALSE;
    frame = owner->Index >> UDF_DIR_INDEX_FRAME_SH;
    rel = owner->Index & (UDF_DIR_INDEX_FRAME - 1);
    if (frame >= index->FrameCount ||
        (frame == index->FrameCount - 1 && rel >= index->LastFrameCount) ||
        UDFDirIndex(index, owner->Index) != Entry ||
        owner->FileIdent->descTag.tagIdent != TID_FILE_IDENT_DESC ||
        owner->FileIdent->icb.extLocation.logicalBlockNum != Entry->FileEntryLoc.logicalBlockNum ||
        owner->FileIdent->icb.extLocation.partitionReferenceNum !=
            Entry->FileEntryLoc.partitionReferenceNum ||
        (uint64)sizeof(FILE_IDENT_DESC) + owner->FileIdent->lengthOfImpUse +
                owner->FileIdent->lengthFileIdent >
            owner->FileIdentLen)
        return FALSE;
    return TRUE;
}

static NTSTATUS
UDFReTagDirectoryWindows(PIRP_CONTEXT IrpContext,
                         PVCB Vcb,
                         PUDF_FILE_INFO FileInfo,
                         uint16 RefPartNum,
                         PUDF_DIR_SCAN_CONTEXT ScanContext,
                         UDF_RETAG_WINDOW *Window)
{
    PDIR_INDEX_ITEM entry, next;
    UDF_DIR_SCAN_CONTEXT lookahead;
    uint32 count, length, offset, i, lba;
    PUDF_FILE_INFO curFileInfo;
    SIZE_T written;
    NTSTATUS status;

    while ((entry = UDFDirIndexScan(ScanContext, NULL)))
    {
        offset = entry->Offset;
        length = entry->Length;
        /* Length0/Offset0 denotes an index-only node, not a disk FID.
         * Leave its owner/dirty state intact for later materialization. */
        if (!length && !offset)
            continue;
        if (UDFReTagOwnsUnwrittenFid(FileInfo, entry))
        {
            UDFReTagCountPending(Vcb);
            continue; // Retain this FI's complete buffer and dirty flag.
        }
        if (length < sizeof(tag) || length > UDF_RETAG_WINDOW_BYTES)
        {
            UDFReTagFailureReason(Vcb,
                                  length ? 2 : 1,
                                  offset,
                                  length,
                                  FileInfo->Dloc->DataLoc.Length);
            return STATUS_FILE_CORRUPT_ERROR;
        }
        if (FileInfo->Dloc->DataLoc.Length < 0 ||
            (uint64)offset + length > (uint64)FileInfo->Dloc->DataLoc.Length)
        {
            UDFReTagFailureReason(Vcb, 4, offset, length, FileInfo->Dloc->DataLoc.Length);
            return STATUS_FILE_CORRUPT_ERROR;
        }
        Window->Entry[0] = entry;
        count = 1;
        while (count < UDF_RETAG_WINDOW_FIDS)
        {
            /* Do not consume the first entry of the next window. The scan
             * and its index pointers remain under the caller's directory
             * ownership; no table cursor escapes across released locks. */
            lookahead = *ScanContext;
            next = UDFDirIndexScan(&lookahead, NULL);
            if (!next || (uint64)next->Offset != (uint64)offset + length ||
                next->Length < sizeof(tag) || next->Length > UDF_RETAG_WINDOW_BYTES - length ||
                (uint64)next->Offset + next->Length > (uint64)FileInfo->Dloc->DataLoc.Length)
                break;
            Window->Entry[count++] = next;
            length += next->Length;
            *ScanContext = lookahead;
        }
        UDF_METADATA_COUNT(Vcb, 28);
        status = UDFReadFile__(IrpContext, Vcb, FileInfo, offset, length, FALSE, Window->Bytes);
        if (!NT_SUCCESS(status))
        {
            UDFReTagFailureReason(Vcb, 16, offset, length, FileInfo->Dloc->DataLoc.Length);
            return status;
        }
        for (i = 0; i < count; i++)
        {
            entry = Window->Entry[i];
            lba = UDFExtentOffsetToLba(Vcb,
                                       FileInfo->Dloc->DataLoc.Mapping,
                                       entry->Offset,
                                       NULL,
                                       NULL,
                                       NULL,
                                       NULL);
            if (lba == LBA_OUT_OF_EXTENT)
            {
                UDFReTagFailureReason(Vcb,
                                      8,
                                      entry->Offset,
                                      entry->Length,
                                      FileInfo->Dloc->DataLoc.Length);
                return STATUS_FILE_CORRUPT_ERROR;
            }
            UDFSetUpTag(Vcb,
                        (tag *)(Window->Bytes + entry->Offset - offset),
                        (uint16)entry->Length,
                        UDFPhysLbaToPart(Vcb, RefPartNum, lba),
                        0);
            UDF_METADATA_COUNT(Vcb, 23);
            curFileInfo = entry->FileInfo;
            if (curFileInfo && curFileInfo->FileIdent)
            {
                FileInfo->Dloc->FELoc.Modified = TRUE;
                FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
            }
        }
        /* Same lower mapping/primary/mirror and short-I/O checks as the
         * previous per-FID path. No FID points to a not-yet-flushed new FE. */
        UDF_METADATA_COUNT(Vcb, 24);
        status = UDFWriteFile__(IrpContext,
                                Vcb,
                                FileInfo,
                                offset,
                                length,
                                FALSE,
                                Window->Bytes,
                                &written);
        if (!NT_SUCCESS(status) || written != length)
        {
            UDFReTagFailureReason(Vcb, 32, offset, length, FileInfo->Dloc->DataLoc.Length);
            return NT_SUCCESS(status) ? STATUS_IO_DEVICE_ERROR : status;
        }
        /* The retagged descriptors have reached the normal paired writer.
         * Keep genuine pending FID changes dirty, but do not mark a clean
         * FID dirty solely for its already-written tag. FlushFI and batched
         * FID publication rebuild that tag before any later content write;
         * neither depends on the cached FileIdent tag being current here.
         * Do not mutate child buffers under only the directory ownership. */
    }
    return STATUS_SUCCESS;
}

/*
    This routine rebuilds tags for all entries from Dir.
 */
NTSTATUS
UDFReTagDirectory(IN PIRP_CONTEXT IrpContext,
                  IN PVCB Vcb,
                  IN OUT PUDF_FILE_INFO FileInfo // source (opened)
)
{
    uint32 l;
    uint32 Offset;
    int8 *Buf;
    NTSTATUS status = STATUS_SUCCESS;
    SIZE_T WrittenBytes;
    PUDF_FILE_INFO curFileInfo;
    PDIR_INDEX_ITEM DirNdx;
    UDF_DIR_SCAN_CONTEXT ScanContext;
    uint16 RefPartNum;

    ValidateFileInfo(FileInfo);
    PDIR_INDEX_HDR hDirNdx = FileInfo->Dloc->DirIndex;
    if (!hDirNdx)
        return STATUS_NOT_A_DIRECTORY;

    // do not pack dirs on unchanged disks
    if (!Vcb->Modified)
        return STATUS_SUCCESS;

    if (((hDirNdx->DIFlags & UDF_DI_FLAG_INIT_IN_ICB) ? TRUE : FALSE) ==
        ((FileInfo->Dloc->DataLoc.Offset) ? TRUE : FALSE))
    {
        return STATUS_SUCCESS;
    }

    /* External appends may already be owned while old in-ICB tags still
     * need relocation. Retag only materialized payload, never a RAM-only
     * generation; keep DIFlags unchanged on any failed or short drain. */
    status = UDFFlushDirectoryAppend(IrpContext, Vcb, FileInfo);
    if (!NT_SUCCESS(status))
        return status;

    // start packing
    Buf = (int8 *)DbgAllocatePool(PagedPool, Vcb->SectorSize * 2);
    if (!Buf)
        return STATUS_INSUFFICIENT_RESOURCES;

    Offset = UDFDirIndex(hDirNdx, 1)->Offset;

    if (!UDFDirIndexInitScan(FileInfo, &ScanContext, 1))
    {
        DbgFreePool(Buf);
        return STATUS_SUCCESS;
    }

    ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation);
    RefPartNum =
        (uint16)UDFGetRefPartNumByPhysLba(Vcb, FileInfo->Dloc->FELoc.Mapping[0].extLocation);
    ASSERT(RefPartNum != -1);

    /* The general optical/in-ICB path stays unchanged. Failure to obtain
     * the optional larger buffer uses the original per-FID implementation. */
    if (Vcb->VcbCondition == VcbMounted && !Vcb->CDR_Mode && Vcb->SectorSize == 512 &&
        !FileInfo->Dloc->DataLoc.Offset &&
        (Vcb->UdfRevision == 0x201 || Vcb->UdfRevision == 0x250) && Vcb->TargetDeviceObject &&
        Vcb->TargetDeviceObject->DeviceType == FILE_DEVICE_DISK &&
        !FlagOn(Vcb->VcbState, VCB_STATE_VOLUME_READ_ONLY | UDF_VCB_FLAGS_DEAD))
    {
        UDF_RETAG_WINDOW *window = DbgAllocatePool(PagedPool, sizeof(*window));
        if (window)
        {
            _SEH2_TRY
            {
                status = UDFReTagDirectoryWindows(IrpContext,
                                                  Vcb,
                                                  FileInfo,
                                                  RefPartNum,
                                                  &ScanContext,
                                                  window);
            }
            _SEH2_FINALLY
            {
                DbgFreePool(window);
                DbgFreePool(Buf);
            }
            _SEH2_END;
            if (!NT_SUCCESS(status))
            {
                UDF_METADATA_COUNT(Vcb, 29);
                return status;
            }
            goto retag_complete;
        }
    }

    while ((DirNdx = UDFDirIndexScan(&ScanContext, NULL)))
    {
        if (!DirNdx->Length && !DirNdx->Offset)
            continue;
        /* The low-memory/general fallback must use the same ownership
         * rule; it must not fabricate a FID from a short-success EOF read. */
        if (UDFReTagOwnsUnwrittenFid(FileInfo, DirNdx))
        {
            UDFReTagCountPending(Vcb);
            continue;
        }
        if (FileInfo->Dloc->DataLoc.Length < 0 ||
            (uint64)DirNdx->Offset + DirNdx->Length > (uint64)FileInfo->Dloc->DataLoc.Length)
        {
            UDFReTagFailureReason(Vcb,
                                  4,
                                  DirNdx->Offset,
                                  DirNdx->Length,
                                  FileInfo->Dloc->DataLoc.Length);
            UDF_METADATA_COUNT(Vcb, 29);
            DbgFreePool(Buf);
            return STATUS_FILE_CORRUPT_ERROR;
        }
        UDF_METADATA_COUNT(Vcb, 28);
        status = UDFReadFile__(IrpContext,
                               Vcb,
                               FileInfo,
                               Offset = DirNdx->Offset,
                               l = DirNdx->Length,
                               FALSE,
                               Buf);
        if (!NT_SUCCESS(status))
        {
            DbgFreePool(Buf);
            return status;
        }
        UDF_METADATA_COUNT(Vcb, 23);
        curFileInfo = DirNdx->FileInfo;
        // write modified
        UDFSetUpTag(Vcb,
                    (tag *)Buf,
                    (uint16)l,
                    UDFPhysLbaToPart(Vcb,
                                     RefPartNum,
                                     UDFExtentOffsetToLba(Vcb,
                                                          FileInfo->Dloc->DataLoc.Mapping,
                                                          Offset,
                                                          NULL,
                                                          NULL,
                                                          NULL,
                                                          NULL)),
                    0);

        if (curFileInfo && curFileInfo->FileIdent)
        {
            FileInfo->Dloc->FELoc.Modified = TRUE;
            FileInfo->Dloc->FE_Flags |= UDF_FE_FLAG_FE_MODIFIED;
        }

        UDF_METADATA_COUNT(Vcb, 24);
        status = UDFWriteFile__(IrpContext, Vcb, FileInfo, Offset, l, FALSE, Buf, &WrittenBytes);
        if (!NT_SUCCESS(status) || WrittenBytes != l)
        {
            DbgFreePool(Buf);
            return NT_SUCCESS(status) ? STATUS_IO_DEVICE_ERROR : status;
        }
        if (curFileInfo)
        {
            DirNdx->FI_Flags |= UDF_FI_FLAG_FI_MODIFIED;
        }
    }
    // resize DirIndex
    DbgFreePool(Buf);

retag_complete:
    hDirNdx->DIFlags &= ~UDF_DI_FLAG_INIT_IN_ICB;
    hDirNdx->DIFlags |= (FileInfo->Dloc->DataLoc.Offset ? UDF_DI_FLAG_INIT_IN_ICB : 0);
    return status;

} // end UDFReTagDirectory()

/*
    This routine performs search for specified file in specified directory &
    returns corresponding offset in extent if found.
 */
NTSTATUS
UDFFindFile(IN PVCB Vcb,
            IN BOOLEAN IgnoreCase,
            IN BOOLEAN NotDeleted,
            IN PUNICODE_STRING Name,
            IN PUDF_FILE_INFO DirInfo,
            IN OUT uint_di *Index // IN:start index OUT:found file index
)
{
    //    PDIR_INDEX_HDR hDirIndex = DirInfo->Dloc->DirIndex;
    UNICODE_STRING ShortName;
    WCHAR ShortNameBuffer[13];
    PDIR_INDEX_ITEM DirNdx;
    UDF_DIR_SCAN_CONTEXT ScanContext;
    uint_di j = (-1), k = (-1);
    HASH_ENTRY hashes;
    BOOLEAN CanBe8d3;

    UDFBuildHashEntry(Vcb, Name, &hashes, HASH_POSIX | HASH_ULFN);

    if ((CanBe8d3 = UDFCanNameBeA8dot3(Name)))
    {
        ShortName.MaximumLength = 13 * sizeof(WCHAR);
        ShortName.Buffer = (PWCHAR)&ShortNameBuffer;
    }

    if (!UDFDirIndexInitScan(DirInfo, &ScanContext, (*Index)))
        return STATUS_OBJECT_NAME_NOT_FOUND;

    if (!IgnoreCase && !CanBe8d3)
    {
        // perform case sensetive sequential directory scan

        while ((DirNdx = UDFDirIndexScan(&ScanContext, NULL)))
        {
            if ((DirNdx->hashes.hPosix == hashes.hPosix) && DirNdx->FName.Buffer &&
                (!RtlCompareUnicodeString(&(DirNdx->FName), Name, FALSE)) &&
                ((!UDFIsDeleted(DirNdx)) || (!NotDeleted)))
            {
                (*Index) = ScanContext.i;
                return STATUS_SUCCESS;
            }
        }
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    if (hashes.hPosix == hashes.hLfn)
    {

        while ((DirNdx = UDFDirIndexScan(&ScanContext, NULL)))
        {
            if (!DirNdx->FName.Buffer || (NotDeleted && UDFIsDeleted(DirNdx)))
                continue;
            if ((DirNdx->hashes.hLfn == hashes.hLfn) &&
                (!RtlCompareUnicodeString(&(DirNdx->FName), Name, IgnoreCase)))
            {
                (*Index) = ScanContext.i;
                return STATUS_SUCCESS;
            }
            else if (CanBe8d3 && !(DirNdx->FI_Flags & UDF_FI_FLAG_DOS) &&
                     (DirNdx->hashes.hDos == hashes.hLfn) && (k == (uint_di)(-1)))
            {
                UDFGetDirNdxShortName(Vcb, DirNdx, ScanContext.i < 2, &ShortName);
                if (!RtlCompareUnicodeString(&ShortName, Name, IgnoreCase))
                    k = ScanContext.i;
            }
        }
    }
    else
    {

        while ((DirNdx = UDFDirIndexScan(&ScanContext, NULL)))
        {
            // perform sequential directory scan
            if (!DirNdx->FName.Buffer || (NotDeleted && UDFIsDeleted(DirNdx)))
                continue;
            if ((DirNdx->hashes.hPosix == hashes.hPosix) &&
                (!RtlCompareUnicodeString(&(DirNdx->FName), Name, FALSE)))
            {
                (*Index) = ScanContext.i;
                return STATUS_SUCCESS;
            }
            else if ((DirNdx->hashes.hLfn == hashes.hLfn) && (j == (uint_di)(-1)) &&
                     (!RtlCompareUnicodeString(&(DirNdx->FName), Name, IgnoreCase)))
            {
                j = ScanContext.i;
            }
            else if (CanBe8d3 && !(DirNdx->FI_Flags & UDF_FI_FLAG_DOS) &&
                     (DirNdx->hashes.hDos == hashes.hLfn) && (k == (uint_di)(-1)))
            {
                UDFGetDirNdxShortName(Vcb, DirNdx, ScanContext.i < 2, &ShortName);
                if (!RtlCompareUnicodeString(&ShortName, Name, IgnoreCase))
                {
                    k = ScanContext.i;
                }
            }
        }
    }

    if (j != (uint_di)(-1))
    {
        (*Index) = j;
        return STATUS_SUCCESS;
    }
    else if (k != (uint_di)(-1))
    {
        (*Index) = k;
        return STATUS_SUCCESS;
    }

    return STATUS_OBJECT_NAME_NOT_FOUND;

} // end UDFFindFile()

/*
    Find file in directory and fill enumeration context.
    This separates search from open, allowing caller to inspect
    the found entry before opening.
*/
NTSTATUS
UDFFindDirEntry(IN PVCB Vcb,
                IN PUDF_FILE_INFO DirInfo,
                IN PUNICODE_STRING FileName,
                IN BOOLEAN IgnoreCase,
                IN BOOLEAN NotDeleted,
                OUT PDIR_ENUM_CONTEXT DirContext)
{
    NTSTATUS status;
    uint_di Index = 0;

    // Initialize context
    RtlZeroMemory(DirContext, sizeof(DIR_ENUM_CONTEXT));
    DirContext->ParentInfo = DirInfo;

    if (!DirInfo->Dloc->DirIndex)
    {
        return STATUS_NOT_A_DIRECTORY;
    }

    DirContext->DirIndex = DirInfo->Dloc->DirIndex;

    // Find the file
    status = UDFFindFile(Vcb, IgnoreCase, NotDeleted, FileName, DirInfo, &Index);
    if (!NT_SUCCESS(status))
    {
        return status;
    }

    // Get the directory entry
    DirContext->DirNdx = UDFDirIndex(DirContext->DirIndex, Index);
    if (!DirContext->DirNdx)
    {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    DirContext->Index = Index;
    return STATUS_SUCCESS;

} // end UDFFindDirEntry()

/*
    This routine returns pointer to parent DirIndex
*/
PDIR_INDEX_HDR
UDFGetDirIndexByFileInfo(IN PUDF_FILE_INFO FileInfo)
{
    ValidateFileInfo(FileInfo);

    if (!FileInfo)
    {
        BrutePoint();
        return NULL;
    }
    if (FileInfo->ParentFile)
    {
        ValidateFileInfo(FileInfo->ParentFile);

        if (UDFIsAStreamDir(FileInfo))
            return NULL;
        if (FileInfo->ParentFile->Dloc)
            return FileInfo->ParentFile->Dloc->DirIndex;
        return NULL;
    }
    if (FileInfo->Dloc)
        return FileInfo->Dloc->DirIndex;
    return NULL;
}

/*
    File Data Location support routines (UDFXxxDloc)
    This group is responsible for caching FE locations
    If requested FE referenced by another FI the file is assumed to be linked
    All linked files reference to common Data Location (& attr) structure
 */

/*
    Check if given FE is already in use
 */
LONG
UDFFindDloc(IN PVCB Vcb, IN uint32 Lba)
{
    ULONG Low = 0;
    ULONG High = Vcb->DlocLbaCount;

    if (!Vcb->DlocList || !Vcb->DlocLbaIndex || !Lba)
        return -1;

    while (Low < High)
    {
        ULONG Mid = Low + (High - Low) / 2;
        ULONG Index = Vcb->DlocLbaIndex[Mid];

        if (Vcb->DlocList[Index].Lba < Lba)
            Low = Mid + 1;
        else
            High = Mid;
    }

    if (Low < Vcb->DlocLbaCount && Vcb->DlocList[Vcb->DlocLbaIndex[Low]].Lba == Lba)
        return Vcb->DlocLbaIndex[Low];
    return -1;
} // end UDFFindDloc()

/*
    Check if given FE is already stored in memory
 */
LONG
UDFFindDlocInMem(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    ULONG Index;

    if (!Vcb->DlocList || !Dloc || !Dloc->CacheIndex)
        return -1;

    Index = Dloc->CacheIndex - 1;
    if (Index >= Vcb->DlocCount || Vcb->DlocList[Index].Dloc != Dloc)
        return -1;
    return (LONG)Index;
} // end UDFFindDlocInMem()

/* DlocResource serializes the sorted index. Use one lower bound for
 * insertion and removal, including equal-LBA slot ordering. */
static ULONG
UDFDlocIndexPosition(PVCB Vcb, ULONG Index)
{
    ULONG Low = 0;
    ULONG High = Vcb->DlocLbaCount;
    while (Low < High)
    {
        ULONG Mid = Low + (High - Low) / 2;
        ULONG Current = Vcb->DlocLbaIndex[Mid];
        if (Vcb->DlocList[Current].Lba < Vcb->DlocList[Index].Lba ||
            (Vcb->DlocList[Current].Lba == Vcb->DlocList[Index].Lba && Current < Index))
            Low = Mid + 1;
        else
            High = Mid;
    }
    return Low;
}

static VOID
UDFInsertDlocLbaIndex(IN PVCB Vcb, IN ULONG Index)
{
    ULONG Low = UDFDlocIndexPosition(Vcb, Index);
    for (ULONG i = Vcb->DlocLbaCount; i > Low; i--)
        Vcb->DlocLbaIndex[i] = Vcb->DlocLbaIndex[i - 1];
    Vcb->DlocLbaIndex[Low] = Index;
    Vcb->DlocLbaCount++;
}

static BOOLEAN
UDFRemoveDlocLbaIndex(IN PVCB Vcb, IN ULONG Index)
{
    ULONG Low = UDFDlocIndexPosition(Vcb, Index);
    if (Low == Vcb->DlocLbaCount || Vcb->DlocLbaIndex[Low] != Index)
        return FALSE;
    for (ULONG i = Low; i + 1 < Vcb->DlocLbaCount; i++)
        Vcb->DlocLbaIndex[i] = Vcb->DlocLbaIndex[i + 1];
    Vcb->DlocLbaCount--;
    return TRUE;
}

/*
    Find free cache entry
 */
LONG
UDFFindFreeDloc(IN PVCB Vcb, IN uint32 Lba)
{
    PUDF_DATALOC_INDEX OldList = Vcb->DlocList;
    PULONG OldIndex = Vcb->DlocLbaIndex;
    ULONG OldCount = Vcb->DlocCount;
    PUDF_DATALOC_INDEX DlocList;
    PULONG LbaIndex;
    ULONG NewCount;

    UNREFERENCED_PARAMETER(Lba);
    // DlocResource protects the cache and the first-free lower bound.
    if (Vcb->DlocLbaCount > OldCount ||
        (OldCount ? (!OldList || !OldIndex) : (OldList || OldIndex)))
        return -1;
    for (ULONG i = Vcb->DlocFreeHint <= OldCount ? Vcb->DlocFreeHint : 0;
         i < OldCount; i++)
    {
        if (!OldList[i].Dloc)
            return (LONG)i;
    }

    // The allocation wrappers round up, and the old realloc helper takes
    // ULONG byte lengths. Check both array sizes before adding capacity.
    if (OldCount > (MAXULONG - MY_HEAP_ALIGN) / sizeof(UDF_DATALOC_INDEX) -
                       DLOC_LIST_GRANULARITY ||
        OldCount > (MAXULONG - MY_HEAP_ALIGN) / sizeof(ULONG) - DLOC_LIST_GRANULARITY)
        return -1;
    NewCount = OldCount + DLOC_LIST_GRANULARITY;

    // Stage both arrays, including the initial allocation, before changing
    // the live cache. A failed second allocation leaves the old owner intact.
    DlocList = (PUDF_DATALOC_INDEX)MyAllocatePoolTag__(NonPagedPool,
                                                     sizeof(UDF_DATALOC_INDEX) * NewCount,
                                                     MEM_DLOC_NDX_TAG);
    if (!DlocList)
        return -1;
    LbaIndex = (PULONG)MyAllocatePoolTag__(NonPagedPool,
                                         sizeof(ULONG) * NewCount,
                                         MEM_DLOC_NDX_TAG);
    if (!LbaIndex)
    {
        MyFreePool__(DlocList);
        return -1;
    }
    if (OldCount)
    {
        RtlCopyMemory(DlocList, OldList, sizeof(UDF_DATALOC_INDEX) * OldCount);
        RtlCopyMemory(LbaIndex, OldIndex, sizeof(ULONG) * Vcb->DlocLbaCount);
    }
    RtlZeroMemory(DlocList + OldCount, DLOC_LIST_GRANULARITY * sizeof(UDF_DATALOC_INDEX));

    Vcb->DlocList = DlocList;
    Vcb->DlocLbaIndex = LbaIndex;
    Vcb->DlocCount = NewCount;
    if (OldCount)
    {
        MyFreePool__(OldList);
        MyFreePool__(OldIndex);
    }
    else
        Vcb->DlocFreeHint = 0;
    return (LONG)OldCount;
} // end UDFFindFreeDloc()

/*
 */
NTSTATUS
UDFAcquireDloc(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    UDFAcquireResourceExclusive(&(Vcb->DlocResource2), TRUE);
    if (Dloc->FE_Flags & UDF_FE_FLAG_UNDER_INIT)
    {
        UDFReleaseResource(&(Vcb->DlocResource2));
        return STATUS_SHARING_PAUSED;
    }
    Dloc->FE_Flags |= UDF_FE_FLAG_UNDER_INIT;
    UDFReleaseResource(&(Vcb->DlocResource2));
    return STATUS_SUCCESS;
} // end UDFAcquireDloc()

/*
 */
NTSTATUS
UDFReleaseDloc(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    UDFAcquireResourceExclusive(&(Vcb->DlocResource2), TRUE);
    Dloc->FE_Flags &= ~UDF_FE_FLAG_UNDER_INIT;
    UDFReleaseResource(&(Vcb->DlocResource2));
    return STATUS_SUCCESS;
} // end UDFReleaseDloc()

/*
    Try to store FE location in cache
    If it is already in use, caller will be informed about it
 */
static NTSTATUS
UDFStoreDlocInternal(IN PVCB Vcb, IN PUDF_FILE_INFO fi, IN uint32 Lba,
                     IN BOOLEAN NewOnly)
{
    LONG i;
    PUDF_DATALOC_INFO Dloc;
    NTSTATUS status = STATUS_SUCCESS;

    if (!Lba || Lba == (ULONG)-1)
        return STATUS_INVALID_PARAMETER;
    UDFAcquireResourceExclusive(&(Vcb->DlocResource), TRUE);
    _SEH2_TRY
    {
        i = UDFFindDloc(Vcb, Lba);
        if (i != -1)
        {
            /* Opening an existing ICB may share a Dloc. A newly allocated
             * FE must never overwrite one already in the cache. */
            if (NewOnly)
                try_return(status = STATUS_FILE_CORRUPT_ERROR);
            Dloc = Vcb->DlocList[i].Dloc;
            if (Dloc->FE_Flags & UDF_FE_FLAG_RETIRING)
                try_return(status = STATUS_SHARING_PAUSED);
            if (!NT_SUCCESS(UDFAcquireDloc(Vcb, Dloc)))
                try_return(status = STATUS_SHARING_PAUSED);
            /* Publish the link in the same critical section as the cache hit.
             * A sole-owner retirement must never miss an attached FI. */
            if (!Dloc->LinkedFileInfo || !Dloc->LinkedFileInfo->NextLinkedFile ||
                !Dloc->LinkedFileInfo->PrevLinkedFile ||
                Dloc->LinkedFileInfo->NextLinkedFile->PrevLinkedFile != Dloc->LinkedFileInfo ||
                Dloc->LinkedFileInfo->PrevLinkedFile->NextLinkedFile != Dloc->LinkedFileInfo ||
                Dloc->LinkedFileInfo->Dloc != Dloc || fi->Dloc ||
                fi->NextLinkedFile != fi || fi->PrevLinkedFile != fi)
            {
                UDFReleaseDloc(Vcb, Dloc);
                try_return(status = STATUS_FILE_CORRUPT_ERROR);
            }
            fi->Dloc = Dloc;
            UDFInsertLinkedFile(fi, Dloc->LinkedFileInfo);
            UDFReleaseDloc(Vcb, Dloc);
#if defined UDF_DBG
            if (fi->Dloc->CommonFcb)
            {
                ASSERT((uintptr_t)(fi->Dloc->CommonFcb) != 0xDEADDA7A);
                ASSERT_FCB(fi->Dloc->CommonFcb);
            }
#endif
            try_return(status = STATUS_SUCCESS);
        }
        i = UDFFindFreeDloc(Vcb, Lba);
        if (i == -1)
            try_return(status = STATUS_INSUFFICIENT_RESOURCES);
        Dloc = (PUDF_DATALOC_INFO)MyAllocatePoolTag__(UDF_DATALOC_INFO_MT,
                                                     sizeof(UDF_DATALOC_INFO),
                                                     MEM_DLOC_INF_TAG);
        if (!Dloc)
            try_return(status = STATUS_INSUFFICIENT_RESOURCES);
        RtlZeroMemory(Dloc, sizeof(UDF_DATALOC_INFO));
        Dloc->CacheIndex = (ULONG)i + 1;
        Dloc->LinkedFileInfo = fi;
        /* The record is still private under DlocResource. Set UNDER_INIT
         * before publication, rather than locking an unpublished object. */
        Dloc->FE_Flags = UDF_FE_FLAG_UNDER_INIT;
        fi->Dloc = Dloc;
        Vcb->DlocList[i].Lba = Lba;
        Vcb->DlocList[i].Dloc = Dloc;
        UDFInsertDlocLbaIndex(Vcb, i);
        Vcb->DlocFreeHint = (ULONG)i + 1;
    try_exit:
        NOTHING;
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&(Vcb->DlocResource));
    }
    _SEH2_END;
    return status;
}

NTSTATUS
UDFStoreDloc(IN PVCB Vcb, IN PUDF_FILE_INFO fi, IN uint32 Lba)
{
    return UDFStoreDlocInternal(Vcb, fi, Lba, FALSE);
}

NTSTATUS
UDFStoreNewDloc(IN PVCB Vcb, IN PUDF_FILE_INFO fi, IN uint32 Lba)
{
    return UDFStoreDlocInternal(Vcb, fi, Lba, TRUE);
} // end UDFStoreDloc()

/* Last-FI cleanup reserves the cache identity before destroying its
 * mappings. Existing namespace serialization must still exclude holders
 * of raw FileInfo/Dloc pointers. Do not hold DlocResource across I/O. */
BOOLEAN
UDFBeginDlocRetirement(PVCB Vcb, PUDF_FILE_INFO FileInfo)
{
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;
    BOOLEAN Ready = FALSE;
    LONG Index;
    ULONG Position;

    UDFAcquireResourceExclusive(&Vcb->DlocResource, TRUE);
    if (Dloc && !(Dloc->FE_Flags & UDF_FE_FLAG_RETIRING) &&
        Dloc->LinkedFileInfo == FileInfo && !Dloc->CommonFcb && !Dloc->LinkRefCount &&
        !FileInfo->Fcb && !FileInfo->RefCount && !FileInfo->OpenCount &&
        FileInfo->NextLinkedFile == FileInfo && FileInfo->PrevLinkedFile == FileInfo)
    {
        Index = UDFFindDlocInMem(Vcb, Dloc);
        if (!Dloc->CacheIndex)
            Ready = TRUE;
        else if (Index != -1 && Vcb->DlocLbaIndex && Vcb->DlocLbaCount <= Vcb->DlocCount)
        {
            Position = UDFDlocIndexPosition(Vcb, (ULONG)Index);
            Ready = Position < Vcb->DlocLbaCount && Vcb->DlocLbaIndex[Position] == (ULONG)Index;
        }
        if (Ready)
            Dloc->FE_Flags |= UDF_FE_FLAG_RETIRING;
    }
    UDFReleaseResource(&Vcb->DlocResource);
    return Ready;
}

/* Remove the exact indexed owner. An inconsistent index does not grant
 * permission to free it. Allow an already unlinked owner only for the
 * free path, where an earlier delete may have removed the key. */
static NTSTATUS
UDFDetachDlocCache(PVCB Vcb, PUDF_DATALOC_INFO Dloc, BOOLEAN AllowUnlinked)
{
    LONG i;
    NTSTATUS Status = STATUS_INVALID_PARAMETER;

    UDFAcquireResourceExclusive(&Vcb->DlocResource, TRUE);
    i = UDFFindDlocInMem(Vcb, Dloc);
    if (i != -1)
    {
        if (Vcb->DlocLbaIndex && Vcb->DlocLbaCount <= Vcb->DlocCount &&
            UDFRemoveDlocLbaIndex(Vcb, i))
        {
            Dloc->CacheIndex = 0;
            RtlZeroMemory(&Vcb->DlocList[i], sizeof(UDF_DATALOC_INDEX));
            Vcb->DlocFreeHint = min(Vcb->DlocFreeHint, (ULONG)i);
            Status = STATUS_SUCCESS;
        }
        else
            Status = STATUS_FILE_CORRUPT_ERROR;
    }
    else if (AllowUnlinked && !Dloc->CacheIndex)
        Status = STATUS_SUCCESS;
    UDFReleaseResource(&Vcb->DlocResource);
    return Status;
}

NTSTATUS
UDFRemoveDloc(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    NTSTATUS Status;
    if (!UDFReleaseDirectoryAppend(Vcb, Dloc))
        return STATUS_CANNOT_DELETE;
    UDFAbandonDeletePrefreeDloc(Vcb, Dloc);
    Status = UDFDetachDlocCache(Vcb, Dloc, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;
    UDFReleaseDirectoryFECheckpoint(Vcb, Dloc);
    if (UDFCowDataDiscardState(Dloc))
        UDFCowFail(Vcb, STATUS_IO_DEVICE_ERROR);
    MyFreePool__(Dloc);
    return STATUS_SUCCESS;
} // end UDFRemoveDloc()

NTSTATUS
UDFUnlinkDloc(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    return UDFDetachDlocCache(Vcb, Dloc, FALSE);
} // end UDFUnlinkDloc()

NTSTATUS
UDFFreeDloc(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc)
{
    NTSTATUS Status;
    if (!UDFReleaseDirectoryAppend(Vcb, Dloc))
        return STATUS_CANNOT_DELETE;
    UDFAbandonDeletePrefreeDloc(Vcb, Dloc);
    if (Dloc->CowDataFrees || Dloc->CowDataPrivate)
        UDFCowDataDlocGone(Vcb, Dloc);
    Status = UDFDetachDlocCache(Vcb, Dloc, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;
    UDFReleaseDirectoryFECheckpoint(Vcb, Dloc);
    MyFreePool__(Dloc);
    return STATUS_SUCCESS;
} // end UDFFreeDloc()

/*
    This routine updates Dloc LBA after relocation
 */
NTSTATUS
UDFRelocateDloc(IN PVCB Vcb, IN PUDF_DATALOC_INFO Dloc, IN uint32 NewLba)
{
    LONG i, Existing;
    NTSTATUS Status = STATUS_FILE_CORRUPT_ERROR;

    if (!NewLba || NewLba == (ULONG)-1)
        return STATUS_INVALID_PARAMETER;
    UDFAcquireResourceExclusive(&Vcb->DlocResource, TRUE);
    i = UDFFindDlocInMem(Vcb, Dloc);
    if (!Dloc->CacheIndex)
        Status = STATUS_SUCCESS;
    else if (i != -1 && Vcb->DlocLbaIndex && Vcb->DlocLbaCount <= Vcb->DlocCount &&
             !(Dloc->FE_Flags & UDF_FE_FLAG_RETIRING))
    {
        Existing = UDFFindDloc(Vcb, NewLba);
        if ((Existing == -1 || Existing == i) && UDFRemoveDlocLbaIndex(Vcb, i))
        {
            Vcb->DlocList[i].Lba = NewLba;
            UDFInsertDlocLbaIndex(Vcb, i);
            Status = STATUS_SUCCESS;
        }
    }
    UDFReleaseResource(&Vcb->DlocResource);
    return Status;
} // end UDFRelocateDloc()

/*
    Release FE cache
 */
void
UDFReleaseDlocList(IN PVCB Vcb)
{
    if (!Vcb->DlocList)
        return;
    UDFAcquireResourceExclusive(&(Vcb->DlocResource), TRUE);
    _SEH2_TRY
    {
        for (uint32 i = 0; i < Vcb->DlocCount; i++)
        {
            if (Vcb->DlocList[i].Dloc)
            {
                UDFReleaseDirectoryFECheckpoint(Vcb, Vcb->DlocList[i].Dloc);
                UDFCowDataDiscardState(Vcb->DlocList[i].Dloc);
                MyFreePool__(Vcb->DlocList[i].Dloc);
            }
        }
        MyFreePool__(Vcb->DlocLbaIndex);
        MyFreePool__(Vcb->DlocList);
        Vcb->DlocList = NULL;
        Vcb->DlocLbaIndex = NULL;
        Vcb->DlocCount = 0;
        Vcb->DlocFreeHint = 0;
        Vcb->DlocLbaCount = 0;
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&(Vcb->DlocResource));
    }
    _SEH2_END;
} // end UDFReleaseDlocList()

/*
    This routine walks through Linked/Parallel FI chain and looks for
    FE with same Index & Parent File
 */
PUDF_FILE_INFO
UDFLocateParallelFI(PUDF_FILE_INFO di, // parent FileInfo
                    uint_di i,         // Index
                    PUDF_FILE_INFO fi  // FileInfo to start search from
)
{
    PUDF_FILE_INFO ParFileInfo = fi->NextLinkedFile;
    //    PUDF_DATALOC_INFO Dloc = di->Dloc;
    while ((ParFileInfo != fi) && ((ParFileInfo->ParentFile != di) || (ParFileInfo->Index != i)))
    {
        ParFileInfo = ParFileInfo->NextLinkedFile;
    }
    return ParFileInfo;
    //   BrutePoint();
} // end UDFLocateParallelFI()

/*
    This routine walks through Linked/Parallel FI chain and looks for
    FE with same Index & Parent Dloc
 */
PUDF_FILE_INFO
UDFLocateAnyParallelFI(PUDF_FILE_INFO fi // FileInfo to start search from
)
{
    PUDF_FILE_INFO ParFileInfo = fi->NextLinkedFile;
    PUDF_DATALOC_INFO Dloc;

    if (!fi->ParentFile)
        return ParFileInfo != fi ? ParFileInfo : NULL;
    Dloc = fi->ParentFile->Dloc;
    if (!Dloc)
        return NULL;

    /* A file-ID or partially opened FI can share this Dloc without a
     * parent. It is not a parallel name in the caller's directory. */
    while (ParFileInfo && ParFileInfo != fi)
    {
        if (ParFileInfo->Index == fi->Index && ParFileInfo->ParentFile &&
            ParFileInfo->ParentFile->Dloc == Dloc)
            return ParFileInfo;
        ParFileInfo = ParFileInfo->NextLinkedFile;
    }
    return NULL;
} // end UDFLocateAnyParallelFI()

void
UDFInsertLinkedFile(PUDF_FILE_INFO fi, // FileInfo to be added to chain
                    PUDF_FILE_INFO fi2 // any FileInfo fro the chain
)
{
    fi->NextLinkedFile = fi2->NextLinkedFile;
    fi->PrevLinkedFile = fi2;
    fi->NextLinkedFile->PrevLinkedFile = fi->PrevLinkedFile->NextLinkedFile = fi;
    return;
} // end UDFInsertLinkedFile()
