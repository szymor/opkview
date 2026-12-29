/* The few ELF constants we need; Windows has no <elf.h>. */
#pragma once
enum { ET_EXEC = 2, ET_DYN = 3 };
enum { PT_LOAD = 1, PT_DYNAMIC = 2, PT_INTERP = 3, PT_MIPS_ABIFLAGS = 0x70000003 };
enum { DT_NULL = 0, DT_NEEDED = 1, DT_STRTAB = 5 };
enum { EM_386 = 3, EM_MIPS = 8, EM_PPC = 20, EM_ARM = 40, EM_X86_64 = 62, EM_AARCH64 = 183, EM_RISCV = 243 };
