/*
 * ipod-shuffle-restore - restore firmware on the iPod shuffle 4 (S5L8443)
 * using Apple's vendor SCSI protocol from macOS or Windows.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ISR_H
#define ISR_H

/*
 * MinGW defaults to the old msvcrt printf, which does not understand the
 * C99 length modifiers (%zu, %llu, ...) that the shared sources use. Force
 * the ANSI-compatible stdio wrappers before any system header is pulled in.
 */
#if defined(_WIN32) && defined(__MINGW32__) && !defined(__USE_MINGW_ANSI_STDIO)
#define __USE_MINGW_ANSI_STDIO 1
#endif

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/*
 * GCC's mingw targets check printf-style attributes against the msvcrt
 * archetype, which rejects %zu. The ANSI wrappers enabled above do support
 * it, so ask for the gnu_printf archetype there.
 */
#if defined(__MINGW32__) && defined(__GNUC__)
#define ISR_PRINTF_ATTR(a, b) __attribute__((format(gnu_printf, a, b)))
#elif defined(__GNUC__) || defined(__clang__)
#define ISR_PRINTF_ATTR(a, b) __attribute__((format(printf, a, b)))
#else
#define ISR_PRINTF_ATTR(a, b)
#endif

#define ISR_VERSION "0.1.0"

/*
 * Error the Apple restore flow reports when Firmware (type 0) is refused with
 * MEDIUM ERROR (03/80/00): Finder/iTunes on macOS shows 1430, while the Apple
 * Devices app / iTunes on Windows shows 1439. Same root cause, same fix.
 */
#ifdef _WIN32
#define ISR_RESTORE_ERROR "1439"
#else
#define ISR_RESTORE_ERROR "1430"
#endif

/* ------------------------------------------------------------------ */
/* errors                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    char msg[512];
} isr_err;

void isr_err_set(isr_err *e, const char *fmt, ...) ISR_PRINTF_ATTR(2, 3);

/* Prefix the current message with context ("...: <previous>"). */
void isr_err_wrap(isr_err *e, const char *fmt, ...) ISR_PRINTF_ATTR(2, 3);

/* ------------------------------------------------------------------ */
/* util                                                               */
/* ------------------------------------------------------------------ */

void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t m);
char *xstrdup(const char *s);

/* Platform shims used by the shared sources (defined in util.c). */
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#ifndef R_OK
#define R_OK 4
#endif
#define isr_access _access
#define isr_unlink _unlink
#else
#define isr_access access
#define isr_unlink unlink
#endif

/* 1 when this platform needs the user to run the tool with more privileges
 * than the current process has (Windows: Administrator for SCSI pass-through).
 * Always 0 on macOS. Diagnostics only. */
int isr_needs_elevation(void);

#ifdef _WIN32
/* Formats a Win32 error code as UTF-8 text into `out`. */
void isr_win_error(unsigned long code, char *out, size_t outsz);
#endif

/* Reads an entire file into a NUL-terminated buffer. */
int read_file(const char *path, uint8_t **out, size_t *out_len, isr_err *err);
int mkdir_p(const char *path);
char *path_join(const char *a, const char *b);
const char *default_cache_dir(void);

/* Runs a program (fork/execvp on POSIX, CreateProcessW on Windows) and waits
 * for completion. Returns 0 only on exit status 0. */
int run_program(char *const argv[], isr_err *err);

/* ------------------------------------------------------------------ */
/* SHA-256                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t data[64];
    size_t datalen;
} sha256_ctx;

void sha256_init(sha256_ctx *ctx);
void sha256_update(sha256_ctx *ctx, const void *data, size_t len);
void sha256_final(sha256_ctx *ctx, uint8_t hash[32]);
void sha256_hex(const uint8_t *data, size_t len, char out[65]);

/* ------------------------------------------------------------------ */
/* CRC-32 (IEEE 802.3, reflected)                                     */
/* ------------------------------------------------------------------ */

uint32_t crc32_calc(uint32_t crc, const uint8_t *data, size_t len);

/* ------------------------------------------------------------------ */
/* ZIP (stored + deflate, enough for Apple IPSW archives)             */
/* ------------------------------------------------------------------ */

int zip_extract(const uint8_t *zip, size_t zip_len, const char *member_name,
                uint8_t **out, size_t *out_len, isr_err *err);

/* ------------------------------------------------------------------ */
/* tiny XML property list reader (key -> string/integer/boolean)      */
/* Returns 1 when found, 0 when key is absent, -1 when malformed.     */
/* ------------------------------------------------------------------ */

int plist_get_string(const char *xml, const char *key, char *out, size_t outsz);
int plist_get_u32(const char *xml, const char *key, uint32_t *out);
int plist_get_bool(const char *xml, const char *key, bool *out);

/* ------------------------------------------------------------------ */
/* SCSI transport                                                    */
/*   macOS:   IOKit SCSITaskUserClient (scsi_macos.c)                 */
/*   Windows: SCSI Pass-Through Interface (scsi_windows.c)            */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t transferred;
    uint8_t status;
    int sense_key;
    int asc;
    int ascq;
    uint8_t sense[18];
    int sense_valid;
    int io_return;
} scsi_result;

int scsi_device_count(void);
int scsi_open(int index, isr_err *err);
void scsi_close(void);
void scsi_set_timeout(uint32_t seconds);
int scsi_exec(const uint8_t *cdb, int cdb_len, void *buf, uint32_t buf_len, int dir_out,
              scsi_result *res, isr_err *err);

/* Looks for a USB device with the given VID/PID (IOKit on macOS, SetupAPI on
 * Windows). Returns the number of matches; `desc` receives a product name. */
int scsi_usb_find(uint16_t vid, uint16_t pid, char *desc, size_t descsz);

/* ------------------------------------------------------------------ */
/* iPod shuffle 4 firmware update protocol (vendor CDB 0xC6)          */
/* ------------------------------------------------------------------ */

#define S5L_FAMILY_SHUFFLE4 133
#define S5L_TYPE_FIRMWARE 0
#define S5L_TYPE_BOOTLOADER 1
#define S5L_BLOCK_SIZE 4096u
#define S5L_CHUNK_BOOTLOADER 4096u
#define S5L_CHUNK_FIRMWARE 16384u
#define S5L_CDB_LEN 16

typedef struct {
    char vendor[16];
    char product[24];
    char revision[8];

    uint32_t family_id;
    bool has_family_id;
    uint32_t updater_family_id;
    bool has_updater_family_id;

    char serial[64];
    char build_id[32];
    uint32_t fw_part_size;
    bool has_fw_part_size;

    bool has_will_flash;
    bool will_flash;
    bool has_usb_power;
    bool usb_power;

    char xml[8192];
    size_t xml_len;
} isr_sysinfo;

/* INQUIRY + VPD SysInfoExtended. Device must already be opened. */
int s5l_probe(isr_sysinfo *si, isr_err *err);

/* Low-level vendor commands. Directly below are the stream helpers. */
int s5l_open_stream(int type, uint32_t length, isr_err *err);
int s5l_download_chunk(const uint8_t *data, uint32_t len, isr_err *err);
int s5l_close_stream(isr_err *err);
int s5l_reset_device(isr_err *err);

/* Optional progress callback, invoked after every written chunk. */
typedef void (*s5l_progress_cb)(void *ctx, int type, uint32_t done, uint32_t total,
                                uint64_t bytes_done, uint64_t bytes_total);

/*
 * Write a whole firmware stream: open(type, padded_len), N download chunks,
 * close. `chunk` must be a multiple of 4096 (<= 65536). The payload is padded
 * with zeros to a whole number of chunks. `cb` may be NULL.
 */
int s5l_stream_write(int type, const uint8_t *data, size_t len, uint32_t chunk,
                     const char *label, s5l_progress_cb cb, void *ctx, isr_err *err);

/* ------------------------------------------------------------------ */
/* firmware catalog, IPSW download/extract/verify                     */
/* ------------------------------------------------------------------ */

typedef struct {
    int family;              /* UpdaterFamilyID: 134, 135 or 136 */
    const char *version;     /* "1.0.1" */
    const char *filename;    /* iPod_134.1.0.1.ipsw */
    const char *url;         /* Apple CDN URL */
    uint32_t ipsw_size;
    const char *ipsw_sha256;
    uint32_t bootloader_size;
    const char *bootloader_sha256;
    uint32_t firmware_size;
    const char *firmware_sha256;
    bool tested;             /* validated end-to-end on real hardware */
} fw_entry;

size_t fw_catalog_count(void);
const fw_entry *fw_catalog_at(size_t index);
const fw_entry *fw_lookup(int family);

typedef struct {
    uint8_t *bootloader;
    size_t bootloader_len;
    uint8_t *firmware;
    size_t firmware_len;
    uint32_t family;
    uint32_t family_id;
    uint32_t build_id;
    char ipsw_path[PATH_MAX];
} fw_payload;

void fw_payload_free(fw_payload *p);

/*
 * Get the IPSW (from `ipsw_override`, or download to `cache_dir`), verify it,
 * extract Bootloader + Firmware and verify both against the built-in catalog.
 */
int fw_prepare(const fw_entry *fw, const char *ipsw_override, const char *cache_dir,
               fw_payload *out, isr_err *err);

#endif /* ISR_H */
