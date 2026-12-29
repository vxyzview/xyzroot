/*
 * Tiny static guest used by the Android emulator workflow.
 *
 * It avoids needing a full distro (busybox / Debian rootfs) on the emulator
 * while still exercising xyzroot's core contract: fake identity, rootfs
 * confinement, absolute symlinks, relative paths after chdir, writes,
 * /dev/shm, a bind mount, stat uid/gid faking, fake chown, fork and exec.
 */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails;

static void check(const char *name, int cond)
{
	printf("%s %s\n", cond ? "ok  " : "FAIL", name);
	if (!cond)
		fails++;
}

static int read_file(const char *path, char *buf, size_t cap)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -1;
	int n = (int)read(fd, buf, cap - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = '\0';
	return n;
}

int main(void)
{
	char buf[256];
	char cwd[512];
	struct stat st;

	check("getuid/geteuid are 0", getuid() == 0 && geteuid() == 0);
	check("getgid/getegid are 0", getgid() == 0 && getegid() == 0);
	check("initial getcwd is /", getcwd(cwd, sizeof(cwd)) &&
	      strcmp(cwd, "/") == 0);

	int n = read_file("/etc/hostname", buf, sizeof(buf));
	check("rootfs /etc/hostname is the guest file",
	      n > 0 && strcmp(buf, "xyzroot-guest\n") == 0);

	check("stat reports uid/gid 0",
	      stat("/etc/hostname", &st) == 0 && st.st_uid == 0 &&
	      st.st_gid == 0);

	n = read_file("/linkabs", buf, sizeof(buf));
	check("absolute symlink resolves inside the guest root",
	      n > 0 && strcmp(buf, "xyzroot-guest\n") == 0);

	check("absolute symlink cannot escape the guest root",
	      open("/escape", O_RDONLY) < 0);

	check("chdir /etc succeeds", chdir("/etc") == 0);
	check("getcwd after chdir is /etc",
	      getcwd(cwd, sizeof(cwd)) && strcmp(cwd, "/etc") == 0);
	n = read_file("hostname", buf, sizeof(buf));
	check("relative open after chdir uses the guest cwd",
	      n > 0 && strcmp(buf, "xyzroot-guest\n") == 0);
	check("chdir / succeeds", chdir("/") == 0);

	int fd = open("/tmp/w", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	check("create /tmp/w", fd >= 0);
	if (fd >= 0) {
		check("write /tmp/w", write(fd, "written", 7) == 7);
		close(fd);
	}
	n = read_file("/tmp/w", buf, sizeof(buf));
	check("read back /tmp/w", n == 7 && memcmp(buf, "written", 7) == 0);

	fd = open("/dev/shm/shm", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	check("write /dev/shm/shm", fd >= 0);
	if (fd >= 0)
		close(fd);

	n = read_file("/mnt/f", buf, sizeof(buf));
	check("bind mount is readable",
	      n > 0 && strcmp(buf, "bind-data\n") == 0);

	check("chown is faked as root", chown("/tmp/w", 123, 456) == 0);
	check("stat after fake chown still reports 0",
	      stat("/tmp/w", &st) == 0 && st.st_uid == 0 && st.st_gid == 0);

	int p[2];
	if (pipe(p) == 0) {
		pid_t pid = fork();
		if (pid == 0) {
			close(p[0]);
			dup2(p[1], 1);
			close(p[1]);
			execl("/bin/child", "/bin/child", "hello", (char *)0);
			_exit(127);
		}
		close(p[1]);
		char childbuf[256];
		n = (int)read(p[0], childbuf, sizeof(childbuf) - 1);
		close(p[0]);
		if (n < 0)
			n = 0;
		childbuf[n] = '\0';
		int status = 0;
		waitpid(pid, &status, 0);
		check("fork+exec child output",
		      strstr(childbuf, "child argv0=/bin/child arg=hello") != 0);
		check("fork+exec child exit status",
		      WIFEXITED(status) && WEXITSTATUS(status) == 42);
	} else {
		check("pipe", 0);
	}

	if (fails == 0)
		printf("GUESTTEST_OK\n");
	else
		printf("GUESTTEST_FAILED=%d\n", fails);
	return fails ? 1 : 0;
}
