# vim: set ft=python ff=unix fenc=utf-8 ts=4 sw=4 sts=4 et :
"""通しテストの共通の準備と後始末"""

import tempfile
import unittest
from pathlib import Path

from fake_redmine import FakeRedmine
from hidden_desktop import is_hidden
from redntfy_app import RedntfyApp, Toast


class AppTestCase(unittest.TestCase):
    """1 時間前に起票されたチケット #100 が保存クエリ 1 にある状態から始める"""

    @classmethod
    def setUpClass(cls) -> None:
        """利用者のデスクトップに窓を出さないことの確認"""
        if not is_hidden():
            raise AssertionError("hidden_desktop.py を通さずに起動した（実行は task test-e2e）")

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
