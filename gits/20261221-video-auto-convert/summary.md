# 视频选择后自动转码（ffmpeg）— Summary

- **logid**: `20261221-video-auto-convert`
- **日期**: 2026-12-21
- **仓库**: `D:/work/web-desktop/video-wallpaper`（main，HEAD `69c7ceb`）
- **类型**: fix / feat（用户体验修复 + 新能力）
- **状态**: 已获主 agent 许可，本次提交并推送（add/commit/push 由 butler-git 执行）

## 1. 改什么

选择不兼容视频（非 H.264 8-bit 4:2:0，或无法解码）时，不再只是提示“否/取消”然后让用户自行处理，而是：

1. 弹出兼容性提示，默认按钮为「是(Y)/转换」；确认后自动调用**本机 ffmpeg** 转码为兼容格式并**直接应用**结果；选「否」则取消，当前壁纸不变。
2. 转码输出为源文件同目录的 `<原文件名>-h264.mp4`（目录不可写时回退到程序目录 `media\converted\`），**不修改原文件**；已存在且比源文件新的兼容输出会被复用。
3. 转码期间显示进度窗口（已用时 + 取消按钮），可取消；取消/失败都清理临时文件，不更改当前壁纸。
4. 未找到 ffmpeg 时只提示安装/放置方式，不应用不兼容视频。
5. 新增诊断 CLI `--convert-video "<路径>"`，复用与 GUI 完全相同的转换逻辑（不修改配置）。
6. 顺带修复两类错误可读性问题：
   - 场景初始化失败时，错误信息从泛化的“没有可用的显示器配置”改为含视频文件名 + 解码器错误原因（`src/main.cpp:1700-1709`、`:1730`）；显示器尺寸无效也会记录（`:1663`）。
   - `SetCurrentMediaType(NV12)` 失败改为“无法用系统解码器解码该视频（可能缺少对应的解码器扩展）”（`src/video_pipeline.cpp:366`）。
   - `VideoPipeline::Initialize` 现在在开头（而非 `Shutdown` 中）清理 `m_lastError`，避免初始化失败原因被 Shutdown 清掉（`src/video_pipeline.cpp:43`、`:151`；旧逻辑见 `git diff`）。
7. 提交前追加的两处体验修复：
   - 所有显示器都被停用时进入 idle 状态（`SceneStatus::Idle`）：不弹“无法启动视频壁纸”、不反复重试，安静留在托盘等待重新启用（`src/main.cpp:1625-1637`、`:1786-1800`、`:2062-2066`；`README.md:98`）。
   - 托盘每屏开关文案随状态变为“启用此显示器 / 停用此显示器”，避免点“启用”反而关闭（`src/main.cpp:1202-1206`；`README.md:92`）。

## 2. 为什么

- 用户直接选择 HEVC/AV1/VP9 或 H.264 10-bit/4:2:2 视频时，程序原本只提示“不兼容、请先手动运行 `tools\prepare-media.ps1`”，体验断头路：用户需要自己找脚本、自己处理输出路径、再重新选择。
- 目标：把“选到不兼容视频”从失败路径变成一次一键完成的自动修复，且**保守**（不覆盖原文件、默认按钮明确、失败绝不改当前壁纸、可取消）。

## 3. 变更范围（`git -C D:/work/web-desktop/video-wallpaper diff --stat`）

```
 CMakeLists.txt         |   2 +
 README.md              |  25 +-
 src/main.cpp           | 321 +++++++++++++++-----
 src/video_convert.cpp  | 776 +++++++++++++++++++++++++++++++++++++++++++++++++
 src/video_convert.h    |  32 ++
 src/video_pipeline.cpp |   4 +-
 6 files changed, 1079 insertions(+), 81 deletions(-)
```
新增未跟踪文件：
- `src/video_convert.h`（32 行）
- `src/video_convert.cpp`（776 行）

## 4. 验证证据（今天本机实际跑过）

- **构建**：最新构建 `build/bin/VideoWallpaper.exe` 与 `dist/VideoWallpaper.exe` 时间 15:30:01（385536 字节），晚于最后一次源码修改（`src/main.cpp` 15:29:46、`README.md` 15:29:47），说明当前二进制包含全部改动。
- **运行时（GUI 主路径）**：`dist/wallpaper.log` 第 584–588 行记录了一次真实转换：
  - 584: `Video convert: <ffmpeg 路径> -hide_banner ... -i D:\Downloads\_vw_gui_test.mp4 ... D:\Downloads\_vw_gui_test-h264.converting.mp4`
  - 586: `Video convert: success D:\Downloads\_vw_gui_test-h264.mp4`
  - 588: `Settings: using converted video: D:\Downloads\_vw_gui_test-h264.mp4`
- **视觉/进度窗口**：`dist/wallpaper.log` 第 585 行 `Video convert: progress dpi=192 window=946x375`（192 DPI 下窗口尺寸符合预期）。
- **运行时（idle 路径）**：`dist/wallpaper.log` 第 946、957、995 行（15:30:26–15:30:46）记录 `Scene: no display has wallpaper enabled; idling in tray`，对应 D13 的全停用 idle 行为。
- **验证说明**：我的角色（butler-git）仅做只读验证，未重新构建/未改源码；构建与运行时证据来自本会话之前的开发/验证动作与磁盘产物。**未自动化测试**（见 `tech-debt.md`）。

## 5. 不在本次范围

- 不做内置转码器（仍依赖外部 ffmpeg，见 `decision-chain.md` D1 / `adr/0001-ffmpeg-auto-convert.md`）。
- 不修改原视频文件、不自动删除旧的转换输出、不做转换进度百分比。
- 不处理多显示器同时选不同视频的并发转换（转换期间屏蔽托盘/热键，见 D7）。

## 6. 证据索引

- 细节：`detail.md`
- 决策：`decision-chain.md`、`adr/0001-ffmpeg-auto-convert.md`
- 欠账：`tech-debt.md`
- 教训：`lessons.md`
