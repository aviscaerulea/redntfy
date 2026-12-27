// redntfy 単体テスト（自前ミニハーネス）
//
// src/main.cpp を丸ごとインクルードし、単一翻訳単位の static 関数へ直接アクセスする。
// （プロダクションコードを変更せず、単一翻訳単位の設計も崩さないため）
// エントリは本ファイルの main。リンカに /SUBSYSTEM:CONSOLE /ENTRY:mainCRTStartup を
// 明示することで、main.cpp 側の wmain は未使用シンボルとして共存する。
// テストは時刻・環境に依存させない。「今日」を取る関数は直接テストせず、
// 基準日を引数で受ける下位関数へ固定日付を渡す。
// 例外は、実行日の今日を内部で取る判定（優先度順の期日の繰り上げ）で、期日を実行日の
// JST 当日からの相対で作って検査する。（固定日付だと日が経つと全件が期限切れになる）
#include "../src/main.cpp"
#include <fstream>

// 検査数と失敗数（main が集計を出力し、失敗ありなら終了コード 1）
static int g_checks = 0;
static int g_fails  = 0;

// 条件検査（失敗時に file:line と式を出力して続行する）
#define CHECK(cond) do { \
    ++g_checks; \
    if (!(cond)) { ++g_fails; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

// wstring の一致検査（失敗時に実際値と期待値を UTF-8 で出力する）
static void checkWstr(const char* file, int line,
                      const std::wstring& actual, const std::wstring& expected) {
    ++g_checks;
    if (actual != expected) {
        ++g_fails;
        printf("FAIL %s:%d\n  actual  : %s\n  expected: %s\n",
               file, line, wideToUtf8(actual).c_str(), wideToUtf8(expected).c_str());
    }
}
#define CHECK_WSTR(actual, expected) checkWstr(__FILE__, __LINE__, (actual), (expected))

// UTC の年月日時分秒から JST 通算日を得る（テストの基準日を固定するため）
static long long dayOfUtc(int y, int mo, int d, int h = 0, int mi = 0, int s = 0) {
    SYSTEMTIME st = {};
    st.wYear   = static_cast<WORD>(y);
    st.wMonth  = static_cast<WORD>(mo);
    st.wDay    = static_cast<WORD>(d);
    st.wHour   = static_cast<WORD>(h);
    st.wMinute = static_cast<WORD>(mi);
    st.wSecond = static_cast<WORD>(s);
    return jstDaySerial(st);
}

// ==================== parseListFormat ====================

static void testParseListFormat() {
    // 空文字は空列（既定テンプレートへの置換は loadConfig 側の責務）
    CHECK(parseListFormat(L"").empty());

    // プレースホルダなしはリテラル 1 個
    {
        auto t = parseListFormat(L"abc");
        CHECK(t.size() == 1);
        CHECK(t[0].element == FMT_LITERAL);
        CHECK_WSTR(t[0].literal, L"abc");
    }

    // 既定テンプレートの全トークン（並び・要素・最大文字数）
    {
        auto t = parseListFormat(LIST_FORMAT_DEFAULT);
        CHECK(t.size() == 16);
        if (t.size() == 16) {
            CHECK(t[0].element == FMT_LITERAL);   CHECK_WSTR(t[0].literal, L"#");
            CHECK(t[1].element == FMT_ID);        CHECK(t[1].maxChars == 0);  CHECK(!t[1].alert);
            CHECK(t[1].sizePct == 100);
            CHECK(t[2].element == FMT_NEW);
            CHECK(t[3].element == FMT_AUTHOR);
            CHECK(t[4].element == FMT_LITERAL);   CHECK_WSTR(t[4].literal, L"/");
            CHECK(t[5].element == FMT_COMMENTER);
            CHECK(t[6].element == FMT_LITERAL);   CHECK_WSTR(t[6].literal, L"  ");
            CHECK(t[7].element == FMT_GROUP);
            CHECK(t[8].element == FMT_LITERAL);   CHECK_WSTR(t[8].literal, L"[");
            CHECK(t[9].element == FMT_PROJECT);   CHECK(t[9].maxChars == 5);
            CHECK(t[10].element == FMT_LITERAL);  CHECK_WSTR(t[10].literal, L"] ");
            CHECK(t[11].element == FMT_DUE);      CHECK(t[11].alert);
            CHECK(t[12].element == FMT_LITERAL);  CHECK_WSTR(t[12].literal, L" ");
            CHECK(t[13].element == FMT_BUG);
            CHECK(t[14].element == FMT_SUBJECT);  CHECK(t[14].maxChars == 40);  CHECK(t[14].alert);
            CHECK(t[15].element == FMT_LEFT);     CHECK(t[15].maxChars == 0);   CHECK(t[15].alert);
            CHECK(t[15].sizePct == 90);
        }
    }

    // 長さ指定の正常系
    {
        auto t = parseListFormat(L"{subject:40}");
        CHECK(t.size() == 1);
        CHECK(t[0].element == FMT_SUBJECT);
        CHECK(t[0].maxChars == 40);
    }

    // 赤指定（閉じ括弧直前の "!"）の正常系
    {
        auto t = parseListFormat(L"{subject:40!}");
        CHECK(t.size() == 1);
        CHECK(t[0].element == FMT_SUBJECT);
        CHECK(t[0].maxChars == 40);
        CHECK(t[0].alert);
    }
    {
        auto t = parseListFormat(L"{due!}{left}");
        CHECK(t.size() == 2);
        if (t.size() == 2) {
            CHECK(t[0].element == FMT_DUE);   CHECK(t[0].maxChars == 0);  CHECK(t[0].alert);
            CHECK(t[1].element == FMT_LEFT);  CHECK(!t[1].alert);
        }
    }

    // サイズ指定（"@" に続く 50〜100 の百分率）の正常系
    {
        auto t = parseListFormat(L"{left@85!}");
        CHECK(t.size() == 1);
        if (t.size() == 1) {
            CHECK(t[0].element == FMT_LEFT);  CHECK(t[0].sizePct == 85);  CHECK(t[0].alert);
        }
    }
    {
        auto t = parseListFormat(L"{subject:40@90!}");
        CHECK(t.size() == 1);
        if (t.size() == 1) {
            CHECK(t[0].element == FMT_SUBJECT);
            CHECK(t[0].maxChars == 40);  CHECK(t[0].sizePct == 90);  CHECK(t[0].alert);
        }
    }
    {
        auto t = parseListFormat(L"{left@100}{left@50}");
        CHECK(t.size() == 2);
        if (t.size() == 2) {
            CHECK(t[0].sizePct == 100);  CHECK(!t[0].alert);
            CHECK(t[1].sizePct == 50);
        }
    }

    // 不正な長さ指定・サイズ指定・"!" の位置違いはトークン全体をリテラル原文として残す
    for (const wchar_t* bad : { L"{subject:0}", L"{subject:abc}", L"{subject:}", L"{subject:12345}",
                                L"{!}", L"{subject!:40}", L"{subject:!}",
                                L"{left@}", L"{left@49}", L"{left@101}", L"{left@abc}",
                                L"{left@1000}", L"{left@85:5}", L"{left!@85}" }) {
        auto t = parseListFormat(bad);
        CHECK(t.size() == 1);
        CHECK(t[0].element == FMT_LITERAL);
        CHECK_WSTR(t[0].literal, bad);
    }

    // 未知の要素名・閉じ括弧なしもリテラル原文
    {
        auto t = parseListFormat(L"{foo}");
        CHECK(t.size() == 1 && t[0].element == FMT_LITERAL);
        CHECK_WSTR(t[0].literal, L"{foo}");
    }
    {
        auto t = parseListFormat(L"{subject");
        CHECK(t.size() == 1 && t[0].element == FMT_LITERAL);
        CHECK_WSTR(t[0].literal, L"{subject");
    }

    // リテラルと要素の混在
    {
        auto t = parseListFormat(L"a{id}b");
        CHECK(t.size() == 3);
        if (t.size() == 3) {
            CHECK_WSTR(t[0].literal, L"a");
            CHECK(t[1].element == FMT_ID);
            CHECK_WSTR(t[2].literal, L"b");
        }
    }
}

// ==================== buildIssueLabel ====================

static void testBuildIssueLabel() {
    // 基準日は 2026-08-03（JST）固定。UTC 0:00 は JST 9:00 で同日
    const long long today     = dayOfUtc(2026, 8, 3);
    const int       todayYmd  = 20260803;

    auto makeRow = [] {
        ListRow row;
        row.id              = 12345;
        row.subject         = "テスト件名";
        row.projectName     = "サンプルプロジェクト";
        row.updater         = "山田";
        row.updaterFirst    = "太郎";
        row.author          = "山田";
        row.commenter       = "佐藤";
        row.dueDate        = "2026-07-28";
        row.updatedOn       = "2026-07-31T12:00:00Z";  // 基準日から 3 日前
        row.assignedToGroup = true;
        row.isBugTracker    = true;
        return row;
    };

    // 既定テンプレート：起票者/最後のコメント投稿者、末尾に残り日数（経過日数は含めない）
    g_currentConfig.listFormat = parseListFormat(LIST_FORMAT_DEFAULT);
    {
        auto row = makeRow();
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345🆙山田/佐藤  👥 [サンプルプ] 7/28 💥 テスト件名（6 日遅れ）");
        // コメントなし：区切りの "/" ごと消える
        row.commenter.clear();
        lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345🆙山田  👥 [サンプルプ] 7/28 💥 テスト件名（6 日遅れ）");
    }

    // 件名が "/" で終わり期日なし（末尾の {left} が空）：区切りの除去はリテラルにだけ効き、件名の末尾は残る
    {
        auto row = makeRow();
        row.subject = "ドキュメント整備 docs/";
        row.dueDate.clear();
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345🆙山田/佐藤  👥 [サンプルプ] 💥 ドキュメント整備 docs/");
    }

    // "!" 付き件名の直後の要素が空：件名の末尾を削らないため、範囲長が実テキストと一致する
    g_currentConfig.listFormat = parseListFormat(L"{subject!}{commenter}");
    {
        auto row = makeRow();
        row.subject = "docs/";
        row.commenter.clear();
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"docs/");
        CHECK(lbl.ranges.size() == 1);
        if (lbl.ranges.size() == 1) CHECK(lbl.ranges[0].len == lbl.text.size());
    }

    // 要素の値が開き括弧で終わり直後の要素が空：括弧対の除去はリテラルの開き括弧にだけ効き、値の末尾と閉じ括弧は残る
    // "@90" の範囲は値と同じ長さを保つ
    g_currentConfig.listFormat = parseListFormat(L"[{project:6@90}{due}]");
    {
        auto row = makeRow();
        row.projectName = "Alpha[旧]";  // :6 で "Alpha[" に切り詰める
        row.dueDate.clear();
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"[Alpha[]");
        CHECK(lbl.ranges.size() == 1);
        if (lbl.ranges.size() == 1) CHECK(lbl.ranges[0].offset == 1 && lbl.ranges[0].len == 6);
    }

    // 区切り "/" の除去で短くなった後も、リテラルの開き括弧なら括弧対ごと消える
    g_currentConfig.listFormat = parseListFormat(L"({author}/{commenter})");
    {
        auto row = makeRow();
        row.author.clear();
        row.commenter.clear();
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"");
    }

    // 入れ子の括弧対：内側を取り除いて外側が空を囲む形になれば、外側も取り除く
    for (const wchar_t* fmt : { L"[({author})]", L"[({author}){commenter}]" }) {
        g_currentConfig.listFormat = parseListFormat(fmt);
        auto row = makeRow();
        row.author.clear();
        row.commenter.clear();
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"");
    }

    // 既定から外した経過日数 {ago} も、書式に書けば表示する
    g_currentConfig.listFormat = parseListFormat(L"{subject}{ago@90}");
    {
        auto row = makeRow();
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"テスト件名（3 日前）");
    }

    // 以降は書式の仕組みの検査で、旧既定（最終更新者の姓・末尾に残り日数）の並びを使う（{new} は常に幅を持つため除く）
    static constexpr wchar_t LEGACY_FORMAT[] =
        L"#{id}  {lastname}  {group}[{project:5}] {due!} {bug}{subject:40!}{left@90!}";

    // 空要素を囲む括弧対は括弧ごと消える（登録先プロジェクト・旧形式ピンの {project} が空の行）
    g_currentConfig.listFormat = parseListFormat(LEGACY_FORMAT);
    {
        auto row = makeRow();
        row.projectName = "";
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345  山田  👥 7/28 💥 テスト件名（6 日遅れ）");
        row.assignedToGroup = false;
        lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345  山田  7/28 💥 テスト件名（6 日遅れ）");
    }
    g_currentConfig.listFormat = parseListFormat(L"#{id} ({lastname}) {subject}");
    {
        auto row = makeRow();
        row.updater = "";
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345 テスト件名");
        row.updater = "山田";
        lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345 (山田) テスト件名");
    }

    // 全要素あり＋旧既定テンプレート：従来の固定並びと一致すること
    g_currentConfig.listFormat = parseListFormat(LEGACY_FORMAT);
    {
        auto row = makeRow();
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345  山田  👥 [サンプルプ] 7/28 💥 テスト件名（6 日遅れ）");
        // ranges は期日（半太字・"!" で期限切れ赤）、💥（赤、末尾空白を含まない）、
        // 件名（"!" で期限切れは半太字の赤）、{left}（"!" で期限切れは半太字の赤、90% 縮小）の
        // 4 件で昇順
        CHECK(lbl.ranges.size() == 4);
        if (lbl.ranges.size() == 4) {
            CHECK(lbl.ranges[0].offset == 23);  // "#12345  山田  👥 [サンプルプ] " の直後
            CHECK(lbl.ranges[0].len == 4);      // "7/28"
            CHECK(lbl.ranges[0].bold);
            CHECK(!lbl.ranges[0].keepColor);    // 期限切れ（7/28 ≦ 8/3）は赤
            CHECK(lbl.ranges[0].sizePct == 100);
            CHECK(lbl.ranges[1].offset == 28);  // "7/28 " の直後
            CHECK(lbl.ranges[1].len == 2);      // 💥（サロゲートペア）
            CHECK(lbl.ranges[1].color == ALERT_TEXT_COLOR);
            CHECK(lbl.ranges[1].sizePct == 100);
            CHECK(lbl.ranges[2].offset == 31);  // "💥 " の直後
            CHECK(lbl.ranges[2].len == 5);      // "テスト件名"
            CHECK(lbl.ranges[2].bold);
            CHECK(!lbl.ranges[2].keepColor);
            CHECK(lbl.ranges[2].color == ALERT_TEXT_COLOR);
            CHECK(lbl.ranges[2].sizePct == 100);
            CHECK(lbl.ranges[3].offset == 36);  // "テスト件名" の直後
            CHECK(lbl.ranges[3].len == 7);      // "（6 日遅れ）"
            CHECK(lbl.ranges[3].bold);
            CHECK(!lbl.ranges[3].keepColor);
            CHECK(lbl.ranges[3].color == ALERT_TEXT_COLOR);
            CHECK(lbl.ranges[3].sizePct == 90);
            CHECK(lbl.ranges[0].offset < lbl.ranges[1].offset);
            CHECK(lbl.ranges[1].offset < lbl.ranges[2].offset);
            CHECK(lbl.ranges[2].offset < lbl.ranges[3].offset);
        }
    }

    // {new}：既定テンプレートで番号の直後に空白なしで入る。✨ は金色、🆙 は青、マーカーなしは透明の 🆙
    g_currentConfig.listFormat = parseListFormat(LIST_FORMAT_DEFAULT);
    {
        auto row = makeRow();
        row.newMark = NewMark::Created;
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345✨山田/佐藤  👥 [サンプルプ] 7/28 💥 テスト件名（6 日遅れ）");
        CHECK(lbl.ranges.size() == 5);
        if (lbl.ranges.size() == 5) {
            CHECK(lbl.ranges[0].offset == 6);   // ✨（BMP の 1 コードユニット）
            CHECK(lbl.ranges[0].len == 1);
            CHECK(lbl.ranges[0].color == NEW_MARK_COLOR);
            CHECK(!lbl.ranges[0].keepColor);
            CHECK(!lbl.ranges[0].invisible);
            CHECK(lbl.ranges[1].offset == 25);  // 期日
        }
    }
    {
        auto row = makeRow();
        row.newMark = NewMark::Updated;
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345🆙山田/佐藤  👥 [サンプルプ] 7/28 💥 テスト件名（6 日遅れ）");
        CHECK(lbl.ranges.size() == 5);
        if (lbl.ranges.size() == 5) {
            CHECK(lbl.ranges[0].offset == 6);   // 🆙（サロゲートペア）
            CHECK(lbl.ranges[0].len == 2);
            CHECK(lbl.ranges[0].color == UPDATED_MARK_COLOR);
            CHECK(!lbl.ranges[0].keepColor);
            CHECK(!lbl.ranges[0].invisible);
            CHECK(lbl.ranges[1].offset == 26);  // 期日。🆙 は ✨ より 1 コードユニット長い
        }
    }
    {
        auto row = makeRow();  // newMark は None
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK(lbl.ranges.size() == 5);
        if (lbl.ranges.size() == 5) {
            CHECK(lbl.ranges[0].offset == 6);   // 透明の 🆙
            CHECK(lbl.ranges[0].len == 2);
            CHECK(lbl.ranges[0].invisible);
        }
    }
    g_currentConfig.listFormat = parseListFormat(LEGACY_FORMAT);

    // 期日なし：前後のリテラル空白が詰まる
    {
        auto row = makeRow();
        row.dueDate.clear();
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345  山田  👥 [サンプルプ] 💥 テスト件名");
        CHECK(lbl.ranges.size() == 1);  // 💥 のみ。期限切れでないため件名は赤にならない
    }

    // 更新者空：番号の後の空白が二重にならない
    {
        auto row = makeRow();
        row.updater.clear();
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345  👥 [サンプルプ] 7/28 💥 テスト件名（6 日遅れ）");
    }

    // 期日が未来：半太字のまま色は据え置き（keepColor）
    {
        auto row = makeRow();
        row.dueDate = "2026-08-04";
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"#12345  山田  👥 [サンプルプ] 8/4 💥 テスト件名（1 日前）");
        // {left} は期限切れでないため色とウェイトを据え置き、縮小だけの範囲を持つ
        CHECK(lbl.ranges.size() == 3);
        if (lbl.ranges.size() == 3) {
            CHECK(lbl.ranges[0].bold);
            CHECK(lbl.ranges[0].keepColor);
            CHECK(!lbl.ranges[2].bold);
            CHECK(lbl.ranges[2].keepColor);
            CHECK(lbl.ranges[2].sizePct == 90);
        }
    }

    // 件名の切り詰め：{subject:5} で 5 文字＋「…」
    g_currentConfig.listFormat = parseListFormat(L"{subject:5}");
    {
        auto row = makeRow();
        row.subject = "あいうえおかきく";
        auto lbl = buildIssueLabel(row, makeDueDateView("", todayYmd), today);
        CHECK_WSTR(lbl.text, L"あいうえお…");
    }

    // 期限切れ＋件名の切り詰め："!" なしの期日は期限切れでも色据え置き、
    // "!" 付き件名の範囲長は「…」を含む切り詰め後の長さ
    g_currentConfig.listFormat = parseListFormat(L"{due} {subject:5!}");
    {
        auto row = makeRow();
        row.subject = "あいうえおかきく";
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), today);
        CHECK_WSTR(lbl.text, L"7/28 あいうえお…");
        CHECK(lbl.ranges.size() == 2);
        if (lbl.ranges.size() == 2) {
            CHECK(lbl.ranges[0].keepColor);
            CHECK(lbl.ranges[1].offset == 5);  // "7/28 " の直後
            CHECK(lbl.ranges[1].len == 6);     // "あいうえお…"
            CHECK(lbl.ranges[1].bold);
            CHECK(!lbl.ranges[1].keepColor);
        }
    }

    // 行末のリテラル空白は残らない。（{id} は番号のみで「#」はリテラル側の責務）
    g_currentConfig.listFormat = parseListFormat(L"{id} ");
    {
        auto row = makeRow();
        auto lbl = buildIssueLabel(row, makeDueDateView("", todayYmd), today);
        CHECK_WSTR(lbl.text, L"12345");
    }

    // {firstname}：姓名の分離表示
    g_currentConfig.listFormat = parseListFormat(L"{lastname}{firstname}");
    {
        auto row = makeRow();
        auto lbl = buildIssueLabel(row, makeDueDateView("", todayYmd), today);
        CHECK_WSTR(lbl.text, L"山田太郎");
    }

    // 後始末：既定テンプレートへ戻す（他テストへの影響防止）
    g_currentConfig.listFormat = parseListFormat(LIST_FORMAT_DEFAULT);
}

// ==================== makeUpdatedAgoText ====================

static void testMakeUpdatedAgoText() {
    const long long today = dayOfUtc(2026, 8, 3);  // JST 2026-08-03

    // 同日と JST 日境界（UTC 15:00 = JST 翌日 0:00）
    CHECK_WSTR(makeUpdatedAgoText("2026-08-03T00:00:00Z", today), L"（今日）");
    CHECK_WSTR(makeUpdatedAgoText("2026-08-02T15:00:00Z", today), L"（今日）");
    CHECK_WSTR(makeUpdatedAgoText("2026-08-02T14:59:59Z", today), L"（昨日）");

    // 日数表示と未来の丸め
    CHECK_WSTR(makeUpdatedAgoText("2026-07-31T12:00:00Z", today), L"（3 日前）");
    CHECK_WSTR(makeUpdatedAgoText("2026-08-04T00:00:00Z", today), L"（今日）");

    // 解釈不能は空（何も表示しない）
    CHECK_WSTR(makeUpdatedAgoText("", today), L"");
    CHECK_WSTR(makeUpdatedAgoText("garbage", today), L"");
    CHECK_WSTR(makeUpdatedAgoText("2026-02-31T00:00:00Z", today), L"");  // 実在しない日付
}

// ==================== makeDueLeftText ====================

static void testMakeDueLeftText() {
    const long long today = dayOfUtc(2026, 8, 3);  // JST 2026-08-03

    // 当日・未来・過去
    CHECK_WSTR(makeDueLeftText("2026-08-03", today), L"（今日中）");
    CHECK_WSTR(makeDueLeftText("2026-08-04", today), L"（1 日前）");
    CHECK_WSTR(makeDueLeftText("2026-08-02", today), L"（1 日遅れ）");
    CHECK_WSTR(makeDueLeftText("2026-07-28", today), L"（6 日遅れ）");

    // 月・年またぎも日付差で数える
    CHECK_WSTR(makeDueLeftText("2026-09-01", today), L"（29 日前）");
    CHECK_WSTR(makeDueLeftText("2025-08-03", today), L"（365 日遅れ）");

    // 期限なし・解釈不能は空（何も表示しない）
    CHECK_WSTR(makeDueLeftText("", today), L"");
    CHECK_WSTR(makeDueLeftText("abc", today), L"");
    CHECK_WSTR(makeDueLeftText("2026-02-31", today), L"");  // 実在しない日付
}

// ==================== makeDueDateView ====================

static void testMakeDueDateView() {
    const int todayYmd = 20260803;

    // 今年は月日のみ、期限切れは当日を含む
    {
        auto v = makeDueDateView("2026-07-28", todayYmd);
        CHECK_WSTR(v.text, L"7/28");
        CHECK(v.overdue);
    }
    {
        auto v = makeDueDateView("2026-08-03", todayYmd);
        CHECK(v.overdue);  // 当日は期限切れ扱い
    }
    {
        auto v = makeDueDateView("2026-08-04", todayYmd);
        CHECK_WSTR(v.text, L"8/4");
        CHECK(!v.overdue);
    }

    // 他年は年付き
    CHECK_WSTR(makeDueDateView("2025-06-30", todayYmd).text, L"2025/6/30");

    // 解釈不能は空
    CHECK_WSTR(makeDueDateView("", todayYmd).text, L"");
    CHECK_WSTR(makeDueDateView("abc", todayYmd).text, L"");
}

// ==================== jstDaySerial ====================

static void testJstDaySerial() {
    // UTC 15:00 が JST の日境界（+9 時間で翌日 0:00）
    CHECK(dayOfUtc(2026, 8, 2, 14, 59, 59) + 1 == dayOfUtc(2026, 8, 2, 15, 0, 0));
    CHECK(dayOfUtc(2026, 8, 2, 15, 0, 0) == dayOfUtc(2026, 8, 3, 0, 0, 0));
    // 月またぎの差もカレンダー日数どおり
    CHECK(dayOfUtc(2026, 8, 1) - dayOfUtc(2026, 7, 31) == 1);
}

// ==================== truncateText ====================

static void testTruncateText() {
    CHECK_WSTR(truncateText(L"abc", 3), L"abc");           // ちょうどは切らない
    CHECK_WSTR(truncateText(L"ab", 3), L"ab");             // 未満は素通し
    CHECK_WSTR(truncateText(L"abcd", 3), L"abc…");         // 超過は切り詰め＋…
    CHECK_WSTR(truncateText(L"abcd", 3, false), L"abc");   // ellipsis=false は…なし

    // サロゲートペア（😀 = 2 コードユニット）の途中で切らない
    std::wstring s = L"ab\U0001F600cd";  // a b 😀(2) c d = 6 units
    CHECK_WSTR(truncateText(s, 3), L"ab…");     // 上位サロゲート終わりは 1 つ手前で切る
    CHECK_WSTR(truncateText(L"\U0001F600 ", 1, false), L"\U0001F600");  // 先頭のペアは上限 1 でも残す
    CHECK_WSTR(truncateText(L"\U0001F600", 1), L"\U0001F600");          // 残した結果が全文なら「…」を付けない
    CHECK_WSTR(truncateText(s, 4), L"ab\U0001F600…");
}

// ==================== matchWildcard ====================

static void testMatchWildcard() {
    CHECK(matchWildcard("abc", "abc"));
    CHECK(matchWildcard("abc", "a*"));
    CHECK(matchWildcard("abc", "*c"));
    CHECK(matchWildcard("abc", "*b*"));
    CHECK(matchWildcard("abc", "*"));
    CHECK(!matchWildcard("abc", "x*"));
    CHECK(!matchWildcard("abc", ""));
    CHECK(matchWildcard("", "*"));
    // UTF-8 マルチバイト（`*` は継続バイトに現れないため文字境界を跨がない）
    CHECK(matchWildcard("重大バグ修正", "*バグ*"));
    CHECK(!matchWildcard("機能追加", "*バグ*"));
}

// ==================== parseVersion / isNewerVersion ====================

static void testVersionCompare() {
    // 出力引数は検査ごとにリセットする。（前の検査の書き込みが残ると恒真になり回帰を見逃す）
    int ma = 0, mi = 0, pa = 0;
    CHECK(parseVersion(L"v2.7.4", ma, mi, pa) && ma == 2 && mi == 7 && pa == 4);
    ma = mi = pa = 0;
    CHECK(parseVersion(L"2.7.4-dirty", ma, mi, pa) && ma == 2 && mi == 7 && pa == 4);
    ma = mi = pa = 0;
    CHECK(parseVersion(L"2.7.4-5-gABC", ma, mi, pa) && ma == 2 && mi == 7 && pa == 4);
    CHECK(!parseVersion(L"abc", ma, mi, pa));

    CHECK(isNewerVersion(L"v2.0.0", L"v1.9.9"));
    CHECK(isNewerVersion(L"v1.10.0", L"v1.9.0"));
    CHECK(isNewerVersion(L"v1.0.10", L"v1.0.9"));
    CHECK(!isNewerVersion(L"v1.0.0", L"v1.0.0"));
    CHECK(!isNewerVersion(L"v1.9.9", L"v2.0.0"));
    CHECK(!isNewerVersion(L"abc", L"v1.0.0"));  // 解釈不能は「新しくない」へ倒す
}

// ==================== escapeXml / isHttpUrl / normalizeSpaces ====================

static void testEscapeXml() {
    CHECK_WSTR(escapeXml(L"a&b<c>d\"e"), L"a&amp;b&lt;c&gt;d&quot;e");
    CHECK_WSTR(escapeXml(L"plain"), L"plain");
    // XML 1.0 禁止文字の除去。C0 制御文字は tab・LF・CR を残し、非文字 U+FFFE・U+FFFF は落とす
    CHECK_WSTR(escapeXml(L"a\x01" L"b\t\n\r"), L"ab\t\n\r");
    CHECK_WSTR(escapeXml(L"a\xFFFE" L"b\xFFFF" L"c"), L"abc");
}

static void testIsHttpUrl() {
    CHECK(isHttpUrl(L"https://example.com"));
    CHECK(isHttpUrl(L"http://example.com"));
    CHECK(!isHttpUrl(L"ftp://example.com"));
    CHECK(!isHttpUrl(L""));
    CHECK(!isHttpUrl(L"example.com"));
    CHECK(!isHttpUrl(L"HTTPS://example.com"));  // 大文字スキームは不許可（starts_with は大小区別）
}

static void testNormalizeSpaces() {
    CHECK(normalizeSpaces("あ\xE3\x80\x80い") == "あ い");
    CHECK(normalizeSpaces("あ\xE3\x80\x80\xE3\x80\x80い") == "あ  い");
    CHECK(normalizeSpaces("\xE3\x80\x80" "ab" "\xE3\x80\x80") == " ab ");
    CHECK(normalizeSpaces("no wide") == "no wide");
}

// ==================== toWide / wideToUtf8 ====================

static void testStringConversion() {
    // 往復変換（ASCII・日本語・サロゲートペア）
    CHECK_WSTR(toWide("abc"), L"abc");
    CHECK(wideToUtf8(L"abc") == "abc");
    CHECK_WSTR(toWide(wideToUtf8(L"日本語テスト")), L"日本語テスト");
    CHECK_WSTR(toWide(wideToUtf8(L"a\U0001F600b")), L"a\U0001F600b");

    // 空入力は空を返す
    CHECK(toWide("").empty());
    CHECK(wideToUtf8(L"").empty());

    // 不正な UTF-8 バイト列でもクラッシュ・巨大確保せず安全に返る。
    // （CP_UTF8 の既定動作では不正シーケンスは U+FFFD に置換される。
    // 変換 API が 0 を返す環境・入力でも n - 1 のアンダーフローで落ちないことが契約）
    std::string broken = "\xFF\xFE\x80";
    auto w = toWide(broken);
    CHECK(w.size() <= broken.size());
}

// ==================== issuesFilterQuery / trackedQueryIds / queryUrl ====================

static void testIssuesFilterQuery() {
    CHECK_WSTR(issuesFilterQuery(12), L"query_id=12");
    // フォールバックモード：me は Redmine がサーバ側で自分＋所属グループに展開する
    CHECK_WSTR(issuesFilterQuery(FALLBACK_QUERY_ID), L"assigned_to_id=me");
}

static void testTrackedQueryIds() {
    Config cfg;
    cfg.queryIds = {12, 34};
    CHECK(trackedQueryIds(cfg) == (std::vector<int>{12, 34}));
    // 省略時は擬似クエリ 1 件
    cfg.queryIds.clear();
    CHECK(trackedQueryIds(cfg) == (std::vector<int>{FALLBACK_QUERY_ID}));
}

static void testQueryUrl() {
    Config cfg;
    cfg.redmineUrl = L"https://r.example";
    cfg.queryIds = {12, 34};
    CHECK_WSTR(queryUrl(cfg), L"https://r.example/issues?query_id=12");
    // フォールバックモードは担当フィルタ付き一覧
    cfg.queryIds.clear();
    CHECK_WSTR(queryUrl(cfg), L"https://r.example/issues?set_filter=1&assigned_to_id=me");
}

// ==================== passesVersionFilter ====================

static void testPassesVersionFilter() {
    Issue is;
    is.hasFixedVersion = false;
    is.dueDate.clear();
    is.hasVersionField = true;

    // フィルタ OFF は常に通す
    g_excludeNoVersion.store(false);
    CHECK(passesVersionFilter(is));

    // フィルタ ON：バージョンなし・期日なし・欄ありは弾く
    g_excludeNoVersion.store(true);
    CHECK(!passesVersionFilter(is));

    // バージョンあり・期日あり・欄なしのいずれかで通す
    is.hasFixedVersion = true;
    CHECK(passesVersionFilter(is));
    is.hasFixedVersion = false;
    is.dueDate = "2026-08-03";
    CHECK(passesVersionFilter(is));
    is.dueDate.clear();
    is.hasVersionField = false;
    CHECK(passesVersionFilter(is));

    // 後始末（他テストへの影響防止）
    g_excludeNoVersion.store(false);
}

// ==================== selectNotifyTargets ====================

// 通知対象選定の検証用に前回状態を組み立てる（baseline 確立済み・クエリ 1 追跡）
static PollState makePrevState() {
    PollState prev;
    prev.baseline     = true;
    prev.knownQueries = {1};
    prev.polledOn     = "2026-08-01T00:00:00Z";
    return prev;
}

// 検証用チケットを組み立てる（クエリ 1 所属・prev.polledOn より新しい更新）
static Issue makeIssue(int id, const std::string& updatedOn = "2026-08-02T00:00:00Z") {
    Issue is;
    is.id        = id;
    is.updatedOn = updatedOn;
    is.queryIds  = {1};
    return is;
}

static void testSelectNotifyTargets() {
    const int ME = 5;

    // 新規流入は New として通知し、直近更新の更新者名を添える
    {
        auto prev = makePrevState();
        auto is   = makeIssue(101);
        is.updaterId   = 9;
        is.updaterName = "山田太郎";
        // NotifyTarget::issue は渡した vector 内を指すため、一時 vector を渡すと
        // 戻り値のポインタが即座にダングリングになる。必ず名前付きローカルで渡す（以下同様）
        std::vector<Issue> issues{is};
        auto r = selectNotifyTargets(issues, prev, true, ME);
        CHECK(r && r->size() == 1);
        CHECK((*r)[0].kind == NotifyKind::New);
        CHECK((*r)[0].updaterName == "山田太郎");
    }
    // 時間経過による流入（prev.polledOn より古い更新）は起票者名を出す
    {
        auto prev = makePrevState();
        auto is   = makeIssue(102, "2026-07-01T00:00:00Z");
        is.authorName  = "起票者";
        is.updaterName = "更新者";
        std::vector<Issue> issues{is};
        auto r = selectNotifyTargets(issues, prev, true, ME);
        CHECK(r && r->size() == 1 && (*r)[0].updaterName == "起票者");
    }
    // 自分の起票・自分の直近更新による流入・自分による既知チケットの更新は抑止し、
    // 抑止件数を mutedOwn に書き戻す。抑止 OFF なら通知して抑止件数は 0
    {
        auto prev = makePrevState();
        prev.issues[112] = {"2026-08-01T12:00:00Z", {1}, true};
        auto mine = makeIssue(103);
        mine.authorId = ME;
        auto updatedByMe = makeIssue(104);
        updatedByMe.updaterId = ME;
        auto knownUpdatedByMe = makeIssue(112, "2026-08-02T00:00:00Z");
        knownUpdatedByMe.updaterId = ME;
        std::vector<Issue> issues{mine, updatedByMe, knownUpdatedByMe};
        int muted = -1;
        auto r = selectNotifyTargets(issues, prev, true, ME, {}, &muted);
        CHECK(r && r->empty());
        CHECK(muted == 3);
        r = selectNotifyTargets(issues, prev, false, ME, {}, &muted);
        CHECK(r && r->size() == 3);
        CHECK(muted == 0);
    }
    // 取得開始と同じ秒の更新（updatedOn == prev.polledOn）は「前回以降の更新」に含める。
    // 自分の更新なら抑止し、他人の更新なら更新者名を添えて通知する
    {
        auto prev = makePrevState();
        auto is   = makeIssue(113, prev.polledOn);
        is.updaterId   = ME;
        is.updaterName = "自分";
        std::vector<Issue> issues{is};
        int muted = -1;
        auto r = selectNotifyTargets(issues, prev, true, ME, {}, &muted);
        CHECK(r && r->empty());
        CHECK(muted == 1);
        is.updaterId   = 9;
        is.updaterName = "更新者";
        issues = {is};
        r = selectNotifyTargets(issues, prev, true, ME, {}, &muted);
        CHECK(r && r->size() == 1 && (*r)[0].updaterName == "更新者");
        CHECK(muted == 0);
    }
    // 自分の起票の流入は、直近の更新者が他人なら通知する。更新者が不明・更新が前回より古いなら抑止する
    {
        auto prev = makePrevState();
        auto is   = makeIssue(114);
        is.authorId    = ME;
        is.updaterId   = 9;
        is.updaterName = "更新者";
        std::vector<Issue> issues{is};
        int muted = -1;
        auto r = selectNotifyTargets(issues, prev, true, ME, {}, &muted);
        CHECK(r && r->size() == 1 && (*r)[0].updaterName == "更新者");
        CHECK(muted == 0);
        is.updaterId = 0;
        issues = {is};
        r = selectNotifyTargets(issues, prev, true, ME, {}, &muted);
        CHECK(r && r->empty());
        CHECK(muted == 1);
        is.updaterId = 9;
        is.updatedOn = "2026-07-01T00:00:00Z";
        issues = {is};
        r = selectNotifyTargets(issues, prev, true, ME, {}, &muted);
        CHECK(r && r->empty());
        CHECK(muted == 1);
    }
    // 最後の更新が自分でも、未返信の他人の主要変更があれば、その投稿者名で通知する。（既知・新規流入・自分の起票）
    {
        auto prev = makePrevState();
        prev.issues[115] = {"2026-08-01T12:00:00Z", {1}, true};
        auto known  = makeIssue(115);
        auto inflow = makeIssue(116);
        auto mine   = makeIssue(117);
        mine.authorId = ME;
        std::vector<Issue> issues{known, inflow, mine};
        for (auto& is : issues) {
            is.updaterId        = ME;
            is.updaterName      = "自分";
            is.otherChangerId   = 9;
            is.otherChangerName = "他人";
        }
        int muted = -1;
        auto r = selectNotifyTargets(issues, prev, true, ME, {}, &muted);
        CHECK(r && r->size() == 3);
        CHECK(muted == 0);
        for (const auto& t : *r) CHECK(t.updaterName == "他人");
        // 抑止 OFF なら、最終更新者（自分）の名前のまま通知する
        r = selectNotifyTargets(issues, prev, false, ME, {}, &muted);
        CHECK(r && r->size() == 3 && (*r)[0].updaterName == "自分");
    }
    // 前回追跡していないクエリだけに属する新規は黙って採用する（通知せず、自分の起票・更新でも抑止件数に数えない）
    {
        auto prev = makePrevState();
        auto others = makeIssue(105);
        auto mine   = makeIssue(118);
        mine.authorId = ME;
        auto updatedByMe = makeIssue(119);
        updatedByMe.updaterId = ME;
        std::vector<Issue> issues{others, mine, updatedByMe};
        for (auto& is : issues) is.queryIds = {2};
        int muted = -1;
        auto r = selectNotifyTargets(issues, prev, true, ME, {}, &muted);
        CHECK(r && r->empty());
        CHECK(muted == 0);
    }
    // 既知チケット：updated_on の進行は Updated、変化なしは通知なし
    {
        auto prev = makePrevState();
        prev.issues[106] = {"2026-08-01T12:00:00Z", {1}, true};
        auto moved  = makeIssue(106, "2026-08-02T00:00:00Z");
        moved.updaterName = "更新者";
        auto stable = makeIssue(106, "2026-08-01T12:00:00Z");
        std::vector<Issue> movedIssues{moved};
        auto r = selectNotifyTargets(movedIssues, prev, true, ME);
        CHECK(r && r->size() == 1);
        CHECK((*r)[0].kind == NotifyKind::Updated);
        CHECK((*r)[0].updaterName == "更新者");
        std::vector<Issue> stableIssues{stable};
        r = selectNotifyTargets(stableIssues, prev, true, ME);
        CHECK(r && r->empty());
    }
    // 既知チケットの新クエリ流入は QueryEntered（更新者名なし）。未追跡クエリへの流入は対象外
    {
        auto prev = makePrevState();
        prev.knownQueries = {1, 2};
        prev.issues[107]  = {"2026-08-01T12:00:00Z", {1}, true};
        auto entered = makeIssue(107, "2026-08-01T12:00:00Z");
        entered.queryIds = {1, 2};
        std::vector<Issue> issues{entered};
        auto r = selectNotifyTargets(issues, prev, true, ME);
        CHECK(r && r->size() == 1);
        CHECK((*r)[0].kind == NotifyKind::QueryEntered);
        CHECK((*r)[0].updaterName.empty());
        entered.queryIds = {1, 3};  // クエリ 3 は前回未追跡
        issues = {entered};
        r = selectNotifyTargets(issues, prev, true, ME);
        CHECK(r && r->empty());
    }
    // v1 移行（knownQueries 空）：新規は通知側に倒す
    {
        auto prev = makePrevState();
        prev.knownQueries.clear();
        std::vector<Issue> issues{makeIssue(108)};
        auto r = selectNotifyTargets(issues, prev, true, ME);
        CHECK(r && r->size() == 1 && (*r)[0].kind == NotifyKind::New);
    }
    // 非表示チケットは新規・更新とも通知しない（非表示でないチケットは通知する）
    {
        auto prev = makePrevState();
        prev.issues[110] = {"2026-08-01T12:00:00Z", {1}, true};
        std::vector<Issue> issues{makeIssue(109), makeIssue(110, "2026-08-02T00:00:00Z")};
        std::unordered_set<int> hidden{109, 110};
        auto r = selectNotifyTargets(issues, prev, true, ME, hidden);
        CHECK(r && r->empty());
        r = selectNotifyTargets(issues, prev, true, ME, {111});
        CHECK(r && r->size() == 2);
    }
}

// ==================== buildListRows（非表示チケット） ====================

static void testBuildListRowsHidden() {
    // 検証用の共有状態を組み立てる（フィルタは全て OFF・limit は十分大きく）
    auto setup = [](std::initializer_list<int> issueIds, std::initializer_list<int> hiddenIds) {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_issues.clear();
        for (int id : issueIds) {
            Issue is;
            is.id        = id;
            is.updatedOn = "2026-08-0" + std::to_string(id % 9 + 1) + "T00:00:00Z";
            g_issues.push_back(is);
        }
        g_pins.clear();
        g_unreadIds = {issueIds.begin(), issueIds.end()};
        g_hiddenIds = {hiddenIds.begin(), hiddenIds.end()};
    };
    int savedLimit = g_currentConfig.listLimit;
    g_currentConfig.listLimit = 10;

    // トグル OFF：非表示行も hidden フラグ付きで出るが、件数・未読には数えない
    {
        setup({1, 2, 3}, {2});
        g_excludeHidden.store(false);
        int visible = 0;
        auto rows = buildListRows(visible);
        CHECK(rows.size() == 3);
        CHECK(visible == 2);
        int hiddenRows = 0, unreadRows = 0;
        for (const auto& r : rows) {
            if (r.hidden) ++hiddenRows;
            if (r.unread) ++unreadRows;
        }
        CHECK(hiddenRows == 1);
        CHECK(unreadRows == 2);  // 非表示行の未読は数えない
    }
    // トグル ON：非表示行は行ごと出ない（件数は OFF と変わらない）
    {
        setup({1, 2, 3}, {2});
        g_excludeHidden.store(true);
        int visible = 0;
        auto rows = buildListRows(visible);
        CHECK(rows.size() == 2);
        CHECK(visible == 2);
        for (const auto& r : rows) CHECK(r.id != 2);
    }
    // 非表示行は list_limit の予算を消費しない（通常行は常に limit 件見える）
    {
        setup({1, 2, 3, 4}, {2});
        g_excludeHidden.store(false);
        g_currentConfig.listLimit = 3;
        int visible = 0;
        auto rows = buildListRows(visible);
        CHECK(rows.size() == 4);  // 通常 3 行＋非表示 1 行
        CHECK(visible == 3);
        g_currentConfig.listLimit = 10;
    }

    // 後始末（他テストへの影響防止）
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_issues.clear();
        g_unreadIds.clear();
        g_hiddenIds.clear();
    }
    g_excludeHidden.store(false);
    g_currentConfig.listLimit = savedLimit;
}

// LIST_ROW_MAX の打ち切り（ピン込みで 50 行を超えない。バッジの計数と一覧が同じ集合を見る。
// 超過分はピンから落とし、list_limit 内の通常行は残す）
static void testBuildListRowsRowMax() {
    int savedLimit = g_currentConfig.listLimit;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_issues.clear();
        g_pins.clear();
        g_unreadIds.clear();
        g_hiddenIds.clear();
        for (int id = 1; id <= 30; ++id) {
            Issue is;
            is.id        = id;
            is.updatedOn = "2026-08-01T00:00:" + std::string(id < 10 ? "0" : "") + std::to_string(id) + "Z";
            g_issues.push_back(is);
        }
        for (int id = 101; id <= 130; ++id) {
            PinEntry p;
            p.id        = id;
            // 通常行より新しくして並べ替えで上位に置く。（末尾一律の打ち切りだと通常行が落ちる配置）
            p.updatedOn = "2026-09-01T00:00:00Z";
            g_pins.push_back(p);
        }
    }
    g_currentConfig.listLimit = 25;
    g_excludeHidden.store(false);
    int visible = 0;
    auto rows = buildListRows(visible);
    CHECK(rows.size() == LIST_ROW_MAX);  // 通常 25 ＋ピン 30 = 55 を 50 へ打ち切る
    CHECK(visible == 30);                // 未処理件数は打ち切りの影響を受けない
    int normalRows = 0, pinnedRows = 0;
    for (const auto& r : rows) {
        if (r.pinned) ++pinnedRows;
        else ++normalRows;
    }
    CHECK(normalRows == 25);  // list_limit 内の通常行はすべて残る（超過 5 件はピンから落ちる）
    CHECK(pinnedRows == 25);
    CHECK(rows.front().pinned);   // 残す行の並び順は保つ（ピンが上位、通常行が下位のまま）
    CHECK(!rows.back().pinned);

    // 後始末（他テストへの影響防止）
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_issues.clear();
        g_pins.clear();
    }
    g_currentConfig.listLimit = savedLimit;
}

// ==================== buildListRows（並び順） ====================

// 4 方式の並べ替えとタイブレーク。優先度順は順位表の有無で経路が変わる
static void testBuildListRowsSort() {
    auto mk = [](int id, const char* updated, const char* created, const char* due, int prio) {
        Issue is;
        is.id = id; is.updatedOn = updated; is.createdOn = created; is.dueDate = due; is.priorityId = prio;
        return is;
    };
    auto ids = [](const std::vector<ListRow>& rows) {
        std::vector<int> v;
        for (const auto& r : rows) v.push_back(r.id);
        return v;
    };
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_issues = {mk(1, "2026-08-03T00:00:00Z", "2026-07-01T00:00:00Z", "2026-09-10", 2),
                    mk(2, "2026-08-01T00:00:00Z", "2026-07-03T00:00:00Z", "2026-09-05", 4),
                    mk(3, "2026-08-02T00:00:00Z", "2026-07-03T00:00:00Z", "",           4),
                    mk(4, "2026-08-04T00:00:00Z", "2026-07-02T00:00:00Z", "2026-09-01", 1)};
        g_pins.clear(); g_unreadIds.clear(); g_hiddenIds.clear(); g_priorityPositions.clear();
    }
    int savedLimit = g_currentConfig.listLimit;
    int savedSort  = g_listSort.load();
    g_currentConfig.listLimit = 10;
    g_excludeHidden.store(false);
    int visible = 0;
    using V = std::vector<int>;

    g_listSort.store(static_cast<int>(ListSort::Updated));
    CHECK((ids(buildListRows(visible)) == V{4, 1, 3, 2}));            // 更新日降順
    g_listSort.store(99);
    CHECK((ids(buildListRows(visible)) == V{4, 1, 3, 2}));            // 範囲外は更新日順
    g_listSort.store(static_cast<int>(ListSort::Due));
    CHECK((ids(buildListRows(visible)) == V{4, 2, 1, 3}));            // 期日昇順、期日なし末尾
    g_listSort.store(static_cast<int>(ListSort::Created));
    CHECK((ids(buildListRows(visible)) == V{2, 3, 4, 1}));            // 作成日降順。2・3 同日は期日順で 2 が先
    g_listSort.store(static_cast<int>(ListSort::Priority));
    CHECK((ids(buildListRows(visible)) == V{2, 3, 1, 4}));            // 順位表なし：priority id 降順、同順位は期日順
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_priorityPositions = {{1, 30}, {2, 20}};                   // id 4 は未知 → 順位 4 に縮退
    }
    CHECK((ids(buildListRows(visible)) == V{4, 1, 2, 3}));            // 順位表あり：30 > 20 > 4（2・3 は期日順）

    // 後始末（他テストへの影響防止）
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_issues.clear();
        g_priorityPositions.clear();
    }
    g_listSort.store(savedSort);
    g_currentConfig.listLimit = savedLimit;
}

// 優先度順（期日考慮）：期日が当日以前の行を「最上位の 1 つ下」へ繰り上げる
// 期日は実行日の JST 当日からの相対で作る。（固定日付だと日が経つと全件が期限切れになる）
static void testBuildListRowsSortPriorityDue() {
    const int today = todayJstYmd();
    auto due = [today](int days) { return ymdToIsoDate(addDaysYmd(today, days)); };
    auto mk = [](int id, const std::string& dueDate, int prio) {
        Issue is;
        is.id = id; is.updatedOn = "2026-08-01T00:00:00Z"; is.dueDate = dueDate; is.priorityId = prio;
        return is;
    };
    auto ids = [](const std::vector<ListRow>& rows) {
        std::vector<int> v;
        for (const auto& r : rows) v.push_back(r.id);
        return v;
    };
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        // 低め 1 ／通常 2 ／高め 3 ／急いで 4 ／今すぐ 5（順位昇順）
        g_priorities.clear();
        g_priorityPositions.clear();
        for (int i = 1; i <= 5; ++i) {
            g_priorities.push_back({.id = i, .name = "p" + std::to_string(i), .position = i});
            g_priorityPositions[i] = i;
        }
        g_issues = {mk(1, due(-1), 1),    // 低め・期限切れ → 急いで（4）へ繰り上げ
                    mk(2, "",      3),    // 高め・期日なし
                    mk(3, due(5),  5),    // 今すぐ・期日先
                    mk(4, due(1),  2),    // 通常・明日（繰り上げない）
                    mk(5, due(10), 4),    // 急いで・期日先
                    mk(6, due(0),  5),    // 今すぐ・当日（繰り上げで下がらない）
                    mk(7, due(-2), 1)};   // 低め・期限切れだがクローズ済み（繰り上げない）
        g_issues.back().closed = true;
        g_pins.clear(); g_unreadIds.clear(); g_hiddenIds.clear();
    }
    int savedLimit = g_currentConfig.listLimit;
    int savedSort  = g_listSort.load();
    g_currentConfig.listLimit = 10;
    g_excludeHidden.store(false);
    int visible = 0;
    using V = std::vector<int>;

    g_listSort.store(static_cast<int>(ListSort::Priority));
    CHECK((ids(buildListRows(visible)) == V{6, 3, 5, 2, 4, 7, 1}));  // 繰り上げなし（1・7 同順位は期日順）
    g_listSort.store(static_cast<int>(ListSort::PriorityDue));
    CHECK((ids(buildListRows(visible)) == V{6, 3, 1, 5, 2, 4, 7}));  // 1 が 4 へ繰り上がり（同順位の 5 より期日が早い）、クローズ済みの 7 は据え置き
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_priorities.clear();  // 未取得は繰り上げずに優先度順と同じ
    }
    CHECK((ids(buildListRows(visible)) == V{6, 3, 5, 2, 4, 7, 1}));

    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_issues.clear();
        g_priorityPositions.clear();
    }
    g_listSort.store(savedSort);
    g_currentConfig.listLimit = savedLimit;
}

// journal の created_on と updated_on の突き合わせ（journal を伴わない更新の検出）
static void testJournalMatchesUpdate() {
    CHECK(isoUtcToEpoch("1970-01-01T00:00:00Z") == 0);
    CHECK(isoUtcToEpoch("1970-01-01T00:01:05Z") == 65);
    CHECK(isoUtcToEpoch("bogus") == -1);
    CHECK(isoUtcToEpoch("") == -1);
    // 同時刻と許容差内（issue 保存後に journal 保存で数秒ずれる）
    CHECK(journalMatchesUpdate("2026-08-01T10:00:00Z", "2026-08-01T10:00:00Z"));
    CHECK(journalMatchesUpdate("2026-08-01T10:00:00Z", "2026-08-01T10:00:05Z"));
    CHECK(journalMatchesUpdate("2026-08-01T10:00:05Z", "2026-08-01T10:00:00Z"));
    // 許容差超過：journal を伴わない更新で updated_on だけが進んだ
    CHECK(!journalMatchesUpdate("2026-08-01T10:00:00Z", "2026-08-01T10:00:06Z"));
    CHECK(!journalMatchesUpdate("2026-08-01T10:00:00Z", "2026-08-02T10:00:00Z"));
    // 解釈不能は一致扱い（既存の挙動を変えない）
    CHECK(journalMatchesUpdate("", "2026-08-01T10:00:00Z"));
    CHECK(journalMatchesUpdate("2026-08-01T10:00:00Z", ""));
}

// 一覧取得時点の updated_on を作った journal の選択（一覧の取得後に入った更新の除外）
static void testSelectUpdaterJournal() {
    using Index = std::optional<size_t>;
    const std::string before2 = "2026-08-01T09:59:58Z";
    const std::string listOn  = "2026-08-01T10:00:00Z";
    const std::string created = "2026-07-01T00:00:00Z";
    const std::string after1  = "2026-08-01T10:00:01Z";
    const std::string after2  = "2026-08-01T10:00:02Z";
    const std::string after3  = "2026-08-01T10:00:03Z";
    const std::string after4  = "2026-08-01T10:00:04Z";
    const std::string after6  = "2026-08-01T10:00:06Z";
    CHECK(selectUpdaterJournal({listOn, after3}, listOn, listOn, created) == Index(1));
    CHECK(selectUpdaterJournal({listOn, after3}, listOn, after3, created) == Index(0));
    CHECK(selectUpdaterJournal({listOn, after1, after1}, listOn, after1, created) == Index(0));
    CHECK(selectUpdaterJournal({after1, after4}, listOn, after4, created) == Index(0));
    CHECK(selectUpdaterJournal({before2, after2}, listOn, after2, created) == Index(1));
    CHECK(selectUpdaterJournal({listOn, listOn}, listOn, after6, created) == Index(1));
    CHECK(selectUpdaterJournal({listOn, after6}, listOn, after6, created) == Index(0));
    CHECK(!selectUpdaterJournal({after6}, listOn, after6, created));
    CHECK(!selectUpdaterJournal({}, listOn, listOn, created));
    CHECK(selectUpdaterJournal({listOn, after3}, listOn, "", created) == Index(1));
    CHECK(selectUpdaterJournal({listOn, after3}, "", after3, created) == Index(1));
    // 一覧の取得時点で起票したままなら、取得後の更新の journal を選ばない
    CHECK(!selectUpdaterJournal({after3}, listOn, after3, listOn));
    CHECK(selectUpdaterJournal({listOn, after3}, listOn, after3, listOn) == Index(0));
    CHECK(selectUpdaterJournal({after1}, listOn, listOn, listOn) == Index(0));
}

// 他人による未返信の主要変更の選定
static void testSelectOthersChange() {
    using Index = std::optional<size_t>;
    const int ME = 5, OTHER = 9;
    const std::string listOn = "2026-08-01T10:05:00Z";
    const long long since = isoUtcToEpoch("2026-08-01T10:00:00Z");
    const JournalSummary note{"2026-08-01T10:01:00Z", OTHER, true, false};
    const JournalSummary key{"2026-08-01T10:02:00Z", OTHER, false, true};
    const JournalSummary minor{"2026-08-01T10:03:00Z", OTHER, false, false};
    const JournalSummary myMinor{listOn, ME, false, false};
    const JournalSummary myNote{listOn, ME, true, false};
    // コメントと主要変更が対象で、最も新しいものを選ぶ。優先度・期日だけの変更は対象外
    CHECK(selectOthersChange({note, myMinor}, since, listOn, ME) == Index(0));
    CHECK(selectOthersChange({note, key, minor, myMinor}, since, listOn, ME) == Index(1));
    CHECK(!selectOthersChange({minor, myMinor}, since, listOn, ME));
    // 自分のコメントより前の変更は返信済みとみなす。自分のコメントより後の変更は選ぶ
    CHECK(!selectOthersChange({note, key, myNote}, since, listOn, ME));
    CHECK(selectOthersChange({{"2026-08-01T10:00:30Z", ME, true, false}, note, myMinor}, since, listOn, ME) == Index(1));
    // 期間の境界：開始時刻ちょうどは含み、1 秒前は含まない。一覧の取得後の変更は含まない
    CHECK(selectOthersChange({{"2026-08-01T10:00:00Z", OTHER, true, false}, myMinor}, since, listOn, ME) == Index(0));
    CHECK(!selectOthersChange({{"2026-08-01T09:59:59Z", OTHER, true, false}, myMinor}, since, listOn, ME));
    CHECK(!selectOthersChange({myMinor, {"2026-08-01T10:05:06Z", OTHER, true, false}}, since, listOn, ME));
    // 自分の id が未取得・開始時刻が不明・投稿者が不明なら選ばない
    CHECK(!selectOthersChange({note, myMinor}, since, listOn, 0));
    CHECK(!selectOthersChange({note, myMinor}, -1, listOn, ME));
    CHECK(!selectOthersChange({{"2026-08-01T10:01:00Z", 0, true, false}, myMinor}, since, listOn, ME));
    CHECK(!selectOthersChange({}, since, listOn, ME));
}

// 他人の主要変更を探す期間の開始時刻
static void testOthersChangeSince() {
    auto prev = makePrevState();
    prev.issues[1] = {"2026-08-01T12:00:00Z", {1}, true};
    prev.issues[2] = {"", {1}, true};
    CHECK(othersChangeSince(1, prev) == isoUtcToEpoch("2026-08-01T12:00:06Z"));
    CHECK(othersChangeSince(2, prev) == -1);
    CHECK(othersChangeSince(3, prev) == isoUtcToEpoch(prev.polledOn));
    prev.polledOn.clear();
    CHECK(othersChangeSince(3, prev) < 0);
}

// 指定時刻から指定時間以内か（一覧の ✨・🆙 マーカー）
static void testIsWithinHours() {
    const long long now = isoUtcToEpoch("2026-08-02T10:00:00Z");
    // 24 時間の境界：ちょうど 24 時間前は対象外、1 秒手前は対象
    CHECK(isWithinHours("2026-08-01T10:00:01Z", now, 24));
    CHECK(!isWithinHours("2026-08-01T10:00:00Z", now, 24));
    // 未来の時刻（時計のずれ）は時間内とみなす
    CHECK(isWithinHours("2026-08-02T10:05:00Z", now, 24));
    // 0 時間は無効、解釈不能（未取得）は対象外
    CHECK(!isWithinHours("2026-08-02T10:00:00Z", now, 0));
    CHECK(!isWithinHours("", now, 24));
}

// {new} のマーカー種別（🆙 優先、自分の主要変更は除外）
static void testNewMarkOf() {
    const long long now = isoUtcToEpoch("2026-08-02T10:00:00Z");
    const std::string recent = "2026-08-02T09:00:00Z";  // 1 時間前
    const std::string old    = "2026-07-30T10:00:00Z";  // 3 日前
    // 起票も主要変更も時間内：🆙 を優先
    CHECK(newMarkOf(recent, recent, 7, 1, now, 24) == NewMark::Updated);
    // 主要変更が自分：起票が時間内なら ✨、古ければなし
    CHECK(newMarkOf(recent, recent, 1, 1, now, 24) == NewMark::Created);
    CHECK(newMarkOf(old, recent, 1, 1, now, 24) == NewMark::None);
    // 自分の id が未取得（0）・投稿者不明（0）は他人扱い
    CHECK(newMarkOf(old, recent, 1, 0, now, 24) == NewMark::Updated);
    CHECK(newMarkOf(old, recent, 0, 1, now, 24) == NewMark::Updated);
    // 主要変更なし（空）・古い主要変更は起票だけで判定
    CHECK(newMarkOf(recent, "", 0, 1, now, 24) == NewMark::Created);
    CHECK(newMarkOf(old, old, 7, 1, now, 24) == NewMark::None);
    // 0 時間は無効
    CHECK(newMarkOf(recent, recent, 7, 1, now, 0) == NewMark::None);
}

static void testPriorityHighlightOf() {
    std::vector<PriorityEntry> ps;
    for (int i = 1; i <= 5; ++i) ps.push_back({.id = i, .name = "p" + std::to_string(i), .position = i});
    CHECK(priorityHighlightOf(5, ps) == PriorityHighlight::Top);
    CHECK(priorityHighlightOf(4, ps) == PriorityHighlight::Second);
    CHECK(priorityHighlightOf(3, ps) == PriorityHighlight::None);
    CHECK(priorityHighlightOf(0, ps) == PriorityHighlight::None);
    CHECK(priorityHighlightOf(99, ps) == PriorityHighlight::None);
    CHECK(priorityHighlightOf(5, {}) == PriorityHighlight::None);
    std::vector<PriorityEntry> one = {{.id = 7, .name = "only", .position = 1}};
    CHECK(priorityHighlightOf(7, one) == PriorityHighlight::Top);
}

// schedule の回数を 60 の約数へ丸める
static void testRoundToDivisorOf60() {
    CHECK(roundToDivisorOf60(0) == 0);    // 休止はそのまま
    CHECK(roundToDivisorOf60(1) == 1);
    CHECK(roundToDivisorOf60(7) == 6);
    CHECK(roundToDivisorOf60(8) == 6);    // 6 と 10 の同差は小さい方
    CHECK(roundToDivisorOf60(11) == 10);
    CHECK(roundToDivisorOf60(13) == 12);
    CHECK(roundToDivisorOf60(45) == 30);  // 30 と 60 の同差は小さい方
    CHECK(roundToDivisorOf60(59) == 60);
    CHECK(roundToDivisorOf60(60) == 60);
}

// 整数でない要素（bool・整数値の float）は 1 扱い、不足分は 1 で補完する
static void testReadSchedule() {
    const auto tbl = toml::parse("a = [true, 2.0, 6, false, 0]");
    const auto sched = readSchedule(tbl["a"].as_array());
    CHECK(sched.has_value());
    if (!sched) return;
    CHECK(sched->size() == 24);
    CHECK((*sched)[0] == 1);
    CHECK((*sched)[1] == 1);
    CHECK((*sched)[2] == 6);
    CHECK((*sched)[3] == 1);
    CHECK((*sched)[4] == 0);
    CHECK((*sched)[5] == 1);
    CHECK(!readSchedule(nullptr).has_value());
}

// タスクバー沿い軸の中央方向展開
static void testAlignTowardCenter() {
    // 右寄りのカーソル：奥側の辺を cursor + margin に合わせて手前へ広げる
    CHECK(alignTowardCenter(1800, 600, 0, 1920, 16) == 1216);
    // 左寄りのカーソル：手前側の辺を cursor - margin に合わせて奥へ広げる
    CHECK(alignTowardCenter(100, 600, 0, 1920, 16) == 84);
    // 中央ちょうどは奥側扱い
    CHECK(alignTowardCenter(960, 600, 0, 1920, 16) == 376);
    // 作業領域の原点が 0 以外（第 2 モニタ）でも中央判定は領域基準（中央は 2880）
    CHECK(alignTowardCenter(2000, 600, 1920, 3840, 16) == 1984);
    CHECK(alignTowardCenter(3700, 600, 1920, 3840, 16) == 3116);
}

// ==================== 登録欄 ====================

static void testRegisterSubject() {
    CHECK_WSTR(trimText(L"  abc \t"), L"abc");
    CHECK_WSTR(trimText(L"　タスク　"), L"タスク");  // 全角空白も除去
    CHECK(!isRegisterSubjectValid(trimText(L" 　 ")));  // 空白のみ
    CHECK(!isRegisterSubjectValid(L"ab"));
    CHECK(isRegisterSubjectValid(L"abc"));
    CHECK(isRegisterSubjectValid(L"あいう"));
    CHECK(!isRegisterSubjectValid(L"a\U0001F600"));  // サロゲートペアは 1 文字と数える
    CHECK(isRegisterSubjectValid(L"a\U0001F600b"));
}

static void testBuildIssueCreateBody() {
    CHECK(jsonEscape("a\"b\\c\n\x01") == "a\\\"b\\\\c\\n\\u0001");
    CHECK(ymdToIsoDate(20260928) == "2026-09-28");
    const std::string expected = reinterpret_cast<const char*>(
        u8"{\"issue\":{\"project_id\":\"my-project\",\"subject\":\"件名 \\\"x\\\"\","
        u8"\"due_date\":\"2026-09-28\",\"assigned_to_id\":3}}");
    CHECK(buildIssueCreateBody(L"my-project", L"件名 \"x\"", "2026-09-28", 3, 0, L"") == expected);
    // 優先度 id は正のときだけ送る（0 = 未取得で Redmine の既定に任せる）
    const std::string withPrio = reinterpret_cast<const char*>(
        u8"{\"issue\":{\"project_id\":\"p\",\"subject\":\"abc\","
        u8"\"due_date\":\"2026-09-28\",\"assigned_to_id\":3,\"priority_id\":4}}");
    CHECK(buildIssueCreateBody(L"p", L"abc", "2026-09-28", 3, 4, L"") == withPrio);
    // 説明は trim して空でないときだけ送る。（改行は JSON エスケープで通す）
    CHECK(buildIssueCreateBody(L"p", L"abc", "2026-09-28", 3, 4, L" 　\r\n ") == withPrio);
    const std::string withDesc = reinterpret_cast<const char*>(
        u8"{\"issue\":{\"project_id\":\"p\",\"subject\":\"abc\","
        u8"\"due_date\":\"2026-09-28\",\"assigned_to_id\":3,\"priority_id\":4,"
        u8"\"description\":\"説明\\r\\n2 行目\"}}");
    CHECK(buildIssueCreateBody(L"p", L"abc", "2026-09-28", 3, 4, L" 説明\r\n2 行目 ") == withDesc);
}

static void testBuildIssueUpdateBody() {
    CHECK(buildIssueUpdateBody("priority_id", "3") == "{\"issue\":{\"priority_id\":3}}");
    CHECK(buildIssueUpdateBody("due_date", "\"2026-10-12\"") == "{\"issue\":{\"due_date\":\"2026-10-12\"}}");
    CHECK(buildIssueUpdateBody("due_date", "null") == "{\"issue\":{\"due_date\":null}}");
}

static void testBuildIssueCloseBody() {
    CHECK(buildIssueCloseBody(5, L"") == "{\"issue\":{\"status_id\":5}}");
    // 空白だけのコメントは送らない
    CHECK(buildIssueCloseBody(5, L" 　\r\n ") == "{\"issue\":{\"status_id\":5}}");
    const std::string withNotes = reinterpret_cast<const char*>(
        u8"{\"issue\":{\"status_id\":5,\"notes\":\"完了\\r\\n\\\"x\\\"\"}}");
    CHECK(buildIssueCloseBody(5, L" 完了\r\n\"x\" ") == withNotes);
}

// CF_HTML のヘッダの値を取り出す（見つからなければ -1）
static long long clipboardHtmlOffset(const std::string& html, const char* key) {
    const size_t pos = html.find(key);
    if (pos == std::string::npos) return -1;
    return std::stoll(html.substr(pos + strlen(key), 10));
}

static void testBuildClipboardHtml() {
    for (const char* frag : { "<a href=\"https://example.com/issues/1\">#1 abc</a>",
                              reinterpret_cast<const char*>(u8"<a href=\"x\">#2 日本語の件名</a>") }) {
        const std::string fragment = frag;
        const std::string html = buildClipboardHtml(fragment);
        const long long startHtml = clipboardHtmlOffset(html, "StartHTML:");
        const long long endHtml   = clipboardHtmlOffset(html, "EndHTML:");
        const long long startFrag = clipboardHtmlOffset(html, "StartFragment:");
        const long long endFrag   = clipboardHtmlOffset(html, "EndFragment:");
        CHECK(html.compare(static_cast<size_t>(startHtml), 6, "<html>") == 0);
        CHECK(endHtml == static_cast<long long>(html.size()));
        CHECK(html.substr(static_cast<size_t>(startFrag), static_cast<size_t>(endFrag - startFrag)) == fragment);
    }
}

static void testBuildMarkdownLink() {
    CHECK_WSTR(buildMarkdownLink(L"#1 abc", L"https://example.com/issues/1"),
               L"[#1 abc](https://example.com/issues/1)");
    // 角括弧とバックスラッシュはエスケープする
    CHECK_WSTR(buildMarkdownLink(L"#2 [WIP] a\\b", L"u"), L"[#2 \\[WIP\\] a\\\\b](u)");
}

static void testAddDaysYmd() {
    CHECK(addDaysYmd(20261011, 0) == 20261011);
    CHECK(addDaysYmd(20261011, 1) == 20261012);
    CHECK(addDaysYmd(20261031, 1) == 20261101);  // 月またぎ
    CHECK(addDaysYmd(20261231, 7) == 20270107);  // 年またぎ
    CHECK(addDaysYmd(20280228, 1) == 20280229);  // 閏日
    CHECK(addDaysYmd(20261340, 1) == 20261340);  // 実在しない日付はそのまま
}

static void testRegisterProjectFromLogin() {
    CHECK_WSTR(registerProjectFromLogin(L"t_nikai"), L"t_nikai");
    CHECK_WSTR(registerProjectFromLogin(L"t_nikai@example.com"), L"t_nikai");
    CHECK_WSTR(registerProjectFromLogin(L"Taro-Y"), L"taro-y");   // 小文字化
    CHECK_WSTR(registerProjectFromLogin(L"1abc"), L"");           // 数字始まりは不可
    CHECK_WSTR(registerProjectFromLogin(L"a.b"), L"");            // 識別子に使えない文字
    CHECK_WSTR(registerProjectFromLogin(L"@example.com"), L"");   // 空
}

// ==================== issueLabelMatches ====================

static void testIssueLabelMatches() {
    const std::wstring label = L"#1234 山田/佐藤 サーバ設定の変更 Login Error";
    CHECK(issueLabelMatches(label, L"1234"));          // 番号の部分一致
    CHECK(issueLabelMatches(label, L"設定"));          // 件名の部分一致
    CHECK(issueLabelMatches(label, L"山田/佐藤"));     // 記号を含む部分一致
    CHECK(issueLabelMatches(label, L"設定 山田"));     // 空白区切りは AND（語の順序は問わない）
    CHECK(issueLabelMatches(label, L"設定　\tlogin")); // 全角空白・タブも区切り、連続した区切りは 1 つとみなす
    CHECK(!issueLabelMatches(label, L"設定 9999"));    // 1 語でも含まなければ不一致
    CHECK(issueLabelMatches(label, L"login error"));   // 大文字小文字を区別しない
    CHECK(issueLabelMatches(label, L"ＬＯＧＩＮ"));    // 全角半角を区別しない
    CHECK(issueLabelMatches(label, L"さーば"));        // ひらがなカタカナを区別しない
    CHECK(issueLabelMatches(label, L"　設定 "));       // 前後の空白（全角を含む）は除く
    CHECK(!issueLabelMatches(label, L"9999"));         // 不一致
    CHECK(!issueLabelMatches(label, L""));             // 空の検索語は一致しない
    CHECK(!issueLabelMatches(label, L"　 "));          // 空白だけの検索語も一致しない
    CHECK(!issueLabelMatches(L"", L"a"));              // 空のラベル
    CHECK(!issueLabelMatches(L"#1234 abc", L"-"));     // 記号だけの検索語も、ラベルに無ければ一致しない
    CHECK(!issueLabelMatches(L"#1234 abc", L"'"));
    // 照合で重みを持たない文字だけの検索語は、その文字を含む行だけに一致する
    CHECK(!issueLabelMatches(L"#1234 abc", L"\uFE0F"));
    CHECK(!issueLabelMatches(L"#1234 abc", L"➕"));
    CHECK(issueLabelMatches(L"#1234 ➕ abc", L"➕"));
    CHECK(issueLabelMatches(label, L"設定\uFE0F"));  // 重みのある語に付いた分は従来どおり無視する
}

// ==================== parseHotkey ====================

static void testParseHotkey() {
    UINT mods = 0, vk = 0;
    // 既定値（修飾キー 3 つ＋英字）
    CHECK(parseHotkey(DEFAULT_TOGGLE_HOTKEY, mods, vk));
    CHECK(mods == (MOD_CONTROL | MOD_SHIFT | MOD_WIN));
    CHECK(vk == 'R');
    // 大文字小文字と + の前後の空白は問わない。Control は Ctrl と同じ
    CHECK(parseHotkey(L" control + alt +k ", mods, vk));
    CHECK(mods == (MOD_CONTROL | MOD_ALT));
    CHECK(vk == 'K');
    // 数字と F キー
    CHECK(parseHotkey(L"Alt+7", mods, vk) && vk == '7');
    CHECK(parseHotkey(L"Shift+F1", mods, vk) && vk == VK_F1);
    CHECK(parseHotkey(L"Ctrl+F24", mods, vk) && vk == VK_F24);
    // 修飾キーなし・キーなし・キー 2 つ・範囲外の F キー・解釈できない語・空文字は不可
    CHECK(!parseHotkey(L"R", mods, vk));
    CHECK(!parseHotkey(L"Ctrl+Shift", mods, vk));
    CHECK(!parseHotkey(L"Ctrl+R+T", mods, vk));
    CHECK(!parseHotkey(L"Ctrl+F25", mods, vk));
    CHECK(!parseHotkey(L"Ctrl+F0", mods, vk));
    CHECK(!parseHotkey(L"Ctrl+Space", mods, vk));
    CHECK(!parseHotkey(L"Ctrl++R", mods, vk));
    CHECK(!parseHotkey(L"", mods, vk));
}

// ==================== moveListSelection / isListNavTarget ====================

static void testListNavigation() {
    // チケット行 3 つ（2 番目だけ検索一致）とセパレータ・フッタの一覧（窓が無いため setListHotRow は再描画しない）
    g_issueItems.assign(3, IssueItem{});
    g_issueItems[1].searchHit = true;
    g_listLayout = {
        { ListRowKind::Issue, 0, 10, 0 },
        { ListRowKind::Issue, 10, 10, 1 },
        { ListRowKind::Issue, 20, 10, 2 },
        { ListRowKind::Separator, 30, 9, 0 },
        { ListRowKind::Footer, 39, 10, 0 },
    };

    // 移動先はチケット行だけで、filter のときは一致行だけ
    CHECK(isListNavTarget(0, false));
    CHECK(!isListNavTarget(0, true));
    CHECK(isListNavTarget(1, true));
    CHECK(!isListNavTarget(4, false));  // フッタは対象外

    // 選択なしからの下は先頭、端では止まる（フッタへは進まない）
    g_listHotRow = -1;
    moveListSelection(1);
    CHECK(g_listHotRow == 0);
    CHECK(g_listKeySelected);
    moveListSelection(1);
    moveListSelection(1);
    moveListSelection(1);
    CHECK(g_listHotRow == 2);
    // 上は端の先頭で止まる
    moveListSelection(-1);
    moveListSelection(-1);
    moveListSelection(-1);
    CHECK(g_listHotRow == 0);
    // 選択なしからの上は末尾のチケット行
    g_listHotRow = -1;
    moveListSelection(-1);
    CHECK(g_listHotRow == 2);
    // マウスでフッタがホット行のときの上は、その直前のチケット行
    g_listHotRow = 4;
    moveListSelection(-1);
    CHECK(g_listHotRow == 2);

    g_issueItems.clear();
    g_listLayout.clear();
    g_listHotRow = -1;
    // 移動先が無ければ「選択なし」になり、キー操作の結果として扱う
    g_listKeySelected = false;
    selectFirstListTarget();
    CHECK(g_listHotRow == -1);
    CHECK(g_listKeySelected);
    g_listKeySelected = false;
}

// ==================== walkIssueLabel ====================

// 番号に続く要素は、番号の数字と行の太さによらず同じ位置に揃い、全角数字は字の幅だけ進む
static void testIssueNumberWidth() {
    initMenuFonts();
    HDC hdc = GetDC(nullptr);
    auto width = [hdc](const wchar_t* number, HFONT font) {
        IssueItem item;
        item.label  = std::wstring(number) + UPDATED_MARK;
        item.ranges = { { .offset = wcslen(number), .len = wcslen(UPDATED_MARK), .invisible = true } };
        return walkIssueLabel(hdc, item, nullptr, 0, font, font, false);
    };
    CHECK(width(L"#211", g_hMenuFontBold) == width(L"#200", g_hMenuFontBold));
    CHECK(width(L"#11111", g_hMenuFontBold) == width(L"#20000", g_hMenuFontBold));
    CHECK(width(L"#211", g_hMenuFont) == width(L"#200", g_hMenuFont));
    CHECK(width(L"第２回", g_hMenuFont) > width(L"第0回", g_hMenuFont));
    ReleaseDC(nullptr, hdc);
}

// ==================== setIssueState ====================

// 行メニューで状態を変えると、開いたままの一覧の未処理件数も変わる（LST-5）
static void testIssueStateFooter() {
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dataDir = g_dataDir;
    g_dataDir = std::wstring(tmp) + L"redntfy_test_state_" + std::to_wstring(GetCurrentProcessId());
    CHECK(CreateDirectoryW(g_dataDir.c_str(), nullptr) != FALSE);
    g_issues.assign(2, Issue{});
    g_issues[0].id = 1;
    g_issues[1].id = 2;
    g_issueItems.assign(2, IssueItem{});
    g_issueItems[0].id = 1;
    g_issueItems[1].id = 2;
    auto footerStartsWith = [](const wchar_t* text) { return g_listFooterText.rfind(text, 0) == 0; };

    setIssueState(1, IssueRowState::Hidden);
    CHECK(footerStartsWith(L"未処理 1 件"));
    setIssueState(2, IssueRowState::Hidden);
    CHECK(footerStartsWith(L"未処理 0 件"));
    setIssueState(1, IssueRowState::Pinned);
    CHECK(footerStartsWith(L"未処理 1 件"));
    setIssueState(2, IssueRowState::Normal);
    CHECK(footerStartsWith(L"未処理 2 件"));

    DeleteFileW((g_dataDir + L"\\" + PINS_FILENAME).c_str());
    DeleteFileW((g_dataDir + L"\\" + HIDDEN_FILENAME).c_str());
    CHECK(RemoveDirectoryW(g_dataDir.c_str()) != FALSE);
    g_dataDir = dataDir;
    g_issues.clear();
    g_issueItems.clear();
    g_pins.clear();
    g_hiddenIds.clear();
    g_listFooterText.clear();
}

// ==================== ピン留めと非表示の保存 ====================

// ファイルの中身を読む（不在なら空文字）
static std::string readAll(const std::wstring& path) {
    std::ifstream in(path.c_str(), std::ios::binary);
    return { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
}

// ファイルを作る（既存なら置き換える）
static void writeAll(const std::wstring& path, const std::string& text) {
    std::ofstream(path.c_str(), std::ios::binary) << text;
}

static void testBackupBeforeSave() {
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"redntfy_test_" + std::to_wstring(GetCurrentProcessId());
    CHECK(CreateDirectoryW(dir.c_str(), nullptr) != FALSE);
    const std::wstring pins      = dir + L"\\" + PINS_FILENAME;
    const std::wstring hidden    = dir + L"\\" + HIDDEN_FILENAME;
    const std::wstring pinsBak   = pins + L".bak";
    const std::wstring hiddenBak = hidden + L".bak";

    // 途中の要素で読み込みに失敗したファイルは、上書きの前に元の内容を残す
    const std::string brokenPins   = R"([{"id":1},"x",{"id":2}])";
    const std::string brokenHidden = R"([10,"x",20])";
    writeAll(pins, brokenPins);
    writeAll(hidden, brokenHidden);
    g_pinsSafeToSave = g_hiddenSafeToSave = false;
    loadPins(dir);
    loadHidden(dir);
    savePins(dir);
    saveHidden(dir);
    CHECK(readAll(pinsBak) == brokenPins);
    CHECK(readAll(hiddenBak) == brokenHidden);
    CHECK(readAll(hidden) == "[10]");
    // 退避は 1 回だけ（続く保存で退避した内容を上書きしない）
    savePins(dir);
    saveHidden(dir);
    CHECK(readAll(pinsBak) == brokenPins);
    CHECK(readAll(hiddenBak) == brokenHidden);
    // 次の起動でも読み込めなければ、前の複製を残して別の名前で退避する（SAV-1）
    const std::string brokenAgain[] = { R"([{"id":3},"x"])", R"([{"id":4},"x"])" };
    for (int i = 0; i < 2; ++i) {
        const std::wstring bak = pinsBak + std::to_wstring(i + 2);
        writeAll(pins, brokenAgain[i]);
        g_pinsSafeToSave = false;
        loadPins(dir);
        savePins(dir);
        CHECK(readAll(pinsBak) == brokenPins);
        CHECK(readAll(bak) == brokenAgain[i]);
    }
    DeleteFileW((pinsBak + L"2").c_str());
    DeleteFileW((pinsBak + L"3").c_str());
    DeleteFileW(pinsBak.c_str());
    DeleteFileW(hiddenBak.c_str());

    // 他プロセスの占有で退避もできない間は、保存しない
    writeAll(hidden, "[30]");
    g_hiddenSafeToSave = false;
    HANDLE lock = CreateFileW(hidden.c_str(), GENERIC_READ, FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(lock != INVALID_HANDLE_VALUE);
    loadHidden(dir);
    saveHidden(dir);
    CloseHandle(lock);
    CHECK(readAll(hidden) == "[30]");

    // 読み込めたファイルと、最初からないファイルは退避しない
    loadHidden(dir);
    saveHidden(dir);
    CHECK(readAll(hidden) == "[30]");
    CHECK(GetFileAttributesW(hiddenBak.c_str()) == INVALID_FILE_ATTRIBUTES);
    DeleteFileW(pins.c_str());
    g_pinsSafeToSave = false;
    loadPins(dir);
    savePins(dir);
    CHECK(GetFileAttributesW(pins.c_str()) != INVALID_FILE_ATTRIBUTES);
    CHECK(GetFileAttributesW(pinsBak.c_str()) == INVALID_FILE_ATTRIBUTES);

    DeleteFileW(pins.c_str());
    DeleteFileW(hidden.c_str());
    CHECK(RemoveDirectoryW(dir.c_str()) != FALSE);
    g_pins.clear();
    g_hiddenIds.clear();
}

// ==================== describeHttpError ====================

static void testDescribeHttpError() {
    auto text = [](DWORD status) { return describeHttpError(status, "", L"403", L"404", L"422"); };
    // 応答なしと、中継サーバーが応答を受け取れなかった 502・504 は、反映済みの可能性を知らせる
    CHECK(text(0).find(L"反映済みの場合がある") != std::wstring::npos);
    CHECK_WSTR(text(502), text(0));
    CHECK_WSTR(text(504), text(0));
    CHECK_WSTR(text(503), L"HTTP ステータス 503");
    CHECK_WSTR(text(500), L"HTTP ステータス 500");
    CHECK_WSTR(text(403), L"403");
    CHECK_WSTR(text(422), L"422");
}

// テストの列挙実行と集計出力（失敗ありなら終了コード 1）
int main() {
    // 異常終了しても、それまでの FAIL 行を残す
    setvbuf(stdout, nullptr, _IONBF, 0);
    // 失敗診断は日本語（UTF-8）を含むため、コンソールの出力コードページを合わせる
    // （既定の CP932 のままだと wideToUtf8 の出力が文字化けして actual/expected が読めない）
    SetConsoleOutputCP(CP_UTF8);
    testParseListFormat();
    testBuildIssueLabel();
    testMakeUpdatedAgoText();
    testMakeDueLeftText();
    testMakeDueDateView();
    testJstDaySerial();
    testTruncateText();
    testMatchWildcard();
    testVersionCompare();
    testEscapeXml();
    testIsHttpUrl();
    testNormalizeSpaces();
    testStringConversion();
    testIssuesFilterQuery();
    testTrackedQueryIds();
    testQueryUrl();
    testPassesVersionFilter();
    testSelectNotifyTargets();
    testBuildListRowsHidden();
    testBuildListRowsRowMax();
    testBuildListRowsSort();
    testBuildListRowsSortPriorityDue();
    testRoundToDivisorOf60();
    testReadSchedule();
    testJournalMatchesUpdate();
    testSelectUpdaterJournal();
    testSelectOthersChange();
    testOthersChangeSince();
    testIsWithinHours();
    testNewMarkOf();
    testPriorityHighlightOf();
    testAlignTowardCenter();
    testRegisterSubject();
    testBuildIssueCreateBody();
    testBuildIssueUpdateBody();
    testBuildIssueCloseBody();
    testAddDaysYmd();
    testBuildClipboardHtml();
    testBuildMarkdownLink();
    testRegisterProjectFromLogin();
    testIssueLabelMatches();
    testListNavigation();
    testParseHotkey();
    testIssueNumberWidth();
    testIssueStateFooter();
    testBackupBeforeSave();
    testDescribeHttpError();
    printf("checks: %d, failed: %d\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
