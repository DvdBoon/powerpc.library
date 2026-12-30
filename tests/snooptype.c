/*
 * snooptype.c -- SnoopTask refuses every type but SNOOP_START and SNOOP_EXIT.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

static int fails;

ULONG snoopStub(void)
{
    return 0;
}

/* SnoopTask with the callback (unless withCode is 0), no data and this type */
static ULONG snoop(ULONG type, int withCode)
{
    struct TagItem t[4];
    LONG           n = 0;

    if (withCode)
    {
        t[n].ti_Tag  = SNOOP_CODE;
        t[n].ti_Data = (ULONG)snoopStub;
        n++;
    }
    t[n].ti_Tag  = SNOOP_DATA;
    t[n].ti_Data = 0;
    n++;
    t[n].ti_Tag  = SNOOP_TYPE;
    t[n].ti_Data = type;
    n++;
    t[n].ti_Tag  = TAG_END;
    t[n].ti_Data = 0;
    return SnoopTask(t);
}

static void accepted(const char* what, ULONG type)
{
    ULONG id = snoop(type, 1);
    int   ok = (id != 0);

    if (ok)
    {
        EndSnoopTask(id);
    }
    else
    {
        fails++;
    }
    printf("  %-52s got 0x%08lx want an ID  %s\n", what, id, ok ? "ok" : "FAIL");
}

static void refused(const char* what, ULONG type, int withCode)
{
    ULONG id = snoop(type, withCode);
    int   ok = (id == 0);

    if (!ok)
    {
        fails++;
        EndSnoopTask(id);
    }
    printf("  %-52s got 0x%08lx want 0       %s\n", what, id, ok ? "ok" : "FAIL (it was listed, and is taken off again)");
}

int main(void)
{
    printf("snooptype -- SnoopTask refuses every type but SNOOP_START and SNOOP_EXIT (T10)\n\n");

    printf("  controls, the same in both libraries\n");
    accepted("C1 SNOOP_START", SNOOP_START);
    accepted("C2 SNOOP_EXIT", SNOOP_EXIT);
    refused("C3 type 0", 0, 1);
    refused("C4 SNOOP_START without a SNOOP_CODE", SNOOP_START, 0);

    printf("\n  types that are neither (T10)\n");
    refused("T1 type 3, SNOOP_START | SNOOP_EXIT", SNOOP_START | SNOOP_EXIT, 1);
    refused("T2 type 0x80", 0x80, 1);
    refused("T3 type 0xFFFFFFFF", 0xFFFFFFFFUL, 1);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
