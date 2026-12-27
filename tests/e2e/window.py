# vim: set ft=python ff=unix fenc=utf-8 ts=4 sw=4 sts=4 et :
"""ほかのプロセスの窓とメニューを、キーボードとマウスを動かさずに操作して撮影する部品"""

import ctypes
import struct
import time
import zlib
from collections.abc import Callable
from ctypes import wintypes
from dataclasses import dataclass
from pathlib import Path

TIMEOUT_SEC = 20

WM_GETTEXT = 0x000D
WM_KEYDOWN = 0x0100
WM_CHAR = 0x0102
WM_LBUTTONUP = 0x0202
BM_CLICK = 0x00F5
MN_GETHMENU = 0x01E1

VK_RETURN = 0x0D
VK_ESCAPE = 0x1B
VK_RIGHT = 0x27
VK_DOWN = 0x28

MF_BYPOSITION = 0x0400
MF_GRAYED = 0x0001
MF_CHECKED = 0x0008
MF_HILITE = 0x0080
MF_SEPARATOR = 0x0800

SRCCOPY = 0x00CC0020
DPI_AWARENESS_CONTEXT_UNAWARE = -1

MENU_CLASS = "#32768"
DIALOG_CLASS = "#32770"

user32 = ctypes.WinDLL("user32", use_last_error=True)
gdi32 = ctypes.WinDLL("gdi32", use_last_error=True)

ENUM_WINDOWS_PROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
MESSAGE = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
for function, result, arguments in (
    (user32.FindWindowW, wintypes.HWND, [wintypes.LPCWSTR, wintypes.LPCWSTR]),
    (user32.EnumWindows, wintypes.BOOL, [ENUM_WINDOWS_PROC, wintypes.LPARAM]),
    (user32.GetWindowThreadProcessId, wintypes.DWORD, [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]),
    (user32.GetClassNameW, ctypes.c_int, [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]),
    (user32.GetDlgItem, wintypes.HWND, [wintypes.HWND, ctypes.c_int]),
    (user32.IsWindowVisible, wintypes.BOOL, [wintypes.HWND]),
    (user32.IsWindowEnabled, wintypes.BOOL, [wintypes.HWND]),
    (user32.GetClientRect, wintypes.BOOL, [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]),
    (user32.PostMessageW, wintypes.BOOL, MESSAGE),
    (
        user32.SendMessageTimeoutW,
        wintypes.LPARAM,
        [*MESSAGE, wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t)],
    ),
    (user32.GetMenuItemCount, ctypes.c_int, [wintypes.HMENU]),
    (user32.GetMenuState, wintypes.UINT, [wintypes.HMENU, wintypes.UINT, wintypes.UINT]),
    (user32.GetSubMenu, wintypes.HMENU, [wintypes.HMENU, ctypes.c_int]),
    (
        user32.GetMenuStringW,
        ctypes.c_int,
        [wintypes.HMENU, wintypes.UINT, wintypes.LPWSTR, ctypes.c_int, wintypes.UINT],
    ),
    (user32.SetThreadDpiAwarenessContext, ctypes.c_void_p, [ctypes.c_void_p]),
    (user32.GetDC, wintypes.HDC, [wintypes.HWND]),
    (user32.ReleaseDC, ctypes.c_int, [wintypes.HWND, wintypes.HDC]),
    (gdi32.CreateCompatibleDC, wintypes.HDC, [wintypes.HDC]),
    (gdi32.CreateCompatibleBitmap, wintypes.HBITMAP, [wintypes.HDC, ctypes.c_int, ctypes.c_int]),
    (gdi32.SelectObject, wintypes.HGDIOBJ, [wintypes.HDC, wintypes.HGDIOBJ]),
    (gdi32.DeleteObject, wintypes.BOOL, [wintypes.HGDIOBJ]),
    (gdi32.DeleteDC, wintypes.BOOL, [wintypes.HDC]),
    (
        gdi32.BitBlt,
        wintypes.BOOL,
        [wintypes.HDC, *[ctypes.c_int] * 4, wintypes.HDC, *[ctypes.c_int] * 2, wintypes.DWORD],
    ),
    (
        gdi32.GetDIBits,
        ctypes.c_int,
        [
            wintypes.HDC,
            wintypes.HBITMAP,
            wintypes.UINT,
            wintypes.UINT,
            ctypes.c_void_p,
            ctypes.c_void_p,
            wintypes.UINT,
        ],
    ),
):
    function.restype = result
    function.argtypes = arguments


def wait_until(what: str, condition: Callable[[], object], timeout: float = TIMEOUT_SEC) -> object:
    """condition が真の値を返すまで待ち、その値を返す（時間切れは AssertionError）"""
    deadline = time.monotonic() + timeout
    while not (value := condition()):
        if time.monotonic() > deadline:
            raise AssertionError(f"{what} が {timeout} 秒以内に来ない")
        time.sleep(0.01)
    return value


@dataclass(frozen=True)
class Window:
    """窓かコントロール 1 つ"""

    handle: int

    @classmethod
    def find(cls, process_id: int, class_name: str) -> "Window | None":
        """指定のプロセスが表示している最上位の窓を、窓クラスの名前で探す（なければ None）"""
        found: list[int] = []

        def visit(handle: int, _: int) -> bool:
            """窓 1 つの照合"""
            owner = wintypes.DWORD()
            user32.GetWindowThreadProcessId(handle, ctypes.byref(owner))
            if owner.value == process_id and user32.IsWindowVisible(handle):
                name = ctypes.create_unicode_buffer(64)
                user32.GetClassNameW(handle, name, len(name))
                if name.value == class_name:
                    found.append(handle)
            return True

        user32.EnumWindows(ENUM_WINDOWS_PROC(visit), 0)
        return cls(found[0]) if found else None

    @property
    def visible(self) -> bool:
        """表示中か"""
        return bool(user32.IsWindowVisible(self.handle))

    @property
    def enabled(self) -> bool:
        """操作できる状態か"""
        return bool(user32.IsWindowEnabled(self.handle))

    @property
    def size(self) -> tuple[int, int]:
        """枠と見出しを除く幅と高さ"""
        rect = wintypes.RECT()
        if not user32.GetClientRect(self.handle, ctypes.byref(rect)):
            raise ctypes.WinError(ctypes.get_last_error())
        return rect.right, rect.bottom

    @property
    def text(self) -> str:
        """窓の見出しか、入力欄の文字列"""
        buffer = ctypes.create_unicode_buffer(1024)
        self.send(WM_GETTEXT, len(buffer), ctypes.addressof(buffer))
        return buffer.value

    def child(self, control_id: int) -> "Window":
        """ID で指定した子コントロール"""
        handle = user32.GetDlgItem(self.handle, control_id)
        if not handle:
            raise AssertionError(f"ID {control_id} のコントロールがない")
        return Window(handle)

    def send(self, message: int, wparam: int = 0, lparam: int = 0) -> int:
        """メッセージを送り、処理の結果を返す"""
        result = ctypes.c_size_t()
        if not user32.SendMessageTimeoutW(
            self.handle, message, wparam, lparam, 0, TIMEOUT_SEC * 1000, ctypes.byref(result)
        ):
            raise ctypes.WinError(ctypes.get_last_error())
        return result.value

    def post(self, message: int, wparam: int = 0, lparam: int = 0) -> None:
        """処理の終わりを待たずに、送信済みのメッセージの後ろへ並べて送る"""
        if not user32.PostMessageW(self.handle, message, wparam, lparam):
            raise ctypes.WinError(ctypes.get_last_error())

    def type(self, text: str) -> None:
        """入力欄へ 1 文字ずつ入力する"""
        for character in text:
            self.send(WM_CHAR, ord(character))

    def click(self) -> None:
        """ボタンを押す（押せない状態なら AssertionError）"""
        if not self.enabled:
            raise AssertionError(f"ボタン「{self.text}」を押せない")
        self.post(BM_CLICK)

    def click_at(self, y: int) -> None:
        """窓の左端に近い、高さ y の位置を左クリックする"""
        self.post(WM_LBUTTONUP, 0, y << 16 | 40)

    def capture(self, path: Path) -> None:
        """描画が落ち着くのを待ち、窓の見た目を PNG で保存する

        枠と見出しは半透明で、背後にある窓が写り込むため、撮影の対象から除く。
        """
        previous = None
        deadline = time.monotonic() + TIMEOUT_SEC
        while (current := self._pixels()) != previous:
            if time.monotonic() > deadline:
                raise AssertionError(f"{path.name} の描画が落ち着かない")
            previous = current
            time.sleep(0.1)
        path.write_bytes(_png(*current))

    def _pixels(self) -> tuple[int, int, bytes]:
        """枠と見出しを除く幅、高さ、画素（1 画素 4 バイトの BGRX）"""
        previous_context = user32.SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE)
        width, height = self.size
        source = user32.GetDC(self.handle)
        memory = gdi32.CreateCompatibleDC(source)
        bitmap = gdi32.CreateCompatibleBitmap(source, width, height)
        original = gdi32.SelectObject(memory, bitmap)
        try:
            if not gdi32.BitBlt(memory, 0, 0, width, height, source, 0, 0, SRCCOPY):
                raise ctypes.WinError(ctypes.get_last_error())
            gdi32.SelectObject(memory, original)
            header = ctypes.create_string_buffer(struct.pack("<IiiHHIIiiII", 40, width, -height, 1, 32, *[0] * 6), 40)
            pixels = ctypes.create_string_buffer(width * height * 4)
            if gdi32.GetDIBits(memory, bitmap, 0, height, pixels, header, 0) != height:
                raise AssertionError("窓の画素を読み取れない")
            return width, height, pixels.raw
        finally:
            gdi32.DeleteObject(bitmap)
            gdi32.DeleteDC(memory)
            user32.ReleaseDC(self.handle, source)
            user32.SetThreadDpiAwarenessContext(previous_context)


def _png(width: int, height: int, pixels: bytes) -> bytes:
    """BGRX の画素から作る PNG"""
    rgb = bytearray(width * height * 3)
    rgb[0::3], rgb[1::3], rgb[2::3] = pixels[2::4], pixels[1::4], pixels[0::4]
    stride = width * 3
    rows = b"".join(b"\0" + rgb[y * stride : (y + 1) * stride] for y in range(height))

    def chunk(kind: bytes, body: bytes) -> bytes:
        """PNG のチャンク 1 つ"""
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")


@dataclass(frozen=True)
class MenuItem:
    """メニューの項目 1 つ（submenu は子メニューの項目で、なければ空）"""

    label: str
    checked: bool = False
    enabled: bool = True
    submenu: tuple["MenuItem", ...] = ()


class PopupMenu:
    """表示中のメニュー

    owner は、メニューのキー操作を受ける窓とする。
    is_done は、メニューを開いた処理が終わったか、選んだ項目のダイアログが出たときに真を返す。
    """

    def __init__(self, window: Window, owner: Window, is_done: Callable[[], object]) -> None:
        self.window = window
        self._owner = owner
        self._is_done = is_done
        self._handle = window.send(MN_GETHMENU)

    @property
    def items(self) -> tuple[MenuItem, ...]:
        """区切り線を除いた項目の一覧"""
        return self._items(self._handle)

    def choose(self, *labels: str) -> None:
        """項目をキー操作で選ぶ（子メニューの項目は、親から順に並べて指定する）"""
        menu = self._handle
        for depth, label in enumerate(labels, 1):
            target = self._position(menu, label)
            if user32.GetMenuState(menu, target, MF_BYPOSITION) & MF_GRAYED:
                raise AssertionError(f"メニューの「{label}」を選べない")
            self._move_to(menu, target)
            if depth < len(labels):
                menu = user32.GetSubMenu(menu, target)
                self._press(VK_RIGHT)
                self._wait_moved(menu, None)
        self._press(VK_RETURN)
        wait_until("メニューの終わり", self._is_done)

    def dismiss(self) -> None:
        """何も選ばずに閉じる"""
        self._press(VK_ESCAPE)
        wait_until("メニューの終わり", self._is_done)

    def _move_to(self, menu: int, target: int) -> None:
        """下キーで target 番目の項目へ移動"""
        current = self._highlighted(menu)
        for _ in range(user32.GetMenuItemCount(menu)):
            if current == target:
                return
            self._press(VK_DOWN)
            current = self._wait_moved(menu, current)
        if current != target:
            raise AssertionError(f"メニューの {target} 番目の項目へ移動できない")

    def _wait_moved(self, menu: int, previous: int | None) -> int:
        """選択が previous から別の項目へ移るのを待ち、移った先の位置を返す"""
        wait_until("メニューの選択の移動", lambda: self._highlighted(menu) not in (None, previous))
        return self._highlighted(menu)

    def _press(self, key: int) -> None:
        """メニューへのキー入力"""
        self._owner.post(WM_KEYDOWN, key)

    @classmethod
    def _items(cls, menu: int) -> tuple[MenuItem, ...]:
        """メニュー 1 階層の項目"""
        items = []
        for position in range(user32.GetMenuItemCount(menu)):
            submenu = user32.GetSubMenu(menu, position)
            state = user32.GetMenuState(menu, position, MF_BYPOSITION)
            if not submenu and state & MF_SEPARATOR:
                continue
            items.append(
                MenuItem(
                    label=cls._label(menu, position),
                    checked=bool(state & MF_CHECKED),
                    enabled=not state & MF_GRAYED,
                    submenu=cls._items(submenu) if submenu else (),
                )
            )
        return tuple(items)

    @staticmethod
    def _label(menu: int, position: int) -> str:
        """項目の文字列"""
        buffer = ctypes.create_unicode_buffer(256)
        user32.GetMenuStringW(menu, position, buffer, len(buffer), MF_BYPOSITION)
        return buffer.value

    @classmethod
    def _position(cls, menu: int, label: str) -> int:
        """項目の位置"""
        labels = [cls._label(menu, position) for position in range(user32.GetMenuItemCount(menu))]
        if label not in labels:
            raise AssertionError(f"メニューに「{label}」がない：{labels}")
        return labels.index(label)

    @staticmethod
    def _highlighted(menu: int) -> int | None:
        """選択中の項目の位置"""
        for position in range(user32.GetMenuItemCount(menu)):
            if user32.GetMenuState(menu, position, MF_BYPOSITION) & MF_HILITE:
                return position
        return None
