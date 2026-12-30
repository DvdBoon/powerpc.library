/*
 * setsched.c -- SetScheduling compares SCHED_REACTION as a signed number.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <utility/tagitem.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define OFFS_DEVICEID   0x40            /* pp_DeviceID */
#define OFFS_LOWACT     0x410           /* pp_LowActivityPri */

#define DEVICE_MPC107   0x0004UL
#define DEVICE_MPC8343E 0x0086UL
#define DEVICE_MPC8314E 0x00B6UL
#define DEVICE_HARRIER  0x480BUL

static int fails;

static ULONG baseWord(ULONG off)
{
    return *(volatile ULONG*)((ULONG)PowerPCBase + off);
}

/* SetScheduling(SCHED_REACTION, n), then what pp_LowActivityPri holds */
static LONG reaction(LONG n)
{
    struct TagItem t[2];

    t[0].ti_Tag  = SCHED_REACTION;
    t[0].ti_Data = (ULONG)n;
    t[1].ti_Tag  = TAG_END;
    t[1].ti_Data = 0;
    SetScheduling(t);
    return (LONG)baseWord(OFFS_LOWACT);
}

static void trial(const char* what, LONG n, LONG want)
{
    LONG got = reaction(n);
    int  ok  = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-46s got %6ld want %6ld  %s\n", what, got, want, ok ? "ok" : "FAIL");
}

int main(void)
{
    ULONG dev;
    LONG  orig, got;

    printf("setsched -- SetScheduling compares SCHED_REACTION as a signed number (T11)\n\n");

    dev = baseWord(OFFS_DEVICEID);
    if ((dev != DEVICE_MPC107) && (dev != DEVICE_MPC8343E) && (dev != DEVICE_MPC8314E) &&
        (dev != DEVICE_HARRIER))
    {
        printf("  the card at base + 0x40 is 0x%04lx, which this program does not know: the\n"
               "  offsets are those of another layout of the library base\n\nINCONCLUSIVE\n", dev);
        return 5;
    }
    orig = (LONG)baseWord(OFFS_LOWACT);
    printf("  card 0x%04lx, pp_LowActivityPri at the start: %ld\n\n", dev, orig);

    /* 0: the harness -- a value both libraries handle must land in the field we read */
    got = reaction(3);
    if (got != 3000)
    {
        printf("  harness: SetScheduling(3) left %ld in the field at 0x410, want 3000: the\n"
               "  offset or the call is not what this program was written for\n\nINCONCLUSIVE\n", got);
        if ((orig >= 1000) && (orig <= 20000) && ((orig % 1000) == 0))
        {
            reaction(orig / 1000);
        }
        return 5;
    }
    printf("  harness: SetScheduling(3) leaves 3000 in the field\n\n");

    printf("  controls, the same in both libraries\n");
    trial("C1 n = 0, below the range", 0, 1000);
    trial("C2 n = 1", 1, 1000);
    trial("C3 n = 20", 20, 20000);
    trial("C4 n = 21, above the range", 21, 20000);
    trial("C5 n = 0x7FFFFFFF, the largest positive number", 0x7FFFFFFF, 20000);

    printf("\n  negative arguments: a signed compare gives 1 (T11)\n");
    trial("T1 n = -1", -1, 1000);
    trial("T2 n = -5", -5, 1000);
    trial("T3 n = 0x80000000, the smallest", (LONG)0x80000000UL, 1000);

    /* the value that stood there at the start goes back */
    if ((orig >= 1000) && (orig <= 20000) && ((orig % 1000) == 0))
    {
        got = reaction(orig / 1000);
        printf("\n  pp_LowActivityPri put back to %ld: %s\n", orig, (got == orig) ? "ok" : "NOT RESTORED");
    }
    else
    {
        printf("\n  pp_LowActivityPri was %ld at the start, not a value SetScheduling sets: left at %ld\n",
               orig, got);
    }

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
