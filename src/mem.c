/*
 * Tracee memory access.
 *
 * process_vm_readv/writev is used when available (one syscall for a whole
 * path); PTRACE_PEEKDATA/POKEDATA is the fallback for kernels or seccomp
 * policies that do not allow process_vm_*.
 */
#include "xyzroot.h"

#include <sys/ptrace.h>
#include <sys/uio.h>

int xyz_mem_self = 0;
pid_t xyz_mem_self_pid;

static int peek_words(pid_t tid, unsigned long addr, void *buf, size_t len)
{
	unsigned char *out = buf;
	size_t done = 0;
	unsigned long word = sizeof(long);

	while (done < len) {
		unsigned long cur = addr + done;
		unsigned long base = cur & ~(word - 1);
		size_t off = (size_t)(cur - base);
		errno = 0;
		long val = ptrace(PTRACE_PEEKDATA, tid, (void *)base, NULL);
		if (val == -1 && errno != 0)
			return -EFAULT;
		unsigned char bytes[sizeof(long)];
		memcpy(bytes, &val, sizeof(bytes));
		size_t n = word - off;
		if (n > len - done)
			n = len - done;
		memcpy(out + done, bytes + off, n);
		done += n;
	}
	return 0;
}

static int poke_words(pid_t tid, unsigned long addr, const void *buf, size_t len)
{
	const unsigned char *in = buf;
	size_t done = 0;
	unsigned long word = sizeof(long);

	while (done < len) {
		unsigned long cur = addr + done;
		unsigned long base = cur & ~(word - 1);
		size_t off = (size_t)(cur - base);
		size_t n = word - off;
		if (n > len - done)
			n = len - done;

		unsigned char bytes[sizeof(long)];
		if (off != 0 || n != word) {
			errno = 0;
			long old = ptrace(PTRACE_PEEKDATA, tid, (void *)base, NULL);
			if (old == -1 && errno != 0)
				return -EFAULT;
			memcpy(bytes, &old, sizeof(bytes));
		}
		memcpy(bytes + off, in + done, n);
		long val;
		memcpy(&val, bytes, sizeof(val));
		if (ptrace(PTRACE_POKEDATA, tid, (void *)base, (void *)val) < 0)
			return -EFAULT;
		done += n;
	}
	return 0;
}

int xyz_mem_read(pid_t tid, unsigned long addr, void *buf, size_t len)
{
	if (len == 0)
		return 0;
	if (addr == 0)
		return -EFAULT;
	struct iovec li = { .iov_base = buf, .iov_len = len };
	struct iovec ri = { .iov_base = (void *)addr, .iov_len = len };
	if (xyz_mem_self) {
		pid_t self = xyz_mem_self_pid > 0 ?
xyz_mem_self_pid : getpid();
		ssize_t n;
		do {
			n = process_vm_readv(self, &li, 1, &ri, 1, 0);
		} while (n < 0 && errno == EINTR);
		return n == (ssize_t)len ? 0 : -EFAULT;
	}
	ssize_t n = process_vm_readv(tid, &li, 1, &ri, 1, 0);
	if (n == (ssize_t)len)
		return 0;
	return peek_words(tid, addr, buf, len);
}

int xyz_mem_write(pid_t tid, unsigned long addr, const void *buf, size_t len)
{
	if (len == 0)
		return 0;
	if (addr == 0)
		return -EFAULT;
	struct iovec li = { .iov_base = (void *)buf, .iov_len = len };
	struct iovec ri = { .iov_base = (void *)addr, .iov_len = len };
	if (xyz_mem_self) {
		pid_t self = xyz_mem_self_pid > 0 ?
xyz_mem_self_pid : getpid();
		ssize_t n;
		do {
			n = process_vm_writev(self, &li, 1, &ri, 1, 0);
		} while (n < 0 && errno == EINTR);
		return n == (ssize_t)len ?
0 : -EFAULT;
	}
	ssize_t n = process_vm_writev(tid, &li, 1, &ri, 1, 0);
	if (n == (ssize_t)len)
		return 0;
	return poke_words(tid, addr, buf, len);
}

int xyz_read_cstr(pid_t tid, unsigned long addr, char *out, size_t cap,
		   size_t *len_out)
{
	if (!out || cap == 0)
		return -ENOMEM;
	if (addr == 0)
		return -EFAULT;

	static long page_size;
	if (page_size <= 0) {
		page_size = sysconf(_SC_PAGESIZE);
		if (page_size <= 0)
			page_size = 4096;
	}

	size_t off = 0;
	while (off < cap - 1) {
		unsigned long cur = addr + off;
		size_t page_left = (size_t)(page_size - (long)(cur % (unsigned long)page_size));
		size_t want = cap - 1 - off;
		if (want > page_left)
			want = page_left;
		/* Most paths are short.  Avoid copying a whole page (up to
		 * 4 KiB) from the tracee on every path syscall; read a small
		 * chunk first and only continue if no NUL was found. */
		if (want > 128)
			want = 128;
		int r = xyz_mem_read(tid, cur, out + off, want);
		if (r < 0) {
			out[0] = '\0';
			return r;
		}
		for (size_t i = 0; i < want; i++) {
			if (out[off + i] == '\0') {
				if (len_out)
					*len_out = off + i;
				return 0;
			}
		}
		off += want;
	}
	out[cap - 1] = '\0';
	return -ENAMETOOLONG;
}

int xyz_write_scratch(pid_t tid, unsigned long sp, const void *data,
		       size_t len, size_t align, unsigned long *addr_out)
{
	static const unsigned long offsets[] = {
		32768, 16384, 65536, 8192, 4096, 2048, 1024,
	};
	if (len == 0 || !sp)
		return -EFAULT;
	if (align == 0)
		align = 8;
	for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
		unsigned long off = offsets[i];
		if (sp <= off + len + 256)
			continue;
		unsigned long addr = sp - off - len;
		addr &= ~(unsigned long)(align - 1);
		if (xyz_mem_write(tid, addr, data, len) == 0) {
			if (addr_out)
				*addr_out = addr;
			return 0;
		}
	}
	return -EFAULT;
}

void xyz_patch_stat(pid_t tid, unsigned long addr, int kind)
{
	(void)kind;
	if (!addr)
		return;
	unsigned long long zero = 0;
#if defined(__x86_64__)
	/* st_uid @28, st_gid @32 */
	xyz_mem_write(tid, addr + 28, &zero, sizeof(zero));
#else
	/* aarch64 LP64 stat and 32-bit stat64: st_uid @24, st_gid @28. */
	xyz_mem_write(tid, addr + 24, &zero, sizeof(zero));
#endif
}

int xyz_patch_statx(pid_t tid, unsigned long addr)
{
	if (!addr)
		return -EFAULT;
	unsigned long long zero = 0;	/* stx_uid @20, stx_gid @24 */
	return xyz_mem_write(tid, addr + 20, &zero, sizeof(zero));
}
