/*
 * payload.c -- the character-load hook of the eiphook payload.
 *
 * This is i386 code that the launcher (eiphook.c) copies into the running
 * game, M.U.G.E.N beta 2002.04.14 for Linux. It is freestanding: no C
 * library. It calls the game's own functions at their fixed addresses,
 * with the cdecl convention the game was compiled with (GCC 2.96).
 *
 * When a match starts (and in turns mode, when the next member comes in),
 * GameLoadAndCreateChars (0x080b0610) loads each team member with
 *
 *     chardef = PlayerCacheLoad(charno);          at 0x080b06a4
 *
 * The launcher turns that call into a call to hook_cacheload() below. When
 * EIP is a member of either team of the match, every character that is
 * not EIP is loaded from EIP's folder as the stand-in .def (1.def) instead
 * of its own .def. The select and VS screens show the characters from the
 * character table (charinfo), which is not touched, so they still show
 * the characters that were picked.
 *
 * The other half of the hook, the life-0 fixes, is in payload_stubs.S.
 */
#include "eiphook_cfg.h"

/* ---- game data (offsets in bytes unless marked "ints") ----------------- */

#define ENGINE_G            (*(char **)0x08287a74)    /* g: the game's global state */
#define G_CHARINFO_B        0x52d0          /* charinfo *: the character table */
#define G_NUM_CHARS_B       0x52d4          /* int: entries in the character table */

/* One charinfo entry per character listed in data/select.def. */
#define CHARINFO_SIZE       0x702c
#define CI_FILENAME         0x100b          /* char[]: .def file name, "EIP.def" */
#define CI_DIRNAME          0x200a          /* char[]: its folder, "chars/EIP/" */

/* chardef (a loaded .def): its slot in the character cache, -1 = none */
#define CD_CACHE_INDEX      0x10a8

/* The two teams of the match, inside g (offsets in ints). Each side has up
 * to TEAM_MAX_SETS member sets: turns mode plays them one after another,
 * the other modes have one set. Each member is 5 ints; the second of them
 * is the charno (index in charinfo), -1 for an empty slot. */
#define TEAM_STRIDE         0x6a7           /* side 1 = side 0 + TEAM_STRIDE */
#define TEAM_NUM_SETS       0x33b9          /* sets in this side */
#define TEAM_SET_STRIDE     0x17            /* set n = set 0 + n * TEAM_SET_STRIDE */
#define TEAM_SET_COUNT      0x33bd          /* members in the set */
#define TEAM_MEMBER_CHARNO  0x33bf          /* + member * 5 */
#define TEAM_MAX_SETS       4
#define TEAM_MAX_MEMBERS    4

/* PlayerCacheLoad: loads character `charno` through the character cache;
 * returns the chardef, or 0 after leaving an error message. */
typedef int   (*PlayerCacheLoad_t)(int charno);
/* PlayerDefLoad: loads a .def file directly; returns the chardef or 0. */
typedef void *(*PlayerDefLoad_t)(const char *dirname, const char *filename);
#define PlayerCacheLoad ((PlayerCacheLoad_t)0x080ac660)
#define PlayerDefLoad   ((PlayerDefLoad_t)0x080acba0)

/* ---- configuration ---------------------------------------------------- */

/* Defaults only: the launcher overwrites this block with the command-line
 * values before the game runs. In .data (not .bss) because it must be part
 * of the image the launcher writes. */
struct eiphook_cfg cfg = { "EIP", "EIP.def", "1.def" };

/* ---- state ------------------------------------------------------------ */

/* The stand-in chardef. It is loaded the first time it is needed and kept
 * for the rest of the session: later matches reuse it, as the character
 * cache does for ordinary characters. It is not in the cache (its cache
 * index is set to -1), so the engine never frees it: GameFreeChars and
 * GameUnloadStage release only chardefs with a cache index, and
 * PlayerCacheClear frees only the chardefs the cache table points to.
 * stub_dir remembers the folder it was loaded from; should EIP be found in
 * another folder (two select.def entries for EIP folders that differ in
 * case), the stand-in is loaded again from there. The previous one is then
 * not freed: the game has no function to free a chardef outside the
 * cache, so this costs one extra copy per such folder. */
static void *stub_chardef;
static char  stub_dir[0x1000];

/* ---- helpers (no C library in here) ----------------------------------- */

static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

/* 1 when a and b are equal, ignoring ASCII case. */
static int strieq(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return lower(*a) == lower(*b);
}

/* 1 when a and b are equal. */
static int streq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* 1 when the last component of a folder path equals name, ignoring case:
 * "chars/EIP/" and "chars\eip" both match "EIP". */
static int folder_is(const char *dir, const char *name)
{
    const char *end = dir, *start;
    int n;

    while (*end) end++;
    while (end > dir && (end[-1] == '/' || end[-1] == '\\')) end--;
    start = end;
    while (start > dir && start[-1] != '/' && start[-1] != '\\') start--;
    for (n = 0; start + n < end; n++)
        if (!name[n] || lower(start[n]) != lower(name[n])) return 0;
    return name[n] == 0;
}

/* The character table entry of charno (no range check). */
static char *charinfo(int charno)
{
    return *(char **)(ENGINE_G + G_CHARINFO_B) + charno * CHARINFO_SIZE;
}

/* 1 when charno is EIP: its folder and its .def file name match the
 * configured ones. Out-of-range values are never EIP. */
static int is_eip(int charno)
{
    char *ci;

    if (charno < 0 || charno >= *(int *)(ENGINE_G + G_NUM_CHARS_B)) return 0;
    ci = charinfo(charno);
    return folder_is(ci + CI_DIRNAME, cfg.eip_folder) && strieq(ci + CI_FILENAME, cfg.eip_def);
}

/* The charno of EIP if it is a member of either team of this match (in any
 * member set), else -1. The counts are clamped to the table sizes so that
 * a team record that is not set up yet cannot make this read past it. */
static int find_eip(void)
{
    int *g = (int *)ENGINE_G;
    int side, set, k, sets, count, charno;

    for (side = 0; side < 2; side++) {
        int *t = g + side * TEAM_STRIDE;
        sets = t[TEAM_NUM_SETS];
        if (sets < 1) sets = 1;
        if (sets > TEAM_MAX_SETS) sets = TEAM_MAX_SETS;
        for (set = 0; set < sets; set++) {
            count = t[set * TEAM_SET_STRIDE + TEAM_SET_COUNT];
            if (count > TEAM_MAX_MEMBERS) count = TEAM_MAX_MEMBERS;
            for (k = 0; k < count; k++) {
                charno = t[set * TEAM_SET_STRIDE + TEAM_MEMBER_CHARNO + k * 5];
                if (charno != -1 && is_eip(charno)) return charno;
            }
        }
    }
    return -1;
}

/* ---- the hook --------------------------------------------------------- */

/*
 * Called instead of PlayerCacheLoad(charno) by GameLoadAndCreateChars, with
 * the same argument, and must return what PlayerCacheLoad would: a chardef,
 * or 0 on failure. It runs on the game's main thread, at the moment the
 * game itself would load the character.
 */
int hook_cacheload(int charno)
{
    int eip = find_eip();
    const char *dir;
    void *cd;
    int i;

    /* no EIP in this match, or this is EIP itself: the normal load */
    if (eip < 0 || is_eip(charno))
        return PlayerCacheLoad(charno);

    dir = charinfo(eip) + CI_DIRNAME;
    if (!stub_chardef || !streq(stub_dir, dir)) {
        /* On failure PlayerDefLoad leaves its message ("Can't open 1.def")
         * in the game's error buffer; returning 0 makes the caller add
         * "Error loading p<n>" and leave, as for any broken character. */
        cd = PlayerDefLoad(dir, cfg.stub_def);
        if (!cd) return 0;
        *(int *)((char *)cd + CD_CACHE_INDEX) = -1;  /* not in the cache */
        stub_chardef = cd;
        for (i = 0; dir[i] && i < (int)sizeof stub_dir - 1; i++) stub_dir[i] = dir[i];
        stub_dir[i] = 0;
    }
    /* Every replaced character shares this one chardef, as two players
     * picking the same character share its cached chardef. */
    return (int)(long)stub_chardef;
}
