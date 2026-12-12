#pragma once
/* Host shim for the FreeRTOS task API.
 *
 * ⚠️ xTaskCreate is a RECORDING stub that returns pdPASS and does NOT start a task.
 *    A host test that depends on the proactive task running would hang or see
 *    nothing; such behaviour belongs to hardware. See 00_charter/真机首次上电runbook.md. */
#include <stdint.h>
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*TaskFunction_t)(void*);

void vTaskDelay(uint32_t ticks);
int  xTaskCreate(TaskFunction_t fn, const char* name, uint32_t stack_depth,
                 void* param, uint32_t priority, void* handle);
int  xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, uint32_t stack_depth,
                             void* param, uint32_t priority, void* handle, int core);

/* ---- recorded by the stub, read by tests ---- */
extern int g_stub_xTaskCreate_calls;
extern int g_stub_last_task_priority;

#ifdef __cplusplus
}
#endif
