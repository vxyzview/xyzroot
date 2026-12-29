/*
 * xyzroot entry point: CLI parsing, rootfs/bind setup, and spawning the
 * traced guest.  The CLI is a drop-in match for the interface xyzterm
 * uses:
 *
 *   xyzroot [-s] -r ROOTFS [-b SRC:DST[:ro]]... -- CMD [ARGS...]
 *
 *   -s        start a new session (replaces a setsid(1) prefix)
 *   -r ROOTFS root filesystem directory
 *   -b SPEC   bind a host directory into the guest (SRC, SRC:DST or
 *             SRC:DST:ro)
 *   -- CMD    command to execute inside the guest
 */
#include "xyzroot.h"
#include "arch.h"

#define XYZROOT_VERSION "1.0.0"

#include <stdio.h>
#include <sys/stat.h>
#include <sys/syscall.h>

extern char **environ;
int xyz_debug;

void xyz_log(const char *fmt, ...)
{
	char buf[1024];
	int n = snprintf(buf, sizeof(buf), "xyzroot: ");
	if (n < 0)
		return;
	va_list ap;
	va_start(ap, fmt);
	int m = vsnprintf(buf + n, sizeof(buf) - (size_t)n, fmt, ap);
	va_end(ap);
	if (m < 0)
		return;
	size_t len = (size_t)n + (size_t)m;
	if (len > sizeof(buf) - 2)
		len = sizeof(buf) - 2;
	buf[len++] = '\n';
	ssize_t unused = write(2, buf, len);
	(void)unused;
}

void xyz_log_errno(const char *what, int err)
{
	if (err < 0)
		err = -err;
	xyz_log("%s: %s", what, strerror(err));
}


/* Provide a writable /dev/shm even when the host /dev is bind-mounted and has
 * none (Android), matching the behaviour xyzterm's guest expects. */
static void setup_dev_shm(void)
{
	for (int i = 0; i < xyz_root.nbinds; i++) {
		if (strcmp(xyz_root.binds[i].dst, "/dev/shm") == 0)
			return;
	}
	char tmp[XYZ_PATH_MAX];
	char shm[XYZ_PATH_MAX];
	char spec[XYZ_PATH_MAX * 2];
	if (snprintf(tmp, sizeof(tmp), "%s/tmp", xyz_root.host) >=
		    (int)sizeof(tmp) ||
	    snprintf(shm, sizeof(shm), "%s/.xyzroot-shm", tmp) >=
		    (int)sizeof(shm))
		return;
	(void)mkdir(tmp, 0777);
	if (mkdir(shm, 01777) != 0 && errno != EEXIST)
		return;
	(void)chmod(shm, 01777);
	if (snprintf(spec, sizeof(spec), "%s:/dev/shm", shm) >=
	    (int)sizeof(spec))
		return;
	char err[512];
	if (xyz_bind_add(spec, err, sizeof(err)) < 0)
		XYZ_DBG("dev/shm bind skipped: %s", err);
}

static void usage(int code)
{
	static const char msg[] =
		"xyzroot: usage:\n"
		"  xyzroot [-s] -r ROOTFS [-b SRC:DST[:ro]]... -- CMD [ARGS...]\n";
	ssize_t unused = write(2, msg, sizeof(msg) - 1);
	(void)unused;
	exit(code);
}

static const char *errno_name(int err)
{
	switch (err) {
	case ENOENT: return "No such file or directory";
	case ENOTDIR: return "Not a directory";
	case EACCES: return "Permission denied";
	case EPERM: return "Operation not permitted";
	case ENOEXEC: return "Exec format error";
	case ELOOP: return "Too many levels of symbolic links";
	case ENAMETOOLONG: return "File name too long";
	case ETXTBSY: return "Text file busy";
	case EFAULT: return "Bad address";
	case E2BIG: return "Argument list too long";
	case EROFS: return "Read-only file system";
	default: return "Exec failed";
	}
}

/* Minimal raw append helpers for the post-filter child. */
static size_t raw_append(char *dst, size_t pos, size_t cap, const char *s)
{
	while (*s && pos + 1 < cap)
		dst[pos++] = *s++;
	return pos;
}

static size_t raw_append_dec(char *dst, size_t pos, size_t cap, long v)
{
	char tmp[24];
	int n = 0;
	unsigned long u;
	if (v < 0) {
		if (pos + 1 < cap)
			dst[pos++] = '-';
		u = (unsigned long)(-(v + 1)) + 1UL;
	} else {
		u = (unsigned long)v;
	}
	do {
		tmp[n++] = (char)('0' + (u % 10));
		u /= 10;
	} while (u && n < (int)sizeof(tmp));
	while (n > 0 && pos + 1 < cap)
		dst[pos++] = tmp[--n];
	return pos;
}

static void child_fail(const char *cmd, int err)
{
	char buf[512];
	size_t pos = 0;
	pos = raw_append(buf, pos, sizeof(buf), "xyzroot: cannot exec ");
	pos = raw_append(buf, pos, sizeof(buf), cmd ? cmd : "(null)");
	pos = raw_append(buf, pos, sizeof(buf), ": ");
	pos = raw_append(buf, pos, sizeof(buf), errno_name(err));
	if (err != ENOENT && err != ENOTDIR && err != EACCES &&
	    err != ENOEXEC) {
		pos = raw_append(buf, pos, sizeof(buf), " (errno ");
		pos = raw_append_dec(buf, pos, sizeof(buf), err);
		pos = raw_append(buf, pos, sizeof(buf), ")");
	}
	pos = raw_append(buf, pos, sizeof(buf), "\n");
	xyz_raw3(SYS_write, 2, (long)buf, (long)pos);
	int code = (err == ENOENT || err == ENOTDIR) ? 127 : 126;
	xyz_raw1(SYS_exit_group, code);
}

static void run_child(int new_session, const char *cmd, char **guest_argv)
{
	XYZ_DBG("child pid=%d start cwd setup", (int)getpid());
	/* If the engine was started outside the guest tree, start the guest at
	 * "/" by chdir'ing into the rootfs; otherwise keep the host directory
	 * (it maps to the intended initial guest cwd). */
	char host_cwd[XYZ_PATH_MAX];
	char guest_cwd[XYZ_PATH_MAX];
	if (getcwd(host_cwd, sizeof(host_cwd)) &&
	    xyz_map_host_to_guest(host_cwd, guest_cwd, sizeof(guest_cwd)) != 0) {
		/* Failures surface on the first guest exec. */
		(void)!chdir(xyz_root.host);
	}

	if (new_session)
		setsid();

	signal(SIGHUP, SIG_DFL);

	XYZ_DBG("child before TRACEME");
	if (ptrace(PTRACE_TRACEME, 0, 0, 0) < 0) {
		xyz_log("ptrace(TRACEME): %s", strerror(errno));
		_exit(1);
	}
	/* Stop and let the parent install ptrace options. */
	kill(getpid(), SIGSTOP);

	/* From here on use raw syscalls only: a seccomp filter may be live.
	 * XYZROOT_NO_SECCOMP forces the portable ptrace fallback (useful for
	 * debugging and for benchmarking the two modes side by side). */
	XYZ_DBG("child resumed, installing filter");
	if (!getenv("XYZROOT_NO_SECCOMP"))
		(void)xyz_filter_install();
	XYZ_DBG("child filter attempted");

	/* Probe: triggers either PTRACE_EVENT_SECCOMP (our filter works), a
	 * plain syscall (fallback), or SIGSYS (an outer seccomp sandbox that
	 * we need to cooperate with).  The probe path is not guest code and is
	 * never translated. */
	long fd = xyz_raw3(SYS_openat, AT_FDCWD, (long)"/",
			    O_RDONLY | O_DIRECTORY);
	if (fd >= 0)
		xyz_raw1(SYS_close, fd);

	XYZ_DBG("child about to exec %s", cmd);
	long rv = xyz_raw3(SYS_execve, (long)cmd, (long)guest_argv,
			    (long)environ);
	XYZ_DBG("child exec returned %ld", rv);
	int err = (int)(-rv);
	if (err <= 0)
		err = EIO;
	child_fail(cmd, err);
}

int main(int argc, char **argv)
{
	const char *rootfs = NULL;
	const char *binds[XYZ_MAX_BINDS];
	int nbinds = 0;
	int cmd_start = -1;
	int new_session = 0;

	xyz_debug = getenv("XYZROOT_DEBUG") != NULL;
	if (argc < 2)
		usage(2);

	int i = 1;
	while (i < argc) {
		if (strcmp(argv[i], "--") == 0) {
			cmd_start = i + 1;
			break;
		}
		if (strcmp(argv[i], "-s") == 0) {
			new_session = 1;
			i++;
		} else if (strcmp(argv[i], "-r") == 0) {
			if (i + 1 >= argc)
				usage(2);
			rootfs = argv[++i];
			i++;
		} else if (strcmp(argv[i], "-b") == 0) {
			if (i + 1 >= argc)
				usage(2);
			if (nbinds >= XYZ_MAX_BINDS) {
				xyz_log("too many -b binds");
				return 2;
			}
			binds[nbinds++] = argv[++i];
			i++;
		} else if (strcmp(argv[i], "-h") == 0 ||
			   strcmp(argv[i], "--help") == 0) {
			usage(0);
		} else if (strcmp(argv[i], "-V") == 0 ||
			   strcmp(argv[i], "--version") == 0) {
			printf("xyzroot %s\n", XYZROOT_VERSION);
			return 0;
		} else {
			xyz_log("unknown option: %s", argv[i]);
			usage(2);
		}
	}
	if (!rootfs || cmd_start < 0 || cmd_start >= argc)
		usage(2);

	char err[512];
	if (xyz_path_init(rootfs, err, sizeof(err)) < 0) {
		xyz_log("%s", err);
		return 1;
	}
	for (int b = 0; b < nbinds; b++) {
		if (xyz_bind_add(binds[b], err, sizeof(err)) < 0) {
			xyz_log("%s", err);
			return 1;
		}
	}
	setup_dev_shm();

	pid_t pid = fork();
	if (pid < 0) {
		xyz_log("fork: %s", strerror(errno));
		return 1;
	}
	if (pid == 0)
		run_child(new_session, argv[cmd_start], argv + cmd_start);

	return xyz_trace_main(pid);
}
