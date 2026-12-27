# vim: set ft=python ff=unix fenc=utf-8 ts=4 sw=4 sts=4 et :
"""通しテスト用に redntfy.exe を起動して操作する部品"""

import ctypes
import json
import os
import subprocess
import time
import winreg
from collections.abc import Callable
from ctypes import wintypes
from dataclasses import dataclass
from pathlib import Path
from xml.etree import ElementTree

from fake_redmine import API_KEY

EXE = Path(__file__).resolve().parents[2] / os.environ.get("REDNTFY_E2E_DIR", "out/e2e") / "redntfy.exe"

# src/main.cpp の instanceName が --test-dir の起動で付ける名前
WINDOW_CLASS = "redntfy_tray_test"
REGISTRY_KEY = r"SOFTWARE\redntfy_test"

# src/main.cpp のトレイメニューの項目 ID
WM_COMMAND = 0x0111
IDM_EXIT = 40002
IDM_ASSIGNED_TO_ME = 40011
IDM_UPDATE_NOW = 40012
IDM_EXCLUDE_NO_VERSION = 40014
IDM_MUTE_OWN_CHANGES = 40015

TIMEOUT_SEC = 20

user32 = ctypes.WinDLL("user32", use_last_error=True)
user32.FindWindowW.argtypes = [wintypes.LPCWSTR, wintypes.LPCWSTR]
user32.FindWindowW.restype = wintypes.HWND
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user32.SendMessageTimeoutW.argtypes = [
    wintypes.HWND,
    wintypes.UINT,
    wintypes.WPARAM,
    wintypes.LPARAM,
    wintypes.UINT,
    wintypes.UINT,
    ctypes.c_void_p,
]


@dataclass(frozen=True)
class Toast:
    """記録された Toast 1 通"""

    title: str
    body: str
    button: str | None
    url: str | None
    silent: bool

    @classmethod
    def parse(cls, xml: str) -> "Toast":
        """Toast の XML からの変換"""
        root = ElementTree.fromstring(xml)
        title, body = (text.text or "" for text in root.iter("text"))
        action = root.find("actions/action")
        audio = root.find("audio")
        return cls(
            title=title,
            body=body,
            button=None if action is None else action.get("content"),
            url=None if action is None else action.get("arguments"),
            silent=audio is not None and audio.get("silent") == "true",
        )


class RedntfyApp:
    """専用のディレクトリとレジストリキーで動く redntfy

    schedule を全時間帯 0 にするため、取得は起動直後の 1 回と update_now だけで始まる。
    """

    def __init__(self, directory: Path, redmine_url: str) -> None:
        self.directory = directory
        self._redmine_url = redmine_url
        self._process: subprocess.Popen | None = None
        self._window: int | None = None
        self._read_count = 0
        self.configure([1])
        self.reset_registry()

    @property
    def state_file(self) -> Path:
        """検知済みの状態のファイル"""
        return self.directory / "state.json"

    def configure(self, query_ids: list[int]) -> None:
        """設定ファイルを書く（次の起動から効く）"""
        (self.directory / "redntfy.toml").write_text(
            f"""
[redmine]
url = "{self._redmine_url}"
api_key = "{API_KEY}"
query_ids = {query_ids}
[app]
schedule = {[0] * 24}
toggle_hotkey = ""
[update]
enabled = false
""",
            encoding="utf-8",
        )

    def set_hidden(self, issue_ids: list[int]) -> None:
        """非表示チケットを書き込む（次の起動から効く）"""
        (self.directory / "hidden.json").write_text(json.dumps(issue_ids), encoding="utf-8")

    @staticmethod
    def reset_registry() -> None:
        """テスト用のレジストリキーを消し、トレイメニューの設定を既定値に戻す"""
        try:
            winreg.DeleteKey(winreg.HKEY_CURRENT_USER, REGISTRY_KEY)
        except FileNotFoundError:
            pass

    def start(self) -> list[Toast]:
        """起動して最初の取得の完了を待ち、その間の Toast を返す"""
        previous = self._state_version()
        env = {name: value for name, value in os.environ.items() if name.upper() != "REDMINE_API_KEY"}
        self._process = subprocess.Popen([EXE, "--test-dir", self.directory], env=env)
        self._wait("起動後の最初の取得", lambda: self._state_version() != previous)
        self._window = user32.FindWindowW(WINDOW_CLASS, None)
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(self._window, ctypes.byref(owner))
        if owner.value != self._process.pid:
            raise AssertionError(f"{WINDOW_CLASS} の窓が、起動した redntfy のものではない")
        return self._take_toasts()

    def stop(self) -> None:
        """終了させる。読んでいない Toast が残っていれば失敗にする"""
        if self._process is None:
            return
        process, self._process = self._process, None
        try:
            if self._window:
                self._send_command(self._window, IDM_EXIT)
            exit_code = process.wait(TIMEOUT_SEC if self._window else 0)
        except BaseException:
            process.kill()
            process.wait()
            raise
        finally:
            self._window = None
        if exit_code != 0:
            raise AssertionError(f"redntfy が終了コード {exit_code} で終わった\n{self._log()}")
        if leftover := self._take_toasts():
            raise AssertionError(f"余分な Toast が出た：{leftover}")

    def update_now(self, count: int = 1) -> list[Toast]:
        """「今すぐ更新」を選び、count 通の Toast を待って返す"""
        self.choose(IDM_UPDATE_NOW)
        self._wait(f"{count} 通の Toast", lambda: len(self._read_toasts()) >= self._read_count + count)
        return self._take_toasts()

    def choose(self, menu_id: int) -> None:
        """トレイメニューの項目を選ぶ"""
        self._send_command(self._window, menu_id)

    @staticmethod
    def _send_command(window: int | None, menu_id: int) -> None:
        """トレイの窓へのメニュー選択の送信"""
        if not user32.SendMessageTimeoutW(window, WM_COMMAND, menu_id, 0, 0, TIMEOUT_SEC * 1000, None):
            raise ctypes.WinError(ctypes.get_last_error())

    def _state_version(self) -> int | None:
        """状態のファイルの更新時刻（なければ None）"""
        try:
            return self.state_file.stat().st_mtime_ns
        except FileNotFoundError:
            return None

    def _read_toasts(self) -> list[Toast]:
        """このディレクトリに記録された全 Toast"""
        try:
            text = (self.directory / "toasts.log").read_bytes().decode("utf-8")
        except FileNotFoundError:
            return []
        return [Toast.parse(line) for line in text.split("\n")[:-1]]

    def _take_toasts(self) -> list[Toast]:
        """まだ読んでいない Toast の取り出し"""
        toasts = self._read_toasts()
        new = toasts[self._read_count :]
        self._read_count = len(toasts)
        return new

    def _log(self) -> str:
        """redntfy のログの全文"""
        return "\n".join(path.read_text(encoding="utf-8") for path in sorted(self.directory.glob("logs/*.log")))

    def _wait(self, what: str, condition: Callable[[], bool]) -> None:
        """条件が成り立つまでの待機（時間切れと途中終了は失敗）"""
        deadline = time.monotonic() + TIMEOUT_SEC
        while not condition():
            if self._process.poll() is not None:
                raise AssertionError(f"redntfy が途中で終了した（{what} を待つ間）\n{self._log()}")
            if time.monotonic() > deadline:
                raise AssertionError(f"{what} が {TIMEOUT_SEC} 秒以内に来ない\n{self._log()}")
            time.sleep(0.02)
