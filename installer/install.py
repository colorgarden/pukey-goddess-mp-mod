#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# noqa: SIZE_OK - self-contained cross-platform installer for release ZIP distribution

"""《酒鬼女神的酒诡》TCP 联机 Mod 安装/卸载器 (Linux & Windows, Python 3.8+, 零依赖)."""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

APP_ID = "4150720"
APP_NAME_CN = "酒鬼女神的酒诡"
INSTALL_DIR = "PUKEY_GODDESS_SHOT_TRICK"
SHIPPING_EXE = "PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe"
DEFAULT_PORT = 27420
MOD_DLL = "version.dll"
MOD_INI = "pukey_mp.ini"
BACKUP_SUFFIX = ".pgmp.bak"

WINEDLL_TOKEN = 'WINEDLLOVERRIDES="version=n,b"'
WINEDLL_VALUE = "version=n,b"
_WINEDLL_RE = re.compile(r"""WINEDLLOVERRIDES\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"']+))""", re.IGNORECASE)

LOCALCONFIG_PATH_KEYS = ["UserLocalConfigStore", "Software", "Valve", "Steam", "apps", APP_ID]

STEAM_RUNNING_NOTICE = "检测到 Steam 正在运行，请完全退出并重启 Steam 使启动参数生效"

PRE_ALPHA_BANNER = """============================================================
  《酒鬼女神的酒诡》联机 Mod 安装器
============================================================
⚠️  警告：当前为 Pre-Alpha 测试版本，联机功能仍处于早期阶段，
    可能出现崩溃、卡死、同步异常或存档问题。
    安装前请备份原版存档！
============================================================"""


# ---------------------------------------------------------------------------
# Console helpers
# ---------------------------------------------------------------------------

def print_info(message):
    print("[信息] %s" % message)


def print_ok(message):
    print("[成功] %s" % message)


def print_warn(message):
    print("[警告] %s" % message)


def print_error(message):
    print("[错误] %s" % message, file=sys.stderr)


def ask_yes_no(prompt, default=False):
    suffix = "[Y/n]" if default else "[y/N]"
    try:
        answer = input("%s %s: " % (prompt, suffix)).strip().lower()
    except (EOFError, KeyboardInterrupt):
        print("")
        return default
    if not answer:
        return default
    return answer in ("y", "yes", "是")


def input_with_default(prompt, default):
    try:
        answer = input("%s [%s]: " % (prompt, default)).strip()
    except (EOFError, KeyboardInterrupt):
        print("")
        return default
    return answer if answer else default


# ---------------------------------------------------------------------------
# Minimal VDF parser (preserves source offsets for surgical text patching)
# ---------------------------------------------------------------------------

class VdfToken(object):
    __slots__ = ("kind", "text", "start", "end")

    def __init__(self, kind, text, start, end):
        self.kind = kind
        self.text = text
        self.start = start
        self.end = end


class VdfNode(object):
    __slots__ = (
        "key",
        "value",
        "key_tok_start",
        "value_start",
        "value_end",
        "block_open",
        "block_close",
        "children",
    )

    def __init__(self, key, key_tok_start=-1):
        self.key = key
        self.value = None
        self.key_tok_start = key_tok_start
        self.value_start = None
        self.value_end = None
        self.block_open = None
        self.block_close = None
        self.children = []


def _tokenize_vdf(text):
    tokens = []
    i = 0
    length = len(text)
    while i < length:
        ch = text[i]
        if ch in " \t\r\n":
            i += 1
            continue
        if ch == "/" and i + 1 < length and text[i + 1] == "/":
            end = text.find("\n", i)
            i = length if end == -1 else end + 1
            continue
        if ch == "{":
            tokens.append(VdfToken("lbrace", "{", i, i + 1))
            i += 1
            continue
        if ch == "}":
            tokens.append(VdfToken("rbrace", "}", i, i + 1))
            i += 1
            continue
        if ch == '"':
            start = i
            i += 1
            buf = []
            while i < length:
                cur = text[i]
                if cur == "\\" and i + 1 < length:
                    nxt = text[i + 1]
                    if nxt in ('"', "\\"):
                        buf.append(nxt)
                        i += 2
                        continue
                    buf.append(cur)
                    i += 1
                    continue
                if cur == '"':
                    i += 1
                    break
                buf.append(cur)
                i += 1
            tokens.append(VdfToken("string", "".join(buf), start, i))
            continue
        start = i
        while i < length and text[i] not in ' \t\r\n{}"':
            i += 1
        tokens.append(VdfToken("word", text[start:i], start, i))
    return tokens


def parse_vdf(text):
    tokens = _tokenize_vdf(text)
    root = VdfNode("")
    stack = [root]
    i = 0
    count = len(tokens)
    while i < count:
        tok = tokens[i]
        if tok.kind == "rbrace":
            if len(stack) > 1:
                node = stack.pop()
                node.block_close = tok.start
            i += 1
            continue
        if tok.kind == "lbrace":
            i += 1
            continue
        if tok.kind == "word" and tok.text.startswith("[$"):
            i += 1
            continue
        key_tok = tok
        i += 1
        if i >= count:
            break
        nxt = tokens[i]
        node = VdfNode(key_tok.text, key_tok.start)
        stack[-1].children.append(node)
        if nxt.kind == "lbrace":
            node.block_open = nxt.start
            stack.append(node)
            i += 1
        else:
            node.value = nxt.text
            node.value_start = nxt.start
            node.value_end = nxt.end
            i += 1
    return root


def find_child(node, key):
    wanted = key.lower()
    for child in node.children:
        if child.key.lower() == wanted:
            return child
    return None


def find_path(root, keys):
    current = root
    for key in keys:
        current = find_child(current, key)
        if current is None:
            return None
    return current


def get_launch_options_value(text):
    root = parse_vdf(text)
    node = find_path(root, LOCALCONFIG_PATH_KEYS)
    if node is None:
        return None
    opts = find_child(node, "LaunchOptions")
    if opts is None or opts.value is None:
        return None
    return opts.value


# ---------------------------------------------------------------------------
# LaunchOptions merge / uninstall helpers
# ---------------------------------------------------------------------------

def _winedll_specs(match):
    raw = ""
    for group in match.groups():
        if group is not None:
            raw = group
            break
    return [spec.strip() for spec in raw.split(";") if spec.strip()]


def _is_version_spec(spec):
    if "=" not in spec:
        return False
    name, modes = spec.split("=", 1)
    return name.strip().lower() == "version" and modes.strip().lower() == "n,b"


def merge_install_launch_options(value):
    current = (value or "").strip()
    match = _WINEDLL_RE.search(current)
    if match:
        specs = _winedll_specs(match)
        if any(_is_version_spec(spec) for spec in specs):
            return current
        specs.append(WINEDLL_VALUE)
        replacement = 'WINEDLLOVERRIDES="%s"' % ";".join(specs)
        return (current[:match.start()] + replacement + current[match.end():]).strip()
    if not current:
        return WINEDLL_TOKEN + " %command%"
    return WINEDLL_TOKEN + " " + current


def strip_version_launch_override(value):
    current = (value or "").strip()
    match = _WINEDLL_RE.search(current)
    if not match:
        return current
    specs = _winedll_specs(match)
    if not any(_is_version_spec(spec) for spec in specs):
        return current
    remaining = [spec for spec in specs if not _is_version_spec(spec)]
    before = current[:match.start()].rstrip()
    after = current[match.end():].lstrip()
    if remaining:
        token = 'WINEDLLOVERRIDES="%s"' % ";".join(remaining)
        parts = [part for part in (before, token, after) if part]
        return re.sub(r"[ \t]{2,}", " ", " ".join(parts)).strip()
    parts = [part for part in (before, after) if part]
    return re.sub(r"[ \t]{2,}", " ", " ".join(parts)).strip()


def _vdf_escape(value):
    return value.replace("\\", "\\\\").replace('"', '\\"')


def _quoted(value):
    return '"' + _vdf_escape(value) + '"'


def _newline_of(text):
    return "\r\n" if "\r\n" in text else "\n"


def _line_indent(text, pos):
    line_start = text.rfind("\n", 0, pos) + 1
    match = re.match(r"[ \t]*", text[line_start:])
    return match.group(0) if match else ""


def _replace_node_value(text, node, new_value):
    if node.value_start is None or node.value_end is None:
        return text
    return text[:node.value_start] + _quoted(new_value) + text[node.value_end:]


def _insert_lines_into_block(text, block_node, lines):
    close = block_node.block_close
    if close is None:
        return text
    newline = _newline_of(text)
    if block_node.children:
        child_indent = _line_indent(text, block_node.children[0].key_tok_start)
    else:
        child_indent = _line_indent(text, close) + "\t"
    lines_text = "".join(child_indent + line + newline for line in lines)
    line_start = text.rfind("\n", 0, close) + 1
    if text[line_start:close].strip() == "":
        return text[:line_start] + lines_text + text[line_start:]
    close_indent = _line_indent(text, close)
    return text[:close] + newline + lines_text + close_indent + text[close:]


def _render_chain_lines(keys, launch_value):
    lines = []
    depth = ""
    for key in keys:
        lines.append(depth + _quoted(key))
        lines.append(depth + "{")
        depth += "\t"
    lines.append(depth + '"LaunchOptions"\t\t' + _quoted(launch_value))
    for _ in keys:
        depth = depth[:-1]
        lines.append(depth + "}")
    return lines


def patch_launch_options_text(text, install=True):
    """Returns (new_text, changed, resulting_launch_value)."""
    root = parse_vdf(text)
    target = find_path(root, LOCALCONFIG_PATH_KEYS)

    if install:
        if target is None or target.block_open is None:
            parent = root
            index = 0
            while index < len(LOCALCONFIG_PATH_KEYS):
                child = find_child(parent, LOCALCONFIG_PATH_KEYS[index])
                if child is None or child.block_open is None:
                    break
                parent = child
                index += 1
            remaining = LOCALCONFIG_PATH_KEYS[index:]
            launch_value = merge_install_launch_options("")
            lines = _render_chain_lines(remaining, launch_value)
            newline = _newline_of(text)
            if index == 0:
                prefix = text
                if prefix and not prefix.endswith(("\n", "\r")):
                    prefix += newline
                body = "".join(line + newline for line in lines)
                return prefix + body, True, launch_value
            return _insert_lines_into_block(text, parent, lines), True, launch_value

        launch_node = find_child(target, "LaunchOptions")
        if launch_node is None:
            launch_value = merge_install_launch_options("")
            lines = ['"LaunchOptions"\t\t' + _quoted(launch_value)]
            return _insert_lines_into_block(text, target, lines), True, launch_value

        current = launch_node.value or ""
        new_value = merge_install_launch_options(current)
        if new_value == current:
            return text, False, current
        return _replace_node_value(text, launch_node, new_value), True, new_value

    if target is None:
        return text, False, None
    launch_node = find_child(target, "LaunchOptions")
    if launch_node is None:
        return text, False, None
    current = launch_node.value or ""
    new_value = strip_version_launch_override(current)
    if new_value == current:
        return text, False, current
    return _replace_node_value(text, launch_node, new_value), True, new_value


# ---------------------------------------------------------------------------
# Steam / game discovery
# ---------------------------------------------------------------------------

def _path_key(path):
    try:
        return os.path.normcase(str(Path(path).resolve()))
    except OSError:
        return os.path.normcase(os.path.abspath(str(path)))


def _unique_existing_dirs(candidates):
    result = []
    seen = set()
    for candidate in candidates:
        path = Path(candidate)
        if not path.is_dir():
            continue
        key = _path_key(path)
        if key in seen:
            continue
        seen.add(key)
        result.append(path)
    return result


def _windows_steam_roots():
    roots = []
    try:
        import winreg
    except ImportError:
        winreg = None
    if winreg is not None:
        lookups = (
            (winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam", "SteamPath"),
            (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\WOW6432Node\Valve\Steam", "InstallPath"),
            (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Valve\Steam", "InstallPath"),
        )
        for hive, subkey, value_name in lookups:
            try:
                with winreg.OpenKey(hive, subkey) as key:
                    value, _ = winreg.QueryValueEx(key, value_name)
                    if value:
                        roots.append(Path(str(value).replace("/", "\\")))
            except OSError:
                pass
    roots.append(Path(r"C:\Program Files (x86)\Steam"))
    roots.append(Path(r"D:\SteamLibrary"))
    return roots


def discover_steam_roots(home=None):
    if os.name == "nt":
        candidates = _windows_steam_roots()
    else:
        base = Path(home).expanduser() if home is not None else Path.home()
        candidates = [
            base / ".local" / "share" / "Steam",
            base / ".steam" / "steam",
            base / ".steam" / "debian-installation",
            base / ".var" / "app" / "com.valvesoftware.Steam" / ".local" / "share" / "Steam",
        ]
    return _unique_existing_dirs(candidates)


def parse_libraryfolders(vdf_path):
    try:
        with open(str(vdf_path), "r", encoding="utf-8", errors="replace", newline="") as handle:
            text = handle.read()
    except OSError:
        return []
    root = parse_vdf(text)
    container = None
    for child in root.children:
        if child.key.lower() == "libraryfolders":
            container = child
            break
    if container is None:
        container = root
    libraries = []
    for entry in container.children:
        path_value = None
        if entry.children:
            path_node = find_child(entry, "path")
            if path_node is not None and path_node.value:
                path_value = path_node.value
        elif entry.key.isdigit() and entry.value:
            path_value = entry.value
        if path_value:
            cleaned = path_value.strip()
            if cleaned:
                libraries.append(cleaned)
    return libraries


def discover_libraries(steam_roots):
    libraries = []
    seen = set()
    queue = [Path(root) for root in steam_roots]
    while queue:
        root = queue.pop(0)
        key = _path_key(root)
        if key in seen or not root.is_dir():
            continue
        seen.add(key)
        libraries.append(root)
        vdf_path = root / "steamapps" / "libraryfolders.vdf"
        for value in parse_libraryfolders(vdf_path):
            library = Path(os.path.expandvars(os.path.expanduser(value)))
            if library.is_dir() and _path_key(library) not in seen:
                queue.append(library)
    return libraries


def game_win64_in_library(library):
    return Path(library) / "steamapps" / "common" / INSTALL_DIR / INSTALL_DIR / "Binaries" / "Win64"


def discover_game_dirs(steam_roots):
    result = []
    seen = set()
    for library in discover_libraries(steam_roots):
        win64 = game_win64_in_library(library)
        if (win64 / SHIPPING_EXE).is_file():
            key = _path_key(win64)
            if key not in seen:
                seen.add(key)
                result.append(win64)
    return result


def resolve_game_dir_override(value):
    base = Path(os.path.expandvars(os.path.expanduser(str(value))))
    candidates = (
        base,
        base / INSTALL_DIR / "Binaries" / "Win64",
        base / "Binaries" / "Win64",
        base / INSTALL_DIR / INSTALL_DIR / "Binaries" / "Win64",
    )
    for candidate in candidates:
        if (candidate / SHIPPING_EXE).is_file():
            return candidate
    return None


def locate_dll(override=None):
    script_dir = Path(__file__).resolve().parent
    if override:
        path = Path(os.path.expandvars(os.path.expanduser(str(override))))
        if path.is_file():
            return path, "命令行指定 (--dll)"
        print_warn("指定的 version.dll 不存在: %s" % path)
        return None, None
    candidates = (
        (script_dir.parent / "build" / MOD_DLL, "项目构建目录 (build/version.dll)"),
        (script_dir.parent / MOD_DLL, "安装包根目录 (version.dll)"),
        (script_dir / MOD_DLL, "安装器同目录 (version.dll)"),
    )
    for candidate, label in candidates:
        if candidate.is_file():
            return candidate, label
    return None, None


# ---------------------------------------------------------------------------
# localconfig.vdf file patching
# ---------------------------------------------------------------------------

def find_userdata_localconfigs(steam_roots):
    result = []
    seen = set()
    for root in steam_roots:
        userdata = Path(root) / "userdata"
        if not userdata.is_dir():
            continue
        for path in sorted(userdata.glob("*/config/localconfig.vdf")):
            if not path.is_file():
                continue
            key = _path_key(path)
            if key not in seen:
                seen.add(key)
                result.append(path)
    return result


def read_text_exact(path):
    with open(str(path), "r", encoding="utf-8", errors="replace", newline="") as handle:
        return handle.read()


def backup_localconfig(path):
    backup = path.with_name(path.name + BACKUP_SUFFIX)
    if not backup.exists():
        shutil.copy2(str(path), str(backup))
    return backup


def patch_localconfig_file(path, install, create_backup=True):
    text = read_text_exact(path)
    new_text, changed, launch_value = patch_launch_options_text(text, install=install)
    backup = None
    if changed:
        if create_backup:
            backup = backup_localconfig(path)
        tmp_path = path.with_name(path.name + ".pgmp.tmp")
        with open(str(tmp_path), "w", encoding="utf-8", newline="") as handle:
            handle.write(new_text)
        shutil.copymode(str(path), str(tmp_path))
        os.replace(str(tmp_path), str(path))
    return changed, launch_value, backup


def patch_all_launch_options(steam_roots, install):
    configs = find_userdata_localconfigs(steam_roots)
    if not configs:
        print_warn("未找到 Steam userdata 下的 localconfig.vdf，跳过启动参数修改。")
        return []
    results = []
    for config in configs:
        try:
            changed, launch_value, backup = patch_localconfig_file(config, install=install)
        except OSError as exc:
            print_error("修改启动参数失败 (%s): %s" % (config, exc))
            results.append((config, False, None, None))
            continue
        if changed:
            action = "写入" if install else "清理"
            print_ok("已%s启动参数: %s" % (action, config))
            if backup is not None:
                print_info("已创建备份: %s" % backup)
            print_info("当前 LaunchOptions: %s" % (launch_value if launch_value else "(空)"))
        else:
            if install:
                print_info("启动参数已是最新，无需修改: %s" % config)
            else:
                print_info("启动参数中未发现 version=n,b，无需修改: %s" % config)
        results.append((config, changed, launch_value, backup))
    return results


def is_steam_running():
    if os.name == "nt":
        try:
            completed = subprocess.run(
                ["tasklist", "/FI", "IMAGENAME eq steam.exe", "/NH"],
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                timeout=5,
            )
            output = completed.stdout.decode("utf-8", errors="replace").lower()
            return "steam.exe" in output
        except (OSError, subprocess.SubprocessError):
            return False
    try:
        completed = subprocess.run(
            ["pgrep", "-x", "steam"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=5,
        )
        return completed.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def confirm_steam_running(interactive, assume_yes):
    if not is_steam_running():
        return True
    print_warn(STEAM_RUNNING_NOTICE)
    if interactive and not assume_yes:
        if not ask_yes_no("Steam 正在运行，退出时会覆盖启动参数。仍要继续吗？", default=False):
            print_info("已取消操作，请完全退出 Steam 后重新运行安装器。")
            return False
    return True


# ---------------------------------------------------------------------------
# Config file generation
# ---------------------------------------------------------------------------

def sanitize_name(name):
    cleaned = str(name).replace("\r", " ").replace("\n", " ").strip()
    return cleaned[:31] if cleaned else "Player"


def sanitize_host(host):
    cleaned = str(host).replace("\r", "").replace("\n", "").strip()
    return cleaned if cleaned else "127.0.0.1"


def build_ini_text(mode, host, port, name, save_mode):
    mode_value = "client" if str(mode).lower() == "client" else "host"
    save_value = "block" if str(save_mode).lower() == "block" else "redirect"
    try:
        port_value = int(port)
    except (TypeError, ValueError):
        port_value = DEFAULT_PORT
    if port_value < 1 or port_value > 65535:
        port_value = DEFAULT_PORT
    name_value = sanitize_name(name)
    host_value = sanitize_host(host)
    return (
        "; 《酒鬼女神的酒诡》联机 Mod 配置文件\n"
        "; 按 F8 打开/关闭联机控制面板，按 F9 强制同步棋盘/状态\n"
        "; 联机存档默认隔离到 SaveGames_MP，不会影响原版单人存档\n"
        "\n"
        "[Meta]\n"
        "ConfigVersion=2\n"
        "\n"
        "[Network]\n"
        "; 联机模式：host = 主机（创建房间），client = 客户端（加入房间）\n"
        "Mode=%s\n"
        "; 主机 IP 地址（客户端填写主机的局域网/公网 IP；主机可保持 127.0.0.1）\n"
        "Host=%s\n"
        "; TCP 端口（主机与客户端必须一致，默认 27420）\n"
        "Port=%d\n"
        "; 玩家显示名称（最长 31 个字符）\n"
        "PlayerName=%s\n"
        "; 断线后自动重连（1 = 开启，0 = 关闭）\n"
        "AutoReconnect=1\n"
        "WaitTimeoutMs=45000\n"
        "\n"
        "[Gameplay]\n"
        "; 以下 7 项同步开关（1 = 同步，0 = 不同步）\n"
        "SyncBoard=1\n"
        "SyncCards=1\n"
        "SyncCoins=1\n"
        "SyncCoinFlip=1\n"
        "SyncFamRules=1\n"
        "SyncAlcohol=1\n"
        "SyncSouls=1\n"
        "; 公平 PvP（1 = 开启）\n"
        "FairPvP=1\n"
        "FallbackToAIOnTimeout=1\n"
        "ShowOverlayOnStart=1\n"
        "\n"
        "[Isolation]\n"
        "; 存档保护（1 = 开启）：联机时不写入原版单人存档\n"
        "SaveGuard=1\n"
        "; 存档模式：redirect = 隔离到联机存档目录（推荐），block = 禁止联机写入存档\n"
        "SaveMode=%s\n"
        "; 联机存档目录（位于游戏 Saved 目录下）\n"
        "MPSaveFolder=SaveGames_MP\n"
    ) % (mode_value, host_value, port_value, name_value, save_value)


def write_ini(path, content):
    tmp_path = path.with_name(path.name + ".pgmp.tmp")
    with open(str(tmp_path), "w", encoding="utf-8", newline="\n") as handle:
        handle.write(content)
    os.replace(str(tmp_path), str(path))


def parse_ini_summary(path):
    summary = {}
    try:
        with open(str(path), "r", encoding="utf-8", errors="replace") as handle:
            for line in handle:
                line = line.split(";", 1)[0].split("#", 1)[0].strip()
                if not line or line.startswith("[") or "=" not in line:
                    continue
                key, value = line.split("=", 1)
                summary[key.strip().lower()] = value.strip()
    except OSError:
        return summary
    return summary


# ---------------------------------------------------------------------------
# Install / Uninstall / Check
# ---------------------------------------------------------------------------

def resolve_roots(args):
    if args.steam_roots:
        return [Path(os.path.expanduser(str(p))) for p in args.steam_roots]
    return discover_steam_roots()


def prompt_install_options(args):
    print("")
    print_info("请配置联机参数（直接回车使用默认值）")
    mode = input_with_default("联机模式 host=主机 / client=客户端", args.mode).strip().lower()
    if mode in ("host", "client"):
        args.mode = mode
    else:
        print_warn("无效模式，保留默认值 %s" % args.mode)
    args.host = input_with_default("主机地址", args.host)
    port_text = input_with_default("TCP 端口", str(args.port))
    try:
        port_value = int(port_text)
        if 1 <= port_value <= 65535:
            args.port = port_value
        else:
            print_warn("端口超出范围，保留默认值 %d" % args.port)
    except ValueError:
        print_warn("端口格式无效，保留默认值 %d" % args.port)
    args.name = input_with_default("玩家名称", args.name)
    save_mode = input_with_default("存档模式 redirect=隔离存档 / block=禁止写入", args.save_mode).strip().lower()
    if save_mode in ("redirect", "block"):
        args.save_mode = save_mode
    else:
        print_warn("无效存档模式，保留默认值 %s" % args.save_mode)


def perform_install(args, interactive=False):
    roots = resolve_roots(args)
    if args.game_dir:
        game_dir = resolve_game_dir_override(args.game_dir)
        if game_dir is None:
            print_error(
                "指定的游戏目录无效: %s（未找到 %s）" % (args.game_dir, SHIPPING_EXE)
            )
            return 1
    else:
        game_dirs = discover_game_dirs(roots)
        if not game_dirs:
            print_error(
                "未找到《%s》游戏目录。请确认游戏已通过 Steam 安装，或使用 --game-dir 指定 "
                "Binaries/Win64 路径。" % APP_NAME_CN
            )
            return 1
        game_dir = game_dirs[0]

    exe_path = game_dir / SHIPPING_EXE
    if not exe_path.is_file():
        print_error("未找到游戏主程序: %s" % exe_path)
        return 1

    dll_path, dll_source = locate_dll(args.dll)
    if dll_path is None:
        print_error(
            "未找到 version.dll。请先运行 build.sh 构建，或使用 --dll 指定 DLL 路径。"
        )
        return 1

    do_launch_options = (not args.no_launch_options) and os.name != "nt"
    if do_launch_options:
        if not confirm_steam_running(interactive, args.yes):
            return 0

    print_info("游戏目录: %s" % game_dir)
    print_info("DLL 来源: %s (%s)" % (dll_path, dll_source))
    print_info("Steam 根目录: %s" % (", ".join(str(r) for r in roots) if roots else "(未检测到)"))

    if interactive:
        prompt_install_options(args)

    dest_dll = game_dir / MOD_DLL
    try:
        if not (dest_dll.exists() and read_bytes(dest_dll) == read_bytes(dll_path)):
            shutil.copy2(str(dll_path), str(dest_dll))
            print_ok("已安装 %s -> %s" % (MOD_DLL, dest_dll))
        else:
            print_info("%s 已是最新，无需复制: %s" % (MOD_DLL, dest_dll))
    except OSError as exc:
        print_error("复制 version.dll 失败: %s" % exc)
        return 1

    ini_path = game_dir / MOD_INI
    write_config = True
    if ini_path.exists() and not args.overwrite_config:
        if interactive:
            write_config = ask_yes_no("检测到已有 %s，是否覆盖？" % MOD_INI, default=False)
        else:
            write_config = False
            print_info(
                "检测到已有 %s，保留原配置（如需覆盖请添加 --overwrite-config）。" % MOD_INI
            )
    if write_config:
        try:
            write_ini(ini_path, build_ini_text(args.mode, args.host, args.port, args.name, args.save_mode))
            print_ok("已写入配置文件: %s" % ini_path)
        except OSError as exc:
            print_error("写入 %s 失败: %s" % (MOD_INI, exc))
            return 1
    else:
        print_info("已保留原配置文件: %s" % ini_path)

    if do_launch_options:
        patch_all_launch_options(roots, install=True)
    elif os.name == "nt":
        print_info("Windows 原生运行无需修改 Steam 启动参数。")

    print("")
    print_ok("《%s》联机 Mod 安装完成！" % APP_NAME_CN)
    print_info("启动游戏后按 F8 打开联机面板，按 F9 强制同步。")
    print_info("⚠️  当前为 Pre-Alpha 版本，联机功能可能不稳定，请自行备份存档。")
    return 0


def read_bytes(path):
    with open(str(path), "rb") as handle:
        return handle.read()


def perform_uninstall(args, interactive=False):
    roots = resolve_roots(args)
    game_dir = None
    if args.game_dir:
        game_dir = resolve_game_dir_override(args.game_dir)
        if game_dir is None:
            print_warn("指定的游戏目录无效: %s" % args.game_dir)
    else:
        game_dirs = discover_game_dirs(roots)
        if game_dirs:
            game_dir = game_dirs[0]

    do_launch_options = (not args.no_launch_options) and os.name != "nt"
    if do_launch_options:
        if not confirm_steam_running(interactive, args.yes):
            return 0

    if game_dir is not None:
        print_info("游戏目录: %s" % game_dir)
        dll_path = game_dir / MOD_DLL
        if dll_path.exists():
            try:
                dll_path.unlink()
                print_ok("已移除 %s" % dll_path)
            except OSError as exc:
                print_error("移除 %s 失败: %s" % (dll_path, exc))
                return 1
        else:
            print_info("未找到 %s，可能尚未安装。" % dll_path)
        if args.remove_config:
            ini_path = game_dir / MOD_INI
            if ini_path.exists():
                try:
                    ini_path.unlink()
                    print_ok("已移除 %s" % ini_path)
                except OSError as exc:
                    print_error("移除 %s 失败: %s" % (ini_path, exc))
                    return 1
            else:
                print_info("未找到 %s，无需删除。" % ini_path)
        else:
            print_info("已保留配置文件 %s（如需删除请添加 --remove-config）。" % MOD_INI)
        print_info("已保留原版与联机存档目录，未删除任何存档。")
    else:
        print_warn("未找到游戏目录，跳过 version.dll 清理。可使用 --game-dir 手动指定。")

    if do_launch_options:
        patch_all_launch_options(roots, install=False)

    print("")
    print_ok("联机 Mod 卸载完成。")
    return 0


def perform_check(args):
    roots = resolve_roots(args)
    print(PRE_ALPHA_BANNER)
    print("")

    print("[1/5] Steam 根目录")
    if roots:
        for root in roots:
            print("  - %s" % root)
    else:
        print("  (未找到 Steam 根目录)")

    libraries = discover_libraries(roots)
    print("[2/5] Steam 库目录与游戏")
    if libraries:
        for library in libraries:
            manifest = Path(library) / "steamapps" / ("appmanifest_%s.acf" % APP_ID)
            marker = "含 AppID %s 清单" % APP_ID if manifest.is_file() else "无 AppID %s 清单" % APP_ID
            print("  - %s (%s)" % (library, marker))
    else:
        print("  (未发现 Steam 库)")

    game_dir = None
    if args.game_dir:
        game_dir = resolve_game_dir_override(args.game_dir)
        print_info("命令行指定游戏目录: %s" % args.game_dir)
    else:
        game_dirs = discover_game_dirs(roots)
        if game_dirs:
            game_dir = game_dirs[0]

    if game_dir is not None:
        print_ok("游戏目录: %s" % game_dir)
        exe_path = game_dir / SHIPPING_EXE
        print_ok("主程序存在: %s" % exe_path)
        dll_path = game_dir / MOD_DLL
        print("  version.dll: %s" % (dll_path if dll_path.exists() else "未安装"))
        ini_path = game_dir / MOD_INI
        if ini_path.exists():
            summary = parse_ini_summary(ini_path)
            print(
                "  pukey_mp.ini: 已存在 (Mode=%s, Host=%s, Port=%s, SaveMode=%s, AutoReconnect=%s)"
                % (
                    summary.get("mode", "?"),
                    summary.get("host", "?"),
                    summary.get("port", "?"),
                    summary.get("savemode", "?"),
                    summary.get("autoreconnect", "?"),
                )
            )
        else:
            print("  pukey_mp.ini: 未创建")
    else:
        print_error("未找到《%s》游戏安装目录。" % APP_NAME_CN)

    print("[3/5] 可用 version.dll")
    dll_path, dll_source = locate_dll(args.dll)
    if dll_path is not None:
        print_ok("%s (%s)" % (dll_path, dll_source))
    else:
        print_warn("未找到可用的 version.dll（可先构建或使用 --dll 指定）")

    print("[4/5] Steam 启动参数")
    configs = find_userdata_localconfigs(roots)
    if configs:
        for config in configs:
            mechanism = ""
            try:
                value = get_launch_options_value(read_text_exact(config))
            except OSError as exc:
                print_warn("读取失败 %s: %s" % (config, exc))
                continue
            if value is None:
                print("  - %s: 未设置 4150720 LaunchOptions" % config)
            elif "WINEDLLOVERRIDES" in value and WINEDLL_VALUE in value:
                mechanism = "已启用联机启动参数"
                print_ok("  - %s: %s -> %s" % (config, mechanism, value))
            else:
                print("  - %s: LaunchOptions = %s" % (config, value))
    else:
        print_warn("未找到 localconfig.vdf")

    print("[5/5] Steam 进程状态")
    if is_steam_running():
        print_warn(STEAM_RUNNING_NOTICE)
    else:
        print("  Steam 未运行")

    print("")
    if game_dir is not None:
        print_ok("环境检测完成：已找到游戏，可以安装联机 Mod。")
        return 0
    print_error("环境检测结果：未找到游戏，无法自动安装。")
    return 1


# ---------------------------------------------------------------------------
# Interactive menu
# ---------------------------------------------------------------------------

def interactive_menu(args):
    print(PRE_ALPHA_BANNER)
    print(" [1] 一键安装联机 Mod")
    print(" [2] 卸载联机 Mod")
    print(" [3] 环境检测")
    print(" [0] 退出")
    print("============================================================")
    while True:
        try:
            choice = input("请选择操作 [0-3]: ").strip()
        except (EOFError, KeyboardInterrupt):
            print("")
            print_info("已退出安装器。")
            return 0
        if choice == "1":
            print("")
            perform_install(args, interactive=True)
        elif choice == "2":
            print("")
            if ask_yes_no(
                "确认卸载联机 Mod？将移除 version.dll 并清理启动参数（不会删除存档）",
                default=False,
            ):
                perform_uninstall(args, interactive=True)
            else:
                print_info("已取消卸载。")
        elif choice == "3":
            print("")
            perform_check(args)
        elif choice in ("0", "q", "Q"):
            print_info("再见！祝游戏愉快。")
            return 0
        else:
            print_warn("输入无效，请输入 0-3。")
        print("")


def build_parser():
    parser = argparse.ArgumentParser(
        prog="install.py",
        description="《酒鬼女神的酒诡》TCP 联机 Mod 安装/卸载器 (Linux & Windows)",
    )
    parser.add_argument("--install", action="store_true", help="安装联机 Mod")
    parser.add_argument("--uninstall", action="store_true", help="卸载联机 Mod")
    parser.add_argument("--check", action="store_true", help="仅检测环境，不修改任何文件")
    parser.add_argument("--yes", action="store_true", help="非交互模式，自动确认")
    parser.add_argument("--mode", choices=("host", "client"), default="host", help="联机模式 (默认 host)")
    parser.add_argument("--host", default="127.0.0.1", help="主机地址 (默认 127.0.0.1)")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT, help="TCP 端口 (默认 27420)")
    parser.add_argument("--name", default="Player", help="玩家名称 (默认 Player)")
    parser.add_argument(
        "--save-mode",
        choices=("redirect", "block"),
        default="redirect",
        help="存档隔离模式 (默认 redirect)",
    )
    parser.add_argument("--game-dir", default=None, help="手动指定 Binaries/Win64 或游戏根目录")
    parser.add_argument(
        "--steam-root",
        dest="steam_roots",
        action="append",
        default=None,
        help="手动指定 Steam 根目录（可重复）",
    )
    parser.add_argument("--dll", default=None, help="手动指定 version.dll 路径")
    parser.add_argument("--no-launch-options", action="store_true", help="不修改 Steam 启动参数")
    parser.add_argument("--overwrite-config", action="store_true", help="覆盖已有的 pukey_mp.ini")
    parser.add_argument("--remove-config", action="store_true", help="卸载时同时删除 pukey_mp.ini")
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    chosen = sum(bool(flag) for flag in (args.install, args.uninstall, args.check))
    if chosen > 1:
        print_error("--install、--uninstall、--check 只能同时使用一个。")
        return 2
    if not (1 <= args.port <= 65535):
        print_error("端口必须在 1-65535 之间: %s" % args.port)
        return 2
    try:
        if args.check:
            return perform_check(args)
        if args.uninstall:
            return perform_uninstall(args, interactive=False)
        if args.install:
            return perform_install(args, interactive=False)
        return interactive_menu(args)
    except KeyboardInterrupt:
        print("")
        print_info("已取消。")
        return 130
    except OSError as exc:
        print_error("操作失败: %s" % exc)
        return 1


if __name__ == "__main__":
    sys.exit(main())
