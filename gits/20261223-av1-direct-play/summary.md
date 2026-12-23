# AV1 直接播放（不转码）

- 日期: 2026-12-23
- 仓库: `D:/work/web-desktop/video-wallpaper`（main，基线 `a980f95`）
- 类型: feat

## 改了什么

- `VideoProbeResult` 新增 `av1`。
- 新增 `CanDecodeAv1ToD3D11(path)`：真正建 D3D11 device + `IMFDXGIDeviceManager`，用
  `IMFSourceReader` 把 AV1 设成 NV12 输出，读 3 帧并确认 sample 是 `IMFDXGIBuffer`
  （`GetResource` 得到 `ID3D11Texture2D`）。任何一步失败都返回 false。
- `ProbeVideoFile`：AV1 的 `compatible` 取上述试解结果；失败仍沿用原有“提示 + 自动转换”的兼容路径。
- AV1 试解通过后新增选择弹窗 `AskAv1PlaybackChoice`：是(Y)=直接使用原文件（不转码）、
  否(N)=转成 H.264 30fps 后使用、取消=不改壁纸。转换分支复用原有
  `ConvertVideoToCompatible` 流程（已存在的 `-h264.mp4` 会按原逻辑复用）。
- 兼容性提示里补充“AV1 解码器无法输出 D3D11 NV12”的说明；ffmpeg 缺失时 AV1 的提示可引导用户选“是/Y”直接使用。
- 兼容性提示里补充“AV1 解码器无法输出 D3D11 NV12”的说明。
- `--probe-video` 日志多输出 `av1=1/0`；README 更新兼容性、推荐规格和验证记录。
- `dist/config.ini` 中主屏的视频已从 `...-h264.mp4` 切回原始 AV1 文件；旧 h264 文件保留未删。

## 实测证据

- 独立 MF 探测（1920×1080 AV1 Main 8-bit，60fps，`youtube-direct-kc8_8Af7C6U-1080p-60fps-399.mp4`）：
  - `MFCreateSourceReaderFromURL` OK；`SetCurrentMediaType(NV12 + D3D manager)` OK；
  - `MF_SA_D3D11_AWARE=1`；120/120 个 sample 都是 `IMFDXGIBuffer`；
  - 输出类型 `1920×1088`（visible 1920×1080），fps 60/1；120 帧约 282ms。
- 修改后 `--probe-video`：
  - `AV1 decode probe: D3D11 NV12 OK (3 frames)`
  - `Video probe: codec=AV1 ... fps=60/1 av1=1 compatible=1`
  - `Probe CLI result: ... readable=1 h264=0 av1=1 compatible=1`
  - H.264 对照仍为 `compatible=1`。
- 实际运行（新 exe，配置指向 AV1 原文件）：
  - `Source reader ready: ... decoder D3D11-aware=1`
  - `Current video type: coded=1920x1088, visible=1920x1080 ... fps=60/1`
  - `Pipeline ready: video=1920x1080 ... @ 60/1 fps, display=3840x2160, surface=1920x1080, cover=1, hw-aware=1`
  - `Scene: 1 monitor scene(s) created`，无错误。
- AV1 60fps 直接播放资源（两次 20–28s 采样）：VideoDecode 10.6–11.4%（H.264 30fps 时 6.3）、
  VideoProcessing 15.4–15.5%（7.4）、VideoWallpaper CPU 11–14% 单核；
  DWM 3D 7–10%（波动较大，与桌面内容有关）。无转码、无 h264 文件参与。
- 选择弹窗的实现已编译通过；未做自动化点击验证（托盘 → 选择视频 → 文件对话框 → 按 Y/N）。

## 边界

- 只放开 AV1；HEVC / VP9 / H.264 High10 等仍按原逻辑提示并转码。
- AV1 能否直接放取决于本机 Media Foundation 解码器 + D3D11 NV12 能力；检测失败仍可自动转码。
- AV1 原文件 60fps，而不转码就没有 60→30 的封顶，GPU 视频引擎负载约为转码后 30fps H.264 的 1.7–2 倍；
  但省掉约 1 小时 50 分转换和 13.45 GiB 输出文件。选“否(N)”会重新转码/复用已有 `-h264.mp4`。
- 旧 `...-h264.mp4`（13.45 GiB）仍在 Downloads，可人工确认后删除。
