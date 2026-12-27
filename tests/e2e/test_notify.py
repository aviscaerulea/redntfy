# vim: set ft=python ff=unix fenc=utf-8 ts=4 sw=4 sts=4 et :
"""spec.md の通知の要件を、実際の redntfy.exe と偽 Redmine サーバーで確かめる通しテスト

テスト名の先頭は、確かめる要件の番号を表す（例：test_DET_1 は DET-1）。
"""

import json
import stat
import tempfile
import unittest
from pathlib import Path

from fake_redmine import (
    ME,
    MY_GROUP,
    PROJECT_WITHOUT_VERSION,
    SUZUKI,
    TRACKER_WITHOUT_VERSION,
    YAMADA,
    FakeRedmine,
)
from redntfy_app import (
    IDM_ASSIGNED_TO_ME,
    IDM_EXCLUDE_NO_VERSION,
    IDM_MUTE_OWN_CHANGES,
    RedntfyApp,
    Toast,
)

NO_UPDATES = "新しい更新はありません"


class NotifyTestCase(unittest.TestCase):
    """1 時間前に起票されたチケット #100 が保存クエリ 1 にある状態から始める"""

    def setUp(self) -> None:
        """偽サーバーと、起動前の redntfy の用意"""
        directory = tempfile.TemporaryDirectory(prefix="redntfy-e2e-")
        self.addCleanup(directory.cleanup)
        self.redmine = FakeRedmine()
        self.addCleanup(self.redmine.close)
        self.app = RedntfyApp(Path(directory.name), self.redmine.url)
        self.addCleanup(self.app.reset_registry)
        self.addCleanup(self._finish)
        self.redmine.add_issue(100, old=True)

    def _finish(self) -> None:
        """redntfy の終了と、想定外の要求がないことの確認"""
        self.app.stop()
        self.assertEqual(self.redmine.unexpected, [])

    def start_quietly(self) -> None:
        """起動し、最初の取得で何も通知しないことを確かめる"""
        self.assertEqual(self.app.start(), [])

    def update_now(self) -> Toast:
        """「今すぐ更新」を選び、出た Toast 1 通を返す"""
        toasts = self.app.update_now()
        self.assertEqual(len(toasts), 1, toasts)
        return toasts[0]

    def assert_notified(self, issue_id: int, body: str) -> None:
        """「今すぐ更新」で、指定のチケット 1 件だけを通知することを確かめる"""
        toast = self.update_now()
        self.assertEqual((toast.title, toast.body), (f"#{issue_id} 件名 {issue_id}", body))

    def assert_not_notified(self, response: str = NO_UPDATES) -> None:
        """「今すぐ更新」で、通知せずに応答の Toast だけを出すことを確かめる"""
        self.assertEqual(self.update_now().title, response)

    def assert_own_muted(self, count: int = 1) -> None:
        """「今すぐ更新」で、自分の操作として抑止したと応答することを確かめる"""
        self.assert_not_notified(f"自分の操作による更新 {count} 件（通知なし）")


class DetectionTest(NotifyTestCase):
    """変化の検知"""

    def test_DET_1_new_issue(self) -> None:
        self.start_quietly()
        self.redmine.add_issue(101)
        self.assert_notified(101, "新規：山田太郎")

    def test_DET_2_updated_issue(self) -> None:
        self.start_quietly()
        self.redmine.update_issue(100, SUZUKI, note="確認した")
        self.assert_notified(100, "更新：鈴木花子")
        self.assert_not_notified()

    def test_DET_3_entered_another_query(self) -> None:
        self.app.configure([1, 2])
        self.start_quietly()
        self.redmine.enter_query(100, 2)
        self.assert_notified(100, "更新")

    def test_DET_4_changed_while_stopped(self) -> None:
        self.start_quietly()
        self.app.stop()
        self.redmine.update_issue(100, YAMADA, note="確認した")
        toasts = self.app.start()
        self.assertEqual([toast.body for toast in toasts], ["更新：山田太郎"])

    def test_DET_5_added_query(self) -> None:
        self.redmine.enter_query(100, 2)
        self.redmine.add_issue(102, queries=(2,), old=True)
        self.start_quietly()
        self.app.stop()
        self.app.configure([1, 2])
        self.start_quietly()

    def test_DET_5_switched_to_and_from_no_query(self) -> None:
        self.redmine.add_issue(102, queries=(), old=True)
        self.start_quietly()
        for query_ids in ([], [1]):
            with self.subTest(query_ids=query_ids):
                self.app.stop()
                self.app.configure(query_ids)
                self.start_quietly()

    def test_DET_6_broken_state(self) -> None:
        self.start_quietly()
        self.app.stop()
        self.app.state_file.write_text("{", encoding="utf-8")
        self.redmine.update_issue(100, YAMADA, note="確認した")
        self.start_quietly()
        self.assert_not_notified()

    def test_DET_7_failed_query_keeps_previous_state(self) -> None:
        self.app.configure([1, 2])
        self.start_quietly()
        self.redmine.update_issue(100, YAMADA, note="確認した")
        self.redmine.failing[r"^/issues\.json$"] = 500
        self.assertEqual(self.update_now().title, "接続エラー")
        self.redmine.failing.clear()
        self.assert_notified(100, "更新：山田太郎")

    def test_DET_8_old_state_format(self) -> None:
        self.app.configure([1, 2])
        self.start_quietly()
        self.app.stop()
        state = json.loads(self.app.state_file.read_text(encoding="utf-8"))
        del state["queries"]
        for issue in state["issues"]:
            del issue["queries"]
        self.app.state_file.write_text(json.dumps(state, ensure_ascii=False), encoding="utf-8")
        self.redmine.enter_query(100, 2)
        self.start_quietly()

    def test_DET_9_updated_during_fetch(self) -> None:
        self.start_quietly()
        self.redmine.add_issue(101)
        self.redmine.after_list = lambda: self.redmine.update_issue(101, SUZUKI, note="確認した", soon=True)
        self.assert_notified(101, "新規：山田太郎")
        self.assert_notified(101, "更新：鈴木花子")


class FetchFailureTest(NotifyTestCase):
    """取得の失敗"""

    def test_ERR_1_forbidden_query(self) -> None:
        self.start_quietly()
        self.redmine.failing[r"^/issues\.json$"] = 403
        toast = self.update_now()
        self.assertEqual(toast.title, "チケットを取得できません")
        self.assertIn("保存クエリ 1 を表示する権限がない可能性", toast.body)

    def test_ERR_1_forbidden_without_query(self) -> None:
        self.app.configure([])
        self.start_quietly()
        self.redmine.failing[r"^/issues\.json$"] = 403
        self.assertEqual(self.update_now().title, "接続エラー")


class ExclusionTest(NotifyTestCase):
    """通知からの除外"""

    def test_EXC_1_hidden(self) -> None:
        self.app.set_hidden([100])
        self.start_quietly()
        self.redmine.update_issue(100, YAMADA, note="確認した")
        self.assert_not_notified()

    def test_EXC_2_not_assigned_to_me(self) -> None:
        self.redmine.add_issue(101, assigned_to=MY_GROUP, old=True)
        self.start_quietly()
        self.app.choose(IDM_ASSIGNED_TO_ME)
        self.redmine.update_issue(101, YAMADA, note="確認した")
        self.assert_not_notified()
        self.redmine.update_issue(100, YAMADA, note="確認した")
        self.assert_notified(100, "更新：山田太郎")

    def test_EXC_3_no_version(self) -> None:
        self.redmine.add_issue(101, version=True, old=True)
        self.redmine.add_issue(102, due_date="2030-01-01", old=True)
        self.redmine.add_issue(103, tracker=TRACKER_WITHOUT_VERSION, old=True)
        self.redmine.add_issue(104, project=PROJECT_WITHOUT_VERSION, old=True)
        self.start_quietly()
        self.app.choose(IDM_EXCLUDE_NO_VERSION)
        self.redmine.update_issue(100, YAMADA, note="確認した")
        self.assert_not_notified()
        for issue_id in (101, 102, 103, 104):
            with self.subTest(issue_id=issue_id):
                self.redmine.update_issue(issue_id, YAMADA, note="確認した")
                self.assert_notified(issue_id, "更新：山田太郎")

    def test_EXC_4_filter_turned_off(self) -> None:
        self.start_quietly()
        self.app.choose(IDM_EXCLUDE_NO_VERSION)
        self.redmine.update_issue(100, YAMADA, note="確認した")
        self.assert_not_notified()
        self.app.choose(IDM_EXCLUDE_NO_VERSION)
        self.assert_not_notified()

    def test_EXC_4_unhidden(self) -> None:
        self.app.set_hidden([100])
        self.start_quietly()
        self.redmine.update_issue(100, YAMADA, note="確認した")
        self.assert_not_notified()
        self.app.stop()
        self.app.set_hidden([])
        self.start_quietly()

    def test_EXC_5_unknown_user_id(self) -> None:
        self.redmine.failing[r"^/users/current\.json$"] = 500
        self.redmine.add_issue(101, assigned_to=MY_GROUP, old=True)
        self.start_quietly()
        self.app.choose(IDM_ASSIGNED_TO_ME)
        self.redmine.update_issue(101, YAMADA, note="確認した")
        self.assert_notified(101, "更新：山田太郎")

    def test_EXC_6_unknown_versions(self) -> None:
        self.redmine.failing[r"/versions\.json$"] = 500
        self.redmine.add_issue(101, project=PROJECT_WITHOUT_VERSION, old=True)
        self.start_quietly()
        self.app.choose(IDM_EXCLUDE_NO_VERSION)
        self.redmine.update_issue(101, YAMADA, note="確認した")
        self.assert_not_notified()

    def test_EXC_7_unknown_tracker_fields(self) -> None:
        self.redmine.reports_version_fields = False
        self.redmine.add_issue(101, tracker=TRACKER_WITHOUT_VERSION, old=True)
        self.start_quietly()
        self.app.choose(IDM_EXCLUDE_NO_VERSION)
        self.redmine.update_issue(101, YAMADA, note="確認した")
        self.assert_not_notified()

    def test_EXC_8_hidden_issue_left_and_returned(self) -> None:
        self.app.set_hidden([100])
        self.start_quietly()
        self.redmine.leave_query(100, 1)
        self.assert_not_notified()
        self.redmine.enter_query(100, 1)
        self.assert_notified(100, "新規：山田太郎")


class OwnChangeTest(NotifyTestCase):
    """自分の操作の抑止"""

    def test_OWN_1_updated_by_me(self) -> None:
        self.start_quietly()
        self.redmine.update_issue(100, ME, note="確認した")
        self.assert_own_muted()

    def test_OWN_2_created_by_me(self) -> None:
        self.start_quietly()
        self.redmine.add_issue(101, author=ME)
        self.assert_own_muted()

    def test_OWN_3_my_issue_updated_by_other(self) -> None:
        self.start_quietly()
        self.redmine.add_issue(101, author=ME, old=True)
        self.redmine.update_issue(101, SUZUKI, attr="priority_id")
        self.assert_notified(101, "新規：鈴木花子")

    def test_OWN_4_my_update_after_other(self) -> None:
        self.start_quietly()
        self.redmine.update_issue(100, SUZUKI, note="確認してほしい")
        self.redmine.update_issue(100, ME, attr="priority_id")
        self.assert_notified(100, "更新：鈴木花子")

    def test_OWN_4_my_issue_updated_by_me_after_other(self) -> None:
        self.start_quietly()
        self.redmine.add_issue(101, author=ME, old=True)
        self.redmine.update_issue(101, SUZUKI, attr="assigned_to_id")
        self.redmine.update_issue(101, ME, attr="priority_id")
        self.assert_notified(101, "新規：鈴木花子")

    def test_OWN_4_my_comment_after_other(self) -> None:
        self.start_quietly()
        self.redmine.update_issue(100, SUZUKI, note="確認してほしい")
        self.redmine.update_issue(100, ME, note="確認した")
        self.assert_own_muted()

    def test_OWN_4_minor_change_by_other(self) -> None:
        self.start_quietly()
        self.redmine.update_issue(100, SUZUKI, attr="priority_id")
        self.redmine.update_issue(100, ME, attr="priority_id")
        self.assert_own_muted()

    def test_OWN_5_entered_query_after_my_old_update(self) -> None:
        self.app.configure([1, 2])
        self.redmine.update_issue(100, ME, note="確認した", old=True)
        self.start_quietly()
        self.redmine.enter_query(100, 2)
        self.assert_notified(100, "更新")

    def test_OWN_5_new_issue_after_my_old_update(self) -> None:
        self.start_quietly()
        self.redmine.add_issue(101, old=True)
        self.redmine.update_issue(101, ME, note="確認した", old=True)
        self.assert_notified(101, "新規：山田太郎")

    def test_OWN_6_unknown_updater(self) -> None:
        self.start_quietly()
        self.redmine.update_issue(100, None)
        self.assert_notified(100, "更新")

    def test_OWN_7_unknown_user_id(self) -> None:
        self.redmine.failing[r"^/users/current\.json$"] = 500
        self.start_quietly()
        self.redmine.update_issue(100, ME, note="確認した")
        self.assert_notified(100, "更新：自分太郎")

    def test_OWN_8_setting_off(self) -> None:
        self.start_quietly()
        self.app.choose(IDM_MUTE_OWN_CHANGES)
        self.redmine.update_issue(100, ME, note="確認した")
        self.assert_notified(100, "更新：自分太郎")
        self.redmine.add_issue(101, author=ME)
        self.assert_notified(101, "新規：自分太郎")

    def test_OWN_9_turned_off_after_muting(self) -> None:
        self.start_quietly()
        self.redmine.update_issue(100, ME, note="確認した")
        self.assert_own_muted()
        self.app.choose(IDM_MUTE_OWN_CHANGES)
        self.assert_not_notified()


class ToastTest(NotifyTestCase):
    """通知の内容（TST-3 と TST-4 の名前は、ほかのクラスの本文の検査が兼ねる）"""

    def test_TST_1_single_issue(self) -> None:
        self.start_quietly()
        self.redmine.add_issue(101, subject='<確認> A & "B"')
        self.assertEqual(
            self.update_now(),
            Toast(
                title='#101 <確認> A & "B"',
                body="新規：山田太郎",
                button="チケットを開く",
                url=f"{self.redmine.url}/issues/101",
                silent=True,
            ),
        )

    def test_TST_2_multiple_issues(self) -> None:
        self.app.configure([2, 1])
        self.start_quietly()
        self.redmine.add_issue(101)
        self.redmine.update_issue(100, YAMADA, note="確認した")
        toast = self.update_now()
        self.assertEqual(toast.title, "チケットが 2 件更新されました")
        self.assertEqual(toast.url, f"{self.redmine.url}/issues?query_id=2")

    def test_TST_2_multiple_issues_without_query(self) -> None:
        self.app.configure([])
        self.start_quietly()
        self.redmine.add_issue(101)
        self.redmine.update_issue(100, YAMADA, note="確認した")
        toast = self.update_now()
        self.assertEqual(toast.title, "チケットが 2 件更新されました")
        self.assertEqual(toast.url, f"{self.redmine.url}/issues?set_filter=1&assigned_to_id=me")

    def test_TST_8_state_not_writable(self) -> None:
        self.start_quietly()
        self.app.state_file.chmod(stat.S_IREAD)
        self.addCleanup(self.app.state_file.chmod, stat.S_IWRITE)
        self.redmine.update_issue(100, YAMADA, note="確認した")
        toasts = self.app.update_now(count=2)
        self.assertEqual([toast.title for toast in toasts], ["#100 件名 100", "状態保存エラー"])
        self.assert_notified(100, "更新：山田太郎")

    def test_TST_12_response_is_silent(self) -> None:
        self.start_quietly()
        self.assertTrue(self.update_now().silent)


class ResponseTest(NotifyTestCase):
    """「今すぐ更新」への応答（MAN-3 は、余分な Toast を失敗にする RedntfyApp.stop が確かめる）"""

    def test_MAN_1_no_change(self) -> None:
        self.start_quietly()
        self.assert_not_notified()

    def test_MAN_2_own_changes(self) -> None:
        self.start_quietly()
        self.redmine.update_issue(100, ME, note="確認した")
        self.redmine.add_issue(101, author=ME)
        self.assert_own_muted(count=2)

    def test_MAN_4_excluded_issue_is_not_counted(self) -> None:
        self.app.set_hidden([100])
        self.start_quietly()
        self.redmine.update_issue(100, ME, note="確認した")
        self.assert_not_notified()

    def test_MAN_6_no_response_at_startup(self) -> None:
        self.start_quietly()
        self.app.stop()
        self.start_quietly()


if __name__ == "__main__":
    unittest.main()
