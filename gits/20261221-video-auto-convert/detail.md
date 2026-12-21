# 改动细节（Detail）

行号均为**改动后**当前工作区文件行号；未特别说明即相对仓库 `D:/work/web-desktop/video-wallpaper/`。

## 1. `src/video_convert.h`（新增，32 行）

| 行 | 内容 |
|---|---|
| 7-13 | `struct VideoConversionRequest`：`sourcePath`、`width`、`height`、`fpsNum`、`fpsDen`（来自探测结果，用于缩放朝向与帧率）。 |
| 15-19 | `enum class VideoConversionResult { Success, Failed, Cancelled }`。 |
| 22 | `FindFfmpeg()`：在 exe 目录 / `tools\` / `bin\` / `PATH` 查找 ffmpeg，找不到返回空串。 |
| 24-32 | `ConvertVideoToCompatible(request, isCompatible, outputPath, error)` 契约：H.264 High 8-bit 4:2:0(yuv420p)、CFR、无音轨；输出在源文件旁（回退 `media\converted`）；复用更新的兼容输出；不改源文件；`isCompatible` 用于校验已有输出。 |

## 2. `src/video_convert.cpp`（新增，776 行）

- **参数安全**
  - `QuoteArg`（41-66）：按 MSVC 命令行规则给含空格/引号的路径加引号。
  - `BuildCommandLine`（68-75）：拼接 ffmpeg 命令行。
- **输出路径与复用**
  - `DirectoryWritable`（128-135）：用 `GetTempFileNameW` + `DeleteFileW` 探测目录可写。
  - `PathInUse`（139-159）+ `ChooseUniquePath`（161-175）：若目标被占用（如当前壁纸管线仍打开），自动改用 `-2`、`-3`… 后缀，避免覆盖正在播放的文件。
  - `BaseOutputPath`（177-202）：默认输出到源目录 `<stem>-h264.mp4`；源目录为空或不可写时回退到 `<exeDir>\media\converted\`。
  - `CanReuseExisting`（204-224）：仅当输出存在、`last_write_time(output) >= last_write_time(source)` 且 `isCompatible(output)` 为真时复用。
- **转码参数**（`BuildScaleFilter` 226-237；`BuildFfmpegArgs` 239-281）
  - 缩放：按源朝向限制在 1080p 框内（横 1920×1080 / 竖 1080×1920），`force_original_aspect_ratio=decrease:force_divisible_by=2`，不放大，保持偶数尺寸。
  - 编码：`-c:v libx264 -preset medium -crf 19 -profile:v high -level 4.0 -pix_fmt yuv420p`。
  - 帧率：源帧率在 1–30 fps 时保留 `fpsNum/fpsDen`，否则回退 `30/1`，并加 `-r` 强制 CFR（261-266）。
  - 其他：`-an`、`-map 0:v:0`、`keyint=60:min-keyint=60:scenecut=0:ref=2:bframes=0`（269）、`+faststart`、`-map_metadata -1`、bt709 色彩标记（270-275）。
- **进程执行**（`RunFfmpeg` 283-399）
  - 创建 ffmpeg 日志文件 + NUL 作为 stdin（288-312），`CreateProcessW` 隐藏窗口（314-341）。
  - 100ms 轮询等待；收到 `cancel` 则 `TerminateProcess` 并最多等 5s（343-361）。
  - 退出码 0 时校验临时文件大小 > 0，再用 `MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)` 原子替换到最终路径（376-390）；非 0 时拼出 `ffmpeg 退出码 0x…` + 日志末尾最多 1200 字符（`ShortenTail` 77-96、`ReadLogTail` 98-126）。
- **进度窗口**
  - `RequestCancel`（401-413）、`ProgressWndProc`（415-541）：STATIC 说明 + 已用时（`WM_TIMER` 250ms）+ 取消按钮；`WM_COMMAND(IDCANCEL)`、`WM_CLOSE` 走取消，ESC 由 `IsDialogMessageW`（737）转成 `IDCANCEL`。
  - `EnsureProgressClass`（543-555）。
  - `ConvertVideoToCompatible`（586-776）：
    - 查找 ffmpeg（594-598）→ 校验源文件存在（599-604）→ 计算输出基路径（606-609）→ 复用检查（610-614）→ 唯一路径 + 临时文件 `.converting.mp4`（616-618）。
    - 构建任务、日志路径（620-625）；创建进度窗口，按光标所在显示器居中并读取 DPI（639-684），`AdjustWindowRectExForDpi`（660-665）。
    - 工作线程跑 `RunFfmpeg`（710-724）；主线程消息泵 + `IsDialogMessageW` + `MsgWaitForMultipleObjectsEx(50ms)`（726-747），保证进度窗口可重绘/可取消。
    - 结束后清理：取消→删临时文件、返回 `Cancelled`（761-766）；失败→删临时文件、返回 `Failed`（767-772）；成功返回最终路径（773-775）。
    - `FindFfmpeg`（559-584）：exe 目录 → `tools\` → `bin\` → `SearchPathW`。

## 3. `src/main.cpp`（+248/-73）

| 行 | 改动 |
|---|---|
| 3 | `#include "video_convert.h"` |
| 51-55 | 新增 `enum class SceneStatus { Active, Idle, Failed }`（D13） |
| 128 | 新增 `bool g_convertingVideo = false;`（转换中标记） |
| 129 | 新增 `bool g_sceneIdle = false;`（全停用 idle 标记，D13） |
| 131-137 | 新增 `ScopedFlag`（RAII 设置/复位转换标记） |
| 926-963 | 原 `ConfirmVideoUse` 的提示文案抽取为 `BuildVideoIssueMessage`，补充“推荐格式”一行；可读内容不变 |
| 965-984 | `ConfirmVideoConvert`：默认按钮改为 `MB_DEFBUTTON1`（是/转换），文案说明“转换并应用 / 取消不改当前壁纸” |
| 986-994 | `ShowFfmpegMissing`：未找到 ffmpeg 的提示，明确不改当前壁纸 |
| 996-1004 | `ShowConversionFailure`：转换失败提示 + 错误详情 + 日志指引 |
| 1006-1016 | `MakeConversionRequest`：把探测结果映射到转换请求 |
| 1091-1139 | `Action::Video` 主流程：不兼容时 → 无 ffmpeg 提示（1098-1103）→ 确认（1104-1108）→ `ScopedFlag` 包裹调用 `ConvertVideoToCompatible`（1112-1117）→ 取消/失败分支（1118-1129）→ 再次 `ProbeVideoFile` 确认输出兼容（1130-1136）→ 用转换后路径替换 `videoPath`（1137-1138）→ 继续原有保存/应用逻辑 |
| 1202-1206 | 托盘每屏开关文案随状态变化：已启用显示“停用此显示器”，已停用显示“启用此显示器”；去掉 `MF_CHECKED` 勾选态（D14） |
| 1388-1394 | `ControllerWndProc` 开头：`g_convertingVideo` 为真时忽略 `kMsgTray`/`WM_COMMAND`/`WM_HOTKEY`，防止进度窗口消息泵期间重入第二个选择 |
| 1556 | `CreateScenes` 返回值由 `bool` 改为 `SceneStatus`（D13） |
| 1625-1637 | `CreateScenes`：所有候选配置均 `enabled=false` 时记录并返回 `SceneStatus::Idle`（D13） |
| 1663 | 显示器尺寸无效时写入 `g_lastSceneError` |
| 1700-1709 | 场景初始化失败：保存 `pipeline->LastError()`，`g_lastSceneError` 带上视频文件名与具体解码错误 |
| 1730 | 无任何场景时错误信息改为“没有成功创建任何显示器画面（视频可能无法解码，详情见日志）”，返回 `SceneStatus::Failed` |
| 1786-1800 | `RecreateScenes`：`Active` → 清 idle；`Idle` → 置 `g_sceneIdle`、清零失败计数/消息框标记、不再弹错或重试（D13） |
| 1880-1962 | `wWinMain` 诊断 CLI：`--probe-video` 与新增 `--convert-video` 合并解析（1888-1900）；`--convert-video` 复用 `ConvertVideoToCompatible` 并二次探测输出（1929-1958），日志写 `Convert CLI result/failed`，退出码 0 仅当输出兼容（1949） |
| 2029-2037 | 启动：`CreateScenes` 仅在 `Failed` 时走失败退出；`Idle` 时置 `g_sceneIdle`（D13） |
| 2062-2072 | 主循环：idle 时 200ms 泵消息；无实例时先尝试重建，再进入桌面层有效性检查（D13/D15） |

## 4. `src/video_pipeline.cpp`（+2/-2）

| 行 | 改动 |
|---|---|
| 43 | `m_lastError.clear()` 移到 `Initialize` 开头（`Shutdown` 后），确保初始化失败原因不被清空 |
| 123 | `Shutdown` 起点；其中移除原 `:153` 的 `m_lastError.clear()`（见 diff） |
| 366 | `SetCurrentMediaType(NV12)` 错误文案改为“无法用系统解码器解码该视频（可能缺少对应的解码器扩展）”，`g_lastSceneError` 可直接展示 |

## 5. `CMakeLists.txt`（+2）

| 行 | 改动 |
|---|---|
| 36 | `add_executable` 增加 `src/video_convert.cpp` |
| 57 | `target_link_libraries` 增加 `shcore`（`GetDpiForMonitor` 需要） |

## 6. `README.md`（+19/-6）

| 行 | 改动 |
|---|---|
| 92 | 每屏开关改为“启用此显示器 / 停用此显示器”，文字随状态变化（D14） |
| 98 | 全停用时安静留在托盘，不弹“无法启动视频壁纸”（D13） |
| 123 | 说明默认按钮为“是/转换”、确认后自动调用 ffmpeg、选“否”当前壁纸不变 |
| 124-125 | 说明输出路径、不修改原文件、复用规则、ffmpeg 查找位置与缺失行为 |
| 128 | “也可以不用自动转换，先手动跑 prepare-media.ps1” |
| 139 | 新增 `--convert-video` 用法 |
| 392 | 依赖说明：FFmpeg 运行时仅在自动转换或 `--convert-video` 时需要 |
| 485 | “15. 自动转码依赖 ffmpeg” 限制说明 |
| 502 | 文件清单新增 `video_convert.h/.cpp` |
