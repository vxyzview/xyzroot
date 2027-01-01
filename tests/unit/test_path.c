#define _GNU_SOURCE
#include "xyzroot.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>

static int failures;

static void check_eq(const char *name, const char *expected, const char *got)
{
	if (strcmp(expected, got) == 0) {
		printf("ok   %s\n", name);
	} else {
		printf("FAIL %s: expected [%s], got [%s]\n", name, expected, got);
		failures++;
	}
}

static void resolve_check(const char *name, const char *cwd,
			   const char *path, int follow, int expect_rc,
			   const char *expect_host)
{
	struct xyz_resolved res;
	struct xyz_scratch *sc = xyz_main_scratch();
	int rc = xyz_resolve(cwd, path, follow, &res, sc);
	if (expect_rc == 0) {
		if (rc == 0)
			check_eq(name, expect_host, res.host);
		else {
			printf("FAIL %s: resolve returned %d\n", name, rc);
			failures++;
		}
	} else {
		if (rc == expect_rc)
			printf("ok   %s\n", name);
		else {
			printf("FAIL %s: expected rc %d, got %d\n", name, expect_rc, rc);
			failures++;
		}
	}
}

int main(void)
{
	char tmp[] = "/tmp/xyzroot-unit-XXXXXX";
	char *base = mkdtemp(tmp);
	if (!base) {
		perror("mkdtemp");
		return 2;
	}
	char root[256], binddir[256], buf[1024], cmd[8192];

	snprintf(root, sizeof(root), "%s/root", base);
	snprintf(binddir, sizeof(binddir), "%s/bind", base);
	
	snprintf(cmd, sizeof(cmd),
		 "mkdir -p '%s/etc' '%s/bin' '%s/mnt' '%s/dir/sub' '%s' && "
		 "printf guest > '%s/etc/hostname' && "
		 "printf bin > '%s/bin/busybox' && "
		 "printf hello > '%s/hello.txt' && "
		 "printf fdata > '%s/f' && "
		 "ln -s busybox '%s/bin/sh' && "
		 "ln -s /etc/hostname '%s/linkabs' && "
		 "ln -s /etc/passwd '%s/escape' && "
		 "ln -s loop '%s/loop' && "
		 "ln -s dir '%s/lnk' && "
		 "printf x > '%s/dir/sub/file' && "
		 "printf x > '%s/notadir'",
		 root, root, root, root, binddir,
		 root, root, root, binddir, root, root, root, root, root, root, root);
	if (system(cmd) != 0) {
		printf("failed to build fixture tree\n");
		return 2;
	}

	char err[512];
	if (xyz_path_init(root, err, sizeof(err)) < 0) {
		printf("path init failed: %s\n", err);
		return 1;
	}
	if (xyz_bind_add("/does/not/exist:/x", err, sizeof(err)) == 0) {
		printf("FAIL binding a missing source unexpectedly succeeded\n");
		failures++;
	} else {
		printf("ok   missing bind source rejected\n");
	}
	snprintf(buf, sizeof(buf), "%s:/mnt", binddir);
	if (xyz_bind_add(buf, err, sizeof(err)) < 0) {
		printf("bind add failed: %s\n", err);
		return 1;
	}

	snprintf(buf, sizeof(buf), "%s/etc/hostname", root);
	resolve_check("absolute path", "/", "/etc/hostname", 1, 0, buf);
	resolve_check("relative path", "/etc", "hostname", 1, 0, buf);
	resolve_check("absolute symlink re-rooted", "/", "/linkabs", 1, 0, buf);
	snprintf(buf, sizeof(buf), "%s/linkabs", root);
	resolve_check("nofollow final symlink", "/", "/linkabs", 0, 0, buf);
	snprintf(buf, sizeof(buf), "%s/etc/passwd", root);
	resolve_check("symlink escape stays in rootfs", "/", "/escape", 1, 0, buf);
	snprintf(buf, sizeof(buf), "%s/etc/hostname", root);
	resolve_check(".. clamped at root", "/", "/../../etc/hostname", 1, 0, buf);
	snprintf(buf, sizeof(buf), "%s/f", binddir);
	resolve_check("bind mount mapping", "/", "/mnt/f", 1, 0, buf);
	resolve_check("symlink loop", "/", "/loop", 1, -ELOOP, NULL);
	snprintf(buf, sizeof(buf), "%s/hello.txt", root);
	resolve_check("symlink to dir then ..", "/", "/lnk/../hello.txt", 1, 0, buf);
	resolve_check("non-directory intermediate", "/", "/notadir/child", 1,
		       -ENOTDIR, NULL);
	snprintf(buf, sizeof(buf), "%s/dir/sub/file", root);
	resolve_check("nested path", "/", "/dir/sub/file", 1, 0, buf);

	/* host -> guest mapping */
	if (xyz_map_host_to_guest(root, buf, sizeof(buf)) == 0 &&
	    strcmp(buf, "/") == 0)
		printf("ok   host->guest root\n");
	else {
		printf("FAIL host->guest root: [%s]\n", buf);
		failures++;
	}
	snprintf(cmd, sizeof(cmd), "%s/etc/hostname", root);
	if (xyz_map_host_to_guest(cmd, buf, sizeof(buf)) == 0 &&
	    strcmp(buf, "/etc/hostname") == 0)
		printf("ok   host->guest path\n");
	else {
		printf("FAIL host->guest path: [%s]\n", buf);
		failures++;
	}
	snprintf(cmd, sizeof(cmd), "%s/f", binddir);
	if (xyz_map_host_to_guest(cmd, buf, sizeof(buf)) == 0 &&
	    strcmp(buf, "/mnt/f") == 0)
		printf("ok   host->guest bind\n");
	else {
		printf("FAIL host->guest bind: [%s]\n", buf);
		failures++;
	}
	snprintf(cmd, sizeof(cmd), "/data/outer/root%s/etc/hostname", root);
	if (xyz_map_host_to_guest(cmd, buf, sizeof(buf)) == 0 &&
	    strcmp(buf, "/etc/hostname") == 0)
		printf("ok   host->guest outer-prefixed path\n");
	else {
		printf("FAIL host->guest outer-prefixed path: [%s]\n", buf);
		failures++;
	}

	xyz_normalize_guest("/a/../b//c/./", buf, sizeof(buf),
			     xyz_main_scratch());
	check_eq("normalize", "/b/c", buf);

	/* Cache hit, then invalidation */
	snprintf(cmd, sizeof(cmd), "ln -s /etc/hostname '%s/cachelink'", root);
	if (system(cmd) != 0) {
		printf("failed to create cachelink\n");
		return 2;
	}
	snprintf(buf, sizeof(buf), "%s/etc/hostname", root);
	resolve_check("cache first resolve", "/", "/cachelink", 1, 0, buf);
	snprintf(cmd, sizeof(cmd), "ln -sfn /hello.txt '%s/cachelink'", root);
	if (system(cmd) != 0) {
		printf("failed to retarget cachelink\n");
		return 2;
	}
	resolve_check("cache hit before clear", "/", "/cachelink", 1, 0, buf);
	xyz_cache_clear();
	snprintf(buf, sizeof(buf), "%s/hello.txt", root);
	resolve_check("cache cleared", "/", "/cachelink", 1, 0, buf);

	snprintf(buf, sizeof(buf), "%s:/", binddir);
	if (xyz_bind_add(buf, err, sizeof(err)) < 0) {
		printf("root bind add failed: %s\n", err);
		return 1;
	}
	snprintf(buf, sizeof(buf), "%s/f", binddir);
	resolve_check("root bind mapping", "/", "/f", 1, 0, buf);

	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", base);
	if (system(cmd) != 0) {
		/* best effort cleanup */
	}

	if (failures)
		printf("\n%d unit path tests failed\n", failures);
	else
		printf("\npath unit tests ok\n");
	return failures ? 1 : 0;
}
