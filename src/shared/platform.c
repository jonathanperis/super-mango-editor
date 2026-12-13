/*
 * platform.c — Small OS services raylib does not cover the way the project
 * needs: a monotonic clock, checked string and path copies, the per-user
 * preference folder and the executable's own folder. See platform.h.
 */

#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700  /* glibc declares realpath only for X/Open */
#include "platform.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include <direct.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

uint64_t clock_millis(void)
{
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
#endif
}

double clock_cpu_seconds(void)
{
#if defined(_WIN32)
    /* Windows reports thread CPU time only in 15.6 ms ticks, far too coarse
     * for one frame, so this is wall time from the performance counter. */
    LARGE_INTEGER frequency, now;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)frequency.QuadPart;
#elif defined(__EMSCRIPTEN__)
    /* A browser has no per-thread CPU clock; performance.now() it is. */
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec * 1e-9;
#else
    /* Time this thread spent on a CPU. Unlike wall time it does not grow
     * while the OS runs another program, so a busy machine (a build in
     * the background) disturbs `make bench` much less. */
    struct timespec now;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
    return (double)now.tv_sec + (double)now.tv_nsec * 1e-9;
#endif
}

void clock_wait(unsigned int milliseconds)
{
#ifdef _WIN32
    Sleep(milliseconds);
#else
    struct timespec delay = {(time_t)(milliseconds / 1000), (long)(milliseconds % 1000) * 1000000L};
    while (nanosleep(&delay, &delay) != 0 && errno == EINTR) {}
#endif
}

/* One byte of a writable path as a number, or -1 for a control character. */
static int path_byte(char c)
{
    unsigned char byte = (unsigned char)c;

    if (byte < 0x20 || byte == 0x7f) return -1;
    return byte;
}

int path_copy_checked(char *out, const char *path, size_t capacity)
{
    size_t length = 0;

    if (!out || capacity == 0) return -1;
    out[0] = '\0';
    if (!path || path[0] == '\0') return -1;
    for (; path[length] != '\0'; length++) {
        int byte = path_byte(path[length]);
        if (byte < 0 || length + 1 >= capacity) {
            out[0] = '\0';
            return -1;
        }
        out[length] = (char)byte;
    }
    out[length] = '\0';
    return 0;
}

size_t str_copy(char *dest, const char *source, size_t capacity)
{
    if (!source) {
        if (dest && capacity) dest[0] = '\0';
        return 0;
    }
    size_t size = strlen(source);
    if (dest && capacity) {
        size_t copied = size < capacity ? size : capacity - 1;
        memcpy(dest, source, copied);
        dest[copied] = 0;
    }
    return size;
}

size_t utf8_copy(char *dest, const char *source, size_t capacity)
{
    if (!source || !dest || !capacity) {
        if (dest && capacity) dest[0] = '\0';
        return 0;
    }
    size_t size = strlen(source);
    size_t copied = size < capacity ? size : capacity - 1;
    if (copied < size)
        while (copied && ((unsigned char)source[copied] & 0xc0) == 0x80) copied--;
    memcpy(dest, source, copied);
    dest[copied] = 0;
    return copied;
}

static int make_directory(const char *path)
{
#ifdef _WIN32
    wchar_t wide[4096];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 4096)) return -1;
    return _wmkdir(wide);
#else
    return mkdir(path, 0700);
#endif
}

char *preference_path(const char *organization, const char *application)
{
    char root[4096];
#ifdef _WIN32
    wchar_t wide[MAX_PATH];
    if (SHGetFolderPathW(NULL, CSIDL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, wide) != S_OK) return NULL;
    if (!WideCharToMultiByte(CP_UTF8, 0, wide, -1, root, sizeof(root), NULL, NULL)) return NULL;
#else
    const char *home = getenv("HOME");
#ifdef __APPLE__
    if (!home || snprintf(root, sizeof(root), "%s/Library/Application Support", home) >= (int)sizeof(root)) return NULL;
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    int length = xdg && xdg[0] ? snprintf(root, sizeof(root), "%s", xdg) :
        home ? snprintf(root, sizeof(root), "%s/.local/share", home) : -1;
    if (length < 0 || length >= (int)sizeof(root)) return NULL;
#endif
#endif
    return preference_path_at(root, organization, application);
}

static size_t stripped_len(const char *s, int keep_root)
{
    size_t len = strlen(s);
    size_t min_len = (keep_root && (s[0] == '/' || s[0] == '\\')) ? 1 : 0;
    while (len > min_len && (s[len - 1] == '/' || s[len - 1] == '\\'))
        len--;
    return len;
}

char *preference_path_at(const char *base, const char *organization, const char *application)
{
    if (!base || !base[0] || !organization || !organization[0] ||
        !application || !application[0])
        return NULL;
    size_t base_len = stripped_len(base, 1);
    size_t org_len = stripped_len(organization, 0);
    size_t app_len = stripped_len(application, 0);
    if (base_len == 0 || org_len == 0 || app_len == 0) return NULL;
    int base_is_root = (base_len == 1 && (base[0] == '/' || base[0] == '\\'));
    size_t capacity = base_len + (base_is_root ? 0 : 1) + org_len + 1 + app_len + 2;
    char *result = malloc(capacity);
    if (!result) return NULL;
    snprintf(result, capacity, "%.*s%s%.*s/%.*s/",
             (int)base_len, base, base_is_root ? "" : "/",
             (int)org_len, organization, (int)app_len, application);
#ifdef _WIN32
    /* SHGetFolderPathW creates the base. Do not try to mkdir a UNC server or
     * share while walking its path; only create our organization/app suffix. */
    char *start = result + base_len;
#else
    char *start = result + 1;
#endif
    for (char *p = start; *p; p++) {
        if (*p != '/' && *p != '\\') continue;
#ifdef _WIN32
        if (p[-1] == ':') continue;
#endif
        char separator = *p;
        *p = 0;
        int status = make_directory(result);
        *p = separator;
        if (status != 0 && errno != EEXIST) { free(result); return NULL; }
    }
    return result;
}

char *executable_folder(const char *executable)
{
    if (!executable || !executable[0]) return NULL;
    char *resolved = NULL;
#ifndef _WIN32
    /*
     * A program started through a symbolic link (a link in /usr/local/bin,
     * as Homebrew makes, or one the player made on the desktop) must find
     * assets/ next to the real file, not next to the link. macOS reports the
     * path the program was started by, link included; Linux's
     * /proc/self/exe is already resolved, so realpath changes nothing
     * there. realpath(path, NULL) allocates the result (POSIX.1-2008). If
     * it fails, the path as given is the best there is.
     */
    resolved = realpath(executable, NULL);
#endif
    const char *path = resolved ? resolved : executable;
    const char *last = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    if (!last || (backslash && backslash > last)) last = backslash;
    char *result = NULL;
    if (last) {
        size_t size = (size_t)(last - path) + 1;  /* keep the separator */
        result = malloc(size + 1);
        if (result) {
            memcpy(result, path, size);
            result[size] = 0;
        }
    }
    free(resolved);
    return result;
}

char *application_path(void)
{
    char path[4096];
#ifdef _WIN32
    wchar_t wide[4096];
    DWORD length = GetModuleFileNameW(NULL, wide, 4096);
    if (!length || length >= 4096 || !WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, sizeof(path), NULL, NULL)) return NULL;
#elif defined(__APPLE__)
    uint32_t path_capacity = sizeof(path);
    if (_NSGetExecutablePath(path, &path_capacity)) return NULL;
#elif defined(__EMSCRIPTEN__)
    str_copy(path, "/super-mango", sizeof(path));
#else
    ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (length <= 0 || length >= (ssize_t)sizeof(path) - 1) return NULL;
    path[length] = 0;
#endif
    return executable_folder(path);
}
