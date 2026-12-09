#include "fsutil.h"

#include <cstdarg>

namespace vexel {

std::string narrow(const std::wstring &w) {
    if (w.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring widen(const std::string &s) {
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

static std::mutex g_log_mutex;

void log(const char *fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lock(g_log_mutex);
    OutputDebugStringA(buf);
    OutputDebugStringA("\n");
    static std::wstring path;
    if (path.empty())
        path = fsx::join(fsx::local_dir(), L"vexel.log");
    HANDLE h = CreateFile2FromAppW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, OPEN_ALWAYS, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD w = 0;
        WriteFile(h, buf, (DWORD)strlen(buf), &w, nullptr);
        WriteFile(h, "\r\n", 2, &w, nullptr);
        CloseHandle(h);
    }
}

} // namespace vexel

namespace vexel::fsx {

bool exists(const std::wstring &path) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    return GetFileAttributesExFromAppW(path.c_str(), GetFileExInfoStandard, &d) != 0;
}

bool is_dir(const std::wstring &path) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExFromAppW(path.c_str(), GetFileExInfoStandard, &d))
        return false;
    return (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool make_dirs(const std::wstring &path) {
    if (path.empty())
        return false;
    if (is_dir(path))
        return true;
    std::wstring p = parent(path);
    if (!p.empty() && p != path && p.size() > 3)
        make_dirs(p);
    return CreateDirectoryFromAppW(path.c_str(), nullptr) != 0 || is_dir(path);
}

bool read_file(const std::wstring &path, std::vector<uint8_t> &out) {
    HANDLE h = CreateFile2FromAppW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    out.resize((size_t)size.QuadPart);
    size_t done = 0;
    while (done < out.size()) {
        DWORD chunk = (DWORD)std::min<size_t>(out.size() - done, 64u << 20);
        DWORD got = 0;
        if (!ReadFile(h, out.data() + done, chunk, &got, nullptr) || got == 0)
            break;
        done += got;
    }
    CloseHandle(h);
    out.resize(done);
    return true;
}

bool write_file(const std::wstring &path, const void *data, size_t size) {
    make_dirs(parent(path));
    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFile2FromAppW(tmp.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    const uint8_t *p = (const uint8_t *)data;
    size_t done = 0;
    bool ok = true;
    while (done < size) {
        DWORD chunk = (DWORD)std::min<size_t>(size - done, 64u << 20);
        DWORD w = 0;
        if (!WriteFile(h, p + done, chunk, &w, nullptr)) {
            ok = false;
            break;
        }
        done += w;
    }
    CloseHandle(h);
    if (!ok) {
        DeleteFileFromAppW(tmp.c_str());
        return false;
    }
    DeleteFileFromAppW(path.c_str());
    return MoveFileFromAppW(tmp.c_str(), path.c_str()) != 0;
}

bool write_text(const std::wstring &path, const std::string &text) {
    return write_file(path, text.data(), text.size());
}

std::string read_text(const std::wstring &path) {
    std::vector<uint8_t> d;
    if (!read_file(path, d))
        return {};
    return std::string(d.begin(), d.end());
}

std::vector<Entry> list_dir(const std::wstring &path) {
    std::vector<Entry> out;
    WIN32_FIND_DATAW fd{};
    std::wstring pattern = join(path, L"*");
    HANDLE h = FindFirstFileExFromAppW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE)
        return out;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
            continue;
        Entry e;
        e.name = fd.cFileName;
        e.is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e.size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        out.push_back(std::move(e));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return lower(a.name) < lower(b.name); });
    return out;
}

bool remove_file(const std::wstring &path) {
    return DeleteFileFromAppW(path.c_str()) != 0;
}

bool rename_path(const std::wstring &from, const std::wstring &to) {
    return MoveFileFromAppW(from.c_str(), to.c_str()) != 0;
}

std::wstring join(const std::wstring &a, const std::wstring &b) {
    if (a.empty())
        return b;
    if (a.back() == L'\\' || a.back() == L'/')
        return a + b;
    return a + L"\\" + b;
}

std::wstring parent(const std::wstring &p) {
    size_t i = p.find_last_of(L"\\/");
    if (i == std::wstring::npos)
        return {};
    if (i == 2 && p.size() > 1 && p[1] == L':')
        return p.substr(0, 3);
    return p.substr(0, i);
}

std::wstring filename(const std::wstring &p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(i + 1);
}

std::wstring lower(std::wstring s) {
    for (auto &c : s)
        c = (wchar_t)towlower(c);
    return s;
}

std::wstring extension_lower(const std::wstring &p) {
    std::wstring f = filename(p);
    size_t i = f.find_last_of(L'.');
    return i == std::wstring::npos ? L"" : lower(f.substr(i));
}

std::wstring install_dir() {
    static std::wstring d = std::wstring(winrt::Windows::ApplicationModel::Package::Current().InstalledLocation().Path());
    return d;
}

std::wstring local_dir() {
    static std::wstring d = std::wstring(winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path());
    return d;
}

std::wstring cache_dir() {
    static std::wstring d = std::wstring(winrt::Windows::Storage::ApplicationData::Current().LocalCacheFolder().Path());
    return d;
}

std::vector<std::wstring> removable_roots() {
    std::vector<std::wstring> out;
    // USB drives on Xbox start at E:. D: is internal development storage, so it goes last.
    for (wchar_t c = L'E'; c <= L'Z'; ++c) {
        std::wstring root = std::wstring(1, c) + L":\\";
        if (is_dir(root))
            out.push_back(root);
    }
    if (is_dir(L"D:\\"))
        out.push_back(L"D:\\");
    return out;
}

} // namespace vexel::fsx
