# 改动细节（Detail）

> 行号均指工作区当前文件（未暂存状态）。

## 1. `src/main.cpp`

### 1.1 新增硬件 section 判定：`IsHardwareMonitorKey`（`src/main.cpp:218-220`）

```cpp
bool IsHardwareMonitorKey(const std::wstring& key) {
    return _wcsnicmp(key.c_str(), L"hw-", 3) == 0;
}
```

- 与 `MonitorKeyPriority`（`src/main.cpp:205-216`）里的 `hw-` 优先级判断口径一致；该函数未改，hw 仍为最高优先级 100、设备名 50、primary 40、数字 30。

### 1.2 fallback profile 默认停用（`src/main.cpp:279-289`）

- 旧：`g_fallbackProfile.enabled = true;`
- 新：`// An unconfigured display is unknown hardware. Never turn it on by default.` + `g_fallbackProfile.enabled = false;`（`src/main.cpp:284-285`）。
- `g_fallbackProfile` 仍是 `sectionName="default"`、`monitorKey="*"`、`videoPath=g_defaultVideoPath`、`cover=g_defaultCover`、`priority=-1`（`src/main.cpp:280-283`、`:286-289`），只提供内容默认值，不再启用屏幕。

### 1.3 `LoadConfig` 的启用解析（`src/main.cpp:251-391`）

- 新增 hw 门槛（`src/main.cpp:347-351`）：

```cpp
const bool enabled =
    IsHardwareMonitorKey(key) &&
    GetPrivateProfileIntW(section.c_str(), L"enabled", 1, iniPath.c_str()) != 0;
```

  因此 `[monitor:primary]`、`[monitor:2]`、`[monitor:DISPLAY1]` 即使写 `enabled=1` 也得到 `enabled=false`；`[monitor:hw-...]` 缺省 `enabled` 仍为 1。
- 旧版单屏兼容分支 `if (!sawMonitorSection)` 创建的 `wallpaper` profile 由 `true` 改为 `false`（`src/main.cpp:377-389`，`enabled` 实参在 `:388`）。
- 命令行覆盖分支未改：`--video` 时仍创建 `sectionName="command-line"`、`enabled=true` 的 profile（`src/main.cpp:324-334`），且此时不读取 INI 的 `[monitor:*]` section。
- 其余 profile 字段（video/fill/pause 继承、`makeProfile`）未改（`src/main.cpp:291-322`、`:352-374`）。

### 1.4 场景有效性匹配：`MonitorStillMatches`（`src/main.cpp:499-521`）

- 旧逻辑：`FindMonitorByKey(instance.profile.monitorKey, monitors, current)` 反查，再比较 index/device/矩形。
- 新逻辑：直接遍历 `CollectMonitors` 结果，按实例自己的 `monitor.index`、`monitor.device`、`hardwareKey`（大小写不敏感）筛出同一块物理屏，再比较 `monitor`/`work` 矩形（`src/main.cpp:507-519`）；找不到返回 false（`:520`）。
- 注释明确了两点原因（`src/main.cpp:504-506`）：fallback 实例没有真实 key；`primary`/数字 key 在拓扑变化后可能解析到另一块屏。
- 调用点 `SceneStillValid` 未改（`src/main.cpp:1805-1809`），匹配失败仍记录 `Monitor configuration changed for ...; rebuilding`。

### 1.5 硬件启用来源与统一解析（`src/main.cpp:765-813`）

- `HardwareProfileForMonitor`（`src/main.cpp:767-787`）：只遍历 `IsHardwareMonitorKey(profile.monitorKey)` 的 profile，用 `FindMonitorByKey` 解析到 target，取优先级最高者；无则返回 `nullptr`。
- `ResolvedMonitorProfile`（`src/main.cpp:789-793`）：`content`（video/fill/pause 来源）、`hardware`（hw section，可空）、`enabled`。
- `ResolveMonitorProfile`（`src/main.cpp:795-813`）：
  1. `content = BestProfileForMonitor(target, monitors)`（`src/main.cpp:745-763`，按优先级解析），无匹配用 `&g_fallbackProfile`（`:799-802`）；
  2. `hardware = HardwareProfileForMonitor(...)`（`:803`）；
  3. 有 hardware → `enabled = hardware->enabled`（`:804-805`）；无 hardware → 仅当 `content->sectionName == L"command-line"` 且 `content->enabled` 时为 true（`:806-811`，即只保留显式命令行覆盖），其余一律 false。

### 1.6 `GetEffectiveSettings` 复用解析（`src/main.cpp:815-832`）

- 旧：`BestProfileForMonitor` 为空时直接返回 `enabled=true` + 默认视频。
- 新：调用 `ResolveMonitorProfile`，`hasProfile = content.sectionName != L"default"`（`:824`）、`enabled = resolved.enabled`（`:825`），视频/填充/暂停策略取自 `content`（`:826-830`）。
- 菜单标签状态（`ShowTrayMenu` 内 `settings.enabled`）与场景创建共用同一判定，不会出现「菜单显示已启用但没画面」。

### 1.7 `CreateScenes` 候选构建（`src/main.cpp:1618-1787`）

- 旧的「先遍历 profile 找候选，再为未被 profile 命中的显示器补 fallback 候选，再统计 `anyEnabled`，最后在创建循环里 `if (!profile.enabled) continue`」全部删除。
- 新逻辑（`src/main.cpp:1659-1682`）：对每块当前显示器调用 `ResolveMonitorProfile`；`!resolved.enabled` 时记日志并 `continue`：
  - 无 hardware 且 content 不是 fallback：`has no hardware profile; disabled by default (enabled from profile <section> is ignored)`（`:1662-1668`）；
  - 无 hardware 且为 fallback：`has no hardware profile; disabled by default`（`:1669-1672`）；
  - 有 hardware 但停用：`disabled by profile <hw section>`（`:1673-1678`）。
- 启用者以 `Candidate{monitor, resolved.content}` 入列（`:1681`），后续只做视频路径/窗口/管线创建（`:1691-1773`），不再二次判断启用。
- `candidates.empty()` 直接 `Idle`（`src/main.cpp:1684-1689`，日志 `no display has wallpaper enabled; idling in tray`）；旧的 `anyEnabled` 循环删除。
- 注意：若存在启用候选但全部创建失败，仍走原有 `g_instances.empty() → Failed`（`src/main.cpp:1775-1781`）。

### 1.8 未改动的兼容点

- `SaveHardwareSettings`（`src/main.cpp:1082-1109`）仍把 `enabled` 写进 `[monitor:hw-...]`；菜单「启用此显示器」天然满足新启用规则，无需改动。
- 菜单「选择视频...」在保存时会把 `settings.enabled` 置 1 并写入 hw section（既有行为，本次未改）。
- 托盘菜单结构、命令 ID（`kMonMenuEnableBase` 等）、消息处理未在本次 diff 内。

## 2. `config.ini`

- 顶部注释重写（`config.ini:8-22`）：启用仅存于 `[monitor:hw-...]`；无 hw section 视为 unknown 保持停用；旧 section key 只提供内容默认值；`enabled` 只在 hw section 生效。
- 示例 `[monitor:primary]` 与 `[monitor:2]` 去掉 `enabled` 行（`config.ini:24-32`），并注明 `[monitor:2]` 需在托盘启用后才会播放。

## 3. `README.md`

- 示例配置注释与语义说明（`README.md:65-87`）：启用隔离、陌生设备默认不启用、`enabled` 仅在 hw section 生效、`[wallpaper]` 旧键仅内容默认值。
- 启用/停用说明（`README.md:102`）：全停用后改 hw section `enabled=1` 再重载（不再提修改 legacy 配置）。
- 自动识别说明（`README.md:108`）：未配置的新显示器默认停用，菜单「启用此显示器」时才写入硬件 section 并开始播放。
- 验证表（`README.md:372`）：旧行「未配置显示器默认回退」替换为「陌生显示器默认停用」，描述日志 `has no hardware profile; disabled by default`。
- 已知限制第 13 条（`README.md:487`）：改为「未配置的屏默认停用，不会自动播放；在菜单里启用后才写入 `[monitor:hw-...]` 并显示默认视频」。

## 4. 行为对照表

| 场景 | 旧行为 | 新行为 |
|---|---|---|
| 显示器无任何匹配 section | fallback 默认视频，启用 | 停用（`has no hardware profile; disabled by default`） |
| 仅有 legacy `[monitor:primary]`/`[monitor:2]`/`[monitor:DISPLAYn]` | 按 `enabled`（默认 1）启用 | 停用；`enabled` 被忽略 |
| 有 `[monitor:hw-...]` 且缺省 `enabled` | 启用 | 启用（默认 1） |
| 有 `[monitor:hw-...] enabled=0` | 停用 | 停用（`disabled by profile ...`） |
| 无 `[monitor:*]`，仅 `[wallpaper]` 单屏配置 | 旧单屏模式启用 | 停用（`wallpaper` 兼容 profile 也为 false） |
| `--video` 命令行覆盖 | `command-line` profile 匹配的屏启用；其它屏走 fallback 默认启用 | 仅 `command-line` profile 匹配的屏启用（`[wallpaper] monitor` 键，默认 primary）；其它屏停用 |
| fallback 实例的场景有效性 | key `"*"` 反查失败 → 每 1.5s 重建循环 | 按实例 index/device/hw/rect 匹配 → 稳定 |
| 所有屏停用 | 走 `anyEnabled` 判断后 idle（日志同） | `candidates.empty()` 后 idle（日志同） |

## 5. 验证

- 构建产物时间戳：`build/bin/VideoWallpaper.exe`、`dist/VideoWallpaper.exe` 均为 `2026/12/21 19:14:03`（385024 字节）> `src/main.cpp` 19:07:31 / `README.md` 19:07:15 / `config.ini` 19:07:03。
- 新构建运行日志（`dist/wallpaper.log` 第 1601 行起）：`monitor:primary`、`monitor:2` 载入为 `enabled=0`；两块屏 `disabled by profile monitor:hw-...`；`idling in tray`；启动后无 `rebuilding`。
- 修复前日志对照（同一日志 18:23 段）：`has no configured profile; using default video` 10 次；`rebuilding` 72 次（8 次 `Monitor configuration changed`，64 次 `Scene invalid; rebuilding`），时间 18:23:24.507–18:23:35.124。
- 未验证项：陌生屏（无 hw section）日志行当前日志无记录（0 条）；未做启用某屏后的渲染/截图验证；无自动化测试。
