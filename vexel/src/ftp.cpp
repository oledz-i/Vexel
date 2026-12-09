// Tiny FTP server for dev builds: grab logs and drop files without the Device Portal.
// Serves two roots: /data (Vexel's data folder) and /local (the app's LocalState, logs live here).
#include "ftp.h"
#include "fsutil.h"
#include "settings.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <winrt/Windows.Networking.h>
#include <winrt/Windows.Networking.Connectivity.h>

namespace vexel::ftp {

static std::atomic<bool> g_running{false};
static SOCKET g_listen = INVALID_SOCKET;
static std::thread g_thread;
static std::string g_address;

static void send_line(SOCKET s, const std::string &line) {
    std::string l = line + "\r\n";
    send(s, l.c_str(), (int)l.size(), 0);
}

static bool recv_line(SOCKET s, std::string &out) {
    out.clear();
    char c;
    while (true) {
        int n = recv(s, &c, 1, 0);
        if (n <= 0)
            return false;
        if (c == '\n')
            break;
        if (c != '\r')
            out += c;
        if (out.size() > 4096)
            return false;
    }
    return true;
}

// Virtual path ("/data/logs/x.log") -> real path. Empty for the root.
static std::wstring real_path(const std::string &vpath) {
    std::string p = vpath;
    std::replace(p.begin(), p.end(), '\\', '/');
    if (p.find("..") != std::string::npos)
        return {};
    auto take = [&](const std::string &prefix, const std::wstring &root) -> std::wstring {
        if (p == prefix)
            return root;
        if (p.rfind(prefix + "/", 0) == 0) {
            std::wstring rest = widen(p.substr(prefix.size() + 1));
            std::replace(rest.begin(), rest.end(), L'/', L'\\');
            return fsx::join(root, rest);
        }
        return {};
    };
    if (auto r = take("/data", paths().data); !r.empty())
        return r;
    if (auto r = take("/local", fsx::local_dir()); !r.empty())
        return r;
    return {};
}

static std::string join_v(const std::string &cwd, const std::string &arg) {
    if (arg.empty())
        return cwd;
    std::string p = arg[0] == '/' ? arg : (cwd == "/" ? "/" + arg : cwd + "/" + arg);
    // normalise "." and ".."
    std::vector<std::string> parts;
    size_t i = 0;
    while (i <= p.size()) {
        size_t j = p.find('/', i);
        if (j == std::string::npos)
            j = p.size();
        std::string seg = p.substr(i, j - i);
        if (seg == "..") {
            if (!parts.empty())
                parts.pop_back();
        } else if (!seg.empty() && seg != ".")
            parts.push_back(seg);
        i = j + 1;
    }
    std::string out;
    for (auto &s : parts)
        out += "/" + s;
    return out.empty() ? "/" : out;
}

static SOCKET open_passive(SOCKET ctrl, uint16_t &port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = INADDR_ANY;
    for (uint16_t p = 50000; p < 50100; ++p) { // Xbox blocks 57344-65535
        a.sin_port = htons(p);
        if (bind(s, (sockaddr *)&a, sizeof(a)) == 0) {
            port = p;
            listen(s, 1);
            return s;
        }
    }
    closesocket(s);
    (void)ctrl;
    return INVALID_SOCKET;
}

static void session(SOCKET c) {
    send_line(c, "220 Vexel FTP (dev build)");
    std::string cwd = "/";
    SOCKET pasv = INVALID_SOCKET;
    std::string rename_from;
    std::string line;
    auto data_conn = [&]() -> SOCKET {
        if (pasv == INVALID_SOCKET)
            return INVALID_SOCKET;
        SOCKET d = accept(pasv, nullptr, nullptr);
        closesocket(pasv);
        pasv = INVALID_SOCKET;
        return d;
    };
    while (g_running && recv_line(c, line)) {
        std::string cmd = line.substr(0, line.find(' '));
        std::string arg = line.size() > cmd.size() + 1 ? line.substr(cmd.size() + 1) : "";
        for (auto &ch : cmd)
            ch = (char)toupper((unsigned char)ch);
        if (cmd == "USER")
            send_line(c, "331 Any password works");
        else if (cmd == "PASS")
            send_line(c, "230 Logged in");
        else if (cmd == "SYST")
            send_line(c, "215 UNIX Type: L8");
        else if (cmd == "FEAT")
            send_line(c, "211 No features");
        else if (cmd == "OPTS")
            send_line(c, "200 OK");
        else if (cmd == "TYPE" || cmd == "MODE" || cmd == "STRU" || cmd == "NOOP")
            send_line(c, "200 OK");
        else if (cmd == "PWD" || cmd == "XPWD")
            send_line(c, "257 \"" + cwd + "\"");
        else if (cmd == "CWD" || cmd == "CDUP") {
            std::string target = cmd == "CDUP" ? join_v(cwd, "..") : join_v(cwd, arg);
            if (target == "/" || fsx::is_dir(real_path(target))) {
                cwd = target;
                send_line(c, "250 OK");
            } else
                send_line(c, "550 No such folder");
        } else if (cmd == "PASV") {
            if (pasv != INVALID_SOCKET)
                closesocket(pasv);
            uint16_t port = 0;
            pasv = open_passive(c, port);
            sockaddr_in local{};
            int len = sizeof(local);
            getsockname(c, (sockaddr *)&local, &len);
            unsigned char *ip = (unsigned char *)&local.sin_addr;
            char buf[96];
            snprintf(buf, sizeof(buf), "227 Entering Passive Mode (%d,%d,%d,%d,%d,%d)", ip[0], ip[1], ip[2], ip[3], port >> 8, port & 0xFF);
            send_line(c, pasv == INVALID_SOCKET ? "425 No data port" : buf);
        } else if (cmd == "LIST" || cmd == "NLST" || cmd == "MLSD") {
            std::string target = (arg.empty() || arg[0] == '-') ? cwd : join_v(cwd, arg);
            send_line(c, "150 Listing");
            SOCKET d = data_conn();
            std::string out;
            if (target == "/") {
                out = cmd == "NLST" ? "data\r\nlocal\r\n" : "drwxr-xr-x 1 vexel vexel 0 Jan 01 00:00 data\r\ndrwxr-xr-x 1 vexel vexel 0 Jan 01 00:00 local\r\n";
            } else {
                for (auto &e : fsx::list_dir(real_path(target))) {
                    std::string name = narrow(e.name);
                    if (cmd == "NLST")
                        out += name + "\r\n";
                    else {
                        char buf[512];
                        snprintf(buf, sizeof(buf), "%s 1 vexel vexel %llu Jan 01 00:00 %s\r\n", e.is_dir ? "drwxr-xr-x" : "-rw-r--r--", (unsigned long long)e.size, name.c_str());
                        out += buf;
                    }
                }
            }
            if (d != INVALID_SOCKET) {
                send(d, out.c_str(), (int)out.size(), 0);
                closesocket(d);
            }
            send_line(c, "226 Done");
        } else if (cmd == "SIZE") {
            WIN32_FILE_ATTRIBUTE_DATA fa{};
            if (GetFileAttributesExFromAppW(real_path(join_v(cwd, arg)).c_str(), GetFileExInfoStandard, &fa))
                send_line(c, "213 " + std::to_string(((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow));
            else
                send_line(c, "550 No such file");
        } else if (cmd == "RETR") {
            std::wstring p = real_path(join_v(cwd, arg));
            HANDLE h = CreateFile2FromAppW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                send_line(c, "550 Can't open");
                continue;
            }
            send_line(c, "150 Sending");
            SOCKET d = data_conn();
            std::vector<char> buf(1 << 20);
            DWORD got = 0;
            while (d != INVALID_SOCKET && ReadFile(h, buf.data(), (DWORD)buf.size(), &got, nullptr) && got > 0)
                if (send(d, buf.data(), (int)got, 0) <= 0)
                    break;
            CloseHandle(h);
            if (d != INVALID_SOCKET)
                closesocket(d);
            send_line(c, "226 Done");
        } else if (cmd == "STOR") {
            std::wstring p = real_path(join_v(cwd, arg));
            if (p.empty()) {
                send_line(c, "550 Pick a folder inside /data or /local");
                continue;
            }
            fsx::make_dirs(fsx::parent(p));
            HANDLE h = CreateFile2FromAppW(p.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                send_line(c, "550 Can't write");
                continue;
            }
            send_line(c, "150 Receiving");
            SOCKET d = data_conn();
            std::vector<char> buf(1 << 20);
            int n;
            while (d != INVALID_SOCKET && (n = recv(d, buf.data(), (int)buf.size(), 0)) > 0) {
                DWORD w = 0;
                WriteFile(h, buf.data(), (DWORD)n, &w, nullptr);
            }
            CloseHandle(h);
            if (d != INVALID_SOCKET)
                closesocket(d);
            send_line(c, "226 Done");
        } else if (cmd == "DELE") {
            send_line(c, fsx::remove_file(real_path(join_v(cwd, arg))) ? "250 Deleted" : "550 Can't delete");
        } else if (cmd == "MKD" || cmd == "XMKD") {
            send_line(c, fsx::make_dirs(real_path(join_v(cwd, arg))) ? "257 Created" : "550 Can't create");
        } else if (cmd == "RMD") {
            send_line(c, RemoveDirectoryFromAppW(real_path(join_v(cwd, arg)).c_str()) ? "250 Removed" : "550 Can't remove");
        } else if (cmd == "RNFR") {
            rename_from = join_v(cwd, arg);
            send_line(c, "350 Ready");
        } else if (cmd == "RNTO") {
            send_line(c, fsx::rename_path(real_path(rename_from), real_path(join_v(cwd, arg))) ? "250 Renamed" : "550 Can't rename");
        } else if (cmd == "QUIT") {
            send_line(c, "221 Bye");
            break;
        } else
            send_line(c, "502 Not supported");
    }
    if (pasv != INVALID_SOCKET)
        closesocket(pasv);
    closesocket(c);
}

static std::string local_ip() {
    std::string best = "your-xbox-ip";
    try {
        for (auto const &h : winrt::Windows::Networking::Connectivity::NetworkInformation::GetHostNames()) {
            if (h.Type() == winrt::Windows::Networking::HostNameType::Ipv4) {
                std::string ip = narrow(std::wstring(h.CanonicalName()));
                if (ip.rfind("169.254", 0) != 0 && ip.rfind("172.", 0) != 0)
                    return ip;
                best = ip;
            }
        }
    } catch (...) {
    }
    return best;
}

bool start(uint16_t port) {
    if (g_running)
        return true;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return false;
    g_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = INADDR_ANY;
    a.sin_port = htons(port);
    BOOL yes = TRUE;
    setsockopt(g_listen, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));
    if (bind(g_listen, (sockaddr *)&a, sizeof(a)) != 0 || listen(g_listen, 4) != 0) {
        log("FTP: can't listen on port %d (error %d)", port, WSAGetLastError());
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        return false;
    }
    g_address = "ftp://" + local_ip() + ":" + std::to_string(port);
    g_running = true;
    g_thread = std::thread([] {
        while (g_running) {
            SOCKET c = accept(g_listen, nullptr, nullptr);
            if (c == INVALID_SOCKET)
                break;
            std::thread(session, c).detach();
        }
    });
    g_thread.detach();
    log("FTP server running at %s", g_address.c_str());
    return true;
}

void stop() {
    if (!g_running)
        return;
    g_running = false;
    closesocket(g_listen);
    g_listen = INVALID_SOCKET;
}

bool running() { return g_running; }
std::string address() { return g_address; }

} // namespace vexel::ftp
