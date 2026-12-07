/* Clipboard capture and the few Windows services the app needs.
 *
 * The window loop polls the clipboard sequence number, a counter Windows
 * bumps for every copy, so polling costs nothing until something is copied.
 * Only then is the clipboard opened and read: file lists first, then text,
 * then a picture. The owning process gives the clip its source name.
 */
#include "clipvault.h"

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <shellapi.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CV_THUMB_MAX 360 /* longest edge of a stored picture thumbnail */
#define CV_TEXT_MAX (512u * 1024u)

/* --- paths ----------------------------------------------------------- */

static void utf8_from_wide(const wchar_t *w, char *out, size_t cap) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
    if (n <= 0 && cap) out[0] = 0;
}

static void wide_copy(wchar_t *dst, const wchar_t *src, size_t cap) {
    size_t i = 0;
    for (; src[i] && i + 1 < cap; i++) dst[i] = src[i];
    dst[i] = 0;
}

static void ensure_dir_w(const wchar_t *path) {
    wchar_t tmp[1024];
    wide_copy(tmp, path, 1024);
    for (wchar_t *p = tmp + 3; *p; p++) {
        if (*p != L'\\') continue;
        *p = 0;
        CreateDirectoryW(tmp, NULL);
        *p = L'\\';
    }
    CreateDirectoryW(tmp, NULL);
}

void cv_ensure_dir(const char *path) {
    wchar_t w[1024];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1024);
    ensure_dir_w(w);
}

/* The Windows UI language: Chinese (Simplified or Traditional) opens the
 * app in Chinese on the first run; anything else starts in English. */
int cv_system_lang(void) {
    LANGID id = GetUserDefaultUILanguage();
    return PRIMARYLANGID(id) == LANG_CHINESE ? 1 : 0;
}

/* --- the window icon -------------------------------------------------- */

/* The class icon is one frame at the system's large size, so the taskbar would
 * show a 32 px icon squeezed into 16. Setting ICON_SMALL with a frame drawn at
 * the small size is what keeps it sharp; both come from resource 1. */
static BOOL CALLBACK set_icon_on_window(HWND hwnd, LPARAM inst_raw) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;   /* another instance */
    HINSTANCE inst = (HINSTANCE)inst_raw;
    HICON big = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                  GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
                                  LR_DEFAULTCOLOR);
    HICON small = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                    GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                    LR_DEFAULTCOLOR);
    if (big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (small) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
    return TRUE;   /* keep going: a second instance would be a second process */
}

void cv_set_window_icon(void) {
    EnumWindows(set_icon_on_window, (LPARAM)GetModuleHandleW(NULL));
}

const char *cv_data_dir(bool demo) {
    static char out[768];
    static bool ready;
    static char base[512];

    if (!ready) {
        wchar_t w[512];
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", w, 512);
        if (n == 0 || n >= 512) wide_copy(w, L".", 512);
        size_t len = wcslen(w);
        const wchar_t *suffix = L"\\ClipVault";
        if (len + wcslen(suffix) + 1 < 512) {
            size_t i = 0;
            for (; suffix[i]; i++) w[len + i] = suffix[i];
            w[len + i] = 0;
        }
        ensure_dir_w(w);
        utf8_from_wide(w, base, sizeof base);
        ready = true;
    }
    if (demo) {
        snprintf(out, sizeof out, "%s\\demo", base);
        cv_ensure_dir(out);
    } else {
        snprintf(out, sizeof out, "%s", base);
    }
    return out;
}

void cv_open_path(const char *path) {
    wchar_t w[1024];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1024);
    ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
}

/* --- source app ------------------------------------------------------ */

static const struct {
    const char *exe, *name;
} k_sources[] = {
    { "chrome", "Chrome" },        { "msedge", "Edge" },          { "firefox", "Firefox" },
    { "Code", "VS Code" },         { "Cursor", "Cursor" },        { "devenv", "Visual Studio" },
    { "WindowsTerminal", "Terminal" }, { "conhost", "Console" },   { "explorer", "Explorer" },
    { "notepad", "Notepad" },      { "winword", "Word" },         { "excel", "Excel" },
    { "POWERPNT", "PowerPoint" },  { "Acrobat", "Acrobat" },      { "Figma", "Figma" },
    { "Photoshop", "Photoshop" },  { "pycharm64", "PyCharm" },    { "idea64", "IntelliJ" },
    { "WeChat", "WeChat" },        { "Weixin", "WeChat" },        { "QQ", "QQ" },
    { "Telegram", "Telegram" },    { "Slack", "Slack" },          { "Discord", "Discord" },
    { "ms-screenclip", "Snipping Tool" }, { "SnippingTool", "Snipping Tool" },
    { "ApplicationFrameHost", "Windows app" }, { "WorkBuddy", "WorkBuddy" },
};

static void read_source(char *out, size_t cap) {
    snprintf(out, cap, "Windows");
    HWND owner = GetClipboardOwner();
    if (!owner) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(owner, &pid);
    if (!pid) return;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return;
    wchar_t path[1024];
    DWORD n = 1024;
    if (QueryFullProcessImageNameW(proc, 0, path, &n)) {
        const wchar_t *slash = wcsrchr(path, L'\\');
        char exe[128];
        utf8_from_wide(slash ? slash + 1 : path, exe, sizeof exe);
        char *dot = strrchr(exe, '.');
        if (dot) *dot = 0;
        for (size_t i = 0; i < sizeof k_sources / sizeof k_sources[0]; i++) {
            if (_stricmp(k_sources[i].exe, exe) == 0) {
                snprintf(out, cap, "%s", k_sources[i].name);
                CloseHandle(proc);
                return;
            }
        }
        if (exe[0]) {
            exe[0] = (char)toupper((unsigned char)exe[0]);
            snprintf(out, cap, "%s", exe);
        }
    }
    CloseHandle(proc);
}

/* --- pictures -------------------------------------------------------- */

/* Scale to fit CV_THUMB_MAX, averaging the source pixels of each box so
 * thin lines and text in a screenshot stay legible when shrunk. */
static uint8_t *make_thumbnail(const uint8_t *src, int w, int h, int *ow, int *oh) {
    int max = CV_THUMB_MAX;
    if (w <= max && h <= max) {
        uint8_t *copy = malloc((size_t)w * h * 4);
        if (!copy) return NULL;
        memcpy(copy, src, (size_t)w * h * 4);
        *ow = w;
        *oh = h;
        return copy;
    }
    double scale = (double)max / (double)(w > h ? w : h);
    int tw = (int)(w * scale), th = (int)(h * scale);
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    uint8_t *dst = malloc((size_t)tw * th * 4);
    if (!dst) return NULL;
    for (int y = 0; y < th; y++) {
        int y0 = (int)((double)y * h / th), y1 = (int)((double)(y + 1) * h / th);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < tw; x++) {
            int x0 = (int)((double)x * w / tw), x1 = (int)((double)(x + 1) * w / tw);
            if (x1 <= x0) x1 = x0 + 1;
            unsigned s[4] = { 0, 0, 0, 0 };
            unsigned count = 0;
            for (int yy = y0; yy < y1 && yy < h; yy++)
                for (int xx = x0; xx < x1 && xx < w; xx++) {
                    const uint8_t *p = src + ((size_t)yy * w + xx) * 4;
                    s[0] += p[0];
                    s[1] += p[1];
                    s[2] += p[2];
                    s[3] += p[3];
                    count++;
                }
            if (!count) count = 1;
            uint8_t *o = dst + ((size_t)y * tw + x) * 4;
            o[0] = (uint8_t)(s[0] / count);
            o[1] = (uint8_t)(s[1] / count);
            o[2] = (uint8_t)(s[2] / count);
            o[3] = (uint8_t)(s[3] / count);
        }
    }
    *ow = tw;
    *oh = th;
    return dst;
}

static bool dib_to_rgba(const void *dib, size_t size, uint8_t **out, int *ow, int *oh) {
    if (!dib || size < sizeof(BITMAPINFOHEADER)) return false;
    const BITMAPINFOHEADER *bi = dib;
    if (bi->biSize < sizeof(BITMAPINFOHEADER)) return false;
    if (bi->biCompression != BI_RGB && bi->biCompression != BI_BITFIELDS) return false;
    int bpp = bi->biBitCount;
    if (bpp != 24 && bpp != 32) return false;
    int w = bi->biWidth, h = bi->biHeight;
    if (w <= 0 || w > 12000 || h == 0 || h > 12000 || h < -12000) return false;
    bool top_down = h < 0;
    if (h < 0) h = -h;

    size_t stride = ((size_t)w * bpp + 31) / 32 * 4;
    size_t offset = bi->biSize;
    if (bi->biCompression == BI_BITFIELDS) offset += 12; /* three colour masks */
    if (offset + stride * (size_t)h > size) return false;

    const uint8_t *bits = (const uint8_t *)dib + offset;
    uint8_t *rgba = malloc((size_t)w * h * 4);
    if (!rgba) return false;

    bool has_alpha = false;
    if (bpp == 32) {
        for (int i = 0; i < w * h && !has_alpha; i++)
            if (bits[(size_t)i * 4 + 3]) has_alpha = true;
    }

    for (int y = 0; y < h; y++) {
        const uint8_t *row = bits + (size_t)(top_down ? y : h - 1 - y) * stride;
        uint8_t *dst = rgba + (size_t)y * w * 4;
        for (int x = 0; x < w; x++) {
            const uint8_t *p = row + (size_t)x * (bpp / 8);
            dst[x * 4 + 0] = p[2];
            dst[x * 4 + 1] = p[1];
            dst[x * 4 + 2] = p[0];
            dst[x * 4 + 3] = (bpp == 32 && has_alpha) ? p[3] : 255;
        }
    }
    *out = rgba;
    *ow = w;
    *oh = h;
    return true;
}

/* --- capture --------------------------------------------------------- */

void cv_capture_force(cv_capture *c) { c->last_seq = 0; }

void cv_capture_sync(cv_capture *c) { c->last_seq = GetClipboardSequenceNumber(); }

void cv_capture_copy(const char *text) {
    if (!text) return;
    int n = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    if (n <= 0) return;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)n * sizeof(wchar_t));
    if (!mem) return;
    wchar_t *w = GlobalLock(mem);
    if (!w) {
        GlobalFree(mem);
        return;
    }
    MultiByteToWideChar(CP_UTF8, 0, text, -1, w, n);
    GlobalUnlock(mem);
    if (OpenClipboard(NULL)) {
        EmptyClipboard();
        SetClipboardData(CF_UNICODETEXT, mem);
        CloseClipboard();
    } else {
        GlobalFree(mem);
    }
}

static void push_files(cv_store *s, const char *source, int *added) {
    HDROP drop = (HDROP)GetClipboardData(CF_HDROP);
    if (!drop) return;
    UINT count = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
    if (!count) return;

    size_t cap = 4096 + (size_t)count * 512;
    char *buf = malloc(cap);
    if (!buf) return;
    size_t w = 0;
    for (UINT i = 0; i < count && w + 512 < cap; i++) {
        wchar_t path[512];
        if (!DragQueryFileW(drop, i, path, 512)) continue;
        char utf8[1536];
        utf8_from_wide(path, utf8, sizeof utf8);
        w += (size_t)snprintf(buf + w, cap - w, "%s%s", w ? "\n" : "", utf8);
    }
    if (w) {
        cv_item *it = cv_store_push_text(s, buf, (uint32_t)w, source, CV_FILE, NULL);
        if (it) (*added)++;
    }
    free(buf);
}

int cv_capture_poll(cv_capture *c, cv_store *s, bool want_images) {
    uint32_t seq = GetClipboardSequenceNumber();
    if (seq == c->last_seq) return 0;
    c->last_seq = seq;
    if (c->skip_once) {
        c->skip_once = false;
        return 0;
    }
    if (!OpenClipboard(NULL)) return 0;

    int added = 0;
    char source[64];
    read_source(source, sizeof source);

    if (IsClipboardFormatAvailable(CF_HDROP)) {
        push_files(s, source, &added);
    } else if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        wchar_t *w = h ? GlobalLock(h) : NULL;
        if (w) {
            int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
            if (n > 1) {
                char *buf = malloc((size_t)n);
                if (buf) {
                    WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, n, NULL, NULL);
                    uint32_t len = (uint32_t)(n - 1);
                    if (len > CV_TEXT_MAX) { /* cut on a character boundary */
                        len = CV_TEXT_MAX;
                        while (len > 0 && ((unsigned char)buf[len] & 0xC0) == 0x80) len--;
                        buf[len] = 0;
                    }
                    bool blank = true;
                    for (uint32_t i = 0; i < len; i++)
                        if (!isspace((unsigned char)buf[i])) {
                            blank = false;
                            break;
                        }
                    if (!blank) {
                        cv_item *it = cv_store_push_text(s, buf, len, source, cv_classify(buf, len), NULL);
                        if (it) added++;
                    }
                    free(buf);
                }
            }
            GlobalUnlock(h);
        }
    } else if (want_images && IsClipboardFormatAvailable(CF_DIB)) {
        HANDLE h = GetClipboardData(CF_DIB);
        SIZE_T size = h ? GlobalSize(h) : 0;
        void *dib = h ? GlobalLock(h) : NULL;
        if (dib && size) {
            uint8_t *rgba = NULL;
            int w = 0, h2 = 0;
            if (dib_to_rgba(dib, size, &rgba, &w, &h2)) {
                int tw = 0, th = 0;
                uint8_t *thumb = make_thumbnail(rgba, w, h2, &tw, &th);
                if (thumb) {
                    cv_item *it = cv_store_push_image(s, thumb, tw, th, (uint32_t)((size_t)tw * th * 4),
                                                      source, w, h2);
                    if (it) added++;
                    free(thumb);
                }
                free(rgba);
            }
            GlobalUnlock(h);
        }
    }

    CloseClipboard();
    return added;
}
