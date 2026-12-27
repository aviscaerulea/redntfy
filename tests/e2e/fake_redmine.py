# vim: set ft=python ff=unix fenc=utf-8 ts=4 sw=4 sts=4 et :
"""通しテスト用の偽 Redmine サーバー"""

import json
import re
import threading
from collections.abc import Callable
from datetime import UTC, datetime, timedelta
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

API_KEY = "e2e-dummy-key"

ME = 1
YAMADA = 2
SUZUKI = 3
USERS = {ME: ("自分", "太郎"), YAMADA: ("山田", "太郎"), SUZUKI: ("鈴木", "花子")}
MY_GROUP = 10

TRACKER_WITH_VERSION = 1
TRACKER_WITHOUT_VERSION = 2
TRACKER_BUG = 3
TRACKERS = {TRACKER_WITH_VERSION: "機能", TRACKER_WITHOUT_VERSION: "調査", TRACKER_BUG: "バグ"}
PROJECT_WITH_VERSION = 1
PROJECT_WITHOUT_VERSION = 2
PERSONAL_PROJECT = 3

NORMAL = 2
HIGH = 3
URGENT = 4
IMMEDIATE = 5
PRIORITIES = {1: "低め", NORMAL: "通常", HIGH: "高め", URGENT: "急いで", IMMEDIATE: "今すぐ"}

CLOSED = 5
STATUSES = {1: "新規", CLOSED: "終了"}

GATEWAY_ERRORS = (502, 504)


def user_name(user_id: int) -> str:
    """Redmine の表示名（姓と名をつなげたもの）"""
    return "".join(USERS[user_id])


class FakeRedmine:
    """チケットと保存クエリを持ち、redntfy が使う API に応答するサーバー

    failing に入れたパスの正規表現に一致する要求には、値のステータスを返す。
    after_list に入れた処理は、次にチケット一覧を返した直後に 1 回だけ実行する。
    details_open を clear すると、set するまでチケット 1 件の取得への応答を止める。
    details_requested は、チケット 1 件の取得を受けると set する。
    受けた登録と更新は writes に残す。write_status を入れると、登録と更新にそのステータスを返す。
    write_status が 502 か 504 なら、登録と更新をデータに反映してから返す（応答だけが失われた状態）。
    unexpected には、対応していない要求と API キーの違う要求を残す。
    """

    def __init__(self) -> None:
        self.issues: dict[int, dict] = {}
        self.queries: dict[int, set[int]] = {1: set(), 2: set()}
        self.failing: dict[str, int] = {}
        self.after_list: Callable[[], None] | None = None
        self.reports_version_fields = True
        self.has_personal_project = False
        self.details_open = threading.Event()
        self.details_open.set()
        self.details_requested = threading.Event()
        self.writes: list[tuple[str, str, dict]] = []
        self.write_status: int | None = None
        self.unexpected: list[str] = []
        self._lock = threading.RLock()
        self._change_time = datetime.now(UTC) + timedelta(minutes=1)
        self._server = ThreadingHTTPServer(("127.0.0.1", 0), self._handler_class())
        self._thread = threading.Thread(target=self._server.serve_forever, daemon=True)
        self._thread.start()

    @property
    def url(self) -> str:
        """redntfy の設定に書く接続先"""
        return f"http://127.0.0.1:{self._server.server_port}"

    def close(self) -> None:
        """サーバーを止める"""
        self.details_open.set()
        self._server.shutdown()
        self._server.server_close()
        self._thread.join()

    def add_issue(
        self,
        issue_id: int,
        *,
        subject: str | None = None,
        author: int = YAMADA,
        assigned_to: int = ME,
        queries: tuple[int, ...] = (1,),
        project: int = PROJECT_WITH_VERSION,
        tracker: int = TRACKER_WITH_VERSION,
        priority: int = NORMAL,
        due_date: str | None = None,
        version: bool = False,
        old: bool = False,
        days_ago: int | None = None,
    ) -> None:
        """チケットを起票する

        起票の時刻は、days_ago があればその日数だけ前、old なら 1 時間前、それ以外は今回の変更の時刻とする。
        """
        with self._lock:
            if days_ago is not None:
                now = self._format(datetime.now(UTC) - timedelta(days=days_ago))
            else:
                now = self._old_time() if old else self._next_time()
            self.issues[issue_id] = {
                "id": issue_id,
                "project": {"id": project, "name": f"プロジェクト {project}"},
                "tracker": {"id": tracker, "name": TRACKERS[tracker]},
                "status": self._status(1),
                "priority": {"id": priority, "name": PRIORITIES[priority]},
                "author": {"id": author, "name": user_name(author)},
                "assigned_to": {"id": assigned_to, "name": "担当"},
                "subject": subject or f"件名 {issue_id}",
                "due_date": due_date,
                "created_on": now,
                "updated_on": now,
                "journals": [],
            }
            if version:
                self.issues[issue_id]["fixed_version"] = {"id": 1, "name": "v1"}
            for query_id in queries:
                self.queries[query_id].add(issue_id)

    def update_issue(
        self,
        issue_id: int,
        user: int | None,
        *,
        note: str = "",
        attr: str | None = None,
        old: bool = False,
        soon: bool = False,
    ) -> None:
        """チケットを更新する（user が None なら、変更履歴を残さず更新日時だけを進める）

        更新の時刻は、old なら 1 時間前、soon なら前回の変更の 3 秒後、それ以外は今回の変更の時刻とする。
        """
        with self._lock:
            if old:
                now = self._old_time()
            else:
                now = self._next_time(timedelta(seconds=3) if soon else timedelta(minutes=1))
            issue = self.issues[issue_id]
            issue["updated_on"] = now
            if user is None:
                return
            details = [{"property": "attr", "name": attr, "old_value": "1", "new_value": "2"}] if attr else []
            issue["journals"].append(
                {
                    "id": issue_id * 1000 + len(issue["journals"]) + 1,
                    "user": {"id": user, "name": user_name(user)},
                    "notes": note,
                    "created_on": now,
                    "details": details,
                }
            )

    @staticmethod
    def _status(status_id: int) -> dict:
        """チケットのステータス"""
        return {"id": status_id, "name": STATUSES[status_id], "is_closed": status_id == CLOSED}

    def enter_query(self, issue_id: int, query_id: int) -> None:
        """チケットを更新せずに保存クエリへ入れる"""
        with self._lock:
            self.queries[query_id].add(issue_id)

    def leave_query(self, issue_id: int, query_id: int) -> None:
        """チケットを更新せずに保存クエリから外す"""
        with self._lock:
            self.queries[query_id].discard(issue_id)

    @staticmethod
    def _format(moment: datetime) -> str:
        """Redmine の日時の書式への変換"""
        return moment.strftime("%Y-%m-%dT%H:%M:%SZ")

    def _old_time(self) -> str:
        """1 時間前の日時"""
        return self._format(datetime.now(UTC) - timedelta(hours=1))

    def _next_time(self, step: timedelta = timedelta(minutes=1)) -> str:
        """呼ぶたびに step ずつ進む、今回の変更の日時"""
        self._change_time += step
        return self._format(self._change_time)

    def _respond(self, path: str, query: dict[str, list[str]]) -> tuple[int, dict]:
        """要求 1 件への応答（ステータスと本文）"""
        for pattern, status in self.failing.items():
            if re.search(pattern, path):
                return status, {}
        if path == "/issues.json":
            page = self._issue_page(query)
            after_list, self.after_list = self.after_list, None
            if after_list:
                after_list()
            return 200, page
        if m := re.fullmatch(r"/issues/(\d+)\.json", path):
            issue = self.issues.get(int(m[1]))
            return (200, {"issue": issue}) if issue else (404, {})
        if path == "/users/current.json":
            return 200, {"user": {"id": ME, "login": "e2e-user", "groups": [{"id": MY_GROUP, "name": "グループ"}]}}
        if m := re.fullmatch(r"/users/(\d+)\.json", path):
            last, first = USERS[int(m[1])]
            return 200, {"user": {"id": int(m[1]), "lastname": last, "firstname": first}}
        if path == "/groups.json":
            return 403, {}
        if path == "/projects/e2e-user.json":
            project = {"id": PERSONAL_PROJECT, "name": "個人用", "identifier": "e2e-user"}
            return (200, {"project": project}) if self.has_personal_project else (404, {})
        if m := re.fullmatch(r"/projects/(\d+)/versions\.json", path):
            status = "open" if int(m[1]) == PROJECT_WITH_VERSION else "closed"
            return 200, {"versions": [{"id": 1, "name": "v1", "status": status}]}
        if path == "/trackers.json":
            return 200, {"trackers": self._trackers()}
        if path == "/enumerations/issue_priorities.json":
            priorities = [{"id": i, "name": name, "is_default": i == NORMAL} for i, name in PRIORITIES.items()]
            return 200, {"issue_priorities": priorities}
        self.unexpected.append(path)
        return 404, {}

    def _respond_to_write(self, method: str, path: str, body: dict) -> tuple[int, dict]:
        """登録か更新の要求 1 件への応答（ステータスと本文）"""
        self.writes.append((method, path, body))
        if self.write_status and self.write_status not in GATEWAY_ERRORS:
            return self.write_status, {}
        fields = body["issue"]
        if (method, path) == ("POST", "/issues.json"):
            issue_id = max(self.issues, default=0) + 1
            self.add_issue(
                issue_id,
                subject=fields["subject"],
                author=ME,
                project=PERSONAL_PROJECT,
                priority=fields["priority_id"],
                due_date=fields["due_date"],
            )
            return self.write_status or 201, {"issue": self.issues[issue_id]}
        if method == "PUT" and (m := re.fullmatch(r"/issues/(\d+)\.json", path)):
            self._apply(int(m[1]), fields)
            return self.write_status or 204, {}
        self.unexpected.append(f"{method} {path}")
        return 404, {}

    def _apply(self, issue_id: int, fields: dict) -> None:
        """自分によるチケットの更新"""
        issue = self.issues[issue_id]
        for name, value in fields.items():
            if name == "priority_id":
                issue["priority"] = {"id": value, "name": PRIORITIES[value]}
            elif name == "status_id":
                issue["status"] = self._status(value)
            elif name == "due_date":
                issue["due_date"] = value
        attr = next((name for name in fields if name != "notes"), None)
        self.update_issue(issue_id, ME, note=fields.get("notes", ""), attr=attr)

    def _issue_page(self, query: dict[str, list[str]]) -> dict:
        """チケット一覧の 1 ページ"""
        if "query_id" in query:
            ids = self.queries[int(query["query_id"][0])]
        else:
            assert query["assigned_to_id"] == ["me"]
            ids = {i for i, issue in self.issues.items() if issue["assigned_to"]["id"] in (ME, MY_GROUP)}
        offset, limit = int(query["offset"][0]), int(query["limit"][0])
        page = [
            {key: value for key, value in self.issues[i].items() if key != "journals"}
            for i in sorted(ids)[offset : offset + limit]
        ]
        return {"issues": page, "total_count": len(ids), "offset": offset, "limit": limit}

    def _trackers(self) -> list[dict]:
        """トラッカーの一覧"""
        trackers = [
            {"id": TRACKER_WITH_VERSION, "enabled_standard_fields": ["assigned_to_id", "fixed_version_id"]},
            {"id": TRACKER_WITHOUT_VERSION, "enabled_standard_fields": ["assigned_to_id"]},
            {"id": TRACKER_BUG, "enabled_standard_fields": ["assigned_to_id"]},
        ]
        if self.reports_version_fields:
            return trackers
        return [{"id": tracker["id"]} for tracker in trackers]

    def _handler_class(self) -> type[BaseHTTPRequestHandler]:
        """このサーバーのデータで応答するハンドラー"""
        redmine = self

        class Handler(BaseHTTPRequestHandler):
            """要求を記録と照合し、JSON で応答するハンドラー"""

            def do_GET(self) -> None:
                """取得への応答"""
                url = urlsplit(self.path)
                if re.fullmatch(r"/issues/\d+\.json", url.path):
                    redmine.details_requested.set()
                    redmine.details_open.wait()
                self._answer(url.path, lambda: redmine._respond(url.path, parse_qs(url.query)))

            def do_POST(self) -> None:
                """登録への応答"""
                self._answer_write()

            def do_PUT(self) -> None:
                """更新への応答"""
                self._answer_write()

            def _answer_write(self) -> None:
                """登録と更新への応答"""
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                self._answer(self.path, lambda: redmine._respond_to_write(self.command, self.path, body))

            def _answer(self, path: str, respond: Callable[[], tuple[int, dict]]) -> None:
                """API キーの照合と、JSON の応答"""
                with redmine._lock:
                    if self.headers["X-Redmine-API-Key"] != API_KEY:
                        redmine.unexpected.append(f"{path}：API キーが違う")
                    try:
                        status, body = respond()
                    except Exception as error:
                        redmine.unexpected.append(f"{self.command} {self.path}：{error!r}")
                        status, body = 500, {}
                    payload = b"" if status == 204 else json.dumps(body, ensure_ascii=False).encode("utf-8")
                self.send_response(status)
                if status != 204:
                    self.send_header("Content-Type", "application/json; charset=utf-8")
                    self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                self.wfile.write(payload)

            def log_message(self, format: str, *args: object) -> None:
                """標準エラー出力へのアクセスログの抑止"""

        return Handler
