#include "common.h"

#include <share.h>

namespace {

FILE* g_logFile = nullptr;
bool g_logInitTried = false;

void WriteUtf8(const std::wstring& text) {
    if (!g_logFile) {
        return;
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return;
    }
    std::string utf8(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), needed, nullptr, nullptr);
    fwrite(utf8.data(), 1, utf8.size(), g_logFile);
    fflush(g_logFile);
}

std::wstring Timestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buffer[32]{};
    swprintf_s(
        buffer,
        L"%02u:%02u:%02u.%03u ",
        st.wHour,
        st.wMinute,
        st.wSecond,
        st.wMilliseconds);
    return buffer;
}

} // namespace

std::filesystem::path GetExePath() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size() - 1) {
            buffer.resize(length);
            return std::filesystem::path(buffer);
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::filesystem::path GetExeDir() {
    const auto path = GetExePath();
    return path.empty() ? std::filesystem::current_path() : path.parent_path();
}

void LogInit() {
    if (g_logFile || g_logInitTried) {
        return;
    }
    g_logInitTried = true;
    const auto logPath = GetExeDir() / L"wallpaper.log";
    {
        std::error_code ec;
        const auto size = std::filesystem::file_size(logPath, ec);
        if (!ec && size > 1024 * 1024) {
            auto backupPath = logPath;
            backupPath += L".1";
            std::filesystem::remove(backupPath, ec);
            std::filesystem::rename(logPath, backupPath, ec);
        }
    }
    g_logFile = _wfsopen(logPath.c_str(), L"ab", _SH_DENYNO);
    if (g_logFile) {
        WriteUtf8(L"--- Video Wallpaper log ---\r\n");
    }
}

void Logf(const wchar_t* fmt, ...) {
    LogInit();
    wchar_t buffer[2048]{};
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buffer, _countof(buffer), _TRUNCATE, fmt, args);
    va_end(args);

    const std::wstring line = Timestamp() + buffer + L"\r\n";
    WriteUtf8(line);
    OutputDebugStringW(line.c_str());
}

std::wstring HrToString(HRESULT hr) {
    wchar_t* message = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD count = FormatMessageW(
        flags,
        nullptr,
        static_cast<DWORD>(hr),
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&message),
        0,
        nullptr);
    std::wstring text;
    if (count && message) {
        text.assign(message, count);
        while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ')) {
            text.pop_back();
        }
        LocalFree(message);
    }
    wchar_t code[32]{};
    swprintf_s(code, L"0x%08X", static_cast<unsigned>(hr));
    if (text.empty()) {
        return code;
    }
    return text + L" (" + code + L")";
}

void LogHr(const wchar_t* what, HRESULT hr) {
    Logf(L"%s: %s", what, HrToString(hr).c_str());
}

std::string Utf8(const std::wstring& s) {
    if (s.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring Utf16(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}
