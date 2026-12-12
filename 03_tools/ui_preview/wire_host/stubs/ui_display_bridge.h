/* stub ui_display_bridge.h —— 只保留 gui_shell_glue.c 真正用到的那 5 个入口。
 * 签名逐字照抄 main/ui_display_bridge.h（改了那边这里会编译报错，正好当一次对表）。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "ui_render.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t ui_display_bridge_init(void);
bool ui_display_bridge_ready(void);
ui_render_t *ui_display_bridge_canvas(size_t *pixels);
int ui_display_bridge_flush(void);
void ui_display_bridge_stats(uint32_t *frames, uint32_t *last_frame_ms, uint32_t *last_px);
esp_err_t ui_display_bridge_set_brightness(uint8_t percent);

#ifdef __cplusplus
}
#endif
