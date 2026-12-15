/*
 * mugendoom -- play DOOM II inside M.U.G.E.N beta 2002.04.14 for Linux.
 *
 * This is the launcher: an ordinary x86-64 Linux program. It runs the
 * user's own MUGEN executable with the payload (the DOOM engine and the
 * glue code, built from payload/ and embedded here as payload_bin[])
 * injected into it. Nothing on disk is modified; every change exists only
 * in the memory of the running game.
 *
 * Step by step:
 *
 *  1. Find the game, the IWAD and (for music) a patch set, and fill in the
 *     payload's configuration block (struct mugendoom_cfg).
 *  2. Sound: when the system has no /dev/dsp, start an audio player (pacat,
 *     pw-cat or aplay) reading raw PCM from a pipe; the game gets the pipe's
 *     write end as file descriptor AUDIO_FD (see payload/dsp_emu.c).
 *  3. Start the game under ptrace (PTRACE_TRACEME in the child). The
 *     shipped executable is packed with UPX 1.20: its stub unpacks the game
 *     to a temporary file and execs it, so the game image only appears at
 *     the second exec (the first with an already unpacked executable). At
 *     each exec stop the launcher checks a few bytes of the image (see
 *     fingerprints[]); the game must match, or it is stopped.
 *  4. Inject: run an mmap2 system call inside the stopped game to get
 *     read/write/execute memory at PAYLOAD_BASE, copy the payload there
 *     through /proc/<pid>/mem, and retarget call instructions:
 *
 *       0x0809c5ff  main(): call PlayCutscene(intro, "scene")
 *                   -> mugendoom_hook (payload/mugen_glue.c): runs DOOM
 *       10 calls to open/ioctl/write in Allegro's OSS sound driver
 *                   -> dsp_open/dsp_ioctl/dsp_write (payload/dsp_emu.c),
 *                   only when the sound device is emulated
 *
 *     Before any instruction of the game has run, so no game thread exists
 *     yet. Each call site is checked to hold exactly the expected call.
 *  5. Detach. The game runs normally (MUGEN reads mugen.cfg, opens its
 *     window, sets up keyboard, sound and MIDI) until its main() reaches
 *     the hooked call; then DOOM runs inside it.
 *  6. Wait for the game and return its exit status. The launcher is a
 *     "child subreaper": if the game dies abnormally, its LinuxThreads
 *     helper processes are handed to the launcher, which ends them.
 *
 * Usage: mugendoom [options] [--] [DOOM arguments]   (mugendoom -h)
 *
 * Part of mugendoom. Copyright (C) 2026 the mugendoom authors.
 * License: GNU GPL version 2 or (at your option) any later version; see COPYING.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <libgen.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>

#include "mugendoom_cfg.h"
#include "payload_bin.h"            /* payload_bin[], payload_bin_len (xxd -i) */

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
#ifndef MFD_EXEC
#define MFD_EXEC 0x0010u            /* Linux 6.3+: request an executable memfd */
#endif

/* ======================================================================
 * Addresses in the unpacked MUGEN 2002.04.14 executable
 * (sha256 d9444262b577c9ff52aa72c3f42bef771fe1fa1342716c44f38858d0b0c409d1)
 * ====================================================================== */

#define HOOK_SITE      0x0809c5ffu  /* main(): call PlayCutscene(intro, "scene") */
#define PLAYCUTSCENE   0x0809fd90u

/* Allegro 3.9.37's OSS digital driver: its calls to the C library's open,
 * ioctl and write (functions open_oss_device, oss_update, oss_init). */
#define GAME_OPEN      0x0814f250u  /* __open */
#define GAME_IOCTL     0x081e6430u  /* __ioctl */
#define GAME_WRITE     0x0814f5f0u  /* __write */
static const uint32_t dsp_open_sites[] = {
    0x08134a13,                     /* open_oss_device: open("/dev/dsp") */
};
static const uint32_t dsp_ioctl_sites[] = {
    0x08134883,                     /* oss_update: GETOSPACE */
    0x08134b37,                     /* open_oss_device: GETFMTS */
    0x08134b83,                     /* open_oss_device: SETFMT (query) */
    0x08134cb6,                     /* open_oss_device: SETFRAGMENT */
    0x08134d76,                     /* open_oss_device: SETFMT */
    0x08134d93,                     /* open_oss_device: STEREO */
    0x08134db0,                     /* open_oss_device: SPEED */
    0x08134fc2,                     /* oss_init: GETOSPACE */
};
static const uint32_t dsp_write_sites[] = {
    0x081348ab,                     /* oss_update: write(fragment) */
};
#define COUNT(a) (sizeof (a) / sizeof (a)[0])

/* The image is the game when all of these bytes match: the hooked call and
 * the first bytes of the engine functions the payload calls directly. The
 * call sites above are checked one by one when they are patched. */
struct fingerprint { uint32_t addr; size_t len; uint8_t bytes[16]; const char *what; };
static const struct fingerprint fingerprints[] = {
    { 0x0809c5f9, 11, { 0x68, 0x0b, 0x6f, 0x27, 0x08, 0x52, 0xe8, 0x8c, 0x37, 0x00, 0x00 },
      "main: push \"scene\"; push intro; call PlayCutscene" },
    { 0x0809fd90, 12, { 0x55, 0x31, 0xed, 0x57, 0x56, 0x53, 0x81, 0xec, 0x4c, 0x20, 0x00, 0x00 },
      "PlayCutscene" },
    { 0x0808da20, 15, { 0x57, 0x8b, 0x15, 0x74, 0x7a, 0x28, 0x08, 0x56, 0x53, 0x8b, 0x9a, 0x1c, 0xcc, 0x01, 0x00 },
      "DrawToScreen" },
    { 0x08058d90, 16, { 0x8b, 0x44, 0x24, 0x04, 0x8b, 0x4c, 0x24, 0x08, 0x8b, 0x10, 0x8b, 0x42, 0x04, 0x0f, 0xaf, 0xc1 },
      "SpriteArrayAccess" },
};

#define AUDIO_FD 200                /* the audio pipe's descriptor in the game */

/* ======================================================================
 * Messages
 * ====================================================================== */

static int verbose;

static void logmsg(const char *fmt, ...)
{
    va_list ap;
    if (!verbose) return;
    va_start(ap, fmt);
    fputs("[mugendoom] ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

static void errmsg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("mugendoom: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

/* ======================================================================
 * Injection
 * ====================================================================== */

/* Read/write the tracee's memory through /proc/<pid>/mem. */
static int mem_read(int fd, uint32_t addr, void *buf, size_t n)
{
    return pread(fd, buf, n, (off_t)addr) == (ssize_t)n ? 0 : -1;
}

static int mem_write(int fd, uint32_t addr, const void *buf, size_t n)
{
    return pwrite(fd, buf, n, (off_t)addr) == (ssize_t)n ? 0 : -1;
}

/* 1 when the process image is MUGEN 2002.04.14 (see fingerprints[]). */
static int image_matches(int fd)
{
    uint8_t buf[16];
    for (size_t i = 0; i < COUNT(fingerprints); i++) {
        const struct fingerprint *f = &fingerprints[i];
        if (mem_read(fd, f->addr, buf, f->len) || memcmp(buf, f->bytes, f->len))
            return 0;
    }
    return 1;
}

/* Runs mmap2(PAYLOAD_BASE, len, RWX, PRIVATE|ANONYMOUS|FIXED_NOREPLACE)
 * inside the stopped i386 tracee: saves its registers and the two bytes at
 * its instruction pointer, puts "int $0x80" there, sets the registers for
 * the system call, single-steps, and restores everything. */
static int inject_mmap(pid_t pid, int fd, uint32_t len)
{
    struct user_regs_struct saved, regs;
    uint8_t code[2], int80[2] = { 0xcd, 0x80 };
    int st;
    uint32_t ret;

    /* At the exec stop the tracee is still inside execve(): the first
     * single-step only completes the system call. Take it first, so that
     * the injected system call starts from a clean user-mode stop. */
    if (ptrace(PTRACE_SINGLESTEP, pid, 0, 0) == -1 || waitpid(pid, &st, 0) != pid ||
        !WIFSTOPPED(st) || WSTOPSIG(st) != SIGTRAP) {
        errmsg("settling step after exec failed");
        return -1;
    }
    if (ptrace(PTRACE_GETREGS, pid, 0, &saved) == -1) return -1;
    regs = saved;
    uint32_t ip = (uint32_t)saved.rip;
    if (mem_read(fd, ip, code, 2) || mem_write(fd, ip, int80, 2)) return -1;

    regs.orig_rax = (uint64_t)-1;   /* not in a system call: no restart */
    regs.rax = 192;                 /* __NR_mmap2 (i386) */
    regs.rbx = PAYLOAD_BASE;
    regs.rcx = len;
    regs.rdx = 7;                   /* PROT_READ | PROT_WRITE | PROT_EXEC */
    regs.rsi = 0x02 | 0x20 | MAP_FIXED_NOREPLACE;   /* PRIVATE | ANONYMOUS */
    regs.rdi = 0xffffffffu;         /* fd -1 */
    regs.rbp = 0;                   /* offset 0 */
    if (ptrace(PTRACE_SETREGS, pid, 0, &regs) == -1 ||
        ptrace(PTRACE_SINGLESTEP, pid, 0, 0) == -1 ||
        waitpid(pid, &st, 0) != pid || !WIFSTOPPED(st) ||
        ptrace(PTRACE_GETREGS, pid, 0, &regs) == -1)
        return -1;
    ret = (uint32_t)regs.rax;
    if ((uint32_t)regs.rip != ip + 2) {
        errmsg("injected mmap2 did not run (eip %#x, expected %#x)", (uint32_t)regs.rip, ip + 2);
        ret = 0;
    }
    if (mem_write(fd, ip, code, 2) || ptrace(PTRACE_SETREGS, pid, 0, &saved) == -1) return -1;
    if (ret != PAYLOAD_BASE) {
        errmsg("cannot map the payload at %#x (result %#x)", PAYLOAD_BASE, ret);
        return -1;
    }
    return 0;
}

/* Turns "call orig" at site into "call target". The site must hold exactly
 * that call (opcode e8 and a relative offset that reaches orig). */
static int patch_call(int fd, uint32_t site, uint32_t orig, uint32_t target, const char *what)
{
    uint8_t b[5], check[5];
    int32_t rel;
    if (mem_read(fd, site, b, 5)) return -1;
    memcpy(&rel, b + 1, 4);
    if (b[0] != 0xe8 || site + 5 + (uint32_t)rel != orig) {
        errmsg("%#x is not the expected call (%s)", site, what);
        return -1;
    }
    rel = (int32_t)(target - (site + 5));
    memcpy(b + 1, &rel, 4);
    if (mem_write(fd, site, b, 5) || mem_read(fd, site, check, 5) || memcmp(b, check, 5)) {
        errmsg("patching %#x (%s) failed", site, what);
        return -1;
    }
    logmsg("patched %#010x %s -> %#x", site, what, target);
    return 0;
}

static int patch_calls(int fd, const uint32_t *sites, size_t n, uint32_t orig,
                       uint32_t target, const char *what)
{
    for (size_t i = 0; i < n; i++)
        if (patch_call(fd, sites[i], orig, target, what))
            return -1;
    return 0;
}

/* Maps the payload into the stopped game, writes it with cfg filled in and
 * patches the call sites. */
static int install(pid_t pid, const struct mugendoom_cfg *cfg)
{
    char path[64];
    struct mugendoom_header hdr;
    int fd, rc = -1;
    const uint32_t end = PAYLOAD_BASE + (uint32_t)payload_bin_len;

    if (payload_bin_len < sizeof hdr) {
        errmsg("embedded payload is malformed");
        return -1;
    }
    memcpy(&hdr, payload_bin, sizeof hdr);
#define IN_IMAGE(a) ((a) >= PAYLOAD_BASE && (a) < end)
    if (memcmp(hdr.magic, MUGENDOOM_MAGIC, 4) || hdr.version != MUGENDOOM_VERSION ||
        !IN_IMAGE(hdr.cfg) || hdr.cfg + sizeof *cfg > end || !IN_IMAGE(hdr.hook_entry) ||
        !IN_IMAGE(hdr.dsp_open) || !IN_IMAGE(hdr.dsp_ioctl) || !IN_IMAGE(hdr.dsp_write) ||
        hdr.end < end) {
        errmsg("embedded payload is malformed");
        return -1;
    }
#undef IN_IMAGE

    snprintf(path, sizeof path, "/proc/%d/mem", (int)pid);
    if ((fd = open(path, O_RDWR)) == -1) { errmsg("open %s: %s", path, strerror(errno)); return -1; }

    uint32_t maplen = (hdr.end - PAYLOAD_BASE + 0xfff) & ~0xfffu;
    if (inject_mmap(pid, fd, maplen)) goto out;
    logmsg("payload mapped at %#x (%u bytes, %u in the image)", PAYLOAD_BASE, maplen,
           (unsigned)payload_bin_len);

    uint8_t *img = malloc(payload_bin_len);
    if (!img) goto out;
    memcpy(img, payload_bin, payload_bin_len);
    memcpy(img + (hdr.cfg - PAYLOAD_BASE), cfg, sizeof *cfg);
    int w = mem_write(fd, PAYLOAD_BASE, img, payload_bin_len);
    free(img);
    if (w) { errmsg("writing the payload failed"); goto out; }

    if (cfg->audio_fd >= 0 &&
        (patch_calls(fd, dsp_open_sites, COUNT(dsp_open_sites), GAME_OPEN, hdr.dsp_open,
                     "OSS driver: open -> dsp_open") ||
         patch_calls(fd, dsp_ioctl_sites, COUNT(dsp_ioctl_sites), GAME_IOCTL, hdr.dsp_ioctl,
                     "OSS driver: ioctl -> dsp_ioctl") ||
         patch_calls(fd, dsp_write_sites, COUNT(dsp_write_sites), GAME_WRITE, hdr.dsp_write,
                     "OSS driver: write -> dsp_write")))
        goto out;
    if (patch_call(fd, HOOK_SITE, PLAYCUTSCENE, hdr.hook_entry, "main: PlayCutscene -> mugendoom_hook"))
        goto out;
    rc = 0;
out:
    close(fd);
    return rc;
}

/* ======================================================================
 * Helpers
 * ====================================================================== */

static void usage(FILE *f, const char *argv0)
{
    fprintf(f,
        "usage: %s [options] [--] [DOOM arguments]\n"
        "Starts M.U.G.E.N beta 2002.04.14 for Linux and plays DOOM II inside it.\n\n"
        "  -g DIR    MUGEN game directory (default: the folder of this program,\n"
        "            else the current directory, whichever contains the game)\n"
        "  -b FILE   MUGEN executable in DIR (default: mugen)\n"
        "  -i FILE   IWAD (default: DOOM2.wad next to this program or in the game\n"
        "            directory)\n"
        "  -c DIR    where DOOM keeps .default.cfg, .doomgenericdoom.cfg and\n"
        "            .savegame/ (default: the IWAD's folder)\n"
        "  -m        after quitting DOOM, continue into MUGEN instead of exiting\n"
        "  -p FILE   patches.dat (General MIDI patch set) for MUGEN's DIGMID music\n"
        "            driver (default: patches.dat next to the IWAD, next to this\n"
        "            program, or in the game directory)\n"
        "  -A CMD    audio player: a shell command reading raw signed 16-bit\n"
        "            little-endian stereo 44100 Hz audio on its standard input\n"
        "            (default: pacat, else pw-cat, else aplay)\n"
        "  -G N      gain of the emulated sound device, 1..16 (default: 4)\n"
        "  -S        no sound emulation (MUGEN uses /dev/dsp if there is one)\n"
        "  -v        report what the launcher and the hook do\n"
        "  -h        this help\n\n"
        "DOOM arguments, for example: -warp 7 -skill 4, -file mymap.wad, -nomusic\n",
        argv0);
}

/* Directory of this program. */
static void self_dir(char *out, size_t n)
{
    char buf[PATH_MAX];
    ssize_t l = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (l <= 0) { snprintf(out, n, "."); return; }
    buf[l] = '\0';
    snprintf(out, n, "%s", dirname(buf));
}

/* Absolute, canonical form of an existing path. */
static int absolute(const char *in, char *out, size_t n, const char *what)
{
    char buf[PATH_MAX];
    if (!realpath(in, buf)) { errmsg("%s %s: %s", what, in, strerror(errno)); return -1; }
    if (strlen(buf) >= n) { errmsg("%s path too long", what); return -1; }
    strcpy(out, buf);
    return 0;
}

/* 1 when FILE (read in DIR) is readable. */
static int readable_in(const char *dir, const char *file)
{
    char t[PATH_MAX * 2];
    snprintf(t, sizeof t, "%s/%s", dir, file);
    return access(t, R_OK) == 0;
}

/* 1 when the file is a UPX-packed executable (the "UPX!" marker sits in
 * its first kilobytes). */
static int is_upx_packed(const char *path)
{
    char buf[4096];
    int fd = open(path, O_RDONLY);
    if (fd == -1) return 0;
    ssize_t n = read(fd, buf, sizeof buf);
    close(fd);
    return n > 0 && memmem(buf, (size_t)n, "UPX!", 4) != NULL;
}

/* Copies an executable into an anonymous in-memory file, for when it
 * cannot be executed in place (no execute permission, or a filesystem
 * mounted noexec). Returns the descriptor, or -1. */
static int memfd_copy(const char *path)
{
    int in = open(path, O_RDONLY);
    if (in == -1) { errmsg("open %s: %s", path, strerror(errno)); return -1; }
    int fd = memfd_create("mugen", MFD_EXEC);
    if (fd == -1 && errno == EINVAL)            /* kernel older than 6.3 */
        fd = memfd_create("mugen", 0);
    if (fd == -1) { errmsg("memfd_create: %s", strerror(errno)); close(in); return -1; }
    char buf[65536];
    ssize_t r;
    while ((r = read(in, buf, sizeof buf)) > 0) {
        if (write(fd, buf, (size_t)r) != r) {
            errmsg("copying %s: %s", path, strerror(errno));
            close(in);
            close(fd);
            return -1;
        }
    }
    close(in);
    return fd;
}

/* Starts the audio player on the read end of a new pipe. The write end
 * becomes AUDIO_FD: non-blocking (a slow player loses audio, the game never
 * waits) and inherited by the game. Returns the player's pid, or -1 when
 * running without sound. */
static pid_t start_player(const char *cmd, int *audio_fd)
{
    static const char *const defaults[] = {
        "pacat --playback --raw --format=s16le --rate=44100 --channels=2 "
            "--latency-msec=60 --client-name=MUGEN --stream-name=DOOM",
        "pw-cat --playback --format s16 --rate 44100 --channels 2 -",
        "aplay -q -t raw -f S16_LE -r 44100 -c 2",
    };
    const char *chosen = cmd;

    if (!chosen) {
        for (size_t i = 0; i < COUNT(defaults) && !chosen; i++) {
            char prog[32], test[64];
            sscanf(defaults[i], "%31s", prog);
            snprintf(test, sizeof test, "command -v %s >/dev/null 2>&1", prog);
            if (system(test) == 0) chosen = defaults[i];
        }
        if (!chosen) {
            errmsg("no audio player found (pacat, pw-cat, aplay): running without sound");
            return -1;
        }
    }
    int p[2];
    if (pipe(p) == -1) { errmsg("pipe: %s", strerror(errno)); return -1; }
    pid_t pid = fork();
    if (pid == -1) { errmsg("fork: %s", strerror(errno)); close(p[0]); close(p[1]); return -1; }
    if (pid == 0) {
        dup2(p[0], 0);
        close(p[0]);
        close(p[1]);
        setpgid(0, 0);              /* not hit by Ctrl-C: it ends when the game closes the pipe */
        execl("/bin/sh", "sh", "-c", chosen, (char *)NULL);
        _exit(127);
    }
    close(p[0]);
    if (dup2(p[1], AUDIO_FD) == -1) {
        errmsg("dup2: %s", strerror(errno));
        close(p[1]);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        return -1;
    }
    close(p[1]);
    fcntl(AUDIO_FD, F_SETFL, O_NONBLOCK);
    fcntl(AUDIO_FD, F_SETFD, 0);    /* not close-on-exec: the game inherits it */
    *audio_fd = AUDIO_FD;
    logmsg("audio: emulated /dev/dsp -> %s (pid %d)", chosen, (int)pid);
    return pid;
}

/* Kills and reaps every child process except `keep` (the audio player).
 * After the game has exited these can only be its orphaned LinuxThreads
 * helpers, handed to us because we are a child subreaper. */
static void reap_leftovers(pid_t keep)
{
    for (int round = 0; round < 20; round++) {
        int found = 0;
        DIR *d = opendir("/proc");
        struct dirent *e;
        if (!d) return;
        while ((e = readdir(d))) {
            char path[64], buf[512];
            pid_t p = (pid_t)atoi(e->d_name);
            if (p <= 0 || p == keep) continue;
            snprintf(path, sizeof path, "/proc/%d/stat", (int)p);
            FILE *f = fopen(path, "r");
            if (!f) continue;
            size_t n = fread(buf, 1, sizeof buf - 1, f);
            fclose(f);
            buf[n] = '\0';
            char *rp = strrchr(buf, ')');   /* "pid (comm) state ppid ..." */
            int ppid;
            char st;
            if (rp && sscanf(rp + 1, " %c %d", &st, &ppid) == 2 && ppid == getpid()) {
                found = 1;
                if (st != 'Z') {
                    logmsg("ending leftover game process %d", (int)p);
                    kill(p, SIGKILL);
                }
            }
        }
        closedir(d);
        while (waitpid(-1, NULL, WNOHANG) > 0) {}
        if (!found) return;
        usleep(50000);
    }
}

/* ======================================================================
 * main
 * ====================================================================== */

int main(int argc, char **argv)
{
    static struct mugendoom_cfg cfg;
    static char here[PATH_MAX], cwd[PATH_MAX], gamebuf[PATH_MAX], iwadbuf[PATH_MAX * 2];
    static char patchbuf[PATH_MAX * 2], binpath[PATH_MAX];
    const char *gamedir = NULL, *binary = "mugen", *iwad = NULL, *datadir = NULL;
    const char *patches = NULL, *player = NULL;
    int nosound = 0, opt;
    char *end;

    self_dir(here, sizeof here);
    if (!getcwd(cwd, sizeof cwd)) cwd[0] = '\0';
    cfg.audio_fd = -1;
    cfg.audio_gain = 4;

    /* --- options --- */
    while ((opt = getopt(argc, argv, "+g:b:i:c:p:A:G:mSvh")) != -1) {
        switch (opt) {
        case 'g': gamedir = optarg; break;
        case 'b': binary = optarg; break;
        case 'i': iwad = optarg; break;
        case 'c': datadir = optarg; break;
        case 'm': cfg.return_to_mugen = 1; break;
        case 'p': patches = optarg; break;
        case 'A': player = optarg; break;
        case 'S': nosound = 1; break;
        case 'G':
            cfg.audio_gain = (int)strtol(optarg, &end, 10);
            if (*end || cfg.audio_gain < 1 || cfg.audio_gain > 16) {
                errmsg("-G must be a number from 1 to 16");
                return 2;
            }
            break;
        case 'v': verbose = 1; cfg.verbose = 1; break;
        case 'h': usage(stdout, argv[0]); return 0;
        default:  usage(stderr, argv[0]); return 2;
        }
    }
    if (strchr(binary, '/')) {
        errmsg("-b takes a file name in the game directory; use -g for the directory");
        return 2;
    }

    /* --- the game --- */
    if (!gamedir) {
        if (readable_in(here, binary)) gamedir = here;
        else if (cwd[0] && readable_in(cwd, binary)) gamedir = cwd;
        else {
            errmsg("cannot find the game (%s) next to this program or in the current "
                   "directory; use -g DIR", binary);
            return 1;
        }
    }
    if (absolute(gamedir, gamebuf, sizeof gamebuf, "game directory")) return 1;
    gamedir = gamebuf;
    if (!readable_in(gamedir, binary)) {
        errmsg("%s/%s: %s", gamedir, binary, strerror(errno));
        return 1;
    }

    /* --- the IWAD --- */
    if (!iwad) {
        static const char *const names[] = { "DOOM2.wad", "doom2.wad", "DOOM2.WAD" };
        const char *dirs[] = { here, gamedir };
        for (size_t d = 0; d < COUNT(dirs) && !iwad; d++)
            for (size_t n = 0; n < COUNT(names) && !iwad; n++)
                if (readable_in(dirs[d], names[n])) {
                    snprintf(iwadbuf, sizeof iwadbuf, "%s/%s", dirs[d], names[n]);
                    iwad = iwadbuf;
                }
        if (!iwad) {
            errmsg("cannot find DOOM2.wad next to this program or in the game directory; "
                   "use -i FILE");
            return 1;
        }
    }
    if (absolute(iwad, cfg.iwad, sizeof cfg.iwad, "IWAD")) return 1;

    /* --- DOOM's settings directory --- */
    if (datadir) {
        if (absolute(datadir, cfg.datadir, sizeof cfg.datadir, "data directory")) return 1;
    } else {
        char tmp[MUGENDOOM_PATHLEN];
        snprintf(tmp, sizeof tmp, "%s", cfg.iwad);
        snprintf(cfg.datadir, sizeof cfg.datadir, "%s", dirname(tmp));
    }

    /* --- extra DOOM arguments, packed one after the other --- */
    size_t used = 0;
    for (int i = optind; i < argc; i++) {
        size_t len = strlen(argv[i]) + 1;
        if (used + len > sizeof cfg.args || cfg.nargs >= MUGENDOOM_MAXARGS) {
            errmsg("too many DOOM arguments");
            return 2;
        }
        memcpy(cfg.args + used, argv[i], len);
        used += len;
        cfg.nargs++;
    }
    logmsg("game %s/%s, IWAD %s, DOOM data %s, %d DOOM argument(s)",
           gamedir, binary, cfg.iwad, cfg.datadir, cfg.nargs);

    /* --- music: Allegro's DIGMID driver looks for patches.dat in the
     *     directory named by the ALLEGRO environment variable --- */
    if (!patches) {
        char tmp[MUGENDOOM_PATHLEN];
        snprintf(tmp, sizeof tmp, "%s", cfg.iwad);
        const char *dirs[] = { dirname(tmp), here, gamedir };
        for (size_t d = 0; d < COUNT(dirs) && !patches; d++)
            if (readable_in(dirs[d], "patches.dat")) {
                snprintf(patchbuf, sizeof patchbuf, "%s/patches.dat", dirs[d]);
                patches = patchbuf;
            }
    }
    if (patches) {
        char abs[PATH_MAX], tmp[PATH_MAX];
        if (absolute(patches, abs, sizeof abs, "patch set")) return 1;
        snprintf(tmp, sizeof tmp, "%s", abs);
        if (strcmp(basename(tmp), "patches.dat") != 0) {
            errmsg("the patch set must be named patches.dat (Allegro looks it up by name)");
            return 1;
        }
        snprintf(tmp, sizeof tmp, "%s", abs);
        setenv("ALLEGRO", dirname(tmp), 1);
        logmsg("DIGMID patch set %s", abs);
    } else {
        logmsg("no patches.dat found: DOOM will have no music");
    }

    /* --- the executable: run in place, or from an in-memory copy when the
     *     file has no execute permission or sits on a noexec filesystem --- */
    if (chdir(gamedir) == -1) {
        errmsg("cannot enter the game directory %s: %s", gamedir, strerror(errno));
        return 1;
    }
    snprintf(binpath, sizeof binpath, "./%s", binary);
    struct statvfs vfs;
    int memfd = -1;
    if (access(binpath, X_OK) == -1 ||
        (statvfs(binpath, &vfs) == 0 && (vfs.f_flag & ST_NOEXEC))) {
        if ((memfd = memfd_copy(binpath)) == -1) return 1;
        logmsg("%s cannot be executed in place: running an in-memory copy", binpath);
    }
    /* The game image appears at the 2nd exec of a UPX-packed executable
     * (the 1st is the UPX stub), at the 1st of an unpacked one. */
    int game_exec = is_upx_packed(binpath) ? 2 : 1;

    /* The game uses LinuxThreads: its threads are separate processes. If
     * the game dies abnormally they are orphaned; as a subreaper we get
     * them back and end them (reap_leftovers). */
    prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0);

    /* --- sound --- */
    pid_t player_pid = -1;
    if (!nosound && access("/dev/dsp", W_OK) != 0)
        player_pid = start_player(player, &cfg.audio_fd);

    /* --- start the game under ptrace --- */
    char *gargv[] = { binpath, NULL };
    pid_t pid = fork();
    if (pid == -1) { errmsg("fork: %s", strerror(errno)); return 1; }
    if (pid == 0) {
        /* With the emulated sound device, a write to the pipe after the
         * player has exited must fail with EPIPE (dsp_write handles it)
         * instead of killing the game. SIG_IGN survives exec. */
        if (cfg.audio_fd >= 0) signal(SIGPIPE, SIG_IGN);
        if (ptrace(PTRACE_TRACEME, 0, 0, 0) == -1) {
            fprintf(stderr, "mugendoom: ptrace is not permitted here (%s).\n"
                    "mugendoom: Either mugendoom is itself being traced (a debugger), or the\n"
                    "mugendoom: kernel forbids it: kernel.yama.ptrace_scope values 2 and 3\n"
                    "mugendoom: block it for normal users (0 and 1 allow it).\n",
                    strerror(errno));
            _exit(126);
        }
        raise(SIGSTOP);             /* let the parent set its ptrace options */
        if (memfd != -1) {
            extern char **environ;
            fexecve(memfd, gargv, environ);
        } else {
            execv(binpath, gargv);
        }
        fprintf(stderr, "mugendoom: cannot run %s: %s\n", binpath, strerror(errno));
        if (errno == ENOEXEC || errno == EINVAL)
            fprintf(stderr, "mugendoom: (it is a 32-bit program: the kernel needs IA32 emulation)\n");
        _exit(127);
    }
    if (memfd != -1) close(memfd);
    if (cfg.audio_fd >= 0) close(cfg.audio_fd);     /* the game holds the pipe now */

    int st, execs = 0;
    if (waitpid(pid, &st, 0) != pid) { errmsg("waitpid: %s", strerror(errno)); return 1; }
    if (!WIFSTOPPED(st))            /* the child failed before exec (message above) */
        return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
    ptrace(PTRACE_SETOPTIONS, pid, 0, PTRACE_O_TRACEEXEC | PTRACE_O_EXITKILL);
    ptrace(PTRACE_CONT, pid, 0, 0);

    /* --- follow the execs until the game image appears --- */
    for (;;) {
        if (waitpid(pid, &st, 0) != pid) { errmsg("waitpid: %s", strerror(errno)); return 1; }
        if (WIFEXITED(st) || WIFSIGNALED(st)) {
            errmsg("the game ended before the hook could be installed");
            return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
        }
        if (!WIFSTOPPED(st)) continue;
        int sig = WSTOPSIG(st);
        if (sig == SIGTRAP && (st >> 16) == PTRACE_EVENT_EXEC) {
            char path[64];
            int fd;
            execs++;
            snprintf(path, sizeof path, "/proc/%d/mem", (int)pid);
            if ((fd = open(path, O_RDONLY)) == -1) {
                errmsg("open %s: %s", path, strerror(errno));
                kill(pid, SIGKILL);
                return 1;
            }
            int match = image_matches(fd);
            close(fd);
            logmsg("exec #%d: %s", execs, match ? "MUGEN 2002.04.14 game image" : "UPX stub");
            if (match) {
                if (install(pid, &cfg)) {
                    errmsg("installing the hook failed; stopping the game");
                    kill(pid, SIGKILL);
                    return 1;
                }
                ptrace(PTRACE_DETACH, pid, 0, 0);
                logmsg("hook installed, game running (pid %d)", (int)pid);
                break;
            }
            if (execs >= game_exec) {
                errmsg("%s is not M.U.G.E.N beta 2002.04.14 for Linux; stopping it", binary);
                kill(pid, SIGKILL);
                return 1;
            }
            sig = 0;
        } else if (sig == SIGTRAP || sig == SIGSTOP) {
            sig = 0;                /* ours, not the game's */
        }
        ptrace(PTRACE_CONT, pid, 0, sig);
    }

    /* --- wait for the game --- */
    signal(SIGINT, SIG_IGN);        /* Ctrl-C reaches the game (same process group) */
    while (waitpid(pid, &st, 0) == -1 && errno == EINTR) {}
    usleep(100000);                 /* on a normal exit the threads end by themselves */
    reap_leftovers(player_pid);
    if (player_pid > 0) {
        /* the player ends when it reads end-of-file, now that nothing holds
         * the pipe any more; do not wait for it long */
        for (int i = 0; i < 20 && waitpid(player_pid, NULL, WNOHANG) == 0; i++) usleep(50000);
        if (waitpid(player_pid, NULL, WNOHANG) == 0) { kill(player_pid, SIGTERM); waitpid(player_pid, NULL, 0); }
    }
    if (WIFSIGNALED(st)) {
        logmsg("game killed by signal %d", WTERMSIG(st));
        return 128 + WTERMSIG(st);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}
