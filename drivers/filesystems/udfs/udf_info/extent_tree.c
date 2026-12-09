/*
 * PROJECT:     ReactOS UDF File System Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Intrusive red-black extent tree primitives
 */

#include "udf.h"

static BOOLEAN
UDFExtentNodeIsRed(IN PUDF_EXTENT_NODE Node)
{
    return Node && Node->Red;
}

static VOID
UDFExtentTreeRotateLeft(IN OUT PUDF_EXTENT_TREE Tree, IN PUDF_EXTENT_NODE Node)
{
    PUDF_EXTENT_NODE Right = Node->Right;

    Node->Right = Right->Left;
    if (Right->Left)
        Right->Left->Parent = Node;

    Right->Parent = Node->Parent;
    if (!Node->Parent)
        Tree->Root = Right;
    else if (Node == Node->Parent->Left)
        Node->Parent->Left = Right;
    else
        Node->Parent->Right = Right;

    Right->Left = Node;
    Node->Parent = Right;
}

static VOID
UDFExtentTreeRotateRight(IN OUT PUDF_EXTENT_TREE Tree, IN PUDF_EXTENT_NODE Node)
{
    PUDF_EXTENT_NODE Left = Node->Left;

    Node->Left = Left->Right;
    if (Left->Right)
        Left->Right->Parent = Node;

    Left->Parent = Node->Parent;
    if (!Node->Parent)
        Tree->Root = Left;
    else if (Node == Node->Parent->Right)
        Node->Parent->Right = Left;
    else
        Node->Parent->Left = Left;

    Left->Right = Node;
    Node->Parent = Left;
}

static VOID
UDFExtentTreeInsertFixup(IN OUT PUDF_EXTENT_TREE Tree, IN PUDF_EXTENT_NODE Node)
{
    PUDF_EXTENT_NODE Parent, GrandParent, Uncle;

    while (Node != Tree->Root && UDFExtentNodeIsRed(Node->Parent))
    {
        Parent = Node->Parent;
        GrandParent = Parent->Parent;
        if (Parent == GrandParent->Left)
        {
            Uncle = GrandParent->Right;
            if (UDFExtentNodeIsRed(Uncle))
            {
                Parent->Red = FALSE;
                Uncle->Red = FALSE;
                GrandParent->Red = TRUE;
                Node = GrandParent;
            }
            else
            {
                if (Node == Parent->Right)
                {
                    Node = Parent;
                    UDFExtentTreeRotateLeft(Tree, Node);
                    Parent = Node->Parent;
                    GrandParent = Parent->Parent;
                }

                Parent->Red = FALSE;
                GrandParent->Red = TRUE;
                UDFExtentTreeRotateRight(Tree, GrandParent);
            }
        }
        else
        {
            Uncle = GrandParent->Left;
            if (UDFExtentNodeIsRed(Uncle))
            {
                Parent->Red = FALSE;
                Uncle->Red = FALSE;
                GrandParent->Red = TRUE;
                Node = GrandParent;
            }
            else
            {
                if (Node == Parent->Left)
                {
                    Node = Parent;
                    UDFExtentTreeRotateRight(Tree, Node);
                    Parent = Node->Parent;
                    GrandParent = Parent->Parent;
                }

                Parent->Red = FALSE;
                GrandParent->Red = TRUE;
                UDFExtentTreeRotateLeft(Tree, GrandParent);
            }
        }
    }

    Tree->Root->Red = FALSE;
}

static PUDF_EXTENT_NODE
UDFExtentTreeMinimum(IN PUDF_EXTENT_NODE Node)
{
    while (Node->Left)
        Node = Node->Left;
    return Node;
}

static VOID
UDFExtentTreeTransplant(IN OUT PUDF_EXTENT_TREE Tree,
                        IN PUDF_EXTENT_NODE OldNode,
                        IN PUDF_EXTENT_NODE NewNode)
{
    if (!OldNode->Parent)
        Tree->Root = NewNode;
    else if (OldNode == OldNode->Parent->Left)
        OldNode->Parent->Left = NewNode;
    else
        OldNode->Parent->Right = NewNode;

    if (NewNode)
        NewNode->Parent = OldNode->Parent;
}

static VOID
UDFExtentTreeDeleteFixup(IN OUT PUDF_EXTENT_TREE Tree,
                         IN PUDF_EXTENT_NODE Node,
                         IN PUDF_EXTENT_NODE Parent)
{
    PUDF_EXTENT_NODE Sibling;

    while (Node != Tree->Root && !UDFExtentNodeIsRed(Node))
    {
        if (!Parent)
            break;

        if (Node == Parent->Left)
        {
            Sibling = Parent->Right;
            if (UDFExtentNodeIsRed(Sibling))
            {
                Sibling->Red = FALSE;
                Parent->Red = TRUE;
                UDFExtentTreeRotateLeft(Tree, Parent);
                Sibling = Parent->Right;
            }

            if (!Sibling)
            {
                Node = Parent;
                Parent = Node->Parent;
                continue;
            }

            if (!UDFExtentNodeIsRed(Sibling->Left) &&
                !UDFExtentNodeIsRed(Sibling->Right))
            {
                Sibling->Red = TRUE;
                Node = Parent;
                Parent = Node->Parent;
            }
            else
            {
                if (!UDFExtentNodeIsRed(Sibling->Right))
                {
                    if (Sibling->Left)
                        Sibling->Left->Red = FALSE;
                    Sibling->Red = TRUE;
                    UDFExtentTreeRotateRight(Tree, Sibling);
                    Sibling = Parent->Right;
                }

                Sibling->Red = Parent->Red;
                Parent->Red = FALSE;
                if (Sibling->Right)
                    Sibling->Right->Red = FALSE;
                UDFExtentTreeRotateLeft(Tree, Parent);
                Node = Tree->Root;
                Parent = NULL;
            }
        }
        else
        {
            Sibling = Parent->Left;
            if (UDFExtentNodeIsRed(Sibling))
            {
                Sibling->Red = FALSE;
                Parent->Red = TRUE;
                UDFExtentTreeRotateRight(Tree, Parent);
                Sibling = Parent->Left;
            }

            if (!Sibling)
            {
                Node = Parent;
                Parent = Node->Parent;
                continue;
            }

            if (!UDFExtentNodeIsRed(Sibling->Right) &&
                !UDFExtentNodeIsRed(Sibling->Left))
            {
                Sibling->Red = TRUE;
                Node = Parent;
                Parent = Node->Parent;
            }
            else
            {
                if (!UDFExtentNodeIsRed(Sibling->Left))
                {
                    if (Sibling->Right)
                        Sibling->Right->Red = FALSE;
                    Sibling->Red = TRUE;
                    UDFExtentTreeRotateLeft(Tree, Sibling);
                    Sibling = Parent->Left;
                }

                Sibling->Red = Parent->Red;
                Parent->Red = FALSE;
                if (Sibling->Left)
                    Sibling->Left->Red = FALSE;
                UDFExtentTreeRotateRight(Tree, Parent);
                Node = Tree->Root;
                Parent = NULL;
            }
        }
    }

    if (Node)
        Node->Red = FALSE;
}

VOID
UDFExtentTreeInitialize(OUT PUDF_EXTENT_TREE Tree)
{
    Tree->Root = NULL;
    Tree->Count = 0;
}

PUDF_EXTENT_NODE
UDFExtentTreeAllocateNode(VOID)
{
    PUDF_EXTENT_NODE Node =
        (PUDF_EXTENT_NODE)ExAllocateFromNPagedLookasideList(&UdfData.ExtentNodeLookasideList);

    if (Node)
        RtlZeroMemory(Node, sizeof(*Node));
    return Node;
}

VOID
UDFExtentTreeFreeNode(IN PUDF_EXTENT_NODE Node)
{
    if (Node)
        ExFreeToNPagedLookasideList(&UdfData.ExtentNodeLookasideList, Node);
}

BOOLEAN
UDFExtentTreeInsert(IN OUT PUDF_EXTENT_TREE Tree, IN PUDF_EXTENT_NODE Node)
{
    PUDF_EXTENT_NODE Parent = NULL, Current = Tree->Root;
    uint64 NodeEnd, CurrentEnd;
    uint32 NodeLength = Node->Extent.extLength & UDF_EXTENT_LENGTH_MASK;

    if (!NodeLength || Node->LogicalOffset > ((uint64)-1) - NodeLength)
        return FALSE;
    NodeEnd = Node->LogicalOffset + NodeLength;

    while (Current)
    {
        Parent = Current;
        CurrentEnd = Current->LogicalOffset +
                     (Current->Extent.extLength & UDF_EXTENT_LENGTH_MASK);
        if (NodeEnd <= Current->LogicalOffset)
            Current = Current->Left;
        else if (Node->LogicalOffset >= CurrentEnd)
            Current = Current->Right;
        else
            return FALSE;
    }

    Node->Parent = Parent;
    Node->Left = NULL;
    Node->Right = NULL;
    Node->Red = TRUE;

    if (!Parent)
        Tree->Root = Node;
    else if (Node->LogicalOffset < Parent->LogicalOffset)
        Parent->Left = Node;
    else
        Parent->Right = Node;

    UDFExtentTreeInsertFixup(Tree, Node);
    Tree->Count++;
    return TRUE;
}

VOID
UDFExtentTreeRemove(IN OUT PUDF_EXTENT_TREE Tree, IN PUDF_EXTENT_NODE Node)
{
    PUDF_EXTENT_NODE Replacement, Child, ChildParent;
    BOOLEAN WasRed;

    Replacement = Node;
    WasRed = Replacement->Red;
    if (!Node->Left)
    {
        Child = Node->Right;
        ChildParent = Node->Parent;
        UDFExtentTreeTransplant(Tree, Node, Node->Right);
    }
    else if (!Node->Right)
    {
        Child = Node->Left;
        ChildParent = Node->Parent;
        UDFExtentTreeTransplant(Tree, Node, Node->Left);
    }
    else
    {
        Replacement = UDFExtentTreeMinimum(Node->Right);
        WasRed = Replacement->Red;
        Child = Replacement->Right;
        if (Replacement->Parent == Node)
        {
            ChildParent = Replacement;
            if (Child)
                Child->Parent = Replacement;
        }
        else
        {
            ChildParent = Replacement->Parent;
            UDFExtentTreeTransplant(Tree, Replacement, Replacement->Right);
            Replacement->Right = Node->Right;
            Replacement->Right->Parent = Replacement;
        }

        UDFExtentTreeTransplant(Tree, Node, Replacement);
        Replacement->Left = Node->Left;
        Replacement->Left->Parent = Replacement;
        Replacement->Red = Node->Red;
    }

    if (!WasRed)
        UDFExtentTreeDeleteFixup(Tree, Child, ChildParent);

    Node->Left = NULL;
    Node->Right = NULL;
    Node->Parent = NULL;
    Node->Red = FALSE;
    ASSERT(Tree->Count != 0);
    Tree->Count--;
}

PUDF_EXTENT_NODE
UDFExtentTreeFind(IN PUDF_EXTENT_TREE Tree, IN uint64 LogicalOffset)
{
    PUDF_EXTENT_NODE Node = Tree->Root;
    uint32 Length;

    while (Node)
    {
        Length = Node->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
        if (LogicalOffset < Node->LogicalOffset)
            Node = Node->Left;
        else if (LogicalOffset - Node->LogicalOffset >= Length)
            Node = Node->Right;
        else
            return Node;
    }

    return NULL;
}

PUDF_EXTENT_NODE
UDFExtentTreeFirst(IN PUDF_EXTENT_TREE Tree)
{
    return Tree->Root ? UDFExtentTreeMinimum(Tree->Root) : NULL;
}

PUDF_EXTENT_NODE
UDFExtentTreeNext(IN PUDF_EXTENT_NODE Node)
{
    PUDF_EXTENT_NODE Parent;

    if (Node->Right)
        return UDFExtentTreeMinimum(Node->Right);

    Parent = Node->Parent;
    while (Parent && Node == Parent->Right)
    {
        Node = Parent;
        Parent = Parent->Parent;
    }
    return Parent;
}

NTSTATUS
UDFExtentTreeFromMapping(IN PEXTENT_MAP Mapping, OUT PUDF_EXTENT_TREE Tree)
{
    PUDF_EXTENT_NODE Node;
    uint64 LogicalOffset = 0;
    uint32 Length;

    UDFExtentTreeInitialize(Tree);
    if (!Mapping || Mapping == UDF_NO_EXTENT_MAP)
        return STATUS_SUCCESS;

    while ((Length = Mapping->extLength & UDF_EXTENT_LENGTH_MASK) != 0)
    {
        if (LogicalOffset > ((uint64)-1) - Length)
        {
            UDFExtentTreeDestroy(Tree);
            return STATUS_DATA_ERROR;
        }

        Node = UDFExtentTreeAllocateNode();
        if (!Node)
        {
            UDFExtentTreeDestroy(Tree);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Node->LogicalOffset = LogicalOffset;
        Node->Extent = *Mapping;
        if (!UDFExtentTreeInsert(Tree, Node))
        {
            UDFExtentTreeFreeNode(Node);
            UDFExtentTreeDestroy(Tree);
            return STATUS_DATA_ERROR;
        }

        LogicalOffset += Length;
        Mapping++;
    }

    return STATUS_SUCCESS;
}

static VOID
UDFExtentTreeCopyToMapping(IN PUDF_EXTENT_NODE Node, IN OUT PEXTENT_MAP *Mapping)
{
    if (!Node)
        return;

    UDFExtentTreeCopyToMapping(Node->Left, Mapping);
    **Mapping = Node->Extent;
    (*Mapping)++;
    UDFExtentTreeCopyToMapping(Node->Right, Mapping);
}

PEXTENT_MAP
UDFExtentTreeToMapping(IN PUDF_EXTENT_TREE Tree)
{
    PEXTENT_MAP Mapping, First;
    SIZE_T MappingSize;

    if (Tree->Count > (MAXULONG / sizeof(EXTENT_MAP)) - 1)
        return NULL;

    MappingSize = ((SIZE_T)Tree->Count + 1) * sizeof(EXTENT_MAP);
    First = (PEXTENT_MAP)MyAllocatePoolTag__(NonPagedPool, MappingSize, MEM_EXTMAP_TAG);
    if (!First)
        return NULL;

    Mapping = First;
    UDFExtentTreeCopyToMapping(Tree->Root, &Mapping);
    Mapping->extLength = 0;
    Mapping->extLocation = 0;
    return First;
}

VOID
UDFExtentTreeDestroy(IN OUT PUDF_EXTENT_TREE Tree)
{
    PUDF_EXTENT_NODE Node;

    while ((Node = Tree->Root) != NULL)
    {
        UDFExtentTreeRemove(Tree, Node);
        UDFExtentTreeFreeNode(Node);
    }
}

NTSTATUS
UDFDataExtentSetMapping(IN OUT PUDF_DATA_EXTENT_INFO ExtInfo, IN PEXTENT_MAP Mapping)
{
    UDF_EXTENT_TREE NewTree;
    PUDF_EXTENT_NODE Node, Next;
    uint64 LogicalOffset = 0;
    ULONG Count = 0;
    NTSTATUS Status;

    if (!ExtInfo)
        return STATUS_INVALID_PARAMETER;

    if (Mapping && Mapping != UDF_NO_EXTENT_MAP)
    {
        while (Mapping[Count].extLength & UDF_EXTENT_LENGTH_MASK)
        {
            uint32 Length = Mapping[Count].extLength & UDF_EXTENT_LENGTH_MASK;
            if (LogicalOffset > ((uint64)-1) - Length)
                return STATUS_DATA_ERROR;
            LogicalOffset += Length;
            Count++;
        }
    }

    /*
     * Reuse existing nodes when replacing a mapping with an equal or
     * smaller one. Resize/truncate callers may already have changed the
     * allocation bitmap by the time they commit the shortened mapping, so
     * this path must not introduce a new allocation-failure point.
     */
    if (Count <= ExtInfo->Mapping.Count)
    {
        Node = UDFExtentTreeFirst(&ExtInfo->Mapping);
        for (ULONG i = 0; i < Count; i++)
        {
            ASSERT(Node);
            Node->Extent = Mapping[i];
            Node = UDFExtentTreeNext(Node);
        }

        /* Recompute logical keys in order; old keys need not match changed
         * extent lengths, but the in-order tree shape remains valid. */
        LogicalOffset = 0;
        Node = UDFExtentTreeFirst(&ExtInfo->Mapping);
        for (ULONG i = 0; i < Count; i++)
        {
            Node->LogicalOffset = LogicalOffset;
            LogicalOffset += Node->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
            Node = UDFExtentTreeNext(Node);
        }
        while (Node)
        {
            Next = UDFExtentTreeNext(Node);
            UDFExtentTreeRemove(&ExtInfo->Mapping, Node);
            UDFExtentTreeFreeNode(Node);
            Node = Next;
        }
        return STATUS_SUCCESS;
    }

    Status = UDFExtentTreeFromMapping(Mapping, &NewTree);
    if (!NT_SUCCESS(Status))
        return Status;

    UDFExtentTreeDestroy(&ExtInfo->Mapping);
    ExtInfo->Mapping = NewTree;
    return STATUS_SUCCESS;
}

NTSTATUS
UDFDataExtentAppend(IN OUT PUDF_DATA_EXTENT_INFO ExtInfo, IN PEXTENT_AD Extent)
{
    PUDF_EXTENT_NODE Node;
    int64 Length;

    if (!ExtInfo || !Extent || !(Extent->extLength & UDF_EXTENT_LENGTH_MASK))
        return STATUS_INVALID_PARAMETER;

    Length = UDFDataExtentLength(ExtInfo);
    if (Length < 0)
        return STATUS_DATA_ERROR;

    Node = UDFExtentTreeAllocateNode();
    if (!Node)
        return STATUS_INSUFFICIENT_RESOURCES;
    Node->LogicalOffset = (uint64)Length;
    Node->Extent = *Extent;
    if (!UDFExtentTreeInsert(&ExtInfo->Mapping, Node))
    {
        UDFExtentTreeFreeNode(Node);
        return STATUS_DATA_ERROR;
    }
    return STATUS_SUCCESS;
}

VOID
UDFDataExtentKeepFirst(IN OUT PUDF_DATA_EXTENT_INFO ExtInfo)
{
    PUDF_EXTENT_NODE Node, Next;
    PUDF_EXTENT_NODE First = UDFExtentTreeFirst(&ExtInfo->Mapping);

    if (!First)
        return;

    First->LogicalOffset = 0;
    for (Node = UDFExtentTreeNext(First); Node; Node = Next)
    {
        Next = UDFExtentTreeNext(Node);
        UDFExtentTreeRemove(&ExtInfo->Mapping, Node);
        UDFExtentTreeFreeNode(Node);
    }
}

NTSTATUS
UDFDataExtentClone(OUT PUDF_DATA_EXTENT_INFO Destination, IN PUDF_DATA_EXTENT_INFO Source)
{
    UDF_EXTENT_TREE NewTree;
    PUDF_EXTENT_NODE Node, Copy;
    NTSTATUS Status;

    if (!Destination || !Source)
        return STATUS_INVALID_PARAMETER;

    UDFExtentTreeInitialize(&NewTree);
    for (Node = UDFExtentTreeFirst(&Source->Mapping);
         Node;
         Node = UDFExtentTreeNext(Node))
    {
        Copy = UDFExtentTreeAllocateNode();
        if (!Copy)
        {
            UDFExtentTreeDestroy(&NewTree);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        Copy->LogicalOffset = Node->LogicalOffset;
        Copy->Extent = Node->Extent;
        if (!UDFExtentTreeInsert(&NewTree, Copy))
        {
            UDFExtentTreeFreeNode(Copy);
            UDFExtentTreeDestroy(&NewTree);
            return STATUS_DATA_ERROR;
        }
    }

    UDFExtentTreeDestroy(&Destination->Mapping);
    Destination->Mapping = NewTree;

    Destination->Offset = Source->Offset;
    Destination->Length = Source->Length;
    Destination->Modified = Source->Modified;
    Destination->Flags = Source->Flags;
    return STATUS_SUCCESS;
}

NTSTATUS
UDFDataExtentCloneMapping(IN OUT PUDF_DATA_EXTENT_INFO Destination,
                          IN PUDF_DATA_EXTENT_INFO Source)
{
    UDF_DATA_EXTENT_INFO Copy = {0};
    NTSTATUS Status;

    if (!Destination || !Source)
        return STATUS_INVALID_PARAMETER;
    if (Destination == Source)
        return STATUS_SUCCESS;

    Status = UDFDataExtentClone(&Copy, Source);
    if (!NT_SUCCESS(Status))
        return Status;

    UDFExtentTreeDestroy(&Destination->Mapping);
    Destination->Mapping = Copy.Mapping;
    UDFExtentTreeInitialize(&Copy.Mapping);
    return STATUS_SUCCESS;
}

PEXTENT_MAP
UDFDataExtentToMapping(IN PUDF_DATA_EXTENT_INFO ExtInfo)
{
    if (!ExtInfo)
        return NULL;
    return UDFExtentTreeToMapping(&ExtInfo->Mapping);
}

PEXTENT_MAP
UDFFeExtentToMapping(IN PUDF_DATA_EXTENT_INFO ExtInfo)
{
    return UDFDataExtentToMapping(ExtInfo);
}

VOID
UDFDataExtentDestroy(IN OUT PUDF_DATA_EXTENT_INFO ExtInfo)
{
    if (ExtInfo)
        UDFExtentTreeDestroy(&ExtInfo->Mapping);
}

PUDF_EXTENT_NODE
UDFDataExtentGetNode(IN PUDF_DATA_EXTENT_INFO ExtInfo, IN ULONG Index)
{
    PUDF_EXTENT_NODE Node;

    if (!ExtInfo || Index >= ExtInfo->Mapping.Count)
        return NULL;

    Node = UDFExtentTreeFirst(&ExtInfo->Mapping);
    while (Index-- && Node)
        Node = UDFExtentTreeNext(Node);
    return Node;
}

int64
UDFDataExtentLength(IN PUDF_DATA_EXTENT_INFO ExtInfo)
{
    PUDF_EXTENT_NODE Node;
    int64 Length = 0;

    if (!ExtInfo)
        return 0;

    for (Node = UDFExtentTreeFirst(&ExtInfo->Mapping);
         Node;
         Node = UDFExtentTreeNext(Node))
        Length += Node->Extent.extLength & UDF_EXTENT_LENGTH_MASK;
    return Length;
}
