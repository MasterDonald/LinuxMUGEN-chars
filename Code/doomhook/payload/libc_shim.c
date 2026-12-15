/*
 * libc_shim.c -- C library pieces the payload cannot take from the game.
 *
 * The payload has no C library of its own: the DOOM engine's calls to
 * malloc, fopen, printf, strcmp and so on resolve to the GNU C library 2.2.4
 * that is statically linked into the MUGEN executable (see payload.ld).
 * The payload is compiled with today's glibc headers, though, and a few of
 * the symbols those headers refer to do not exist in a 2002 C library, or
 * the game was linked without them (a static link only keeps what the game
 * itself used). This file supplies exactly those:
 *
 *   __ctype_b_loc, __ctype_toupper_loc, __ctype_tolower_loc
 *       isspace(), toupper() and friends in current headers call these
 *       accessors (glibc 2.3+). glibc 2.2.4 exports the same tables as plain
 *       pointers; the accessors return their addresses.
 *   __isoc99_sscanf, __isoc99_fscanf
 *       the names current headers give sscanf/fscanf; forwarded to the
 *       game's vsscanf/vfscanf.
 *   fputc, putchar, puts, printf
 *       the first three are missing from the game; printf is replaced so
 *       that DOOM's console output is flushed at once (see below).
 *   rename
 *       missing from the game (it never renames files); a direct system call.
 *   system
 *       disabled: nothing inside the game should start a shell.
 *   mugendoom_monotonic_us
 *       a monotonic clock for the payload's timing (glibc 2.2.4 has no
 *       clock_gettime); a direct system call.
 *
 * Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
 * License: GNU GPL version 2 or (at your option) any later version; see COPYING.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>

/* ---- ctype tables -------------------------------------------------------- */

/* In glibc 2.2.4 these point at element 0 of tables that are valid from
 * index -128 to 255, which is exactly what the *_loc() accessors of later
 * versions return a pointer to. */
extern const unsigned short *__ctype_b;
extern const int *__ctype_toupper;
extern const int *__ctype_tolower;

const unsigned short **__ctype_b_loc(void) { return &__ctype_b; }
const int **__ctype_toupper_loc(void) { return &__ctype_toupper; }
const int **__ctype_tolower_loc(void) { return &__ctype_tolower; }

/* ---- scanf ---------------------------------------------------------------- */

/* The game's v*scanf under names that the redirecting headers leave alone. */
int game_vsscanf(const char *s, const char *fmt, va_list ap) __asm__("vsscanf");
int game_vfscanf(FILE *f, const char *fmt, va_list ap) __asm__("vfscanf");

/* sscanf(): DOOM parses numbers in its command line and lump names. */
int __isoc99_sscanf(const char *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = game_vsscanf(s, fmt, ap);
    va_end(ap);
    return r;
}

/* fscanf(): DOOM reads its configuration files with it. */
int __isoc99_fscanf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = game_vfscanf(f, fmt, ap);
    va_end(ap);
    return r;
}

/* ---- console output -------------------------------------------------------- */

/* The game's stdout is fully buffered when it is not a terminal (a log
 * file, a pipe), while DOOM prints its error messages to unbuffered stderr.
 * Flushing after every console write keeps both in the right order. The
 * compiler turns some printf() calls into puts()/putchar(), so all three
 * are covered. */

int fputc(int c, FILE *f)
{
    return putc(c, f);
}

int putchar(int c)
{
    int r = putc(c, stdout);
    fflush(stdout);
    return r;
}

int puts(const char *s)
{
    int r = (fputs(s, stdout) == EOF || putc('\n', stdout) == EOF) ? EOF : 1;
    fflush(stdout);
    return r;
}

int printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(stdout, fmt, ap);
    va_end(ap);
    fflush(stdout);
    return r;
}

/* ---- direct system calls ------------------------------------------------------ */

/* i386 Linux system call with two arguments: returns the result, or
 * -errno on failure. */
static int syscall2(int nr, long a, long b)
{
    int r;
    __asm__ __volatile__("int $0x80" : "=a"(r) : "0"(nr), "b"(a), "c"(b) : "memory");
    return r;
}

/* rename(2): used when DOOM saves a game (it writes a temporary file and
 * renames it over the savegame). */
int rename(const char *from, const char *to)
{
    int r = syscall2(38 /* __NR_rename */, (long)from, (long)to);
    if (r < 0) {
        errno = -r;
        return -1;
    }
    return 0;
}

/* Monotonic clock. clock_gettime(CLOCK_MONOTONIC) with the 32-bit timespec
 * of the i386 system call; the seconds since boot fit in 32 bits. */
long long mugendoom_monotonic_us(void)
{
    struct { long tv_sec; long tv_nsec; } ts;
    if (syscall2(265 /* __NR_clock_gettime */, 1 /* CLOCK_MONOTONIC */, (long)&ts) < 0)
        return 0;
    return (long long)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

/* ---- disabled -------------------------------------------------------------------- */

/* doomgeneric only calls system() to show error boxes with zenity, which
 * the hook already turns off (-nogui). Nothing inside the game should start
 * a shell, so this always fails. */
int system(const char *cmd)
{
    (void)cmd;
    return -1;
}
