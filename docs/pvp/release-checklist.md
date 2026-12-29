# PGMP v3 PvP 发布前检查清单（Release Checklist）

> 适用版本：PGMP v3 完整自定义 PvP 系统。任何自动门禁失败或真实双端实机项未执行/未通过，均不得发布，也不得将状态改称“已完成实机验证”。

## 1. 发布前自动验证门禁（Linux，必须全部通过）

在仓库根目录执行并留存命令输出（建议同时记录提交号与产物 SHA256）：

- [ ] **完整构建**：`bash build.sh` 成功，生成 Windows x64 `version.dll`、`pukey-mp-peer.exe`、Linux 工具、全部测试与 `pgmp_scenarios`。
- [ ] **全部 C++ 套件**：`./build/pgmp_tests --suite all` 全部通过。当前 `build.sh` 注册 28 个套件（含 `scenarios` 套件），连同独立 `pgmp_scenarios` 可执行场景共 29 个 C++ 测试入口，不能跳过或删减。
- [ ] **端到端场景**：`./build/pgmp_scenarios --scenario all` 的 S1–S4 全部通过（环回 TCP 同步、20 次连续重连、存档隔离、并发与序言 fail-closed）。
- [ ] **ASan / UBSan**：`SANITIZER=address,undefined bash build.sh` 构建及测试通过，无内存错误、泄漏或未定义行为报告。
- [ ] **TSan**：`SANITIZER=thread bash build.sh` 构建及测试通过，无数据竞争报告。
- [ ] **目录产物一致性**：`python3 tools/gen_pvp_catalog.py --check` 返回成功，`content/pvp/` 的 CSV 与 `src/pvp/catalog_data.inc` 生成结果一致、无未提交漂移。
- [ ] **真实出货 EXE 序言校验**：`./build/verify_prologues "<Steam>/steamapps/common/PUKEY_GODDESS_SHOT_TRICK/Binaries/Win64/PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe"` 通过，PE 时间戳为 `0x8ED99CFF`、镜像大小为 `0x093DE000`，全部关键函数序言匹配。
- [ ] **Python 安装器测试**：`python3 -m unittest tests/test_installer.py -v` 全部通过（仅用临时目录，不触碰真实 Steam / 存档）。
- [ ] **文档与目录**：`README.md` 的 Pre-Alpha 警告保留且未被弱化；`src/pgmpx/`、`src/pvp/`、`content/pvp/`、`docs/pvp/`、`tools/gen_pvp_catalog.py` 均已在 README 目录树/说明中列出；`docs/pvp/rule-mapping.md`、`docs/pvp/mode-b-behavior.md`、`docs/pvp/native-stage-contract.md` 与实现一致。

## 2. 真实游戏双实例手动 QA 矩阵（Windows / Proton，必须执行）

使用**同一构建产物**启动两个真实游戏实例（Host + Client），先备份真实存档目录 `%USERPROFILE%\AppData\LocalLow\AllianceArts\PUKEY_GODDESS_SHOT_TRICK\`，并记录 `GameData.sav` / `SystemData.sav` 的 SHA256。

> **Linux 无头测试无法验证以下内容，必须由真实双实例手动完成：** DirectX 11/12 画面与液态玻璃渲染、真实键鼠输入捕获、SearchMode 关卡切换与客机自动进图、2D Fam PaperFlipbook 人物显示与名牌/颜色、准星射线与 E/Enter 交互、完整模式 A/B 对局手感、断线暂停/重连恢复的真实场景、以及真实存档哈希零污染。仅通过 Linux 环回/单元测试不能替代本矩阵。

| # | 检查项 | 操作与观察点 | 结果 |
|---|---|---|---|
| 1 | 构建与加载 | 两实例均加载同一 `version.dll`，日志记录 PE 签名/偏移校验通过、序言校验通过；进入 3D 场景后 F8 面板可正常开关 | [ ] |
| 2 | DX11 / DX12 液态玻璃 F8 面板 | 分别在 DX11 与 DX12 下打开 F8 液态玻璃面板：中文显示正常、拖拽/缩放/折叠正常、无花屏/崩溃；新增的 **「PvP房间与规则」** 页签可见可切换，确认其中的房间设置/FairPvP、本地预览、「PvP 对战邀请」窗口与独立对战 HUD 显示正常 | [ ] |
| 3 | 房主 SearchMode 门禁 | 房主仅在 **SearchMode 空闲大厅**时允许客机连接；房主处于主对局/传送中/已有连接时连接被明确拒绝；客机连接后被自动 `OpenLevel` 带入住户地图并进入访客 SearchMode 表现 | [ ] |
| 4 | 访客大厅围栏 | 客机在访客大厅可移动/转镜头/看见远端人物，但门、灵魂、兔子、钥匙等原局交互全部无效且不产生进度/存档写入；客机不能触发原生 `StartMainGame` | [ ] |
| 5 | 2D Fam 远端立绘与系统指针 | 双方各自只渲染远端座位：远端显示 2D Fam PaperFlipbook（待机/移动等状态切换正常）、按座位区分的染色与 Slate 名牌、朝向/位置同步平滑；生成前后及每次大厅/对局切换后，`MainGameSubsystem+0xB8`（Bartender）与 `SearchModeSubsystem+0x60`（SearchModePlayer）指针保持不变、不被覆盖，`MainGameSubsystem+0xB0` 亦不被改写 | [ ] |
| 6 | 准星瞄准与邀请 | 准星对准远端人物（默认 300cm 内）出现提示，按 **E** 发出邀请；对方按 **E** 或 **Enter** 接受；拒绝/超时/取消路径正常；全程 **不会重复触发原生 E 交互**；非空闲大厅或对局/结算期间邀请被禁用 | [ ] |
| 7 | 模式 A 对称完整资源 PvP | 选择 **模式 A（对称完整资源 PvP）**：双方各自选杯且对方保密，轮流完成出杯/饮酒/手牌/技巧卡/规则提案与改规则/结算；双倍、三倍、水、地狱生命之水、突然死亡、世界末日、脑雾、禁酒令等代表性规则按 `docs/pvp/rule-mapping.md` 生效且不重复叠加 | [ ] |
| 8 | 模式 B 主机玩家 vs 客机梵 | 选择 **模式 B（主机玩玩家 / 客机玩梵）**：房主负责酒组/改规则提案与玩家手牌操作，客机只做梵的选杯决定、不显示玩家手牌/酒组选项；**仅房主可改酒组**；原生 Bartender AI 不接管选杯 | [ ] |
| 9 | 客机付费梵诡规则 | 客机用自己的梵金币池施放付费梵诡规则：扣除 `规则费用 × coin_used_mult` 并立即从客机钱包扣除、有 `PaidFamRuleCast` 日志；即使房主随后改掉/重抽该提案，**已扣金币不返还**；金币不足时拒绝；规则在下轮 `begin_round` 才激活 | [ ] |
| 10 | 无 LP 与爆杯/平局结算 | 验证模式 A/B 均无 LP 字段/显示/结算；爆杯或平局后显示结果并安全返回大厅，不写剧情/成就/进度；对局结束后可重新邀请再开一局 | [ ] |
| 11 | 对局中断线暂停与重连 | 对局中分别制造客机断线与房主断线：客机断线进入暂停帧，重连时凭 slot 绑定的 `resume_token` 恢复精确快照与待决决策（含 RNG 游标/冻结的选杯/出牌状态），错误 token/错误座位被拒绝；房主断线走安全回退（回到大厅/菜单，不卡死），重进后可重新邀请 | [ ] |
| 12 | 真实存档零污染 | 上述全部手动项完成后，重新计算真实 `GameData.sav` / `SystemData.sav` 的 SHA256，与测试前**完全一致**；原版存档目录无新增/修改，所有联机写入仅落在 `SaveGames_MP`（或 `SaveMode=block` 时完全不落盘）；Steam 成就未误触发 | [ ] |

## 3. 实机异常与降级确认

- [ ] 日志中无 `NativeMutationAttempt` 违规写入（进度/存档/原生 RNG/原生对局推进/AI 选杯/子系统注册），无输入围栏失效（暂停/过期 revision/重复 `input_id` 均被拒绝）。
- [ ] 22 个 `GA_MainGameState_*` 表现状态均映射到对应表现或安全降级为 `NeutralTransition`，不改变 DuelCore 规范状态/版本。
- [ ] 缺失 Fam 动画资源时仅降级为静态待机立绘，不崩溃、不影响对局。
- [ ] 若任一护栏（state fence / input fence）失败，或任一必测项未执行，按发布阻断处理，不得以“Linux 测试已通过”替代。

## 4. 签核记录

| 项目 | 记录 |
|---|---|
| 分支 / 提交号 | |
| 构建产物 SHA256（`version.dll` / `pukey-mp-peer.exe`） | |
| 测试环境（OS、Proton / Wine 版本、DX11 或 DX12） | |
| 自动门禁结果与日志路径 | |
| 双实例手动 QA 证据（截图/日志/存档 SHA256 前后对比） | |
| 执行人 / 日期 / 结论 | |
