# 改动细节（Detail）

## 1. `src/main.cpp` — `void ShowTrayMenu()`（`src/main.cpp:1157`）

### 1.1 去掉“显示器设置”包装层

- **旧逻辑**：先 `CreatePopupMenu()` 创建 `monitorsMenu`，显示器子菜单逐个 `AppendMenuW(monitorsMenu, MF_POPUP, ...)` 挂到该中间菜单，最后把 `monitorsMenu` 以名称 `显示器设置` 挂到根菜单；`CreatePopupMenu()` 失败时整个显示器区消失。
- **新逻辑**（当前工作区文件）：
  - 不再创建 `monitorsMenu`；`std::vector<MonitorChoice> monitors;` 后直接 `if (CollectMonitors(monitors))`（`src/main.cpp:1171-1172`）。
  - 成功后先 `AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);`（`:1173`），再遍历 `monitors`（`:1174`）。
  - 每个显示器子菜单以 `MF_POPUP` 直接挂到根 `menu`（`:1226-1230`，标签 `label.c_str()`）。
  - 失败分支由旧的“往 monitorsMenu 放灰色项”改为直接在根菜单 `AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"未检测到显示器")`（`:1232-1234`）。
  - 根菜单结构变为：版本/分隔 → 暂停、重新加载 → 分隔 → 每块显示器子菜单（或灰色“未检测到显示器”）→ 分隔 → 编辑配置文件、开机启动 → 分隔 → 退出（`src/main.cpp:1162-1244`）。

### 1.2 根菜单标签追加启用状态

- 标签构造顺序：`编号: 宽×高 · 设备名` + 可选 ` primary` + 可选 ` · 硬件名`（`:1216-1224`），末尾追加 `settings.enabled ? L" · 已启用" : L" · 已停用"`（`:1225`），再挂子菜单（`:1226-1230`）。
- `settings` 只计算一次：`GetEffectiveSettings(monitor, monitors)` 在构造子菜单前计算（`:1182-1183`），同时用于子菜单项（当前视频 `:1184-1187`、启用/停用文案 `:1194-1198`、cover/contain 勾选 `:1205-1214`）与根标签状态 `:1225`。
- 子菜单项本身未变：
  - `info` 灰显“当前视频: <文件名或未配置>”

  - `kMonMenuEnableBase + monitor.index`：`停用此显示器` / `启用此显示器`（随 `settings.enabled`）

  - `kMonMenuVideoBase + monitor.index`：`选择视频...`

  - cover / contain 勾选项（`MF_CHECKED` 跟随 `settings.cover`）

- 子菜单创建失败时 `continue`（`:1189-1192`），该显示器不挂到根菜单，也不会留下无子菜单的标签（标签在 `:1216` 之后才构造，属正常降级）。

### 1.3 分隔线调整

- 显示器区前新增分隔线 `:1173`；原根菜单在显示器区后本就有一条分隔线（现 `:1236`，位于“编辑配置文件”前），使显示器区与配置区视觉分组清晰。

### 1.4 行号对照（工作区当前文件）

| 片段 | 行号 |
|---|---|
| 分层注释“Each monitor is a direct submenu...” | `src/main.cpp:1169-1170` |
| `CollectMonitors` 直接调用 | `src/main.cpp:1171-1172` |
| 显示器区分隔线 | `src/main.cpp:1173` |
| 遍历显示器 / 计算尺寸、短设备名 | `src/main.cpp:1174-1180` |
| `GetEffectiveSettings` | `src/main.cpp:1182-1183` |
| “当前视频”信息项 | `src/main.cpp:1184-1193` |
| 启用/停用 + 选择视频项 | `src/main.cpp:1194-1203` |
| cover/contain 项 | `src/main.cpp:1204-1214` |
| 根菜单标签 + 状态后缀 | `src/main.cpp:1216-1225` |
| 显示器子菜单直挂根菜单（`MF_POPUP`） | `src/main.cpp:1226-1230` |
| 未检测到显示器（根菜单） | `src/main.cpp:1232-1234` |
| 配置区分隔线 + 编辑配置文件 | `src/main.cpp:1236-1237` |

## 2. `README.md`

- `README.md:46`：托盘菜单说明由“显示器设置”改为“每块显示器一个子菜单（如 `1: 2880×1800 · DISPLAY1 ... · 已启用`）”。
- `README.md:90`：操作说明改为“右键托盘，直接选择 `编号: 分辨率 · 设备名`（菜单第二层就是显示器列表，末尾显示 `已启用` / `已停用`，不再有“显示器设置”这一层）”。
- `README.md:111`：更换背景路径去掉“显示器设置”中间层，改为“右键托盘 → 选择对应显示器 → 选择视频...”。
- 小节标题 `### 显示器设置`（`README.md:88`）保留，作为功能名称（文档章节名），不影响菜单层级。

## 3. 行为不变性核对

- 命令 ID：`kMonMenuEnableBase/kMonMenuVideoBase/kMonMenuCoverBase/kMonMenuContainBase + monitor.index` 构造方式未改（`src/main.cpp:1194-1214`）。
- 菜单消息处理（`WM_COMMAND` 中依据这些 ID 的分支）未改动，不在本次 diff 内。
- 子菜单内部顺序未变；“当前视频”仍为灰显信息项。

## 4. 验证

- 构建：`build/bin/VideoWallpaper.exe`、`dist/VideoWallpaper.exe` 最后写入时间 `2026/12/21 15:33:25`，晚于源文件（`src/main.cpp` 15:33:12、`README.md` 15:33:15）。
- 运行日志：`dist/wallpaper.log` 尾部 15:36:27–15:37:19 持续记录 `Monitor 1 ... video loop`，说明新构建可运行。
- 未做：托盘菜单截图核验（系统原生 HMENU，本角色只读，见 `decision-chain.md` D7）。
