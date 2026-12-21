#include "desktop_layer.h"

namespace {

constexpr UINT kSpawnWorkerMessage = 0x052C;
constexpr UINT kSpawnWorkerWParam = 0x000D;
constexpr UINT kSpawnWorkerLParam = 0x0001;

struct ClassicLookup {
    HWND defViewHost = nullptr;
    HWND defView = nullptr;
    HWND workerW = nullptr;
};

ClassicLookup FindClassicLayer() {
    ClassicLookup result;
    EnumWindows([](HWND top, LPARAM lParam) -> BOOL {
        auto* out = reinterpret_cast<ClassicLookup*>(lParam);
        HWND defView = FindWindowExW(top, nullptr, L"SHELLDLL_DefView", nullptr);
        if (!defView) {
            return TRUE;
        }
        out->defViewHost = top;
        out->defView = defView;
        // The wallpaper WorkerW is the next top-level WorkerW after the window that owns the
        // desktop icons. This covers Win10's WorkerW-hosted DefView and Win11's Progman-hosted one.
        out->workerW = FindWindowExW(nullptr, top, L"WorkerW", nullptr);
        return FALSE;
    }, reinterpret_cast<LPARAM>(&result));
    return result;
}

void SpawnWorker(DesktopLayer& layer) {
    if (!layer.progman) {
        return;
    }
    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(
        layer.progman,
        kSpawnWorkerMessage,
        kSpawnWorkerWParam,
        kSpawnWorkerLParam,
        SMTO_NORMAL,
        1000,
        &ignored);
}

} // namespace

DesktopLayer ProbeDesktopLayer(bool allowSpawn) {
    DesktopLayer layer;
    layer.progman = FindWindowW(L"Progman", nullptr);
    if (!layer.progman) {
        return layer;
    }

    layer.raised =
        (GetWindowLongPtrW(layer.progman, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) != 0;

    if (layer.raised) {
        auto find = [&]() {
            layer.defView = FindWindowExW(layer.progman, nullptr, L"SHELLDLL_DefView", nullptr);
            layer.workerW = FindWindowExW(layer.progman, nullptr, L"WorkerW", nullptr);
        };
        find();

        if (!layer.workerW && allowSpawn) {
            SpawnWorker(layer);
            for (int attempt = 0; attempt < 20; ++attempt) {
                Sleep(100);
                find();
                if (layer.workerW) {
                    break;
                }
            }
        }

        // The Modern shell composes the desktop background itself; the child WorkerW is the
        // wallpaper renderer. If it is temporarily absent we can still sit below DefView.
        layer.valid = layer.defView != nullptr;
        return layer;
    }

    ClassicLookup classic = FindClassicLayer();
    if (!classic.workerW && allowSpawn) {
        SpawnWorker(layer);
        for (int attempt = 0; attempt < 20; ++attempt) {
            Sleep(100);
            classic = FindClassicLayer();
            if (classic.workerW) {
                break;
            }
        }
    }

    layer.defView = classic.defView;
    layer.workerW = classic.workerW;
    layer.valid = layer.workerW != nullptr && layer.defView != nullptr;
    return layer;
}

bool IsLayerValid(const DesktopLayer& layer) {
    if (!layer.valid || !IsWindow(layer.progman)) {
        return false;
    }
    if (layer.raised) {
        return IsWindow(layer.defView);
    }
    return IsWindow(layer.workerW) && IsWindow(layer.defView);
}

bool AttachToDesktopLayer(HWND hwnd, const RECT& monitorRect, const DesktopLayer& layer) {
    if (!hwnd || !layer.valid) {
        return false;
    }

    HWND parent = layer.raised ? layer.progman : layer.workerW;
    if (!parent || !IsWindow(parent)) {
        Logf(L"Attach: desktop host window is missing");
        return false;
    }

    if (layer.raised) {
        // WS_POPUP and WS_CHILD are mutually exclusive: swap, never combine.
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        style &= ~static_cast<LONG_PTR>(WS_POPUP);
        style |= WS_CHILD;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);

        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        exStyle &= ~static_cast<LONG_PTR>(WS_EX_APPWINDOW | WS_EX_WINDOWEDGE | WS_EX_ACCEPTFILES);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);
    }

    SetLastError(0);
    HWND previousParent = SetParent(hwnd, parent);
    if (!previousParent && GetLastError() != 0) {
        Logf(L"Attach: SetParent failed, GetLastError=%lu", GetLastError());
        return false;
    }

    // Child window coordinates are relative to the parent's client area. Desktop hosts have
    // no non-client border, but use the real client origin rather than assuming it.
    POINT origin{0, 0};
    if (!ClientToScreen(parent, &origin)) {
        origin.x = 0;
        origin.y = 0;
    }

    const int x = monitorRect.left - origin.x;
    const int y = monitorRect.top - origin.y;
    const int width = monitorRect.right - monitorRect.left;
    const int height = monitorRect.bottom - monitorRect.top;

    if (!SetWindowPos(
            hwnd,
            nullptr,
            x,
            y,
            width,
            height,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW)) {
        Logf(L"Attach: SetWindowPos failed, GetLastError=%lu", GetLastError());
        return false;
    }

    if (layer.raised && layer.defView && IsWindow(layer.defView)) {
        // Insert directly below the icon layer, then keep the shell's WorkerW at the bottom.
        if (!SetWindowPos(
                hwnd,
                layer.defView,
                0,
                0,
                0,
                0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) {
            Logf(L"Attach: z-order SetWindowPos failed, GetLastError=%lu", GetLastError());
            return false;
        }
        if (layer.workerW && IsWindow(layer.workerW)) {
            SetWindowPos(
                layer.workerW,
                HWND_BOTTOM,
                0,
                0,
                0,
                0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }

    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    Logf(
        L"Attach: %s topology, hwnd=%p parent=%p pos=(%d,%d,%d,%d)",
        layer.raised ? L"raised" : L"classic",
        hwnd,
        parent,
        x,
        y,
        width,
        height);
    return true;
}

bool ReassertLayerZOrder(HWND hwnd, const DesktopLayer& layer) {
    if (!hwnd || !IsWindow(hwnd) || !layer.raised || !layer.defView || !IsWindow(layer.defView)) {
        return false;
    }
    if (!SetWindowPos(
            hwnd,
            layer.defView,
            0,
            0,
            0,
            0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) {
        return false;
    }
    if (layer.workerW && IsWindow(layer.workerW)) {
        SetWindowPos(
            layer.workerW,
            HWND_BOTTOM,
            0,
            0,
            0,
            0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    return true;
}
