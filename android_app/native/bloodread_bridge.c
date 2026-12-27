#include <android/log.h>
#include <jni.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../android/AndroidApp.h"
#include "../ui_host_abi.h"

#define TAG "BloodRead"

/* External event codes posted by BloodReadActivity.java via BloodView.postEvent. */
#define BLOODREAD_EV_EXTERNAL         265u
#define BLOODREAD_EV_FOLDER_GRANTED   1001
#define BLOODREAD_EV_FOLDER_CANCELLED 1002

#define MAX_TREE_ENTRIES 64
#define MAX_CRUMBS       12
#define URI_CAP          512
#define NAME_CAP         128
#define HEADER_H         96.0f
#define CRUMB_H          32.0f
#define ROW_H            56.0f
#define ROW_GAP          8.0f

/* Implemented in android/host/native_activity.c (compiled with -DBLOOD_ANDROID_VIEW). */
extern int32_t blood_android_register_view(uint64_t java_vm);
extern jobject blood_android_open_context(void);

/* Exported by android_app/src/main.blood (pure Blood design tokens). */
extern uint32_t bloodread_palette_bg(int32_t mode_id);
extern uint32_t bloodread_palette_surface(int32_t mode_id);
extern uint32_t bloodread_palette_accent(int32_t mode_id);
extern uint32_t bloodread_palette_text(int32_t mode_id);
extern float bloodread_touch_target_dp(void);

typedef struct FolderEntry {
    bool is_dir;
    uint64_t size;
    char uri[URI_CAP];
    char name[NAME_CAP];
    char format_tag[8];
} FolderEntry;

typedef struct Crumb {
    char name[NAME_CAP];
    char uri[URI_CAP];
} Crumb;

static JavaVM *g_vm = NULL;
static jobject g_activity = NULL;
static jmethodID g_open_folder_mid = NULL;
static jmethodID g_list_tree_mid = NULL;

static int32_t g_theme_mode = 0; /* 0=Light, 1=Dark, 2=OLED */
static uint64_t g_active_handle = 1u;
static bool g_dirty = true;
static float g_width_dp = 432.0f;
static float g_height_dp = 960.0f;

static bool g_has_tree = false;
static char g_tree_uri[URI_CAP];
static Crumb g_crumbs[MAX_CRUMBS];
static int32_t g_crumb_count = 0;

static FolderEntry g_entries[MAX_TREE_ENTRIES];
static int32_t g_entry_count = 0;
static float g_scroll_y = 0.0f;
static float g_last_touch_y = 0.0f;
static float g_down_y = 0.0f;
static bool g_pointer_down = false;
static bool g_did_drag = false;

static char g_status_toast[160];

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

static QuadInst make_quad_clipped(
    float x, float y, float w, float h,
    float cx, float cy, float cw, float ch,
    float radius, uint32_t rgb) {
    QuadInst q = make_quad(x, y, w, h, radius, rgb);
    q.clip = (blood_f32x4){ cx, cy, cw, ch };
    return q;
}

static TextRun make_text_clipped(
    float x, float y, float w, float h,
    float cx, float cy, float cw, float ch,
    uint32_t off, uint32_t len,
    float size_sp, uint8_t face, uint8_t align,
    uint32_t rgb) {
    TextRun t;
    memset(&t, 0, sizeof(t));
    t.rect = (blood_f32x4){ x, y, w, h };
    t.clip = (blood_f32x4){ cx, cy, cw, ch };
    t.byte_off = off;
    t.byte_len = len;
    t.size_milli = (uint16_t)(size_sp * 64.0f);
    t.face = face;
    t.align = align;
    fill_text_rgba(t.rgba, rgb, 255u);
    return t;
}

static TextRun make_text(
    float x, float y, float w, float h,
    uint32_t off, uint32_t len,
    float size_sp, uint8_t face, uint8_t align,
    uint32_t rgb) {
    return make_text_clipped(x, y, w, h, 0.0f, 0.0f, g_width_dp, g_height_dp, off, len, size_sp, face, align, rgb);
}

static void get_empty_button_rect(float *out_x, float *out_y, float *out_w, float *out_h) {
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
    g_list_tree_mid = (*env)->GetMethodID(
        env, cls, "listTreeEntries", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    (*env)->DeleteLocalRef(env, cls);

    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void launch_folder_picker(void) {
    if (!g_activity || !g_open_folder_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    (*env)->CallVoidMethod(env, g_activity, g_open_folder_mid);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static bool ends_with_ci(const char *s, const char *suffix) {
    size_t sl = strlen(s);
    size_t xl = strlen(suffix);
    if (sl < xl) return false;
    for (size_t i = 0; i < xl; i++) {
        char a = s[sl - xl + i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return false;
    }
    return true;
}

static const char *detect_format_tag(const char *name) {
    if (ends_with_ci(name, ".cbz") || ends_with_ci(name, ".zip")) return "CBZ";
    if (ends_with_ci(name, ".cbr") || ends_with_ci(name, ".rar")) return "CBR";
    if (ends_with_ci(name, ".cb7") || ends_with_ci(name, ".7z")) return "CB7";
    if (ends_with_ci(name, ".pdf")) return "PDF";
    if (ends_with_ci(name, ".epub")) return "EPUB";
    return NULL;
}

static int compare_entries(const void *pa, const void *pb) {
    const FolderEntry *a = (const FolderEntry *)pa;
    const FolderEntry *b = (const FolderEntry *)pb;
    if (a->is_dir != b->is_dir) return a->is_dir ? -1 : 1;
    return strcasecmp(a->name, b->name);
}

static void extract_folder_name(const char *uri, char *out, size_t out_cap) {
    size_t len = strlen(uri);
    size_t start = 0;
    for (size_t i = 0; i < len; i++) {
        if (uri[i] == '/') start = i + 1;
        if (i + 2 < len && uri[i] == '%' &&
            ((uri[i + 1] == '3' && (uri[i + 2] == 'A' || uri[i + 2] == 'a')) ||
             (uri[i + 1] == '2' && (uri[i + 2] == 'F' || uri[i + 2] == 'f')))) {
            start = i + 3;
        }
    }
    size_t n = 0;
    for (size_t i = start; i < len && n + 1 < out_cap; i++) {
        if (i + 2 < len && uri[i] == '%' && uri[i + 1] == '2' && uri[i + 2] == '0') {
            out[n++] = ' ';
            i += 2;
        } else {
            out[n++] = uri[i];
        }
    }
    out[n] = '\0';
}

static void format_size(uint64_t bytes, char *out, size_t out_cap) {
    if (bytes < 1024u) {
        snprintf(out, out_cap, "%llu B", (unsigned long long)bytes);
    } else if (bytes < 1024u * 1024u) {
        snprintf(out, out_cap, "%llu KB", (unsigned long long)(bytes / 1024u));
    } else {
        uint64_t mb_x10 = (bytes * 10u) / (1024u * 1024u);
        snprintf(out, out_cap, "%llu.%llu MB",
            (unsigned long long)(mb_x10 / 10u),
            (unsigned long long)(mb_x10 % 10u));
    }
}

static void refresh_current_folder(void) {
    g_entry_count = 0;
    g_scroll_y = 0.0f;
    if (!g_has_tree || !g_activity || !g_list_tree_mid) return;

    const char *folder_uri = "";
    if (g_crumb_count > 1) {
        folder_uri = g_crumbs[g_crumb_count - 1].uri;
    }

    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;

    jstring jtree = (*env)->NewStringUTF(env, g_tree_uri);
    jstring jfolder = (*env)->NewStringUTF(env, folder_uri);
    jstring jres = (jstring)(*env)->CallObjectMethod(env, g_activity, g_list_tree_mid, jtree, jfolder);
    (*env)->DeleteLocalRef(env, jtree);
    (*env)->DeleteLocalRef(env, jfolder);

    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        jres = NULL;
    }

    if (jres != NULL) {
        const char *tsv = (*env)->GetStringUTFChars(env, jres, NULL);
        if (tsv != NULL) {
            const char *p = tsv;
            while (*p != '\0' && g_entry_count < MAX_TREE_ENTRIES) {
                const char *nl = strchr(p, '\n');
                size_t line_len = nl ? (size_t)(nl - p) : strlen(p);
                if (line_len > 0) {
                    char line[1024];
                    if (line_len >= sizeof(line)) line_len = sizeof(line) - 1;
                    memcpy(line, p, line_len);
                    line[line_len] = '\0';

                    /* Format: is_dir\tsize\tmime\turi\tname */
                    char *f0 = line;
                    char *t1 = strchr(f0, '\t');
                    if (t1) {
                        *t1++ = '\0';
                        char *t2 = strchr(t1, '\t');
                        if (t2) {
                            *t2++ = '\0';
                            char *t3 = strchr(t2, '\t');
                            if (t3) {
                                *t3++ = '\0';
                                char *t4 = strchr(t3, '\t');
                                if (t4) {
                                    *t4++ = '\0';
                                    bool is_dir = (f0[0] == '1');
                                    const char *fmt = is_dir ? "DIR" : detect_format_tag(t4);
                                    if (is_dir || fmt != NULL) {
                                        FolderEntry *e = &g_entries[g_entry_count++];
                                        memset(e, 0, sizeof(*e));
                                        e->is_dir = is_dir;
                                        e->size = strtoull(t1, NULL, 10);
                                        snprintf(e->uri, sizeof(e->uri), "%s", t3);
                                        snprintf(e->name, sizeof(e->name), "%s", t4);
                                        snprintf(e->format_tag, sizeof(e->format_tag), "%s", fmt);
                                    }
                                }
                            }
                        }
                    }
                }
                if (!nl) break;
                p = nl + 1;
            }
            (*env)->ReleaseStringUTFChars(env, jres, tsv);
        }
        (*env)->DeleteLocalRef(env, jres);
    }

    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
    if (g_entry_count > 1) {
        qsort(g_entries, (size_t)g_entry_count, sizeof(FolderEntry), compare_entries);
    }
    __android_log_print(ANDROID_LOG_INFO, TAG, "listed %d entries (depth=%d)", g_entry_count, g_crumb_count);
}

static uint32_t append_text(char *buf, uint32_t *cursor, uint32_t cap, const char *s, uint32_t *out_len) {
    uint32_t off = *cursor;
    uint32_t len = (uint32_t)strlen(s);
    if (off + len >= cap) {
        len = (off < cap) ? (cap - off) : 0u;
    }
    if (len > 0) {
        memcpy(buf + off, s, len);
        *cursor += len;
    }
    *out_len = len;
    return off;
}

static void render_frame(uint64_t handle) {
    float w = g_width_dp;
    float h = g_height_dp;
    float pad = 16.0f;

    uint32_t bg = bloodread_palette_bg(g_theme_mode);
    uint32_t surface = bloodread_palette_surface(g_theme_mode);
    uint32_t accent = bloodread_palette_accent(g_theme_mode);
    uint32_t text_primary = bloodread_palette_text(g_theme_mode);
    uint32_t text_secondary = (g_theme_mode == 0) ? 0x5F6268u : ((g_theme_mode == 1) ? 0xA1A4AAu : 0x8E9196u);
    uint32_t white = 0xFFFFFFu;

    static QuadInst quads[MAX_TREE_ENTRIES + 8];
    static TextRun runs[MAX_TREE_ENTRIES * 2 + 12];
    static char text_buf[16384];
    uint32_t qn = 0;
    uint32_t rn = 0;
    uint32_t tcur = 0;
    uint32_t tlen = 0;
    uint32_t toff = 0;

    static const char *theme_names[3] = { "Light", "Dark", "OLED" };
    const char *theme_label = theme_names[g_theme_mode % 3];

    /* Background + top surface header. */
    quads[qn++] = make_quad(0.0f, 0.0f, w, h, 0.0f, bg);
    quads[qn++] = make_quad(0.0f, 0.0f, w, HEADER_H, 0.0f, surface);

    if (!g_has_tree) {
        /* Empty Library state: 1 sentence + 1 filled button. */
        float bx, by, bw, bh;
        get_empty_button_rect(&bx, &by, &bw, &bh);
        quads[qn++] = make_quad(bx, by, bw, bh, 8.0f, accent);

        toff = append_text(text_buf, &tcur, sizeof(text_buf), "Library", &tlen);
        runs[rn++] = make_text(pad, 48.0f, w - pad * 2.0f, 32.0f, toff, tlen, 22.0f, 2u, 0u, text_primary);

        toff = append_text(text_buf, &tcur, sizeof(text_buf), theme_label, &tlen);
        runs[rn++] = make_text(pad, 48.0f, w - pad * 2.0f, 32.0f, toff, tlen, 14.0f, 1u, 2u, accent);

        toff = append_text(text_buf, &tcur, sizeof(text_buf), "No folders added yet.", &tlen);
        runs[rn++] = make_text(pad, (h * 0.5f) - 28.0f, w - pad * 2.0f, 24.0f, toff, tlen, 14.0f, 0u, 1u, text_primary);

        toff = append_text(text_buf, &tcur, sizeof(text_buf), "Choose folder", &tlen);
        runs[rn++] = make_text(bx, by + 14.0f, bw, 22.0f, toff, tlen, 14.0f, 1u, 1u, white);
    } else {
        /* Real Folders hierarchy view. */
        const char *left_label = (g_crumb_count > 1) ? "< Back" : "Folders";
        toff = append_text(text_buf, &tcur, sizeof(text_buf), left_label, &tlen);
        runs[rn++] = make_text(pad, 48.0f, w - 160.0f, 32.0f, toff, tlen,
            (g_crumb_count > 1) ? 16.0f : 22.0f, 2u, 0u, text_primary);

        toff = append_text(text_buf, &tcur, sizeof(text_buf), "Change", &tlen);
        runs[rn++] = make_text(w - 148.0f, 48.0f, 68.0f, 32.0f, toff, tlen, 14.0f, 1u, 2u, text_secondary);

        toff = append_text(text_buf, &tcur, sizeof(text_buf), theme_label, &tlen);
        runs[rn++] = make_text(w - 76.0f, 48.0f, 60.0f, 32.0f, toff, tlen, 14.0f, 1u, 2u, accent);

        /* Breadcrumb line. */
        char crumb_line[256];
        crumb_line[0] = '\0';
        for (int32_t i = 0; i < g_crumb_count; i++) {
            if (i > 0) strncat(crumb_line, " / ", sizeof(crumb_line) - strlen(crumb_line) - 1);
            strncat(crumb_line, g_crumbs[i].name, sizeof(crumb_line) - strlen(crumb_line) - 1);
        }
        toff = append_text(text_buf, &tcur, sizeof(text_buf), crumb_line, &tlen);
        runs[rn++] = make_text(pad, HEADER_H + 10.0f, w - pad * 2.0f, 20.0f, toff, tlen, 12.0f, 1u, 0u, text_secondary);

        float list_top = HEADER_H + CRUMB_H + 8.0f;
        float list_h = h - list_top - 48.0f;

        if (g_entry_count == 0) {
            toff = append_text(text_buf, &tcur, sizeof(text_buf), "No supported books or subfolders here.", &tlen);
            runs[rn++] = make_text(pad, list_top + 48.0f, w - pad * 2.0f, 24.0f, toff, tlen, 14.0f, 0u, 1u, text_secondary);
        } else {
            for (int32_t i = 0; i < g_entry_count; i++) {
                float ry = list_top + (float)i * (ROW_H + ROW_GAP) - g_scroll_y;
                if (ry + ROW_H < list_top || ry > list_top + list_h) continue;

                FolderEntry *e = &g_entries[i];
                quads[qn++] = make_quad_clipped(
                    pad, ry, w - pad * 2.0f, ROW_H,
                    0.0f, list_top, w, list_h,
                    8.0f, surface);

                char meta[48];
                if (e->is_dir) {
                    snprintf(meta, sizeof(meta), "Folder");
                } else {
                    char sz[24];
                    format_size(e->size, sz, sizeof(sz));
                    snprintf(meta, sizeof(meta), "%s  %s", e->format_tag, sz);
                }

                toff = append_text(text_buf, &tcur, sizeof(text_buf), e->name, &tlen);
                runs[rn++] = make_text_clipped(
                    pad + 12.0f, ry + 10.0f, w - pad * 2.0f - 24.0f, 20.0f,
                    0.0f, list_top, w, list_h,
                    toff, tlen, 14.0f, 1u, 0u, text_primary);

                toff = append_text(text_buf, &tcur, sizeof(text_buf), meta, &tlen);
                runs[rn++] = make_text_clipped(
                    pad + 12.0f, ry + 31.0f, w - pad * 2.0f - 24.0f, 16.0f,
                    0.0f, list_top, w, list_h,
                    toff, tlen, 11.0f, 1u, 0u, e->is_dir ? accent : text_secondary);
            }
        }

        if (g_status_toast[0] != '\0') {
            toff = append_text(text_buf, &tcur, sizeof(text_buf), g_status_toast, &tlen);
            runs[rn++] = make_text(pad, h - 72.0f, w - pad * 2.0f, 20.0f, toff, tlen, 12.0f, 1u, 1u, accent);
        }
    }

    uint64_t ok = blood_ui_present_frame(
        handle,
        quads, qn,
        NULL, 0u,
        NULL, 0u,
        runs, rn,
        (const uint8_t *)text_buf, (uint64_t)tcur,
        NULL, 0u,
        NULL, 0u,
        NULL, 0u,
        0u, 0u);
    (void)ok;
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
            g_list_tree_mid = NULL;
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
            size_t n = text_len < URI_CAP - 1 ? text_len : URI_CAP - 1;
            memcpy(g_tree_uri, text, n);
            g_tree_uri[n] = '\0';
            g_has_tree = true;
            g_crumb_count = 1;
            extract_folder_name(g_tree_uri, g_crumbs[0].name, NAME_CAP);
            snprintf(g_crumbs[0].uri, URI_CAP, "%s", g_tree_uri);
            g_status_toast[0] = '\0';
            refresh_current_folder();
            g_dirty = true;
            return BLOOD_ANDROID_REQ_WANTS_FRAME | BLOOD_ANDROID_REQ_SNAPSHOT;
        }
        return 0u;
    }

    if (kind == BLOOD_ANDROID_EV_RESIZE) {
        g_width_dp = (float)a / 16.0f;
        g_height_dp = (float)b / 16.0f;
        g_dirty = true;
        return BLOOD_ANDROID_REQ_WANTS_FRAME;
    }

    if (kind == BLOOD_ANDROID_EV_DOWN) {
        g_pointer_down = true;
        g_did_drag = false;
        g_down_y = (float)b / 16.0f;
        g_last_touch_y = g_down_y;
        return 0u;
    }

    if (kind == BLOOD_ANDROID_EV_MOVE && g_pointer_down && g_has_tree) {
        float y = (float)b / 16.0f;
        float dy = g_last_touch_y - y;
        if (fabsf(y - g_down_y) > 8.0f) g_did_drag = true;
        if (g_did_drag) {
            float max_scroll = (float)g_entry_count * (ROW_H + ROW_GAP) - (g_height_dp - HEADER_H - CRUMB_H - 64.0f);
            if (max_scroll < 0.0f) max_scroll = 0.0f;
            g_scroll_y += dy;
            if (g_scroll_y < 0.0f) g_scroll_y = 0.0f;
            if (g_scroll_y > max_scroll) g_scroll_y = max_scroll;
            g_last_touch_y = y;
            g_dirty = true;
            return BLOOD_ANDROID_REQ_WANTS_FRAME;
        }
        return 0u;
    }

    if (kind == BLOOD_ANDROID_EV_UP) {
        g_pointer_down = false;
        if (g_did_drag) {
            g_did_drag = false;
            return 0u;
        }
        float x = (float)a / 16.0f;
        float y = (float)b / 16.0f;

        /* Header actions. */
        if (y <= HEADER_H) {
            if (x >= g_width_dp - 80.0f) {
                g_theme_mode = (g_theme_mode + 1) % 3;
                g_dirty = true;
                return BLOOD_ANDROID_REQ_WANTS_FRAME | BLOOD_ANDROID_REQ_SNAPSHOT;
            }
            if (g_has_tree && x >= g_width_dp - 160.0f) {
                launch_folder_picker();
                return 0u;
            }
            if (g_has_tree && g_crumb_count > 1 && x <= 140.0f) {
                g_crumb_count--;
                g_status_toast[0] = '\0';
                refresh_current_folder();
                g_dirty = true;
                return BLOOD_ANDROID_REQ_WANTS_FRAME;
            }
            return 0u;
        }

        if (!g_has_tree) {
            float bx, by, bw, bh;
            get_empty_button_rect(&bx, &by, &bw, &bh);
            if (x >= bx && x <= bx + bw && y >= by && y <= by + bh) {
                launch_folder_picker();
                return 0u;
            }
            return 0u;
        }

        /* Folder list row hit-testing. */
        float list_top = HEADER_H + CRUMB_H + 8.0f;
        if (y >= list_top) {
            int32_t idx = (int32_t)((y - list_top + g_scroll_y) / (ROW_H + ROW_GAP));
            if (idx >= 0 && idx < g_entry_count) {
                FolderEntry *e = &g_entries[idx];
                if (e->is_dir) {
                    if (g_crumb_count < MAX_CRUMBS) {
                        snprintf(g_crumbs[g_crumb_count].name, NAME_CAP, "%s", e->name);
                        snprintf(g_crumbs[g_crumb_count].uri, URI_CAP, "%s", e->uri);
                        g_crumb_count++;
                        g_status_toast[0] = '\0';
                        refresh_current_folder();
                        g_dirty = true;
                        return BLOOD_ANDROID_REQ_WANTS_FRAME;
                    }
                } else {
                    snprintf(g_status_toast, sizeof(g_status_toast), "Selected %s (%s)", e->name, e->format_tag);
                    __android_log_print(ANDROID_LOG_INFO, TAG, "selected book: %s [%s]", e->name, e->format_tag);
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
            }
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
