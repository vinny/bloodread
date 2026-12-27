#include <android/log.h>
#include <jni.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../android/AndroidApp.h"
#include "../ui_host_abi.h"

#define TAG "BloodRead"

/* Implemented in android/host/native_activity.c (compiled with -DBLOOD_ANDROID_VIEW). */
extern int32_t blood_android_register_view(uint64_t java_vm);

/* Exported by android_app/src/main.blood (pure Blood design tokens). */
extern uint32_t bloodread_palette_bg(int32_t mode_id);
extern uint32_t bloodread_palette_surface(int32_t mode_id);
extern uint32_t bloodread_palette_accent(int32_t mode_id);
extern uint32_t bloodread_palette_text(int32_t mode_id);
extern float bloodread_touch_target_dp(void);

static int32_t g_theme_mode = 0; /* 0=Light, 1=Dark, 2=OLED */
static uint64_t g_active_handle = 1u;
static bool g_dirty = true;
static float g_width_dp = 360.0f;
static float g_height_dp = 800.0f;

void bloodread_bridge_anchor(void) {}

__attribute__((visibility("default")))
jint JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void)reserved;
    int32_t rc = blood_android_register_view((uint64_t)(uintptr_t)vm);
    __android_log_print(ANDROID_LOG_INFO, TAG, "JNI_OnLoad registered BloodView rc=%d", rc);
    return (rc == JNI_VERSION_1_6 || rc == 0) ? JNI_VERSION_1_6 : JNI_ERR;
}

__attribute__((visibility("default")))
uint64_t blood_android_open(const uint8_t *snapshot, size_t snapshot_len) {
    if (snapshot != NULL && snapshot_len >= 1) {
        g_theme_mode = snapshot[0] % 3;
    }
    uint32_t bg = bloodread_palette_bg(g_theme_mode);
    uint32_t accent = bloodread_palette_accent(g_theme_mode);
    float touch_dp = bloodread_touch_target_dp();
    __android_log_print(
        ANDROID_LOG_INFO,
        TAG,
        "blood_android_open mode=%d bg=#%06X accent=#%06X touch_dp=%.1f",
        g_theme_mode, bg, accent, (double)touch_dp);
    g_dirty = true;
    return g_active_handle;
}

__attribute__((visibility("default")))
bool blood_android_close(uint64_t handle) {
    __android_log_print(ANDROID_LOG_INFO, TAG, "blood_android_close handle=%llu",
        (unsigned long long)handle);
    return handle == g_active_handle;
}

__attribute__((visibility("default")))
uint32_t blood_android_event(
    uint64_t handle,
    uint32_t kind,
    uint32_t mods,
    int32_t a,
    int32_t b,
    uint64_t now_ns,
    bool reduce_motion,
    const uint8_t *text,
    size_t text_len) {
    (void)handle;
    (void)mods;
    (void)now_ns;
    (void)reduce_motion;
    (void)text;
    (void)text_len;

    if (kind == BLOOD_ANDROID_EV_RESIZE) {
        g_width_dp = (float)a / 16.0f;
        g_height_dp = (float)b / 16.0f;
        g_dirty = true;
        __android_log_print(ANDROID_LOG_INFO, TAG, "EV_RESIZE %.1fx%.1f dp",
            (double)g_width_dp, (double)g_height_dp);
        return BLOOD_ANDROID_REQ_WANTS_FRAME;
    }

    if (kind == BLOOD_ANDROID_EV_UP) {
        /* Tap cycles Light -> Dark -> OLED to verify live token updates on device. */
        g_theme_mode = (g_theme_mode + 1) % 3;
        g_dirty = true;
        __android_log_print(ANDROID_LOG_INFO, TAG, "EV_UP theme=%d bg=#%06X accent=#%06X",
            g_theme_mode,
            bloodread_palette_bg(g_theme_mode),
            bloodread_palette_accent(g_theme_mode));
        return BLOOD_ANDROID_REQ_WANTS_FRAME | BLOOD_ANDROID_REQ_SNAPSHOT;
    }

    if (kind == BLOOD_ANDROID_EV_TICK && g_dirty) {
        g_dirty = false;
        return 0u;
    }

    return g_dirty ? BLOOD_ANDROID_REQ_WANTS_FRAME : 0u;
}

__attribute__((visibility("default")))
uint64_t blood_android_snapshot(uint64_t handle, uint8_t *out, size_t cap) {
    (void)handle;
    if (out != NULL && cap >= 1) {
        out[0] = (uint8_t)(g_theme_mode & 0xFF);
    }
    return 1u;
}
