# 技术欠账（Tech Debt）

> 本次提交**不阻断**的问题，记录为后续处理项。优先级：P1 尽快 / P2 有空 / P3 观察。

| # | 级别 | 内容 | 位置 | 建议 |
|---|---|---|---|---|
| T1 | P1 | 无常驻自动化测试覆盖启用矩阵（无 hw / hw enabled=0/1 / legacy enabled=1 被忽略 / 全停用 idle / CLI 覆盖）；本次仅构建 + 一次真实启动日志验证 | `src/main.cpp:795-813`、`:1659-1689` | 加 `--print-effective` 或读取配置快照的 CLI 诊断，输出每块屏解析结果并断言；至少覆盖 5 个场景 |
| T2 | P2 | `--video` 命令行覆盖只启用 `[wallpaper] monitor` 选中的屏（默认 primary），其它屏由旧的全开变为停用 | `src/main.cpp:324-334`、`:806-811` | 确认是否为期望行为并写进 README；或让 CLI 覆盖显式启用所匹配屏并打日志说明 |
| T3 | P2 | 升级迁移缺口：只有 legacy section 或单屏 `[wallpaper]` 配置的用户升级后所有屏默认停用，无迁移提示/自动写 hw section | `src/main.cpp:377-389`、`README.md:102` | 首次加载检测「有 legacy enabled=1 且无 hw section」时在日志/托盘提示；或提供一次性迁移（按当前屏写入 hw section，需用户确认） |
| T4 | P3 | 非 hw section 的 `enabled` 被静默忽略，只在 Config 日志行体现为 `enabled=0` | `src/main.cpp:347-351` | 加载时若 legacy section 出现 `enabled` 键，记一条 `Logf` 提示被忽略 |
| T5 | P3 | `README.md:372` 验证表引用的日志行 `has no hardware profile; disabled by default` 在当前 `dist/wallpaper.log` 中不存在（日志被 19:14 启动覆盖）；该路径无留存证据 | `README.md:372` | 用「仅 legacy section」的临时配置复测并留存日志片段，把时间/行号写进文档 |
| T6 | P3 | 示例 `[monitor:2]` 去掉 `enabled=0` 后默认停用，仅靠注释/README 说明，新用户可能以为配置失效 | `config.ini:28-32` | 首启提示或 README 更醒目说明（已有 `README.md:85`） |
