# 《酒鬼女神的酒诡》联机 Mod（PUKEY GODDESS SHOT TRICK · Custom TCP Multiplayer Mod）

> ## ⚠️ 极早期测试阶段（Pre-Alpha）警告
>
> **本项目目前处于极早期测试阶段（Pre-Alpha / v0.1.0-alpha.1），尚未完成真实双端图形环境的完整实机对局验证。**
>
> 使用本项目可能导致：**游戏崩溃、卡死、掉线、联机状态不同步、回合卡住、原版存档或 Steam 成就异常**等问题。
>
> **使用前请务必手动备份原版存档目录（`%USERPROFILE%\AppData\LocalLow\AllianceArts\PUKEY_GODDESS_SHOT_TRICK\` 下的 `GameData.sav` / `SystemData.sav`）与 Steam 云存档，并仅在测试存档 / 副本进度中体验，切勿用于唯一存档。**
>
> 本项目为非官方社区 Mod，与游戏开发商、发行商及 Valve 均无关联；因使用本 Mod 造成的任何存档损坏或数据丢失，作者不承担责任。如不接受上述风险，请立即停止使用。

---

## 项目简介

基于 **自定义 TCP 二进制协议（PGMP v2 基础同步 + PGMP v3 完整 PvP）** 的《酒鬼女神的酒诡》（Steam AppID `4150720`，UE 5.8）联机 Mod。通过 `version.dll` 代理注入（Linux Steam + Proton 使用 `WINEDLLOVERRIDES="version=n,b" %command%`，Windows 原生自动加载），支持双人联机并覆盖以下核心系统：

- **卡牌 / 饮品牌库 / 手牌 / 技巧卡 / 酒杯系统**：牌库顺序、手牌增删、出杯、Ban/Bless、技巧卡栏与等级、封印/盖牌、技巧使用与取消、洗杯、先后手与远程 PvP 选杯同步。
- **金钱 / 硬币与 FairPvP 经济系统**：金币余额与倍率同步、规则费用支付合并事务、公平 PvP 开局统一初始金币与倍率。
- **改规则系统**：女神规则槽（Gauge）、主规则与搭档规则组合、规则建议、重抽/重置与房主权威随机规则同步。
- **完整醉酒度 / TP / LP / 冷却 / Bust 系统**：完整同步 10 项醉酒度字段、`TotalTP`、`LP / MaxLP`、4 项规则状态标志，支持对手爆杯传导。
- **灵魂系统**：灵魂获取去重、重置当轮规则（保留被动）、逐字节同步 `0x68` 字节 `FBCS_SoulModifierTotals`、FairPvP 灵魂修正值对齐，并在离线后恢复本地原值。
- **三层本地存档与成就零污染隔离**：
  1. **启动即全程独立联机存档（默认 `SaveMode=redirect`）**：在 `DllMain` 中即挂载 Win32 `CreateFileW / CreateFile2 / DeleteFileW / MoveFileW / ReplaceFileW / GetFileAttributesW / GetFileAttributesExW / FindFirstFileW / CreateDirectoryW` IAT 重定向并全程常驻；从游戏启动（含首次语言选择与主菜单）起，真实存档 `AppData\LocalLow\AllianceArts\PUKEY_GODDESS_SHOT_TRICK\*.sav`（`GameData.sav` / `SystemData.sav`）始终透明重定向到独立目录 `...\PUKEY_GODDESS_SHOT_TRICK\SaveGames_MP\`，同时兼容 `Saved\SaveGames` 路径；永不读/写原版存档；另支持 `SaveMode=block` 严格禁止写入。
  2. **成就隔离**：仅修补 `UBCS_AchievementSubsystem::IsAchievementDisabled` 专属 thunk（`0x04D90F80`）及其 10 处专属调用点，屏蔽 Steam 成就误触发并原子回滚；**绝不修改被 MSVC ICF 复用、被 573 个 UE5/UINavigation 虚表共享的 `0x04480680` 存根**。
  3. **内存进度沙盒**：联机前一次性快照 15 项进度标量与两组 `0x68` 字节灵魂修正值，退出联机后原样恢复。
- **掉线重连**：自动重连（`AutoReconnect=1`）与界面「立即重连」按钮；房主持久监听并自动下发全量状态快照。
- **PGMP v3 完整自定义 PvP**：
  - **房主权威确定性内核 `DuelCore`**：内置 12 种地狱之酒、10+2 张酒诡/状态卡、16 条梵诡规则与分流域 RNG（出杯/洗杯/硬币/抽牌/规则候选/随机目标/判定骰各自独立流，保证双端确定性一致）。
  - **两种房间可选模式**：
    - **模式 A（对称完整资源 PvP）**：双方拥有对等的玩家套牌/手牌/金币与完整操作权，各自选杯保密。
    - **模式 B（主机玩玩家 / 客机玩梵）**：主机操作玩家手牌、酒组与规则提案；客机作为梵负责选杯，并可用自己的梵金币池主动施放梵诡规则（`PaidFamRuleCast`），费用按 `规则费用 × coin_used_mult` 立即扣除，**被房主改掉/重抽也不返还**；且**仅房主可改酒组**。
    - 两种模式均**无 LP**，爆杯或平局后返回大厅，不写剧情/成就/进度。
  - **FairPvP 房间自定义开局与自定义预设**：可配置金币、梵金币池、玩家等级、最大醉酒度、手牌上限、初始手牌数、可解锁酒/卡以及 1–4 阶卡牌技能等级；支持默认/经典/全解锁内置预设与房间设置哈希校验；在「PvP房间与规则」页签的 **「自定义规则预设（保存/加载）」** 中可将当前「对局模式 + FairPvP 全部参数」命名保存、一键加载或删除（最多 32 个），持久化到游戏目录 `Binaries/Win64/pukey_pvp_presets.ini`（不进原版存档目录）。
  - **探索大厅门禁与邀请**：仅房主在 SearchMode 空闲大厅时允许客机连接；房主拒绝非空闲状态连接，客机自动 `OpenLevel` 进入房主地图；访客大厅交互（门/灵魂/兔子/钥匙/原生开局等）全部围栏；远端以 2D Fam PaperFlipbook 渲染，带座位染色与名牌，且不覆盖 `MainGameSubsystem+0xB8`（Bartender）/ `SearchModeSubsystem+0x60`（SearchModePlayer）；准星对准远端按 **E** 发送邀请，对方按 **E** 或 **Enter** 接受，不与原生交互重复触发。
  - **断线暂停与精确重连**：对局中掉线进入暂停帧，按 slot 绑定的 128 位 `resume_token` 精确恢复快照与待决决策/RNG 游标；错误 token 或错误座位被拒绝；房主掉线安全回退大厅/菜单，可重新邀请。
  - **F8 面板与 HUD**：F8 面板新增 **「PvP房间与规则」** 页签（内含房间设置/FairPvP、本地预览与「PvP 对战邀请」窗口）与独立中文对战 HUD，不显示 LP 或对方私密手牌。
  - 详细规则与行为契约见 [`docs/pvp/rule-mapping.md`](docs/pvp/rule-mapping.md)、[`docs/pvp/mode-b-behavior.md`](docs/pvp/mode-b-behavior.md)、[`docs/pvp/native-stage-contract.md`](docs/pvp/native-stage-contract.md)；发布前验证见 [`docs/pvp/release-checklist.md`](docs/pvp/release-checklist.md)。
- **简体中文 Dear ImGui 液态玻璃悬浮窗**：支持 DirectX 11 与 DirectX 12，自动加载系统微软雅黑 / 黑体 / 宋体等 CJK 字体，内置 **液态玻璃（Liquid Glass）** 实时模糊、折射、7 波段色散与高光效果，并可在面板内实时调节；窗口支持像桌面窗口一样自由拖拽、边缘缩放与折叠，尺寸位置保存在游戏目录 `pukey_imgui.ini`；若 DXGI 未在 6 秒内捕获，自动降级为简体中文 Unicode Win32 悬浮窗。
- **一键安装器**：Linux（Python，自动扫描 Steam 库并写入 `localconfig.vdf` 启动参数）与 Windows（原生 PowerShell / BAT，免 Python）。

---

## 支持平台与游戏版本

| 平台 | 支持情况 | 说明 |
| --- | --- | --- |
| Linux Steam + Proton | ✅ 主要目标平台 | 通过 `WINEDLLOVERRIDES="version=n,b" %command%` 加载 `version.dll` |
| Windows 10 / 11 x64 | ✅ 支持 | 将 `version.dll` 放到游戏 `Binaries\Win64` 即可自动代理加载 |

**严格适配的游戏构建版本：**
- 可执行文件：`PUKEY_GODDESS_SHOT_TRICK/Binaries/Win64/PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe`
- 引擎：Unreal Engine 5.8（`++UE5+Release-5.8`，CL `58902052`）
- PE 时间戳：`0x8ED99CFF`
- PE 镜像大小：`0x093DE000`

> 若游戏更新导致上述 PE 头或 36 处关键函数序言字节不匹配，Mod 会 **Fail-Closed**（拒绝注入任何 Hook 并记录日志到 `Binaries/Win64/pukey_mp.log`），不会破坏游戏文件。

---

## 一键安装

> 安装前请先退出正在运行的 Steam（或安装完成后彻底退出并重启 Steam，使启动参数生效），并建议手动备份 `Saved\SaveGames`。

### Linux（Steam + Proton）

```bash
# 方式一：一键脚本（推荐）
./installer/install_linux.sh

# 方式二：直接调用 Python 安装器（交互式中文菜单）
python3 installer/install.py

# 非交互安装示例（默认房主，独立联机存档重定向）
python3 installer/install.py --install --yes --mode host --port 27420 --name Player

# 环境检测 / 卸载
python3 installer/install.py --check
python3 installer/install.py --uninstall --yes
```

Linux 安装器会自动：
1. 扫描 `~/.local/share/Steam`、`~/.steam/steam`、`~/.steam/debian-installation`、Flatpak Steam 路径及各级 `steamapps/libraryfolders.vdf`（兼容新版 `path` 与旧版数字键格式），定位 AppID `4150720` 的游戏目录。
2. 将 `version.dll` 安装到 `Binaries/Win64/`，生成中文注释的 `pukey_mp.ini`（`SaveMode=redirect`、`MPSaveFolder=SaveGames_MP`、`AutoReconnect=1`、`FairPvP=1`）。
3. 自动备份并修改所有 `userdata/<uid>/config/localconfig.vdf`，仅为 AppID `4150720` 合并写入启动参数：
   `WINEDLLOVERRIDES="version=n,b" %command%`（已有 `gamemoderun %command%` 等参数会自动保留合并，重复运行幂等）。
4. 卸载时仅移除 `version.dll` 与启动参数中的 `WINEDLLOVERRIDES="version=n,b"`，**绝不触碰任何存档目录**。

### Windows 10 / 11

1. 从 [Release](https://github.com/colorgarden/pukey-goddess-mp-mod/releases) 下载并解压 `pukey-goddess-mp-mod-vX.Y.Z.zip`。
2. 在解压目录中双击 `installer\install_windows.bat`（调用 PowerShell，按提示选择 `[1] 一键安装联机 Mod` 并确认即可；安装器会自动扫描 Steam 库并把 `version.dll`、`pukey_mp.ini` 复制到 `Binaries\Win64\`）。

> 注意：Release 里的 `pukey-mp-peer.exe` 是测试用对端工具，**不是安装器**，不需要双击；Windows 也无需设置 Steam 启动参数，`version.dll` 放在游戏 `Binaries\Win64\` 会随游戏自动加载。

或右键 PowerShell 运行：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\installer\install_windows.ps1
```
Windows 安装器会自动通过注册表与默认路径扫描 Steam 库（含 `libraryfolders.vdf` 多盘符），将 `version.dll` 与 UTF-8 中文 `pukey_mp.ini` 安装到 `Binaries\Win64\`。

支持参数：`-Uninstall`、`-Check`、`-RemoveConfig`、`-Mode host|client`、`-Host <ip>`、`-Port <port>`、`-Name <name>`、`-SaveMode redirect|block`。

### 手动安装（可选）

1. 从 [Release](https://github.com/colorgarden/pukey-goddess-mp-mod/releases) 或构建产物获取 `version.dll`。
2. 复制到：
   `<Steam安装目录>/steamapps/common/PUKEY_GODDESS_SHOT_TRICK/PUKEY_GODDESS_SHOT_TRICK/Binaries/Win64/version.dll`
3. Linux Steam 启动选项设置为：
   ```
   WINEDLLOVERRIDES="version=n,b" %command%
   ```
   （Windows 无需此步）
4. 首次运行会在同目录生成 `pukey_mp.ini` 与日志 `pukey_mp.log`（自定义规则预设保存在 `pukey_pvp_presets.ini`）。

---

## 联机使用说明

1. **启动顺序（重要）**：独立联机存档重定向（`SaveGames_MP`）在游戏启动时即启用并全程常驻，不影响正常进入游戏；**联机网络需先进入游戏内的 3D 探索大厅（SearchMode）**，再按 `F8` 打开面板开启。
2. **联机（PGMP v3 PvP，统一入口为「联机大厅」页签的「启动 / 连接」）**：
   - **房主（Host）**：进入 3D 探索大厅后按 `F8` → 先到 **「PvP房间与规则」** 页签选择 **模式 A / 模式 B** 与 FairPvP（可点「默认/经典/全解锁预设」，也可把常用配置保存为自定义预设）→ 回到 **「联机大厅」** 页签确认「联机模式 = 房主 (Host)」与端口（默认取自 `pukey_mp.ini`，安装器默认写入 `27420`）→ 点击 **「启动 / 连接」** 即开始监听（顶部显示 `PGMP v3 房主: 监听中 端口=...`）。
   - **客机（Client）**：先进入游戏内 3D 探索大厅 → 按 `F8` → 在 **「联机大厅」** 页签把「联机模式」切为 **「客机 (Client)」** → 填写 **「房主 IP」**（局域网/Tailscale/公网域名或 IP，`0.0.0.0` 仅房主监听可用；支持直接填 `host:端口`，连接时会自动拆分并覆盖端口框）与 **「端口」**（与房主一致）→ 点击 **「启动 / 连接」** 即连接房主；连接、握手、进入房主大厅（`LobbyEnter`/传送/`LobbyReady`）与断线原因都会写入 `pukey_mp.log`；掉线后点击 **「立即重连」** 可凭 `resume_token` 恢复对局。
   - 连接成功后双方在 SearchMode 空闲大厅中，准星对准远端人物按 **E** 发出邀请，对方按 **E** 或 **Enter** 接受。
   - **「PvP房间与规则」** 页签只负责模式 A/B、FairPvP 开局参数与本地预览，不再重复放置启动/连接按钮；「断开联机」停止 v3 会话；「强制全量同步 (F9)」在 v3 对局中向房主请求全量快照重同步。
3. **面板快捷键与窗口**：
   - **`F8`**：显示 / 隐藏中文 ImGui 液态玻璃悬浮窗（折叠时为角落迷你胶囊，可随时展开）；悬浮窗可像桌面窗口一样拖拽、拖动边缘缩放与折叠，尺寸位置自动保存至 `pukey_imgui.ini`。
   - **`F9`**：强制全量状态重同步（PGMP v3 对局内触发客户端 `ResyncRequest` / 房主重新下发快照）。
   - 面板包含四个分页：**联机大厅**（房间成员列表、PGMP v3 状态、联机模式/IP/端口/昵称、存档隔离模式与目录、启动 / 连接、断开联机、强制同步、液态玻璃参数）、**对局监控**、**聊天与日志**、**PvP房间与规则**（PvP 模式选择、FairPvP 自定义预设与各项参数、房间设置摘要）；对局期间另行叠加中文 **PvP 对战 HUD**。
4. **PvP 流程**：房主进入 3D 探索大厅后打开 F8，在「PvP房间与规则」中选择 **模式 A（对称完整资源 PvP）** 或 **模式 B（主机玩玩家 / 客机玩梵）** 并配置 FairPvP，再回「联机大厅」点「启动 / 连接」开始监听；客机按上述步骤连接后，双方用准星对准远端人物按 **E** 发出邀请，对方按 **E** 或 **Enter** 接受；客机自动进入房主地图并锁定房间设置。对局中掉线会进入暂停帧并可凭 `resume_token` 精确恢复；爆杯/平局后返回大厅，可重新邀请再战。
5. **掉线重连**：对局中掉线会进入暂停帧，客机可在「联机大厅」点击 **「立即重连」** 凭 `resume_token` 恢复精确快照与待决决策，不会重复扣费/重置 FairPvP。

---

## 存档与成就安全说明

- 默认 `SaveMode=redirect`：自游戏启动起（`DllMain` 即挂载 IAT 重定向，全程常驻不随断连关闭）游戏对真实存档目录 `AppData\LocalLow\AllianceArts\PUKEY_GODDESS_SHOT_TRICK\`（`GameData.sav` / `SystemData.sav`）及 `Saved\SaveGames\` 的读写/枚举/删除始终透明重定向到独立目录 `SaveGames_MP\`，单机原版存档 **保持完全不动**。
- 如希望联机完全不落盘：将 `pukey_mp.ini` 中 `SaveMode` 改为 `block`。
- 联机模式默认开启 `SaveGuard=1`，同时禁用 Steam 成就触发并保存/恢复内存进度。
- **尽管如此，Pre-Alpha 阶段仍强烈建议手动备份 `AppData\LocalLow\AllianceArts\PUKEY_GODDESS_SHOT_TRICK\` 与 Steam 云存档，并在测试存档中体验。**

---

## 自定义 TCP 协议（PGMP v2 基础 + PGMP v3 PvP）概览

- 端口默认 `27420/TCP`，支持局域网、ZeroTier/Tailscale 虚拟局域网或端口转发。
- 帧格式（小端）：
  `[FrameHeader: 16B = magic(0x504D4750) + version(2) + msg_type(2) + seq(4) + payload_len(4)] + [Payload] + [CRC32: 4B]`
- 握手 `Hello / HelloAck` 校验协议版本与游戏构建签名 `0x58902052`（同时校验 PE 时间戳与镜像大小）；拒绝 v1、错配版本与不匹配构建。
- **PGMP v2** 消息族：`Hello/HelloAck/Ping/Pong/MatchStart/FullStateSnapshot/ResyncRequest/DeckSync/BoardSync/CoinFlip/GlassSelect/DrinkPlayed/DeckMutation/CardInventorySync/TrickUsed/TrickCanceled/CardStateSync/CoinSync/RuleStateSync/StatusSync/AlcoholFullSync/SoulSync/Chat/Disconnect`。
- **PGMP v3**（`src/pgmpx/`）扩展：房间设置 `RoomSettingsV3`（模式、FairPvP 哈希/修订、邀请超时与瞄准距离）、邀请 `InviteOfferV3/InviteResponseV3`、大厅 `LobbyReadyV3`、握手 `HelloV3`（携带 slot 绑定 `resume_token`）、`StateAckV3`、`ReturnToLobbyV3`、快照分片与拒绝原因 `RejectReasonV3`；v2 帧在 v3 解码器中以 `VersionMismatch` 快速失败，不支持降级。
- 房主权威快照 + 双向事件同步 + `EventDeduplicator` 去重 + 序列号/版本校验；CRC32 与 `WSAStartup` 均线程安全一次初始化；支持 20 次以上连续断线重连（房主单次绑定持久监听，无端口空窗）。
- PvP 对局由房主权威 `DuelCore` 驱动，快照采用哈希/版本校验与分片传输；客机决策经输入围栏提交，断线重连按 `resume_token` 恢复精确快照与待决决策。

---

## 目录结构

```
.
├── src/                     # Mod 核心 C++17 源码
│   ├── protocol.*           # PGMP v2 编解码
│   ├── stream_decoder.*     # O(N) 流式拆包 / 重同步
│   ├── sync_state.*         # 规范状态与事件去重
│   ├── net_tcp.* / net_session.* / socket_ops.*  # TCP 网络层
│   ├── hook.* / hook_manifest.* / game_offsets.hpp / ue_types.hpp
│   ├── sync_cards.* / sync_economy.* / sync_rules.* / sync_status.* / sync_souls.*
│   ├── save_path.* / save_sandbox.* / save_isolation.*
│   ├── liquid_glass.*       # Liquid Glass DX11/DX12 HLSL 移植
│   ├── imgui_overlay.* / ui_window.*  # 中文 ImGui 悬浮窗 + Unicode Win32 兜底
│   ├── game_hooks.* / proxy_version.cpp / config.hpp / version.def
│   ├── pgmpx/               # PGMP v3 传输无关线层、V3 消息与分片会话
│   │   └── wire.* / messages.* / session.*
│   └── pvp/                 # PGMP v3 PvP 核心：DuelCore、规则/卡牌/饮料、模式 A/B、
│       │                    # FairPvP、房间/邀请、大厅门禁与传送、2D Fam 远端立绘、
│       │                    # 输入围栏、掉线暂停/重连、HUD
│       └── catalog_data.inc # 由 content/pvp/*.csv 生成（勿手改）
├── content/pvp/             # PvP 数据目录（drinks/cards/rules/rules_mode_a CSV）
├── docs/pvp/                # PvP 契约文档与发布前检查清单
│   ├── native-stage-contract.md
│   ├── rule-mapping.md
│   ├── mode-b-behavior.md
│   └── release-checklist.md
├── third_party/
│   ├── imgui/               # Dear ImGui v1.91.8 (MIT)
│   └── imgui-liquid-glass/  # SoyBeanMilkx/imgui-liquid-glass 参考源码 (MIT)
├── installer/               # Linux / Windows 一键安装卸载器
├── tools/                   # verify_prologues / mock_peer / relay_server / scenario_runner
│   └── gen_pvp_catalog.py   # 由 content/pvp CSV 生成 catalog_data.inc（支持 --check）
├── tests/                   # C++ 单元/场景测试 + Python 安装器测试
├── build.sh                 # 一键构建（Linux 原生工具 + Zig Windows x64 version.dll）
└── README.md
```

---

## 从源码构建与测试

依赖：Linux 环境、`g++`（C++17）、`python3`、`zig`（用于交叉编译 Windows x64，可放在 `PATH` 中或 `/tmp/opencode/zig/usr/bin/zig`）。

```bash
# 完整构建（生成 Windows x64 version.dll / pukey-mp-peer.exe + Linux 工具 + 全部测试）
bash build.sh

# 运行全部 C++ 套件（当前注册 28 个套件，含 PvP 核心/模式 B/房间/大厅/立绘等）
./build/pgmp_tests --suite all

# 运行 S1–S4 端到端场景（真实环回 TCP 同步、20 次重连、存档隔离、并发与序言 fail-closed）
# 与 pgmp_tests 合计 29 个 C++ 测试入口
./build/pgmp_scenarios --scenario all

# 校验 content/pvp/*.csv 生成的 PvP 目录产物无漂移
python3 tools/gen_pvp_catalog.py --check

# 针对本机真实游戏主程序校验 PE 头与全部关键函数序言
./build/verify_prologues "/path/to/PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe"

# 内存/未定义行为与数据竞争检查
SANITIZER=address,undefined bash build.sh
SANITIZER=thread bash build.sh

# 安装器测试（仅使用临时目录，不触碰真实 Steam）
python3 -m unittest tests/test_installer.py -v
```

完整的发布前自动门禁与 Windows/Proton 双实例实机手动 QA 矩阵见 [`docs/pvp/release-checklist.md`](docs/pvp/release-checklist.md)。

---

## 已知限制与免责声明

- **Pre-Alpha**：PGMP v3 完整 PvP 逻辑已实现并通过 Linux 无头单元/场景测试（29 个 C++ 测试入口、ASan/UBSan、TSan、目录一致性校验、真实游戏 PE/序言校验与安装器测试），但**真实 Windows / Steam Proton 双实例图形化实机 QA 仍必须由用户执行**（DX11/DX12 液态玻璃 F8「PvP房间与规则」页签、SearchMode 大厅门禁与客机自动进图、2D Fam 远端立绘/染色/名牌及 `+0xB8`/`+0x60` 指针不被覆盖、准星 E/Enter 邀请不重复触发原生交互、模式 A/B 完整对局、掉线暂停与 `resume_token` 重连、以及真实 `GameData.sav` / `SystemData.sav` 前后 SHA256 零污染）。Linux 无头测试无法验证图形渲染、真实键鼠输入捕获与真实关卡传送，执行清单见 [`docs/pvp/release-checklist.md`](docs/pvp/release-checklist.md)。
- 仅适配当前提取的 UE 5.8 `CL-58902052` 游戏版本；游戏更新后需重新逆向更新偏移与序言清单（Fail-Closed 保护不会破坏原文件）。
- 依赖系统 `D3DCOMPILER_47.dll`、`d3d12.dll`、`dwmapi.dll`（Windows 10/11 与 Proton 默认提供）。
- 非官方 Mod，与游戏开发/发行方及 Valve 无关；使用即表示你已知悉 Pre-Alpha 风险并自行承担后果。
- 如遇问题请附上 `Binaries/Win64/pukey_mp.log` 提交 Issue。

---

## 第三方致谢与许可

- [Dear ImGui v1.91.8](https://github.com/ocornut/imgui) — MIT License
- [SoyBeanMilkx/imgui-liquid-glass](https://github.com/SoyBeanMilkx/imgui-liquid-glass) — 液态玻璃视觉效果与着色器算法参考移植（MIT；原始算法部分基于 AndroidLiquidGlassView, (c) 2025 QmDeve, MIT）
- 详细声明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)

## 许可

本项目基于 [MIT License](LICENSE) 开源。
