# ADR-0001：用外部 ffmpeg 自动转码不兼容视频

- **状态**: Accepted
- **日期**: 2026-12-21
- **决策者**: 本次修复实现者（提交前待评审）
- **关联**: `decision-chain.md` D1–D12

## 背景

VideoWallpaper 只接受 H.264 8-bit 4:2:0（Base/Main/High）视频（判定见 `src/video_pipeline.cpp` 对 `MF_SOURCE_READER` 输出类型与 `ProbeVideoFile` 的逻辑）。用户选择 HEVC、AV1、VP9、H.264 10-bit/4:2:2 等文件时，旧行为只弹提示并默认取消，用户必须手动运行 `tools\prepare-media.ps1` 再重新选择。该路径是断头路，且错误提示不能说明具体原因（`SetCurrentMediaType(NV12)` 错误直接暴露英文 HRESULT，见 `src/video_pipeline.cpp:366` 旧文案）。

## 决策

在用户确认后调用**外部 `ffmpeg.exe`** 将不兼容视频转为 H.264 High / 8-bit 4:2:0(yuv420p) / CFR / 无音轨 MP4，并自动应用转换结果。ffmpeg 按顺序在 exe 目录、`tools\`、`bin\`、`PATH` 查找（`src/video_convert.cpp:559-584`）。输出默认在源文件旁 `<stem>-h264.mp4`，不可写时回退 `<exeDir>\media\converted\`（`:177-202`）；不改源文件；已有更新且兼容的输出直接复用（`:204-224`）。转换参数见 `:226-281`。

## 备选方案

| 方案 | 否决原因 |
|---|---|
| 只提示 + 保持手动脚本 | 本次要修的就是断头路体验 |
| 内置 Media Foundation 编码器 | 输入解码仍依赖系统扩展；色彩/CFR/封装实现量大；效果与稳定性不如 libx264 |
| 静态嵌入 ffmpeg | 体积/许可证/构建复杂度，违背最小依赖基线 |
| 覆盖原文件 | 不可接受的数据破坏风险 |

## 后果

- 运行时新增外部依赖 `ffmpeg.exe`；未安装时退化为仅提示。
- 输出占用额外磁盘、旧输出不自动清理（记录于 `tech-debt.md`）。
- 转换以子进程 + `TerminateProcess` 取消；取消/失败清理临时文件（`:761-772`）。
- 不引入新编译期依赖（仅 CMake 链接 `shcore` 以支持 `GetDpiForMonitor`，`CMakeLists.txt:57`）。

## 证据

- 构建：`build/bin/VideoWallpaper.exe` 15:21:41 晚于最后源码修改 `src/video_convert.cpp` 15:21:10（`summary.md` §4）。
- 运行时：`dist/wallpaper.log:584-588` 记录了一次真实转换成功并应用；`:585` 记录进度窗口尺寸 `946x375` @ dpi 192。
