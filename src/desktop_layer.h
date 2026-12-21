#pragma once

#include "common.h"

struct DesktopLayer {
    bool valid = false;
    bool raised = false;         // Windows 11 24H2+ "raised desktop with layered ShellView"
    HWND progman = nullptr;
    HWND workerW = nullptr;      // shell's wallpaper worker (raised: child of Progman; classic: top-level sibling)
    HWND defView = nullptr;      // SHELLDLL_DefView (icons + desktop list view)
};

// Probes the current shell window hierarchy. On first use (or when missing) this may ask
// Progman to create its wallpaper WorkerW. Safe to call repeatedly.
DesktopLayer ProbeDesktopLayer(bool allowSpawn = true);

bool IsLayerValid(const DesktopLayer& layer);

// Makes `hwnd` a child of the desktop wallpaper layer, covers `monitorRect` (virtual-screen
// desktop coordinates) and places it below the desktop icons. Works for both topologies.
bool AttachToDesktopLayer(HWND hwnd, const RECT& monitorRect, const DesktopLayer& layer);

// Re-applies the z-order below SHELLDLL_DefView and keeps the shell WorkerW at the bottom.
bool ReassertLayerZOrder(HWND hwnd, const DesktopLayer& layer);
