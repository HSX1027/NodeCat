/**
 * @file log_guard.c
 * @brief 写入层单点拦截：USB 无对端或主动挂起时丢弃控制台输出，防阻塞主循环。
 *
 * 根因：usb_serial_jtag_write_bytes() 在 USB 对端消失后会永久阻塞。
 * 本文件在 newlib 的 _write_r 这一层仅拦截控制台 fd（1=stdout / 2=stderr），
 * 绝不拦截 fd>=3（FATFS/LittleFS 文件写入不受影响）。
 *
 * 链接：main/CMakeLists.txt 中添加 -Wl,--wrap=_write_r。
 */

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#include "driver/usb_serial_jtag.h"

static volatile bool s_log_suspend = false;

void cpet_log_guard_set_suspend(bool suspend)
{
    s_log_suspend = suspend;
}

bool cpet_log_guard_is_suspended(void)
{
    return s_log_suspend;
}

struct _reent;
ssize_t __real__write_r(struct _reent *r, int fd, const void *buf, size_t len);

ssize_t __wrap__write_r(struct _reent *r, int fd, const void *buf, size_t len)
{
    if (fd == 1 || fd == 2) {
        if (s_log_suspend || !usb_serial_jtag_is_connected()) {
            return (ssize_t)len;
        }
    }
    return __real__write_r(r, fd, buf, len);
}
