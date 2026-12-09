#pragma once
#include "pch.h"

namespace vexel::fsx {

struct Entry {
    std::wstring name;
    bool is_dir = false;
    uint64_t size = 0;
};

// All paths are absolute Windows paths. These use the *FromApp APIs so they
// work on USB drives and other locations allowed by broadFileSystemAccess.
bool exists(const std::wstring &path);
bool is_dir(const std::wstring &path);
bool make_dirs(const std::wstring &path);
bool read_file(const std::wstring &path, std::vector<uint8_t> &out);
bool write_file(const std::wstring &path, const void *data, size_t size);
bool write_text(const std::wstring &path, const std::string &text);
std::string read_text(const std::wstring &path);
std::vector<Entry> list_dir(const std::wstring &path);
bool remove_file(const std::wstring &path);
bool rename_path(const std::wstring &from, const std::wstring &to);

std::wstring join(const std::wstring &a, const std::wstring &b);
std::wstring parent(const std::wstring &p);
std::wstring filename(const std::wstring &p);
std::wstring extension_lower(const std::wstring &p);
std::wstring lower(std::wstring s);

// Folders
std::wstring install_dir(); // read-only package folder
std::wstring local_dir();   // app's LocalState
std::wstring cache_dir();   // app's LocalCache
std::vector<std::wstring> removable_roots(); // E:\ F:\ ... that exist

} // namespace vexel::fsx
