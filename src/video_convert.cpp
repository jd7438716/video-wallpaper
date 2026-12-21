#include "video_convert.h"

#include <shellscalingapi.h>

#include <atomic>
#include <thread>

namespace {

constexpr wchar_t kProgressClass[] = L"VideoWallpaperConvertProgress";
constexpr UINT_PTR kProgressTimer = 1;
constexpr UINT kProgressStatusId = 1001;
constexpr int kProgressTimerMs = 250;

struct DialogContext {
    std::atomic<bool> done{false};
    std::atomic<bool> cancel{false};
    ULONGLONG startTick = 0;
    UINT dpi = 96;
    std::wstring infoText;
    HFONT font = nullptr;
    HWND status = nullptr;
    HWND cancelButton = nullptr;
};

struct FfmpegJob {
    std::wstring commandLine;
    std::wstring logPath;
    std::wstring tempPath;
    std::wstring outputPath;
    DWORD exitCode = 1;
    bool cancelled = false;
    std::wstring error;
};

std::wstring Win32ErrorText(DWORD error) {
    return HrToString(static_cast<HRESULT>(error));
}

// Quotes one argument for CreateProcessW's command line (MSVC runtime rules).
std::wstring QuoteArg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return arg;
    }
    std::wstring quoted;
    quoted.push_back(L'"');
    size_t backslashes = 0;
    for (const wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
            continue;
        }
        if (ch == L'"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted.push_back(L'"');
            backslashes = 0;
            continue;
        }
        quoted.append(backslashes, L'\\');
        backslashes = 0;
        quoted.push_back(ch);
    }
    quoted.append(backslashes * 2, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

std::wstring BuildCommandLine(const std::wstring& exe, const std::vector<std::wstring>& args) {
    std::wstring command = QuoteArg(exe);
    for (const auto& arg : args) {
        command.push_back(L' ');
        command += QuoteArg(arg);
    }
    return command;
}

std::wstring ShortenTail(std::wstring text) {
    while (!text.empty() &&
           (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ' ||
            text.back() == L'\t')) {
        text.pop_back();
    }
    while (!text.empty() && (text.front() == L'\r' || text.front() == L'\n')) {
        text.erase(text.begin());
    }
    constexpr size_t kMaxChars = 1200;
    if (text.size() > kMaxChars) {
        size_t start = text.size() - kMaxChars;
        const size_t newline = text.find(L'\n', start);
        if (newline != std::wstring::npos && newline + 1 < text.size()) {
            start = newline + 1;
        }
        text = L"……" + text.substr(start);
    }
    return text;
}

std::wstring ReadLogTail(const std::wstring& path) {
    HANDLE file = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return {};
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0) {
        CloseHandle(file);
        return {};
    }
    const LONGLONG maxBytes = 32 * 1024;
    const LONGLONG start = size.QuadPart > maxBytes ? size.QuadPart - maxBytes : 0;
    LARGE_INTEGER offset{};
    offset.QuadPart = start;
    SetFilePointerEx(file, offset, nullptr, FILE_BEGIN);
    std::string bytes(static_cast<size_t>(size.QuadPart - start), '\0');
    DWORD read = 0;
    ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
    CloseHandle(file);
    bytes.resize(read);
    return Utf16(bytes);
}

bool DirectoryWritable(const std::filesystem::path& dir) {
    wchar_t tempName[MAX_PATH]{};
    if (!GetTempFileNameW(dir.c_str(), L"vwc", 0, tempName)) {
        return false;
    }
    DeleteFileW(tempName);
    return true;
}

// True when the file exists and cannot be opened for exclusive write, e.g. because the
// running wallpaper pipeline still has it open as its source.
bool PathInUse(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        return false;
    }
    HANDLE file = CreateFileW(
        path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        CloseHandle(file);
        return false;
    }
    const DWORD error = GetLastError();
    return error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION ||
           error == ERROR_ACCESS_DENIED;
}

std::filesystem::path ChooseUniquePath(const std::filesystem::path& base) {
    if (!PathInUse(base)) {
        return base;
    }
    const auto dir = base.parent_path();
    const std::wstring stem = base.stem().wstring();
    const std::wstring extension = base.extension().wstring();
    for (int index = 2; index < 10000; ++index) {
        auto candidate = dir / (stem + L"-" + std::to_wstring(index) + extension);
        if (!PathInUse(candidate)) {
            return candidate;
        }
    }
    return base;
}

bool BaseOutputPath(
    const VideoConversionRequest& request,
    std::filesystem::path& output,
    std::wstring& error) {
    const std::filesystem::path source(request.sourcePath);
    std::wstring stem = source.stem().wstring();
    if (stem.empty()) {
        stem = L"video";
    }
    std::filesystem::path dir = source.parent_path();
    if (dir.empty() || !DirectoryWritable(dir)) {
        dir = GetExeDir() / L"media" / L"converted";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) {
            error = L"无法创建转换输出目录：" + dir.wstring();
            return false;
        }
        if (!DirectoryWritable(dir)) {
            error = L"转换输出目录不可写：" + dir.wstring();
            return false;
        }
    }
    output = dir / (stem + L"-h264.mp4");
    return true;
}

bool CanReuseExisting(
    const std::filesystem::path& output,
    const std::filesystem::path& source,
    const std::function<bool(const std::wstring&)>& isCompatible) {
    if (!isCompatible) {
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(output, ec) || ec) {
        return false;
    }
    const auto outputTime = std::filesystem::last_write_time(output, ec);
    if (ec) {
        return false;
    }
    const auto sourceTime = std::filesystem::last_write_time(source, ec);
    if (ec || outputTime < sourceTime) {
        return false;
    }
    return isCompatible(output.wstring());
}

std::wstring BuildScaleFilter(const VideoConversionRequest& request) {
    // Bound the output to 1080p in the source's orientation, never upscale, keep even sizes.
    const bool portrait = request.height > request.width;
    const wchar_t* boxWidth = portrait ? L"1080" : L"1920";
    const wchar_t* boxHeight = portrait ? L"1920" : L"1080";
    std::wstring filter = L"scale=w=min(iw\\,";
    filter += boxWidth;
    filter += L"):h=min(ih\\,";
    filter += boxHeight;
    filter += L"):force_original_aspect_ratio=decrease:force_divisible_by=2";
    return filter;
}

std::vector<std::wstring> BuildFfmpegArgs(
    const VideoConversionRequest& request,
    const std::wstring& outputPath) {
    std::vector<std::wstring> args = {
        L"-hide_banner",
        L"-nostdin",
        L"-loglevel", L"error",
        L"-y",
        L"-i", request.sourcePath,
        L"-an",
        L"-map", L"0:v:0",
        L"-c:v", L"libx264",
        L"-preset", L"medium",
        L"-crf", L"19",
        L"-profile:v", L"high",
        L"-level", L"4.0",
        L"-pix_fmt", L"yuv420p",
    };

    UINT32 fpsNum = request.fpsNum;
    UINT32 fpsDen = request.fpsDen;
    const double fps = fpsDen > 0 ? static_cast<double>(fpsNum) / fpsDen : 0.0;
    if (!(fps >= 1.0 && fps <= 30.0)) {
        fpsNum = 30;
        fpsDen = 1;
    }
    args.push_back(L"-r");
    args.push_back(std::to_wstring(fpsNum) + L"/" + std::to_wstring(fpsDen));

    const std::vector<std::wstring> extra = {
        L"-x264-params", L"keyint=60:min-keyint=60:scenecut=0:ref=2:bframes=0",
        L"-movflags", L"+faststart",
        L"-map_metadata", L"-1",
        L"-color_primaries", L"bt709",
        L"-color_trc", L"bt709",
        L"-colorspace", L"bt709",
        L"-color_range", L"tv",
        L"-vf", BuildScaleFilter(request),
        outputPath,
    };
    args.insert(args.end(), extra.begin(), extra.end());
    return args;
}

void RunFfmpeg(FfmpegJob& job, std::atomic<bool>& cancel) {
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;

    HANDLE logHandle = CreateFileW(
        job.logPath.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        &attributes,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY,
        nullptr);
    if (logHandle == INVALID_HANDLE_VALUE) {
        job.error = L"无法创建转换日志：" + Win32ErrorText(GetLastError());
        return;
    }
    HANDLE nulHandle = CreateFileW(
        L"NUL",
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        &attributes,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (nulHandle == INVALID_HANDLE_VALUE) {
        job.error = L"无法打开 NUL 设备：" + Win32ErrorText(GetLastError());
        CloseHandle(logHandle);
        return;
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdInput = nulHandle;
    startup.hStdOutput = logHandle;
    startup.hStdError = logHandle;

    PROCESS_INFORMATION process{};
    std::wstring command = job.commandLine;
    const BOOL created = CreateProcessW(
        nullptr,
        command.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &startup,
        &process);
    const DWORD createError = created ? 0 : GetLastError();
    CloseHandle(logHandle);
    CloseHandle(nulHandle);
    if (!created) {
        job.error = L"无法启动 ffmpeg：" + Win32ErrorText(createError);
        return;
    }

    DWORD exitCode = 1;
    for (;;) {
        const DWORD wait = WaitForSingleObject(process.hProcess, 100);
        if (wait == WAIT_OBJECT_0) {
            GetExitCodeProcess(process.hProcess, &exitCode);
            break;
        }
        if (wait == WAIT_FAILED) {
            job.error = L"等待 ffmpeg 失败：" + Win32ErrorText(GetLastError());
            break;
        }
        if (cancel.load()) {
            job.cancelled = true;
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, 5000);
            GetExitCodeProcess(process.hProcess, &exitCode);
            break;
        }
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    job.exitCode = exitCode;

    const std::wstring tail = ShortenTail(ReadLogTail(job.logPath));
    DeleteFileW(job.logPath.c_str());

    if (job.cancelled) {
        job.error.clear();
        return;
    }
    if (!job.error.empty()) {
        return;
    }
    if (exitCode == 0) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(job.tempPath, ec);
        if (ec || size == 0) {
            job.error = L"ffmpeg 没有生成有效的视频文件。";
            return;
        }
        if (!MoveFileExW(
                job.tempPath.c_str(),
                job.outputPath.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            job.error = L"无法写入转换结果：" + Win32ErrorText(GetLastError());
        }
        return;
    }

    wchar_t code[16]{};
    swprintf_s(code, L"0x%08X", exitCode);
    job.error = std::wstring(L"ffmpeg 退出码 ") + code;
    if (!tail.empty()) {
        job.error += L"\n";
        job.error += tail;
    }
}

void RequestCancel(DialogContext* ctx) {
    if (!ctx || ctx->done.load()) {
        return;
    }
    if (!ctx->cancel.exchange(true)) {
        if (ctx->status) {
            SetWindowTextW(ctx->status, L"正在取消……");
        }
        if (ctx->cancelButton) {
            EnableWindow(ctx->cancelButton, FALSE);
        }
    }
}

LRESULT CALLBACK ProgressWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<DialogContext*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message) {
    case WM_CREATE: {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        ctx = static_cast<DialogContext*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));
        if (!ctx) {
            return -1;
        }
        const int dpi = static_cast<int>(ctx->dpi);
        RECT client{};
        GetClientRect(hwnd, &client);
        const int margin = MulDiv(16, dpi, 96);
        const int gap = MulDiv(8, dpi, 96);
        const int buttonWidth = MulDiv(84, dpi, 96);
        const int buttonHeight = MulDiv(28, dpi, 96);
        const int statusHeight = MulDiv(18, dpi, 96);
        const int contentWidth = std::max(1, static_cast<int>(client.right) - margin * 2);
        const int bottomRow = static_cast<int>(client.bottom) - margin - buttonHeight;
        const int infoHeight = std::max(1, bottomRow - gap - statusHeight - margin);

        ctx->font = CreateFontW(
            -MulDiv(9, dpi, 72),
            0,
            0,
            0,
            FW_NORMAL,
            FALSE,
            FALSE,
            FALSE,
            DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE,
            L"Microsoft YaHei UI");
        auto applyFont = [&](HWND control) {
            if (control && ctx->font) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->font), TRUE);
            }
        };

        HWND info = CreateWindowExW(
            0,
            L"STATIC",
            ctx->infoText.c_str(),
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            margin,
            margin,
            contentWidth,
            infoHeight,
            hwnd,
            nullptr,
            create->hInstance,
            nullptr);
        ctx->status = CreateWindowExW(
            0,
            L"STATIC",
            L"已用时 0 秒",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            margin,
            bottomRow,
            std::max(1, contentWidth - buttonWidth - gap),
            statusHeight,
            hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kProgressStatusId)),
            create->hInstance,
            nullptr);
        ctx->cancelButton = CreateWindowExW(
            0,
            L"BUTTON",
            L"取消",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            static_cast<int>(client.right) - margin - buttonWidth,
            bottomRow,
            buttonWidth,
            buttonHeight,
            hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)),
            create->hInstance,
            nullptr);
        applyFont(info);
        applyFont(ctx->status);
        applyFont(ctx->cancelButton);
        SetTimer(hwnd, kProgressTimer, kProgressTimerMs, nullptr);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDCANCEL) {
            RequestCancel(ctx);
            return 0;
        }
        break;
    case WM_CLOSE:
        RequestCancel(ctx);
        return 0;
    case WM_TIMER:
        if (wParam == kProgressTimer && ctx && ctx->status) {
            if (ctx->cancel.load()) {
                SetWindowTextW(ctx->status, L"正在取消……");
            } else {
                const ULONGLONG elapsed = (GetTickCount64() - ctx->startTick) / 1000;
                wchar_t text[64]{};
                swprintf_s(
                    text, L"已用时 %llu 秒", static_cast<unsigned long long>(elapsed));
                SetWindowTextW(ctx->status, text);
            }
            return 0;
        }
        break;
    case WM_CTLCOLORSTATIC:
        if (ctx) {
            auto dc = reinterpret_cast<HDC>(wParam);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        break;
    case WM_DESTROY:
        KillTimer(hwnd, kProgressTimer);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool EnsureProgressClass(HINSTANCE instance) {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = ProgressWndProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kProgressClass;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    return true;
}

} // namespace

std::wstring FindFfmpeg() {
    const auto exeDir = GetExeDir();
    const std::filesystem::path candidates[] = {
        exeDir / L"ffmpeg.exe",
        exeDir / L"tools" / L"ffmpeg.exe",
        exeDir / L"bin" / L"ffmpeg.exe",
    };
    for (const auto& candidate : candidates) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
            return candidate.wstring();
        }
    }
    wchar_t found[MAX_PATH * 4]{};
    const DWORD length = SearchPathW(
        nullptr,
        L"ffmpeg.exe",
        nullptr,
        static_cast<DWORD>(_countof(found)),
        found,
        nullptr);
    if (length > 0 && length < _countof(found)) {
        return std::wstring(found, length);
    }
    return {};
}

VideoConversionResult ConvertVideoToCompatible(
    const VideoConversionRequest& request,
    const std::function<bool(const std::wstring&)>& isCompatible,
    std::wstring& outputPath,
    std::wstring& error) {
    outputPath.clear();
    error.clear();

    const std::wstring ffmpeg = FindFfmpeg();
    if (ffmpeg.empty()) {
        error = L"未找到 ffmpeg。请安装 ffmpeg 并加入 PATH，或把 ffmpeg.exe 放到程序目录。";
        return VideoConversionResult::Failed;
    }
    const std::filesystem::path source(request.sourcePath);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(source, ec) || ec) {
        error = L"找不到源视频：" + request.sourcePath;
        return VideoConversionResult::Failed;
    }

    std::filesystem::path base;
    if (!BaseOutputPath(request, base, error)) {
        return VideoConversionResult::Failed;
    }
    if (CanReuseExisting(base, source, isCompatible)) {
        outputPath = base.wstring();
        Logf(L"Video convert: reusing existing compatible file %s", outputPath.c_str());
        return VideoConversionResult::Success;
    }

    const std::filesystem::path finalPath = ChooseUniquePath(base);
    std::filesystem::path tempPath = finalPath;
    tempPath.replace_extension(L".converting.mp4");

    FfmpegJob job;
    job.commandLine = BuildCommandLine(ffmpeg, BuildFfmpegArgs(request, tempPath.wstring()));
    job.logPath = finalPath.wstring() + L".ffmpeg.log";
    job.tempPath = tempPath.wstring();
    job.outputPath = finalPath.wstring();
    Logf(L"Video convert: %s", job.commandLine.c_str());

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!EnsureProgressClass(instance)) {
        error = L"注册转换进度窗口失败。";
        return VideoConversionResult::Failed;
    }

    DialogContext ctx;
    ctx.startTick = GetTickCount64();
    ctx.infoText = L"正在把视频转换为兼容格式（H.264）……\r\n\r\n文件：" +
                   source.filename().wstring() +
                   L"\r\n转换完成后会自动应用到当前显示器，原文件不会被修改。";

    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (!monitor || !GetMonitorInfoW(monitor, &monitorInfo)) {
        monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        monitorInfo = MONITORINFO{};
        monitorInfo.cbSize = sizeof(monitorInfo);
        GetMonitorInfoW(monitor, &monitorInfo);
    }
    UINT dpi = 96;
    if (monitor) {
        UINT dpiX = 0;
        UINT dpiY = 0;
        if (SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX > 0) {
            dpi = dpiX;
        }
    }
    ctx.dpi = dpi;

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_DLGMODALFRAME;
    RECT windowRect{0, 0, MulDiv(460, static_cast<int>(dpi), 96), MulDiv(152, static_cast<int>(dpi), 96)};
    AdjustWindowRectExForDpi(&windowRect, style, FALSE, exStyle, dpi);
    const int windowWidth = windowRect.right - windowRect.left;
    const int windowHeight = windowRect.bottom - windowRect.top;
    Logf(
        L"Video convert: progress dpi=%u window=%dx%d monitor=%p",
        dpi,
        windowWidth,
        windowHeight,
        monitor);
    int x = 0;
    int y = 0;
    if (monitorInfo.rcWork.right > monitorInfo.rcWork.left &&
        monitorInfo.rcWork.bottom > monitorInfo.rcWork.top) {
        x = monitorInfo.rcWork.left +
            (monitorInfo.rcWork.right - monitorInfo.rcWork.left - windowWidth) / 2;
        y = monitorInfo.rcWork.top +
            (monitorInfo.rcWork.bottom - monitorInfo.rcWork.top - windowHeight) / 2;
        x = std::max<int>(
            monitorInfo.rcWork.left, std::min<int>(x, monitorInfo.rcWork.right - windowWidth));
        y = std::max<int>(
            monitorInfo.rcWork.top, std::min<int>(y, monitorInfo.rcWork.bottom - windowHeight));
    }

    HWND dialog = CreateWindowExW(
        exStyle,
        kProgressClass,
        L"视频壁纸 - 正在转换",
        style,
        x,
        y,
        windowWidth,
        windowHeight,
        nullptr,
        nullptr,
        instance,
        &ctx);
    if (!dialog) {
        if (ctx.font) {
            DeleteObject(ctx.font);
        }
        error = L"无法显示转换进度窗口。";
        return VideoConversionResult::Failed;
    }
    ShowWindow(dialog, SW_SHOWNORMAL);
    UpdateWindow(dialog);
    SetForegroundWindow(dialog);

    std::thread worker;
    try {
        worker = std::thread([&]() {
            RunFfmpeg(job, ctx.cancel);
            ctx.done.store(true);
        });
    } catch (...) {
        DestroyWindow(dialog);
        if (ctx.font) {
            DeleteObject(ctx.font);
            ctx.font = nullptr;
        }
        error = L"无法启动转换线程。";
        return VideoConversionResult::Failed;
    }

    bool sawQuit = false;
    WPARAM quitCode = 0;
    MSG message{};
    while (!ctx.done.load()) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                sawQuit = true;
                quitCode = message.wParam;
                RequestCancel(&ctx);
                continue;
            }
            if (IsDialogMessageW(dialog, &message)) {
                continue;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (ctx.done.load()) {
            break;
        }
        MsgWaitForMultipleObjectsEx(0, nullptr, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }

    worker.join();
    if (IsWindow(dialog)) {
        DestroyWindow(dialog);
    }
    if (ctx.font) {
        DeleteObject(ctx.font);
        ctx.font = nullptr;
    }
    if (sawQuit) {
        PostQuitMessage(static_cast<int>(quitCode));
    }

    if (job.cancelled) {
        DeleteFileW(job.tempPath.c_str());
        error.clear();
        Logf(L"Video convert: cancelled");
        return VideoConversionResult::Cancelled;
    }
    if (!job.error.empty()) {
        DeleteFileW(job.tempPath.c_str());
        error = job.error;
        Logf(L"Video convert: failed: %s", error.c_str());
        return VideoConversionResult::Failed;
    }
    outputPath = job.outputPath;
    Logf(L"Video convert: success %s", outputPath.c_str());
    return VideoConversionResult::Success;
}
