# vim: set ft=python ff=unix fenc=utf-8 ts=4 sw=4 sts=4 et :
"""一覧、メニュー、ダイアログを操作し、結果の確認と見た目の撮影をする通しテスト

動作の結果は、このテストが判定する。
見た目は SCREENS_DIR に画像で残し、期待する見た目を SCREENS_FILE に書く。画像の合否は、読んだ AI が判定する。
spec.md の要件を確かめるテストは、名前の先頭に要件の番号を付ける（例：test_REG_1 は REG-1）。
"""

import ctypes
import json
import shutil
from datetime import datetime, timedelta, timezone

from app_test_case import AppTestCase
from fake_redmine import (
    CLOSED,
    HIGH,
    IMMEDIATE,
    ME,
    MY_GROUP,
    SUZUKI,
    TRACKER_BUG,
    URGENT,
)
from redntfy_app import (
    EXE,
    HOTKEY_DOWN,
    HOTKEY_ENTER,
    HOTKEY_ESC,
    HOTKEY_SEARCH,
    HOTKEY_TOGGLE,
    IDC_CLOSE,
    IDC_CLOSE_CANCEL,
    IDC_CLOSE_NOTES,
    IDC_REGISTER,
    IDC_REGISTER_DESCRIPTION,
    IDC_REGISTER_DESCRIPTION_TOGGLE,
    IDC_REGISTER_PRIORITY,
    IDC_REGISTER_SUBJECT,
    IDC_SEARCH,
    IDM_UPDATE_NOW,
)
from window import Window, wait_until

SCREENS_DIR = EXE.parent / "screens"
SCREENS_FILE = SCREENS_DIR / "README.md"

CB_SELECTSTRING = 0x014D

JST = timezone(timedelta(hours=9))


def setUpModule() -> None:
    """前回の画像の削除"""
    shutil.rmtree(SCREENS_DIR, ignore_errors=True)
    SCREENS_DIR.mkdir(parents=True)
    SCREENS_FILE.write_text(
        "# 画面の確認\n\n画像を 1 枚ずつ開く。次に、期待する見た目と一致し、文字の欠け、重なり、ずれがないことを確かめる。\n",
        encoding="utf-8",
    )


def tearDownModule() -> None:
    """画像の確認の案内"""
    print(f"\n見た目は未判定。{SCREENS_FILE} の期待と画像を照合する。")


def day(offset: int) -> str:
    """今日から offset 日後の日付"""
    return (datetime.now(JST) + timedelta(days=offset)).strftime("%Y-%m-%d")


class UiTestCase(AppTestCase):
    """画面の操作と撮影"""

    def screenshot(self, window: Window, name: str, *expectations: str) -> None:
        """窓を撮影し、期待する見た目を添えて残す"""
        window.capture(SCREENS_DIR / f"{name}.png")
        with SCREENS_FILE.open("a", encoding="utf-8") as file:
            file.write(f"\n## {name}.png\n\n" + "".join(f"- {line}\n" for line in expectations))

    def saved(self, name: str) -> list:
        """保存されたピン留めか非表示のチケット"""
        return json.loads((self.app.directory / name).read_text(encoding="utf-8"))

    def wait_writes(self, count: int) -> list[tuple[str, str, dict]]:
        """登録と更新の要求が count 件届くのを待って返す"""
        wait_until(f"{count} 件の登録か更新", lambda: len(self.redmine.writes) >= count)
        return self.redmine.writes


class ListTest(UiTestCase):
    """一覧の表示と操作"""

    def test_appearance(self) -> None:
        self.redmine.leave_query(100, 1)
        self.redmine.add_issue(201, subject="最上位の優先度", priority=IMMEDIATE, days_ago=5)
        self.redmine.add_issue(202, subject="2 番目の優先度", priority=URGENT, days_ago=5)
        self.redmine.add_issue(203, subject="期限切れ", due_date=day(-3), days_ago=5)
        self.redmine.add_issue(204, subject="期日は先", due_date=day(3), days_ago=5)
        self.redmine.add_issue(205, subject="グループ担当のバグ", assigned_to=MY_GROUP, tracker=TRACKER_BUG, days_ago=5)
        self.redmine.add_issue(206, subject="起票されたばかり", author=SUZUKI, old=True)
        self.redmine.add_issue(207, subject="コメントされたばかり", days_ago=5)
        self.redmine.update_issue(207, SUZUKI, note="確認した", old=True)
        self.redmine.add_issue(208, subject="ピン留め", days_ago=5)
        self.redmine.add_issue(209, subject="非表示", days_ago=5)
        long_subject = "件名が四十文字を超えるチケットは末尾を省略して一覧の幅を抑えることを確かめるための長い件名"
        self.redmine.add_issue(210, subject=long_subject, days_ago=5)
        self.start_quietly()
        self.redmine.add_issue(211, subject="未読の新着", days_ago=5)
        self.assertEqual(self.update_now().title, "#211 未読の新着")
        self.app.open_list()
        self.app.open_row_menu(208).choose("ピン留め")
        self.app.open_row_menu(209).choose("非表示")
        self.app.press_hotkey(HOTKEY_ESC)
        self.app.click_tray_icon()
        self.screenshot(
            self.app.find_list(),
            "list",
            "#201：背景が薄い赤",
            "#202：背景が #201 より淡い赤",
            "#203：太字で、期日、件名、末尾の「（3 日遅れ）」が赤",
            "#204：太字で、赤い文字はなく、末尾が「（3 日前）」",
            "#205：プロジェクト名の前に 👥、件名の前に赤い 💥",
            "#206：番号の後ろに金色の ✨、名前は「鈴木」",
            "#207：番号の後ろに青い 🆙、名前は「山田/鈴木」",
            "#208：行の先頭に赤い 📌",
            "#209：灰色の文字に取消線",
            "#210：件名の末尾が「…」",
            "#211：太字で、名前「山田」の左端が #201 から #210 までの「山田」と揃う",
            "✨ と 🆙 のない行も、番号と名前の間に同じ幅の空きがある",
            "最下行は区切り線の下に「未処理 10 件」と操作の案内",
        )

    def test_empty(self) -> None:
        self.redmine.leave_query(100, 1)
        self.start_quietly()
        self.screenshot(self.app.open_list(), "list-empty", "「チケットはありません」の 1 行だけ")

    def test_tray_icon_click_toggles(self) -> None:
        self.start_quietly()
        self.app.open_list()
        self.app.click_tray_icon()
        self.assertIsNone(self.app.find_list())
        self.app.click_tray_icon()
        self.assertEqual(self.app.listed_issues(), [100])

    def test_LST_1_shown_before_details(self) -> None:
        self.redmine.details_open.clear()
        self.app.launch()
        self.app.open_list()
        wait_until("一覧の #100", lambda: self.app.listed_issues() == [100])
        self.assertFalse(self.app.state_file.exists())
        self.redmine.details_open.set()

    def test_keyboard_selection(self) -> None:
        self.redmine.add_issue(101, days_ago=1)
        self.redmine.add_issue(102, days_ago=2)
        self.start_quietly()
        window = self.app.open_list()
        self.app.press_hotkey(HOTKEY_DOWN)
        self.app.press_hotkey(HOTKEY_DOWN)
        self.screenshot(window, "list-selection", "上から 2 行目の #101 だけが、選択の色で反転する")
        self.app.press_hotkey(HOTKEY_ESC)
        self.assertFalse(window.visible)

    def test_search(self) -> None:
        self.redmine.add_issue(101, subject="ログインの設定", days_ago=1)
        self.redmine.add_issue(102, subject="設定画面のログイン", days_ago=2)
        self.redmine.add_issue(103, subject="ログインの不具合", days_ago=3)
        self.start_quietly()
        window = self.app.open_list()
        height = window.size[1]
        self.app.press_hotkey(HOTKEY_SEARCH)
        window.child(IDC_SEARCH).type("ろぐいん 設定")
        self.screenshot(
            window,
            "list-search",
            "先頭に「ろぐいん 設定」と入力した検索欄",
            "#101 は選択の色で反転し、#102 は背景が黄色",
            "#100 と #103 に着色なし",
        )
        self.app.press_hotkey(HOTKEY_SEARCH)
        self.assertEqual(window.size[1], height)

    def test_toggle_hotkey(self) -> None:
        self.start_quietly()
        self.app.press_hotkey(HOTKEY_TOGGLE)
        window = self.app.find_list()
        self.assertTrue(window.child(IDC_SEARCH).visible)
        self.app.press_hotkey(HOTKEY_TOGGLE)
        self.assertFalse(window.visible)

    def test_sort(self) -> None:
        self.redmine.leave_query(100, 1)
        self.redmine.add_issue(101, priority=HIGH, due_date=day(5), days_ago=3)
        self.redmine.add_issue(102, priority=IMMEDIATE, days_ago=2)
        self.redmine.add_issue(103, due_date=day(-1), days_ago=4)
        self.redmine.update_issue(103, SUZUKI, note="確認した", old=True)
        self.start_quietly()
        self.app.open_list()
        for label, expected in (
            ("期日順", [103, 101, 102]),
            ("作成日順", [102, 101, 103]),
            ("優先度順", [102, 101, 103]),
            ("優先度順（期日考慮）", [102, 103, 101]),
            ("更新日順", [103, 102, 101]),
        ):
            with self.subTest(label):
                self.app.open_tray_menu().choose("並び順", label)
                self.app.click_tray_icon()
                self.assertEqual(self.app.listed_issues(), expected)


class OpenIssueTest(UiTestCase):
    """チケットをブラウザで開く操作"""

    def setUp(self) -> None:
        """#100 と #101 のある一覧を開いた状態の用意"""
        super().setUp()
        self.redmine.add_issue(101, days_ago=1)
        self.start_quietly()
        self.list = self.app.open_list()

    def issue_url(self, issue_id: int) -> str:
        """チケットの URL"""
        return f"{self.redmine.url}/issues/{issue_id}"

    def test_click(self) -> None:
        self.list.click_at(self.app.row_position(101))
        self.assertEqual(self.app.wait_opened(1), [self.issue_url(101)])
        wait_until("一覧が閉じること", lambda: not self.list.visible)

    def test_enter(self) -> None:
        self.app.press_hotkey(HOTKEY_DOWN)
        self.app.press_hotkey(HOTKEY_ENTER)
        self.assertEqual(self.app.opened_urls, [self.issue_url(100)])
        self.assertFalse(self.list.visible)

    def test_footer(self) -> None:
        self.list.click_at(self.list.size[1] - 8)
        self.assertEqual(self.app.wait_opened(1), [f"{self.redmine.url}/issues?query_id=1"])

    def test_LST_2_ctrl_enter_keeps_list(self) -> None:
        self._open_and_keep_list()
        self.app.pass_leave_time()
        self.assertTrue(self.list.visible)
        self.app.press_hotkey(HOTKEY_DOWN)
        self.app.open_selected_and_leave_icon()
        self.assertEqual(self.app.wait_opened(2), [self.issue_url(100), self.issue_url(101)])

    def test_LST_4_esc_closes_kept_list(self) -> None:
        self._open_and_keep_list()
        self.app.press_hotkey(HOTKEY_ESC)
        self.assertFalse(self.list.visible)

    def test_LST_4_toggle_hotkey_closes_kept_list(self) -> None:
        self._open_and_keep_list()
        self.app.press_hotkey(HOTKEY_TOGGLE)
        self.assertFalse(self.list.visible)

    def test_TST_7_opened_during_fetch_stays_read(self) -> None:
        for issue_id in (100, 101):
            self.redmine.update_issue(issue_id, SUZUKI, note="確認した")
        self.redmine.details_requested.clear()
        self.redmine.details_open.clear()
        self.app.choose(IDM_UPDATE_NOW)
        wait_until("更新者の取得", self.redmine.details_requested.is_set)
        self.app.press_hotkey(HOTKEY_DOWN)
        self.app.press_hotkey(HOTKEY_ENTER)
        self.assertEqual(self.app.opened_urls, [self.issue_url(100)])
        self.redmine.details_open.set()
        (toast,) = self.app.wait_toasts(1)
        self.assertEqual(toast.title, "チケットが 2 件更新されました")
        self.app.click_tray_icon()
        self.screenshot(self.app.find_list(), "list-unread", "#100 は太字でない", "#101 は太字")

    def _open_and_keep_list(self) -> None:
        """先頭の #100 を Ctrl+Enter で開き、カーソルがアイコンからも離れた状態の用意"""
        self.app.press_hotkey(HOTKEY_DOWN)
        self.app.open_selected_and_leave_icon()
        self.assertEqual(self.app.wait_opened(1), [self.issue_url(100)])


class TrayMenuTest(UiTestCase):
    """トレイメニュー"""

    def test_items(self) -> None:
        self.start_quietly()
        menu = self.app.open_tray_menu()
        items = {item.label: item for item in menu.items}
        self.assertEqual(
            [label for label, item in items.items() if item.checked and label != "スタートアップ登録"],
            [
                "自分の操作による更新を通知しない",
                "通知音を鳴らす",
                "　　マイク/カメラ使用中は無効にする",
                "マウスホバーで一覧を自動表示",
            ],
        )
        self.assertEqual([item.label for item in items["並び順"].submenu if item.checked], ["更新日順"])
        self.screenshot(
            menu.window,
            "tray-menu",
            "先頭にアプリ名と版、末尾に「終了」",
            "「自分の操作による更新を通知しない」「通知音を鳴らす」「マウスホバーで一覧を自動表示」にチェック",
            "「マイク/カメラ使用中は無効にする」は字下げしてチェック",
            "灰色の項目はない",
        )
        menu.dismiss()

    def test_exclude_hidden(self) -> None:
        self.app.set_hidden([100])
        self.redmine.add_issue(101, days_ago=1)
        self.start_quietly()
        self.app.open_list()
        self.assertEqual(self.app.listed_issues(), [100, 101])
        self.app.open_tray_menu().choose("非表示チケットを除外")
        self.app.click_tray_icon()
        self.assertEqual(self.app.listed_issues(), [101])


class RowMenuTest(UiTestCase):
    """行メニュー"""

    def test_items(self) -> None:
        self.start_quietly()
        self.app.open_list()
        menu = self.app.open_row_menu(100)
        items = {item.label: item for item in menu.items}
        self.assertEqual(
            [item.label for item in items["コピー"].submenu],
            ["番号（#100）", "URL", "テキストとしてコピー", "Markdown としてコピー", "リンクとしてコピー"],
        )
        self.assertEqual([item.label for item in items["優先度"].submenu if item.checked], ["通常"])
        self.assertEqual([item.label for item in items["期日"].submenu], ["今日", "明日", "1 週間後", "期日なし"])
        self.screenshot(
            menu.window,
            "row-menu",
            "上から「コピー」「ピン留め」「非表示」「通常」「優先度」「期日」「チケットを終了」",
            "「コピー」「優先度」「期日」の右端に子メニューの矢印",
            "「通常」の左に選択中の印",
        )
        menu.dismiss()

    def test_state(self) -> None:
        self.start_quietly()
        self.app.open_list()
        for label, pinned, hidden in (("ピン留め", [100], []), ("非表示", [], [100]), ("通常", [], [])):
            with self.subTest(label):
                self.app.open_row_menu(100).choose(label)
                menu = self.app.open_row_menu(100)
                self.assertEqual([item.label for item in menu.items if item.checked], [label])
                menu.dismiss()
                self.assertEqual([pin["id"] for pin in self.saved("pins.json")], pinned)
                self.assertEqual(self.saved("hidden.json"), hidden)

    def test_LST_5_count_follows_state(self) -> None:
        self.redmine.add_issue(101, days_ago=1)
        self.start_quietly()
        window = self.app.open_list()
        self.app.open_row_menu(101).choose("非表示")
        self.app.open_row_menu(100).dismiss()
        self.screenshot(window, "list-hidden", "#101：灰色の文字に取消線", "最下行は「未処理 1 件」")

    def test_priority_and_due_date(self) -> None:
        self.start_quietly()
        self.app.open_list()
        for count, (path, fields) in enumerate(
            (
                (("優先度", "急いで"), {"priority_id": URGENT}),
                (("期日", "明日"), {"due_date": day(1)}),
                (("期日", "期日なし"), {"due_date": None}),
            ),
            1,
        ):
            with self.subTest(path):
                wait_until("前の更新の完了", self._can_update)
                self.app.open_row_menu(100).choose(*path)
                self.assertEqual(self.wait_writes(count)[-1], ("PUT", "/issues/100.json", {"issue": fields}))

    def _can_update(self) -> bool:
        """行メニューで優先度と期日を選べるか"""
        menu = self.app.open_row_menu(100)
        items = {item.label: item for item in menu.items}
        menu.dismiss()
        return all(item.enabled for label in ("優先度", "期日") for item in items[label].submenu)


class CloseIssueTest(UiTestCase):
    """チケットの終了"""

    def setUp(self) -> None:
        """一覧を開いた状態の用意"""
        super().setUp()
        self.start_quietly()
        self.app.open_list()

    def test_close_with_comment(self) -> None:
        dialog = self.app.open_close_dialog(100)
        self.assertEqual(dialog.text, "#100 を終了")
        self.screenshot(
            dialog,
            "close-dialog-empty",
            "コメント欄の中に、灰色の案内文「チケット終了時のコメント（Ctrl+Enter）」",
            "右下に「終了」「キャンセル」のボタン",
        )
        dialog.child(IDC_CLOSE_NOTES).type("対応した")
        self.screenshot(dialog, "close-dialog-filled", "コメント欄は「対応した」だけで、案内文は残らない")
        dialog.child(IDC_CLOSE).click()
        fields = {"status_id": CLOSED, "notes": "対応した"}
        self.assertEqual(self.wait_writes(1), [("PUT", "/issues/100.json", {"issue": fields})])
        wait_until("終了の反映", self._is_closed)
        self.screenshot(self.app.find_list(), "list-closed", "#100 に取消線")

    def test_cancel(self) -> None:
        dialog = self.app.open_close_dialog(100)
        dialog.child(IDC_CLOSE_CANCEL).click()
        wait_until("ダイアログが閉じること", lambda: not dialog.visible)
        self.app.stop()
        self.assertEqual(self.redmine.writes, [])

    def test_REG_3_comment_kept_after_rejection(self) -> None:
        self._close_and_get_rejected("対応した")
        self.assertEqual(self.app.open_close_dialog(100).child(IDC_CLOSE_NOTES).text, "対応した")
        self._cancel_dialog()

    def test_REG_4_comment_dropped_on_exit(self) -> None:
        self._close_and_get_rejected("対応した")
        self.app.stop()
        self.start_quietly()
        self.app.open_list()
        self.assertEqual(self.app.open_close_dialog(100).child(IDC_CLOSE_NOTES).text, "")
        self._cancel_dialog()

    def _is_closed(self) -> bool:
        """更新の送信が終わり、行メニューの更新の項目のうち「チケットを終了」だけを選べないか"""
        menu = self.app.open_row_menu(100)
        items = {item.label: item for item in menu.items}
        menu.dismiss()
        return items["期日"].submenu[0].enabled and not items["チケットを終了"].enabled

    def _close_and_get_rejected(self, comment: str) -> None:
        """終了の要求が 403 で拒まれた状態の用意"""
        self.redmine.write_status = 403
        dialog = self.app.open_close_dialog(100)
        dialog.child(IDC_CLOSE_NOTES).type(comment)
        dialog.child(IDC_CLOSE).click()
        self.assertEqual([toast.title for toast in self.app.wait_toasts(1)], ["チケットを更新できません"])

    def _cancel_dialog(self) -> None:
        """終了ダイアログのキャンセル"""
        dialog = self.app.find_dialog()
        dialog.child(IDC_CLOSE_CANCEL).click()
        wait_until("ダイアログが閉じること", lambda: not dialog.visible)


class RegisterTest(UiTestCase):
    """チケットの登録"""

    def setUp(self) -> None:
        """登録欄のある一覧を開いた状態の用意"""
        super().setUp()
        self.redmine.has_personal_project = True
        self.start_quietly()
        self.list = self.app.open_list()

    def test_register(self) -> None:
        self.assertFalse(self.list.child(IDC_REGISTER).enabled)
        self.screenshot(
            self.list,
            "register-empty",
            "一覧の下に、件名、優先度「通常」、今日の日付、「登録」、説明の開閉ボタンが 1 行に並ぶ",
            "件名の欄に灰色の案内文「新しいチケットの件名」",
            "「登録」ボタンは押せない見た目",
        )
        self.list.child(IDC_REGISTER_DESCRIPTION_TOGGLE).click()
        description = self.list.child(IDC_REGISTER_DESCRIPTION)
        wait_until("説明欄の表示", lambda: description.visible)
        self.list.child(IDC_REGISTER_SUBJECT).type("新しい作業")
        name = ctypes.create_unicode_buffer("高め")
        self.list.child(IDC_REGISTER_PRIORITY).send(CB_SELECTSTRING, -1, ctypes.addressof(name))
        description.type("詳しい説明")
        self.screenshot(
            self.list,
            "register-filled",
            "件名は「新しい作業」、優先度は「高め」、説明欄は「詳しい説明」",
            "説明欄は登録欄の行の下に、一覧の幅いっぱいに出る",
            "「登録」ボタンは押せる見た目",
        )
        self.list.child(IDC_REGISTER).click()
        fields = {
            "project_id": "e2e-user",
            "subject": "新しい作業",
            "assigned_to_id": ME,
            "priority_id": HIGH,
            "due_date": day(0),
            "description": "詳しい説明",
        }
        self.assertEqual(self.wait_writes(1), [("POST", "/issues.json", {"issue": fields})])
        wait_until("一覧の #101", lambda: self.app.listed_issues() == [101, 100])
        self.assertEqual(self.list.child(IDC_REGISTER_SUBJECT).text, "")
        self.assertFalse(description.visible)

    def test_REG_1_REG_2_no_response(self) -> None:
        self.redmine.write_status = 504
        self.list.child(IDC_REGISTER_SUBJECT).type("新しい作業")
        self.list.child(IDC_REGISTER).click()
        (toast,) = self.app.wait_toasts(1)
        self.assertEqual(toast.title, "チケットを登録できません")
        self.assertIn("反映済みの場合がある", toast.body)
        wait_until("一覧の #101", lambda: self.app.listed_issues() == [101, 100])
        self.assertEqual(self.list.child(IDC_REGISTER_SUBJECT).text, "新しい作業")
