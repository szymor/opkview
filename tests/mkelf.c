/* Writes a tiny little-endian MIPS ELF file for the tests:
 * mkelf OUT mips32|mips32r2 hard|soft uclibc|musl|none [LIBRARY...] */
#include <elf.h>
#include <stdio.h>
#include <string.h>

#define BASE 0x400000

int main(int argc, char **argv)
{
	static unsigned char f[4096];
	const char *interp = !strcmp(argv[4], "uclibc") ? "/lib/ld-uClibc.so.0" :
		!strcmp(argv[4], "musl") ? "/lib/ld-musl-mipsel.so.1" : NULL;
	Elf32_Ehdr *h = (void *)f;
	Elf32_Phdr *p = (void *)(f + 64);
	Elf32_Dyn *d = (void *)(f + 512);
	unsigned str = 1025;
	int n = 0, k = 0;

	memcpy(h->e_ident, ELFMAG, 4);
	h->e_ident[4] = h->e_ident[5] = h->e_ident[6] = 1;
	h->e_type = interp ? ET_EXEC : ET_DYN;
	h->e_machine = EM_MIPS;
	h->e_version = 1;
	h->e_flags = (!strcmp(argv[2], "mips32r2") ? 0x70000000u : 0x50000000u) | 0x1007;
	h->e_phoff = 64;
	h->e_ehsize = sizeof *h;
	h->e_phentsize = sizeof *p;

	p[n++] = (Elf32_Phdr){ PT_LOAD, 0, BASE, BASE, sizeof f, sizeof f, 5, 0x1000 };
	p[n++] = (Elf32_Phdr){ PT_DYNAMIC, 512, BASE + 512, BASE + 512, 512, 512, 4, 4 };
	p[n++] = (Elf32_Phdr){ 0x70000003, 448, BASE + 448, BASE + 448, 24, 24, 4, 8 };
	f[448 + 7] = !strcmp(argv[3], "soft") ? 3 : 1;
	if (interp) {
		p[n++] = (Elf32_Phdr){ PT_INTERP, 384, BASE + 384, BASE + 384, 32, 32, 4, 1 };
		strcpy((char *)f + 384, interp);
	}
	h->e_phnum = n;
	for (int i = 5; i < argc; i++) {
		d[k++] = (Elf32_Dyn){ DT_NEEDED, { str - 1024 } };
		strcpy((char *)f + str, argv[i]);
		str += strlen(argv[i]) + 1;
	}
	d[k++] = (Elf32_Dyn){ DT_STRTAB, { BASE + 1024 } };

	FILE *o = fopen(argv[1], "wb");
	return !o || fwrite(f, 1, sizeof f, o) != sizeof f || fclose(o);
}
