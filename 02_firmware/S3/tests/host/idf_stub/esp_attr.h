#pragma once
/* Host shim for the ESP-IDF placement-attribute header.
 *
 * WHY THIS EXISTS. The product sources place large static objects in PSRAM with
 * EXT_RAM_BSS_ATTR, e.g. io_engine, cyber_pet, ui_engine (which carries an
 * 80,000-byte image buffer) and the GIF LZW tables. That macro comes from the
 * ESP-IDF header esp_attr.h, which does not exist on the host, so every host
 * suite that compiles one of those translation units stopped building the
 * moment the attribute was introduced.
 *
 * WHAT IT DOES. Nothing at all: on the host there is no PSRAM, no linker script
 * and no section placement, so the only correct behaviour is to expand the
 * attributes away. That is exactly what the REAL esp_attr.h does when
 * CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY is off, so the host build matches
 * a legitimate firmware configuration rather than inventing one.
 *
 * ⚠️ THE HONEST LIMIT OF THIS SHIM, recorded so it is not mistaken for coverage.
 *    It makes the host tests compile; it does NOT verify placement. Whether an
 *    object really lands in PSRAM is a linker-script question, it can only be
 *    answered by a real build, and the answer lives in the linker map
 *    (.ext_ram.bss). The host suites therefore say nothing about the DRAM budget
 *    and must never be cited as evidence for it.
 *
 * See idf_stub/README.md for the scope of this directory. */

/* Expands to nothing on the host, matching the firmware's PSRAM-disabled case. */
#define EXT_RAM_BSS_ATTR
#define EXT_RAM_ATTR

/* Present so that a source which also reaches for these still compiles. */
#define IRAM_ATTR
#define DRAM_ATTR
#define RTC_DATA_ATTR
#define RTC_RODATA_ATTR
#define WORD_ALIGNED_ATTR
