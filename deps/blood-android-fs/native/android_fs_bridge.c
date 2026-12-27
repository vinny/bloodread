#include "android_fs_bridge.h"

#include <stdatomic.h>
#include <stddef.h>
#include <string.h>

#ifdef __ANDROID__
#include <android/native_activity.h>
#include <jni.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

typedef struct {
    _Atomic int32_t request_code;
    _Atomic int32_t status;
} BloodFsSlot;

typedef struct {
    _Atomic int32_t request_code;
    _Atomic int32_t status;
    char uri[BLOOD_FS_MAX_URI_LEN];
    _Atomic uint32_t uri_len;
} BloodFsTreeSlot;

static _Atomic int32_t g_initialized = 0;
static BloodFsSlot g_slots[BLOOD_FS_MAX_PENDING];
static BloodFsSlot g_doc_slots[BLOOD_FS_MAX_PENDING];
static BloodFsTreeSlot g_tree_slots[BLOOD_FS_MAX_PENDING];

#ifdef __ANDROID__
static JavaVM *g_jvm = NULL;
static jobject g_activity_ref = NULL;
static jmethodID g_check_method = NULL;
static jmethodID g_request_method = NULL;
static jmethodID g_open_doc_method = NULL;
static jmethodID g_open_doc_mime_method = NULL;
static jmethodID g_open_folder_method = NULL;
static jmethodID g_list_tree_method = NULL;
static jmethodID g_open_tree_doc_method = NULL;

static JNIEnv *attach_env(int *did_attach) {
    JNIEnv *env = NULL;
    jint rc;

    *did_attach = 0;
    if (g_jvm == NULL) {
        return NULL;
    }

    rc = (*g_jvm)->GetEnv(g_jvm, (void **)&env, JNI_VERSION_1_6);
    if (rc == JNI_OK) {
        return env;
    }
    if (rc != JNI_EDETACHED) {
        return NULL;
    }

    if ((*g_jvm)->AttachCurrentThread(g_jvm, &env, NULL) != JNI_OK) {
        return NULL;
    }
    *did_attach = 1;
    return env;
}

static void detach_env_if_needed(int did_attach) {
    if (did_attach && g_jvm != NULL) {
        (*g_jvm)->DetachCurrentThread(g_jvm);
    }
}

static void JNICALL blood_fs_on_permission_result_jni(
    JNIEnv *env,
    jclass clazz,
    jint request_code,
    jint status_code
) {
    (void)env;
    (void)clazz;
    blood_fs_on_permission_result((int32_t)request_code, (int32_t)status_code);
}

static void JNICALL blood_fs_on_document_result_jni(
    JNIEnv *env,
    jclass clazz,
    jint request_code,
    jint fd
) {
    (void)env;
    (void)clazz;
    blood_fs_on_document_result((int32_t)request_code, (int32_t)fd);
}

static void JNICALL blood_fs_on_tree_result_jni(
    JNIEnv *env,
    jclass clazz,
    jint request_code,
    jstring tree_uri
) {
    (void)clazz;
    if (tree_uri == NULL) {
        blood_fs_on_tree_result((int32_t)request_code, NULL);
        return;
    }
    const char *utf = (*env)->GetStringUTFChars(env, tree_uri, NULL);
    blood_fs_on_tree_result((int32_t)request_code, utf);
    if (utf != NULL) {
        (*env)->ReleaseStringUTFChars(env, tree_uri, utf);
    }
}
#endif

static int is_valid_permission_id(int32_t permission_id) {
    return permission_id == BLOOD_FS_PERM_READ_MEDIA_IMAGES ||
           permission_id == BLOOD_FS_PERM_READ_EXTERNAL_STORAGE ||
           permission_id == BLOOD_FS_PERM_WRITE_EXTERNAL_STORAGE ||
           permission_id == BLOOD_FS_PERM_SAF_OPEN_DOCUMENT;
}

static void reset_table(BloodFsSlot *table, int32_t empty_status) {
    size_t i;
    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        atomic_store_explicit(&table[i].request_code, 0, memory_order_relaxed);
        atomic_store_explicit(&table[i].status, empty_status, memory_order_relaxed);
    }
}

static void reset_tree_table(void) {
    size_t i;
    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        atomic_store_explicit(&g_tree_slots[i].request_code, 0, memory_order_relaxed);
        atomic_store_explicit(&g_tree_slots[i].status, BLOOD_FS_ERR_NOT_INITIALIZED, memory_order_relaxed);
        atomic_store_explicit(&g_tree_slots[i].uri_len, 0, memory_order_relaxed);
        g_tree_slots[i].uri[0] = '\0';
    }
}

static int32_t reserve_tree_slot(int32_t request_code) {
    size_t i;

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t existing = atomic_load_explicit(&g_tree_slots[i].request_code, memory_order_acquire);
        if (existing == request_code) {
            int32_t st = atomic_load_explicit(&g_tree_slots[i].status, memory_order_acquire);
            if (st == BLOOD_FS_DOC_PENDING) {
                return BLOOD_FS_ERR_ALREADY_PENDING;
            }
            atomic_store_explicit(&g_tree_slots[i].uri_len, 0, memory_order_relaxed);
            g_tree_slots[i].uri[0] = '\0';
            atomic_store_explicit(&g_tree_slots[i].status, BLOOD_FS_DOC_PENDING, memory_order_release);
            return (int32_t)i;
        }
    }

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t expected = 0;
        if (atomic_compare_exchange_strong_explicit(
                &g_tree_slots[i].request_code,
                &expected,
                request_code,
                memory_order_acq_rel,
                memory_order_acquire)) {
            atomic_store_explicit(&g_tree_slots[i].uri_len, 0, memory_order_relaxed);
            g_tree_slots[i].uri[0] = '\0';
            atomic_store_explicit(&g_tree_slots[i].status, BLOOD_FS_DOC_PENDING, memory_order_release);
            return (int32_t)i;
        }
    }

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t existing = atomic_load_explicit(&g_tree_slots[i].request_code, memory_order_acquire);
        int32_t st = atomic_load_explicit(&g_tree_slots[i].status, memory_order_acquire);
        if (existing != 0 && st != BLOOD_FS_DOC_PENDING) {
            if (atomic_compare_exchange_strong_explicit(
                    &g_tree_slots[i].request_code,
                    &existing,
                    request_code,
                    memory_order_acq_rel,
                    memory_order_acquire)) {
                atomic_store_explicit(&g_tree_slots[i].uri_len, 0, memory_order_relaxed);
                g_tree_slots[i].uri[0] = '\0';
                atomic_store_explicit(&g_tree_slots[i].status, BLOOD_FS_DOC_PENDING, memory_order_release);
                return (int32_t)i;
            }
        }
    }

    return BLOOD_FS_ERR_PLATFORM;
}

static void release_tree_slot(int32_t slot_index) {
    if (slot_index >= 0 && slot_index < BLOOD_FS_MAX_PENDING) {
        atomic_store_explicit(&g_tree_slots[slot_index].uri_len, 0, memory_order_release);
        atomic_store_explicit(&g_tree_slots[slot_index].status, BLOOD_FS_ERR_NOT_INITIALIZED, memory_order_release);
        atomic_store_explicit(&g_tree_slots[slot_index].request_code, 0, memory_order_release);
    }
}

static int32_t reserve_slot_in(BloodFsSlot *table, int32_t request_code, int32_t pending_code) {
    size_t i;

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t existing = atomic_load_explicit(&table[i].request_code, memory_order_acquire);
        if (existing == request_code) {
            int32_t st = atomic_load_explicit(&table[i].status, memory_order_acquire);
            if (st == pending_code) {
                return BLOOD_FS_ERR_ALREADY_PENDING;
            }
            atomic_store_explicit(&table[i].status, pending_code, memory_order_release);
            return (int32_t)i;
        }
    }

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t expected = 0;
        if (atomic_compare_exchange_strong_explicit(
                &table[i].request_code,
                &expected,
                request_code,
                memory_order_acq_rel,
                memory_order_acquire)) {
            atomic_store_explicit(&table[i].status, pending_code, memory_order_release);
            return (int32_t)i;
        }
    }

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t existing = atomic_load_explicit(&table[i].request_code, memory_order_acquire);
        int32_t st = atomic_load_explicit(&table[i].status, memory_order_acquire);
        if (existing != 0 && st != pending_code) {
            if (atomic_compare_exchange_strong_explicit(
                    &table[i].request_code,
                    &existing,
                    request_code,
                    memory_order_acq_rel,
                    memory_order_acquire)) {
                atomic_store_explicit(&table[i].status, pending_code, memory_order_release);
                return (int32_t)i;
            }
        }
    }

    return BLOOD_FS_ERR_PLATFORM;
}

static void release_slot_in(BloodFsSlot *table, int32_t slot_index, int32_t empty_status) {
    if (slot_index >= 0 && slot_index < BLOOD_FS_MAX_PENDING) {
        atomic_store_explicit(&table[slot_index].status, empty_status, memory_order_release);
        atomic_store_explicit(&table[slot_index].request_code, 0, memory_order_release);
    }
}

int32_t blood_fs_init(void *native_activity_ptr) {
#ifdef __ANDROID__
    ANativeActivity *activity;
    JNIEnv *env;
    int did_attach;
    jclass cls;
    jmethodID check_mid;
    jmethodID req_mid;
    jmethodID open_doc_mid;
    jobject global_ref;

    if (native_activity_ptr == NULL) {
        return BLOOD_FS_ERR_NOT_INITIALIZED;
    }

    activity = (ANativeActivity *)native_activity_ptr;
    if (activity->vm == NULL || activity->clazz == NULL) {
        return BLOOD_FS_ERR_PLATFORM;
    }

    blood_fs_shutdown();
    reset_table(g_slots, BLOOD_FS_ERR_NOT_INITIALIZED);
    reset_table(g_doc_slots, BLOOD_FS_ERR_NOT_INITIALIZED);
    reset_tree_table();

    g_jvm = activity->vm;
    env = attach_env(&did_attach);
    if (env == NULL) {
        g_jvm = NULL;
        return BLOOD_FS_ERR_PLATFORM;
    }

    global_ref = (*env)->NewGlobalRef(env, activity->clazz);
    if (global_ref == NULL) {
        detach_env_if_needed(did_attach);
        g_jvm = NULL;
        return BLOOD_FS_ERR_PLATFORM;
    }

    cls = (*env)->GetObjectClass(env, global_ref);
    if (cls == NULL) {
        (*env)->DeleteGlobalRef(env, global_ref);
        detach_env_if_needed(did_attach);
        g_jvm = NULL;
        return BLOOD_FS_ERR_PLATFORM;
    }

    check_mid = (*env)->GetMethodID(env, cls, "checkPermissionFromNative", "(I)I");
    req_mid = (*env)->GetMethodID(env, cls, "requestPermissionFromNative", "(II)I");
    open_doc_mid = (*env)->GetMethodID(env, cls, "openDocumentPickerFromNative", "(I)I");
    jmethodID open_doc_mime_mid = (*env)->GetMethodID(
        env, cls, "openDocumentPickerMimeFromNative", "(ILjava/lang/String;)I"
    );
    jmethodID open_folder_mid = (*env)->GetMethodID(env, cls, "openFolderPickerFromNative", "(I)I");
    jmethodID list_tree_mid = (*env)->GetMethodID(
        env, cls, "listTreeEntriesFromNative", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;"
    );
    jmethodID open_tree_doc_mid = (*env)->GetMethodID(
        env, cls, "openTreeDocumentFromNative", "(Ljava/lang/String;)I"
    );

    /*
     * NativeActivity loads the library with dlopen(), which skips JNI_OnLoad on ART.
     * Register native callback methods explicitly here while we hold cls.
     */
    {
        static const JNINativeMethod methods[] = {
            { "nativeOnPermissionResult", "(II)V", (void *)blood_fs_on_permission_result_jni },
            { "nativeOnDocumentResult", "(II)V", (void *)blood_fs_on_document_result_jni },
            { "nativeOnTreeResult", "(ILjava/lang/String;)V", (void *)blood_fs_on_tree_result_jni },
        };
        if ((*env)->RegisterNatives(env, cls, methods, 3) != JNI_OK) {
            if ((*env)->ExceptionCheck(env)) {
                (*env)->ExceptionClear(env);
            }
        }
    }

    (*env)->DeleteLocalRef(env, cls);

    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
    }

    if (check_mid == NULL || req_mid == NULL) {
        (*env)->DeleteGlobalRef(env, global_ref);
        detach_env_if_needed(did_attach);
        g_jvm = NULL;
        return BLOOD_FS_ERR_PLATFORM;
    }

    g_activity_ref = global_ref;
    g_check_method = check_mid;
    g_request_method = req_mid;
    g_open_doc_method = open_doc_mid;
    g_open_doc_mime_method = open_doc_mime_mid;
    g_open_folder_method = open_folder_mid;
    g_list_tree_method = list_tree_mid;
    g_open_tree_doc_method = open_tree_doc_mid;
    detach_env_if_needed(did_attach);
    atomic_store_explicit(&g_initialized, 1, memory_order_release);
    return 0;
#else
    (void)native_activity_ptr;
    reset_table(g_slots, BLOOD_FS_ERR_NOT_INITIALIZED);
    reset_table(g_doc_slots, BLOOD_FS_ERR_NOT_INITIALIZED);
    reset_tree_table();
    atomic_store_explicit(&g_initialized, 0, memory_order_release);
    return BLOOD_FS_ERR_NOT_INITIALIZED;
#endif
}

void blood_fs_shutdown(void) {
#ifdef __ANDROID__
    if (g_activity_ref != NULL && g_jvm != NULL) {
        int did_attach = 0;
        JNIEnv *env = attach_env(&did_attach);
        if (env != NULL) {
            (*env)->DeleteGlobalRef(env, g_activity_ref);
            detach_env_if_needed(did_attach);
        }
    }
    g_activity_ref = NULL;
    g_check_method = NULL;
    g_request_method = NULL;
    g_open_doc_method = NULL;
    g_open_doc_mime_method = NULL;
    g_open_folder_method = NULL;
    g_list_tree_method = NULL;
    g_open_tree_doc_method = NULL;
    g_jvm = NULL;
#endif
    atomic_store_explicit(&g_initialized, 0, memory_order_release);
    reset_table(g_slots, BLOOD_FS_ERR_NOT_INITIALIZED);
    reset_table(g_doc_slots, BLOOD_FS_ERR_NOT_INITIALIZED);
    reset_tree_table();
}

int32_t blood_fs_check_permission(int32_t permission_id) {
    if (!atomic_load_explicit(&g_initialized, memory_order_acquire)) {
        return BLOOD_FS_ERR_NOT_INITIALIZED;
    }
    if (!is_valid_permission_id(permission_id)) {
        return BLOOD_FS_ERR_INVALID_PERMISSION;
    }

#ifdef __ANDROID__
    {
        int did_attach = 0;
        JNIEnv *env = attach_env(&did_attach);
        jint result;

        if (env == NULL || g_activity_ref == NULL || g_check_method == NULL) {
            detach_env_if_needed(did_attach);
            return BLOOD_FS_ERR_PLATFORM;
        }

        result = (*env)->CallIntMethod(env, g_activity_ref, g_check_method, (jint)permission_id);
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            detach_env_if_needed(did_attach);
            return BLOOD_FS_ERR_PLATFORM;
        }

        detach_env_if_needed(did_attach);
        return (int32_t)result;
    }
#else
    return BLOOD_FS_ERR_NOT_INITIALIZED;
#endif
}

int32_t blood_fs_request_permission(int32_t permission_id, int32_t request_code) {
    int32_t slot_index;

    if (!atomic_load_explicit(&g_initialized, memory_order_acquire)) {
        return BLOOD_FS_ERR_NOT_INITIALIZED;
    }
    if (!is_valid_permission_id(permission_id)) {
        return BLOOD_FS_ERR_INVALID_PERMISSION;
    }
    if (request_code <= 0) {
        return BLOOD_FS_ERR_INVALID_REQUEST_CODE;
    }

    slot_index = reserve_slot_in(g_slots, request_code, BLOOD_FS_STATUS_PENDING);
    if (slot_index < 0) {
        return slot_index;
    }

#ifdef __ANDROID__
    {
        int did_attach = 0;
        JNIEnv *env = attach_env(&did_attach);
        jint result;

        if (env == NULL || g_activity_ref == NULL || g_request_method == NULL) {
            detach_env_if_needed(did_attach);
            release_slot_in(g_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
            return BLOOD_FS_ERR_PLATFORM;
        }

        result = (*env)->CallIntMethod(
            env,
            g_activity_ref,
            g_request_method,
            (jint)permission_id,
            (jint)request_code
        );
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            detach_env_if_needed(did_attach);
            release_slot_in(g_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
            return BLOOD_FS_ERR_PLATFORM;
        }

        detach_env_if_needed(did_attach);
        if (result != 0) {
            release_slot_in(g_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
            return BLOOD_FS_ERR_PLATFORM;
        }
        return 0;
    }
#else
    release_slot_in(g_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
    return BLOOD_FS_ERR_NOT_INITIALIZED;
#endif
}

int32_t blood_fs_poll_result(int32_t request_code) {
    size_t i;

    if (!atomic_load_explicit(&g_initialized, memory_order_acquire)) {
        return BLOOD_FS_ERR_NOT_INITIALIZED;
    }
    if (request_code <= 0) {
        return BLOOD_FS_ERR_INVALID_REQUEST_CODE;
    }

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t existing = atomic_load_explicit(&g_slots[i].request_code, memory_order_acquire);
        if (existing == request_code) {
            return atomic_load_explicit(&g_slots[i].status, memory_order_acquire);
        }
    }

    return BLOOD_FS_ERR_INVALID_REQUEST_CODE;
}

void blood_fs_on_permission_result(int32_t request_code, int32_t status_code) {
    size_t i;
    int32_t normalized;

    if (request_code <= 0) {
        return;
    }

    if (status_code == BLOOD_FS_STATUS_GRANTED ||
        status_code == BLOOD_FS_STATUS_DENIED ||
        status_code == BLOOD_FS_STATUS_PERMANENTLY_DENIED) {
        normalized = status_code;
    } else {
        normalized = BLOOD_FS_ERR_PLATFORM;
    }

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t existing = atomic_load_explicit(&g_slots[i].request_code, memory_order_acquire);
        if (existing == request_code) {
            atomic_store_explicit(&g_slots[i].status, normalized, memory_order_release);
            return;
        }
    }
}

int32_t blood_fs_open_document_picker(int32_t request_code) {
    int32_t slot_index;

    if (!atomic_load_explicit(&g_initialized, memory_order_acquire)) {
        return BLOOD_FS_ERR_NOT_INITIALIZED;
    }
    if (request_code <= 0) {
        return BLOOD_FS_ERR_INVALID_REQUEST_CODE;
    }

    slot_index = reserve_slot_in(g_doc_slots, request_code, BLOOD_FS_DOC_PENDING);
    if (slot_index < 0) {
        return slot_index;
    }

#ifdef __ANDROID__
    {
        int did_attach = 0;
        JNIEnv *env = attach_env(&did_attach);
        jint result;

        if (env == NULL || g_activity_ref == NULL || g_open_doc_method == NULL) {
            detach_env_if_needed(did_attach);
            release_slot_in(g_doc_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
            return BLOOD_FS_ERR_PLATFORM;
        }

        result = (*env)->CallIntMethod(env, g_activity_ref, g_open_doc_method, (jint)request_code);
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            detach_env_if_needed(did_attach);
            release_slot_in(g_doc_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
            return BLOOD_FS_ERR_PLATFORM;
        }

        detach_env_if_needed(did_attach);
        if (result != 0) {
            release_slot_in(g_doc_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
            return BLOOD_FS_ERR_PLATFORM;
        }
        return 0;
    }
#else
    release_slot_in(g_doc_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
    return BLOOD_FS_ERR_NOT_INITIALIZED;
#endif
}

int32_t blood_fs_poll_document(int32_t request_code) {
    size_t i;

    if (!atomic_load_explicit(&g_initialized, memory_order_acquire)) {
        return BLOOD_FS_ERR_NOT_INITIALIZED;
    }
    if (request_code <= 0) {
        return BLOOD_FS_ERR_INVALID_REQUEST_CODE;
    }

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t existing = atomic_load_explicit(&g_doc_slots[i].request_code, memory_order_acquire);
        if (existing == request_code) {
            int32_t val = atomic_load_explicit(&g_doc_slots[i].status, memory_order_acquire);
            if (val >= 0) {
                if (atomic_compare_exchange_strong_explicit(
                        &g_doc_slots[i].status,
                        &val,
                        BLOOD_FS_DOC_CONSUMED,
                        memory_order_acq_rel,
                        memory_order_acquire)) {
                    return val;
                }
                return BLOOD_FS_DOC_CONSUMED;
            }
            return val;
        }
    }

    return BLOOD_FS_ERR_INVALID_REQUEST_CODE;
}

void blood_fs_on_document_result(int32_t request_code, int32_t fd) {
    size_t i;
    int32_t stored = (fd >= 0) ? fd : BLOOD_FS_DOC_CANCELLED;

    if (request_code <= 0) {
        return;
    }

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t existing = atomic_load_explicit(&g_doc_slots[i].request_code, memory_order_acquire);
        if (existing == request_code) {
            atomic_store_explicit(&g_doc_slots[i].status, stored, memory_order_release);
            return;
        }
    }

#ifdef __ANDROID__
    if (fd >= 0) {
        close(fd);
    }
#endif
}

int32_t blood_fs_open_document_picker_mime(int32_t request_code, const char *mime_type) {
    int32_t slot_index;
    const char *effective_mime = (mime_type != NULL && mime_type[0] != '\0') ? mime_type : "*/*";

    if (!atomic_load_explicit(&g_initialized, memory_order_acquire)) {
        return BLOOD_FS_ERR_NOT_INITIALIZED;
    }
    if (request_code <= 0) {
        return BLOOD_FS_ERR_INVALID_REQUEST_CODE;
    }

    slot_index = reserve_slot_in(g_doc_slots, request_code, BLOOD_FS_DOC_PENDING);
    if (slot_index < 0) {
        return slot_index;
    }

#ifdef __ANDROID__
    {
        int did_attach = 0;
        JNIEnv *env = attach_env(&did_attach);
        jstring j_mime;
        jint result;

        if (env == NULL || g_activity_ref == NULL || g_open_doc_mime_method == NULL) {
            detach_env_if_needed(did_attach);
            release_slot_in(g_doc_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
            return BLOOD_FS_ERR_PLATFORM;
        }

        j_mime = (*env)->NewStringUTF(env, effective_mime);
        if (j_mime == NULL) {
            if ((*env)->ExceptionCheck(env)) {
                (*env)->ExceptionClear(env);
            }
            detach_env_if_needed(did_attach);
            release_slot_in(g_doc_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
            return BLOOD_FS_ERR_PLATFORM;
        }

        result = (*env)->CallIntMethod(
            env, g_activity_ref, g_open_doc_mime_method, (jint)request_code, j_mime
        );
        (*env)->DeleteLocalRef(env, j_mime);
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            detach_env_if_needed(did_attach);
            release_slot_in(g_doc_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
            return BLOOD_FS_ERR_PLATFORM;
        }

        detach_env_if_needed(did_attach);
        if (result != 0) {
            release_slot_in(g_doc_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
            return BLOOD_FS_ERR_PLATFORM;
        }
        return 0;
    }
#else
    (void)effective_mime;
    release_slot_in(g_doc_slots, slot_index, BLOOD_FS_ERR_NOT_INITIALIZED);
    return BLOOD_FS_ERR_NOT_INITIALIZED;
#endif
}

int64_t blood_fs_document_size(int32_t fd) {
    if (fd < 0) {
        return BLOOD_FS_ERR_PLATFORM;
    }
#ifdef __ANDROID__
    {
        struct stat st;
        if (fstat(fd, &st) != 0 || st.st_size < 0) {
            return BLOOD_FS_ERR_PLATFORM;
        }
        return (int64_t)st.st_size;
    }
#else
    return BLOOD_FS_ERR_NOT_INITIALIZED;
#endif
}

int64_t blood_fs_document_read_at(int32_t fd, uint64_t offset, uint8_t *buf, size_t len) {
    if (fd < 0) {
        return BLOOD_FS_ERR_PLATFORM;
    }
    if (len == 0) {
        return 0;
    }
    if (buf == NULL) {
        return BLOOD_FS_ERR_PLATFORM;
    }
#ifdef __ANDROID__
    {
        ssize_t n = pread(fd, buf, len, (off_t)offset);
        if (n < 0) {
            return BLOOD_FS_ERR_PLATFORM;
        }
        return (int64_t)n;
    }
#else
    (void)offset;
    return BLOOD_FS_ERR_NOT_INITIALIZED;
#endif
}

int32_t blood_fs_open_folder_picker(int32_t request_code) {
    int32_t slot_index;

    if (!atomic_load_explicit(&g_initialized, memory_order_acquire)) {
        return BLOOD_FS_ERR_NOT_INITIALIZED;
    }
    if (request_code <= 0) {
        return BLOOD_FS_ERR_INVALID_REQUEST_CODE;
    }

    slot_index = reserve_tree_slot(request_code);
    if (slot_index < 0) {
        return slot_index;
    }

#ifdef __ANDROID__
    {
        int did_attach = 0;
        JNIEnv *env = attach_env(&did_attach);
        jint result;

        if (env == NULL || g_activity_ref == NULL || g_open_folder_method == NULL) {
            detach_env_if_needed(did_attach);
            release_tree_slot(slot_index);
            return BLOOD_FS_ERR_PLATFORM;
        }

        result = (*env)->CallIntMethod(env, g_activity_ref, g_open_folder_method, (jint)request_code);
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            detach_env_if_needed(did_attach);
            release_tree_slot(slot_index);
            return BLOOD_FS_ERR_PLATFORM;
        }

        detach_env_if_needed(did_attach);
        if (result != 0) {
            release_tree_slot(slot_index);
            return BLOOD_FS_ERR_PLATFORM;
        }
        return 0;
    }
#else
    release_tree_slot(slot_index);
    return BLOOD_FS_ERR_NOT_INITIALIZED;
#endif
}

int32_t blood_fs_poll_tree(int32_t request_code, uint8_t *out_uri, size_t out_cap) {
    size_t i;

    if (!atomic_load_explicit(&g_initialized, memory_order_acquire)) {
        return BLOOD_FS_ERR_NOT_INITIALIZED;
    }
    if (request_code <= 0) {
        return BLOOD_FS_ERR_INVALID_REQUEST_CODE;
    }

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t existing = atomic_load_explicit(&g_tree_slots[i].request_code, memory_order_acquire);
        if (existing == request_code) {
            int32_t st = atomic_load_explicit(&g_tree_slots[i].status, memory_order_acquire);
            if (st == 0) {
                uint32_t len = atomic_load_explicit(&g_tree_slots[i].uri_len, memory_order_acquire);
                if (out_uri == NULL || out_cap < (size_t)len) {
                    return BLOOD_FS_ERR_PLATFORM;
                }
                if (len > 0) {
                    memcpy(out_uri, g_tree_slots[i].uri, (size_t)len);
                }
                atomic_store_explicit(&g_tree_slots[i].status, BLOOD_FS_DOC_CONSUMED, memory_order_release);
                return (int32_t)len;
            }
            return st;
        }
    }

    return BLOOD_FS_ERR_INVALID_REQUEST_CODE;
}

void blood_fs_on_tree_result(int32_t request_code, const char *tree_uri) {
    size_t i;

    if (request_code <= 0) {
        return;
    }

    for (i = 0; i < BLOOD_FS_MAX_PENDING; i++) {
        int32_t existing = atomic_load_explicit(&g_tree_slots[i].request_code, memory_order_acquire);
        if (existing == request_code) {
            if (tree_uri == NULL || tree_uri[0] == '\0') {
                atomic_store_explicit(&g_tree_slots[i].uri_len, 0, memory_order_release);
                atomic_store_explicit(&g_tree_slots[i].status, BLOOD_FS_DOC_CANCELLED, memory_order_release);
                return;
            }
            size_t len = strlen(tree_uri);
            if (len >= BLOOD_FS_MAX_URI_LEN) {
                atomic_store_explicit(&g_tree_slots[i].uri_len, 0, memory_order_release);
                atomic_store_explicit(&g_tree_slots[i].status, BLOOD_FS_ERR_PLATFORM, memory_order_release);
                return;
            }
            memcpy(g_tree_slots[i].uri, tree_uri, len);
            g_tree_slots[i].uri[len] = '\0';
            atomic_store_explicit(&g_tree_slots[i].uri_len, (uint32_t)len, memory_order_release);
            atomic_store_explicit(&g_tree_slots[i].status, 0, memory_order_release);
            return;
        }
    }
}

int32_t blood_fs_list_tree(
    const char *tree_uri,
    const char *folder_uri,
    uint8_t *out_buf,
    size_t out_cap
) {
    if (!atomic_load_explicit(&g_initialized, memory_order_acquire)) {
        return BLOOD_FS_ERR_NOT_INITIALIZED;
    }
    if (tree_uri == NULL || tree_uri[0] == '\0' || out_buf == NULL) {
        return BLOOD_FS_ERR_PLATFORM;
    }

#ifdef __ANDROID__
    {
        int did_attach = 0;
        JNIEnv *env = attach_env(&did_attach);
        jstring j_tree;
        jstring j_folder = NULL;
        jstring j_result;
        const char *utf;
        size_t len;

        if (env == NULL || g_activity_ref == NULL || g_list_tree_method == NULL) {
            detach_env_if_needed(did_attach);
            return BLOOD_FS_ERR_PLATFORM;
        }

        j_tree = (*env)->NewStringUTF(env, tree_uri);
        if (folder_uri != NULL && folder_uri[0] != '\0') {
            j_folder = (*env)->NewStringUTF(env, folder_uri);
        }
        if (j_tree == NULL) {
            if (j_folder != NULL) (*env)->DeleteLocalRef(env, j_folder);
            if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
            detach_env_if_needed(did_attach);
            return BLOOD_FS_ERR_PLATFORM;
        }

        j_result = (jstring)(*env)->CallObjectMethod(
            env, g_activity_ref, g_list_tree_method, j_tree, j_folder
        );
        (*env)->DeleteLocalRef(env, j_tree);
        if (j_folder != NULL) (*env)->DeleteLocalRef(env, j_folder);

        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            detach_env_if_needed(did_attach);
            return BLOOD_FS_ERR_PLATFORM;
        }
        if (j_result == NULL) {
            detach_env_if_needed(did_attach);
            return BLOOD_FS_ERR_PLATFORM;
        }

        utf = (*env)->GetStringUTFChars(env, j_result, NULL);
        if (utf == NULL) {
            (*env)->DeleteLocalRef(env, j_result);
            detach_env_if_needed(did_attach);
            return BLOOD_FS_ERR_PLATFORM;
        }
        len = strlen(utf);
        if (len > out_cap) {
            (*env)->ReleaseStringUTFChars(env, j_result, utf);
            (*env)->DeleteLocalRef(env, j_result);
            detach_env_if_needed(did_attach);
            return BLOOD_FS_ERR_PLATFORM;
        }
        if (len > 0) {
            memcpy(out_buf, utf, len);
        }
        (*env)->ReleaseStringUTFChars(env, j_result, utf);
        (*env)->DeleteLocalRef(env, j_result);
        detach_env_if_needed(did_attach);
        return (int32_t)len;
    }
#else
    (void)folder_uri;
    (void)out_cap;
    return BLOOD_FS_ERR_NOT_INITIALIZED;
#endif
}

int32_t blood_fs_open_tree_document(const char *doc_uri) {
    if (!atomic_load_explicit(&g_initialized, memory_order_acquire)) {
        return BLOOD_FS_ERR_NOT_INITIALIZED;
    }
    if (doc_uri == NULL || doc_uri[0] == '\0') {
        return BLOOD_FS_ERR_PLATFORM;
    }

#ifdef __ANDROID__
    {
        int did_attach = 0;
        JNIEnv *env = attach_env(&did_attach);
        jstring j_doc;
        jint fd;

        if (env == NULL || g_activity_ref == NULL || g_open_tree_doc_method == NULL) {
            detach_env_if_needed(did_attach);
            return BLOOD_FS_ERR_PLATFORM;
        }

        j_doc = (*env)->NewStringUTF(env, doc_uri);
        if (j_doc == NULL) {
            if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
            detach_env_if_needed(did_attach);
            return BLOOD_FS_ERR_PLATFORM;
        }

        fd = (*env)->CallIntMethod(env, g_activity_ref, g_open_tree_doc_method, j_doc);
        (*env)->DeleteLocalRef(env, j_doc);
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            detach_env_if_needed(did_attach);
            return BLOOD_FS_ERR_PLATFORM;
        }

        detach_env_if_needed(did_attach);
        if (fd < 0) {
            return BLOOD_FS_ERR_PLATFORM;
        }
        return (int32_t)fd;
    }
#else
    return BLOOD_FS_ERR_NOT_INITIALIZED;
#endif
}

int32_t blood_fs_close_fd(int32_t fd) {
    if (fd < 0) {
        return BLOOD_FS_ERR_PLATFORM;
    }
#ifdef __ANDROID__
    if (close(fd) != 0) {
        return BLOOD_FS_ERR_PLATFORM;
    }
    return 0;
#else
    return BLOOD_FS_ERR_NOT_INITIALIZED;
#endif
}

#ifdef __ANDROID__
JNIEXPORT void JNICALL
Java_com_vinny_bloodfs_BloodFsActivity_nativeOnPermissionResult(
    JNIEnv *env,
    jobject thiz,
    jint request_code,
    jint status_code
) {
    (void)env;
    (void)thiz;
    blood_fs_on_permission_result((int32_t)request_code, (int32_t)status_code);
}

JNIEXPORT void JNICALL
Java_com_vinny_bloodfs_BloodFsActivity_nativeOnDocumentResult(
    JNIEnv *env,
    jobject thiz,
    jint request_code,
    jint fd
) {
    (void)env;
    (void)thiz;
    blood_fs_on_document_result((int32_t)request_code, (int32_t)fd);
}

JNIEXPORT void JNICALL
Java_com_vinny_bloodfs_BloodFsActivity_nativeOnTreeResult(
    JNIEnv *env,
    jobject thiz,
    jint request_code,
    jstring tree_uri
) {
    (void)thiz;
    blood_fs_on_tree_result_jni(env, NULL, request_code, tree_uri);
}
#endif
