#pragma once

#include "common.h"

#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>

struct VideoFrame {
    ComPtr<IMFSample> sample;
    LONGLONG timestamp = 0; // 100 ns units
};

// One video, one D3D11 device, one DirectComposition target, one composition swapchain.
// Decoding is hardware-accelerated by Media Foundation (DXVA / D3D11VA) through the
// MF_SOURCE_READER_D3D_MANAGER attribute. Frames are converted NV12 -> BGRA and scaled by the
// GPU's video processor, then presented through the DComp visual tree (required on the
// Windows 11 24H2+ raised desktop, where GDI redirection surfaces are not composed).
class VideoPipeline {
public:
    VideoPipeline() = default;
    ~VideoPipeline();

    VideoPipeline(const VideoPipeline&) = delete;
    VideoPipeline& operator=(const VideoPipeline&) = delete;

    bool Initialize(HWND hwnd, int outWidth, int outHeight, const std::wstring& path, bool cover);

    void Shutdown();

    // Returns S_OK with a sample, S_OK with no sample (frame.sample empty), or an error.
    // End-of-stream has already been handled (rewound to 0) and is reported via endOfStream.
    HRESULT ReadFrame(VideoFrame& frame, bool& endOfStream);

    // Converts the frame to the current back buffer and presents it. Returns false on error;
    // deviceLost is set for DXGI_ERROR_DEVICE_REMOVED / RESET (caller must rebuild the pipeline).
    bool PresentFrame(VideoFrame& frame, bool& deviceLost);

    int VideoWidth() const { return m_videoWidth; }
    int VideoHeight() const { return m_videoHeight; }
    bool HardwareDecoderAware() const { return m_hwDecoderAware; }
    double FrameIntervalSeconds() const {
        if (m_frameRateNum == 0 || m_frameRateDen == 0) {
            return 1.0 / 30.0;
        }
        return static_cast<double>(m_frameRateDen) / static_cast<double>(m_frameRateNum);
    }

    const std::wstring& LastError() const { return m_lastError; }

private:
    bool CreateDevice();
    bool CreatePresentation(HWND hwnd, int surfaceWidth, int surfaceHeight, int displayWidth, int displayHeight);
    bool CreateReader(const std::wstring& path);
    bool RefreshVideoType();
    bool CreateVideoProcessor();
    void ReleaseVideoProcessor();
    void ComputeRects();
    HRESULT SeekToStart();
    void SetError(const wchar_t* what, HRESULT hr);

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<ID3D11VideoDevice> m_videoDevice;
    ComPtr<ID3D11VideoContext> m_videoContext;

    ComPtr<IDXGIFactory2> m_dxgiFactory;
    ComPtr<IDCompositionDevice> m_dcompDevice;
    ComPtr<IDCompositionTarget> m_dcompTarget;
    ComPtr<IDCompositionVisual> m_dcompVisual;
    ComPtr<IDXGISwapChain1> m_swapChain;

    ComPtr<IMFSourceReader> m_reader;
    ComPtr<IMFDXGIDeviceManager> m_deviceManager;
    ComPtr<IMFSample> m_heldSample;
    UINT m_resetToken = 0;

    ComPtr<ID3D11VideoProcessorEnumerator> m_vpEnumerator;
    ComPtr<ID3D11VideoProcessor> m_videoProcessor;

    int m_outWidth = 0;
    int m_outHeight = 0;
    int m_displayWidth = 0;
    int m_displayHeight = 0;
    int m_videoWidth = 0;
    int m_videoHeight = 0;
    int m_visibleWidth = 0;
    int m_visibleHeight = 0;
    int m_visibleOffsetX = 0;
    int m_visibleOffsetY = 0;
    UINT32 m_frameRateNum = 30;
    UINT32 m_frameRateDen = 1;
    bool m_cover = true;
    bool m_clearBlack = false;
    bool m_hwDecoderAware = false;
    bool m_formatChanged = false;

    RECT m_srcRect{};
    RECT m_dstRect{};
    RECT m_outRect{};

    std::wstring m_lastError;
};
