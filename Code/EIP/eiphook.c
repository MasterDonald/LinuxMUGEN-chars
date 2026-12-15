/*
 * eiphook -- run M.U.G.E.N beta 2002.04.14 for Linux with the EIP hook.
 *
 * This is the launcher: an ordinary x86-64 Linux program. It runs the
 * user's own MUGEN executable with a small payload (payload_stubs.S and
 * payload.c, built as i386 code and embedded here as payload_bin[])
 * injected into it. No file is modified; every change exists only in the
 * memory of the running game.
 *
 * What the hook does:
 *
 *   - When EIP (by default the character in chars/EIP/ with EIP.def) is in
 *     a match, on either side, every other character of the match is
 *     loaded from EIP's folder as the stand-in .def (1.def).
 *   - A character whose [Data] life is 0 can play: life 0 is not a KO when
 *     lifemax is 0 too, and the two places where the engine divides by
 *     lifemax no longer crash.
 *
 * Step by step:
 *
 *  1. Start the game under ptrace (PTRACE_TRACEME in the child). The
 *     shipped executable is packed with UPX 1.20: its stub unpacks the game
 *     to a temporary file and execs it, so the game image only appears at
 *     the second exec (the first with an already unpacked executable). At
 *     that exec the launcher checks the bytes at every patch site; any
 *     other program or version is stopped, nothing is patched.
 *  2. Inject: run an mmap2 system call inside the stopped game to get
 *     read/write/execute memory at PAYLOAD_BASE, copy the payload there
 *     through /proc/<pid>/mem with the configuration filled in, and patch
 *     four sites (sites[] below):
 *
 *       0x080b06a4  GameLoadAndCreateChars: call PlayerCacheLoad
 *                   -> call hook_cacheload (payload.c)
 *       0x080b2580  PlayerUpdate, KO check -> jmp ko_check_stub
 *       0x08092303  GameRoundUpdate, idivl lifemax -> call roundupdate_div_stub
 *       0x080964a2  GameLifeBarDraw, load lifemax -> call lifebar_lifemax_stub
 *
 *     This happens before any instruction of the game has run, so no game
 *     thread exists yet and none can be executing the patched code.
 *  3. Detach. The game then runs untraced, at full speed.
 *  4. Wait for the game and return its exit status. Stop signals sent to
 *     the launcher are passed on to the game, which is killed if it has not
 *     ended 5 seconds later. The launcher is a
 *     "child subreaper": if the game dies abnormally, its LinuxThreads
 *     helper processes are handed to the launcher, which ends them.
 *
 * Usage: eiphook [options] [--] [MUGEN arguments]   (eiphook -h)
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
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
#include <sys/statvfs.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "eiphook_cfg.h"
#include "payload_bin.h"            /* payload_bin[], payload_bin_len (xxd -i) */

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
#ifndef MFD_EXEC
#define MFD_EXEC 0x0010u            /* Linux 6.3+: request an executable memfd */
#endif

/* ======================================================================
 * Patch sites
 * ====================================================================== */

/* One place in the game's code that the hook changes. `orig` is the exact
 * code expected there; it doubles as the fingerprint of the game version.
 * The patch is a 5-byte call or jmp to the payload, followed by nops up to
 * `len` (the length of the instructions it replaces). */
struct site {
    const char   *name;
    uint32_t      addr;
    const uint8_t orig[14];
    size_t        len;
    uint8_t       opcode;           /* 0xe8 call rel32 / 0xe9 jmp rel32 */
    size_t        hdr_field;        /* where the target is in struct eiphook_header */
};

static const struct site sites[] = {
    /* call PlayerCacheLoad (0x080ac660) */
    { "GameLoadAndCreateChars: call PlayerCacheLoad", 0x080b06a4,
      { 0xe8, 0xb7, 0xbf, 0xff, 0xff }, 5, 0xe8,
      offsetof(struct eiphook_header, hook_cacheload) },
    /* mov 0x160(%ebx),%ecx; test %ecx,%ecx; jg 0x080b26ba */
    { "PlayerUpdate: KO check (life < 1)", 0x080b2580,
      { 0x8b, 0x8b, 0x60, 0x01, 0x00, 0x00, 0x85, 0xc9, 0x0f, 0x8f, 0x2c, 0x01, 0x00, 0x00 }, 14, 0xe9,
      offsetof(struct eiphook_header, ko_check_stub) },
    /* idivl 0x164(%esi) */
    { "GameRoundUpdate: idivl lifemax", 0x08092303,
      { 0xf7, 0xbe, 0x64, 0x01, 0x00, 0x00 }, 6, 0xe8,
      offsetof(struct eiphook_header, roundupdate_div_stub) },
    /* mov 0x164(%eax),%eax */
    { "GameLifeBarDraw: load lifemax divisor", 0x080964a2,
      { 0x8b, 0x80, 0x64, 0x01, 0x00, 0x00 }, 6, 0xe8,
      offsetof(struct eiphook_header, lifebar_lifemax_stub) },
};
#define NSITES (sizeof sites / sizeof sites[0])

/* ======================================================================
 * Messages
 * ====================================================================== */

static int verbose;                 /* -v */

/* Progress report, only with -v. */
static void logmsg(const char *fmt, ...)
{
    va_list ap;
    if (!verbose) return;
    va_start(ap, fmt);
    fputs("[eiphook] ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

/* Error or warning, always shown. */
static void errmsg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("eiphook: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

/* ======================================================================
 * Injection
 * ====================================================================== */

/* Reads or writes the game's memory through /proc/<pid>/mem (fd). This
 * works on read-only code pages too. Return 0 on success. */
static int mem_read(int fd, uint32_t addr, void *buf, size_t n)
{
    return pread(fd, buf, n, (off_t)addr) == (ssize_t)n ? 0 : -1;
}

static int mem_write(int fd, uint32_t addr, const void *buf, size_t n)
{
    return pwrite(fd, buf, n, (off_t)addr) == (ssize_t)n ? 0 : -1;
}

/* 1 when every patch site holds the expected original code, i.e. the
 * process is running the game image of MUGEN 2002.04.14; 0 otherwise. */
static int image_matches(int fd)
{
    uint8_t buf[16];
    for (size_t i = 0; i < NSITES; i++)
        if (mem_read(fd, sites[i].addr, buf, sites[i].len) || memcmp(buf, sites[i].orig, sites[i].len))
            return 0;
    return 1;
}

/* Single-steps the stopped tracee once. A signal that arrives for the
 * game meanwhile shows up as a stop of its own before the step is taken.
 * It is held back, not delivered (the game must not run its handlers
 * while it is being patched), and kept in *deferred: main() delivers it
 * when it detaches. Returns 0 once the step is done, -1 on failure. */
static int step(pid_t pid, int *deferred)
{
    for (int tries = 0; tries < 64; tries++) {
        int st;
        siginfo_t si;
        if (ptrace(PTRACE_SINGLESTEP, pid, 0, 0) == -1 || waitpid(pid, &st, 0) != pid ||
            !WIFSTOPPED(st))
            return -1;
        if (WSTOPSIG(st) == SIGTRAP) return 0;
        /* GETSIGINFO fails for a group-stop (Ctrl-Z already delivered):
         * nothing to keep, stepping again resumes the tracee */
        if (ptrace(PTRACE_GETSIGINFO, pid, 0, &si) == 0) {
            logmsg("signal %d during the injection: delivered after it", WSTOPSIG(st));
            *deferred = WSTOPSIG(st);
        }
    }
    return -1;
}

/* Runs mmap2(PAYLOAD_BASE, len, RWX, PRIVATE|ANONYMOUS|FIXED_NOREPLACE)
 * inside the stopped i386 tracee: puts "int $0x80" at its instruction
 * pointer, loads the registers, single-steps once, then restores the code
 * and the registers. The game itself never sees it happen. */
static int inject_mmap(pid_t pid, int fd, uint32_t len, int *deferred)
{
    struct user_regs_struct saved, regs;
    uint8_t code[2], int80[2] = { 0xcd, 0x80 };
    uint32_t ret;

    /* At the exec-event stop the tracee is still inside execve: the first
     * single-step only reports the syscall exit (nothing runs, eax gets the
     * execve result). Take that step first so the injected syscall below
     * starts from a clean user-mode stop. If this kernel does run an
     * instruction here, it is _start's own and the injection follows it. */
    if (step(pid, deferred)) {
        errmsg("settling step after exec failed");
        return -1;
    }
    if (ptrace(PTRACE_GETREGS, pid, 0, &saved) == -1) return -1;
    regs = saved;
    uint32_t ip = (uint32_t)saved.rip;
    if (mem_read(fd, ip, code, 2) || mem_write(fd, ip, int80, 2)) return -1;

    regs.orig_rax = (uint64_t)-1;   /* not inside a syscall: no restart handling */
    regs.rax = 192;                 /* __NR_mmap2 (i386) */
    regs.rbx = PAYLOAD_BASE;
    regs.rcx = len;
    regs.rdx = PROT_READ | PROT_WRITE | PROT_EXEC;
    regs.rsi = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
    regs.rdi = 0xffffffffu;         /* fd -1 */
    regs.rbp = 0;                   /* offset in pages */
    if (ptrace(PTRACE_SETREGS, pid, 0, &regs) == -1 || step(pid, deferred) ||
        ptrace(PTRACE_GETREGS, pid, 0, &regs) == -1)
        return -1;
    ret = (uint32_t)regs.rax;
    if ((uint32_t)regs.rip != ip + 2) {
        errmsg("injected mmap2 did not run (eip %#x, expected %#x)", (uint32_t)regs.rip, ip + 2);
        ret = 0;
    }

    if (mem_write(fd, ip, code, 2) || ptrace(PTRACE_SETREGS, pid, 0, &saved) == -1) return -1;
    if (ret != PAYLOAD_BASE) {
        errmsg("mmap of the payload at %#x failed (result %#x)", PAYLOAD_BASE, ret);
        return -1;
    }
    return 0;
}

/* Maps and writes the payload, with cfg in place of its default settings,
 * into the stopped game and patches every site. A signal for the game that
 * arrives meanwhile is stored in *deferred (see step()). Returns 0 on
 * success. On failure the caller kills the game: it may be half-patched. */
static int install(pid_t pid, const struct eiphook_cfg *cfg, int *deferred)
{
    char path[64];
    struct eiphook_header hdr;
    int fd, rc = -1;
    const uint32_t img_end = PAYLOAD_BASE + (uint32_t)payload_bin_len;

    /* the embedded payload must be the one built with this launcher */
#define IN_IMAGE(a, n) ((a) >= PAYLOAD_BASE && (a) <= img_end && (n) <= img_end - (a))
    if (payload_bin_len < sizeof hdr) { errmsg("embedded payload is malformed"); return -1; }
    memcpy(&hdr, payload_bin, sizeof hdr);
    if (memcmp(hdr.magic, EIPHOOK_MAGIC, 4) || hdr.version != EIPHOOK_VERSION ||
        !IN_IMAGE(hdr.hook_cacheload, 1) || !IN_IMAGE(hdr.ko_check_stub, 1) ||
        !IN_IMAGE(hdr.roundupdate_div_stub, 1) || !IN_IMAGE(hdr.lifebar_lifemax_stub, 1) ||
        !IN_IMAGE(hdr.cfg, sizeof *cfg) || hdr.end < img_end || hdr.end - PAYLOAD_BASE > 0x100000) {
        errmsg("embedded payload is malformed");
        return -1;
    }
#undef IN_IMAGE

    snprintf(path, sizeof path, "/proc/%d/mem", (int)pid);
    if ((fd = open(path, O_RDWR)) == -1) { errmsg("open %s: %s", path, strerror(errno)); return -1; }

    uint32_t maplen = (hdr.end - PAYLOAD_BASE + 0xfff) & ~0xfffu;
    if (inject_mmap(pid, fd, maplen, deferred)) goto out;
    logmsg("payload mapped at %#x (%u bytes)", PAYLOAD_BASE, maplen);

    /* the payload image with the configuration filled in; the rest of the
     * mapping (.bss) is already zero */
    uint8_t *img = malloc(payload_bin_len);
    if (!img) { errmsg("out of memory"); goto out; }
    memcpy(img, payload_bin, payload_bin_len);
    memcpy(img + (hdr.cfg - PAYLOAD_BASE), cfg, sizeof *cfg);
    int w = mem_write(fd, PAYLOAD_BASE, img, payload_bin_len);
    free(img);
    if (w) { errmsg("writing the payload failed"); goto out; }

    for (size_t i = 0; i < NSITES; i++) {
        const struct site *s = &sites[i];
        uint8_t patch[16], check[16];
        uint32_t target;
        memcpy(&target, (const uint8_t *)&hdr + s->hdr_field, 4);
        int32_t rel = (int32_t)(target - (s->addr + 5));   /* relative to the next instruction */
        memset(patch, 0x90, s->len);                        /* nop the rest of the old instructions */
        patch[0] = s->opcode;
        memcpy(patch + 1, &rel, 4);
        if (mem_write(fd, s->addr, patch, s->len) || mem_read(fd, s->addr, check, s->len) ||
            memcmp(patch, check, s->len)) {
            errmsg("patching %#x (%s) failed", s->addr, s->name);
            goto out;
        }
        logmsg("patched %#010x %-46s -> %#x", s->addr, s->name, target);
    }
    rc = 0;
out:
    close(fd);
    return rc;
}

/* ======================================================================
 * Helpers for main
 * ====================================================================== */

static void usage(FILE *f, const char *argv0)
{
    fprintf(f,
        "usage: %s [options] [--] [MUGEN arguments]\n"
        "Starts M.U.G.E.N beta 2002.04.14 for Linux with the EIP hook: when EIP\n"
        "is in a match, every other character is loaded from EIP's folder as the\n"
        "stand-in .def, and a character with [Data] life = 0 can play (no KO at\n"
        "life 0, no crash).\n\n"
        "  -g DIR    game directory (default: the current directory)\n"
        "  -b FILE   MUGEN executable, relative to DIR (default: mugen)\n"
        "  -e NAME   EIP's folder under chars/ (default: EIP)\n"
        "  -d FILE   EIP's .def file (default: EIP.def)\n"
        "  -s FILE   stand-in .def in EIP's folder (default: 1.def)\n"
        "  -v        report what the hook does\n"
        "  -h        show this help\n\n"
        "Everything after the options (or after --) is passed to MUGEN.\n"
        "example: %s -g \"LINUX MUGEN 14.04.2002\" -- kfm EIP -s kfm\n",
        argv0, argv0);
}

/* Copies an option value into a cfg name field. A folder or .def name
 * (slash = 0) must be a bare name: the hook compares it with the last
 * component of a path, so a name with a slash could never match. */
static int setname(char *dst, const char *src, const char *what, int slash)
{
    if (!*src || strlen(src) >= EIPHOOK_NAMELEN) {
        errmsg("%s must be 1 to %d characters long", what, EIPHOOK_NAMELEN - 1);
        return -1;
    }
    if (!slash && strpbrk(src, "/\\")) {
        errmsg("%s must be a name, not a path: %s", what, src);
        return -1;
    }
    strcpy(dst, src);
    return 0;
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
    if (r == -1) { errmsg("reading %s: %s", path, strerror(errno)); close(fd); return -1; }
    return fd;
}

/* Kills and reaps every remaining child process. After the game has
 * exited these can only be its orphaned LinuxThreads helpers, handed to us
 * because we are a child subreaper. */
static void reap_leftovers(void)
{
    for (int round = 0; round < 20; round++) {
        int found = 0;
        DIR *d = opendir("/proc");
        struct dirent *e;
        if (!d) return;
        while ((e = readdir(d))) {
            char path[64], buf[512];
            pid_t p = (pid_t)atoi(e->d_name);
            if (p <= 0) continue;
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

/* 1 when signal sig is already on its way to process pid: pending, or
 * blocked because its handler is running. That is the case when the
 * signal was sent to the whole process group (e.g. by a session manager or
 * `kill -TERM -<pgid>`), which includes the game. It must not be sent
 * twice: the game's Allegro library catches SIGTERM to shut down, and a
 * second SIGTERM during that shutdown makes it crash (SIGSEGV). */
static int signal_on_its_way(pid_t pid, int sig)
{
    char path[64], line[256];
    snprintf(path, sizeof path, "/proc/%d/status", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return 1;                           /* already gone */
    int found = 0;
    while (!found && fgets(line, sizeof line, f)) {
        if (strncmp(line, "SigPnd:", 7) && strncmp(line, "ShdPnd:", 7) && strncmp(line, "SigBlk:", 7))
            continue;
        unsigned long long mask = strtoull(line + 7, NULL, 16);
        found = (mask >> (sig - 1)) & 1;
    }
    fclose(f);
    return found;
}

/* ======================================================================
 * main
 * ====================================================================== */

int main(int argc, char **argv)
{
    struct eiphook_cfg cfg = { "EIP", "EIP.def", "1.def" };
    static char binpath[PATH_MAX];
    const char *gamedir = NULL, *binary = "mugen";
    int opt;

    while ((opt = getopt(argc, argv, "+g:b:e:d:s:vh")) != -1) {
        switch (opt) {
        case 'g': gamedir = optarg; break;
        case 'b': binary = optarg; break;
        case 'e': if (setname(cfg.eip_folder, optarg, "-e", 0)) return 2; break;
        case 'd': if (setname(cfg.eip_def, optarg, "-d", 0)) return 2; break;
        case 's': if (setname(cfg.stub_def, optarg, "-s", 1)) return 2; break;
        case 'v': verbose = 1; break;
        case 'h': usage(stdout, argv[0]); return 0;
        default:  usage(stderr, argv[0]); return 2;
        }
    }

    /* MUGEN finds its data relative to the current directory */
    if (gamedir && chdir(gamedir) == -1) {
        errmsg("cannot enter %s: %s", gamedir, strerror(errno));
        return 1;
    }
    if (snprintf(binpath, sizeof binpath, "%s%s", strchr(binary, '/') ? "" : "./", binary)
        >= (int)sizeof binpath) {
        errmsg("-b: path too long");
        return 2;
    }
    if (access(binpath, R_OK) == -1) {
        errmsg("%s: %s%s", binpath, strerror(errno),
               gamedir ? "" : " (use -g to give the game directory)");
        return 1;
    }

    /* The files the hook will need. Only warnings: MUGEN may still find
     * them (or report its own error) and the hook does nothing unless EIP
     * is picked. */
    char file[3 * EIPHOOK_NAMELEN + 16];
    snprintf(file, sizeof file, "chars/%s/%s", cfg.eip_folder, cfg.eip_def);
    if (access(file, R_OK) == -1)
        errmsg("warning: %s not found: the hook will not recognise EIP", file);
    snprintf(file, sizeof file, "chars/%s/%s", cfg.eip_folder, cfg.stub_def);
    if (access(file, R_OK) == -1)
        errmsg("warning: %s not found: matches with EIP will fail to load", file);

    /* Run the executable in place, or from an in-memory copy when the file
     * has no execute permission or sits on a noexec filesystem. */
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

    /* argv for the game: argv[0] is the executable, the rest is passed on */
    int nargs = argc - optind;
    char **gargv = calloc((size_t)nargs + 2, sizeof *gargv);
    if (!gargv) { errmsg("out of memory"); return 1; }
    gargv[0] = binpath;
    for (int i = 0; i < nargs; i++) gargv[i + 1] = argv[optind + i];

    /* --- start the game under ptrace --- */
    pid_t pid = fork();
    if (pid == -1) { errmsg("fork: %s", strerror(errno)); return 1; }
    if (pid == 0) {
        if (ptrace(PTRACE_TRACEME, 0, 0, 0) == -1) {
            fprintf(stderr, "eiphook: ptrace is not permitted here (%s).\n"
                    "eiphook: Either eiphook is itself being traced (a debugger), or the\n"
                    "eiphook: kernel forbids it: kernel.yama.ptrace_scope values 2 and 3\n"
                    "eiphook: block it for normal users (0 and 1 allow it).\n",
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
        fprintf(stderr, "eiphook: cannot run %s: %s\n", binpath, strerror(errno));
        if (errno == ENOEXEC || errno == EINVAL)
            fprintf(stderr, "eiphook: (it is a 32-bit program: the kernel needs IA32 emulation)\n");
        _exit(127);
    }
    if (memfd != -1) close(memfd);

    int st, execs = 0;
    if (waitpid(pid, &st, 0) != pid) { errmsg("waitpid: %s", strerror(errno)); return 1; }
    if (!WIFSTOPPED(st))            /* the child failed before exec (message above) */
        return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
    /* EXITKILL: if the launcher dies while the game is still traced, the
     * kernel kills the game instead of leaving it half set up */
    ptrace(PTRACE_SETOPTIONS, pid, 0, PTRACE_O_TRACEEXEC | PTRACE_O_EXITKILL);
    ptrace(PTRACE_CONT, pid, 0, 0);

    /* --- follow the execs until the game image appears --- */
    for (;;) {
        if (waitpid(pid, &st, 0) != pid) { errmsg("waitpid: %s", strerror(errno)); return 1; }
        if (WIFEXITED(st) || WIFSIGNALED(st)) {
            if (execs > 0)          /* (before any exec the child explained itself) */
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
                int deferred = 0;   /* a signal that arrived during install() */
                if (install(pid, &cfg, &deferred)) {
                    errmsg("installing the hook failed; stopping the game");
                    kill(pid, SIGKILL);
                    return 1;
                }
                ptrace(PTRACE_DETACH, pid, 0, deferred);   /* delivers it */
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
        } else {
            /* A stop is either a signal about to be delivered (pass it on)
             * or a group-stop, e.g. after Ctrl-Z, which must not be
             * re-sent: GETSIGINFO fails only for the latter. */
            siginfo_t si;
            if (ptrace(PTRACE_GETSIGINFO, pid, 0, &si) == -1) sig = 0;
        }
        ptrace(PTRACE_CONT, pid, 0, sig);
    }

    /* --- wait for the game ---
     * SIGTERM, SIGHUP, SIGINT and SIGQUIT are passed on to the game, so
     * that stopping the launcher stops the game too (unless the game got the
     * signal itself, as with Ctrl-C in a terminal, which signals the whole
     * process group). The game's own shutdown can get stuck,
     * notably when the signal also reached its LinuxThreads helper
     * processes (a signal to the whole process group): its main thread then
     * waits for a helper that no longer exists. So once asked to stop, the
     * launcher gives the game STOP_GRACE seconds, then kills it.
     * The signals are blocked and taken with sigtimedwait(), so none can
     * slip in unnoticed between two checks; SIGCHLD (blocked too) wakes the
     * loop as soon as the game ends. */
    enum { STOP_GRACE = 5 };
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGHUP);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGQUIT);
    sigaddset(&set, SIGCHLD);
    sigprocmask(SIG_BLOCK, &set, NULL);

    struct timespec tick = { 0, 200 * 1000 * 1000 };
    time_t kill_at = 0;             /* when to kill the game; 0 = not asked to stop */
    for (;;) {
        pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid) break;
        if (w == -1) { errmsg("waitpid: %s", strerror(errno)); return 1; }
        int sig = sigtimedwait(&set, NULL, &tick);
        if (sig == SIGTERM || sig == SIGHUP || sig == SIGINT || sig == SIGQUIT) {
            if (!signal_on_its_way(pid, sig)) {
                logmsg("passing signal %d on to the game", sig);
                kill(pid, sig);
            }
            if (!kill_at) kill_at = time(NULL) + STOP_GRACE;
        }
        if (kill_at && time(NULL) >= kill_at) {
            errmsg("the game did not stop within %d seconds; killing it", STOP_GRACE);
            kill(pid, SIGKILL);
            kill_at = 0;
        }
    }
    usleep(100000);                 /* on a normal exit the threads end by themselves */
    reap_leftovers();
    if (WIFSIGNALED(st)) {
        logmsg("game killed by signal %d", WTERMSIG(st));
        return 128 + WTERMSIG(st);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}
