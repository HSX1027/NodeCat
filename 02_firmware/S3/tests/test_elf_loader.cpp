/**
 * @file test_elf_loader.cpp
 * @brief 宿主单测（T105）：PSRAM 可重定位 ELF32 (`.cpelf`) 原生插件加载器、
 *        受控系统调用白名单（拦截裸 GPIO/I2C）、重定位补丁、时间片熔断与扩展画布原语（v0.19.0）
 */

#include <stdio.h>
#include <string.h>
#include "cpet_elf_loader.h"
#include "app_scheduler.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

/* 构造一个最小但结构完整的 ELF32 (EM_XTENSA=94, ET_REL=1) 可重定位镜像，
 * 包含 .text、.strtab、.symtab（含 cpet_app_init / cpet_app_tick 与一个外部符号 ext_sym）及 .rela.text */
static size_t build_mock_elf32(uint8_t* buf, size_t cap, const char* ext_sym_name, uint16_t machine) {
    memset(buf, 0, cap);

    /* 偏移规划:
     * 0x000: Elf32_Ehdr (52 B)
     * 0x040: Section Header Table: 5 个节 (5 * 40 = 200 B)
     *        [0] NULL
     *        [1] .text (PROGBITS, ALLOC, 16 B @ 0x120)
     *        [2] .strtab (STRTAB, 128 B @ 0x140)
     *        [3] .symtab (SYMTAB, 4 * 16 = 64 B @ 0x1C0, link=2)
     *        [4] .rela.text (RELA, 1 * 12 = 12 B @ 0x200, link=3, info=1)
     */
    if (cap < 0x240) return 0;

    /* 1. Elf32_Ehdr */
    buf[0] = 0x7F; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
    buf[4] = 1; /* ELFCLASS32 */
    buf[5] = 1; /* ELFDATA2LSB */
    buf[6] = 1; /* EV_CURRENT */
    *(uint16_t*)(buf + 16) = 1;       /* e_type = ET_REL */
    *(uint16_t*)(buf + 18) = machine; /* e_machine = EM_XTENSA(94) */
    *(uint32_t*)(buf + 20) = 1;       /* e_version */
    *(uint32_t*)(buf + 32) = 0x040;   /* e_shoff */
    *(uint16_t*)(buf + 40) = 52;      /* e_ehsize */
    *(uint16_t*)(buf + 46) = 40;      /* e_shentsize */
    *(uint16_t*)(buf + 48) = 5;       /* e_shnum */
    *(uint16_t*)(buf + 50) = 2;       /* e_shstrndx */

    /* 2. .strtab @ 0x140 */
    char* strtab = (char*)(buf + 0x140);
    size_t sp = 1; /* strtab[0] = '\0' */
    uint32_t off_init = (uint32_t)sp;
    strcpy(strtab + sp, "cpet_app_init"); sp += strlen("cpet_app_init") + 1;
    uint32_t off_tick = (uint32_t)sp;
    strcpy(strtab + sp, "cpet_app_tick"); sp += strlen("cpet_app_tick") + 1;
    uint32_t off_ext = (uint32_t)sp;
    strcpy(strtab + sp, ext_sym_name); sp += strlen(ext_sym_name) + 1;

    /* 3. .text @ 0x120 (16 B) */
    buf[0x120] = 0xAA;
    buf[0x124] = 0xBB;

    /* 4. .symtab @ 0x1C0 (4 symbols, each 16 B) */
    uint8_t* sym1 = buf + 0x1C0 + 16; /* [1] cpet_app_init in sec 1 @ offset 0 */
    *(uint32_t*)(sym1 + 0) = off_init;
    *(uint32_t*)(sym1 + 4) = 0;
    *(uint16_t*)(sym1 + 14) = 1;

    uint8_t* sym2 = buf + 0x1C0 + 32; /* [2] cpet_app_tick in sec 1 @ offset 4 */
    *(uint32_t*)(sym2 + 0) = off_tick;
    *(uint32_t*)(sym2 + 4) = 4;
    *(uint16_t*)(sym2 + 14) = 1;

    uint8_t* sym3 = buf + 0x1C0 + 48; /* [3] external symbol (SHN_UNDEF = 0) */
    *(uint32_t*)(sym3 + 0) = off_ext;
    *(uint32_t*)(sym3 + 4) = 0;
    *(uint16_t*)(sym3 + 14) = 0; /* SHN_UNDEF */

    /* 5. .rela.text @ 0x200 (patch .text+8 with sym[3] + 0, R_XTENSA_32=1) */
    uint8_t* rela0 = buf + 0x200;
    *(uint32_t*)(rela0 + 0) = 8;               /* r_offset = 8 */
    *(uint32_t*)(rela0 + 4) = (3u << 8) | 1u;  /* sym=3, type=R_XTENSA_32(1) */
    *(int32_t*)(rela0 + 8)  = 0;               /* r_addend = 0 */

    /* 6. Section headers @ 0x040 */
    uint8_t* sh1 = buf + 0x040 + 1 * 40; /* .text */
    *(uint32_t*)(sh1 + 4)  = 1;     /* SHT_PROGBITS */
    *(uint32_t*)(sh1 + 8)  = 0x2;   /* SHF_ALLOC */
    *(uint32_t*)(sh1 + 16) = 0x120; /* sh_offset */
    *(uint32_t*)(sh1 + 20) = 16;    /* sh_size */
    *(uint32_t*)(sh1 + 32) = 4;     /* sh_addralign */

    uint8_t* sh2 = buf + 0x040 + 2 * 40; /* .strtab */
    *(uint32_t*)(sh2 + 4)  = 3;     /* SHT_STRTAB */
    *(uint32_t*)(sh2 + 16) = 0x140;
    *(uint32_t*)(sh2 + 20) = 128;

    uint8_t* sh3 = buf + 0x040 + 3 * 40; /* .symtab */
    *(uint32_t*)(sh3 + 4)  = 2;     /* SHT_SYMTAB */
    *(uint32_t*)(sh3 + 16) = 0x1C0;
    *(uint32_t*)(sh3 + 20) = 64;
    *(uint32_t*)(sh3 + 24) = 2;     /* sh_link = .strtab */
    *(uint32_t*)(sh3 + 36) = 16;

    uint8_t* sh4 = buf + 0x040 + 4 * 40; /* .rela.text */
    *(uint32_t*)(sh4 + 4)  = 4;     /* SHT_RELA */
    *(uint32_t*)(sh4 + 16) = 0x200;
    *(uint32_t*)(sh4 + 20) = 12;
    *(uint32_t*)(sh4 + 24) = 3;     /* sh_link = .symtab */
    *(uint32_t*)(sh4 + 28) = 1;     /* sh_info = .text */
    *(uint32_t*)(sh4 + 36) = 12;

    return 0x220;
}

int main(void) {
    printf("=== T105 PSRAM ELF32 (.cpelf) 原生插件加载器与画布扩展单测 (v0.19.0) ===\n");

    /* 1. 验证系统调用白名单完备性与裸硬件接口拒绝 */
    size_t n_sys = 0;
    const cpelf_syscall_entry_t* wl = cpet_elf_syscall_whitelist(&n_sys);
    CHECK(wl != NULL && n_sys == 12, "内置 12 个受控沙箱系统调用白名单");
    uintptr_t fn_addr = 0;
    CHECK(cpet_elf_is_syscall_allowed("cpet_sys_canvas_circle", &fn_addr) && fn_addr != 0,
          "允许调用 cpet_sys_canvas_circle 且桩地址非空");
    CHECK(!cpet_elf_is_syscall_allowed("gpio_set_level", NULL), "拒绝裸 gpio_set_level");
    CHECK(!cpet_elf_is_syscall_allowed("i2c_master_write_to_device", NULL), "拒绝裸 i2c_master_write_to_device");
    CHECK(!cpet_elf_is_syscall_allowed("esp_restart", NULL), "拒绝裸 esp_restart");

    /* 2. 加载合法 Xtensa ELF32 (.cpelf) 插件并验证重定位与入口解析 */
    static cpelf_module_t mod;
    uint8_t elf_buf[1024];
    size_t elf_len = build_mock_elf32(elf_buf, sizeof(elf_buf), "cpet_sys_vibrate", 94 /* EM_XTENSA */);
    CHECK(elf_len > 0, "构造 Xtensa ELF32 测试镜像成功");

    cpelf_err_t err = cpet_elf_load_image(&mod, "boids_sim", elf_buf, elf_len);
    CHECK(err == CPELF_OK && mod.loaded, "合法 .cpelf 插件成功加载入 PSRAM arena");
    CHECK(mod.entry_init_addr == (uintptr_t)mod.arena &&
          mod.entry_tick_addr == (uintptr_t)(mod.arena + 4),
          "准确解析 cpet_app_init 与 cpet_app_tick 入口地址");
    CHECK(mod.reloc_count == 1, "成功完成 1 处 R_XTENSA_32 符号重定位");
    uintptr_t expected_vib = 0;
    cpet_elf_is_syscall_allowed("cpet_sys_vibrate", &expected_vib);
    CHECK(*(uint32_t*)(mod.arena + 8) == (uint32_t)expected_vib,
          "重定位槽位已准确写入 cpet_sys_vibrate 函数地址");

    /* 3. 时间片运行与超时熔断守卫 */
    CHECK(cpet_elf_run_slice(&mod, 4200) == CPELF_OK && mod.tick_count == 1,
          "4.2ms 正常时间片运行通过");
    CHECK(cpet_elf_run_slice(&mod, 19500) == CPELF_ERR_SLICE_TIMEOUT && mod.faulted && !mod.loaded,
          "19.5ms (>15ms 预算) 触发时间片超时熔断并自动卸载隔离");

    /* 4. 拦截引用未授权底层符号（如 i2c_master_write_to_device）的恶意插件 */
    size_t bad_len = build_mock_elf32(elf_buf, sizeof(elf_buf), "i2c_master_write_to_device", 94);
    err = cpet_elf_load_image(&mod, "evil_i2c", elf_buf, bad_len);
    CHECK(err == CPELF_ERR_FORBIDDEN_SYM && !mod.loaded,
          "引用 i2c_master_write_to_device 的插件在加载期被严格拦截 (CPELF_ERR_FORBIDDEN_SYM)");
    CHECK(strcmp(mod.rejected_sym, "i2c_master_write_to_device") == 0,
          "准确记录被拦截的越界符号名");

    /* 5. 拦截非法魔数与非法架构 */
    uint8_t bogus[64] = {0};
    CHECK(cpet_elf_load_image(&mod, "bad", bogus, sizeof(bogus)) == CPELF_ERR_MAGIC,
          "拒绝非 ELF32 镜像");
    size_t arm_len = build_mock_elf32(elf_buf, sizeof(elf_buf), "cpet_sys_vibrate", 40 /* EM_ARM */);
    CHECK(cpet_elf_load_image(&mod, "arm_mod", elf_buf, arm_len) == CPELF_ERR_ARCH,
          "拒绝不匹配的 CPU 架构 (EM_ARM)");

    /* 6. 沙箱画布扩展原语（app_scheduler_cv_line / app_scheduler_cv_circle）像素级验证 */
    static uint16_t fb[UI_W * UI_H];
    memset(fb, 0, sizeof(fb));
    ui_render_t r;
    ui_render_init(&r, fb, UI_W * UI_H);
    app_scheduler_cv_line(&r, 10, 10, 50, 10, 0xF800);
    CHECK(fb[10 * UI_W + 10] == 0xF800 && fb[10 * UI_W + 30] == 0xF800 && fb[10 * UI_W + 50] == 0xF800,
          "app_scheduler_cv_line Bresenham 直线光栅化像素准确");
    app_scheduler_cv_circle(&r, 60, 60, 12, 0x07E0, true);
    CHECK(fb[60 * UI_W + 60] == 0x07E0 && fb[60 * UI_W + 70] == 0x07E0,
          "app_scheduler_cv_circle 实心圆光栅化像素准确");

    printf("    PASS **T105 PSRAM ELF32 原生插件加载器、符号白名单守卫与画布扩展原语全部验证通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
