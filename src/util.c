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
#include <sys/wait.h>
#include <unistd.h>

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
    va_list ap;

    if (!e)
        return;
    va_start(ap, fmt);
    vsnprintf(prefix, sizeof(prefix), fmt, ap);
    va_end(ap);
    snprintf(old, sizeof(old), "%s", e->msg);
    snprintf(e->msg, sizeof(e->msg), "%s: %s", prefix, old);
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

int mkdir_p(const char *path)
{
    char tmp[PATH_MAX];
    size_t len;
    char *p;

    len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(tmp, path, len + 1);
    while (len > 1 && tmp[len - 1] == '/')
        tmp[--len] = '\0';

    for (p = tmp + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = '\0';
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
            return -1;
        *p = '/';
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
        return -1;
    return 0;
}

char *path_join(const char *a, const char *b)
{
    size_t na = strlen(a), nb = strlen(b);
    int need_slash = (na > 0 && a[na - 1] != '/');
    char *out = xmalloc(na + (size_t)need_slash + nb + 1);
    memcpy(out, a, na);
    if (need_slash)
        out[na++] = '/';
    memcpy(out + na, b, nb + 1);
    return out;
}

const char *default_cache_dir(void)
{
    static char buf[PATH_MAX];
    const char *home = getenv("HOME");

    if (!home || !*home)
        home = "/tmp";
    snprintf(buf, sizeof(buf), "%s/Library/Caches/ipod-shuffle-restore", home);
    return buf;
}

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
