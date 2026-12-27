/*
 * iPod Shuffle Restore - Windows GUI front-end.
 *
 * The GUI is a thin shell around the CLI helper
 * (ipod-shuffle-restore-win-x64-tui.exe, expected next to this executable) and
 * speaks the same JSON / ISR_EVENT protocol as the macOS app:
 *
 *   info --quick --json          periodic presence polling
 *   info --json                  full device card on demand
 *   restore --yes --events       flashing with structured progress events
 *
 * Status: compiled and exercised for the helper protocol, but the GUI has NOT
 * been validated against a real iPod yet. See docs/WINDOWS_PORT.md.
 *
 * SPDX-License-Identifier: MIT
 */
#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define CLI_NAME L"ipod-shuffle-restore-win-x64-tui.exe"

#define IDC_STATE 101
#define IDC_DEVICE 102
#define IDC_BOOTINFO 103
#define IDC_PBBOOT 104
#define IDC_FIRMINFO 105
#define IDC_PBFIRM 106
#define IDC_STEP 107
#define IDC_IPSWINFO 108
#define IDC_LOG 109
#define IDC_FOOTER 110
#define IDC_BTNDETECT 201
#define IDC_BTNRESTORE 202
#define IDC_BTNIPSW 203
#define IDC_BTNCOPY 204
#define IDC_BTNSAVE 205
#define IDC_TITLE 301
#define IDC_SCOPE 302

#define WM_APP_LINE (WM_APP + 1)
#define WM_APP_DONE (WM_APP + 2)

#define TIMER_POLL 1
#define TIMER_POLL_MS 2500

enum { KIND_POLL = 1, KIND_DETECT = 2, KIND_RESTORE = 3 };

typedef struct {
    HWND hwnd;
    HWND lblState, lblDevice;
    HWND lblBootInfo, lblFirmInfo, pbBoot, pbFirm, lblStep, lblIpsw;
    HWND editLog;
    HWND btnDetect, btnRestore, btnIpsw, btnCopy, btnSave;
    HFONT fontUi, fontBold, fontTitle, fontMono;

    wchar_t cli[MAX_PATH];
    wchar_t ipsw[MAX_PATH];

    int busy;
    int kind;
    int restoring;

    int quick_state;      /* 0 unknown, 1 no_device, 2 usb_only, 3 dfu, 4 present */
    int full_ready;       /* last info --json said "ready" */
    int fw_tested;
    int result_ok;
    int have_result;
} gui;

typedef struct {
    int kind;
    DWORD exit_code;
    wchar_t *output;
} work_result;

typedef struct {
    HWND hwnd;
    int kind;
    wchar_t cli[MAX_PATH];
    wchar_t args[1024];
} work_req;

/* ------------------------------------------------------------------ */
/* small helpers                                                      */
/* ------------------------------------------------------------------ */

static void *xalloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) {
        MessageBoxW(NULL, L"Out of memory", L"iPod Shuffle Restore", MB_ICONERROR);
        ExitProcess(1);
    }
    return p;
}

static void wstr_copy(wchar_t *dst, size_t dstsz, const wchar_t *src)
{
    if (!dst || dstsz == 0)
        return;
    wcsncpy(dst, src ? src : L"", dstsz - 1);
    dst[dstsz - 1] = L'\0';
}

/* ------------------------------------------------------------------ */
/* tiny JSON reader for the shapes emitted by the CLI                 */
/* ------------------------------------------------------------------ */

static const wchar_t *json_value(const wchar_t *json, const wchar_t *key)
{
    wchar_t pat[128];
    const wchar_t *p;

    if (!json || !key)
        return NULL;
    _snwprintf(pat, sizeof(pat) / sizeof(pat[0]), L"\"%s\":", key);
    pat[(sizeof(pat) / sizeof(pat[0])) - 1] = L'\0';
    p = wcsstr(json, pat);
    if (!p)
        return NULL;
    p += wcslen(pat);
    while (*p == L' ' || *p == L'\t')
        p++;
    return p;
}

static int json_str(const wchar_t *json, const wchar_t *key, wchar_t *out, size_t outsz)
{
    const wchar_t *p = json_value(json, key);
    size_t i = 0;

    if (!out || outsz == 0)
        return 0;
    out[0] = L'\0';
    if (!p || *p != L'"')
        return 0;
    p++;
    while (*p && *p != L'"') {
        wchar_t c = *p++;
        if (c == L'\\' && *p) {
            wchar_t e = *p++;
            switch (e) {
            case 'n': c = L'\n'; break;
            case 'r': c = L'\r'; break;
            case 't': c = L'\t'; break;
            case '"': c = L'"'; break;
            case '\\': c = L'\\'; break;
            case '/': c = L'/'; break;
            case 'u': {
                wchar_t hex[5] = {0};
                int k;
                for (k = 0; k < 4 && p[k]; k++)
                    hex[k] = p[k];
                p += k;
                c = (wchar_t)wcstoul(hex, NULL, 16);
                break;
            }
            default: c = e; break;
            }
        }
        if (i + 1 < outsz)
            out[i++] = c;
    }
    out[i] = L'\0';
    return 1;
}

static int json_int(const wchar_t *json, const wchar_t *key, long *out)
{
    const wchar_t *p = json_value(json, key);
    wchar_t *end = NULL;
    long v;

    if (!p || !out)
        return 0;
    v = wcstol(p, &end, 10);
    if (end == p)
        return 0;
    *out = v;
    return 1;
}

static int json_bool(const wchar_t *json, const wchar_t *key, int *out)
{
    const wchar_t *p = json_value(json, key);

    if (!p || !out)
        return 0;
    if (wcsncmp(p, L"true", 4) == 0) {
        *out = 1;
        return 1;
    }
    if (wcsncmp(p, L"false", 5) == 0) {
        *out = 0;
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* child process worker                                               */
/* ------------------------------------------------------------------ */

static void post_line(HWND hwnd, const char *utf8, size_t len)
{
    wchar_t *w;
    int n;

    if (len == 0)
        return;
    n = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, NULL, 0);
    if (n <= 0)
        return;
    w = xalloc(((size_t)n + 1) * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, w, n);
    w[n] = L'\0';
    if (!PostMessageW(hwnd, WM_APP_LINE, 0, (LPARAM)w))
        free(w);
}

static wchar_t *utf8_to_wide(const char *s, size_t len)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, (int)len, NULL, 0);
    wchar_t *w;

    if (n <= 0)
        return NULL;
    w = xalloc(((size_t)n + 1) * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, s, (int)len, w, n);
    w[n] = L'\0';
    return w;
}

static DWORD WINAPI worker_proc(LPVOID param)
{
    work_req *req = param;
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    HANDLE rd = NULL, wr = NULL, nul = NULL;
    wchar_t cmdline[2048];
    char *all = NULL;
    size_t all_len = 0, all_cap = 0;
    char line[4096];
    size_t line_len = 0;
    DWORD code = (DWORD)-1;
    work_result *res;
    int ok;

    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        res = xalloc(sizeof(*res));
        res->kind = req->kind;
        res->exit_code = (DWORD)-1;
        res->output = utf8_to_wide("cannot create pipe", 17);
        PostMessageW(req->hwnd, WM_APP_DONE, (WPARAM)req->kind, (LPARAM)res);
        free(req);
        return 0;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                      OPEN_EXISTING, 0, NULL);

    _snwprintf(cmdline, sizeof(cmdline) / sizeof(cmdline[0]), L"\"%s\" %s", req->cli,
               req->args);
    cmdline[(sizeof(cmdline) / sizeof(cmdline[0])) - 1] = L'\0';

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = (nul != INVALID_HANDLE_VALUE) ? nul : NULL;

    memset(&pi, 0, sizeof(pi));
    ok = CreateProcessW(NULL, cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL,
                        &si, &pi);
    if (nul != INVALID_HANDLE_VALUE)
        CloseHandle(nul);
    CloseHandle(wr);

    if (!ok) {
        wchar_t msg[256];
        _snwprintf(msg, sizeof(msg) / sizeof(msg[0]),
                   L"cannot start helper: %s (error %lu)", req->cli,
                   (unsigned long)GetLastError());
        msg[(sizeof(msg) / sizeof(msg[0])) - 1] = L'\0';
        res = xalloc(sizeof(*res));
        res->kind = req->kind;
        res->exit_code = (DWORD)-1;
        res->output = xalloc((wcslen(msg) + 1) * sizeof(wchar_t));
        wcscpy(res->output, msg);
        CloseHandle(rd);
        PostMessageW(req->hwnd, WM_APP_DONE, (WPARAM)req->kind, (LPARAM)res);
        free(req);
        return 0;
    }

    for (;;) {
        char chunk[2048];
        DWORD got = 0, i;

        if (!ReadFile(rd, chunk, sizeof(chunk), &got, NULL) || got == 0)
            break;
        if (all_len + got + 1 > all_cap) {
            size_t cap = all_cap ? all_cap * 2 : 8192;
            char *nb;
            while (cap < all_len + got + 1)
                cap *= 2;
            nb = realloc(all, cap);
            if (!nb)
                break;
            all = nb;
            all_cap = cap;
        }
        memcpy(all + all_len, chunk, got);
        all_len += got;
        all[all_len] = '\0';

        for (i = 0; i < got; i++) {
            char c = chunk[i];
            if (c == '\n') {
                while (line_len > 0 && line[line_len - 1] == '\r')
                    line_len--;
                post_line(req->hwnd, line, line_len);
                line_len = 0;
            } else if (line_len + 1 < sizeof(line)) {
                line[line_len++] = c;
            }
        }
    }
    if (line_len > 0) {
        while (line_len > 0 && line[line_len - 1] == '\r')
            line_len--;
        post_line(req->hwnd, line, line_len);
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    if (!GetExitCodeProcess(pi.hProcess, &code))
        code = (DWORD)-1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);

    res = xalloc(sizeof(*res));
    res->kind = req->kind;
    res->exit_code = code;
    res->output = all ? utf8_to_wide(all, all_len) : NULL;
    if (!res->output)
        res->output = xalloc(sizeof(wchar_t));
    free(all);
    PostMessageW(req->hwnd, WM_APP_DONE, (WPARAM)req->kind, (LPARAM)res);
    free(req);
    return 0;
}

static int start_worker(gui *g, int kind, const wchar_t *args)
{
    work_req *req;
    HANDLE th;

    if (g->busy)
        return 0;
    req = xalloc(sizeof(*req));
    req->hwnd = g->hwnd;
    req->kind = kind;
    wstr_copy(req->cli, MAX_PATH, g->cli);
    wstr_copy(req->args, 1024, args);
    g->busy = 1;
    g->kind = kind;

    th = CreateThread(NULL, 0, worker_proc, req, 0, NULL);
    if (!th) {
        g->busy = 0;
        free(req);
        return 0;
    }
    CloseHandle(th);
    return 1;
}

/* ------------------------------------------------------------------ */
/* UI helpers                                                         */
/* ------------------------------------------------------------------ */

static void append_log(gui *g, const wchar_t *text)
{
    SYSTEMTIME st;
    wchar_t stamp[32];
    wchar_t *buf;
    int len, total;
    LRESULT end;

    GetLocalTime(&st);
    _snwprintf(stamp, sizeof(stamp) / sizeof(stamp[0]), L"[%02u:%02u:%02u] ",
               (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond);
    stamp[(sizeof(stamp) / sizeof(stamp[0])) - 1] = L'\0';

    len = (int)wcslen(text);
    total = (int)wcslen(stamp) + len + 2;
    buf = xalloc((size_t)total * sizeof(wchar_t));
    wcscpy(buf, stamp);
    wcscat(buf, text);
    wcscat(buf, L"\r\n");

    end = SendMessageW(g->editLog, EM_GETLIMITTEXT, 0, 0);
    SendMessageW(g->editLog, EM_SETSEL, 0, -1);
    SendMessageW(g->editLog, EM_SETSEL, end, end);
    SendMessageW(g->editLog, EM_REPLACESEL, FALSE, (LPARAM)buf);
    /* Keep the view at the end. */
    SendMessageW(g->editLog, EM_SCROLLCARET, 0, 0);
    free(buf);
}

static void set_text(HWND h, const wchar_t *s)
{
    SetWindowTextW(h, s ? s : L"");
}

static void update_enable(gui *g)
{
    int idle = !g->busy && !g->restoring;

    EnableWindow(g->btnDetect, idle);
    EnableWindow(g->btnRestore, idle && g->full_ready);
    EnableWindow(g->btnIpsw, idle);
    EnableWindow(g->btnCopy, 1);
    EnableWindow(g->btnSave, 1);
}

static int gui_is_elevated(void)
{
    HANDLE token = NULL;
    TOKEN_ELEVATION elev;
    DWORD len = 0;
    int elevated = 0;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        if (GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &len))
            elevated = elev.TokenIsElevated ? 1 : 0;
        CloseHandle(token);
    }
    return elevated;
}

static void show_no_device_text(gui *g, int code)
{
    const wchar_t *head;
    const wchar_t *hint;

    switch (code) {
    case 2:
        head = L"检测到 iPod USB 设备，但未找到 SCSI 闪存接口";
        hint = L"请关闭 iTunes / Apple Mobile Device Service / 资源管理器中的 iPod 窗口，"
               L"重新插拔数据线后再检测。";
        break;
    case 3:
        head = L"检测到 DFU 模式设备（USB 05ac:1233）";
        hint = L"本工具需要 WTF/SCSI 模式（05ac:1303）。请先在 Microsoft Store 安装 Apple Devices 应用"
               L"（或使用旧版 iTunes），插上 iPod 按提示安装 iPod Support 组件后走一次恢复流程，"
               L"直到报错 1439；然后不要拔线，直接点“重新检测”。";
        break;
    case 4:
        head = L"检测到 iPod（WTF/SCSI 模式）";
        hint = L"正在读取设备身份…";
        break;
    default:
        head = L"未检测到 iPod";
        hint = L"请用数据线连接 iPod shuffle 4（卡在恢复模式时需先进入 WTF/SCSI 模式）。"
               L"若已连接仍无反应，请确认本程序以管理员身份运行，并换一个 USB 口/数据线。";
        break;
    }
    if (code != 4 && !gui_is_elevated())
        hint = L"当前不是管理员身份运行：Windows 的 SCSI 闪存接口需要管理员权限，"
               L"请右键“以管理员身份运行”。";

    set_text(g->lblState, head);
    set_text(g->lblDevice, hint);
}

static void clear_device_card(gui *g)
{
    g->full_ready = 0;
    g->fw_tested = 0;
    update_enable(g);
}

static void handle_quick_state(gui *g, int code)
{
    if (code == g->quick_state)
        return;
    g->quick_state = code;
    if (code != 4)
        clear_device_card(g);
    show_no_device_text(g, code);
    if (code == 4 && !g->restoring && !g->busy) {
        /* A device just appeared: fetch the full identity once. */
        start_worker(g, KIND_DETECT, L"info --json");
        update_enable(g);
    }
}

static void handle_events_line(gui *g, const wchar_t *line);

static void handle_detect_done(gui *g, const wchar_t *out, DWORD code)
{
    wchar_t state[64] = L"", message[512] = L"", vendor[64] = L"", product[64] = L"";
    wchar_t serial[128] = L"", build[64] = L"", fwver[64] = L"", fwfile[128] = L"";
    wchar_t buf[1024];
    long fam = 0, upfam = 0;
    int tested = 0, will_flash = -1, usb_power = -1;
    int have_state = json_str(out, L"state", state, sizeof(state) / sizeof(state[0]));
    int have_dev = json_value(out, L"device") != NULL;

    (void)code;
    if (!have_state) {
        set_text(g->lblState, L"检测失败：无法解析 helper 输出");
        return;
    }

    (void)json_str(out, L"message", message, sizeof(message) / sizeof(message[0]));
    if (have_dev) {
        json_str(out, L"vendor", vendor, sizeof(vendor) / sizeof(vendor[0]));
        json_str(out, L"product", product, sizeof(product) / sizeof(product[0]));
        json_str(out, L"serial", serial, sizeof(serial) / sizeof(serial[0]));
        json_str(out, L"build_id", build, sizeof(build) / sizeof(build[0]));
        json_str(out, L"firmware_version", fwver, sizeof(fwver) / sizeof(fwver[0]));
        json_str(out, L"firmware_file", fwfile, sizeof(fwfile) / sizeof(fwfile[0]));
        json_int(out, L"family_id", &fam);
        json_int(out, L"updater_family_id", &upfam);
        json_bool(out, L"tested", &tested);
        json_bool(out, L"will_flash", &will_flash);
        json_bool(out, L"usb_power", &usb_power);
    }

    if (wcscmp(state, L"ready") == 0) {
        g->full_ready = 1;
        g->fw_tested = tested;
        set_text(g->lblState, L"可以恢复：设备已就绪");
        _snwprintf(buf, sizeof(buf) / sizeof(buf[0]),
                   L"%s %s  ·  FamilyID %ld  ·  UpdaterFamilyID %ld\r\n"
                   L"序列号 %s  ·  BuildID %s\r\n"
                   L"固件 %s（%s）%s\r\n"
                   L"WillFlash=%s  USB=%s",
                   vendor, product, fam, upfam,
                   serial[0] ? serial : L"-", build[0] ? build : L"-",
                   fwfile, fwver,
                   tested ? L"  [已实机验证]" : L"  [未实机验证，风险自负]",
                   will_flash < 0 ? L"unknown" : (will_flash ? L"true" : L"false"),
                   usb_power < 0 ? L"unknown" : (usb_power ? L"true" : L"false"));
        buf[(sizeof(buf) / sizeof(buf[0])) - 1] = L'\0';
        set_text(g->lblDevice, buf);
        set_text(g->lblBootInfo, L"Bootloader (type 1)：33 × 4096 字节");
        set_text(g->lblFirmInfo, L"Firmware (type 0)：178 × 16384 字节");
    } else {
        clear_device_card(g);
        if (wcscmp(state, L"not_flashable") == 0) {
            set_text(g->lblState, L"设备不可写入（WillFlash=false）");
            set_text(g->lblDevice, message[0] ? message
                     : L"请检查 USB 数据线/接口与供电（建议直接插在电脑 USB 口上并充电 20 分钟）。");
        } else if (wcscmp(state, L"unsupported") == 0) {
            set_text(g->lblState, L"不支持的设备");
            set_text(g->lblDevice, message[0] ? message
                     : L"仅支持 iPod shuffle 4（FamilyID 133，UpdaterFamilyID 134/135/136）。");
        } else if (wcscmp(state, L"error") == 0) {
            set_text(g->lblState, L"打开/探测设备失败");
            set_text(g->lblDevice, message[0] ? message : L"未知错误");
            if (!gui_is_elevated())
                set_text(g->lblDevice, L"请以管理员身份运行本程序（SCSI 闪存接口需要管理员权限）。");
        } else {
            show_no_device_text(g, g->quick_state);
        }
    }
    update_enable(g);
}

static void handle_restore_done(gui *g, const wchar_t *out, DWORD code)
{
    (void)out;
    g->restoring = 0;
    g->busy = 0;

    if (g->have_result && g->result_ok) {
        set_text(g->lblStep, L"恢复完成");
        append_log(g, L"恢复完成。请拔下 iPod，等几秒再插回，应作为 IPOD 卷挂载。");
        MessageBoxW(g->hwnd,
                    L"Bootloader 与 Firmware 已写入并复位设备。\n\n"
                    L"下一步：\n"
                    L"1. 拔下 iPod，等待几秒再插回。\n"
                    L"2. 它应当以“IPOD”卷挂载，并能正常播放。\n"
                    L"3. 若仍闪烁琥珀色灯，请重新运行本工具检测设备状态。",
                    L"恢复完成", MB_ICONINFORMATION | MB_OK);
    } else {
        set_text(g->lblStep, L"恢复失败");
        MessageBoxW(g->hwnd,
                    L"恢复未完成。请查看日志区的错误信息。\n\n"
                    L"排查建议：\n"
                    L"· 保持 USB 连接稳定，换一个 USB 口或数据线重试。\n"
                    L"· 写入失败后拔下 iPod，等 5 秒再插回重试。\n"
                    L"· 若设备回到 DFU 模式（05ac:1233），先用 Apple Devices 应用（Microsoft "
                    L"Store）或旧版 iTunes 恢复到报 1439，再立即运行本工具。\n"
                    L"· 关闭 iTunes、资源管理器中的 iPod 窗口。",
                    L"恢复失败", MB_ICONWARNING | MB_OK);
    }
    (void)code;
    update_enable(g);
    start_worker(g, KIND_POLL, L"info --quick --json");
    update_enable(g);
}

static void handle_events_line(gui *g, const wchar_t *json)
{
    wchar_t type[32] = L"";

    if (!json_str(json, L"type", type, sizeof(type) / sizeof(type[0])))
        return;

    if (wcscmp(type, L"step") == 0) {
        wchar_t id[32] = L"", state[32] = L"";
        json_str(json, L"id", id, sizeof(id) / sizeof(id[0]));
        json_str(json, L"state", state, sizeof(state) / sizeof(state[0]));
        if (wcscmp(id, L"prepare") == 0) {
            set_text(g->lblStep, wcscmp(state, L"done") == 0
                     ? L"准备完成：固件已校验"
                     : L"准备中：探测设备、下载并校验固件…");
        } else if (wcscmp(id, L"bootloader") == 0) {
            set_text(g->lblStep, wcscmp(state, L"done") == 0
                     ? L"Bootloader 已写入并提交" : L"正在写入 Bootloader…");
        } else if (wcscmp(id, L"firmware") == 0) {
            set_text(g->lblStep, wcscmp(state, L"done") == 0
                     ? L"Firmware 已写入并提交" : L"正在写入 Firmware…");
        } else if (wcscmp(id, L"reset") == 0) {
            set_text(g->lblStep, wcscmp(state, L"done") == 0
                     ? L"设备已复位" : L"正在复位设备…");
        }
    } else if (wcscmp(type, L"plan") == 0) {
        long bl_chunks = 0, fw_chunks = 0, c1 = 0, c0 = 0;
        wchar_t buf[256];

        json_int(json, L"bootloader_chunks", &bl_chunks);
        json_int(json, L"firmware_chunks", &fw_chunks);
        json_int(json, L"chunk1", &c1);
        json_int(json, L"chunk0", &c0);
        if (bl_chunks > 0 && c1 > 0) {
            _snwprintf(buf, sizeof(buf) / sizeof(buf[0]),
                       L"Bootloader (type 1)：%ld × %ld 字节", bl_chunks, c1);
            set_text(g->lblBootInfo, buf);
            SendMessageW(g->pbBoot, PBM_SETRANGE32, 0, (LPARAM)bl_chunks);
            SendMessageW(g->pbBoot, PBM_SETPOS, 0, 0);
        }
        if (fw_chunks > 0 && c0 > 0) {
            _snwprintf(buf, sizeof(buf) / sizeof(buf[0]),
                       L"Firmware (type 0)：%ld × %ld 字节", fw_chunks, c0);
            set_text(g->lblFirmInfo, buf);
            SendMessageW(g->pbFirm, PBM_SETRANGE32, 0, (LPARAM)fw_chunks);
            SendMessageW(g->pbFirm, PBM_SETPOS, 0, 0);
        }
    } else if (wcscmp(type, L"progress") == 0) {
        wchar_t step[32] = L"";
        long done = 0, total = 0;
        wchar_t info[256];

        json_str(json, L"step", step, sizeof(step) / sizeof(step[0]));
        json_int(json, L"done", &done);
        json_int(json, L"total", &total);
        if (wcscmp(step, L"bootloader") == 0) {
            SendMessageW(g->pbBoot, PBM_SETRANGE32, 0, (LPARAM)(total > 0 ? total : 33));
            SendMessageW(g->pbBoot, PBM_SETPOS, (WPARAM)done, 0);
            _snwprintf(info, sizeof(info) / sizeof(info[0]),
                       L"Bootloader (type 1)：%ld / %ld 块", done, total);
            set_text(g->lblBootInfo, info);
        } else {
            SendMessageW(g->pbFirm, PBM_SETRANGE32, 0, (LPARAM)(total > 0 ? total : 178));
            SendMessageW(g->pbFirm, PBM_SETPOS, (WPARAM)done, 0);
            _snwprintf(info, sizeof(info) / sizeof(info[0]),
                       L"Firmware (type 0)：%ld / %ld 块", done, total);
            set_text(g->lblFirmInfo, info);
        }
    } else if (wcscmp(type, L"result") == 0) {
        int ok = 0;
        wchar_t message[512] = L"";

        json_bool(json, L"ok", &ok);
        g->have_result = 1;
        g->result_ok = ok;
        if (!ok) {
            json_str(json, L"message", message, sizeof(message) / sizeof(message[0]));
            if (message[0]) {
                wchar_t buf[600];
                _snwprintf(buf, sizeof(buf) / sizeof(buf[0]), L"失败原因：%s", message);
                buf[(sizeof(buf) / sizeof(buf[0])) - 1] = L'\0';
                set_text(g->lblStep, buf);
            }
        }
    } else if (wcscmp(type, L"device") == 0) {
        wchar_t serial[128] = L"", fwfile[128] = L"", fwver[64] = L"";
        json_str(json, L"serial", serial, sizeof(serial) / sizeof(serial[0]));
        json_str(json, L"firmware_file", fwfile, sizeof(fwfile) / sizeof(fwfile[0]));
        json_str(json, L"firmware_version", fwver, sizeof(fwver) / sizeof(fwver[0]));
        if (fwfile[0]) {
            wchar_t buf[300];
            _snwprintf(buf, sizeof(buf) / sizeof(buf[0]),
                       L"即将使用固件：%s（%s）  序列号：%s", fwfile, fwver,
                       serial[0] ? serial : L"-");
            buf[(sizeof(buf) / sizeof(buf[0])) - 1] = L'\0';
            set_text(g->lblStep, buf);
        }
    }
}

static void handle_done(gui *g, int kind, work_result *res)
{
    g->busy = 0;

    if (kind == KIND_POLL) {
        wchar_t state[32] = L"";
        int code = 0;

        if (res && res->output && json_str(res->output, L"state", state,
                                           sizeof(state) / sizeof(state[0]))) {
            if (wcscmp(state, L"present") == 0)
                code = 4;
            else if (wcscmp(state, L"dfu") == 0)
                code = 3;
            else if (wcscmp(state, L"usb_only") == 0)
                code = 2;
            else
                code = 1;
            if (!g->restoring)
                handle_quick_state(g, code);
        }
        update_enable(g);
    } else if (kind == KIND_DETECT) {
        handle_detect_done(g, res && res->output ? res->output : L"", res ? res->exit_code : 1);
    } else if (kind == KIND_RESTORE) {
        handle_restore_done(g, res && res->output ? res->output : L"", res ? res->exit_code : 1);
    }
    if (res) {
        free(res->output);
        free(res);
    }
    update_enable(g);
}

/* ------------------------------------------------------------------ */
/* commands                                                           */
/* ------------------------------------------------------------------ */

static void cmd_detect(gui *g)
{
    g->quick_state = 0;
    clear_device_card(g);
    set_text(g->lblState, L"正在检测…");
    set_text(g->lblDevice, L"");
    start_worker(g, KIND_DETECT, L"info --json");
    update_enable(g);
}

static void cmd_restore(gui *g)
{
    wchar_t args[1024];
    wchar_t msg[1024];

    if (!g->full_ready || g->restoring || g->busy)
        return;

    if (g->fw_tested) {
        wcscpy(msg,
               L"即将向 iPod 写入 Bootloader 与 Firmware：\n\n"
               L"· 仅支持 iPod shuffle 4（FamilyID 133）\n"
               L"· 写入期间请勿拔线、勿断电、勿关机\n"
               L"· 音乐分区不会被主动格式化，但仍建议先备份\n\n"
               L"确认继续？");
    } else {
        wcscpy(msg,
               L"即将向 iPod 写入 Bootloader 与 Firmware：\n\n"
               L"· 该固件家族（135/136）尚未在真机验证，风险自负\n"
               L"· 写入期间请勿拔线、勿断电、勿关机\n"
               L"· 音乐分区不会被主动格式化，但仍建议先备份\n\n"
               L"确认继续？");
    }
    if (MessageBoxW(g->hwnd, msg, L"确认写入", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) !=
        IDYES)
        return;

    SendMessageW(g->pbBoot, PBM_SETPOS, 0, 0);
    SendMessageW(g->pbFirm, PBM_SETPOS, 0, 0);
    set_text(g->lblStep, L"准备中：探测设备、下载并校验固件…");
    append_log(g, L"开始恢复。");

    g->restoring = 1;
    g->have_result = 0;
    g->result_ok = 0;
    if (g->ipsw[0])
        _snwprintf(args, sizeof(args) / sizeof(args[0]),
                   L"restore --yes --events --ipsw \"%s\"", g->ipsw);
    else
        wcscpy(args, L"restore --yes --events");
    args[(sizeof(args) / sizeof(args[0])) - 1] = L'\0';

    if (!start_worker(g, KIND_RESTORE, args)) {
        g->restoring = 0;
        set_text(g->lblStep, L"无法启动 helper");
    }
    update_enable(g);
}

static void cmd_pick_ipsw(gui *g)
{
    OPENFILENAMEW ofn;
    wchar_t file[MAX_PATH];

    /* A local IPSW is optional; clicking again clears it and goes back to
     * the default automatic download. */
    if (g->ipsw[0]) {
        g->ipsw[0] = L'\0';
        set_text(g->lblIpsw, L"固件：自动从 Apple CDN 下载并校验（默认，无需手动选择）");
        set_text(g->btnIpsw, L"改用本地 IPSW…（可选）");
        return;
    }

    file[0] = L'\0';
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g->hwnd;
    ofn.lpstrFilter = L"Apple IPSW (*.ipsw)\0*.ipsw\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    ofn.lpstrTitle = L"选择本地 IPSW（可选，不选则自动从 Apple CDN 下载）";
    if (GetOpenFileNameW(&ofn)) {
        wchar_t buf[600];

        wstr_copy(g->ipsw, MAX_PATH, file);
        _snwprintf(buf, sizeof(buf) / sizeof(buf[0]), L"固件：使用本地文件 %s", g->ipsw);
        buf[(sizeof(buf) / sizeof(buf[0])) - 1] = L'\0';
        set_text(g->lblIpsw, buf);
        set_text(g->btnIpsw, L"改回自动下载");
    }
}

static void cmd_copy_log(gui *g)
{
    int len = GetWindowTextLengthW(g->editLog);
    wchar_t *buf;
    HGLOBAL h;

    if (len <= 0)
        return;
    buf = xalloc(((size_t)len + 1) * sizeof(wchar_t));
    GetWindowTextW(g->editLog, buf, len + 1);
    if (OpenClipboard(g->hwnd)) {
        EmptyClipboard();
        h = GlobalAlloc(GMEM_MOVEABLE, ((size_t)len + 1) * sizeof(wchar_t));
        if (h) {
            void *dst = GlobalLock(h);
            if (dst) {
                memcpy(dst, buf, ((size_t)len + 1) * sizeof(wchar_t));
                GlobalUnlock(h);
                if (!SetClipboardData(CF_UNICODETEXT, h))
                    GlobalFree(h);
            } else {
                GlobalFree(h);
            }
        }
        CloseClipboard();
    }
    free(buf);
}

static void cmd_save_log(gui *g)
{
    OPENFILENAMEW ofn;
    wchar_t file[MAX_PATH] = L"ipod-shuffle-restore-log.txt";
    int len;
    wchar_t *text;
    int utf8_len;
    char *utf8;
    HANDLE fh;
    DWORD written;
    const unsigned char bom[3] = {0xEF, 0xBB, 0xBF};

    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g->hwnd;
    ofn.lpstrFilter = L"文本文件 (*.txt)\0*.txt\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"txt";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle = L"保存日志";
    if (!GetSaveFileNameW(&ofn))
        return;

    len = GetWindowTextLengthW(g->editLog);
    text = xalloc(((size_t)len + 1) * sizeof(wchar_t));
    GetWindowTextW(g->editLog, text, len + 1);
    utf8_len = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (utf8_len < 0)
        utf8_len = 0;
    utf8 = xalloc((size_t)utf8_len + 1);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, utf8_len, NULL, NULL);

    fh = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (fh == INVALID_HANDLE_VALUE) {
        MessageBoxW(g->hwnd, L"无法写入文件。", L"保存日志", MB_ICONERROR | MB_OK);
    } else {
        WriteFile(fh, bom, sizeof(bom), &written, NULL);
        WriteFile(fh, utf8, (DWORD)(utf8_len > 0 ? utf8_len - 1 : 0), &written, NULL);
        CloseHandle(fh);
    }
    free(text);
    free(utf8);
}

/* ------------------------------------------------------------------ */
/* window plumbing                                                    */
/* ------------------------------------------------------------------ */

static HWND mk_control(gui *g, const wchar_t *cls, const wchar_t *text, DWORD style,
                       int x, int y, int w, int h, int id, HFONT font)
{
    HWND hw = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                              g->hwnd, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    if (font)
        SendMessageW(hw, WM_SETFONT, (WPARAM)font, TRUE);
    return hw;
}

static HFONT make_font(gui *g, int pt, int bold)
{
    NONCLIENTMETRICSW ncm;
    LOGFONTW lf;

    (void)g;
    memset(&ncm, 0, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        memset(&lf, 0, sizeof(lf));
        lf.lfHeight = -MulDiv(pt, 96, 72);
        lf.lfWeight = bold ? FW_SEMIBOLD : FW_NORMAL;
        wcscpy(lf.lfFaceName, L"Segoe UI");
        return CreateFontIndirectW(&lf);
    }
    lf = ncm.lfMessageFont;
    if (pt > 0) {
        HDC dc = GetDC(NULL);
        lf.lfHeight = -MulDiv(pt, GetDeviceCaps(dc, LOGPIXELSY), 72);
        ReleaseDC(NULL, dc);
    }
    if (bold)
        lf.lfWeight = FW_SEMIBOLD;
    return CreateFontIndirectW(&lf);
}

static int g_dpi = 96;

static int S(int v)
{
    return MulDiv(v, g_dpi, 96);
}

static void create_controls(gui *g)
{
    g->fontUi = make_font(g, 0, 0);
    g->fontBold = make_font(g, 10, 1);
    g->fontTitle = make_font(g, 16, 1);

    /* Consolas for the log when available. */
    {
        LOGFONTW lf;
        memset(&lf, 0, sizeof(lf));
        lf.lfHeight = -MulDiv(9, g_dpi, 72);
        lf.lfCharSet = DEFAULT_CHARSET;
        wcscpy(lf.lfFaceName, L"Consolas");
        g->fontMono = CreateFontIndirectW(&lf);
    }

    mk_control(g, L"STATIC", L"iPod Shuffle Restore", SS_LEFT, S(16), S(12), S(500),
               S(30), IDC_TITLE, g->fontTitle);
    mk_control(g, L"STATIC",
               L"修复卡在错误 1439 的 iPod shuffle 4（A1373）。仅支持 FamilyID 133；"
               L"需要 WTF/SCSI 模式（USB 05ac:1303）。",
               SS_LEFT, S(16), S(44), S(748), S(20), IDC_SCOPE, g->fontUi);

    mk_control(g, L"BUTTON", L"设备状态", BS_GROUPBOX, S(16), S(70), S(748), S(122), 0,
               g->fontUi);
    g->lblState = mk_control(g, L"STATIC", L"正在检测…", SS_LEFT, S(32), S(90), S(716),
                             S(22), IDC_STATE, g->fontBold);
    g->lblDevice = mk_control(g, L"STATIC", L"", SS_LEFT, S(32), S(114), S(716), S(68),
                              IDC_DEVICE, g->fontUi);

    mk_control(g, L"BUTTON", L"恢复进度", BS_GROUPBOX, S(16), S(198), S(748), S(170), 0,
               g->fontUi);
    g->lblBootInfo = mk_control(g, L"STATIC", L"Bootloader (type 1)：33 × 4096 字节",
                                SS_LEFT, S(32), S(218), S(716), S(18), IDC_BOOTINFO,
                                g->fontUi);
    g->pbBoot = mk_control(g, PROGRESS_CLASSW, L"", PBS_SMOOTH, S(32), S(238), S(716),
                           S(16), IDC_PBBOOT, g->fontUi);
    SendMessageW(g->pbBoot, PBM_SETRANGE32, 0, 33);
    g->lblFirmInfo = mk_control(g, L"STATIC", L"Firmware (type 0)：178 × 16384 字节",
                                SS_LEFT, S(32), S(260), S(716), S(18), IDC_FIRMINFO,
                                g->fontUi);
    g->pbFirm = mk_control(g, PROGRESS_CLASSW, L"", PBS_SMOOTH, S(32), S(280), S(716),
                           S(16), IDC_PBFIRM, g->fontUi);
    SendMessageW(g->pbFirm, PBM_SETRANGE32, 0, 178);
    g->lblStep = mk_control(g, L"STATIC", L"等待操作", SS_LEFT | SS_ENDELLIPSIS, S(32),
                            S(304), S(716), S(22), IDC_STEP, g->fontUi);

    g->btnDetect = mk_control(g, L"BUTTON", L"重新检测", BS_PUSHBUTTON, S(16), S(376),
                              S(110), S(30), IDC_BTNDETECT, g->fontUi);
    g->btnRestore = mk_control(g, L"BUTTON", L"开始恢复", BS_DEFPUSHBUTTON, S(132), S(376),
                               S(130), S(30), IDC_BTNRESTORE, g->fontUi);
    g->btnCopy = mk_control(g, L"BUTTON", L"复制日志", BS_PUSHBUTTON, S(536), S(376),
                            S(110), S(30), IDC_BTNCOPY, g->fontUi);
    g->btnSave = mk_control(g, L"BUTTON", L"保存日志…", BS_PUSHBUTTON, S(652), S(376),
                            S(112), S(30), IDC_BTNSAVE, g->fontUi);

    /* Firmware source row: automatic download is the default; picking a local
     * IPSW is an explicit, optional alternative tucked below the main buttons. */
    g->lblIpsw = mk_control(g, L"STATIC",
                            L"固件：自动从 Apple CDN 下载并校验（默认，无需手动选择）",
                            SS_LEFT | SS_ENDELLIPSIS, S(16), S(412), S(520), S(18),
                            IDC_IPSWINFO, g->fontUi);
    g->btnIpsw = mk_control(g, L"BUTTON", L"改用本地 IPSW…（可选）", BS_PUSHBUTTON, S(548),
                            S(406), S(216), S(26), IDC_BTNIPSW, g->fontUi);

    g->editLog = mk_control(g, L"EDIT", L"",
                            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL |
                                WS_BORDER | ES_NOHIDESEL,
                            S(16), S(440), S(748), S(134), IDC_LOG, g->fontMono);

    mk_control(g, L"STATIC",
               L"固件不内嵌于本工具；写入前会校验三级 SHA-256。写入期间请勿拔线、勿断电、勿关机。"
               L"本工具为非官方工具，使用风险自负。",
               SS_LEFT, S(16), S(580), S(748), S(20), IDC_FOOTER, g->fontUi);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    gui *g = (gui *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    if (msg == WM_CREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lParam;
        g = cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)g);
        g->hwnd = hwnd;
        create_controls(g);
        update_enable(g);
        SetTimer(hwnd, TIMER_POLL, TIMER_POLL_MS, NULL);
        start_worker(g, KIND_POLL, L"info --quick --json");
        update_enable(g);
        return 0;
    }
    if (!g)
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_APP_LINE: {
        wchar_t *line = (wchar_t *)lParam;
        if (line) {
            if (wcsncmp(line, L"ISR_EVENT ", 10) == 0) {
                if (g->restoring || g->kind == KIND_RESTORE)
                    handle_events_line(g, line + 10);
            } else if (g->kind == KIND_RESTORE && line[0]) {
                append_log(g, line);
            }
            free(line);
        }
        return 0;
    }
    case WM_APP_DONE: {
        work_result *res = (work_result *)lParam;
        int kind = (int)wParam;
        handle_done(g, kind, res);
        return 0;
    }
    case WM_TIMER:
        if (wParam == TIMER_POLL) {
            if (!g->busy && !g->restoring)
                start_worker(g, KIND_POLL, L"info --quick --json");
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BTNDETECT:
            cmd_detect(g);
            break;
        case IDC_BTNRESTORE:
            cmd_restore(g);
            break;
        case IDC_BTNIPSW:
            cmd_pick_ipsw(g);
            break;
        case IDC_BTNCOPY:
            cmd_copy_log(g);
            break;
        case IDC_BTNSAVE:
            cmd_save_log(g);
            break;
        default:
            break;
        }
        return 0;
    case WM_CLOSE:
        if (g->restoring) {
            if (MessageBoxW(hwnd,
                            L"正在写入固件，此时退出可能导致设备无法启动。\n\n确定要退出吗？",
                            L"iPod Shuffle Restore",
                            MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
                return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_POLL);
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* Build the helper path: <dir of this exe>\ipod-shuffle-restore-win-x64-tui.exe */
static void find_helper(gui *g)
{
    wchar_t path[MAX_PATH];
    wchar_t *slash;

    g->cli[0] = L'\0';
    if (!GetModuleFileNameW(NULL, path, MAX_PATH))
        return;
    slash = wcsrchr(path, L'\\');
    if (slash)
        *slash = L'\0';
    _snwprintf(g->cli, MAX_PATH, L"%s\\%s", path, CLI_NAME);
    g->cli[MAX_PATH - 1] = L'\0';
    if (GetFileAttributesW(g->cli) == INVALID_FILE_ATTRIBUTES) {
        wchar_t *slash2;
        /* Also accept the CLI in the current directory (development runs). */
        if (GetModuleFileNameW(NULL, path, MAX_PATH)) {
            slash2 = wcsrchr(path, L'\\');
            if (slash2)
                *slash2 = L'\0';
        }
        _snwprintf(g->cli, MAX_PATH, L"%s\\%s", path, CLI_NAME);
        g->cli[MAX_PATH - 1] = L'\0';
    }
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show)
{
    WNDCLASSEXW wc;
    HWND hwnd;
    MSG msg;
    INITCOMMONCONTROLSEX icc;
    gui *g;
    RECT rc;
    HDC screen;

    (void)prev;
    (void)cmd;
    (void)show;

    /* Crisp, correctly sized layout on scaled displays. */
    SetProcessDPIAware();
    screen = GetDC(NULL);
    g_dpi = screen ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
    if (screen)
        ReleaseDC(NULL, screen);
    if (g_dpi < 96)
        g_dpi = 96;

    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    g = xalloc(sizeof(*g));
    find_helper(g);
    if (GetFileAttributesW(g->cli) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(NULL,
                    L"找不到命令行组件 ipod-shuffle-restore-win-x64-tui.exe。\n"
                    L"请把两个 exe 放在同一个目录下再运行。",
                    L"iPod Shuffle Restore", MB_ICONERROR | MB_OK);
        return 1;
    }

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"iPodShuffleRestoreWindow";
    wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    if (!RegisterClassExW(&wc)) {
        MessageBoxW(NULL, L"无法注册窗口类。", L"iPod Shuffle Restore", MB_ICONERROR | MB_OK);
        return 1;
    }

    rc.left = 0;
    rc.top = 0;
    rc.right = S(780);
    rc.bottom = S(606);
    AdjustWindowRect(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);

    hwnd = CreateWindowExW(0, wc.lpszClassName, L"iPod Shuffle Restore",
                           WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                           CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
                           NULL, NULL, inst, g);
    if (!hwnd) {
        MessageBoxW(NULL, L"无法创建窗口。", L"iPod Shuffle Restore", MB_ICONERROR | MB_OK);
        return 1;
    }
    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
