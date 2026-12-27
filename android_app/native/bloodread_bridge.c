#include <android/log.h>
#include <jni.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../android/AndroidApp.h"
#include "../ui_host_abi.h"

#define TAG "BloodRead"

/* External event codes posted by BloodReadActivity.java via BloodView.postEvent. */
#define BLOODREAD_EV_EXTERNAL        265u
#define BLOODREAD_EV_FOLDER_GRANTED  1001
#define BLOODREAD_EV_FOLDER_CANCELLED 1002

/* Implemented in android/host/native_activity.c (compiled with -DBLOOD_ANDROID_VIEW). */
extern int32_t blood_android_register_view(uint64_t java_vm);
extern jobject blood_android_open_context(void);

/* Exported by android_app/src/main.blood (pure Blood design tokens). */
extern uint32_t bloodread_palette_bg(int32_t mode_id);
extern uint32_t bloodread_palette_surface(int32_t mode_id);
extern uint32_t bloodread_palette_accent(int32_t mode_id);
extern uint32_t bloodread_palette_text(int32_t mode_id);
extern float bloodread_touch_target_dp(void);

static JavaVM *g_vm = NULL;
static jobject g_activity = NULL;
static jmethodID g_open_folder_mid = NULL;

static int32_t g_theme_mode = 0; /* 0=Light, 1=Dark, 2=OLED */
static uint64_t g_active_handle = 1u;
static bool g_dirty = true;
static float g_width_dp = 432.0f;
static float g_height_dp = 960.0f;
static bool g_has_folder = false;
static char g_folder_label[128];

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
    t.size_milli = (uint16_t)(size_sp * 64.0f);
    t.face = face;
    t.align = align;
    fill_text_rgba(t.rgba, rgb, 255u);
    return t;
}

static void get_button_rect(float *out_x, float *out_y, float *out_w, float *out_h) {
    float touch = bloodread_touch_target_dp();
    if (touch < 48.0f) touch = 48.0f;
    float bw = 180.0f;
    float bh = touch;
    *out_x = (g_width_dp - bw) * 0.5f;
    *out_y = (g_height_dp * 0.5f) + 8.0f;
    *out_w = bw;
    *out_h = bh;
}

static JNIEnv *get_jni_env(bool *did_attach) {
    *did_attach = false;
    if (!g_vm) return NULL;
    JNIEnv *env = NULL;
    jint st = (*g_vm)->GetEnv(g_vm, (void **)&env, JNI_VERSION_1_6);
    if (st == JNI_OK) return env;
    if (st == JNI_EDETACHED) {
        if ((*g_vm)->AttachCurrentThread(g_vm, &env, NULL) == JNI_OK) {
            *did_attach = true;
            return env;
        }
    }
    return NULL;
}

static void cache_activity_methods(void) {
    jobject ctx = blood_android_open_context();
    if (!ctx || !g_vm) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;

    if (g_activity) {
        (*env)->DeleteGlobalRef(env, g_activity);
        g_activity = NULL;
    }
    g_activity = (*env)->NewGlobalRef(env, ctx);
    jclass cls = (*env)->GetObjectClass(env, g_activity);
    g_open_folder_mid = (*env)->GetMethodID(env, cls, "openFolderPicker", "()V");
    (*env)->DeleteLocalRef(env, cls);

    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        g_open_folder_mid = NULL;
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
    __android_log_print(ANDROID_LOG_INFO, TAG, "cached openFolderPicker mid=%p", (void *)g_open_folder_mid);
}

static void launch_folder_picker(void) {
    if (!g_activity || !g_open_folder_mid) {
        __android_log_print(ANDROID_LOG_WARN, TAG, "openFolderPicker unavailable");
        return;
    }
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    (*env)->CallVoidMethod(env, g_activity, g_open_folder_mid);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
    __android_log_print(ANDROID_LOG_INFO, TAG, "launched ACTION_OPEN_DOCUMENT_TREE");
}

static void extract_folder_name(const uint8_t *uri, size_t len) {
    /* Extract last path segment after "%3A" or "%2F" or '/'. */
    size_t start = 0;
    for (size_t i = 0; i < len; i++) {
        if (uri[i] == '/') start = i + 1;
        if (i + 2 < len && uri[i] == '%' &&
            ((uri[i + 1] == '3' && (uri[i + 2] == 'A' || uri[i + 2] == 'a')) ||
             (uri[i + 1] == '2' && (uri[i + 2] == 'F' || uri[i + 2] == 'f')))) {
            start = i + 3;
        }
    }
    size_t out_n = 0;
    for (size_t i = start; i < len && out_n + 1 < sizeof(g_folder_label); i++) {
        if (i + 2 < len && uri[i] == '%' && uri[i + 1] == '2' && uri[i + 2] == '0') {
            g_folder_label[out_n++] = ' ';
            i += 2;
        } else {
            g_folder_label[out_n++] = (char)uri[i];
        }
    }
    g_folder_label[out_n] = '\0';
    g_has_folder = (out_n > 0);
}

static void render_frame(uint64_t handle) {
    float w = g_width_dp;
    float h = g_height_dp;
    float pad = 16.0f;
    float btn_x, btn_y, btn_w, btn_h;
    get_button_rect(&btn_x, &btn_y, &btn_w, &btn_h);

    uint32_t bg = bloodread_palette_bg(g_theme_mode);
    uint32_t surface = bloodread_palette_surface(g_theme_mode);
    uint32_t accent = bloodread_palette_accent(g_theme_mode);
    uint32_t text_primary = bloodread_palette_text(g_theme_mode);
    uint32_t white = 0xFFFFFFu;

    QuadInst quads[3];
    quads[0] = make_quad(0.0f, 0.0f, w, h, 0.0f, bg);
    quads[1] = make_quad(0.0f, 0.0f, w, 96.0f, 0.0f, surface);
    quads[2] = make_quad(btn_x, btn_y, btn_w, btn_h, 8.0f, accent);

    static const char *theme_names[3] = { "Light", "Dark", "OLED" };
    const char *theme_label = theme_names[g_theme_mode % 3];
    const char *title_label = "Library";
    char status_line[160];
    if (g_has_folder) {
        snprintf(status_line, sizeof(status_line), "Folder: %s", g_folder_label);
    } else {
        snprintf(status_line, sizeof(status_line), "No folders added yet.");
    }
    const char *btn_label = g_has_folder ? "Change folder" : "Choose folder";

    char text_buf[320];
    uint32_t off_title = 0;
    uint32_t len_title = (uint32_t)strlen(title_label);
    memcpy(text_buf + off_title, title_label, len_title);

    uint32_t off_theme = off_title + len_title;
    uint32_t len_theme = (uint32_t)strlen(theme_label);
    memcpy(text_buf + off_theme, theme_label, len_theme);

    uint32_t off_status = off_theme + len_theme;
    uint32_t len_status = (uint32_t)strlen(status_line);
    memcpy(text_buf + off_status, status_line, len_status);

    uint32_t off_btn = off_status + len_status;
    uint32_t len_btn = (uint32_t)strlen(btn_label);
    memcpy(text_buf + off_btn, btn_label, len_btn);
    uint32_t text_total = off_btn + len_btn;

    /* face: 0=regular, 1=medium, 2=semibold; align: 0=left, 1=center, 2=right */
    TextRun runs[4];
    runs[0] = make_text(pad, 48.0f, w - pad * 2.0f, 32.0f, off_title, len_title, 22.0f, 2u, 0u, text_primary);
    runs[1] = make_text(pad, 48.0f, w - pad * 2.0f, 32.0f, off_theme, len_theme, 14.0f, 1u, 2u, accent);
    runs[2] = make_text(pad, (h * 0.5f) - 28.0f, w - pad * 2.0f, 24.0f, off_status, len_status, 14.0f, 0u, 1u, text_primary);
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
        "render_frame mode=%d has_folder=%d ok=%llu",
        g_theme_mode, g_has_folder ? 1 : 0, (unsigned long long)ok);
}

void bloodread_bridge_anchor(void) {}

__attribute__((visibility("default")))
jint JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void)reserved;
    g_vm = vm;
    int32_t rc = blood_android_register_view((uint64_t)(uintptr_t)vm);
    __android_log_print(ANDROID_LOG_INFO, TAG, "JNI_OnLoad registered BloodView rc=%d", rc);
    return (rc == JNI_VERSION_1_6 || rc == 0) ? JNI_VERSION_1_6 : JNI_ERR;
}

__attribute__((visibility("default")))
uint64_t blood_android_open(const uint8_t *snapshot, size_t snapshot_len) {
    if (snapshot != NULL && snapshot_len >= 1) {
        g_theme_mode = snapshot[0] % 3;
    }
    cache_activity_methods();
    g_dirty = true;
    return g_active_handle;
}

__attribute__((visibility("default")))
bool blood_android_close(uint64_t handle) {
    if (g_activity && g_vm) {
        bool attached = false;
        JNIEnv *env = get_jni_env(&attached);
        if (env) {
            (*env)->DeleteGlobalRef(env, g_activity);
            g_activity = NULL;
            g_open_folder_mid = NULL;
            if (attached) (*g_vm)->DetachCurrentThread(g_vm);
        }
    }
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

    if (kind == BLOODREAD_EV_EXTERNAL) {
        if (a == BLOODREAD_EV_FOLDER_GRANTED && text != NULL && text_len > 0) {
            extract_folder_name(text, text_len);
            g_dirty = true;
            __android_log_print(ANDROID_LOG_INFO, TAG, "folder granted: %s", g_folder_label);
            return BLOOD_ANDROID_REQ_WANTS_FRAME | BLOOD_ANDROID_REQ_SNAPSHOT;
        }
        if (a == BLOODREAD_EV_FOLDER_CANCELLED) {
            __android_log_print(ANDROID_LOG_INFO, TAG, "folder picker cancelled");
            return 0u;
        }
        return 0u;
    }

    if (kind == BLOOD_ANDROID_EV_RESIZE) {
        g_width_dp = (float)a / 16.0f;
        g_height_dp = (float)b / 16.0f;
        g_dirty = true;
        return BLOOD_ANDROID_REQ_WANTS_FRAME;
    }

    if (kind == BLOOD_ANDROID_EV_UP) {
        float x = (float)a / 16.0f;
        float y = (float)b / 16.0f;

        /* Hit-test top-right theme toggle (Light / Dark / OLED). */
        if (x >= g_width_dp - 110.0f && y <= 104.0f) {
            g_theme_mode = (g_theme_mode + 1) % 3;
            g_dirty = true;
            __android_log_print(ANDROID_LOG_INFO, TAG, "theme tap -> mode=%d", g_theme_mode);
            return BLOOD_ANDROID_REQ_WANTS_FRAME | BLOOD_ANDROID_REQ_SNAPSHOT;
        }

        /* Hit-test primary button ("Choose folder" / "Change folder"). */
        float bx, by, bw, bh;
        get_button_rect(&bx, &by, &bw, &bh);
        if (x >= bx && x <= bx + bw && y >= by && y <= by + bh) {
            __android_log_print(ANDROID_LOG_INFO, TAG, "button tap -> openFolderPicker");
            launch_folder_picker();
            return 0u;
        }

        return 0u;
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
