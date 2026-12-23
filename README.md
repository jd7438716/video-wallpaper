# Windows 11 视频动态壁纸（自研最小宿主）

[![Build](https://github.com/jd7438716/video-wallpaper/actions/workflows/build.yml/badge.svg)](https://github.com/jd7438716/video-wallpaper/actions/workflows/build.yml)
[![Release](https://github.com/jd7438716/video-wallpaper/actions/workflows/release.yml/badge.svg)](https://github.com/jd7438716/video-wallpaper/actions/workflows/release.yml)

> 当前版本：**1.0.0** · [下载发布包](https://github.com/jd7438716/video-wallpaper/releases)

一个只做一件事的原生 Windows 11 程序：把一段本地 H.264（或本机 Media Foundation 可解的 AV1）视频挂到桌面图标下面，GPU 硬件解码、GPU 视频处理器转色、DirectComposition 呈现；不需要声音、不需要预解码、不需要浏览器内核。

> **本仓库只包含源码、工具和配置。** 样本视频（`media/`）、`dist/` 构建产物和实机截图（`docs/wallpaper-verified.jpg`）不随仓库提交。GitHub Release 的便携包由 Actions 构建，并附带自动生成的占位视频；也可以自备视频，按 `tools/prepare-media.ps1` 生成媒体后再构建运行。

![应用/托盘图标](docs/icon-preview.png)

> 当前图标：各尺寸统一为圆角蓝色方块 + 白色播放三角，更简洁；同一份 ICO 资源嵌入 exe，用于 exe 文件图标、窗口类和托盘，不再使用系统默认应用图标。

## 1. 结论与选型

| 决策 | 选择 | 原因 |
|---|---|---|
| 读取/解码 | Media Foundation Source Reader，`MF_SOURCE_READER_D3D_MANAGER` + DXVA | CPU 只做调度；解码在 GPU 视频引擎完成 |
| 转色/缩放 | D3D11 `ID3D11VideoProcessor`（NV12 → BGRA） | GPU 固定功能模块，避免 CPU 每帧拷贝 |
| 呈现 | DirectComposition visual + composition swapchain | Windows 11 24H2+ 的 raised desktop 不组合子窗口的 GDI/重定向表面；DComp 视觉层才可靠 |
| 桌面挂载 | `Progman` / `WorkerW`（按窗口样式探测两套层级） | Windows 没有公开的动态壁纸 API，这是第三方可用的最低挂载点 |
| 视频编码 | H.264 High 8-bit yuv420p，无音频；AV1 可选 | H.264 系统内置解码器、兼容性最好；AV1 只有在实际试解通过（Media Foundation 可输出 D3D11 NV12）时才直接播放 |
| 音频 | 完全去除 | 壁纸不需要声音，少一个解码器/同步源 |
| 预解码 | 不做，流式解码 | 13 秒 900p 整段预解码约 434 MB NV12，远大于流式帧池；流式只需固定几帧缓冲 |
| 本机 resolution | 自动按源视频裁切尺寸建 surface，再由 DComp 缩放到物理屏幕 | 不在视频处理器里把 900p 硬放大到 2880×1800；本进程显存/显存带宽更低 |
| 多显示器 | 每个 `[monitor:*]` 配置独立视频、`fill` 和暂停覆盖 | 一个进程内为每屏建窗口 + 解码器 + DComp；最多 2 台已实机验证，3 台按相同机制扩展 |
| 图标 | 自绘多尺寸 ICO，嵌入 exe | 托盘、exe、窗口统一；小尺寸与托盘尺寸分别优化 |
| 开机启动 | 托盘“开机启动”勾选，写 `HKCU\...\Run` | 默认关闭，不擅自修改系统启动项；开关随时可取消 |

源文件：`D:\Downloads\机甲少女-第19集-大鸟-7721379859486883155.mp4`（HEVC Main 8-bit、1920×1074、30 fps、13.07 秒，带 HE-AACv2 音轨）。Windows 默认播放器提示需要额外解码器，通常就是缺少 HEVC 解码扩展；转成 H.264 后不再依赖它。

## 2. 立即运行

无需安装、无需管理员权限：

```powershell
.\dist\VideoWallpaper.exe
```

或双击 `dist\run.bat`。

- 启动后没有主窗口，只有一个托盘图标。
- 桌面被普通窗口（≥95% 工作区）遮住、全屏程序运行、锁屏、显示器关闭、进入休眠、或使用电池时，视频会自动暂停；桌面重新可见时自动恢复。
- 右键托盘图标：**暂停/继续播放**、**重新加载配置**、每块显示器一个子菜单（如 `1: 2880×1800 · DISPLAY1 ... · 已启用`）、**编辑配置文件**、**开机启动（勾选）**、**退出**。
- 双击托盘图标：暂停/继续。
- 全局热键：`Ctrl+Alt+P` 暂停/继续；`Ctrl+Alt+Shift+Q` 退出。
- **开机启动默认关闭**。勾选托盘菜单“开机启动”后写入 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` 的 `VideoWallpaper` 值，值是**当前运行的 exe 的绝对路径**（本机为 `D:\work\web-desktop\video-wallpaper\dist\VideoWallpaper.exe`），下一次登录会自动启动；再次点击即可删除。没有任何管理员权限或后台服务。

再次运行会静默退出（日志记录 “Another Video Wallpaper instance is already running”），不会弹窗；请从托盘操作当前实例。

停止后，程序窗口被销毁，原来的 Windows 静态壁纸自然露出；程序不会修改系统壁纸设置。

### 配置

编辑 `dist\config.ini`（根目录 `config.ini` 是模板；`tools\build.ps1` 只在 `dist\config.ini` 不存在时复制它）：

```ini
[wallpaper]
pause_on_battery=1
pause_on_fullscreen=1
pause_on_covered=1

; 只提供内容默认值；这里的 enabled 会被忽略
[monitor:primary]
video=media\wallpaper-900p.mp4
fill=cover

[monitor:2]
video=media\wallpaper-1080p.mp4
fill=contain
```

- **是否启用只由物理显示器自己的 `[monitor:hw-<硬件ID>]` section 决定**；托盘菜单启用/停用某块屏时会自动写入该 section。
- 没有 `hw-` section 的显示器一律视为陌生设备，**默认不启用**；换新屏、换扩展坞或休眠后拓扑变化都不会自动开始播放。
- 下面的 section key 只提供 `video` / `fill` / 暂停策略的内容默认值，**不再处理 `enabled`**（写了也会被忽略）：
  - `primary`：主屏。
  - `1`、`2`、`3`…：`EnumDisplayMonitors` 顺序，具体编号看 `wallpaper.log` 的 `Monitor N:` 行。
  - `DISPLAY1`、`DISPLAY2`…：显示器设备名（也接受 `\\.\DISPLAY1`），比编号更稳定，推荐日常使用。
- 启用隔离（唯一有效的启用开关）：
  - `[monitor:hw-<硬件ID>]` 里的 `enabled=1` 启用、`enabled=0` 停用该物理屏。
  - 手写 `primary`/数字/`DISPLAYn` section 的 `enabled` 不会启用任何显示器，避免主屏切换或编号变化带动陌生屏自动播放。
- 每个 section 可用独立 `video`、`fill`；`pause_on_battery` / `pause_on_fullscreen` / `pause_on_covered` 可覆盖 `[wallpaper]` 的全局默认值。`[wallpaper]` 里的 `video`/`monitor`/`fill` 只在完全没有 `[monitor:*]` section 时作为旧版内容默认值生效，**同样不能启用显示器**。
- 示例里的 `[monitor:2]` 只提供竖屏内容默认值；要同开需在托盘菜单里启用该屏，或手写它的 `[monitor:hw-...]` 并设 `enabled=1`。
- 家里第三台显示器：可以加一段 `[monitor:3]`（或 `[monitor:DISPLAY3]`）提供内容默认值，再在托盘里启用它。配置里的显示器不存在时会被跳过并写日志。
- 菜单会自动为每块屏写入 `[monitor:hw-<硬件ID>]` section；手工的 `primary`/数字/`DISPLAYn` section 仍可作为内容默认值，但同一块屏上 `hw-` section 优先，且只有 `hw-` section 能控制启用。
- 想让壁纸在最大化窗口后面继续播放：把对应 section 的 `pause_on_covered=0`。
- 想要更清晰：把对应 `video` 改成 `media\wallpaper-1080p.mp4`。在 2880×1800 屏幕上 1080p 更锐利，显存/带宽略高。
- 重新加载：托盘“重新加载配置”会重新读取 INI 并重建所有显示器；托盘“编辑配置文件”会用系统默认关联打开 INI。

### 显示器设置（推荐：菜单修改，不用手改 INI）

右键托盘，直接选择 `编号: 分辨率 · 设备名`（菜单第二层就是显示器列表，末尾显示 `已启用` / `已停用`，不再有“显示器设置”这一层）：

- **启用此显示器 / 停用此显示器**：切换该屏是否显示视频壁纸（文字随当前状态变化，避免点“启用”反而把已启用的屏关掉）；
- **选择视频...**：打开文件选择对话框，选中后自动启用该屏；
- **裁切填满 (cover)** / **保留黑边 (contain)**：该屏的填充方式。

这些操作会立即写入 `config.ini` 的 `[monitor:hw-<硬件ID>]` section 并热重载，不需要重启或手动编辑文件。

如果所有显示器都被设为停用，程序会安静地留在托盘（不弹“无法启动视频壁纸”错误），壁纸不再显示，直到你在菜单里重新启用某块屏，或把对应 `[monitor:hw-...]` 的 `enabled` 改为 `1` 后重新加载。

自动识别逻辑：

- 每块显示器用 Windows 的显示器 DeviceID（硬件 ID，日志里显示为 `hw-...`）识别，而不是 `DISPLAY1`/`DISPLAY2` 编号。
- 办公室和家里的外接屏各自配置一次后，下次插上会自动匹配对应配置；笔记本内屏也会被记为独立设备。
- **未配置的新显示器默认停用**，不会播放；它仍会显示默认内容（`[wallpaper]` 的默认视频 / cover）在菜单里，选中“启用此显示器”时才写入硬件 section 并开始播放。
- 同一台显示器在两个地点使用时会沿用同一份配置；如果要“同一块屏在办公室和家里显示不同内容”，需要额外的按布局/地点切换功能，当前未实现。
- 换接口、换扩展坞，或系统把两台同型号显示器识别为相同 DeviceID 时，可能被当成新设备或共用配置，需要重新设置一次。
- 菜单覆盖启用/视频/填充三项；暂停策略和其他高级项仍在 INI 中，高级用户可用“编辑配置文件”。

### 更换背景与格式要求

最省事：右键托盘 → 选择对应显示器 → **选择视频...**；`fill` 也可在同一菜单里改。程序会自动写入该显示器的硬件配置并热重载。

等价的手工方式：

1. 把新视频放进 `media\`（或任意绝对/相对路径）。
2. 编辑对应 `[monitor:*]` 的 `video=`，保存。
3. 右键托盘 → **重新加载配置**，无需重启程序。

选择文件后，程序会先用 Media Foundation 读取首个视频流的编码信息：

- H.264 Base/Main/High（8-bit 4:2:0）直接接受；
- AV1：先用 Media Foundation 实际试解，能输出 D3D11 NV12 帧则视为可播放。选中后会弹窗让你选：是(Y) 直接使用原文件（不转码、保持源帧率，GPU 负载较高）/ 否(N) 先转成 H.264 30fps 再使用（省 GPU 视频引擎负载，但转换耗时、输出文件大）/ 取消。没有可用 AV1 解码器时仍走兼容性提示/自动转换；
- H.264 High 10 / 4:2:2 / 4:4:4，以及 HEVC、VP9 等其它非 H.264 编码，会弹出兼容性提示；
- 提示默认按钮是“是/转换”：确认后程序会自动调用 ffmpeg 转成 H.264 High、8-bit 4:2:0、CFR、无音轨的 MP4，再应用转换结果；选择“否”则取消，当前壁纸不变；
- 自动转换的输出写在源文件同目录的 `<原文件名>-h264.mp4`（目录不可写时写到程序目录的 `media\converted\`），**不会修改原文件**；同源文件已存在且更新的兼容输出会被直接复用；
- 自动转换需要 ffmpeg：把 `ffmpeg.exe` 放到程序目录（或程序目录的 `tools\`、`bin\`）或加入 `PATH`；未找到 ffmpeg 时只提示，不会应用不兼容的视频；
- 无法读取、没有视频流或文件损坏时，也会弹出提示，可以尝试用 ffmpeg 转换。

提示里会显示编码、H.264 profile、分辨率和帧率。也可以不用自动转换，先手动运行 `tools\prepare-media.ps1` 转成兼容文件再选择。单独检查某个文件可以用：

```powershell
dist\VideoWallpaper.exe --probe-video "C:\path\to\video.mp4"
```

结果会写入 `dist\wallpaper.log`，不会打开界面或修改配置。

也可以用与弹窗相同的转换逻辑单独转换（会显示进度窗口，不会修改配置）：

```powershell
dist\VideoWallpaper.exe --convert-video "C:\path\to\video.mp4"
```

输出路径和结果写入 `dist\wallpaper.log`。同样需要 ffmpeg 在程序目录或 `PATH` 中。

运行时推荐的背景视频：

| 要求 | 推荐 | 说明 |
|---|---|---|
| 容器 | MP4 | 本地文件；运行时不做网络流 |
| 视频编码 | H.264 High，8-bit 4:2:0（`yuv420p`）首选 | 系统内置解码器，硬件解码兼容性最好，不依赖扩展；AV1 需本机 Media Foundation 解码器能输出 D3D11 NV12（本机可用，但跨机器兼容性不如 H.264） |
| 帧率 | 恒定帧率 24/25/30 fps | 本程序按媒体帧率调度；VFR 视频的建议先转成 CFR |
| 音频 | 无音轨（`-an`） | 程序只选视频流；带音轨也不会播放，但转码删除更干净 |
| 颜色 | SDR BT.709 limited | 不支持 HDR/10-bit/alpha |
| 分辨率 | 900p 或 1080p 源即可 | 低于屏幕会由 DWM 放大；不建议 4K60 这种高解码负载 |
| 循环 | 第 0 帧为关键帧、2 秒 GOP、`+faststart` | 短循环；时长不限，流式解码，不预解码 |

使用 `tools\prepare-media.ps1` 可以按上述规格重新生成 900p/1080p 两份无音轨素材。

### 视频比例与显示器比例不一致

程序**不拉伸**视频，每个显示器独立按 `fill` 处理：

- `fill=cover`（默认）：保持视频比例，裁掉超出部分，铺满目标显示器。16:9 视频放到 16:10 主屏时主要裁左右；放到竖屏时会裁掉大量左右，不建议。
- `fill=contain`：保持完整画面，按比例居中，空余部分填黑边。适合竖屏/异形比例显示器，或希望看到完整画面的场景。
- `fill` 是每个 `[monitor:*]` 独立设置的；例如主屏 `cover`、副屏 `contain`。
- 更换显示器分辨率、旋转或缩放后，程序会检测到并重建对应场景；如果视频和新比例仍不匹配，仍按上述规则处理。

最佳体验是为每个显示器准备匹配比例的素材（例如竖屏用 9:16 视频）；否则用 `contain` 接受黑边，或用 `cover` 接受裁切。

### 日志

`dist\wallpaper.log`（UTF-8）。超过 1 MB 时轮转为 `wallpaper.log.1`。日志会记录：
- 桌面层级是 `raised` 还是 `classic`
- 源视频的 coded/visible 尺寸、帧率、是否 D3D11-aware
- surface/display 尺寸
- 策略暂停/恢复原因（覆盖、全屏、锁屏、显示关闭、休眠、电池）
- 循环、退出

## 3. 架构与关键实现

```
 本地 H.264 MP4（无音轨）
        │  Source Reader：只选视频流，MF_SOURCE_READER_D3D_MANAGER 启用 DXVA
        ▼
 GPU 视频解码引擎 ──► NV12 纹理（D3D11 texture array 的某个 slice）
        │  ID3D11VideoProcessor：NV12 → BGRA，裁切/缩放
        ▼
 DComp composition swapchain（本机 1440×900）
        │  IDCompositionVisual 的 transform 放大到物理窗口（2880×1800）
        ▼
 子窗口挂在 Progman（图标 SHELLDLL_DefView 之下、shell WorkerW 之上）
        │  DWM 合成
        ▼
 2880×1800 屏幕
```

### 3.1 桌面挂载（本机为什么是 raised）

Windows 11 24H2（从 build 26100.2454 起）把“raised desktop”引入桌面层级：

```
Progman（WS_EX_NOREDIRECTIONBITMAP）
  ├─ SHELLDLL_DefView（WS_EX_LAYERED，桌面图标）
  └─ WorkerW（shell 的壁纸 visual 宿主）
```

旧版本则是顶层窗口中的 `WorkerW` 持有一个 `SHELLDLL_DefView`，壁纸窗口作为它的子窗口。本程序运行时探测：

- 若 `Progman` 带 `WS_EX_NOREDIRECTIONBITMAP`，判定为 raised：
  - 只在 `Progman` 没有子 `WorkerW` 时发送 `0x052C`（WPARAM=0xD，LPARAM=0x1）；
  - 把渲染窗口改成 `WS_CHILD` 后 `SetParent(progman)`；
  - `SetWindowPos(hwnd, SHELLDLL_DefView, ..., SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE)` 放到图标层下方；
  - 把 shell 的 `WorkerW` 推到 `HWND_BOTTOM`。
- 否则走经典分支：找到拥有 `SHELLDLL_DefView` 的顶层窗口，取它后面的顶层 `WorkerW`，挂进去。

发送 `0x052C` 前先检测，避免已有 WorkerW 时反复触发 Explorer 重建。启动、显示变化、`TaskbarCreated` 和会话解锁后会重新探测并重建场景。

**为什么用 DirectComposition 而不是普通窗口/SwapChainForHwnd**：raised desktop 的 Progman 没有重定向表面，GDI 绘制、blt 模型呈现、`UpdateLayeredWindow` 的内容都不会被组合；必须把窗口绑定到 DComp target，通过 visual tree 呈现 composition swapchain。本机实测截图证明该路径有效。

**退出/崩溃**：渲染窗口是 Progman 的子窗口。程序正常退出或崩溃后窗口消失，静态壁纸露出，不需要修改系统壁纸。程序不会在退出时调用 `SPI_SETDESKWALLPAPER`（在 raised desktop 上这会破坏 WorkerW 层级）。

### 3.2 解码与呈现

- `MFCreateSourceReaderFromURL`，属性：
  - `MF_SOURCE_READER_D3D_MANAGER` = `IMFDXGIDeviceManager`
  - `MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS` = TRUE
  - `MF_SOURCE_READER_DISABLE_DXVA` = FALSE
- `SetStreamSelection(ALL_STREAMS, FALSE)`，只选 `FIRST_VIDEO_STREAM`，不创建音频解码器。
- `SetCurrentMediaType(FIRST_VIDEO_STREAM, NV12)`，让解码器直接输出 GPU 驻留的 NV12。
- 解码器输出可能经过 macroblock 对齐：例如 900p 的 coded 尺寸是 1600×912，而 `MF_MT_MINIMUM_DISPLAY_APERTURE` 给出可见区域 1600×900。程序读取 aperture，只把可见区域送给视频处理器，避免底部黑边和比例误差。
- `ID3D11Multithread::SetMultithreadProtected(TRUE)`：MF 的解码工作线程与我们的视频处理器/呈现共用 D3D11 设备，开启多线程保护后循环点稳定。
- 解码输出用 `IMFDXGIBuffer` 直接取 `ID3D11Texture2D` 和 subresource，不经过 CPU 像素拷贝。
- 视频处理器：NV12（BT.709 limited）→ BGRA（full RGB）；按 `cover/contain` 计算源/目标矩形。
- 本机自动选择 surface 尺寸：`surface = 源视频可见裁切尺寸`（16:10 输出下 900p 源为 1440×900），DComp visual 用缩放矩阵放大到 2880×1800。这样视频处理器只做转色/crop（本进程 VideoProcessing 引擎约 5%，全尺寸输出曾约 19%），把放大交给 DWM 合成。
- 每个成功呈现的 `IMFSample` 额外持有一帧到下一次 `ReadSample` 前，降低解码器过早复用表面的风险。
- 帧节奏：每个显示器实例按自己的媒体帧率（CFR）独立调度，用高精度 waitable timer + QPC 等待；`Present(0, 0)` 由 DComp/DWM 合成。当前不追踪可变帧率时间戳，VFR 素材建议先转成 CFR。
- 多显示器：一个进程内为每个 `[monitor:*]` 建独立子窗口、DComp visual、D3D11 设备、Source Reader 和视频处理器；主循环轮流调度，每个实例有独立的暂停/恢复状态。
- 循环：读到 `MF_SOURCE_READERF_ENDOFSTREAM` 后 `SetCurrentPosition(0)`；重置调度。编码时保证第 0 帧为关键帧、2 秒 GOP。

### 3.3 暂停策略

每 500 ms 轮询一次环境状态（`UpdateEnvironmentState`）：

| 条件 | 行为 | 配置 |
|---|---|---|
| 任何可见顶层窗口覆盖**该显示器**工作区 ≥95% | 仅暂停该显示器 | `pause_on_covered` |
| `SHQueryUserNotificationState` 为 D3D 独占全屏 / BUSY | 暂停 | `pause_on_fullscreen` |
| 会话锁定/注销 | 暂停 | 始终 |
| 显示器关闭（`GUID_CONSOLE_DISPLAY_STATE`） | 暂停 | 始终 |
| 系统挂起 | 暂停 | 始终 |
| 电池供电或省电模式 | 暂停 | `pause_on_battery` |
| 用户托盘/热键暂停 | 暂停 | 手动 |

每个显示器的暂停状态独立计算；不暂停时才会继续 `ReadSample`，所以“桌面被覆盖”不会空转解码。恢复时会重置节奏，避免追帧。

## 4. 源视频与转码

源文件（用户提供）：

| 项 | 值 |
|---|---|
| 容器 | MP4 |
| 视频 | HEVC / H.265 Main，8-bit yuv420p，1920×1074，30 fps，约 2.2 Mbps |
| 时长 / 帧数 | 13.07 s / 392 帧 |
| 音频 | HE-AACv2，44.1 kHz，2 声道（已丢弃） |
| 颜色 | BT.709 limited |

转码产物：

| 文件 | 规格 | 约大小 |
|---|---|---|
| `media/wallpaper-900p.mp4` | H.264 High 4.0，1600×900，30 fps，8-bit 4:2:0，无音轨 | 14.9 MiB |
| `media/wallpaper-1080p.mp4` | H.264 High 4.0，1920×1080，30 fps，8-bit 4:2:0，无音轨 | 18.6 MiB |

命令（由 `tools/prepare-media.ps1` 封装）：

```powershell
ffmpeg -i input.mp4 -an -map 0:v:0 -c:v libx264 -preset slow -crf 19 `
  -profile:v high -level 4.0 -pix_fmt yuv420p -r 30 `
  -x264-params "keyint=60:min-keyint=60:scenecut=0:ref=2:bframes=0" `
  -movflags +faststart -map_metadata -1 `
  -color_primaries bt709 -color_trc bt709 -colorspace bt709 -color_range tv `
  -vf "scale=1600:900:force_original_aspect_ratio=increase:flags=lanczos,crop=1600:900" `
  media\wallpaper-900p.mp4
```

要点：
- `-an` 彻底删除音轨；运行时也不选音频流。
- H.264 High 8-bit 4:2:0 是硬件解码兼容性最稳的组合，默认素材仍用它；AV1 仅在兼容性检测通过时直接播放（见第 2 节）；不要用 10-bit 或 HEVC 做默认素材。
- `-bf 0`、`ref=2` 减少解码参考帧/帧池；`keyint=60`（2 秒）保证循环重启的关键帧距离。
- `+faststart` 让 moov 在文件头，循环 seek 更快。
- 颜色标签用 BT.709 limited，运行时视频处理器也按 BT.709 limited 处理。

> 原视频底部有“Danior 大鸟”水印，本方案原样保留。

## 5. 资源实测

测试条件：Windows 11 Pro build 26300，Intel Arc 核显，主屏 2880×1800，900p 素材，surface 1440×900，30 fps；使用 20 秒采样；测试时视频正在播放（桌面可见），22 个逻辑处理器。以下内存单位按 1 MB = 1,048,576 字节换算。

### 5.1 视频可见时的忙碌状态

| 指标 | 测量值 | 说明 |
|---|---|---|
| CPU | 1.953 s / 20 s | 单个逻辑核心的 9.77%；任务管理器风格（全机 22 线程）约 0.44% |
| GPU VideoDecode | 平均 4.85% | 解码引擎，按进程/引擎计数 |
| GPU VideoProcessing | 平均 5.05% | NV12→BGRA + 裁切，已由 surface 自动选择优化 |
| GPU 3D | 平均 1.9% | DComp/窗口相关 |
| GPU Copy | 0% | 无 CPU 回读/拷贝 |
| DWM 3D | 平均 10.7% | 合成/放大；无壁纸程序时的静态基线约 4.1%（同渲染路径先前测得） |
| 工作集 | 约 153–167 MB | `WorkingSet64`，随系统 trim 与是否刚重载配置浮动 |
| 私有内存 | 约 133–138 MB | `PrivateMemorySize64` |
| GPU 共享内存 | 约 80 MB | 核显共享内存；`TotalCommitted` 约 90 MB |
| 线程 | 13–15 | |

### 5.2 桌面被覆盖、策略暂停后的空闲状态

| 指标 | 测量值 |
|---|---|
| CPU | 0.016 s / 10 s = 单核 0.16%（全机 0.01%） |
| 工作集 / 私有内存 | 约 150–151 MB / 约 133 MB（暂停 30 秒后）；长时间暂停后系统可进一步 trim，实测可降到约 72 / 60 MB |
| 线程 | 10–13 |
| GPU 引擎 | 无非零计数（暂停后不提交解码/呈现） |

### 5.3 优化前后对比（本机）

| 项目 | 全尺寸 surface（2880×1800 视频处理器输出） | 当前自动 surface（1440×900）+ DComp 放大 |
|---|---|---|
| 本进程 VideoProcessing | 约 19% | 约 5.05% |
| 共享 GPU 内存 | 约 115 MB | 约 80 MB |
| 工作集 / 私有 | 156.1 / 141.5 MB | 约 153–167 / 133–138 MB |
| DWM 3D | （未单独测） | 活跃时约 10.7%（静态基线 4.1%） |
| CPU（单核口径） | 约 8.1% | 约 9.8% |

解释：把 900p 放大到 2880×1800 从视频处理器挪到 DWM，降低了本进程视频引擎和显存占用；DWM 承担放大后自身 3D 占用上升，CPU 略高。综合来看更省显存，GPU 总账接近；如果只追求“进程自己 GPU 百分比低”，自动 surface 更好。若想回到全尺寸输出，可以把 `video_pipeline.cpp` 里自动 surface 的分支去掉，强制 `m_outWidth = m_displayWidth`。这属于后续可选优化，不影响当前可用性。

### 5.4 测量方法

```powershell
# CPU/内存
Get-Process VideoWallpaper | Select-Object Id,WorkingSet64,PrivateMemorySize64,Threads,Handles
# GPU 分引擎（按 PID 过滤）
Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUEngine |
  Where-Object Name -like "*pid_<PID>*" | Select-Object Name,UtilizationPercentage
# GPU 进程内存
Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory |
  Where-Object Name -like "*pid_<PID>*" | Select-Object SharedUsage,TotalCommitted
```

注意：
- GPU 各引擎百分比不是直接相加的；VideoDecode 4.85% + VideoProcessing 5.05% 并不表示总 GPU 9.9%，还取决于引擎并行、DWM 合成和显示刷新。
- 核显上的“显存”最终来自系统内存；笔记本要按 RAM 预算看。
- 暂停后 CPU/GPU 会降到接近零；工作集是否明显缩小取决于 Windows trim 时机，本机暂停 30 秒后仍在约 150 MB 附近，继续暂停后会进一步下降（实测约 72 MB）。
- 多显示器会线性增加解码器/显存占用：本机同时启用主屏 900p + 竖屏 1080p 测试时，工作集约 273 MB、私有内存约 249 MB（两个回放实例）。
- 这些数字是本机、本素材、本分辨率下的量级，不是对所有机器/素材的保证。

## 6. 验证记录

| 验证项 | 结果 | 证据 |
|---|---|---|
| raised desktop 挂载（build 26300） | 通过 | 日志 `raised topology`，截图中壁纸在图标下 |
| H.264 硬件解码 | 通过 | `decoder D3D11-aware=1`，GPU VideoDecode 引擎有计数 |
| 视频循环 | 通过 | 新旧构建均观察到多轮 `video loop` |
| 桌面覆盖自动暂停/恢复 | 通过 | `Policy pause=1 ... covered=1` / `Policy pause=0 ... covered=0` |
| 多显示器独立配置 | 通过 | 同时启用 2 台：主屏 900p/`cover`、竖屏 1080p/`contain`；日志分别创建 `Monitor 1`、`Monitor 2` scene |
| 设备名 section key | 通过 | 临时使用 `[monitor:DISPLAY2]` 成功匹配并创建第二块屏 |
| 菜单写硬件配置 | 通过 | 模拟菜单命令启停副屏、切换 cover/contain，写入 `[monitor:hw-...]` 并热重载；文件选择对话框可打开 |
| 视频编码检测 | 通过 | `--probe-video`：H.264 Constrained Baseline / High（8-bit）兼容；HEVC Main10、H.264 High10 不兼容；菜单选择路径已接入提示 |
| AV1 直接播放（2026-12-23） | 通过 | 1080p60 AV1 Main 8-bit：`--probe-video` 先试解 3 帧得到 `AV1 decode probe: D3D11 NV12 OK` 且 `compatible=1`；不转码直接进入管线，日志 `decoder D3D11-aware=1`、`Pipeline ready ... @ 60/1 fps`；不再需要 `-h264.mp4` |
| AV1 转换 / 直接选择（2026-12-23） | 已实现，未自动化点击 | 选中可解码 AV1 后弹窗：是(Y)=直接使用，否(N)=转 H.264 30fps 后使用，取消=不改壁纸；要转换时复用的仍是原有自动转换流程 |
| 按硬件 ID 自动匹配 | 通过 | 日志输出两块屏的 `hw-...` 键；硬件 section 优先级高于 legacy section |
| 陌生显示器默认停用 | 通过 | 只有 `primary`/数字/设备名 section、没有 `hw-` section 的显示器不会创建 scene；日志记录“has no hardware profile; disabled by default” |
| 办公室/家里跨地点自动应用 | 机制就绪，未实机 | 按 monitor DeviceID 记忆；未在两个地点实际插拔验证 |
| 选择视频的实际选中 | 未自动化验证 | 文件选择对话框可打开；选中文件由用户操作 |
| 每屏独立暂停 | 部分通过 | 两台都启用时，主屏被覆盖只出现 `Monitor 1 ... policy pause=1`，Monitor 2 未暂停（未单独等待其完整循环） |
| 自定义图标 | 通过 | 简化的蓝色圆角方块 + 白色播放三角；`ExtractAssociatedIcon` 得到图标；`Shell_NotifyIconGetRect` 返回托盘图标矩形 |
| 托盘图标与全局热键注册 | 通过 | `Shell_NotifyIconGetRect` 返回图标矩形；在另一进程尝试注册相同组合键返回 1409（已被本程序占用） |
| 暂停/继续/退出消息处理 | 通过 | 以 `PostMessage(WM_HOTKEY)` 测试；托盘菜单点击和实际物理按键未逐项测试 |
| 开机启动开关 | 通过 | 通过菜单切换，`HKCU\...\Run\VideoWallpaper` 出现/删除；默认未开启 |
| 正常退出 | 通过 | 退出后进程消失、渲染窗口销毁 |
| Explorer 重启重挂载 | 通过 | 杀掉并自动重启 explorer 后日志显示 `TaskbarCreated`、旧窗口销毁、新窗口 attach、管线重建 |
| 连续重复启动 | 5/5 通过 | 最终多屏构建每次均出现 `scene(s) created` |
| 长时间循环 | 通过 | 此前单屏构建以 `pause_on_covered=0` 运行约 2 分 20 秒、10 轮；最终构建在多屏/单屏场景也持续循环运行 |
| 全屏/锁屏/显示关闭/休眠/电池策略 | 代码已实现，**未实机逐项验证** | 需要后续测试 |
| 3 台显示器 / 虚拟桌面 / HDR / 多显示器不同 DPI | **未验证** | 机制支持任意数量 section；本机只有 2 台 |

> 需要说明：这是原型级宿主，不是经过长期兼容性认证的商业软件。Windows 对桌面层级的改动可能让它失效；失效时会记录日志并重试，不会修改系统壁纸或破坏 Explorer。

## 7. 构建

依赖：
- Windows 11
- Visual Studio（MSVC C++ 工具链；安装“使用 C++ 的桌面开发”）
- CMake（3.20+）
- Ninja（VS 自带或单独安装；没有 Ninja 时脚本回退到 NMake Makefiles）
- FFmpeg（构建时生成/转换媒体时需要；运行时仅在自动转换不兼容视频或使用 `--convert-video` 时需要）

构建并同步到 `dist`：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\build.ps1
```

脚本通过 `vswhere.exe` 选择可用 MSVC 工具链，优先选自带 Ninja 的安装；然后执行 CMake 配置/构建，并把 exe、配置、媒体、README、截图、图标预览和 `run.bat` 复制到 `dist`。

手动构建（示例）：

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

`build\bin\VideoWallpaper.exe` 是构建产物。根目录 `dist\VideoWallpaper.exe` 是可直接运行的已构建版本（静态链接 C runtime）。

### 版本号

- `VERSION` 是唯一的版本来源，格式 `major.minor.patch`（当前 `1.0.0`）。
- CMake 读取它，并写入 exe 的 `FileVersion` / `ProductVersion`；程序日志、托盘提示和托盘菜单也会显示版本。
- Release 标签必须与版本一致：`VERSION=1.0.0` 对应 tag `v1.0.0`。
- 升版本：修改 `VERSION` → 提交 → 打新 tag 并推送：

```powershell
git tag -a v1.0.0 -m "Video Wallpaper 1.0.0"
git push origin v1.0.0
```

### GitHub Actions 构建与发布

仓库包含两个工作流：

- `Build`：push 到 `main`、PR 或手动触发时，执行 `tools/build.ps1`，上传 exe 构建产物。
- `Release`：push `v*` tag（或手动触发）时，安装 FFmpeg、生成占位媒体、执行构建、打包并上传 artifact；**只有 tag 推送才会自动创建 GitHub Release**。手动触发 `Release` 只用于验证构建和打包。

Release workflow 会：

1. 校验 tag 与 `VERSION` 完全一致（不一致则失败）；
2. 生成 `media\wallpaper-900p.mp4` / `wallpaper-1080p.mp4` 两个原始占位视频；
3. 构建并生成 `release\VideoWallpaper-vX.Y.Z-win64.zip`、`release\VideoWallpaper-vX.Y.Z-win64.exe`、`release\SHA256SUMS.txt`；
4. 将 zip、exe 和 SHA256 文件附加到 GitHub Release，并追加自动生成的变更说明。

本地复现同样的发布包（需要本机有 FFmpeg；`-Force` 会覆盖现有媒体）：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\make-placeholder-media.ps1 -Force
powershell -ExecutionPolicy Bypass -File .\tools\build.ps1
powershell -ExecutionPolicy Bypass -File .\tools\make-release.ps1
```

release zip 里包含：`VideoWallpaper.exe`、`config.ini`、`media\`（占位视频或自备媒体）、`README.md`、`run.bat`、`docs\icon-preview.png`。未签名 exe 可能触发 SmartScreen。

重新生成媒体：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\prepare-media.ps1 `
  -Source "D:\Downloads\机甲少女-第19集-大鸟-7721379859486883155.mp4"
```

可选的开机自启动（不会自动执行，需用户主动运行）：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\install-startup.ps1
powershell -ExecutionPolicy Bypass -File .\tools\install-startup.ps1 -Remove
```

脚本与托盘“开机启动”开关写的是同一个 `HKCU\...\Run\VideoWallpaper` 值；默认关闭。移动 `dist` 目录后，请重新勾选或重新运行脚本，让路径指向新位置。

可选：重新生成图标（需要 Python + Pillow）。图标已经随仓库提供，正常构建/运行不需要这一步：

```powershell
python .\tools\make-icon.py
```

## 8. 已知限制与风险

1. **未文档化的 Shell 行为**：`Progman`/`WorkerW`/`0x052C`/`SHELLDLL_DefView` 不是公开契约。24H2 已经改过一次层级；未来 Windows 更新可能再次改变。当前通过窗口样式分支和运行时探测兼容 raised/classic 两套布局，但无法保证未来版本。
2. **多显示器按屏线性增加资源**：每屏各有一个解码器、D3D11 设备、交换链和窗口。本机 2 台（900p+1080p）测试时工作集约 273 MB、私有约 249 MB；3 台以上没有实机验证。单进程、单实例，但可在同一进程内配置任意数量的 `[monitor:*]`。
3. **HDR 未实现**：输入假定 SDR BT.709；输出走 SDR BGRA。HDR 显示器上颜色/亮度可能不理想。
4. **只支持本地文件**：不做网络流、DRM；输入视频没有 DRM 保护。
5. **没有音频**：转码时已删除音轨，运行时不创建音频解码器。
6. **不修改系统壁纸**：程序退出后回到原壁纸。像 raising WorkerW、设置 `SPI_SETDESKWALLPAPER` 之类的系统级副作用被刻意避免了。
7. **未签名**：Windows SmartScreen 可能提示；分发前建议签名。
8. **设备丢失/驱动恢复**：`Present` 检测到 `DXGI_ERROR_DEVICE_REMOVED/RESET` 时会重建场景；未在真实驱动重置下验证。
9. **会话锁定/电池/显示关闭/休眠**：代码已实现通知与轮询，但交付时未逐项实机验证。
10. **VFR 视频**：调度按媒体帧率（CFR）计算；可变帧率素材的帧时间戳没有被严格追踪，建议先转成 CFR。
11. **开机启动路径**：设置保存在 `HKCU\...\Run`，移动 `dist` 后需要重新勾选/运行脚本；启动项指向旧路径时会失败。
12. **性能数字依赖机器、素材和屏数**：本机是 Intel Arc 核显 + 2880×1800；其他分辨率/独显/CPU 会有差异。
13. **按硬件 ID 记忆，不是按地点**：显示器身份来自 DeviceID；更换接口/扩展坞或系统把同型号屏识别成同一 ID 时，可能被当作新设备或共用配置。同一块屏在办公室和家里会沿用同一份设置；要“同屏不同地点不同内容”需要额外布局功能。未配置的屏默认停用，不会自动播放；在菜单里启用后才写入 `[monitor:hw-...]` 并显示默认视频。
14. **菜单只覆盖常用项**：每屏的启用、选择视频、fill 在菜单里；暂停策略等高级项仍在 INI 中。
15. **自动转码依赖 ffmpeg**：确认转换后程序才调用 ffmpeg，把视频转为 H.264 High、8-bit 4:2:0、CFR、无音轨的 MP4；输出为源文件同目录的 `<原文件名>-h264.mp4`（目录不可写时用程序目录的 `media\converted\`），不会修改原文件。需要本机有 ffmpeg（程序目录或 `PATH`）；没有 ffmpeg 或转换失败时不会应用该视频，当前壁纸保持不变。检测基于源视频流的 codec/profile；AV1 会额外实际试解 3 帧，成功则直接播放、不转码；无法读取时也可以尝试转换。长视频转换期间主窗口不播放壁纸，进度窗口可以取消。

## 9. 文件清单

```
video-wallpaper/
├─ README.md                    本文件
├─ LICENSE                      MIT 开源协议
├─ VERSION                      版本号（发布 tag 必须匹配）
├─ CMakeLists.txt               CMake 工程
├─ config.ini                   默认配置
├─ .github/workflows/
│  ├─ build.yml                 CI 编译
│  └─ release.yml               标签发布
├─ src/
│  ├─ main.cpp                  窗口、托盘、热键、策略、主循环
│  ├─ desktop_layer.h/.cpp      raised/classic 桌面层探测与挂载
│  ├─ video_convert.h/.cpp      ffmpeg 自动转换 + 进度窗口
│  ├─ video_pipeline.h/.cpp     MF Source Reader + D3D11 VideoProcessor + DComp
│  ├─ common.h/.cpp             日志、路径、HRESULT 文本
│  ├─ app.rc.in                 资源模板（图标 + 版本信息）
│  └─ version.h.in              版本宏模板
├─ assets/
│  ├─ app-icon.ico              多尺寸图标（exe / 托盘）
│  └─ app-icon-256.png          256px 预览
├─ tools/
│  ├─ prepare-media.ps1         从源视频生成 900p/1080p
│  ├─ make-placeholder-media.ps1 生成占位视频（需要 FFmpeg）
│  ├─ make-release.ps1          打包 zip / exe / SHA256
│  ├─ build.ps1                 构建并同步 dist
│  ├─ install-startup.ps1       可选的 HKCU Run 开机启动
│  └─ make-icon.py              重新生成图标（Pillow）
├─ media/                       （本地素材，不随仓库提交）
│  ├─ wallpaper-900p.mp4        默认，低占用
│  └─ wallpaper-1080p.mp4       更清晰的可选版本
├─ docs/
│  ├─ wallpaper-verified.jpg    （本地实机截图，不随仓库提交）
│  └─ icon-preview.png          图标在浅色/深色背景、各尺寸下的预览
└─ dist/                        （本地构建产物，不随仓库提交）
   ├─ VideoWallpaper.exe        已构建程序
   ├─ config.ini                运行时配置（菜单会追加 [monitor:hw-...] section）
   ├─ run.bat                   启动脚本
   ├─ README.md                 本文件副本（便于随包阅读）
   ├─ LICENSE                   MIT 开源协议副本
   ├─ docs/wallpaper-verified.jpg
   ├─ docs/icon-preview.png
   └─ media/
      ├─ wallpaper-900p.mp4
      └─ wallpaper-1080p.mp4
release/                        （本地发布包，不随仓库提交）
```

## 10. 相关事实与来源（供后续维护）

- Windows 11 raised desktop 的 Microsoft 说明（在 Lively 源码注释中保留）：Progman 用 `WS_EX_NOREDIRECTIONBITMAP`；`SHELLDLL_DefView` 成为其 layered 子窗口；壁纸由子 `WorkerW` 渲染；第三方应创建位于 DefView 之下、WorkerW 之上的窗口。
- Lively Wallpaper 的 `WinDesktopCore.cs`：两套挂载路径、`0x052C`、WorkerW 事件、z-order。
- Rainmeter `Library/System.cpp`：24H2.2454 之后的桌面图标宿主判断。
- Media Foundation `MF_SOURCE_READER_D3D_MANAGER`：向 Source Reader 提供 D3D11 device manager 以启用 DXVA；`MF_SOURCE_READER_DISABLE_DXVA=FALSE`。
- FeatherWall 架构说明：raised desktop 上 GDI/重定向表面不被组合，必须使用 DirectComposition + composition swapchain。
- 这些是社区对未文档化行为的逆向/实战总结，不是 Microsoft 的公开 API 承诺。

## 11. 开源协议

本项目采用 [MIT License](LICENSE) 开源。

在 MIT 协议下，任何人都可以免费使用、复制、修改、合并、发布、分发、再许可和/或销售本软件的副本，唯一条件是：在软件的所有副本或重要部分中保留上述版权声明和本许可声明。软件按“原样”提供，不附带任何形式的明示或默示担保。
