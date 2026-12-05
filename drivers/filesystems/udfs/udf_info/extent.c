////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*
        Module name:

   extent.cpp

        Abstract:

   This file contains filesystem-specific routines
   responsible for extent & mapping management

*/

#include "udf.h"

#define UDF_BUG_CHECK_ID UDF_FILE_UDF_INFO_EXTENT

/*
    This routine converts offset in extent to Lba & returns offset in the 1st
    sector & bytes before end of block.
    Here we assume no references to AllocDescs
 */
static uint32
UDFExtentOffsetToLbaFromIndex(IN PVCB Vcb,
                              IN PEXTENT_MAP Extent, // Extent array
                              IN int64 Offset,       // offset in extent
                              IN uint32 StartIndex,
                              IN uint32 StartBlock,
                              OUT uint32 *SectorOffset,
                              OUT PSIZE_T AvailLength, // available data in this block
                              OUT uint32 *Flags,
                              OUT uint32 *Index)
{
    uint32 j = StartIndex, l, BSh = Vcb->SectorShift;
    uint32 Offs, BOffset;
    int64 First;

    if (SectorOffset)
        *SectorOffset = 0;
    if (AvailLength)
        *AvailLength = 0;
    if (Flags)
        *Flags = 0;
    if (Index)
        *Index = (uint32)-1;
    if (!Extent || Offset < 0 || BSh >= 32 || Vcb->SectorSize != (1UL << BSh))
        return LBA_OUT_OF_EXTENT;

    First = (int64)StartBlock << BSh;
    if (Offset < First)
        j = 0;
    else
    {
        Extent += StartIndex;
        Offset -= First;
    }

    // Walk in bytes rather than truncated sector counts. A final partial
    // sector is valid, and total logical lengths can exceed 32-bit sectors.
    ExtPrint(("ExtLen %x\n", Extent->extLength));
    while ((l = Extent->extLength & UDF_EXTENT_LENGTH_MASK) != 0)
    {
        if (Offset < l)
        {
            Offs = (uint32)Offset;
            BOffset = Offs >> BSh;
            if (BOffset > (uint32)-1 - Extent->extLocation ||
                Extent->extLocation + BOffset == LBA_OUT_OF_EXTENT)
                return LBA_OUT_OF_EXTENT;
            if (SectorOffset)
                *SectorOffset = Offs & (Vcb->SectorSize - 1);
            if (AvailLength)
                *AvailLength = l - Offs;
            if (Flags)
                *Flags = Extent->extLength >> 30;
            if (Index)
                *Index = j;
            return Extent->extLocation + BOffset;
        }
        Offset -= l;
        j++;
        Extent++;
    }
    // Some resize callers use the final descriptor's type/index at EOF.
    // Do not read before an empty mapping (including a standalone terminator).
    if (j)
    {
        if (Index)
            *Index = j - 1;
        if (Flags)
            *Flags = Extent[-1].extLength >> 30;
    }
    return LBA_OUT_OF_EXTENT;
} // end UDFExtentOffsetToLba()

uint32
UDFExtentOffsetToLba(IN PVCB Vcb,
                     IN PEXTENT_MAP Extent, // Extent array
                     IN int64 Offset,       // offset in extent
                     OUT uint32 *SectorOffset,
                     OUT PSIZE_T AvailLength, // available data in this block
                     OUT uint32 *Flags,
                     OUT uint32 *Index)
{
    return UDFExtentOffsetToLbaFromIndex(Vcb,
                                         Extent,
                                         Offset,
                                         0,
                                         0,
                                         SectorOffset,
                                         AvailLength,
                                         Flags,
                                         Index);
}

uint32
UDFExtentOffsetToLbaFrom(IN PVCB Vcb,
                         IN PEXTENT_MAP Extent,
                         IN int64 Offset,
                         IN uint32 StartIndex,
                         IN uint32 StartBlock,
                         OUT uint32 *SectorOffset,
                         OUT PSIZE_T AvailLength,
                         OUT uint32 *Flags,
                         OUT uint32 *Index)
{
    return UDFExtentOffsetToLbaFromIndex(Vcb,
                                         Extent,
                                         Offset,
                                         StartIndex,
                                         StartBlock,
                                         SectorOffset,
                                         AvailLength,
                                         Flags,
                                         Index);
}

uint32
UDFNextExtentToLba(IN PVCB Vcb,
                   IN PEXTENT_MAP Extent,   // Extent array
                   OUT PSIZE_T AvailLength, // available data in this block
                   OUT uint32 *Flags,
                   OUT uint32 *Index)
{
    uint32 l = Extent ? Extent->extLength & UDF_EXTENT_LENGTH_MASK : 0;
    (void)Vcb;
    if (AvailLength)
        *AvailLength = l;
    if (Flags)
        *Flags = l ? Extent->extLength >> 30 : 0;
    if (Index)
        *Index = l ? 0 : (uint32)-1;
    return l ? Extent->extLocation : LBA_OUT_OF_EXTENT;
} // end UDFNextExtentToLba()

/*
    This routine locates frag containing specified Lba in extent
 */
ULONG
UDFLocateLbaInExtent(IN PVCB Vcb,
                     IN PEXTENT_MAP Extent, // Extent array
                     IN lba_t lba)
{
    uint32 l, i = 0, BSh = Vcb->SectorShift;

    if (!Extent || BSh >= 32 || Vcb->SectorSize != (1UL << BSh))
        return LBA_OUT_OF_EXTENT;
    while ((l = Extent->extLength & UDF_EXTENT_LENGTH_MASK) != 0)
    {
        uint32 Blocks = ((l - 1) >> BSh) + 1;
        if ((Extent->extLength >> 30) != EXTENT_NOT_RECORDED_NOT_ALLOCATED &&
            (Extent->extLength >> 30) != EXTENT_NEXT_EXTENT_ALLOCDESC &&
            lba >= Extent->extLocation && lba - Extent->extLocation < Blocks)
            return i;
        i++;
        Extent++;
    }
    return LBA_OUT_OF_EXTENT;
} // end UDFLocateLbaInExtent()

/*
    This routine calculates total length of specified extent.
    Here we assume no references to AllocDescs
 */
int64
UDFGetExtentLength(IN PEXTENT_MAP Extent // Extent array
)
{
    if (!Extent)
        return 0;
    int64 i = 0;

    while (Extent->extLength)
    {
        i += (Extent->extLength & UDF_EXTENT_LENGTH_MASK);
        Extent++;
    }

    return i;
} // UDFGetExtentLength()

/*
    This routine appends Zero-terminator to single Extent-entry.
    Such operation makes it compatible with other internal routines
 */
PEXTENT_MAP
__fastcall UDFExtentToMapping_(IN PEXTENT_AD Extent
#ifdef UDF_TRACK_EXTENT_TO_MAPPING
                               ,
                               IN ULONG src,
                               IN ULONG line
#endif //UDF_TRACK_EXTENT_TO_MAPPING
)
{
    PEXTENT_MAP Map;

#ifdef UDF_TRACK_EXTENT_TO_MAPPING
#define UDF_EXT_MAP_MULT 4
#else //UDF_TRACK_EXTENT_TO_MAPPING
#define UDF_EXT_MAP_MULT 2
#endif //UDF_TRACK_EXTENT_TO_MAPPING

    Map = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                           UDF_EXT_MAP_MULT * sizeof(EXTENT_MAP),
                                           MEM_EXTMAP_TAG);
    if (!Map)
        return NULL;
    RtlZeroMemory((int8 *)(Map + 1), sizeof(EXTENT_MAP));
    Map[0].extLength = Extent->extLength;
    Map[0].extLocation = Extent->extLocation;
#ifdef UDF_TRACK_EXTENT_TO_MAPPING
    Map[2].extLength = src;
    Map[2].extLocation = line;
#endif //UDF_TRACK_EXTENT_TO_MAPPING
    return Map;
} // end UDFExtentToMapping()

/*
    This routine calculates file mapping length (in bytes) including
    ZERO-terminator
 */
uint32
UDFGetMappingLength(IN PEXTENT_MAP Extent)
{
    if (!Extent)
        return 0;
    uint32 i = 0;

    while (Extent->extLength)
    {
        i++;
        Extent++;
    }
    i++;
    i *= sizeof(EXTENT_MAP);

    return i; //  i*sizeof(EXTENT_MAP)
} // end UDFGetMappingLength()

/* Append a terminated mapping without consuming either input on failure.
 * The caller owns Extent2 and may publish its allocation only after success.
 * Preserve the existing 64-byte pool allocation granularity. */
BOOLEAN
UDFTryMergeMappings(IN OUT PEXTENT_MAP *Extent, IN PEXTENT_MAP Extent2)
{
    uint32 len, len2, total;
    PEXTENT_MAP NewExt;

    if (!Extent || !*Extent || !Extent2)
        return FALSE;
    len = UDFGetMappingLength(*Extent);
    len2 = UDFGetMappingLength(Extent2);
    if (len < sizeof(EXTENT_MAP) || len2 < sizeof(EXTENT_MAP) ||
        len > MAXULONG - MY_HEAP_ALIGN ||
        len2 - sizeof(EXTENT_MAP) > MAXULONG - MY_HEAP_ALIGN - len)
        return FALSE;
    total = len + len2 - sizeof(EXTENT_MAP);
    NewExt = *Extent;
    if (MyAlignSize__(total) != MyAlignSize__(len))
    {
        NewExt = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, total, MEM_EXTMAP_TAG);
        if (!NewExt)
            return FALSE;
        RtlCopyMemory(NewExt, *Extent, len - sizeof(EXTENT_MAP));
    }
    RtlCopyMemory((int8 *)NewExt + len - sizeof(EXTENT_MAP), Extent2, len2);
    if (NewExt != *Extent)
    {
        MyFreePool__(*Extent);
        *Extent = NewExt;
    }
    return TRUE;
}

PEXTENT_MAP
UDFSplitMetadataMapping(IN PVCB Vcb, IN PEXTENT_MAP Extent)
{
    SIZE_T Avail;
    PEXTENT_MAP NewExtent = NULL, Src, Dst;
    uint32 Count = 0, OriginalCount = 0, Pass, Type, Len, Lbn, Piece, Lba;
    uint32 BSh = Vcb->SectorShift;

    if (!Vcb->SectorSize || BSh >= 32 || Vcb->SectorSize != (1UL << BSh))
        goto fail;
    /* Count exactly the pieces before allocating, then fill with the same
     * walk. A missing or zero-progress metadata run is not a valid mapping. */
    for (Pass = 0; Pass < 2; Pass++)
    {
        Dst = NewExtent;
        for (Src = Extent; Src->extLength; Src++)
        {
            Type = Src->extLength >> 30;
            Len = Src->extLength & UDF_EXTENT_LENGTH_MASK;
            Lbn = (Type == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                      ? LBA_OUT_OF_EXTENT : UDFPhysLbaToMetadata(Vcb, Src->extLocation);
            if (!Len)
                goto fail;
            if (!Pass)
                OriginalCount++;
            while (Len)
            {
                if (Lbn == LBA_OUT_OF_EXTENT)
                {
                    Lba = Src->extLocation;
                    Piece = Len;
                }
                else
                {
                    Lba = UDFMetadataLbaToPhys(Vcb, Lbn, &Avail);
                    if (Lba == LBA_OUT_OF_EXTENT || !Avail)
                        goto fail;
                    Piece = (Avail < Len) ? (uint32)Avail : Len;
                    if (Piece < Len && ((Piece & (Vcb->SectorSize - 1)) ||
                                        (Piece >> BSh) >= MAXULONG - Lbn))
                        goto fail;
                }
                if (!Pass)
                {
                    if (Count >= (MAXULONG - MY_HEAP_ALIGN) / sizeof(EXTENT_MAP) - 1)
                        goto fail;
                    Count++;
                }
                else
                {
                    if (Dst - NewExtent >= Count)
                        goto fail;
                    Dst->extLength = Piece | (Type << 30);
                    Dst->extLocation = Lba;
                    Dst++;
                }
                Len -= Piece;
                if (Len)
                    Lbn += Piece >> BSh;
            }
        }
        if (!Pass)
        {
            if (Count == OriginalCount)
                return Extent;
            NewExtent = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                             (Count + 1) * sizeof(EXTENT_MAP), MEM_EXTMAP_TAG);
            if (!NewExtent)
                goto fail;
        }
    }
    if ((SIZE_T)(Dst - NewExtent) != Count)
        goto fail;
    Dst->extLength = Dst->extLocation = 0;
    MyFreePool__(Extent);
    return NewExtent;

fail:
    if (NewExtent)
        MyFreePool__(NewExtent);
    MyFreePool__(Extent);
    return NULL;
}

/* Parse all three allocation descriptor formats with a bounded chain walk.
 * Keep the AED mapping private until every descriptor and the data map succeed.
 * The incoming AllocLoc mapping (the FE) is not consumed on returned failure. */
static PEXTENT_MAP
UDFParseAllocDescriptors(IN PIRP_CONTEXT IrpContext,
                         IN PVCB Vcb,
                         IN uint32 PartNum,
                         IN uint16 Mode,
                         IN int8 *Descriptors,
                         IN uint32 Length,
                         IN uint64 FileLength,
                         IN OUT PEXTENT_INFO AllocLoc)
{
    uint32 Stride, Depth = 0, Count, i, Raw, Type, Len, Rounded, Lba;
    lb_addr Address;
    PEXTENT_MAP Fragment = NULL, Result = NULL, AedMap = NULL, Seen;
    EXTENT_MAP Pair[2];
    PALLOC_EXT_DESC Current = NULL, Next = NULL;
    EXTENT_INFO ReadLoc;

    if (!AllocLoc->Mapping || !Vcb->SectorSize || Vcb->SectorShift >= 32 ||
        Vcb->SectorSize != (1UL << Vcb->SectorShift))
        return NULL;
    switch (Mode)
    {
        case ICB_FLAG_AD_SHORT: Stride = sizeof(SHORT_AD); break;
        case ICB_FLAG_AD_LONG: Stride = sizeof(LONG_AD); break;
        case ICB_FLAG_AD_EXTENDED: Stride = sizeof(EXT_AD); break;
        default: return NULL;
    }

    for (;;)
    {
        if (Length % Stride || Depth > ALLOC_DESC_MAX_RECURSE)
            goto fail;
        Count = Length / Stride;
        if (Count >= (MAXULONG - MY_HEAP_ALIGN) / sizeof(EXTENT_MAP))
            goto fail;
        Fragment = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                        (Count + 1) * sizeof(EXTENT_MAP), MEM_EXTMAP_TAG);
        if (!Fragment)
            goto fail;

        for (i = 0; i < Count; i++, Descriptors += Stride)
        {
            if (Mode == ICB_FLAG_AD_SHORT)
            {
                PSHORT_AD Ad = (PSHORT_AD)Descriptors;
                Raw = Ad->extLength;
                Address.logicalBlockNum = Ad->extPosition;
                Address.partitionReferenceNum = (uint16)PartNum;
            }
            else if (Mode == ICB_FLAG_AD_LONG)
            {
                PLONG_AD Ad = (PLONG_AD)Descriptors;
                Raw = Ad->extLength;
                Address = Ad->extLocation;
            }
            else
            {
                PEXT_AD Ad = (PEXT_AD)Descriptors;
                Raw = Ad->extLength;
                Address = Ad->extLocation;
            }
            Type = Raw >> 30;
            Len = Raw & UDF_EXTENT_LENGTH_MASK;
            if (!Len)
            {
                if (Type == EXTENT_NEXT_EXTENT_ALLOCDESC)
                    goto fail;
                break;
            }
            /* Short/long data and every AED are sector-rounded; extended data
             * retains its original byte length. Never round into type bits. */
            Rounded = Len;
            if (Mode != ICB_FLAG_AD_EXTENDED || Type == EXTENT_NEXT_EXTENT_ALLOCDESC)
            {
                if (Len > MAXULONG - (Vcb->SectorSize - 1))
                    goto fail;
                Rounded = ALIGN_UP_BY(Len, Vcb->SectorSize);
                if (Rounded > UDF_EXTENT_LENGTH_MASK)
                    goto fail;
            }
            Lba = 0;
            if (Type != EXTENT_NOT_RECORDED_NOT_ALLOCATED)
            {
                Lba = UDFPartLbaToPhys(Vcb, &Address);
                if (Lba == LBA_OUT_OF_EXTENT)
                    goto fail;
            }
            if (Type == EXTENT_NEXT_EXTENT_ALLOCDESC)
            {
                if (Len < sizeof(ALLOC_EXT_DESC) || Depth == ALLOC_DESC_MAX_RECURSE)
                    goto fail;
                for (Seen = AllocLoc->Mapping; Seen->extLength; Seen++)
                    if (Seen->extLocation == Lba)
                        goto fail;
                for (Seen = AedMap; Seen && Seen->extLength; Seen++)
                    if (Seen->extLocation == Lba)
                        goto fail;
                Pair[0].extLength = Rounded;
                Pair[0].extLocation = Lba;
                Pair[1].extLength = Pair[1].extLocation = 0;
                if (!AedMap)
                {
                    AedMap = UDFExtentToMapping(&Pair[0]);
                    if (!AedMap)
                        goto fail;
                }
                else if (!UDFTryMergeMappings(&AedMap, Pair))
                    goto fail;
                Next = (PALLOC_EXT_DESC)MyAllocatePoolTag__(NonPagedPool, Len, MEM_ALLOCDESC_TAG);
                if (!Next)
                    goto fail;
                RtlZeroMemory(&ReadLoc, sizeof(ReadLoc));
                ReadLoc.Mapping = Pair;
                ReadLoc.Length = Len;
                if (!NT_SUCCESS(UDFReadExtent(IrpContext, Vcb, &ReadLoc, 0, Len,
                                               FALSE, (int8 *)Next)) ||
                    Next->descTag.tagIdent != TID_ALLOC_EXTENT_DESC ||
                    Next->lengthAllocDescs > Len - sizeof(ALLOC_EXT_DESC))
                    goto fail;
                break;
            }
            Fragment[i].extLength = Rounded | (Type << 30);
            Fragment[i].extLocation = Lba;
        }
        Fragment[i].extLength = Fragment[i].extLocation = 0;
        if (!Result)
        {
            Result = Fragment;
            Fragment = NULL;
        }
        else
        {
            if (!UDFTryMergeMappings(&Result, Fragment))
                goto fail;
            MyFreePool__(Fragment);
            Fragment = NULL;
        }
        if (!Next)
            break;
        if (Current)
            MyFreePool__(Current);
        Current = Next;
        Next = NULL;
        Descriptors = (int8 *)(Current + 1);
        Length = Current->lengthAllocDescs;
        Depth++;
    }

    if (Vcb->MetadataFileInfo)
    {
        Result = UDFSplitMetadataMapping(Vcb, Result);
        if (!Result)
            goto fail;
    }
    if (FileLength > (uint64)UDFGetExtentLength(Result))
        goto fail;
    if (AedMap && !UDFTryMergeMappings(&AllocLoc->Mapping, AedMap))
        goto fail;
    if (AedMap)
        MyFreePool__(AedMap);
    if (Current)
        MyFreePool__(Current);
    return Result;

fail:
    if (Next)
        MyFreePool__(Next);
    if (Current)
        MyFreePool__(Current);
    if (AedMap)
        MyFreePool__(AedMap);
    if (Fragment)
        MyFreePool__(Fragment);
    if (Result)
        MyFreePool__(Result);
    return NULL;
}

/*
    This routine builds FileMapping according to given FileEntry
    Return:    pointer to EXTENT_MAP array
            or offset inside FileEntry (negative)
               when ICB_FLAG_AD_IN_ICB encountered
            of NULL if an error occured
 */
PEXTENT_MAP
UDFReadMappingFromXEntry(IN PIRP_CONTEXT IrpContext,
                         IN PVCB Vcb,
                         IN uint32 PartNum,
                         IN tag *XEntry,
                         IN OUT uint32 *Offset,
                         OUT PEXTENT_INFO AllocLoc // .Mapping must be intialized (non-Zero)
)
{
    PEXTENT_MAP Extent = NULL;
    uint16 AllocMode;
    uint32 Header, Attributes, Len;
    uint64 FileLength;
    int8 *AllocDescs;

    *Offset = 0;
    /* UDFReadFileEntry reads exactly one sector into the FE buffer. */
    if (XEntry->tagIdent == TID_FILE_ENTRY)
    {
        PFILE_ENTRY FileEntry = (PFILE_ENTRY)XEntry;
        Header = sizeof(FILE_ENTRY);
        if (Vcb->SectorSize < Header)
            return NULL;
        Attributes = FileEntry->lengthExtendedAttr;
        Len = FileEntry->lengthAllocDescs;
        FileLength = FileEntry->informationLength;
        AllocMode = FileEntry->icbTag.flags & ICB_FLAG_ALLOC_MASK;
    }
    else if (XEntry->tagIdent == TID_EXTENDED_FILE_ENTRY)
    {
        PEXTENDED_FILE_ENTRY FileEntry = (PEXTENDED_FILE_ENTRY)XEntry;
        Header = sizeof(EXTENDED_FILE_ENTRY);
        if (Vcb->SectorSize < Header)
            return NULL;
        Attributes = FileEntry->lengthExtendedAttr;
        Len = FileEntry->lengthAllocDescs;
        FileLength = FileEntry->informationLength;
        AllocMode = FileEntry->icbTag.flags & ICB_FLAG_ALLOC_MASK;
    }
    else
        return NULL;
    if (FileLength > MAXLONGLONG || Attributes > Vcb->SectorSize - Header ||
        Len > Vcb->SectorSize - Header - Attributes)
        return NULL;
    Header += Attributes;
    AllocDescs = (int8 *)XEntry + Header;

    if (AllocMode == ICB_FLAG_AD_IN_ICB)
    {
        if (FileLength > Len)
            return NULL;
        /* The caller retires AllocLoc only after allocating the embedded map. */
        *Offset = Header;
    }
    else
    {
        Extent = UDFParseAllocDescriptors(IrpContext, Vcb, PartNum, AllocMode,
                                          AllocDescs, Len, FileLength, AllocLoc);
        if (!Extent)
            return NULL;
        AllocLoc->Offset = Header;
        AllocLoc->Length = Len;
    }

    ExtPrint(("UDFReadMappingFromXEntry: mode %x, loc %x, len %x\n",
              AllocMode,
              AllocLoc->Mapping ? AllocLoc->Mapping[0].extLocation : -1,
              Len));

    UDFCheckSpaceAllocation(Vcb, 0, Extent, AS_USED); // check if used

    return Extent;
} // end UDFReadMappingFromXEntry()

/* Both supported write formats share the same FE/AED layout. A nonfinal
 * block reserves its last complete descriptor for the link; a final block
 * may use that slot for data. Plan the exact recorded size before resizing. */
NTSTATUS
UDFPlanAllocDescs(IN uint32 SectorSize, IN uint32 InitSz, IN uint32 Stride,
                  IN uint32 Count, OUT uint32 *Length, OUT uint32 *Blocks)
{
    uint32 Capacity, Remaining, Offset = 0, Depth = 0;

    if (!Stride || InitSz > SectorSize || SectorSize > 0xffff ||
        SectorSize <= sizeof(ALLOC_EXT_DESC))
        return STATUS_FILE_CORRUPT_ERROR;
    Capacity = InitSz / Stride;
    Remaining = Count;
    while (Remaining > Capacity)
    {
#ifndef UDF_ALLOW_FRAG_AD
        return STATUS_DISK_FULL;
#else
        if (!Capacity || Depth == ALLOC_DESC_MAX_RECURSE)
            return STATUS_DISK_FULL;
        Remaining -= Capacity - 1;
        Offset = InitSz + Depth * SectorSize + sizeof(ALLOC_EXT_DESC);
        Depth++;
        Capacity = (SectorSize - sizeof(ALLOC_EXT_DESC)) / Stride;
        if (Capacity < 2 && Remaining > Capacity)
            return STATUS_DISK_FULL;
#endif
    }
    *Length = Offset + Remaining * Stride;
    *Blocks = Depth;
    return STATUS_SUCCESS;
}

static BOOLEAN
UDFEncodeAllocDesc(IN PVCB Vcb, IN uint32 PartNum, IN uint16 Mode,
                   IN uint32 RawLength, IN uint32 Lba, OUT int8 *Buffer)
{
    uint32 Lbn = 0;
    if ((RawLength >> 30) != EXTENT_NOT_RECORDED_NOT_ALLOCATED)
    {
        if (PartNum >= Vcb->PartitionMaps || PartNum > 0xffff ||
            Lba == LBA_OUT_OF_EXTENT)
            return FALSE;
        Lbn = UDFPhysLbaToPart(Vcb, PartNum, Lba);
        if (Lbn == LBA_OUT_OF_EXTENT || Lbn >= Vcb->Partitions[PartNum].PartitionLen)
            return FALSE;
    }
    if (Mode == ICB_FLAG_AD_SHORT)
    {
        PSHORT_AD Ad = (PSHORT_AD)Buffer;
        Ad->extLength = RawLength;
        Ad->extPosition = Lbn;
    }
    else
    {
        PLONG_AD Ad = (PLONG_AD)Buffer;
        Ad->extLength = RawLength;
        Ad->extLocation.logicalBlockNum = Lbn;
        Ad->extLocation.partitionReferenceNum = (uint16)PartNum;
        RtlZeroMemory(Ad->impUse, sizeof(Ad->impUse));
    }
    return TRUE;
}

/* Build the entire zero-padded sequence before publishing its buffer. Link
 * addresses depend on the resized map, so finalize those and the AED tags
 * only after the resize succeeds. A failed resize retains its map owner. */
static NTSTATUS
UDFBuildExternalAllocDescs(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb,
                           IN uint32 PartNum, IN uint16 Mode,
                           IN uint32 InitSz, IN OUT PUDF_FILE_INFO FileInfo,
                           OUT int8 **Buffer)
{
    PUDF_DATALOC_INFO Dloc = FileInfo->Dloc;
    PEXTENT_INFO AllocExtent = &Dloc->AllocLoc;
    PEXTENT_MAP Extent = Dloc->DataLoc.Mapping;
    uint32 Stride = Mode == ICB_FLAG_AD_SHORT ? sizeof(SHORT_AD) : sizeof(LONG_AD);
    uint32 SectorSize = Vcb->SectorSize;
    uint32 Count = 0, Length, Blocks, Depth, Remaining, Capacity, Take;
    uint32 Offset, i, Raw, DataPartNum, Tail, Lba, Flags, TagLoc = 0;
    uint64 PhysicalLength = 0;
    int8 *Data;
    PALLOC_EXT_DESC Aed = NULL;
    NTSTATUS Status;

    *Buffer = NULL;
    if (!Extent || !Dloc->FELoc.Mapping || !SectorSize || SectorSize > 0xffff || Vcb->SectorShift >= 32 ||
        SectorSize != (1UL << Vcb->SectorShift) || PartNum >= Vcb->PartitionMaps ||
        PartNum > 0xffff || Dloc->DataLoc.Length < 0 ||
        (Dloc->FELoc.Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK) < SectorSize ||
        (AllocExtent->Mapping && (AllocExtent->Offset != Dloc->FileEntryLen ||
          AllocExtent->Mapping[0].extLocation != Dloc->FELoc.Mapping[0].extLocation ||
          (AllocExtent->Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK) < SectorSize)) ||
        Dloc->FileEntryLen >= SectorSize)
        return STATUS_FILE_CORRUPT_ERROR;

    /* Bound the count while scanning; the reader accepts at most this many
     * continuation blocks. A type-only zero-length mapping is an empty file. */
    for (; Extent[Count].extLength & UDF_EXTENT_LENGTH_MASK; Count++)
    {
        if (Count >= (ALLOC_DESC_MAX_RECURSE + 1) * (SectorSize / Stride) ||
            (Extent[Count].extLength >> 30) == EXTENT_NEXT_EXTENT_ALLOCDESC)
            return STATUS_FILE_CORRUPT_ERROR;
        PhysicalLength += Extent[Count].extLength & UDF_EXTENT_LENGTH_MASK;
    }
    if ((uint64)Dloc->DataLoc.Length > PhysicalLength)
        return STATUS_FILE_CORRUPT_ERROR;
    Tail = (uint32)((PhysicalLength - Dloc->DataLoc.Length) & (SectorSize - 1));
    if (Count && Tail >= (Extent[Count - 1].extLength & UDF_EXTENT_LENGTH_MASK))
        return STATUS_FILE_CORRUPT_ERROR;
    Status = UDFPlanAllocDescs(SectorSize, InitSz, Stride, Count, &Length, &Blocks);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Non-NULL even for an empty external sequence, distinct from in-ICB. */
    Data = (int8 *)MyAllocatePoolTag__(NonPagedPool, Length ? Length : 1,
                                      MEM_ALLOCDESC_TAG);
    if (!Data)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Data, Length ? Length : 1);

    Remaining = Count;
    i = Offset = 0;
    Capacity = InitSz / Stride;
    for (Depth = 0; Depth <= Blocks; Depth++)
    {
        Take = Depth == Blocks ? Remaining : Capacity - 1;
        for (; Take; Take--, i++, Remaining--, Offset += Stride)
        {
            Raw = Extent[i].extLength;
            if (i + 1 == Count)
                Raw -= Tail;
            DataPartNum = PartNum;
            if (Mode == ICB_FLAG_AD_LONG && Vcb->MetadataFileInfo &&
                (Raw >> 30) != EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                DataPartNum = UDFGetRefPartNumByPhysLba(Vcb, Extent[i].extLocation);
            if (!UDFEncodeAllocDesc(Vcb, DataPartNum, Mode, Raw,
                                    Extent[i].extLocation, Data + Offset))
            {
                Status = STATUS_FILE_CORRUPT_ERROR;
                goto fail;
            }
        }
        if (Depth != Blocks)
        {
            Offset = InitSz + Depth * SectorSize + sizeof(ALLOC_EXT_DESC);
            Capacity = (SectorSize - sizeof(ALLOC_EXT_DESC)) / Stride;
        }
    }

    if (!AllocExtent->Mapping)
    {
        AllocExtent->Mapping = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                   2 * sizeof(EXTENT_MAP), MEM_EXTMAP_TAG);
        if (!AllocExtent->Mapping)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto fail;
        }
        AllocExtent->Mapping[0] = Dloc->FELoc.Mapping[0];
        AllocExtent->Mapping[1].extLength = AllocExtent->Mapping[1].extLocation = 0;
        AllocExtent->Offset = Dloc->FileEntryLen;
        AllocExtent->Length = 0;
    }
    AllocExtent->Modified = TRUE;
    Status = UDFResizeExtent(IrpContext, Vcb, PartNum, Length, TRUE, AllocExtent);
    if (!NT_SUCCESS(Status))
        goto fail;
    if (!AllocExtent->Mapping || AllocExtent->Length != Length ||
        AllocExtent->Offset != Dloc->FileEntryLen ||
        (AllocExtent->Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK) < SectorSize)
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto fail;
    }

    Remaining = Count;
    Offset = 0;
    Capacity = InitSz / Stride;
    for (Depth = 0; Depth <= Blocks; Depth++)
    {
        Take = Depth == Blocks ? Remaining : Capacity - 1;
        Remaining -= Take;
        Offset += Take * Stride;
        if (Depth != Blocks)
        {
            Lba = UDFExtentOffsetToLba(Vcb, AllocExtent->Mapping,
                     (int64)AllocExtent->Offset + InitSz + Depth * SectorSize,
                     NULL, NULL, &Flags, NULL);
            if (Lba == LBA_OUT_OF_EXTENT || Flags == EXTENT_NOT_RECORDED_NOT_ALLOCATED ||
                !UDFEncodeAllocDesc(Vcb, PartNum, Mode,
                    SectorSize | ((uint32)EXTENT_NEXT_EXTENT_ALLOCDESC << 30),
                    Lba, Data + Offset))
            {
                Status = STATUS_FILE_CORRUPT_ERROR;
                goto fail;
            }
            Offset += Stride;
        }
        if (Aed)
        {
            Aed->descTag.tagIdent = TID_ALLOC_EXTENT_DESC;
            Aed->lengthAllocDescs = (uint32)(Data + Offset - (int8 *)(Aed + 1));
            UDFSetUpTag(Vcb, &Aed->descTag,
                (uint16)(sizeof(ALLOC_EXT_DESC) +
                         (Vcb->UdfRevision >= 0x0201 ? Aed->lengthAllocDescs : 0)),
                TagLoc, 0);
        }
        if (Depth != Blocks)
        {
            TagLoc = UDFPhysLbaToPart(Vcb, PartNum, Lba);
            Offset = InitSz + Depth * SectorSize;
            Aed = (PALLOC_EXT_DESC)(Data + Offset);
            Offset += sizeof(ALLOC_EXT_DESC);
            Capacity = (SectorSize - sizeof(ALLOC_EXT_DESC)) / Stride;
        }
    }
    *Buffer = Data;
    return STATUS_SUCCESS;

fail:
    MyFreePool__(Data);
    return Status;
}

NTSTATUS
UDFInitAllocationCache(IN PVCB Vcb,
                       IN uint32 AllocClass,
                       OUT PUDF_ALLOCATION_CACHE_ITEM *_AllocCache,
                       OUT uint32 *_lim,
                       IN BOOLEAN Init)
{
    PUDF_ALLOCATION_CACHE_ITEM AllocCache;
    uint32 i;
    const uint32 lim = UDF_PREALLOC_CACHE_ENTRIES;

    if (AllocClass != UDF_PREALLOC_CLASS_DIR)
        return STATUS_INVALID_PARAMETER;
    if (!!Vcb->PreallocCache != !!Vcb->PreallocCacheMaxSize ||
        (Vcb->PreallocCacheMaxSize && Vcb->PreallocCacheMaxSize != lim))
        return STATUS_FILE_CORRUPT_ERROR;
    AllocCache = Vcb->PreallocCache;
    if (!AllocCache)
    {
        if (!Init)
            return STATUS_UNSUCCESSFUL;
        AllocCache = (PUDF_ALLOCATION_CACHE_ITEM)MyAllocatePoolTag__(NonPagedPool,
                                        sizeof(UDF_ALLOCATION_CACHE_ITEM) * lim, MEM_ALLOC_CACHE_TAG);
        if (!AllocCache)
            return STATUS_INSUFFICIENT_RESOURCES;
        RtlZeroMemory(AllocCache, sizeof(UDF_ALLOCATION_CACHE_ITEM) * lim);
        for (i = 0; i < lim; i++)
            AllocCache[i].ParentLocation = LBA_NOT_ALLOCATED;
        Vcb->PreallocCache = AllocCache;
        Vcb->PreallocCacheMaxSize = lim;
    }
    *_lim = lim;
    *_AllocCache = AllocCache;
    return STATUS_SUCCESS;
} // end UDFInitAllocationCache()

NTSTATUS
UDFGetCachedAllocation(IN PVCB Vcb,
                       IN uint32 ParentLocation,
                       OUT PEXTENT_INFO Ext,
                       OUT uint32 *Items, // optional
                       IN uint32 AllocClass)
{
    PUDF_ALLOCATION_CACHE_ITEM AllocCache;
    uint32 i, lim;
    NTSTATUS status;

    if (!Ext || !ParentLocation || ParentLocation >= LBA_NOT_ALLOCATED)
        return STATUS_INVALID_PARAMETER;
    UDFAcquireResourceExclusive(&Vcb->PreallocResource, TRUE);
    _SEH2_TRY
    {
        status = UDFInitAllocationCache(Vcb, AllocClass, &AllocCache, &lim, FALSE);
        if (NT_SUCCESS(status))
        {
            status = STATUS_UNSUCCESSFUL;
            for (i = 0; i < lim; i++)
                if (AllocCache[i].ParentLocation == ParentLocation)
                {
                    if (!AllocCache[i].Ext.Mapping)
                        status = STATUS_FILE_CORRUPT_ERROR;
                    else
                    {
                        *Ext = AllocCache[i].Ext;
                        if (Items)
                            *Items = AllocCache[i].Items;
                        RtlZeroMemory(&AllocCache[i], sizeof(AllocCache[i]));
                        AllocCache[i].ParentLocation = LBA_NOT_ALLOCATED;
                        status = STATUS_SUCCESS;
                    }
                    break;
                }
        }
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&Vcb->PreallocResource);
    }
    _SEH2_END;
    return status;
} // end UDFGetCachedAllocation()

NTSTATUS
UDFStoreCachedAllocation(IN PVCB Vcb,
                         IN uint32 ParentLocation,
                         IN PEXTENT_INFO Ext,
                         IN uint32 Items,
                         IN uint32 AllocClass)
{
    PUDF_ALLOCATION_CACHE_ITEM AllocCache;
    uint32 i, lim, Free;
    NTSTATUS status;

    if (!Ext || !Ext->Mapping || !(Ext->Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK) ||
        !ParentLocation || ParentLocation >= LBA_NOT_ALLOCATED)
        return STATUS_INVALID_PARAMETER;
    // An ordered truncate must register its freed sectors in the transaction,
    // not publish them as reusable cached allocation before the barrier.
    if (Vcb->TruncateTxnOwner == PsGetCurrentThread())
        return STATUS_NOT_SUPPORTED;
    UDFAcquireResourceExclusive(&Vcb->PreallocResource, TRUE);
    _SEH2_TRY
    {
        status = UDFInitAllocationCache(Vcb, AllocClass, &AllocCache, &lim, TRUE);
        if (NT_SUCCESS(status))
        {
            Free = lim;
            status = STATUS_INSUFFICIENT_RESOURCES;
            for (i = 0; i < lim; i++)
            {
                if (AllocCache[i].ParentLocation == ParentLocation)
                {
                    Free = lim;
                    break;
                }
                if (Free == lim && AllocCache[i].ParentLocation == LBA_NOT_ALLOCATED &&
                    !AllocCache[i].Ext.Mapping)
                    Free = i;
            }
            // A full cache is a miss, not an eviction under the cache lock.
            // The caller still owns Ext and may discard it under the bitmap lock.
            if (Free != lim)
            {
                AllocCache[Free].Ext = *Ext;
                AllocCache[Free].Items = Items;
                AllocCache[Free].ParentLocation = ParentLocation;
                status = STATUS_SUCCESS;
            }
        }
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&Vcb->PreallocResource);
    }
    _SEH2_END;
    return status;
} // end UDFStoreCachedAllocation()

NTSTATUS
UDFFlushAllCachedAllocations(IN PVCB Vcb, IN uint32 AllocClass)
{
    PUDF_ALLOCATION_CACHE_ITEM AllocCache;
    PEXTENT_MAP Retiring = NULL;
    uint32 i, lim;
    NTSTATUS status = STATUS_SUCCESS;

    if (AllocClass != UDF_PREALLOC_CLASS_DIR)
        return STATUS_INVALID_PARAMETER;
    // Resizing can already hold the bitmap resource. Keep one lock order.
    UDFAcquireResourceExclusive(&Vcb->BitMapResource1, TRUE);
    _SEH2_TRY
    {
        UDFAcquireResourceExclusive(&Vcb->PreallocResource, TRUE);
        _SEH2_TRY
        {
            if (Vcb->PreallocCache || Vcb->PreallocCacheMaxSize)
            {
                status = UDFInitAllocationCache(Vcb, AllocClass, &AllocCache, &lim, FALSE);
                if (NT_SUCCESS(status))
                {
                    for (i = 0; i < lim; i++)
                    {
                        if (AllocCache[i].ParentLocation == LBA_NOT_ALLOCATED &&
                            !AllocCache[i].Ext.Mapping)
                            continue;
                        if (AllocCache[i].ParentLocation == LBA_NOT_ALLOCATED ||
                            !AllocCache[i].Ext.Mapping)
                        {
                            status = STATUS_FILE_CORRUPT_ERROR;
                            break;
                        }
                        status = UDFVolumeWriteFailureStatus(Vcb);
                        if (NT_SUCCESS(status) && (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
                            status = STATUS_MEDIA_WRITE_PROTECTED;
                        if (!NT_SUCCESS(status))
                            break;
                        // Detach before discard. On interruption never replay a
                        // possibly partial release. COW keeps its own map copy.
                        Retiring = AllocCache[i].Ext.Mapping;
                        RtlZeroMemory(&AllocCache[i], sizeof(AllocCache[i]));
                        AllocCache[i].ParentLocation = LBA_NOT_ALLOCATED;
                        UDFMarkSpaceAsXXX(Vcb, 0, Retiring, AS_DISCARDED);
                        MyFreePool__(Retiring);
                        Retiring = NULL;
                        status = UDFVolumeWriteFailureStatus(Vcb);
                        if (NT_SUCCESS(status) && (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
                            status = STATUS_MEDIA_WRITE_PROTECTED;
                        if (!NT_SUCCESS(status))
                            break;
                    }
                    if (NT_SUCCESS(status))
                    {
                        Vcb->PreallocCache = NULL;
                        Vcb->PreallocCacheMaxSize = 0;
                        MyFreePool__(AllocCache);
                    }
                }
            }
        }
        _SEH2_FINALLY
        {
            if (Retiring)
            {
                Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
                MyFreePool__(Retiring);
            }
            UDFReleaseResource(&Vcb->PreallocResource);
        }
        _SEH2_END;
    }
    _SEH2_FINALLY
    {
        UDFReleaseResource(&Vcb->BitMapResource1);
    }
    _SEH2_END;
    return status;
} // end UDFFlushAllCachedAllocations()

/* Final VCB rundown only: disk reservations on a failed/detached volume
 * must not be released against media that may no longer be present. */
void
UDFAbandonCachedAllocations(IN PVCB Vcb)
{
    PUDF_ALLOCATION_CACHE_ITEM Cache = Vcb->PreallocCache;
    uint32 i;
    Vcb->PreallocCache = NULL;
    Vcb->PreallocCacheMaxSize = 0;
    if (!Cache)
        return;
    for (i = 0; i < UDF_PREALLOC_CACHE_ENTRIES; ++i)
        if (Cache[i].Ext.Mapping)
            MyFreePool__(Cache[i].Ext.Mapping);
    MyFreePool__(Cache);
}

/*
    This routine allocates space for FE of the file being created.
    Allocates a single block from the partition bitmap.
 */
NTSTATUS
UDFAllocateFESpace(IN PIRP_CONTEXT IrpContext,
                   IN PVCB Vcb,
                   IN PUDF_FILE_INFO DirInfo,
                   IN uint32 PartNum,
                   IN PEXTENT_INFO FEExtInfo,
                   IN uint32 Len)
{
    uint32 start, end, length, preferred;
    NTSTATUS status;
    UNREFERENCED_PARAMETER(DirInfo);

    if (Vcb->MetadataFileInfo && PartNum == Vcb->MetadataRef)
        return UDFAllocMetadataExtent(IrpContext, Vcb, Len, FEExtInfo);

    start = UDFPartStart(Vcb, PartNum);
    end = UDFPartEnd(Vcb, PartNum);
    length = end - start;
    /* This is placement, not reserved space: every FE still consumes the
     * ordinary partition bitmap. Keep data's sector hint out of the FE run.
     * A full preferred range falls back to the entire partition. */
    if (!Vcb->MetadataFileInfo && Vcb->UdfRevision == 0x201 && Vcb->PartitionMaps == 1 &&
        PartNum == 0 && !Vcb->CDR_Mode && Vcb->SectorSize == 512 && Len > 0 &&
        Len <= Vcb->SectorSize && Vcb->TargetDeviceObject &&
        Vcb->TargetDeviceObject->DeviceType == FILE_DEVICE_DISK && end > start && length >= 16384 &&
        Vcb->FSBM_BitCount >= length && Vcb->FeSectorHint != MAXULONG)
    {
        preferred = end - length / 4;
        status = UDFAllocFreeExtent(IrpContext,
                                    Vcb,
                                    Len,
                                    preferred,
                                    end,
                                    FEExtInfo,
                                    EXTENT_FLAG_VERIFY | EXTENT_FLAG_FE_LOCALITY);
        if (status != STATUS_DISK_FULL)
            return status;
    }
    return UDFAllocFreeExtent(IrpContext, Vcb, Len, start, end, FEExtInfo, EXTENT_FLAG_VERIFY);
} // end UDFAllocateFESpace()

/*
    This routine frees space allocated for FE.
 */
void
UDFFreeFESpace(IN PVCB Vcb, IN PUDF_FILE_INFO DirInfo, IN PEXTENT_INFO FEExtInfo)
{
    UNREFERENCED_PARAMETER(DirInfo);
    UDFMarkSpaceAsXXX(Vcb, 0, FEExtInfo->Mapping, AS_DISCARDED); // free
    FEExtInfo->Mapping[0].extLocation = 0;
    FEExtInfo->Mapping[0].extLength = (EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
} // end UDFFreeFESpace()

/* Convert a sector-rounded window of one allocated run. The original
 * map stays unchanged until a split buffer exists. The suffix starts at
 * the end of the converted window, not at its own length. */
static NTSTATUS
UDFChangeAllocatedRun(IN PVCB Vcb, IN int64 Offset, IN uint32 Length,
                      IN PEXTENT_INFO ExtInfo, IN uint32 Target)
{
    PEXTENT_MAP Map, NewMap;
    uint32 Lba, Index, Type, SectorOff, RunLength, Prefix, Changed, Suffix;
    uint32 OldSize, Extra, Pos, SectorSize = Vcb->SectorSize;
    SIZE_T Available;
    EXTENT_MAP Replacement[3], Discard[2];

    if (!Length)
        return STATUS_SUCCESS;
    if (!ExtInfo || !(Map = ExtInfo->Mapping) ||
        !(Map[0].extLength & UDF_EXTENT_LENGTH_MASK) || !SectorSize ||
        Vcb->SectorShift >= 32 || SectorSize != (1UL << Vcb->SectorShift) ||
        Offset < 0 || Length > (uint64)(MAXLONGLONG - Offset) ||
        (uint64)((Offset + Length - 1) >> Vcb->SectorShift) > MAXULONG)
        return STATUS_INVALID_PARAMETER;

    Lba = UDFExtentOffsetToLba(Vcb, Map, Offset, &SectorOff, &Available, &Type, &Index);
    if (Lba == LBA_OUT_OF_EXTENT || !Available || Length > Available || SectorOff >= SectorSize)
        return STATUS_FILE_CORRUPT_ERROR;
    if (Type == Target)
        return STATUS_SUCCESS;
    if (Type != EXTENT_RECORDED_ALLOCATED && Type != EXTENT_NOT_RECORDED_ALLOCATED)
        return STATUS_INVALID_PARAMETER;
    if (Target != EXTENT_RECORDED_ALLOCATED && (SectorOff || (Length & (SectorSize - 1))))
        return STATUS_INVALID_PARAMETER;

    RunLength = Map[Index].extLength & UDF_EXTENT_LENGTH_MASK;
    if (Available > RunLength || SectorOff > RunLength - Available ||
        (RunLength & (SectorSize - 1)))
        return STATUS_FILE_CORRUPT_ERROR;
    Prefix = RunLength - (uint32)Available - SectorOff;
    if ((Prefix & (SectorSize - 1)) || Length > MAXULONG - SectorOff ||
        Length + SectorOff > MAXULONG - (SectorSize - 1))
        return STATUS_FILE_CORRUPT_ERROR;
    Changed = ALIGN_UP_BY(Length + SectorOff, SectorSize);
    if (Changed > RunLength - Prefix || !Map[Index].extLocation ||
        Map[Index].extLocation > MAXULONG - ((RunLength - 1) >> Vcb->SectorShift) ||
        Lba != Map[Index].extLocation + (Prefix >> Vcb->SectorShift))
        return STATUS_FILE_CORRUPT_ERROR;
    Suffix = RunLength - Prefix - Changed;

    Pos = 0;
    if (Prefix)
    {
        Replacement[Pos].extLength = Prefix | (Type << 30);
        Replacement[Pos++].extLocation = Map[Index].extLocation;
    }
    Replacement[Pos].extLength = Changed | (Target << 30);
    Replacement[Pos++].extLocation = Target == EXTENT_NOT_RECORDED_NOT_ALLOCATED ? 0 : Lba;
    if (Suffix)
    {
        Replacement[Pos].extLength = Suffix | (Type << 30);
        Replacement[Pos++].extLocation = Lba + (Changed >> Vcb->SectorShift);
    }
    Extra = (Pos - 1) * sizeof(EXTENT_MAP);
    OldSize = UDFGetMappingLength(Map);
    if (Extra)
    {
        if (OldSize > MAXULONG - MY_HEAP_ALIGN - Extra)
            return STATUS_INSUFFICIENT_RESOURCES;
        NewMap = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, OldSize + Extra, MEM_EXTMAP_TAG);
        if (!NewMap)
            return STATUS_INSUFFICIENT_RESOURCES;
        RtlCopyMemory(NewMap, Map, Index * sizeof(EXTENT_MAP));
        RtlCopyMemory(NewMap + Index, Replacement, Pos * sizeof(EXTENT_MAP));
        RtlCopyMemory(NewMap + Index + Pos, Map + Index + 1,
                      OldSize - (Index + 1) * sizeof(EXTENT_MAP));
        ExtInfo->Mapping = NewMap;
        MyFreePool__(Map);
    }
    else
        Map[Index] = Replacement[0];

    ExtInfo->Modified = TRUE;
    if (Target == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
    {
        /* Retire precisely the sectors removed from the published map. */
        Discard[0].extLength = Changed | (Type << 30);
        Discard[0].extLocation = Lba;
        Discard[1].extLength = Discard[1].extLocation = 0;
        UDFMarkSpaceAsXXX(Vcb, (-1), Discard, AS_DISCARDED);
    }
    Map = ExtInfo->Mapping;
    /* Keep the sequential-write tail coalescing fast path. */
    if (Target == EXTENT_RECORDED_ALLOCATED && !Extra && Index &&
        !Map[Index + 1].extLength &&
        (Map[Index - 1].extLength >> 30) == EXTENT_RECORDED_ALLOCATED &&
        !(Map[Index - 1].extLength & (SectorSize - 1)) &&
        Map[Index - 1].extLocation <= MAXULONG - (Map[Index - 1].extLength >> Vcb->SectorShift) &&
        Map[Index - 1].extLocation + (Map[Index - 1].extLength >> Vcb->SectorShift) == Lba &&
        Map[Index - 1].extLength + Changed <= ALIGN_DOWN_BY(UDF_EXTENT_LENGTH_MASK, SectorSize))
    {
        Map[Index - 1].extLength += Changed;
        Map[Index].extLength = Map[Index].extLocation = 0;
    }
    else if (!Prefix || !Suffix)
        UDFPackMapping(Vcb, ExtInfo);
    return STATUS_SUCCESS;
}

NTSTATUS
UDFMarkAllocatedAsRecorded(IN PVCB Vcb, IN int64 Offset, IN uint32 Length,
                           IN PEXTENT_INFO ExtInfo)
{
    return UDFChangeAllocatedRun(Vcb, Offset, Length, ExtInfo, EXTENT_RECORDED_ALLOCATED);
} // end UDFMarkAllocatedAsRecorded()

/*
    This routine rebuilds mapping on write attempts to Not-Alloc-Not-Rec area.
    Here we assume that required area lays in a single frag.
 */
NTSTATUS
UDFMarkNotAllocatedAsAllocated(IN PIRP_CONTEXT IrpContext,
                               IN PVCB Vcb,
                               IN int64 Offset,
                               IN uint32 Length,
                               IN PEXTENT_INFO ExtInfo // Extent array
)
{
    PEXTENT_MAP Map, NewMap = NULL, Run;
    EXTENT_INFO Pending = {0};
    ULONG Index, SectorOff, Type, RunLength, Prefix, Changed, Suffix;
    ULONG SectorSize = Vcb->SectorSize, Shift = Vcb->SectorShift;
    ULONG PartNum, Start, End, Hint, OldSize, TailSize, Extra, Pos;
    SIZE_T Available;
    uint64 Allocated = 0;
    NTSTATUS Status;
    BOOLEAN ReservationStarted = FALSE;

    if (!Length)
        return STATUS_SUCCESS;
    if (!ExtInfo || !(Map = ExtInfo->Mapping) || Shift >= 30 ||
        SectorSize != (1UL << Shift) || Offset < 0 ||
        Length > (uint64)(MAXLONGLONG - Offset))
        return STATUS_INVALID_PARAMETER;
#ifndef ALLOW_SPARSE
    BrutePoint();
#endif
    if (UDFExtentOffsetToLba(Vcb, Map, Offset, &SectorOff, &Available, &Type, &Index) ==
        LBA_OUT_OF_EXTENT || !Available || Length > Available || SectorOff >= SectorSize)
        return STATUS_INVALID_PARAMETER;
    if (Type != EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        return STATUS_SUCCESS;
    RunLength = Map[Index].extLength & UDF_EXTENT_LENGTH_MASK;
    if (Map[Index].extLocation || (RunLength & (SectorSize - 1)) ||
        Available > RunLength || SectorOff > RunLength - Available ||
        Length > MAXULONG - SectorOff || Length + SectorOff > MAXULONG - (SectorSize - 1))
        return STATUS_FILE_CORRUPT_ERROR;
    Prefix = RunLength - (ULONG)Available - SectorOff;
    Changed = ALIGN_UP_BY(Length + SectorOff, SectorSize);
    if ((Prefix & (SectorSize - 1)) || !Changed || Changed > RunLength - Prefix)
        return STATUS_FILE_CORRUPT_ERROR;
    Suffix = RunLength - Prefix - Changed;

    PartNum = UDFGetRefPartNumByPhysLba(Vcb, Map[0].extLocation);
    Start = UDFPartStart(Vcb, PartNum);
    End = UDFPartEnd(Vcb, PartNum);
    if (Start >= End)
        return STATUS_FILE_CORRUPT_ERROR;
    Status = UDFVolumeWriteFailureStatus(Vcb);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY)
        return STATUS_MEDIA_WRITE_PROTECTED;

    _SEH2_TRY
    {
        /* Try the adjacent range first, but only when its complete physical
         * interval lies within this partition. A failed search owns no map. */
        Status = STATUS_DISK_FULL;
        if (Index && (Map[Index - 1].extLength >> 30) < EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        {
            ULONG Prev = Map[Index - 1].extLocation;
            ULONG Bytes = Map[Index - 1].extLength & UDF_EXTENT_LENGTH_MASK;
            if (Bytes && !(Bytes & (SectorSize - 1)) && Prev >= Start && Prev < End &&
                (Bytes >> Shift) < End - Prev)
            {
                Hint = Prev + (Bytes >> Shift);
                if ((Changed >> Shift) <= End - Hint)
                {
                    ReservationStarted = TRUE;
                    Status = UDFAllocFreeExtent(IrpContext, Vcb, Changed, Hint,
                                                Hint + (Changed >> Shift), &Pending, ExtInfo->Flags);
                }
            }
        }
        if (Status == STATUS_DISK_FULL && !Pending.Mapping)
        {
            ReservationStarted = TRUE;
            Status = UDFAllocFreeExtent(IrpContext, Vcb, Changed, Start, End,
                                        &Pending, ExtInfo->Flags);
        }
        if (Status == STATUS_PENDING || (!NT_SUCCESS(Status) && Pending.Mapping))
        {
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
            if (Status == STATUS_PENDING)
                Status = STATUS_IO_DEVICE_ERROR;
        }
        if (!NT_SUCCESS(Status))
            goto release_unpublished;
        Status = UDFVolumeWriteFailureStatus(Vcb);
        if (NT_SUCCESS(Status) && (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
            Status = STATUS_MEDIA_WRITE_PROTECTED;
        if (!NT_SUCCESS(Status))
            goto release_unpublished;
        /* Validate the allocator output before it is a publication or a
         * rollback input. Newly reserved data must be logically unrecorded. */
        if (!Pending.Mapping)
            goto invalid_reservation;
        for (Run = Pending.Mapping; Run->extLength; Run++)
        {
            ULONG Bytes = Run->extLength & UDF_EXTENT_LENGTH_MASK;
            if (!Bytes || (Bytes & (SectorSize - 1)) ||
                (Run->extLength >> 30) != EXTENT_NOT_RECORDED_ALLOCATED ||
                !Run->extLocation || Run->extLocation < Start || Run->extLocation >= End ||
                (Bytes >> Shift) > End - Run->extLocation || Bytes > Changed - Allocated)
                goto invalid_reservation;
            Allocated += Bytes;
        }
        if (Allocated != Changed)
            goto invalid_reservation;
        OldSize = UDFGetMappingLength(Map);
        TailSize = UDFGetMappingLength(Pending.Mapping);
        /* The replacement consumes one old descriptor and the private
         * terminator. Prefix and suffix are optional, not separate cases. */
        Extra = (ULONG)(!!Prefix + !!Suffix) * sizeof(EXTENT_MAP);
        if (OldSize < 2 * sizeof(EXTENT_MAP) ||
            Index >= OldSize / sizeof(EXTENT_MAP) - 1 || TailSize < 2 * sizeof(EXTENT_MAP) ||
            OldSize - 2 * sizeof(EXTENT_MAP) > MAXULONG - MY_HEAP_ALIGN - Extra ||
            TailSize > MAXULONG - MY_HEAP_ALIGN - Extra - (OldSize - 2 * sizeof(EXTENT_MAP)))
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto release_unpublished;
        }
        NewMap = (PEXTENT_MAP)MyAllocatePool__(NonPagedPool,
                          OldSize - 2 * sizeof(EXTENT_MAP) + TailSize + Extra);
        if (!NewMap)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto release_unpublished;
        }
        RtlCopyMemory(NewMap, Map, Index * sizeof(EXTENT_MAP));
        Pos = Index;
        if (Prefix)
        {
            NewMap[Pos].extLocation = 0;
            NewMap[Pos++].extLength = Prefix | ((uint32)EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
        }
        RtlCopyMemory(NewMap + Pos, Pending.Mapping, TailSize - sizeof(EXTENT_MAP));
        Pos += TailSize / sizeof(EXTENT_MAP) - 1;
        if (Suffix)
        {
            NewMap[Pos].extLocation = 0;
            NewMap[Pos++].extLength = Suffix | ((uint32)EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
        }
        RtlCopyMemory(NewMap + Pos, Map + Index + 1,
                      OldSize - (Index + 1) * sizeof(EXTENT_MAP));
        ExtInfo->Mapping = NewMap;
        NewMap = NULL;
        ExtInfo->Modified = TRUE;
        MyFreePool__(Map);
        Status = STATUS_SUCCESS;
        goto done;

    invalid_reservation:
        Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        Status = STATUS_FILE_CORRUPT_ERROR;
    release_unpublished:
        if (Pending.Mapping && !(Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY) &&
            NT_SUCCESS(UDFVolumeWriteFailureStatus(Vcb)))
            UDFMarkSpaceAsXXX(Vcb, 0, Pending.Mapping, AS_DISCARDED);
    done:;
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination() && ReservationStarted)
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        if (Pending.Mapping)
            MyFreePool__(Pending.Mapping);
        if (NewMap)
            MyFreePool__(NewMap);
    }
    _SEH2_END;
    return Status;
} // end UDFMarkNotAllocatedAsAllocated()

/* Zeroing a complete allocated sector can retain its reservation or
 * discard it. Partial sectors must be handled by physical zeroing. */
NTSTATUS
UDFMarkAllocatedAsNotXXX(IN PVCB Vcb, IN int64 Offset, IN uint32 Length,
                         IN PEXTENT_INFO ExtInfo, IN BOOLEAN Deallocate)
{
#ifndef ALLOW_SPARSE
    if (Deallocate)
        return STATUS_NOT_SUPPORTED;
#endif
    return UDFChangeAllocatedRun(Vcb, Offset, Length, ExtInfo,
               Deallocate ? EXTENT_NOT_RECORDED_NOT_ALLOCATED : EXTENT_NOT_RECORDED_ALLOCATED);
} // end UDFMarkAllocatedAsNotXXX()

/* Try the immediately adjacent physical run before allocating another extent.
   Keep discovery and reservation under the same bitmap lock. The existing
   extent remains unchanged until the new reservation succeeds. */
static ULONG
UDFGrowAdjacentExtent(PVCB Vcb, PEXTENT_MAP Extent, ULONG PartEnd, ULONG Wanted,
                      BOOLEAN AllowPartial)
{
    ULONG Shift = Vcb->SectorShift;
    ULONG OldBytes = Extent->extLength & UDF_EXTENT_LENGTH_MASK;
    ULONG Root = Vcb->Partitions[0].PartitionRoot;
    ULONG Start, End, Count = 0, OldBlocks;
    BOOLEAN MutationStarted = FALSE;
    EXTENT_MAP NewRun[2];

    if (!Wanted || Shift >= 30 || !OldBytes ||
        (OldBytes & ((1u << Shift) - 1)) ||
        Wanted > ((UDF_EXTENT_LENGTH_MASK - OldBytes) >> Shift))
        return 0;
    OldBlocks = OldBytes >> Shift;
    if (Extent->extLocation < Root || Extent->extLocation >= PartEnd ||
        OldBlocks >= PartEnd - Extent->extLocation)
        return 0;
    Start = Extent->extLocation + OldBlocks - Root;
    if (Start >= Vcb->FSBM_BitCount)
        return 0;
    End = Start + min(Wanted, min(PartEnd - Root - Start, Vcb->FSBM_BitCount - Start));

    UDFAcquireResourceExclusive(&Vcb->BitMapResource1, TRUE);
    _SEH2_TRY
    {
        if (Vcb->BitmapFcb)
            Count = (ULONG)UDFGetCachedBitmapLen(Vcb, Start, End);
        else if (Vcb->FSBM_Bitmap &&
                 Vcb->FSBM_BitCount / 8 + (Vcb->FSBM_BitCount % 8 != 0) <= Vcb->FSBM_ByteCount &&
                 UDFGetFreeBit(Vcb->FSBM_Bitmap, Start))
            Count = (ULONG)UDFGetBitmapLen((uint32 *)Vcb->FSBM_Bitmap, Start, End);

        if (!AllowPartial && Count != Wanted)
            Count = 0;
        if (Count)
        {
            NewRun[0].extLocation = Root + Start;
            NewRun[0].extLength = Count << Shift;
            NewRun[1].extLocation = NewRun[1].extLength = 0;
            if (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY)
                ExRaiseStatus(STATUS_MEDIA_WRITE_PROTECTED);
            MutationStarted = TRUE;
            UDFMarkSpaceAsXXXNoProtect(Vcb, 0, NewRun, AS_USED);
            if (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY)
                ExRaiseStatus(STATUS_MEDIA_WRITE_PROTECTED);
            Extent->extLength = (Extent->extLength & UDF_EXTENT_FLAG_MASK) |
                                (OldBytes + (Count << Shift));
        }
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination() && MutationStarted)
        {
            Vcb->PhysicalFreeCountValid = FALSE;
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        }
        UDFUnpinBitmapPage(Vcb);
        UDFReleaseResource(&Vcb->BitMapResource1);
    }
    _SEH2_END;
    return Count;
}

/* Retain the sector containing the new EOF, even for a partial final
 * descriptor.  Sparse runs need no physical release.  Calculate the
 * suffix before mutating the live mapping or bitmap. */
static NTSTATUS
UDFPlanExtentTruncation(PVCB Vcb, PEXTENT_MAP Run, SIZE_T Available,
                        PEXTENT_MAP Retained, PEXTENT_MAP Discard)
{
    ULONG Bytes = Run->extLength & UDF_EXTENT_LENGTH_MASK;
    ULONG Type = Run->extLength >> 30;
    ULONG Shift = Vcb->SectorShift;
    ULONG Keep, Blocks, KeptBlocks;

    Discard[0].extLength = Discard[0].extLocation = 0;
    Discard[1] = Discard[0];
    *Retained = *Run;
    if (!Bytes || !Available || Available > Bytes || Shift >= 30 ||
        Vcb->SectorSize != (1UL << Shift) || Type == EXTENT_NEXT_EXTENT_ALLOCDESC)
        return STATUS_FILE_CORRUPT_ERROR;
    Keep = Bytes - (ULONG)Available + 1;
    Blocks = ((Bytes - 1) >> Shift) + 1;
    KeptBlocks = ((Keep - 1) >> Shift) + 1;
    if (Type != EXTENT_NOT_RECORDED_NOT_ALLOCATED)
    {
        if (!Run->extLocation || Blocks - 1 > MAXULONG - Run->extLocation)
            return STATUS_FILE_CORRUPT_ERROR;
        if (Blocks > KeptBlocks)
        {
            Discard[0].extLocation = Run->extLocation + KeptBlocks;
            /* Use the original byte length of the suffix; the marker rounds
             * up to whole physical sectors. */
            Discard[0].extLength = (Bytes - (KeptBlocks << Shift)) | (Type << 30);
        }
    }
    if (Blocks > KeptBlocks)
        Retained->extLength = (KeptBlocks << Shift) | (Type << 30);
    return STATUS_SUCCESS;
}

/* Never overwrite the terminator of a one-entry empty map.  Allocate the
 * canonical zero-length sparse mapping before releasing any live sectors. */
static NTSTATUS
UDFResetEmptyExtent(PVCB Vcb, PEXTENT_INFO ExtInfo)
{
    PEXTENT_MAP OldMap = ExtInfo->Mapping;
    PEXTENT_MAP NewMap;
    NTSTATUS Status;

    NewMap = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                            2 * sizeof(EXTENT_MAP), MEM_EXTMAP_TAG);
    if (!NewMap)
        return STATUS_INSUFFICIENT_RESOURCES;
    NewMap[0].extLength = Vcb->SectorSize | ((uint32)EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
    NewMap[0].extLocation = NewMap[1].extLength = NewMap[1].extLocation = 0;
    _SEH2_TRY
    {
        UDFMarkSpaceAsXXX(Vcb, 0, OldMap, AS_DISCARDED);
        Status = UDFVolumeWriteFailureStatus(Vcb);
        if (NT_SUCCESS(Status) && (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
            Status = STATUS_MEDIA_WRITE_PROTECTED;
        if (NT_SUCCESS(Status))
        {
            ExtInfo->Mapping = NewMap;
            NewMap = NULL;
            MyFreePool__(OldMap);
        }
    }
    _SEH2_FINALLY
    {
        if (NewMap)
            MyFreePool__(NewMap);
    }
    _SEH2_END;
    return Status;
}

/* Ordinary fixed-disk growth: keep new reservations in a private tail until
 * the whole request succeeds. In particular, never recursively publish an
 * intermediate EOF. The original mapping is not a rollback target: only
 * newly acquired (including formerly cached) reservations may be released.
 * Ordinary embedded data and AD continuation extents share this path.
 * Special-media, metadata and COW extents still use the legacy path. */
#ifdef UDF_ALLOW_FRAG_AD
BOOLEAN
UDFCanStageExtentGrowth(PVCB Vcb, uint32 PartNum, int64 Length,
                         BOOLEAN AlwaysInIcb, PEXTENT_INFO ExtInfo)
{
    if (AlwaysInIcb && !ExtInfo->Offset)
        return FALSE;
    if (ExtInfo->Offset)
    {
        PEXTENT_MAP First = ExtInfo->Mapping;
        if (ExtInfo->Offset >= Vcb->SectorSize ||
            Length <= Vcb->SectorSize - ExtInfo->Offset || !First->extLocation ||
            (First->extLength >> 30) >= EXTENT_NOT_RECORDED_NOT_ALLOCATED ||
            (First->extLength & UDF_EXTENT_LENGTH_MASK) < Vcb->SectorSize ||
            (!AlwaysInIcb && ((First->extLength & UDF_EXTENT_LENGTH_MASK) != Vcb->SectorSize ||
                              First[1].extLength)))
            return FALSE;
    }
    return Length > ExtInfo->Length &&
           !(ExtInfo->Flags & EXTENT_FLAG_CUT_PREALLOCATED) &&
           Vcb->TargetDeviceObject && Vcb->TargetDeviceObject->DeviceType == FILE_DEVICE_DISK &&
           !Vcb->MetadataFileInfo && !Vcb->MetadataMirrorFileInfo &&
           !Vcb->MetadataBitmapFileInfo && !Vcb->MetadataBitmap && !Vcb->Vat &&
           !Vcb->Cow && !Vcb->CDR_Mode && !Vcb->SparingTable &&
           !(Vcb->VcbState & (VCB_STATE_REMOVABLE_MEDIA | VCB_STATE_PACKET_RUNOUT_FIXUP)) &&
           !Vcb->TruncateTxnOwner && Vcb->Partitions && PartNum < Vcb->PartitionMaps &&
           Vcb->Partitions[PartNum].PartitionType == UDF_TYPE1_MAP15 &&
           Vcb->Partitions[0].PartitionType == UDF_TYPE1_MAP15 &&
           Vcb->Partitions[PartNum].PartitionRoot == Vcb->Partitions[0].PartitionRoot &&
           Vcb->Partitions[PartNum].PartitionLen == Vcb->Partitions[0].PartitionLen &&
           !(UDFGetExtentLength(ExtInfo->Mapping) & (Vcb->SectorSize - 1));
}

/* New reservations are not initialized file data. Validate private runs
 * against the physical partition before they can enter the live map or
 * become rollback inputs. A cached recorded run must read as zeros until
 * written again, not expose the contents of the former allocation. */
static int64
UDFPrepareGrowthTail(PVCB Vcb, PEXTENT_MAP Map, ULONG Start, ULONG End,
                     BOOLEAN PhysicalOnly)
{
    int64 Total = 0;
    if (!Map || Start >= End)
        return 0;
    for (; Map->extLength; Map++)
    {
        ULONG Bytes = Map->extLength & UDF_EXTENT_LENGTH_MASK;
        ULONG Type = Map->extLength >> 30;
        if (!Bytes || (Bytes & (Vcb->SectorSize - 1)) ||
            Bytes > MAXLONGLONG - Total || Type > EXTENT_NOT_RECORDED_NOT_ALLOCATED)
            return 0;
        if (Type == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        {
            if (PhysicalOnly || Map->extLocation)
                return 0;
        }
        else
        {
            if (!Map->extLocation || Map->extLocation < Start || Map->extLocation >= End ||
                (Bytes >> Vcb->SectorShift) > End - Map->extLocation)
                return 0;
            Map->extLength = Bytes | ((uint32)EXTENT_NOT_RECORDED_ALLOCATED << 30);
        }
        Total += Bytes;
    }
    return Total;
}

NTSTATUS
UDFGrowOrdinaryExtent(PIRP_CONTEXT IrpContext, PVCB Vcb, uint32 PartNum,
                       int64 Length, BOOLEAN AlwaysInIcb, PEXTENT_INFO ExtInfo)
{
    EXTENT_INFO Pending;
    PEXTENT_MAP Tail = NULL;
    int64 Mapped = UDFGetExtentLength(ExtInfo->Mapping);
    ULONG SectorSize = Vcb->SectorSize;
    ULONG MaxGrow = ALIGN_DOWN_BY(UDF_EXTENT_LENGTH_MASK, SectorSize);
    ULONG OldSize = UDFGetMappingLength(ExtInfo->Mapping);
    ULONG Start = UDFPartStart(Vcb, PartNum), End = UDFPartEnd(Vcb, PartNum);
    NTSTATUS Status = UDFVolumeWriteFailureStatus(Vcb);
    BOOLEAN ReservationStarted = FALSE;
    BOOLEAN ConvertEmbedded = ExtInfo->Offset && !AlwaysInIcb;
    BOOLEAN PhysicalOnly = AlwaysInIcb || ConvertEmbedded;
    int64 MapLength = Length + (ConvertEmbedded ? SectorSize : ExtInfo->Offset);

    if (!NT_SUCCESS(Status))
        return Status;
    if (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY)
        return STATUS_MEDIA_WRITE_PROTECTED;
    if (ExtInfo->Length < 0 || Mapped < ExtInfo->Length ||
        Mapped - ExtInfo->Length < ExtInfo->Offset || (Mapped & (SectorSize - 1)) ||
        OldSize < sizeof(EXTENT_MAP) || Start >= End)
        return STATUS_FILE_CORRUPT_ERROR;
    if (Mapped >= MapLength)
    {
        ExtInfo->Length = Length;
        ExtInfo->Modified = TRUE;
        return STATUS_SUCCESS;
    }
    RtlZeroMemory(&Pending, sizeof(Pending));
    _SEH2_TRY
    {
        Status = UDFGetCachedAllocation(Vcb, ExtInfo->Mapping[0].extLocation,
                                        &Pending, NULL, UDF_PREALLOC_CLASS_DIR);
        if (Status == STATUS_PENDING)
        {
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
            Status = STATUS_IO_DEVICE_ERROR;
            goto rollback;
        }
        if (NT_SUCCESS(Status))
        {
            ReservationStarted = TRUE;
            int64 Bytes = UDFPrepareGrowthTail(Vcb, Pending.Mapping, Start, End, PhysicalOnly);
            if (!Pending.Mapping || Bytes <= 0 || (Bytes & (SectorSize - 1)) ||
                Bytes > MAXLONGLONG - Mapped)
            {
                Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
                Status = STATUS_FILE_CORRUPT_ERROR;
                goto rollback;
            }
            Tail = Pending.Mapping;
            Pending.Mapping = NULL;
            Mapped += Bytes;
        }
        else
        {
            if (Pending.Mapping)
            {
                Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
                Status = STATUS_FILE_CORRUPT_ERROR;
                goto rollback;
            }
            if (Status != STATUS_UNSUCCESSFUL && Status != STATUS_INVALID_PARAMETER)
                goto rollback;
        }

        while (Mapped < MapLength)
        {
            ULONG Chunk = (ULONG)min((int64)MaxGrow, MapLength - Mapped);
            ULONG Rounded = (Chunk + SectorSize - 1) & ~(SectorSize - 1);
#ifdef ALLOW_SPARSE
            if (!PhysicalOnly &&
                ((uint64)(MapLength - Mapped) >= ((uint64)Vcb->SparseThreshold << Vcb->SectorShift) ||
                 (!Tail && OldSize > sizeof(EXTENT_MAP) &&
                  (ExtInfo->Mapping[OldSize / sizeof(EXTENT_MAP) - 2].extLength >> 30) ==
                      EXTENT_NOT_RECORDED_NOT_ALLOCATED)))
            {
                Pending.Mapping = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                              2 * sizeof(EXTENT_MAP), MEM_EXTMAP_TAG);
                if (!Pending.Mapping)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    goto rollback;
                }
                Pending.Mapping[0].extLocation = 0;
                Pending.Mapping[0].extLength = Rounded |
                                     ((uint32)EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
                Pending.Mapping[1].extLocation = Pending.Mapping[1].extLength = 0;
            }
            else
#endif
            {
                /* Retain the adjacent-run optimization, but do not extend
                 * the live descriptor. Track the extra sectors separately. */
                if (!ExtInfo->Offset && !Tail && OldSize > sizeof(EXTENT_MAP))
                {
                    EXTENT_MAP Last = ExtInfo->Mapping[OldSize / sizeof(EXTENT_MAP) - 2];
                    ULONG Bytes = Last.extLength & UDF_EXTENT_LENGTH_MASK;
                    if (Last.extLocation && Last.extLength >> 30 < EXTENT_NOT_RECORDED_NOT_ALLOCATED &&
                        Bytes && !(Bytes & (SectorSize - 1)) && Bytes < MaxGrow)
                    {
                        ULONG Want = min(Rounded, MaxGrow - Bytes) >> Vcb->SectorShift;
                        Pending.Mapping = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                                     2 * sizeof(EXTENT_MAP), MEM_EXTMAP_TAG);
                        if (!Pending.Mapping)
                        {
                            Status = STATUS_INSUFFICIENT_RESOURCES;
                            goto rollback;
                        }
                        RtlZeroMemory(Pending.Mapping, 2 * sizeof(EXTENT_MAP));
                        ReservationStarted = TRUE;
                        ULONG Added = UDFGrowAdjacentExtent(Vcb, &Last, End,
                                                           Want, TRUE);
                        if (Added)
                        {
                            Pending.Mapping[0].extLocation = Last.extLocation + (Bytes >> Vcb->SectorShift);
                            Pending.Mapping[0].extLength = (Added << Vcb->SectorShift) |
                                                ((uint32)EXTENT_NOT_RECORDED_ALLOCATED << 30);
                        }
                        else
                        {
                            MyFreePool__(Pending.Mapping);
                            Pending.Mapping = NULL;
                        }
                    }
                }
                if (!Pending.Mapping)
                {
                    ReservationStarted = TRUE;
                    Status = UDFAllocFreeExtent(IrpContext, Vcb, Chunk,
                                               Start, End, &Pending, ExtInfo->Flags);
                    if (Status == STATUS_PENDING)
                    {
                        Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
                        Status = STATUS_IO_DEVICE_ERROR;
                    }
                    if (!NT_SUCCESS(Status))
                    {
                        if (Pending.Mapping)
                            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
                        goto rollback;
                    }
                }
            }
            int64 Bytes = UDFPrepareGrowthTail(Vcb, Pending.Mapping, Start, End, PhysicalOnly);
            if (!Pending.Mapping || Bytes <= 0 || Bytes > Rounded ||
                (Bytes & (SectorSize - 1)) || Bytes > MAXLONGLONG - Mapped)
            {
                Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
                Status = STATUS_FILE_CORRUPT_ERROR;
                goto rollback;
            }
            Status = UDFVolumeWriteFailureStatus(Vcb);
            if (NT_SUCCESS(Status) && (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
                Status = STATUS_MEDIA_WRITE_PROTECTED;
            if (!NT_SUCCESS(Status))
                goto rollback;
            if (!Tail)
            {
                Tail = Pending.Mapping;
                Pending.Mapping = NULL;
            }
            else
            {
                if (!UDFTryMergeMappings(&Tail, Pending.Mapping))
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    goto rollback;
                }
                MyFreePool__(Pending.Mapping);
                Pending.Mapping = NULL;
            }
            Mapped += Bytes;
        }
        Status = UDFVolumeWriteFailureStatus(Vcb);
        if (NT_SUCCESS(Status) && (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
            Status = STATUS_MEDIA_WRITE_PROTECTED;
        if (!NT_SUCCESS(Status))
            goto rollback;
        /* Embedded data owns a private copy of the FE mapping. The FE
         * sector itself stays owned by FELoc, never by the rollback tail. */
        if (ConvertEmbedded)
        {
            PEXTENT_MAP OldMap = ExtInfo->Mapping;
            ExtInfo->Mapping = Tail;
            Tail = NULL;
            ExtInfo->Offset = 0;
            MyFreePool__(OldMap);
            goto publish;
        }
        /* Preserve the common single-run coalescing fast path without
         * allocating or repacking the live map after commit. */
        if (!ExtInfo->Offset && OldSize > sizeof(EXTENT_MAP) && !Tail[1].extLength)
        {
            PEXTENT_MAP Last = ExtInfo->Mapping + OldSize / sizeof(EXTENT_MAP) - 2;
            ULONG Left = Last->extLength & UDF_EXTENT_LENGTH_MASK;
            ULONG Right = Tail[0].extLength & UDF_EXTENT_LENGTH_MASK;
            ULONG Type = Last->extLength >> 30;
            if (Left && !(Left & (SectorSize - 1)) && Left <= MaxGrow &&
                Right <= MaxGrow - Left && Type == Tail[0].extLength >> 30 &&
                ((Type == EXTENT_NOT_RECORDED_NOT_ALLOCATED && !Last->extLocation) ||
                 (Type == EXTENT_NOT_RECORDED_ALLOCATED && Last->extLocation &&
                  Tail[0].extLocation >= Last->extLocation &&
                  Tail[0].extLocation - Last->extLocation == (Left >> Vcb->SectorShift))))
            {
                Last->extLength += Right;
                goto publish;
            }
        }
        if (!UDFTryMergeMappings(&ExtInfo->Mapping, Tail))
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto rollback;
        }
    publish:
        ExtInfo->Length = Length;
        ExtInfo->Modified = TRUE;
        Status = STATUS_SUCCESS;
        goto done;

    rollback:
        /* Do not replay an uncertain marker or release old file extents.
         * Keep the original error even if discarding a new reservation fails. */
        if (!(Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY) &&
            NT_SUCCESS(UDFVolumeWriteFailureStatus(Vcb)))
        {
            if (Pending.Mapping)
                UDFMarkSpaceAsXXX(Vcb, 0, Pending.Mapping, AS_DISCARDED);
            if (Tail && !(Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY) &&
                NT_SUCCESS(UDFVolumeWriteFailureStatus(Vcb)))
                UDFMarkSpaceAsXXX(Vcb, 0, Tail, AS_DISCARDED);
        }
    done:;
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination() && (ReservationStarted || Pending.Mapping || Tail))
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        if (Pending.Mapping)
            MyFreePool__(Pending.Mapping);
        if (Tail)
            MyFreePool__(Tail);
    }
    _SEH2_END;
    return Status;
}
#endif // UDF_ALLOW_FRAG_AD

/* A legacy resize owns every successfully appended chunk immediately.
 * Consume the temporary reservation exactly once, including on exceptions.
 * Requested == 0 denotes a cache hit rather than a fresh allocation. */
static NTSTATUS
UDFAppendLegacyReservation(PVCB Vcb, PEXTENT_INFO ExtInfo,
                           PEXTENT_INFO Pending, NTSTATUS Status,
                           int64 Requested, int64 *Mapped)
{
    PEXTENT_MAP Map = Pending->Mapping;
    int64 Bytes;
    Pending->Mapping = NULL;
    _SEH2_TRY
    {
        if (Status == STATUS_PENDING || (!NT_SUCCESS(Status) && Map))
        {
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
            Status = STATUS_IO_DEVICE_ERROR;
            goto done;
        }
        if (!NT_SUCCESS(Status))
            goto done;
        Bytes = UDFGetExtentLength(Map);
        if (Bytes <= 0 || Bytes > MAXLONGLONG - *Mapped ||
            (Requested && (Bytes < Requested ||
             Bytes > ((Requested + Vcb->SectorSize - 1) & ~((int64)Vcb->SectorSize - 1)))))
        {
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
            Status = STATUS_FILE_CORRUPT_ERROR;
            goto done;
        }
        Status = UDFVolumeWriteFailureStatus(Vcb);
        if (NT_SUCCESS(Status) && (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
            Status = STATUS_MEDIA_WRITE_PROTECTED;
        if (!NT_SUCCESS(Status))
            goto done;
        if (!UDFTryMergeMappings(&ExtInfo->Mapping, Map))
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            UDFMarkSpaceAsXXX(Vcb, 0, Map, AS_DISCARDED);
            goto done;
        }
        *Mapped += Bytes;
        ExtInfo->Modified = TRUE;
        Status = STATUS_SUCCESS;
    done:;
    }
    _SEH2_FINALLY
    {
        if (_SEH2_AbnormalTermination() && Map)
            Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        if (Map)
            MyFreePool__(Map);
    }
    _SEH2_END;
    return Status;
}

/*
    This routine resizes extent & updates associated mapping
 */
NTSTATUS
UDFResizeExtent(IN PIRP_CONTEXT IrpContext,
                IN PVCB Vcb,
                IN uint32 PartNum,
                IN int64 Length,        // Required Length
                IN BOOLEAN AlwaysInIcb, // must be TRUE for AllocDescs
                OUT PEXTENT_INFO ExtInfo)
{
    uint32 i, flags, lba;
    EXTENT_MAP Retained, ClrMap[2];
    SIZE_T lim;
    int64 l;
    NTSTATUS status;
    EXTENT_INFO TmpExtInf;
#ifdef ALLOW_SPARSE
    EXTENT_MAP TmpMapping[2];
#endif
    uint32 s, BSh;
    int64 Target, OriginalMapped;
    uint32 MapOffset;
    int64 RequestedLength = Length;
    SIZE_T LBS = Vcb->SectorSize;
    BSh = Vcb->SectorShift;
    uint32 MaxGrow;

    if (!ExtInfo || !ExtInfo->Mapping || Length < 0 || BSh >= 30 ||
        LBS != (1UL << BSh) || Length > MAXLONGLONG - (int64)LBS - ExtInfo->Offset)
        return STATUS_INVALID_PARAMETER;
    MaxGrow = ALIGN_DOWN_BY(UDF_EXTENT_LENGTH_MASK, LBS);
    MapOffset = ExtInfo->Offset;
    if (MapOffset > LBS || ExtInfo->Length < 0)
        return STATUS_FILE_CORRUPT_ERROR;
    ASSERT(PartNum < 3);

    ExtPrint(("Resize ExtInfo %x, %I64x -> %I64x\n", ExtInfo, ExtInfo->Length, Length));

    if (ExtInfo->Flags & EXTENT_FLAG_CUT_PREALLOCATED)
    {
        AdPrint(("  cut preallocated\n"));
    }
    else if (ExtInfo->Length == Length)
    {
        return STATUS_SUCCESS;
    }

    UDFCheckSpaceAllocation(Vcb, 0, ExtInfo->Mapping, AS_USED); // check if used
#ifdef UDF_ALLOW_FRAG_AD
    if (UDFCanStageExtentGrowth(Vcb, PartNum, Length, AlwaysInIcb, ExtInfo))
        return UDFGrowOrdinaryExtent(IrpContext, Vcb, PartNum, Length, AlwaysInIcb, ExtInfo);
#endif
    if (ExtInfo->Offset)
    {
        if (ExtInfo->Offset + Length <= LBS &&
            (!AlwaysInIcb || UDFGetExtentLength(ExtInfo->Mapping) <= LBS))
        {
            ExtPrint(("Resize IN-ICB\n"));
            ExtInfo->Length = Length;
            return STATUS_SUCCESS;
        }
        if (!AlwaysInIcb)
        {
            /* The embedded FE is not part of the external data mapping. */
            if ((ExtInfo->Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK) != LBS ||
                !ExtInfo->Mapping[0].extLocation)
                return STATUS_FILE_CORRUPT_ERROR;
            MapOffset = (uint32)LBS;
        }
        Length += MapOffset; // convert to real offset in extent
    }
    /* Both logical lengths exclude the FE-relative Offset. In particular,
     * shrinking a staged AD chain must release its unreferenced tail rather
     * than take the growth path after Length was converted to a map offset.
     * An AD chain returning inside the FE also reaches the truncation below. */
    if (ExtInfo->Length < RequestedLength)
    {
        /* Legacy media/AD growth shares one bounded iteration instead of
         * recursively passing physical byte counts as logical file lengths.
         * Keep existing logical EOF until the complete request is covered.
         * Successful chunks remain owned by the live map on later failure. */
        status = UDFVolumeWriteFailureStatus(Vcb);
        if (!NT_SUCCESS(status))
            return status;
        if (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY)
            return STATUS_MEDIA_WRITE_PROTECTED;
        OriginalMapped = l = UDFGetExtentLength(ExtInfo->Mapping);
        if (l < ExtInfo->Length || l - ExtInfo->Length < ExtInfo->Offset)
            return STATUS_FILE_CORRUPT_ERROR;
        if (l < Length)
        {
            RtlZeroMemory(&TmpExtInf, sizeof(TmpExtInf));
            status = UDFGetCachedAllocation(Vcb, ExtInfo->Mapping[0].extLocation,
                                            &TmpExtInf, NULL, UDF_PREALLOC_CLASS_DIR);
            if (NT_SUCCESS(status) || TmpExtInf.Mapping ||
                (status != STATUS_UNSUCCESSFUL && status != STATUS_INVALID_PARAMETER))
            {
                status = UDFAppendLegacyReservation(Vcb, ExtInfo, &TmpExtInf, status, 0, &l);
                if (!NT_SUCCESS(status))
                    return status;
            }
        }
        while (l < Length)
        {
            Target = l + min((int64)MaxGrow, Length - l);
            i = UDFGetMappingLength(ExtInfo->Mapping);
#ifndef UDF_ALLOW_FRAG_AD
            if (LBS < sizeof(EXTENDED_FILE_ENTRY) || i > LBS - sizeof(EXTENDED_FILE_ENTRY))
                return STATUS_DISK_FULL;
#endif
            i /= sizeof(EXTENT_MAP);
#ifdef ALLOW_SPARSE
            if (!AlwaysInIcb && !MapOffset &&
                (uint64)(Target - l) >= ((uint64)Vcb->SparseThreshold << BSh))
            {
                TmpMapping[0].extLength = (((uint32)(Target - l) + LBS - 1) & ~(LBS - 1)) |
                                          ((uint32)EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
                TmpMapping[0].extLocation = 0;
                TmpMapping[1].extLength = TmpMapping[1].extLocation = 0;
                if (!UDFTryMergeMappings(&ExtInfo->Mapping, TmpMapping))
                    return STATUS_INSUFFICIENT_RESOURCES;
                l += TmpMapping[0].extLength & UDF_EXTENT_LENGTH_MASK;
                ExtInfo->Modified = TRUE;
                continue;
            }
#endif
            if (i > 1 && !MapOffset)
            {
                PEXTENT_MAP Last = &ExtInfo->Mapping[i - 2];
                ULONG Bytes = Last->extLength & UDF_EXTENT_LENGTH_MASK;
                ULONG Wanted = (ULONG)(((Target - l) + LBS - 1) >> BSh);
                if (!(Bytes & (LBS - 1)) && Bytes <= MaxGrow &&
                    Wanted <= (MaxGrow - Bytes) >> BSh)
                {
                    ULONG Added;
                    if ((Last->extLength >> 30) == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                    {
                        Last->extLength += Wanted << BSh;
                        Added = Wanted;
                    }
                    else
                        Added = UDFGrowAdjacentExtent(Vcb, Last, UDFPartEnd(Vcb, PartNum),
                                                       Wanted, (Last->extLength >> 30) !=
                                                       EXTENT_NOT_RECORDED_ALLOCATED);
                    if (Added)
                    {
                        l += (int64)Added << BSh;
                        ExtInfo->Modified = TRUE;
                    }
                }
            }
            if (l < Target)
            {
                RtlZeroMemory(&TmpExtInf, sizeof(TmpExtInf));
                status = UDFAllocFreeExtent(IrpContext, Vcb, Target - l,
                                           UDFPartStart(Vcb, PartNum), UDFPartEnd(Vcb, PartNum),
                                           &TmpExtInf, ExtInfo->Flags);
                status = UDFAppendLegacyReservation(Vcb, ExtInfo, &TmpExtInf,
                                                     status, Target - l, &l);
                if (!NT_SUCCESS(status))
                    return status;
            }
        }
        if (!MapOffset && l > OriginalMapped)
            UDFPackMapping(Vcb, ExtInfo);
    }
    else if (Length)
    {
        // decrease extent
        AdPrint(("Resize cut (8)\n"));
        lba = UDFExtentOffsetToLba(Vcb, ExtInfo->Mapping, Length - 1, NULL, &lim, &flags, &i);
        if (lba == LBA_OUT_OF_EXTENT || i == (uint32)-1 || !lim)
            return STATUS_FILE_CORRUPT_ERROR;
        status = UDFPlanExtentTruncation(Vcb, &ExtInfo->Mapping[i], lim,
                                         &Retained, ClrMap);
        if (!NT_SUCCESS(status))
            return status;
        i++;
        if (ExtInfo->Mapping[i].extLength)
        {
            UDFCheckSpaceAllocation(Vcb, 0, &(ExtInfo->Mapping[i]), AS_USED); // check if used
            if (!ExtInfo->Offset && (ExtInfo->Flags & EXTENT_FLAG_PREALLOCATED) &&
                Vcb->TruncateTxnOwner != PsGetCurrentThread())
            {

                AdPrint(("Resize try save cutted (8)\n"));
                RtlZeroMemory(&TmpExtInf, sizeof(EXTENT_INFO));
                s = UDFGetMappingLength(&(ExtInfo->Mapping[i]));

                TmpExtInf.Mapping =
                    (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, s, MEM_EXTMAP_TAG);
                if (TmpExtInf.Mapping)
                {
                    RtlCopyMemory(TmpExtInf.Mapping, &(ExtInfo->Mapping[i]), s);
                    AdPrint(("Resize save cutted (8)\n"));
                    if (NT_SUCCESS(UDFStoreCachedAllocation(Vcb,
                                                            ExtInfo->Mapping[0].extLocation,
                                                            &TmpExtInf,
                                                            0,
                                                            UDF_PREALLOC_CLASS_DIR)))
                    {
                        ExtInfo->Mapping[i].extLength = 0;
                        ExtInfo->Mapping[i].extLocation = 0;
                        goto tail_cached;
                    }
                    MyFreePool__(TmpExtInf.Mapping);
                }
            }
            UDFMarkSpaceAsXXX(Vcb, 0, &(ExtInfo->Mapping[i]), AS_DISCARDED);
            status = UDFVolumeWriteFailureStatus(Vcb);
            if (NT_SUCCESS(status) && (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
                status = STATUS_MEDIA_WRITE_PROTECTED;
            if (!NT_SUCCESS(status))
                return status;
        tail_cached:;
        }
        if (ClrMap[0].extLength)
        {
            UDFCheckSpaceAllocation(Vcb, 0, ClrMap, AS_USED);
            UDFMarkSpaceAsXXX(Vcb, 0, ClrMap, AS_DISCARDED);
            status = UDFVolumeWriteFailureStatus(Vcb);
            if (NT_SUCCESS(status) && (Vcb->VcbState & VCB_STATE_VOLUME_READ_ONLY))
                status = STATUS_MEDIA_WRITE_PROTECTED;
            if (!NT_SUCCESS(status))
                return status;
        }
        ExtInfo->Mapping[i - 1] = Retained;
        // Keep the existing allocation: truncation does not need to allocate.
        ExtInfo->Mapping[i].extLength = ExtInfo->Mapping[i].extLocation = 0;
    }
    else
    {
        AdPrint(("Resize zero (9)\n"));
        ASSERT(!ExtInfo->Offset);
        status = UDFResetEmptyExtent(Vcb, ExtInfo);
        if (!NT_SUCCESS(status))
            return status;
    }
    if (MapOffset)
    {
        if (!AlwaysInIcb)
        {
            // remove 1st entry pointing to FileEntry
            s = UDFGetMappingLength(ExtInfo->Mapping);
            ASSERT(s > sizeof(EXTENT_MAP));
            // need this check in addition to the assert, because otherwise GCC compalins.
            if (s > sizeof(EXTENT_MAP))
            {

                RtlMoveMemory(&(ExtInfo->Mapping[0]),
                              &(ExtInfo->Mapping[1]),
                              s - sizeof(EXTENT_MAP));
            }
            ExtInfo->Offset = 0;
        }
    }
    ExtInfo->Length = RequestedLength;
    UDFCheckSpaceAllocation(Vcb, 0, ExtInfo->Mapping, AS_USED); // check if used

    for (i = 0; (ExtInfo->Mapping[i].extLength & UDF_EXTENT_LENGTH_MASK); i++)
    {
        ExtPrint(("Resized Ext: type %x, loc %x, len %x\n",
                  ExtInfo->Mapping[i].extLength >> 30,
                  ExtInfo->Mapping[i].extLocation,
                  ExtInfo->Mapping[i].extLength & UDF_EXTENT_LENGTH_MASK));
    }

    return STATUS_SUCCESS;
} // end UDFResizeExtent()

/*
    This routine (re)builds AllocDescs data for all allocation modes except
    in-ICB & resizes associated extent (FileInfo->Dloc->AllocLoc) for
    already allocated user data extent (FileInfo->Dloc->DataLoc).
    AllocMode in FileEntry pointed by FileInfo must be already initialized.
 */
NTSTATUS
UDFBuildAllocDescs(IN PIRP_CONTEXT IrpContext,
                   IN PVCB Vcb,
                   IN uint32 PartNum,
                   IN OUT PUDF_FILE_INFO FileInfo,
                   OUT int8 **AllocData)
{
    uint16 AllocMode;
    uint32 InitSz;

    ValidateFileInfo(FileInfo);
    *AllocData = NULL;
    if (FileInfo->Dloc->FileEntryLen > Vcb->SectorSize)
        return STATUS_FILE_CORRUPT_ERROR;
    AllocMode = ((PFILE_ENTRY)FileInfo->Dloc->FileEntry)->icbTag.flags & ICB_FLAG_ALLOC_MASK;
    if (AllocMode == ICB_FLAG_AD_IN_ICB)
    {
        ASSERT(!FileInfo->Dloc->AllocLoc.Mapping);
        return STATUS_SUCCESS;
    }
    if (AllocMode != ICB_FLAG_AD_SHORT && AllocMode != ICB_FLAG_AD_LONG)
        return STATUS_INVALID_PARAMETER;
    InitSz = Vcb->SectorSize - FileInfo->Dloc->FileEntryLen;
    UDFCheckSpaceAllocation(Vcb, 0, FileInfo->Dloc->DataLoc.Mapping, AS_USED);
    return UDFBuildExternalAllocDescs(IrpContext, Vcb, PartNum, AllocMode,
                                      InitSz, FileInfo, AllocData);
} // end UDFBuildAllocDescs()

/*
    This routine discards file's allocation
 */
void
UDFFreeFileAllocation(IN PVCB Vcb, IN PUDF_FILE_INFO DirInfo, IN PUDF_FILE_INFO FileInfo)
{
    UDFCowDataHintInvalidate(FileInfo->Dloc);
    if (FileInfo->Dloc->DataLoc.Offset)
    {
        // in-ICB data
        if (FileInfo->Dloc->DataLoc.Mapping)
        {
            ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation ==
                   FileInfo->Dloc->DataLoc.Mapping[0].extLocation);
            UDFMarkSpaceAsXXX(Vcb,
                              FileInfo->Dloc,
                              &(FileInfo->Dloc->DataLoc.Mapping[1]),
                              AS_DISCARDED); // free
            FileInfo->Dloc->DataLoc.Mapping[1].extLocation =
                FileInfo->Dloc->DataLoc.Mapping[1].extLength = 0;
            FileInfo->Dloc->DataLoc.Mapping[0].extLocation = 0;
            FileInfo->Dloc->DataLoc.Mapping[0].extLength = EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30;
        }
        if (FileInfo->Dloc->AllocLoc.Mapping)
        {
            ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation ==
                   FileInfo->Dloc->AllocLoc.Mapping[0].extLocation);
            UDFMarkSpaceAsXXX(Vcb,
                              FileInfo->Dloc,
                              &(FileInfo->Dloc->AllocLoc.Mapping[1]),
                              AS_DISCARDED); // free
            FileInfo->Dloc->AllocLoc.Mapping[1].extLocation =
                FileInfo->Dloc->AllocLoc.Mapping[1].extLength = 0;
            FileInfo->Dloc->AllocLoc.Mapping[0].extLocation = 0;
            FileInfo->Dloc->AllocLoc.Mapping[0].extLength = EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30;
        }
        UDFFreeFESpace(Vcb, DirInfo, &(FileInfo->Dloc->FELoc));
    }
    else
    {
        if (FileInfo->Dloc->AllocLoc.Mapping)
        {
            ASSERT(FileInfo->Dloc->FELoc.Mapping[0].extLocation ==
                   FileInfo->Dloc->AllocLoc.Mapping[0].extLocation);
            UDFMarkSpaceAsXXX(Vcb,
                              FileInfo->Dloc,
                              &(FileInfo->Dloc->AllocLoc.Mapping[1]),
                              AS_DISCARDED); // free
            FileInfo->Dloc->AllocLoc.Mapping[1].extLocation =
                FileInfo->Dloc->AllocLoc.Mapping[1].extLength = 0;
            FileInfo->Dloc->AllocLoc.Mapping[0].extLocation = 0;
            FileInfo->Dloc->AllocLoc.Mapping[0].extLength = EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30;
        }
        UDFFreeFESpace(Vcb, DirInfo, &(FileInfo->Dloc->FELoc));
        UDFMarkSpaceAsXXX(Vcb,
                          FileInfo->Dloc,
                          FileInfo->Dloc->DataLoc.Mapping,
                          AS_DISCARDED); // free
    }
    FileInfo->Dloc->DataLoc.Modified = FileInfo->Dloc->AllocLoc.Modified =
        FileInfo->Dloc->FELoc.Modified = FALSE;
} // end UDFFreeFileAllocation()

/*
    This routine packs physically sequential extents into single one
 */
/* The sizing and emission passes use identical merge rules. Do not
 * repack in place: noncached I/O may still cache the map identity. */
static uint32
UDFCompactMapping(PVCB Vcb, PEXTENT_MAP Map, PEXTENT_MAP Output)
{
    EXTENT_MAP Run = Map[0];
    uint32 i, j = 0, Left, Right;
    uint32 LBS = Vcb->SectorSize;
    uint32 MaxExtentLength = ALIGN_DOWN_BY(UDF_EXTENT_LENGTH_MASK, LBS);

    for (i = 1; Map[i].extLength; i++)
    {
        uint32 Type = Run.extLength >> 30;
        Left = Run.extLength & UDF_EXTENT_LENGTH_MASK;
        Right = Map[i].extLength & UDF_EXTENT_LENGTH_MASK;
        if (Right && Left <= MaxExtentLength && Right <= MaxExtentLength - Left &&
            Type == Map[i].extLength >> 30 && Type != EXTENT_NEXT_EXTENT_ALLOCDESC &&
            ((Type == EXTENT_NOT_RECORDED_NOT_ALLOCATED &&
              !Run.extLocation && !Map[i].extLocation) ||
             (Type != EXTENT_NOT_RECORDED_NOT_ALLOCATED && !(Left & (LBS - 1)) &&
              Run.extLocation && Map[i].extLocation >= Run.extLocation &&
              Map[i].extLocation - Run.extLocation == (Left >> Vcb->SectorShift))))
            Run.extLength += Right;
        else
        {
            if (Output)
                Output[j] = Run;
            ++j;
            Run = Map[i];
        }
    }
    if (Output)
    {
        Output[j] = Run;
        Output[j + 1].extLength = Output[j + 1].extLocation = 0;
    }
    return (j + 2) * sizeof(EXTENT_MAP);
}

void __fastcall UDFPackMapping(IN PVCB Vcb,
                               IN PEXTENT_INFO ExtInfo)
{
    PEXTENT_MAP Map = ExtInfo->Mapping, NewMap;
    uint32 OldSize, NewSize;
    uint32 LBS = Vcb->SectorSize;

    if (!Map || !(Map[0].extLength & UDF_EXTENT_LENGTH_MASK) ||
        Vcb->SectorShift >= 32 || LBS != (1UL << Vcb->SectorShift))
        return;
    OldSize = UDFGetMappingLength(Map);
    NewSize = UDFCompactMapping(Vcb, Map, NULL);
    if (NewSize == OldSize ||
        (NewSize >= PACK_MAPPING_THRESHOLD && OldSize - NewSize <= PACK_MAPPING_THRESHOLD))
        return;
    NewMap = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, NewSize, MEM_EXTMAP_TAG);
    if (NewMap)
    {
        UDFCompactMapping(Vcb, Map, NewMap);
        ExtInfo->Mapping = NewMap;
        MyFreePool__(Map);
    }
} // end UDFPackMapping()

/*
    This routine expands mapping to 'frag-per-LBlock' state
 */
NTSTATUS
__fastcall UDFUnPackMapping(IN PVCB Vcb,
                            IN PEXTENT_INFO ExtInfo)
{
    PEXTENT_MAP NewMapping, Mapping = ExtInfo->Mapping;
    uint32 LBS = Vcb->SectorSize, i, j, type, base, bytes, blocks;
    uint64 count = 0;

    if (!Mapping || !LBS || Vcb->SectorShift >= 32 || LBS != (1UL << Vcb->SectorShift))
        return STATUS_FILE_CORRUPT_ERROR;
    for (i = 0; (bytes = Mapping[i].extLength & UDF_EXTENT_LENGTH_MASK); i++)
    {
        type = Mapping[i].extLength >> 30;
        if (bytes & (LBS - 1) || type == EXTENT_NEXT_EXTENT_ALLOCDESC)
            return STATUS_FILE_CORRUPT_ERROR;
        blocks = bytes >> Vcb->SectorShift;
        if (type != EXTENT_NOT_RECORDED_NOT_ALLOCATED &&
            (!Mapping[i].extLocation || blocks > MAXULONG - Mapping[i].extLocation))
            return STATUS_FILE_CORRUPT_ERROR;
        count += blocks;
        if (count >= (MAXULONG - MY_HEAP_ALIGN) / sizeof(EXTENT_MAP))
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    NewMapping = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                        (SIZE_T)(count + 1) * sizeof(EXTENT_MAP), MEM_EXTMAP_TAG);
    if (!NewMapping)
        return STATUS_INSUFFICIENT_RESOURCES;

    j = 0;
    for (i = 0; (bytes = Mapping[i].extLength & UDF_EXTENT_LENGTH_MASK); i++)
    {
        base = Mapping[i].extLocation;
        type = Mapping[i].extLength & UDF_EXTENT_FLAG_MASK;
        for (; bytes; bytes -= LBS, j++)
        {
            NewMapping[j].extLength = LBS | type;
            NewMapping[j].extLocation = (type >> 30) == EXTENT_NOT_RECORDED_NOT_ALLOCATED ? 0 : base++;
        }
    }
    RtlZeroMemory(&NewMapping[j], sizeof(EXTENT_MAP));
    ExtInfo->Mapping = NewMapping;
    MyFreePool__(Mapping);
    return STATUS_SUCCESS;
} // end UDFUnPackMapping()

/*
    Relocate a part of extent that starts from relative (inside extent)
    block number 'ExtBlock' and has length of 'BC' blocks to continuous
    run which starts at block 'Lba'
 */
NTSTATUS
UDFRelocateExtent(IN PVCB Vcb,
                  IN PEXTENT_INFO ExtInfo,
                  IN uint32 ExtBlock,
                  IN uint32 Lba,
                  IN uint32 BC)
{
    return STATUS_ACCESS_DENIED;
}

/*
    This routine reads cached data only.
 */
/*NTSTATUS
UDFReadExtentCached(
    IN PVCB Vcb,
    IN PEXTENT_INFO ExtInfo,   // Extent array
    IN int64 Offset,      // offset in extent
    IN uint32 Length,
    OUT int8* Buffer,
    OUT PSIZE_T ReadBytes
    )
{
    (*ReadBytes) = 0;
    if (!ExtInfo || !ExtInfo->Mapping) return STATUS_INVALID_PARAMETER;

    PEXTENT_MAP Extent = ExtInfo->Mapping;   // Extent array
    uint32 to_read, Lba, sect_offs, flags;
    SIZE_T _ReadBytes;
    NTSTATUS status;
    // prevent reading out of data space
    if (Offset > ExtInfo->Length) return STATUS_END_OF_FILE;
    if (Offset+Length > ExtInfo->Length) Length = (uint32)(ExtInfo->Length - Offset);
    Offset += ExtInfo->Offset;               // used for in-ICB data
    // read maximal possible part of each frag of extent
    while(((LONG)Length) > 0) {
        Lba = UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_read, &flags, NULL);
        // EOF check
        if (Lba == LBA_OUT_OF_EXTENT) return STATUS_END_OF_FILE;
        // check for reading tail
        to_read = (to_read < Length) ?
                   to_read : Length;
        if (flags == EXTENT_RECORDED_ALLOCATED) {
            status = UDFReadDataCached(
                Vcb, TRUE, ((uint64)Lba << Vcb->BlockSizeBits) + sect_offs,
                to_read, Buffer, &_ReadBytes);
            (*ReadBytes) += _ReadBytes;
        } else {
            RtlZeroMemory(Buffer, to_read);
            (*ReadBytes) += to_read;
            status = STATUS_SUCCESS;
        }
        if (!NT_SUCCESS(status)) return status;
        // prepare for reading next frag...
        Buffer += to_read;
        Offset += to_read;
        Length -= to_read;
    }
    return STATUS_SUCCESS;
} // end UDFReadExtentCached()*/

/* Check geometry and the whole logical byte interval before any changes. */
static BOOLEAN
UDFExtentIoRangeValid(IN PVCB Vcb, IN PEXTENT_INFO ExtInfo,
                      IN int64 Offset, IN SIZE_T Length)
{
    return ExtInfo && ExtInfo->Mapping && Vcb->SectorSize &&
           Vcb->SectorShift < 31 && Vcb->SectorSize == (1UL << Vcb->SectorShift) &&
           Offset >= 0 && Offset <= MAXLONGLONG - ExtInfo->Offset &&
           Length <= (uint64)(MAXLONGLONG - Offset - ExtInfo->Offset) &&
           (!Length || (uint64)((Offset + ExtInfo->Offset + (int64)Length - 1) >>
                                 Vcb->SectorShift) <= MAXULONG);
}

/*
    This routine reads data at any offset from specified extent.
 */
NTSTATUS
UDFReadExtent(IN PIRP_CONTEXT IrpContext,
              IN PVCB Vcb,
              IN PEXTENT_INFO ExtInfo, // Extent array
              IN int64 Offset,         // offset in extent
              IN SIZE_T Length,
              IN BOOLEAN Direct,
              OUT int8 *Buffer)
{
    if (!UDFExtentIoRangeValid(Vcb, ExtInfo, Offset, Length) || (Length && !Buffer) ||
        ExtInfo->Length < 0)
        return STATUS_INVALID_PARAMETER;
    ASSERT(!Length || (uintptr_t)Buffer > 0x1000);

    AdPrint(("Read ExtInfo %x, Mapping %x\n", ExtInfo, ExtInfo->Mapping));

    PEXTENT_MAP Extent = ExtInfo->Mapping; // Extent array
    SIZE_T to_read;
    uint32 Lba, sect_offs, flags;
    uint32 index;
    NTSTATUS status;
    // prevent reading out of data space
    if (Offset > ExtInfo->Length)
        return STATUS_END_OF_FILE;
    if (Length > (uint64)(ExtInfo->Length - Offset))
        Length = (SIZE_T)(ExtInfo->Length - Offset);
    if (!Length)
        return STATUS_SUCCESS;
    if (!(Extent[0].extLength & UDF_EXTENT_LENGTH_MASK))
        return STATUS_END_OF_FILE;
    Offset += ExtInfo->Offset; // used for in-ICB data
    // read maximal possible part of each frag of extent
    Lba = UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_read, &flags, &index);
    while (Length)
    {
        // EOF check
        if (Lba == LBA_OUT_OF_EXTENT)
            return STATUS_END_OF_FILE;
        if (!to_read || to_read > UDF_EXTENT_LENGTH_MASK ||
            sect_offs >= Vcb->SectorSize || flags == EXTENT_NEXT_EXTENT_ALLOCDESC)
            return STATUS_FILE_CORRUPT_ERROR;
        Extent += (index + 1);
        // check for reading tail
        to_read = min(to_read, Length);
        if (flags == EXTENT_RECORDED_ALLOCATED)
        {
            if ((uint64)Lba + ((sect_offs + (uint64)to_read - 1) >> Vcb->SectorShift) >= LBA_OUT_OF_EXTENT)
                return STATUS_FILE_CORRUPT_ERROR;
            status = UDFReadData(IrpContext,
                                 Vcb,
                                 TRUE,
                                 (((uint64)Lba) << Vcb->SectorShift) + sect_offs,
                                 to_read,
                                 Direct,
                                 Buffer);
            if (status == STATUS_PENDING)
                return STATUS_IO_DEVICE_ERROR;
            if (!NT_SUCCESS(status))
                return status;
        }
        else
        {
            RtlZeroMemory(Buffer, to_read);
        }
        // prepare for reading next frag...
        Length -= to_read;
        if (!Length)
            break;
        ASSERT(to_read);
        Buffer += to_read;
        //        Offset += to_read;
        Lba = UDFNextExtentToLba(Vcb, Extent, &to_read, &flags, &index);
        sect_offs = 0;
    }
    return STATUS_SUCCESS;
} // end UDFReadExtent()

/*
    This routine reads and builds mapping for
    specified amount of data at any offset from specified extent.
    Size of output buffer is limited by *_SubExtInfoSz
 */
NTSTATUS
UDFReadExtentLocation(IN PVCB Vcb,
                      IN PEXTENT_INFO ExtInfo,      // Extent array
                      IN int64 Offset,              // offset in extent to start SubExtent from
                      OUT PEXTENT_MAP *_SubExtInfo, // SubExtent mapping array
                      IN OUT uint32 *_SubExtInfoSz, // IN:  maximum number of fragments to get
                                                    // OUT: actually obtained fragments
                      OUT int64 *_NextOffset        // offset, caller can start from to continue
)
{
    PEXTENT_MAP Extent, SubExtInfo;
    SIZE_T Available, Count;
    uint32 Capacity, Used = 0, Lba, SectorOff, Flags, Index;
    int64 NextOffset, Length;

    if (!_SubExtInfo || !_SubExtInfoSz || !_NextOffset)
        return STATUS_INVALID_PARAMETER;
    Capacity = *_SubExtInfoSz;
    *_SubExtInfo = NULL;
    *_SubExtInfoSz = 0;
    *_NextOffset = Offset;
    if (!UDFExtentIoRangeValid(Vcb, ExtInfo, Offset, 0) ||
        ExtInfo->Length < 0 || !Capacity ||
        Capacity > (MAXULONG - MY_HEAP_ALIGN) / sizeof(EXTENT_MAP))
        return STATUS_INVALID_PARAMETER;
    if (Offset >= ExtInfo->Length)
        return STATUS_END_OF_FILE;

    Length = ExtInfo->Length - Offset;
    NextOffset = Offset;
    Extent = ExtInfo->Mapping;
    Lba = UDFExtentOffsetToLba(Vcb, Extent, Offset + ExtInfo->Offset,
                                 &SectorOff, &Available, &Flags, &Index);
    if (Lba == LBA_OUT_OF_EXTENT)
        return STATUS_END_OF_FILE;
    /* The legacy location format cannot represent a byte offset in a sector. */
    if (SectorOff)
        return STATUS_INVALID_PARAMETER;
    SubExtInfo = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                         Capacity * sizeof(EXTENT_MAP), MEM_EXTMAP_TAG);
    if (!SubExtInfo)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (Length && Used < Capacity)
    {
        if (Lba == LBA_OUT_OF_EXTENT || !Available ||
            Available > UDF_EXTENT_LENGTH_MASK || Flags == EXTENT_NEXT_EXTENT_ALLOCDESC)
            goto failed;
        Count = (SIZE_T)min((int64)Available, Length);
        if (Flags != EXTENT_NOT_RECORDED_NOT_ALLOCATED &&
            ((uint64)Lba + ((Count - 1) >> Vcb->SectorShift) >=
             (Flags == EXTENT_NOT_RECORDED_ALLOCATED ? 0x7ffffffeUL : 0x80000000UL)))
            goto failed; // high bit and two sentinel values are reserved
        SubExtInfo[Used].extLength = (uint32)Count;
        SubExtInfo[Used++].extLocation = Flags == EXTENT_NOT_RECORDED_NOT_ALLOCATED ?
            LBA_NOT_ALLOCATED : Lba | (Flags == EXTENT_NOT_RECORDED_ALLOCATED ? 0x80000000UL : 0);
        NextOffset += Count;
        Length -= Count;
        if (!Length || Used == Capacity)
            break;
        Extent += Index + 1;
        Lba = UDFNextExtentToLba(Vcb, Extent, &Available, &Flags, &Index);
    }
    *_SubExtInfo = SubExtInfo;
    *_SubExtInfoSz = Used;
    *_NextOffset = NextOffset;
    return STATUS_SUCCESS;

failed:
    MyFreePool__(SubExtInfo);
    return STATUS_FILE_CORRUPT_ERROR;
} // end UDFReadExtentLocation()

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4035) // re-enable below
#endif

uint32
UDFGetZeroLength(IN int8 *Buffer, IN uint32 Length)
{
    uint32 i;
    Length /= sizeof(uint32);
    for (i = 0; i < Length; i++)
    {
        if (((uint32 *)Buffer)[i])
            break;
    }
    return Length * sizeof(uint32);
}

#ifdef _MSC_VER
#pragma warning(pop) // re-enable warning #4035
#endif

/* A short successful lower write is not a successful complete run. */
static NTSTATUS
UDFWriteExtentRun(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN int64 Offset,
                  IN SIZE_T Length, IN BOOLEAN Direct, IN int8 *Buffer,
                  OUT PSIZE_T Written)
{
    NTSTATUS Status;
    *Written = 0;
    Status = UDFWriteData(IrpContext, Vcb, TRUE, Offset, Length, Direct, Buffer, Written);
    if (Status == STATUS_PENDING || *Written > Length)
    {
        *Written = 0;
        return STATUS_IO_DEVICE_ERROR;
    }
    if (NT_SUCCESS(Status) && *Written != Length)
        Status = STATUS_IO_DEVICE_ERROR;
    return Status;
}

/* Write each bounded physical run, keeping an unrecorded run logically
 * zero until its data and any required sector padding have succeeded. */
NTSTATUS
UDFWriteExtent(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb,
               IN PEXTENT_INFO ExtInfo, IN int64 Offset, IN SIZE_T Length,
               IN BOOLEAN Direct, IN int8 *Buffer, OUT PSIZE_T WrittenBytes)
{
    uint32 Lba, SectorOff, Flags, SectorSize = Vcb->SectorSize;
    SIZE_T Available, Count, Written;
    int64 DiskOffset;
    NTSTATUS Status;

    if (!UDFExtentIoRangeValid(Vcb, ExtInfo, Offset, Length) ||
        (Length && !Buffer) || !WrittenBytes || Length > (SIZE_T)-1 - *WrittenBytes)
        return STATUS_INVALID_PARAMETER;
    Offset += ExtInfo->Offset;
    while (Length)
    {
        if (!(ExtInfo->Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK))
            return STATUS_END_OF_FILE;
        UDFCheckSpaceAllocation(Vcb, 0, ExtInfo->Mapping, AS_USED);
        Lba = UDFExtentOffsetToLba(Vcb, ExtInfo->Mapping, Offset,
                                    &SectorOff, &Available, &Flags, NULL);
        if (Lba == LBA_OUT_OF_EXTENT)
            return STATUS_END_OF_FILE;
        if (!Available || SectorOff >= SectorSize || Available > UDF_EXTENT_LENGTH_MASK)
            return STATUS_FILE_CORRUPT_ERROR;
        Count = min(Available, Length);
        if (Flags == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        {
            Status = UDFMarkNotAllocatedAsAllocated(IrpContext, Vcb, Offset, Count, ExtInfo);
            if (!NT_SUCCESS(Status))
                return Status;
            if (!ExtInfo->Mapping || !(ExtInfo->Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK))
                return STATUS_FILE_CORRUPT_ERROR;
            Lba = UDFExtentOffsetToLba(Vcb, ExtInfo->Mapping, Offset,
                                        &SectorOff, &Available, &Flags, NULL);
            if (Lba == LBA_OUT_OF_EXTENT || !Available || Available > UDF_EXTENT_LENGTH_MASK ||
                SectorOff >= SectorSize || Flags == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                return STATUS_FILE_CORRUPT_ERROR;
            Count = min(Count, Available);
        }
        if (Flags != EXTENT_RECORDED_ALLOCATED && Flags != EXTENT_NOT_RECORDED_ALLOCATED)
            return STATUS_FILE_CORRUPT_ERROR;
        if ((uint64)Lba + ((SectorOff + (uint64)Count - 1) >> Vcb->SectorShift) >= LBA_OUT_OF_EXTENT)
            return STATUS_FILE_CORRUPT_ERROR;
        DiskOffset = ((int64)Lba << Vcb->SectorShift) + SectorOff;
        if (Count > (uint64)(MAXLONGLONG - DiskOffset))
            return STATUS_FILE_CORRUPT_ERROR;
        if (Flags == EXTENT_NOT_RECORDED_ALLOCATED)
        {
            int8 *SectorBuffer = NULL;
            SIZE_T End = SectorOff + Count;
            if (!Vcb->CDR_Mode && End <= SectorSize && (SectorOff || End < SectorSize))
                SectorBuffer = (int8 *)MyAllocatePool__(NonPagedPool, SectorSize);
            if (SectorBuffer)
            {
                _SEH2_TRY
                {
                    RtlZeroMemory(SectorBuffer, SectorSize);
                    RtlCopyMemory(SectorBuffer + SectorOff, Buffer, Count);
                    Status = UDFWriteExtentRun(IrpContext, Vcb, DiskOffset - SectorOff,
                                               SectorSize, Direct, SectorBuffer, &Written);
                }
                _SEH2_FINALLY
                {
                    MyFreePool__(SectorBuffer);
                }
                _SEH2_END;
                if (!NT_SUCCESS(Status))
                    return Status;
            }
            else
            {
                if ((!Vcb->CDR_Mode && (SectorOff || End < SectorSize)) ||
                    (End > SectorSize && (End & (SectorSize - 1))))
                {
                    if (!Vcb->ZBuffer)
                        return STATUS_INVALID_PARAMETER;
                }
                if (!Vcb->CDR_Mode && (SectorOff || End < SectorSize))
                {
                    Status = UDFWriteExtentRun(IrpContext, Vcb, DiskOffset - SectorOff,
                                               SectorSize, Direct, Vcb->ZBuffer, &Written);
                    if (!NT_SUCCESS(Status))
                        return Status;
                }
                if (End > SectorSize && (End & (SectorSize - 1)))
                {
                    Status = UDFWriteExtentRun(IrpContext, Vcb,
                                 (DiskOffset + Count) & ~((int64)SectorSize - 1),
                                 SectorSize, Direct, Vcb->ZBuffer, &Written);
                    if (!NT_SUCCESS(Status))
                        return Status;
                }
                Status = UDFWriteExtentRun(IrpContext, Vcb, DiskOffset, Count, Direct, Buffer, &Written);
                if (!NT_SUCCESS(Status))
                    return Status;
            }
            Status = UDFMarkAllocatedAsRecorded(Vcb, Offset, Count, ExtInfo);
            if (!NT_SUCCESS(Status))
                return Status;
            Written = Count;
        }
        else
        {
            Status = UDFWriteExtentRun(IrpContext, Vcb, DiskOffset, Count, Direct, Buffer, &Written);
            if (Written <= Count)
                *WrittenBytes += Written;
            if (!NT_SUCCESS(Status))
                return Status;
            Written = 0; // already counted
        }
        *WrittenBytes += Written;
        Buffer += Count;
        Offset += Count;
        Length -= Count;
    }
    return STATUS_SUCCESS;
} // end UDFWriteExtent()

/* Zero a bounded range. Whole sectors can be made unrecorded; partial
 * recorded sectors must be physically zeroed to preserve adjacent bytes. */
NTSTATUS
UDFZeroExtent(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb,
              IN PEXTENT_INFO ExtInfo, IN int64 Offset, IN SIZE_T Length,
              IN BOOLEAN Deallocate, IN BOOLEAN Direct, OUT PSIZE_T WrittenBytes)
{
    uint32 Lba, SectorOff, Flags, SectorSize = Vcb->SectorSize;
    SIZE_T Available, Count, Written;
    NTSTATUS Status;

    if (!UDFExtentIoRangeValid(Vcb, ExtInfo, Offset, Length) || !WrittenBytes ||
        Length > (SIZE_T)-1 - *WrittenBytes)
        return STATUS_INVALID_PARAMETER;
    Offset += ExtInfo->Offset;
    while (Length)
    {
        if (!(ExtInfo->Mapping[0].extLength & UDF_EXTENT_LENGTH_MASK))
            return STATUS_END_OF_FILE;
        Lba = UDFExtentOffsetToLba(Vcb, ExtInfo->Mapping, Offset,
                                    &SectorOff, &Available, &Flags, NULL);
        if (Lba == LBA_OUT_OF_EXTENT)
            return STATUS_END_OF_FILE;
        if (!Available || Available > UDF_EXTENT_LENGTH_MASK || SectorOff >= SectorSize ||
            Flags == EXTENT_NEXT_EXTENT_ALLOCDESC)
            return STATUS_FILE_CORRUPT_ERROR;
        Count = min(Available, Length);
        if (Flags != EXTENT_NOT_RECORDED_NOT_ALLOCATED &&
            (uint64)Lba + ((SectorOff + (uint64)Count - 1) >> Vcb->SectorShift) >= LBA_OUT_OF_EXTENT)
            return STATUS_FILE_CORRUPT_ERROR;
        if (Flags == EXTENT_NOT_RECORDED_NOT_ALLOCATED ||
            (Flags == EXTENT_NOT_RECORDED_ALLOCATED && !Deallocate))
            Written = Count;
        else if (SectorOff || Count < SectorSize)
        {
            Count = min(Count, (SIZE_T)(SectorSize - SectorOff));
            if (Flags == EXTENT_RECORDED_ALLOCATED)
            {
                if (!Vcb->ZBuffer)
                    return STATUS_INVALID_PARAMETER;
                Status = UDFWriteExtentRun(IrpContext, Vcb,
                              ((int64)Lba << Vcb->SectorShift) + SectorOff,
                              Count, Direct, Vcb->ZBuffer, &Written);
                if (Written <= Count)
                    *WrittenBytes += Written;
                if (!NT_SUCCESS(Status))
                    return Status;
                Written = 0;
            }
            else
                Written = Count;
        }
        else
        {
            Count = ALIGN_DOWN_BY(Count, SectorSize);
            Status = UDFMarkAllocatedAsNotXXX(Vcb, Offset, Count, ExtInfo, Deallocate);
            if (!NT_SUCCESS(Status))
                return Status;
            Written = Count;
        }
        *WrittenBytes += Written;
        Offset += Count;
        Length -= Count;
    }
    return STATUS_SUCCESS;
} // end UDFZeroExtent()
