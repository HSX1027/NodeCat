# ════════════════════════════════════════════════════════════════════════════
# cpet_app —— 上层业务逻辑（ESP-IDF 版 · v29）
#
# 内容：与硬件解耦的业务层
#   · hardware_hal.h   硬件抽象接口（AI 沙箱唯一能力面）
#   · io_engine        v1 规则引擎（触发器 → 动作）
#   · sandbox_vm       v2 DSL 字节码沙箱
#   · emotion_engine   情绪/人格引擎（header-only）
#   · life_system      生命体征系统
#   · ui_core          UI 渲染内核
#   · audio_stream     音频流 push（经 HSPI → PICO）
#   · program_store    LittleFS 版本环 + 原子换装 + 崩溃回滚
#   · app_session      会话持久化
#   · media_download_core  **新增**：媒体下载/TF 卡落盘纯逻辑（原子 .part→rename，
#                          路径穿越防护、类型白名单、容量纪律；无 ESP 依赖、可宿主测试）
#   · boot_select_core     **新增**：软件生命周期——开机自启选择策略（boot 标记/
#                          优先级/最近活跃 + 启动黑名单防崩溃循环；纯逻辑、可宿主测试）
#   · build_payload        **新增**：AI 产出物入口校验（unsupported/rule/dsl 三态判定、
#                          JSON 提取与包裹层剥除、带原因的纠偏提示；纯逻辑、可宿主测试）
#                          —— 「AI 一次网络往返的返回值」进入沙盒的**唯一入口**
#   · network_ai       AI 联网（**当前为 stub**，见 cpet_net_compat.h）
#   · cpet_compat      Arduino → ESP-IDF 兼容垫层（迁移过渡用）
#   · cpet_fs_compat   LittleFS / File 垫层
#   · cpet_net_compat  WiFi / HTTPClient 垫层（stub）
#
# 依赖：cpet_core + ArduinoJson + littlefs（均由 idf_component.yml 提供）
# ════════════════════════════════════════════════════════════════════════════
# ⚠️ v0.10.29 注记：`src/pin_map.cpp` 是板级引脚地图，由 network_ai.cpp 追加到
#    AI 的 DSL/规则提示词之后。它必须列在 SRCS 里 —— network_ai.cpp 会调用
#    pin_map_*()，漏掉它不是少个功能，而是链接失败。
#    ⚠️ 这段注释里刻意不写成对的英文引号：卫生检查扫 SRCS 路径用的正则可以跨行，
#       注释里的一对引号会被误当成一条路径（实测踩过）。
idf_component_register(
    SRCS
        "cpet_compat.cpp"
        "cpet_fs_compat.cpp"
        "cpet_net_compat.cpp"
        "src/io_engine.cpp"
        "src/sandbox_vm.cpp"
        "src/life_system.cpp"
        "src/app_lifecycle.cpp"
        "src/app_key_gesture.cpp"
        "src/app_touch_gesture.cpp"
        "src/proactive_engine.cpp"
        "src/proactive_runtime.cpp"
        "src/presence.cpp"
        "src/initiative.cpp"
        "src/proactive_mailbox.cpp"
        "src/chat_expression.cpp"
        "src/vocalize.cpp"
        "src/tts_cache.cpp"
        "src/dl_request.cpp"
        "src/resource_arbiter.cpp"
        "src/capability_gate.cpp"
        "src/app_invoke.cpp"
        "src/audio_level.cpp"
        "src/audio_pcm.cpp"
        "src/ai_selftest.cpp"
        "src/ui_render.cpp"
        "src/image_bmp.cpp"
        "src/image_jpeg.cpp"
        "src/jpeg_idct.cpp"
        "src/inflate.cpp"
        "src/image_png.cpp"
        "src/wav_parse.cpp"
        "src/img_webp.cpp"
        "src/vp8l_bits.cpp"
        "src/wav_decoder.cpp"
        "src/decodable_formats.cpp"
        "src/repl_cmd_parse.cpp"
        "src/capability_manifest.cpp"
        "src/i2s_in_config.cpp"
        "src/audio_capture_pipeline.cpp"
        "src/audio_capture.cpp"
        "src/image_gif.cpp"
        "src/meme_library.cpp"
    "src/expression.cpp"
        "src/media_path.cpp"
        "src/lrc_parser.cpp"
        "src/music_playlist.cpp"
        "src/cpet_net_status.cpp"
        "src/dl_source.cpp"
        "src/sensor_read.cpp"
        "src/timer_slots.cpp"
        "src/trend_hint.cpp"
        "src/meme_render.cpp"
        "src/meme_fetch.cpp"
        "src/url_policy.cpp"
        "src/net_policy_config.cpp"
        "src/net_policy_apply.cpp"
        "src/trend_manifest.cpp"
        "src/card_config_reload.cpp"
        "src/expression_act.cpp"
        "src/ui_core.cpp"
        "src/audio_stream.cpp"
        "src/program_store.cpp"
        "src/app_session.cpp"
        "src/media_download_core.cpp"
        "src/media_store.cpp"
        "src/media_downloader.cpp"
        "src/audio_player_core.cpp"
        "src/mp3_decoder.cpp"
        "src/audio_output.cpp"
        "src/boot_select_core.cpp"
        "src/build_payload.cpp"
        "src/network_ai.cpp"
        "src/net_proxy.cpp"
        "src/serial_repl.cpp"
        "src/pin_map.cpp"
        "src/first_run.cpp"
        "src/ui_first_run.cpp"
        # v0.10.46：需求澄清阶段（先问清再动手）—— 纯逻辑，T82 守
        "src/ai_interact.cpp"
        "src/factory_menu.cpp"
        "src/config_store.cpp"
        "src/pet_identity.cpp"
        "src/boot_phase.cpp"
        "src/font_cjk.cpp"
        "src/ui_pages.cpp"
        "src/pinyin_engine.cpp"
        "src/kbd_t9.cpp"
        "src/voice_input.cpp"
        "src/chat_envelope.cpp"
        "src/memory_store.cpp"
        "src/shared_memory_bus.cpp"
        "src/daydream.cpp"
        "src/first_meet.cpp"
        "src/app_scheduler.cpp"
        "src/kb_store.cpp"
        "src/build_pipeline.cpp"
        "src/web_tool.cpp"
        "src/ai_painter.cpp"
        "src/hw_self_awareness.cpp"
        "src/mcp_tool_policy.cpp"
        "src/cpet_elf_loader.cpp"
        "src/cpet_ota_guest.cpp"
        "src/uvc_endoscope.cpp"
        "src/ui_theme.cpp"
        "src/pet_sprite.cpp"
        "src/pin_lock.cpp"
        "src/wallpaper.cpp"
        "src/wallpaper_image.c"
        "src/lock_screen.cpp"
        "src/ui_shell.cpp"
        "src/loc_share.cpp"
        "src/campus_map.cpp"
        "src/loc_e2ee.cpp"
        "src/mlkem512.c"
    INCLUDE_DIRS
        "include"
        # MIG(ML-0240): 第三方 MP3 解码器（minimp3 单头文件 · 公共领域）
        "third_party/minimp3"
    REQUIRES
        cpet_core
        esp_timer
        esp_hw_support
        nvs_flash
        esp_driver_gpio
        esp_driver_usb_serial_jtag
        mbedtls
        # MIG(ML-0130): media_store 需要 VFS/FAT 的 statvfs/opendir/rename/fsync
        vfs
        fatfs
)

# ── 迁移期放宽的告警 ──────────────────────────────────────────────────────
# 这些业务文件从 Arduino/PlatformIO 迁来（那边默认不开 -Werror=all）。
# 下列属**代码风格**而非缺陷，先降级为警告避免阻塞编译；
# 后续重构建议逐个修掉并移除此段。
target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wno-error=misleading-indentation
    -Wno-error=unused-variable
    -Wno-error=unused-but-set-variable
    -Wno-error=sign-compare
    -Wno-error=format=
    -Wno-error=char-subscripts
    -Wno-error=unused-function
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-error=dangling-reference>
)

# ── ArduinoJson 配置 ──────────────────────────────────────────────────────
# 用**独立子类** `String`（见 cpet_string.h）而非 std::string 别名，
# 否则 ARDUINO_STRING / STD_STRING 两条探测路径冲突，会在
# ArduinoJson/Serialization/Writer.hpp 报 uint8_t → const char* 转换错误。
target_compile_definitions(${COMPONENT_LIB} PUBLIC
    ARDUINOJSON_ENABLE_STD_STRING=1
    ARDUINOJSON_ENABLE_ARDUINO_STRING=0
    ARDUINOJSON_ENABLE_STD_STREAM=0
    ARDUINOJSON_ENABLE_PROGMEM=0
)
