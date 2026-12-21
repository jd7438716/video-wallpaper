# 陌生显示器默认不启用、仅 [monitor:hw-...] 控制启用、修复场景重建循环 — Summary

- **logid**: `20261221-hw-only-monitor-enable`
- **日期**: 2026-12-21
- **仓库**: `D:/work/web-desktop/video-wallpaper`（main，HEAD `f2af06b`）
- **类型**: fix（启用语义收紧 + 场景有效性判定修复）
- **状态**: 文档完成；主 agent 已许可，按步骤 6-8 暂存并提交

## 1. 改什么

1. **陌生/未配置显示器默认停用**：`g_fallbackProfile.enabled` 由 `true` 改为 `false`（`src/main.cpp:284-285`）；旧版单屏兼容 profile（`[wallpaper]` 键）也以 `enabled=false` 创建（`src/main.cpp:377-389`）。
2. **启用权只归属于物理显示器的 `[monitor:hw-...]` section**：`LoadConfig` 解析 `[monitor:*]` 时增加 `IsHardwareMonitorKey(key)` 门槛，`primary`/数字/设备名 section 的 `enabled` 一律忽略（`src/main.cpp:347-351`）；新增 `IsHardwareMonitorKey`（`src/main.cpp:218-220`）。
3. **内容与启用解耦**：新增 `HardwareProfileForMonitor`（`src/main.cpp:767-787`）和 `ResolveMonitorProfile`（`src/main.cpp:789-813`），解析结果区分 `content`（video/fill/pause 来源）/ `hardware`（hw section）/ `enabled`；`CreateScenes` 改用该结果构建候选（`src/main.cpp:1659-1682`），菜单侧 `GetEffectiveSettings` 复用同一解析（`src/main.cpp:815-832`）。
4. **修复场景重建循环**：`MonitorStillMatches` 改为用实例自身记录的 `index`/`device`/`hardwareKey`/矩形匹配当前显示器（`src/main.cpp:504-521`），不再用 `instance.profile.monitorKey` 反查显示器。
5. **文档与示例配置同步**：`config.ini` 说明启用只存于 hw section、删除 `[monitor:2]` 的 `enabled=0`（`config.ini:8-32`）；`README.md` 更新配置语义、托盘启用说明、验证表与已知限制（`README.md:65-87`、`:102-108`、`:372`、`:487`）。

## 2. 为什么

- **陌生屏不该自动播放**：旧版 fallback profile 为 `enabled=true`，换新屏、换扩展坞、休眠后拓扑变化或主屏切换时，任何没有配置的屏都会立刻用默认视频开始播放；手写的 `primary`/`2`/`DISPLAY1` section 的 `enabled` 也会让恰好匹配的陌生硬件被自动启用。启用应该是「这块物理显示器被显式启用」的结果。
- **场景重建循环**：旧 `MonitorStillMatches` 用 `instance.profile.monitorKey` 反查显示器；fallback 实例的 key 是哨兵值 `"*"`（`src/main.cpp:281`），而 `FindMonitorByKey` 没有 `"*"` 分支（`src/main.cpp:439-489`），于是每次 `SceneStillValid` 都判定配置变化并重建场景（重试间隔 `kReinitRetryIntervalMs = 1500`，`src/main.cpp:40`）。修复前日志实测 18:23:24.507–18:23:35.124 约 10.6 秒内 `rebuilding` 72 次（8 次 `Monitor configuration changed` + 64 次 `Scene invalid; rebuilding`），并反复出现 `has no configured profile; using default video` 10 次。

## 3. 变更范围（`git -C D:/work/web-desktop/video-wallpaper diff --stat`）

```
 README.md    |  26 +++++----
 config.ini   |  17 +++---
 src/main.cpp | 169 ++++++++++++++++++++++++++++++++++++++---------------------
 3 files changed, 134 insertions(+), 78 deletions(-)
```

本目录（`gits/20261221-hw-only-monitor-enable/`）为新增决策文档，随本次提交一并入库。

## 4. 验证证据（本机实测）

- **构建**：`build/bin/VideoWallpaper.exe` 与 `dist/VideoWallpaper.exe` 修改时间均为 `2026/12/21 19:14:03`（385024 字节），晚于源码最后修改（`src/main.cpp` 19:07:31、`README.md` 19:07:15、`config.ini` 19:07:03）→ 当前二进制包含本改动（文件时间戳）。
- **运行日志（新构建，19:14:38 启动）**：
  - `Config: profile section=monitor:primary monitor=primary enabled=0 ...`、`section=monitor:2 ... enabled=0 ...` → 非 hw section 的启用值不再生效。
  - 两块屏均有 hw section 且 `enabled=0`，日志为 `Scene: Monitor 1 (... ) disabled by profile monitor:hw-1D2059BB0B726C29`、`Scene: Monitor 2 (...) disabled by profile monitor:hw-10B5C15857EEB454`、`Scene: no display has wallpaper enabled; idling in tray` → 全停用走合法 idle 路径，无弹窗失败。
  - 19:14:38 启动之后到日志末尾（19:14:38.820）**没有** `rebuilding` 行 → 新构建未出现重建循环。
- **修复前对照（旧构建，18:23 日志段）**：同一 `dist/wallpaper.log` 中 18:23:21–18:23:35 存在 fallback 场景创建与周期性 `Monitor configuration changed for Monitor 1 ...; rebuilding`，证明重建循环确实来自旧 `MonitorStillMatches` + fallback key `"*"`。
- **验证边界（如实标注）**：
  - 本角色（butler-git）只读核验，**未重新构建、未操作托盘 UI、未在运行时切换某块屏为启用**；构建产物与运行日志为开发/验证阶段留下的磁盘产物。
  - 当前运行的机器两块屏 hw section 都是 `enabled=0`，因此现存新日志只覆盖「hw 显式停用 → idle」路径；「陌生屏默认停用」的日志行 `has no hardware profile; disabled by default` 在现存 `dist/wallpaper.log` 中出现 0 次（日志在 19:14 启动时被覆盖重建），该路径的验证记录见 `README.md:372` 验证表，本目录不重复声称已复测。
  - 项目无自动化测试工程，本次未运行单元测试；未做「启用某块屏后新构建实际渲染」的运行时/截图验证。

## 5. 不在本次范围

- 不改托盘菜单层级、命令 ID、`SaveHardwareSettings` 的写入逻辑（`src/main.cpp:1082-1109` 未改；菜单启用仍写入 `[monitor:hw-...]` 的 `enabled`）。
- 不改视频选择/转码/播放管线，不新增 CLI 参数。
- 不提供配置自动迁移：已有用户若只有 legacy section / 单屏 `[wallpaper]` 配置、没有 hw section，升级后默认停用，需在托盘启用或手写 hw section（见 `decision-chain.md` 后果与 `tech-debt.md` T3）。

## 6. 证据索引

- 细节：`detail.md`
- 决策：`decision-chain.md`
- 经验：`lessons.md`
- 技术欠账：`tech-debt.md`
