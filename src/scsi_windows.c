/*
 * Windows SCSI transport for the iPod shuffle 4 flasher (SPTI).
 *
 * The iPod exposes a standard USB mass-storage device (USB PID 1303 while it
 * runs WTF/SCSI mode) which the Windows USBSTOR stack fronts with SCSI
 * pass-through. We send Apple's vendor CDB 0xC6 firmware-update commands
 * through IOCTL_SCSI_PASS_THROUGH_DIRECT on \\.\PhysicalDriveN.
 *
 * Notes from the porting guide (docs/WINDOWS_PORT.md):
 *   - the process must be elevated: SCSI pass-through needs read/write
 *     access to the physical drive;
 *   - do NOT replace the 1303 driver with WinUSB/Zadig: the SCSI channel
 *     only exists with the inbox USBSTOR stack;
 *   - one device handle is kept open for the whole stage, every command
 *     reuses it;
 *   - the transfer buffer is page aligned (VirtualAlloc) and the payload is
 *     copied in/out, because SCSI_PASS_THROUGH_DIRECT is a direct DMA
 *     transfer and callers hand us malloc()ed buffers.
 *
 * Status: this backend has been compiled and its protocol layer is covered by
 * the mock tests, but the SPTI path has NOT yet been validated on real
 * hardware. See docs/WINDOWS_PORT.md.
 *
 * SPDX-License-Identifier: MIT
 */
#include "isr.h"

#ifdef _WIN32

#include <windows.h>
#include <winioctl.h>
#include <ntddscsi.h>
#include <setupapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ISR_MAX_DRIVES 32
#define ISR_SENSE_LEN 32

/* {A5DCBF10-6530-11D2-901F-00C04FB951ED} */
static const GUID isr_usb_device_guid = {
    0xA5DCBF10, 0x6530, 0x11D2,
    {0x90, 0x1F, 0x00, 0xC0, 0x4F, 0xB9, 0x51, 0xED}
};

typedef struct {
    SCSI_PASS_THROUGH_DIRECT sptd;
    UCHAR sense[ISR_SENSE_LEN];
} isr_spt;

static HANDLE g_handle = INVALID_HANDLE_VALUE;
static uint32_t g_timeout_sec = 60;

static void cdb_to_hex(const uint8_t *cdb, int len, char *out, size_t outsz)
{
    static const char hex[] = "0123456789abcdef";
    size_t pos = 0;
    int i;
    int n = len > 8 ? 8 : len;

    for (i = 0; i < n && pos + 3 < outsz; i++) {
        out[pos++] = hex[cdb[i] >> 4];
        out[pos++] = hex[cdb[i] & 0x0f];
        if (i + 1 < n && pos + 2 < outsz)
            out[pos++] = ' ';
    }
    out[pos] = '\0';
}

static void trim_field(const uint8_t *src, size_t src_len, char *dst, size_t dst_sz)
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
/* one SCSI command on an arbitrary handle                            */
/* ------------------------------------------------------------------ */

static int exec_on(HANDLE h, const uint8_t *cdb, int cdb_len, void *buf, uint32_t buf_len,
                   int dir_out, scsi_result *res, isr_err *err)
{
    isr_spt pkt;
    void *aligned = NULL;
    DWORD bytes = 0;
    DWORD lasterr = 0;
    BOOL ok;
    scsi_result local;
    char hex[64];
    char wmsg[256];

    memset(&local, 0, sizeof(local));
    if (res)
        memset(res, 0, sizeof(*res));

    if (h == INVALID_HANDLE_VALUE) {
        isr_err_set(err, "internal error: SCSI device is not open");
        return -1;
    }
    if (cdb_len <= 0 || cdb_len > 16) {
        isr_err_set(err, "internal error: bad CDB length %d", cdb_len);
        return -1;
    }

    memset(&pkt, 0, sizeof(pkt));
    pkt.sptd.Length = sizeof(SCSI_PASS_THROUGH_DIRECT);
    pkt.sptd.CdbLength = (UCHAR)cdb_len;
    memcpy(pkt.sptd.Cdb, cdb, (size_t)cdb_len);
    pkt.sptd.SenseInfoLength = sizeof(pkt.sense);
    pkt.sptd.SenseInfoOffset = (ULONG)offsetof(isr_spt, sense);
    pkt.sptd.TimeOutValue = g_timeout_sec;
    pkt.sptd.DataTransferLength = buf_len;

    if (buf_len > 0) {
        aligned = VirtualAlloc(NULL, (SIZE_T)buf_len, MEM_COMMIT | MEM_RESERVE,
                               PAGE_READWRITE);
        if (!aligned) {
            isr_err_set(err, "cannot allocate %u bytes for the transfer buffer", buf_len);
            return -1;
        }
        if (dir_out && buf)
            memcpy(aligned, buf, buf_len);
        pkt.sptd.DataBuffer = aligned;
        /* SCSI_IOCTL_DATA_OUT == 0, SCSI_IOCTL_DATA_IN == 1. */
        pkt.sptd.DataIn = dir_out ? SCSI_IOCTL_DATA_OUT : SCSI_IOCTL_DATA_IN;
    } else {
        pkt.sptd.DataBuffer = NULL;
        pkt.sptd.DataIn = SCSI_IOCTL_DATA_UNSPECIFIED;
    }

    ok = DeviceIoControl(h, IOCTL_SCSI_PASS_THROUGH_DIRECT, &pkt, sizeof(pkt), &pkt,
                         sizeof(pkt), &bytes, NULL);
    if (!ok)
        lasterr = GetLastError();

    local.status = (uint8_t)pkt.sptd.ScsiStatus;
    local.transferred = (uint32_t)pkt.sptd.DataTransferLength;
    if (local.transferred > buf_len)
        local.transferred = buf_len;
    local.io_return = (int)lasterr;
    if ((pkt.sense[0] & 0x7f) == 0x70 || (pkt.sense[0] & 0x7f) == 0x71) {
        local.sense_key = pkt.sense[2] & 0x0f;
        local.asc = pkt.sense[12];
        local.ascq = pkt.sense[13];
        local.sense_valid = 1;
    }
    memcpy(local.sense, pkt.sense, sizeof(local.sense));

    if (!dir_out && buf && aligned && local.transferred > 0)
        memcpy(buf, aligned, local.transferred);
    if (aligned)
        VirtualFree(aligned, 0, MEM_RELEASE);

    if (res)
        *res = local;

    if (ok && local.status == 0)
        return 0;

    cdb_to_hex(cdb, cdb_len, hex, sizeof(hex));
    if (lasterr != 0) {
        isr_win_error(lasterr, wmsg, sizeof(wmsg));
        isr_err_set(err, "CDB [%s] failed: status=%u sense=%02x/%02x/%02x "
                         "GetLastError=%lu (%s)",
                    hex, (unsigned)local.status, local.sense_key, local.asc,
                    local.ascq, (unsigned long)lasterr, wmsg);
    } else {
        isr_err_set(err, "CDB [%s] failed: status=%u sense=%02x/%02x/%02x",
                    hex, (unsigned)local.status, local.sense_key, local.asc,
                    local.ascq);
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* device discovery                                                   */
/* ------------------------------------------------------------------ */

/* Standard INQUIRY on an open handle. Returns 0 and trimmed strings on success. */
static int inquiry_on(HANDLE h, char *vendor, size_t vendor_sz, char *product,
                      size_t product_sz)
{
    uint8_t cdb[6];
    uint8_t buf[36];
    scsi_result res;
    isr_err err;

    memset(cdb, 0, sizeof(cdb));
    memset(buf, 0, sizeof(buf));
    cdb[0] = 0x12; /* INQUIRY */
    cdb[4] = (uint8_t)sizeof(buf);
    memset(&err, 0, sizeof(err));
    if (exec_on(h, cdb, 6, buf, sizeof(buf), 0, &res, &err) != 0)
        return -1;
    trim_field(buf + 8, 8, vendor, vendor_sz);
    trim_field(buf + 16, 16, product, product_sz);
    return 0;
}

static int is_apple_ipod(const char *vendor, const char *product)
{
    return strcmp(vendor, "Apple") == 0 && strncmp(product, "iPod", 4) == 0;
}

static void drive_path(wchar_t *out, size_t out_len, int n)
{
    _snwprintf(out, out_len, L"\\\\.\\PhysicalDrive%d", n);
    out[out_len - 1] = L'\0';
}

/* Opens PhysicalDriveN and checks whether it identifies as an Apple iPod. */
static int probe_drive(int n)
{
    wchar_t path[64];
    HANDLE h;
    char vendor[16], product[32];
    int match = 0;
    uint32_t saved_timeout = g_timeout_sec;

    drive_path(path, sizeof(path) / sizeof(path[0]), n);
    h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    /* Presence polling must not stall on a slow/odd drive. */
    g_timeout_sec = 10;
    if (inquiry_on(h, vendor, sizeof(vendor), product, sizeof(product)) == 0)
        match = is_apple_ipod(vendor, product);
    g_timeout_sec = saved_timeout;
    CloseHandle(h);
    return match;
}

static int find_ipod_drives(int *out, int cap)
{
    int n, count = 0;

    for (n = 0; n < ISR_MAX_DRIVES; n++) {
        if (!probe_drive(n))
            continue;
        if (count < cap)
            out[count] = n;
        count++;
    }
    return count;
}

int scsi_device_count(void)
{
    int drives[ISR_MAX_DRIVES];
    int count = find_ipod_drives(drives, ISR_MAX_DRIVES);

    return count > ISR_MAX_DRIVES ? ISR_MAX_DRIVES : count;
}

int scsi_open(int index, isr_err *err)
{
    int drives[ISR_MAX_DRIVES];
    int count, n;
    wchar_t path[64];
    HANDLE h;
    char vendor[16], product[32];
    char wmsg[256];
    DWORD e;

    if (g_handle != INVALID_HANDLE_VALUE) {
        isr_err_set(err, "internal error: SCSI device already open");
        return -1;
    }
    if (index < 0) {
        isr_err_set(err, "invalid device index %d", index);
        return -1;
    }

    count = find_ipod_drives(drives, ISR_MAX_DRIVES);
    if (index >= count) {
        if (isr_needs_elevation())
            isr_err_set(err, "no iPod SCSI interface found (index %d); "
                             "run this tool as Administrator", index);
        else
            isr_err_set(err, "no iPod SCSI interface found (index %d)", index);
        return -1;
    }
    n = drives[index];
    drive_path(path, sizeof(path) / sizeof(path[0]), n);

    h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        e = GetLastError();
        isr_win_error(e, wmsg, sizeof(wmsg));
        if (e == ERROR_ACCESS_DENIED)
            isr_err_set(err, "cannot open PhysicalDrive%d: %s (GetLastError=%lu); "
                             "run this tool as Administrator (right-click -> "
                             "Run as administrator)",
                        n, wmsg, (unsigned long)e);
        else if (e == ERROR_SHARING_VIOLATION)
            isr_err_set(err, "cannot open PhysicalDrive%d: %s (GetLastError=%lu); "
                             "quit iTunes/Music/Apple Mobile Device Service and close "
                             "Explorer windows for the iPod, then retry",
                        n, wmsg, (unsigned long)e);
        else
            isr_err_set(err, "cannot open PhysicalDrive%d: %s (GetLastError=%lu)",
                        n, wmsg, (unsigned long)e);
        return -1;
    }

    if (inquiry_on(h, vendor, sizeof(vendor), product, sizeof(product)) != 0 ||
        !is_apple_ipod(vendor, product)) {
        CloseHandle(h);
        isr_err_set(err, "PhysicalDrive%d is no longer an Apple iPod "
                         "(INQUIRY: '%s' '%s')", n, vendor, product);
        return -1;
    }

    g_handle = h;
    return 0;
}

void scsi_close(void)
{
    if (g_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(g_handle);
        g_handle = INVALID_HANDLE_VALUE;
    }
}

void scsi_set_timeout(uint32_t seconds)
{
    if (seconds == 0)
        seconds = 60;
    g_timeout_sec = seconds;
}

int scsi_exec(const uint8_t *cdb, int cdb_len, void *buf, uint32_t buf_len, int dir_out,
              scsi_result *res, isr_err *err)
{
    return exec_on(g_handle, cdb, cdb_len, buf, buf_len, dir_out, res, err);
}

/* ------------------------------------------------------------------ */
/* USB presence check (read-only diagnostics for DFU hints)           */
/* ------------------------------------------------------------------ */

static int path_has_id(const wchar_t *path, const wchar_t *prefix, unsigned hexval)
{
    wchar_t needle[16];
    const wchar_t *p;
    int i;

    _snwprintf(needle, sizeof(needle) / sizeof(needle[0]), L"%s_%04x", prefix, hexval);
    for (p = path; *p; p++) {
        for (i = 0; needle[i]; i++) {
            wchar_t c = p[i];
            if (c >= L'A' && c <= L'Z')
                c = (wchar_t)(c - L'A' + L'a');
            if (c != needle[i])
                break;
        }
        if (needle[i] == L'\0')
            return 1;
    }
    return 0;
}

static void append_utf8(char *dst, size_t dstsz, const wchar_t *src)
{
    size_t used;
    int n;

    if (!dst || dstsz == 0)
        return;
    used = strlen(dst);
    if (used + 1 >= dstsz)
        return;
    n = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst + used, (int)(dstsz - used), NULL, NULL);
    if (n <= 0)
        dst[used] = '\0';
}

int scsi_usb_find(uint16_t vid, uint16_t pid, char *desc, size_t descsz)
{
    HDEVINFO set;
    DWORD idx;
    int count = 0;

    if (desc && descsz)
        desc[0] = '\0';

    set = SetupDiGetClassDevsW(&isr_usb_device_guid, NULL, NULL,
                               DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE)
        return 0;

    for (idx = 0;; idx++) {
        SP_DEVICE_INTERFACE_DATA ifd;
        SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail = NULL;
        SP_DEVINFO_DATA did;
        DWORD req = 0, prop_type = 0;
        wchar_t prop[256];

        memset(&ifd, 0, sizeof(ifd));
        ifd.cbSize = sizeof(ifd);
        if (!SetupDiEnumDeviceInterfaces(set, NULL, &isr_usb_device_guid, idx, &ifd))
            break;

        SetupDiGetDeviceInterfaceDetailW(set, &ifd, NULL, 0, &req, NULL);
        if (req == 0)
            continue;
        detail = xmalloc(req);
        memset(detail, 0, req);
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        memset(&did, 0, sizeof(did));
        did.cbSize = sizeof(did);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &ifd, detail, req, NULL, &did)) {
            free(detail);
            continue;
        }

        if (path_has_id(detail->DevicePath, L"vid", vid) &&
            path_has_id(detail->DevicePath, L"pid", pid)) {
            count++;
            if (count == 1 && desc && descsz) {
                prop[0] = L'\0';
                if (SetupDiGetDeviceRegistryPropertyW(set, &did, SPDRP_FRIENDLYNAME,
                                                      &prop_type, (PBYTE)prop,
                                                      sizeof(prop), &req) ||
                    SetupDiGetDeviceRegistryPropertyW(set, &did, SPDRP_DEVICEDESC,
                                                      &prop_type, (PBYTE)prop,
                                                      sizeof(prop), &req)) {
                    prop[(sizeof(prop) / sizeof(prop[0])) - 1] = L'\0';
                }
                if (prop[0] == L'\0')
                    _snwprintf(prop, sizeof(prop) / sizeof(prop[0]),
                               L"USB device %04x:%04x", (unsigned)vid, (unsigned)pid);
                append_utf8(desc, descsz, prop);
            }
        }
        free(detail);
    }

    SetupDiDestroyDeviceInfoList(set);
    return count;
}

#endif /* _WIN32 */
