/*
 * rawdofmt.c -- RawDoFmtPPC's hex digits, its precision, and long %s strings.
 */

#pragma pack(push,2)
#include <exec/types.h>
#include <powerpc/powerpc.h>
#include <proto/powerpc.h>
#pragma pack(pop)

#include <stdio.h>

#define BUFSIZE     512
#define GUARD       16
#define FILL        0xA5
#define SHOW        40

static UBYTE buf[BUFSIZE + GUARD + 1];
static char  str300[301];
static char  str256[257];

/* "abc" with known bytes after it, so an over-read stays inside this array */
static char  abcThen[16] = { 'a', 'b', 'c', 0, 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z', 0, 0 };

static int fails;

static ULONG textLen(const char* s)
{
    ULONG n = 0;

    while (s[n])
    {
        n++;
    }
    return n;
}

static int sameText(const char* a, const char* b)
{
    while ((*a) && (*a == *b))
    {
        a++;
        b++;
    }
    return (*a == *b);
}

/* up to SHOW characters, with anything unprintable as '.' */
static void showText(const char* s)
{
    ULONG i;

    for (i = 0; (i < SHOW) && (s[i]); i++)
    {
        UBYTE c = (UBYTE)s[i];
        printf("%c", ((c < 32) || (c > 126)) ? '.' : c);
    }
    if (s[i])
    {
        printf("...");
    }
}

static void checkFmt(const char* what, const char* format, APTR data, const char* want)
{
    ULONG i;
    ULONG wantLen = textLen(want);
    int   ok;
    int   guardOk = 1;

    for (i = 0; i < sizeof(buf); i++)
    {
        buf[i] = FILL;
    }

    RawDoFmtPPC((STRPTR)format, data, NULL, (APTR)buf);

    ok = sameText((const char*)buf, want);
    for (i = wantLen + 1; (i < wantLen + 1 + GUARD) && (i < sizeof(buf)); i++)
    {
        if (buf[i] != FILL)
        {
            guardOk = 0;
        }
    }
    if (!(ok && guardOk))
    {
        fails++;
    }

    printf("  %-40s got \"", what);
    showText((const char*)buf);
    printf("\" (%lu)  want %lu  %s%s\n", textLen((const char*)buf), wantLen,
           (ok && guardOk) ? "ok" : "FAIL", guardOk ? "" : ", guard overwritten");
}

int main(void)
{
    ULONG d1[1] = { 0x12345678UL };
    ULONG d2[1] = { 0xDEADBEEFUL };
    UWORD w3[1] = { 0xBEEF };
    UWORD w4[1] = { 0x0042 };
    ULONG d5[1] = { 0x000000F0UL };
    ULONG d6[1] = { 0 };
    ULONG s7[1];
    ULONG s8[1];
    ULONG d9[1] = { 12345 };
    ULONG s12[1];
    ULONG s13[1];
    ULONG i;

    printf("rawdofmt -- RawDoFmtPPC's hex digits, precision and long strings (F1, F2, F3)\n\n");

    for (i = 0; i < 300; i++)
    {
        str300[i] = 'x';
    }
    str300[300] = 0;
    for (i = 0; i < 256; i++)
    {
        str256[i] = 'y';
    }
    str256[256] = 0;

    s7[0]  = (ULONG)"abcdef";
    s8[0]  = (ULONG)abcThen;
    s12[0] = (ULONG)str300;
    s13[0] = (ULONG)str256;

    /* F2: hex */
    checkFmt("1 %lx of 0x12345678",       "%lx", d1, "12345678");
    checkFmt("2 %lx of 0xDEADBEEF",       "%lx", d2, "DEADBEEF");
    checkFmt("3 %x of the word 0xBEEF",   "%x",  w3, "BEEF");
    checkFmt("4 %x of the word 0x0042",   "%x",  w4, "42");
    checkFmt("5 %lx of 0x000000F0",       "%lx", d5, "F0");
    checkFmt("6 %lx of 0",                "%lx", d6, "0");

    /* F1: the precision is a maximum */
    checkFmt("7 %.3s of \"abcdef\"",      "%.3s",    s7, "abc");
    checkFmt("8 %.10s| of \"abc\"",       "%.10s|",  s8, "abc|");
    checkFmt("9 %.2ld of 12345",          "%.2ld",   d9, "12");
    checkFmt("10 %5.2s| of \"abcdef\"",   "%5.2s|",  s7, "   ab|");
    checkFmt("11 %-5.2s| of \"abcdef\"",  "%-5.2s|", s7, "ab   |");

    /* F3: lengths past 255 */
    checkFmt("12 %s of 300 characters",   "%s", s12, str300);
    checkFmt("13 %s of 256 characters",   "%s", s13, str256);

    printf("\n%s\n", fails ? "FAIL" : "PASS");
    return fails ? 20 : 0;
}
