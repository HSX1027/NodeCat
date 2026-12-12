/* stub touch_bridge.h —— 只保留 gui_shell_glue.c 用到的常量与"触摸在线"查询 */
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TOUCH_GESTURE_NONE       0
#define TOUCH_GESTURE_TAP        1
#define TOUCH_GESTURE_SWIPE      2
#define TOUCH_GESTURE_LONG_PRESS 3

bool touch_bridge_present(void);

#ifdef __cplusplus
}
#endif
