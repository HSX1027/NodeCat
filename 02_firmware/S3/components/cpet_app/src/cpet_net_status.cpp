/**
 * @file cpet_net_status.cpp
 * @brief 网关联网/耳机状态的边沿记账。语义与理由见头文件。
 */
#include "cpet_net_status.h"

#include <string.h>

static cpet_net_status_t s_st;
static int s_seen = 0;   /* 是否收到过第一次上报 */

void cpet_net_status_reset(void) {
  memset(&s_st, 0, sizeof(s_st));
  s_seen = 0;
}

const cpet_net_status_t* cpet_net_status_get(void) {
  return &s_st;
}

void cpet_net_status_note(int online, int headset) {
  const int on = online ? 1 : 0;
  const int hs = headset ? 1 : 0;

  /* ① 初次上报**不算变化**（见头文件 ③）。
   *    先记边沿记忆，再决定是否计一次变化。 */
  if (!s_seen) {
    s_seen = 1;
    s_st.online = on;
    s_st.headset = hs;
    s_st.ever_online = on;
    s_st.ever_headset = hs;
    return;                      /* changes 保持 0 */
  }

  /* ② 只在**真的变化**时计一次（见头文件 ①）。 */
  if (on != s_st.online || hs != s_st.headset) ++s_st.changes;

  s_st.online = on;
  s_st.headset = hs;

  /* ③ 记忆只增不减（见头文件 ②）。 */
  if (on) s_st.ever_online = 1;
  if (hs) s_st.ever_headset = 1;
}
