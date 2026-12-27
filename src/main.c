/*
 * ipod-shuffle-restore - command line front-end.
 * SPDX-License-Identifier: MIT
 */
#include "isr.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
static int isr_isatty(FILE *f)
{
    return f && _isatty(_fileno(f)) != 0;
}
#else
#include <unistd.h>
static int isr_isatty(FILE *f)
{
    return f && isatty(fileno(f)) != 0;
}
#endif

/* ------------------------------------------------------------------ */
/* globals / options                                                  */
/* ------------------------------------------------------------------ */

static bool g_events = false;
static const char *g_current_step = NULL;

typedef struct {
    int device_index;
    uint32_t timeout_sec;
    bool json;
    bool quick;
    bool assume_yes;
    bool dry_run;
    const char *ipsw;
    const char *cache_dir;
    uint32_t chunk0;
    uint32_t chunk1;
} options;

/* ------------------------------------------------------------------ */
/* small helpers                                                      */
/* ------------------------------------------------------------------ */

static void json_string(FILE *f, const char *s)
{
    const unsigned char *p = (const unsigned char *)(s ? s : "");

    fputc('"', f);
    for (; *p; p++) {
        switch (*p) {
        case '"':
            fputs("\\\"", f);
            break;
        case '\\':
            fputs("\\\\", f);
            break;
        case '\n':
            fputs("\\n", f);
            break;
        case '\r':
            fputs("\\r", f);
            break;
        case '\t':
            fputs("\\t", f);
            break;
        default:
            if (*p < 0x20)
                fprintf(f, "\\u%04x", *p);
            else
                fputc(*p, f);
            break;
        }
    }
    fputc('"', f);
}

/* Returns 1 if argv[*i] is `name` (optionally `name=value`), 0 if not,
 * -1 if the value is missing. */
static int take_value(int argc, char **argv, int *i, const char *name, const char **out)
{
    const char *a = argv[*i];
    size_t n = strlen(name);

    if (strncmp(a, name, n) != 0)
        return 0;
    if (a[n] == '=') {
        *out = a + n + 1;
        return 1;
    }
    if (a[n] != '\0')
        return 0;
    if (*i + 1 >= argc)
        return -1;
    *out = argv[++(*i)];
    return 1;
}

static int parse_u32(const char *s, uint32_t *out, uint32_t minv, uint32_t maxv)
{
    char *ep = NULL;
    unsigned long v;

    if (!s || !*s)
        return -1;
    errno = 0;
    v = strtoul(s, &ep, 0);
    if (errno != 0 || ep == s || *ep != '\0' || v < minv || v > maxv)
        return -1;
    *out = (uint32_t)v;
    return 0;
}

static void emit_step(const char *id, const char *state)
{
    if (!g_events)
        return;
    printf("ISR_EVENT {\"type\":\"step\",\"id\":\"%s\",\"state\":\"%s\"}\n", id, state);
    fflush(stdout);
}

static void emit_result(bool ok, const char *step, const char *message)
{
    if (!g_events)
        return;
    printf("ISR_EVENT {\"type\":\"result\",\"ok\":%s", ok ? "true" : "false");
    if (step) {
        printf(",\"step\":");
        json_string(stdout, step);
    }
    if (!ok && message) {
        printf(",\"message\":");
        json_string(stdout, message);
    }
    printf("}\n");
    fflush(stdout);
}

static void emit_device_event(const isr_sysinfo *si, const fw_entry *fw)
{
    if (!g_events)
        return;
    printf("ISR_EVENT {\"type\":\"device\",\"vendor\":");
    json_string(stdout, si->vendor);
    printf(",\"product\":");
    json_string(stdout, si->product);
    printf(",\"family_id\":%u,\"updater_family_id\":%u,\"serial\":",
           si->family_id, si->updater_family_id);
    json_string(stdout, si->serial);
    printf(",\"build_id\":");
    json_string(stdout, si->build_id);
    printf(",\"tested\":%s,\"firmware_version\":", fw->tested ? "true" : "false");
    json_string(stdout, fw->version);
    printf(",\"firmware_file\":");
    json_string(stdout, fw->filename);
    printf("}\n");
    fflush(stdout);
}

/* ------------------------------------------------------------------ */
/* device detection helpers                                           */
/* ------------------------------------------------------------------ */

typedef struct {
    int scsi_count;
    int usb1303;
    bool dfu_present;
    char dfu_desc[128];
} presence;

static void detect_presence(presence *p)
{
    memset(p, 0, sizeof(*p));
    p->scsi_count = scsi_device_count();
    p->usb1303 = scsi_usb_find(0x05ac, 0x1303, NULL, 0);
    p->dfu_present = scsi_usb_find(0x05ac, 0x1233, p->dfu_desc, sizeof(p->dfu_desc)) > 0;
}

typedef struct {
    bool supported;
    bool tested;
    bool flashable;
    const fw_entry *fw;
} support_info;

static support_info support_of(const isr_sysinfo *si)
{
    support_info s;

    memset(&s, 0, sizeof(s));
    if (!si->has_family_id || si->family_id != S5L_FAMILY_SHUFFLE4)
        return s;
    s.fw = fw_lookup((int)si->updater_family_id);
    if (!s.fw)
        return s;
    s.supported = true;
    s.tested = s.fw->tested;
    s.flashable = !(si->has_will_flash && !si->will_flash);
    return s;
}

static const char *device_state(const support_info *sup)
{
    if (!sup->supported)
        return "unsupported";
    if (!sup->flashable)
        return "not_flashable";
    return "ready";
}

static void print_no_device_help(const presence *p)
{
    printf("No iPod flash interface was found.\n\n");
    printf("USB status:\n");
    printf("  Apple iPod, mass storage / WTF (05ac:1303) : %s\n",
           p->usb1303 > 0 ? "present" : "not present");
    printf("  Apple USB DFU (05ac:1233)                  : %s\n",
           p->dfu_present ? "present" : "not present");
    if (p->dfu_present)
        printf("    (%s)\n", p->dfu_desc[0] ? p->dfu_desc : "DFU device");

    printf("\nChecklist:\n");
    if (isr_needs_elevation() && (p->usb1303 > 0 || p->dfu_present)) {
        printf("  * This process is not elevated. On Windows the SCSI flash interface\n"
               "    can only be opened as Administrator: open an administrator\n"
               "    terminal (or right-click the GUI and choose 'Run as\n"
               "    administrator') and run the tool again.\n");
    }
    if (p->dfu_present) {
#ifdef _WIN32
        printf("  * The iPod is in DFU mode. This flasher needs WTF/SCSI mode (PID 1303).\n"
               "    On Windows: install the Apple Devices app from the Microsoft Store,\n"
               "    plug in the iPod, accept the iPod Support component install, and run\n"
               "    a restore until it fails with error " ISR_RESTORE_ERROR ". (Older iTunes\n"
               "    works too: restore the iPod with the matching IPSW until the error\n"
               "    appears.) Then run this tool again without unplugging the iPod.\n");
#else
        printf("  * The iPod is in DFU mode. This flasher needs WTF/SCSI mode (PID 1303).\n"
               "    Let Finder/iTunes start a restore with the matching IPSW (on Finder:\n"
               "    Option-click Restore) and wait until it fails with error "
               ISR_RESTORE_ERROR ".\n"
               "    Then run this tool again without unplugging the iPod.\n");
#endif
    } else if (p->usb1303 > 0) {
        printf("  * An iPod USB device is present but its SCSI flash interface is not.\n"
               "    If the iPod cannot boot, unplug it, wait 5 seconds and plug it back\n"
               "    in firmly, or try another USB port.\n");
    } else {
#ifdef _WIN32
        printf("  * Connect the iPod shuffle 4 with a data-capable cable (the stock\n"
               "    3.5 mm -> USB cable) to a USB port. If detection fails, try another\n"
               "    USB port or cable. Charge the iPod for 20 minutes if it is empty.\n");
#else
        printf("  * Connect the iPod shuffle 4 with a data-capable cable (the stock\n"
               "    3.5 mm -> USB cable) to a Mac USB port. If detection fails, try another\n"
               "    USB port or cable. Charge the iPod for 20 minutes if it is empty.\n");
#endif
        printf("  * This tool only supports the iPod shuffle 4 (A1373).\n");
    }
}

/* ------------------------------------------------------------------ */
/* info                                                               */
/* ------------------------------------------------------------------ */

static void print_info_human(const isr_sysinfo *si, const support_info *sup, int index)
{
    const char *state = device_state(sup);

    printf("Device [%d]: %s %s (rev %s)\n", index,
           si->vendor[0] ? si->vendor : "?",
           si->product[0] ? si->product : "?",
           si->revision[0] ? si->revision : "?");
    printf("  FamilyID        : %u%s\n", si->family_id,
           si->has_family_id ? " (iPod shuffle 4)" : " (missing)");
    printf("  UpdaterFamilyID : %u", si->updater_family_id);
    if (sup->supported)
        printf(" -> firmware %s (%s)%s", sup->fw->version, sup->fw->filename,
               sup->tested ? " [tested]" : " [untested on hardware]");
    printf("\n");
    if (si->serial[0])
        printf("  Serial number   : %s\n", si->serial);
    if (si->build_id[0])
        printf("  BuildID         : %s\n", si->build_id);
    if (si->has_fw_part_size)
        printf("  FWPartSize      : %u\n", si->fw_part_size);
    printf("  Power           : WillFlash=%s, USB=%s\n",
           si->has_will_flash ? (si->will_flash ? "true" : "false") : "unknown",
           si->has_usb_power ? (si->usb_power ? "true" : "false") : "unknown");
    printf("  Status          : ");
    if (strcmp(state, "ready") == 0) {
        printf("ready to restore\n");
    } else if (strcmp(state, "not_flashable") == 0) {
        printf("NOT READY - device reports WillFlash=false (check cable/USB power)\n");
    } else if (!si->has_family_id || si->family_id != S5L_FAMILY_SHUFFLE4) {
        printf("UNSUPPORTED - not an iPod shuffle 4 (FamilyID must be %u)\n",
               S5L_FAMILY_SHUFFLE4);
    } else {
        printf("UNSUPPORTED - UpdaterFamilyID %u is not supported "
               "(supported: 134, 135, 136)\n", si->updater_family_id);
    }
    if (sup->supported && !sup->tested)
        printf("  Note            : Family %u is supported by detection but has not been\n"
               "                    validated on real hardware. Family 134 is the tested one.\n",
               si->updater_family_id);
}

static void print_info_json(const isr_sysinfo *si, const support_info *sup, int index,
                            const presence *p, const char *state, const char *message)
{
    printf("{");
    printf("\"state\":"); json_string(stdout, state);
    printf(",\"message\":"); json_string(stdout, message);
    printf(",\"scsi_count\":%d,\"usb1303\":%d,\"dfu_present\":%s",
           p->scsi_count, p->usb1303, p->dfu_present ? "true" : "false");
    if (si) {
        printf(",\"device\":{");
        printf("\"index\":%d", index);
        printf(",\"vendor\":"); json_string(stdout, si->vendor);
        printf(",\"product\":"); json_string(stdout, si->product);
        printf(",\"revision\":"); json_string(stdout, si->revision);
        printf(",\"family_id\":%u", si->family_id);
        printf(",\"updater_family_id\":%u", si->updater_family_id);
        printf(",\"serial\":"); json_string(stdout, si->serial);
        printf(",\"build_id\":"); json_string(stdout, si->build_id);
        if (si->has_fw_part_size)
            printf(",\"fw_part_size\":%u", si->fw_part_size);
        if (si->has_will_flash)
            printf(",\"will_flash\":%s", si->will_flash ? "true" : "false");
        if (si->has_usb_power)
            printf(",\"usb_power\":%s", si->usb_power ? "true" : "false");
        printf(",\"supported\":%s", sup->supported ? "true" : "false");
        printf(",\"tested\":%s", sup->tested ? "true" : "false");
        if (sup->supported) {
            printf(",\"firmware_version\":");
            json_string(stdout, sup->fw->version);
            printf(",\"firmware_file\":");
            json_string(stdout, sup->fw->filename);
        }
        printf("}");
    }
    printf("}\n");
}

static int cmd_info(options *o)
{
    presence p;
    isr_err err;
    isr_sysinfo si;
    support_info sup;
    char message[512];

    detect_presence(&p);

    if (o->quick) {
        const char *state;
        if (p.scsi_count > 0)
            state = "present";
        else if (p.dfu_present)
            state = "dfu";
        else if (p.usb1303 > 0)
            state = "usb_only";
        else
            state = "no_device";
        if (o->json) {
            printf("{\"state\":\"%s\",\"scsi_count\":%d,\"usb1303\":%d,\"dfu_present\":%s}\n",
                   state, p.scsi_count, p.usb1303, p.dfu_present ? "true" : "false");
        } else {
            printf("SCSI flash interface : %d\n", p.scsi_count);
            printf("iPod USB (05ac:1303) : %d\n", p.usb1303);
            printf("DFU (05ac:1233)      : %s\n", p.dfu_present ? "yes" : "no");
        }
        return 0;
    }

    if (p.scsi_count == 0) {
        const char *state = p.dfu_present ? "dfu" : (p.usb1303 > 0 ? "usb_only" : "no_device");
        if (o->json) {
            snprintf(message, sizeof(message), "%s",
                     p.dfu_present
                         ? "Device is in DFU mode (05ac:1233). Run an Apple restore on this "
                           "iPod until error " ISR_RESTORE_ERROR " appears, then retry without "
                           "unplugging."
                         : (p.usb1303 > 0
                                ? (isr_needs_elevation()
                                       ? "iPod USB device present, but no SCSI flash interface was found: run this tool as Administrator."
                                       : "iPod USB device present, but no SCSI flash interface was found.")
                                : "No supported iPod was found."));
            print_info_json(NULL, &(support_info){0}, o->device_index, &p, state, message);
            return 0;
        }
        print_no_device_help(&p);
        return 3;
    }

    memset(&err, 0, sizeof(err));
    if (scsi_open(o->device_index, &err) != 0) {
        if (o->json) {
            print_info_json(NULL, &(support_info){0}, o->device_index, &p, "error", err.msg);
            return 0;
        }
        fprintf(stderr, "ERROR: %s\n", err.msg);
        return 1;
    }
    scsi_set_timeout(o->timeout_sec);
    if (s5l_probe(&si, &err) != 0) {
        scsi_close();
        if (o->json) {
            print_info_json(NULL, &(support_info){0}, o->device_index, &p, "error", err.msg);
            return 0;
        }
        fprintf(stderr, "ERROR: %s\n", err.msg);
        return 1;
    }
    scsi_close();

    sup = support_of(&si);
    if (o->json) {
        const char *state = device_state(&sup);
        if (strcmp(state, "ready") == 0)
            snprintf(message, sizeof(message), "Ready to restore with %s.", sup.fw->filename);
        else if (strcmp(state, "not_flashable") == 0)
            snprintf(message, sizeof(message),
                     "Device reports WillFlash=false. Check the USB cable/port and power.");
        else if (!si.has_family_id || si.family_id != S5L_FAMILY_SHUFFLE4)
            snprintf(message, sizeof(message),
                     "Unsupported device: FamilyID %u (expected %u for iPod shuffle 4).",
                     si.family_id, S5L_FAMILY_SHUFFLE4);
        else
            snprintf(message, sizeof(message),
                     "Unsupported UpdaterFamilyID %u (supported: 134, 135, 136).",
                     si.updater_family_id);
        print_info_json(&si, &sup, o->device_index, &p, state, message);
        return 0;
    }

    print_info_human(&si, &sup, o->device_index);
    return 0;
}

/* ------------------------------------------------------------------ */
/* restore                                                            */
/* ------------------------------------------------------------------ */

static void cli_progress(void *ctx, int type, uint32_t done, uint32_t total,
                         uint64_t bytes_done, uint64_t bytes_total)
{
    const char *step = (type == S5L_TYPE_BOOTLOADER) ? "bootloader" : "firmware";
    (void)ctx;

    if (g_events) {
        printf("ISR_EVENT {\"type\":\"progress\",\"step\":\"%s\",\"done\":%u,\"total\":%u,"
               "\"bytes_done\":%llu,\"bytes_total\":%llu}\n",
               step, done, total, (unsigned long long)bytes_done,
               (unsigned long long)bytes_total);
        fflush(stdout);
        return;
    }
    if (!isr_isatty(stdout))
        return;
    printf("\r  %-10s %3u/%3u chunks  %5.1f%%", step, done, total,
           total ? 100.0 * (double)done / (double)total : 0.0);
    if (done == total)
        printf("\n");
    fflush(stdout);
}


static void emit_plan_event(const fw_entry *fw, uint32_t bl_bytes, uint32_t bl_chunks,
                            uint32_t chunk1, uint32_t fw_bytes, uint32_t fw_chunks,
                            uint32_t chunk0)
{
    if (!g_events)
        return;
    printf("ISR_EVENT {\"type\":\"plan\",\"firmware_file\":");
    json_string(stdout, fw->filename);
    printf(",\"firmware_version\":");
    json_string(stdout, fw->version);
    printf(",\"bootloader_bytes\":%u,\"bootloader_chunks\":%u,\"chunk1\":%u,"
           "\"firmware_bytes\":%u,\"firmware_chunks\":%u,\"chunk0\":%u}\n",
           bl_bytes, bl_chunks, chunk1, fw_bytes, fw_chunks, chunk0);
    fflush(stdout);
}

static int fail_current(const isr_err *err, int code)
{
    fprintf(stderr, "ERROR: %s\n", err->msg);
    if (g_events) {
        if (g_current_step)
            emit_step(g_current_step, "failed");
        emit_result(false, g_current_step, err->msg);
    }
    fprintf(stderr,
            "\nTroubleshooting:\n"
            "  - Keep the USB connection stable; if writing fails, try another USB port or cable.\n"
            "  - Do not unplug the iPod while it is being written.\n"
            "  - If writing failed, unplug the iPod, wait 5 seconds, plug it back in and retry.\n"
#ifdef _WIN32
            "  - If the iPod is now in DFU mode (05ac:1233), run an Apple restore (Apple\n"
            "    Devices app from the Microsoft Store, or an older iTunes) with the\n"
            "    matching IPSW until error " ISR_RESTORE_ERROR " appears, then run restore again\n"
            "    without unplugging the iPod.\n");
#else
            "  - If the iPod is now in DFU mode (05ac:1233), let Finder/iTunes start a\n"
            "    restore with the matching IPSW until error " ISR_RESTORE_ERROR ", then run restore again.\n");
#endif
    fflush(stderr);
    return code;
}

static int restore_stage_write(options *o, int type, const uint8_t *data, size_t len,
                               uint32_t chunk, const char *step_id, const char *label,
                               int *code_out)
{
    isr_err err;
    char msg[128];

    g_current_step = step_id;
    emit_step(step_id, "running");
    snprintf(msg, sizeof(msg), "Step: writing %s (%u-byte chunks)", label, chunk);
    printf("%s\n", msg);
    fflush(stdout);

    memset(&err, 0, sizeof(err));
    if (scsi_open(o->device_index, &err) != 0) {
        *code_out = fail_current(&err, 1);
        return -1;
    }
    scsi_set_timeout(o->timeout_sec);
    if (s5l_stream_write(type, data, len, chunk, label, cli_progress, NULL, &err) != 0) {
        scsi_close();
        *code_out = fail_current(&err, 1);
        return -1;
    }
    scsi_close();
    emit_step(step_id, "done");
    printf("%s written and committed.\n", label);
    fflush(stdout);
    return 0;
}

static int cmd_restore(options *o)
{
    presence p;
    isr_err err;
    isr_sysinfo si;
    support_info sup;
    fw_payload payload;
    uint32_t bl_padded, fw_padded;
    uint32_t bl_chunks, fw_chunks;
    int code = 1;
    const fw_entry *fw;
    char line[64];

    memset(&err, 0, sizeof(err));
    memset(&payload, 0, sizeof(payload));

    g_current_step = "prepare";
    emit_step("prepare", "running");
    printf("Preparing: probing device...\n");
    fflush(stdout);

    detect_presence(&p);
    if (p.scsi_count == 0) {
        fprintf(stderr, "ERROR: no iPod flash interface found\n");
        print_no_device_help(&p);
        if (g_events) {
            emit_step("prepare", "failed");
            emit_result(false, "prepare", "no iPod flash interface found");
        }
        return 3;
    }

    if (scsi_open(o->device_index, &err) != 0)
        return fail_current(&err, 1);
    scsi_set_timeout(o->timeout_sec);
    if (s5l_probe(&si, &err) != 0) {
        scsi_close();
        return fail_current(&err, 1);
    }
    scsi_close();

    sup = support_of(&si);
    if (!sup.supported) {
        isr_err e;
        if (!si.has_family_id || si.family_id != S5L_FAMILY_SHUFFLE4)
            isr_err_set(&e, "unsupported device: FamilyID %u (this tool only supports "
                            "iPod shuffle 4, FamilyID %u)", si.family_id, S5L_FAMILY_SHUFFLE4);
        else
            isr_err_set(&e, "unsupported device: UpdaterFamilyID %u "
                            "(supported: 134, 135, 136)", si.updater_family_id);
        return fail_current(&e, 4);
    }
    if (!sup.flashable) {
        isr_err e;
        isr_err_set(&e, "device reports WillFlash=false; check the USB cable and power "
                        "(use a direct USB port with a data-capable cable)");
        return fail_current(&e, 5);
    }
    fw = sup.fw;
    emit_device_event(&si, fw);

    printf("Device: %s %s (rev %s), FamilyID %u, UpdaterFamilyID %u, serial %s\n",
           si.vendor, si.product, si.revision, si.family_id, si.updater_family_id,
           si.serial[0] ? si.serial : "?");
    printf("Firmware family %d, version %s (%s)%s\n", fw->family, fw->version, fw->filename,
           fw->tested ? " [tested on hardware]" : " [untested on hardware]");
    if (!fw->tested) {
        printf("NOTE: family %d is supported by detection but has not been validated on a "
               "real device. Family 134 is the validated one.\n", fw->family);
        fflush(stdout);
    }

    if (fw_prepare(fw, o->ipsw, o->cache_dir, &payload, &err) != 0) {
        fw_payload_free(&payload);
        return fail_current(&err, 1);
    }

    bl_padded = (uint32_t)((payload.bootloader_len + o->chunk1 - 1) / o->chunk1 * o->chunk1);
    fw_padded = (uint32_t)((payload.firmware_len + o->chunk0 - 1) / o->chunk0 * o->chunk0);
    bl_chunks = bl_padded / o->chunk1;
    fw_chunks = fw_padded / o->chunk0;

    printf("\nPlan:\n");
    printf("  Bootloader (type 1): %zu bytes -> padded to %u bytes = %u chunks x %u bytes\n",
           payload.bootloader_len, bl_padded, bl_chunks, o->chunk1);
    printf("  Firmware   (type 0): %zu bytes -> padded to %u bytes = %u chunks x %u bytes\n",
           payload.firmware_len, fw_padded, fw_chunks, o->chunk0);
    printf("  Then: close stream, reset device.\n");
    printf("  User data partition is not touched by this flasher. Back up your music first.\n");
    fflush(stdout);

    emit_plan_event(fw, bl_padded, bl_chunks, o->chunk1, fw_padded, fw_chunks, o->chunk0);

    if (o->dry_run) {
        printf("Dry run: nothing was written.\n");
        emit_step("prepare", "done");
        emit_result(true, NULL, NULL);
        fw_payload_free(&payload);
        return 0;
    }

    if (!o->assume_yes) {
        if (!isr_isatty(stdin)) {
            isr_err e;
            isr_err_set(&e, "refusing to write without confirmation; pass --yes in non-interactive use");
            fw_payload_free(&payload);
            return fail_current(&e, 1);
        }
        printf("\nProceed with flashing? Bootloader + Firmware will be written. [y/N] ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) {
            isr_err e;
            isr_err_set(&e, "no confirmation received; aborted");
            fw_payload_free(&payload);
            return fail_current(&e, 1);
        }
        if (line[0] != 'y' && line[0] != 'Y') {
            printf("Aborted by user.\n");
            if (g_events) {
                emit_step("prepare", "failed");
                emit_result(false, "prepare", "cancelled by user");
            }
            fw_payload_free(&payload);
            return 130;
        }
    }

    emit_step("prepare", "done");

    code = 1;
    if (restore_stage_write(o, S5L_TYPE_BOOTLOADER, payload.bootloader, payload.bootloader_len,
                            o->chunk1, "bootloader", "Bootloader", &code) != 0) {
        fw_payload_free(&payload);
        return code;
    }
    if (restore_stage_write(o, S5L_TYPE_FIRMWARE, payload.firmware, payload.firmware_len,
                            o->chunk0, "firmware", "Firmware", &code) != 0) {
        fw_payload_free(&payload);
        return code;
    }

    g_current_step = "reset";
    emit_step("reset", "running");
    printf("Step: resetting device\n");
    fflush(stdout);
    memset(&err, 0, sizeof(err));
    if (scsi_open(o->device_index, &err) != 0) {
        fw_payload_free(&payload);
        return fail_current(&err, 1);
    }
    scsi_set_timeout(o->timeout_sec);
    if (s5l_reset_device(&err) != 0) {
        scsi_close();
        fw_payload_free(&payload);
        return fail_current(&err, 1);
    }
    scsi_close();
    emit_step("reset", "done");

    printf("\nSuccess! Bootloader and Firmware were written and the device was reset.\n\n");
    printf("Next steps:\n");
    printf("  1. Unplug the iPod, wait a few seconds, and plug it back in.\n");
    printf("  2. It should mount as \"IPOD\" and behave as a normal iPod shuffle 4.\n");
    printf("  3. If it still blinks amber, run `ipod-shuffle-restore info` to check its state.\n");
    fflush(stdout);

    emit_result(true, NULL, NULL);
    fw_payload_free(&payload);
    return 0;
}

/* ------------------------------------------------------------------ */
/* usage / main                                                       */
/* ------------------------------------------------------------------ */

static void usage(FILE *f)
{
    fprintf(f,
        "ipod-shuffle-restore %s - restore firmware on the iPod shuffle 4 (S5L8443)\n"
        "\n"
        "USAGE\n"
        "  ipod-shuffle-restore info [options]\n"
        "  ipod-shuffle-restore restore [options]\n"
        "  ipod-shuffle-restore --help | --version\n"
        "\n"
        "COMMANDS\n"
        "  info      Show device status (read-only). With --quick only checks USB/SCSI presence.\n"
        "  restore   Download/verify the matching Apple firmware, write Bootloader and\n"
        "            Firmware through Apple's vendor SCSI protocol, then reset the device.\n"
        "\n"
        "OPTIONS (both commands)\n"
        "  --device N        SCSI device index if several are present (default 0)\n"
        "  --timeout SEC     Per-command SCSI timeout (default 60)\n"
        "\n"
        "INFO OPTIONS\n"
        "  --json            Print a single JSON object and exit 0\n"
        "  --quick           Only enumerate USB/SCSI presence (no exclusive access)\n"
        "\n"
        "RESTORE OPTIONS\n"
        "  --ipsw PATH       Use a local, unmodified Apple IPSW instead of downloading\n"
        "  --cache-dir DIR   Cache directory (default: platform cache dir)\n"
        "  --chunk1 N        Bootloader chunk size in bytes (default 4096, validated)\n"
        "  --chunk0 N        Firmware chunk size in bytes (default 16384, validated)\n"
        "  --dry-run         Probe, obtain and verify firmware, print the plan; write nothing\n"
        "  --yes, -y         Do not ask for confirmation\n"
        "  --events          Emit ISR_EVENT {...} lines on stdout (used by the GUI)\n"
        "\n"
        "SUPPORTED DEVICES\n"
        "  iPod shuffle 4 (A1373) only: FamilyID 133, UpdaterFamilyID 134, 135 or 136.\n"
        "  Family 134 (firmware 1.0.1) is validated end-to-end on real hardware.\n"
        "  Families 135 and 136 are recognised but untested on hardware.\n"
        "\n"
        "NOTES\n"
        "  - The iPod must be in WTF/SCSI mode (USB PID 1303), not DFU mode (PID 1233).\n"
        "  - Use a reliable USB port and a data-capable cable (try another port if needed).\n"
#ifdef _WIN32
        "  - Windows: run from an elevated (Administrator) prompt; close iTunes and\n"
        "    Explorer windows for the iPod. Do not replace the 1303 driver with WinUSB.\n"
#endif
        "  - Apple's firmware is downloaded from Apple's CDN, never bundled.\n"
        "  - This is an unofficial tool, not affiliated with Apple. Use at your own risk.\n",
        ISR_VERSION);
}

static int parse_common(options *o, int argc, char **argv, int *i)
{
    const char *val = NULL;
    int r;

    r = take_value(argc, argv, i, "--device", &val);
    if (r < 0) {
        fprintf(stderr, "error: --device needs a value\n");
        return -1;
    }
    if (r > 0) {
        uint32_t idx = 0;
        if (parse_u32(val, &idx, 0, 1000) != 0) {
            fprintf(stderr, "error: invalid --device value\n");
            return -1;
        }
        o->device_index = (int)idx;
        return 1;
    }
    r = take_value(argc, argv, i, "--timeout", &val);
    if (r < 0) {
        fprintf(stderr, "error: --timeout needs a value\n");
        return -1;
    }
    if (r > 0) {
        if (parse_u32(val, &o->timeout_sec, 5, 600) != 0) {
            fprintf(stderr, "error: invalid --timeout value (5..600 seconds)\n");
            return -1;
        }
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    options o;
    const char *cmd;
    const char *val = NULL;
    int i, r;

#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    memset(&o, 0, sizeof(o));
    o.device_index = 0;
    o.timeout_sec = 60;
    o.chunk0 = S5L_CHUNK_FIRMWARE;
    o.chunk1 = S5L_CHUNK_BOOTLOADER;

    if (argc < 2) {
        usage(stdout);
        return 2;
    }
    if (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h") || !strcmp(argv[1], "help")) {
        usage(stdout);
        return 0;
    }
    if (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-V")) {
        printf("ipod-shuffle-restore %s\n", ISR_VERSION);
        return 0;
    }
    cmd = argv[1];
    if (strcmp(cmd, "info") != 0 && strcmp(cmd, "restore") != 0) {
        fprintf(stderr, "error: unknown command '%s'\n\n", cmd);
        usage(stderr);
        return 2;
    }

    for (i = 2; i < argc; i++) {
        const char *arg = argv[i];

        if (!strcmp(arg, "--help") || !strcmp(arg, "-h")) {
            usage(stdout);
            return 0;
        }
        r = parse_common(&o, argc, argv, &i);
        if (r < 0)
            return 2;
        if (r > 0)
            continue;

        if (!strcmp(cmd, "info")) {
            if (!strcmp(arg, "--json")) {
                o.json = true;
                continue;
            }
            if (!strcmp(arg, "--quick")) {
                o.quick = true;
                continue;
            }
            fprintf(stderr, "error: unknown info option '%s'\n", arg);
            return 2;
        }

        /* restore options */
        r = take_value(argc, argv, &i, "--ipsw", &val);
        if (r < 0) {
            fprintf(stderr, "error: --ipsw needs a path\n");
            return 2;
        }
        if (r > 0) {
            o.ipsw = val;
            continue;
        }
        r = take_value(argc, argv, &i, "--cache-dir", &val);
        if (r < 0) {
            fprintf(stderr, "error: --cache-dir needs a path\n");
            return 2;
        }
        if (r > 0) {
            o.cache_dir = val;
            continue;
        }
        r = take_value(argc, argv, &i, "--chunk0", &val);
        if (r < 0) {
            fprintf(stderr, "error: --chunk0 needs a value\n");
            return 2;
        }
        if (r > 0) {
            if (parse_u32(val, &o.chunk0, S5L_BLOCK_SIZE, 65536) != 0 ||
                o.chunk0 % S5L_BLOCK_SIZE != 0) {
                fprintf(stderr, "error: --chunk0 must be a multiple of 4096 (4096..65536)\n");
                return 2;
            }
            continue;
        }
        r = take_value(argc, argv, &i, "--chunk1", &val);
        if (r < 0) {
            fprintf(stderr, "error: --chunk1 needs a value\n");
            return 2;
        }
        if (r > 0) {
            if (parse_u32(val, &o.chunk1, S5L_BLOCK_SIZE, 65536) != 0 ||
                o.chunk1 % S5L_BLOCK_SIZE != 0) {
                fprintf(stderr, "error: --chunk1 must be a multiple of 4096 (4096..65536)\n");
                return 2;
            }
            continue;
        }
        if (!strcmp(arg, "--dry-run")) {
            o.dry_run = true;
            continue;
        }
        if (!strcmp(arg, "--yes") || !strcmp(arg, "-y")) {
            o.assume_yes = true;
            continue;
        }
        if (!strcmp(arg, "--events")) {
            g_events = true;
            continue;
        }
        fprintf(stderr, "error: unknown restore option '%s'\n", arg);
        return 2;
    }

    if (!strcmp(cmd, "info"))
        return cmd_info(&o);
    return cmd_restore(&o);
}
