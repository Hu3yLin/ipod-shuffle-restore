/*
 * iPod shuffle 4 (S5L8443) firmware update protocol over Apple's vendor
 * SCSI CDB 0xC6 ("ShroudedPod" in Apple's iPodUpdater.framework):
 *
 *   C6 90 <type:u8> <length:u32 BE @3..6>     open a firmware stream
 *       type 1 = Bootloader, type 0 = Firmware
 *   C6 91 <blocks:u16 BE @2..3> + data-out    write blocks*4096 bytes
 *   C6 92                                     close / commit stream
 *   C6 31                                     reset device
 *
 * Critical hardware findings (see docs/PROTOCOL.md):
 *   - Bootloader (type 1) must be written in 4096-byte chunks.
 *   - Firmware (type 0) fails with MEDIUM ERROR (03/80/00) at offset 0xC000
 *     when written in 4096-byte chunks; 16384-byte chunks work.
 *
 * SPDX-License-Identifier: MIT
 */
#include "isr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S5L_VPD_MAX 255
#define S5L_XML_MAX sizeof(((isr_sysinfo *)0)->xml)
#define S5L_MAX_STREAM_SIZE (16u * 1024u * 1024u)

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void copy_trimmed(const uint8_t *src, size_t src_len, char *dst, size_t dst_sz)
{
    size_t start = 0, end = src_len;

    while (start < end && (src[start] == ' ' || src[start] == '\0'))
        start++;
    while (end > start && (src[end - 1] == ' ' || src[end - 1] == '\0'))
        end--;
    if (end - start >= dst_sz)
        end = start + dst_sz - 1;
    memcpy(dst, src + start, end - start);
    dst[end - start] = '\0';
}

/* ------------------------------------------------------------------ */
/* INQUIRY / VPD SysInfoExtended                                      */
/* ------------------------------------------------------------------ */

static int inquiry_vpd(uint8_t page, uint8_t out[S5L_VPD_MAX], uint32_t *got,
                       isr_err *err)
{
    uint8_t cdb[6];
    uint8_t buf[S5L_VPD_MAX];
    scsi_result res;

    memset(cdb, 0, sizeof(cdb));
    memset(buf, 0, sizeof(buf));
    cdb[0] = 0x12; /* INQUIRY */
    cdb[1] = 0x01; /* EVPD */
    cdb[2] = page;
    cdb[4] = S5L_VPD_MAX;

    if (scsi_exec(cdb, 6, buf, sizeof(buf), 0, &res, err) != 0)
        return -1;
    *got = res.transferred > S5L_VPD_MAX ? S5L_VPD_MAX : res.transferred;
    memcpy(out, buf, *got);
    return 0;
}

int s5l_probe(isr_sysinfo *si, isr_err *err)
{
    uint8_t cdb[6];
    uint8_t buf[36];
    uint8_t list[S5L_VPD_MAX];
    uint8_t page_buf[S5L_VPD_MAX];
    uint32_t got = 0, list_len, i;
    size_t total = 0;
    scsi_result res;
    uint32_t u32;
    bool b;
    int r;

    memset(si, 0, sizeof(*si));

    /* Standard INQUIRY */
    memset(cdb, 0, sizeof(cdb));
    memset(buf, 0, sizeof(buf));
    cdb[0] = 0x12;
    cdb[4] = sizeof(buf);
    if (scsi_exec(cdb, 6, buf, sizeof(buf), 0, &res, err) != 0) {
        isr_err_wrap(err, "standard INQUIRY");
        return -1;
    }
    copy_trimmed(buf + 8, 8, si->vendor, sizeof(si->vendor));
    copy_trimmed(buf + 16, 16, si->product, sizeof(si->product));
    copy_trimmed(buf + 32, 4, si->revision, sizeof(si->revision));

    /* Apple VPD page 0xC0 lists the SysInfoExtended chunks: 0xC2..0xD0 */
    memset(list, 0, sizeof(list));
    if (inquiry_vpd(0xC0, list, &got, err) != 0) {
        isr_err_wrap(err, "INQUIRY VPD page 0xC0 (Apple SysInfoExtended index)");
        return -1;
    }
    if (got < 4 || list[1] != 0xC0) {
        isr_err_set(err, "VPD page 0xC0 returned invalid header (%02x %02x, %u bytes)",
                    list[0], list[1], got);
        return -1;
    }
    list_len = ((uint32_t)list[2] << 8) | list[3];
    if (list_len < 1 || 4 + list_len > got || list_len > 64) {
        isr_err_set(err, "VPD page 0xC0 lists an invalid page count (%u)", list_len);
        return -1;
    }

    for (i = 0; i < list_len; i++) {
        uint8_t page = list[4 + i];
        uint32_t plen, pgot = 0;

        if (page < 0xC2)
            continue; /* not an XML chunk page */
        memset(page_buf, 0, sizeof(page_buf));
        if (inquiry_vpd(page, page_buf, &pgot, err) != 0) {
            isr_err_wrap(err, "INQUIRY VPD page 0x%02x", page);
            return -1;
        }
        if (pgot < 4 || page_buf[1] != page) {
            isr_err_set(err, "VPD page 0x%02x returned invalid header (%02x, %u bytes)",
                        page, page_buf[1], pgot);
            return -1;
        }
        plen = ((uint32_t)page_buf[2] << 8) | page_buf[3];
        if (plen > 4 + pgot || plen > S5L_VPD_MAX - 4) {
            isr_err_set(err, "VPD page 0x%02x returns %u payload bytes (transferred %u)",
                        page, plen, pgot);
            return -1;
        }
        if (total + plen >= S5L_XML_MAX) {
            isr_err_set(err, "SysInfoExtended is larger than %zu bytes", S5L_XML_MAX - 1);
            return -1;
        }
        memcpy(si->xml + total, page_buf + 4, plen);
        total += plen;
    }
    si->xml[total] = '\0';
    si->xml_len = total;

    if (total == 0 || !strstr(si->xml, "<plist") || !strstr(si->xml, "</plist>")) {
        isr_err_set(err, "device did not return a SysInfoExtended plist (%zu bytes)", total);
        return -1;
    }

    r = plist_get_u32(si->xml, "FamilyID", &u32);
    if (r < 0) {
        isr_err_set(err, "malformed FamilyID in SysInfoExtended");
        return -1;
    }
    if (r > 0) {
        si->family_id = u32;
        si->has_family_id = true;
    }

    r = plist_get_u32(si->xml, "UpdaterFamilyID", &u32);
    if (r < 0) {
        isr_err_set(err, "malformed UpdaterFamilyID in SysInfoExtended");
        return -1;
    }
    if (r > 0) {
        si->updater_family_id = u32;
        si->has_updater_family_id = true;
    }
    if (!si->has_updater_family_id) {
        isr_err_set(err, "SysInfoExtended has no UpdaterFamilyID");
        return -1;
    }

    if (plist_get_string(si->xml, "SerialNumber", si->serial, sizeof(si->serial)) < 0) {
        isr_err_set(err, "malformed SerialNumber in SysInfoExtended");
        return -1;
    }
    if (plist_get_string(si->xml, "BuildID", si->build_id, sizeof(si->build_id)) < 0) {
        isr_err_set(err, "malformed BuildID in SysInfoExtended");
        return -1;
    }
    r = plist_get_u32(si->xml, "FWPartSize", &u32);
    if (r < 0) {
        isr_err_set(err, "malformed FWPartSize in SysInfoExtended");
        return -1;
    }
    if (r > 0) {
        si->fw_part_size = u32;
        si->has_fw_part_size = true;
    }
    r = plist_get_bool(si->xml, "WillFlash", &b);
    if (r < 0) {
        isr_err_set(err, "malformed WillFlash in SysInfoExtended");
        return -1;
    }
    if (r > 0) {
        si->has_will_flash = true;
        si->will_flash = b;
    }
    r = plist_get_bool(si->xml, "USB", &b);
    if (r < 0) {
        isr_err_set(err, "malformed USB flag in SysInfoExtended");
        return -1;
    }
    if (r > 0) {
        si->has_usb_power = true;
        si->usb_power = b;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* vendor CDB 0xC6 commands                                           */
/* ------------------------------------------------------------------ */

int s5l_open_stream(int type, uint32_t length, isr_err *err)
{
    uint8_t cdb[S5L_CDB_LEN];
    scsi_result res;

    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0xC6;
    cdb[1] = 0x90;
    cdb[2] = (uint8_t)type;
    put_be32(cdb + 3, length);
    if (scsi_exec(cdb, S5L_CDB_LEN, NULL, 0, 0, &res, err) != 0) {
        isr_err_wrap(err, "SCSIOpen(type=%d, length=%u)", type, length);
        return -1;
    }
    return 0;
}

int s5l_download_chunk(const uint8_t *data, uint32_t len, isr_err *err)
{
    uint8_t cdb[S5L_CDB_LEN];
    uint32_t blocks;
    scsi_result res;

    if (len == 0 || (len % S5L_BLOCK_SIZE) != 0) {
        isr_err_set(err, "internal error: chunk size %u is not a multiple of %u",
                    len, S5L_BLOCK_SIZE);
        return -1;
    }
    blocks = len / S5L_BLOCK_SIZE;
    if (blocks > 0xffffu) {
        isr_err_set(err, "internal error: chunk size %u is too large", len);
        return -1;
    }
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0xC6;
    cdb[1] = 0x91;
    cdb[2] = (uint8_t)(blocks >> 8);
    cdb[3] = (uint8_t)(blocks & 0xff);
    if (scsi_exec(cdb, S5L_CDB_LEN, (void *)(uintptr_t)data, len, 1, &res, err) != 0) {
        isr_err_wrap(err, "SCSIDownload(%u bytes / %u blocks)", len, blocks);
        return -1;
    }
    return 0;
}

int s5l_close_stream(isr_err *err)
{
    uint8_t cdb[S5L_CDB_LEN];
    scsi_result res;

    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0xC6;
    cdb[1] = 0x92;
    if (scsi_exec(cdb, S5L_CDB_LEN, NULL, 0, 0, &res, err) != 0) {
        isr_err_wrap(err, "SCSIClose");
        return -1;
    }
    return 0;
}

int s5l_reset_device(isr_err *err)
{
    uint8_t cdb[S5L_CDB_LEN];
    scsi_result res;

    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0xC6;
    cdb[1] = 0x31;
    if (scsi_exec(cdb, S5L_CDB_LEN, NULL, 0, 0, &res, err) != 0) {
        isr_err_wrap(err, "SCSIReset");
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* stream writer                                                      */
/* ------------------------------------------------------------------ */

int s5l_stream_write(int type, const uint8_t *data, size_t len, uint32_t chunk,
                     const char *label, s5l_progress_cb cb, void *ctx, isr_err *err)
{
    isr_err tmp;
    uint8_t *buf;
    size_t padded, off = 0;
    uint32_t total_chunks, i;

    if (type != S5L_TYPE_FIRMWARE && type != S5L_TYPE_BOOTLOADER) {
        isr_err_set(err, "internal error: unsupported firmware type %d", type);
        return -1;
    }
    if (!data || len == 0) {
        isr_err_set(err, "%s: empty payload", label ? label : "stream");
        return -1;
    }
    if (chunk < S5L_BLOCK_SIZE || chunk > 65536 || (chunk % S5L_BLOCK_SIZE) != 0) {
        isr_err_set(err, "invalid chunk size %u (must be a multiple of %u, <= 65536)",
                    chunk, S5L_BLOCK_SIZE);
        return -1;
    }
    if (len > S5L_MAX_STREAM_SIZE) {
        isr_err_set(err, "%s: payload too large (%zu bytes)", label ? label : "stream", len);
        return -1;
    }
    padded = (len + chunk - 1) / chunk * chunk;
    if (padded > S5L_MAX_STREAM_SIZE) {
        isr_err_set(err, "%s: padded payload too large (%zu bytes)",
                    label ? label : "stream", padded);
        return -1;
    }
    total_chunks = (uint32_t)(padded / chunk);

    if (s5l_open_stream(type, (uint32_t)padded, err) != 0)
        return -1;

    buf = xcalloc(1, chunk);
    for (i = 0; i < total_chunks; i++) {
        size_t avail = len - off;
        size_t copy = avail < chunk ? avail : chunk;

        memset(buf, 0, chunk);
        memcpy(buf, data + off, copy);
        memset(&tmp, 0, sizeof(tmp));
        if (s5l_download_chunk(buf, chunk, &tmp) != 0) {
            isr_err_set(err, "%s: write failed at chunk %u/%u (offset 0x%zx): %s",
                        label ? label : "stream", i + 1, total_chunks, off, tmp.msg);
            free(buf);
            return -1;
        }
        off += chunk;
        if (cb)
            cb(ctx, type, i + 1, total_chunks, (uint64_t)off, (uint64_t)padded);
    }
    free(buf);

    if (s5l_close_stream(err) != 0) {
        isr_err_wrap(err, "%s: close stream", label ? label : "stream");
        return -1;
    }
    return 0;
}
