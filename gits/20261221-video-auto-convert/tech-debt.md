# 技术欠账（Tech Debt）

> 本次提交**不阻断**的问题，记录为后续处理项。优先级：P1 尽快 / P2 有空 / P3 观察。

| # | 级别 | 内容 | 位置 | 建议 |
|---|---|---|---|---|
| T1 | P1 | 无常驻自动化测试（转换/复用/取消/CLI 均未进 CI），本次仅靠构建 + 一次真实 GUI 日志验证 | `src/video_convert.cpp`、`src/main.cpp:1091-1139` | 增加 `--convert-video` 的脚本化 smoke 测试（已知不兼容样本 → 输出兼容 → 复用不重复转码） |
| T2 | P2 | 进度窗口只显示“已用时”，无百分比/剩余时间 | `src/video_convert.cpp:512-524` | ffmpeg 加 `-progress`/解析 stderr，估算进度；注意保持 CLI 日志可控 |
| T3 | P2 | 输出只能靠用户手动删除，旧 `<stem>-h264.mp4` 不会清理 | `src/video_convert.cpp:177-202` | 可加设置项或启动时清理策略；需先量磁盘占用 |
| T4 | P2 | `TerminateProcess` 强杀 ffmpeg，非优雅退出 | `src/video_convert.cpp:354-359` | 可先尝试关闭进程/子进程树，超时再强杀 |
| T5 | P2 | `PathInUse` 依赖共享冲突启发式（打开独占失败→视为占用），可能把权限问题误判为占用并叠加 `-2` 后缀 | `src/video_convert.cpp:139-175` | 区分 `ERROR_ACCESS_DENIED` 与共享冲突；失败时提示更明确 |
| T6 | P2 | ffmpeg 版本/构建差异未校验（`-level 4.0`、`-x264-params` 等参数在旧版或有差异） | `src/video_convert.cpp:239-281` | 启动时 `ffmpeg -version` 探测并可写日志；失败时给出版本相关指引 |
| T7 | P2 | 帧率上限硬编码 30fps，高帧率源会被降到 30 | `src/video_convert.cpp:258-266` | 若播放管线/性能允许可放宽；或在 UI 说明 |
| T8 | P3 | 缩放统一限制到 1080p 框，超宽屏/竖屏素材会降分辨率 | `src/video_convert.cpp:226-237` | 与播放性能、显存占用一起评估后再定上限 |
| T9 | P3 | 临时文件后缀 `.converting.mp4` 若进程崩溃可能残留 | `src/video_convert.cpp:616-618` | 启动时清理同目录陈旧 `.converting.mp4` |
| T10 | P3 | 转换期间屏蔽所有托盘/快捷键，用户无法操作其他显示器或取消以外的事 | `src/main.cpp:1388-1394` | 可改为“仅阻止再次选视频”，允许暂停/退出其他命令（需重新设计消息泵） |
| T11 | — | （已决）`gits/` 未在 `.gitignore` 中排除；本次主 agent 已决定随提交入库（`git add` 精确到文件） | `.gitignore` | 后续如需排除再追加 `gits/` |
| T12 | P3 | 诊断 CLI 的 `CoInitializeEx`/`MFStartup` 失败只写日志并返回 1，无用户可见输出 | `src/main.cpp:1901-1910`（约） | 可接受；如需可加 `--quiet`/stdout 摘要 |
| T13 | P3 | `README.md` 与实现需同步维护（参数/回退路径写进 README） | `README.md:124-125`、`:485` | 改动 ffmpeg 参数时同改 README |
