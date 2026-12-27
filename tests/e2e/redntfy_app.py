# vim: set ft=python ff=unix fenc=utf-8 ts=4 sw=4 sts=4 et :
"""通しテスト用に redntfy.exe を起動して操作する部品"""

import ctypes
import json
import os
import subprocess
import threading
import winreg
from collections.abc import Callable
from ctypes import wintypes
from dataclasses import dataclass
from pathlib import Path
from xml.etree import ElementTree

from fake_redmine import API_KEY, CLOSED
from window import DIALOG_CLASS, MENU_CLASS, TIMEOUT_SEC, PopupMenu, Window, user32, wait_until

EXE = Path(__file__).resolve().parents[2] / os.environ.get("REDNTFY_E2E_DIR", "out/e2e") / "redntfy.exe"

# src/main.cpp の instanceName が --test-dir の起動で付ける名前
WINDOW_CLASS = "redntfy_tray_test"
REGISTRY_KEY = r"SOFTWARE\redntfy_test"
LIST_CLASS = "redntfy_list"

WM_CONTEXTMENU = 0x007B
WM_COMMAND = 0x0111
WM_TIMER = 0x0113
WM_LBUTTONUP = 0x0202
WM_RBUTTONUP = 0x0205
WM_HOTKEY = 0x0312
WM_TRAYICON = 0x0401
NIN_POPUPOPEN = 0x0406
NIN_POPUPCLOSE = 0x0407

# src/main.cpp のホットキーの ID
HOTKEY_SEARCH = 1
HOTKEY_DOWN = 3
HOTKEY_ENTER = 4
HOTKEY_CTRL_ENTER = 5
HOTKEY_ESC = 6
HOTKEY_TOGGLE = 7

# src/main.cpp の、一覧からカーソルが離れたかを調べるタイマーの ID と、離れてから閉じるまでに十分な回数
TIMER_LIST_WATCH = 2
LIST_WATCH_TICKS = 10

# src/main.cpp の一覧のコントロール ID と、src/resource.h の終了ダイアログのコントロール ID
IDC_REGISTER = 1
IDC_REGISTER_SUBJECT = 101
IDC_REGISTER_PRIORITY = 103
IDC_REGISTER_DESCRIPTION_TOGGLE = 104
IDC_REGISTER_DESCRIPTION = 105
IDC_SEARCH = 106
IDC_CLOSE = 1
IDC_CLOSE_CANCEL = 2
IDC_CLOSE_NOTES = 202

# src/main.cpp のトレイメニューの項目 ID
IDM_EXIT = 40002
IDM_ASSIGNED_TO_ME = 40011
IDM_UPDATE_NOW = 40012
IDM_EXCLUDE_NO_VERSION = 40014
IDM_MUTE_OWN_CHANGES = 40015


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
        self._window: Window | None = None
        self._menu_opener: threading.Thread | None = None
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
close_status_id = {CLOSED}
[app]
schedule = {[0] * 24}
toggle_hotkey = ""
hover_click_guard_ms = 0
bug_trackers = ["*バグ*"]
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

    def launch(self) -> None:
        """起動してトレイの窓ができるのを待つ（最初の取得は待たない）"""
        env = {name: value for name, value in os.environ.items() if name.upper() != "REDMINE_API_KEY"}
        self._process = subprocess.Popen([EXE, "--test-dir", self.directory], env=env)
        handle = self._wait("トレイの窓", lambda: user32.FindWindowW(WINDOW_CLASS, None))
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(handle, ctypes.byref(owner))
        if owner.value != self._process.pid:
            raise AssertionError(f"{WINDOW_CLASS} の窓が、起動した redntfy のものではない")
        self._window = Window(handle)

    def start(self) -> list[Toast]:
        """起動して最初の取得の完了を待ち、その間の Toast を返す"""
        previous = self._state_version()
        self.launch()
        self._wait("起動後の最初の取得", lambda: self._state_version() != previous)
        return self._take_toasts()

    def stop(self) -> None:
        """終了させる。読んでいない Toast が残っていれば失敗にする"""
        if self._process is None:
            return
        process, self._process = self._process, None
        try:
            if self._window:
                self._window.post(WM_COMMAND, IDM_EXIT)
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
        return self.wait_toasts(count)

    def wait_toasts(self, count: int) -> list[Toast]:
        """count 通の Toast を待って返す"""
        self._wait(f"{count} 通の Toast", lambda: len(self._read_toasts()) >= self._read_count + count)
        return self._take_toasts()

    def choose(self, menu_id: int) -> None:
        """トレイメニューの項目を選ぶ"""
        self._window.send(WM_COMMAND, menu_id)

    def press_hotkey(self, hotkey_id: int) -> None:
        """登録済みのホットキーが押されたことにする"""
        self._wait_menu_opener()
        self._window.send(WM_HOTKEY, hotkey_id)

    def click_tray_icon(self) -> None:
        """トレイアイコンを左クリックしたことにし、一覧が開くか閉じるのを待つ

        専用のデスクトップには通知領域がなく、本体は旧方式の WM_LBUTTONUP を左クリックとして受ける。
        """
        self._wait_menu_opener()
        was_open = self.find_list() is not None
        self._window.post(WM_TRAYICON, 0, WM_LBUTTONUP)
        self._wait("一覧の開閉", lambda: (self.find_list() is not None) != was_open)

    @property
    def opened_urls(self) -> list[str]:
        """ブラウザで開くはずだった URL（古い順）"""
        try:
            return (self.directory / "urls.log").read_text(encoding="utf-8").splitlines()
        except FileNotFoundError:
            return []

    def wait_opened(self, count: int) -> list[str]:
        """count 件の URL を開くのを待って、開いた URL をすべて返す"""
        self._wait(f"{count} 件の URL", lambda: len(self.opened_urls) >= count)
        return self.opened_urls

    def open_selected_and_leave_icon(self) -> None:
        """トレイアイコンからカーソルを離した直後に、選択中の行で Ctrl+Enter を押したことにする

        離れたことを調べるタイマーが間に入らないよう、2 つのメッセージを続けて並べる。
        """
        self._window.post(WM_TRAYICON, 0, NIN_POPUPCLOSE)
        self._window.post(WM_HOTKEY, HOTKEY_CTRL_ENTER)

    def pass_leave_time(self) -> None:
        """カーソルが離れた一覧を閉じるのに十分な時間がたったことにする"""
        for _ in range(LIST_WATCH_TICKS):
            self._window.send(WM_TIMER, TIMER_LIST_WATCH)

    def open_list(self) -> Window:
        """トレイアイコンにカーソルを合わせたことにして、一覧を開く

        カーソルがアイコン上にある扱いが続くため、本物のカーソルの位置によらず一覧は開いたままになる。
        """
        self._window.send(WM_TRAYICON, 0, NIN_POPUPOPEN)
        return self._wait("一覧の表示", self.find_list)

    def find_list(self) -> Window | None:
        """表示中の一覧（なければ None）"""
        return Window.find(self._process.pid, LIST_CLASS)

    def open_tray_menu(self) -> PopupMenu:
        """トレイメニューを開く"""
        return self._open_menu(self._window, WM_TRAYICON, WM_CONTEXTMENU)

    def open_row_menu(self, issue_id: int) -> PopupMenu:
        """一覧のチケットの行メニューを開く"""
        return self._open_row_menu_at(self.row_position(issue_id))

    def row_position(self, issue_id: int) -> int:
        """一覧でチケットの行がある高さ"""
        for y in range(self._ROW_SCAN_STEP, self.find_list().size[1], self._ROW_SCAN_STEP):
            if (menu := self._open_row_menu_at(y)) is None:
                continue
            found = self._issue_of(menu)
            menu.dismiss()
            if found == issue_id:
                return y
        raise AssertionError(f"一覧に #{issue_id} の行がない")

    def listed_issues(self) -> list[int]:
        """一覧に並ぶチケットの番号（上から順）"""
        issues = []
        for y in range(self._ROW_SCAN_STEP, self.find_list().size[1], self._ROW_SCAN_STEP):
            menu = self._open_row_menu_at(y)
            if menu is None:
                break
            if (issue_id := self._issue_of(menu)) not in issues:
                issues.append(issue_id)
            menu.dismiss()
        return issues

    def open_close_dialog(self, issue_id: int) -> Window:
        """行メニューから、チケットの終了ダイアログを開く"""
        self.open_row_menu(issue_id).choose("チケットを終了")
        return self._wait("終了ダイアログ", self.find_dialog)

    def find_dialog(self) -> Window | None:
        """表示中の終了ダイアログ（なければ None）"""
        return Window.find(self._process.pid, DIALOG_CLASS)

    _ROW_SCAN_STEP = 8

    def _open_row_menu_at(self, y: int) -> PopupMenu | None:
        """一覧の高さ y での右クリック（チケットの行でなければ None）"""
        return self._open_menu(self.find_list(), WM_RBUTTONUP, y << 16 | 40)

    def _open_menu(self, window: Window, message: int, lparam: int) -> PopupMenu | None:
        """メッセージの処理が開くメニュー（開かずに処理が終わったら None）

        メニューが閉じるまで処理が終わらないため、別のスレッドから送る。
        """
        self._wait_menu_opener()
        opener = threading.Thread(target=window.send, args=(message, 0, lparam), daemon=True)
        opener.start()
        self._menu_opener = opener
        self._wait("メニューの表示", lambda: self._find_menu() or not opener.is_alive())
        menu = self._find_menu()
        return menu and PopupMenu(menu, self._window, lambda: not opener.is_alive() or self.find_dialog())

    def _wait_menu_opener(self) -> None:
        """前に開いたメニューの処理が終わるまでの待機"""
        if self._menu_opener:
            self._wait("メニューの処理の終わり", lambda: not self._menu_opener.is_alive())

    @staticmethod
    def _issue_of(menu: PopupMenu) -> int:
        """行メニューの対象のチケット番号（「コピー」の先頭の項目「番号（#123）」から読む）"""
        return int(menu.items[0].submenu[0].label.removeprefix("番号（#").removesuffix("）"))

    def _find_menu(self) -> Window | None:
        """表示中のメニューの窓"""
        return Window.find(self._process.pid, MENU_CLASS)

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

    def _wait(self, what: str, condition: Callable[[], object]) -> object:
        """条件が成り立つまでの待機（時間切れと途中終了は失敗）"""

        def check() -> object:
            """途中終了の検出を加えた条件"""
            if self._process.poll() is not None:
                raise AssertionError(f"redntfy が途中で終了した（{what} を待つ間）")
            return condition()

        try:
            return wait_until(what, check)
        except AssertionError as error:
            error.add_note(self._log())
            raise
