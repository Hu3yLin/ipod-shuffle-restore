/*
 * Official firmware catalog for the iPod shuffle 4 (S5L8443) and IPSW
 * download / extraction / verification.
 *
 * Apple's firmware packages are NOT redistributed by this project. They are
 * fetched from Apple's public CDN URLs and checked against digests pinned in
 * this file (the IPSW itself, plus the Bootloader/Firmware inside it).
 *
 * SPDX-License-Identifier: MIT
 */
#include "isr.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

static const fw_entry catalog[] = {
    {
        134,
        "1.0.1",
        "iPod_134.1.0.1.ipsw",
        "https://appldnld.apple.com/iPod/SBML/osx/bundles/061-9471.20101102.NbU7y/iPod_134.1.0.1.ipsw",
        1811475,
        "99e7cb085185f947d8120a5c281cee601383b7a44dd30b22dd7890a5a360da9e",
        133459,
        "e0c56eed041663a8bd96eae2d2dad2fb5af3ab28f2d096646b62999182e3a133",
        2916352,
        "a382e9a0add840cc129bb7bf966d7d924ddc33b11f81cb4e28a138ea5861996e",
        true,
    },
    {
        135,
        "1.0.2",
        "iPod_135.1.0.2.ipsw",
        "https://appldnld.apple.com/iPod/SBML/osx/bundles/041-6857.20121203.D0c4r/iPod_135.1.0.2.ipsw",
        1813224,
        "efe260482e82d40e3c53157fa14b985e94db880f0572f8ef04404be6b3b5cf30",
        134003,
        "be2fcb360d22adbcfb72cf80b3afce19f48b3b976f9fc61cb6df105f3ab9e952",
        2916352,
        "313ee3b5a47f5e763b9ddddbd48f64768c610db6ac6f975ea36e74c22890ae81",
        false,
    },
    {
        136,
        "1.0.3",
        "iPod_136.1.0.3.ipsw",
        "https://appldnld.apple.com/ipod/sbml/osx/bundles/031-17484-20150205-77E7B2BE-AC97-11E4-9C3C-8BC5C351B811/iPod_136.1.0.3.ipsw",
        1813485,
        "8d36f4ad0dd825b218268bce5648d24b8fc1a8ac6457a838b7a326c8d2824b53",
        134099,
        "fc8020a4bea4c90888de6d2294db8197656dab53475046569c667332895d358e",
        2916352,
        "9aab06ba57daf5418fd48c3f4058ab117a41e0328a3487ac29cfa1ad6298956f",
        false,
    },
};

#define CATALOG_COUNT (sizeof(catalog) / sizeof(catalog[0]))

size_t fw_catalog_count(void)
{
    return CATALOG_COUNT;
}

const fw_entry *fw_catalog_at(size_t index)
{
    if (index >= CATALOG_COUNT)
        return NULL;
    return &catalog[index];
}

const fw_entry *fw_lookup(int family)
{
    size_t i;
    for (i = 0; i < CATALOG_COUNT; i++) {
        if (catalog[i].family == family)
            return &catalog[i];
    }
    return NULL;
}

void fw_payload_free(fw_payload *p)
{
    if (!p)
        return;
    free(p->bootloader);
    free(p->firmware);
    memset(p, 0, sizeof(*p));
}

static int download_file(const char *url, const char *dest, isr_err *err)
{
    char tmp[PATH_MAX];
    char *argv[12];
    int n = 0;

    if (snprintf(tmp, sizeof(tmp), "%s.part", dest) >= (int)sizeof(tmp)) {
        isr_err_set(err, "cache path is too long: %s", dest);
        return -1;
    }
    isr_unlink(tmp);

    printf("Downloading %s\n", url);
    fflush(stdout);

    argv[n++] = "curl";
    argv[n++] = "-f";
    argv[n++] = "-L";
    argv[n++] = "-sS";
    argv[n++] = "--retry";
    argv[n++] = "3";
    argv[n++] = "--connect-timeout";
    argv[n++] = "15";
    argv[n++] = "-o";
    argv[n++] = tmp;
    argv[n++] = (char *)url;
    argv[n] = NULL;

    if (run_program(argv, err) != 0) {
        isr_err_wrap(err, "download failed (curl)");
        isr_unlink(tmp);
        return -1;
    }
#ifdef _WIN32
    /* rename() on Windows refuses to overwrite an existing file. */
    remove(dest);
#endif
    if (rename(tmp, dest) != 0) {
        isr_err_set(err, "cannot move downloaded file to %s: %s", dest, strerror(errno));
        isr_unlink(tmp);
        return -1;
    }
    return 0;
}

static int check_member(const fw_entry *fw, const char *label, const uint8_t *data,
                        size_t len, uint32_t expected_size, const char *expected_sha256,
                        isr_err *err)
{
    char hex[65];

    if (len != (size_t)expected_size) {
        isr_err_set(err, "%s size mismatch: got %zu bytes, expected %u", label, len,
                    expected_size);
        return -1;
    }
    sha256_hex(data, len, hex);
    if (strcmp(hex, expected_sha256) != 0) {
        isr_err_set(err,
                    "%s SHA-256 mismatch: got %s, expected %s "
                    "(the IPSW is not an unmodified Apple package for family %d)",
                    label, hex, expected_sha256, fw->family);
        return -1;
    }
    return 0;
}

int fw_prepare(const fw_entry *fw, const char *ipsw_override, const char *cache_dir,
               fw_payload *out, isr_err *err)
{
    char path[PATH_MAX];
    char hex[65];
    uint8_t *zip = NULL, *manifest = NULL, *bootloader = NULL, *firmware = NULL;
    size_t zip_len = 0, manifest_len = 0, bootloader_len = 0, firmware_len = 0;
    char bootloader_name[64] = "Bootloader.rb3";
    char firmware_name[64] = "Firmware.MSE";
    uint32_t family_id = 0, updater_id = 0, build_id = 0;
    int r;

    memset(out, 0, sizeof(*out));
    out->family = (uint32_t)fw->family;

    /* 1. Locate or download the IPSW */
    if (ipsw_override && *ipsw_override) {
        if (snprintf(path, sizeof(path), "%s", ipsw_override) >= (int)sizeof(path)) {
            isr_err_set(err, "IPSW path is too long");
            return -1;
        }
        if (isr_access(path, R_OK) != 0) {
            isr_err_set(err, "cannot read IPSW %s: %s", path, strerror(errno));
            return -1;
        }
        printf("Using IPSW: %s\n", path);
    } else {
        const char *cache = (cache_dir && *cache_dir) ? cache_dir : default_cache_dir();
        if (mkdir_p(cache) != 0) {
            isr_err_set(err, "cannot create cache directory %s: %s", cache, strerror(errno));
            return -1;
        }
        if (snprintf(path, sizeof(path), "%s/%s", cache, fw->filename) >= (int)sizeof(path)) {
            isr_err_set(err, "cache path is too long");
            return -1;
        }
        if (isr_access(path, R_OK) != 0) {
            if (download_file(fw->url, path, err) != 0)
                return -1;
        }
        printf("Using IPSW: %s\n", path);
    }
    snprintf(out->ipsw_path, sizeof(out->ipsw_path), "%s", path);

    /* 2. Verify the IPSW file itself */
    if (read_file(path, &zip, &zip_len, err) != 0)
        return -1;
    if (zip_len != fw->ipsw_size) {
        isr_err_set(err,
                    "%s has size %zu, expected %u bytes for %s "
                    "(delete it from the cache and retry if it was downloaded)",
                    path, zip_len, fw->ipsw_size, fw->filename);
        goto fail;
    }
    sha256_hex(zip, zip_len, hex);
    if (strcmp(hex, fw->ipsw_sha256) != 0) {
        isr_err_set(err,
                    "%s has SHA-256 %s, expected %s "
                    "(delete it from the cache and retry if it was downloaded; "
                    "this tool needs the original, unmodified Apple IPSW)",
                    path, hex, fw->ipsw_sha256);
        goto fail;
    }
    printf("Verified IPSW SHA-256: %s\n", hex);

    /* 3. Read manifest.plist and validate family identifiers */
    if (zip_extract(zip, zip_len, "manifest.plist", &manifest, &manifest_len, err) != 0)
        goto fail;
    r = plist_get_u32((const char *)manifest, "FamilyID", &family_id);
    if (r != 1) {
        isr_err_set(err, "manifest.plist: missing or invalid FamilyID");
        goto fail;
    }
    r = plist_get_u32((const char *)manifest, "UpdaterFamilyID", &updater_id);
    if (r != 1) {
        isr_err_set(err, "manifest.plist: missing or invalid UpdaterFamilyID");
        goto fail;
    }
    if (family_id != S5L_FAMILY_SHUFFLE4 || updater_id != (uint32_t)fw->family) {
        isr_err_set(err,
                    "manifest.plist does not match this catalog entry "
                    "(FamilyID %u, UpdaterFamilyID %u; expected %u / %d)",
                    family_id, updater_id, S5L_FAMILY_SHUFFLE4, fw->family);
        goto fail;
    }
    (void)plist_get_u32((const char *)manifest, "BuildID", &build_id);
    if (plist_get_string((const char *)manifest, "BootloaderName", bootloader_name,
                         sizeof(bootloader_name)) < 0 ||
        plist_get_string((const char *)manifest, "FirmwareName", firmware_name,
                         sizeof(firmware_name)) < 0) {
        isr_err_set(err, "manifest.plist has invalid firmware member names");
        goto fail;
    }
    if (bootloader_name[0] == '\0')
        snprintf(bootloader_name, sizeof(bootloader_name), "Bootloader.rb3");
    if (firmware_name[0] == '\0')
        snprintf(firmware_name, sizeof(firmware_name), "Firmware.MSE");

    /* 4. Extract and verify both firmware members */
    if (zip_extract(zip, zip_len, bootloader_name, &bootloader, &bootloader_len, err) != 0)
        goto fail;
    if (check_member(fw, "Bootloader", bootloader, bootloader_len, fw->bootloader_size,
                     fw->bootloader_sha256, err) != 0)
        goto fail;
    if (zip_extract(zip, zip_len, firmware_name, &firmware, &firmware_len, err) != 0)
        goto fail;
    if (check_member(fw, "Firmware", firmware, firmware_len, fw->firmware_size,
                     fw->firmware_sha256, err) != 0)
        goto fail;

    printf("Extracted %s (%zu bytes) and %s (%zu bytes), both verified\n",
           bootloader_name, bootloader_len, firmware_name, firmware_len);

    out->bootloader = bootloader;
    out->bootloader_len = bootloader_len;
    out->firmware = firmware;
    out->firmware_len = firmware_len;
    out->family_id = family_id;
    out->build_id = build_id;

    free(zip);
    free(manifest);
    return 0;

fail:
    free(zip);
    free(manifest);
    free(bootloader);
    free(firmware);
    memset(out, 0, sizeof(*out));
    return -1;
}
