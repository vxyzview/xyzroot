/*
 * Freestanding x86_64 guest for the Android emulator job.
 *
 * Built with -nostdlib (no libc at all) so the binary is baseline x86-64 and
 * has no bionic/musl version dependencies: it runs on Android 8.0 kernels,
 * where static bionic aborts on MADV_WIPEONFORK and distro musl may be built
 * for x86-64-v3 (AVX2) and die with SIGILL.
 *
 * It exercises xyzroot's core contract with raw syscalls: fake identity,
 * rootfs confinement, absolute symlinks, relative paths after chdir, writes,
 * /dev/shm, a bind mount, stat uid/gid patching, fake chown, fork and exit
 * status.
 */
typedef unsigned long u64;
typedef unsigned int u32;
typedef long s64;

#if defined(__arm__)
#define SYS_read 3
#define SYS_write 4
#define SYS_close 6
#define SYS_execve 11
#define SYS_chdir 12
#define SYS_pipe 42
#define SYS_dup2 63
#define SYS_wait4 114
#define SYS_clone 120
#define SYS_getcwd 183
#define SYS_getuid 199
#define SYS_getgid 200
#define SYS_geteuid 201
#define SYS_getegid 202
#define SYS_exit_group 248
#define SYS_openat 322
#define SYS_fchownat 325
#define SYS_newfstatat 327
#define SYS_readlinkat 332
#define SYS_statx 397
#elif defined(__i386__)
#define SYS_read 3
#define SYS_write 4
#define SYS_close 6
#define SYS_execve 11
#define SYS_chdir 12
#define SYS_pipe 42
#define SYS_dup2 63
#define SYS_wait4 114
#define SYS_clone 120
#define SYS_getcwd 183
#define SYS_getuid 199
#define SYS_getgid 200
#define SYS_geteuid 201
#define SYS_getegid 202
#define SYS_exit_group 252
#define SYS_openat 295
#define SYS_fchownat 298
#define SYS_newfstatat 300
#define SYS_readlinkat 305
#define SYS_statx 383
#else
#define SYS_read 0
#define SYS_write 1
#define SYS_close 3
#define SYS_pipe 22
#define SYS_dup2 33
#define SYS_clone 56
#define SYS_wait4 61
#define SYS_getcwd 79
#define SYS_chdir 80
#define SYS_getgid 104
#define SYS_geteuid 107
#define SYS_getegid 108
#define SYS_getuid 102
#define SYS_newfstatat 262
#define SYS_readlinkat 267
#define SYS_exit_group 231
#define SYS_openat 257
#define SYS_fchownat 260
#define SYS_execve 59
#define SYS_statx 332
#endif

#define AT_FDCWD (-100)
#define O_RDONLY 0
#define O_WRONLY 1
#define O_CREAT 0100
#define O_TRUNC 01000
#define SIGCHLD 17

static int fails;
static int g_pipe[2];

static inline s64 sc6(s64 nr, s64 a0, s64 a1, s64 a2, s64 a3, s64 a4,
		       s64 a5)
{
#if defined(__arm__)
	register s64 r7 __asm__("r7") = nr;
	register s64 r0 __asm__("r0") = a0;
	register s64 r1 __asm__("r1") = a1;
	register s64 r2 __asm__("r2") = a2;
	register s64 r3 __asm__("r3") = a3;
	register s64 r4 __asm__("r4") = a4;
	register s64 r5 __asm__("r5") = a5;
	__asm__ volatile("svc #0"
			 : "+r"(r0)
			 : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5)
			 : "memory");
	return r0;
#elif defined(__i386__)
	s64 ret;
	(void)a5;
	__asm__ volatile("int $0x80"
			 : "=a"(ret)
			 : "a"(nr), "b"(a0), "c"(a1), "d"(a2),
			   "S"(a3), "D"(a4)
			 : "memory");
	return ret;
#else
	register s64 r10 __asm__("r10") = a3;
	register s64 r8 __asm__("r8") = a4;
	register s64 r9 __asm__("r9") = a5;
	s64 ret;
	__asm__ volatile("syscall"
			 : "=a"(ret)
			 : "a"(nr), "D"(a0), "S"(a1), "d"(a2),
			   "r"(r10), "r"(r8), "r"(r9)
			 : "rcx", "r11", "memory");
	return ret;
#endif
}

static inline s64 sys0(s64 nr)
{
	return sc6(nr, 0, 0, 0, 0, 0, 0);
}

static inline s64 sys1(s64 nr, s64 a)
{
	return sc6(nr, a, 0, 0, 0, 0, 0);
}

static inline s64 sys2(s64 nr, s64 a, s64 b)
{
	return sc6(nr, a, b, 0, 0, 0, 0);
}

static inline s64 sys3(s64 nr, s64 a, s64 b, s64 c)
{
	return sc6(nr, a, b, c, 0, 0, 0);
}

/* Minimal freestanding helpers (compiler may emit calls to these). */
void *memcpy(void *dst, const void *src, u64 n)
{
	unsigned char *d = dst;
	const unsigned char *s = src;
	while (n--)
		*d++ = *s++;
	return dst;
}

void *memset(void *dst, int c, u64 n)
{
	unsigned char *d = dst;
	while (n--)
		*d++ = (unsigned char)c;
	return dst;
}

u64 strlen(const char *s)
{
	u64 n = 0;
	while (s[n])
		n++;
	return n;
}

int memcmp(const void *a, const void *b, u64 n)
{
	const unsigned char *x = a, *y = b;
	while (n--) {
		if (*x != *y)
			return (int)*x - (int)*y;
		x++;
		y++;
	}
	return 0;
}

static int has_env_prefix(char **envp, const char *prefix)
{
	u64 n = strlen(prefix);
	if (!envp)
		return 0;
	for (int i = 0; envp[i]; i++)
		if (memcmp(envp[i], prefix, n) == 0)
			return 1;
	return 0;
}

static int contains(const char *hay, const char *needle)
{
	for (; *hay; hay++) {
		const char *h = hay;
		const char *n = needle;
		while (*h && *n && *h == *n) {
			h++;
			n++;
		}
		if (!*n)
			return 1;
	}
	return 0;
}

static void puts_raw(const char *s)
{
	sc6(SYS_write, 1, (s64)s, (s64)strlen(s), 0, 0, 0);
}

static void mark(const char *name, int ok)
{
	puts_raw(ok ? "ok   " : "FAIL ");
	puts_raw(name);
	puts_raw("\n");
	if (!ok)
		fails++;
}

static s64 openat_raw(const char *path, s64 flags, s64 mode)
{
	return sc6(SYS_openat, AT_FDCWD, (s64)path, flags, mode, 0, 0);
}

static int read_file(const char *path, char *buf, s64 cap)
{
	s64 fd = openat_raw(path, O_RDONLY, 0);
	if (fd < 0)
		return -1;
	s64 n = sys3(SYS_read, fd, (s64)buf, cap - 1);
	sys1(SYS_close, fd);
	if (n < 0)
		return -1;
	buf[n] = '\0';
	return (int)n;
}

__attribute__((used)) void guest_main(s64 argc, char **argv, char **envp)
{
	if (argc > 1 && argv[1][0] == 'c' && argv[1][1] == 'h' &&
	    argv[1][2] == 'i' && argv[1][3] == 'l' && argv[1][4] == 'd' &&
	    argv[1][5] == '\0') {
		puts_raw("child argv0=");
		puts_raw(argv[0]);
		puts_raw(" arg=");
		puts_raw(argv[1]);
		puts_raw("\n");
		sys1(SYS_exit_group, 42);
		for (;;) {
		}
	}
	char buf[512];
	char cwd[512];
	unsigned char st[160];

	mark("getuid/geteuid are 0",
	     sys0(SYS_getuid) == 0 && sys0(SYS_geteuid) == 0);
	mark("getgid/getegid are 0",
	     sys0(SYS_getgid) == 0 && sys0(SYS_getegid) == 0);

	cwd[0] = '\0';
	s64 cr = sys2(SYS_getcwd, (s64)cwd, (s64)sizeof(cwd));
	mark("initial getcwd is /", cr > 0 && cwd[0] == '/' && cwd[1] == '\0');
	cwd[0] = cwd[1] = 'X';
	cr = sys2(SYS_getcwd, (s64)cwd, 2);
	mark("getcwd buffer sized for guest path",
	     cr == 2 && cwd[0] == '/' && cwd[1] == '\0');
	mark("invalid path pointer returns EFAULT",
	     openat_raw((const char *)1, O_RDONLY, 0) == -14);

	int n = read_file("/etc/hostname", buf, sizeof(buf));
	mark("rootfs /etc/hostname is the guest file",
	     n > 0 && memcmp(buf, "xyzroot-guest\n", 14) == 0);

	for (int i = 0; i < (int)sizeof(st); i++)
		st[i] = 0;
	s64 sr = sc6(SYS_newfstatat, AT_FDCWD, (s64)"/etc/hostname",
		      (s64)st, 0, 0, 0);
	u32 suid, sgid;
#if defined(__i386__) || defined(__arm__)
	memcpy(&suid, st + 24, 4);
	memcpy(&sgid, st + 28, 4);
#else
	memcpy(&suid, st + 28, 4);
	memcpy(&sgid, st + 32, 4);
#endif
	mark("stat reports uid/gid 0", sr == 0 && suid == 0 && sgid == 0);

	unsigned char stx[256];
	for (int i = 0; i < (int)sizeof(stx); i++)
		stx[i] = 0;
	s64 sx = sc6(SYS_statx, AT_FDCWD, (s64)"/etc/hostname", 0,
		      0x7ff, (s64)stx, 0);
	u32 xuid, xgid;
	unsigned short xmode;
	memcpy(&xuid, stx + 20, 4);
	memcpy(&xgid, stx + 24, 4);
	memcpy(&xmode, stx + 28, 2);
	mark("statx reports uid/gid 0 and mode",
	     sx == -38 || (sx == 0 && xuid == 0 && xgid == 0 &&
			    (xmode & 0170000) == 0100000));

	n = read_file("/linkabs", buf, sizeof(buf));
	mark("absolute symlink resolves inside the guest root",
	     n > 0 && memcmp(buf, "xyzroot-guest\n", 14) == 0);

	if (has_env_prefix(envp, "XYZROOT_EXPECT_SYSTRAP=1")) {
		n = read_file("/proc/self/status", buf, sizeof(buf));
		mark("no ptrace tracer (TracerPid: 0)",
		     n > 0 && contains(buf, "TracerPid:\t0\n"));
	}

	s64 rl = sc6(SYS_readlinkat, AT_FDCWD, (s64)"/proc/self/exe",
		      (s64)buf, sizeof(buf), 0, 0);
	mark("readlink /proc/self/exe is the guest path",
	     rl == 14 && memcmp(buf, "/bin/guesttest", 14) == 0);
	rl = sc6(SYS_readlinkat, AT_FDCWD, (s64)"/proc/self/exe",
		 1, 64, 0, 0);
	mark("invalid readlink buffer returns EFAULT", rl == -14);
	rl = sc6(SYS_readlinkat, AT_FDCWD, (s64)"/proc/self/exe",
		 (s64)buf, 0, 0, 0);
	mark("zero-size readlink returns EINVAL", rl == -22);
	mark("chdir /proc/self succeeds",
	     sys1(SYS_chdir, (s64)"/proc/self") == 0);
	rl = sc6(SYS_readlinkat, AT_FDCWD, (s64)"exe", (s64)buf,
		 sizeof(buf), 0, 0);
	mark("relative /proc/self/exe is the guest path",
	     rl == 14 && memcmp(buf, "/bin/guesttest", 14) == 0);
	mark("chdir / after proc test succeeds",
	     sys1(SYS_chdir, (s64)"/") == 0);

	mark("absolute symlink cannot escape the guest root",
	     openat_raw("/escape", O_RDONLY, 0) < 0);

	mark("chdir /etc succeeds", sys1(SYS_chdir, (s64)"/etc") == 0);
	cwd[0] = '\0';
	cr = sys2(SYS_getcwd, (s64)cwd, (s64)sizeof(cwd));
	mark("getcwd after chdir is /etc",
	     cr > 0 && !memcmp(cwd, "/etc\0", 5));
	n = read_file("hostname", buf, sizeof(buf));
	mark("relative open after chdir uses the guest cwd",
	     n > 0 && memcmp(buf, "xyzroot-guest\n", 14) == 0);
	mark("chdir / succeeds", sys1(SYS_chdir, (s64)"/") == 0);

	s64 fd = openat_raw("/tmp/w", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	int wrote = 0;
	if (fd >= 0) {
		wrote = sys3(SYS_write, fd, (s64)"written", 7) == 7;
		sys1(SYS_close, fd);
	}
	n = read_file("/tmp/w", buf, sizeof(buf));
	mark("create/write/read /tmp/w",
	     fd >= 0 && wrote && n == 7 && memcmp(buf, "written", 7) == 0);

	fd = openat_raw("/dev/shm/shm", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	mark("write /dev/shm/shm", fd >= 0);
	if (fd >= 0)
		sys1(SYS_close, fd);

	n = read_file("/mnt/f", buf, sizeof(buf));
	mark("bind mount is readable",
	     n > 0 && memcmp(buf, "bind-data\n", 11) == 0);

	n = read_file("/mntro/f", buf, sizeof(buf));
	mark("read-only bind mount is readable",
	     n > 0 && memcmp(buf, "bind-ro\n", 8) == 0);
	mark("read-only bind mount rejects writes",
	     openat_raw("/mntro/f", O_WRONLY, 0) < 0);

	mark("chown is faked as root",
	     sc6(SYS_fchownat, AT_FDCWD, (s64)"/tmp/w", 123, 456, 0, 0) == 0);

	/* fork() + pipe + wait4.  The pipe descriptors live in globals so the
	 * child reads the same memory regardless of stack-pointer details. */
	int pipe_ok = sys1(SYS_pipe, (s64)g_pipe) == 0;
	if (pipe_ok) {
		s64 pid = sc6(SYS_clone, SIGCHLD, 0, 0, 0, 0, 0);
		if (pid == 0) {
			sys2(SYS_dup2, g_pipe[1], 1);
			sys1(SYS_close, g_pipe[0]);
			sys1(SYS_close, g_pipe[1]);
			char *cargv[3];
			cargv[0] = "child";
			cargv[1] = "child";
			cargv[2] = 0;
			sc6(SYS_execve, (s64)"/bin/guesttest",
			    (s64)cargv, (s64)envp, 0, 0, 0);
			puts_raw("execfail\n");
			sys1(SYS_exit_group, 127);
			for (;;) {
			}
		}
		sys1(SYS_close, g_pipe[1]);
		char pbuf[64];
		s64 rn = 0;
		while (rn < 28) {
			s64 got = sys3(SYS_read, g_pipe[0],
					(s64)(pbuf + rn), sizeof(pbuf) - rn);
			if (got <= 0)
				break;
			rn += got;
		}
		int status = 0;
		s64 wr = sc6(SYS_wait4, pid, (s64)&status, 0, 0, 0, 0);
		mark("fork+exec child output",
		     rn == 28 && memcmp(pbuf, "child argv0=child arg=child\n", 28) == 0);
		mark("fork+exec child exit status",
		     wr == pid && (status & 0x7f) == 0 &&
		     ((status >> 8) & 0xff) == 42);
	} else {
		mark("pipe", 0);
	}

	if (fails == 0)
		puts_raw("GUESTTEST_OK\n");
	else
		puts_raw("GUESTTEST_FAILED\n");
	sys1(SYS_exit_group, fails ? 1 : 0);
	for (;;) {
	}
}

__attribute__((naked, noreturn)) void _start(void)
{
#if defined(__arm__)
	__asm__ volatile(
		"mov r3, sp\n"
		"ldr r0, [r3]\n"
		"add r1, r3, #4\n"
		"add r2, r1, r0, lsl #2\n"
		"add r2, r2, #4\n"
		"bic sp, sp, #7\n"
		"bl guest_main\n"
		"mov r7, #248\n"
		"mov r0, #0\n"
		"svc #0\n"
		"b .\n"
		:
		:
		: "memory");
#elif defined(__i386__)
	__asm__ volatile(
		"xor %%ebp, %%ebp\n"
		"mov (%%esp), %%eax\n"
		"lea 4(%%esp), %%ecx\n"
		"lea 8(%%esp,%%eax,4), %%edx\n"
		"and $-16, %%esp\n"
		"sub $4, %%esp\n"
		"push %%edx\n"
		"push %%ecx\n"
		"push %%eax\n"
		"call guest_main\n"
		"mov $252, %%eax\n"
		"xor %%ebx, %%ebx\n"
		"int $0x80\n"
		"hlt\n"
		:
		:
		: "memory");
#else
	__asm__ volatile(
		"xor %%rbp, %%rbp\n"
		"mov (%%rsp), %%rdi\n"
		"lea 8(%%rsp), %%rsi\n"
		"lea 16(%%rsp,%%rdi,8), %%rdx\n"
		"and $-16, %%rsp\n"
		"call guest_main\n"
		"mov $231, %%rax\n"
		"xor %%rdi, %%rdi\n"
		"syscall\n"
		"hlt\n"
		:
		:
		: "memory");
#endif
}
