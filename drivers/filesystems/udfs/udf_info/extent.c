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
uint32
UDFExtentOffsetToLba(IN PVCB Vcb,
                     IN PEXTENT_MAP Extent, // Extent array
                     IN int64 Offset,       // offset in extent
                     OUT uint32 *SectorOffset,
                     OUT PSIZE_T AvailLength, // available data in this block
                     OUT uint32 *Flags,
                     OUT uint32 *Index)
{
    uint32 j = 0, l, d, BSh = Vcb->SectorShift;
    uint32 Offs;
    uint32 i = 0, BOffset; // block nums

    BOffset = (uint32)(Offset >> BSh);
    // scan extent table for suitable range (frag)
    ExtPrint(("ExtLen %x\n", Extent->extLength));
    while (i + (d = (l = (Extent->extLength & UDF_EXTENT_LENGTH_MASK)) >> BSh) <= BOffset)
    {

        if (!l)
        {
            if (Index)
                (*Index) = j - 1;
            if (Flags)
            {
                Extent--;
                (*Flags) = (Extent->extLength >> 30);
            }
            return LBA_OUT_OF_EXTENT;
        }
        if (!d)
            break;
        i += d; //frag offset
        j++;    // frag index
        Extent++;
    }
    BOffset -= i;
    Offs = (*((uint32 *)&Offset)) - (i << BSh); // offset in frag

    if (SectorOffset)
        (*SectorOffset) = Offs & (Vcb->SectorSize - 1); // offset in 1st Lba
    if (AvailLength)
        (*AvailLength) = l - Offs; // bytes to EO frag
    if (Flags)
        (*Flags) = (Extent->extLength >> 30);
    if (Index)
        (*Index) = j;

    ASSERT(((Extent->extLength >> 30) == EXTENT_NOT_RECORDED_NOT_ALLOCATED) || Extent->extLocation);

    return Extent->extLocation + BOffset; // 1st Lba
} // end UDFExtentOffsetToLba()

uint32
UDFNextExtentToLba(IN PVCB Vcb,
                   IN PEXTENT_MAP Extent,   // Extent array
                   OUT PSIZE_T AvailLength, // available data in this block
                   OUT uint32 *Flags,
                   OUT uint32 *Index)
{
    //    uint32 Lba;

    uint32 l;
    //    uint32 d;

    // scan extent table for suitable range (frag)
    //    d = (l = (Extent->extLength & UDF_EXTENT_LENGTH_MASK));
    l = (Extent->extLength & UDF_EXTENT_LENGTH_MASK);

    if (!l)
    {
        (*Index) = -1;
        Extent--;
        (*Flags) = (Extent->extLength >> 30);
        return LBA_OUT_OF_EXTENT;
    }

    (*Index) = 0;
    (*AvailLength) = l; // bytes to EO frag
    (*Flags) = (Extent->extLength >> 30);

    ASSERT(((*Flags) == EXTENT_NOT_RECORDED_NOT_ALLOCATED) || Extent->extLocation);

    return Extent->extLocation; // 1st Lba
} // end UDFNextExtentToLba()

/*
    This routine locates frag containing specified Lba in extent
 */
ULONG
UDFLocateLbaInExtent(IN PVCB Vcb,
                     IN PEXTENT_MAP Extent, // Extent array
                     IN lba_t lba)
{
    uint32 l, BSh = Vcb->SectorShift;
    uint32 i = 0;

    while ((l = ((Extent->extLength & UDF_EXTENT_LENGTH_MASK) >> BSh)))
    {

        if (Extent->extLocation >= lba && Extent->extLocation + l < lba)
        {
            return i;
        }
        i++; //frag offset
        Extent++;
    }
    return LBA_OUT_OF_EXTENT; // index of item in extent, containing out Lba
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

/*
    This routine merges 2 sequencial file mappings
 */
PEXTENT_MAP
__fastcall UDFMergeMappings(IN PEXTENT_MAP Extent, IN PEXTENT_MAP Extent2)
{
    PEXTENT_MAP NewExt;
    uint32 len, len2;

    len = UDFGetMappingLength(Extent);
    len2 = UDFGetMappingLength(Extent2);
    ASSERT(len2 && len);
    if (!len2)
    {
        return Extent;
    }
    if (MyReallocPool__((int8 *)Extent, len, (int8 **)(&NewExt), len + len2 - sizeof(EXTENT_MAP)))
    {
        RtlCopyMemory(((int8 *)NewExt) + len - sizeof(EXTENT_MAP), (int8 *)Extent2, len2);
    }
    else
    {
        ExtPrint(("UDFMergeMappings failed\n"));
        BrutePoint();
    }
    return NewExt;
} // end UDFMergeMappings()

PSHORT_AD
GetNextAllocDesc(IN PSHORT_AD AllocDesc, IN uint32 AllocDescsCount, IN uint32 ExtentIndex)
{
    if (ExtentIndex < AllocDescsCount)
    {
        return &AllocDesc[ExtentIndex];
    }

    return NULL;
}

/*
    This routine builds file mapping according to ShortAllocDesc (SHORT_AD)
    array
 */
PEXTENT_MAP
UDFShortAllocDescToMapping(IN PIRP_CONTEXT IrpContext,
                           IN PVCB Vcb,
                           IN uint32 PartNum,
                           IN PSHORT_AD AllocDescs,
                           IN uint32 AllocDescsLength,
                           IN uint32 SubCallCount,
                           OUT PEXTENT_INFO AllocLoc)
{
    PEXTENT_MAP AllocMap;
    EXTENT_AD AllocExt;
    PALLOC_EXT_DESC NextAllocDesc = NULL;
    lb_addr locAddr;
    EXTENT_INFO NextAllocLoc;
    BOOLEAN w2k_compat = FALSE;

    ExtPrint(("UDFShortAllocDescToMapping: len=%x\n", AllocDescsLength));

    if (SubCallCount > ALLOC_DESC_MAX_RECURSE)
        return NULL;

    locAddr.partitionReferenceNum = (uint16)PartNum;

    NextAllocLoc.Offset = 0;

    uint32 AllocDescsCount = AllocDescsLength / sizeof(SHORT_AD);
    uint32 AllocDescsIndex = 0;
    PSHORT_AD AllocDesc = NULL;
    uint32 ExtentLength = (AllocDescsCount + 1) * sizeof(SHORT_AD);

    PEXTENT_MAP Extent =
        (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, ExtentLength, MEM_EXTMAP_TAG);
    if (!Extent)
    {
        return NULL;
    }

    // set terminator
    Extent[AllocDescsLength / sizeof(SHORT_AD)].extLength = 0;
    Extent[AllocDescsLength / sizeof(SHORT_AD)].extLocation = 0;

    PEXTENT_MAP ExtentNext = Extent;

    while ((AllocDesc = GetNextAllocDesc(AllocDescs, AllocDescsCount, AllocDescsIndex)))
    {

        uint32 type = AllocDesc->extLength >> 30;
        uint32 len = AllocDesc->extLength & UDF_EXTENT_LENGTH_MASK;
        ExtPrint(("ShExt: type %x, loc %x, len %x\n", type, AllocDesc->extPosition, len));

        if (type == EXTENT_NEXT_EXTENT_ALLOCDESC)
        {

            // record information about this frag
            locAddr.logicalBlockNum = AllocDesc->extPosition;
            AllocExt.extLength = ALIGN_UP_BY(len, Vcb->SectorSize);
            AllocExt.extLocation = UDFPartLbaToPhys(Vcb, &locAddr);
            ExtentNext[AllocDescsIndex].extLength = 0;
            ExtentNext[AllocDescsIndex].extLocation = 0;

            if (ExtentNext && ExtentNext != Extent)
            {
                UDFCheckSpaceAllocation(Vcb, 0, ExtentNext, AS_USED); // check if used
                // and merge this 2 mappings into 1
                Extent = UDFMergeMappings(Extent, ExtentNext);

                MyFreePool__(ExtentNext);
                ExtentNext = NULL;
                MyFreePool__(NextAllocDesc);
                NextAllocDesc = NULL;
            }

            // read next frag of allocation descriptors if encountered
            if (len < sizeof(ALLOC_EXT_DESC))
            {
                ASSERT(ExtentNext == Extent || ExtentNext == NULL);
                MyFreePool__(Extent);
                return NULL;
            }

            NextAllocDesc =
                (PALLOC_EXT_DESC)MyAllocatePoolTag__(NonPagedPool, len, MEM_ALLOCDESC_TAG);
            if (!NextAllocDesc)
            {
                ASSERT(ExtentNext == Extent || ExtentNext == NULL);
                MyFreePool__(Extent);
                return NULL;
            }

            if (AllocExt.extLocation == LBA_OUT_OF_EXTENT)
            {
                UDFPrint(("bad address\n"));
                MyFreePool__(NextAllocDesc);
                ASSERT(ExtentNext == Extent || ExtentNext == NULL);
                MyFreePool__(Extent);
                return NULL;
            }
            NextAllocLoc.Mapping = AllocMap = UDFExtentToMapping(&AllocExt);
            NextAllocLoc.Length = len;
            if (!AllocMap)
            {
                MyFreePool__(NextAllocDesc);
                ASSERT(ExtentNext == Extent || ExtentNext == NULL);
                MyFreePool__(Extent);
                return NULL;
            }
            AllocLoc->Mapping = UDFMergeMappings(AllocLoc->Mapping, AllocMap);
            if (!AllocLoc->Mapping ||
                // read this frag
                !NT_SUCCESS(UDFReadExtent(IrpContext,
                                          Vcb,
                                          &NextAllocLoc,
                                          0,
                                          len,
                                          FALSE,
                                          (int8 *)NextAllocDesc)))
            {
                MyFreePool__(AllocMap);
                MyFreePool__(NextAllocDesc);
                ASSERT(ExtentNext == Extent || ExtentNext == NULL);
                MyFreePool__(Extent);
                return NULL;
            }
            MyFreePool__(AllocMap);
            // check integrity
            if ((NextAllocDesc->descTag.tagIdent != TID_ALLOC_EXTENT_DESC) ||
                (NextAllocDesc->lengthAllocDescs > (len - sizeof(ALLOC_EXT_DESC))))
            {
                UDFPrint(("Integrity check failed\n"));
                UDFPrint(
                    ("NextAllocDesc->descTag.tagIdent = %x\n", NextAllocDesc->descTag.tagIdent));
                UDFPrint(
                    ("NextAllocDesc->lengthAllocDescs = %x\n", NextAllocDesc->lengthAllocDescs));
                UDFPrint(("len = %x\n", len));
                MyFreePool__(NextAllocDesc);
                ASSERT(ExtentNext == Extent || ExtentNext == NULL);
                MyFreePool__(Extent);
                return NULL;
            }

            // Setting pointers to the beginning of the next descriptor
            AllocDescs = (PSHORT_AD)(NextAllocDesc + 1);
            AllocDescsCount = NextAllocDesc->lengthAllocDescs / sizeof(SHORT_AD);
            AllocDescsIndex = 0;

            uint32 ExtentNextLength = (AllocDescsCount + 1) * sizeof(EXTENT_AD);
            ExtentNext =
                (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, ExtentNextLength, MEM_EXTMAP_TAG);
            if (!ExtentNext)
            {
                UDFPrint(("Memory alloc failed: `ExtentNext`\n"));
                MyFreePool__(NextAllocDesc);
                ASSERT(ExtentNext == Extent || ExtentNext == NULL);
                MyFreePool__(Extent);
                return NULL;
            }

            // set terminator
            ExtentNext[AllocDescsCount].extLength = 0;
            ExtentNext[AllocDescsCount].extLocation = 0;
        }
        else
        {
#ifdef UDF_CHECK_EXTENT_SIZE_ALIGNMENT
            ASSERT(!(len & (Vcb->LBlockSize - 1)));
#endif //UDF_CHECK_EXTENT_SIZE_ALIGNMENT
            if (len & (Vcb->SectorSize - 1))
            {
                w2k_compat = TRUE;
            }
            ExtentNext[AllocDescsIndex].extLength =
                (len + Vcb->SectorSize - 1) & ~(Vcb->SectorSize - 1);
            locAddr.logicalBlockNum = AllocDesc->extPosition;
            // Note: for compatibility Adaptec DirectCD we check 'len' here
            //       That strange implementation records bogus extLocation in terminal entries
            if (type != EXTENT_NOT_RECORDED_NOT_ALLOCATED && len)
            {
                ExtentNext[AllocDescsIndex].extLocation = UDFPartLbaToPhys(Vcb, &locAddr);
                if (ExtentNext[AllocDescsIndex].extLocation == LBA_OUT_OF_EXTENT)
                {
                    UDFPrint(("bad address (2)\n"));
                    if (ExtentNext != Extent)
                    {
                        MyFreePool__(ExtentNext);
                        MyFreePool__(NextAllocDesc);
                    }
                    MyFreePool__(Extent);
                    return NULL;
                }
            }
            else
            {
                ExtentNext[AllocDescsIndex].extLocation = 0;
            }
            if (!len)
            {
                // some UDF implementations set strange AllocDesc sequence length,
                // but terminates it with zeros in proper place, so handle
                // this case
                ASSERT(AllocDescsIndex >= (AllocDescsCount - 1));
                ASSERT(!ExtentNext[AllocDescsIndex].extLength);
                break;
            }
            ExtentNext[AllocDescsIndex].extLength |= (type << 30);
            ++AllocDescsIndex;
        }
    }

    if (ExtentNext && ExtentNext != Extent)
    {
        UDFCheckSpaceAllocation(Vcb, 0, ExtentNext, AS_USED); // check if used
        // and merge this 2 mappings into 1
        Extent = UDFMergeMappings(Extent, ExtentNext);

        MyFreePool__(ExtentNext);
        MyFreePool__(NextAllocDesc);
    }

    if (/*!SubCallCount &&*/ w2k_compat)
    {
        ExtPrint(("w2k-compat\n"));
    }

    return Extent;
} // end UDFShortAllocDescToMapping()

PEXTENT_MAP
UDFSplitMetadataMapping(IN PVCB Vcb, IN PEXTENT_MAP Extent)
{
    SIZE_T avail;
    BOOLEAN Split = FALSE;
    PEXTENT_MAP NewExtent, Src, Dst;
    uint32 n = 0, type, len, lbn, piece, BSh = Vcb->SectorShift;

    for (Src = Extent; Src->extLength; Src++)
    {

        type = Src->extLength >> 30;

        len = Src->extLength & UDF_EXTENT_LENGTH_MASK;
        n++;

        if (type == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        {
            continue;
        }

        lbn = UDFPhysLbaToMetadata(Vcb, Src->extLocation);

        if (lbn == LBA_OUT_OF_EXTENT)
        {
            continue;
        }

        while ((UDFMetadataLbaToPhys(Vcb, lbn, &avail) != LBA_OUT_OF_EXTENT) && (avail < len))
        {
            Split = TRUE;
            n++;
            len -= (uint32)avail;
            lbn += (uint32)(avail >> BSh);
        }
    }

    if (!Split)
    {
        return Extent;
    }

    NewExtent =
        (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, (n + 1) * sizeof(EXTENT_AD), MEM_EXTMAP_TAG);

    if (!NewExtent)
    {
        MyFreePool__(Extent);
        return NULL;
    }

    Dst = NewExtent;

    for (Src = Extent; Src->extLength; Src++)
    {
        type = Src->extLength >> 30;

        len = Src->extLength & UDF_EXTENT_LENGTH_MASK;
        lbn = (type == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                  ? LBA_OUT_OF_EXTENT
                  : UDFPhysLbaToMetadata(Vcb, Src->extLocation);

        if (lbn == LBA_OUT_OF_EXTENT)
        {
            *Dst = *Src;
            Dst++;
            continue;
        }

        while (len)
        {
            Dst->extLocation = UDFMetadataLbaToPhys(Vcb, lbn, &avail);

            if (Dst->extLocation == LBA_OUT_OF_EXTENT)
            {
                UDFPrint(("UDFSplitMetadataMapping: Metadata File doesn't have the lbn %x\n", lbn));
                MyFreePool__(NewExtent);
                MyFreePool__(Extent);
                return NULL;
            }

            piece = (avail < len) ? (uint32)avail : len;
            Dst->extLength = piece | (type << 30);
            Dst++;

            len -= piece;
            lbn += piece >> BSh;
        }
    }

    Dst->extLength = 0;
    Dst->extLocation = 0;
    MyFreePool__(Extent);

    return NewExtent;
}

/*
    This routine builds file mapping according to LongAllocDesc (LONG_AD)
    array
 */
PEXTENT_MAP
UDFLongAllocDescToMapping(IN PIRP_CONTEXT IrpContext,
                          IN PVCB Vcb,
                          IN PLONG_AD AllocDesc,
                          IN uint32 AllocDescLength,
                          IN uint32 SubCallCount,
                          OUT PEXTENT_INFO AllocLoc // .Mapping must be initialized (non-Zero)
)
{
    uint32 i, lim, l, len, type, Depth = SubCallCount;
    uint32 ResultBytes, ExtentBytes;
    PEXTENT_MAP Extent = NULL, Result = NULL, Combined, AllocMap, Seen;
    EXTENT_AD AllocExt;
    PALLOC_EXT_DESC CurrentAllocDesc = NULL, NextAllocDesc = NULL;
    EXTENT_INFO NextAllocLoc;
    BOOLEAN ContinueChain;

    /* AED chains may be much longer than a kernel stack permits recursion. */
    for (;;)
    {
        if (Depth > ALLOC_DESC_MAX_RECURSE)
            goto fail;

        ExtPrint(("UDFLongAllocDescToMapping: len=%x, depth=%x\n", AllocDescLength, Depth));
        lim = AllocDescLength / sizeof(LONG_AD);
        if (lim >= (0xffffffffU / sizeof(EXTENT_AD)))
            goto fail;
        l = (lim + 1) * sizeof(EXTENT_AD);
        Extent = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, l, MEM_EXTMAP_TAG);
        if (!Extent)
            goto fail;

        ContinueChain = FALSE;
        NextAllocDesc = NULL;
        NextAllocLoc.Offset = 0;

        for (i = 0; i < lim; i++)
        {
            type = AllocDesc[i].extLength >> 30;
            len = AllocDesc[i].extLength & UDF_EXTENT_LENGTH_MASK;
            ExtPrint(("LnExt: type %x, loc %x (%x:%x), len %x\n",
                      type,
                      UDFPartLbaToPhys(Vcb, &(AllocDesc[i].extLocation)),
                      AllocDesc[i].extLocation.partitionReferenceNum,
                      AllocDesc[i].extLocation.logicalBlockNum,
                      len));

            if (type == EXTENT_NEXT_EXTENT_ALLOCDESC)
            {
                if (len < sizeof(ALLOC_EXT_DESC))
                    goto fail;

                AllocExt.extLength = ALIGN_UP_BY(len, Vcb->SectorSize);
                AllocExt.extLocation = UDFPartLbaToPhys(Vcb, &(AllocDesc[i].extLocation));
                if (AllocExt.extLocation == LBA_OUT_OF_EXTENT)
                {
                    UDFPrint(("bad address\n"));
                    goto fail;
                }

                /* A repeated AED sector is a cycle, not another valid fragment. */
                for (Seen = AllocLoc->Mapping; Seen && Seen->extLength; Seen++)
                {
                    if (Seen->extLocation == AllocExt.extLocation)
                    {
                        UDFPrint(("cyclic allocation descriptor chain\n"));
                        goto fail;
                    }
                }

                NextAllocDesc =
                    (PALLOC_EXT_DESC)MyAllocatePoolTag__(NonPagedPool, len, MEM_ALLOCDESC_TAG);
                if (!NextAllocDesc)
                    goto fail;

                NextAllocLoc.Mapping = AllocMap = UDFExtentToMapping(&AllocExt);
                NextAllocLoc.Length = len;
                if (!AllocMap)
                    goto fail;
                AllocLoc->Mapping = UDFMergeMappings(AllocLoc->Mapping, AllocMap);
                if (!AllocLoc->Mapping || !NT_SUCCESS(UDFReadExtent(IrpContext,
                                                                    Vcb,
                                                                    &NextAllocLoc,
                                                                    0,
                                                                    len,
                                                                    FALSE,
                                                                    (int8 *)NextAllocDesc)))
                {
                    MyFreePool__(AllocMap);
                    goto fail;
                }
                MyFreePool__(AllocMap);

                if (NextAllocDesc->descTag.tagIdent != TID_ALLOC_EXTENT_DESC ||
                    NextAllocDesc->lengthAllocDescs > len - sizeof(ALLOC_EXT_DESC))
                {
                    UDFPrint(("Invalid allocation extent descriptor\n"));
                    goto fail;
                }
                ContinueChain = TRUE;
                break;
            }

#ifdef UDF_CHECK_EXTENT_SIZE_ALIGNMENT
            ASSERT(!(len & (Vcb->SectorSize - 1)));
#endif
            Extent[i].extLength = (len + Vcb->SectorSize - 1) & ~(Vcb->SectorSize - 1);
            /* A terminal zero-length entry may have a bogus location. */
            if (type != EXTENT_NOT_RECORDED_NOT_ALLOCATED && len)
            {
                Extent[i].extLocation = UDFPartLbaToPhys(Vcb, &(AllocDesc[i].extLocation));
                if (Extent[i].extLocation == LBA_OUT_OF_EXTENT)
                {
                    UDFPrint(("bad address (2)\n"));
                    goto fail;
                }
            }
            else
            {
                Extent[i].extLocation = 0;
            }
            if (!len)
                break;
            Extent[i].extLength |= type << 30;
        }
        Extent[i].extLength = 0;
        Extent[i].extLocation = 0;

        if (!Result)
        {
            Result = Extent;
            Extent = NULL;
        }
        else
        {
            /* Concatenate complete fragments without retaining stack frames. */
            ResultBytes = UDFGetMappingLength(Result);
            ExtentBytes = UDFGetMappingLength(Extent);
            if (ExtentBytes > 0xffffffffU - ResultBytes + sizeof(EXTENT_AD))
                goto fail;
            Combined =
                (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                                 ResultBytes + ExtentBytes - sizeof(EXTENT_AD),
                                                 MEM_EXTMAP_TAG);
            if (!Combined)
                goto fail;
            RtlCopyMemory(Combined, Result, ResultBytes - sizeof(EXTENT_AD));
            RtlCopyMemory((int8 *)Combined + ResultBytes - sizeof(EXTENT_AD), Extent, ExtentBytes);
            MyFreePool__(Result);
            MyFreePool__(Extent);
            Result = Combined;
            Extent = NULL;
        }

        if (!ContinueChain)
        {
            if (CurrentAllocDesc)
                MyFreePool__(CurrentAllocDesc);
            return Result;
        }

        if (CurrentAllocDesc)
            MyFreePool__(CurrentAllocDesc);
        CurrentAllocDesc = NextAllocDesc;
        NextAllocDesc = NULL;
        AllocDesc = (PLONG_AD)(CurrentAllocDesc + 1);
        AllocDescLength = CurrentAllocDesc->lengthAllocDescs;
        Depth++;
    }

fail:
    if (NextAllocDesc)
        MyFreePool__(NextAllocDesc);
    if (CurrentAllocDesc)
        MyFreePool__(CurrentAllocDesc);
    if (Extent)
        MyFreePool__(Extent);
    if (Result)
        MyFreePool__(Result);
    return NULL;
} // end UDFLongAllocDescToMapping()

/*
    This routine builds file mapping according to ExtendedAllocDesc (EXT_AD)
    array
 */
PEXTENT_MAP
UDFExtAllocDescToMapping(IN PIRP_CONTEXT IrpContext,
                         IN PVCB Vcb,
                         IN PEXT_AD AllocDesc,
                         IN uint32 AllocDescLength,
                         IN uint32 SubCallCount,
                         OUT PEXTENT_INFO AllocLoc // .Mapping must be intialized (non-Zero)
)
{
    uint32 i, lim, l, len, type;
    //    uint32 BSh;
    PEXTENT_MAP Extent, Extent2, AllocMap;
    EXTENT_AD AllocExt;
    PALLOC_EXT_DESC NextAllocDesc;
    EXTENT_INFO NextAllocLoc;

    ExtPrint(("UDFExtAllocDescToMapping: len=%x\n", AllocDescLength));

    if (SubCallCount > ALLOC_DESC_MAX_RECURSE)
        return NULL;

    //    BSh = Vcb->BlockSizeBits;
    l = ((lim = (AllocDescLength / sizeof(EXT_AD))) + 1) * sizeof(EXTENT_AD);
    Extent = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, l, MEM_EXTMAP_TAG);
    if (!Extent)
        return NULL;

    NextAllocLoc.Offset = 0;

    for (i = 0; i < lim; i++)
    {
        type = AllocDesc[i].extLength >> 30;
        len = AllocDesc[i].extLength & UDF_EXTENT_LENGTH_MASK;
        ExtPrint(("ExExt: type %x, loc %x, len %x\n",
                  type,
                  UDFPartLbaToPhys(Vcb, &(AllocDesc[i].extLocation)),
                  len));
        if (type == EXTENT_NEXT_EXTENT_ALLOCDESC)
        {
            // read next frag of allocation descriptors if encountered
            if (len < sizeof(ALLOC_EXT_DESC))
            {
                MyFreePool__(Extent);
                return NULL;
            }
            NextAllocDesc =
                (PALLOC_EXT_DESC)MyAllocatePoolTag__(NonPagedPool, len, MEM_ALLOCDESC_TAG);
            if (!NextAllocDesc)
            {
                MyFreePool__(Extent);
                return NULL;
            }
            // record information about this frag
            AllocExt.extLength = ALIGN_UP_BY(len, Vcb->SectorSize);
            AllocExt.extLocation = UDFPartLbaToPhys(Vcb, &(AllocDesc[i].extLocation));
            if (AllocExt.extLocation == LBA_OUT_OF_EXTENT)
            {
                UDFPrint(("bad address\n"));
                MyFreePool__(NextAllocDesc);
                MyFreePool__(Extent);
                return NULL;
            }
            NextAllocLoc.Mapping = AllocMap = UDFExtentToMapping(&AllocExt);
            NextAllocLoc.Length = len;
            if (!AllocMap)
            {
                MyFreePool__(NextAllocDesc);
                MyFreePool__(Extent);
                return NULL;
            }
            AllocLoc->Mapping = UDFMergeMappings(AllocLoc->Mapping, AllocMap);
            if (!AllocLoc->Mapping ||
                // read this frag
                !NT_SUCCESS(UDFReadExtent(IrpContext,
                                          Vcb,
                                          &NextAllocLoc,
                                          0,
                                          len,
                                          FALSE,
                                          (int8 *)NextAllocDesc)))
            {
                MyFreePool__(AllocMap);
                MyFreePool__(NextAllocDesc);
                MyFreePool__(Extent);
                return NULL;
            }
            MyFreePool__(AllocMap);
            // check integrity
            if ((NextAllocDesc->descTag.tagIdent != TID_ALLOC_EXTENT_DESC) ||
                (NextAllocDesc->lengthAllocDescs > (len - sizeof(ALLOC_EXT_DESC))))
            {
                UDFPrint(("Integrity check failed\n"));
                MyFreePool__(NextAllocDesc);
                MyFreePool__(Extent);
                return NULL;
            }
            // perform recursive call to obtain mapping
            Extent2 = UDFExtAllocDescToMapping(IrpContext,
                                               Vcb,
                                               (PEXT_AD)(NextAllocDesc + 1),
                                               NextAllocDesc->lengthAllocDescs,
                                               SubCallCount + 1,
                                               AllocLoc);
            if (!Extent2)
            {
                MyFreePool__(NextAllocDesc);
                MyFreePool__(Extent);
                return NULL;
            }
            // and merge this 2 mappings into 1
            Extent[i].extLength = 0;
            Extent[i].extLocation = 0;
            Extent = UDFMergeMappings(Extent, Extent2);
            MyFreePool__(Extent2);
            return Extent;
        }
        /*        if ((AllocDesc[i].extLength & UDF_EXTENT_LENGTH_MASK) > // Uncomment!!!
           (AllocDesc[i].recordedLength & UDF_EXTENT_LENGTH_MASK)) {
            Extent[i].extLength = AllocDesc[i].recordedLength;
            Extent[i].extLocation = UDFPartLbaToPhys(Vcb,&(AllocDesc[i].extLocation));
        }*/
        Extent[i].extLength = len;
#ifdef UDF_CHECK_EXTENT_SIZE_ALIGNMENT
        ASSERT(!(len & (Vcb->LBlockSize - 1)));
#endif //UDF_CHECK_EXTENT_SIZE_ALIGNMENT                                                           \
    // Note: for compatibility Adaptec DirectCD we check 'len' here                                \
    //       That strange implementation records bogus extLocation in terminal entries
        if (type != EXTENT_NOT_RECORDED_NOT_ALLOCATED && len)
        {
            Extent[i].extLocation = UDFPartLbaToPhys(Vcb, &(AllocDesc[i].extLocation));
            if (Extent[i].extLocation == LBA_OUT_OF_EXTENT)
            {
                UDFPrint(("bad address (2)\n"));
                MyFreePool__(Extent);
                return NULL;
            }
        }
        else
        {
            Extent[i].extLocation = 0;
        }
        if (!len)
        {
            // some UDF implementations set strange AllocDesc sequence length,
            // but terminates it with zeros in proper place, so handle
            // this case
            Extent[i].extLocation = 0;
            return Extent;
        }
        Extent[i].extLength |= (type << 30);
    }
    // set terminator
    Extent[i].extLength = 0;
    Extent[i].extLocation = 0;

    return Extent;
} // end UDFExtAllocDescToMapping()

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
    PEXTENT_AD Extent;
    uint16 AllocMode;
    int8 *AllocDescs;
    uint32 len;
    //    EntityID* eID;  // for compatibility with Adaptec DirectCD

    Extent = NULL;
    (*Offset) = 0;

    if (XEntry->tagIdent == TID_FILE_ENTRY)
    {
        //        UDFPrint(("Standard FileEntry\n"));
        PFILE_ENTRY FileEntry = (PFILE_ENTRY)XEntry;
        ExtPrint(("Standard FileEntry\n"));

        AllocDescs = (int8 *)(((int8 *)(FileEntry + 1)) + (FileEntry->lengthExtendedAttr));
        len = FileEntry->lengthAllocDescs;
        AllocLoc->Offset = sizeof(FILE_ENTRY) + FileEntry->lengthExtendedAttr;
        //        eID = &(FileEntry->impIdent);

        AllocMode = FileEntry->icbTag.flags & ICB_FLAG_ALLOC_MASK;
    }
    else if (XEntry->tagIdent == TID_EXTENDED_FILE_ENTRY)
    {
        //        UDFPrint(("Extended FileEntry\n"));
        ExtPrint(("Extended FileEntry\n"));
        PEXTENDED_FILE_ENTRY ExFileEntry = (PEXTENDED_FILE_ENTRY)XEntry;

        AllocDescs = (((int8 *)(ExFileEntry + 1)) + (ExFileEntry->lengthExtendedAttr));
        len = ExFileEntry->lengthAllocDescs;
        AllocLoc->Offset = sizeof(EXTENDED_FILE_ENTRY) + ExFileEntry->lengthExtendedAttr;
        //        eID = &(FileEntry->impIdent);

        AllocMode = ExFileEntry->icbTag.flags & ICB_FLAG_ALLOC_MASK;
    }
    else
    {
        return NULL;
    }

    AllocLoc->Length = len;

    switch (AllocMode)
    {
        case ICB_FLAG_AD_SHORT:
        {
            Extent = UDFShortAllocDescToMapping(IrpContext,
                                                Vcb,
                                                PartNum,
                                                (PSHORT_AD)AllocDescs,
                                                len,
                                                0,
                                                AllocLoc);
            break;
        }
        case ICB_FLAG_AD_LONG:
        {
            Extent =
                UDFLongAllocDescToMapping(IrpContext, Vcb, (PLONG_AD)AllocDescs, len, 0, AllocLoc);
            break;
        }
        case ICB_FLAG_AD_EXTENDED:
        {
            Extent =
                UDFExtAllocDescToMapping(IrpContext, Vcb, (PEXT_AD)AllocDescs, len, 0, AllocLoc);
            break;
        }
        default:
        { // case ICB_FLAG_AD_IN_ICB
            Extent = NULL;
            *Offset = (uintptr_t)AllocDescs - (uintptr_t)XEntry;
            AllocLoc->Offset = 0;
            AllocLoc->Length = 0;
            if (AllocLoc->Mapping)
                MyFreePool__(AllocLoc->Mapping);
            AllocLoc->Mapping = NULL;
            break;
        }
    }

    if (Extent && Vcb->MetadataFileInfo)
        Extent = UDFSplitMetadataMapping(Vcb, Extent);

    ExtPrint(("UDFReadMappingFromXEntry: mode %x, loc %x, len %x\n",
              AllocMode,
              AllocLoc->Mapping ? AllocLoc->Mapping[0].extLocation : -1,
              len));

    UDFCheckSpaceAllocation(Vcb, 0, Extent, AS_USED); // check if used

    return Extent;
} // end UDFReadMappingFromXEntry()

/*
    This routine builds data for AllocDesc sequence for specified
    extent
 */
NTSTATUS
UDFBuildShortAllocDescs(IN PIRP_CONTEXT IrpContext,
                        IN PVCB Vcb,
                        IN uint32 PartNum,
                        OUT int8 **Buff, // data for AllocLoc
                        IN uint32 InitSz,
                        IN OUT PUDF_FILE_INFO FileInfo)
{
    uint32 i, j;
    uint32 len = 0;
    PEXTENT_MAP Extent = NULL;
    PUDF_DATA_EXTENT_INFO AllocExtent = &(FileInfo->Dloc->AllocLoc);
    PSHORT_AD Alloc;
    uint32 NewLen;
    NTSTATUS status;
    uint32 ph_len = 0; // in general, this should be uint64,
                       // but we need its lower part only
#ifdef UDF_ALLOW_FRAG_AD
    uint32 ts, ac, len2;
    uint32 LBS = Vcb->SectorSize;
    uint32 LBSh = Vcb->SectorShift;
    uint32 TagLen = 0;
    tag *Tag = NULL;
    PSHORT_AD saved_Alloc;
    uint32 TagLoc;
    uint32 BufOffs;
    uint32 ExtOffs;
    uint32 saved_NewLen;
#endif //UDF_ALLOW_FRAG_AD

    ValidateFileInfo(FileInfo);
    Extent = UDFDataExtentToMapping(&FileInfo->Dloc->DataLoc);
    if (!Extent)
        return STATUS_INSUFFICIENT_RESOURCES;
    ExtPrint(("UDFBuildShortAllocDescs: FE %x\n",
              UDFFeExtentAt(&FileInfo->Dloc->FELoc, 0)->extLocation));
    // calculate length
    for (len = 0; (i = (Extent[len].extLength & UDF_EXTENT_LENGTH_MASK)); len++, ph_len += i)
    {
        ExtPrint(("bShExt: type %x, loc %x, len %x\n",
                  Extent[len].extLength >> 30,
                  Extent[len].extLocation,
                  Extent[len].extLength & UDF_EXTENT_LENGTH_MASK));
    }
    Alloc =
        (PSHORT_AD)MyAllocatePoolTag__(NonPagedPool, (len + 1) * sizeof(SHORT_AD), MEM_SHAD_TAG);
    if (!Alloc)
    {
        BrutePoint();
        MyFreePool__(Extent);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    // fill contiguous AllocDesc buffer (decribing UserData)
    for (i = 0; i < len; i++)
    {
        Alloc[i].extLength = Extent[i].extLength;
        Alloc[i].extPosition = UDFPhysLbaToPart(Vcb, PartNum, Extent[i].extLocation);
    }
    if (i)
    {
        Alloc[i - 1].extLength -=
            (ph_len - (ULONG)(FileInfo->Dloc->DataLoc.Length)) & (Vcb->SectorSize - 1);
        ExtPrint(("bShExt: cut tail -> %x\n", Alloc[i - 1].extLength & UDF_EXTENT_LENGTH_MASK));
    }
    Alloc[i].extLength = Alloc[i].extPosition = 0;
    j = len * sizeof(SHORT_AD);               // required space
    len = (InitSz & ~(sizeof(SHORT_AD) - 1)); // space available in 1st block

    // Ok. Let's init AllocLoc
    if (!UDFAllocExtentHasMapping(&FileInfo->Dloc->AllocLoc))
    {
        // allocation descriptors are located in the same sector as FileEntry
        // (at least their 1st part), just after it
        status = UDFDataExtentCloneMapping(&FileInfo->Dloc->AllocLoc,
                                           &FileInfo->Dloc->FELoc);
        if (!NT_SUCCESS(status))
        {
            BrutePoint();
            MyFreePool__(Alloc);
            MyFreePool__(Extent);
            return status;
        }
        FileInfo->Dloc->AllocLoc.Offset = FileInfo->Dloc->FileEntryLen;
        FileInfo->Dloc->AllocLoc.Length = 0;
    }

    if (j <= len)
    {
        // we needn't allocating additional blocks to store AllocDescs
        AdPrint(("in-ICB AllocDescs, j=%x\n", j));
        RtlCopyMemory(*Buff, (int8 *)Alloc, j);
        NewLen = j;
        MyFreePool__(Alloc);
    }
    else
    {
#ifndef UDF_ALLOW_FRAG_AD
        AdPrint(("  DISK_FULL\n"));
        MyFreePool__(Alloc);
        MyFreePool__(Extent);
        return STATUS_DISK_FULL;
#else  //UDF_ALLOW_FRAG_AD
        AdPrint(("multi-block AllocDescs, j=%x\n", j));
        BufOffs = 0;
        TagLoc = 0;
        // calculate the space available for SHORT_ADs in each block
        ac = (LBS - (sizeof(ALLOC_EXT_DESC) + sizeof(SHORT_AD))) & ~(sizeof(SHORT_AD) - 1);
        len2 = len;
        // tail size
        ts = InitSz - len2;
        len -= sizeof(SHORT_AD);
        // calculate actual AllocSequence length (in bytes)
        NewLen = (((j - len + ac - 1) / ac) << LBSh) + InitSz + sizeof(SHORT_AD);
        MyFreePool__(*Buff);
        (*Buff) = (int8 *)MyAllocatePoolTag__(NonPagedPool, NewLen, MEM_SHAD_TAG);
        if (!(*Buff))
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
            UDFPrint(("UDFResizeExtent() failed (%x)\n", status));
            BrutePoint();
            goto sh_alloc_err;
        }
        if (UDFAllocExtentLength(AllocExtent) < NewLen)
        {
            status = UDFResizeDataExtent(IrpContext, Vcb, PartNum, NewLen, TRUE, AllocExtent);
            if (!NT_SUCCESS(status))
            {
                UDFPrint(("UDFResizeExtent(2) failed (%x)\n", status));
                BrutePoint();
            sh_alloc_err:
                MyFreePool__(Alloc);
                MyFreePool__(Extent);
                return status;
            }
        }
        ExtOffs = AllocExtent->Offset;
        RtlZeroMemory(*Buff, NewLen);
        saved_NewLen = NewLen;
        NewLen = 0; // recorded length
        saved_Alloc = Alloc;
        // fill buffer sector by sector (adding links at the end of each one)
        while (TRUE)
        {

            // j - remained AllocDescs length (in bytes)
            // len - bytes available for AllocDescs in current block
            // ac - bytes available for AllocDescs in each block

            // leave space for terminator or pointer to next part of sequence
            if (j == len2)
            {
                // if we have only 1 SHORT_AD that we can fit in last sector
                // we shall do it instead of recording link & allocating new block
                len = len2;
            }
            ASSERT(saved_NewLen >= (BufOffs + len));
            RtlCopyMemory((*Buff) + BufOffs, (int8 *)Alloc, len);
            Alloc = (PSHORT_AD)((int8 *)Alloc + len);
            j -= len;
            BufOffs += len;
            if (j)
            {
                len = ac;
                if (j <= (len + sizeof(SHORT_AD)))
                    len = j - sizeof(SHORT_AD);
                len2 = len + sizeof(SHORT_AD);
                ((PSHORT_AD)((*Buff) + BufOffs))->extLength =
                    LBS | (((uint32)EXTENT_NEXT_EXTENT_ALLOCDESC) << 30);
                ((PSHORT_AD)((*Buff) + BufOffs))->extPosition =
                    UDFPhysLbaToPart(Vcb,
                                     PartNum,
                                     UDFDataExtentOffsetToLba(Vcb,
                                                              AllocExtent,
                                                              ExtOffs + BufOffs + sizeof(SHORT_AD) + ts,
                                                              NULL,
                                                              NULL,
                                                              NULL,
                                                              NULL));
            }
            if (Tag)
            {
                // Set up Tag for AllocDesc
                Tag->tagIdent = TID_ALLOC_EXTENT_DESC;
                UDFSetUpTag(Vcb, Tag, (uint16)TagLen, TagLoc, 0);
            }
            if (!j)
            {
                // terminate loop
                NewLen = BufOffs;
                break;
            }
            TagLoc = ((PSHORT_AD)((*Buff) + BufOffs))->extPosition;
            // reflect additional (link) block & LBlock tail (if any)
            BufOffs += ts + sizeof(SHORT_AD);
            // init AllocDesc
            ((PALLOC_EXT_DESC)((*Buff) + BufOffs))->lengthAllocDescs = len2;
            ((PALLOC_EXT_DESC)((*Buff) + BufOffs))->previousAllocExtLocation = 0;
            Tag = (tag *)((*Buff) + BufOffs);
            TagLen = sizeof(ALLOC_EXT_DESC) + ((Vcb->UdfRevision >= 0x0201) ? len2 : 0);
            ;
            ts = LBS - len2 - sizeof(ALLOC_EXT_DESC);
            BufOffs += sizeof(ALLOC_EXT_DESC);
        }
        MyFreePool__(saved_Alloc);
#endif //UDF_ALLOW_FRAG_AD
    }
    status = UDFResizeDataExtent(IrpContext, Vcb, PartNum, NewLen, TRUE, AllocExtent);
    MyFreePool__(Extent);
    return status;
} // end UDFBuildShortAllocDescs()

/*
    This routine builds data for AllocDesc sequence for specified
    extent
 */
NTSTATUS
UDFBuildLongAllocDescs(IN PIRP_CONTEXT IrpContext,
                       IN PVCB Vcb,
                       IN uint32 PartNum,
                       OUT int8 **Buff, // data for AllocLoc
                       IN uint32 InitSz,
                       IN OUT PUDF_FILE_INFO FileInfo)
{
    uint32 i, j;
    uint32 len = 0;
    PEXTENT_MAP Extent = NULL;
    PUDF_DATA_EXTENT_INFO AllocExtent = &(FileInfo->Dloc->AllocLoc);
    PLONG_AD Alloc;
    uint32 NewLen;
    NTSTATUS status;
    uint32 ph_len = 0; // in general, this should be uint64,
                       // but we need its lower part only
#ifdef UDF_ALLOW_FRAG_AD
    uint32 ac, len2, ts;
    uint32 TagLoc;
    uint32 LBS = Vcb->SectorSize;
    uint32 LBSh = Vcb->SectorShift;
    uint32 BufOffs;
    uint32 ExtOffs = AllocExtent->Offset;
    PLONG_AD saved_Alloc;
    uint32 TagLen = 0;
    tag *Tag = NULL;
#endif //UDF_ALLOW_FRAG_AD

    ValidateFileInfo(FileInfo);
    Extent = UDFDataExtentToMapping(&FileInfo->Dloc->DataLoc);
    if (!Extent)
        return STATUS_INSUFFICIENT_RESOURCES;
    ExtPrint(("UDFBuildLongAllocDescs: FE %x\n",
              UDFFeExtentAt(&FileInfo->Dloc->FELoc, 0)->extLocation));

    // calculate length
    for (len = 0; (i = (Extent[len].extLength & UDF_EXTENT_LENGTH_MASK)); len++, ph_len += i)
    {
        ExtPrint(("bLnExt: type %x, loc %x, len %x\n",
                  Extent[len].extLength >> 30,
                  Extent[len].extLocation,
                  Extent[len].extLength & UDF_EXTENT_LENGTH_MASK));
    }

    Alloc = (PLONG_AD)MyAllocatePoolTag__(NonPagedPool, (len + 1) * sizeof(LONG_AD), MEM_LNGAD_TAG);
    if (!Alloc)
    {
        MyFreePool__(Extent);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    // fill contiguous AllocDesc buffer (decribing UserData)
    for (i = 0; i < len; i++)
    {
        uint32 DataPartNum = PartNum;

        if (Vcb->MetadataFileInfo && Extent[i].extLocation)
        {
            DataPartNum = UDFGetRefPartNumByPhysLba(Vcb, Extent[i].extLocation);
            if (DataPartNum == LBA_OUT_OF_EXTENT)
            {
                MyFreePool__(Alloc);
                MyFreePool__(Extent);
                return STATUS_FILE_CORRUPT_ERROR;
            }
        }
        Alloc[i].extLength = Extent[i].extLength;
        Alloc[i].extLocation.logicalBlockNum =
            Extent[i].extLocation ? UDFPhysLbaToPart(Vcb, DataPartNum, Extent[i].extLocation) : 0;
        Alloc[i].extLocation.partitionReferenceNum = (uint16)DataPartNum;
        RtlZeroMemory(&(Alloc[i].impUse), sizeof(Alloc[i].impUse));
    }

    if (i)
    {
        Alloc[i - 1].extLength -=
            (ph_len - (ULONG)(FileInfo->Dloc->DataLoc.Length)) & (Vcb->SectorSize - 1);
        ExtPrint(("bLnExt: cut tail -> %x\n", Alloc[i - 1].extLength & UDF_EXTENT_LENGTH_MASK));
    }

    RtlZeroMemory(&(Alloc[i]), sizeof(LONG_AD));
    j = len * sizeof(LONG_AD);               // required space
    len = (InitSz & ~(sizeof(LONG_AD) - 1)); // space available in 1st block

    // Ok. Let's init AllocLoc
    if (!UDFAllocExtentHasMapping(&FileInfo->Dloc->AllocLoc))
    {
        status = UDFDataExtentCloneMapping(&FileInfo->Dloc->AllocLoc,
                                           &FileInfo->Dloc->FELoc);
        if (!NT_SUCCESS(status))
        {
            MyFreePool__(Alloc);
            MyFreePool__(Extent);
            return status;
        }
        // allocation descriptors are located in the same sector as FileEntry
        // (at least their 1st part), just after it
        FileInfo->Dloc->AllocLoc.Offset = FileInfo->Dloc->FileEntryLen;
        FileInfo->Dloc->AllocLoc.Length = 0;
    }

    if (j <= len)
    {
        // we needn't allocating additional blocks to store AllocDescs
        RtlCopyMemory(*Buff, (int8 *)Alloc, j);
        NewLen = j;
        MyFreePool__(Alloc);
    }
    else
    {
#ifndef UDF_ALLOW_FRAG_AD
        AdPrint(("  DISK_FULL\n"));
        MyFreePool__(Alloc);
        MyFreePool__(Extent);
        return STATUS_DISK_FULL;
#else  //UDF_ALLOW_FRAG_AD
        BufOffs = 0;
        TagLoc = 0;
        // calculate the space available for LONG_ADs in each block
        ac = (LBS - (sizeof(ALLOC_EXT_DESC) + sizeof(LONG_AD))) & ~(sizeof(LONG_AD) - 1);
        len2 = len;
        // tail size
        ts = InitSz - len2;
        len -= sizeof(LONG_AD);
        // calculate actual AllocSequence length (in LBlocks)
        NewLen = (((j - len + ac - 1) / ac) << LBSh) + InitSz + sizeof(LONG_AD);
        MyFreePool__(*Buff);
        (*Buff) = (int8 *)MyAllocatePoolTag__(NonPagedPool, NewLen, MEM_LNGAD_TAG);
        if (!(*Buff))
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
            goto lad_alloc_err;
        }
        if (UDFAllocExtentLength(AllocExtent) < NewLen)
        {
            status = UDFResizeDataExtent(IrpContext, Vcb, PartNum, NewLen, TRUE, AllocExtent);
            if (!NT_SUCCESS(status))
            {
            lad_alloc_err:
                MyFreePool__(Alloc);
                MyFreePool__(Extent);
                return status;
            }
        }
        ExtOffs = AllocExtent->Offset;
        RtlZeroMemory(*Buff, NewLen);
        NewLen = 0; // recorded length
        saved_Alloc = Alloc;
        len2 = len + sizeof(LONG_AD);

        // fill buffer sector by sector (adding links at the end of each one)
        while (TRUE)
        {
            // j - remained AllocDescs length (in bytes)
            // len - bytes available for in AllocDescs each block

            // leave space for terminator or pointer to next part of sequence
            if (j == len2)
            {
                // if we have only 1 LONG_AD that we can fit in last sector
                // we shall do it instead of recording link & allocating new block
                len = len2;
            }

            RtlCopyMemory((*Buff) + BufOffs, (int8 *)Alloc, len);
            Alloc = (PLONG_AD)((int8 *)Alloc + len);
            j -= len;
            BufOffs += len;

            if (j)
            {
                len = ac;
                if (j <= (len + sizeof(LONG_AD)))
                {
                    len = j - sizeof(LONG_AD);
                }
                len2 = len + sizeof(LONG_AD);
                ((PLONG_AD)((*Buff) + BufOffs))->extLength =
                    LBS | (((uint32)EXTENT_NEXT_EXTENT_ALLOCDESC) << 30);
                ((PLONG_AD)((*Buff) + BufOffs))->extLocation.logicalBlockNum =
                    UDFPhysLbaToPart(Vcb,
                                     PartNum,
                                     UDFDataExtentOffsetToLba(Vcb,
                                                              AllocExtent,
                                                              ExtOffs + BufOffs + sizeof(LONG_AD) + ts,
                                                              NULL,
                                                              NULL,
                                                              NULL,
                                                              NULL));
                ((PLONG_AD)((*Buff) + BufOffs))->extLocation.partitionReferenceNum =
                    (uint16)PartNum;
            }

            if (Tag)
            {
                // Set up Tag for AllocDesc
                Tag->tagIdent = TID_ALLOC_EXTENT_DESC;
                UDFSetUpTag(Vcb, Tag, (uint16)TagLen, TagLoc, 0);
            }

            if (!j)
            {
                // terminate loop
                NewLen = BufOffs;
                break;
            }

            TagLoc = ((PLONG_AD)((*Buff) + BufOffs))->extLocation.logicalBlockNum;
            // reflect additional (link) block & LBlock tail (if any)
            BufOffs += ts + sizeof(LONG_AD);

            // init AllocDesc
            ((PALLOC_EXT_DESC)((*Buff) + BufOffs))->lengthAllocDescs = len2;
            ((PALLOC_EXT_DESC)((*Buff) + BufOffs))->previousAllocExtLocation = 0;
            Tag = (tag *)((*Buff) + BufOffs);
            TagLen = sizeof(ALLOC_EXT_DESC) + ((Vcb->UdfRevision >= 0x0201) ? len2 : 0);
            ts = LBS - len2 - sizeof(ALLOC_EXT_DESC);
            BufOffs += sizeof(ALLOC_EXT_DESC);
        }
        MyFreePool__(saved_Alloc);
#endif //UDF_ALLOW_FRAG_AD
    }
    status = UDFResizeDataExtent(IrpContext, Vcb, PartNum, NewLen, TRUE, AllocExtent);
    MyFreePool__(Extent);
    return status;
} // end UDFBuildLongAllocDescs()

/*
    This routine builds data for AllocDesc sequence for specified
    extent
 */
NTSTATUS
UDFBuildExtAllocDescs(IN PIRP_CONTEXT IrpContext,
                      IN PVCB Vcb,
                      IN uint32 PartNum,
                      OUT int8 **Buff,
                      IN uint32 InitSz,
                      IN OUT PUDF_FILE_INFO FileInfo)
{
    uint32 i, j, len = 0, ac, len2, tagLba = 0, previousTagLba = 0;
    uint32 LBS = Vcb->SectorSize, LBSh = Vcb->SectorShift;
    uint32 bufferOffset, bufferCapacity, newLength, tagLength = 0;
    PEXTENT_MAP Extent = NULL;
    PUDF_DATA_EXTENT_INFO AllocExtent = &FileInfo->Dloc->AllocLoc;
    PEXT_AD Alloc = NULL, AllocBase = NULL;
    tag *Tag = NULL;
    NTSTATUS status = STATUS_SUCCESS;

    ValidateFileInfo(FileInfo);
    Extent = UDFDataExtentToMapping(&FileInfo->Dloc->DataLoc);
    if (!Extent)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (Extent[len].extLength)
        len++;
    if (len >= MAXULONG / sizeof(EXT_AD))
    {
        status = STATUS_DATA_ERROR;
        goto cleanup;
    }
    AllocBase = (PEXT_AD)MyAllocatePool__(NonPagedPool, (len + 1) * sizeof(EXT_AD));
    if (!AllocBase)
    {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto cleanup;
    }

    Alloc = AllocBase;
    for (i = 0; i < len; i++)
    {
        Alloc[i].extLength = Extent[i].extLength;
        Alloc[i].recordedLength = Extent[i].extLength;
        Alloc[i].informationLength = Extent[i].extLength;
        Alloc[i].extLocation.logicalBlockNum =
            UDFPhysLbaToPart(Vcb, PartNum, Extent[i].extLocation);
        Alloc[i].extLocation.partitionReferenceNum = (uint16)PartNum;
    }
    RtlZeroMemory(&Alloc[len], sizeof(EXT_AD));

    j = len * sizeof(EXT_AD);
    len = InitSz;
    if (!UDFAllocExtentHasMapping(AllocExtent))
    {
        status = UDFDataExtentCloneMapping(AllocExtent, &FileInfo->Dloc->FELoc);
        if (!NT_SUCCESS(status))
            goto cleanup;
        AllocExtent->Offset = FileInfo->Dloc->FileEntryLen;
        AllocExtent->Length = 0;
    }

    if (j <= len)
    {
        RtlCopyMemory(*Buff, AllocBase, j);
        newLength = j;
    }
    else
    {
        if (len < sizeof(EXT_AD))
        {
            status = STATUS_DISK_FULL;
            goto cleanup;
        }

        bufferOffset = 0;
        ac = (LBS - (sizeof(ALLOC_EXT_DESC) + sizeof(EXT_AD))) & ~(sizeof(EXT_AD) - 1);
        if (!ac)
        {
            status = STATUS_DISK_FULL;
            goto cleanup;
        }
        len -= sizeof(EXT_AD);
        uint64 requiredLength = ((((uint64)j - len + ac - 1) / ac) << LBSh) +
                                len + sizeof(EXT_AD);
        if (requiredLength > MAXULONG)
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
            goto cleanup;
        }
        newLength = (uint32)requiredLength;
        bufferCapacity = newLength;
        MyFreePool__(*Buff);
        *Buff = (int8 *)MyAllocatePool__(NonPagedPool, newLength);
        if (!*Buff)
        {
            status = STATUS_INSUFFICIENT_RESOURCES;
            goto cleanup;
        }
        if (UDFAllocExtentLength(AllocExtent) < newLength)
        {
            status = UDFResizeDataExtent(IrpContext,
                                         Vcb,
                                         PartNum,
                                         newLength,
                                         TRUE,
                                         AllocExtent);
            if (!NT_SUCCESS(status))
                goto cleanup;
        }

        RtlZeroMemory(*Buff, bufferCapacity);
        newLength = 0;
        len2 = len + sizeof(EXT_AD);
        while (TRUE)
        {
            if (j == len2)
            {
                len = len2;
                tagLength = len2;
            }
            if (len > j)
            {
                status = STATUS_DATA_ERROR;
                goto cleanup;
            }
            if (bufferOffset > bufferCapacity || len > bufferCapacity - bufferOffset)
            {
                status = STATUS_DATA_ERROR;
                goto cleanup;
            }
            RtlCopyMemory(*Buff + bufferOffset, (int8 *)Alloc, len);
            Alloc = (PEXT_AD)((int8 *)Alloc + len);
            j -= len;
            bufferOffset += len;
            if (Tag)
            {
                Tag->tagIdent = TID_ALLOC_EXTENT_DESC;
                UDFSetUpTag(Vcb, Tag, (uint16)tagLength, tagLba, 0);
                previousTagLba = tagLba;
            }
            if (!j)
            {
                newLength = bufferOffset;
                break;
            }

            len = ac;
            if (j <= len + sizeof(EXT_AD))
            {
                if (j <= sizeof(EXT_AD))
                {
                    status = STATUS_DATA_ERROR;
                    goto cleanup;
                }
                len = j - sizeof(EXT_AD);
            }
            len2 = len + sizeof(EXT_AD);
            if (bufferOffset > bufferCapacity ||
                sizeof(EXT_AD) > bufferCapacity - bufferOffset)
            {
                status = STATUS_DATA_ERROR;
                goto cleanup;
            }
            PEXT_AD nextExtent = (PEXT_AD)(*Buff + bufferOffset);
            nextExtent->extLength = LBS;
            nextExtent->recordedLength = LBS;
            nextExtent->informationLength =
                len2 | (((uint32)EXTENT_NEXT_EXTENT_ALLOCDESC) << 30);
            uint32 nextLba = UDFDataExtentOffsetToLba(Vcb,
                                                       AllocExtent,
                                                       AllocExtent->Offset + bufferOffset +
                                                           2 * sizeof(EXT_AD) - 1,
                                                       NULL,
                                                       NULL,
                                                       NULL,
                                                       NULL);
            if (nextLba == LBA_OUT_OF_EXTENT)
            {
                status = STATUS_DATA_ERROR;
                goto cleanup;
            }
            tagLba = UDFPhysLbaToPart(Vcb, PartNum, nextLba);
            nextExtent->extLocation.logicalBlockNum = tagLba;
            nextExtent->extLocation.partitionReferenceNum = (uint16)PartNum;
            bufferOffset = (bufferOffset + 2 * sizeof(EXT_AD) - 1) & ~(sizeof(EXT_AD) - 1);
            if (bufferOffset > bufferCapacity ||
                sizeof(ALLOC_EXT_DESC) > bufferCapacity - bufferOffset)
            {
                status = STATUS_DATA_ERROR;
                goto cleanup;
            }
            PALLOC_EXT_DESC allocExtentDesc = (PALLOC_EXT_DESC)(*Buff + bufferOffset);
            allocExtentDesc->lengthAllocDescs = len2;
            allocExtentDesc->previousAllocExtLocation = previousTagLba;
            Tag = (tag *)allocExtentDesc;
            tagLength = len2;
            bufferOffset += sizeof(ALLOC_EXT_DESC);
        }
    }

    status = UDFResizeDataExtent(IrpContext, Vcb, PartNum, newLength, TRUE, AllocExtent);

cleanup:
    if (AllocBase)
        MyFreePool__(AllocBase);
    if (Extent)
        MyFreePool__(Extent);
    return status;
}

/* Disabled pre-tree implementation retained for reference.
NTSTATUS
UDFBuildExtAllocDescs(
    IN PVCB Vcb,
    IN uint32 PartNum,
    OUT int8** Buff,  // data for AllocLoc
    IN uint32 InitSz,
 IN OUT PUDF_FILE_INFO FileInfo
    )
{
    uint32 i, j;
    uint32 len=0, ac, len2;
    uint32 TagLoc, prevTagLoc;
    uint32 LBS = Vcb->LBlockSize;
    uint32 LBSh = Vcb->BlockSizeBits;
    PEXTENT_MAP Extent = FileInfo->Dloc->DataLoc.Mapping;
    PUDF_DATA_EXTENT_INFO AllocExtent = &(FileInfo->Dloc->AllocLoc);
    PEXT_AD Alloc, saved_Alloc;
    uint32 BufOffs;
    uint32 ExtOffs = AllocExtent->Offset;
    uint32 NewLen;
    NTSTATUS status;
    uint32 TagLen = 0;
    tag* Tag = NULL;

    ValidateFileInfo(FileInfo);
    // calculate length
    for(len=0; Extent[len].extLength; len++);
    Alloc = (PEXT_AD)MyAllocatePool__(NonPagedPool, (len+1)*sizeof(EXT_AD));
    if (!Alloc) return STATUS_INSUFFICIENT_RESOURCES;
    // fill contiguous AllocDesc buffer (decribing UserData)
    for(i=0;i<len;i++) {
        Alloc[i].extLength =
        Alloc[i].recordedLength =
        Alloc[i].informationLength = Extent[i].extLength;
        Alloc[i].extLocation.logicalBlockNum =
            UDFPhysLbaToPart(Vcb, PartNum, Extent[i].extLocation);
        Alloc[i].extLocation.partitionReferenceNum = (uint16)PartNum;
    }
    RtlZeroMemory(&(Alloc[i]), sizeof(EXT_AD));
    j = len*sizeof(EXT_AD); // required space
    len = InitSz;            // space available in 1st block

    // Ok. Let's init AllocLoc
    if (!UDFAllocExtentHasMapping(&FileInfo->Dloc->AllocLoc)) {
        // allocation descriptors are located in the same sector as FileEntry
        // (at least their 1st part), just after it
        status = UDFDataExtentCloneMapping(&FileInfo->Dloc->AllocLoc,
                                           &FileInfo->Dloc->FELoc);
        if (!NT_SUCCESS(status)) {
            MyFreePool__(Alloc);
            return status;
        }
        FileInfo->Dloc->AllocLoc.Offset = FileInfo->Dloc->FileEntryLen;
        FileInfo->Dloc->AllocLoc.Length = 0;
    }

    if (j <= len) {
        // we needn't allocating additional blocks to store AllocDescs
        RtlCopyMemory(*Buff, (int8*)Alloc, j);
        NewLen = j;
        MyFreePool__(Alloc);
    } else {
        BufOffs = 0;
        TagLoc = prevTagLoc = 0;
        // calculate the space available for EXT_ADs in each block
        ac = (LBS - (sizeof(ALLOC_EXT_DESC) + sizeof(EXT_AD))) & ~(sizeof(EXT_AD)-1);
        // calculate actual AllocSequence length (in LBlocks)
        len -= sizeof(EXT_AD);
        NewLen = ( ((j - len + ac - 1) / ac) << LBSh) + len + sizeof(EXT_AD);
        MyFreePool__(*Buff);
        (*Buff) = (int8*)MyAllocatePool__(NonPagedPool, NewLen);
        if (UDFAllocExtentLength(AllocExtent) < NewLen) {
            status = UDFResizeDataExtent(IrpContext, Vcb, PartNum, NewLen, TRUE, AllocExtent);
            if (!NT_SUCCESS(status)) {
                MyFreePool__(Alloc);
                return status;
            }
        }
        RtlZeroMemory(*Buff, NewLen);
        NewLen = 0; // recorded length
        saved_Alloc = Alloc;
        len2 = len + sizeof(EXT_AD);
        // fill buffer sector by sector (adding links at the end of each one)
        while(TRUE) {

            // j - remained AllocDescs length (in bytes)
            // len - bytes available for in AllocDescs each block

            // leave space for terminator or pointer to next part of sequence
            if (j == len2) {
                // if we have only 1 EXT_AD that we can fit in last sector
                // we shall do it instead of recording link & allocating new block
                len =
                TagLen = len2;
            }
            RtlCopyMemory( (*Buff)+BufOffs, (int8*)Alloc, len);
            Alloc = (PEXT_AD)((int8*)Alloc + len);
            j -= len;
            BufOffs += len;
            if (Tag) {
                // Set up Tag for AllocDesc
                Tag->tagIdent = TID_ALLOC_EXTENT_DESC;
                UDFSetUpTag(Vcb, Tag, (uint16)TagLen, TagLoc);
                prevTagLoc = TagLoc;
            }
            if (!j) {
                // terminate loop
                NewLen = BufOffs;
                break;
            }
            len = ac;
            if (j <= (len + sizeof(EXT_AD)))
                len = j - sizeof(EXT_AD);
            len2 = len + sizeof(EXT_AD);
            // we have more than 1 EXT_AD that we can't fit in current block
            // so we shall set up pointer to the next block
            ((PEXT_AD)((*Buff)+BufOffs))->extLength =
            ((PEXT_AD)((*Buff)+BufOffs))->recordedLength = LBS;
            ((PEXT_AD)((*Buff)+BufOffs))->informationLength = len2 |
                (((uint32)EXTENT_NEXT_EXTENT_ALLOCDESC) << 30) ;
            ((PEXT_AD)((*Buff)+BufOffs))->extLocation.logicalBlockNum = TagLoc =
                UDFPhysLbaToPart(Vcb, PartNum,
                    UDFExtentOffsetToLba(
                        Vcb, AllocExtent->Mapping,
                        ExtOffs + BufOffs + 2 * sizeof(EXT_AD) - 1,
                        NULL, NULL, NULL, NULL));
            ((PEXT_AD)((*Buff)+BufOffs))->extLocation.partitionReferenceNum = (uint16)PartNum;
            BufOffs = (BufOffs + 2*sizeof(EXT_AD) - 1) & ~(sizeof(EXT_AD)-1) ;
            // init AllocDesc
            ( (PALLOC_EXT_DESC) ((*Buff)+BufOffs))->lengthAllocDescs = len2;
            ( (PALLOC_EXT_DESC) ((*Buff)+BufOffs))->previousAllocExtLocation = prevTagLoc;
            Tag = (tag*)((*Buff)+BufOffs);
            TagLen = len2;
            BufOffs += sizeof(ALLOC_EXT_DESC);
        }
        MyFreePool__(saved_Alloc);
    }
    status = UDFResizeExtent(Vcb, PartNum, NewLen, TRUE, AllocExtent);
    return status;
} // end UDFBuildExtAllocDescs()*/

NTSTATUS
UDFInitAllocationCache(IN PVCB Vcb,
                       IN uint32 AllocClass,
                       OUT PUDF_ALLOCATION_CACHE_ITEM *_AllocCache,
                       OUT uint32 *_lim,
                       IN BOOLEAN Init)
{
    PUDF_ALLOCATION_CACHE_ITEM AllocCache;
    PUDF_ALLOCATION_CACHE_ITEM *pAllocCache;
    uint32 i, lim;
    uint32 *plim;

    switch (AllocClass)
    {
        case UDF_PREALLOC_CLASS_DIR:
            UDFPrint(("AllocationCache DIR:\n"));
            pAllocCache = &(Vcb->PreallocCache);
            plim = &(Vcb->PreallocCacheMaxSize);
            lim = 32;
            break;
        default:
            return STATUS_INVALID_PARAMETER;
    }
    if (!(*plim))
    {
        if (!Init)
        {
            return STATUS_UNSUCCESSFUL;
        }
        (*pAllocCache) = AllocCache =
            (PUDF_ALLOCATION_CACHE_ITEM)MyAllocatePoolTag__(NonPagedPool,
                                                            sizeof(UDF_ALLOCATION_CACHE_ITEM) * lim,
                                                            MEM_ALLOC_CACHE_TAG);
        if (!AllocCache)
        {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlZeroMemory(AllocCache, sizeof(UDF_ALLOCATION_CACHE_ITEM) * lim);
        for (i = 0; i < lim; i++)
        {
            AllocCache[i].ParentLocation = LBA_NOT_ALLOCATED;
        }
        (*plim) = lim;
    }
    else
    {
        lim = (*plim);
        AllocCache = (*pAllocCache);
    }
    (*_lim) = lim;
    (*_AllocCache) = AllocCache;

    return STATUS_SUCCESS;
} // end UDFInitAllocationCache()

NTSTATUS
UDFGetCachedAllocation(IN PVCB Vcb,
                       IN uint32 ParentLocation,
                       OUT PUDF_DATA_EXTENT_INFO Ext,
                       OUT uint32 *Items, // optional
                       IN uint32 AllocClass)
{
    PUDF_ALLOCATION_CACHE_ITEM AllocCache;
    uint32 i, lim;
    NTSTATUS status;

    UDFAcquireResourceExclusive(&(Vcb->PreallocResource), TRUE);

    status = UDFInitAllocationCache(Vcb, AllocClass, &AllocCache, &lim, FALSE);
    if (!NT_SUCCESS(status))
    {
        UDFReleaseResource(&(Vcb->PreallocResource));
        return status;
    }
    UDFPrint(("Get AllocationCache for %x lim %x\n", ParentLocation, lim));

    for (i = 0; i < lim; i++)
    {
        if (AllocCache[i].ParentLocation == ParentLocation)
        {
            (*Ext) = AllocCache[i].Ext;
            AdPrint(("    tree %x (%x)\n", Ext->Mapping.Root, i));
            if (Items)
            {
                (*Items) = AllocCache[i].Items;
            }
            RtlZeroMemory(&(AllocCache[i]), sizeof(AllocCache[i]));
            AllocCache[i].ParentLocation = LBA_NOT_ALLOCATED;
            UDFReleaseResource(&(Vcb->PreallocResource));
            return STATUS_SUCCESS;
        }
    }
    AdPrint(("    no map\n"));
    UDFReleaseResource(&(Vcb->PreallocResource));
    return STATUS_UNSUCCESSFUL;
} // end UDFGetCachedAllocation()

NTSTATUS
UDFStoreCachedAllocation(IN PVCB Vcb,
                         IN uint32 ParentLocation,
                         IN OUT PUDF_DATA_EXTENT_INFO Ext,
                         IN uint32 Items,
                         IN uint32 AllocClass)
{
    PUDF_ALLOCATION_CACHE_ITEM AllocCache;
    uint32 i, lim;
    NTSTATUS status;

    UDFAcquireResourceExclusive(&(Vcb->PreallocResource), TRUE);

    status = UDFInitAllocationCache(Vcb, AllocClass, &AllocCache, &lim, TRUE);
    if (!NT_SUCCESS(status))
    {
        UDFReleaseResource(&(Vcb->PreallocResource));
        return status;
    }
    UDFPrint(("Store AllocationCache for %x, tree %x\n", ParentLocation, Ext->Mapping.Root));

    for (i = 0; i < lim; i++)
    {
        if (AllocCache[i].ParentLocation == LBA_NOT_ALLOCATED)
        {
            AdPrint(("    stored in %x\n", i));
            AllocCache[i].Ext = (*Ext);
            RtlZeroMemory(Ext, sizeof(*Ext));
            AllocCache[i].Items = Items;
            AllocCache[i].ParentLocation = ParentLocation;
            UDFReleaseResource(&(Vcb->PreallocResource));
            return STATUS_SUCCESS;
        }
    }
    //
    AdPrint(("    drop tree %x (%x)\n", AllocCache[lim - 1].Ext.Mapping.Root, lim - 1));
    UDFMarkExtentTreeSpace(Vcb, &AllocCache[lim - 1].Ext.Mapping, AS_DISCARDED);
    UDFDataExtentDestroy(&AllocCache[lim - 1].Ext);
    RtlMoveMemory(&(AllocCache[1]),
                  &(AllocCache[0]),
                  sizeof(UDF_ALLOCATION_CACHE_ITEM) * (lim - 1));
    AllocCache[0].Ext = (*Ext);
    RtlZeroMemory(Ext, sizeof(*Ext));
    AllocCache[0].Items = Items;
    AllocCache[0].ParentLocation = ParentLocation;
    AdPrint(("    stored in 0\n"));
    UDFReleaseResource(&(Vcb->PreallocResource));
    return STATUS_SUCCESS;
} // end UDFStoreCachedAllocation()

NTSTATUS
UDFFlushAllCachedAllocations(IN PVCB Vcb, IN uint32 AllocClass)
{
    PUDF_ALLOCATION_CACHE_ITEM AllocCache;
    uint32 i, lim;
    NTSTATUS status;

    UDFPrint(("Flush AllocationCache\n"));
    if (AllocClass != UDF_PREALLOC_CLASS_DIR)
        return STATUS_INVALID_PARAMETER;
    UDFAcquireResourceExclusive(&(Vcb->PreallocResource), TRUE);

    /* There is nothing to release when no directory allocation cache was
     * created.  UDFInitAllocationCache deliberately reports a miss for
     * lookup callers, but a second volume flush must remain idempotent. */
    if (!Vcb->PreallocCacheMaxSize && !Vcb->PreallocCache)
    {
        UDFReleaseResource(&(Vcb->PreallocResource));
        return STATUS_SUCCESS;
    }
    if (!Vcb->PreallocCache)
    {
        UDFReleaseResource(&(Vcb->PreallocResource));
        return STATUS_FILE_CORRUPT_ERROR;
    }

    status = UDFInitAllocationCache(Vcb, AllocClass, &AllocCache, &lim, FALSE);
    if (!NT_SUCCESS(status))
    {
        UDFReleaseResource(&(Vcb->PreallocResource));
        return status;
    }

    for (i = 0; i < lim; i++)
    {
        if (AllocCache[i].ParentLocation != LBA_NOT_ALLOCATED)
        {
            UDFMarkExtentTreeSpace(Vcb, &AllocCache[i].Ext.Mapping, AS_DISCARDED);
        }
        UDFDataExtentDestroy(&AllocCache[i].Ext);
    }
    MyFreePool__(AllocCache);
    Vcb->PreallocCache = NULL;
    Vcb->PreallocCacheMaxSize = 0;
    UDFReleaseResource(&(Vcb->PreallocResource));
    //
    return STATUS_SUCCESS;
} // end UDFFlushAllCachedAllocations()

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

void
UDFFreeDlocFESpace(IN PVCB Vcb,
                   IN PUDF_FILE_INFO DirInfo,
                   IN PUDF_DATA_EXTENT_INFO FEExtInfo)
{
    PEXTENT_AD Extent;

    UNREFERENCED_PARAMETER(DirInfo);
    if (!UDFDataExtentHasMapping(FEExtInfo))
        return;

    UDFMarkDataExtentSpace(Vcb, 0, FEExtInfo, AS_DISCARDED);
    Extent = UDFDataExtentAt(FEExtInfo, 0);
    Extent->extLocation = 0;
    Extent->extLength = (EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
} // end UDFFreeDlocFESpace()

/*
    This routine rebuilds mapping on write attempts to Alloc-Not-Rec area.
    Here we assume that required area lays in a single frag.
 */
NTSTATUS
UDFMarkAllocatedAsRecorded(IN PVCB Vcb,
                           IN int64 Offset,
                           IN uint32 Length,
                           IN PEXTENT_INFO ExtInfo // Extent array
)
{
    uint32 i, len, lba, sLen;
    PEXTENT_MAP Extent = ExtInfo->Mapping; // Extent array
    PEXTENT_MAP NewExtent;
    uint32 BS = Vcb->SectorSize;
    uint32 LBS = Vcb->SectorSize;
    uint32 BSh = Vcb->SectorShift;
    uint32 MaxExtentLength = ALIGN_DOWN_BY(UDF_EXTENT_LENGTH_MASK, LBS);
    BOOLEAN TryPack = TRUE;
#ifdef UDF_DBG
    int64 check_size;
#endif //UDF_DBG
    // I don't know what else comment can be added here.
    // Just belive that it works
    lba = UDFExtentOffsetToLba(Vcb,
                               ExtInfo->Mapping,
                               (Offset & ~((int64)LBS - 1)),
                               NULL,
                               NULL,
                               NULL,
                               &i);
    if (i == (ULONG)-1)
        return STATUS_INVALID_PARAMETER;
#ifdef UDF_DBG
    check_size = UDFGetExtentLength(ExtInfo->Mapping);
    ASSERT(!(check_size & (LBS - 1)));
#endif //UDF_DBG
    AdPrint(("Alloc->Rec  ExtInfo %x, Extent %x\n", ExtInfo, Extent));
    if ((Extent[i].extLength >> 30) == EXTENT_RECORDED_ALLOCATED)
        return STATUS_SUCCESS;
    if ((Extent[i].extLength >> 30) == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        return STATUS_INVALID_PARAMETER;
    ASSERT((((uint32)Offset) & (LBS - 1)) + Length <=
           (Extent[i].extLength & UDF_EXTENT_LENGTH_MASK));
    sLen = (((((uint32)Offset) & (LBS - 1)) + Length + LBS - 1) & ~(LBS - 1)) >> BSh;
    if ((Extent[i].extLocation == lba) &&
        (((Extent[i].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh) == sLen))
    {
        // xxxxxx ->  RRRRRR
        Extent[i].extLength &= UDF_EXTENT_LENGTH_MASK;
        //      Extent[i].extLength |= (EXTENT_RECORDED_ALLOCATED << 30); // = 0;
        ExtInfo->Modified = TRUE;
        if (i && ((Extent[i - 1].extLength >> 30) == EXTENT_RECORDED_ALLOCATED) &&
            (lba == (Extent[i - 1].extLocation +
                     ((len = Extent[i - 1].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh))) &&
            ((len + (Extent[i].extLength & UDF_EXTENT_LENGTH_MASK)) <= MaxExtentLength) &&
            (i == ((UDFGetMappingLength(Extent) / sizeof(EXTENT_MAP)) - 2)) && TRUE)
        {
            // make optimization for sequentially written files
            Extent[i - 1].extLength += Extent[i].extLength;
            Extent[i].extLocation = 0;
            Extent[i].extLength = 0;
        }
        else
        {
            UDFPackMapping(Vcb, ExtInfo);
        }
        AdPrint(("Alloc->Rec (1) new %x\n", ExtInfo->Mapping));
#ifdef UDF_DBG
        ASSERT(check_size == UDFGetExtentLength(ExtInfo->Mapping));
#endif
        AdPrint(("Alloc->Rec: ExtInfo %x, Extent %x\n", ExtInfo, ExtInfo->Mapping));
        return STATUS_SUCCESS;
    }
    if (Extent[i].extLocation < lba)
    {
        if ((((Extent[i].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh) -
             (lba - Extent[i].extLocation)) > sLen)
        {
            // xxxxxx ->  xxRRxx
            NewExtent = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                                         UDFGetMappingLength(Extent) +
                                                             sizeof(EXTENT_MAP) * 2,
                                                         MEM_EXTMAP_TAG);
            if (!NewExtent)
                return STATUS_INSUFFICIENT_RESOURCES;
            Extent[i].extLength &= UDF_EXTENT_LENGTH_MASK;
            RtlCopyMemory((int8 *)NewExtent, (int8 *)Extent, i * sizeof(EXTENT_MAP));
            RtlCopyMemory((int8 *)&(NewExtent[i + 3]),
                          (int8 *)&(Extent[i + 1]),
                          len = UDFGetMappingLength(&(Extent[i + 1])));
            NewExtent[i].extLocation = Extent[i].extLocation;
            NewExtent[i].extLength = (lba - Extent[i].extLocation) << BSh;
            NewExtent[i + 1].extLength = (Length + BS - 1) & ~(BS - 1);
            NewExtent[i + 1].extLocation = lba;
            NewExtent[i + 2].extLength =
                Extent[i].extLength - NewExtent[i].extLength - NewExtent[i + 1].extLength;
            NewExtent[i + 2].extLocation = lba + ((Length + BS - 1) >> BSh);
            ASSERT(!(NewExtent[i].extLength >> 30));
            ASSERT(!(NewExtent[i + 2].extLength >> 30));
            NewExtent[i].extLength |= (EXTENT_NOT_RECORDED_ALLOCATED << 30);
            NewExtent[i + 2].extLength |= (EXTENT_NOT_RECORDED_ALLOCATED << 30);
            TryPack = FALSE;
            AdPrint(("Alloc->Rec (2) new %x\n", NewExtent));
        }
        else
        {
            // xxxxxx ->  xxRRRR
            NewExtent =
                (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                                 UDFGetMappingLength(Extent) + sizeof(EXTENT_MAP),
                                                 MEM_EXTMAP_TAG);
            if (!NewExtent)
                return STATUS_INSUFFICIENT_RESOURCES;
            Extent[i].extLength &= UDF_EXTENT_LENGTH_MASK;
            RtlCopyMemory((int8 *)NewExtent, (int8 *)Extent, i * sizeof(EXTENT_MAP));
            RtlCopyMemory((int8 *)&(NewExtent[i + 2]),
                          (int8 *)&(Extent[i + 1]),
                          len = UDFGetMappingLength(&(Extent[i + 1])));
            NewExtent[i].extLocation = Extent[i].extLocation;
            NewExtent[i].extLength = (lba - Extent[i].extLocation) << BSh;
            NewExtent[i + 1].extLength = Extent[i].extLength - NewExtent[i].extLength;
            NewExtent[i + 1].extLocation = lba;
            ASSERT(!(NewExtent[i].extLength >> 30));
            NewExtent[i].extLength |= (EXTENT_NOT_RECORDED_ALLOCATED << 30);
            AdPrint(("Alloc->Rec (3) new %x\n", NewExtent));
        }
    }
    else
    {
        // xxxxxx ->  RRRRxx
        NewExtent =
            (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                             UDFGetMappingLength(Extent) + sizeof(EXTENT_MAP),
                                             MEM_EXTMAP_TAG);
        if (!NewExtent)
            return STATUS_INSUFFICIENT_RESOURCES;
        Extent[i].extLength &= UDF_EXTENT_LENGTH_MASK;
        RtlCopyMemory((int8 *)NewExtent, (int8 *)Extent, i * sizeof(EXTENT_MAP));
        RtlCopyMemory((int8 *)&(NewExtent[i + 2]),
                      (int8 *)&(Extent[i + 1]),
                      len = UDFGetMappingLength(&(Extent[i + 1])));
        NewExtent[i].extLocation = Extent[i].extLocation;
        NewExtent[i].extLength = (Length + BS - 1) & ~(BS - 1);
        NewExtent[i + 1].extLength = Extent[i].extLength - NewExtent[i].extLength;
        NewExtent[i + 1].extLocation = Extent[i].extLocation + (NewExtent[i].extLength >> BSh);
        ASSERT(!(NewExtent[i + 1].extLength >> 30));
        NewExtent[i + 1].extLength |= (EXTENT_NOT_RECORDED_ALLOCATED << 30);
        AdPrint(("Alloc->Rec (4) new %x\n", NewExtent));
    }

    //ASSERT(check_size == UDFGetExtentLength(Extent));
    //ASSERT(!(check_size & (LBS-1)));

    AdPrint(("Free Extent %x (new %x)\n", Extent, NewExtent));
    MyFreePool__(Extent);
    ExtInfo->Modified = TRUE;
    ExtInfo->Mapping = NewExtent;
    if (TryPack)
        UDFPackMapping(Vcb, ExtInfo);
#ifdef UDF_DBG
    ASSERT(check_size == UDFGetExtentLength(ExtInfo->Mapping));
    ASSERT(!(check_size & (LBS - 1)));
#endif

    AdPrint(("Alloc->Rec: ExtInfo %x, Extent %x\n", ExtInfo, ExtInfo->Mapping));

    return STATUS_SUCCESS;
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
    uint32 i, len, /*lba,*/ d, l, BOffs, j;
    PEXTENT_MAP Extent = ExtInfo->Mapping; // Extent array
    PEXTENT_MAP NewExtent;
    //    uint32 BS = Vcb->BlockSize;
    uint32 BSh = Vcb->SectorShift;
    NTSTATUS status;
    EXTENT_INFO TmpExtInf = {0};
    SIZE_T aLen, sLen;
    SIZE_T LBS = Vcb->SectorSize;
    // I don't know what else comment can be added here.
    // Just belive that it works
    /*lba = */
#ifndef ALLOW_SPARSE
    BrutePoint();
#endif
    AdPrint(("Not->Alloc  ExtInfo %x, Extent %x\n", ExtInfo, Extent));
    UDFExtentOffsetToLba(Vcb, ExtInfo->Mapping, Offset, NULL, NULL, NULL, &i);
    if (i == (ULONG)-1)
        return STATUS_INVALID_PARAMETER;
    if ((Extent[i].extLength >> 30) != EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        return STATUS_SUCCESS;

    uint32 PartNum = UDFGetRefPartNumByPhysLba(Vcb, Extent[0].extLocation);
    BOffs = (uint32)(Offset >> BSh);
    // length of existing Not-Alloc-Not-Rec frag
    sLen = (((((uint32)Offset) & (LBS - 1)) + Length + LBS - 1) & ~(LBS - 1)) >> BSh;
    // required allocation length increment (in bytes)
    aLen = (uint32)(((Offset + Length + LBS - 1) & ~((ULONGLONG)LBS - 1)) -
                    (Offset & ~((ULONGLONG)LBS - 1)));

    // try to extend previous frag or allocate space _after_ it to
    // avoid backward seeks, if previous frag is not Not-Rec-Not-Alloc
    if (i && ((Extent[i - 1].extLength >> 30) != EXTENT_NOT_RECORDED_NOT_ALLOCATED))
    {
        status =
            UDFAllocFreeExtent(IrpContext,
                               Vcb,
                               aLen,
                               Extent[i - 1].extLocation +
                                   ((Extent[i - 1].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh),
                               min(UDFPartEnd(Vcb, PartNum),
                                   Extent[i - 1].extLocation +
                                       ((Extent[i - 1].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh) +
                                       sLen),
                               &TmpExtInf,
                               ExtInfo->Flags /*& EXTENT_FLAG_ALLOC_MASK*/);
        if (status == STATUS_DISK_FULL)
            // if there are not enough free blocks after that frag...
            goto try_alloc_anywhere;
    }
    else
    {
    try_alloc_anywhere:
        // ... try to alloc required disk space anywhere
        status = UDFAllocFreeExtent(IrpContext,
                                    Vcb,
                                    aLen,
                                    UDFPartStart(Vcb, PartNum),
                                    UDFPartEnd(Vcb, PartNum),
                                    &TmpExtInf,
                                    ExtInfo->Flags /*& EXTENT_FLAG_ALLOC_MASK*/);
    }
    // check for successfull allocation
    if (!NT_SUCCESS(status))
    {
        AdPrint(("Not->Alloc  no free\n"));
        if (TmpExtInf.Mapping)
            MyFreePool__(TmpExtInf.Mapping);
        return status;
    }
    // get number of frags in allocated block
    d = (UDFGetMappingLength(TmpExtInf.Mapping) / sizeof(EXTENT_MAP)) - 1;
    // calculate number of existing blocks before the frag to be changed
    l = 0;
    for (j = 0; j < i; j++)
    {
        l += (uint32)((Extent[j].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh);
    }
    // and now just update mapping...
    if ((l == BOffs) && (((Extent[j].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh) == sLen))
    {
        // xxxxxx ->  RRRRRR
        // (d-1) - since we have to replace the last fragment of Extent
        // with one or more fragments of TmpExtInf.Mapping.
        NewExtent = (PEXTENT_AD)MyAllocatePool__(NonPagedPool,
                                                 UDFGetMappingLength(Extent) +
                                                     (d - 1) * sizeof(EXTENT_MAP));
        if (!NewExtent)
        {
            MyFreePool__(TmpExtInf.Mapping);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlCopyMemory((int8 *)NewExtent, (int8 *)Extent, i * sizeof(EXTENT_MAP));
        RtlCopyMemory((int8 *)&(NewExtent[i]), (int8 *)(TmpExtInf.Mapping), d * sizeof(EXTENT_MAP));
        RtlCopyMemory((int8 *)&(NewExtent[i + d]),
                      (int8 *)&(Extent[i + 1]),
                      len = UDFGetMappingLength(&(Extent[i + 1])));
        AdPrint(("Not->Alloc (1) new %x\n", NewExtent));
    }
    else if (l < BOffs)
    {
        // .ExtLength, BOffs & l are already aligned...
        if ((((Extent[i].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh) - (BOffs - l)) > sLen)
        {
            // xxxxxx ->  xxRRxx
            NewExtent = (PEXTENT_AD)MyAllocatePool__(NonPagedPool,
                                                     UDFGetMappingLength(Extent) +
                                                         (d + 1) * sizeof(EXTENT_MAP));
            if (!NewExtent)
            {
                MyFreePool__(TmpExtInf.Mapping);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            RtlCopyMemory((int8 *)NewExtent, (int8 *)Extent, i * sizeof(EXTENT_MAP));
            RtlCopyMemory((int8 *)&(NewExtent[i + 1]),
                          (int8 *)(TmpExtInf.Mapping),
                          d * sizeof(EXTENT_MAP));
            RtlCopyMemory((int8 *)&(NewExtent[i + d + 2]),
                          (int8 *)&(Extent[i + 1]),
                          len = UDFGetMappingLength(&(Extent[i + 1])));
            NewExtent[i].extLocation = 0;
            NewExtent[i].extLength = (BOffs - l) << BSh;
            NewExtent[i + d + 1].extLength = Extent[i].extLength - NewExtent[i].extLength - aLen;
            NewExtent[i + d + 1].extLocation = 0;
            NewExtent[i].extLength |= (EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
            NewExtent[i + d + 1].extLength |= (EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
            AdPrint(("Not->Alloc (2) new %x\n", NewExtent));
        }
        else
        {
            // xxxxxx ->  xxRRRR
            NewExtent =
                (PEXTENT_AD)MyAllocatePool__(NonPagedPool,
                                             UDFGetMappingLength(Extent) + d * sizeof(EXTENT_MAP));
            if (!NewExtent)
            {
                MyFreePool__(TmpExtInf.Mapping);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            RtlCopyMemory((int8 *)NewExtent, (int8 *)Extent, i * sizeof(EXTENT_MAP));
            RtlCopyMemory((int8 *)&(NewExtent[i + 1]),
                          (int8 *)(TmpExtInf.Mapping),
                          d * sizeof(EXTENT_MAP));
            RtlCopyMemory((int8 *)&(NewExtent[i + d + 1]),
                          (int8 *)&(Extent[i + 1]),
                          len = UDFGetMappingLength(&(Extent[i + 1])));
            NewExtent[i].extLocation = 0;
            NewExtent[i].extLength = (BOffs - l) << BSh;
            NewExtent[i].extLength |= (EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
            AdPrint(("Not->Alloc (3) new %x\n", NewExtent));
        }
    }
    else
    {
        // xxxxxx ->  RRRRxx
        NewExtent =
            (PEXTENT_AD)MyAllocatePool__(NonPagedPool,
                                         UDFGetMappingLength(Extent) + d * sizeof(EXTENT_MAP));
        if (!NewExtent)
        {
            MyFreePool__(TmpExtInf.Mapping);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlCopyMemory((int8 *)NewExtent, (int8 *)Extent, i * sizeof(EXTENT_MAP));
        RtlCopyMemory((int8 *)&(NewExtent[i]), (int8 *)(TmpExtInf.Mapping), d * sizeof(EXTENT_MAP));
        RtlCopyMemory((int8 *)&(NewExtent[i + d + 1]),
                      (int8 *)&(Extent[i + 1]),
                      len = UDFGetMappingLength(&(Extent[i + 1])));
        NewExtent[i + d].extLength = (Extent[i].extLength & UDF_EXTENT_LENGTH_MASK) - aLen;
        NewExtent[i + d].extLocation = 0;
        NewExtent[i + d].extLength |= (EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
        AdPrint(("Not->Alloc (4) new %x\n", NewExtent));
    }

    AdPrint(
        ("Free Extent %x, TmpExtInf.Mapping, (new %x)\n", Extent, TmpExtInf.Mapping, NewExtent));
    MyFreePool__(Extent);
    MyFreePool__(TmpExtInf.Mapping);
    ExtInfo->Modified = TRUE;
    ExtInfo->Mapping = NewExtent;

    AdPrint(("Not->Alloc: ExtInfo %x, Extent %x\n", ExtInfo, ExtInfo->Mapping));

    return STATUS_SUCCESS;
} // end UDFMarkNotAllocatedAsAllocated()

//#if 0
/*
    This routine rebuilds mapping on write zero attempts to
    Alloc-Not-Rec area.
    Here we assume that required area lays in a single frag.
 */
NTSTATUS
UDFMarkAllocatedAsNotXXX(IN PVCB Vcb,
                         IN int64 Offset,
                         IN uint32 Length,
                         IN PEXTENT_INFO ExtInfo, // Extent array
                         IN BOOLEAN Deallocate)
{
    uint32 i, len, /*lba, d,*/ l, BOffs, j;
    PEXTENT_MAP Extent = ExtInfo->Mapping; // Extent array
    PEXTENT_MAP NewExtent;
    //    EXTENT_MAP TmpExtent;
    //    uint32 BS = Vcb->BlockSize;
    uint32 BSh = Vcb->SectorShift;
    //    NTSTATUS status;
    EXTENT_INFO TmpExtInf;
    uint32 aLen, sLen;
    uint32 flags;
    uint32 target_flags =
        Deallocate ? EXTENT_NOT_RECORDED_NOT_ALLOCATED : EXTENT_NOT_RECORDED_ALLOCATED;
    SIZE_T LBS = Vcb->SectorSize;
    EXTENT_MAP DeadMapping[2];
    // I don't know what else comment can be added here.
    // Just belive that it works
    /*lba = */
#ifndef ALLOW_SPARSE
    if (Deallocate)
    {
        BrutePoint();
    }
#endif

    AdPrint(("Alloc->Not ExtInfo %x, Extent %x\n", ExtInfo, Extent));

    DeadMapping[0].extLocation =
        UDFExtentOffsetToLba(Vcb, ExtInfo->Mapping, Offset, NULL, NULL, NULL, &i);
    if (i == (ULONG)-1)
    {
        BrutePoint();
        return STATUS_INVALID_PARAMETER;
    }
    DeadMapping[0].extLength = Extent[i].extLength;
    DeadMapping[1].extLocation = DeadMapping[1].extLength = 0;
    TmpExtInf.Mapping = (PEXTENT_MAP)&DeadMapping;
    TmpExtInf.Offset = 0;
    TmpExtInf.Length = Extent[i].extLength & UDF_EXTENT_LENGTH_MASK;

    flags = Extent[i].extLength >> 30;
    if (flags == target_flags)
        return STATUS_SUCCESS;

    //    uint32 PartNum = UDFGetRefPartNumByPhysLba(Vcb, Extent[0].extLocation);
    BOffs = (uint32)(Offset >> BSh);
    // length of existing Alloc-(Not-)Rec frag (in sectors)
    sLen = (((((uint32)Offset) & (LBS - 1)) + Length + LBS - 1) & ~(LBS - 1)) >> BSh;
    // required deallocation length increment (in bytes)
    aLen = (uint32)(((Offset + Length + LBS - 1) & ~((ULONGLONG)LBS - 1)) -
                    (Offset & ~((ULONGLONG)LBS - 1)));

    l = 0;
    for (j = 0; j < i; j++)
    {
        l += (uint32)((Extent[j].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh);
    }
    flags <<= 30;
    if ((l == BOffs) && (((Extent[j].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh) == sLen))
    {
        // xxxxxx ->  RRRRRR
        Extent[i].extLocation = 0;
        Extent[i].extLength = (Extent[i].extLength & UDF_EXTENT_LENGTH_MASK) | flags;
        NewExtent = Extent;
        Extent = NULL;
        AdPrint(("Alloc->Not (1) NewExtent = Extent = %x\n", NewExtent));
    }
    else if (l < BOffs)
    {
        // .ExtLength, BOffs & l are already aligned...
        if ((((Extent[i].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh) - (BOffs - l)) > sLen)
        {
            // xxxxxx ->  xxRRxx
            NewExtent =
                (PEXTENT_MAP)MyAllocatePool__(NonPagedPool,
                                              UDFGetMappingLength(Extent) + 2 * sizeof(EXTENT_MAP));
            if (!NewExtent)
            {
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            RtlCopyMemory((int8 *)NewExtent, (int8 *)Extent, i * sizeof(EXTENT_MAP));
            RtlCopyMemory((int8 *)&(NewExtent[i + 3]),
                          (int8 *)&(Extent[i + 1]),
                          len = UDFGetMappingLength(&(Extent[i + 1])));
            NewExtent[i].extLength = (BOffs - l) << BSh;
            NewExtent[i].extLength |= flags;
            NewExtent[i + 1].extLocation = 0;
            NewExtent[i + 1].extLength = aLen | (target_flags << 30);
            NewExtent[i + 2].extLength = (Extent[i].extLength & UDF_EXTENT_LENGTH_MASK) -
                                         (NewExtent[i].extLength & UDF_EXTENT_LENGTH_MASK) - aLen;
            NewExtent[i + 2].extLocation =
                Extent[i].extLocation + (NewExtent[i + 2].extLength >> BSh);
            NewExtent[i + 2].extLength |= flags;
            AdPrint(("Alloc->Not (2) new %x\n", NewExtent));
        }
        else
        {
            // xxxxxx ->  xxRRRR
            NewExtent =
                (PEXTENT_MAP)MyAllocatePool__(NonPagedPool,
                                              UDFGetMappingLength(Extent) + sizeof(EXTENT_MAP));
            if (!NewExtent)
            {
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            RtlCopyMemory((int8 *)NewExtent, (int8 *)Extent, i * sizeof(EXTENT_MAP));
            RtlCopyMemory((int8 *)&(NewExtent[i + 2]),
                          (int8 *)&(Extent[i + 1]),
                          len = UDFGetMappingLength(&(Extent[i + 1])));
            NewExtent[i].extLength = ((BOffs - l) << BSh) | flags;
            NewExtent[i + 1].extLocation = 0;
            NewExtent[i + 1].extLength = aLen | (target_flags << 30);
            AdPrint(("Alloc->Not (3) new %x\n", NewExtent));
        }
    }
    else
    {
        // xxxxxx ->  RRRRxx
        NewExtent = (PEXTENT_MAP)MyAllocatePool__(NonPagedPool,
                                                  UDFGetMappingLength(Extent) + sizeof(EXTENT_MAP));
        if (!NewExtent)
        {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlCopyMemory((int8 *)NewExtent, (int8 *)Extent, i * sizeof(EXTENT_MAP));
        RtlCopyMemory((int8 *)&(NewExtent[i + 2]),
                      (int8 *)&(Extent[i + 1]),
                      len = UDFGetMappingLength(&(Extent[i + 1])));
        NewExtent[i + 1].extLength = (Extent[i].extLength & UDF_EXTENT_LENGTH_MASK) - aLen;
        NewExtent[i + 1].extLength |= flags;
        NewExtent[i].extLocation = 0;
        NewExtent[i].extLength = aLen | (target_flags << 30);
        AdPrint(("Alloc->Not (4) new %x\n", NewExtent));
    }

    if (Deallocate)
        UDFMarkSpaceAsXXX(Vcb, (-1), TmpExtInf.Mapping, AS_DISCARDED); // mark as free

    ExtInfo->Modified = TRUE;
    ExtInfo->Mapping = NewExtent;

    AdPrint(("Alloc->Not: ExtInfo %x, Extent %x\n", ExtInfo, ExtInfo->Mapping));

    if (Extent)
    {
        AdPrint(("Alloc->Not kill %x\n", Extent));
        MyFreePool__(Extent);
    }
    else
    {
        AdPrint(("Alloc->Not keep %x\n", Extent));
    }

    return STATUS_SUCCESS;
} // end UDFMarkAllocatedAsNotXXX()
//#endif //0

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
    SIZE_T lim;
    int64 l;
    NTSTATUS status;
    EXTENT_INFO TmpExtInf;
    UDF_DATA_EXTENT_INFO CachedExt;
    EXTENT_MAP TmpMapping[2];
    uint32 s, pe, BSh;
    SIZE_T req_s;
    int64 RequestedLength = Length;
    SIZE_T LBS = Vcb->SectorSize;
    BSh = Vcb->SectorShift;
    uint32 MaxGrow = ALIGN_DOWN_BY(UDF_EXTENT_LENGTH_MASK, LBS);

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
    if (ExtInfo->Offset)
    {
        if (ExtInfo->Offset + Length <= LBS &&
            (!AlwaysInIcb || UDFGetExtentLength(ExtInfo->Mapping) <= LBS))
        {
            ExtPrint(("Resize IN-ICB\n"));
            ExtInfo->Length = Length;
            return STATUS_SUCCESS;
        }
        if (!AlwaysInIcb)          // simulate unused 1st sector in extent
            ExtInfo->Offset = LBS; // it'll be truncated later
        Length += ExtInfo->Offset; // convert to real offset in extent
    }
    lba = UDFExtentOffsetToLba(Vcb, ExtInfo->Mapping, Length, NULL, NULL, &flags, &i);
    /* Both logical lengths exclude the FE-relative Offset. In particular,
     * shrinking a staged AD chain must release its unreferenced tail rather
     * than take the growth path after Length was converted to a map offset.
     * An AD chain returning inside the FE also reaches the truncation below. */
    if (ExtInfo->Length < RequestedLength)
    {
        // increase extent
        if (NT_SUCCESS(UDFGetCachedAllocation(Vcb,
                                              ExtInfo->Mapping[0].extLocation,
                                              &CachedExt,
                                              NULL,
                                              UDF_PREALLOC_CLASS_DIR)))
        {
            AdPrint(("Resize found cached(1)\n"));
            RtlZeroMemory(&TmpExtInf, sizeof(TmpExtInf));
            TmpExtInf.Offset = CachedExt.Offset;
            TmpExtInf.Length = CachedExt.Length;
            TmpExtInf.Modified = CachedExt.Modified;
            TmpExtInf.Flags = CachedExt.Flags;
            TmpExtInf.Mapping = UDFDataExtentToMapping(&CachedExt);
            if (!TmpExtInf.Mapping)
            {
                UDFMarkExtentTreeSpace(Vcb, &CachedExt.Mapping, AS_DISCARDED);
                UDFDataExtentDestroy(&CachedExt);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            UDFDataExtentDestroy(&CachedExt);
            ExtInfo->Mapping = UDFMergeMappings(ExtInfo->Mapping, TmpExtInf.Mapping);
            MyFreePool__(TmpExtInf.Mapping);
        }
        if ((l = UDFGetExtentLength(ExtInfo->Mapping)) >= Length)
        {
            // we have enough space inside extent
            ExtInfo->Length = Length;
            AdPrint(("Resize do nothing (1)\n"));
        }
        else /*if (lba == LBA_OUT_OF_EXTENT)*/
        {

            Length -= ExtInfo->Offset;
            if (/*Length && l &&*/ (l % MaxGrow) && (Length - 1) / MaxGrow != (l - 1) / MaxGrow)
            {
                AdPrint(("Crossing MAX_FRAG boundary...\n"));
                int64 l2 = ((l - 1) / MaxGrow + 1) * MaxGrow;
                status = UDFResizeExtent(IrpContext, Vcb, PartNum, l2, AlwaysInIcb, ExtInfo);
                if (!NT_SUCCESS(status))
                {
                    UDFPrint(("Sub-call to UDFResizeExtent() failed (%x)\n", status));
                    return status;
                }
                l = ExtInfo->Length;
                ASSERT(l == l2);
            }
            while ((Length - l) > MaxGrow)
            {
                status =
                    UDFResizeExtent(IrpContext, Vcb, PartNum, l + MaxGrow, AlwaysInIcb, ExtInfo);
                if (!NT_SUCCESS(status))
                {
                    UDFPrint(("Sub-call (2) to UDFResizeExtent() failed (%x)\n", status));
                    return status;
                }
                l = ExtInfo->Length;
            }
            Length += ExtInfo->Offset;
            // at first, try to resize existing frag
#ifndef UDF_ALLOW_FRAG_AD
            i = UDFGetMappingLength(ExtInfo->Mapping);
            if (i > (LBS - sizeof(EXTENDED_FILE_ENTRY)))
            {
                // this is very important check since we will not
                // be able to _record_ too long AllocDesc because of
                // some DEMO limitations in UDFBuildXXXAllocDescs()
                AdPrint(("  DISK_FULL\n"));
                return STATUS_DISK_FULL;
            }
            i /= sizeof(EXTENT_MAP);
#else  //UDF_ALLOW_FRAG_AD
            i = UDFGetMappingLength(ExtInfo->Mapping) / sizeof(EXTENT_MAP);
#endif //UDF_ALLOW_FRAG_AD
#ifdef ALLOW_SPARSE
            if (!AlwaysInIcb && !(ExtInfo->Offset) && (Length - l >= (Vcb->SparseThreshold << BSh)))
            {
                // last frag will be Not-Alloc-Not-Rec...
                AdPrint(("Resize sparse (2)\n"));
                RtlZeroMemory(&TmpExtInf, sizeof(EXTENT_INFO));
                TmpExtInf.Mapping = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                                                     sizeof(EXTENT_MAP) * 2,
                                                                     MEM_EXTMAP_TAG);
                if (!TmpExtInf.Mapping)
                    return STATUS_INSUFFICIENT_RESOURCES;
                TmpExtInf.Mapping[0].extLength = (((uint32)(Length - l) + LBS - 1) & ~(LBS - 1)) |
                                                 (EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
                TmpExtInf.Mapping[0].extLocation = // 0;
                    TmpExtInf.Mapping[1].extLength = TmpExtInf.Mapping[1].extLocation = 0;
                l = Length;
                ExtInfo->Mapping = UDFMergeMappings(ExtInfo->Mapping, TmpExtInf.Mapping);
                MyFreePool__(TmpExtInf.Mapping);
            }
            else
#endif //ALLOW_SPARSE                                                                              \
    // allocate some sectors
                if (i > 1 && !(ExtInfo->Offset))
                {
                    i -= 2;
                    // check if Not-Alloc-Not-Rec at the end of mapping
                    if ((uint32)Length - (uint32)l +
                            (ExtInfo->Mapping[i].extLength & UDF_EXTENT_LENGTH_MASK) >
                        MaxGrow)
                    {
                        // do nothing, but jump directly to allocator
                    }
                    else if ((ExtInfo->Mapping[i].extLength >> 30) ==
                             EXTENT_NOT_RECORDED_NOT_ALLOCATED)
                    {
                        AdPrint(("Resize grow sparse (3)\n"));
                        ExtInfo->Mapping[i].extLength +=
                            (((uint32)Length - (uint32)l + LBS - 1) & ~(LBS - 1));
                        l = Length;
                        // check if Alloc-Not-Rec at the end of mapping
                    }
                    else if ((ExtInfo->Mapping[i].extLength >> 30) == EXTENT_NOT_RECORDED_ALLOCATED)
                    {
                        AdPrint(("Resize grow Not-Rec (3)\n"));
                        // current length of last frag
                        s = ((ExtInfo->Mapping[i].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh);
                        // prefered location of the next frag
                        lba = ExtInfo->Mapping[i].extLocation + s;
                        pe = UDFPartEnd(Vcb, PartNum);
                        // maximum frag length
                        lim = ALIGN_DOWN_BY(UDF_EXTENT_LENGTH_MASK, LBS) >> BSh;
                        // required last extent length
                        req_s = s + (uint32)((((Length + LBS - 1) & ~((ULONGLONG)LBS - 1)) -
                                              ((l + LBS - 1) & ~((ULONGLONG)LBS - 1))) >>
                                             BSh);
                        if (lim > req_s)
                        {
                            lim = req_s;
                        }
                        UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
                        /*                    if ((ExtInfo->Flags & EXTENT_FLAG_SEQUENTIAL) &&
                       ((Length & ~(PS-1)) > (l & ~(PS-1))) &&
                       TRUE) {
                        status = UDFResizeExtent(Vcb, PartNum, l+MaxGrow, AlwaysInIcb, ExtInfo);
                    }*/
                        // how many sectors we should add
                        req_s = lim - s;
                        ASSERT(req_s);
                        // Convert PSN to LBN for bitmap access
                        {
                            uint32 _lbn = lba - Vcb->Partitions[0].PartitionRoot;
                            uint32 _pe_lbn = pe - Vcb->Partitions[0].PartitionRoot;
                            BOOLEAN _free;
                            if (Vcb->BitmapFcb)
                            {
                                _free = (lba < pe) && UDFIsBitmapBitFree(Vcb, _lbn);
                                if (_free)
                                    s += UDFGetCachedBitmapLen(Vcb,
                                                               _lbn,
                                                               min(_pe_lbn, _lbn + req_s));
                            }
                            else
                            {
                                _free = (lba < pe) && UDFGetFreeBit(Vcb->FSBM_Bitmap, _lbn);
                                if (_free)
                                    s += UDFGetBitmapLen((uint32 *)(Vcb->FSBM_Bitmap),
                                                         _lbn,
                                                         min(_pe_lbn, _lbn + req_s));
                            }
                        }
                        if (s == lim)
                        {
                            // we can just increase the last frag
                            AdPrint(("Resize grow last Not-Rec (4)\n"));
                            ExtInfo->Mapping[i].extLength =
                                (lim << BSh) | (EXTENT_NOT_RECORDED_ALLOCATED << 30);
                            l = Length;
                            UDFMarkSpaceAsXXXNoProtect(Vcb,
                                                       0,
                                                       &(ExtInfo->Mapping[i]),
                                                       AS_USED); // mark as used
                        }
                        else
                        {
                            /* The old FE can still point at this allocated,
                         * unrecorded extent.  Do not make its blocks
                         * reusable before the replacement FE is durable.
                         * Append the missing space below instead. */
                            AdPrint(("Resize keep last Not-Rec (5)\n"));
                        }
                        UDFCheckSpaceAllocation(Vcb, 0, ExtInfo->Mapping, AS_USED); // check if used
                        UDFReleaseResource(&(Vcb->BitMapResource1));
                        // check if Alloc-Rec
                    }
                    else
                    {
                        // current length of last frag
                        s = ((ExtInfo->Mapping[i].extLength & UDF_EXTENT_LENGTH_MASK) >> BSh);
                        // prefered location of the next frag
                        lba = ExtInfo->Mapping[i].extLocation + s;
                        pe = UDFPartEnd(Vcb, PartNum);
                        // maximum frag length
                        lim = ALIGN_DOWN_BY(UDF_EXTENT_LENGTH_MASK, LBS) >> BSh;
                        // required last extent length
                        req_s = s + (uint32)((((Length + LBS - 1) & ~((ULONGLONG)LBS - 1)) -
                                              ((l + LBS - 1) & ~((ULONGLONG)LBS - 1))) >>
                                             BSh);
                        if (lim > req_s)
                        {
                            lim = req_s;
                        }
                        //                    s=0;
                        // how many sectors we should add
                        req_s = lim - s;
                        if (req_s)
                        {
                            uint32 d = 0;

                            UDFAcquireResourceExclusive(&(Vcb->BitMapResource1), TRUE);
                            //ASSERT(req_s);
                            // Convert PSN to LBN for bitmap access
                            {
                                uint32 _lbn = lba - Vcb->Partitions[0].PartitionRoot;
                                uint32 _pe_lbn = pe - Vcb->Partitions[0].PartitionRoot;
                                BOOLEAN _free;
                                if (Vcb->BitmapFcb)
                                {
                                    _free = (lba < pe) && UDFIsBitmapBitFree(Vcb, _lbn);
                                    if (_free)
                                        s += (d = (ULONG)UDFGetCachedBitmapLen(Vcb,
                                                                               _lbn,
                                                                               min(_pe_lbn,
                                                                                   _lbn + req_s)));
                                }
                                else
                                {
                                    _free = (lba < pe) && UDFGetFreeBit(Vcb->FSBM_Bitmap, _lbn);
                                    if (_free)
                                        s += (d = (ULONG)
                                                  UDFGetBitmapLen((uint32 *)(Vcb->FSBM_Bitmap),
                                                                  _lbn,
                                                                  min(_pe_lbn, _lbn + req_s)));
                                }
                            }

                            if (s == lim)
                            {
                                AdPrint(("Resize grow last Rec (6)\n"));
                                // we can just increase last frag
                                TmpMapping[0].extLength = req_s << BSh;
                                TmpMapping[0].extLocation = lba;
                                TmpMapping[1].extLength = TmpMapping[1].extLocation = 0;
                                UDFMarkSpaceAsXXXNoProtect(Vcb,
                                                           0,
                                                           &TmpMapping[0],
                                                           AS_USED); // mark as used
                                l += (s << BSh) -
                                     (ExtInfo->Mapping[i].extLength & UDF_EXTENT_LENGTH_MASK);
                                ExtInfo->Mapping[i].extLength =
                                    (ExtInfo->Mapping[i].extLength & UDF_EXTENT_FLAG_MASK) |
                                    (s << BSh);
                            }
                            else if (d)
                            {
                                AdPrint(("Resize part-grow last Rec (6)\n"));
                                // increase last frag, then alloc rest
                                TmpMapping[0].extLength = d << BSh;
                                TmpMapping[0].extLocation = lba;
                                TmpMapping[1].extLength = TmpMapping[1].extLocation = 0;
                                UDFMarkSpaceAsXXXNoProtect(Vcb,
                                                           0,
                                                           &TmpMapping[0],
                                                           AS_USED); // mark as used
                                l += (s << BSh) -
                                     (ExtInfo->Mapping[i].extLength & UDF_EXTENT_LENGTH_MASK);
                                ExtInfo->Mapping[i].extLength =
                                    (ExtInfo->Mapping[i].extLength & UDF_EXTENT_FLAG_MASK) |
                                    (s << BSh);
                            }
                            else
                            {
                                AdPrint(("Can't grow last Rec (6)\n"));
                            }
                            UDFReleaseResource(&(Vcb->BitMapResource1));
                        }
                        else
                        {
                            AdPrint(("Max frag length reached (6)\n"));
                        }
                    }
                }
            if (l < Length)
            {
                // we get here if simple increasing of the last frag failed
                AdPrint(("Resize add new frag (7)\n"));
                if (l < LBS && Length >= LBS &&
                    (ExtInfo->Flags & EXTENT_FLAG_ALLOC_MASK) == EXTENT_FLAG_ALLOC_SEQUENTIAL)
                {
                    AdPrint(("Resize tune for SEQUENTIAL i/o\n"));
                }
                status = UDFAllocFreeExtent(IrpContext,
                                            Vcb,
                                            Length - l,
                                            UDFPartStart(Vcb, PartNum),
                                            UDFPartEnd(Vcb, PartNum),
                                            &TmpExtInf,
                                            ExtInfo->Flags /*& EXTENT_FLAG_ALLOC_MASK*/);
                if (!NT_SUCCESS(status))
                {
                    UDFPrint(("UDFResizeExtent: UDFAllocFreeExtent() failed (%x)\n", status));
                    return status;
                }
                ExtInfo->Mapping = UDFMergeMappings(ExtInfo->Mapping, TmpExtInf.Mapping);
                MyFreePool__(TmpExtInf.Mapping);
            }
            UDFPackMapping(Vcb, ExtInfo);
        }
    }
    else if (Length)
    {
        // decrease extent
        AdPrint(("Resize cut (8)\n"));
        lba = UDFExtentOffsetToLba(Vcb, ExtInfo->Mapping, Length - 1, NULL, &lim, &flags, &i);
        i++;
        ASSERT(lba != LBA_OUT_OF_EXTENT);
        ASSERT(lba != LBA_NOT_ALLOCATED);
        ASSERT(i);
        if (ExtInfo->Mapping[i].extLength)
        {
            UDFCheckSpaceAllocation(Vcb, 0, &(ExtInfo->Mapping[i]), AS_USED); // check if used
            if (!ExtInfo->Offset && (ExtInfo->Flags & EXTENT_FLAG_PREALLOCATED))
            {

                AdPrint(("Resize try save cutted (8)\n"));
                s = UDFGetMappingLength(&(ExtInfo->Mapping[i]));

                RtlZeroMemory(&TmpExtInf, sizeof(TmpExtInf));
                TmpExtInf.Mapping =
                    (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, s, MEM_EXTMAP_TAG);
                if (TmpExtInf.Mapping)
                {
                    UDF_DATA_EXTENT_INFO CachedExt = {0};
                    NTSTATUS CacheStatus;

                    RtlCopyMemory(TmpExtInf.Mapping, &(ExtInfo->Mapping[i]), s);
                    CachedExt.Offset = TmpExtInf.Offset;
                    CachedExt.Length = TmpExtInf.Length;
                    CachedExt.Modified = TmpExtInf.Modified;
                    CachedExt.Flags = TmpExtInf.Flags;
                    CacheStatus = UDFDataExtentSetMapping(&CachedExt, TmpExtInf.Mapping);
                    if (NT_SUCCESS(CacheStatus))
                    {
                        CacheStatus = UDFStoreCachedAllocation(Vcb,
                                                               ExtInfo->Mapping[0].extLocation,
                                                               &CachedExt,
                                                               0,
                                                               UDF_PREALLOC_CLASS_DIR);
                    }
                    UDFDataExtentDestroy(&CachedExt);
                    MyFreePool__(TmpExtInf.Mapping);
                    TmpExtInf.Mapping = NULL;
                    AdPrint(("Resize save cutted (8)\n"));
                    if (NT_SUCCESS(CacheStatus))
                    {
                        ExtInfo->Mapping[i].extLength = 0;
                        ExtInfo->Mapping[i].extLocation = 0;
                        goto tail_cached;
                    }
                }
            }
            UDFMarkSpaceAsXXX(Vcb, 0, &(ExtInfo->Mapping[i]), AS_DISCARDED); // mark as free
        tail_cached:;
        }
        if ((lim - 1 >= LBS) && (flags != EXTENT_NOT_RECORDED_NOT_ALLOCATED))
        {
            AdPrint(("i=%x, lba=%x, len=%x\n", i, lba, lim));
            ASSERT(lim);
            //            BrutePoint();
            EXTENT_MAP ClrMap[2];

            ClrMap[0].extLength = ALIGN_DOWN_BY(lim - 1, LBS);
            s = (ExtInfo->Mapping[i - 1].extLength - ClrMap[0].extLength) & UDF_EXTENT_LENGTH_MASK;
            ClrMap[0].extLocation = ExtInfo->Mapping[i - 1].extLocation + (s >> BSh);
            ClrMap[1].extLength = ClrMap[1].extLocation = 0;
            ASSERT((ExtInfo->Mapping[i].extLocation < ClrMap[0].extLocation) ||
                   (ExtInfo->Mapping[i].extLocation >=
                    (ClrMap[0].extLocation + (ClrMap[0].extLength >> BSh))));
            UDFCheckSpaceAllocation(Vcb, 0, (PEXTENT_MAP)(&ClrMap), AS_USED); // check if used
            UDFMarkSpaceAsXXX(Vcb, 0, (PEXTENT_MAP)(&ClrMap), AS_DISCARDED);  // mark as free
            ExtInfo->Mapping[i - 1].extLength = s | (flags << 30);
        }

        s = UDFGetMappingLength(ExtInfo->Mapping);
        if (!MyReallocPool__((int8 *)(ExtInfo->Mapping),
                             s,
                             (int8 **)&(ExtInfo->Mapping),
                             (i + 1) * sizeof(EXTENT_MAP)))
        {
            // This must never happen on truncate !!!
            AdPrint(("ResizeExtent: MyReallocPool__(8) failed\n"));
        }
        ExtInfo->Mapping[i].extLength = ExtInfo->Mapping[i].extLocation = 0;
    }
    else
    {
        AdPrint(("Resize zero (9)\n"));
        ASSERT(!ExtInfo->Offset);
        UDFMarkSpaceAsXXX(Vcb, 0, ExtInfo->Mapping, AS_DISCARDED); // mark as free
        s = UDFGetMappingLength(ExtInfo->Mapping);
        if (!MyReallocPool__((int8 *)(ExtInfo->Mapping),
                             s,
                             (int8 **)&(ExtInfo->Mapping),
                             2 * sizeof(EXTENT_MAP)))
        {
            // This must never happen on truncate !!!
            AdPrint(("ResizeExtent: MyReallocPool__(9) failed\n"));
        }
        ExtInfo->Mapping[0].extLength = LBS | ((uint32)EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
        ExtInfo->Mapping[0].extLocation = ExtInfo->Mapping[1].extLength =
            ExtInfo->Mapping[1].extLocation = 0;
    }
    if (ExtInfo->Offset)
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
            if (!MyReallocPool__((int8 *)(ExtInfo->Mapping),
                                 s,
                                 (int8 **)&(ExtInfo->Mapping),
                                 s - sizeof(EXTENT_MAP)))
            {
                // This must never happen on truncate !!!
                AdPrint(("ResizeExtent: MyReallocPool__(10) failed\n"));
            }
            Length -= ExtInfo->Offset;
            ExtInfo->Offset = 0;
        }
        else
        {
            Length -= ExtInfo->Offset; // back to in-icb
        }
    }
    ExtInfo->Length = Length;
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

NTSTATUS
UDFResizeDataExtent(IN PIRP_CONTEXT IrpContext,
                    IN PVCB Vcb,
                    IN uint32 PartNum,
                    IN int64 Length,
                    IN BOOLEAN AlwaysInIcb,
                    IN OUT PUDF_DATA_EXTENT_INFO ExtInfo)
{
    EXTENT_INFO LegacyInfo = {0};
    NTSTATUS Status, MapStatus;

    LegacyInfo.Mapping = UDFDataExtentToMapping(ExtInfo);
    if (!LegacyInfo.Mapping)
        return STATUS_INSUFFICIENT_RESOURCES;
    LegacyInfo.Offset = ExtInfo->Offset;
    LegacyInfo.Length = ExtInfo->Length;
    LegacyInfo.Modified = ExtInfo->Modified;
    LegacyInfo.Flags = ExtInfo->Flags;

    Status = UDFResizeExtent(IrpContext, Vcb, PartNum, Length, AlwaysInIcb, &LegacyInfo);
    MapStatus = UDFDataExtentSetMapping(ExtInfo, LegacyInfo.Mapping);
    if (LegacyInfo.Mapping)
        MyFreePool__(LegacyInfo.Mapping);

    if (!NT_SUCCESS(MapStatus))
    {
        /* Physical bits may already have changed in the legacy resize
         * path. Keep the old tree's extents reserved and fail closed. */
        UDFMarkDataExtentSpace(Vcb, 0, ExtInfo, AS_USED);
        Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
        return MapStatus;
    }
    ExtInfo->Offset = LegacyInfo.Offset;
    ExtInfo->Length = LegacyInfo.Length;
    ExtInfo->Modified = LegacyInfo.Modified;
    ExtInfo->Flags = LegacyInfo.Flags;
    return Status;
}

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
    //    uint32 i=0;
    int8 *Allocs;
    uint16 AllocMode;
    uint32 InitSz;
    NTSTATUS status;

    ValidateFileInfo(FileInfo);
    AdPrint(("BuildAllocDesc\n"));
    // get space available in the 1st LBlock after FE
    InitSz = Vcb->SectorSize - FileInfo->Dloc->FileEntryLen;
    Allocs = (int8 *)MyAllocatePool__(NonPagedPool, InitSz);
    if (!Allocs)
    {
        *AllocData = NULL;
        AdPrint(("BuildAllocDesc: cant alloc %x bytes for Allocs\n", InitSz));
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(Allocs, InitSz);
    // TODO: move data from mapped locations here

    AllocMode = ((PFILE_ENTRY)(FileInfo->Dloc->FileEntry))->icbTag.flags & ICB_FLAG_ALLOC_MASK;
    switch (AllocMode)
    {
        case ICB_FLAG_AD_IN_ICB:
        {
            MyFreePool__(Allocs);
            ASSERT(!UDFAllocExtentHasMapping(&FileInfo->Dloc->AllocLoc));
            Allocs = NULL;
            status = STATUS_SUCCESS;
            break;
        }
        case ICB_FLAG_AD_SHORT:
        {
            status = UDFBuildShortAllocDescs(IrpContext, Vcb, PartNum, &Allocs, InitSz, FileInfo);
            break;
        }
        case ICB_FLAG_AD_LONG:
        {
            status = UDFBuildLongAllocDescs(IrpContext, Vcb, PartNum, &Allocs, InitSz, FileInfo);
            break;
        }
        // case ICB_FLAG_AD_EXTENDED:
        // {
        //     status =
        //         UDFBuildExtAllocDescs(IrpContext, Vcb, PartNum, &Allocs, InitSz, FileInfo);
        //     break;
        // }
        default:
        {
            MyFreePool__(Allocs);
            Allocs = NULL;
            status = STATUS_INVALID_PARAMETER;
        }
    }

    *AllocData = Allocs;
    UDFCheckDataExtentSpace(Vcb, 0, &FileInfo->Dloc->DataLoc, AS_USED);

    return status;
} // end UDFBuildAllocDescs()

/*
    This routine discards file's allocation
 */
void
UDFFreeFileAllocation(IN PVCB Vcb, IN PUDF_FILE_INFO DirInfo, IN PUDF_FILE_INFO FileInfo)
{
    if (FileInfo->Dloc->DataLoc.Offset)
    {
        // in-ICB data
        if (UDFDataExtentHasMapping(&FileInfo->Dloc->DataLoc))
        {
            ASSERT(UDFFeExtentAt(&FileInfo->Dloc->FELoc, 0)->extLocation ==
                   UDFDataExtentAt(&FileInfo->Dloc->DataLoc, 0)->extLocation);
            UDFMarkDataExtentSpaceFrom(Vcb,
                                       FileInfo->Dloc,
                                       &FileInfo->Dloc->DataLoc,
                                       1,
                                       AS_DISCARDED);
            UDFDataExtentDestroy(&FileInfo->Dloc->DataLoc);
        }
        if (UDFAllocExtentHasMapping(&FileInfo->Dloc->AllocLoc))
        {
            ASSERT(UDFFeExtentAt(&FileInfo->Dloc->FELoc, 0)->extLocation ==
                   UDFAllocExtentAt(&FileInfo->Dloc->AllocLoc, 0)->extLocation);
            UDFMarkDataExtentSpaceFrom(Vcb,
                                       FileInfo->Dloc,
                                       &FileInfo->Dloc->AllocLoc,
                                       1,
                                       AS_DISCARDED);
            UDFAllocExtentDestroy(&FileInfo->Dloc->AllocLoc);
        }
        UDFFreeDlocFESpace(Vcb, DirInfo, &(FileInfo->Dloc->FELoc));
    }
    else
    {
        if (UDFAllocExtentHasMapping(&FileInfo->Dloc->AllocLoc))
        {
            ASSERT(UDFFeExtentAt(&FileInfo->Dloc->FELoc, 0)->extLocation ==
                   UDFAllocExtentAt(&FileInfo->Dloc->AllocLoc, 0)->extLocation);
            UDFMarkDataExtentSpaceFrom(Vcb,
                                       FileInfo->Dloc,
                                       &FileInfo->Dloc->AllocLoc,
                                       1,
                                       AS_DISCARDED);
            UDFAllocExtentDestroy(&FileInfo->Dloc->AllocLoc);
        }
        UDFFreeDlocFESpace(Vcb, DirInfo, &(FileInfo->Dloc->FELoc));
        UDFMarkDataExtentSpace(Vcb,
                               FileInfo->Dloc,
                               &FileInfo->Dloc->DataLoc,
                               AS_DISCARDED);
        UDFDataExtentDestroy(&FileInfo->Dloc->DataLoc);
    }
    FileInfo->Dloc->DataLoc.Modified = FileInfo->Dloc->AllocLoc.Modified =
        FileInfo->Dloc->FELoc.Modified = FALSE;
} // end UDFFreeFileAllocation()

/*
    This routine packs physically sequential extents into single one
 */
void __fastcall UDFPackMapping(IN PVCB Vcb,
                               IN PEXTENT_INFO ExtInfo // Extent array
)
{
    PEXTENT_MAP NewMap, OldMap;
    uint32 i, j, l;
    uint32 LastLba, LastType, OldLen;
    uint32 OldSize, NewSize;
    uint32 LBS = Vcb->SectorSize;
    uint32 MaxExtentLength = ALIGN_DOWN_BY(UDF_EXTENT_LENGTH_MASK, LBS);

#ifdef UDF_DBG
    int64 check_size;
#endif //UDF_DBG

    AdPrint(("Pack ExtInfo %x, Mapping %x\n", ExtInfo, ExtInfo->Mapping));
    AdPrint(("  Length %x\n", ExtInfo->Length));

    OldMap = ExtInfo->Mapping;
    LastLba = OldMap[0].extLocation;
    OldLen = (OldMap[0].extLength & UDF_EXTENT_LENGTH_MASK) >> Vcb->SectorShift;
    LastType = OldMap[0].extLength >> 30;
    OldSize = NewSize = UDFGetMappingLength(OldMap);
#ifdef UDF_DBG
    check_size = UDFGetExtentLength(ExtInfo->Mapping);
    ASSERT(!(check_size & (Vcb->SectorSize - 1)));
#endif //UDF_DBG

    l = OldMap[0].extLength & UDF_EXTENT_LENGTH_MASK;
    // calculate required length
    for (i = 1; OldMap[i].extLength; i++)
    {
        if ((LastType == (OldMap[i].extLength >> 30)) &&
            ((OldMap[i].extLocation == LastLba + OldLen) ||
             (!OldMap[i].extLocation && !LastLba &&
              (LastType == EXTENT_NOT_RECORDED_NOT_ALLOCATED))) &&
            (l + (OldMap[i].extLength & UDF_EXTENT_LENGTH_MASK) <= MaxExtentLength))
        {
            // we can pack two blocks in one
            l += OldMap[i].extLength & UDF_EXTENT_LENGTH_MASK;
            NewSize -= sizeof(EXTENT_MAP);
        }
        else
        {
            l = OldMap[i].extLength & UDF_EXTENT_LENGTH_MASK;
        }
        LastLba = OldMap[i].extLocation;
        LastType = OldMap[i].extLength >> 30;
        OldLen = (OldMap[i].extLength & UDF_EXTENT_LENGTH_MASK) >> Vcb->SectorShift;
    }
    // no changes ?
    if (OldSize <= (NewSize + PACK_MAPPING_THRESHOLD))
    {
        if (OldSize == NewSize)
            return;
        if (NewSize >= PACK_MAPPING_THRESHOLD)
            return;
    }
    AdPrint(("Pack ExtInfo %x, Mapping %x, realloc\n", ExtInfo, ExtInfo->Mapping));
    NewMap = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, NewSize, MEM_EXTMAP_TAG);
    // can't alloc ?
    if (!NewMap)
        return;
    // Ok, lets pack it...
    j = 0;
    NewMap[0] = OldMap[0];
    LastLba = OldMap[0].extLocation;
    OldLen = (OldMap[0].extLength & UDF_EXTENT_LENGTH_MASK) >> Vcb->SectorShift;
    LastType = OldMap[0].extLength >> 30;
    for (i = 1; OldMap[i].extLength; i++)
    {

        ExtPrint(("oShExt: type %x, loc %x, len %x\n",
                  OldMap[i].extLength >> 30,
                  OldMap[i].extLocation,
                  OldMap[i].extLength & UDF_EXTENT_LENGTH_MASK));

        if ((LastType == (OldMap[i].extLength >> 30)) &&
            ((OldMap[i].extLocation == LastLba + OldLen) ||
             (!OldMap[i].extLocation && !LastLba &&
              (LastType == EXTENT_NOT_RECORDED_NOT_ALLOCATED))) &&
            ((NewMap[j].extLength & UDF_EXTENT_LENGTH_MASK) +
                 (OldMap[i].extLength & UDF_EXTENT_LENGTH_MASK) <=
             MaxExtentLength))
        {
            NewMap[j].extLength += OldMap[i].extLength & UDF_EXTENT_LENGTH_MASK;
        }
        else
        {
            j++;
            NewMap[j] = OldMap[i];
        }

        ExtPrint(("nShExt: type %x, loc %x, len %x\n",
                  NewMap[j].extLength >> 30,
                  NewMap[j].extLocation,
                  NewMap[j].extLength & UDF_EXTENT_LENGTH_MASK));

        LastLba = OldMap[i].extLocation;
        LastType = OldMap[i].extLength >> 30;
        OldLen = (OldMap[i].extLength & UDF_EXTENT_LENGTH_MASK) >> Vcb->SectorShift;
    }
    // write terminator
    j++;
    ASSERT(NewSize == (j + 1) * sizeof(EXTENT_MAP));
    NewMap[j].extLength = NewMap[j].extLocation = 0;

#ifdef UDF_DBG
    ASSERT(check_size == UDFGetExtentLength(ExtInfo->Mapping));
    ASSERT(check_size == UDFGetExtentLength(NewMap));
#endif

    AdPrint(("Pack ExtInfo %x, NewMap %x, OldMap %x\n", ExtInfo, NewMap, OldMap));

    ExtInfo->Mapping = NewMap;
    MyFreePool__(OldMap);

    AdPrint(("Pack ExtInfo %x, Mapping %x\n", ExtInfo, ExtInfo->Mapping));
    AdPrint(("  Length %x\n", ExtInfo->Length));
} // end UDFPackMapping()

/*
    This routine expands mapping to 'frag-per-LBlock' state
 */
NTSTATUS
__fastcall UDFUnPackMapping(IN PVCB Vcb,
                            IN PEXTENT_INFO ExtInfo // Extent array
)
{
    PEXTENT_MAP NewMapping;
    PEXTENT_MAP Mapping = ExtInfo->Mapping;
    uint32 LBS = Vcb->SectorSize;
    uint32 len = (uint32)(UDFGetExtentLength(Mapping) >> Vcb->SectorShift);
    uint32 i, j, type, base, d;
    LONG l;

    NewMapping = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                                  (len + 1) * sizeof(EXTENT_MAP),
                                                  MEM_EXTMAP_TAG);
    if (!NewMapping)
        return STATUS_INSUFFICIENT_RESOURCES;

    j = 0;
    d = LBS >> Vcb->SectorShift;
    for (i = 0; (l = (Mapping[i].extLength & UDF_EXTENT_LENGTH_MASK)); i++)
    {
        base = Mapping[i].extLocation;
        type = Mapping[i].extLength & UDF_EXTENT_FLAG_MASK;
        for (; l >= (LONG)LBS; j++)
        {
            NewMapping[j].extLength = LBS | type;
            NewMapping[j].extLocation = base;
            base += d;
            l -= LBS;
        }
    }
    // record terminator
    ASSERT(NewMapping);
    RtlZeroMemory(&(NewMapping[j]), sizeof(EXTENT_MAP));
    MyFreePool__(Mapping);
    ExtInfo->Mapping = NewMapping;

    return STATUS_SUCCESS;
} // end UDFUnPackMapping()

static BOOLEAN
UDFDataExtentCanPack(IN PUDF_EXTENT_NODE Left,
                     IN PUDF_EXTENT_NODE Right,
                     IN uint32 SectorShift,
                     IN uint32 MaxExtentLength)
{
    uint32 LeftLength = Left->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
    uint32 RightLength = Right->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
    uint32 LeftType = Left->Extent.extLength >> 30;
    uint32 RightType = Right->Extent.extLength >> 30;

    if (LeftType != RightType ||
        Left->LogicalOffset + LeftLength != Right->LogicalOffset ||
        (uint64)LeftLength + RightLength > MaxExtentLength)
    {
        return FALSE;
    }

    if (LeftType == EXTENT_NOT_RECORDED_NOT_ALLOCATED &&
        !Left->Extent.extLocation && !Right->Extent.extLocation)
    {
        return TRUE;
    }

    return (uint64)Left->Extent.extLocation + (LeftLength >> SectorShift) ==
           Right->Extent.extLocation;
}

VOID
UDFPackDataExtent(IN PVCB Vcb, IN OUT PUDF_DATA_EXTENT_INFO ExtInfo)
{
    PUDF_EXTENT_NODE Current, Next;
    uint32 MaxExtentLength;

    if (!ExtInfo || !UDFDataExtentHasMapping(ExtInfo))
        return;

    MaxExtentLength = ALIGN_DOWN_BY(UDF_EXTENT_LENGTH_MASK, Vcb->SectorSize);
    for (Current = UDFExtentTreeFirst(&ExtInfo->Mapping);
         Current;
         Current = UDFExtentTreeNext(Current))
    {
        while ((Next = UDFExtentTreeNext(Current)) != NULL &&
               UDFDataExtentCanPack(Current,
                                    Next,
                                    Vcb->SectorShift,
                                    MaxExtentLength))
        {
            Current->Extent.extLength +=
                Next->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
            UDFExtentTreeRemove(&ExtInfo->Mapping, Next);
            UDFExtentTreeFreeNode(Next);
        }
    }
}

NTSTATUS
UDFUnPackDataExtent(IN PVCB Vcb, IN OUT PUDF_DATA_EXTENT_INFO ExtInfo)
{
    UDF_EXTENT_TREE NewMapping, OldMapping;
    PUDF_EXTENT_NODE Node, NewNode;
    uint64 LogicalOffset = 0;
    uint32 SectorSize, LbaStep;
    uint32 Length, PartLength, Location, Type;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!ExtInfo || !UDFDataExtentHasMapping(ExtInfo))
        return STATUS_SUCCESS;

    SectorSize = Vcb->SectorSize;
    for (Node = UDFExtentTreeFirst(&ExtInfo->Mapping);
         Node;
         Node = UDFExtentTreeNext(Node))
    {
        if ((Node->Extent.extLength & UDF_EXTENT_LENGTH_MASK) > SectorSize)
        {
            break;
        }
    }
    if (!Node)
        return STATUS_SUCCESS;

    LbaStep = SectorSize >> Vcb->SectorShift;
    UDFExtentTreeInitialize(&NewMapping);
    for (Node = UDFExtentTreeFirst(&ExtInfo->Mapping);
         Node;
         Node = UDFExtentTreeNext(Node))
    {
        Length = Node->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
        Location = Node->Extent.extLocation;
        Type = Node->Extent.extLength & UDF_EXTENT_FLAG_MASK;
        while (Length)
        {
            PartLength = min(Length, SectorSize);
            if (LogicalOffset > ((uint64)-1) - PartLength)
            {
                Status = STATUS_DATA_ERROR;
                goto Cleanup;
            }

            NewNode = UDFExtentTreeAllocateNode();
            if (!NewNode)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                goto Cleanup;
            }
            NewNode->LogicalOffset = LogicalOffset;
            NewNode->Extent.extLocation = Location;
            NewNode->Extent.extLength = PartLength | Type;
            if (!UDFExtentTreeInsert(&NewMapping, NewNode))
            {
                UDFExtentTreeFreeNode(NewNode);
                Status = STATUS_DATA_ERROR;
                goto Cleanup;
            }

            LogicalOffset += PartLength;
            Length -= PartLength;
            Location += LbaStep;
        }
    }

    OldMapping = ExtInfo->Mapping;
    ExtInfo->Mapping = NewMapping;
    UDFExtentTreeDestroy(&OldMapping);
    return STATUS_SUCCESS;

Cleanup:
    UDFExtentTreeDestroy(&NewMapping);
    return Status;
}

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
    if (!ExtInfo || !ExtInfo->Mapping)
        return STATUS_INVALID_PARAMETER;
    ASSERT((uintptr_t)Buffer > 0x1000);

    AdPrint(("Read ExtInfo %x, Mapping %x\n", ExtInfo, ExtInfo->Mapping));

    PEXTENT_MAP Extent = ExtInfo->Mapping; // Extent array
    SIZE_T to_read;
    uint32 Lba, sect_offs, flags;
    uint32 index;
    NTSTATUS status;
    // prevent reading out of data space
    if (Offset > ExtInfo->Length)
        return STATUS_END_OF_FILE;
    if (Offset + Length > ExtInfo->Length)
        Length = (uint32)(ExtInfo->Length - Offset);
    Offset += ExtInfo->Offset; // used for in-ICB data
    // read maximal possible part of each frag of extent
    Lba = UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_read, &flags, &index);
    while (Length)
    {
        // EOF check
        if (Lba == LBA_OUT_OF_EXTENT)
            return STATUS_END_OF_FILE;
        Extent += (index + 1);
        // check for reading tail
        to_read = min(to_read, Length);
        if (flags == EXTENT_RECORDED_ALLOCATED)
        {
            status = UDFReadData(IrpContext,
                                 Vcb,
                                 TRUE,
                                 (((uint64)Lba) << Vcb->SectorShift) + sect_offs,
                                 to_read,
                                 Direct,
                                 Buffer);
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

NTSTATUS
UDFReadDataExtent(IN PIRP_CONTEXT IrpContext,
                  IN PVCB Vcb,
                  IN PUDF_DATA_EXTENT_INFO ExtInfo,
                  IN int64 Offset,
                  IN SIZE_T Length,
                  IN BOOLEAN Direct,
                  OUT int8 *Buffer)
{
    EXTENT_INFO LegacyInfo = {0};
    NTSTATUS Status;

    LegacyInfo.Mapping = UDFDataExtentToMapping(ExtInfo);
    if (!LegacyInfo.Mapping)
        return STATUS_INSUFFICIENT_RESOURCES;
    LegacyInfo.Offset = ExtInfo->Offset;
    LegacyInfo.Length = ExtInfo->Length;
    LegacyInfo.Modified = ExtInfo->Modified;
    LegacyInfo.Flags = ExtInfo->Flags;
    Status = UDFReadExtent(IrpContext, Vcb, &LegacyInfo, Offset, Length, Direct, Buffer);
    MyFreePool__(LegacyInfo.Mapping);
    return Status;
}

NTSTATUS
UDFReadDataExtentLocation(IN PVCB Vcb,
                          IN PUDF_DATA_EXTENT_INFO ExtInfo,
                          IN int64 Offset,
                          OUT PEXTENT_MAP *SubExtInfo,
                          IN OUT uint32 *SubExtInfoSz,
                          OUT int64 *NextOffset)
{
    EXTENT_INFO LegacyInfo = {0};
    NTSTATUS Status;

    LegacyInfo.Mapping = UDFDataExtentToMapping(ExtInfo);
    if (!LegacyInfo.Mapping)
        return STATUS_INSUFFICIENT_RESOURCES;
    LegacyInfo.Offset = ExtInfo->Offset;
    LegacyInfo.Length = ExtInfo->Length;
    LegacyInfo.Modified = ExtInfo->Modified;
    LegacyInfo.Flags = ExtInfo->Flags;
    Status = UDFReadExtentLocation(Vcb,
                                   &LegacyInfo,
                                   Offset,
                                   SubExtInfo,
                                   SubExtInfoSz,
                                   NextOffset);
    MyFreePool__(LegacyInfo.Mapping);
    return Status;
}

static NTSTATUS
UDFCommitLegacyDataExtent(IN OUT PUDF_DATA_EXTENT_INFO ExtInfo,
                          IN OUT PEXTENT_INFO LegacyInfo,
                          IN PVCB Vcb,
                          IN NTSTATUS OperationStatus)
{
    NTSTATUS MapStatus = UDFDataExtentSetMapping(ExtInfo, LegacyInfo->Mapping);

    if (NT_SUCCESS(MapStatus))
    {
        ExtInfo->Offset = LegacyInfo->Offset;
        ExtInfo->Length = LegacyInfo->Length;
        ExtInfo->Modified = LegacyInfo->Modified;
        ExtInfo->Flags = LegacyInfo->Flags;
    }
    else
    {
        /* The operation may have released or reserved blocks before the
         * replacement tree could be built. Preserve the authoritative old
         * map, reserve its blocks again, and prevent further writes. */
        UDFMarkDataExtentSpace(Vcb, 0, ExtInfo, AS_USED);
        Vcb->VcbState |= VCB_STATE_VOLUME_READ_ONLY;
    }
    if (LegacyInfo->Mapping)
        MyFreePool__(LegacyInfo->Mapping);
    return NT_SUCCESS(MapStatus) ? OperationStatus : MapStatus;
}

NTSTATUS
UDFWriteDataExtent(IN PIRP_CONTEXT IrpContext,
                   IN PVCB Vcb,
                   IN OUT PUDF_DATA_EXTENT_INFO ExtInfo,
                   IN int64 Offset,
                   IN SIZE_T Length,
                   IN BOOLEAN Direct,
                   IN int8 *Buffer,
                   OUT PSIZE_T WrittenBytes)
{
    EXTENT_INFO LegacyInfo = {0};
    NTSTATUS Status;

    LegacyInfo.Mapping = UDFDataExtentToMapping(ExtInfo);
    if (!LegacyInfo.Mapping)
        return STATUS_INSUFFICIENT_RESOURCES;
    LegacyInfo.Offset = ExtInfo->Offset;
    LegacyInfo.Length = ExtInfo->Length;
    LegacyInfo.Modified = ExtInfo->Modified;
    LegacyInfo.Flags = ExtInfo->Flags;
    Status = UDFWriteExtent(IrpContext,
                            Vcb,
                            &LegacyInfo,
                            Offset,
                            Length,
                            Direct,
                            Buffer,
                            WrittenBytes);
    return UDFCommitLegacyDataExtent(ExtInfo, &LegacyInfo, Vcb, Status);
}

NTSTATUS
UDFZeroDataExtent(IN PIRP_CONTEXT IrpContext,
                  IN PVCB Vcb,
                  IN OUT PUDF_DATA_EXTENT_INFO ExtInfo,
                  IN int64 Offset,
                  IN SIZE_T Length,
                  IN BOOLEAN Deallocate,
                  IN BOOLEAN Direct,
                  OUT PSIZE_T WrittenBytes)
{
    EXTENT_INFO LegacyInfo = {0};
    NTSTATUS Status;

    LegacyInfo.Mapping = UDFDataExtentToMapping(ExtInfo);
    if (!LegacyInfo.Mapping)
        return STATUS_INSUFFICIENT_RESOURCES;
    LegacyInfo.Offset = ExtInfo->Offset;
    LegacyInfo.Length = ExtInfo->Length;
    LegacyInfo.Modified = ExtInfo->Modified;
    LegacyInfo.Flags = ExtInfo->Flags;
    Status = UDFZeroExtent(IrpContext,
                           Vcb,
                           &LegacyInfo,
                           Offset,
                           Length,
                           Deallocate,
                           Direct,
                           WrittenBytes);
    return UDFCommitLegacyDataExtent(ExtInfo, &LegacyInfo, Vcb, Status);
}

static BOOLEAN
UDFDataExtentCanPackRecorded(IN PUDF_EXTENT_NODE Left,
                             IN PUDF_EXTENT_NODE Right,
                             IN uint32 SectorShift,
                             IN uint32 MaxExtentLength)
{
    uint32 LeftLength = Left->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
    uint32 RightLength = Right->Extent.extLength & UDF_EXTENT_LENGTH_MASK;

    return (Left->Extent.extLength >> 30) == EXTENT_RECORDED_ALLOCATED &&
           (Right->Extent.extLength >> 30) == EXTENT_RECORDED_ALLOCATED &&
           Left->LogicalOffset + LeftLength == Right->LogicalOffset &&
           (uint64)Left->Extent.extLocation + (LeftLength >> SectorShift) ==
               Right->Extent.extLocation &&
           (uint64)LeftLength + RightLength <= MaxExtentLength;
}

NTSTATUS
UDFMarkDataExtentAllocatedAsRecorded(IN PVCB Vcb,
                                     IN int64 Offset,
                                     IN uint32 Length,
                                     IN OUT PUDF_DATA_EXTENT_INFO ExtInfo)
{
    PUDF_EXTENT_NODE Node, NewRecorded = NULL, NewSuffix = NULL;
    PUDF_EXTENT_NODE Current, Next;
    EXTENT_AD OriginalExtent;
    uint64 RequestEnd, AlignedStart, AlignedEnd, NodeEnd;
    uint64 PhysicalStart, PhysicalEnd;
    uint32 SectorSize, SectorShift, OriginalLength;
    uint32 PrefixLength, RecordedLength, SuffixLength;
    uint32 MaxExtentLength;
    BOOLEAN RecordedInserted = FALSE, SuffixInserted = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Vcb || !ExtInfo || Offset < 0)
        return STATUS_INVALID_PARAMETER;
    if (!Length)
        return STATUS_SUCCESS;
    if ((uint64)Offset > (uint64)MAXLONGLONG - Length)
        return STATUS_INVALID_PARAMETER;

    SectorSize = Vcb->SectorSize;
    SectorShift = Vcb->SectorShift;
    if (!SectorSize || (SectorSize & (SectorSize - 1)))
        return STATUS_INVALID_PARAMETER;

    RequestEnd = (uint64)Offset + Length;
    AlignedStart = (uint64)Offset & ~((uint64)SectorSize - 1);
    AlignedEnd = (RequestEnd + SectorSize - 1) & ~((uint64)SectorSize - 1);
    Node = UDFExtentTreeFind(&ExtInfo->Mapping, (uint64)Offset);
    if (!Node)
        return STATUS_INVALID_PARAMETER;

    OriginalExtent = Node->Extent;
    OriginalLength = OriginalExtent.extLength & UDF_EXTENT_LENGTH_MASK;
    NodeEnd = Node->LogicalOffset + OriginalLength;
    if (AlignedStart < Node->LogicalOffset || RequestEnd > NodeEnd ||
        AlignedEnd > NodeEnd || AlignedEnd <= AlignedStart)
        return STATUS_INVALID_PARAMETER;

    /* A recorded range is an idempotent success, as in the legacy routine. */
    if ((OriginalExtent.extLength >> 30) == EXTENT_RECORDED_ALLOCATED)
        return STATUS_SUCCESS;
    if ((OriginalExtent.extLength >> 30) != EXTENT_NOT_RECORDED_ALLOCATED)
        return STATUS_INVALID_PARAMETER;

    PrefixLength = (uint32)(AlignedStart - Node->LogicalOffset);
    RecordedLength = (uint32)(AlignedEnd - AlignedStart);
    SuffixLength = OriginalLength - PrefixLength - RecordedLength;
    MaxExtentLength = ALIGN_DOWN_BY(UDF_EXTENT_LENGTH_MASK, SectorSize);

    PhysicalStart = (uint64)OriginalExtent.extLocation +
                    (PrefixLength >> SectorShift);
    PhysicalEnd = PhysicalStart + (RecordedLength >> SectorShift);
    if (PhysicalStart > MAXULONG || (SuffixLength && PhysicalEnd > MAXULONG) ||
        RecordedLength > UDF_EXTENT_LENGTH_MASK)
        return STATUS_INVALID_PARAMETER;

    if (PrefixLength)
    {
        NewRecorded = UDFExtentTreeAllocateNode();
        if (!NewRecorded)
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (SuffixLength)
    {
        NewSuffix = UDFExtentTreeAllocateNode();
        if (!NewSuffix)
        {
            UDFExtentTreeFreeNode(NewRecorded);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    if (PrefixLength)
    {
        Node->Extent.extLength = PrefixLength |
                                 (EXTENT_NOT_RECORDED_ALLOCATED << 30);
        NewRecorded->LogicalOffset = AlignedStart;
        NewRecorded->Extent.extLocation = (uint32)PhysicalStart;
        NewRecorded->Extent.extLength = RecordedLength;
    }
    else
    {
        Node->Extent.extLocation = (uint32)PhysicalStart;
        Node->Extent.extLength = RecordedLength;
    }

    if (SuffixLength)
    {
        NewSuffix->LogicalOffset = AlignedEnd;
        NewSuffix->Extent.extLocation = (uint32)PhysicalEnd;
        NewSuffix->Extent.extLength = SuffixLength |
                                     (EXTENT_NOT_RECORDED_ALLOCATED << 30);
    }

    if (NewRecorded)
    {
        if (!UDFExtentTreeInsert(&ExtInfo->Mapping, NewRecorded))
        {
            Status = STATUS_DATA_ERROR;
            goto Rollback;
        }
        RecordedInserted = TRUE;
    }
    if (NewSuffix)
    {
        if (!UDFExtentTreeInsert(&ExtInfo->Mapping, NewSuffix))
        {
            Status = STATUS_DATA_ERROR;
            goto Rollback;
        }
        SuffixInserted = TRUE;
    }

    ExtInfo->Modified = TRUE;

    /*
     * Match UDFPackMapping's recorded-extent rules without flattening:
     * only physically sequential neighbors of the same type may merge,
     * and their combined byte length must fit in one extent descriptor.
     */
    for (Current = UDFExtentTreeFirst(&ExtInfo->Mapping);
         Current;
         Current = Next)
    {
        Next = UDFExtentTreeNext(Current);
        while (Next &&
               UDFDataExtentCanPackRecorded(Current,
                                            Next,
                                            SectorShift,
                                            MaxExtentLength))
        {
            Current->Extent.extLength +=
                Next->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
            UDFExtentTreeRemove(&ExtInfo->Mapping, Next);
            UDFExtentTreeFreeNode(Next);
            Next = UDFExtentTreeNext(Current);
        }
    }

    return STATUS_SUCCESS;

Rollback:
    if (SuffixInserted)
        UDFExtentTreeRemove(&ExtInfo->Mapping, NewSuffix);
    if (RecordedInserted)
        UDFExtentTreeRemove(&ExtInfo->Mapping, NewRecorded);
    Node->Extent = OriginalExtent;
    UDFExtentTreeFreeNode(NewSuffix);
    UDFExtentTreeFreeNode(NewRecorded);
    return Status;
}

static PUDF_EXTENT_NODE
UDFDataExtentPrevious(IN PUDF_EXTENT_NODE Node)
{
    PUDF_EXTENT_NODE Parent;

    if (Node->Left)
    {
        Node = Node->Left;
        while (Node->Right)
            Node = Node->Right;
        return Node;
    }

    Parent = Node->Parent;
    while (Parent && Node == Parent->Left)
    {
        Node = Parent;
        Parent = Parent->Parent;
    }
    return Parent;
}

NTSTATUS
UDFMarkDataExtentNotAllocatedAsAllocated(IN PIRP_CONTEXT IrpContext,
                                         IN PVCB Vcb,
                                         IN int64 Offset,
                                         IN uint32 Length,
                                         IN OUT PUDF_DATA_EXTENT_INFO ExtInfo)
{
    PUDF_EXTENT_NODE Node, Previous, First, Prefix = NULL, Suffix = NULL;
    PUDF_EXTENT_NODE AllocNode, Next;
    EXTENT_INFO AllocInfo = {0};
    UDF_EXTENT_TREE AllocTree;
    uint64 RequestEnd, AlignedStart, AlignedEnd, NodeEnd, SearchStart, SearchLim;
    uint64 AllocatedLength;
    uint32 SectorSize, SectorShift, OriginalLength, PrefixLength, SuffixLength;
    uint32 PartNum, PartStart, PartEnd, MappingLength;
    BOOLEAN AllocTreeReady = FALSE, OriginalRemoved = FALSE;
    BOOLEAN PrefixInserted = FALSE, SuffixInserted = FALSE;
    NTSTATUS Status;

    if (!IrpContext || !Vcb || !ExtInfo || Offset < 0)
        return STATUS_INVALID_PARAMETER;
    if (!Length)
        return STATUS_SUCCESS;
    if ((uint64)Offset > (uint64)MAXLONGLONG - Length)
        return STATUS_INVALID_PARAMETER;

    SectorSize = Vcb->SectorSize;
    SectorShift = Vcb->SectorShift;
    if (!SectorSize || (SectorSize & (SectorSize - 1)))
        return STATUS_INVALID_PARAMETER;

    RequestEnd = (uint64)Offset + Length;
    AlignedStart = (uint64)Offset & ~((uint64)SectorSize - 1);
    AlignedEnd = (RequestEnd + SectorSize - 1) & ~((uint64)SectorSize - 1);
    Node = UDFExtentTreeFind(&ExtInfo->Mapping, (uint64)Offset);
    if (!Node)
        return STATUS_INVALID_PARAMETER;

    OriginalLength = Node->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
    NodeEnd = Node->LogicalOffset + OriginalLength;
    if (AlignedStart < Node->LogicalOffset || RequestEnd > NodeEnd ||
        AlignedEnd > NodeEnd || AlignedEnd <= AlignedStart)
        return STATUS_INVALID_PARAMETER;

    if ((Node->Extent.extLength >> 30) != EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        return STATUS_SUCCESS;

    PrefixLength = (uint32)(AlignedStart - Node->LogicalOffset);
    SuffixLength = (uint32)(NodeEnd - AlignedEnd);
    First = UDFExtentTreeFirst(&ExtInfo->Mapping);
    if (!First)
        return STATUS_INVALID_PARAMETER;
    PartNum = UDFGetRefPartNumByPhysLba(Vcb, First->Extent.extLocation);
    PartStart = UDFPartStart(Vcb, PartNum);
    PartEnd = UDFPartEnd(Vcb, PartNum);

    AllocInfo.Flags = ExtInfo->Flags;
    Previous = UDFDataExtentPrevious(Node);

    Status = STATUS_DISK_FULL;
    if (Previous &&
        (Previous->Extent.extLength >> 30) != EXTENT_NOT_RECORDED_NOT_ALLOCATED)
    {
        uint64 PreviousEnd =
            (uint64)Previous->Extent.extLocation +
            ((Previous->Extent.extLength & UDF_EXTENT_LENGTH_MASK) >> SectorShift);

        SearchStart = PreviousEnd;
        SearchLim = min((uint64)PartEnd, PreviousEnd + (AlignedEnd - AlignedStart) / SectorSize);
        if (SearchStart < SearchLim)
        {
            Status = UDFAllocFreeExtent(IrpContext,
                                        Vcb,
                                        (int64)(AlignedEnd - AlignedStart),
                                        (uint32)SearchStart,
                                        (uint32)SearchLim,
                                        &AllocInfo,
                                        ExtInfo->Flags);
        }
    }

    if (Status == STATUS_DISK_FULL)
    {
        Status = UDFAllocFreeExtent(IrpContext,
                                    Vcb,
                                    (int64)(AlignedEnd - AlignedStart),
                                    PartStart,
                                    PartEnd,
                                    &AllocInfo,
                                    ExtInfo->Flags);
    }
    if (!NT_SUCCESS(Status))
        goto CleanupAllocation;

    MappingLength = UDFGetMappingLength(AllocInfo.Mapping);
    if (!MappingLength || MappingLength < sizeof(EXTENT_MAP) * 2)
    {
        Status = STATUS_DATA_ERROR;
        goto CleanupAllocation;
    }
    Status = UDFExtentTreeFromMapping(AllocInfo.Mapping, &AllocTree);
    if (!NT_SUCCESS(Status))
        goto CleanupAllocation;
    AllocTreeReady = TRUE;

    AllocatedLength = 0;
    for (AllocNode = UDFExtentTreeFirst(&AllocTree); AllocNode;
         AllocNode = UDFExtentTreeNext(AllocNode))
    {
        AllocatedLength += AllocNode->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
    }
    if (AllocatedLength != AlignedEnd - AlignedStart)
    {
        Status = STATUS_DATA_ERROR;
        goto Rollback;
    }

    if (PrefixLength)
    {
        Prefix = UDFExtentTreeAllocateNode();
        if (!Prefix)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Rollback;
        }
        Prefix->LogicalOffset = Node->LogicalOffset;
        Prefix->Extent.extLocation = 0;
        Prefix->Extent.extLength =
            PrefixLength | (EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
    }
    if (SuffixLength)
    {
        Suffix = UDFExtentTreeAllocateNode();
        if (!Suffix)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Rollback;
        }
        Suffix->LogicalOffset = AlignedEnd;
        Suffix->Extent.extLocation = 0;
        Suffix->Extent.extLength =
            SuffixLength | (EXTENT_NOT_RECORDED_NOT_ALLOCATED << 30);
    }

    UDFExtentTreeRemove(&ExtInfo->Mapping, Node);
    OriginalRemoved = TRUE;
    if (Prefix)
    {
        if (!UDFExtentTreeInsert(&ExtInfo->Mapping, Prefix))
        {
            Status = STATUS_DATA_ERROR;
            goto Rollback;
        }
        PrefixInserted = TRUE;
    }

    AllocNode = UDFExtentTreeFirst(&AllocTree);
    while (AllocNode)
    {
        Next = UDFExtentTreeNext(AllocNode);
        UDFExtentTreeRemove(&AllocTree, AllocNode);
        if (AllocNode->LogicalOffset > MAXULONGLONG - AlignedStart)
        {
            UDFExtentTreeInsert(&AllocTree, AllocNode);
            Status = STATUS_DATA_ERROR;
            goto Rollback;
        }
        AllocNode->LogicalOffset += AlignedStart;
        if (!UDFExtentTreeInsert(&ExtInfo->Mapping, AllocNode))
        {
            AllocNode->LogicalOffset -= AlignedStart;
            UDFExtentTreeInsert(&AllocTree, AllocNode);
            Status = STATUS_DATA_ERROR;
            goto Rollback;
        }
        AllocNode = Next;
    }

    if (Suffix)
    {
        if (!UDFExtentTreeInsert(&ExtInfo->Mapping, Suffix))
        {
            Status = STATUS_DATA_ERROR;
            goto Rollback;
        }
        SuffixInserted = TRUE;
    }

    UDFExtentTreeFreeNode(Node);
    ExtInfo->Modified = TRUE;
    MyFreePool__(AllocInfo.Mapping);
    UDFExtentTreeDestroy(&AllocTree);
    return STATUS_SUCCESS;

Rollback:
    if (SuffixInserted)
        UDFExtentTreeRemove(&ExtInfo->Mapping, Suffix);
    if (PrefixInserted)
        UDFExtentTreeRemove(&ExtInfo->Mapping, Prefix);

    AllocNode = OriginalRemoved ? UDFExtentTreeFind(&ExtInfo->Mapping, AlignedStart) : NULL;
    while (AllocNode && AllocNode->LogicalOffset < AlignedEnd)
    {
        Next = UDFExtentTreeNext(AllocNode);
        UDFExtentTreeRemove(&ExtInfo->Mapping, AllocNode);
        AllocNode->LogicalOffset -= AlignedStart;
        if (!UDFExtentTreeInsert(&AllocTree, AllocNode))
        {
            Status = STATUS_DATA_ERROR;
            break;
        }
        AllocNode = Next;
    }
    if (OriginalRemoved && !UDFExtentTreeInsert(&ExtInfo->Mapping, Node))
        Status = STATUS_DATA_ERROR;
    if (Prefix)
        UDFExtentTreeFreeNode(Prefix);
    if (Suffix)
        UDFExtentTreeFreeNode(Suffix);

CleanupAllocation:
    if (AllocTreeReady)
        UDFExtentTreeDestroy(&AllocTree);
    if (AllocInfo.Mapping)
    {
        UDFMarkSpaceAsXXX(Vcb, 0, AllocInfo.Mapping, AS_DISCARDED);
        MyFreePool__(AllocInfo.Mapping);
    }
    return Status;
}

uint32
UDFDataExtentMappingLength(IN PUDF_DATA_EXTENT_INFO ExtInfo)
{
    if (!ExtInfo)
        return 0;
    if (ExtInfo->Mapping.Count > (MAXULONG / sizeof(EXTENT_MAP)) - 1)
        return 0;
    return (ExtInfo->Mapping.Count + 1) * sizeof(EXTENT_MAP);
}

uint32
UDFDataExtentOffsetToLba(IN PVCB Vcb,
                         IN PUDF_DATA_EXTENT_INFO ExtInfo,
                         IN int64 Offset,
                         OUT uint32 *SectorOffset,
                         OUT SIZE_T *Available,
                         OUT uint32 *Flags,
                         OUT uint32 *Index)
{
    PUDF_EXTENT_NODE Node, Next;
    PUDF_EXTENT_NODE Previous = NULL;
    uint32 EntryIndex = 0;
    uint32 Length, OffsetInExtent;

    if (!ExtInfo || Offset < 0)
        return LBA_OUT_OF_EXTENT;

    for (Node = UDFExtentTreeFirst(&ExtInfo->Mapping); Node; Node = Next)
    {
        Next = UDFExtentTreeNext(Node);
        Length = Node->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
        if ((uint64)Offset >= Node->LogicalOffset &&
            (uint64)Offset - Node->LogicalOffset < Length)
        {
            OffsetInExtent = (uint32)((uint64)Offset - Node->LogicalOffset);
            if (SectorOffset)
                *SectorOffset = OffsetInExtent & (Vcb->SectorSize - 1);
            if (Available)
                *Available = Length - OffsetInExtent;
            if (Flags)
                *Flags = Node->Extent.extLength >> 30;
            if (Index)
                *Index = EntryIndex;
            return Node->Extent.extLocation + (OffsetInExtent >> Vcb->SectorShift);
        }
        Previous = Node;
        EntryIndex++;
    }

    if (Index)
        *Index = EntryIndex ? EntryIndex - 1 : 0;
    if (Flags && Previous)
        *Flags = Previous->Extent.extLength >> 30;
    return LBA_OUT_OF_EXTENT;
}

ULONG
UDFDataExtentLocateLba(IN PVCB Vcb, IN PUDF_DATA_EXTENT_INFO ExtInfo, IN lba_t Lba)
{
    PUDF_EXTENT_NODE Node;
    ULONG Index = 0, Blocks;

    if (!ExtInfo)
        return LBA_OUT_OF_EXTENT;
    for (Node = UDFExtentTreeFirst(&ExtInfo->Mapping); Node;
         Node = UDFExtentTreeNext(Node), ++Index)
    {
        Blocks = (Node->Extent.extLength & UDF_EXTENT_LENGTH_MASK) >> Vcb->SectorShift;
        if (Blocks && Node->Extent.extLocation <= Lba &&
            (uint64)Node->Extent.extLocation + Blocks > Lba)
            return Index;
    }
    return LBA_OUT_OF_EXTENT;
}

VOID
UDFCheckDataExtentSpace(IN PVCB Vcb,
                        IN PVOID FileInfo,
                        IN PUDF_DATA_EXTENT_INFO ExtInfo,
                        IN uint32 State)
{
    PUDF_EXTENT_NODE Node;
    EXTENT_MAP Mapping[2];

    if (!ExtInfo)
        return;
    for (Node = UDFExtentTreeFirst(&ExtInfo->Mapping); Node;
         Node = UDFExtentTreeNext(Node))
    {
        Mapping[0] = Node->Extent;
        Mapping[1].extLength = Mapping[1].extLocation = 0;
        UDFCheckSpaceAllocation(Vcb, FileInfo, Mapping, State);
    }
}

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
    if (!ExtInfo || !ExtInfo->Mapping)
        return STATUS_INVALID_PARAMETER;

    PEXTENT_MAP Extent = ExtInfo->Mapping; // Extent array
    PEXTENT_MAP SubExtInfo;
    SIZE_T to_read;
    uint32 Lba, sect_offs, flags, Skip_MapEntries;
    int32 SubExtInfoSz = *_SubExtInfoSz;
    int64 Length;
    int64 NextOffset;
    //    NTSTATUS status = STATUS_BUFFER_OVERFLOW;

    (*_SubExtInfo) = NULL;
    (*_SubExtInfoSz) = 0;
    NextOffset = Offset;
    // prevent reading out of data space
    if (Offset >= ExtInfo->Length)
        return STATUS_END_OF_FILE;
    Length = ExtInfo->Length - Offset;
    Offset += ExtInfo->Offset; // used for in-ICB data
    // read maximal possible part of each frag of extent
    SubExtInfo = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool,
                                                  SubExtInfoSz * sizeof(EXTENT_MAP),
                                                  MEM_EXTMAP_TAG);
    (*_SubExtInfo) = SubExtInfo;
    if (!SubExtInfo)
        return STATUS_INSUFFICIENT_RESOURCES;

    Lba = UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_read, &flags, &Skip_MapEntries);
    while (Length && SubExtInfoSz)
    {
        // EOF check
        if (Lba == LBA_OUT_OF_EXTENT)
        {
            BrutePoint();
            return STATUS_END_OF_FILE;
        }
        Extent += (Skip_MapEntries + 1);
        // check for reading tail
        to_read = (int32)min((int64)to_read, Length);
        SubExtInfo->extLength = to_read;
        if (flags == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        {
            SubExtInfo->extLocation = LBA_NOT_ALLOCATED;
        }
        else if (flags == EXTENT_NOT_RECORDED_ALLOCATED)
        {
            ASSERT(!(Lba & 0x80000000));
            SubExtInfo->extLocation = Lba | 0x80000000;
        }
        else
        {
            SubExtInfo->extLocation = Lba;
        }
        (*_SubExtInfoSz)++;
        SubExtInfoSz--;
        NextOffset += to_read;
        // prepare for reading next frag...
        Length -= to_read;
        if (!Length)
        {
            //            status = STATUS_SUCCESS;
            break;
        }
        ASSERT(to_read);
        Lba = UDFNextExtentToLba(Vcb, Extent, &to_read, &flags, &Skip_MapEntries);
        sect_offs = 0;
    }
    (*_NextOffset) = NextOffset;
    return STATUS_SUCCESS;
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

/*
    This routine writes data at any offset to specified extent.
 */
NTSTATUS
UDFWriteExtent(IN PIRP_CONTEXT IrpContext,
               IN PVCB Vcb,
               IN PEXTENT_INFO ExtInfo, // Extent array
               IN int64 Offset,         // offset in extent
               IN SIZE_T Length,
               IN BOOLEAN Direct, // setting this flag delays flushing of given
                                  // data to indefinite term
               IN int8 *Buffer,
               OUT PSIZE_T WrittenBytes)
{
    if (!ExtInfo || !ExtInfo->Mapping)
        return STATUS_INVALID_PARAMETER;

    PEXTENT_MAP Extent = ExtInfo->Mapping; // Extent array
    uint32 Lba, sect_offs, flags;
    NTSTATUS status;
    SIZE_T to_write, _WrittenBytes;
    BOOLEAN reread_lba;
    //    BOOLEAN already_prepared = FALSE;
    //    BOOLEAN prepare = !Buffer;

    AdPrint(("Write ExtInfo %x, Mapping %x\n", ExtInfo, ExtInfo->Mapping));

    Offset += ExtInfo->Offset; // used for in-ICB data
    // write maximal possible part of each frag of extent
    while (((LONG)Length) > 0)
    {
        UDFCheckSpaceAllocation(Vcb, 0, Extent, AS_USED); // check if used
        Lba = UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_write, &flags, NULL);
        // EOF check
        if (Lba == LBA_OUT_OF_EXTENT)
        {
            return STATUS_END_OF_FILE;
        }
        /*        if ((to_write < Length) &&
           !Direct && !prepare && !already_prepared) {
            // rebuild mapping, allocate space, etc.
            // to indicate this, set Buffer to NULL
            AdPrint(("UDFWriteExtent: Prepare\n"));
            BrutePoint();
            _WrittenBytes = 0;
            status = UDFWriteExtent(Vcb, ExtInfo, Offset, Length, */
        /*Direct*/ /*FALSE, NULL, &_WrittenBytes);
            if (!NT_SUCCESS(status)) {
                return status;
            }
            Extent = ExtInfo->Mapping;
            Lba = UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_write, &flags, NULL);
            already_prepared = TRUE;
        }*/
        if (flags == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        {
            // here we should allocate space for this extent
            if (!NT_SUCCESS(
                    status =
                        UDFMarkNotAllocatedAsAllocated(IrpContext, Vcb, Offset, to_write, ExtInfo)))
                return status;
            Extent = ExtInfo->Mapping;
            UDFCheckSpaceAllocation(Vcb, 0, Extent, AS_USED); // check if used
            Lba = UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_write, &flags, NULL);
            if (Lba == LBA_OUT_OF_EXTENT)
            {
                return STATUS_END_OF_FILE;
            }
            // we have already re-read Lba
            reread_lba = FALSE;
        }
        else
        {
            // we may need to re-read Lba if some changes are
            // made while converting from Alloc-Not-Rec
            reread_lba = TRUE;
        }
        // check if writing to not recorded allocated
        // in this case we must pad blocks with zeros around
        // modified area
        //
        // ...|xxxxxxxx|xxxxxxxx|xxxxxxxx|...
        //        .                .
        //        .     ||         .
        //        .     \/         .
        //        .                .
        // ...|000ddddd|dddddddd|dd000000|...
        //        .                .
        //        ^                ^
        //        sect_offs        sect_offs+to_write
        //        .                .
        //        .<-- to_write -->.
        //
        to_write = min(to_write, Length);
        if (flags == EXTENT_NOT_RECORDED_ALLOCATED)
        {
            if (!NT_SUCCESS(status = UDFMarkAllocatedAsRecorded(Vcb, Offset, to_write, ExtInfo)))
                return status;
            Extent = ExtInfo->Mapping;
            UDFCheckSpaceAllocation(Vcb, 0, Extent, AS_USED); // check if used
            if (reread_lba)
            {
                SIZE_T UnrecordedLength = to_write;
                Lba =
                    UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_write, &flags, NULL);
                /* Conversion can merge an already recorded neighbor. Its
                 * bytes must not enter this zero-initialization window. */
                to_write = min(to_write, UnrecordedLength);
            }
            SIZE_T PartialWriteLen = min(to_write, Length);
            /* A partial write into a newly recorded single sector must leave
               its unwritten bytes zero.  Zeroing the sector on disk and then
               doing a read-modify-write issues W-R-W to the same LBA.  Build
               the identical final sector in private memory and commit it once.
               Fall back to the old path if the scratch allocation fails. */
            if (!Vcb->CDR_Mode && PartialWriteLen &&
                (sect_offs || PartialWriteLen < Vcb->SectorSize) &&
                (sect_offs + PartialWriteLen <= Vcb->SectorSize))
            {
                int8 *SectorBuf = (int8 *)MyAllocatePool__(NonPagedPool, Vcb->SectorSize);
                if (SectorBuf)
                {
                    RtlZeroMemory(SectorBuf, Vcb->SectorSize);
                    RtlCopyMemory(SectorBuf + sect_offs, Buffer, PartialWriteLen);
                    status = UDFWriteData(IrpContext,
                                          Vcb,
                                          TRUE,
                                          ((uint64)Lba) << Vcb->SectorShift,
                                          Vcb->SectorSize,
                                          Direct,
                                          SectorBuf,
                                          &_WrittenBytes);
                    MyFreePool__(SectorBuf);
                    if (!NT_SUCCESS(status))
                        return status;
                    *WrittenBytes += PartialWriteLen;
                    Buffer += PartialWriteLen;
                    Offset += PartialWriteLen;
                    Length -= PartialWriteLen;
                    continue;
                }
            }
            /*
              we must fill 1st block with zeros in 1 of 2 cases:
                1) start offset is not aligned on LBlock boundary
                      OR
                2) end offset is not aligned on LBlock boundary and lays in
                   the same LBlock

              we must fill last block with zeros if both
                1) end offset is not aligned on LBlock boundary
                      AND
                2) end offset DOESN'T lay in the 1st LBlock
            */

            //            if (!prepare) {
            // pad 1st logical block
            if ((sect_offs || (sect_offs + to_write < Vcb->SectorSize)) && !Vcb->CDR_Mode)
            {
                status = UDFWriteData(IrpContext,
                                      Vcb,
                                      TRUE,
                                      (((uint64)Lba) << Vcb->SectorShift),
                                      Vcb->SectorSize,
                                      Direct,
                                      Vcb->ZBuffer,
                                      &_WrittenBytes);
                if (!NT_SUCCESS(status))
                    return status;
            }
            // pad last logical block
            if ((sect_offs + to_write > Vcb->SectorSize) &&
                (sect_offs + to_write) & (Vcb->SectorSize - 1))
            {
                status = UDFWriteData(IrpContext,
                                      Vcb,
                                      TRUE,
                                      ((((uint64)Lba) << Vcb->SectorShift) + sect_offs + to_write) &
                                          ~((int64)(Vcb->SectorSize) - 1),
                                      Vcb->SectorSize,
                                      Direct,
                                      Vcb->ZBuffer,
                                      &_WrittenBytes);
            }
            if (!NT_SUCCESS(status))
                return status;
            /*            } else {
                status = STATUS_SUCCESS;
            }*/
        }
        ASSERT(to_write);
        //        if (!prepare) {
        status = UDFWriteData(IrpContext,
                              Vcb,
                              TRUE,
                              (((uint64)Lba) << Vcb->SectorShift) + sect_offs,
                              to_write,
                              Direct,
                              Buffer,
                              &_WrittenBytes);
        *WrittenBytes += _WrittenBytes;
        if (!NT_SUCCESS(status))
            return status;
        /*        } else {
            status = STATUS_SUCCESS;
            *WrittenBytes += to_write;
        }*/
        // prepare for writing next frag...
        Buffer += to_write;
        Offset += to_write;
        Length -= to_write;
    }
    AdPrint(("Write: ExtInfo %x, Mapping %x\n", ExtInfo, ExtInfo->Mapping));
    return STATUS_SUCCESS;
} // end UDFWriteExtent()

//#if 0
/*
    This routine zeroes/deallocates data at any offset to specified extent.
 */
NTSTATUS
UDFZeroExtent(IN PIRP_CONTEXT IrpContext,
              IN PVCB Vcb,
              IN PEXTENT_INFO ExtInfo, // Extent array
              IN int64 Offset,         // offset in extent
              IN SIZE_T Length,
              IN BOOLEAN Deallocate, // deallocate frag or just mark as unrecorded
              IN BOOLEAN Direct,     // setting this flag delays flushing of given
                                     // data to indefinite term
              OUT PSIZE_T WrittenBytes)
{
    if (!ExtInfo || !ExtInfo->Mapping)
        return STATUS_INVALID_PARAMETER;

    PEXTENT_MAP Extent = ExtInfo->Mapping; // Extent array
    uint32 Lba, sect_offs, flags;
    NTSTATUS status;
    SIZE_T to_write, _WrittenBytes;
    SIZE_T LBS = Vcb->SectorSize;

    AdPrint(("Zero ExtInfo %x, Mapping %x\n", ExtInfo, ExtInfo->Mapping));

    Offset += ExtInfo->Offset; // used for in-ICB data
    // fill/deallocate maximal possible part of each frag of extent
    while (((LONG)Length) > 0)
    {
        Lba = UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_write, &flags, NULL);
        // EOF check
        if (Lba == LBA_OUT_OF_EXTENT)
        {
            return STATUS_END_OF_FILE;
        }
        // check for writing tail
        to_write = min(to_write, Length);

        if (flags == EXTENT_NOT_RECORDED_NOT_ALLOCATED)
        {
            // here we should do nothing
            *WrittenBytes += to_write;
        }
        else if (flags == EXTENT_NOT_RECORDED_ALLOCATED)
        {
            // we should just deallocate this frag
            if (Deallocate)
            {
                if (!NT_SUCCESS(status =
                                    UDFMarkAllocatedAsNotAllocated(Vcb, Offset, to_write, ExtInfo)))
                    return status;
            }
            Extent = ExtInfo->Mapping;
            *WrittenBytes += to_write;
        }
        else
        {
            // fill tail of the 1st Block with ZEROs
            if (sect_offs)
            {
                status = UDFWriteData(IrpContext,
                                      Vcb,
                                      TRUE,
                                      (((uint64)Lba) << Vcb->SectorShift) + sect_offs,
                                      min(to_write, LBS - sect_offs),
                                      Direct,
                                      Vcb->ZBuffer,
                                      &_WrittenBytes);
                *WrittenBytes += _WrittenBytes;
                if (!NT_SUCCESS(status))
                    return status;
                Offset += _WrittenBytes;
                Length -= _WrittenBytes;
                to_write -= _WrittenBytes;
                Lba =
                    UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_write, &flags, NULL);
                ASSERT(flags != EXTENT_NOT_RECORDED_NOT_ALLOCATED);
                ASSERT(flags != EXTENT_NOT_RECORDED_ALLOCATED);
                ASSERT(!sect_offs);
            }
            // deallocate Blocks
            if (to_write >= LBS)
            {
                // use 'sect_offs' as length of extent to be deallocated
                sect_offs = to_write & ~(LBS - 1);
                if (Deallocate)
                {
                    status = UDFMarkAllocatedAsNotAllocated(Vcb, Offset, sect_offs, ExtInfo);
                }
                else
                {
                    status = UDFMarkRecordedAsAllocated(Vcb, Offset, sect_offs, ExtInfo);
                }
                if (!NT_SUCCESS(status))
                    return status;
                // reload extent mapping
                Extent = ExtInfo->Mapping;
                Offset += sect_offs;
                Length -= sect_offs;
                *WrittenBytes += sect_offs;
                to_write -= sect_offs;
                Lba =
                    UDFExtentOffsetToLba(Vcb, Extent, Offset, &sect_offs, &to_write, &flags, NULL);
                ASSERT(flags != EXTENT_NOT_RECORDED_NOT_ALLOCATED);
                ASSERT(flags != EXTENT_NOT_RECORDED_ALLOCATED);
                ASSERT(!sect_offs);
            }
            // fill beginning of the last Block with ZEROs
            if (to_write)
            {
                status = UDFWriteData(IrpContext,
                                      Vcb,
                                      TRUE,
                                      (((uint64)Lba) << Vcb->SectorShift),
                                      to_write,
                                      Direct,
                                      Vcb->ZBuffer,
                                      &_WrittenBytes);
                *WrittenBytes += _WrittenBytes;
                if (!NT_SUCCESS(status))
                    return status;
                ASSERT(to_write == _WrittenBytes);
            }
        }
        AdPrint(("Zero... ExtInfo %x, Mapping %x\n", ExtInfo, ExtInfo->Mapping));
        // prepare for filling next frag...
        Offset += to_write;
        Length -= to_write;
    }
    AdPrint(("Zero: ExtInfo %x, Mapping %x\n", ExtInfo, ExtInfo->Mapping));
    return STATUS_SUCCESS;
} // end UDFZeroExtent()
//#endif //0
