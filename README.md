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

基于 **自定义 TCP 二进制协议（PGMP v2）** 的《酒鬼女神的酒诡》（Steam AppID `4150720`，UE 5.8）联机 Mod。通过 `version.dll` 代理注入（Linux Steam + Proton 使用 `WINEDLLOVERRIDES="version=n,b" %command%`，Windows 原生自动加载），支持双人联机并覆盖以下核心系统：

- **卡牌 / 饮品牌库 / 手牌 / 技巧卡 / 酒杯系统**：牌库顺序、手牌增删、出杯、Ban/Bless、技巧卡栏与等级、封印/盖牌、技巧使用与取消、洗杯、先后手与远程 PvP 选杯同步。
- **金钱 / 硬币与 FairPvP 经济系统**：金币余额与倍率同步、规则费用支付合并事务、公平 PvP 开局统一初始金币与倍率。
- **改规则系统**：女神规则槽（Gauge）、主规则与搭档规则组合、规则建议、重抽/重置与房主权威随机规则同步。
- **完整醉酒度 / TP / LP / 冷却 / Bust 系统**：完整同步 10 项醉酒度字段、`TotalTP`、`LP / MaxLP`、4 项规则状态标志，支持对手爆杯传导。
- **灵魂系统**：灵魂获取去重、重置当轮规则（保留被动）、逐字节同步 `0x68` 字节 `FBCS_SoulModifierTotals`、FairPvP 灵魂修正值对齐，并在离线后恢复本地原值。
- **三层本地存档与成就零污染隔离**：
  1. **独立联机存档目录（默认 `SaveMode=redirect`）**：Win32 `CreateFileW / CreateFile2 / DeleteFileW / MoveFileW / ReplaceFileW / GetFileAttributesW / GetFileAttributesExW / FindFirstFileW / CreateDirectoryW` 全链路重定向；联机期间真实存档 `AppData\LocalLow\AllianceArts\PUKEY_GODDESS_SHOT_TRICK\*.sav`（`GameData.sav` / `SystemData.sav`）透明重定向到独立目录 `...\PUKEY_GODDESS_SHOT_TRICK\SaveGames_MP\`，同时兼容 `Saved\SaveGames` 路径；原版存档零改动；另支持 `SaveMode=block` 严格禁止联机写入原版存档。
  2. **成就隔离**：联机期间临时修补 `Achievement_IsDisabled`，屏蔽 Steam 成就误触发，退出联机后精确还原。
  3. **内存进度沙盒**：联机前一次性快照 15 项进度标量与两组 `0x68` 字节灵魂修正值，退出联机后原样恢复。
- **掉线重连**：自动重连（`AutoReconnect=1`）与界面「立即重连」按钮；房主持久监听并自动下发全量状态快照。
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

双击：
- `installer\install_windows.bat`（调用 PowerShell，自动提权/执行策略绕过）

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
4. 首次运行会在同目录生成 `pukey_mp.ini` 与日志 `pukey_mp.log`。

---

## 联机使用说明

1. **启动顺序（重要）**：游戏启动与主菜单阶段不会开启联机、也不会启用存档隔离（不影响「继续游戏 / 新游戏 / 菜单 3D 界面」）；**必须先进入游戏内的 3D 对局场景**，再按 `F8` 打开面板开启联机。主菜单中「启动 / 连接」按钮会提示先进入游戏。
2. **房主（Host）**：进入游戏后按 `F8`，选择「房主 (Host)」→ 点击「启动 / 连接」，默认监听 `0.0.0.0:27420`（`pukey_mp.ini` 中的 `Mode=host` 仅作为进入游戏后的默认选项，不会在主菜单自动启动）。
3. **客机（Client）**：进入游戏后按 `F8`，选择「客机 (Client)」、`Host=<房主局域网 IP / Tailscale / ZeroTier / 公网端口转发 IP>`、`Port=27420`，点击「启动 / 连接」。
4. **面板快捷键与窗口**：
   - **`F8`**：显示 / 隐藏中文 ImGui 液态玻璃悬浮窗（折叠时为角落迷你胶囊，可随时展开）；悬浮窗可像桌面窗口一样拖拽、拖动边缘缩放与折叠，尺寸位置自动保存至 `pukey_imgui.ini`。
   - **`F9`**：强制全量状态重同步（房主下发 `FullStateSnapshot`）。
   - 面板包含三个分页：**联机大厅**（房间成员列表：本机昵称/角色与对手昵称/连接延迟、模式/IP/端口/昵称、FairPvP、存档隔离模式与目录、液态玻璃参数、自动重连 / 立即重连）、**对局监控**（双方金币、酒精度/上限、TP、LP、Bust 状态、女神规则槽与手牌/技巧/灵魂统计）、**聊天与日志**（实时中文事件日志与聊天框）。
5. **掉线重连**：默认 `AutoReconnect=1`，客机掉线后自动重连并由房主推送当前全量快照，不会重复扣费/重置 FairPvP；也可在面板点击「立即重连」。

---

## 存档与成就安全说明

- 默认 `SaveMode=redirect`：联机期间游戏对真实存档目录 `AppData\LocalLow\AllianceArts\PUKEY_GODDESS_SHOT_TRICK\`（`GameData.sav` / `SystemData.sav`）及 `Saved\SaveGames\` 的读写/枚举/删除会被透明重定向到独立目录 `SaveGames_MP\`，单机原版存档 **保持完全不动**；主菜单/未开启联机时存档隔离完全不启用。
- 如希望联机完全不落盘：将 `pukey_mp.ini` 中 `SaveMode` 改为 `block`。
- 联机模式默认开启 `SaveGuard=1`，同时禁用 Steam 成就触发并保存/恢复内存进度。
- **尽管如此，Pre-Alpha 阶段仍强烈建议手动备份 `AppData\LocalLow\AllianceArts\PUKEY_GODDESS_SHOT_TRICK\` 与 Steam 云存档，并在测试存档中体验。**

---

## 自定义 TCP 协议（PGMP v2）概览

- 端口默认 `27420/TCP`，支持局域网、ZeroTier/Tailscale 虚拟局域网或端口转发。
- 帧格式（小端）：
  `[FrameHeader: 16B = magic(0x504D4750) + version(2) + msg_type(2) + seq(4) + payload_len(4)] + [Payload] + [CRC32: 4B]`
- 握手 `Hello / HelloAck` 校验协议版本 `2` 与游戏构建签名 `0x58902052`（同时校验 PE 时间戳与镜像大小）；拒绝 v1 与不匹配版本。
- 支持消息族：`Hello/HelloAck/Ping/Pong/MatchStart/FullStateSnapshot/ResyncRequest/DeckSync/BoardSync/CoinFlip/GlassSelect/DrinkPlayed/DeckMutation/CardInventorySync/TrickUsed/TrickCanceled/CardStateSync/CoinSync/RuleStateSync/StatusSync/AlcoholFullSync/SoulSync/Chat/Disconnect`。
- 房主权威快照 + 双向事件同步 + `EventDeduplicator` 去重 + 序列号/版本校验；CRC32 与 `WSAStartup` 均线程安全一次初始化；支持 20 次以上连续断线重连（房主单次绑定持久监听，无端口空窗）。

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
├── third_party/
│   ├── imgui/               # Dear ImGui v1.91.8 (MIT)
│   └── imgui-liquid-glass/  # SoyBeanMilkx/imgui-liquid-glass 参考源码 (MIT)
├── installer/               # Linux / Windows 一键安装卸载器
├── tools/                   # verify_prologues / mock_peer / relay_server / scenario_runner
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

# 运行全部 C++ 测试（15 个套件）
./build/pgmp_tests --suite all

# 运行 S1–S4 端到端场景（真实环回 TCP 同步、20 次重连、存档隔离、并发与序言 fail-closed）
./build/pgmp_scenarios --scenario all

# 针对本机真实游戏主程序校验 36 处序言与 PE 头
./build/verify_prologues "/path/to/PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe"

# 内存/未定义行为与数据竞争检查
SANITIZER=address,undefined bash build.sh
SANITIZER=thread bash build.sh

# 安装器测试（仅使用临时目录，不触碰真实 Steam）
python3 -m unittest tests/test_installer.py -v
```

---

## 已知限制与免责声明

- **Pre-Alpha**：真实 Windows 图形环境 / Steam Proton 双端完整对局尚未完成图形化实机回归；目前通过单元测试、模拟六系统环回 TCP 场景（S1–S4）、ASan/UBSan、TSan、真实游戏 PE/序言校验及 CLI 双端通信验证。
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
