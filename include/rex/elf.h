#pragma once

#include <rex/types.h>

#define ELF_MAGIC0       0x7FU
#define ELF_MAGIC1       'E'
#define ELF_MAGIC2       'L'
#define ELF_MAGIC3       'F'
#define ELFCLASS64       2U
#define ELFDATA2LSB      1U
#define EV_CURRENT       1U
#define ET_EXEC          2U
#define ET_DYN           3U
#define EM_X86_64        62U
#define EM_AARCH64       183U
#define PT_LOAD          1U

#define PF_X             (1U << 0)
#define PF_W             (1U << 1)
#define PF_R             (1U << 2)

#define ELF_MAX_FRAMES   16U

typedef struct __attribute__((packed)) elf64_ehdr {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} elf64_ehdr_t;

typedef struct __attribute__((packed)) elf64_phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} elf64_phdr_t;

typedef struct elf_info {
    uint16_t machine;
    uint16_t phnum;
    uint64_t entry;
    uint32_t load_segments;
    uint64_t total_memsz;
} elf_info_t;

typedef struct elf_loaded {
    uintptr_t entry_addr;
    uintptr_t frames[ELF_MAX_FRAMES];
    size_t    frame_count;
    uint64_t  total_memsz;
} elf_loaded_t;

bool        elf_validate(const void *image, size_t size, elf_info_t *out);
bool        elf_load(const void *image, size_t size, elf_loaded_t *out);
void        elf_unload(elf_loaded_t *loaded);
const void *elf_get_builtin_sample(size_t *out_size);
