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

#define BLOODREAD_EV_PINCH            259u
#define BLOODREAD_EV_EXTERNAL         265u
#define BLOODREAD_EV_FOLDER_GRANTED   1001
#define BLOODREAD_EV_FOLDER_CANCELLED 1002
#define BLOODREAD_EV_VOL_NEXT         1003
#define BLOODREAD_EV_VOL_PREV         1004
#define BLOODREAD_EV_SEARCH_QUERY     1005
#define BLOODREAD_EV_JUMP_PAGE        1006
#define BLOODREAD_EV_PDF_RETRY_PW     1007

#define MAX_TREE_ENTRIES 256
#define MAX_TREES        8
#define MAX_CRUMBS       12
#define URI_CAP          512
#define NAME_CAP         128
#define HEADER_H         96.0f
#define CRUMB_H          32.0f
#define ROW_H            56.0f
#define ROW_GAP          8.0f
#define PAGE_IMAGE_ID    1u
/* Keep page bitmap comfortably under image_store.h's 16 MiB cap. */
#define PAGE_MAX_W       1080
#define PAGE_MAX_H       1920
#define COVER_TEX_W      180
#define COVER_TEX_H      270
#define MAX_CACHED_COVERS 24

extern int32_t blood_android_register_view(uint64_t java_vm);
extern jobject blood_android_open_context(void);

extern uint32_t bloodread_palette_bg(int32_t mode_id);
extern uint32_t bloodread_palette_surface(int32_t mode_id);
extern uint32_t bloodread_palette_accent(int32_t mode_id);
extern uint32_t bloodread_palette_text(int32_t mode_id);
extern float bloodread_touch_target_dp(void);
extern uint32_t bloodread_build_icon_atlas(void);
extern int32_t bloodread_parse_epub(void);
extern uint64_t bloodread_extract_epub_cover(void);

JNIEXPORT jint JNICALL Java_com_vinny_bloodread_BloodReadActivity_nativeParseEpub(
    JNIEnv *env, jclass clazz, jbyteArray data,
    jobject out_titles, jobject out_texts, jobjectArray out_meta);
JNIEXPORT jbyteArray JNICALL Java_com_vinny_bloodread_BloodReadActivity_nativeExtractEpubCover(
    JNIEnv *env, jclass clazz, jbyteArray data);

typedef struct FolderEntry {
    bool is_dir;
    uint64_t size;
    char uri[URI_CAP];
    char name[NAME_CAP];
    char format_tag[8];
    int32_t saved_page;
    uint32_t cover_id;
    int32_t cover_w;
    int32_t cover_h;
    bool cover_tried;
} FolderEntry;

typedef struct Crumb {
    char name[NAME_CAP];
    char uri[URI_CAP];
} Crumb;

static JavaVM *g_vm = NULL;
static jobject g_activity = NULL;
static jmethodID g_open_folder_mid = NULL;
static jmethodID g_list_tree_mid = NULL;
static jmethodID g_open_book_mid = NULL;
static jmethodID g_render_page_mid = NULL;
static jmethodID g_last_w_mid = NULL;
static jmethodID g_last_h_mid = NULL;
static jmethodID g_close_book_mid = NULL;
static jmethodID g_save_int_mid = NULL;
static jmethodID g_load_int_mid = NULL;
static jmethodID g_save_str_mid = NULL;
static jmethodID g_load_str_mid = NULL;
static jmethodID g_save_prog_mid = NULL;
static jmethodID g_load_page_mid = NULL;
static jmethodID g_load_last_book_mid = NULL;
static jmethodID g_keep_screen_mid = NULL;
static jmethodID g_clear_cache_mid = NULL;
static jmethodID g_manga_dir_mid = NULL;
static jmethodID g_cover_mid = NULL;
static jmethodID g_cover_w_mid = NULL;
static jmethodID g_cover_h_mid = NULL;
static jmethodID g_search_mid = NULL;
static jmethodID g_fullscreen_mid = NULL;
static jmethodID g_brand_logo_mid = NULL;
static jmethodID g_repaginate_mid = NULL;
static jmethodID g_page_count_mid = NULL;
static jmethodID g_chapters_mid = NULL;
static jmethodID g_pdf_pw_mid = NULL;
static jmethodID g_pdf_search_mid = NULL;
static uint32_t g_icon_atlas_id = 0u;
static uint32_t g_logo_id = 0u;
static int32_t g_epub_font_scale = 100;
static int32_t g_cached_covers = 0;

static int32_t g_theme_mode = 0; /* 0=Light, 1=Dark, 2=OLED */
static uint64_t g_active_handle = 1u;
static bool g_dirty = true;
static float g_width_dp = 432.0f;
static float g_height_dp = 960.0f;

static bool g_has_tree = false;
static char g_tree_uri[URI_CAP];
static char g_tree_uris[MAX_TREES][URI_CAP];
static int32_t g_tree_count = 0;
static Crumb g_crumbs[MAX_CRUMBS];
static int32_t g_crumb_count = 0;

static FolderEntry g_entries[MAX_TREE_ENTRIES];
static int32_t g_entry_count = 0;
static float g_scroll_y = 0.0f;
static float g_last_touch_y = 0.0f;
static float g_down_y = 0.0f;
static bool g_pointer_down = false;
static bool g_did_drag = false;

static bool g_in_library = true; /* true = Library grid, false = Folders tree */
static int32_t g_filter = 0;     /* 0=All, 1=Comics, 2=PDF, 3=EPUB */
static char g_search_query[64];

static char g_status_toast[160];

/* Reader state. */
static bool g_in_reader = false;
static bool g_reader_overlay = false;
static bool g_quick_sheet = false;
static bool g_reader_rtl = false;
static int32_t g_fit_mode = 0;      /* 0=Fit width, 1=Fit height, 2=Original */
static int32_t g_page_mode = 0;     /* 0=Single, 1=Double, 2=Continuous */
static bool g_keep_screen_on = true;
static bool g_volume_keys = true;
static float g_zoom = 1.0f;
static float g_pan_x = 0.0f;
static float g_pan_y = 0.0f;
static float g_last_touch_x = 0.0f;
static char g_sheet_note[64];
static char g_book_title[NAME_CAP];
static char g_book_uri[URI_CAP];
static char g_book_fmt[8];
static int32_t g_book_page = 0;
static int32_t g_book_total_pages = 0;
static int32_t g_page_tex_w = 0;
static int32_t g_page_tex_h = 0;
static uint32_t g_page_image_id = 0u;
static bool g_page_uploaded = false;
static int32_t g_pending_page = -1;

/* Last book record for the "Continue reading" card. */
static bool g_has_last_book = false;
static char g_last_book_uri[URI_CAP];
static char g_last_book_name[NAME_CAP];
static char g_last_book_fmt[8];
static int32_t g_last_book_page = 0;
static int32_t g_last_book_total = 0;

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

static QuadInst make_quad_alpha(float x, float y, float w, float h, float radius, uint32_t rgb, float alpha) {
    QuadInst q;
    memset(&q, 0, sizeof(q));
    q.rect = (blood_f32x4){ x, y, w, h };
    q.clip = (blood_f32x4){ 0.0f, 0.0f, g_width_dp, g_height_dp };
    q.kind = 0u;
    q.flags = 0u;
    q.radii = (blood_f16x4){ (_Float16)radius, (_Float16)radius, (_Float16)radius, (_Float16)radius };
    q.fill = hex_to_f16_rgba(rgb, alpha);
    return q;
}

static QuadInst make_quad(float x, float y, float w, float h, float radius, uint32_t rgb) {
    return make_quad_alpha(x, y, w, h, radius, rgb, 1.0f);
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
    g_open_book_mid = (*env)->GetMethodID(
        env, cls, "openBook", "(Ljava/lang/String;Ljava/lang/String;)I");
    g_render_page_mid = (*env)->GetMethodID(env, cls, "renderBookPage", "(III)[B");
    g_last_w_mid = (*env)->GetMethodID(env, cls, "getLastPageWidth", "()I");
    g_last_h_mid = (*env)->GetMethodID(env, cls, "getLastPageHeight", "()I");
    g_close_book_mid = (*env)->GetMethodID(env, cls, "closeBook", "()V");
    g_save_int_mid = (*env)->GetMethodID(env, cls, "savePrefInt", "(Ljava/lang/String;I)V");
    g_load_int_mid = (*env)->GetMethodID(env, cls, "loadPrefInt", "(Ljava/lang/String;I)I");
    g_save_str_mid = (*env)->GetMethodID(env, cls, "savePrefString", "(Ljava/lang/String;Ljava/lang/String;)V");
    g_load_str_mid = (*env)->GetMethodID(env, cls, "loadPrefString", "(Ljava/lang/String;)Ljava/lang/String;");
    g_save_prog_mid = (*env)->GetMethodID(
        env, cls, "saveBookProgress", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;II)V");
    g_load_page_mid = (*env)->GetMethodID(env, cls, "loadBookPage", "(Ljava/lang/String;)I");
    g_load_last_book_mid = (*env)->GetMethodID(env, cls, "loadLastBook", "()Ljava/lang/String;");
    g_keep_screen_mid = (*env)->GetMethodID(env, cls, "setKeepScreenOn", "(Z)V");
    g_clear_cache_mid = (*env)->GetMethodID(env, cls, "clearTempCache", "()V");
    g_manga_dir_mid = (*env)->GetMethodID(env, cls, "getActiveMangaDirection", "()I");
    g_cover_mid = (*env)->GetMethodID(env, cls, "extractCoverThumbnail", "(Ljava/lang/String;Ljava/lang/String;II)[B");
    g_cover_w_mid = (*env)->GetMethodID(env, cls, "getLastCoverWidth", "()I");
    g_cover_h_mid = (*env)->GetMethodID(env, cls, "getLastCoverHeight", "()I");
    g_search_mid = (*env)->GetMethodID(env, cls, "openSearchDialog", "(Ljava/lang/String;)V");
    g_fullscreen_mid = (*env)->GetMethodID(env, cls, "setImmersiveFullscreen", "(Z)V");
    g_brand_logo_mid = (*env)->GetMethodID(env, cls, "buildBrandLogo", "()[B");
    g_repaginate_mid = (*env)->GetMethodID(env, cls, "repaginateEpub", "(II)I");
    g_page_count_mid = (*env)->GetMethodID(env, cls, "getActivePageCount", "()I");
    g_chapters_mid = (*env)->GetMethodID(env, cls, "openChapterPicker", "()V");
    g_pdf_pw_mid = (*env)->GetMethodID(env, cls, "openPdfPasswordDialog", "(Ljava/lang/String;Ljava/lang/String;)V");
    g_pdf_search_mid = (*env)->GetMethodID(env, cls, "openPdfSearchDialog", "(I)V");
    static const JNINativeMethod epub_methods[] = {
        {
            "nativeParseEpub",
            "([BLjava/util/List;Ljava/util/List;[Ljava/lang/String;)I",
            (void *)Java_com_vinny_bloodread_BloodReadActivity_nativeParseEpub,
        },
        {
            "nativeExtractEpubCover",
            "([B)[B",
            (void *)Java_com_vinny_bloodread_BloodReadActivity_nativeExtractEpubCover,
        },
    };
    jint reg_rc = (*env)->RegisterNatives(env, cls, epub_methods, 2);
    __android_log_print(ANDROID_LOG_INFO, "BloodRead", "RegisterNatives(epub) rc=%d", (int)reg_rc);
    (*env)->DeleteLocalRef(env, cls);

    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void apply_immersive_fullscreen(bool enabled) {
    if (!g_activity || !g_fullscreen_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    (*env)->CallVoidMethod(env, g_activity, g_fullscreen_mid, (jboolean)(enabled ? JNI_TRUE : JNI_FALSE));
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void ensure_brand_logo(uint64_t handle) {
    if (g_logo_id != 0u || !g_activity || !g_brand_logo_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    jbyteArray jbytes = (jbyteArray)(*env)->CallObjectMethod(env, g_activity, g_brand_logo_mid);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        jbytes = NULL;
    }
    if (jbytes != NULL) {
        jsize len = (*env)->GetArrayLength(env, jbytes);
        if (len == 128 * 128 * 4) {
            jbyte *ptr = (*env)->GetByteArrayElements(env, jbytes, NULL);
            if (ptr != NULL) {
                uint64_t id = blood_ui_image(
                    handle, 0u, (const uint8_t *)ptr, (uint64_t)len, 128u, 128u);
                (*env)->ReleaseByteArrayElements(env, jbytes, ptr, JNI_ABORT);
                if (id > 0u) g_logo_id = (uint32_t)id;
            }
        }
        (*env)->DeleteLocalRef(env, jbytes);
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void launch_pdf_pw_dialog(const char *uri, const char *name) {
    if (!g_activity || !g_pdf_pw_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    jstring juri = (*env)->NewStringUTF(env, uri);
    jstring jname = (*env)->NewStringUTF(env, name);
    (*env)->CallVoidMethod(env, g_activity, g_pdf_pw_mid, juri, jname);
    (*env)->DeleteLocalRef(env, juri);
    (*env)->DeleteLocalRef(env, jname);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void launch_pdf_search_dialog(void) {
    if (!g_activity || !g_pdf_search_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    (*env)->CallVoidMethod(env, g_activity, g_pdf_search_mid, (jint)g_book_page);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void launch_chapter_picker(void) {
    if (!g_activity || !g_chapters_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    (*env)->CallVoidMethod(env, g_activity, g_chapters_mid);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void adjust_epub_font(int32_t delta) {
    if (!g_activity || !g_repaginate_mid || strcmp(g_book_fmt, "EPUB") != 0) return;
    int32_t next = g_epub_font_scale + delta;
    if (next < 80) next = 80;
    if (next > 150) next = 150;
    if (next == g_epub_font_scale) return;

    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    jint new_page = (*env)->CallIntMethod(env, g_activity, g_repaginate_mid, (jint)next, (jint)g_book_page);
    jint new_total = (*env)->CallIntMethod(env, g_activity, g_page_count_mid);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    else {
        g_epub_font_scale = next;
        g_book_total_pages = (int32_t)new_total;
        g_book_page = (int32_t)new_page;
        g_pending_page = g_book_page;
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static uint8_t *g_atlas_buf = NULL;

void bloodread_icon_atlas_put(uint32_t px_idx, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!g_atlas_buf || px_idx >= (768u * 64u)) return;
    size_t off = (size_t)px_idx * 4u;
    g_atlas_buf[off + 0] = r;
    g_atlas_buf[off + 1] = g;
    g_atlas_buf[off + 2] = b;
    g_atlas_buf[off + 3] = a;
}

static void ensure_icon_atlas(uint64_t handle) {
    ensure_brand_logo(handle);
    if (g_icon_atlas_id != 0u) return;
    const size_t atlas_len = (size_t)768u * 64u * 4u;
    uint8_t *buf = (uint8_t *)calloc(1u, atlas_len);
    if (!buf) return;
    g_atlas_buf = buf;
    uint32_t rendered = bloodread_build_icon_atlas();
    g_atlas_buf = NULL;
    uint64_t id = 0u;
    if (rendered > 0u) {
        id = blood_ui_image(handle, 0u, buf, (uint64_t)atlas_len, 768u, 64u);
        if (id > 0u) g_icon_atlas_id = (uint32_t)id;
    }
    __android_log_print(
        ANDROID_LOG_INFO, "BloodRead",
        "iconify atlas rendered=%u/12 id=%u", rendered, g_icon_atlas_id);
    free(buf);
}

static ImageInst make_logo(float x, float y, float size, uint32_t rgb) {
    ImageInst m;
    memset(&m, 0, sizeof(m));
    m.rect = (blood_f32x4){ x, y, size, size };
    m.clip = (blood_f32x4){ 0.0f, 0.0f, g_width_dp, g_height_dp };
    m.uv = (blood_f32x4){ 0.0f, 0.0f, 1.0f, 1.0f };
    m.tint = hex_to_f16_rgba(rgb, 1.0f);
    m.image = g_logo_id;
    m.flags = 0u;
    return m;
}

static ImageInst make_icon(int32_t icon_idx, float x, float y, float size, uint32_t rgb) {
    ImageInst m;
    memset(&m, 0, sizeof(m));
    float u0 = (float)icon_idx / 12.0f;
    float u1 = (float)(icon_idx + 1) / 12.0f;
    m.rect = (blood_f32x4){ x, y, size, size };
    m.clip = (blood_f32x4){ 0.0f, 0.0f, g_width_dp, g_height_dp };
    m.uv = (blood_f32x4){ u0, 0.0f, u1, 1.0f };
    m.tint = hex_to_f16_rgba(rgb, 1.0f);
    m.image = g_icon_atlas_id;
    m.flags = 0u;
    return m;
}

static void apply_keep_screen_on(bool on) {
    if (!g_activity || !g_keep_screen_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    (*env)->CallVoidMethod(env, g_activity, g_keep_screen_mid, (jboolean)(on ? JNI_TRUE : JNI_FALSE));
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void invoke_clear_cache(void) {
    if (!g_activity || !g_clear_cache_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    (*env)->CallVoidMethod(env, g_activity, g_clear_cache_mid);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void release_all_covers(uint64_t handle) {
    for (int32_t i = 0; i < g_entry_count; i++) {
        if (g_entries[i].cover_id != 0u) {
            blood_ui_image_release(handle, (uint64_t)g_entries[i].cover_id);
            g_entries[i].cover_id = 0u;
        }
        g_entries[i].cover_tried = false;
    }
    g_cached_covers = 0;
}

static bool load_one_pending_cover(uint64_t handle) {
    if (!g_in_library || g_in_reader || g_cached_covers >= MAX_CACHED_COVERS) return false;
    if (!g_activity || !g_cover_mid) return false;
    int32_t target = -1;
    for (int32_t i = 0; i < g_entry_count; i++) {
        FolderEntry *e = &g_entries[i];
        if (!e->is_dir && !e->cover_tried &&
            (strcmp(e->format_tag, "PDF") == 0 || strcmp(e->format_tag, "CBZ") == 0)) {
            target = i;
            break;
        }
    }
    if (target < 0) return false;

    FolderEntry *e = &g_entries[target];
    e->cover_tried = true;

    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return false;

    jstring juri = (*env)->NewStringUTF(env, e->uri);
    jstring jfmt = (*env)->NewStringUTF(env, e->format_tag);
    jbyteArray jbytes = (jbyteArray)(*env)->CallObjectMethod(
        env, g_activity, g_cover_mid, juri, jfmt, (jint)COVER_TEX_W, (jint)COVER_TEX_H);
    (*env)->DeleteLocalRef(env, juri);
    (*env)->DeleteLocalRef(env, jfmt);

    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        jbytes = NULL;
    }
    if (jbytes != NULL) {
        jint cw = (*env)->CallIntMethod(env, g_activity, g_cover_w_mid);
        jint ch = (*env)->CallIntMethod(env, g_activity, g_cover_h_mid);
        jsize len = (*env)->GetArrayLength(env, jbytes);
        if (cw > 0 && ch > 0 && len == (jsize)(cw * ch * 4)) {
            jbyte *ptr = (*env)->GetByteArrayElements(env, jbytes, NULL);
            if (ptr != NULL) {
                uint64_t id = blood_ui_image(
                    handle, 0u,
                    (const uint8_t *)ptr, (uint64_t)len,
                    (uint64_t)cw, (uint64_t)ch);
                (*env)->ReleaseByteArrayElements(env, jbytes, ptr, JNI_ABORT);
                if (id > 0u) {
                    e->cover_id = (uint32_t)id;
                    e->cover_w = cw;
                    e->cover_h = ch;
                    g_cached_covers++;
                }
            }
        }
        (*env)->DeleteLocalRef(env, jbytes);
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
    return true;
}

static void save_pref_int(const char *key, int32_t val) {
    if (!g_activity || !g_save_int_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    jstring jkey = (*env)->NewStringUTF(env, key);
    (*env)->CallVoidMethod(env, g_activity, g_save_int_mid, jkey, (jint)val);
    (*env)->DeleteLocalRef(env, jkey);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static int32_t load_pref_int(const char *key, int32_t def_val) {
    if (!g_activity || !g_load_int_mid) return def_val;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return def_val;
    jstring jkey = (*env)->NewStringUTF(env, key);
    jint v = (*env)->CallIntMethod(env, g_activity, g_load_int_mid, jkey, (jint)def_val);
    (*env)->DeleteLocalRef(env, jkey);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        v = def_val;
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
    return (int32_t)v;
}

static void save_pref_str(const char *key, const char *val) {
    if (!g_activity || !g_save_str_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    jstring jkey = (*env)->NewStringUTF(env, key);
    jstring jval = val ? (*env)->NewStringUTF(env, val) : NULL;
    (*env)->CallVoidMethod(env, g_activity, g_save_str_mid, jkey, jval);
    (*env)->DeleteLocalRef(env, jkey);
    if (jval) (*env)->DeleteLocalRef(env, jval);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void save_book_progress(void) {
    if (!g_in_reader || g_book_uri[0] == '\0' || !g_activity || !g_save_prog_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    jstring juri = (*env)->NewStringUTF(env, g_book_uri);
    jstring jname = (*env)->NewStringUTF(env, g_book_title);
    jstring jfmt = (*env)->NewStringUTF(env, g_book_fmt);
    (*env)->CallVoidMethod(
        env, g_activity, g_save_prog_mid,
        juri, jname, jfmt, (jint)g_book_page, (jint)g_book_total_pages);
    (*env)->DeleteLocalRef(env, juri);
    (*env)->DeleteLocalRef(env, jname);
    (*env)->DeleteLocalRef(env, jfmt);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);

    g_has_last_book = true;
    snprintf(g_last_book_uri, URI_CAP, "%s", g_book_uri);
    snprintf(g_last_book_name, NAME_CAP, "%s", g_book_title);
    snprintf(g_last_book_fmt, sizeof(g_last_book_fmt), "%s", g_book_fmt);
    g_last_book_page = g_book_page;
    g_last_book_total = g_book_total_pages;
}

static int32_t load_book_page(const char *uri) {
    if (!uri || uri[0] == '\0' || !g_activity || !g_load_page_mid) return 0;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return 0;
    jstring juri = (*env)->NewStringUTF(env, uri);
    jint p = (*env)->CallIntMethod(env, g_activity, g_load_page_mid, juri);
    (*env)->DeleteLocalRef(env, juri);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        p = 0;
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
    return p > 0 ? (int32_t)p : 0;
}

static void restore_last_book(void) {
    g_has_last_book = false;
    if (!g_activity || !g_load_last_book_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    jstring jres = (jstring)(*env)->CallObjectMethod(env, g_activity, g_load_last_book_mid);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        jres = NULL;
    }
    if (jres) {
        const char *tsv = (*env)->GetStringUTFChars(env, jres, NULL);
        if (tsv && tsv[0] != '\0') {
            char line[1024];
            snprintf(line, sizeof(line), "%s", tsv);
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
                            g_has_last_book = true;
                            snprintf(g_last_book_uri, URI_CAP, "%s", f0);
                            snprintf(g_last_book_name, NAME_CAP, "%s", t1);
                            snprintf(g_last_book_fmt, sizeof(g_last_book_fmt), "%s", t2);
                            g_last_book_page = atoi(t3);
                            g_last_book_total = atoi(t4);
                        }
                    }
                }
            }
        }
        if (tsv) (*env)->ReleaseStringUTFChars(env, jres, tsv);
        (*env)->DeleteLocalRef(env, jres);
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void extract_folder_name(const char *uri, char *out, size_t out_cap);

static void save_tree_uris(void) {
    char packed[MAX_TREES * URI_CAP];
    packed[0] = '\0';
    for (int32_t i = 0; i < g_tree_count; i++) {
        if (i > 0) strncat(packed, "\n", sizeof(packed) - strlen(packed) - 1);
        strncat(packed, g_tree_uris[i], sizeof(packed) - strlen(packed) - 1);
    }
    save_pref_str("tree_uris", packed);
    save_pref_str("tree_uri", (g_tree_count > 0) ? g_tree_uris[0] : "");
}

static bool add_tree_uri(const char *uri) {
    if (!uri || uri[0] == '\0') return false;
    for (int32_t i = 0; i < g_tree_count; i++) {
        if (strcmp(g_tree_uris[i], uri) == 0) {
            snprintf(g_tree_uri, URI_CAP, "%s", uri);
            g_has_tree = true;
            return false;
        }
    }
    if (g_tree_count >= MAX_TREES) return false;
    snprintf(g_tree_uris[g_tree_count], URI_CAP, "%s", uri);
    g_tree_count++;
    snprintf(g_tree_uri, URI_CAP, "%s", uri);
    g_has_tree = true;
    save_tree_uris();
    return true;
}

static void restore_tree_uri(void) {
    if (!g_activity || !g_load_str_mid) return;
    g_tree_count = 0;
    g_has_tree = false;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;

    jstring jkey = (*env)->NewStringUTF(env, "tree_uris");
    jstring jres = (jstring)(*env)->CallObjectMethod(env, g_activity, g_load_str_mid, jkey);
    (*env)->DeleteLocalRef(env, jkey);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); jres = NULL; }
    if (jres) {
        const char *packed = (*env)->GetStringUTFChars(env, jres, NULL);
        if (packed && packed[0] != '\0') {
            const char *p = packed;
            while (*p != '\0' && g_tree_count < MAX_TREES) {
                const char *nl = strchr(p, '\n');
                size_t len = nl ? (size_t)(nl - p) : strlen(p);
                if (len > 0 && len < URI_CAP) {
                    memcpy(g_tree_uris[g_tree_count], p, len);
                    g_tree_uris[g_tree_count][len] = '\0';
                    g_tree_count++;
                }
                if (!nl) break;
                p = nl + 1;
            }
        }
        if (packed) (*env)->ReleaseStringUTFChars(env, jres, packed);
        (*env)->DeleteLocalRef(env, jres);
    }

    /* Migrate legacy single tree_uri if tree_uris was empty. */
    if (g_tree_count == 0) {
        jstring jold_key = (*env)->NewStringUTF(env, "tree_uri");
        jstring jold = (jstring)(*env)->CallObjectMethod(env, g_activity, g_load_str_mid, jold_key);
        (*env)->DeleteLocalRef(env, jold_key);
        if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); jold = NULL; }
        if (jold) {
            const char *uri = (*env)->GetStringUTFChars(env, jold, NULL);
            if (uri && uri[0] != '\0') {
                snprintf(g_tree_uris[0], URI_CAP, "%s", uri);
                g_tree_count = 1;
            }
            if (uri) (*env)->ReleaseStringUTFChars(env, jold, uri);
            (*env)->DeleteLocalRef(env, jold);
        }
    }

    if (attached) (*g_vm)->DetachCurrentThread(g_vm);

    if (g_tree_count > 0) {
        snprintf(g_tree_uri, URI_CAP, "%s", g_tree_uris[0]);
        g_has_tree = true;
        g_crumb_count = 1;
        extract_folder_name(g_tree_uri, g_crumbs[0].name, NAME_CAP);
        snprintf(g_crumbs[0].uri, URI_CAP, "%s", g_tree_uri);
    }
}

static void launch_search_dialog(void) {
    if (!g_activity || !g_search_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;
    jstring jq = (*env)->NewStringUTF(env, g_search_query);
    (*env)->CallVoidMethod(env, g_activity, g_search_mid, jq);
    (*env)->DeleteLocalRef(env, jq);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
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

static void append_tree_entries(JNIEnv *env, const char *tree_uri, const char *folder_uri, bool include_dirs) {
    jstring jtree = (*env)->NewStringUTF(env, tree_uri);
    jstring jfolder = (*env)->NewStringUTF(env, folder_uri);
    jstring jres = (jstring)(*env)->CallObjectMethod(env, g_activity, g_list_tree_mid, jtree, jfolder);
    (*env)->DeleteLocalRef(env, jtree);
    (*env)->DeleteLocalRef(env, jfolder);

    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        return;
    }
    if (jres == NULL) return;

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
                                if ((is_dir && include_dirs) || (!is_dir && fmt != NULL)) {
                                    bool dup = false;
                                    for (int32_t k = 0; k < g_entry_count; k++) {
                                        if (strcmp(g_entries[k].uri, t3) == 0) { dup = true; break; }
                                    }
                                    if (!dup) {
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
            }
            if (!nl) break;
            p = nl + 1;
        }
        (*env)->ReleaseStringUTFChars(env, jres, tsv);
    }
    (*env)->DeleteLocalRef(env, jres);
}

static void refresh_current_folder(void) {
    g_entry_count = 0;
    g_scroll_y = 0.0f;
    if (!g_has_tree || !g_activity || !g_list_tree_mid) return;

    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;

    if (g_in_library) {
        /* Merge readable books from ALL granted SAF folders into the Library grid. */
        for (int32_t t = 0; t < g_tree_count; t++) {
            append_tree_entries(env, g_tree_uris[t], "", false);
        }
    } else {
        const char *folder_uri = (g_crumb_count > 1) ? g_crumbs[g_crumb_count - 1].uri : "";
        append_tree_entries(env, g_tree_uri, folder_uri, true);
    }

    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
    if (g_entry_count > 1) {
        qsort(g_entries, (size_t)g_entry_count, sizeof(FolderEntry), compare_entries);
    }
    for (int32_t i = 0; i < g_entry_count; i++) {
        if (!g_entries[i].is_dir) {
            g_entries[i].saved_page = load_book_page(g_entries[i].uri);
        }
    }
}

static void open_book_by_fields(const char *uri, const char *name, const char *fmt) {
    if (!g_activity || !g_open_book_mid) return;
    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;

    jstring juri = (*env)->NewStringUTF(env, uri);
    jstring jfmt = (*env)->NewStringUTF(env, fmt);
    jint pages = (*env)->CallIntMethod(env, g_activity, g_open_book_mid, juri, jfmt);
    (*env)->DeleteLocalRef(env, juri);
    (*env)->DeleteLocalRef(env, jfmt);

    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        pages = -1;
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);

    if (pages > 0) {
        /* Apply ComicInfo.xml reading direction if present inside the archive. */
        if (g_activity && g_manga_dir_mid && strcmp(fmt, "CBZ") == 0) {
            bool att2 = false;
            JNIEnv *env2 = get_jni_env(&att2);
            if (env2) {
                jint dir = (*env2)->CallIntMethod(env2, g_activity, g_manga_dir_mid);
                if ((*env2)->ExceptionCheck(env2)) (*env2)->ExceptionClear(env2);
                else if (dir == 1) g_reader_rtl = true;
                else if (dir == 0) g_reader_rtl = false;
                if (att2) (*g_vm)->DetachCurrentThread(g_vm);
            }
        }
        int32_t saved_page = load_book_page(uri);
        if (saved_page >= pages) saved_page = pages - 1;
        if (saved_page < 0) saved_page = 0;

        g_in_reader = true;
        g_reader_overlay = false;
        g_zoom = 1.0f;
        g_pan_x = 0.0f;
        g_pan_y = 0.0f;
        g_book_page = saved_page;
        g_book_total_pages = pages;
        g_pending_page = saved_page;
        g_page_uploaded = false;
        g_status_toast[0] = '\0';
        snprintf(g_book_title, sizeof(g_book_title), "%s", name);
        snprintf(g_book_uri, sizeof(g_book_uri), "%s", uri);
        snprintf(g_book_fmt, sizeof(g_book_fmt), "%s", fmt);
        save_book_progress();
        apply_immersive_fullscreen(true);
        __android_log_print(ANDROID_LOG_INFO, TAG, "opened %s (%s): page %d/%d", name, fmt, saved_page + 1, pages);
    } else if (pages == -2) {
        snprintf(g_status_toast, sizeof(g_status_toast), "This file is password-protected.");
        launch_pdf_pw_dialog(uri, name);
    } else if (pages == -3) {
        snprintf(g_status_toast, sizeof(g_status_toast), "%s reader coming next.", fmt);
    } else {
        snprintf(g_status_toast, sizeof(g_status_toast), "Could not open %s.", name);
    }
}

static void open_selected_book(const FolderEntry *e) {
    open_book_by_fields(e->uri, e->name, e->format_tag);
}

static void close_active_book(uint64_t handle) {
    if (g_in_reader) {
        save_book_progress();
        apply_immersive_fullscreen(false);
    }
    if (g_page_image_id != 0u) {
        blood_ui_image_release(handle, (uint64_t)g_page_image_id);
        g_page_image_id = 0u;
    }
    g_page_uploaded = false;
    g_in_reader = false;
    g_reader_overlay = false;
    g_quick_sheet = false;
    g_sheet_note[0] = '\0';
    g_pending_page = -1;
    g_book_total_pages = 0;
    g_book_page = 0;
    if (g_activity && g_close_book_mid) {
        bool attached = false;
        JNIEnv *env = get_jni_env(&attached);
        if (env) {
            (*env)->CallVoidMethod(env, g_activity, g_close_book_mid);
            if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
            if (attached) (*g_vm)->DetachCurrentThread(g_vm);
        }
    }
}

static void upload_pending_page(uint64_t handle) {
    if (g_pending_page < 0 || !g_activity || !g_render_page_mid) return;
    int32_t target = g_pending_page;
    g_pending_page = -1;

    bool attached = false;
    JNIEnv *env = get_jni_env(&attached);
    if (!env) return;

    jbyteArray jbytes = (jbyteArray)(*env)->CallObjectMethod(
        env, g_activity, g_render_page_mid, (jint)target, (jint)PAGE_MAX_W, (jint)PAGE_MAX_H);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        jbytes = NULL;
    }

    if (jbytes == NULL) {
        __android_log_print(ANDROID_LOG_WARN, TAG, "renderBookPage returned NULL for page %d", target);
    } else {
        jint pw = (*env)->CallIntMethod(env, g_activity, g_last_w_mid);
        jint ph = (*env)->CallIntMethod(env, g_activity, g_last_h_mid);
        jsize len = (*env)->GetArrayLength(env, jbytes);
        __android_log_print(ANDROID_LOG_INFO, TAG, "renderBookPage p=%d w=%d h=%d len=%d", target, pw, ph, len);
        if (pw > 0 && ph > 0 && len == (jsize)(pw * ph * 4)) {
            jbyte *ptr = (*env)->GetByteArrayElements(env, jbytes, NULL);
            if (ptr != NULL) {
                uint64_t ok = blood_ui_image(
                    handle, (uint64_t)g_page_image_id,
                    (const uint8_t *)ptr, (uint64_t)len,
                    (uint64_t)pw, (uint64_t)ph);
                (*env)->ReleaseByteArrayElements(env, jbytes, ptr, JNI_ABORT);
                __android_log_print(ANDROID_LOG_INFO, TAG, "blood_ui_image id=%llu", (unsigned long long)ok);
                if (ok > 0u) {
                    g_page_image_id = (uint32_t)ok;
                    g_page_tex_w = pw;
                    g_page_tex_h = ph;
                    g_page_uploaded = true;
                    g_book_page = target;
                    save_book_progress();
                }
            }
        }
        (*env)->DeleteLocalRef(env, jbytes);
    }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static uint32_t append_text(char *buf, uint32_t *cursor, uint32_t cap, const char *s, uint32_t *out_len) {
    uint32_t off = *cursor;
    uint32_t len = (uint32_t)strlen(s);
    if (off + len >= cap) len = (off < cap) ? (cap - off) : 0u;
    if (len > 0) {
        memcpy(buf + off, s, len);
        *cursor += len;
    }
    *out_len = len;
    return off;
}

static void render_reader_frame(uint64_t handle) {
    ensure_icon_atlas(handle);
    upload_pending_page(handle);

    float w = g_width_dp;
    float h = g_height_dp;
    float pad = 16.0f;
    bool is_epub = (strcmp(g_book_fmt, "EPUB") == 0);
    uint32_t reader_bg = is_epub
        ? bloodread_palette_bg(g_theme_mode)
        : ((g_theme_mode == 0) ? 0x111113u : ((g_theme_mode == 1) ? 0x0D0E10u : 0x000000u));
    uint32_t accent = bloodread_palette_accent(g_theme_mode);
    uint32_t fg = is_epub ? bloodread_palette_text(g_theme_mode) : 0xF2F2F3u;

    QuadInst quads[24];
    ImageInst images[8];
    TextRun runs[24];
    char text_buf[1024];
    uint32_t qn = 0, mn = 0, rn = 0, tcur = 0, tlen = 0, toff = 0;

    quads[qn++] = make_quad(0.0f, 0.0f, w, h, 0.0f, reader_bg);

    if (g_page_uploaded && g_page_tex_w > 0 && g_page_tex_h > 0) {
        /* Reserve minimal safe margins so the top progress bar never covers text. */
        float safe_top = 4.0f;
        float safe_bot = 24.0f;
        float avail_h = h - safe_top - safe_bot;
        if (avail_h < 100.0f) avail_h = h;

        float scale;
        if (g_fit_mode == 0) {
            /* Fit width: fill screen width; allow vertical panning when taller than viewport. */
            scale = w / (float)g_page_tex_w;
        } else if (g_fit_mode == 1) {
            /* Fit height: fit full page cleanly inside safe area without cropping sides or bottom. */
            scale = fminf(w / (float)g_page_tex_w, avail_h / (float)g_page_tex_h);
        } else {
            /* Original: native 1:1 scale capped to safe area so the entire page is readable. */
            scale = fminf(1.0f, fminf(w / (float)g_page_tex_w, avail_h / (float)g_page_tex_h));
        }
        float dw = (float)g_page_tex_w * scale * g_zoom;
        float dh = (float)g_page_tex_h * scale * g_zoom;
        float dx = (w - dw) * 0.5f + g_pan_x;
        float dy = safe_top + (avail_h - dh) * 0.5f + g_pan_y;

        float img_clip_top = g_reader_overlay ? 92.0f : 3.0f;
        float img_clip_bot = (g_reader_overlay && g_quick_sheet)
            ? (h - (is_epub ? 430.0f : 380.0f) - 44.0f)
            : h;
        float img_clip_h = img_clip_bot - img_clip_top;
        if (img_clip_h < 0.0f) img_clip_h = 0.0f;

        memset(&images[mn], 0, sizeof(ImageInst));
        images[mn].rect = (blood_f32x4){ dx, dy, dw, dh };
        images[mn].clip = (blood_f32x4){ 0.0f, img_clip_top, w, img_clip_h };
        images[mn].uv = (blood_f32x4){ 0.0f, 0.0f, 1.0f, 1.0f };
        images[mn].tint = (blood_f16x4){ (_Float16)1.0f, (_Float16)1.0f, (_Float16)1.0f, (_Float16)1.0f };
        images[mn].image = g_page_image_id;
        images[mn].flags = 0u;
        mn++;
    }

    /* Progress bar always stays glued to the very top of the screen. */
    float frac = (g_book_total_pages > 0)
        ? ((float)(g_book_page + 1) / (float)g_book_total_pages)
        : 0.0f;
    quads[qn++] = make_quad(0.0f, 0.0f, w, 3.0f, 0.0f, 0x2A2D32u);
    quads[qn++] = make_quad(0.0f, 0.0f, w * frac, 3.0f, 0.0f, accent);

    /* Discreet page counter with zero opaque box covering the page. */
    if (!g_quick_sheet) {
        char counter[48];
        snprintf(counter, sizeof(counter), "%d / %d", g_book_page + 1, g_book_total_pages);
        uint8_t c_align = g_reader_rtl ? 0u : 2u;
        float c_x = g_reader_rtl ? 12.0f : (w - 76.0f);
        uint32_t pill_fg = is_epub ? bloodread_palette_text(g_theme_mode) : 0xD4D4D8u;
        toff = append_text(text_buf, &tcur, sizeof(text_buf), counter, &tlen);
        TextRun cr = make_text(c_x, h - 22.0f, 64.0f, 16.0f, toff, tlen, 11.0f, 1u, c_align, pill_fg);
        cr.rgba[3] = 175u;
        runs[rn++] = cr;
    }

    if (g_reader_overlay) {
        quads[qn++] = make_quad_alpha(0.0f, 3.0f, w, 89.0f, 0.0f, reader_bg, 0.90f);

        if (g_icon_atlas_id != 0u && mn < 8) {
            bool is_pdf = (strcmp(g_book_fmt, "PDF") == 0);
            images[mn++] = make_icon(0, pad, 44.0f, 24.0f, fg);       /* arrow-left */
            if (is_epub) {
                images[mn++] = make_icon(11, w - pad - 66.0f, 44.0f, 24.0f, fg); /* chapters list */
            } else if (is_pdf) {
                images[mn++] = make_icon(6, w - pad - 66.0f, 44.0f, 24.0f, fg); /* search PDF */
            }
            images[mn++] = make_icon(1, w - pad - 24.0f, 44.0f, 24.0f, accent); /* settings gear */
        }

        toff = append_text(text_buf, &tcur, sizeof(text_buf), g_book_title, &tlen);
        runs[rn++] = make_text(pad + 38.0f, 46.0f, w - pad * 2.0f - ((is_epub || strcmp(g_book_fmt, "PDF") == 0) ? 124.0f : 82.0f), 24.0f, toff, tlen, 15.0f, 1u, 0u, fg);

        if (g_quick_sheet) {
            /* Quick Settings bottom sheet: 3 sections (Display, System, Cache & Reset). */
            uint32_t sheet_bg = bloodread_palette_surface(g_theme_mode);
            uint32_t elevated = (g_theme_mode == 0) ? 0xF0EDE6u : ((g_theme_mode == 1) ? 0x24272Bu : 0x141418u);
            uint32_t accent_soft = (g_theme_mode == 0) ? 0xF7EAEAu : ((g_theme_mode == 1) ? 0x2D1B1Bu : 0x221212u);
            uint32_t txt_primary = bloodread_palette_text(g_theme_mode);
            uint32_t txt_sec = (g_theme_mode == 0) ? 0x5F6268u : ((g_theme_mode == 1) ? 0xA1A4AAu : 0x8E9196u);

            float sh_h = is_epub ? 430.0f : 380.0f;
            float sh_y = h - sh_h - 44.0f;
            uint32_t border_col = (g_theme_mode == 0) ? 0xE4E0D8u : 0x2A2D32u;
            quads[qn++] = make_quad(0.0f, sh_y, w, sh_h + 44.0f, 16.0f, sheet_bg);
            quads[qn++] = make_quad(0.0f, sh_y, w, 1.0f, 0.0f, border_col);

            toff = append_text(text_buf, &tcur, sizeof(text_buf), "Quick settings", &tlen);
            runs[rn++] = make_text(pad, sh_y + 18.0f, w - 100.0f, 22.0f, toff, tlen, 16.0f, 2u, 0u, txt_primary);

            uint32_t check_green = (g_theme_mode == 0) ? 0x2E7D32u : 0x4CAF50u;
            if (g_icon_atlas_id != 0u && mn < 8) {
                images[mn++] = make_icon(10, w - pad - 24.0f, sh_y + 16.0f, 24.0f, check_green);
            }

            /* Section 1: Display */
            float y = sh_y + 56.0f;
            toff = append_text(text_buf, &tcur, sizeof(text_buf), "Display", &tlen);
            runs[rn++] = make_text(pad, y, w - pad * 2.0f, 16.0f, toff, tlen, 11.0f, 1u, 0u, txt_sec);
            y += 22.0f;

            static const char *fit_labels[3] = { "Fit width", "Fit height", "Original" };
            float chip_w3 = (w - pad * 2.0f - 16.0f) / 3.0f;
            for (int32_t i = 0; i < 3; i++) {
                float cx = pad + (float)i * (chip_w3 + 8.0f);
                bool active = (g_fit_mode == i);
                quads[qn++] = make_quad(cx, y, chip_w3, 36.0f, 8.0f, active ? accent_soft : elevated);
                toff = append_text(text_buf, &tcur, sizeof(text_buf), fit_labels[i], &tlen);
                runs[rn++] = make_text(cx, y + 10.0f, chip_w3, 16.0f, toff, tlen, 12.0f, 1u, 1u, active ? accent : txt_sec);
            }
            y += 44.0f;

            static const char *pm_labels[3] = { "Single", "Double", "Continuous" };
            for (int32_t i = 0; i < 3; i++) {
                float cx = pad + (float)i * (chip_w3 + 8.0f);
                bool active = (g_page_mode == i);
                quads[qn++] = make_quad(cx, y, chip_w3, 36.0f, 8.0f, active ? accent_soft : elevated);
                toff = append_text(text_buf, &tcur, sizeof(text_buf), pm_labels[i], &tlen);
                runs[rn++] = make_text(cx, y + 10.0f, chip_w3, 16.0f, toff, tlen, 12.0f, 1u, 1u, active ? accent : txt_sec);
            }
            y += 44.0f;

            static const char *dir_labels[2] = { "LTR", "RTL" };
            float chip_w2 = (w - pad * 2.0f - 8.0f) / 2.0f;
            for (int32_t i = 0; i < 2; i++) {
                float cx = pad + (float)i * (chip_w2 + 8.0f);
                bool active = ((i == 1) == g_reader_rtl);
                quads[qn++] = make_quad(cx, y, chip_w2, 36.0f, 8.0f, active ? accent_soft : elevated);
                toff = append_text(text_buf, &tcur, sizeof(text_buf), dir_labels[i], &tlen);
                runs[rn++] = make_text(cx, y + 10.0f, chip_w2, 16.0f, toff, tlen, 12.0f, 1u, 1u, active ? accent : txt_sec);
            }
            if (is_epub) {
                y += 44.0f;
                char pct_lbl[16];
                snprintf(pct_lbl, sizeof(pct_lbl), "%d%%", g_epub_font_scale);
                const char *fs_labels[3] = { "A-", pct_lbl, "A+" };
                for (int32_t i = 0; i < 3; i++) {
                    float cx = pad + (float)i * (chip_w3 + 8.0f);
                    bool is_mid = (i == 1);
                    quads[qn++] = make_quad(cx, y, chip_w3, 36.0f, 8.0f, is_mid ? accent_soft : elevated);
                    toff = append_text(text_buf, &tcur, sizeof(text_buf), fs_labels[i], &tlen);
                    runs[rn++] = make_text(cx, y + 10.0f, chip_w3, 16.0f, toff, tlen, 12.0f, 1u, 1u, is_mid ? accent : txt_primary);
                }
            }
            y += 52.0f;

            /* Section 2: System */
            toff = append_text(text_buf, &tcur, sizeof(text_buf), "System", &tlen);
            runs[rn++] = make_text(pad, y, w - pad * 2.0f, 16.0f, toff, tlen, 11.0f, 1u, 0u, txt_sec);
            y += 22.0f;

            static const char *th_labels[3] = { "Light", "Dark", "OLED" };
            for (int32_t i = 0; i < 3; i++) {
                float cx = pad + (float)i * (chip_w3 + 8.0f);
                bool active = (g_theme_mode == i);
                quads[qn++] = make_quad(cx, y, chip_w3, 36.0f, 8.0f, active ? accent_soft : elevated);
                if (g_icon_atlas_id != 0u && mn < 8) {
                    images[mn++] = make_icon(2 + i, cx + 10.0f, y + 9.0f, 18.0f, active ? accent : txt_sec);
                }
                toff = append_text(text_buf, &tcur, sizeof(text_buf), th_labels[i], &tlen);
                runs[rn++] = make_text(cx + 26.0f, y + 10.0f, chip_w3 - 30.0f, 16.0f, toff, tlen, 12.0f, 1u, 1u, active ? accent : txt_sec);
            }
            y += 44.0f;

            const char *keep_lbl = g_keep_screen_on ? "Keep screen on: On" : "Keep screen on: Off";
            quads[qn++] = make_quad(pad, y, w - pad * 2.0f, 36.0f, 8.0f, g_keep_screen_on ? accent_soft : elevated);
            toff = append_text(text_buf, &tcur, sizeof(text_buf), keep_lbl, &tlen);
            runs[rn++] = make_text(pad, y + 10.0f, w - pad * 2.0f, 16.0f, toff, tlen, 12.0f, 1u, 1u,
                g_keep_screen_on ? accent : txt_sec);
            y += 50.0f;

            /* Section 3: Cache & Reset (max 1 filled button per modal). */
            quads[qn++] = make_quad(pad, y, chip_w2, 44.0f, 8.0f, elevated);
            toff = append_text(text_buf, &tcur, sizeof(text_buf), "Clear cache", &tlen);
            runs[rn++] = make_text(pad, y + 13.0f, chip_w2, 18.0f, toff, tlen, 13.0f, 1u, 1u, txt_primary);

            quads[qn++] = make_quad(pad + chip_w2 + 8.0f, y, chip_w2, 44.0f, 8.0f, accent);
            toff = append_text(text_buf, &tcur, sizeof(text_buf), "Reset defaults", &tlen);
            runs[rn++] = make_text(pad + chip_w2 + 8.0f, y + 13.0f, chip_w2, 18.0f, toff, tlen, 13.0f, 1u, 1u, 0xFFFFFFu);
        }
    }

    blood_ui_present_frame(
        handle,
        quads, qn,
        NULL, 0u,
        NULL, 0u,
        runs, rn,
        (const uint8_t *)text_buf, (uint64_t)tcur,
        NULL, 0u,
        images, mn,
        NULL, 0u,
        0u, 0u);
}

static bool contains_ci(const char *hay, const char *needle) {
    if (!needle || needle[0] == '\0') return true;
    size_t nl = strlen(needle);
    size_t hl = strlen(hay);
    if (nl > hl) return false;
    for (size_t i = 0; i + nl <= hl; i++) {
        bool ok = true;
        for (size_t j = 0; j < nl; j++) {
            char a = hay[i + j];
            char b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) { ok = false; break; }
        }
        if (ok) return true;
    }
    return false;
}

static bool matches_filter(const FolderEntry *e, int32_t filter) {
    if (e->is_dir) return false;
    if (g_search_query[0] != '\0' && !contains_ci(e->name, g_search_query)) {
        return false;
    }
    if (filter == 0) return true;
    if (filter == 1) {
        return strcmp(e->format_tag, "CBZ") == 0 ||
               strcmp(e->format_tag, "CBR") == 0 ||
               strcmp(e->format_tag, "CB7") == 0;
    }
    if (filter == 2) return strcmp(e->format_tag, "PDF") == 0;
    if (filter == 3) return strcmp(e->format_tag, "EPUB") == 0;
    return true;
}

static int32_t collect_library_indices(int32_t out_idx[MAX_TREE_ENTRIES]) {
    int32_t n = 0;
    for (int32_t i = 0; i < g_entry_count && n < MAX_TREE_ENTRIES; i++) {
        if (matches_filter(&g_entries[i], g_filter)) {
            out_idx[n++] = i;
        }
    }
    return n;
}

static void render_frame(uint64_t handle) {
    ensure_icon_atlas(handle);
    if (g_in_reader) {
        render_reader_frame(handle);
        return;
    }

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
    static ImageInst images[MAX_CACHED_COVERS + 8];
    static TextRun runs[MAX_TREE_ENTRIES * 2 + 12];
    static char text_buf[16384];
    uint32_t qn = 0, mn = 0, rn = 0, tcur = 0, tlen = 0, toff = 0;

    static const char *theme_names[3] = { "Light", "Dark", "OLED" };
    const char *theme_label = theme_names[g_theme_mode % 3];

    quads[qn++] = make_quad(0.0f, 0.0f, w, h, 0.0f, bg);
    quads[qn++] = make_quad(0.0f, 0.0f, w, HEADER_H, 0.0f, surface);

    if (!g_has_tree) {
        float bx, by, bw, bh;
        get_empty_button_rect(&bx, &by, &bw, &bh);
        quads[qn++] = make_quad(bx, by, bw, bh, 8.0f, accent);

        float lib_x = pad;
        if (g_logo_id != 0u) {
            images[mn++] = make_logo(pad, 48.0f, 26.0f, accent);
            lib_x = pad + 34.0f;
        }
        toff = append_text(text_buf, &tcur, sizeof(text_buf), "Library", &tlen);
        runs[rn++] = make_text(lib_x, 48.0f, w - pad * 2.0f - 70.0f, 32.0f, toff, tlen, 22.0f, 2u, 0u, text_primary);

        if (g_icon_atlas_id != 0u) {
            images[mn++] = make_icon(2 + (g_theme_mode % 3), w - pad - 24.0f, 48.0f, 24.0f, accent);
        }

        toff = append_text(text_buf, &tcur, sizeof(text_buf), "No folders added yet.", &tlen);
        runs[rn++] = make_text(pad, (h * 0.5f) - 28.0f, w - pad * 2.0f, 24.0f, toff, tlen, 14.0f, 0u, 1u, text_primary);

        toff = append_text(text_buf, &tcur, sizeof(text_buf), "Choose folder", &tlen);
        runs[rn++] = make_text(bx, by + 14.0f, bw, 22.0f, toff, tlen, 14.0f, 1u, 1u, white);
    } else {
        const char *left_label = g_in_library
            ? "Library"
            : ((g_crumb_count > 1) ? "Back" : "Folders");
        float title_x = pad;
        if (g_in_library && g_logo_id != 0u) {
            images[mn++] = make_logo(pad, 48.0f, 26.0f, accent);
            title_x = pad + 34.0f;
        } else if (!g_in_library && g_crumb_count > 1 && g_icon_atlas_id != 0u) {
            images[mn++] = make_icon(0, pad, 48.0f, 24.0f, text_primary);
            title_x = pad + 32.0f;
        }
        toff = append_text(text_buf, &tcur, sizeof(text_buf), left_label, &tlen);
        runs[rn++] = make_text(title_x, 48.0f, w - 180.0f, 32.0f, toff, tlen,
            (!g_in_library && g_crumb_count > 1) ? 16.0f : 22.0f, 2u, 0u, text_primary);

        if (g_icon_atlas_id != 0u) {
            /* Folders/Library toggle icon + theme icon (Sun / Moon / OLED). */
            images[mn++] = make_icon(g_in_library ? 5 : 7, w - pad - 68.0f, 48.0f, 24.0f, text_secondary);
            images[mn++] = make_icon(2 + (g_theme_mode % 3), w - pad - 24.0f, 48.0f, 24.0f, accent);
        }

        uint32_t elevated = (g_theme_mode == 0) ? 0xF0EDE6u : ((g_theme_mode == 1) ? 0x24272Bu : 0x141418u);
        uint32_t accent_soft = (g_theme_mode == 0) ? 0xF7EAEAu : ((g_theme_mode == 1) ? 0x2D1B1Bu : 0x221212u);

        float list_top = HEADER_H + 12.0f;
        if (!g_in_library) {
            char crumb_line[256];
            crumb_line[0] = '\0';
            for (int32_t i = 0; i < g_crumb_count; i++) {
                if (i > 0) strncat(crumb_line, " / ", sizeof(crumb_line) - strlen(crumb_line) - 1);
                strncat(crumb_line, g_crumbs[i].name, sizeof(crumb_line) - strlen(crumb_line) - 1);
            }
            toff = append_text(text_buf, &tcur, sizeof(text_buf), crumb_line, &tlen);
            runs[rn++] = make_text(pad, HEADER_H + 10.0f, w - 120.0f, 20.0f, toff, tlen, 12.0f, 1u, 0u, text_secondary);

            if (g_icon_atlas_id != 0u) {
                /* Sync icon (8) + Change folder icon (9) */
                images[mn++] = make_icon(8, w - pad - 58.0f, HEADER_H + 8.0f, 20.0f, text_secondary);
                images[mn++] = make_icon(9, w - pad - 22.0f, HEADER_H + 8.0f, 20.0f, accent);
            }
            list_top = HEADER_H + CRUMB_H + 8.0f;
        }

        if (g_has_last_book) {
            float card_h = 74.0f;
            quads[qn++] = make_quad(pad, list_top, w - pad * 2.0f, card_h, 8.0f, surface);

            toff = append_text(text_buf, &tcur, sizeof(text_buf), "Continue reading", &tlen);
            runs[rn++] = make_text(pad + 12.0f, list_top + 10.0f, w - pad * 2.0f - 24.0f, 14.0f,
                toff, tlen, 11.0f, 1u, 0u, text_secondary);

            toff = append_text(text_buf, &tcur, sizeof(text_buf), g_last_book_name, &tlen);
            runs[rn++] = make_text(pad + 12.0f, list_top + 26.0f, w - pad * 2.0f - 24.0f, 20.0f,
                toff, tlen, 15.0f, 2u, 0u, text_primary);

            char sub[64];
            snprintf(sub, sizeof(sub), "Page %d of %d  %s",
                g_last_book_page + 1, g_last_book_total, g_last_book_fmt);
            toff = append_text(text_buf, &tcur, sizeof(text_buf), sub, &tlen);
            runs[rn++] = make_text(pad + 12.0f, list_top + 46.0f, w - pad * 2.0f - 24.0f, 16.0f,
                toff, tlen, 11.0f, 1u, 0u, text_secondary);

            float track_w = w - pad * 2.0f - 24.0f;
            float frac = (g_last_book_total > 0)
                ? ((float)(g_last_book_page + 1) / (float)g_last_book_total)
                : 0.0f;
            uint32_t track_col = (g_theme_mode == 0) ? 0xE4E0D8u : 0x2A2D32u;
            quads[qn++] = make_quad(pad + 12.0f, list_top + card_h - 8.0f, track_w, 3.0f, 2.0f, track_col);
            quads[qn++] = make_quad(pad + 12.0f, list_top + card_h - 8.0f, track_w * frac, 3.0f, 2.0f, accent);

            list_top += card_h + 12.0f;
        }

        if (g_in_library) {
            /* Single-row filter chips: All, Comics, PDF, EPUB. */
            static const char *chip_labels[4] = { "All", "Comics", "PDF", "EPUB" };
            static const float chip_ws[4] = { 52.0f, 76.0f, 52.0f, 60.0f };
            float cx = pad;
            for (int32_t f = 0; f < 4; f++) {
                bool active = (g_filter == f);
                quads[qn++] = make_quad(cx, list_top, chip_ws[f], 32.0f, 8.0f, active ? accent_soft : elevated);
                toff = append_text(text_buf, &tcur, sizeof(text_buf), chip_labels[f], &tlen);
                runs[rn++] = make_text(cx, list_top + 8.0f, chip_ws[f], 16.0f,
                    toff, tlen, 12.0f, 1u, 1u, active ? accent : text_secondary);
                cx += chip_ws[f] + 8.0f;
            }
            /* Search icon button aligned on the right of the filter chip row. */
            float sw = w - pad - cx;
            if (sw >= 36.0f) {
                bool s_active = (g_search_query[0] != '\0');
                quads[qn++] = make_quad(cx, list_top, sw, 32.0f, 8.0f, s_active ? accent_soft : elevated);
                if (g_icon_atlas_id != 0u) {
                    images[mn++] = make_icon(6, cx + (sw - 18.0f) * 0.5f, list_top + 7.0f, 18.0f, s_active ? accent : text_secondary);
                }
            }
            list_top += 44.0f;

            /* 3-column 2:3 cover grid. */
            int32_t lib_idx[MAX_TREE_ENTRIES];
            int32_t lib_count = collect_library_indices(lib_idx);
            float list_h = h - list_top - 48.0f;

            if (lib_count == 0) {
                toff = append_text(text_buf, &tcur, sizeof(text_buf), "No matching books in this folder.", &tlen);
                runs[rn++] = make_text(pad, list_top + 40.0f, w - pad * 2.0f, 24.0f, toff, tlen, 14.0f, 0u, 1u, text_secondary);
            } else {
                float gap = 12.0f;
                float cover_w = (w - pad * 2.0f - gap * 2.0f) / 3.0f;
                float cover_h = cover_w * 1.5f;
                float cell_h = cover_h + 40.0f;
                for (int32_t pos = 0; pos < lib_count; pos++) {
                    int32_t row = pos / 3;
                    int32_t col = pos % 3;
                    float x = pad + (float)col * (cover_w + gap);
                    float y = list_top + (float)row * (cell_h + 12.0f) - g_scroll_y;
                    if (y + cell_h < list_top || y > list_top + list_h) continue;

                    FolderEntry *e = &g_entries[lib_idx[pos]];
                    quads[qn++] = make_quad_clipped(
                        x, y, cover_w, cover_h,
                        0.0f, list_top, w, list_h,
                        6.0f, elevated);

                    if (e->cover_id != 0u && mn < MAX_CACHED_COVERS) {
                        memset(&images[mn], 0, sizeof(ImageInst));
                        images[mn].rect = (blood_f32x4){ x, y, cover_w, cover_h };
                        images[mn].clip = (blood_f32x4){ 0.0f, list_top, w, list_h };
                        images[mn].uv = (blood_f32x4){ 0.0f, 0.0f, 1.0f, 1.0f };
                        images[mn].tint = (blood_f16x4){ (_Float16)1.0f, (_Float16)1.0f, (_Float16)1.0f, (_Float16)1.0f };
                        images[mn].image = e->cover_id;
                        images[mn].flags = 0u;
                        mn++;
                    } else {
                        toff = append_text(text_buf, &tcur, sizeof(text_buf), e->format_tag, &tlen);
                        runs[rn++] = make_text_clipped(
                            x, y + (cover_h * 0.5f) - 8.0f, cover_w, 18.0f,
                            0.0f, list_top, w, list_h,
                            toff, tlen, 12.0f, 2u, 1u, text_secondary);
                    }

                    if (e->saved_page > 0) {
                        quads[qn++] = make_quad_clipped(
                            x, y + cover_h - 3.0f, cover_w * 0.35f, 3.0f,
                            0.0f, list_top, w, list_h,
                            2.0f, accent);
                    }

                    char short_title[28];
                    snprintf(short_title, sizeof(short_title), "%.22s", e->name);
                    toff = append_text(text_buf, &tcur, sizeof(text_buf), short_title, &tlen);
                    runs[rn++] = make_text_clipped(
                        x, y + cover_h + 6.0f, cover_w, 18.0f,
                        0.0f, list_top, w, list_h,
                        toff, tlen, 12.0f, 1u, 0u, text_primary);
                }
            }
        } else {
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
        }

        if (g_status_toast[0] != '\0') {
            toff = append_text(text_buf, &tcur, sizeof(text_buf), g_status_toast, &tlen);
            runs[rn++] = make_text(pad, h - 72.0f, w - pad * 2.0f, 20.0f, toff, tlen, 12.0f, 1u, 1u, accent);
        }
    }

    blood_ui_present_frame(
        handle,
        quads, qn,
        NULL, 0u,
        NULL, 0u,
        runs, rn,
        (const uint8_t *)text_buf, (uint64_t)tcur,
        NULL, 0u,
        images, mn,
        NULL, 0u,
        0u, 0u);
}

void bloodread_bridge_anchor(void) {}

/* --- Pure-Blood pkg/epub JNI bridge --- */

typedef struct EpubDynBuf {
    uint8_t *data;
    size_t len;
    size_t cap;
} EpubDynBuf;

static void epub_buf_free(EpubDynBuf *b) {
    if (b->data) free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void epub_buf_push(EpubDynBuf *b, uint8_t v) {
    if (b->len + 1 >= b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 256;
        uint8_t *nd = (uint8_t *)realloc(b->data, ncap);
        if (!nd) return;
        b->data = nd;
        b->cap = ncap;
    }
    b->data[b->len++] = v;
    b->data[b->len] = '\0';
}

static const uint8_t *g_epub_in = NULL;
static size_t g_epub_in_len = 0;
static EpubDynBuf g_epub_meta[3];
static EpubDynBuf g_epub_cur_title;
static EpubDynBuf g_epub_cur_text;
static EpubDynBuf g_epub_cover_out;
static JNIEnv *g_epub_env = NULL;
static jobject g_epub_titles_list = NULL;
static jobject g_epub_texts_list = NULL;
static jmethodID g_epub_list_add_mid = NULL;

uint64_t bloodread_epub_in_len(void) {
    return (uint64_t)g_epub_in_len;
}

uint8_t bloodread_epub_in_byte(uint64_t idx) {
    if (!g_epub_in || idx >= (uint64_t)g_epub_in_len) return 0u;
    return g_epub_in[(size_t)idx];
}

void bloodread_epub_meta_put(uint32_t kind, uint8_t b) {
    if (kind < 3u) epub_buf_push(&g_epub_meta[kind], b);
}

void bloodread_epub_ch_begin(uint32_t idx) {
    (void)idx;
    g_epub_cur_title.len = 0;
    if (g_epub_cur_title.data) g_epub_cur_title.data[0] = '\0';
    g_epub_cur_text.len = 0;
    if (g_epub_cur_text.data) g_epub_cur_text.data[0] = '\0';
}

void bloodread_epub_ch_title_put(uint8_t b) {
    epub_buf_push(&g_epub_cur_title, b);
}

void bloodread_epub_ch_text_put(uint8_t b) {
    epub_buf_push(&g_epub_cur_text, b);
}

static jstring epub_bytes_to_jstring(JNIEnv *env, const EpubDynBuf *b) {
    if (!b->data || b->len == 0) return (*env)->NewStringUTF(env, "");
    /* Copy into Java String via UTF-8 byte[] constructor to handle all Unicode safely. */
    jclass str_cls = (*env)->FindClass(env, "java/lang/String");
    jmethodID ctor = (*env)->GetMethodID(env, str_cls, "<init>", "([BLjava/lang/String;)V");
    jbyteArray arr = (*env)->NewByteArray(env, (jsize)b->len);
    (*env)->SetByteArrayRegion(env, arr, 0, (jsize)b->len, (const jbyte *)b->data);
    jstring cs = (*env)->NewStringUTF(env, "UTF-8");
    jstring res = (jstring)(*env)->NewObject(env, str_cls, ctor, arr, cs);
    (*env)->DeleteLocalRef(env, cs);
    (*env)->DeleteLocalRef(env, arr);
    (*env)->DeleteLocalRef(env, str_cls);
    return res;
}

void bloodread_epub_ch_end(void) {
    if (!g_epub_env || !g_epub_titles_list || !g_epub_texts_list || !g_epub_list_add_mid) return;
    jstring jt = epub_bytes_to_jstring(g_epub_env, &g_epub_cur_title);
    jstring jx = epub_bytes_to_jstring(g_epub_env, &g_epub_cur_text);
    (*g_epub_env)->CallBooleanMethod(g_epub_env, g_epub_titles_list, g_epub_list_add_mid, jt);
    (*g_epub_env)->CallBooleanMethod(g_epub_env, g_epub_texts_list, g_epub_list_add_mid, jx);
    (*g_epub_env)->DeleteLocalRef(g_epub_env, jt);
    (*g_epub_env)->DeleteLocalRef(g_epub_env, jx);
}

void bloodread_epub_cover_put(uint64_t idx, uint8_t b) {
    if (idx == 0u) g_epub_cover_out.len = 0;
    if (g_epub_cover_out.len < 8u * 1024u * 1024u) {
        epub_buf_push(&g_epub_cover_out, b);
    }
}

JNIEXPORT jint JNICALL
Java_com_vinny_bloodread_BloodReadActivity_nativeParseEpub(
    JNIEnv *env, jclass clazz, jbyteArray data,
    jobject out_titles, jobject out_texts, jobjectArray out_meta
) {
    (void)clazz;
    if (!data || !out_titles || !out_texts) return -1;
    jsize len = (*env)->GetArrayLength(env, data);
    if (len <= 0) return -1;
    jbyte *ptr = (*env)->GetByteArrayElements(env, data, NULL);
    if (!ptr) return -1;

    jclass list_cls = (*env)->GetObjectClass(env, out_titles);
    jmethodID add_mid = (*env)->GetMethodID(env, list_cls, "add", "(Ljava/lang/Object;)Z");
    (*env)->DeleteLocalRef(env, list_cls);

    g_epub_in = (const uint8_t *)ptr;
    g_epub_in_len = (size_t)len;
    g_epub_env = env;
    g_epub_titles_list = out_titles;
    g_epub_texts_list = out_texts;
    g_epub_list_add_mid = add_mid;
    for (int i = 0; i < 3; i++) {
        g_epub_meta[i].len = 0;
        if (g_epub_meta[i].data) g_epub_meta[i].data[0] = '\0';
    }

    int32_t count = bloodread_parse_epub();

    if (count >= 0 && out_meta && (*env)->GetArrayLength(env, out_meta) >= 3) {
        for (int i = 0; i < 3; i++) {
            jstring s = epub_bytes_to_jstring(env, &g_epub_meta[i]);
            (*env)->SetObjectArrayElement(env, out_meta, i, s);
            (*env)->DeleteLocalRef(env, s);
        }
    }

    g_epub_in = NULL;
    g_epub_in_len = 0;
    g_epub_env = NULL;
    g_epub_titles_list = NULL;
    g_epub_texts_list = NULL;
    g_epub_list_add_mid = NULL;
    epub_buf_free(&g_epub_cur_title);
    epub_buf_free(&g_epub_cur_text);
    for (int i = 0; i < 3; i++) epub_buf_free(&g_epub_meta[i]);

    (*env)->ReleaseByteArrayElements(env, data, ptr, JNI_ABORT);
    return (jint)count;
}

JNIEXPORT jbyteArray JNICALL
Java_com_vinny_bloodread_BloodReadActivity_nativeExtractEpubCover(
    JNIEnv *env, jclass clazz, jbyteArray data
) {
    (void)clazz;
    if (!data) return NULL;
    jsize len = (*env)->GetArrayLength(env, data);
    if (len <= 0) return NULL;
    jbyte *ptr = (*env)->GetByteArrayElements(env, data, NULL);
    if (!ptr) return NULL;

    g_epub_in = (const uint8_t *)ptr;
    g_epub_in_len = (size_t)len;
    g_epub_cover_out.len = 0;

    uint64_t cov_len = bloodread_extract_epub_cover();

    g_epub_in = NULL;
    g_epub_in_len = 0;
    (*env)->ReleaseByteArrayElements(env, data, ptr, JNI_ABORT);

    jbyteArray out = NULL;
    if (cov_len > 0u && g_epub_cover_out.data && g_epub_cover_out.len > 0) {
        out = (*env)->NewByteArray(env, (jsize)g_epub_cover_out.len);
        if (out) {
            (*env)->SetByteArrayRegion(
                env, out, 0, (jsize)g_epub_cover_out.len, (const jbyte *)g_epub_cover_out.data);
        }
    }
    epub_buf_free(&g_epub_cover_out);
    return out;
}

__attribute__((visibility("default")))
jint JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void)reserved;
    g_vm = vm;
    int32_t rc = blood_android_register_view((uint64_t)(uintptr_t)vm);
    return (rc == JNI_VERSION_1_6 || rc == 0) ? JNI_VERSION_1_6 : JNI_ERR;
}

__attribute__((visibility("default")))
uint64_t blood_android_open(const uint8_t *snapshot, size_t snapshot_len) {
    (void)snapshot;
    (void)snapshot_len;
    cache_activity_methods();
    g_theme_mode = load_pref_int("theme_mode", 0) % 3;
    if (g_theme_mode < 0) g_theme_mode = 0;
    g_reader_rtl = (load_pref_int("reader_rtl", 0) != 0);
    g_fit_mode = load_pref_int("fit_mode", 0) % 3;
    if (g_fit_mode < 0) g_fit_mode = 0;
    g_page_mode = load_pref_int("page_mode", 0) % 3;
    if (g_page_mode < 0) g_page_mode = 0;
    g_epub_font_scale = load_pref_int("epub_font_scale", 100);
    if (g_epub_font_scale < 80) g_epub_font_scale = 80;
    if (g_epub_font_scale > 150) g_epub_font_scale = 150;
    g_keep_screen_on = (load_pref_int("keep_screen_on", 1) != 0);
    apply_keep_screen_on(g_keep_screen_on);
    restore_tree_uri();
    restore_last_book();
    if (g_has_tree) {
        refresh_current_folder();
    }
    __android_log_print(ANDROID_LOG_INFO, TAG,
        "restored theme=%d rtl=%d has_tree=%d has_last=%d",
        g_theme_mode, g_reader_rtl ? 1 : 0, g_has_tree ? 1 : 0, g_has_last_book ? 1 : 0);
    g_dirty = true;
    return g_active_handle;
}

__attribute__((visibility("default")))
bool blood_android_close(uint64_t handle) {
    close_active_book(handle);
    release_all_covers(handle);
    if (g_icon_atlas_id != 0u) {
        blood_ui_image_release(handle, (uint64_t)g_icon_atlas_id);
        g_icon_atlas_id = 0u;
    }
    if (g_logo_id != 0u) {
        blood_ui_image_release(handle, (uint64_t)g_logo_id);
        g_logo_id = 0u;
    }
    if (g_activity && g_vm) {
        bool attached = false;
        JNIEnv *env = get_jni_env(&attached);
        if (env) {
            (*env)->DeleteGlobalRef(env, g_activity);
            g_activity = NULL;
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

    if (kind == BLOODREAD_EV_PINCH && g_in_reader && !g_quick_sheet) {
        float ratio;
        memcpy(&ratio, &mods, sizeof(ratio));
        if (isfinite(ratio) && ratio > 0.0f) {
            g_zoom *= ratio;
            if (g_zoom < 1.0f) {
                g_zoom = 1.0f;
                g_pan_x = 0.0f;
                g_pan_y = 0.0f;
            }
            if (g_zoom > 4.0f) g_zoom = 4.0f;
        }
        if (text != NULL && text_len >= 8 && g_zoom > 1.01f) {
            int32_t dxi = 0, dyi = 0;
            memcpy(&dxi, text, 4);
            memcpy(&dyi, text + 4, 4);
            g_pan_x += (float)dxi / 16.0f;
            g_pan_y += (float)dyi / 16.0f;
        }
        g_dirty = true;
        return BLOOD_ANDROID_REQ_WANTS_FRAME;
    }

    if (kind == BLOODREAD_EV_EXTERNAL) {
        if (a == BLOODREAD_EV_VOL_NEXT && g_in_reader && !g_quick_sheet) {
            if (g_book_page + 1 < g_book_total_pages) {
                g_pending_page = g_book_page + 1;
                g_zoom = 1.0f; g_pan_x = 0.0f; g_pan_y = 0.0f;
                g_dirty = true;
                return BLOOD_ANDROID_REQ_WANTS_FRAME;
            }
            return 0u;
        }
        if (a == BLOODREAD_EV_VOL_PREV && g_in_reader && !g_quick_sheet) {
            if (g_book_page > 0) {
                g_pending_page = g_book_page - 1;
                g_zoom = 1.0f; g_pan_x = 0.0f; g_pan_y = 0.0f;
                g_dirty = true;
                return BLOOD_ANDROID_REQ_WANTS_FRAME;
            }
            return 0u;
        }
        if (a == BLOODREAD_EV_PDF_RETRY_PW && text != NULL && text_len > 0) {
            char line[1024];
            size_t n = text_len < sizeof(line) - 1 ? text_len : sizeof(line) - 1;
            memcpy(line, text, n);
            line[n] = '\0';
            char *t1 = strchr(line, '\t');
            if (t1) {
                *t1++ = '\0';
                char *t2 = strchr(t1, '\t');
                if (t2) {
                    *t2++ = '\0';
                    open_book_by_fields(line, t1, t2);
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
            }
            return 0u;
        }
        if (a == BLOODREAD_EV_JUMP_PAGE && g_in_reader && text != NULL && text_len > 0) {
            char pbuf[16];
            size_t n = text_len < sizeof(pbuf) - 1 ? text_len : sizeof(pbuf) - 1;
            memcpy(pbuf, text, n);
            pbuf[n] = '\0';
            int32_t target = atoi(pbuf);
            if (target >= 0 && target < g_book_total_pages) {
                g_pending_page = target;
                g_reader_overlay = false;
                g_quick_sheet = false;
                g_dirty = true;
                return BLOOD_ANDROID_REQ_WANTS_FRAME;
            }
            return 0u;
        }
        if (a == BLOODREAD_EV_SEARCH_QUERY) {
            size_t n = (text != NULL && text_len > 0) ? (text_len < sizeof(g_search_query) - 1 ? text_len : sizeof(g_search_query) - 1) : 0;
            if (n > 0) memcpy(g_search_query, text, n);
            g_search_query[n] = '\0';
            g_scroll_y = 0.0f;
            g_dirty = true;
            __android_log_print(ANDROID_LOG_INFO, TAG, "search query='%s'", g_search_query);
            return BLOOD_ANDROID_REQ_WANTS_FRAME;
        }
        if (a == BLOODREAD_EV_FOLDER_GRANTED && text != NULL && text_len > 0) {
            size_t n = text_len < URI_CAP - 1 ? text_len : URI_CAP - 1;
            memcpy(g_tree_uri, text, n);
            g_tree_uri[n] = '\0';
            add_tree_uri(g_tree_uri);
            g_crumb_count = 1;
            extract_folder_name(g_tree_uri, g_crumbs[0].name, NAME_CAP);
            snprintf(g_crumbs[0].uri, URI_CAP, "%s", g_tree_uri);
            g_status_toast[0] = '\0';
            release_all_covers(handle);
            refresh_current_folder();
            snprintf(g_status_toast, sizeof(g_status_toast), "%d folder(s) active", g_tree_count);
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
        g_last_touch_x = (float)a / 16.0f;
        g_down_y = (float)b / 16.0f;
        g_last_touch_y = g_down_y;
        if (g_in_reader && !g_quick_sheet && (g_zoom > 1.02f || g_fit_mode == 1 || g_page_mode == 2)) {
            return BLOOD_ANDROID_REQ_CAPTURE;
        }
        if (!g_in_reader && g_has_tree && g_down_y > HEADER_H) {
            return BLOOD_ANDROID_REQ_CAPTURE;
        }
        return 0u;
    }

    if (kind == BLOOD_ANDROID_EV_MOVE && g_pointer_down && g_in_reader && !g_quick_sheet && (g_zoom > 1.02f || g_fit_mode == 1)) {
        float x = (float)a / 16.0f;
        float y = (float)b / 16.0f;
        float dx = x - g_last_touch_x;
        float dy = y - g_last_touch_y;
        if (fabsf(dx) > 4.0f || fabsf(dy) > 4.0f) g_did_drag = true;
        g_pan_x += dx;
        g_pan_y += dy;
        float lim_x = g_width_dp * 0.8f * g_zoom;
        float lim_y = g_height_dp * 0.6f * g_zoom;
        if (g_pan_x > lim_x) g_pan_x = lim_x;
        if (g_pan_x < -lim_x) g_pan_x = -lim_x;
        if (g_pan_y > lim_y) g_pan_y = lim_y;
        if (g_pan_y < -lim_y) g_pan_y = -lim_y;
        g_last_touch_x = x;
        g_last_touch_y = y;
        g_dirty = true;
        return BLOOD_ANDROID_REQ_WANTS_FRAME;
    }

    if (kind == BLOOD_ANDROID_EV_MOVE && g_pointer_down && g_has_tree && !g_in_reader) {
        float y = (float)b / 16.0f;
        float dy = g_last_touch_y - y;
        if (fabsf(y - g_down_y) > 8.0f) g_did_drag = true;
        if (g_did_drag) {
            float list_top = HEADER_H + (g_in_library ? 56.0f : (CRUMB_H + 8.0f));
            if (g_has_last_book) list_top += 86.0f;
            float visible_h = g_height_dp - list_top - 48.0f;
            float content_h = 0.0f;
            if (g_in_library) {
                int32_t lib_idx[MAX_TREE_ENTRIES];
                int32_t lib_count = collect_library_indices(lib_idx);
                int32_t rows = (lib_count + 2) / 3;
                float gap = 12.0f;
                float cover_w = (g_width_dp - 32.0f - gap * 2.0f) / 3.0f;
                float cover_h = cover_w * 1.5f;
                float cell_h = cover_h + 40.0f;
                content_h = (float)rows * (cell_h + 12.0f);
            } else {
                content_h = (float)g_entry_count * (ROW_H + ROW_GAP);
            }
            float max_scroll = content_h - visible_h;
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
        if (g_in_reader && !g_quick_sheet && g_page_mode == 2 && g_zoom <= 1.02f) {
            float end_y = (float)b / 16.0f;
            float drag_dy = end_y - g_down_y;
            if (fabsf(drag_dy) > 70.0f) {
                g_did_drag = false;
                int32_t next = g_book_page + ((drag_dy < 0.0f) ? 1 : -1);
                if (next >= 0 && next < g_book_total_pages) {
                    g_pending_page = next;
                    g_zoom = 1.0f;
                    g_pan_x = 0.0f;
                    g_pan_y = 0.0f;
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
                return 0u;
            }
        }
        if (g_did_drag) {
            g_did_drag = false;
            return 0u;
        }
        float x = (float)a / 16.0f;
        float y = (float)b / 16.0f;

        if (g_in_reader) {
            bool is_epub = (strcmp(g_book_fmt, "EPUB") == 0);
            if (g_reader_overlay && g_quick_sheet) {
                float pad = 16.0f;
                float sh_h = is_epub ? 430.0f : 380.0f;
                float sh_y = g_height_dp - sh_h - 44.0f;
                if (y < sh_y) {
                    g_quick_sheet = false;
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
                /* Green check icon (Done) */
                if (y <= sh_y + 48.0f && x >= g_width_dp - 64.0f) {
                    g_quick_sheet = false;
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
                float chip_w3 = (g_width_dp - pad * 2.0f - 16.0f) / 3.0f;
                float chip_w2 = (g_width_dp - pad * 2.0f - 8.0f) / 2.0f;
                float ry_fit = sh_y + 78.0f;
                float ry_pm = ry_fit + 44.0f;
                float ry_dir = ry_pm + 44.0f;
                float ry_font = is_epub ? (ry_dir + 44.0f) : -1000.0f;
                float ry_theme = (is_epub ? ry_font : ry_dir) + 74.0f;
                float ry_keep = ry_theme + 44.0f;
                float ry_actions = ry_keep + 50.0f;

                if (y >= ry_fit && y <= ry_fit + 36.0f) {
                    int32_t i = (int32_t)((x - pad) / (chip_w3 + 8.0f));
                    if (i >= 0 && i < 3) {
                        g_fit_mode = i;
                        g_pan_x = 0.0f;
                        g_pan_y = 0.0f;
                        g_zoom = 1.0f;
                        save_pref_int("fit_mode", g_fit_mode);
                        g_dirty = true;
                        return BLOOD_ANDROID_REQ_WANTS_FRAME;
                    }
                } else if (y >= ry_pm && y <= ry_pm + 36.0f) {
                    int32_t i = (int32_t)((x - pad) / (chip_w3 + 8.0f));
                    if (i >= 0 && i < 3) {
                        g_page_mode = i;
                        save_pref_int("page_mode", g_page_mode);
                        g_dirty = true;
                        return BLOOD_ANDROID_REQ_WANTS_FRAME;
                    }
                } else if (y >= ry_dir && y <= ry_dir + 36.0f) {
                    g_reader_rtl = (x >= pad + chip_w2 + 4.0f);
                    save_pref_int("reader_rtl", g_reader_rtl ? 1 : 0);
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                } else if (is_epub && y >= ry_font && y <= ry_font + 36.0f) {
                    int32_t i = (int32_t)((x - pad) / (chip_w3 + 8.0f));
                    if (i == 0) adjust_epub_font(-15);
                    else if (i == 2) adjust_epub_font(15);
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                } else if (y >= ry_theme && y <= ry_theme + 36.0f) {
                    int32_t i = (int32_t)((x - pad) / (chip_w3 + 8.0f));
                    if (i >= 0 && i < 3) {
                        g_theme_mode = i;
                        save_pref_int("theme_mode", g_theme_mode);
                        if (strcmp(g_book_fmt, "EPUB") == 0) {
                            g_pending_page = g_book_page;
                        }
                        g_dirty = true;
                        return BLOOD_ANDROID_REQ_WANTS_FRAME | BLOOD_ANDROID_REQ_SNAPSHOT;
                    }
                } else if (y >= ry_keep && y <= ry_keep + 36.0f) {
                    g_keep_screen_on = !g_keep_screen_on;
                    save_pref_int("keep_screen_on", g_keep_screen_on ? 1 : 0);
                    apply_keep_screen_on(g_keep_screen_on);
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                } else if (y >= ry_actions && y <= ry_actions + 44.0f) {
                    if (x < pad + chip_w2 + 4.0f) {
                        invoke_clear_cache();
                        __android_log_print(ANDROID_LOG_INFO, TAG, "cleared temp cache");
                    } else {
                        g_fit_mode = 0;
                        g_page_mode = 0;
                        g_reader_rtl = false;
                        g_theme_mode = 0;
                        g_keep_screen_on = true;
                        save_pref_int("fit_mode", 0);
                        save_pref_int("page_mode", 0);
                        save_pref_int("reader_rtl", 0);
                        save_pref_int("theme_mode", 0);
                        save_pref_int("keep_screen_on", 1);
                        apply_keep_screen_on(true);
                        if (strcmp(g_book_fmt, "EPUB") == 0) {
                            g_pending_page = g_book_page;
                        }
                        __android_log_print(ANDROID_LOG_INFO, TAG, "reset defaults");
                    }
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
                return 0u;
            }
            if (g_reader_overlay && y <= 92.0f) {
                if (x <= 64.0f) {
                    close_active_book(handle);
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
                if (is_epub && x >= g_width_dp - 104.0f && x < g_width_dp - 52.0f) {
                    launch_chapter_picker();
                    return 0u;
                }
                if (strcmp(g_book_fmt, "PDF") == 0 && x >= g_width_dp - 104.0f && x < g_width_dp - 52.0f) {
                    launch_pdf_search_dialog();
                    return 0u;
                }
                if (x >= g_width_dp - 56.0f) {
                    g_quick_sheet = true;
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
                return 0u;
            }
            float frac = x / g_width_dp;
            if (frac >= 0.33f && frac <= 0.67f) {
                g_reader_overlay = !g_reader_overlay;
                g_dirty = true;
                return BLOOD_ANDROID_REQ_WANTS_FRAME;
            }
            bool tapped_left = (frac < 0.33f);
            int32_t step = (g_page_mode == 1) ? 2 : 1;
            int32_t delta = (tapped_left != g_reader_rtl) ? -step : step;
            int32_t next = g_book_page + delta;
            if (next < 0) next = 0;
            if (next >= g_book_total_pages) next = g_book_total_pages - 1;
            if (next != g_book_page) {
                g_pending_page = next;
                g_zoom = 1.0f;
                g_pan_x = 0.0f;
                g_pan_y = 0.0f;
                g_dirty = true;
                return BLOOD_ANDROID_REQ_WANTS_FRAME;
            }
            return 0u;
        }

        if (y <= HEADER_H) {
            float pad = 16.0f;
            float icon_y0 = 40.0f;
            float icon_y1 = 80.0f;
            if (y >= icon_y0 && y <= icon_y1) {
                /* Theme icon drawn at [w - pad - 24, w - pad], y [48, 72] */
                if (x >= g_width_dp - pad - 32.0f && x <= g_width_dp - pad + 8.0f) {
                    g_theme_mode = (g_theme_mode + 1) % 3;
                    save_pref_int("theme_mode", g_theme_mode);
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME | BLOOD_ANDROID_REQ_SNAPSHOT;
                }
                /* Folders/Library icon drawn at [w - pad - 68, w - pad - 44], y [48, 72] */
                if (g_has_tree && x >= g_width_dp - pad - 76.0f && x <= g_width_dp - pad - 36.0f) {
                    g_in_library = !g_in_library;
                    g_scroll_y = 0.0f;
                    release_all_covers(handle);
                    refresh_current_folder();
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
                /* Back arrow drawn at [pad, pad + 24], y [48, 72] */
                if (g_has_tree && !g_in_library && g_crumb_count > 1 && x >= pad - 8.0f && x <= pad + 32.0f) {
                    g_crumb_count--;
                    g_status_toast[0] = '\0';
                    release_all_covers(handle);
                    refresh_current_folder();
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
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

        float list_top = HEADER_H + 12.0f;
        if (!g_in_library) {
            if (y >= HEADER_H + 2.0f && y <= HEADER_H + CRUMB_H + 2.0f) {
                float pad = 16.0f;
                /* Change-folder icon drawn at [w - pad - 22, w - pad - 2], y [HEADER_H + 8, HEADER_H + 28] */
                if (x >= g_width_dp - pad - 28.0f && x <= g_width_dp - pad + 6.0f) {
                    launch_folder_picker();
                    return 0u;
                }
                /* Sync icon drawn at [w - pad - 58, w - pad - 38], y [HEADER_H + 8, HEADER_H + 28] */
                if (x >= g_width_dp - pad - 64.0f && x <= g_width_dp - pad - 30.0f) {
                    release_all_covers(handle);
                    refresh_current_folder();
                    snprintf(g_status_toast, sizeof(g_status_toast), "Folder synced (%d items)", g_entry_count);
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
            }
            list_top = HEADER_H + CRUMB_H + 8.0f;
        }

        if (g_has_last_book) {
            float card_h = 74.0f;
            if (y >= list_top && y <= list_top + card_h) {
                open_book_by_fields(g_last_book_uri, g_last_book_name, g_last_book_fmt);
                g_dirty = true;
                return BLOOD_ANDROID_REQ_WANTS_FRAME;
            }
            list_top += card_h + 12.0f;
        }

        if (g_in_library) {
            /* Filter chip row hit-test. */
            if (y >= list_top && y <= list_top + 36.0f) {
                static const float chip_ws[4] = { 52.0f, 76.0f, 52.0f, 60.0f };
                float cx = 16.0f;
                for (int32_t f = 0; f < 4; f++) {
                    if (x >= cx && x <= cx + chip_ws[f]) {
                        g_filter = f;
                        g_scroll_y = 0.0f;
                        g_dirty = true;
                        return BLOOD_ANDROID_REQ_WANTS_FRAME;
                    }
                    cx += chip_ws[f] + 8.0f;
                }
                if (x >= cx && x <= g_width_dp - 16.0f) {
                    launch_search_dialog();
                    return 0u;
                }
                return 0u;
            }
            list_top += 44.0f;
            if (y >= list_top) {
                int32_t lib_idx[MAX_TREE_ENTRIES];
                int32_t lib_count = collect_library_indices(lib_idx);
                float pad = 16.0f;
                float gap = 12.0f;
                float cover_w = (g_width_dp - pad * 2.0f - gap * 2.0f) / 3.0f;
                float cover_h = cover_w * 1.5f;
                float cell_h = cover_h + 40.0f;
                int32_t row = (int32_t)((y - list_top + g_scroll_y) / (cell_h + 12.0f));
                int32_t col = (int32_t)((x - pad) / (cover_w + gap));
                if (col >= 0 && col < 3 && row >= 0) {
                    int32_t pos = row * 3 + col;
                    if (pos < lib_count) {
                        open_selected_book(&g_entries[lib_idx[pos]]);
                        g_dirty = true;
                        return BLOOD_ANDROID_REQ_WANTS_FRAME;
                    }
                }
            }
            return 0u;
        }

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
                        release_all_covers(handle);
                        refresh_current_folder();
                        g_dirty = true;
                        return BLOOD_ANDROID_REQ_WANTS_FRAME;
                    }
                } else {
                    open_selected_book(e);
                    g_dirty = true;
                    return BLOOD_ANDROID_REQ_WANTS_FRAME;
                }
            }
        }
        return 0u;
    }

    if (kind == BLOOD_ANDROID_EV_TICK && g_dirty) {
        bool more_covers = load_one_pending_cover(handle);
        render_frame(handle);
        g_dirty = more_covers;
        return more_covers ? BLOOD_ANDROID_REQ_WANTS_FRAME : 0u;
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
