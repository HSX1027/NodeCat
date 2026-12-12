/*
 * Minimal host stubs so that hal_bridge.cpp ALONE can be linked into a test.
 *
 * ⚠️ WHY THIS EXISTS, AND HOW IT DIFFERS FROM MY v0.10.2 CONCLUSION.
 * In v0.10.2 I tried to host-test hal_bridge and concluded it was impractical,
 * because linking it meant pulling in cpet_app_glue.cpp and from there most of the
 * application. That was true OF THAT ATTEMPT, which included the glue.
 *
 * Measured again in round 18: with the v0.10.2 shim set in place, hal_bridge.cpp
 * compiles on the host with ZERO errors and links with only SIX undefined symbols --
 * and they are all things a test can legitimately stub, because they are exactly the
 * boundaries the bridge talks to:
 *
 *     hspi_transact          the bus (a test drives it as a scriptable fake)
 *     hspi_write_io_json     the action channel
 *     hspi_write_hid_json    the HID channel
 *     Serial                 logging
 *     cpet_presence          the presence store, owned by cpet_app_glue.cpp
 *
 * ⇒ The v0.10.2 conclusion was right about the GLUE and wrong about hal_bridge.
 *   "Cannot be isolated" was an artefact of including the glue, not a property of
 *   the bridge itself. Recording the corrected finding here rather than in a message.
 *
 * WHAT THESE STUBS DO NOT DO: they do not implement the bus, storage or audio. A test
 * using them can assert what the BRIDGE decides (which JSON it sends, with which
 * arguments, on which pin path) and cannot assert that any hardware responded.
 */
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "cpet_host_platform.h"

/* ⚠️ `Serial` IS THE HOST SHIM'S, AND THAT IS WHY `cpet_compat.h` IS NOT INCLUDED HERE.
 *
 * There are TWO different things named Serial and they conflict if both are visible:
 *   * the HOST shim (`cpet_host_platform.h`) declares `CpetHostSerial Serial;`
 *     -- which is what the REAL program_store.cpp and app_session.cpp compile against;
 *   * the PRODUCT `cpet_compat.h` declares `extern CpetSerial Serial;`, a DIFFERENT
 *     type under the SAME name, selected by -DCPET_NO_HOST_SERIAL.
 *
 * Measured: the two cannot coexist (conflicting declaration). So this file includes
 * only the host header, and the glue suite therefore runs WITHOUT CPET_NO_HOST_SERIAL
 * -- the opposite of T77, which does not link the stores.
 * Getting this wrong is what made the first link attempts fail with
 * "'Serial' was not declared in this scope" while the flag was set. */

extern "C" {
#include "hspi_master.h"
typedef struct presence_s presence_t;
}

/* ---- the bus: scriptable fake, records what was sent ---- */
std::string g_stub_last_io_json;
std::string g_stub_last_hid_json;
std::string g_stub_last_txn_payload;
int         g_stub_io_json_calls = 0;
int         g_stub_hid_json_calls = 0;
int         g_stub_txn_calls = 0;

extern "C" esp_err_t hspi_write_io_json(const char* json) {
  ++g_stub_io_json_calls;
  g_stub_last_io_json = json ? json : "";
  return ESP_OK;
}

extern "C" esp_err_t hspi_write_hid_json(const char* json) {
  ++g_stub_hid_json_calls;
  g_stub_last_hid_json = json ? json : "";
  return ESP_OK;
}

extern "C" esp_err_t hspi_transact(uint8_t cmd, uint16_t param,
                                   const uint8_t* payload, size_t payload_len,
                                   hspi_cmd_header_t* out_hdr,
                                   uint8_t* out_payload, size_t out_cap,
                                   size_t* out_len) {
  (void)cmd; (void)param; (void)out_hdr; (void)out_payload; (void)out_cap;
  ++g_stub_txn_calls;
  if (payload && payload_len) {
    g_stub_last_txn_payload.assign((const char*)payload, payload_len);
  }
  if (out_len) *out_len = 0;
  return ESP_OK;
}

/* ---- presence: owned by cpet_app_glue.cpp, which we deliberately do NOT link ---- */
/* `presence_t` is an opaque struct here; the bridge only passes its pointer around. */
struct presence_s { int dummy; };
static struct presence_s s_stub_presence;
extern "C" presence_t* cpet_presence(void) { return &s_stub_presence; }

/* ---- the two remaining boundaries cpet_app_glue talks to ------------------
 *
 * 🔴 WHY THESE ARE STUBS AND THE STORES ARE NOT.
 * cpet_app_glue leaves twelve undefined symbols. Ten of them are program_store and
 * app_sessions, and those are linked for REAL (via tests/host/cpet_fs_host.cpp),
 * because what is worth testing in the glue is the PROGRAM LIFECYCLE -- boot
 * selection, sliced ticking, rollback, stop reason. Stubbing the stores would
 * replace exactly the behaviour under test with a stand-in, so the suite would be
 * asserting against the stand-in instead of the firmware.
 *
 * These two are different in kind: the I2S capture ring and the proactive-chat
 * entry point are not what the glue decides, they are things it CALLS. Stubbing
 * them lets the glue's decisions be observed without implicating the microphone
 * or the cloud.
 */

/* i2s_in: the microphone capture ring. Reports "captured nothing", which is the
 * truthful host answer and keeps i2s_in_poll() non-blocking by construction. */
extern "C" void i2s_in_bind_pipeline(void* pipe) { (void)pipe; }
extern "C" uint32_t i2s_in_poll(void) { return 0; }

/* cpet_proactive_chat: owned by serial_repl.cpp, which needs LittleFS. Returns 0
 * ("could not send") rather than pretending a cloud round trip happened. */
extern "C" int cpet_proactive_chat(const char* message, char* out_reason, size_t reason_cap) {
  (void)message;
  if (out_reason && reason_cap) {
    snprintf(out_reason, reason_cap, "host stub: no network");
  }
  return 0;
}

/* ---- glue stage / touch / lock / lvgl boundaries for T77 hal_bridge ---- */
extern "C" void cpet_stage_notify_text(const char* text) { (void)text; }
extern "C" void cpet_stage_notify_face(uint8_t face_idx) { (void)face_idx; }
extern "C" void cpet_stage_notify_cv_text(uint8_t slot, const char* text) { (void)slot; (void)text; }
extern "C" void cpet_stage_notify_cv_val(uint8_t slot, int32_t val) { (void)slot; (void)val; }
extern "C" void cpet_stage_notify_cv_color(uint8_t slot, uint32_t rgb) { (void)slot; (void)rgb; }
extern "C" void ui_lvgl_port_feed_touch(bool pressed, int16_t x, int16_t y) { (void)pressed; (void)x; (void)y; }
extern "C" bool cpet_app_is_locked(void) { return false; }
extern "C" void cpet_on_touch_gesture_dir(int ev_code, int tx, int ty, int gesture_code, int swipe_dir) {
  (void)ev_code; (void)tx; (void)ty; (void)gesture_code; (void)swipe_dir;
}
