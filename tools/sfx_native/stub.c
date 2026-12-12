/*
 * SlexionTools 单文件安装包 —— 最小 Win32 解压壳（无第三方、无外部 CAB）
 * ---------------------------------------------------------------------------
 * 交付物是**唯一一个 exe**，构造方式与 D:\Project\Chromium\dist 的自解压一致：
 *
 *      [ stub.exe 本体 ][ 载荷 blob ][ 32 字节 trailer ]
 *
 *   trailer（文件最后 32 字节，小端）：
 *      @+0   char[8]  "SXOVERL1"
 *      @+8   u64      blob 起始偏移（= stub 映像长度）
 *      @+16  u64      blob 长度
 *      @+24  char[8]  "SXOVERLN"
 *
 *   运行期靠 GetModuleFileNameW 打开自身、读尾部 trailer 定位 blob，
 *   所以不依赖资源段、不依赖任何外部 .cab / .dll；把 exe 改名、移动、
 *   从任意目录启动都能工作。
 *
 * 载荷容器格式（自行定义，小端）：
 *      @0   char  magic[8]   "SXPKG4\0\0"
 *      @8   u32   count      文件数
 *      @12  u32   dataOff    第一条压缩流的偏移
 *      @16  u32   tableCrc   CRC32(表区 [24, dataOff))
 *      @20  u32   format      4 = XPRESS_HUFF
 *      @24  ...   表项 × count：
 *                  u16 nameLen
 *                  u8  name[nameLen]   UTF-8，'/' 分隔
 *                  u32 rawSize         解压后字节数
 *                  u32 compSize        XPRESS_HUFF 压缩块长度
 *                  u32 crc32           解压后内容的 CRC32
 *       @dataOff ...  各文件的 XPRESS_HUFF 压缩块，按表项顺序首尾相接
 *
 * 运行流程：
 *   1. 自身 exe 尾部 trailer -> 读入 blob -> 校验 magic / 表区 CRC
 *   2. 逐个表项：ntdll!RtlDecompressBuffer 解压 -> 校验 CRC32 -> 落盘到
 *      %TEMP%\SlexionSetup_<pid>_<tick>\（自动建子目录）
 *   3. 启动 SlexionToolsSetup.exe 并等待退出，随后递归删除临时目录
 *
 * 参数：'--xxx' 形式原样透传；'/xxx'（Inno 风格）与含 "silent" 的参数不透传，
 *       含 "silent" 或 "/S" 时不显示进度窗口（供自动化验证）。
 *
 * 仅依赖 Windows 自带 DLL：kernel32 / user32 / comctl32 / shell32 / ntdll
 */

#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdarg.h>
#include <wchar.h>

#define PAYLOAD_MAGIC   "SXPKG5"
#define TRAILER_MAGIC   "SXOVERL1"
#define TRAILER_END     "SXOVERLN"
#define TRAILER_SIZE    32
#define INNER_EXE_NAME L"SlexionToolsSetup.exe"
#define WND_CLASS      L"SlexionSetupStubWnd"

typedef struct {
    HWND  hwnd;
    HWND  hBar;
    HWND  hText;
    UINT  total;
    UINT  done;
    BOOL  ui;
} UICtx;

typedef struct {
    const BYTE *data;
    DWORD       size;
    DWORD       count;
    DWORD       dataOff;
    BYTE       *owned;   /* 非 NULL 表示 data 是堆内存，用完要释放 */
} Payload;

static BOOL g_silent = FALSE;

/* ------------------------------------------------------------------ 诊断 */

/* 始终追加写 %TEMP%\SlexionSetup_stub.log；静默模式下绝不弹框，
   否则自动化验证会被一个没人点的对话框卡死。 */
static void diag(const WCHAR *fmt, ...)
{
    WCHAR tmp[MAX_PATH];
    WCHAR path[MAX_PATH * 2];
    WCHAR line[1024];
    char  utf8[4096];
    va_list ap;
    HANDLE f;
    DWORD wrote = 0;
    int n;

    va_start(ap, fmt);
    wvsprintfW(line, fmt, ap);
    va_end(ap);

    if (!GetTempPathW(MAX_PATH, tmp)) return;
    wsprintfW(path, L"%sSlexionSetup_stub.log", tmp);

    n = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8) - 1, NULL, NULL);
    if (n <= 1) return;

    f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    SetFilePointer(f, 0, NULL, FILE_END);
    WriteFile(f, utf8, (DWORD)(n - 1), &wrote, NULL);
    CloseHandle(f);
}

static void show_error(LPCWSTR msg)
{
    diag(L"[ERR] %s\r\n", msg);
    if (g_silent) return;   /* 静默模式不阻塞 */
    MessageBoxW(NULL, msg, L"Slexion Tools \u5b89\u88c5\u7a0b\u5e8f",
                MB_ICONERROR | MB_OK);
}

/* -------------------------------------------------------------- CRC32 */

static DWORD g_crcTab[256];
static BOOL  g_crcReady = FALSE;

static void crc_init(void)
{
    DWORD i, j, c;
    for (i = 0; i < 256; i++) {
        c = i;
        for (j = 0; j < 8; j++)
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        g_crcTab[i] = c;
    }
    g_crcReady = TRUE;
}

static DWORD crc32_calc(const BYTE *p, DWORD n)
{
    DWORD c = 0xFFFFFFFFu;
    DWORD i;
    if (!g_crcReady) crc_init();
    for (i = 0; i < n; i++)
        c = g_crcTab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* ------------------------------------------------ 系统解压（ntdll） */
/* 载荷用 XPRESS_HUFF（COMPRESSION_FORMAT_XPRESS_HUFF = 4）压缩，
   这是 Windows 自带的 WIM / CompactOS 压缩格式，解压由
   ntdll!RtlDecompressBufferEx 完成。
   好处：壳里没有一行自己实现的解码器，不需要任何外部 DLL / CAB / 第三方库。 */

#define COMPRESSION_FORMAT_XPRESS_HUFF 4
#define NT_WS_SIZE                     (1u << 20)   /* 实测只需 ~5 KB，给足余量 */

typedef LONG (WINAPI *PFN_RtlDecompressBufferEx)(USHORT, PUCHAR, ULONG,
                                                 PUCHAR, ULONG, PULONG, PVOID);

static PFN_RtlDecompressBufferEx g_nt_decompress = NULL;
static void *g_nt_ws = NULL;

static BOOL nt_init(void)
{
    HMODULE h = LoadLibraryW(L"ntdll.dll");
    if (!h) {
        diag(L"[ERR] LoadLibrary(ntdll) err=%lu\r\n", (unsigned long)GetLastError());
        return FALSE;
    }
    g_nt_decompress = (PFN_RtlDecompressBufferEx)(void *)
                      GetProcAddress(h, "RtlDecompressBufferEx");
    if (!g_nt_decompress) {
        diag(L"[ERR] RtlDecompressBufferEx not found\r\n");
        return FALSE;
    }
    g_nt_ws = HeapAlloc(GetProcessHeap(), 0, NT_WS_SIZE);
    if (!g_nt_ws) {
        diag(L"[ERR] workspace alloc failed\r\n");
        return FALSE;
    }
    return TRUE;
}

/* 解压一个 XPRESS_HUFF 块；必须恰好解出 dstLen 字节 */
static BOOL decode_blob(const BYTE *src, DWORD srcLen, BYTE *dst, DWORD dstLen)
{
    ULONG got = 0;
    LONG  st;

    if (!g_nt_decompress || !g_nt_ws) return FALSE;
    if (dstLen == 0) return srcLen == 0;
    st = g_nt_decompress(COMPRESSION_FORMAT_XPRESS_HUFF, dst, dstLen,
                         (PUCHAR)(void *)src, srcLen, &got, g_nt_ws);
    if (st != 0 || got != dstLen) {
        diag(L"[ERR] RtlDecompressBufferEx st=0x%08lx got=%lu want=%lu\r\n",
             (unsigned long)st, (unsigned long)got, (unsigned long)dstLen);
        return FALSE;
    }
    return TRUE;
}

/* ------------------------------------------------------------ 进度窗口 */

static void ui_pump(UICtx *c)
{
    MSG m;
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    (void)c;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CTLCOLORSTATIC:
        SetBkColor((HDC)wp, RGB(18, 18, 24));
        SetTextColor((HDC)wp, RGB(225, 225, 235));
        return (LRESULT)GetStockObject(BLACK_BRUSH);
    case WM_ERASEBKGND: {
        RECT rc;
        HBRUSH b = CreateSolidBrush(RGB(18, 18, 24));
        GetClientRect(hwnd, &rc);
        FillRect((HDC)wp, &rc, b);
        DeleteObject(b);
        return 1;
    }
    case WM_CLOSE:
        return 0;   /* 解包期间不允许关闭 */
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL ui_init(UICtx *c, UINT total)
{
    WNDCLASSEXW wc;
    RECT wr;
    INITCOMMONCONTROLSEX icc;
    int w = 420, h = 132;

    c->total = total ? total : 1;
    c->done  = 0;
    c->ui    = FALSE;

    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = GetModuleHandleW(NULL);
    wc.hCursor       = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(18, 18, 24));
    wc.lpszClassName = WND_CLASS;
    wc.hIcon         = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    wc.hIconSm       = wc.hIcon;
    RegisterClassExW(&wc);

    wr.left = 0; wr.top = 0; wr.right = w; wr.bottom = h;
    AdjustWindowRectEx(&wr, WS_OVERLAPPED | WS_CAPTION, FALSE, 0);

    c->hwnd = CreateWindowExW(WS_EX_APPWINDOW, WND_CLASS,
                              L"Slexion Tools \u5b89\u88c5\u7a0b\u5e8f",
                              WS_OVERLAPPED | WS_CAPTION,
                              CW_USEDEFAULT, CW_USEDEFAULT,
                              wr.right - wr.left, wr.bottom - wr.top,
                              NULL, NULL, wc.hInstance, NULL);
    if (!c->hwnd) return FALSE;

    c->hText = CreateWindowExW(0, L"STATIC",
                               L"\u6b63\u5728\u51c6\u5907\u5b89\u88c5\u6587\u4ef6\u2026",
                               WS_CHILD | WS_VISIBLE | SS_LEFT,
                               20, 18, w - 40, 22,
                               c->hwnd, NULL, wc.hInstance, NULL);

    c->hBar = CreateWindowExW(0, PROGRESS_CLASSW, NULL,
                              WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                              20, 52, w - 40, 18,
                              c->hwnd, NULL, wc.hInstance, NULL);
    SendMessageW(c->hBar, PBM_SETRANGE32, 0, (LPARAM)c->total);
    SendMessageW(c->hBar, PBM_SETPOS, 0, 0);

    CreateWindowExW(0, L"STATIC",
                    L"\u6b63\u5728\u89e3\u5305\uff0c\u8bf7\u52ff\u5173\u95ed\u6b64\u7a97\u53e3",
                    WS_CHILD | WS_VISIBLE | SS_LEFT,
                    20, 84, w - 40, 20,
                    c->hwnd, NULL, wc.hInstance, NULL);

    ShowWindow(c->hwnd, SW_SHOW);
    UpdateWindow(c->hwnd);
    ui_pump(c);
    c->ui = TRUE;
    return TRUE;
}

static void ui_step(UICtx *c)
{
    c->done++;
    if (c->done > c->total) c->total = c->done;
    if (!c->ui) return;
    SendMessageW(c->hBar, PBM_SETRANGE32, 0, (LPARAM)c->total);
    SendMessageW(c->hBar, PBM_SETPOS, (WPARAM)c->done, 0);
    ui_pump(c);
}

static void ui_status(UICtx *c, LPCWSTR text)
{
    if (!c->ui || !c->hText) return;
    SetWindowTextW(c->hText, text);
    ui_pump(c);
}

static void ui_close(UICtx *c)
{
    if (c->ui && c->hwnd) {
        DestroyWindow(c->hwnd);
        c->hwnd = NULL;
        c->ui = FALSE;
    }
}

/* -------------------------------------------------------------- 命令行 */

static BOOL has_silent_flag(void)
{
    int argc = 0, i;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL silent = FALSE;
    if (!argv) return FALSE;
    for (i = 1; i < argc; i++) {
        if (lstrcmpiW(argv[i], L"/S") == 0) { silent = TRUE; break; }
        if (wcsstr(argv[i], L"silent") || wcsstr(argv[i], L"SILENT")) {
            silent = TRUE;
            break;
        }
    }
    LocalFree(argv);
    return silent;
}

/* 内层用 QCommandLineParser::process()，遇未知选项会直接 exit(1)，
   所以 Inno 风格（'/' 开头）参数一律丢弃，只保留 '--xxx'。 */
static void build_inner_args(WCHAR *out, size_t cap)
{
    int argc = 0, i;
    size_t len = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    out[0] = L'\0';
    if (!argv) return;

    for (i = 1; i < argc; i++) {
        size_t need;
        /* '/' 开头的是 Inno 风格开关，内层 QCommandLineParser 会当成未知选项
           exit(1)，必须丢弃；'--silent' 等内层认识的参数要原样转发。 */
        if (argv[i][0] == L'/') continue;
        need = wcslen(argv[i]) + 4;
        if (len + need >= cap) break;
        if (len) out[len++] = L' ';
        out[len++] = L'"';
        wcscpy(out + len, argv[i]);
        len += wcslen(argv[i]);
        out[len++] = L'"';
        out[len] = L'\0';
    }

    LocalFree(argv);
}

/* ------------------------------------------------------------ 载荷解析 */

static void payload_close(Payload *pl)
{
    if (pl->owned) {
        HeapFree(GetProcessHeap(), 0, pl->owned);
        pl->owned = NULL;
    }
    pl->data = NULL;
    pl->size = 0;
}

static BOOL read_exact(HANDLE f, BYTE *dst, DWORD len)
{
    DWORD off = 0;
    while (off < len) {
        DWORD got = 0;
        if (!ReadFile(f, dst + off, len - off, &got, NULL) || got == 0)
            return FALSE;
        off += got;
    }
    return TRUE;
}

/* 打开自身 exe，用尾部 32 字节 trailer 定位追加的载荷并整块读入内存。
   这是 Chromium/dist 那套自解压的同一做法：不依赖资源段，也没有外部文件。 */
static BOOL payload_from_overlay(Payload *pl)
{
    WCHAR         path[MAX_PATH * 2];
    HANDLE        f;
    LARGE_INTEGER fsz, pos;
    BYTE          tr[TRAILER_SIZE];
    BYTE         *buf = NULL;
    ULONGLONG     total, off, blobSize;

    if (!GetModuleFileNameW(NULL, path, MAX_PATH * 2)) {
        diag(L"[ERR] GetModuleFileName err=%lu\r\n", (unsigned long)GetLastError());
        return FALSE;
    }

    f = CreateFileW(path, GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        diag(L"[ERR] open self err=%lu path=%s\r\n",
             (unsigned long)GetLastError(), path);
        return FALSE;
    }

    if (!GetFileSizeEx(f, &fsz)) {
        diag(L"[ERR] GetFileSizeEx err=%lu\r\n", (unsigned long)GetLastError());
        CloseHandle(f);
        return FALSE;
    }
    total = (ULONGLONG)fsz.QuadPart;
    if (total < (ULONGLONG)(TRAILER_SIZE + 24)) {
        diag(L"[ERR] file too small: %lu bytes (no payload appended)\r\n",
             (unsigned long)total);
        CloseHandle(f);
        return FALSE;
    }

    pos.QuadPart = (LONGLONG)(total - TRAILER_SIZE);
    if (!SetFilePointerEx(f, pos, NULL, FILE_BEGIN) ||
        !read_exact(f, tr, TRAILER_SIZE)) {
        diag(L"[ERR] read trailer err=%lu\r\n", (unsigned long)GetLastError());
        CloseHandle(f);
        return FALSE;
    }
    if (memcmp(tr, TRAILER_MAGIC, 8) != 0 || memcmp(tr + 24, TRAILER_END, 8) != 0) {
        diag(L"[ERR] trailer magic mismatch (file was truncated or repacked)\r\n");
        CloseHandle(f);
        return FALSE;
    }

    CopyMemory(&off, tr + 8, 8);
    CopyMemory(&blobSize, tr + 16, 8);
    if (blobSize < 24 || blobSize > 0x7FFFFFFFu ||
        off < 1024 || off + blobSize + TRAILER_SIZE != total) {
        diag(L"[ERR] bad trailer off=%lu size=%lu total=%lu\r\n",
             (unsigned long)off, (unsigned long)blobSize, (unsigned long)total);
        CloseHandle(f);
        return FALSE;
    }

    buf = (BYTE *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)blobSize);
    if (!buf) {
        diag(L"[ERR] payload alloc %lu bytes failed\r\n", (unsigned long)blobSize);
        CloseHandle(f);
        return FALSE;
    }

    pos.QuadPart = (LONGLONG)off;
    if (!SetFilePointerEx(f, pos, NULL, FILE_BEGIN) ||
        !read_exact(f, buf, (DWORD)blobSize)) {
        diag(L"[ERR] read payload err=%lu\r\n", (unsigned long)GetLastError());
        HeapFree(GetProcessHeap(), 0, buf);
        CloseHandle(f);
        return FALSE;
    }
    CloseHandle(f);

    pl->data  = buf;
    pl->size  = (DWORD)blobSize;
    pl->owned = buf;

    diag(L"[1] overlay payload %lu bytes at %lu (file %lu)\r\n",
         (unsigned long)blobSize, (unsigned long)off, (unsigned long)total);
    return TRUE;
}

static BOOL payload_open(Payload *pl)
{
    DWORD tableCrc, got;

    ZeroMemory(pl, sizeof(*pl));

    if (!payload_from_overlay(pl)) {
        diag(L"[ERR] no embedded payload\r\n");
        return FALSE;
    }

    if (pl->size < 24 || memcmp(pl->data, PAYLOAD_MAGIC, 6) != 0) {
        diag(L"[ERR] payload magic mismatch\r\n");
        payload_close(pl);
        return FALSE;
    }

    pl->count   = *(const DWORD *)(pl->data + 8);
    pl->dataOff = *(const DWORD *)(pl->data + 12);
    tableCrc    = *(const DWORD *)(pl->data + 16);

    if (*(const DWORD *)(pl->data + 20) != COMPRESSION_FORMAT_XPRESS_HUFF) {
        diag(L"[ERR] payload format %lu unsupported\r\n",
             (unsigned long)*(const DWORD *)(pl->data + 20));
        payload_close(pl);
        return FALSE;
    }

    if (pl->dataOff < 24 || pl->dataOff > pl->size) {
        diag(L"[ERR] bad dataOff=%lu size=%lu\r\n",
             (unsigned long)pl->dataOff, (unsigned long)pl->size);
        payload_close(pl);
        return FALSE;
    }

    got = crc32_calc(pl->data + 24, pl->dataOff - 24);
    if (got != tableCrc) {
        diag(L"[ERR] table crc %08lx != %08lx\r\n",
             (unsigned long)got, (unsigned long)tableCrc);
        payload_close(pl);
        return FALSE;
    }

    diag(L"[1] payload %lu bytes, %lu files, dataOff=%lu\r\n",
         (unsigned long)pl->size, (unsigned long)pl->count,
         (unsigned long)pl->dataOff);
    return TRUE;
}

/* 逐级创建相对路径里的子目录（"platforms\\qwindows.dll" -> 建 platforms） */
static void ensure_parent_dirs(LPCWSTR base, LPCWSTR rel)
{
    WCHAR buf[MAX_PATH * 2];
    int i;

    wsprintfW(buf, L"%s\\%s", base, rel);
    for (i = 0; buf[i]; i++) {
        if (buf[i] == L'\\' || buf[i] == L'/') {
            WCHAR save = buf[i];
            buf[i] = L'\0';
            if (buf[0]) CreateDirectoryW(buf, NULL);
            buf[i] = save;
        }
    }
}

static BOOL write_all(HANDLE f, const BYTE *data, DWORD len)
{
    DWORD off = 0;
    while (off < len) {
        DWORD wrote = 0;
        if (!WriteFile(f, data + off, len - off, &wrote, NULL) || wrote == 0)
            return FALSE;
        off += wrote;
    }
    return TRUE;
}

/* 解出全部文件；失败时用 *failName 返回出问题的条目名 */
static BOOL extract_all(const Payload *pl, LPCWSTR workDir, UICtx *ui,
                        WCHAR *failName, int failNameCap)
{
    const BYTE *tbl = pl->data + 24;
    DWORD tblSize = pl->dataOff - 24;
    DWORD pos = 0;
    DWORD streamOff = pl->dataOff;
    DWORD i;
    BYTE *buf = NULL;
    DWORD bufCap = 0;

    if (failName && failNameCap > 0) failName[0] = L'\0';

    for (i = 0; i < pl->count; i++) {
        WCHAR rel[MAX_PATH];
        WCHAR full[MAX_PATH * 2];
        DWORD nameLen, rawSize, compSize, crc, got;
        const BYTE *nameUtf8;
        HANDLE f;
        BOOL ok;

        if (pos + 2 > tblSize) goto bad_table;
        nameLen = (DWORD)tbl[pos] | ((DWORD)tbl[pos + 1] << 8);
        pos += 2;
        if (pos + nameLen + 12 > tblSize) goto bad_table;
        nameUtf8 = tbl + pos;
        pos += nameLen;
        rawSize  = *(const DWORD *)(tbl + pos); pos += 4;
        compSize = *(const DWORD *)(tbl + pos); pos += 4;
        crc      = *(const DWORD *)(tbl + pos); pos += 4;

        if (streamOff + compSize > pl->size) goto bad_table;

        if (MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)nameUtf8, (int)nameLen,
                                rel, MAX_PATH - 1) <= 0)
            goto bad_table;
        rel[MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)nameUtf8, (int)nameLen,
                                rel, MAX_PATH - 1)] = L'\0';
        {
            int k;
            for (k = 0; rel[k]; k++)
                if (rel[k] == L'/') rel[k] = L'\\';
        }

        if (rawSize > bufCap) {
            BYTE *nb;
            if (buf) HeapFree(GetProcessHeap(), 0, buf);
            buf = (BYTE *)HeapAlloc(GetProcessHeap(), 0, rawSize ? rawSize : 1);
            if (!buf) { bufCap = 0; goto no_mem; }
            bufCap = rawSize;
        }

        if (rawSize > 0) {
            if (!decode_blob(pl->data + streamOff, compSize, buf, rawSize)) {
                diag(L"[ERR] decompress failed: %s (comp=%lu raw=%lu)\r\n",
                     rel, (unsigned long)compSize, (unsigned long)rawSize);
                if (failName) lstrcpynW(failName, rel, failNameCap);
                return FALSE;
            }
        }

        got = rawSize ? crc32_calc(buf, rawSize) : 0;
        if (rawSize && got != crc) {
            diag(L"[ERR] crc mismatch: %s %08lx != %08lx\r\n",
                 rel, (unsigned long)got, (unsigned long)crc);
            if (failName) lstrcpynW(failName, rel, failNameCap);
            return FALSE;
        }

        ensure_parent_dirs(workDir, rel);
        wsprintfW(full, L"%s\\%s", workDir, rel);

        f = CreateFileW(full, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE) {
            diag(L"[ERR] create %s err=%lu\r\n", full, (unsigned long)GetLastError());
            if (failName) lstrcpynW(failName, rel, failNameCap);
            return FALSE;
        }
        ok = write_all(f, buf, rawSize);
        CloseHandle(f);
        if (!ok) {
            diag(L"[ERR] write %s err=%lu\r\n", full, (unsigned long)GetLastError());
            if (failName) lstrcpynW(failName, rel, failNameCap);
            return FALSE;
        }

        /* 解包出来的 Qt DLL 必须能直接被内层安装器 LoadLibrary，
           这里不需要额外处理；时间戳无所谓。 */
        streamOff += compSize;
        if (ui) ui_step(ui);
    }

    if (buf) HeapFree(GetProcessHeap(), 0, buf);
    return TRUE;

bad_table:
    diag(L"[ERR] payload table corrupt at entry %lu\r\n", (unsigned long)i);
    if (failName) lstrcpynW(failName, L"<table>", failNameCap);
    return FALSE;

no_mem:
    diag(L"[ERR] out of memory, need %lu bytes\r\n", (unsigned long)bufCap);
    return FALSE;
}

static void remove_tree(LPCWSTR dir)
{
    WCHAR buf[MAX_PATH * 2];
    SHFILEOPSTRUCTW op;

    lstrcpynW(buf, dir, MAX_PATH * 2 - 2);
    buf[lstrlenW(buf) + 1] = L'\0';   /* 双 NUL 结尾 */

    ZeroMemory(&op, sizeof(op));
    op.wFunc  = FO_DELETE;
    op.pFrom  = buf;
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT | FOF_NOCONFIRMMKDIR;
    SHFileOperationW(&op);
}

/* ------------------------------------------------------------ 主流程 */

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR lpCmd, int nShow)
{
    Payload pl;
    UICtx   ui;
    WCHAR   tmpRoot[MAX_PATH];
    WCHAR   workDir[MAX_PATH * 2];
    WCHAR   exePath[MAX_PATH * 2];
    WCHAR   cmdLine[32768];
    WCHAR   failName[MAX_PATH];
    DWORD   exitCode = 1;

    (void)hInst; (void)hPrev; (void)lpCmd; (void)nShow;

    g_silent = has_silent_flag();
    diag(L"\r\n===== stub start silent=%d =====\r\n", g_silent);
    diag(L"[0] cmdline=%s\r\n", GetCommandLineW());

    if (!nt_init()) {
        show_error(L"系统缺少必需的解压能力（ntdll）。");
        return 9;
    }

    if (!payload_open(&pl)) {
        show_error(L"\u5b89\u88c5\u5305\u635f\u574f\uff1a\u672a\u627e\u5230\u5185\u5d4c\u6570\u636e\uff08\u8bf7\u91cd\u65b0\u4e0b\u8f7d\uff09\u3002");
        return 2;
    }

    if (!GetTempPathW(MAX_PATH, tmpRoot)) {
        show_error(L"\u65e0\u6cd5\u83b7\u53d6\u4e34\u65f6\u76ee\u5f55\u3002");
        return 3;
    }

    wsprintfW(workDir, L"%sSlexionSetup_%lu_%lu", tmpRoot,
              (unsigned long)GetCurrentProcessId(), (unsigned long)GetTickCount());
    if (!CreateDirectoryW(workDir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        show_error(L"\u65e0\u6cd5\u521b\u5efa\u4e34\u65f6\u76ee\u5f55\u3002");
        return 4;
    }
    diag(L"[2] workdir=%s\r\n", workDir);

    ZeroMemory(&ui, sizeof(ui));
    if (!g_silent && ui_init(&ui, pl.count))
        ui_status(&ui, L"\u6b63\u5728\u89e3\u5305\u5b89\u88c5\u6587\u4ef6\u2026");

    if (!extract_all(&pl, workDir, &ui, failName, MAX_PATH)) {
        WCHAR msg[512];
        ui_close(&ui);
        remove_tree(workDir);
        if (failName[0])
            wsprintfW(msg, L"\u89e3\u5305\u5931\u8d25\uff08%s\uff09\uff0c\u8bf7\u91cd\u65b0\u4e0b\u8f7d\u5b89\u88c5\u5305\u3002",
                      failName);
        else
            lstrcpynW(msg, L"\u89e3\u5305\u5931\u8d25\uff1a\u5185\u5b58\u4e0d\u8db3\u3002", 512);
        show_error(msg);
        return 5;
    }
    diag(L"[3] extracted %u files\r\n", ui.done);

    wsprintfW(exePath, L"%s\\%s", workDir, INNER_EXE_NAME);
    if (GetFileAttributesW(exePath) == INVALID_FILE_ATTRIBUTES) {
        ui_close(&ui);
        remove_tree(workDir);
        show_error(L"\u89e3\u5305\u540e\u672a\u627e\u5230 SlexionToolsSetup.exe\u3002");
        return 7;
    }

    ui_status(&ui, L"\u6b63\u5728\u542f\u52a8\u5b89\u88c5\u7a0b\u5e8f\u2026");

    {
        WCHAR innerArgs[32768];
        build_inner_args(innerArgs, 32768);
        if (innerArgs[0])
            wsprintfW(cmdLine, L"\"%s\" %s", exePath, innerArgs);
        else
            wsprintfW(cmdLine, L"\"%s\"", exePath);
    }

    {
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof(si));
        ZeroMemory(&pi, sizeof(pi));
        si.cb = sizeof(si);

        diag(L"[4] launching inner installer\r\n");

        if (!CreateProcessW(exePath, cmdLine, NULL, NULL, FALSE, 0, NULL,
                            workDir, &si, &pi)) {
            WCHAR err[256];
            wsprintfW(err, L"\u65e0\u6cd5\u542f\u52a8\u5b89\u88c5\u7a0b\u5e8f\uff08\u9519\u8bef\u7801 %lu\uff09\u3002",
                      (unsigned long)GetLastError());
            ui_close(&ui);
            remove_tree(workDir);
            show_error(err);
            return 8;
        }

        ui_close(&ui);

        WaitForSingleObject(pi.hProcess, INFINITE);
        if (!GetExitCodeProcess(pi.hProcess, &exitCode))
            exitCode = 1;
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }

    /* 清理临时目录。
       注意：内层支持「以管理员身份重新启动」，那会再拉起一个实例继续读同目录的
       文件。它的映像被映射着时删除会失败，所以按“占用则等”处理，最多重试 10 次；
       仍清不掉就留着（宁可再生垃圾，也不能删掉正在用的文件）。 */
    {
        int attempt;
        for (attempt = 0; attempt < 10; attempt++) {
            remove_tree(workDir);
            if (GetFileAttributesW(workDir) == INVALID_FILE_ATTRIBUTES) break;
            Sleep(1000);
        }
        if (GetFileAttributesW(workDir) != INVALID_FILE_ATTRIBUTES)
            diag(L"[5] workdir still in use, left behind: %s\r\n", workDir);
    }

    diag(L"[6] done exit=%lu\r\n", (unsigned long)exitCode);
    payload_close(&pl);
    return (int)exitCode;
}
