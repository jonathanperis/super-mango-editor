/*
 * serializer_io.c — Internal file I/O helpers for TOML serialization.
 */

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700  /* realpath is an XSI extension */
#endif

#include "serializer_io.h"

#include <errno.h>  /* errno, EEXIST, ENOENT */
#include <stdio.h>  /* fprintf, remove, snprintf */
#include <stdlib.h> /* free, malloc, realpath */
#include <string.h> /* memchr, memcpy, memset, strlen, strrchr */
#include <stdint.h> /* uint64_t */

#ifdef _WIN32
#include <windows.h> /* GetCurrentProcessId, MoveFileExW, UTF-8 conversion */
#include <io.h>      /* _commit, _fileno, _open */
#include <fcntl.h>   /* _O_CREAT, _O_EXCL */
#include <sys/stat.h> /* _S_IREAD, _S_IWRITE */
#else
#include <fcntl.h>    /* open, O_CREAT, O_EXCL */
#include <sys/stat.h> /* stat, lstat, fchmod */
#include <unistd.h>   /* getpid, fsync, fileno, close, read, write */
#endif

static int serializer_test_failure = SERIALIZER_TEST_FAILURE_NONE;
static int serializer_test_failure_skip = 0;  /* replaces to let through first */
static int serializer_test_refused_moves = 0; /* fallback tries still to refuse */
#ifdef MANGO_TESTING
/* Only the tests read this count, so only test builds keep it: a variable
 * that is written and never read is a warning (an error under -Werror) in
 * newer compilers. */
static int serializer_test_fallback_try_count = 0; /* fallback tries made */
#endif

#ifdef _WIN32
wchar_t *serializer_utf8_to_wide(const char *path)
{
    int length;
    wchar_t *wide;

    if (!path) return NULL;
    length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                 path, -1, NULL, 0);
    if (length <= 0) return NULL;

    wide = (wchar_t *)malloc((size_t)length * sizeof(*wide));
    if (!wide) return NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                            path, -1, wide, length) <= 0) {
        free(wide);
        return NULL;
    }
    return wide;
}

char *serializer_wide_to_utf8(const wchar_t *value)
{
    int length;
    char *utf8;

    if (!value) return NULL;
    length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                                 value, -1, NULL, 0, NULL, NULL);
    if (length <= 0) return NULL;

    utf8 = (char *)malloc((size_t)length);
    if (!utf8) return NULL;
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                            value, -1, utf8, length, NULL, NULL) <= 0) {
        free(utf8);
        return NULL;
    }
    return utf8;
}

static wchar_t *serializer_ascii_to_wide(const char *value)
{
    size_t length;
    wchar_t *wide;

    if (!value) return NULL;
    length = strlen(value);
    wide = (wchar_t *)malloc((length + 1) * sizeof(*wide));
    if (!wide) return NULL;
    for (size_t i = 0; i <= length; i++) wide[i] = (wchar_t)(unsigned char)value[i];
    return wide;
}
#endif

FILE *serializer_fopen_utf8(const char *path, const char *mode)
{
    if (!path || !mode) return NULL;

#ifdef _WIN32
    {
        wchar_t *wide_path = serializer_utf8_to_wide(path);
        wchar_t *wide_mode = serializer_ascii_to_wide(mode);
        FILE *fp = NULL;

        if (wide_path && wide_mode) fp = _wfopen(wide_path, wide_mode);
        free(wide_path);
        free(wide_mode);
        return fp;
    }
#else
    return fopen(path, mode);
#endif
}

int serializer_remove_utf8(const char *path)
{
    if (!path) return -1;

#ifdef _WIN32
    {
        wchar_t *wide_path = serializer_utf8_to_wide(path);
        int result = wide_path ? _wremove(wide_path) : -1;
        free(wide_path);
        return result;
    }
#else
    return remove(path);
#endif
}

SerializerPathStatus serializer_probe_path_utf8(const char *path)
{
    if (!path || path[0] == '\0') return SERIALIZER_PATH_ERROR;

#ifdef _WIN32
    {
        wchar_t *wide_path = serializer_utf8_to_wide(path);
        DWORD error;
        if (!wide_path) return SERIALIZER_PATH_ERROR;
        if (GetFileAttributesW(wide_path) != INVALID_FILE_ATTRIBUTES) {
            free(wide_path);
            return SERIALIZER_PATH_EXISTING;
        }
        error = GetLastError();
        free(wide_path);
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ||
            error == ERROR_INVALID_NAME) return SERIALIZER_PATH_MISSING;
        return SERIALIZER_PATH_ERROR;
    }
#else
    {
        struct stat st;
        if (stat(path, &st) == 0) return SERIALIZER_PATH_EXISTING;
        if (errno == ENOENT || errno == ENOTDIR) return SERIALIZER_PATH_MISSING;
        return SERIALIZER_PATH_ERROR;
    }
#endif
}

int serializer_file_exists_utf8(const char *path)
{
    FILE *fp;

    if (serializer_probe_path_utf8(path) != SERIALIZER_PATH_EXISTING) return 0;
    fp = serializer_fopen_utf8(path, "rb");
    if (!fp) return 0;
    fclose(fp);
    return 1;
}

SerializerPathStatus serializer_read_bytes(const char *path, size_t max_bytes,
                                           char **out, size_t *out_size,
                                           int *too_large)
{
    *out = NULL;
    if (out_size) *out_size = 0;
    if (too_large) *too_large = 0;
    if (max_bytes == 0) return SERIALIZER_PATH_ERROR;

    /* fopen sets errno only when it fails, and the Windows path conversion
     * may fail without setting it, so clear it first: an old ENOENT left by
     * some earlier call must not make an unreadable file look missing. */
    errno = 0;
    FILE *fp = serializer_fopen_utf8(path, "rb");
    if (!fp) return errno == ENOENT ? SERIALIZER_PATH_MISSING : SERIALIZER_PATH_ERROR;

    /* Pre-size regular-file allocations using fstat/_fstat64 instead of always
     * reserving max_bytes; fall back to max_bytes for pipes or concurrent growth. */
    size_t alloc_size = max_bytes;
#ifdef _WIN32
    struct _stat64 st;
    if (_fstat64(_fileno(fp), &st) == 0 && (st.st_mode & _S_IFMT) == _S_IFREG) {
        if (st.st_size < 0 || (uint64_t)st.st_size >= (uint64_t)max_bytes) {
            fclose(fp);
            if (too_large) *too_large = 1;
            return SERIALIZER_PATH_ERROR;
        }
        alloc_size = (size_t)st.st_size + 2;
        if (alloc_size > max_bytes) alloc_size = max_bytes;
    }
#else
    struct stat st;
    if (fstat(fileno(fp), &st) == 0 && S_ISREG(st.st_mode)) {
        if (st.st_size < 0 || (uint64_t)st.st_size >= (uint64_t)max_bytes) {
            fclose(fp);
            if (too_large) *too_large = 1;
            return SERIALIZER_PATH_ERROR;
        }
        alloc_size = (size_t)st.st_size + 2;
        if (alloc_size > max_bytes) alloc_size = max_bytes;
    }
#endif

    char *text = malloc(alloc_size);
    if (!text) {
        fclose(fp);
        return SERIALIZER_PATH_ERROR;
    }
    /* Ask for alloc_size (up to max_bytes): if the file grew past st.st_size
     * concurrently, expand once to max_bytes and finish reading. */
    size_t size = fread(text, 1, alloc_size, fp);
    int read_failed = ferror(fp);
    if (!read_failed && size == alloc_size && alloc_size < max_bytes) {
        char *grown = realloc(text, max_bytes);
        if (!grown) {
            free(text);
            fclose(fp);
            return SERIALIZER_PATH_ERROR;
        }
        text = grown;
        size += fread(text + size, 1, max_bytes - size, fp);
        read_failed = ferror(fp);
    }
    int too_big = !read_failed && size >= max_bytes;
    if (fclose(fp) != 0) read_failed = 1;
    if (read_failed || too_big) {
        free(text);
        if (too_large) *too_large = too_big && !read_failed;
        return SERIALIZER_PATH_ERROR;
    }
    text[size] = '\0';
    *out = text;
    if (out_size) *out_size = size;
    return SERIALIZER_PATH_EXISTING;
}

SerializerPathStatus serializer_read_file(const char *path, size_t max_bytes,
                                          char **out)
{
    size_t size = 0;
    SerializerPathStatus status = serializer_read_bytes(path, max_bytes, out, &size, NULL);

    /* Text ends at its first NUL, so a NUL inside the file would hide the
     * rest of it from every strlen-based reader: refuse it. */
    if (status == SERIALIZER_PATH_EXISTING && memchr(*out, '\0', size) != NULL) {
        free(*out);
        *out = NULL;
        return SERIALIZER_PATH_ERROR;
    }
    return status;
}

/* FNV-1a, 64 bit: start from the offset basis, then for every byte XOR it
 * in and multiply by the FNV prime. */
#define FNV1A_OFFSET_BASIS UINT64_C(1469598103934665603)
#define FNV1A_PRIME        UINT64_C(1099511628211)

void serializer_fingerprint_bytes(const void *bytes, size_t size,
                                  SerializerFileFingerprint *fingerprint)
{
    const unsigned char *p = bytes;
    uint64_t hash = FNV1A_OFFSET_BASIS;

    for (size_t i = 0; i < size; i++) {
        hash ^= p[i];
        hash *= FNV1A_PRIME;
    }
    fingerprint->size = (uint64_t)size;
    fingerprint->content_hash = hash;
    fingerprint->valid = 1;
}

int serializer_fingerprint_utf8(const char *path,
                                SerializerFileFingerprint *fingerprint)
{
    FILE *fp;
    unsigned char buffer[4096];
    size_t count;
    uint64_t hash = FNV1A_OFFSET_BASIS;
    uint64_t size = 0;

    if (!fingerprint) return -1;
    memset(fingerprint, 0, sizeof(*fingerprint));
    if (!path || path[0] == '\0') return -1;

    fp = serializer_fopen_utf8(path, "rb");
    if (!fp) {
        return serializer_probe_path_utf8(path) == SERIALIZER_PATH_MISSING ? 0 : -1;
    }

    while (!ferror(fp) && !feof(fp)) {
        count = fread(buffer, 1, sizeof(buffer), fp);
        for (size_t i = 0; i < count; i++) {
            hash ^= buffer[i];
            hash *= FNV1A_PRIME;
        }
        size += (uint64_t)count;
    }
    {
        int read_error = ferror(fp);
        int close_error = fclose(fp);
        if (read_error || close_error) return -1;
    }

    fingerprint->size = size;
    fingerprint->content_hash = hash;
    fingerprint->valid = 1;
    return 1;
}

int serializer_fingerprint_equal(const SerializerFileFingerprint *a,
                                 const SerializerFileFingerprint *b)
{
    return a && b && a->valid && b->valid &&
           a->size == b->size && a->content_hash == b->content_hash;
}

int serializer_make_temp_path(const char *path, char *buf, size_t buf_size)
{
    int written;

    if (!path || !buf || buf_size == 0) return -1;

#ifdef _WIN32
    written = snprintf(buf, buf_size, "%s.tmp.%lu", path,
                       (unsigned long)GetCurrentProcessId());
#else
    written = snprintf(buf, buf_size, "%s.tmp.%ld", path, (long)getpid());
#endif

    if (written < 0 || (size_t)written >= buf_size) {
        if (buf_size > 0) buf[0] = '\0';
        return -1;
    }
    return 0;
}

#ifdef MANGO_TESTING
void serializer_test_set_failure(int failure)
{
    serializer_test_failure = failure;
    serializer_test_failure_skip = 0;
    serializer_test_refused_moves = 0;
    serializer_test_fallback_try_count = 0;
}

void serializer_test_set_failure_after(int failure, int skip)
{
    serializer_test_set_failure(failure);
    serializer_test_failure_skip = skip > 0 ? skip : 0;
}

void serializer_test_set_half_replace(int refused_moves)
{
    serializer_test_set_failure(SERIALIZER_TEST_FAILURE_REPLACE_HALF_DONE);
    serializer_test_refused_moves = refused_moves > 0 ? refused_moves : 0;
}

int serializer_test_fallback_tries(void)
{
    return serializer_test_fallback_try_count;
}
#endif

int serializer_test_take_failure(int failure)
{
    if (serializer_test_failure != failure) return 0;
    serializer_test_failure = SERIALIZER_TEST_FAILURE_NONE;
    return 1;
}

int serializer_stream_has_error(FILE *fp)
{
    if (fp && ferror(fp)) return 1;
    if (serializer_test_failure == SERIALIZER_TEST_FAILURE_WRITE) {
        serializer_test_failure = SERIALIZER_TEST_FAILURE_NONE;
        return 1;
    }
    return 0;
}

#ifndef _WIN32
/*
 * copy_target_permissions — Give a temporary file the identity of the file
 * it is about to replace.
 *
 * rename() installs the temporary file itself, so whatever mode, owner and
 * group the temporary file has is what the saved file ends up with.  Copying
 * them from the old file means a save never quietly changes who may read
 * the level.  fchown can only give a file away when we are allowed to (the
 * owner may usually pick another of their own groups, root may do anything),
 * so a refusal is ignored: the file then simply belongs to the saver.
 */
static void copy_target_permissions(int fd, const char *target_path)
{
    struct stat target_stat;

    if (lstat(target_path, &target_stat) != 0 || !S_ISREG(target_stat.st_mode))
        return;
    /* Not allowed? Then the file simply stays the saver's. The result is
     * kept in a variable because glibc marks fchown "must use the result"
     * and a plain (void) cast does not satisfy that under release flags. */
    int owner_kept = fchown(fd, target_stat.st_uid, target_stat.st_gid) == 0;
    (void)owner_kept;
    /* chown can clear set-id bits, so the mode is applied afterwards. */
    (void)fchmod(fd, target_stat.st_mode & 07777);
}
#endif

/*
 * open_temp_with_mode — Shared body of serializer_open_temp and
 * serializer_open_temp_shared; only the POSIX creation mode differs.
 */
static FILE *open_temp_with_mode(const char *target_path, char *temp_path,
                                 size_t temp_path_size, int create_mode)
{
    unsigned long attempt;
    unsigned long process_id;

    if (!target_path || !temp_path || temp_path_size == 0) return NULL;

#ifdef _WIN32
    process_id = (unsigned long)GetCurrentProcessId();
#else
    process_id = (unsigned long)getpid();
#endif

    for (attempt = 0; attempt < 1000; attempt++) {
        int written;
        int fd;

        if (attempt == 0) {
            written = snprintf(temp_path, temp_path_size, "%s.tmp.%lu",
                               target_path, process_id);
        } else {
            written = snprintf(temp_path, temp_path_size, "%s.tmp.%lu.%lu",
                               target_path, process_id,
                               attempt);
        }
        if (written < 0 || (size_t)written >= temp_path_size) {
            temp_path[0] = '\0';
            return NULL;
        }

#ifdef _WIN32
        {
            wchar_t *wide_path = serializer_utf8_to_wide(temp_path);
            if (!wide_path) return NULL;
            fd = _wopen(wide_path, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                        _S_IREAD | _S_IWRITE);
            free(wide_path);
        }
#else
        /* open() removes the umask bits from create_mode for us. */
        fd = open(temp_path, O_WRONLY | O_CREAT | O_EXCL, (mode_t)create_mode);
#endif

        if (fd < 0) {
            if (errno == EEXIST) continue;
            temp_path[0] = '\0';
            return NULL;
        }

#ifndef _WIN32
        copy_target_permissions(fd, target_path);
#else
        (void)create_mode;  /* Windows files have no POSIX mode bits. */
#endif

#ifdef _WIN32
        {
            FILE *fp = _fdopen(fd, "wb");
            if (!fp) {
                _close(fd);
                serializer_remove_temp(temp_path);
                temp_path[0] = '\0';
            }
            return fp;
        }
#else
        {
            FILE *fp = fdopen(fd, "wb");
            if (!fp) {
                close(fd);
                serializer_remove_temp(temp_path);
                temp_path[0] = '\0';
            }
            return fp;
        }
#endif
    }

    temp_path[0] = '\0';
    return NULL;
}

FILE *serializer_open_temp(const char *target_path, char *temp_path,
                           size_t temp_path_size)
{
    return open_temp_with_mode(target_path, temp_path, temp_path_size, 0600);
}

FILE *serializer_open_temp_shared(const char *target_path, char *temp_path,
                                  size_t temp_path_size)
{
    return open_temp_with_mode(target_path, temp_path, temp_path_size, 0666);
}

/*
 * 1 = every save is pushed to the disk before it counts (fsync). 0 skips
 * that wait: the bytes are still written and read back correctly by this
 * process, they are just not guaranteed to survive a power cut.
 */
static int serializer_durable = 1;

void serializer_set_durable(int durable)
{
    serializer_durable = durable != 0;
}

int serializer_flush(FILE *fp)
{
    if (!fp || serializer_stream_has_error(fp)) return -1;
    if (serializer_test_failure == SERIALIZER_TEST_FAILURE_FLUSH) {
        serializer_test_failure = SERIALIZER_TEST_FAILURE_NONE;
        return -1;
    }
    if (fflush(fp) != 0 || serializer_stream_has_error(fp)) return -1;

    if (serializer_durable) {
#ifdef _WIN32
        if (_commit(_fileno(fp)) != 0) return -1;
#elif defined(__APPLE__) || defined(__linux__) || defined(__unix__)
        if (fsync(fileno(fp)) != 0) return -1;
#endif
    }

    return serializer_stream_has_error(fp) ? -1 : 0;
}

/*
 * serializer_sync_parent_dir — Make a completed rename/link durable.
 *
 * fsync(file) persists the bytes, but the new directory entry created by
 * rename() or link() lives in the parent directory.  Without syncing that
 * directory, a power loss right after "Saved" can bring back the old file.
 * Some filesystems cannot fsync a directory and report EINVAL; nothing more
 * can be done there, so that one error is treated as success.
 *
 * Callers run this after the new file is already in place, so a failure
 * here is only a warning: the save happened and reads will see it.
 * Reporting it as a failed save would leave the editor believing the old
 * bytes are on disk, and a create-only save would then fail forever
 * because its target now exists.
 */
#ifndef _WIN32   /* Windows replaces files with MOVEFILE_WRITE_THROUGH. */
static int serializer_sync_parent_dir(const char *path)
{
#if defined(__EMSCRIPTEN__)
    /* The browser's in-memory filesystem has no real disk to flush. */
    (void)path;
    return 0;
#else
    char dir[SERIALIZER_IO_PATH_MAX];
    const char *slash = strrchr(path, '/');
    size_t length;
    int fd;
    int result = 0;

    if (serializer_test_failure == SERIALIZER_TEST_FAILURE_DIR_SYNC) {
        serializer_test_failure = SERIALIZER_TEST_FAILURE_NONE;
        return -1;
    }
    if (!serializer_durable) return 0;
    if (!slash) {
        memcpy(dir, ".", 2);            /* "level.toml" lives in "." */
    } else if (slash == path) {
        memcpy(dir, "/", 2);            /* "/level.toml" lives in "/" */
    } else {
        length = (size_t)(slash - path);
        if (length >= sizeof(dir)) return -1;
        memcpy(dir, path, length);
        dir[length] = '\0';
    }

    fd = open(dir, O_RDONLY);
    if (fd < 0) return -1;
    if (fsync(fd) != 0 && errno != EINVAL) result = -1;
    if (close(fd) != 0) result = -1;
    return result;
#endif
}

/* The file is already installed; a failed directory sync only weakens
 * crash durability, so warn and let the save succeed. */
static void serializer_sync_parent_dir_or_warn(const char *path)
{
    if (serializer_sync_parent_dir(path) != 0) {
        fprintf(stderr, "serializer: warning: saved '%s' but could not sync its "
                "folder; a power loss now could undo the save\n", path);
    }
}
#endif /* !_WIN32 */

int serializer_path_is_symlink(const char *path)
{
    if (!path || path[0] == '\0') return 0;
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    {
        struct stat link_stat;
        /* lstat describes the link itself; stat would describe its target. */
        return lstat(path, &link_stat) == 0 && S_ISLNK(link_stat.st_mode);
    }
#else
    return 0;
#endif
}

int serializer_same_file_utf8(const char *a, const char *b)
{
    if (!a || !b || a[0] == '\0' || b[0] == '\0') return 0;
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    {
        /* Two spellings of one file (a symlinked folder, "./x" against "x")
         * share a device and inode number; comparing strings would miss it. */
        struct stat a_stat;
        struct stat b_stat;
        return stat(a, &a_stat) == 0 && stat(b, &b_stat) == 0 &&
               a_stat.st_dev == b_stat.st_dev && a_stat.st_ino == b_stat.st_ino;
    }
#elif defined(_WIN32)
    {
        /* Windows has no inode, but every open file reports the serial number
         * of its volume and a file index that is unique on that volume. Two
         * spellings ("C:\x\levels\a.toml" against "levels/a.toml") match
         * when both numbers do. */
        BY_HANDLE_FILE_INFORMATION info[2];
        const char *paths[2] = {a, b};
        for (int i = 0; i < 2; i++) {
            wchar_t *wide = serializer_utf8_to_wide(paths[i]);
            if (!wide) return 0;
            /* Access 0 asks only for attributes, so a file another program
             * holds open still answers; BACKUP_SEMANTICS allows folders too. */
            HANDLE handle = CreateFileW(wide, 0,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
            free(wide);
            if (handle == INVALID_HANDLE_VALUE) return 0;
            BOOL ok = GetFileInformationByHandle(handle, &info[i]);
            CloseHandle(handle);
            if (!ok) return 0;
        }
        return info[0].dwVolumeSerialNumber == info[1].dwVolumeSerialNumber &&
               info[0].nFileIndexHigh == info[1].nFileIndexHigh &&
               info[0].nFileIndexLow == info[1].nFileIndexLow;
    }
#else
    return 0;
#endif
}

int serializer_resolve_save_target(const char *path, char *buf, size_t buf_size)
{
    if (!path || !buf || buf_size == 0) return -1;

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    {
        struct stat link_stat;
        if (lstat(path, &link_stat) == 0 && S_ISLNK(link_stat.st_mode)) {
            char *resolved = realpath(path, NULL);
            if (resolved) {
                size_t length = strlen(resolved);
                int fits = length < buf_size;
                if (fits) memcpy(buf, resolved, length + 1);
                free(resolved);
                return fits ? 0 : -1;
            }
            /* A dangling link has no target to update; replace the link. */
        }
    }
#endif

    if (strlen(path) >= buf_size) return -1;
    memcpy(buf, path, strlen(path) + 1);
    return 0;
}

/*
 * take_half_done_replace — Test seam for the half-finished Windows replace
 * (SERIALIZER_TEST_FAILURE_REPLACE_HALF_DONE).  Returns 1 when the caller
 * must act as if its first step had moved the original away and then failed.
 * The original is really deleted here, because that is the state the real
 * failure leaves behind: only the temporary file still holds the level.
 * Always 0 in normal runs, where nothing can arm the seam.
 */
static int take_half_done_replace(const char *target_path)
{
    if (serializer_test_failure != SERIALIZER_TEST_FAILURE_REPLACE_HALF_DONE) return 0;
    serializer_test_failure = SERIALIZER_TEST_FAILURE_NONE;
    (void)serializer_remove_utf8(target_path);
    return 1;
}

/* Test seam: counts one try of the fallback move and returns 1 when a test
 * asked for this try to fail.  Always 0 in normal runs. */
static int take_refused_move(void)
{
#ifdef MANGO_TESTING
    serializer_test_fallback_try_count++;
#endif
    if (serializer_test_refused_moves <= 0) return 0;
    serializer_test_refused_moves--;
    return 1;
}

#ifdef _WIN32
typedef wchar_t SerializerNativeChar;  /* Windows file calls take UTF-16 */
#else
typedef char SerializerNativeChar;
#endif

/* One try at moving the temporary file onto the target name, replacing
 * whatever is there.  Returns 0 when the move happened. */
static int move_into_place(const SerializerNativeChar *temp,
                           const SerializerNativeChar *target)
{
#ifdef _WIN32
    return MoveFileExW(temp, target,
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)
           ? 0 : -1;
#else
    return rename(temp, target);
#endif
}

/* Give whatever still holds the file a moment to let go of it. */
static void wait_before_next_move(void)
{
#ifdef _WIN32
    Sleep(100);
#endif
    /* POSIX: nothing is waited for, because only a test gets this far there
     * (see finish_half_done_replace). */
}

/*
 * finish_half_done_replace — Move the finished temporary file onto the
 * target name after a replace that stopped halfway.
 *
 * Windows' ReplaceFileW works in steps: it renames the original out of the
 * way, then moves the new file in.  When the second step fails (an antivirus
 * scanner holding the file open is a common cause) the original may already
 * be gone, and the temporary file is then the only copy of the level, so it
 * must never be deleted.  A plain move finishes the job.  A scanner usually
 * lets go within a fraction of a second, so the move is tried a few times,
 * 100 ms apart.  Returns 0 once a move works, or
 * SERIALIZER_REPLACE_TEMP_KEPT when every try failed: the caller keeps the
 * temporary file.
 *
 * rename() on POSIX is a single step and cannot stop halfway, so there only
 * the test seam calls this.  That lets the tests check the counting of tries
 * on every platform, while Windows runs the real MoveFileExW.
 */
static int finish_half_done_replace(const SerializerNativeChar *temp,
                                    const SerializerNativeChar *target)
{
    int real_moves = 0;

    for (int attempt = 0; attempt < SERIALIZER_REPLACE_MOVE_TRIES; attempt++) {
        if (take_refused_move()) continue;   /* a test refused this try */
        /* Wait only after a real move failed: that is when something else
         * may still hold the file.  A try refused by a test never waits, so
         * no test depends on the clock. */
        if (real_moves++ > 0) wait_before_next_move();
        if (move_into_place(temp, target) == 0) return 0;
    }
    return SERIALIZER_REPLACE_TEMP_KEPT;
}

int serializer_replace_file(const char *temp_path, const char *target_path)
{
    if (!temp_path || !target_path) return -1;
    if (serializer_test_failure == SERIALIZER_TEST_FAILURE_REPLACE_STRANDED ||
        serializer_test_failure == SERIALIZER_TEST_FAILURE_REPLACE) {
        if (serializer_test_failure_skip > 0) {
            serializer_test_failure_skip--;    /* this replace goes through */
        } else {
            int stranded = serializer_test_failure == SERIALIZER_TEST_FAILURE_REPLACE_STRANDED;
            serializer_test_failure = SERIALIZER_TEST_FAILURE_NONE;
            return stranded ? SERIALIZER_REPLACE_TEMP_KEPT : -1;
        }
    }

#ifdef _WIN32
    {
        wchar_t *wide_temp = serializer_utf8_to_wide(temp_path);
        wchar_t *wide_target = serializer_utf8_to_wide(target_path);
        int result = -1;

        if (wide_temp && wide_target) {
            DWORD attributes = GetFileAttributesW(wide_target);

            if (attributes != INVALID_FILE_ATTRIBUTES) {
                /* A test can stand in for a ReplaceFileW that stopped
                 * halfway; ReplaceFileW itself is then not called. */
                int half_done = take_half_done_replace(target_path);

                if (!half_done && ReplaceFileW(wide_target, wide_temp, NULL,
                                               0, NULL, NULL)) {
                    result = 0;
                } else {
                    /* These two errors mean ReplaceFileW moved the original
                     * away but did not move the new file in.  Any other
                     * error left the target as it was, and the save simply
                     * failed (-1). */
                    DWORD error = half_done ? ERROR_UNABLE_TO_MOVE_REPLACEMENT_2
                                            : GetLastError();
                    if (error == ERROR_UNABLE_TO_MOVE_REPLACEMENT ||
                        error == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2) {
                        result = finish_half_done_replace(wide_temp, wide_target);
                    }
                }
            } else if (GetLastError() == ERROR_FILE_NOT_FOUND) {
                if (MoveFileExW(wide_temp, wide_target,
                                MOVEFILE_WRITE_THROUGH)) {
                    result = 0;
                }
            }
        }
        free(wide_temp);
        free(wide_target);
        return result;
    }
#else
    if (take_half_done_replace(target_path)) {
        /* Only a test gets here: rename() never stops halfway.  The seam has
         * removed the original, as the Windows failure would have; finish
         * the way Windows does, so the same tests run on every platform. */
        int result = finish_half_done_replace(temp_path, target_path);
        if (result == 0) serializer_sync_parent_dir_or_warn(target_path);
        return result;
    }
    /* POSIX rename is atomic within one filesystem, but this is not a
     * compare-and-replace operation; callers recheck fingerprints first.
     * rename() replaces a symlink itself, never the file it points to, so a
     * link planted at the destination cannot redirect the write.  The editor
     * resolves a link first only when it saves back the file it opened. */
    if (rename(temp_path, target_path) != 0) return -1;
    serializer_sync_parent_dir_or_warn(target_path);
    return 0;
#endif
}

#ifndef _WIN32
/*
 * serializer_link_unsupported — Did link() fail because this filesystem
 * has no hard links (FAT/exFAT drives, many network shares), rather than
 * because the target exists or the folder is not writable?
 */
static int serializer_link_unsupported(int error)
{
    if (error == EPERM || error == EXDEV) return 1;
#ifdef ENOTSUP
    if (error == ENOTSUP) return 1;
#endif
#ifdef EOPNOTSUPP
    if (error == EOPNOTSUPP) return 1;
#endif
#ifdef ENOSYS
    if (error == ENOSYS) return 1;
#endif
    return 0;
}

/*
 * serializer_create_without_link — Create-only install without link().
 *
 * O_EXCL claims the target name: it fails if anything, a dangling symlink
 * included, is already there, so an existing file is never replaced.  The
 * finished temporary file is then copied into the claimed file through the
 * descriptor we hold, never through the name again, so nothing that appears
 * at that name afterwards can be written to or replaced.  The copy is
 * flushed before the temporary file goes away.
 *
 * Unlike link(), a reader opening the file during the copy can see it
 * partly written.  This path only runs on drives without hard links
 * (FAT/exFAT, many network shares), and a create-only save there has no
 * atomic option that also refuses to replace an existing file.
 */
static int serializer_create_without_link(const char *temp_path,
                                          const char *target_path)
{
    char buffer[8192];
    int failed = 0;
    struct stat temp_stat;
    int in = open(temp_path, O_RDONLY);
    if (in < 0) return -1;
    /* The copy gets the temporary file's mode (private or shared, as the
     * caller chose when it opened the temporary file). */
    if (fstat(in, &temp_stat) != 0) {
        (void)close(in);
        return -1;
    }
    int out = open(target_path, O_WRONLY | O_CREAT | O_EXCL,
                   temp_stat.st_mode & 0777);
    if (out < 0) {
        (void)close(in);
        return -1;
    }

    while (!failed) {
        ssize_t got = read(in, buffer, sizeof(buffer));
        if (got == 0) break;
        if (got < 0) {
            if (errno != EINTR) failed = 1;
            continue;
        }
        for (ssize_t done = 0; done < got && !failed;) {
            ssize_t put = write(out, buffer + done, (size_t)(got - done));
            if (put < 0) {
                if (errno != EINTR) failed = 1;
                continue;
            }
            done += put;
        }
    }
    if (!failed && serializer_durable && fsync(out) != 0) failed = 1;
    (void)close(in);
    if (close(out) != 0) failed = 1;
    if (failed) {
        (void)unlink(target_path);   /* our own half-written claim */
        return -1;
    }
    (void)unlink(temp_path);
    serializer_sync_parent_dir_or_warn(target_path);
    return 0;
}
#endif

int serializer_create_file(const char *temp_path, const char *target_path)
{
    if (!temp_path || !target_path) return -1;
    if (serializer_test_failure == SERIALIZER_TEST_FAILURE_TARGET_APPEARED) {
        serializer_test_failure = SERIALIZER_TEST_FAILURE_NONE;
        return -1;
    }

#ifdef _WIN32
    {
        wchar_t *wide_temp = serializer_utf8_to_wide(temp_path);
        wchar_t *wide_target = serializer_utf8_to_wide(target_path);
        int result = -1;

        if (wide_temp && wide_target &&
            MoveFileExW(wide_temp, wide_target, MOVEFILE_WRITE_THROUGH)) {
            result = 0;
        }
        free(wide_temp);
        free(wide_target);
        return result;
    }
#else
    {
        int link_result;
        /* link() gives create-only installation: an appearing target wins. */
        if (serializer_test_failure == SERIALIZER_TEST_FAILURE_NO_HARD_LINKS) {
            serializer_test_failure = SERIALIZER_TEST_FAILURE_NONE;
            errno = EPERM;
            link_result = -1;
        } else {
            link_result = link(temp_path, target_path);
        }
        if (link_result != 0) {
            if (!serializer_link_unsupported(errno)) return -1;
            return serializer_create_without_link(temp_path, target_path);
        }
    }
    if (unlink(temp_path) != 0) {
        (void)unlink(target_path);
        return -1;
    }
    serializer_sync_parent_dir_or_warn(target_path);
    return 0;
#endif
}

void serializer_remove_temp(const char *path)
{
    if (path) (void)serializer_remove_utf8(path);
}

int serializer_install_temp(const char *temp_path, const char *target_path,
                            int create_only)
{
    int result = create_only ? serializer_create_file(temp_path, target_path)
                             : serializer_replace_file(temp_path, target_path);

    /* After a half-finished Windows replace the old target may be gone and
     * the temporary file is the only complete copy: leave it on disk. Any
     * other failure left the target as it was, so the temporary is litter. */
    if (result != 0 && result != SERIALIZER_REPLACE_TEMP_KEPT)
        serializer_remove_temp(temp_path);
    return result;
}
