/*
 * insertppc.c -- InsertPPC at the tail sets the node's back link.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/nodes.h>
#include <exec/lists.h>
#include <exec/memory.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define NODES   8

static int fails;

static struct List* list;
static struct Node* n[NODES];
static struct Node* scratch;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-58s got 0x%08lx want 0x%08lx  %s\n",
           what, got, want, ok ? "ok" : "FAIL");
}

static APTR block(void)
{
    return AllocVecPPC(64, MEMF_PUBLIC | MEMF_CLEAR, 32);
}

/* every node's links point at the scratch node, whose own point at itself */
static void poison(void)
{
    LONG i;

    scratch->ln_Succ = scratch;
    scratch->ln_Pred = scratch;
    for (i = 0; i < NODES; i++)
    {
        n[i]->ln_Succ = scratch;
        n[i]->ln_Pred = scratch;
    }
}

/* the nodes between the head and the tail marker, going forward; -1 if the walk does not end */
static LONG walkFwd(void)
{
    struct Node* p = list->lh_Head;
    LONG count = 0;

    while (p->ln_Succ)
    {
        count++;
        if (count > NODES)
        {
            return -1;
        }
        p = p->ln_Succ;
    }
    return count;
}

/* the same, going back from lh_TailPred; -1 if it does not end */
static LONG walkBack(void)
{
    struct Node* p = list->lh_TailPred;
    LONG count = 0;

    while (p->ln_Pred)
    {
        count++;
        if (count > NODES)
        {
            return -1;
        }
        p = p->ln_Pred;
    }
    return count;
}

#define MARKER      ((struct Node*)&list->lh_Tail)
#define HEAD        ((struct Node*)list)

int main(void)
{
    LONG i, ok;

    printf("insertppc -- InsertPPC at the tail sets the node's back link (E7)\n\n");

    list    = (struct List*)block();
    scratch = (struct Node*)block();
    for (i = 0; i < NODES; i++)
    {
        n[i] = (struct Node*)block();
    }
    ok = (list != NULL) && (scratch != NULL);
    for (i = 0; i < NODES; i++)
    {
        ok = ok && (n[i] != NULL);
    }
    if (!ok)
    {
        printf("  AllocVecPPC failed\n\nINCONCLUSIVE\n");
        return 5;
    }

    /* 0: the harness -- a list of two built by the library's own calls walks the same both ways */
    poison();
    NewListPPC(list);
    AddTailPPC(list, n[0]);
    AddTailPPC(list, n[1]);
    ok = (walkFwd() == 2) && (walkBack() == 2) && (n[0]->ln_Pred == HEAD) && (n[1]->ln_Pred == n[0]) &&
         (list->lh_TailPred == n[1]) && (n[1]->ln_Succ == MARKER);
    if (!ok)
    {
        printf("  NewListPPC and AddTailPPC did not build a consistent list of two\n\nINCONCLUSIVE\n");
        return 5;
    }
    printf("  harness: a list of two built with AddTailPPC walks the same both ways\n\n");

    /* T1-T6: the tail of a list of two */
    printf("  the tail of a list of two: InsertPPC(list, n2, &lh_Tail)\n");
    InsertPPC(list, n[2], MARKER);
    check("T1 the new node's ln_Succ is the tail marker", (ULONG)n[2]->ln_Succ, (ULONG)MARKER);
    check("T2 its ln_Pred is the node that was last", (ULONG)n[2]->ln_Pred, (ULONG)n[1]);
    check("T3 lh_TailPred is the new node", (ULONG)list->lh_TailPred, (ULONG)n[2]);
    check("T4 the old last node's ln_Succ is the new node", (ULONG)n[1]->ln_Succ, (ULONG)n[2]);
    check("T5 a walk back from lh_TailPred visits three nodes", (ULONG)walkBack(), 3);
    if (n[2]->ln_Pred == n[1])
    {
        RemovePPC(n[2]);
        check("T6 RemovePPC of it leaves two nodes, both ways", (ULONG)((walkFwd() == 2) && (walkBack() == 2) &&
              (list->lh_TailPred == n[1]) && (n[1]->ln_Succ == MARKER)), 1);
    }
    else
    {
        printf("  T6 skipped: the new node's back link is stale, RemovePPC would go through it\n");
    }

    /* C1, C2: the other two branches, on a fresh list of two */
    printf("\n  the other branches, on a fresh list of two\n");
    poison();
    NewListPPC(list);
    AddTailPPC(list, n[0]);
    AddTailPPC(list, n[1]);
    InsertPPC(list, n[3], n[0]);
    check("C1 after the first node: ln_Succ is the second, ln_Pred the first", (ULONG)((n[3]->ln_Succ == n[1]) &&
          (n[3]->ln_Pred == n[0]) && (n[0]->ln_Succ == n[3]) && (n[1]->ln_Pred == n[3]) &&
          (walkFwd() == 3) && (walkBack() == 3)), 1);
    InsertPPC(list, n[4], NULL);
    check("C2 pred 0: the head -- ln_Pred is the list, ln_Succ the old first", (ULONG)((n[4]->ln_Pred == HEAD) &&
          (n[4]->ln_Succ == n[0]) && (list->lh_Head == n[4]) && (n[0]->ln_Pred == n[4]) &&
          (walkFwd() == 4) && (walkBack() == 4)), 1);

    /* T7-T9: the tail of an empty list, where the node before the marker is the head itself */
    printf("\n  the tail of an EMPTY list: InsertPPC(list, n5, &lh_Tail)\n");
    poison();
    NewListPPC(list);
    InsertPPC(list, n[5], MARKER);
    check("T7 the node's ln_Pred is the head (the list itself)", (ULONG)n[5]->ln_Pred, (ULONG)HEAD);
    check("T8 lh_Head, lh_TailPred and ln_Succ are right", (ULONG)((list->lh_Head == n[5]) &&
          (list->lh_TailPred == n[5]) && (n[5]->ln_Succ == MARKER)), 1);
    if (n[5]->ln_Pred == HEAD)
    {
        RemovePPC(n[5]);
        check("T9 RemovePPC of it leaves the list empty", (ULONG)((list->lh_Head == MARKER) &&
              (list->lh_TailPred == HEAD)), 1);
    }
    else
    {
        printf("  T9 skipped: the node's back link is stale, RemovePPC would go through it\n");
    }

    for (i = 0; i < NODES; i++)
    {
        FreeVecPPC(n[i]);
    }
    FreeVecPPC(scratch);
    FreeVecPPC(list);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
