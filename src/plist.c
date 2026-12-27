/*
 * Tiny reader for Apple XML property lists.
 *
 * Only what this tool needs: look up a top-level or nested <key> and parse
 * the immediately following <string>, <integer>, <true/> or <false/> value.
 * The buffers involved (IPSW manifests, SysInfoExtended) are small ASCII XML.
 *
 * SPDX-License-Identifier: MIT
 */
#include "isr.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Returns a pointer to the '<' that opens the value, or NULL. */
static const char *value_start(const char *xml, const char *key)
{
    char needle[128];
    const char *p;
    int n;

    if (!xml || !key)
        return NULL;
    n = snprintf(needle, sizeof(needle), "<key>%s</key>", key);
    if (n <= 0 || (size_t)n >= sizeof(needle))
        return NULL;
    p = strstr(xml, needle);
    if (!p)
        return NULL;
    p += (size_t)n;
    while (*p && isspace((unsigned char)*p))
        p++;
    return *p == '<' ? p : NULL;
}

/* Reads the opening tag at p. */
static int read_open_tag(const char *p, char *name, size_t namesz,
                         const char **after_gt, bool *self_closing)
{
    const char *q = p + 1;
    const char *gt;
    size_t n = 0;

    if (*p != '<')
        return -1;
    while (*q && (isalnum((unsigned char)*q) || *q == '_' || *q == '-')) {
        if (n + 1 < namesz)
            name[n++] = *q;
        q++;
    }
    name[n] = '\0';
    if (n == 0)
        return -1;
    /* skip attributes, if any */
    gt = strchr(q, '>');
    if (!gt)
        return -1;
    *self_closing = (gt > p && gt[-1] == '/');
    *after_gt = gt + 1;
    return 0;
}

static int tag_end(const char *start, const char *end_tag, const char **content_end)
{
    const char *e = strstr(start, end_tag);
    if (!e)
        return -1;
    *content_end = e;
    return 0;
}

int plist_get_string(const char *xml, const char *key, char *out, size_t outsz)
{
    const char *p = value_start(xml, key);
    const char *body, *end;
    char tag[32];
    bool self_closing;
    size_t len;

    if (!p)
        return 0;
    if (read_open_tag(p, tag, sizeof(tag), &body, &self_closing) != 0)
        return -1;
    if (strcmp(tag, "string") != 0)
        return -1;
    if (outsz == 0)
        return -1;
    out[0] = '\0';
    if (self_closing)
        return 1;
    if (tag_end(body, "</string>", &end) != 0)
        return -1;
    while (body < end && isspace((unsigned char)*body))
        body++;
    while (end > body && isspace((unsigned char)end[-1]))
        end--;
    len = (size_t)(end - body);
    if (len >= outsz)
        len = outsz - 1;
    memcpy(out, body, len);
    out[len] = '\0';
    return 1;
}

int plist_get_u32(const char *xml, const char *key, uint32_t *out)
{
    const char *p = value_start(xml, key);
    const char *body, *end;
    char tag[32];
    bool self_closing;
    char num[32];
    unsigned long v;
    char *ep = NULL;
    size_t len;

    if (!p)
        return 0;
    if (read_open_tag(p, tag, sizeof(tag), &body, &self_closing) != 0)
        return -1;
    if (strcmp(tag, "integer") != 0 || self_closing)
        return -1;
    if (tag_end(body, "</integer>", &end) != 0)
        return -1;
    while (body < end && isspace((unsigned char)*body))
        body++;
    while (end > body && isspace((unsigned char)end[-1]))
        end--;
    len = (size_t)(end - body);
    if (len == 0 || len >= sizeof(num))
        return -1;
    memcpy(num, body, len);
    num[len] = '\0';
    errno = 0;
    v = strtoul(num, &ep, 10);
    if (errno != 0 || ep == num || *ep != '\0' || v > 0xffffffffUL)
        return -1;
    *out = (uint32_t)v;
    return 1;
}

int plist_get_bool(const char *xml, const char *key, bool *out)
{
    const char *p = value_start(xml, key);
    const char *body;
    char tag[32];
    bool self_closing;
    const char *closing;

    if (!p)
        return 0;
    if (read_open_tag(p, tag, sizeof(tag), &body, &self_closing) != 0)
        return -1;
    if (strcmp(tag, "true") == 0) {
        if (!self_closing) {
            if (tag_end(body, "</true>", &closing) != 0)
                return -1;
        }
        *out = true;
        return 1;
    }
    if (strcmp(tag, "false") == 0) {
        if (!self_closing) {
            if (tag_end(body, "</false>", &closing) != 0)
                return -1;
        }
        *out = false;
        return 1;
    }
    return -1;
}
