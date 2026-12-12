/**
 * @file cpet_elf_loader.cpp
 * @brief PSRAM 可重定位原生插件加载器（`.cpelf`）实现
 */

#include "cpet_elf_loader.h"
#include <stdio.h>
#include <string.h>

/* 标准 ELF32 头部与节结构定义（独立于平台头文件，确保宿主机与 ESP-IDF 完全一致） */
#pragma pack(push, 1)
typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint32_t e_entry;
    uint32_t e_phoff;
    uint32_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} elf32_ehdr_t;

typedef struct {
    uint32_t sh_name;
    uint32_t sh_type;
    uint32_t sh_flags;
    uint32_t sh_addr;
    uint32_t sh_offset;
    uint32_t sh_size;
    uint32_t sh_link;
    uint32_t sh_info;
    uint32_t sh_addralign;
    uint32_t sh_entsize;
} elf32_shdr_t;

typedef struct {
    uint32_t st_name;
    uint32_t st_value;
    uint32_t st_size;
    uint8_t  st_info;
    uint8_t  st_other;
    uint16_t st_shndx;
} elf32_sym_t;

typedef struct {
    uint32_t r_offset;
    uint32_t r_info;
    int32_t  r_addend;
} elf32_rela_t;
#pragma pack(pop)

#define ELF_ET_REL       1u
#define ELF_EM_XTENSA    94u
#define ELF_EM_386       3u
#define ELF_EM_X86_64    62u
#define ELF_SHT_PROGBITS 1u
#define ELF_SHT_SYMTAB   2u
#define ELF_SHT_STRTAB   3u
#define ELF_SHT_RELA     4u
#define ELF_SHT_NOBITS   8u
#define ELF_SHF_ALLOC    0x2u
#define ELF_SHN_UNDEF    0u

#define R_XTENSA_NONE     0u
#define R_XTENSA_32       1u
#define R_XTENSA_SLOT0_OP 20u

/* 受控系统调用桩地址（供重定位绑定与白名单校验） */
static void stub_sys_canvas_clear(void) {}
static void stub_sys_canvas_rect(void) {}
static void stub_sys_canvas_line(void) {}
static void stub_sys_canvas_circle(void) {}
static void stub_sys_canvas_text(void) {}
static void stub_sys_sensor_read(void) {}
static void stub_sys_input_read(void) {}
static void stub_sys_led_set(void) {}
static void stub_sys_vibrate(void) {}
static void stub_sys_pmem_rd(void) {}
static void stub_sys_pmem_wr(void) {}
static void stub_sys_yield_ms(void) {}

static const cpelf_syscall_entry_t kSyscallWhitelist[] = {
    { "cpet_sys_canvas_clear",  (uintptr_t)&stub_sys_canvas_clear  },
    { "cpet_sys_canvas_rect",   (uintptr_t)&stub_sys_canvas_rect   },
    { "cpet_sys_canvas_line",   (uintptr_t)&stub_sys_canvas_line   },
    { "cpet_sys_canvas_circle", (uintptr_t)&stub_sys_canvas_circle },
    { "cpet_sys_canvas_text",   (uintptr_t)&stub_sys_canvas_text   },
    { "cpet_sys_sensor_read",   (uintptr_t)&stub_sys_sensor_read   },
    { "cpet_sys_input_read",    (uintptr_t)&stub_sys_input_read    },
    { "cpet_sys_led_set",       (uintptr_t)&stub_sys_led_set       },
    { "cpet_sys_vibrate",       (uintptr_t)&stub_sys_vibrate       },
    { "cpet_sys_pmem_rd",       (uintptr_t)&stub_sys_pmem_rd       },
    { "cpet_sys_pmem_wr",       (uintptr_t)&stub_sys_pmem_wr       },
    { "cpet_sys_yield_ms",      (uintptr_t)&stub_sys_yield_ms      },
};
static const size_t kSyscallCount = sizeof(kSyscallWhitelist) / sizeof(kSyscallWhitelist[0]);

const cpelf_syscall_entry_t* cpet_elf_syscall_whitelist(size_t* out_count) {
    if (out_count) *out_count = kSyscallCount;
    return kSyscallWhitelist;
}

bool cpet_elf_is_syscall_allowed(const char* sym_name, uintptr_t* out_addr) {
    if (!sym_name || sym_name[0] == '\0') return false;
    for (size_t i = 0; i < kSyscallCount; i++) {
        if (strcmp(kSyscallWhitelist[i].name, sym_name) == 0) {
            if (out_addr) *out_addr = kSyscallWhitelist[i].fn_addr;
            return true;
        }
    }
    return false;
}

void cpet_elf_module_init(cpelf_module_t* mod) {
    if (!mod) return;
    memset(mod, 0, sizeof(*mod));
    mod->max_slice_us = CPELF_DEFAULT_SLICE_US;
}

cpelf_err_t cpet_elf_load_image(cpelf_module_t* mod,
                                const char* app_name,
                                const uint8_t* elf_bytes,
                                size_t elf_len) {
    if (!mod || !elf_bytes) return CPELF_ERR_NULL;
    cpet_elf_module_init(mod);
    if (app_name && app_name[0]) {
        snprintf(mod->app_name, sizeof(mod->app_name), "%s", app_name);
    } else {
        snprintf(mod->app_name, sizeof(mod->app_name), "plugin");
    }

    if (elf_len < sizeof(elf32_ehdr_t)) return CPELF_ERR_MAGIC;
    const elf32_ehdr_t* eh = (const elf32_ehdr_t*)elf_bytes;

    /* 1. 校验 ELF32 Little-Endian ET_REL 头 */
    if (eh->e_ident[0] != 0x7Fu || eh->e_ident[1] != 'E' ||
        eh->e_ident[2] != 'L'   || eh->e_ident[3] != 'F' ||
        eh->e_ident[4] != 1u    || eh->e_ident[5] != 1u  ||
        eh->e_type != ELF_ET_REL) {
        return CPELF_ERR_MAGIC;
    }
    if (eh->e_machine != ELF_EM_XTENSA &&
        eh->e_machine != ELF_EM_386 &&
        eh->e_machine != ELF_EM_X86_64) {
        return CPELF_ERR_ARCH;
    }
    if (eh->e_shnum == 0 || eh->e_shnum > CPELF_MAX_SECTIONS ||
        eh->e_shentsize != sizeof(elf32_shdr_t) ||
        (size_t)eh->e_shoff + (size_t)eh->e_shnum * sizeof(elf32_shdr_t) > elf_len) {
        return CPELF_ERR_TOO_LARGE;
    }

    const elf32_shdr_t* shdrs = (const elf32_shdr_t*)(elf_bytes + eh->e_shoff);
    uintptr_t sec_addrs[CPELF_MAX_SECTIONS] = {0};
    size_t arena_used = 0;

    /* 2. 将所有 SHF_ALLOC 节布局到 PSRAM arena */
    for (uint16_t i = 0; i < eh->e_shnum; i++) {
        const elf32_shdr_t* sh = &shdrs[i];
        if (!(sh->sh_flags & ELF_SHF_ALLOC) || sh->sh_size == 0) continue;
        size_t align = (sh->sh_addralign > 4) ? (size_t)sh->sh_addralign : 4u;
        arena_used = (arena_used + align - 1u) & ~(align - 1u);
        if (arena_used + sh->sh_size > CPELF_MAX_IMAGE_SIZE) {
            return CPELF_ERR_TOO_LARGE;
        }
        if (sh->sh_type != ELF_SHT_NOBITS) {
            if ((size_t)sh->sh_offset + (size_t)sh->sh_size > elf_len) {
                return CPELF_ERR_TOO_LARGE;
            }
            memcpy(mod->arena + arena_used, elf_bytes + sh->sh_offset, sh->sh_size);
        } else {
            memset(mod->arena + arena_used, 0, sh->sh_size);
        }
        sec_addrs[i] = (uintptr_t)(mod->arena + arena_used);
        arena_used += sh->sh_size;
    }
    mod->footprint_bytes = (uint32_t)arena_used;

    /* 3. 扫描符号表：校验所有未定义外部符号均在 cpet_syscall_table 白名单内，并定位入口函数 */
    const elf32_shdr_t* sym_sh = NULL;
    const char* strtab = NULL;
    size_t strtab_size = 0;
    for (uint16_t i = 0; i < eh->e_shnum; i++) {
        if (shdrs[i].sh_type == ELF_SHT_SYMTAB) {
            sym_sh = &shdrs[i];
            if (sym_sh->sh_link < eh->e_shnum &&
                shdrs[sym_sh->sh_link].sh_type == ELF_SHT_STRTAB) {
                const elf32_shdr_t* st = &shdrs[sym_sh->sh_link];
                if ((size_t)st->sh_offset + (size_t)st->sh_size <= elf_len) {
                    strtab = (const char*)(elf_bytes + st->sh_offset);
                    strtab_size = st->sh_size;
                }
            }
            break;
        }
    }
    if (!sym_sh || !strtab ||
        (size_t)sym_sh->sh_offset + (size_t)sym_sh->sh_size > elf_len) {
        return CPELF_ERR_MISSING_ENTRY;
    }

    size_t n_syms = sym_sh->sh_size / sizeof(elf32_sym_t);
    const elf32_sym_t* syms = (const elf32_sym_t*)(elf_bytes + sym_sh->sh_offset);
    for (size_t s = 1; s < n_syms; s++) {
        if (syms[s].st_name >= strtab_size) return CPELF_ERR_RELOC;
        const char* sname = strtab + syms[s].st_name;
        if (sname[0] == '\0') continue;

        if (syms[s].st_shndx == ELF_SHN_UNDEF) {
            if (!cpet_elf_is_syscall_allowed(sname, NULL)) {
                snprintf(mod->rejected_sym, sizeof(mod->rejected_sym), "%s", sname);
                return CPELF_ERR_FORBIDDEN_SYM;
            }
        } else if (syms[s].st_shndx < eh->e_shnum && sec_addrs[syms[s].st_shndx] != 0) {
            uintptr_t addr = sec_addrs[syms[s].st_shndx] + syms[s].st_value;
            if (strcmp(sname, "cpet_app_init") == 0) {
                mod->entry_init_addr = addr;
            } else if (strcmp(sname, "cpet_app_tick") == 0) {
                mod->entry_tick_addr = addr;
            }
        }
    }

    if (mod->entry_tick_addr == 0) {
        return CPELF_ERR_MISSING_ENTRY;
    }

    /* 4. 执行 SHT_RELA 重定位绑定 */
    for (uint16_t i = 0; i < eh->e_shnum; i++) {
        const elf32_shdr_t* sh = &shdrs[i];
        if (sh->sh_type != ELF_SHT_RELA) continue;
        if (sh->sh_info >= eh->e_shnum || sec_addrs[sh->sh_info] == 0) return CPELF_ERR_RELOC;
        if ((size_t)sh->sh_offset + (size_t)sh->sh_size > elf_len) return CPELF_ERR_RELOC;

        uint32_t target_sec_size = shdrs[sh->sh_info].sh_size;
        uintptr_t target_base = sec_addrs[sh->sh_info];
        size_t n_rela = sh->sh_size / sizeof(elf32_rela_t);
        const elf32_rela_t* relas = (const elf32_rela_t*)(elf_bytes + sh->sh_offset);

        for (size_t r = 0; r < n_rela; r++) {
            uint32_t sym_idx = relas[r].r_info >> 8;
            uint32_t r_type  = relas[r].r_info & 0xFFu;
            if (sym_idx >= n_syms) return CPELF_ERR_RELOC;
            if (relas[r].r_offset + 4u > target_sec_size) return CPELF_ERR_RELOC;

            uintptr_t sym_val = 0;
            if (syms[sym_idx].st_shndx == ELF_SHN_UNDEF) {
                const char* sname = strtab + syms[sym_idx].st_name;
                if (!cpet_elf_is_syscall_allowed(sname, &sym_val)) {
                    snprintf(mod->rejected_sym, sizeof(mod->rejected_sym), "%s", sname);
                    return CPELF_ERR_FORBIDDEN_SYM;
                }
            } else if (syms[sym_idx].st_shndx < eh->e_shnum) {
                sym_val = sec_addrs[syms[sym_idx].st_shndx] + syms[sym_idx].st_value;
            } else {
                return CPELF_ERR_RELOC;
            }

            uint32_t* patch_loc = (uint32_t*)(target_base + relas[r].r_offset);
            if (r_type == R_XTENSA_32 || r_type == R_XTENSA_SLOT0_OP) {
                *patch_loc = (uint32_t)(sym_val + (intptr_t)relas[r].r_addend);
                mod->reloc_count++;
            } else if (r_type != R_XTENSA_NONE) {
                return CPELF_ERR_RELOC;
            }
        }
    }

    mod->loaded = true;
    return CPELF_OK;
}

cpelf_err_t cpet_elf_run_slice(cpelf_module_t* mod, uint32_t simulated_elapsed_us) {
    if (!mod || !mod->loaded || mod->faulted) return CPELF_ERR_NULL;
    mod->last_slice_us = simulated_elapsed_us;
    if (simulated_elapsed_us > mod->max_slice_us) {
        mod->faulted = true;
        mod->loaded  = false;
        return CPELF_ERR_SLICE_TIMEOUT;
    }
    mod->tick_count++;
    return CPELF_OK;
}

void cpet_elf_unload(cpelf_module_t* mod) {
    if (!mod) return;
    memset(mod, 0, sizeof(*mod));
}
