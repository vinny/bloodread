#ifndef BLOOD_ANDROID_FS_BRIDGE_H
#define BLOOD_ANDROID_FS_BRIDGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Permission identifiers matching blood_android_fs.Permission.id(). */
#define BLOOD_FS_PERM_READ_MEDIA_IMAGES      1
#define BLOOD_FS_PERM_READ_EXTERNAL_STORAGE  2
#define BLOOD_FS_PERM_WRITE_EXTERNAL_STORAGE 3
#define BLOOD_FS_PERM_SAF_OPEN_DOCUMENT      10

/* Permission and poll status codes matching Blood enums. */
#define BLOOD_FS_STATUS_GRANTED              0
#define BLOOD_FS_STATUS_DENIED               1
#define BLOOD_FS_STATUS_PERMANENTLY_DENIED   2
#define BLOOD_FS_STATUS_PENDING              3

/* Error codes returned by the C bridge. */
#define BLOOD_FS_ERR_NOT_INITIALIZED        -1
#define BLOOD_FS_ERR_INVALID_PERMISSION     -2
#define BLOOD_FS_ERR_INVALID_REQUEST_CODE   -3
#define BLOOD_FS_ERR_ALREADY_PENDING        -4
#define BLOOD_FS_ERR_PLATFORM               -5

/* SAF document and tree poll codes (non-negative document return values are OS fds). */
#define BLOOD_FS_DOC_PENDING               -10
#define BLOOD_FS_DOC_CANCELLED             -11
#define BLOOD_FS_DOC_CONSUMED              -12

/* Maximum number of tracked permission, document, and tree requests per table. */
#define BLOOD_FS_MAX_PENDING                32

/* Maximum UTF-8 byte length stored for a granted tree URI (including NUL). */
#define BLOOD_FS_MAX_URI_LEN                1024

/*
 * Initializes the bridge with an ANativeActivity* pointer on Android.
 * Caches JavaVM*, the global Activity reference, JNI method IDs, and registers
 * native callbacks once.
 * Returns 0 on success, or a negative BLOOD_FS_ERR_* code on failure.
 */
int32_t blood_fs_init(void *native_activity_ptr);

/*
 * Releases cached JNI global references and resets bridge state.
 * Safe to call multiple times or when not initialized.
 */
void blood_fs_shutdown(void);

/*
 * Checks a permission synchronously.
 * Returns 0 (Granted), 1 (Denied), 2 (PermanentlyDenied), or negative error.
 */
int32_t blood_fs_check_permission(int32_t permission_id);

/*
 * Dispatches an asynchronous permission request on the Android UI thread.
 * Returns 0 if dispatched, or a negative BLOOD_FS_ERR_* code on failure.
 */
int32_t blood_fs_request_permission(int32_t permission_id, int32_t request_code);

/*
 * Polls the status of a previously issued permission request.
 * Returns 0 (Granted), 1 (Denied), 2 (PermanentlyDenied), 3 (Pending),
 * or a negative BLOOD_FS_ERR_* code.
 */
int32_t blood_fs_poll_result(int32_t request_code);

/*
 * Records a permission result delivered by the Android Activity callback.
 * Thread-safe; safe to call from the UI thread while Blood polls elsewhere.
 */
void blood_fs_on_permission_result(int32_t request_code, int32_t status_code);

/*
 * Opens Android's Storage Access Framework document picker (ACTION_OPEN_DOCUMENT)
 * for any openable MIME type (wildcard any/any).
 * Returns 0 if dispatched, or a negative BLOOD_FS_ERR_* code on failure.
 */
int32_t blood_fs_open_document_picker(int32_t request_code);

/*
 * Opens Android's Storage Access Framework document picker filtered by MIME type
 * (e.g. "application/pdf", "image/png", "application/epub+zip").
 * NULL or empty mime_type defaults to any openable document.
 */
int32_t blood_fs_open_document_picker_mime(int32_t request_code, const char *mime_type);

/*
 * Polls a previously issued SAF document picker request.
 * Returns a detached OS file descriptor (>= 0) once and transfers ownership
 * to the caller. Subsequent polls return BLOOD_FS_DOC_CONSUMED (-12).
 * Returns BLOOD_FS_DOC_PENDING (-10), BLOOD_FS_DOC_CANCELLED (-11), or a
 * negative BLOOD_FS_ERR_* code otherwise.
 */
int32_t blood_fs_poll_document(int32_t request_code);

/*
 * Records a SAF document picker result (fd >= 0 on success, < 0 if cancelled).
 * Thread-safe; called from the Activity's onActivityResult callback.
 */
void blood_fs_on_document_result(int32_t request_code, int32_t fd);

/*
 * Opens Android's SAF folder picker (ACTION_OPEN_DOCUMENT_TREE).
 * Returns 0 if dispatched, or a negative BLOOD_FS_ERR_* code on failure.
 */
int32_t blood_fs_open_folder_picker(int32_t request_code);

/*
 * Polls a previously issued SAF folder picker request.
 * Copies the granted tree URI (UTF-8, without NUL terminator) into out_uri
 * and returns its byte length (>= 0) once. Subsequent polls return
 * BLOOD_FS_DOC_CONSUMED (-12).
 * Returns BLOOD_FS_DOC_PENDING (-10), BLOOD_FS_DOC_CANCELLED (-11), or a
 * negative BLOOD_FS_ERR_* code otherwise.
 */
int32_t blood_fs_poll_tree(int32_t request_code, uint8_t *out_uri, size_t out_cap);

/*
 * Records a SAF folder picker result (tree_uri string on success, NULL if cancelled).
 * Thread-safe; called from the Activity's onActivityResult callback.
 */
void blood_fs_on_tree_result(int32_t request_code, const char *tree_uri);

/*
 * Lists direct children of folder_uri (or the tree root when folder_uri is NULL/empty)
 * within tree_uri. Writes UTF-8 TSV lines of the form:
 *   is_dir\tsize\tmime_type\tdocument_uri\tdisplay_name\n
 * Returns bytes written (>= 0), or a negative BLOOD_FS_ERR_* code on failure.
 */
int32_t blood_fs_list_tree(
    const char *tree_uri,
    const char *folder_uri,
    uint8_t *out_buf,
    size_t out_cap
);

/*
 * Opens a child document URI from a granted SAF tree in read-only mode.
 * Returns a detached OS file descriptor (>= 0), or a negative BLOOD_FS_ERR_* code.
 */
int32_t blood_fs_open_tree_document(const char *doc_uri);

/*
 * Returns the file size in bytes for an open document descriptor via fstat(),
 * or a negative BLOOD_FS_ERR_* code on failure.
 */
int64_t blood_fs_document_size(int32_t fd);

/*
 * Reads up to len bytes from fd at the given byte offset using pread().
 * Returns bytes read (>= 0, 0 on EOF), or a negative BLOOD_FS_ERR_* code.
 */
int64_t blood_fs_document_read_at(int32_t fd, uint64_t offset, uint8_t *buf, size_t len);

/*
 * Closes an OS file descriptor previously returned by blood_fs_poll_document
 * or blood_fs_open_tree_document.
 * Returns 0 on success, or a negative BLOOD_FS_ERR_* code on failure.
 */
int32_t blood_fs_close_fd(int32_t fd);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_ANDROID_FS_BRIDGE_H */
