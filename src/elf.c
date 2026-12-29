/*
 * Executable inspection for execve rewriting.
 *
 * On Linux the kernel resolves a script's #! interpreter and an ELF's
 * PT_INTERP in the real (host) root namespace, bypassing an unprivileged
 * path translator.  xyzroot inspects the already translated target and
 * rewrites the exec into either the interpreter or the dynamic loader,
 * which is the same thing the kernel would have done after re-rooting.
 */
#include "xyzroot.h"

#include <elf.h>
#include <sys/stat.h>

static int read_full(int fd, void *buf, size_t len, off_t off)
{
	size_t done = 0;
	while (done < len) {
		ssize_t n = pread(fd, (char *)buf + done, len - done, off + (off_t)done);
		if (n <= 0)
			return -1;
		done += (size_t)n;
	}
	return 0;
}

static int parse_shebang(const char *line, size_t len, char *interp,
			  size_t interp_cap, char *arg, size_t arg_cap)
{
	size_t i = 2;	/* skip "#!" */
	while (i < len && (line[i] == ' ' || line[i] == '\t'))
		i++;
	size_t start = i;
	while (i < len && line[i] != ' ' && line[i] != '\t' &&
	       line[i] != '\n' && line[i] != '\r')
		i++;
	size_t n = i - start;
	if (n == 0 || n >= interp_cap)
		return -1;
	memcpy(interp, line + start, n);
	interp[n] = '\0';

	while (i < len && (line[i] == ' ' || line[i] == '\t'))
		i++;
	size_t a_start = i;
	while (i < len && line[i] != '\n' && line[i] != '\r')
		i++;
	size_t a_len = i - a_start;
	while (a_len > 0 && (line[a_start + a_len - 1] == ' ' ||
			      line[a_start + a_len - 1] == '\t'))
		a_len--;
	if (a_len >= arg_cap)
		a_len = arg_cap - 1;
	if (arg && arg_cap) {
		memcpy(arg, line + a_start, a_len);
		arg[a_len] = '\0';
	}
	return 0;
}

int xyz_inspect_exec(const char *host_path, char *interp, size_t interp_cap,
		      char *script_arg, size_t script_arg_cap)
{
	int fd = open(host_path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;

	unsigned char hdr[512];
	ssize_t got = pread(fd, hdr, sizeof(hdr), 0);
	int result = 0;

	if (got >= 2 && hdr[0] == '#' && hdr[1] == '!') {
		/* The shebang line is bounded by the buffer; that is plenty. */
		size_t len = (size_t)got;
		size_t line_len = 0;
		while (line_len < len && hdr[line_len] != '\n')
			line_len++;
		if (parse_shebang((const char *)hdr, line_len, interp,
				   interp_cap, script_arg, script_arg_cap) == 0)
			result = 1;
	} else if (got >= 52 && hdr[0] == 0x7f && hdr[1] == 'E' &&
		   hdr[2] == 'L' && hdr[3] == 'F' && hdr[5] == 1) {
		int elf64 = hdr[4] == 2;
		uint64_t phoff;
		uint16_t phentsize, phnum;
		if (elf64) {
			if (got < 64)
				goto out;
			memcpy(&phoff, hdr + 32, 8);
			memcpy(&phentsize, hdr + 54, 2);
			memcpy(&phnum, hdr + 56, 2);
		} else {
			uint32_t p32;
			memcpy(&p32, hdr + 28, 4);
			phoff = p32;
			memcpy(&phentsize, hdr + 42, 2);
			memcpy(&phnum, hdr + 44, 2);
		}
		uint16_t min_ent = elf64 ? sizeof(Elf64_Phdr) : sizeof(Elf32_Phdr);
		if (phentsize < min_ent || phnum == 0 || phnum > 4096)
			goto out;
		size_t table_len = (size_t)phentsize * phnum;
		if (table_len > 1024 * 1024)
			goto out;
		unsigned char *table = malloc(table_len);
		if (!table)
			goto out;
		if (read_full(fd, table, table_len, (off_t)phoff) == 0) {
			for (uint16_t i = 0; i < phnum; i++) {
				unsigned char *ph = table + (size_t)i * phentsize;
				uint32_t type;
				memcpy(&type, ph, 4);
				if (type != PT_INTERP)
					continue;
				uint64_t off, filesz;
				if (elf64) {
					memcpy(&off, ph + 8, 8);
					memcpy(&filesz, ph + 32, 8);
				} else {
					uint32_t o32, s32;
					memcpy(&o32, ph + 4, 4);
					memcpy(&s32, ph + 16, 4);
					off = o32;
					filesz = s32;
				}
				if (filesz == 0 || filesz >= interp_cap)
					filesz = interp_cap - 1;
				if (filesz > 0 &&
				    read_full(fd, interp, (size_t)filesz,
					      (off_t)off) == 0) {
					interp[filesz] = '\0';
					result = 2;
				}
				break;
			}
		}
		free(table);
	}

out:
	close(fd);
	return result;
}
