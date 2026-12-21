# 决策链（Decision Chain）

## 0. 上下文

- HEAD `f2af06b` 的旧行为（`git show HEAD:src/main.cpp`）：
  - `g_fallbackProfile.enabled = true`，未配置显示器直接拿默认视频创建场景。
  - `[monitor:*]` section 的 `enabled` 对所有 key 生效（`primary`/数字/设备名/hw 都算）。
  - `CreateScenes` 先按 profile 找候选、再给未命中显示器补 fallback 候选，最后靠 `anyEnabled` 判是否 idle。
  - `MonitorStillMatches` 用 `instance.profile.monitorKey` 反查显示器；fallback 实例 key 为 `"*"`，`FindMonitorByKey` 无法解析 → `SceneStillValid` 持续失败 → 重建循环（`kReinitRetryIntervalMs=1500ms`，`src/main.cpp:40`），修复前日志 10.6 秒 72 次重建。
- 目标（lead 给定）：陌生显示器默认不启用；仅 `[monitor:hw-...]` 控制启用；修复场景重建循环。

## 1. 决策

| # | 决策 | 依据 / 代码位置 |
|---|---|---|
| D1 | **未知硬件默认停用**：`g_fallbackProfile.enabled=false`；无 hw section 的显示器只有在 `command-line` 显式覆盖时才启用 | 启用必须是显式物理设备选择；拓扑变化不再触发意外播放。`src/main.cpp:284-285`、`:806-811` |
| D2 | **启用开关只认 `[monitor:hw-...]`**：加载时用 `IsHardwareMonitorKey(key) &&` 过滤 `enabled` | `primary` 会随主屏切换漂移、数字/设备名也会被陌生屏命中；把启用绑定到物理显示器 DeviceID 哈希。`src/main.cpp:218-220`、`:347-351` |
| D3 | **内容与启用解耦为两个来源**：`ResolvedMonitorProfile{content, hardware, enabled}`；内容仍按优先级选择，启用只看 hardware | 保留 legacy section 作为 video/fill/pause 默认值的既有用法；hw 优先级最高（100）可同时覆盖内容。`src/main.cpp:745-787`、`:789-813`、`:205-216` |
| D4 | **场景创建先解析再过滤**：对每块当前屏调用 `ResolveMonitorProfile`，停用直接记日志跳过；`candidates.empty()` 即 Idle | 删除「按 profile 找候选 + 补 fallback + anyEnabled」三段式，单一真相源，避免 profile 未命中屏再次走 fallback。`src/main.cpp:1659-1689` |
| D5 | **菜单状态复用同一解析**：`GetEffectiveSettings` 调 `ResolveMonitorProfile` | 保证托盘标签「已启用/已停用」、菜单开关文案与实际场景一致；未知屏显示已停用。`src/main.cpp:815-832` |
| D6 | **场景有效性按实例身份匹配**：`MonitorStillMatches` 直接比较实例记录的 index/device/hardwareKey/矩形，不再反查 profile key | fallback 实例没有真实 key；`primary`/数字 key 在拓扑变化后会解析到另一块屏，必须匹配「当初建场景的那块屏」。`src/main.cpp:499-521` |
| D7 | **保留 `--video` 命令行覆盖的启用例外**：内容为 `command-line` 且启用时才可在无 hw section 的屏上显示 | 调试/一次性覆盖入口，显式、非默认；代价见后果。`src/main.cpp:324-334`、`:806-811` |
| D8 | **旧单屏兼容 profile 也停用**：`!sawMonitorSection` 分支的 `wallpaper` profile 改为 `enabled=false` | 与「只有 hw section 能启用」一致；避免只有 `[wallpaper]` 的旧配置绕过启用规则。`src/main.cpp:377-389` |
| D9 | **文档同步改语义与验证表**：`config.ini` 注释与示例、`README.md` 配置/操作/验证表/已知限制 | 忽略字段比报错隐蔽，必须在示例与文档里明说。`config.ini:8-32`、`README.md:65-87`、`:102-108`、`:372`、`:487` |

## 2. 替代方案（考虑过但未采用）

| 方案 | 为什么不选 |
|---|---|
| 保留 legacy section 的 `enabled`，但要求 hw section 优先 | 需求是「仅 hw 控制启用」；legacy `enabled` 仍会让随编号/主屏漂移的陌生屏被启用，无法解决根因 |
| 无 hw section 时首次检测到就自动写一个 hw section（默认启用） | 隐性写配置、改变用户预期；需求是陌生屏默认不启用，必须用户显式在菜单启用 |
| 保留 `MonitorStillMatches` 的 key 反查，仅对 fallback 特判 | 治标：`primary`/数字 key 在拓扑变化后仍可能解析到另一块屏；按实例记录的身份匹配更直接、同时解决 fallback 与漂移 |
| 在 `CreateScenes` 继续为所有显示器建候选，再按 enabled 过滤 | 先过滤可避免无谓窗口/管线创建，日志也能集中列出停用原因；`candidates.empty()` 已等价表达 idle |
| 删除 legacy `[monitor:primary]`/数字/设备名支持 | 会破坏已有内容默认值与 README 兼容约定；本次只收回启用权，保留内容来源 |
| 移除 `--video` 覆盖的启用例外 | 会让调试/命令行覆盖完全失效；保留为显式例外并在文档记录代价 |
| 为配置增加版本号/自动迁移 | 超出本次修复范围，改动面大；先在 README/日志说明，作为技术欠账跟踪 |

## 3. 后果

- **正面**：
  - 陌生屏、换扩展坞/休眠/主屏切换都不会自动出现壁纸；启用只来自物理屏的显式决定。
  - 场景有效性判定稳定，fallback 实例不再触发 1.5s 重建循环。
  - 菜单状态与场景创建共用判定，避免两处逻辑不一致。
- **负面/代价**：
  - **升级即停用**：已有用户如果只有 legacy section 或单屏 `[wallpaper]` 配置（没有 hw section），升级后所有屏默认停用，需要在托盘启用或手写 hw section。`README.md:102`、`:106-108` 已有说明，但无迁移提示/自动写入（见 `tech-debt.md` T3）。
  - 非 hw section 的 `enabled` 被静默忽略：只在 Config 解析日志显示 `enabled=0`，没有专门警告（见 `tech-debt.md` T4）。
  - `--video` 命令行覆盖只启用 `[wallpaper] monitor` 选中的屏（默认 primary），其它屏从旧的「全开」变为「停用」（`tech-debt.md` T2）。
  - 手写 `[monitor:hw-...]` 但不写 `enabled` 仍默认启用（`GetPrivateProfileIntW` 缺省 1，`src/main.cpp:351`）——这是「hw section 存在即有意配置」的约定，文档已写明。
  - 验证覆盖有限：当前机器两块屏的 hw section 均 `enabled=0`，19:14 新日志只验证「hw 停用 → idle」与「非 hw enabled 被忽略」；「陌生屏默认停用」日志行在现存日志中 0 次（开发阶段验证，见 `README.md:372`）；未做启用屏后的运行时渲染/截图验证，无自动化测试。

## 4. 状态

- 代码：已完成（工作区 diff：`src/main.cpp`、`config.ini`、`README.md`）。
- 构建：已构建（`build/bin/VideoWallpaper.exe`、`dist/VideoWallpaper.exe` 19:14:03，晚于源码 19:07:31）。
- 文档：完成（本目录 summary / detail / decision-chain / lessons / tech-debt）。
- 暂存/提交：主 agent 已给出明确许可；按 butler-git 步骤 6-8 执行 `git add` 精确文件 → `git diff --cached` 复审 → `git commit`（message：`fix(monitor): 陌生显示器默认停用，仅 [monitor:hw-...] 控制启用并修复场景重建循环`）。提交后以 `git status` / `git log -1` 复核。
