/*
 * Minimal ZIP reader: central directory parsing + stored/deflate members.
 * Enough for Apple IPSW archives (no ZIP64, no encryption).
 *
 * SPDX-License-Identifier: MIT
 */
#include "isr.h"
#include "puff.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ZIP_EOCD_SIG 0x06054b50u
#define ZIP_CD_SIG 0x02014b50u
#define ZIP_LFH_SIG 0x04034b50u
#define ZIP_MAX_MEMBER_SIZE (128u * 1024u * 1024u)

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int zip_extract(const uint8_t *zip, size_t zip_len, const char *member_name,
                uint8_t **out, size_t *out_len, isr_err *err)
{
    size_t eocd_pos = 0, min_pos, pos, start;
    uint16_t entries;
    uint32_t cd_offset, cd_size;
    size_t cd_end, p;
    uint16_t i;
    bool found_eocd = false;

    *out = NULL;
    *out_len = 0;

    if (zip_len < 22) {
        isr_err_set(err, "not a ZIP archive (too small)");
        return -1;
    }

    /* Find End Of Central Directory record, scanning backwards. */
    start = zip_len - 22;
    min_pos = start > 65535 ? start - 65535 : 0;
    for (pos = start;; pos--) {
        if (rd32(zip + pos) == ZIP_EOCD_SIG) {
            uint16_t comment_len = rd16(zip + pos + 20);
            if (pos + 22 + comment_len <= zip_len) {
                eocd_pos = pos;
                found_eocd = true;
                break;
            }
        }
        if (pos == min_pos)
            break;
    }
    if (!found_eocd) {
        isr_err_set(err, "not a ZIP archive (no end-of-central-directory record)");
        return -1;
    }

    entries = rd16(zip + eocd_pos + 10);
    cd_size = rd32(zip + eocd_pos + 12);
    cd_offset = rd32(zip + eocd_pos + 16);
    if (entries == 0xffff || cd_size == 0xffffffffu || cd_offset == 0xffffffffu) {
        isr_err_set(err, "ZIP64 archives are not supported");
        return -1;
    }
    if ((size_t)cd_offset > zip_len || (size_t)cd_size > zip_len - (size_t)cd_offset) {
        isr_err_set(err, "corrupt ZIP: central directory out of bounds");
        return -1;
    }
    cd_end = (size_t)cd_offset + (size_t)cd_size;

    p = cd_offset;
    for (i = 0; i < entries; i++) {
        uint16_t flags, method, name_len, extra_len, comment_len;
        uint32_t crc, csize, usize, lfh_offset;
        const uint8_t *name;
        const char *data;
        size_t name_len_wanted;

        if (p + 46 > cd_end || rd32(zip + p) != ZIP_CD_SIG) {
            isr_err_set(err, "corrupt ZIP: bad central directory entry %u", i);
            return -1;
        }
        flags = rd16(zip + p + 8);
        method = rd16(zip + p + 10);
        crc = rd32(zip + p + 16);
        csize = rd32(zip + p + 20);
        usize = rd32(zip + p + 24);
        name_len = rd16(zip + p + 28);
        extra_len = rd16(zip + p + 30);
        comment_len = rd16(zip + p + 32);
        lfh_offset = rd32(zip + p + 42);
        if (p + 46 + name_len > cd_end) {
            isr_err_set(err, "corrupt ZIP: entry name out of bounds");
            return -1;
        }
        name = zip + p + 46;
        name_len_wanted = strlen(member_name);

        if (name_len == name_len_wanted &&
            memcmp(name, member_name, name_len_wanted) == 0) {
            uint32_t lfh_name, lfh_extra;
            size_t data_off;
            uint8_t *buf;

            if (flags & 0x0001) {
                isr_err_set(err, "ZIP member %s is encrypted", member_name);
                return -1;
            }
            if (method != 0 && method != 8) {
                isr_err_set(err, "ZIP member %s uses unsupported compression method %u",
                            member_name, method);
                return -1;
            }
            if (usize > ZIP_MAX_MEMBER_SIZE) {
                isr_err_set(err, "ZIP member %s is implausibly large (%u bytes)",
                            member_name, usize);
                return -1;
            }
            if ((size_t)lfh_offset + 30 > zip_len ||
                rd32(zip + lfh_offset) != ZIP_LFH_SIG) {
                isr_err_set(err, "corrupt ZIP: bad local header for %s", member_name);
                return -1;
            }
            lfh_name = rd16(zip + lfh_offset + 26);
            lfh_extra = rd16(zip + lfh_offset + 28);
            data_off = (size_t)lfh_offset + 30 + lfh_name + lfh_extra;
            if (data_off > zip_len || (size_t)csize > zip_len - data_off) {
                isr_err_set(err, "corrupt ZIP: compressed data for %s is truncated",
                            member_name);
                return -1;
            }
            data = (const char *)zip + data_off;
            buf = xmalloc((size_t)usize + 1);

            if (method == 0) {
                if (csize != usize) {
                    isr_err_set(err, "corrupt ZIP: stored size mismatch for %s", member_name);
                    free(buf);
                    return -1;
                }
                memcpy(buf, data, usize);
            } else {
                unsigned long destlen = usize;
                unsigned long srclen = csize;
                int rc = puff(buf, &destlen, (const unsigned char *)data, &srclen);
                if (rc != 0 || destlen != usize) {
                    isr_err_set(err, "cannot inflate ZIP member %s (puff rc=%d, %lu/%u bytes)",
                                member_name, rc, destlen, usize);
                    free(buf);
                    return -1;
                }
            }
            if (crc32_calc(0, buf, usize) != crc) {
                isr_err_set(err, "CRC mismatch for ZIP member %s", member_name);
                free(buf);
                return -1;
            }
            buf[usize] = '\0';
            *out = buf;
            *out_len = usize;
            return 0;
        }
        p += 46 + (size_t)name_len + extra_len + comment_len;
    }

    isr_err_set(err, "ZIP entry not found: %s", member_name);
    return -1;
}
