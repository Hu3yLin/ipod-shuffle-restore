/*
 * Host-side unit tests. No iPod required.
 *
 * The tests link the real core (s5l.c, zip.c, inflate.c, sha256.c, crc32.c,
 * plist.c, ipsw.c, util.c) against a mock SCSI transport, so the exact CDB
 * sequence, chunk sizes and padding of the validated flash procedure are
 * checked byte for byte.
 *
 * SPDX-License-Identifier: MIT
 */
#include "isr.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

/* ================================================================== */
/* mock SCSI transport                                                */
/* ================================================================== */

#define MOCK_MAX_CDBS 512
#define MOCK_MAX_PAGES 16
#define MOCK_PAGE_PAYLOAD 248

static const char *mock_xml = NULL;
static int mock_npages = 0;
static uint8_t mock_page_data[MOCK_MAX_PAGES][MOCK_PAGE_PAYLOAD];
static uint32_t mock_page_len[MOCK_MAX_PAGES];

int mock_cdb_count;
static uint8_t mock_cdbs[MOCK_MAX_CDBS][16];
static uint32_t mock_data_lens[MOCK_MAX_CDBS];
static uint8_t *mock_stream;
static size_t mock_stream_len;
static size_t mock_stream_cap;

static int mock_cur_type = -1;
static int mock_cur_chunk = 0;

static int mock_fail_type = -1;
static int mock_fail_chunk = 0; /* 1-based; 0 = disabled */
static int mock_fail_key, mock_fail_asc, mock_fail_ascq;

static void mock_reset(void)
{
    mock_cdb_count = 0;
    memset(mock_cdbs, 0, sizeof(mock_cdbs));
    memset(mock_data_lens, 0, sizeof(mock_data_lens));
    free(mock_stream);
    mock_stream = NULL;
    mock_stream_len = 0;
    mock_stream_cap = 0;
    mock_cur_type = -1;
    mock_cur_chunk = 0;
    mock_fail_type = -1;
    mock_fail_chunk = 0;
}

static void mock_fail_at(int type, int chunk_1based, int key, int asc, int ascq)
{
    mock_fail_type = type;
    mock_fail_chunk = chunk_1based;
    mock_fail_key = key;
    mock_fail_asc = asc;
    mock_fail_ascq = ascq;
}

static void mock_set_sysinfo_xml(const char *xml)
{
    size_t len = strlen(xml);
    int i;

    mock_xml = xml;
    mock_npages = (int)((len + MOCK_PAGE_PAYLOAD - 1) / MOCK_PAGE_PAYLOAD);
    if (mock_npages > MOCK_MAX_PAGES)
        mock_npages = MOCK_MAX_PAGES;
    for (i = 0; i < mock_npages; i++) {
        size_t off = (size_t)i * MOCK_PAGE_PAYLOAD;
        size_t n = len - off;
        if (n > MOCK_PAGE_PAYLOAD)
            n = MOCK_PAGE_PAYLOAD;
        memcpy(mock_page_data[i], xml + off, n);
        mock_page_len[i] = (uint32_t)n;
    }
}

static void mock_append(const uint8_t *data, uint32_t len)
{
    if (mock_stream_len + len > mock_stream_cap) {
        size_t cap = mock_stream_cap ? mock_stream_cap * 2 : 65536;
        while (cap < mock_stream_len + len)
            cap *= 2;
        mock_stream = realloc(mock_stream, cap);
        if (!mock_stream) {
            fprintf(stderr, "mock: out of memory\n");
            exit(1);
        }
        mock_stream_cap = cap;
    }
    memcpy(mock_stream + mock_stream_len, data, len);
    mock_stream_len += len;
}

static void mock_record(const uint8_t *cdb, uint32_t data_len)
{
    if (mock_cdb_count < MOCK_MAX_CDBS) {
        memcpy(mock_cdbs[mock_cdb_count], cdb, 16);
        mock_data_lens[mock_cdb_count] = data_len;
    }
    mock_cdb_count++;
}

int scsi_exec(const uint8_t *cdb, int cdb_len, void *buf, uint32_t buf_len, int dir_out,
              scsi_result *res, isr_err *err)
{
    scsi_result tmp;

    memset(&tmp, 0, sizeof(tmp));
    if (res)
        *res = tmp;

    /* Standard + VPD INQUIRY */
    if (cdb_len == 6 && cdb[0] == 0x12) {
        if (cdb[1] == 0) {
            uint8_t *b = buf;
            if (!b || buf_len < 36)
                return -1;
            memset(b, 0, 36);
            memcpy(b + 8, "Apple   ", 8);
            memcpy(b + 16, "iPod            ", 16);
            memcpy(b + 32, "2.70", 4);
            if (res)
                res->transferred = 36;
            return 0;
        }
        if (cdb[1] == 1) {
            uint8_t page = cdb[2];
            uint8_t *b = buf;
            if (!b || buf_len < 255)
                return -1;
            memset(b, 0, buf_len);
            if (page == 0xC0) {
                int i;
                b[1] = 0xC0;
                b[3] = (uint8_t)mock_npages;
                for (i = 0; i < mock_npages; i++)
                    b[4 + i] = (uint8_t)(0xC2 + i);
                if (res)
                    res->transferred = (uint32_t)(4 + mock_npages);
                return 0;
            }
            if (page >= 0xC2 && page - 0xC2 < mock_npages) {
                int idx = page - 0xC2;
                b[1] = page;
                b[2] = 0;
                b[3] = (uint8_t)mock_page_len[idx];
                memcpy(b + 4, mock_page_data[idx], mock_page_len[idx]);
                if (res)
                    res->transferred = 4 + mock_page_len[idx];
                return 0;
            }
            isr_err_set(err, "mock: unsupported VPD page 0x%02x", page);
            return -1;
        }
    }

    /* Apple vendor 0xC6 firmware update commands */
    if (cdb_len == 16 && cdb[0] == 0xC6) {
        mock_record(cdb, buf_len);
        switch (cdb[1]) {
        case 0x90:
            mock_cur_type = cdb[2];
            mock_cur_chunk = 0;
            return 0;
        case 0x91: {
            uint32_t blocks = ((uint32_t)cdb[2] << 8) | cdb[3];
            if (dir_out != 1 || buf_len != blocks * 4096) {
                isr_err_set(err, "mock: bad download length %u (blocks=%u, dir=%d)",
                            buf_len, blocks, dir_out);
                return -1;
            }
            mock_cur_chunk++;
            if (mock_fail_chunk > 0 && mock_cur_chunk == mock_fail_chunk &&
                mock_cur_type == mock_fail_type) {
                if (res) {
                    res->status = 2;
                    res->sense_key = mock_fail_key;
                    res->asc = mock_fail_asc;
                    res->ascq = mock_fail_ascq;
                }
                isr_err_set(err, "mock SCSI error: ior=0x0 status=2 sense=%02x/%02x/%02x",
                            mock_fail_key, mock_fail_asc, mock_fail_ascq);
                return -1;
            }
            mock_append(buf, buf_len);
            return 0;
        }
        case 0x92:
            return 0;
        case 0x31:
            return 0;
        default:
            isr_err_set(err, "mock: unsupported 0xC6 subcommand 0x%02x", cdb[1]);
            return -1;
        }
    }

    isr_err_set(err, "mock: unexpected CDB %02x len %d", cdb[0], cdb_len);
    return -1;
}

void scsi_set_timeout(uint32_t seconds)
{
    (void)seconds;
}

/* ================================================================== */
/* tests                                                              */
/* ================================================================== */

static void test_sha256_crc32(void)
{
    char hex[65];
    sha256_ctx ctx;
    uint8_t digest[32];
    static const char *abc = "abc";

    printf("test: sha256/crc32\n");
    sha256_hex((const uint8_t *)"", 0, hex);
    CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);
    sha256_hex((const uint8_t *)abc, 3, hex);
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

    /* streaming in odd pieces must match */
    sha256_init(&ctx);
    sha256_update(&ctx, "a", 1);
    sha256_update(&ctx, "b", 1);
    sha256_update(&ctx, "c", 1);
    sha256_final(&ctx, digest);
    CHECK(digest[0] == 0xba && digest[1] == 0x78 && digest[31] == 0xad);

    CHECK(crc32_calc(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u);
    CHECK(crc32_calc(0, (const uint8_t *)"", 0) == 0u);
}

static void test_plist(void)
{
    const char *xml =
        "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
        "<key>FirmwarePayload</key><dict>"
        "<key>BuildID</key><integer>16875520</integer>"
        "<key>FamilyID</key><integer>133</integer>"
        "<key>UpdaterFamilyID</key><integer>\n 134 </integer>"
        "<key>FirmwareName</key><string>Firmware.MSE</string>"
        "<key>SerialNumber</key><string>C2XY3K9WQ7M2</string>"
        "<key>PowerInformation</key><dict>"
        "<key>WillFlash</key><true/><key>USB</key><false/>"
        "</dict></dict></dict></plist>";
    uint32_t v = 0;
    bool b = false;
    char s[64];

    printf("test: plist\n");
    CHECK(plist_get_u32(xml, "FamilyID", &v) == 1 && v == 133);
    CHECK(plist_get_u32(xml, "UpdaterFamilyID", &v) == 1 && v == 134);
    CHECK(plist_get_u32(xml, "BuildID", &v) == 1 && v == 16875520);
    CHECK(plist_get_u32(xml, "Missing", &v) == 0);
    CHECK(plist_get_string(xml, "FirmwareName", s, sizeof(s)) == 1 &&
          strcmp(s, "Firmware.MSE") == 0);
    CHECK(plist_get_string(xml, "SerialNumber", s, sizeof(s)) == 1 &&
          strcmp(s, "C2XY3K9WQ7M2") == 0);
    CHECK(plist_get_bool(xml, "WillFlash", &b) == 1 && b == true);
    CHECK(plist_get_bool(xml, "USB", &b) == 1 && b == false);
    CHECK(plist_get_bool(xml, "Nope", &b) == 0);
    /* wrong type must be reported as malformed, not as "found" */
    CHECK(plist_get_u32(xml, "SerialNumber", &v) == -1);
    CHECK(plist_get_string(xml, "FamilyID", s, sizeof(s)) == -1);
}

static void test_zip(const char *fixture)
{
    uint8_t *zip = NULL, *out = NULL;
    size_t zip_len = 0, out_len = 0;
    isr_err err;
    char hex[65];
    uint32_t v = 0;
    char name[64];

    printf("test: zip\n");
    memset(&err, 0, sizeof(err));
    if (!fixture) {
        printf("  (skipped: no fixture argument)\n");
        return;
    }
    CHECK(read_file(fixture, &zip, &zip_len, &err) == 0);
    if (!zip)
        return;

    CHECK(zip_extract(zip, zip_len, "hello.txt", &out, &out_len, &err) == 0);
    CHECK(out_len == strlen("hello stored member\n"));
    CHECK(out && memcmp(out, "hello stored member\n", out_len) == 0);
    free(out);
    out = NULL;

    CHECK(zip_extract(zip, zip_len, "Firmware.MSE", &out, &out_len, &err) == 0);
    CHECK(out_len == 4096);
    if (out) {
        sha256_hex(out, out_len, hex);
        CHECK(strcmp(hex, "7486da8f1e13943fae21a0b043f1e99640d7d8ebafb25266478b5cddae1272b5") == 0);
    }
    free(out);
    out = NULL;

    CHECK(zip_extract(zip, zip_len, "manifest.plist", &out, &out_len, &err) == 0);
    if (out) {
        CHECK(plist_get_u32((const char *)out, "FamilyID", &v) == 1 && v == 133);
        CHECK(plist_get_u32((const char *)out, "UpdaterFamilyID", &v) == 1 && v == 134);
        CHECK(plist_get_string((const char *)out, "BootloaderName", name, sizeof(name)) == 1 &&
              strcmp(name, "Bootloader.rb3") == 0);
    }
    free(out);
    out = NULL;

    CHECK(zip_extract(zip, zip_len, "does-not-exist", &out, &out_len, &err) == -1);
    CHECK(strstr(err.msg, "not found") != NULL);
    free(zip);
}

static void test_catalog(void)
{
    const fw_entry *fw;

    printf("test: firmware catalog\n");
    CHECK(fw_catalog_count() == 3);
    fw = fw_lookup(134);
    CHECK(fw && fw->ipsw_size == 1811475 && fw->bootloader_size == 133459 &&
          fw->firmware_size == 2916352 && fw->tested);
    fw = fw_lookup(135);
    CHECK(fw && fw->ipsw_size == 1813224 && fw->bootloader_size == 134003 && !fw->tested);
    fw = fw_lookup(136);
    CHECK(fw && fw->ipsw_size == 1813485 && fw->bootloader_size == 134099 && !fw->tested);
    CHECK(fw_lookup(133) == NULL);
    CHECK(fw_lookup(999) == NULL);
}

static void test_probe(void)
{
    char xml[4096];
    char pad[700];
    isr_sysinfo si;
    isr_err err;

    printf("test: VPD SysInfoExtended probe\n");
    memset(pad, 'x', sizeof(pad) - 1);
    pad[sizeof(pad) - 1] = '\0';
    snprintf(xml, sizeof(xml),
             "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
             "<!DOCTYPE plist PUBLIC \"-//Apple Computer//DTD PLIST 1.0//EN\" "
             "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">"
             "<plist version=\"1.0\"><dict>"
             "<key>FamilyID</key><integer>133</integer>"
             "<key>UpdaterFamilyID</key><integer>134</integer>"
             "<key>SerialNumber</key><string>C2XY3K9WQ7M2</string>"
             "<key>BuildID</key><string>1.0.1</string>"
             "<key>FWPartSize</key><integer>4096</integer>"
             "<key>Padding</key><string>%s</string>"
             "<key>PowerInformation</key><dict><key>WillFlash</key><true/>"
             "<key>USB</key><true/></dict>"
             "</dict></plist>", pad);

    mock_set_sysinfo_xml(xml);
    CHECK(mock_npages >= 4); /* make sure parsing spans several VPD pages */
    mock_reset();
    memset(&err, 0, sizeof(err));
    memset(&si, 0, sizeof(si));
    CHECK(s5l_probe(&si, &err) == 0);
    CHECK(strcmp(si.vendor, "Apple") == 0);
    CHECK(strcmp(si.product, "iPod") == 0);
    CHECK(strcmp(si.revision, "2.70") == 0);
    CHECK(si.has_family_id && si.family_id == 133);
    CHECK(si.has_updater_family_id && si.updater_family_id == 134);
    CHECK(strcmp(si.serial, "C2XY3K9WQ7M2") == 0);
    CHECK(strcmp(si.build_id, "1.0.1") == 0);
    CHECK(si.has_fw_part_size && si.fw_part_size == 4096);
    CHECK(si.has_will_flash && si.will_flash);
    CHECK(si.has_usb_power && si.usb_power);
    CHECK(si.xml_len == strlen(xml));
    CHECK(strcmp(si.xml, xml) == 0);
}

static void fill_pattern(uint8_t *buf, size_t len, unsigned seed)
{
    size_t i;
    for (i = 0; i < len; i++)
        buf[i] = (uint8_t)((i * 31u + 7u + seed * 17u) & 0xff);
}

static void test_bootloader_sequence(void)
{
    const size_t bl_len = 133459;
    const uint32_t padded = 135168; /* 33 * 4096 */
    uint8_t *bl = xmalloc(bl_len);
    isr_err err;
    uint8_t exp_open[16] = {0xc6, 0x90, 0x01, 0x00, 0x02, 0x10, 0x00};
    uint8_t exp_dl[16] = {0xc6, 0x91, 0x00, 0x01};
    uint8_t exp_close[16] = {0xc6, 0x92};
    uint32_t i;

    printf("test: Bootloader CDB sequence (type 1, 4096-byte chunks)\n");
    fill_pattern(bl, bl_len, 1);
    mock_reset();
    memset(&err, 0, sizeof(err));

    CHECK(s5l_stream_write(S5L_TYPE_BOOTLOADER, bl, bl_len, 4096, "Bootloader", NULL,
                           NULL, &err) == 0);
    CHECK(mock_cdb_count == 1 + 33 + 1);
    if (mock_cdb_count >= 35) {
        CHECK(memcmp(mock_cdbs[0], exp_open, 16) == 0);
        for (i = 1; i <= 33; i++) {
            CHECK(memcmp(mock_cdbs[i], exp_dl, 16) == 0);
            CHECK(mock_data_lens[i] == 4096);
        }
        CHECK(memcmp(mock_cdbs[34], exp_close, 16) == 0);
    }
    CHECK(mock_stream_len == padded);
    if (mock_stream && mock_stream_len == padded) {
        CHECK(memcmp(mock_stream, bl, bl_len) == 0);
        /* padding must be zero */
        size_t j;
        int zeros_ok = 1;
        for (j = bl_len; j < padded; j++) {
            if (mock_stream[j] != 0)
                zeros_ok = 0;
        }
        CHECK(zeros_ok);
    }
    free(bl);
}

static void test_firmware_sequence(void)
{
    const size_t fw_len = 2916352;
    const uint32_t padded = 2916352; /* 178 * 16384 */
    uint8_t *fw = xmalloc(fw_len);
    isr_err err;
    uint8_t exp_open[16] = {0xc6, 0x90, 0x00, 0x00, 0x2c, 0x80, 0x00};
    uint8_t exp_dl[16] = {0xc6, 0x91, 0x00, 0x04};
    uint8_t exp_close[16] = {0xc6, 0x92};
    uint32_t i;

    printf("test: Firmware CDB sequence (type 0, 16384-byte chunks)\n");
    fill_pattern(fw, fw_len, 2);
    mock_reset();
    memset(&err, 0, sizeof(err));

    CHECK(s5l_stream_write(S5L_TYPE_FIRMWARE, fw, fw_len, 16384, "Firmware", NULL,
                           NULL, &err) == 0);
    CHECK(mock_cdb_count == 1 + 178 + 1);
    if (mock_cdb_count >= 180) {
        CHECK(memcmp(mock_cdbs[0], exp_open, 16) == 0);
        for (i = 1; i <= 178; i++) {
            CHECK(memcmp(mock_cdbs[i], exp_dl, 16) == 0);
            CHECK(mock_data_lens[i] == 16384);
        }
        CHECK(memcmp(mock_cdbs[179], exp_close, 16) == 0);
    }
    CHECK(mock_stream_len == padded);
    if (mock_stream && mock_stream_len == padded)
        CHECK(memcmp(mock_stream, fw, fw_len) == 0);
    free(fw);
}

static void test_reset_and_validation(void)
{
    uint8_t data[8192];
    isr_err err;
    uint8_t exp_reset[16] = {0xc6, 0x31};

    printf("test: reset command and argument validation\n");
    mock_reset();
    memset(&err, 0, sizeof(err));
    CHECK(s5l_reset_device(&err) == 0);
    CHECK(mock_cdb_count == 1 && memcmp(mock_cdbs[0], exp_reset, 16) == 0);

    fill_pattern(data, sizeof(data), 3);
    mock_reset();
    CHECK(s5l_stream_write(S5L_TYPE_FIRMWARE, data, sizeof(data), 3000, "Firmware",
                           NULL, NULL, &err) == -1);
    CHECK(strstr(err.msg, "invalid chunk size") != NULL);
    CHECK(s5l_stream_write(S5L_TYPE_FIRMWARE, data, 0, 4096, "Firmware", NULL, NULL,
                           &err) == -1);
    CHECK(s5l_stream_write(2, data, sizeof(data), 4096, "Bogus", NULL, NULL, &err) == -1);
    CHECK(mock_cdb_count == 0);
}

static void test_failure_at_c000(void)
{
    uint8_t *data = xcalloc(1, 65536);
    isr_err err;

    printf("test: type 0 failure at 0xC000 with 4096-byte chunks\n");
    mock_reset();
    mock_fail_at(S5L_TYPE_FIRMWARE, 13, 0x03, 0x80, 0x00);
    memset(&err, 0, sizeof(err));
    CHECK(s5l_stream_write(S5L_TYPE_FIRMWARE, data, 65536, 4096, "Firmware", NULL, NULL,
                           &err) == -1);
    CHECK(strstr(err.msg, "Firmware: write failed at chunk 13/16") != NULL);
    CHECK(strstr(err.msg, "offset 0xc000") != NULL);
    CHECK(strstr(err.msg, "sense=03/80/00") != NULL);
    /* open + 12 good chunks + the failing chunk; no close after a failure */
    CHECK(mock_cdb_count == 14);
    CHECK(mock_stream_len == 12 * 4096);
    free(data);
}

static void test_real_ipsw(const char *ipsw_path)
{
    const fw_entry *fw;
    fw_payload payload;
    isr_err err;

    printf("test: real IPSW extraction + verification\n");
    if (!ipsw_path) {
        printf("  (skipped: no IPSW path argument)\n");
        return;
    }
    fw = fw_lookup(134);
    CHECK(fw != NULL);
    memset(&err, 0, sizeof(err));
    memset(&payload, 0, sizeof(payload));
    if (fw_prepare(fw, ipsw_path, NULL, &payload, &err) != 0) {
        fprintf(stderr, "  fw_prepare failed: %s\n", err.msg);
        CHECK(0);
        return;
    }
    CHECK(payload.bootloader_len == 133459);
    CHECK(payload.firmware_len == 2916352);
    CHECK(payload.family == 134 && payload.family_id == 133);
    CHECK(payload.build_id == 16875520);
    fw_payload_free(&payload);
}

int main(int argc, char **argv)
{
    const char *fixture = argc > 1 ? argv[1] : NULL;
    const char *ipsw = argc > 2 ? argv[2] : NULL;

    test_sha256_crc32();
    test_plist();
    test_zip(fixture);
    test_catalog();
    test_probe();
    test_bootloader_sequence();
    test_firmware_sequence();
    test_reset_and_validation();
    test_failure_at_c000();
    test_real_ipsw(ipsw);

    printf("\n%d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
