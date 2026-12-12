#pragma once
/* Host shim for the FreeRTOS core header.
 *
 * `pdPASS` and `xTaskCreate` (v0.10.2) are here because cpet_app_glue.cpp creates the
 * proactive task, and the glue cannot be linked on the host without them.
 *
 * ⚠️ THE TASK IS NOT CREATED. xTaskCreate below returns pdPASS WITHOUT running the
 *    function, so a host test can link the glue but must never assume the proactive
 *    task is alive. That is stated here rather than hidden, because "the task
 *    silently never runs on the host" is exactly the kind of difference that makes a
 *    green host run meaningless if it is not known. */
#include <stdint.h>
#define pdMS_TO_TICKS(ms) ((uint32_t)(ms))
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdFAIL 0
