#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdint.h>
__attribute__((noinline)) int target(void) { return 7; }
int main(int argc, char **argv) {
    if (argc > 1) { printf("textmod=%d\n", target()); return 0; }
    unsigned long page = (unsigned long)sysconf(_SC_PAGESIZE);
    unsigned long addr = (unsigned long)&target & ~(page - 1);
    if (mprotect((void *)addr, page, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return 2;
#if defined(__x86_64__) || defined(__i386__)
    *(volatile unsigned char *)&target = 0xcc;
#elif defined(__aarch64__)
    *(volatile uint32_t *)&target = 0xd4200000;
#elif defined(__arm__)
    *(volatile uint32_t *)&target = 0xe7f000f0;
#endif
    if (mprotect((void *)addr, page, PROT_READ | PROT_EXEC) != 0) return 3;
    char *av[] = { argv[0], (char *)"child", NULL };
    execv(argv[0], av);
    return 4;
}
