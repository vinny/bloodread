#include <android/log.h>
#include <jni.h>
#include <math.h>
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
static float g_width_dp = 432.0f;
static float g_height_dp = 960.0f;

static float srgb_to_linear(uint8_t c) {
    float x = (float)c / 255.0f;
    if (x <= 0.04045f) return x / 12.92f;
    return powf((x + 0.055f) / 1.055f, 2.4f);
}

static blood_f16x4 hex_to_f16_rgba(uint32_t rgb, float alpha) {
    uint8_t r = (uint8_t)((rgb >> 16) & 0xFFu);
    uint8_t g = (uint8_t)((rgb >> 8) & 0xFFu);
    uint8_t b = (uint8_t)(rgb & 0xFFu);
    blood_f16x4 out = {
        (_Float16)srgb_to_linear(r),
        (_Float16)srgb_to_linear(g),
        (_Float16)srgb_to_linear(b),
        (_Float16)alpha,
    };
    return out;
}

static void fill_text_rgba(uint8_t out[4], uint32_t rgb, uint8_t alpha) {
    out[0] = (uint8_t)((rgb >> 16) & 0xFFu);
    out[1] = (uint8_t)((rgb >> 8) & 0xFFu);
    out[2] = (uint8_t)(rgb & 0xFFu);
    out[3] = alpha;
}

static QuadInst make_quad(float x, float y, float w, float h, float radius, uint32_t rgb) {
    QuadInst q;
    memset(&q, 0, sizeof(q));
    q.rect = (blood_f32x4){ x, y, w, h };
    q.clip = (blood_f32x4){ 0.0f, 0.0f, g_width_dp, g_height_dp };
    q.kind = 0u;
    q.flags = 0u;
    q.radii = (blood_f16x4){ (_Float16)radius, (_Float16)radius, (_Float16)radius, (_Float16)radius };
    q.fill = hex_to_f16_rgba(rgb, 1.0f);
    return q;
}

static TextRun make_text(
    float x, float y, float w, float h,
    uint32_t off, uint32_t len,
    float size_sp, uint8_t face, uint8_t align,
    uint32_t rgb) {
    TextRun t;
    memset(&t, 0, sizeof(t));
    t.rect = (blood_f32x4){ x, y, w, h };
    t.clip = (blood_f32x4){ 0.0f, 0.0f, g_width_dp, g_height_dp };
    t.byte_off = off;
    t.byte_len = len;
    t.size_milli = (uint16_t)(size_sp * 1000.0f);
    t.face = face;
    t.align = align;
    fill_text_rgba(t.rgba, rgb, 255u);
    return t;
}

static void render_frame(uint64_t handle) {
    float w = g_width_dp;
    float h = g_height_dp;
    float pad = 16.0f;
    float touch = bloodread_touch_target_dp();
    if (touch < 48.0f) touch = 48.0f;

    uint32_t bg = bloodread_palette_bg(g_theme_mode);
    uint32_t surface = bloodread_palette_surface(g_theme_mode);
    uint32_t accent = bloodread_palette_accent(g_theme_mode);
    uint32_t text_primary = bloodread_palette_text(g_theme_mode);
    uint32_t white = 0xFFFFFFu;

    /* Button centered in viewport (design system empty state: 1 message + 1 filled button). */
    float btn_w = 180.0f;
    float btn_h = touch;
    float btn_x = (w - btn_w) * 0.5f;
    float btn_y = (h * 0.5f) + 8.0f;

    QuadInst quads[3];
    quads[0] = make_quad(0.0f, 0.0f, w, h, 0.0f, bg);
    quads[1] = make_quad(0.0f, 0.0f, w, 96.0f, 0.0f, surface);
    quads[2] = make_quad(btn_x, btn_y, btn_w, btn_h, 8.0f, accent);

    static const char *theme_names[3] = { "Light", "Dark", "OLED" };
    const char *theme_label = theme_names[g_theme_mode % 3];
    const char *title_label = "Library";
    const char *empty_label = "No folders added yet.";
    const char *btn_label = "Choose folder";

    char text_buf[128];
    uint32_t off_title = 0;
    uint32_t len_title = (uint32_t)strlen(title_label);
    memcpy(text_buf + off_title, title_label, len_title);

    uint32_t off_theme = off_title + len_title;
    uint32_t len_theme = (uint32_t)strlen(theme_label);
    memcpy(text_buf + off_theme, theme_label, len_theme);

    uint32_t off_empty = off_theme + len_theme;
    uint32_t len_empty = (uint32_t)strlen(empty_label);
    memcpy(text_buf + off_empty, empty_label, len_empty);

    uint32_t off_btn = off_empty + len_empty;
    uint32_t len_btn = (uint32_t)strlen(btn_label);
    memcpy(text_buf + off_btn, btn_label, len_btn);
    uint32_t text_total = off_btn + len_btn;

    /* face: 0=regular, 1=medium, 2=semibold; align: 0=left, 1=center, 2=right */
    TextRun runs[4];
    runs[0] = make_text(pad, 48.0f, w - pad * 2.0f, 32.0f, off_title, len_title, 22.0f, 2u, 0u, text_primary);
    runs[1] = make_text(pad, 48.0f, w - pad * 2.0f, 32.0f, off_theme, len_theme, 14.0f, 1u, 2u, accent);
    runs[2] = make_text(pad, (h * 0.5f) - 28.0f, w - pad * 2.0f, 24.0f, off_empty, len_empty, 14.0f, 0u, 1u, text_primary);
    runs[3] = make_text(btn_x, btn_y + 14.0f, btn_w, 22.0f, off_btn, len_btn, 14.0f, 1u, 1u, white);

    uint64_t ok = blood_ui_present_frame(
        handle,
        quads, 3u,
        NULL, 0u,
        NULL, 0u,
        runs, 4u,
        (const uint8_t *)text_buf, (uint64_t)text_total,
        NULL, 0u,
        NULL, 0u,
        NULL, 0u,
        0u, 0u);
    __android_log_print(ANDROID_LOG_INFO, TAG,
        "render_frame mode=%d %.0fx%.0f ok=%llu",
        g_theme_mode, (double)w, (double)h, (unsigned long long)ok);
}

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
        render_frame(handle);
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
