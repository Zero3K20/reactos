////////////////////////////////////////////////////////////////////
// Copyright (C) Alexander Telyatnikov, Ivan Keliukh, Yegor Anchishkin, SKIF Software
// (1999-2013), Kiev, Ukraine
// All rights reserved
// This file was released under the GPLv2 on June 2015.
////////////////////////////////////////////////////////////////////
/*
        Module name:

   remap.cpp

        Abstract:

   This file contains filesystem-specific routines
   responsible for disk space management

*/

#include "udf.h"

#define UDF_BUG_CHECK_ID UDF_FILE_UDF_INFO_REMAP

NTSTATUS
__fastcall UDFCheckArea(PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN lba_t LBA,
                        IN uint32 BCount, OUT PBOOLEAN Good)
{
    uint8 *buff;
    NTSTATUS RC = STATUS_SUCCESS;
    uint32 i, d;
    BOOLEAN ext_ok = TRUE;
    EXTENT_MAP Map[2];
    uint32 PS = Vcb->SparingBlockSize ? Vcb->SparingBlockSize : 1;

    *Good = FALSE;
    if (Vcb->SectorShift >= 31 || Vcb->SectorSize != (1u << Vcb->SectorShift) ||
        (PS & (PS - 1)) || PS > (UDF_EXTENT_LENGTH_MASK >> Vcb->SectorShift) ||
        BCount > MAXULONG - LBA)
        return STATUS_INVALID_PARAMETER;
    if (!BCount)
    {
        *Good = TRUE;
        return STATUS_SUCCESS;
    }
    buff = (uint8 *)DbgAllocatePoolWithTag(NonPagedPool,
                                            min(PS, BCount) << Vcb->SectorShift, 'bNWD');
    if (!buff)
        return STATUS_INSUFFICIENT_RESOURCES;

    _SEH2_TRY
    {
        for (i = 0; i < BCount; i += d)
        {
            d = !((LBA + i) & (PS - 1)) && PS <= BCount - i ? PS : 1;
            RC = UDFReadWriteSectors(IrpContext,
                                     Vcb,
                                     ((LONGLONG)(LBA + i)) << Vcb->SectorShift,
                                     d << Vcb->SectorShift,
                                     TRUE,
                                     buff,
                                     FALSE);
            if (RC == STATUS_SUCCESS)
                continue;
            // A resource, verification or device-state failure is not
            // evidence of a damaged packet.  Stop without marking it bad.
            if (RC != STATUS_DEVICE_DATA_ERROR && RC != STATUS_CRC_ERROR &&
                RC != STATUS_DATA_ERROR)
            {
                if (NT_SUCCESS(RC))
                    RC = STATUS_UNEXPECTED_IO_ERROR;
                break;
            }
            Map[0].extLocation = LBA + i;
            Map[0].extLength = d << Vcb->SectorShift;
            Map[1].extLength = Map[1].extLocation = 0;
            UDFMarkSpaceAsXXXNoProtect(Vcb, 0, &(Map[0]), AS_DISCARDED | AS_BAD);
            ext_ok = FALSE;
            RC = STATUS_SUCCESS;
        }
    }
    _SEH2_FINALLY
    {
        DbgFreePool(buff);
    }
    _SEH2_END;
    if (RC == STATUS_SUCCESS)
        *Good = ext_ok;
    return RC;
} // end UDFCheckArea()

/*
    This routine remaps sectors from bad packet
 */
NTSTATUS
UDFRemapPacket(IN PIRP_CONTEXT IrpContext, IN PVCB Vcb, IN uint32 Lba, IN BOOLEAN RemapSpared)
{
    uint32 i, max, BS, orig;
    PSPARING_MAP Map;
    BOOLEAN verified = FALSE;

    if (Vcb->SparingTable)
    {

        max = Vcb->SparingCount;
        BS = Vcb->SparingBlockSize;
        if (!BS || (BS & (BS - 1)))
            return STATUS_FILE_CORRUPT_ERROR;

        // use sparing table for relocation
        if (Vcb->SparingCountFree == (ULONG)-1)
        {
            UDFPrint(("calculate free spare areas\n"));
        re_check:
            UDFPrint(("verify spare area\n"));
            Vcb->SparingCountFree = MAXULONG;
            uint32 FreeCount = 0;
            Map = Vcb->SparingTable;
            for (i = 0; i < max; i++, Map++)
            {
                if (Map->origLocation == SPARING_LOC_AVAILABLE)
                {
                    BOOLEAN Good;
                    NTSTATUS status = UDFCheckArea(IrpContext, Vcb, Map->mappedLocation, BS, &Good);
                    if (!NT_SUCCESS(status))
                        return status;
                    if (Good)
                    {
                        FreeCount++;
                    }
                    else
                    {
                        UDFPrint(("initial check: bad spare block @ %x\n", Map->mappedLocation));
                        Map->origLocation = SPARING_LOC_CORRUPTED;
                        Vcb->SparingTableModified = TRUE;
                    }
                }
            }
            Vcb->SparingCountFree = FreeCount;
        }
        if (!Vcb->SparingCountFree)
        {
            UDFPrint(("sparing table full\n"));
            return STATUS_DISK_FULL;
        }

        Map = Vcb->SparingTable;
        Lba &= ~(BS - 1);
        for (i = 0; i < max; i++, Map++)
        {
            orig = Map->origLocation;
            if (orig < SPARING_LOC_CORRUPTED && Lba == (orig & ~(BS - 1)))
            {
                // already remapped

                UDFPrint(("remap remapped: bad spare block @ %x\n", Map->mappedLocation));
                if (!verified)
                {
                    verified = TRUE;
                    goto re_check;
                }

                if (!RemapSpared)
                {
                    return STATUS_SHARING_VIOLATION;
                }
                else
                {
                    // look for another remap area
                    Map->origLocation = SPARING_LOC_CORRUPTED;
                    Vcb->SparingTableModified = TRUE;
                    // A previously occupied packet was not counted as free.
                    break;
                }
            }
        }
        Map = Vcb->SparingTable;
        for (i = 0; i < max; i++, Map++)
        {
            if (Map->origLocation == SPARING_LOC_AVAILABLE)
            {
                UDFPrint(("remap %x -> %x\n", Lba, Map->mappedLocation));
                Map->origLocation = Lba;
                Vcb->SparingTableModified = TRUE;
                Vcb->SparingCountFree--;
                return STATUS_SUCCESS;
            }
        }
        UDFPrint(("sparing table full\n"));
        return STATUS_DISK_FULL;
    }
    return STATUS_UNSUCCESSFUL;
} // end UDFRemapPacket()

/*
    This routine releases sector mapping when entire packet is marked as free
 */
NTSTATUS
__fastcall UDFUnmapRange(IN PVCB Vcb, IN uint32 Lba, IN uint32 BCount)
{
    uint32 i, max, BS, orig;
    PSPARING_MAP Map;

    if (Vcb->SparingTable)
    {
        // use sparing table for relocation

        max = Vcb->SparingCount;
        BS = Vcb->SparingBlockSize;
        if (!BS || (BS & (BS - 1)) || BCount > MAXULONG - Lba)
            return STATUS_INVALID_PARAMETER;
        Map = Vcb->SparingTable;
        for (i = 0; i < max; i++, Map++)
        {
            orig = Map->origLocation;
            if (orig >= SPARING_LOC_CORRUPTED)
                continue;
            if (!(orig & (BS - 1)) && orig >= Lba &&
                (ULONGLONG)orig + BS <= (ULONGLONG)Lba + BCount)
            {
                // unmap
                UDFPrint(("unmap %x -> %x\n", orig, Map->mappedLocation));
                Map->origLocation = SPARING_LOC_AVAILABLE;
                Vcb->SparingTableModified = TRUE;
                if (Vcb->SparingCountFree != MAXULONG)
                    Vcb->SparingCountFree++;
            }
        }
    }
    return STATUS_SUCCESS;
} // end UDFUnmapRange()

/*
    This routine returns physical address for relocated sector
 */
uint32 __fastcall UDFRelocateSector(IN PVCB Vcb, IN uint32 Lba)
{
    uint32 i, BS, orig;

    if (Vcb->SparingTable)
    {
        PSPARING_MAP Map = Vcb->SparingTable;
        BS = Vcb->SparingBlockSize;
        if (!BS || (BS & (BS - 1)))
            return LBA_OUT_OF_EXTENT;
        for (i = 0; i < Vcb->SparingCount; i++, Map++)
        {
            orig = Map->origLocation;
            if (orig >= SPARING_LOC_CORRUPTED ||
                (Lba & ~(BS - 1)) != (orig & ~(BS - 1)))
                continue;
            if ((orig & (BS - 1)) || Lba - orig >= MAXULONG - Map->mappedLocation)
                return LBA_OUT_OF_EXTENT;
            return Map->mappedLocation + Lba - orig;
        }
    }
    else if (Vcb->Vat)
    {
        uint32 root, entry;
        if (!Vcb->Partitions || Vcb->VatPartNdx >= Vcb->PartitionMaps ||
            Vcb->VatCount > Vcb->FSBM_BitCount)
            return LBA_OUT_OF_EXTENT;
        root = Vcb->Partitions[Vcb->VatPartNdx].PartitionRoot;
        if (Lba < root)
            return Lba;
        if (Lba >= Vcb->NWA)
            return Vcb->NWA;
        i = Lba - root;
        if (i >= Vcb->VatCount)
            return Lba;
        entry = Vcb->Vat[i];
        if (entry == UDF_VAT_FREE_ENTRY)
            return 0x7fffffff;
        if (entry)
            return entry >= MAXULONG - root ? LBA_OUT_OF_EXTENT : entry + root;
    }
    return Lba;
} // end UDFRelocateSector()

/* Report any translation (or invalid geometry) in the half-open range.
 * Never inspect the unrecorded tail of a VAT or reserved sparing markers. */
BOOLEAN
__fastcall UDFAreSectorsRelocated(IN PVCB Vcb, IN uint32 Lba, IN uint32 BlockCount)
{
    ULONGLONG end = (ULONGLONG)Lba + BlockCount;
    uint32 i;

    if (!BlockCount)
        return FALSE;
    if (end > MAXULONG)
        return TRUE;
    if (Vcb->SparingTable)
    {
        uint32 BS = Vcb->SparingBlockSize;
        PSPARING_MAP Map = Vcb->SparingTable;
        if (!BS || (BS & (BS - 1)))
            return TRUE;
        for (i = 0; i < Vcb->SparingCount; i++, Map++)
        {
            uint32 orig = Map->origLocation;
            if (orig >= SPARING_LOC_CORRUPTED)
                continue;
            orig &= ~(BS - 1);
            if ((ULONGLONG)Lba < (ULONGLONG)orig + BS && orig < end)
                return TRUE;
        }
    }
    else if (Vcb->Vat)
    {
        uint32 root, first, last;
        if (!Vcb->Partitions || Vcb->VatPartNdx >= Vcb->PartitionMaps ||
            Vcb->VatCount > Vcb->FSBM_BitCount)
            return TRUE;
        root = Vcb->Partitions[Vcb->VatPartNdx].PartitionRoot;
        if (end <= root)
            return FALSE;
        if (end > Vcb->NWA)
            return TRUE;
        first = max(Lba, root) - root;
        last = min((uint32)end - root, Vcb->VatCount);
        for (i = first; i < last; i++)
            if (Vcb->Vat[i] && Vcb->Vat[i] != i)
                return TRUE;
    }
    return FALSE;
} // end UDFAreSectorsRelocated()

/*
    This routine builds mapping for relocated extent
    If relocation is not required (-1) will be returned
 */
PEXTENT_MAP
__fastcall UDFRelocateSectors(IN PVCB Vcb, IN uint32 Lba, IN uint32 BlockCount)
{
    if (!BlockCount)
        return UDF_NO_EXTENT_MAP;
    if (!Vcb->SectorSize || Vcb->SectorShift >= 32 ||
        Vcb->SectorSize != (1UL << Vcb->SectorShift) ||
        BlockCount > MAXULONG - Lba || BlockCount > (MAXULONG >> Vcb->SectorShift))
        return NULL;
    if (!UDFAreSectorsRelocated(Vcb, Lba, BlockCount))
        return UDF_NO_EXTENT_MAP;

    PEXTENT_MAP Extent = NULL;
    uint32 NewLba, LastLba, j, i;
    EXTENT_MAP Pair[2];

    if (BlockCount > (UDF_EXTENT_LENGTH_MASK >> Vcb->SectorShift))
        return NULL;
    LastLba = UDFRelocateSector(Vcb, Lba);
    if (LastLba == LBA_OUT_OF_EXTENT)
        return NULL;
    for (i = 0, j = 1; i < BlockCount; i++, j++)
    {
        // create new entry if the extent in not contigous
        NewLba = LastLba;
        if (i != BlockCount - 1)
            NewLba = UDFRelocateSector(Vcb, Lba + i + 1);
        if (NewLba == LBA_OUT_OF_EXTENT)
        {
            if (Extent)
                MyFreePool__(Extent);
            return NULL;
        }
        if (i == BlockCount - 1 || NewLba != LastLba + 1)
        {
            Pair[0].extLength = j << Vcb->SectorShift;
            Pair[0].extLocation = LastLba - j + 1;
            Pair[1].extLength = Pair[1].extLocation = 0;
            if (!Extent)
                Extent = UDFExtentToMapping(&Pair[0]);
            else if (!UDFTryMergeMappings(&Extent, Pair))
            {
                MyFreePool__(Extent);
                return NULL;
            }
            if (!Extent)
                return NULL;
            j = 0;
        }
        LastLba = NewLba;
    }
    return Extent;
} // end UDFRelocateSectors()
