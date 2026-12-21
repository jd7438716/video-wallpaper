#include "video_pipeline.h"

#include <mferror.h>
#include <mftransform.h>
#include <propvarutil.h>

using Microsoft::WRL::ComPtr;

namespace {

constexpr int kFeatureLevelCount = 2;
const D3D_FEATURE_LEVEL kFeatureLevels[kFeatureLevelCount] = {
    D3D_FEATURE_LEVEL_11_1,
    D3D_FEATURE_LEVEL_11_0,
};

} // namespace

VideoPipeline::~VideoPipeline() {
    Shutdown();
}

void VideoPipeline::SetError(const wchar_t* what, HRESULT hr) {
    m_lastError = what;
    if (FAILED(hr)) {
        m_lastError += L": ";
        m_lastError += HrToString(hr);
    }
    Logf(L"%s", m_lastError.c_str());
    if (FAILED(hr)) {
        LogHr(what, hr);
    }
}

bool VideoPipeline::Initialize(
    HWND hwnd,
    int outWidth,
    int outHeight,
    const std::wstring& path,
    bool cover) {
    Logf(L"Initialize: begin hwnd=%p display=%dx%d", hwnd, outWidth, outHeight);
    Shutdown();
    Logf(L"Initialize: shutdown-before-start done");
    m_displayWidth = outWidth;
    m_displayHeight = outHeight;
    m_outWidth = outWidth;
    m_outHeight = outHeight;
    m_cover = cover;

    if (!hwnd || outWidth <= 0 || outHeight <= 0) {
        SetError(L"Invalid window or output size", E_INVALIDARG);
        return false;
    }

    Logf(L"Initialize: display=%dx%d", outWidth, outHeight);
    if (!CreateDevice()) {
        Shutdown();
        return false;
    }
    Logf(L"Initialize: device done");
    if (!CreateReader(path)) {
        Shutdown();
        return false;
    }
    Logf(L"Initialize: reader done");

    // Render at the source's usable detail level and let DirectComposition/DWM scale the
    // visual to the physical monitor. Upscaling a 900p source to 2880x1800 in the video
    // processor only burns GPU memory bandwidth; DComp already has to compose the desktop.
    if (m_cover && m_visibleWidth > 0 && m_visibleHeight > 0) {
        const double displayAspect =
            static_cast<double>(m_displayWidth) / static_cast<double>(m_displayHeight);
        const double videoAspect =
            static_cast<double>(m_visibleWidth) / static_cast<double>(m_visibleHeight);
        int cropWidth = m_visibleWidth;
        int cropHeight = m_visibleHeight;
        if (displayAspect > videoAspect) {
            cropHeight = static_cast<int>(
                std::lround(static_cast<double>(m_visibleWidth) / displayAspect));
        } else if (displayAspect < videoAspect) {
            cropWidth = static_cast<int>(
                std::lround(static_cast<double>(m_visibleHeight) * displayAspect));
        }
        cropWidth = std::max(1, cropWidth);
        cropHeight = std::max(1, cropHeight);
        const double scale = std::min(
            {1.0,
             static_cast<double>(m_displayWidth) / cropWidth,
             static_cast<double>(m_displayHeight) / cropHeight});
        m_outWidth = std::max(1, static_cast<int>(std::lround(cropWidth * scale)));
        m_outHeight = std::max(1, static_cast<int>(std::lround(cropHeight * scale)));
    }

    if (!CreatePresentation(hwnd, m_outWidth, m_outHeight, m_displayWidth, m_displayHeight)) {
        Shutdown();
        return false;
    }
    Logf(L"Initialize: presentation done");
    if (!CreateVideoProcessor()) {
        Shutdown();
        return false;
    }
    m_formatChanged = false;

    Logf(
        L"Pipeline ready: video=%dx%d (coded %dx%d) @ %u/%u fps, display=%dx%d, surface=%dx%d, cover=%d, hw-aware=%d",
        m_visibleWidth,
        m_visibleHeight,
        m_videoWidth,
        m_videoHeight,
        m_frameRateNum,
        m_frameRateDen,
        m_displayWidth,
        m_displayHeight,
        m_outWidth,
        m_outHeight,
        m_cover ? 1 : 0,
        m_hwDecoderAware ? 1 : 0);
    return true;
}

void VideoPipeline::Shutdown() {
    // Release in dependency order: DComp visuals/targets before the swapchain they reference,
    // reader before the device manager, and everything before the device/context.
    m_dcompVisual.Reset();
    m_dcompTarget.Reset();
    m_dcompDevice.Reset();
    m_swapChain.Reset();
    ReleaseVideoProcessor();
    m_heldSample.Reset();
    m_reader.Reset();
    m_deviceManager.Reset();
    m_videoDevice.Reset();
    m_videoContext.Reset();
    m_dxgiFactory.Reset();
    m_context.Reset();
    m_device.Reset();

    m_resetToken = 0;
    m_videoWidth = 0;
    m_videoHeight = 0;
    m_visibleWidth = 0;
    m_visibleHeight = 0;
    m_visibleOffsetX = 0;
    m_visibleOffsetY = 0;
    m_outWidth = 0;
    m_outHeight = 0;
    m_displayWidth = 0;
    m_displayHeight = 0;
    m_hwDecoderAware = false;
    m_formatChanged = false;
    m_clearBlack = false;
    m_lastError.clear();
    m_srcRect = {};
    m_dstRect = {};
    m_outRect = {};
}

bool VideoPipeline::CreateDevice() {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifdef D3D11_CREATE_DEVICE_VIDEO_SUPPORT
    flags |= D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
#endif

    D3D_FEATURE_LEVEL featureLevel = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        flags,
        kFeatureLevels,
        kFeatureLevelCount,
        D3D11_SDK_VERSION,
        m_device.GetAddressOf(),
        &featureLevel,
        m_context.GetAddressOf());
    if (FAILED(hr)) {
        // Some virtual/remote adapters only advertise feature level 11.0.
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            flags,
            kFeatureLevels + 1,
            1,
            D3D11_SDK_VERSION,
            m_device.GetAddressOf(),
            &featureLevel,
            m_context.GetAddressOf());
    }
    if (FAILED(hr)) {
        SetError(L"D3D11CreateDevice failed", hr);
        return false;
    }

    hr = m_device.As(&m_videoDevice);
    if (FAILED(hr)) {
        SetError(L"ID3D11VideoDevice not available", hr);
        return false;
    }
    hr = m_context.As(&m_videoContext);
    if (FAILED(hr)) {
        SetError(L"ID3D11VideoContext not available", hr);
        return false;
    }

    Logf(L"D3D11 device ready, feature level=0x%X", static_cast<unsigned>(featureLevel));
    ComPtr<ID3D11Multithread> multithread;
    if (SUCCEEDED(m_device.As(&multithread))) {
        multithread->SetMultithreadProtected(TRUE);
        Logf(L"D3D11 multithread protection enabled");
    }
    return true;
}

bool VideoPipeline::CreatePresentation(
    HWND hwnd,
    int surfaceWidth,
    int surfaceHeight,
    int displayWidth,
    int displayHeight) {
    HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(m_dxgiFactory.GetAddressOf()));
    if (FAILED(hr)) {
        SetError(L"CreateDXGIFactory2 failed", hr);
        return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    hr = m_device.As(&dxgiDevice);
    if (FAILED(hr)) {
        SetError(L"IDXGIDevice query failed", hr);
        return false;
    }

    hr = DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(m_dcompDevice.GetAddressOf()));
    if (FAILED(hr)) {
        SetError(L"DCompositionCreateDevice failed", hr);
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = static_cast<UINT>(surfaceWidth);
    desc.Height = static_cast<UINT>(surfaceHeight);
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BufferCount = 2;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    hr = m_dxgiFactory->CreateSwapChainForComposition(
        m_device.Get(), &desc, nullptr, m_swapChain.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"CreateSwapChainForComposition failed", hr);
        return false;
    }

    ComPtr<IDXGISwapChain2> swapChain2;
    if (SUCCEEDED(m_swapChain.As(&swapChain2))) {
        swapChain2->SetMaximumFrameLatency(1);
    }

    hr = m_dcompDevice->CreateTargetForHwnd(hwnd, TRUE, m_dcompTarget.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"CreateTargetForHwnd failed", hr);
        return false;
    }
    hr = m_dcompDevice->CreateVisual(m_dcompVisual.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"CreateVisual failed", hr);
        return false;
    }
    if (surfaceWidth != displayWidth || surfaceHeight != displayHeight) {
        D2D_MATRIX_3X2_F transform{};
        transform.m11 = static_cast<float>(displayWidth) / static_cast<float>(surfaceWidth);
        transform.m22 = static_cast<float>(displayHeight) / static_cast<float>(surfaceHeight);
        hr = m_dcompVisual->SetTransform(transform);
        if (FAILED(hr)) {
            SetError(L"DComp visual SetTransform failed", hr);
            return false;
        }
    }
    hr = m_dcompVisual->SetContent(m_swapChain.Get());
    if (FAILED(hr)) {
        SetError(L"DComp visual SetContent failed", hr);
        return false;
    }
    hr = m_dcompTarget->SetRoot(m_dcompVisual.Get());
    if (FAILED(hr)) {
        SetError(L"DComp SetRoot failed", hr);
        return false;
    }
    hr = m_dcompDevice->Commit();
    if (FAILED(hr)) {
        SetError(L"DComp Commit failed", hr);
        return false;
    }

    Logf(
        L"Presentation ready: DComp target on hwnd=%p, surface=%dx%d display=%dx%d",
        hwnd,
        surfaceWidth,
        surfaceHeight,
        displayWidth,
        displayHeight);
    return true;
}

bool VideoPipeline::CreateReader(const std::wstring& path) {
    HRESULT hr = MFCreateDXGIDeviceManager(&m_resetToken, m_deviceManager.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"MFCreateDXGIDeviceManager failed", hr);
        return false;
    }
    hr = m_deviceManager->ResetDevice(m_device.Get(), m_resetToken);
    if (FAILED(hr)) {
        SetError(L"IMFDXGIDeviceManager::ResetDevice failed", hr);
        return false;
    }

    ComPtr<IMFAttributes> attributes;
    hr = MFCreateAttributes(attributes.GetAddressOf(), 3);
    if (FAILED(hr)) {
        SetError(L"MFCreateAttributes failed", hr);
        return false;
    }
    hr = attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, m_deviceManager.Get());
    if (FAILED(hr)) {
        SetError(L"Set MF_SOURCE_READER_D3D_MANAGER failed", hr);
        return false;
    }
    attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    attributes->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, FALSE);

    hr = MFCreateSourceReaderFromURL(path.c_str(), attributes.Get(), m_reader.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"MFCreateSourceReaderFromURL failed", hr);
        return false;
    }

    hr = m_reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (FAILED(hr)) {
        SetError(L"Disable all streams failed", hr);
        return false;
    }
    hr = m_reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
    if (FAILED(hr)) {
        SetError(L"Select video stream failed", hr);
        return false;
    }

    // We render with our own D3D11 video processor, so ask the decoder for GPU-resident NV12.
    ComPtr<IMFMediaType> outputType;
    hr = MFCreateMediaType(outputType.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"MFCreateMediaType failed", hr);
        return false;
    }
    outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    hr = m_reader->SetCurrentMediaType(
        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, outputType.Get());
    if (FAILED(hr)) {
        SetError(L"SetCurrentMediaType(NV12) failed", hr);
        return false;
    }

    // Diagnostic: ask the decoder MFT whether it is D3D11-aware. With a D3D manager and H.264
    // this normally means hardware decoding.
    ComPtr<IMFTransform> transform;
    if (SUCCEEDED(m_reader->GetServiceForStream(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
            GUID_NULL,
            IID_PPV_ARGS(transform.GetAddressOf())))) {
        ComPtr<IMFAttributes> transformAttributes;
        if (SUCCEEDED(transform->GetAttributes(transformAttributes.GetAddressOf()))) {
            UINT32 aware = 0;
            if (SUCCEEDED(transformAttributes->GetUINT32(MF_SA_D3D11_AWARE, &aware))) {
                m_hwDecoderAware = aware != 0;
            }
        }
    }

    if (!RefreshVideoType()) {
        return false;
    }

    Logf(
        L"Source reader ready: %s, video=%dx%d, decoder D3D11-aware=%d",
        path.c_str(),
        m_videoWidth,
        m_videoHeight,
        m_hwDecoderAware ? 1 : 0);
    return true;
}

bool VideoPipeline::RefreshVideoType() {
    ComPtr<IMFMediaType> current;
    HRESULT hr = m_reader->GetCurrentMediaType(
        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), current.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"GetCurrentMediaType failed", hr);
        return false;
    }

    UINT32 width = 0;
    UINT32 height = 0;
    hr = MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &width, &height);
    if (FAILED(hr) || width == 0 || height == 0) {
        SetError(L"Decoder output has no frame size", hr);
        return false;
    }

    UINT32 rateNum = 0;
    UINT32 rateDen = 0;
    if (SUCCEEDED(MFGetAttributeRatio(current.Get(), MF_MT_FRAME_RATE, &rateNum, &rateDen)) &&
        rateNum > 0 && rateDen > 0) {
        m_frameRateNum = rateNum;
        m_frameRateDen = rateDen;
    }

    GUID subtype = GUID_NULL;
    current->GetGUID(MF_MT_SUBTYPE, &subtype);

    int visibleWidth = static_cast<int>(width);
    int visibleHeight = static_cast<int>(height);
    int visibleOffsetX = 0;
    int visibleOffsetY = 0;
    MFVideoArea aperture{};
    UINT32 apertureSize = sizeof(aperture);
    if (SUCCEEDED(current->GetBlob(
            MF_MT_MINIMUM_DISPLAY_APERTURE,
            reinterpret_cast<UINT8*>(&aperture),
            sizeof(aperture),
            &apertureSize)) &&
        aperture.Area.cx > 0 && aperture.Area.cy > 0) {
        visibleWidth = static_cast<int>(aperture.Area.cx);
        visibleHeight = static_cast<int>(aperture.Area.cy);
        visibleOffsetX = static_cast<int>(aperture.OffsetX.value);
        visibleOffsetY = static_cast<int>(aperture.OffsetY.value);
    }
    visibleWidth = std::min(visibleWidth, static_cast<int>(width));
    visibleHeight = std::min(visibleHeight, static_cast<int>(height));
    visibleOffsetX = std::clamp(visibleOffsetX, 0, static_cast<int>(width) - visibleWidth);
    visibleOffsetY = std::clamp(visibleOffsetY, 0, static_cast<int>(height) - visibleHeight);

    Logf(
        L"Current video type: coded=%ux%u, visible=%dx%d at (%d,%d), subtype=%08X-%04X-%04X, fps=%u/%u",
        width,
        height,
        visibleWidth,
        visibleHeight,
        visibleOffsetX,
        visibleOffsetY,
        static_cast<unsigned>(subtype.Data1),
        subtype.Data2,
        subtype.Data3,
        m_frameRateNum,
        m_frameRateDen);

    if (subtype != MFVideoFormat_NV12) {
        SetError(L"Decoder did not output NV12", MF_E_INVALIDMEDIATYPE);
        return false;
    }

    const bool changed = (m_videoWidth != static_cast<int>(width)) ||
                         (m_videoHeight != static_cast<int>(height)) ||
                         (m_visibleWidth != visibleWidth) ||
                         (m_visibleHeight != visibleHeight) ||
                         (m_visibleOffsetX != visibleOffsetX) ||
                         (m_visibleOffsetY != visibleOffsetY);
    m_videoWidth = static_cast<int>(width);
    m_videoHeight = static_cast<int>(height);
    m_visibleWidth = visibleWidth;
    m_visibleHeight = visibleHeight;
    m_visibleOffsetX = visibleOffsetX;
    m_visibleOffsetY = visibleOffsetY;

    if (changed) {
        m_formatChanged = true;
    }
    return true;
}

bool VideoPipeline::CreateVideoProcessor() {
    ReleaseVideoProcessor();
    if (!m_videoDevice || !m_videoContext || m_videoWidth <= 0 || m_videoHeight <= 0) {
        SetError(L"Video processor prerequisites missing", E_UNEXPECTED);
        return false;
    }

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputFrameRate.Numerator = m_frameRateNum;
    content.InputFrameRate.Denominator = m_frameRateDen;
    content.InputWidth = static_cast<UINT>(m_videoWidth);
    content.InputHeight = static_cast<UINT>(m_videoHeight);
    content.OutputFrameRate.Numerator = m_frameRateNum;
    content.OutputFrameRate.Denominator = m_frameRateDen;
    content.OutputWidth = static_cast<UINT>(m_outWidth);
    content.OutputHeight = static_cast<UINT>(m_outHeight);
    content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

    HRESULT hr = m_videoDevice->CreateVideoProcessorEnumerator(
        &content, m_vpEnumerator.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"CreateVideoProcessorEnumerator failed", hr);
        return false;
    }
    hr = m_videoDevice->CreateVideoProcessor(
        m_vpEnumerator.Get(), 0, m_videoProcessor.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"CreateVideoProcessor failed", hr);
        return false;
    }

    D3D11_VIDEO_PROCESSOR_COLOR_SPACE inputColorSpace{};
    inputColorSpace.Usage = 0; // playback
    inputColorSpace.RGB_Range = FALSE;
    inputColorSpace.YCbCr_Matrix = TRUE; // BT.709
    inputColorSpace.YCbCr_xvYCC = FALSE;
    inputColorSpace.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
    m_videoContext->VideoProcessorSetStreamColorSpace(
        m_videoProcessor.Get(), 0, &inputColorSpace);

    D3D11_VIDEO_PROCESSOR_COLOR_SPACE outputColorSpace{};
    outputColorSpace.Usage = 0;
    outputColorSpace.RGB_Range = FALSE; // 0-255
    outputColorSpace.YCbCr_Matrix = FALSE;
    outputColorSpace.YCbCr_xvYCC = FALSE;
    outputColorSpace.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
    m_videoContext->VideoProcessorSetOutputColorSpace(
        m_videoProcessor.Get(), &outputColorSpace);

    m_videoContext->VideoProcessorSetStreamAutoProcessingMode(
        m_videoProcessor.Get(), 0, FALSE);
    m_videoContext->VideoProcessorSetStreamFrameFormat(
        m_videoProcessor.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);

    ComputeRects();
    Logf(
        L"Video processor ready: src=(%ld,%ld,%ld,%ld) dst=(%ld,%ld,%ld,%ld) clear=%d",
        m_srcRect.left,
        m_srcRect.top,
        m_srcRect.right,
        m_srcRect.bottom,
        m_dstRect.left,
        m_dstRect.top,
        m_dstRect.right,
        m_dstRect.bottom,
        m_clearBlack ? 1 : 0);
    return true;
}

void VideoPipeline::ReleaseVideoProcessor() {
    m_videoProcessor.Reset();
    m_vpEnumerator.Reset();
}

void VideoPipeline::ComputeRects() {
    m_outRect = RECT{0, 0, m_outWidth, m_outHeight};
    if (m_visibleWidth <= 0 || m_visibleHeight <= 0 || m_outWidth <= 0 || m_outHeight <= 0) {
        m_srcRect = RECT{};
        m_dstRect = RECT{};
        m_clearBlack = true;
        return;
    }

    const double videoAspect = static_cast<double>(m_visibleWidth) / m_visibleHeight;
    const double outputAspect = static_cast<double>(m_outWidth) / m_outHeight;

    if (m_cover) {
        // Keep the whole output filled and crop the source symmetrically (never overflow the
        // destination rect, which some video processors handle poorly).
        if (outputAspect > videoAspect) {
            // Output is wider than the video: crop top/bottom of the video.
            const int visibleHeight = static_cast<int>(
                std::lround(static_cast<double>(m_visibleWidth) / outputAspect));
            const int y = m_visibleOffsetY + (m_visibleHeight - visibleHeight) / 2;
            m_srcRect = RECT{
                m_visibleOffsetX,
                y,
                m_visibleOffsetX + m_visibleWidth,
                y + visibleHeight};
        } else {
            // Output is narrower than the video: crop left/right of the video.
            const int visibleWidth = static_cast<int>(
                std::lround(static_cast<double>(m_visibleHeight) * outputAspect));
            const int x = m_visibleOffsetX + (m_visibleWidth - visibleWidth) / 2;
            m_srcRect = RECT{
                x,
                m_visibleOffsetY,
                x + visibleWidth,
                m_visibleOffsetY + m_visibleHeight};
        }
        m_dstRect = RECT{0, 0, m_outWidth, m_outHeight};
        m_clearBlack = false;
    } else {
        int destWidth = m_outWidth;
        int destHeight = m_outHeight;
        if (videoAspect > outputAspect) {
            destHeight = static_cast<int>(
                std::lround(static_cast<double>(m_outWidth) / videoAspect));
        } else {
            destWidth = static_cast<int>(
                std::lround(static_cast<double>(m_outHeight) * videoAspect));
        }
        const int x = (m_outWidth - destWidth) / 2;
        const int y = (m_outHeight - destHeight) / 2;
        m_srcRect = RECT{
            m_visibleOffsetX,
            m_visibleOffsetY,
            m_visibleOffsetX + m_visibleWidth,
            m_visibleOffsetY + m_visibleHeight};
        m_dstRect = RECT{x, y, x + destWidth, y + destHeight};
        m_clearBlack = true;
    }
}

HRESULT VideoPipeline::SeekToStart() {
    PROPVARIANT position;
    PropVariantInit(&position);
    position.vt = VT_I8;
    position.hVal.QuadPart = 0;
    HRESULT hr = m_reader->SetCurrentPosition(GUID_NULL, position);
    if (FAILED(hr)) {
        LogHr(L"SetCurrentPosition(0) failed", hr);
    }
    return hr;
}

HRESULT VideoPipeline::ReadFrame(VideoFrame& frame, bool& endOfStream) {
    frame.sample.Reset();
    frame.timestamp = 0;
    endOfStream = false;
    m_heldSample.Reset();

    if (!m_reader) {
        return E_UNEXPECTED;
    }

    DWORD streamIndex = 0;
    DWORD flags = 0;
    LONGLONG timestamp = 0;
    ComPtr<IMFSample> sample;
    HRESULT hr = m_reader->ReadSample(
        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
        0,
        &streamIndex,
        &flags,
        &timestamp,
        sample.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"ReadSample failed", hr);
        return hr;
    }
    if (flags & MF_SOURCE_READERF_ERROR) {
        SetError(L"ReadSample reported MF_SOURCE_READERF_ERROR", E_FAIL);
        return E_FAIL;
    }

    if (flags & (MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED |
                 MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)) {
        if (!RefreshVideoType()) {
            return E_FAIL;
        }
        if (m_formatChanged && m_videoProcessor) {
            if (!CreateVideoProcessor()) {
                return E_FAIL;
            }
            m_formatChanged = false;
        }
    }

    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
        const HRESULT seekHr = SeekToStart();
        if (FAILED(seekHr)) {
            return seekHr;
        }
        endOfStream = true;
        return S_OK;
    }

    if (!sample) {
        return S_OK;
    }

    frame.sample = sample;
    frame.timestamp = timestamp;
    return S_OK;
}

bool VideoPipeline::PresentFrame(VideoFrame& frame, bool& deviceLost) {
    deviceLost = false;
    if (!frame.sample || !m_swapChain || !m_vpEnumerator || !m_videoProcessor) {
        SetError(L"PresentFrame: frame or presentation state missing", E_UNEXPECTED);
        return false;
    }

    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = frame.sample->GetBufferByIndex(0, buffer.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"GetBufferByIndex failed", hr);
        return false;
    }

    ComPtr<IMFDXGIBuffer> dxgiBuffer;
    hr = buffer.As(&dxgiBuffer);
    if (FAILED(hr)) {
        SetError(L"Decoded sample is not a DXGI buffer (hardware decode not active?)", hr);
        return false;
    }

    ComPtr<ID3D11Texture2D> texture;
    hr = dxgiBuffer->GetResource(IID_PPV_ARGS(texture.GetAddressOf()));
    if (FAILED(hr)) {
        SetError(L"IMFDXGIBuffer::GetResource failed", hr);
        return false;
    }
    UINT subresource = 0;
    hr = dxgiBuffer->GetSubresourceIndex(&subresource);
    if (FAILED(hr)) {
        SetError(L"IMFDXGIBuffer::GetSubresourceIndex failed", hr);
        return false;
    }

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputViewDesc{};
    inputViewDesc.FourCC = 0;
    inputViewDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    inputViewDesc.Texture2D.MipSlice = 0;
    inputViewDesc.Texture2D.ArraySlice = subresource;
    ComPtr<ID3D11VideoProcessorInputView> inputView;
    hr = m_videoDevice->CreateVideoProcessorInputView(
        texture.Get(),
        m_vpEnumerator.Get(),
        &inputViewDesc,
        inputView.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"CreateVideoProcessorInputView failed", hr);
        return false;
    }

    ComPtr<ID3D11Texture2D> backBuffer;
    hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(backBuffer.GetAddressOf()));
    if (FAILED(hr)) {
        SetError(L"SwapChain::GetBuffer failed", hr);
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            deviceLost = true;
        }
        return false;
    }

    if (m_clearBlack) {
        ComPtr<ID3D11RenderTargetView> rtv;
        if (SUCCEEDED(m_device->CreateRenderTargetView(
                backBuffer.Get(), nullptr, rtv.GetAddressOf()))) {
            const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            m_context->ClearRenderTargetView(rtv.Get(), black);
        }
    }

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputViewDesc{};
    outputViewDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    outputViewDesc.Texture2D.MipSlice = 0;
    ComPtr<ID3D11VideoProcessorOutputView> outputView;
    hr = m_videoDevice->CreateVideoProcessorOutputView(
        backBuffer.Get(),
        m_vpEnumerator.Get(),
        &outputViewDesc,
        outputView.GetAddressOf());
    if (FAILED(hr)) {
        SetError(L"CreateVideoProcessorOutputView failed", hr);
        return false;
    }

    m_videoContext->VideoProcessorSetStreamFrameFormat(
        m_videoProcessor.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
    m_videoContext->VideoProcessorSetStreamSourceRect(
        m_videoProcessor.Get(), 0, TRUE, &m_srcRect);
    m_videoContext->VideoProcessorSetStreamDestRect(
        m_videoProcessor.Get(), 0, TRUE, &m_dstRect);
    m_videoContext->VideoProcessorSetOutputTargetRect(
        m_videoProcessor.Get(), TRUE, &m_outRect);

    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.OutputIndex = 0;
    stream.InputFrameOrField = 0;
    stream.pInputSurface = inputView.Get();

    hr = m_videoContext->VideoProcessorBlt(
        m_videoProcessor.Get(), outputView.Get(), 0, 1, &stream);
    if (FAILED(hr)) {
        SetError(L"VideoProcessorBlt failed", hr);
        return false;
    }

    hr = m_swapChain->Present(0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        deviceLost = true;
        SetError(L"SwapChain::Present reported device loss", hr);
        return false;
    }
    if (FAILED(hr)) {
        SetError(L"SwapChain::Present failed", hr);
        return false;
    }

    m_heldSample = frame.sample;
    frame.sample.Reset();
    return true;
}
