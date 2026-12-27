/*
 * macOS SCSI transport for the iPod shuffle 4 flasher.
 *
 * Talks to the iPod's SCSI task user client (IOKit). The device's mass
 * storage nub publishes an SCSITaskUserClient with the property
 * kIOPropertySCSITaskDeviceCategory = "iPodUserClientDevice", which lets a
 * user-space program send arbitrary CDBs (including Apple's vendor 0xC6
 * firmware-update commands).
 *
 * Two details are essential and were found the hard way on real hardware:
 *   - the SCSITask must be created once and reused with ResetForNewTask();
 *     creating a fresh task per chunk starts failing around chunk 15;
 *   - the transport works while the volume is mounted, no unmount needed.
 *
 * SPDX-License-Identifier: MIT
 */
#include "isr.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/scsi/SCSITask.h>
#include <IOKit/scsi/SCSITaskLib.h>
#include <stdio.h>
#include <string.h>

static io_service_t g_svc = 0;
static IOCFPlugInInterface **g_plug = NULL;
static SCSITaskDeviceInterface **g_dev = NULL;
static SCSITaskInterface **g_task = NULL;
static bool g_exclusive = false;
static uint32_t g_timeout_ms = 60000;

static io_iterator_t scsi_iterator(void)
{
    CFMutableDictionaryRef matching, prop;
    io_iterator_t it = 0;

    matching = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
                                         &kCFTypeDictionaryKeyCallBacks,
                                         &kCFTypeDictionaryValueCallBacks);
    prop = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
                                     &kCFTypeDictionaryKeyCallBacks,
                                     &kCFTypeDictionaryValueCallBacks);
    if (!matching || !prop) {
        if (matching)
            CFRelease(matching);
        if (prop)
            CFRelease(prop);
        return 0;
    }
    CFDictionarySetValue(prop, CFSTR(kIOPropertySCSITaskDeviceCategory),
                         CFSTR("iPodUserClientDevice"));
    CFDictionarySetValue(matching, CFSTR(kIOPropertyMatchKey), prop);
    CFRelease(prop);

    /* IOServiceGetMatchingServices consumes the matching dictionary. */
    if (IOServiceGetMatchingServices(kIOMainPortDefault, matching, &it) != KERN_SUCCESS)
        return 0;
    return it;
}

int scsi_device_count(void)
{
    io_iterator_t it = scsi_iterator();
    io_service_t svc;
    int count = 0;

    if (!it)
        return 0;
    while ((svc = IOIteratorNext(it))) {
        count++;
        IOObjectRelease(svc);
    }
    IOObjectRelease(it);
    return count;
}

void scsi_close(void)
{
    if (g_task) {
        (*g_task)->Release(g_task);
        g_task = NULL;
    }
    if (g_dev) {
        if (g_exclusive)
            (*g_dev)->ReleaseExclusiveAccess(g_dev);
        (*g_dev)->Release(g_dev);
        g_dev = NULL;
        g_exclusive = false;
    }
    if (g_plug) {
        (*g_plug)->Release(g_plug);
        g_plug = NULL;
    }
    if (g_svc) {
        IOObjectRelease(g_svc);
        g_svc = 0;
    }
}

int scsi_open(int index, isr_err *err)
{
    io_iterator_t it;
    io_service_t svc = 0;
    const char *what = NULL;
    kern_return_t kr;
    SInt32 score = 0;
    int i = 0;

    if (g_task || g_dev) {
        isr_err_set(err, "internal error: SCSI device already open");
        return -1;
    }
    if (index < 0) {
        isr_err_set(err, "invalid device index %d", index);
        return -1;
    }

    it = scsi_iterator();
    if (!it) {
        isr_err_set(err, "cannot enumerate SCSI services");
        return -1;
    }
    while ((svc = IOIteratorNext(it))) {
        if (i == index)
            break;
        IOObjectRelease(svc);
        svc = 0;
        i++;
    }
    IOObjectRelease(it);
    if (!svc) {
        isr_err_set(err, "no iPod SCSI interface found (index %d)", index);
        return -1;
    }
    g_svc = svc;

    what = "IOCreatePlugInInterfaceForService";
    kr = IOCreatePlugInInterfaceForService(g_svc, kIOSCSITaskDeviceUserClientTypeID,
                                            kIOCFPlugInInterfaceID, &g_plug, &score);
    if (kr != KERN_SUCCESS || !g_plug) {
        isr_err_set(err, "%s failed (0x%x)", what, kr);
        goto fail;
    }

    what = "QueryInterface(SCSITaskDeviceInterface)";
    kr = (*g_plug)->QueryInterface(g_plug,
                                   CFUUIDGetUUIDBytes(kIOSCSITaskDeviceInterfaceID),
                                   (LPVOID *)&g_dev);
    if (kr != KERN_SUCCESS || !g_dev) {
        isr_err_set(err, "%s failed (0x%x)", what, kr);
        goto fail;
    }

    what = "ObtainExclusiveAccess";
    kr = (*g_dev)->ObtainExclusiveAccess(g_dev);
    if (kr != kIOReturnSuccess) {
        isr_err_set(err,
                    "%s failed (0x%x): another process may be using the iPod; "
                    "quit Finder/iTunes/Music restore prompts and try again", what, kr);
        goto fail;
    }
    g_exclusive = true;

    what = "CreateSCSITask";
    g_task = (*g_dev)->CreateSCSITask(g_dev);
    if (!g_task) {
        isr_err_set(err, "%s failed", what);
        goto fail;
    }
    return 0;

fail:
    scsi_close();
    return -1;
}

void scsi_set_timeout(uint32_t seconds)
{
    if (seconds == 0)
        seconds = 60;
    g_timeout_ms = seconds * 1000;
}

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

/*
 * Sends one CDB synchronously. Returns 0 only when IOKit reports success and
 * the device reports SCSI status GOOD. `res` (optional) is filled either way.
 */
int scsi_exec(const uint8_t *cdb, int cdb_len, void *buf, uint32_t buf_len, int dir_out,
              scsi_result *res, isr_err *err)
{
    SCSI_Sense_Data sense;
    SCSITaskStatus status = 0;
    UInt64 transferred = 0;
    IOReturn kr;
    scsi_result local;
    char hex[64];

    memset(&local, 0, sizeof(local));
    if (res)
        memset(res, 0, sizeof(*res));

    if (!g_task) {
        isr_err_set(err, "internal error: SCSI device is not open");
        return -1;
    }
    if (cdb_len <= 0 || cdb_len > 16) {
        isr_err_set(err, "internal error: bad CDB length %d", cdb_len);
        return -1;
    }

    /*
     * Reuse the task created in scsi_open(). Do NOT create a new SCSITask
     * for every command; the user client starts returning NULL after ~15.
     */
    (*g_task)->ResetForNewTask(g_task);
    (*g_task)->SetCommandDescriptorBlock(g_task, (UInt8 *)cdb, (UInt8)cdb_len);

    if (buf_len > 0) {
        SCSITaskSGElement sge;
        sge.address = (UInt64)(uintptr_t)buf;
        sge.length = (UInt64)buf_len;
        kr = (*g_task)->SetScatterGatherEntries(
            g_task, &sge, 1, (UInt64)buf_len,
            dir_out ? kSCSIDataTransfer_FromInitiatorToTarget
                    : kSCSIDataTransfer_FromTargetToInitiator);
        if (kr != kIOReturnSuccess) {
            isr_err_set(err, "SetScatterGatherEntries failed (0x%x)", kr);
            return -1;
        }
    }
    (*g_task)->SetTimeoutDuration(g_task, g_timeout_ms);

    memset(&sense, 0, sizeof(sense));
    kr = (*g_task)->ExecuteTaskSync(g_task, &sense, &status, &transferred);

    local.io_return = (int)kr;
    local.status = (uint8_t)status;
    local.transferred = (uint32_t)transferred;
    local.sense_key = sense.SENSE_KEY & 0x0f;
    local.asc = sense.ADDITIONAL_SENSE_CODE;
    local.ascq = sense.ADDITIONAL_SENSE_CODE_QUALIFIER;
    local.sense_valid = 1;
    memcpy(local.sense, &sense, sizeof(local.sense));
    if (res)
        *res = local;

    if (kr == kIOReturnSuccess && status == kSCSITaskStatus_GOOD)
        return 0;

    cdb_to_hex(cdb, cdb_len, hex, sizeof(hex));
    isr_err_set(err, "CDB [%s] failed: ior=0x%x status=%u sense=%02x/%02x/%02x",
                hex, kr, (unsigned)status, local.sense_key, local.asc, local.ascq);
    return -1;
}

/* ------------------------------------------------------------------ */
/* USB presence check (read-only diagnostics for DFU-mode hints)      */
/* ------------------------------------------------------------------ */

static int usb_count_matching(const char *service_class, uint16_t vid, uint16_t pid,
                              char *desc, size_t descsz)
{
    CFMutableDictionaryRef matching;
    io_iterator_t it = 0;
    io_service_t svc;
    int count = 0;

    matching = IOServiceMatching(service_class);
    if (!matching)
        return 0;
    /* IOServiceGetMatchingServices consumes the matching dictionary. */
    if (IOServiceGetMatchingServices(kIOMainPortDefault, matching, &it) != KERN_SUCCESS)
        return 0;

    while ((svc = IOIteratorNext(it))) {
        CFTypeRef vref, pref;
        uint16_t v = 0, p = 0;
        int match = 0;

        vref = IORegistryEntryCreateCFProperty(svc, CFSTR("idVendor"),
                                               kCFAllocatorDefault, 0);
        pref = IORegistryEntryCreateCFProperty(svc, CFSTR("idProduct"),
                                               kCFAllocatorDefault, 0);
        if (vref && pref &&
            CFGetTypeID(vref) == CFNumberGetTypeID() &&
            CFGetTypeID(pref) == CFNumberGetTypeID()) {
            CFNumberGetValue((CFNumberRef)vref, kCFNumberSInt16Type, &v);
            CFNumberGetValue((CFNumberRef)pref, kCFNumberSInt16Type, &p);
            match = (v == vid && p == pid);
        }
        if (vref)
            CFRelease(vref);
        if (pref)
            CFRelease(pref);

        if (match) {
            count++;
            if (count == 1 && desc && descsz) {
                CFTypeRef nref = IORegistryEntryCreateCFProperty(
                    svc, CFSTR("USB Product Name"), kCFAllocatorDefault, 0);
                if (!nref)
                    nref = IORegistryEntryCreateCFProperty(
                        svc, CFSTR("kUSBProductString"), kCFAllocatorDefault, 0);
                if (nref && CFGetTypeID(nref) == CFStringGetTypeID()) {
                    if (!CFStringGetCString((CFStringRef)nref, desc, (CFIndex)descsz,
                                            kCFStringEncodingUTF8))
                        snprintf(desc, descsz, "USB device");
                } else {
                    snprintf(desc, descsz, "USB device");
                }
                if (nref)
                    CFRelease(nref);
            }
        }
        IOObjectRelease(svc);
    }
    IOObjectRelease(it);
    return count;
}

int scsi_usb_find(uint16_t vid, uint16_t pid, char *desc, size_t descsz)
{
    int n;

    if (desc && descsz)
        desc[0] = '\0';
    n = usb_count_matching("IOUSBHostDevice", vid, pid, desc, descsz);
    if (n == 0)
        n = usb_count_matching("IOUSBDevice", vid, pid, desc, descsz);
    return n;
}
