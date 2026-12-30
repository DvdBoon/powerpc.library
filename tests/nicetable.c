/*
 * nicetable.c -- pp_NICETable points into the library's own memory, the NICE table reads right from user mode, and CreateTaskPPC computes tp_Desired from it.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include "ppcasm.h"

#include <stdio.h>

#define OFFS_NICETABLE  0x40C
#define LVO_FINDTASKPPC 346
#define NICE_ENTRIES    41
#define PRI_OFFSET      2000UL
#define LOW_WINDOW      0x200000UL      /* BAT0: the supervisor-only 2 MB, setupppc.c */
#define VEC_WINDOW_LO   0xFFF00000UL    /* VECTOR_TABLE_DEFAULT: where a Harrier's setup hunk runs, */
#define VEC_WINDOW_HI   0xFFF20000UL
#define NEAR_CODE       0x10000UL       /* the functions hunk is 39,168 bytes */

/* entry[i] = round(2^(i*6/40) * 2^24), for nice -20..+20; lib/supportppc.s _NiceTable */
static const ULONG niceTab[NICE_ENTRIES] =
{
    16777216UL,  18615487UL,  20655176UL,  22918352UL,  25429504UL,
    28215802UL,  31307392UL,  34737726UL,  38543921UL,  42767158UL,
    47453133UL,  52652548UL,  58421659UL,  64822890UL,  71925500UL,
    79806339UL,  88550677UL,  98253128UL,  109018671UL, 120963790UL,
    134217728UL, 148923894UL, 165241406UL, 183346820UL, 203436034UL,
    225726413UL, 250459137UL, 277901812UL, 308351367UL, 342137263UL,
    379625063UL, 421220380UL, 467373275UL, 518583118UL, 575403996UL,
    638450708UL, 708405415UL, 786025023UL, 872149370UL, 967710316UL,
    1073741824UL
};

static const LONG niceVals[3] = { -20, 0, 20 };

ASMFUNC0(ULONG, getR2, "\tmr\tr3,r2")

static volatile ULONG g_release;
static volatile ULONG g_exited;

static int fails;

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

void niceChild(void)
{
    while (!g_release)
    {
        WaitTime(0, 10000);
    }
    g_exited++;
}

static struct TaskPPC* makeTask(LONG nice)
{
    struct TaskPPC* me = FindTaskPPC(NULL);
    struct TagItem  ti[7];

    ti[0].ti_Tag  = TASKATTR_CODE;
    ti[0].ti_Data = (ULONG)niceChild;
    ti[1].ti_Tag  = TASKATTR_NAME;
    ti[1].ti_Data = (ULONG)"nicetable child";
    ti[2].ti_Tag  = TASKATTR_PRI;
    ti[2].ti_Data = (ULONG)(LONG)me->tp_Task.tc_Node.ln_Pri;
    ti[3].ti_Tag  = TASKATTR_STACKSIZE;
    ti[3].ti_Data = 16384;
    ti[4].ti_Tag  = TASKATTR_R2;
    ti[4].ti_Data = getR2();
    ti[5].ti_Tag  = TASKATTR_NICE;
    ti[5].ti_Data = (ULONG)nice;
    ti[6].ti_Tag  = TAG_END;
    ti[6].ti_Data = 0;
    return CreateTaskPPC(ti);
}

int main(void)
{
    ULONG tab    = *(volatile ULONG*)((ULONG)PowerPCBase + OFFS_NICETABLE);
    ULONG fn     = *(volatile ULONG*)((ULONG)PowerPCBase - LVO_FINDTASKPPC);
    int   inLow  = (tab < LOW_WINDOW);
    int   inVec  = ((tab >= VEC_WINDOW_LO) && (tab < VEC_WINDOW_HI));
    int   inCode = ((tab - fn + NEAR_CODE) < (2 * NEAR_CODE));
    ULONG created = 0, bad = 0, t;
    LONG  i;
    char  label[64];

    printf("nicetable -- the NICE table is in the library's own memory (S3)\n\n");
    printf("  pp_NICETable = 0x%08lx   FindTaskPPC's code at 0x%08lx\n", tab, fn);
    fflush(stdout);

    check("1 pp_NICETable is set", (tab != 0), 1);
    check("2 ... and is in the library's own memory, near its code", inCode, 1);
    if (inLow)
    {
        printf("  (2: the low 2 MB, supervisor only)\n");
    }
    else if (inVec)
    {
        printf("  (2: the vector window, the setup hunk's boot-time alias; user code\n"
               "      reads it through a PTE, and it stays there after IP is cleared)\n");
    }
    else if (!inCode)
    {
        printf("  (2: not within 64 KB of the library's code)\n");
    }

    if (!inLow)
    {
        volatile ULONG* p = (volatile ULONG*)tab;

        for (i = 0; i < NICE_ENTRIES; i++)
        {
            if (p[i] != niceTab[i])
            {
                bad++;
            }
        }
        check("3 the 41 entries read from user mode: how many differ", bad, 0);
        check("4a entry 0 is 2^24", p[0], 16777216UL);
        check("4b entry 20 is 2^27", p[20], 134217728UL);
        check("4c entry 40 is 2^30", p[40], 1073741824UL);
        if (inVec)
        {
            printf("  (3, 4: read through the vector window, which works; check 2 is what differs)\n");
        }
    }
    else
    {
        printf("  3, 4: not made: the table is in the low 2 MB, where a user read faults\n");
    }

    printf("\n  tp_Desired at birth, TASKATTR_NICE -20, 0 and +20\n");
    fflush(stdout);

    for (i = 0; i < 3; i++)
    {
        ULONG           want = (PRI_OFFSET << 16) / (niceTab[niceVals[i] + (NICE_ENTRIES / 2)] >> 8);
        struct TaskPPC* task = makeTask(niceVals[i]);
        ULONG           got;

        if (!task)
        {
            printf("  CreateTaskPPC failed for nice %ld\n", niceVals[i]);
            fails++;
            continue;
        }
        got = *(volatile ULONG*)&task->tp_Desired;
        created++;
        sprintf(label, "%ld nice %ld: tp_Desired (tp_Nice %ld)", 5 + i, niceVals[i], (LONG)task->tp_Nice);
        check(label, got, want);
    }

    g_release = 1;
    for (t = 0; (g_exited < created) && (t < 300); t++)
    {
        WaitTime(0, 10000);
    }
    if (g_exited < created)
    {
        printf("  (%lu of %lu children had ended after 3 s)\n", g_exited, created);
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
