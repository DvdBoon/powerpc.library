/*
 * setsignal.c -- SetSignalPPC's return value.
 */
#pragma pack(push,2)
#include <exec/types.h>
#include <exec/tasks.h>
#include <powerpc/powerpc.h>
#include <powerpc/tasksPPC.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

static int fails;

static void check(const char* what, ULONG got, ULONG want)
{
    int ok = (got == want);

    if (!ok)
    {
        fails++;
    }
    printf("  %-62s got 0x%08lx = 0x%08lx  %s\n", what, got, want, ok ? "ok" : "FAIL");
}

int main(void)
{
    struct TaskPPC* me     = FindTaskPPC(NULL);
    LONG            bitNum = AllocSignalPPC(-1);
    ULONG           bit, r;

    printf("setsignal -- SetSignalPPC's return value (X1)\n\n");

    if (bitNum == -1)
    {
        printf("  AllocSignalPPC failed\n\nFAIL\n");
        return 20;
    }
    bit = 1UL << bitNum;
    printf("  signal bit %ld, mask 0x%08lx\n\n", bitNum, bit);
    SetSignalPPC(0, bit);

    r = SetSignalPPC(bit, bit);
    check("1  SetSignalPPC(bit, bit) returns the old value: bit clear", r & bit, 0);
    r = SetSignalPPC(0, 0);
    check("2  SetSignalPPC(0, 0) shows it set", r & bit, bit);
    r = SetSignalPPC(0, bit);
    check("3  SetSignalPPC(0, bit) returns the old value: bit SET", r & bit, bit);
    r = SetSignalPPC(0, 0);
    check("4  ... and has cleared it", r & bit, 0);

    SignalPPC(me, bit);
    r = SetSignalPPC(0, bit);
    check("5  SignalPPC to itself, then SetSignalPPC(0, bit) & bit", r & bit, bit);
    r = SetSignalPPC(0, 0);
    check("6  ... and has cleared it", r & bit, 0);

    FreeSignalPPC(bitNum);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
