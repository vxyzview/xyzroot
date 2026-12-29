/*
 * In-process ELF loader used by the no-ptrace (seccomp RET_TRAP) mode.
 *
 * Once the initial guest image is mapped, the engine process *is* the guest.
 * Subsequent execve calls build the new image on top of the same process and
 * jump to its entry point, so no ptrace stops or kernel exec are involved.
 */
#include "xyzroot.h"
#include "arch.h"

#include <elf.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <time.h>

char xyz_self_exe_host[XYZ_PATH_MAX];
char xyz_self_exe_guest[XYZ_PATH_MAX];

#if defined(__x86_64__) || defined(__aarch64__)

#define XYZ_MAX_PHDRS 256
#define XYZ_MAX_MAPS 512
#define XYZ_MAX_AUXV 96
#define XYZ_MAX_ARGS 1024
#define XYZ_GUEST_STACK (8UL * 1024UL * 1024UL)

struct elf_loaded {
	unsigned long bias;
	unsigned long entry;
	unsigned long phdr;
	unsigned short phent;
	unsigned short phnum;
};

struct map_range {
	unsigned long start;
	unsigned long end;
};

static size_t g_page_size;
static int g_aux_captured;
static struct {
	unsigned long type;
	unsigned long val;
} g_auxv[XYZ_MAX_AUXV];
static int g_auxc;

static int g_engine_maps_captured;
static struct map_range g_engine_maps[XYZ_MAX_MAPS];
static int g_engine_map_count;

static struct map_range g_guest_ranges[64];
static int g_guest_range_count;

static char g_chain_interp[4][XYZ_PATH_MAX];
static char g_chain_arg[4][XYZ_PATH_MAX];
static char g_chain_host[4][XYZ_PATH_MAX];

static size_t page_size(void)
{
	if (!g_page_size) {
		long p = sysconf(_SC_PAGESIZE);
		g_page_size = (p > 0) ? (size_t)p : 4096;
	}
	return g_page_size;
}

static unsigned long align_down(unsigned long v, unsigned long a)
{
	return v & ~(a - 1);
}

static unsigned long align_up(unsigned long v, unsigned long a)
{
	return (v + a - 1) & ~(a - 1);
}

static int pread_all(int fd, void *buf, size_t len, off_t off)
{
	unsigned char *p = buf;
	size_t done = 0;
	while (done < len) {
		ssize_t n = pread(fd, p + done, len - done,
				   off + (off_t)done);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -errno;
		}
		if (n == 0)
			return -EIO;
		done += (size_t)n;
	}
	return 0;
}

static void capture_auxv(void)
{
	if (g_aux_captured)
		return;
	g_aux_captured = 1;
	int fd = open("/proc/self/auxv", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	unsigned long pairs[XYZ_MAX_AUXV * 2];
	ssize_t n = read(fd, pairs, sizeof(pairs));
	close(fd);
	if (n <= 0)
		return;
	size_t count = (size_t)n / (sizeof(unsigned long) * 2);
	for (size_t i = 0; i + 1 < count; i++) {
		unsigned long type = pairs[i * 2];
		unsigned long val = pairs[i * 2 + 1];
		if (type == AT_NULL)
			break;
		if (g_auxc < XYZ_MAX_AUXV) {
			g_auxv[g_auxc].type = type;
			g_auxv[g_auxc].val = val;
			g_auxc++;
		}
	}
}

static void capture_engine_maps(void)
{
	if (g_engine_maps_captured)
		return;
	g_engine_maps_captured = 1;
	FILE *f = fopen("/proc/self/maps", "r");
	if (!f)
		return;
	char line[1024];
	while (fgets(line, sizeof(line), f) && g_engine_map_count < XYZ_MAX_MAPS) {
		unsigned long start = 0, end = 0;
		char perms[8];
		if (sscanf(line, "%lx-%lx %7s", &start, &end, perms) != 3)
			continue;
		if (end <= start)
			continue;
		g_engine_maps[g_engine_map_count].start = start;
		g_engine_maps[g_engine_map_count].end = end;
		g_engine_map_count++;
	}
	fclose(f);
}

static int overlaps_engine(unsigned long start, unsigned long end)
{
	for (int i = 0; i < g_engine_map_count; i++) {
		if (start < g_engine_maps[i].end &&
		    end > g_engine_maps[i].start)
			return 1;
	}
	return 0;
}

static void add_guest_range(unsigned long start, unsigned long end)
{
	if (end <= start)
		return;
	if (g_guest_range_count >= (int)(sizeof(g_guest_ranges) /
					   sizeof(g_guest_ranges[0])))
		return;
	g_guest_ranges[g_guest_range_count].start = start;
	g_guest_ranges[g_guest_range_count].end = end;
	g_guest_range_count++;
}

static void unmap_guest_ranges(unsigned long current_sp)
{
	for (int i = 0; i < g_guest_range_count; i++) {
		unsigned long start = g_guest_ranges[i].start;
		unsigned long end = g_guest_ranges[i].end;
		if (end <= start)
			continue;
		/* A thread created without an alternate signal stack runs the
		 * handler on its own guest stack; do not unmap it under the
		 * handler. */
		if (current_sp >= start && current_sp < end)
			continue;
		munmap((void *)start, end - start);
	}
	g_guest_range_count = 0;
}

static int guest_cwd_now(char *out, size_t cap)
{
	char host[XYZ_PATH_MAX];
	ssize_t n = readlink("/proc/self/cwd", host, sizeof(host) - 1);
	if (n <= 0)
		return -1;
	host[n] = '\0';
	if (xyz_map_host_to_guest(host, out, cap) != 0)
		return -1;
	return 0;
}

static int resolve_in_guest(const char *path, char *host_out, size_t host_cap)
{
	char cwd[XYZ_PATH_MAX];
	if (path[0] == '/') {
		strcpy(cwd, "/");
	} else if (guest_cwd_now(cwd, sizeof(cwd)) != 0) {
		strcpy(cwd, "/");
	}
	struct xyz_resolved res;
	int rr = xyz_resolve(cwd, path, 1, &res);
	if (rr < 0)
		return rr;
	if (strlen(res.host) + 1 > host_cap)
		return -ENAMETOOLONG;
	strcpy(host_out, res.host);
	return 0;
}

static int map_elf(const char *host_path, struct elf_loaded *out)
{
	int fd = open(host_path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -errno;

	Elf64_Ehdr eh;
	int rc = pread_all(fd, &eh, sizeof(eh), 0);
	if (rc < 0) {
		close(fd);
		return -ENOEXEC;
	}
	if (memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 ||
	    eh.e_ident[EI_CLASS] != ELFCLASS64 ||
	    eh.e_phentsize != sizeof(Elf64_Phdr) ||
	    eh.e_phnum == 0 || eh.e_phnum > XYZ_MAX_PHDRS ||
	    (eh.e_type != ET_EXEC && eh.e_type != ET_DYN)) {
		close(fd);
		return -ENOEXEC;
	}
#if defined(__x86_64__)
	if (eh.e_machine != EM_X86_64) {
		close(fd);
		return -ENOEXEC;
	}
#else
	if (eh.e_machine != EM_AARCH64) {
		close(fd);
		return -ENOEXEC;
	}
#endif

	Elf64_Phdr phdrs[XYZ_MAX_PHDRS];
	rc = pread_all(fd, phdrs,
			(size_t)eh.e_phnum * sizeof(Elf64_Phdr),
			(off_t)eh.e_phoff);
	if (rc < 0) {
		close(fd);
		return -ENOEXEC;
	}

	unsigned long page = page_size();
	unsigned long min_vaddr = ~0UL;
	unsigned long max_vaddr = 0;
	for (int i = 0; i < eh.e_phnum; i++) {
		if (phdrs[i].p_type != PT_LOAD || phdrs[i].p_memsz == 0)
			continue;
		if (phdrs[i].p_filesz > phdrs[i].p_memsz ||
		    (phdrs[i].p_vaddr & (page - 1)) !=
		    (phdrs[i].p_offset & (page - 1))) {
			close(fd);
			return -ENOEXEC;
		}
		unsigned long s = align_down(phdrs[i].p_vaddr, page);
		unsigned long e = align_up(phdrs[i].p_vaddr +
					    phdrs[i].p_memsz, page);
		if (s < min_vaddr)
			min_vaddr = s;
		if (e > max_vaddr)
			max_vaddr = e;
	}
	if (min_vaddr >= max_vaddr) {
		close(fd);
		return -ENOEXEC;
	}

	unsigned long bias = 0;
	unsigned long track_start = min_vaddr;
	unsigned long track_end = max_vaddr;
	if (eh.e_type == ET_EXEC) {
		if (overlaps_engine(min_vaddr, max_vaddr)) {
			close(fd);
			return -EEXIST;
		}
	} else {
		unsigned long span = max_vaddr - min_vaddr;
		void *reserve = mmap(NULL, span, PROT_NONE,
				      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (reserve == MAP_FAILED) {
			int err = -errno;
			close(fd);
			return err;
		}
		bias = (unsigned long)reserve - min_vaddr;
		track_start = (unsigned long)reserve;
		track_end = (unsigned long)reserve + span;
	}

	for (int i = 0; i < eh.e_phnum; i++) {
		Elf64_Phdr *p = &phdrs[i];
		if (p->p_type != PT_LOAD || p->p_memsz == 0)
			continue;
		int prot = 0;
		if (p->p_flags & PF_R)
			prot |= PROT_READ;
		if (p->p_flags & PF_W)
			prot |= PROT_WRITE;
		if (p->p_flags & PF_X)
			prot |= PROT_EXEC;

		unsigned long vpage = align_down(p->p_vaddr, page);
		unsigned long mem_end = align_up(p->p_vaddr + p->p_memsz, page);
		unsigned long file_end = p->p_vaddr + p->p_filesz;

		if (p->p_filesz > 0) {
			unsigned long file_map_end = align_up(file_end, page);
			unsigned long file_off = align_down(p->p_offset, page);
			void *m = mmap((void *)(bias + vpage),
					file_map_end - vpage,
					PROT_READ | PROT_WRITE,
					MAP_PRIVATE | MAP_FIXED | MAP_NORESERVE,
					fd, (off_t)file_off);
			if (m == MAP_FAILED) {
				int err = -errno;
				close(fd);
				return err;
			}
			/*
			 * Like the kernel's padzero(): everything after
			 * p_filesz in the last file-backed page must be
			 * zero, including the bytes between p_memsz and
			 * the page boundary.  ld.so's minimal allocator
			 * starts allocating right after its BSS _end.
			 */
			if (file_map_end > file_end)
				memset((void *)(bias + file_end), 0,
				       file_map_end - file_end);
			if (p->p_memsz > p->p_filesz) {
				unsigned long zero_end =
					p->p_vaddr + p->p_memsz;
				unsigned long anon_start = file_map_end;
				unsigned long anon_end =
					align_up(zero_end, page);
				if (anon_start < anon_end) {
					void *a = mmap(
						(void *)(bias + anon_start),
						anon_end - anon_start,
						PROT_READ | PROT_WRITE,
						MAP_PRIVATE |
						MAP_ANONYMOUS |
						MAP_FIXED | MAP_NORESERVE,
						-1, 0);
					if (a == MAP_FAILED) {
						int err = -errno;
						close(fd);
						return err;
					}
				}
			}
		} else {
			void *a = mmap((void *)(bias + vpage),
					mem_end - vpage,
					PROT_READ | PROT_WRITE,
					MAP_PRIVATE | MAP_ANONYMOUS |
					MAP_FIXED | MAP_NORESERVE,
					-1, 0);
			if (a == MAP_FAILED) {
				int err = -errno;
				close(fd);
				return err;
			}
		}
		if (mprotect((void *)(bias + vpage), mem_end - vpage,
			      prot) != 0) {
			int err = -errno;
			close(fd);
			return err;
		}
	}

	close(fd);
	add_guest_range(track_start, track_end);

	unsigned long phdr_addr = 0;
	for (int i = 0; i < eh.e_phnum; i++) {
		Elf64_Phdr *p = &phdrs[i];
		if (p->p_type == PT_LOAD &&
		    eh.e_phoff >= p->p_offset &&
		    eh.e_phoff < p->p_offset + p->p_filesz) {
			phdr_addr = bias + p->p_vaddr +
				     (eh.e_phoff - p->p_offset);
			break;
		}
	}
	if (phdr_addr == 0)
		phdr_addr = bias + eh.e_phoff;

	out->bias = bias;
	out->entry = bias + eh.e_entry;
	out->phdr = phdr_addr;
	out->phent = eh.e_phentsize;
	out->phnum = eh.e_phnum;
	return 0;
}

static int copy_string_to_stack(const char *src, unsigned long *top,
				 unsigned long stack_base, char **out)
{
	char tmp[XYZ_PATH_MAX];
	size_t len = 0;
	int rc = xyz_read_cstr(getpid(), (unsigned long)src, tmp,
				sizeof(tmp), &len);
	if (rc < 0)
		return rc;
	if (*top < stack_base + 4096 + len + 1)
		return -E2BIG;
	*top -= len + 1;
	memcpy((void *)*top, tmp, len + 1);
	*out = (char *)*top;
	return 0;
}

static int copy_raw_string_to_stack(const char *src, unsigned long *top,
				     unsigned long stack_base, char **out)
{
	size_t len = strlen(src);
	if (*top < stack_base + 4096 + len + 1)
		return -E2BIG;
	*top -= len + 1;
	memcpy((void *)*top, src, len + 1);
	*out = (char *)*top;
	return 0;
}

int xyz_loader_prepare(const char *host_path, const char *guest_path,
			char *const argv[], char *const envp[],
			unsigned long *entry_out, unsigned long *sp_out)
{
	capture_auxv();
	capture_engine_maps();

	int envc = 0;
	while (envp && envp[envc] && envc < XYZ_MAX_ARGS - 1)
		envc++;

	const char *cur_host = host_path;
	const char *cur_guest = guest_path;
	char *const *cur_argv = argv;
	char *av_a[XYZ_MAX_ARGS];
	char *av_b[XYZ_MAX_ARGS];
	char **bufa = av_a;
	char **bufb = av_b;
	int depth = 0;

	for (;;) {
		int kind = xyz_inspect_exec(cur_host,
					     g_chain_interp[depth],
					     sizeof(g_chain_interp[depth]),
					     g_chain_arg[depth],
					     sizeof(g_chain_arg[depth]));
		if (kind != 1)
			break;
		if (depth >= 3)
			return -ELOOP;
		int rr = resolve_in_guest(g_chain_interp[depth],
					   g_chain_host[depth],
					   sizeof(g_chain_host[depth]));
		if (rr < 0)
			return rr;
		if (access(g_chain_host[depth], X_OK) != 0)
			return -errno;
		int n = 0;
		bufb[n++] = g_chain_interp[depth];
		if (g_chain_arg[depth][0])
			bufb[n++] = g_chain_arg[depth];
		bufb[n++] = (char *)cur_guest;
		for (int i = 1; cur_argv && cur_argv[i]; i++) {
			if (n >= XYZ_MAX_ARGS - 1)
				return -E2BIG;
			bufb[n++] = cur_argv[i];
		}
		bufb[n] = NULL;
		cur_argv = bufb;
		char **tmp = bufa;
		bufa = bufb;
		bufb = tmp;
		cur_guest = g_chain_interp[depth];
		cur_host = g_chain_host[depth];
		depth++;
	}

	int argc = 0;
	while (cur_argv && cur_argv[argc] && argc < XYZ_MAX_ARGS - 1)
		argc++;

	{
		int vfd = open(cur_host, O_RDONLY | O_CLOEXEC);
		if (vfd < 0)
			return -errno;
		Elf64_Ehdr veh;
		int vrc = pread_all(vfd, &veh, sizeof(veh), 0);
		close(vfd);
		if (vrc < 0)
			return -ENOEXEC;
		if (memcmp(veh.e_ident, ELFMAG, SELFMAG) != 0 ||
		    veh.e_ident[EI_CLASS] != ELFCLASS64 ||
		    (veh.e_type != ET_EXEC && veh.e_type != ET_DYN))
			return -ENOEXEC;
#if defined(__x86_64__)
		if (veh.e_machine != EM_X86_64)
			return -ENOEXEC;
#else
		if (veh.e_machine != EM_AARCH64)
			return -ENOEXEC;
#endif
	}

	unsigned long stack_size = XYZ_GUEST_STACK;
	void *stack = mmap(NULL, stack_size, PROT_READ | PROT_WRITE,
			    MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
	if (stack == MAP_FAILED)
		return -errno;
	unsigned long stack_base = (unsigned long)stack;
	unsigned long top = stack_base + stack_size;

	char *argv_copy[XYZ_MAX_ARGS];
	char *envp_copy[XYZ_MAX_ARGS];
	for (int i = 0; i < argc; i++) {
		int rc = copy_string_to_stack(cur_argv[i], &top, stack_base,
					       &argv_copy[i]);
		if (rc < 0)
			return rc;
	}
	argv_copy[argc] = NULL;
	for (int i = 0; i < envc; i++) {
		int rc = copy_string_to_stack(envp[i], &top, stack_base,
					       &envp_copy[i]);
		if (rc < 0)
			return rc;
	}
	envp_copy[envc] = NULL;

	char *execfn = NULL;
	int rc = copy_raw_string_to_stack(cur_guest, &top, stack_base,
					   &execfn);
	if (rc < 0)
		return rc;

	/* Copy AT_PLATFORM/AT_BASE_PLATFORM strings while engine memory is
	 * still addressable (it always is, but the guest stack is a stable
	 * location for them). */
	unmap_guest_ranges((unsigned long)&stack);

	struct elf_loaded main_elf;
	rc = map_elf(cur_host, &main_elf);
	if (rc < 0)
		return rc;

	struct elf_loaded interp_elf;
	int has_interp = 0;
	memset(&interp_elf, 0, sizeof(interp_elf));
	/* PT_INTERP is read from the main ELF's program headers. */
	{
		int fd = open(cur_host, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			return -errno;
		Elf64_Ehdr eh;
		if (pread_all(fd, &eh, sizeof(eh), 0) < 0) {
			close(fd);
			return -ENOEXEC;
		}
		Elf64_Phdr ph;
		const char *interp_name = NULL;
		char interp_buf[XYZ_PATH_MAX];
		for (int i = 0; i < eh.e_phnum; i++) {
			if (pread_all(fd, &ph, sizeof(ph),
				       (off_t)eh.e_phoff +
				       (off_t)i * sizeof(ph)) < 0) {
				close(fd);
				return -ENOEXEC;
			}
			if (ph.p_type == PT_INTERP && ph.p_filesz > 0) {
				size_t n = ph.p_filesz;
				if (n >= sizeof(interp_buf))
					n = sizeof(interp_buf) - 1;
				if (pread_all(fd, interp_buf, n,
					       (off_t)ph.p_offset) < 0) {
					close(fd);
					return -ENOEXEC;
				}
				interp_buf[n] = '\0';
				interp_name = interp_buf;
				break;
			}
		}
		if (interp_name) {
			char interp_host[XYZ_PATH_MAX];
			int rr = resolve_in_guest(interp_name, interp_host,
						   sizeof(interp_host));
			if (rr < 0) {
				close(fd);
				return rr;
			}
			if (access(interp_host, X_OK) != 0) {
				int err = -errno;
				close(fd);
				return err;
			}
			int rc2 = map_elf(interp_host, &interp_elf);
			if (rc2 < 0) {
				close(fd);
				return rc2;
			}
			has_interp = 1;
		}
		close(fd);
	}

	/* Track the new stack too. */
	add_guest_range(stack_base, stack_base + stack_size);

	char *self_guest = NULL;
	char canonical[XYZ_PATH_MAX];
	if (xyz_map_host_to_guest(cur_host, canonical,
				   sizeof(canonical)) == 0)
		self_guest = canonical;
	strcpy(xyz_self_exe_host, cur_host);
	strcpy(xyz_self_exe_guest, self_guest ? self_guest : cur_guest);

	unsigned long aux_type[XYZ_MAX_AUXV];
	unsigned long aux_val[XYZ_MAX_AUXV];
	int naux = 0;
	for (int i = 0; i < g_auxc; i++) {
		unsigned long t = g_auxv[i].type;
		unsigned long v = g_auxv[i].val;
		if (t == AT_PHDR || t == AT_PHENT || t == AT_PHNUM ||
		    t == AT_BASE || t == AT_ENTRY || t == AT_SECURE ||
		    t == AT_RANDOM || t == AT_EXECFN)
			continue;
		if (t == AT_PLATFORM || t == AT_BASE_PLATFORM) {
			char *cpy = NULL;
			if (copy_string_to_stack((const char *)v, &top,
						  stack_base, &cpy) == 0)
				v = (unsigned long)cpy;
		}
		if (naux < XYZ_MAX_AUXV - 8) {
			aux_type[naux] = t;
			aux_val[naux] = v;
			naux++;
		}
	}
	unsigned long rand_bytes_addr;
	if (top < stack_base + 4096 + 16)
		return -E2BIG;
	top -= 16;
	unsigned char *rb = (unsigned char *)top;
	for (int i = 0; i < 16; i++)
		rb[i] = (unsigned char)(0x5a ^ i);
	long gr = xyz_raw3(SYS_getrandom, (long)rb, 16, 0);
	if (gr != 16) {
		unsigned long seed = (unsigned long)getpid() ^
				      (unsigned long)&stack;
		for (int i = 0; i < 16; i++)
			rb[i] = (unsigned char)(seed >> (i * 3));
	}
	rand_bytes_addr = top;

	aux_type[naux] = AT_PHDR; aux_val[naux] = main_elf.phdr; naux++;
	aux_type[naux] = AT_PHENT; aux_val[naux] = main_elf.phent; naux++;
	aux_type[naux] = AT_PHNUM; aux_val[naux] = main_elf.phnum; naux++;
	aux_type[naux] = AT_BASE;
	aux_val[naux] = has_interp ? interp_elf.bias : 0;
	naux++;
	aux_type[naux] = AT_ENTRY; aux_val[naux] = main_elf.entry; naux++;
	aux_type[naux] = AT_SECURE; aux_val[naux] = 0; naux++;
	aux_type[naux] = AT_RANDOM; aux_val[naux] = rand_bytes_addr; naux++;
	aux_type[naux] = AT_EXECFN; aux_val[naux] = (unsigned long)execfn;
	naux++;

	unsigned long words = 1UL + (unsigned long)(argc + 1) +
			       (unsigned long)(envc + 1) +
			       2UL * (unsigned long)(naux + 1);
	if (top < stack_base + words * sizeof(unsigned long) + 4096)
		return -E2BIG;
	unsigned long sp = (top - words * sizeof(unsigned long)) & ~0xFUL;
	unsigned long *w = (unsigned long *)sp;
	*w++ = (unsigned long)argc;
	for (int i = 0; i < argc; i++)
		*w++ = (unsigned long)argv_copy[i];
	*w++ = 0;
	for (int i = 0; i < envc; i++)
		*w++ = (unsigned long)envp_copy[i];
	*w++ = 0;
	for (int i = 0; i < naux; i++) {
		*w++ = aux_type[i];
		*w++ = aux_val[i];
	}
	*w++ = 0;
	*w++ = 0;

	*entry_out = has_interp ? interp_elf.entry : main_elf.entry;
	*sp_out = sp;
	return 0;
}

int xyz_loader_exec(const char *host_path, const char *guest_path,
		     char *const argv[], char *const envp[])
{
	unsigned long entry = 0, sp = 0;
	int rc = xyz_loader_prepare(host_path, guest_path, argv, envp,
				     &entry, &sp);
	if (rc < 0)
		return rc;
	xyz_jump_to_guest(entry, sp);
}

void xyz_jump_to_guest(unsigned long entry, unsigned long sp)
{
#if defined(__x86_64__)
	__asm__ volatile(
		"mov %1, %%rsp\n\t"
		"xor %%rbx, %%rbx\n\t"
		"xor %%rcx, %%rcx\n\t"
		"xor %%rdx, %%rdx\n\t"
		"xor %%rsi, %%rsi\n\t"
		"xor %%rdi, %%rdi\n\t"
		"xor %%rbp, %%rbp\n\t"
		"xor %%r8, %%r8\n\t"
		"xor %%r9, %%r9\n\t"
		"xor %%r10, %%r10\n\t"
		"xor %%r11, %%r11\n\t"
		"xor %%r12, %%r12\n\t"
		"xor %%r13, %%r13\n\t"
		"xor %%r14, %%r14\n\t"
		"xor %%r15, %%r15\n\t"
		"jmp *%0\n\t"
		:
		: "a"(entry), "r"(sp)
		: "memory");
#else
	register unsigned long entry_reg __asm__("x16") = entry;
	register unsigned long sp_reg __asm__("x17") = sp;
	__asm__ volatile(
		"mov sp, %1\n\t"
		"mov x0, xzr\n\t"
		"mov x1, xzr\n\t"
		"mov x2, xzr\n\t"
		"mov x3, xzr\n\t"
		"mov x4, xzr\n\t"
		"mov x5, xzr\n\t"
		"mov x6, xzr\n\t"
		"mov x7, xzr\n\t"
		"mov x8, xzr\n\t"
		"mov x9, xzr\n\t"
		"mov x10, xzr\n\t"
		"mov x11, xzr\n\t"
		"mov x12, xzr\n\t"
		"mov x13, xzr\n\t"
		"mov x14, xzr\n\t"
		"mov x15, xzr\n\t"
		"mov x17, xzr\n\t"
		"mov x18, xzr\n\t"
		"mov x19, xzr\n\t"
		"mov x20, xzr\n\t"
		"mov x21, xzr\n\t"
		"mov x22, xzr\n\t"
		"mov x23, xzr\n\t"
		"mov x24, xzr\n\t"
		"mov x25, xzr\n\t"
		"mov x26, xzr\n\t"
		"mov x27, xzr\n\t"
		"mov x28, xzr\n\t"
		"mov x29, xzr\n\t"
		"mov x30, xzr\n\t"
		"br %0\n\t"
		:
		: "r"(entry_reg), "r"(sp_reg)
		: "memory");
#endif
	__builtin_unreachable();
}

#else /* 32-bit ABIs keep using the ptrace engine */

int xyz_loader_prepare(const char *host_path, const char *guest_path,
			char *const argv[], char *const envp[],
			unsigned long *entry_out, unsigned long *sp_out)
{
	(void)host_path; (void)guest_path; (void)argv; (void)envp;
	(void)entry_out; (void)sp_out;
	return -ENOSYS;
}

int xyz_loader_exec(const char *host_path, const char *guest_path,
		     char *const argv[], char *const envp[])
{
	(void)host_path; (void)guest_path; (void)argv; (void)envp;
	return -ENOSYS;
}

void xyz_jump_to_guest(unsigned long entry, unsigned long sp)
{
	(void)entry; (void)sp;
	__builtin_unreachable();
}

#endif
