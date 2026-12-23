#include "panel.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#else
#include <filesystem>
#include <fstream>
#include <iterator>
#endif

namespace v4p {

bool isV4Running() {
#if defined(_WIN32)
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &e); ok && !found; ok = Process32NextW(snap, &e))
        found = _wcsicmp(e.szExeFile, L"v4win.exe") == 0 || _wcsicmp(e.szExeFile, L"v4win") == 0;
    CloseHandle(snap);
    return found;
#elif defined(__linux__)
    namespace fs = std::filesystem;
    auto slurp = [](const fs::path& p) {
        std::ifstream f(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), {});
    };
    std::error_code ec;
    for (fs::directory_iterator it("/proc", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string pid = it->path().filename().string();
        if (pid.find_first_not_of("0123456789") != std::string::npos) continue;
        std::string comm = slurp(it->path() / "comm");
        while (!comm.empty() && comm.back() == '\n') comm.pop_back();
        bool match = comm == "v4linux";
        if (!match) {
            std::string arg0 = slurp(it->path() / "cmdline");
            arg0 = arg0.substr(0, arg0.find('\0'));
            match = arg0.substr(arg0.find_last_of('/') + 1) == "v4linux";
        }
        if (!match) continue;
        std::string stat = slurp(it->path() / "stat");
        size_t paren = stat.rfind(')');
        if (paren != std::string::npos && paren + 2 < stat.size() && stat[paren + 2] == 'Z') continue;
        return true;
    }
    return false;
#else
    return false;
#endif
}

}  // namespace v4p
