# 经验教训（Lessons）

1. **错误信息会被生命周期吞掉**：`VideoPipeline::Initialize` 开头调用 `Shutdown()`，而 `Shutdown()` 里清了 `m_lastError`，导致初始化失败后再读 `LastError()` 得到空串。修复是把清理移到 `Initialize` 开头清理（`src/video_pipeline.cpp:43`），并让上层在失败时立刻快照错误（`src/main.cpp:1701`）。→ 写资源的“清理函数”不要顺带清诊断状态。
2. **“默认按钮”就是产品决策**：旧弹窗默认“否”，用户每次都要多点一次才能继续；新弹窗默认“是/转换”，但用“否=不改当前壁纸”“原文件不会被修改”把后果写进文案（`src/main.cpp:965-984`）。→ 改默认值必须同时改文案把风险说清。
3. **外部进程取消要清理临时产物**：ffmpeg 写 `.converting.mp4`，取消/失败分支都必须删临时文件（`src/video_convert.cpp:761-772`），成功才 `MoveFileExW` 原子替换（`:383-388`）。→ 先写临时文件再改名，避免半成品被复用逻辑误认。
4. **复用判定要同时校验“够新”和“真的兼容”**：只按文件存在复用会复用坏/旧输出；这里要求 `mtime(output) >= mtime(source)` 且再过一遍 `ProbeVideoFile`（`src/video_convert.cpp:204-224`）。
5. **进度窗口的模态消息泵会重入主窗口**：转换时主线程 pump 消息，托盘/热键消息可能再次进入 `Action::Video`。用 `ScopedFlag` 标记 + `ControllerWndProc` 开头拦截（`src/main.cpp:128-137`、`:1388-1394`）。→ 任何“自己跑消息循环”的长时间操作都要考虑重入。
6. **DPI 感知窗口**：进程是 PerMonitorV2，进度窗口要用 `GetDpiForMonitor` 得到 DPI，再用 `AdjustWindowRectExForDpi` 计算非客户区尺寸并居中（`src/video_convert.cpp:639-684`）；否则 192 DPI 下窗口偏小/偏位。
7. **命令行 quoting 别手写**：路径含空格/引号时，按 MSVC 规则转义（`src/video_convert.cpp:41-66`）。实测日志中 ffmpeg 命令行解析正常（`dist/wallpaper.log:584`）。
8. **bash 输出编码**：PowerShell 读取 UTF-8 源文件时控制台中文可能显示为乱码，但文件本身是 UTF-8（`src/main.cpp:1134` 中文常量正常）。写文档/引用时以 `read` 工具为准，不以控制台显示为准。
9. **`gits/` 未 gitignore**：本仓库 `.gitignore` 只排除 `build/ *.log media/ dist/ docs/...`，不含 `gits/`；`git check-ignore gits/...` 退出码 1。→ 暂存时只 `git add` 明确文件，勿 `git add -A`（`butler-stage` 规则）。
10. **验证证据可复现**：记录构建时间（`build/bin/VideoWallpaper.exe` 15:30:01）晚于源码修改时间（`src/main.cpp` 15:29:46、`README.md` 15:29:47），并把运行时日志行号（`dist/wallpaper.log:584-588`、idle 路径 `:946/957/995`）写进 summary，后续审计可直接对照。
11. **提交前追加修改会让文档行号整体漂移**：本次提交前补了 D13–D15（全停用 idle、菜单开关文案等）约 42 行，`main.cpp` 各行号后移（例如 `BuildVideoIssueMessage` 919→926）；summary/detail/decision-chain/tech-debt/lessons 的引用在提交前全部重新校对。→ 提交前先确认工作区稳定，再按最终文件校对行号。
