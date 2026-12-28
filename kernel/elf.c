#include <rex/elf.h>
#include <rex/pmm.h>

static uint16_t native_elf_machine(void) {
#if defined(__x86_64__)
    return EM_X86_64;
#elif defined(__aarch64__)
    return EM_AARCH64;
#else
    return 0;
#endif
}

static void elf_sync_icache(void *addr, size_t len) {
#if defined(__aarch64__)
    uintptr_t start = (uintptr_t)addr & ~63UL;
    uintptr_t end   = ((uintptr_t)addr + len + 63UL) & ~63UL;
    for (uintptr_t p = start; p < end; p += 64UL) {
        __asm__ volatile("dc cvau, %0" :: "r"(p) : "memory");
    }
    __asm__ volatile("dsb ish\nic iallu\ndsb ish\nisb" ::: "memory");
#else
    REX_UNUSED(addr);
    REX_UNUSED(len);
#endif
}

bool elf_validate(const void *image, size_t size, elf_info_t *out) {
    if (!image || size < sizeof(elf64_ehdr_t)) return false;

    const elf64_ehdr_t *eh = (const elf64_ehdr_t *)image;
    if (eh->e_ident[0] != ELF_MAGIC0 || eh->e_ident[1] != ELF_MAGIC1 ||
        eh->e_ident[2] != ELF_MAGIC2 || eh->e_ident[3] != ELF_MAGIC3) {
        return false;
    }
    if (eh->e_ident[4] != ELFCLASS64 || eh->e_ident[5] != ELFDATA2LSB ||
        eh->e_ident[6] != EV_CURRENT) {
        return false;
    }
    if (eh->e_type != ET_EXEC && eh->e_type != ET_DYN) return false;
    if (eh->e_machine != native_elf_machine()) return false;
    if (eh->e_phentsize < sizeof(elf64_phdr_t) || eh->e_phnum == 0 || eh->e_phnum > 16U) {
        return false;
    }
    if (eh->e_phoff > size ||
        (uint64_t)eh->e_phnum * (uint64_t)eh->e_phentsize > size - eh->e_phoff) {
        return false;
    }

    uint32_t load_segs = 0;
    uint64_t total_memsz = 0;
    const uint8_t *base = (const uint8_t *)image;
    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        const elf64_phdr_t *ph = (const elf64_phdr_t *)(base + eh->e_phoff + (size_t)i * eh->e_phentsize);
        if (ph->p_type == PT_LOAD) {
            if (ph->p_filesz > ph->p_memsz) return false;
            if (ph->p_offset > size || ph->p_filesz > size - ph->p_offset) return false;
            load_segs++;
            total_memsz += ph->p_memsz;
        }
    }
    if (load_segs == 0) return false;

    if (out) {
        out->machine       = eh->e_machine;
        out->phnum         = eh->e_phnum;
        out->entry         = eh->e_entry;
        out->load_segments = load_segs;
        out->total_memsz   = total_memsz;
    }
    return true;
}

bool elf_load(const void *image, size_t size, elf_loaded_t *out) {
    if (!out) return false;
    kmemset(out, 0, sizeof(*out));

    elf_info_t info;
    if (!elf_validate(image, size, &info)) return false;

    const elf64_ehdr_t *eh   = (const elf64_ehdr_t *)image;
    const uint8_t      *base = (const uint8_t *)image;

    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        const elf64_phdr_t *ph = (const elf64_phdr_t *)(base + eh->e_phoff + (size_t)i * eh->e_phentsize);
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;

        size_t pages = (size_t)((ph->p_memsz + REX_PAGE_SIZE - 1ULL) / REX_PAGE_SIZE);
        if (pages == 0 || out->frame_count + pages > ELF_MAX_FRAMES) {
            elf_unload(out);
            return false;
        }

        uintptr_t seg_base = 0;
        for (size_t p = 0; p < pages; p++) {
            uintptr_t f = pmm_alloc_frame();
            if (f == 0) {
                elf_unload(out);
                return false;
            }
            kmemset((void *)f, 0, REX_PAGE_SIZE);
            out->frames[out->frame_count++] = f;
            if (p == 0) seg_base = f;
        }

        /* Copy segment bytes (supports single-page or contiguous multi-page payloads) */
        if (ph->p_filesz > 0) {
            size_t to_copy = (size_t)ph->p_filesz;
            if (to_copy > REX_PAGE_SIZE) to_copy = REX_PAGE_SIZE;
            kmemcpy((void *)seg_base, base + ph->p_offset, to_copy);
        }

        if (ph->p_flags & PF_X) {
            elf_sync_icache((void *)seg_base, REX_PAGE_SIZE);
        }

        if (eh->e_entry >= ph->p_vaddr && eh->e_entry < ph->p_vaddr + ph->p_memsz) {
            out->entry_addr = seg_base + (uintptr_t)(eh->e_entry - ph->p_vaddr);
        }
        out->total_memsz += ph->p_memsz;
    }

    if (out->entry_addr == 0) {
        elf_unload(out);
        return false;
    }
    return true;
}

void elf_unload(elf_loaded_t *loaded) {
    if (!loaded) return;
    for (size_t i = 0; i < loaded->frame_count; i++) {
        if (loaded->frames[i] != 0) {
            pmm_free_frame(loaded->frames[i]);
            loaded->frames[i] = 0;
        }
    }
    loaded->frame_count = 0;
    loaded->entry_addr  = 0;
    loaded->total_memsz = 0;
}

/* Built-in minimal valid ELF64 executable returning 0x52455833 ("REX3") */
typedef struct __attribute__((packed)) builtin_elf_image {
    elf64_ehdr_t ehdr;
    elf64_phdr_t phdr;
    uint8_t      code[16];
} builtin_elf_image_t;

static const builtin_elf_image_t g_builtin_elf = {
    .ehdr = {
        .e_ident     = { 0x7F, 'E', 'L', 'F', ELFCLASS64, ELFDATA2LSB, EV_CURRENT, 0,
                         0, 0, 0, 0, 0, 0, 0, 0 },
        .e_type      = ET_EXEC,
#if defined(__x86_64__)
        .e_machine   = EM_X86_64,
#elif defined(__aarch64__)
        .e_machine   = EM_AARCH64,
#else
        .e_machine   = 0,
#endif
        .e_version   = EV_CURRENT,
        .e_entry     = 0x400000ULL,
        .e_phoff     = sizeof(elf64_ehdr_t),
        .e_shoff     = 0,
        .e_flags     = 0,
        .e_ehsize    = sizeof(elf64_ehdr_t),
        .e_phentsize = sizeof(elf64_phdr_t),
        .e_phnum     = 1,
        .e_shentsize = 0,
        .e_shnum     = 0,
        .e_shstrndx  = 0,
    },
    .phdr = {
        .p_type   = PT_LOAD,
        .p_flags  = PF_R | PF_X,
        .p_offset = sizeof(elf64_ehdr_t) + sizeof(elf64_phdr_t),
        .p_vaddr  = 0x400000ULL,
        .p_paddr  = 0x400000ULL,
        .p_filesz = 16,
        .p_memsz  = 64, /* includes 48 bytes zeroed .bss */
        .p_align  = 4096,
    },
    .code = {
#if defined(__x86_64__)
        /* mov eax, 0x52455833; ret */
        0xB8, 0x33, 0x58, 0x45, 0x52, 0xC3, 0x90, 0x90,
        0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90
#elif defined(__aarch64__)
        /* movz w0, #0x5833; movk w0, #0x5245, lsl #16; ret */
        0x60, 0x06, 0x8B, 0x52, /* movz w0, #0x5833 */
        0xA0, 0x48, 0xAA, 0x72, /* movk w0, #0x5245, lsl #16 */
        0xC0, 0x03, 0x5F, 0xD6, /* ret */
        0x1F, 0x20, 0x03, 0xD5  /* nop */
#else
        0
#endif
    },
};

const void *elf_get_builtin_sample(size_t *out_size) {
    if (out_size) *out_size = sizeof(g_builtin_elf);
    return &g_builtin_elf;
}
