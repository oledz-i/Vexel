// File access shim for the Vita3K core on Xbox.
//
// UWP apps can only open files outside their package folders (the USB drive with the
// games, for example) through the *FromApp file functions. The core is regular Win32
// code that calls CreateFileW and friends, so its imports of those functions are
// pointed here, where they are forwarded to the FromApp versions.
#ifdef VEXEL_WITH_CORE

#include <windows.h>
#include <fileapifromapp.h>

#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <wchar.h>

extern "C" {

static HANDLE WINAPI vx_CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE templ) {
    HANDLE h = CreateFileFromAppW(name, access, share, sa, disposition, flags, templ);
    return h;
}

static HANDLE WINAPI vx_CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE templ) {
    wchar_t wide[MAX_PATH * 4];
    if (!MultiByteToWideChar(CP_ACP, 0, name, -1, wide, (int)(sizeof(wide) / sizeof(wide[0])))) {
        SetLastError(ERROR_INVALID_NAME);
        return INVALID_HANDLE_VALUE;
    }
    return CreateFileFromAppW(wide, access, share, sa, disposition, flags, templ);
}

static BOOL WINAPI vx_CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES sa) { return CreateDirectoryFromAppW(path, sa); }
static BOOL WINAPI vx_RemoveDirectoryW(LPCWSTR path) { return RemoveDirectoryFromAppW(path); }
static BOOL WINAPI vx_DeleteFileW(LPCWSTR path) { return DeleteFileFromAppW(path); }
static BOOL WINAPI vx_MoveFileW(LPCWSTR from, LPCWSTR to) { return MoveFileFromAppW(from, to); }

static BOOL WINAPI vx_MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags) {
    if (to && (flags & MOVEFILE_REPLACE_EXISTING))
        DeleteFileFromAppW(to);
    return MoveFileFromAppW(from, to);
}

static BOOL WINAPI vx_CopyFileW(LPCWSTR from, LPCWSTR to, BOOL fail_if_exists) {
    COPYFILE2_EXTENDED_PARAMETERS p{};
    p.dwSize = sizeof(p);
    p.dwCopyFlags = fail_if_exists ? COPY_FILE_FAIL_IF_EXISTS : 0;
    return SUCCEEDED(CopyFile2(from, to, &p)) ? TRUE : CopyFileFromAppW(from, to, fail_if_exists);
}

static DWORD WINAPI vx_GetFileAttributesW(LPCWSTR path) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExFromAppW(path, GetFileExInfoStandard, &d))
        return INVALID_FILE_ATTRIBUTES;
    return d.dwFileAttributes;
}

static BOOL WINAPI vx_GetFileAttributesExW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID info) {
    return GetFileAttributesExFromAppW(path, level, info);
}

static BOOL WINAPI vx_SetFileAttributesW(LPCWSTR path, DWORD attrs) { return SetFileAttributesFromAppW(path, attrs); }

static HANDLE WINAPI vx_FindFirstFileExW(LPCWSTR name, FINDEX_INFO_LEVELS level, LPVOID data, FINDEX_SEARCH_OPS op, LPVOID filter, DWORD flags) {
    return FindFirstFileExFromAppW(name, level, data, op, filter, flags);
}

static HANDLE WINAPI vx_FindFirstFileW(LPCWSTR name, LPWIN32_FIND_DATAW data) {
    return FindFirstFileExFromAppW(name, FindExInfoStandard, data, FindExSearchNameMatch, nullptr, 0);
}

// fopen family: open through CreateFileFromAppW, then wrap the handle in a FILE*
static FILE *vx_open_stream(const wchar_t *path, const wchar_t *mode) {
    if (!path || !mode)
        return nullptr;
    bool plus = wcschr(mode, L'+') != nullptr;
    bool binary = wcschr(mode, L'b') != nullptr;
    DWORD access = 0, disposition = 0;
    int oflag = binary ? _O_BINARY : _O_TEXT;
    switch (mode[0]) {
    case L'r':
        access = GENERIC_READ | (plus ? GENERIC_WRITE : 0);
        disposition = OPEN_EXISTING;
        oflag |= plus ? _O_RDWR : _O_RDONLY;
        break;
    case L'w':
        access = GENERIC_WRITE | (plus ? GENERIC_READ : 0);
        disposition = CREATE_ALWAYS;
        oflag |= plus ? _O_RDWR : _O_WRONLY;
        break;
    case L'a':
        access = FILE_APPEND_DATA | (plus ? GENERIC_READ : 0);
        disposition = OPEN_ALWAYS;
        oflag |= (plus ? _O_RDWR : _O_WRONLY) | _O_APPEND;
        break;
    default:
        errno = EINVAL;
        return nullptr;
    }
    HANDLE h = CreateFileFromAppW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        errno = ENOENT;
        return nullptr;
    }
    int fd = _open_osfhandle((intptr_t)h, oflag);
    if (fd < 0) {
        CloseHandle(h);
        return nullptr;
    }
    FILE *f = _wfdopen(fd, mode);
    if (!f)
        _close(fd);
    return f;
}

static FILE *__cdecl vx_wfopen(const wchar_t *path, const wchar_t *mode) { return vx_open_stream(path, mode); }
static FILE *__cdecl vx_wfsopen(const wchar_t *path, const wchar_t *mode, int) { return vx_open_stream(path, mode); }
static FILE *__cdecl vx_fopen(const char *path, const char *mode) {
    wchar_t wp[MAX_PATH * 4], wm[16];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wp, MAX_PATH * 4) || !MultiByteToWideChar(CP_UTF8, 0, mode, -1, wm, 16))
        return nullptr;
    return vx_open_stream(wp, wm);
}
static errno_t __cdecl vx_wfopen_s(FILE **out, const wchar_t *path, const wchar_t *mode) {
    if (!out)
        return EINVAL;
    *out = vx_open_stream(path, mode);
    return *out ? 0 : ENOENT;
}

// JIT memory (dynarmic): UWP only hands out executable memory through the FromApp
// functions, and only with the codeGeneration capability.
static LPVOID WINAPI vx_VirtualAlloc(LPVOID addr, SIZE_T size, DWORD type, DWORD protect) {
    const bool exec = (protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
    if (!exec)
        return VirtualAllocFromApp(addr, size, type, protect);
    LPVOID p = VirtualAllocFromApp(addr, size, type, PAGE_READWRITE);
    if (p && (type & MEM_COMMIT)) {
        ULONG old = 0;
        if (!VirtualProtectFromApp(p, size, protect, &old))
            VirtualProtectFromApp(p, size, PAGE_EXECUTE_READ, &old);
    }
    return p;
}

static BOOL WINAPI vx_VirtualProtect(LPVOID addr, SIZE_T size, DWORD protect, PDWORD old) {
    ULONG o = 0;
    BOOL ok = VirtualProtectFromApp(addr, size, protect, &o);
    if (old)
        *old = o;
    return ok;
}

// The core's import table entries. Defining them here makes the linker use these
// instead of the ones in kernel32.lib.
void *__imp_CreateFileW = (void *)&vx_CreateFileW;
void *__imp_CreateFileA = (void *)&vx_CreateFileA;
void *__imp_CreateDirectoryW = (void *)&vx_CreateDirectoryW;
void *__imp_RemoveDirectoryW = (void *)&vx_RemoveDirectoryW;
void *__imp_DeleteFileW = (void *)&vx_DeleteFileW;
void *__imp_MoveFileW = (void *)&vx_MoveFileW;
void *__imp_MoveFileExW = (void *)&vx_MoveFileExW;
void *__imp_CopyFileW = (void *)&vx_CopyFileW;
void *__imp_GetFileAttributesW = (void *)&vx_GetFileAttributesW;
void *__imp_GetFileAttributesExW = (void *)&vx_GetFileAttributesExW;
void *__imp_SetFileAttributesW = (void *)&vx_SetFileAttributesW;
void *__imp_FindFirstFileExW = (void *)&vx_FindFirstFileExW;
void *__imp_FindFirstFileW = (void *)&vx_FindFirstFileW;
void *__imp_VirtualAlloc = (void *)&vx_VirtualAlloc;
void *__imp_VirtualProtect = (void *)&vx_VirtualProtect;
void *__imp__wfopen = (void *)&vx_wfopen;
void *__imp__wfsopen = (void *)&vx_wfsopen;
void *__imp_fopen = (void *)&vx_fopen;
void *__imp__wfopen_s = (void *)&vx_wfopen_s;

} // extern "C"

#endif // VEXEL_WITH_CORE

#ifdef VEXEL_WITH_CORE
// Audio format GUIDs the core's audio library expects from ksuser/ksguid
#include <guiddef.h>
extern "C" {
extern const GUID KSDATAFORMAT_SUBTYPE_PCM = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
extern const GUID KSDATAFORMAT_SUBTYPE_IEEE_FLOAT = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
}
#endif

#ifdef VEXEL_WITH_CORE
// ---------------------------------------------------------------------------------------
// Delay-loaded desktop DLLs: if one (or one of its functions) isn't there on this console
// mode, log it and hand back a stub that returns 0 instead of crashing the app.
#include <delayimp.h>
namespace vexel {
void log(const char *fmt, ...);
}

static INT_PTR WINAPI vx_missing_import() {
    return 0;
}

static FARPROC WINAPI vx_delay_failure(unsigned notify, PDelayLoadInfo info) {
    if (notify == dliFailLoadLib) {
        vexel::log("Delay-load: %s isn't available, using stubs", info && info->szDll ? info->szDll : "?");
        // Any module works here: the lookups that follow fail and land in dliFailGetProc
        return (FARPROC)GetModuleHandleW(L"kernel32.dll");
    }
    if (notify == dliFailGetProc) {
        if (info && info->dlp.fImportByName)
            vexel::log("Delay-load: %s!%s missing, stubbed", info->szDll, info->dlp.szProcName);
        return (FARPROC)&vx_missing_import;
    }
    return nullptr;
}

extern "C" const PfnDliHook __pfnDliFailureHook2 = vx_delay_failure;
#endif // VEXEL_WITH_CORE
