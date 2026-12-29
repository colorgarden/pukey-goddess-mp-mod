#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Automated tests for installer/install.py (all against temp directories only)."""

import os
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
INSTALLER_DIR = REPO_ROOT / "installer"
INSTALL_PY = INSTALLER_DIR / "install.py"
INSTALL_LINUX_SH = INSTALLER_DIR / "install_linux.sh"

if str(INSTALLER_DIR) not in sys.path:
    sys.path.insert(0, str(INSTALLER_DIR))

import install as installer  # noqa: E402

APP_ID = "4150720"
INSTALL_DIR = "PUKEY_GODDESS_SHOT_TRICK"
EXE_NAME = "PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe"
DEFAULT_LAUNCH = 'WINEDLLOVERRIDES="version=n,b" %command%'


def write_file(path, text, encoding="utf-8"):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding=encoding)
    return path


def make_localconfig(launch_value=None, include_launch=True, include_app=True, include_apps=True,
                     key_names=("Software", "Valve", "Steam", "apps"), other_app_launch=True):
    software, valve, steam, apps_key = key_names

    def ind(level):
        return "\t" * level

    lines = [
        '"UserLocalConfigStore"',
        "{",
        '%s"%s"' % (ind(1), software),
        "%s{" % ind(1),
        '%s"%s"' % (ind(2), valve),
        "%s{" % ind(2),
        '%s"%s"' % (ind(3), steam),
        "%s{" % ind(3),
    ]
    if include_apps:
        lines.append('%s"%s"' % (ind(4), apps_key))
        lines.append("%s{" % ind(4))
        if include_app:
            lines.append('%s"%s"' % (ind(5), APP_ID))
            lines.append("%s{" % ind(5))
            lines.append('%s"LastPlayed"\t\t"123"' % ind(6))
            if include_launch:
                value = DEFAULT_LAUNCH if launch_value is None else launch_value
                escaped = value.replace("\\", "\\\\").replace('"', '\\"')
                lines.append('%s"LaunchOptions"\t\t"%s"' % (ind(6), escaped))
            lines.append("%s}" % ind(5))
        if other_app_launch:
            lines.append('%s"999999"' % ind(5))
            lines.append("%s{" % ind(5))
            lines.append(
                '%s"LaunchOptions"\t\t"WINEDLLOVERRIDES=\\"version=n,b\\" %%command%%"' % ind(6)
            )
            lines.append("%s}" % ind(5))
        lines.append("%s}" % ind(4))
    lines.extend(["%s}" % ind(3), "%s}" % ind(2), "%s}" % ind(1), "}", ""])
    return "\n".join(lines)


def make_fake_steam(base, localconfig_text=None, game_library="root", with_game=True):
    base = Path(base)
    steam_root = base / "Steam"
    steamapps = steam_root / "steamapps"
    steamapps.mkdir(parents=True, exist_ok=True)
    if game_library == "root":
        library_dir = steam_root
    else:
        library_dir = base / "SteamLibrary2"
    win64 = library_dir / "steamapps" / "common" / INSTALL_DIR / INSTALL_DIR / "Binaries" / "Win64"
    win64.mkdir(parents=True, exist_ok=True)
    if with_game:
        write_file(win64 / EXE_NAME, "fake shipping exe")
    write_file(
        steamapps / ("appmanifest_%s.acf" % APP_ID),
        '"AppState"\n{\n\t"appid"\t\t"%s"\n\t"installdir"\t\t"%s"\n}\n' % (APP_ID, INSTALL_DIR),
    )
    libraries = [steam_root] if game_library == "root" else [steam_root, library_dir]
    entries = []
    for index, lib in enumerate(libraries):
        entries.append(
            '\t"%d"\n\t{\n\t\t"path"\t\t"%s"\n\t\t"label"\t\t""\n'
            '\t\t"apps"\n\t\t{\n\t\t\t"%s"\t\t"100"\n\t\t}\n\t}' % (index, lib, APP_ID)
        )
    write_file(
        steamapps / "libraryfolders.vdf",
        '"libraryfolders"\n{\n' + "\n".join(entries) + "\n}\n",
    )
    if localconfig_text is not None:
        write_file(steam_root / "userdata" / "123456" / "config" / "localconfig.vdf", localconfig_text)
    return steam_root, win64


class LibraryFoldersParsingTest(unittest.TestCase):
    def test_modern_format_multi_drive_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            vdf = Path(tmp) / "libraryfolders.vdf"
            vdf.write_text(
                '"libraryfolders"\n'
                "{\n"
                '\t"0"\n\t{\n\t\t"path"\t\t"/mnt/steam"\n\t\t"label"\t\t""\n'
                '\t\t"apps"\n\t\t{\n\t\t\t"620"\t\t"12345"\n\t\t}\n\t}\n'
                '\t"1"\n\t{\n\t\t"path"\t\t"D:\\\\SteamLibrary"\n\t}\n'
                '\t"2"\n\t{\n\t\t"path"\t\t"E:\\\\Games\\\\Steam"\n\t}\n'
                "}\n",
                encoding="utf-8",
            )
            libraries = installer.parse_libraryfolders(vdf)
            self.assertEqual(
                libraries,
                ["/mnt/steam", "D:\\SteamLibrary", "E:\\Games\\Steam"],
            )
            self.assertNotIn("12345", libraries)
            self.assertNotIn("620", libraries)

    def test_legacy_numeric_key_format(self):
        with tempfile.TemporaryDirectory() as tmp:
            vdf = Path(tmp) / "libraryfolders.vdf"
            vdf.write_text(
                '"LibraryFolders"\n'
                "{\n"
                '\t"TimeNextStatsReport"\t\t"1700000000"\n'
                '\t"ContentStatsID"\t\t"-123456"\n'
                '\t"1"\t\t"/home/test/SteamLibrary"\n'
                '\t"2"\t\t"D:\\\\SteamLibrary"\n'
                "}\n",
                encoding="utf-8",
            )
            libraries = installer.parse_libraryfolders(vdf)
            self.assertEqual(
                libraries,
                ["/home/test/SteamLibrary", "D:\\SteamLibrary"],
            )

    def test_missing_file_returns_empty_list(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(
                installer.parse_libraryfolders(Path(tmp) / "does_not_exist.vdf"),
                [],
            )

    def test_case_insensitive_root_key(self):
        with tempfile.TemporaryDirectory() as tmp:
            vdf = Path(tmp) / "libraryfolders.vdf"
            vdf.write_text(
                '"LibraryFolders"\n{\n\t"0"\n\t{\n\t\t"Path"\t\t"/opt/Steam"\n\t}\n}\n',
                encoding="utf-8",
            )
            self.assertEqual(installer.parse_libraryfolders(vdf), ["/opt/Steam"])

    @unittest.skipIf(os.name == "nt", "Linux home layout test")
    def test_discover_steam_roots_uses_given_home(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = Path(tmp)
            paths = [
                home / ".local" / "share" / "Steam",
                home / ".steam" / "debian-installation",
                home / ".var" / "app" / "com.valvesoftware.Steam" / ".local" / "share" / "Steam",
            ]
            for path in paths:
                path.mkdir(parents=True, exist_ok=True)
            roots = installer.discover_steam_roots(home=home)
            resolved = {str(p.resolve()) for p in roots}
            for path in paths:
                self.assertIn(str(path.resolve()), resolved)
            self.assertEqual(len(roots), len(paths))


class GameDiscoveryTest(unittest.TestCase):
    def test_discover_game_in_other_library(self):
        with tempfile.TemporaryDirectory() as tmp:
            steam_root, win64 = make_fake_steam(tmp, game_library="other")
            found = installer.discover_game_dirs([steam_root])
            self.assertEqual(found, [win64])
            self.assertTrue((found[0] / EXE_NAME).is_file())

    def test_discover_game_in_root_library(self):
        with tempfile.TemporaryDirectory() as tmp:
            steam_root, win64 = make_fake_steam(tmp, game_library="root")
            found = installer.discover_game_dirs([steam_root])
            self.assertEqual(found, [win64])

    def test_discover_game_missing_returns_empty(self):
        with tempfile.TemporaryDirectory() as tmp:
            steam_root, _ = make_fake_steam(tmp, with_game=False)
            self.assertEqual(installer.discover_game_dirs([steam_root]), [])

    def test_resolve_game_dir_override_variants(self):
        with tempfile.TemporaryDirectory() as tmp:
            _, win64 = make_fake_steam(tmp)
            project_dir = win64.parents[1]
            outer_install_dir = win64.parents[2]
            for variant in (win64, project_dir, outer_install_dir):
                self.assertEqual(installer.resolve_game_dir_override(variant), win64)
            self.assertIsNone(installer.resolve_game_dir_override(Path(tmp) / "nope"))


class LaunchOptionsPatchingTest(unittest.TestCase):
    def _target_launch_options(self, text):
        root = installer.parse_vdf(text)
        target = installer.find_path(root, installer.LOCALCONFIG_PATH_KEYS)
        self.assertIsNotNone(target)
        launch = installer.find_child(target, "LaunchOptions")
        self.assertIsNotNone(launch)
        return launch.value

    def test_insert_missing_launch_options_in_existing_app(self):
        original = make_localconfig(include_launch=False)
        patched, changed, value = installer.patch_launch_options_text(original, install=True)
        self.assertTrue(changed)
        self.assertEqual(value, DEFAULT_LAUNCH)
        self.assertEqual(self._target_launch_options(patched), DEFAULT_LAUNCH)
        self.assertIn('"LastPlayed"', patched)
        root = installer.parse_vdf(patched)
        other = installer.find_path(
            root, ["UserLocalConfigStore", "Software", "Valve", "Steam", "apps", "999999"]
        )
        self.assertEqual(
            installer.find_child(other, "LaunchOptions").value, DEFAULT_LAUNCH
        )
        self.assertEqual(patched.count("WINEDLLOVERRIDES"), 2)

    def test_merge_with_existing_gamemoderun(self):
        original = make_localconfig(launch_value="gamemoderun %command%")
        patched, changed, value = installer.patch_launch_options_text(original, install=True)
        self.assertTrue(changed)
        expected = 'WINEDLLOVERRIDES="version=n,b" gamemoderun %command%'
        self.assertEqual(value, expected)
        self.assertEqual(self._target_launch_options(patched), expected)

    def test_second_run_is_idempotent(self):
        original = make_localconfig(include_launch=False)
        first, changed, _ = installer.patch_launch_options_text(original, install=True)
        self.assertTrue(changed)
        second, changed_again, value = installer.patch_launch_options_text(first, install=True)
        self.assertFalse(changed_again)
        self.assertEqual(second, first)
        self.assertEqual(value, DEFAULT_LAUNCH)
        self.assertEqual(second.count("WINEDLLOVERRIDES"), 2)
        self.assertEqual(self._target_launch_options(second), DEFAULT_LAUNCH)

    def test_create_missing_app_block(self):
        original = make_localconfig(include_app=False)
        patched, changed, _ = installer.patch_launch_options_text(original, install=True)
        self.assertTrue(changed)
        self.assertEqual(self._target_launch_options(patched), DEFAULT_LAUNCH)
        root = installer.parse_vdf(patched)
        other = installer.find_path(
            root, ["UserLocalConfigStore", "Software", "Valve", "Steam", "apps", "999999"]
        )
        self.assertEqual(
            installer.find_child(other, "LaunchOptions").value, DEFAULT_LAUNCH
        )

    def test_create_missing_apps_block(self):
        original = make_localconfig(include_apps=False)
        patched, changed, _ = installer.patch_launch_options_text(original, install=True)
        self.assertTrue(changed)
        self.assertEqual(self._target_launch_options(patched), DEFAULT_LAUNCH)

    def test_case_insensitive_hierarchy(self):
        original = make_localconfig(
            include_launch=False,
            key_names=("software", "valve", "Steam", "Apps"),
        )
        patched, changed, _ = installer.patch_launch_options_text(original, install=True)
        self.assertTrue(changed)
        self.assertEqual(self._target_launch_options(patched), DEFAULT_LAUNCH)

    def test_uninstall_keeps_gamemoderun(self):
        original = make_localconfig(
            launch_value='WINEDLLOVERRIDES="version=n,b" gamemoderun %command%'
        )
        patched, changed, value = installer.patch_launch_options_text(original, install=False)
        self.assertTrue(changed)
        self.assertEqual(value, "gamemoderun %command%")
        self.assertEqual(patched.count("WINEDLLOVERRIDES"), 1)
        self.assertEqual(self._target_launch_options(patched), "gamemoderun %command%")

    def test_uninstall_only_override_leaves_command(self):
        original = make_localconfig(
            launch_value='WINEDLLOVERRIDES="version=n,b" %command%'
        )
        patched, changed, value = installer.patch_launch_options_text(original, install=False)
        self.assertTrue(changed)
        self.assertEqual(value, "%command%")
        self.assertEqual(self._target_launch_options(patched), "%command%")
        self.assertEqual(patched.count("WINEDLLOVERRIDES"), 1)

    def test_uninstall_removes_only_version_spec(self):
        original = make_localconfig(
            launch_value='WINEDLLOVERRIDES="foo=n,b;version=n,b" %command%'
        )
        patched, changed, value = installer.patch_launch_options_text(original, install=False)
        self.assertTrue(changed)
        self.assertEqual(value, 'WINEDLLOVERRIDES="foo=n,b" %command%')
        self.assertEqual(self._target_launch_options(patched), value)

    def test_uninstall_noop_when_not_present(self):
        original = make_localconfig(launch_value="gamemoderun %command%")
        patched, changed, _ = installer.patch_launch_options_text(original, install=False)
        self.assertFalse(changed)
        self.assertEqual(patched, original)

    def test_backup_created_once_and_never_overwritten(self):
        with tempfile.TemporaryDirectory() as tmp:
            original = make_localconfig(launch_value="gamemoderun %command%")
            path = write_file(Path(tmp) / "localconfig.vdf", original)
            changed, _, backup = installer.patch_localconfig_file(path, install=True)
            self.assertTrue(changed)
            self.assertEqual(backup, path.with_name("localconfig.vdf.pgmp.bak"))
            self.assertTrue(backup.is_file())
            self.assertEqual(backup.read_text(encoding="utf-8"), original)

            first_result = path.read_text(encoding="utf-8")
            self.assertIn('WINEDLLOVERRIDES=\\"version=n,b\\" gamemoderun %command%', first_result)

            changed_again, _, backup_again = installer.patch_localconfig_file(path, install=True)
            self.assertFalse(changed_again)
            self.assertIsNone(backup_again)
            self.assertEqual(path.read_text(encoding="utf-8"), first_result)
            self.assertEqual(backup.read_text(encoding="utf-8"), original)


class InstallerCliTest(unittest.TestCase):
    def setUp(self):
        self.tempdir = tempfile.TemporaryDirectory()
        self.addCleanup(self.tempdir.cleanup)
        self.base = Path(self.tempdir.name)
        self.home = self.base / "fake_home"
        self.home.mkdir(parents=True, exist_ok=True)
        self.original_localconfig = make_localconfig(launch_value="gamemoderun %command%")
        self.steam_root, self.win64 = make_fake_steam(
            self.base, localconfig_text=self.original_localconfig, game_library="other"
        )
        self.install_project = self.win64.parents[1]
        self.saved = self.install_project / "Saved"
        self.sp_marker = write_file(self.saved / "SaveGames" / "slot0.sav", "SINGLE_PLAYER_SAVE")
        self.mp_marker = write_file(self.saved / "SaveGames_MP" / "slot0.sav", "MULTIPLAYER_SAVE")
        self.fake_dll = write_file(self.base / "fake_version.dll", "FAKE_DLL_BYTES")
        self.localconfig = self.steam_root / "userdata" / "123456" / "config" / "localconfig.vdf"
        self.env = os.environ.copy()
        self.env["HOME"] = str(self.home)

    def run_cli(self, *args, input_text=None):
        return subprocess.run(
            [sys.executable, str(INSTALL_PY)] + list(args),
            input=input_text,
            capture_output=True,
            text=True,
            env=self.env,
            timeout=30,
        )

    def install_args(self, *extra):
        return (
            "--install",
            "--yes",
            "--steam-root",
            str(self.steam_root),
            "--dll",
            str(self.fake_dll),
        ) + extra

    def test_full_install_then_uninstall_lifecycle(self):
        result = self.run_cli(*self.install_args())
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        installed_dll = self.win64 / "version.dll"
        self.assertTrue(installed_dll.is_file())
        self.assertEqual(installed_dll.read_text(encoding="utf-8"), "FAKE_DLL_BYTES")

        ini_path = self.win64 / "pukey_mp.ini"
        self.assertTrue(ini_path.is_file())
        summary = installer.parse_ini_summary(ini_path)
        self.assertEqual(summary.get("configversion"), "2")
        self.assertEqual(summary.get("mode"), "host")
        self.assertEqual(summary.get("host"), "127.0.0.1")
        self.assertEqual(summary.get("port"), "27420")
        self.assertEqual(summary.get("playername"), "Player")
        self.assertEqual(summary.get("autoreconnect"), "1")
        self.assertEqual(summary.get("fairpvp"), "1")
        self.assertEqual(summary.get("saveguard"), "1")
        self.assertEqual(summary.get("savemode"), "redirect")
        self.assertEqual(summary.get("mpsavefolder"), "SaveGames_MP")
        for key in (
            "syncboard",
            "synccards",
            "synccoins",
            "synccoinflip",
            "syncfamrules",
            "syncalcohol",
            "syncsouls",
        ):
            self.assertEqual(summary.get(key), "1", key)

        patched_config = self.localconfig.read_text(encoding="utf-8")
        self.assertEqual(
            installer.get_launch_options_value(patched_config),
            'WINEDLLOVERRIDES="version=n,b" gamemoderun %command%',
        )
        backup = self.localconfig.with_name("localconfig.vdf.pgmp.bak")
        self.assertTrue(backup.is_file())
        self.assertEqual(backup.read_text(encoding="utf-8"), self.original_localconfig)

        uninstall = self.run_cli(
            "--uninstall",
            "--yes",
            "--steam-root",
            str(self.steam_root),
        )
        self.assertEqual(uninstall.returncode, 0, uninstall.stdout + uninstall.stderr)
        self.assertFalse(installed_dll.exists())
        self.assertTrue(ini_path.is_file())
        self.assertEqual(
            installer.get_launch_options_value(self.localconfig.read_text(encoding="utf-8")),
            "gamemoderun %command%",
        )
        self.assertEqual(backup.read_text(encoding="utf-8"), self.original_localconfig)
        self.assertEqual(self.sp_marker.read_text(encoding="utf-8"), "SINGLE_PLAYER_SAVE")
        self.assertEqual(self.mp_marker.read_text(encoding="utf-8"), "MULTIPLAYER_SAVE")
        self.assertTrue(self.sp_marker.is_file())
        self.assertTrue(self.mp_marker.is_file())

    def test_install_preserves_existing_ini_unless_overwrite_flag(self):
        existing = write_file(self.win64 / "pukey_mp.ini", "Mode=client\nPlayerName=Custom\n")
        result = self.run_cli(*self.install_args())
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(existing.read_text(encoding="utf-8"), "Mode=client\nPlayerName=Custom\n")

        overwrite = self.run_cli(*self.install_args("--overwrite-config"))
        self.assertEqual(overwrite.returncode, 0, overwrite.stdout + overwrite.stderr)
        summary = installer.parse_ini_summary(existing)
        self.assertEqual(summary.get("savemode"), "redirect")
        self.assertEqual(summary.get("mode"), "host")

    def test_install_custom_flags_and_no_launch_options(self):
        result = self.run_cli(
            "--install",
            "--yes",
            "--steam-root",
            str(self.steam_root),
            "--dll",
            str(self.fake_dll),
            "--mode",
            "client",
            "--host",
            "10.0.0.5",
            "--port",
            "28000",
            "--name",
            "Alice",
            "--save-mode",
            "block",
            "--no-launch-options",
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        summary = installer.parse_ini_summary(self.win64 / "pukey_mp.ini")
        self.assertEqual(summary.get("mode"), "client")
        self.assertEqual(summary.get("host"), "10.0.0.5")
        self.assertEqual(summary.get("port"), "28000")
        self.assertEqual(summary.get("playername"), "Alice")
        self.assertEqual(summary.get("savemode"), "block")
        self.assertEqual(summary.get("autoreconnect"), "1")
        self.assertEqual(self.localconfig.read_text(encoding="utf-8"), self.original_localconfig)
        self.assertFalse(self.localconfig.with_name("localconfig.vdf.pgmp.bak").exists())

    def test_uninstall_remove_config_keeps_saves(self):
        self.assertEqual(self.run_cli(*self.install_args()).returncode, 0)
        ini_path = self.win64 / "pukey_mp.ini"
        self.assertTrue(ini_path.is_file())
        result = self.run_cli(
            "--uninstall",
            "--yes",
            "--steam-root",
            str(self.steam_root),
            "--remove-config",
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertFalse((self.win64 / "version.dll").exists())
        self.assertFalse(ini_path.exists())
        self.assertEqual(self.sp_marker.read_text(encoding="utf-8"), "SINGLE_PLAYER_SAVE")
        self.assertEqual(self.mp_marker.read_text(encoding="utf-8"), "MULTIPLAYER_SAVE")

    def test_check_is_read_only_and_reports_detection(self):
        result = self.run_cli("--check", "--steam-root", str(self.steam_root))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("游戏目录", result.stdout)
        self.assertIn("主程序存在", result.stdout)
        self.assertIn("LaunchOptions = gamemoderun %command%", result.stdout)
        self.assertEqual(self.localconfig.read_text(encoding="utf-8"), self.original_localconfig)
        self.assertFalse(self.localconfig.with_name("localconfig.vdf.pgmp.bak").exists())
        self.assertFalse((self.win64 / "version.dll").exists())
        self.assertFalse((self.win64 / "pukey_mp.ini").exists())

    def test_check_reports_enabled_launch_options_after_install(self):
        self.assertEqual(self.run_cli(*self.install_args()).returncode, 0)
        result = self.run_cli("--check", "--steam-root", str(self.steam_root))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("已启用联机启动参数", result.stdout)

    def test_install_missing_game_returns_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            empty_root, _ = make_fake_steam(tmp, with_game=False)
            result = self.run_cli(
                "--install",
                "--yes",
                "--steam-root",
                str(empty_root),
                "--dll",
                str(self.fake_dll),
            )
            self.assertEqual(result.returncode, 1)
            self.assertIn("未找到", result.stderr)

    def test_uninstall_without_install_preserves_everything(self):
        result = self.run_cli(
            "--uninstall",
            "--yes",
            "--steam-root",
            str(self.steam_root),
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.sp_marker.read_text(encoding="utf-8"), "SINGLE_PLAYER_SAVE")
        self.assertEqual(self.mp_marker.read_text(encoding="utf-8"), "MULTIPLAYER_SAVE")
        self.assertEqual(self.localconfig.read_text(encoding="utf-8"), self.original_localconfig)

    def test_interactive_menu_exits_cleanly(self):
        result = self.run_cli("--steam-root", str(self.steam_root), input_text="0\n")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("Pre-Alpha", result.stdout)
        self.assertIn("[1]", result.stdout)
        self.assertIn("退出", result.stdout)

    def test_linux_launcher_is_executable_and_delegates(self):
        if os.name == "nt":
            self.skipTest("Linux launcher test")
        mode = INSTALL_LINUX_SH.stat().st_mode
        self.assertTrue(mode & stat.S_IXUSR)
        result = subprocess.run(
            [str(INSTALL_LINUX_SH), "--check", "--steam-root", str(self.steam_root)],
            capture_output=True,
            text=True,
            env=self.env,
            timeout=30,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("主程序存在", result.stdout)


class ReleaseZipDllLayoutTest(unittest.TestCase):
    def test_locate_dll_finds_version_dll_next_to_installer_dir(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            installer_dir = root / "installer"
            installer_dir.mkdir(parents=True)
            dll = write_file(root / "version.dll", "FAKE_DLL_BYTES")
            old_file = installer.__file__
            try:
                installer.__file__ = str(installer_dir / "install.py")
                found, label = installer.locate_dll()
            finally:
                installer.__file__ = old_file
            self.assertIsNotNone(found)
            self.assertEqual(Path(found).resolve(), dll.resolve())
            self.assertIn("根目录", label)

    def test_interactive_options_do_not_prompt_for_role_or_network(self):
        args = installer.build_parser().parse_args([])
        original = (args.mode, args.host, args.port, args.name, args.save_mode)
        with mock.patch("builtins.input", side_effect=AssertionError("should not prompt")):
            installer.prompt_install_options(args)
        self.assertEqual((args.mode, args.host, args.port, args.name, args.save_mode), original)


if __name__ == "__main__":
    unittest.main()
