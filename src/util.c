/*
 * Small utilities shared by the whole tool.
 * SPDX-License-Identifier: MIT
 */
#include "isr.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

void isr_err_set(isr_err *e, const char *fmt, ...)
{
    va_list ap;
    if (!e)
        return;
    va_start(ap, fmt);
    vsnprintf(e->msg, sizeof(e->msg), fmt, ap);
    va_end(ap);
}

void isr_err_wrap(isr_err *e, const char *fmt, ...)
{
    char prefix[256];
    char old[sizeof(e->msg)];
    char out[sizeof(e->msg)];
    size_t plen, olen, pos = 0;
    va_list ap;

    if (!e)
        return;
    va_start(ap, fmt);
    vsnprintf(prefix, sizeof(prefix), fmt, ap);
    va_end(ap);
    snprintf(old, sizeof(old), "%s", e->msg);

    plen = strlen(prefix);
    olen = strlen(old);
    if (plen > sizeof(out) - 1)
        plen = sizeof(out) - 1;
    memcpy(out, prefix, plen);
    pos = plen;
    if (pos + 1 < sizeof(out))
        out[pos++] = ':';
    if (pos + 1 < sizeof(out))
        out[pos++] = ' ';
    if (olen > sizeof(out) - 1 - pos)
        olen = sizeof(out) - 1 - pos;
    memcpy(out + pos, old, olen);
    pos += olen;
    out[pos] = '\0';
    memcpy(e->msg, out, pos + 1);
}

void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) {
        fprintf(stderr, "fatal: out of memory (%zu bytes)\n", n);
        exit(1);
    }
    return p;
}

void *xcalloc(size_t n, size_t m)
{
    void *p = calloc(n ? n : 1, m ? m : 1);
    if (!p) {
        fprintf(stderr, "fatal: out of memory (%zu x %zu bytes)\n", n, m);
        exit(1);
    }
    return p;
}

char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = xmalloc(n);
    memcpy(p, s, n);
    return p;
}

int read_file(const char *path, uint8_t **out, size_t *out_len, isr_err *err)
{
    FILE *f;
    long size;
    uint8_t *buf;
    size_t got;

    *out = NULL;
    *out_len = 0;

    f = fopen(path, "rb");
    if (!f) {
        isr_err_set(err, "cannot open %s: %s", path, strerror(errno));
        return -1;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        isr_err_set(err, "cannot seek %s: %s", path, strerror(errno));
        fclose(f);
        return -1;
    }
    size = ftell(f);
    if (size < 0) {
        isr_err_set(err, "cannot size %s: %s", path, strerror(errno));
        fclose(f);
        return -1;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        isr_err_set(err, "cannot seek %s: %s", path, strerror(errno));
        fclose(f);
        return -1;
    }
    buf = xmalloc((size_t)size + 1);
    got = fread(buf, 1, (size_t)size, f);
    if (got != (size_t)size) {
        isr_err_set(err, "short read on %s (%zu of %ld bytes)", path, got, size);
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);
    buf[size] = 0;
    *out = buf;
    *out_len = (size_t)size;
    return 0;
}

/* ------------------------------------------------------------------ */
/* path helpers                                                       */
/* ------------------------------------------------------------------ */

#ifdef _WIN32
static int is_sep(char c)
{
    return c == '/' || c == '\\';
}
static int make_dir(const char *p)
{
    return _mkdir(p);
}
#else
static int is_sep(char c)
{
    return c == '/';
}
static int make_dir(const char *p)
{
    return mkdir(p, 0755);
}
#endif

int mkdir_p(const char *path)
{
    char tmp[PATH_MAX];
    size_t len, i;

    if (!path) {
        errno = EINVAL;
        return -1;
    }
    len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(tmp, path, len + 1);
    while (len > 1 && is_sep(tmp[len - 1]))
        tmp[--len] = '\0';

    for (i = 1; i <= len; i++) {
        char saved;

        if (i < len && !is_sep(tmp[i]))
            continue;
        saved = tmp[i];
        tmp[i] = '\0';
        /* Skip drive roots such as "C:" (Windows) and empty prefixes. */
        if (tmp[0] != '\0' && !(tmp[1] == ':' && tmp[2] == '\0')) {
            if (make_dir(tmp) != 0 && errno != EEXIST)
                return -1;
        }
        tmp[i] = saved;
    }
    return 0;
}

char *path_join(const char *a, const char *b)
{
    size_t na = strlen(a), nb = strlen(b);
    int need_slash = (na > 0 && !is_sep(a[na - 1]));
    char sep = '/';
    char *out = xmalloc(na + (size_t)need_slash + nb + 1);

#ifdef _WIN32
    sep = '\\';
#endif
    memcpy(out, a, na);
    if (need_slash)
        out[na++] = sep;
    memcpy(out + na, b, nb + 1);
    return out;
}

const char *default_cache_dir(void)
{
    static char buf[PATH_MAX];

#ifdef _WIN32
    const char *base = getenv("LOCALAPPDATA");

    if (!base || !*base)
        base = getenv("TEMP");
    if (!base || !*base)
        base = ".";
    snprintf(buf, sizeof(buf), "%s\\ipod-shuffle-restore", base);
#else
    const char *home = getenv("HOME");

    if (!home || !*home)
        home = "/tmp";
    snprintf(buf, sizeof(buf), "%s/Library/Caches/ipod-shuffle-restore", home);
#endif
    return buf;
}

/* ------------------------------------------------------------------ */
/* privilege diagnostics                                              */
/* ------------------------------------------------------------------ */

#ifdef _WIN32
void isr_win_error(unsigned long code, char *out, size_t outsz)
{
    wchar_t wbuf[512];
    DWORD n;

    if (!out || outsz == 0)
        return;
    out[0] = '\0';
    n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, (DWORD)code, 0, wbuf,
                       (DWORD)(sizeof(wbuf) / sizeof(wbuf[0])), NULL);
    if (n == 0) {
        snprintf(out, outsz, "Win32 error %lu", code);
        return;
    }
    while (n > 0 && (wbuf[n - 1] == L'\r' || wbuf[n - 1] == L'\n' ||
                     wbuf[n - 1] == L' ' || wbuf[n - 1] == L'.'))
        wbuf[--n] = L'\0';
    if (WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, out, (int)outsz, NULL, NULL) == 0)
        snprintf(out, outsz, "Win32 error %lu", code);
}

int isr_needs_elevation(void)
{
    HANDLE token = NULL;
    TOKEN_ELEVATION elev;
    DWORD len = 0;
    int elevated = 1;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        if (GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &len))
            elevated = elev.TokenIsElevated ? 1 : 0;
        CloseHandle(token);
    }
    return elevated ? 0 : 1;
}
#else
int isr_needs_elevation(void)
{
    return 0;
}
#endif

/* ------------------------------------------------------------------ */
/* child processes                                                    */
/* ------------------------------------------------------------------ */

#ifdef _WIN32

typedef struct {
    wchar_t *data;
    size_t len;
    size_t cap;
} wbuf;

static void wbuf_reserve(wbuf *b, size_t extra)
{
    size_t need = b->len + extra + 1;
    size_t cap;

    if (need <= b->cap)
        return;
    cap = b->cap ? b->cap : 128;
    while (cap < need)
        cap *= 2;
    b->data = realloc(b->data, cap * sizeof(wchar_t));
    if (!b->data) {
        fprintf(stderr, "fatal: out of memory\n");
        exit(1);
    }
    b->cap = cap;
}

static void wbuf_putc(wbuf *b, wchar_t c)
{
    wbuf_reserve(b, 1);
    b->data[b->len++] = c;
    b->data[b->len] = L'\0';
}

static void wbuf_puts(wbuf *b, const wchar_t *s)
{
    size_t n = wcslen(s);
    wbuf_reserve(b, n);
    memcpy(b->data + b->len, s, n * sizeof(wchar_t));
    b->len += n;
    b->data[b->len] = L'\0';
}

/* Quotes one argument the way the MSVC / CommandLineToArgvW parser expects. */
static void wbuf_quote_arg(wbuf *b, const wchar_t *arg)
{
    size_t i, k;
    int need = (*arg == L'\0');

    for (i = 0; arg[i]; i++) {
        if (arg[i] == L' ' || arg[i] == L'\t' || arg[i] == L'"')
            need = 1;
    }
    if (!need) {
        wbuf_puts(b, arg);
        return;
    }
    wbuf_putc(b, L'"');
    for (i = 0; arg[i]; i++) {
        size_t bs = 0;

        while (arg[i] == L'\\') {
            bs++;
            i++;
        }
        if (arg[i] == L'\0') {
            for (k = 0; k < bs * 2; k++)
                wbuf_putc(b, L'\\');
            break;
        }
        if (arg[i] == L'"') {
            for (k = 0; k < bs * 2 + 1; k++)
                wbuf_putc(b, L'\\');
            wbuf_putc(b, L'"');
        } else {
            for (k = 0; k < bs; k++)
                wbuf_putc(b, L'\\');
            wbuf_putc(b, arg[i]);
        }
    }
    wbuf_putc(b, L'"');
}

static wchar_t *utf8_to_wide_alloc(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w;

    if (n <= 0)
        return NULL;
    w = xmalloc((size_t)n * sizeof(wchar_t));
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n) <= 0) {
        free(w);
        return NULL;
    }
    return w;
}

int run_program(char *const argv[], isr_err *err)
{
    wbuf cmd;
    wchar_t *warg;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD code = 0;
    char wmsg[256];
    int i;

    if (!argv || !argv[0]) {
        isr_err_set(err, "internal error: empty command");
        return -1;
    }

    memset(&cmd, 0, sizeof(cmd));
    for (i = 0; argv[i]; i++) {
        warg = utf8_to_wide_alloc(argv[i]);
        if (!warg) {
            isr_err_set(err, "cannot convert argument to UTF-16");
            free(cmd.data);
            return -1;
        }
        if (i > 0)
            wbuf_putc(&cmd, L' ');
        wbuf_quote_arg(&cmd, warg);
        free(warg);
    }
    wbuf_reserve(&cmd, 0);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    fflush(NULL);

    if (!CreateProcessW(NULL, cmd.data, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        DWORD e = GetLastError();
        isr_win_error(e, wmsg, sizeof(wmsg));
        isr_err_set(err, "cannot run %s: %s (GetLastError=%lu)", argv[0], wmsg,
                    (unsigned long)e);
        free(cmd.data);
        return -1;
    }
    free(cmd.data);

    WaitForSingleObject(pi.hProcess, INFINITE);
    if (!GetExitCodeProcess(pi.hProcess, &code))
        code = (DWORD)-1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (code == 0)
        return 0;
    isr_err_set(err, "%s exited with status %lu", argv[0], (unsigned long)code);
    return -1;
}

#else /* POSIX */

int run_program(char *const argv[], isr_err *err)
{
    pid_t pid;
    int status;

    fflush(NULL);
    pid = fork();
    if (pid < 0) {
        isr_err_set(err, "fork failed: %s", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        fprintf(stderr, "cannot run %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR)
            continue;
        isr_err_set(err, "waitpid failed: %s", strerror(errno));
        return -1;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
        return 0;
    if (WIFEXITED(status))
        isr_err_set(err, "%s exited with status %d", argv[0], WEXITSTATUS(status));
    else if (WIFSIGNALED(status))
        isr_err_set(err, "%s was killed by signal %d", argv[0], WTERMSIG(status));
    else
        isr_err_set(err, "%s did not complete", argv[0]);
    return -1;
}

#endif
