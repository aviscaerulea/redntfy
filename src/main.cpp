// vi: ts=4 sw=4 ff=unix fenc=utf-8
/**
 * redntfy - Redmine の更新チケットを Windows Toast 通知で知らせる常駐アプリ
 *
 * exe 同フォルダの redntfy.toml（redntfy.local.toml がキー単位で上書き）から設定を読み込み、
 * 検知済み状態・ピン留め・非表示・ログは %LOCALAPPDATA%\redntfy に保存する。
 * [redmine] で指定した複数のグローバル保存クエリ（query_ids）を schedule に従ってポーリングし、
 * チケット id で重複排除した和集合を追跡する。
 * query_ids 省略時はフォールバックモードとして、自分（と所属グループ）が担当のオープンチケットを追跡する。
 * schedule は 0 時〜23 時の 24 要素配列。（回/時、0 でその時間帯は休止）
 * 追跡集合への新規流入と既知チケットの updated_on 進行・新クエリ流入を Toast 通知と音声で知らせる。
 * トレイメニュー「自分の操作による更新を通知しない」（既定 ON）が ON の間は、自分が起票したチケットの流入（author.id で判定）と、
 * 自分の操作による更新、前回ポーリング以降の自分の更新が原因の流入（一覧取得時点の updated_on を作った journal の user.id で判定）を通知しない。
 * ただし自分の起票でも、前回ポーリング以降の更新者が他人と確定した流入は通知する。
 * 最後の更新が自分でも、前回ポーリング以降に他人の主要変更（説明・担当者・ステータスの変更かコメント）があれば通知する。（その後に自分がコメントしていれば除く）
 * 検知済み状態は「チケット id → updated_on ＋所属クエリ集合」を state.json（v2）に永続化して重複通知を防ぐ。
 * トレイアイコンのホバー・左クリック、またはショートカットキー（[app] toggle_hotkey）で、フォーカスを奪わない非アクティブの自前ポップアップに
 * 未処理チケットの一覧を表示し、行の右クリックで行メニュー（各形式のコピー、ピン留め・非表示・通常の
 * 切り替え、優先度と期日の変更、終了）を開ける。（ピンの件数に上限はないが、一覧に出るのは LIST_ROW_MAX 行の範囲内）
 * ピンは pins.json に永続化し、保存クエリの集合から外れたチケットも一覧に表示し続ける。
 * 非表示チケットは hidden.json に永続化し、グレー＋取消線で表示・通知と件数から除外・
 * 「非表示チケットを除外」トグル ON で一覧からも出さない。
 * 登録先プロジェクト（register_project、未設定ならログイン名と同じ識別子のプロジェクト）が
 * ある場合は、一覧末尾の登録欄から件名・優先度・期日（と任意の説明）を入力して
 * 自分担当のチケットを登録できる。（登録欄のクリックで一覧をアクティブ化してキー入力を受ける）
 *
 * 終了コード：
 *   0  - 正常終了（トレイメニューの「終了」、または新インスタンス起動時の終了要求による）
 *   1  - トレイウィンドウ生成失敗（fail-fast）
 *   2  - 予期しない初期化エラーか引数の誤り
 * [redmine] url / api_key の未設定・無効（実行時 401 含む）と query_ids 設定時の実行時 404 は終了せず、
 * 原因別の案内（Toast・設定ファイル・ブラウザ誘導）を出して無効モードで常駐する。
 * 無効モード：トレイは app-disable.ico・「今すぐ更新」非活性・ポーリング停止。復帰は再起動のみ。
 *
 * 依存ライブラリ：WinHTTP, WinRT (Windows.UI.Notifications, Windows.Data.Json), Propsys
 * 外部依存：libebur128（vcpkg: libebur128:x64-windows-static）
 * ビルド：build.ps1 参照（rc + cl、/SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup）
 */

// ebur128 は windows.h より先にインクルードする（ヘッダ内マクロ衝突回避）
#include <ebur128.h>

// C++/WinRT ヘッダは windows.h より先にインクルードする
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.UI.Notifications.h>

// winsock2.h は windows.h より先にインクルードする
// （netioapi.h が要求する ws2def.h と、windows.h が既定で取り込む旧 winsock.h の衝突回避）
#include <winsock2.h>
#include <windows.h>
#undef GetObject  // GDI マクロを解除（winrt::IJsonValue::GetObject と競合するため）
#include <winhttp.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <shobjidl_core.h>
#include <shlobj_core.h>  // SHGetKnownFolderPath（データディレクトリの解決）
#include <propsys.h>
#include <propkey.h>
#include <propvarutil.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <audioclient.h>

// 一覧の登録欄（DateTimePicker・Edit のキューバナー）
#include <commctrl.h>
#pragma comment(lib, "comctl32.lib")
// 登録欄の DateTimePicker と Edit を現行の見た目（visual styles）で描くため v6 を要求する
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#include <wtsapi32.h>
#pragma comment(lib, "wtsapi32.lib")
#include <netioapi.h>
#pragma comment(lib, "iphlpapi.lib")

// ピンマーカー（📌）のカラー絵文字描画に使う DirectWrite / Direct2D。
// GDI の DrawTextW はフォントリンクで字形自体は出るが、カラーフォント（Segoe UI Emoji の
// COLR/CPAL レイヤ）を解釈せず単色になるため、マーカー列だけ D2D で描画する。
#include <dwrite.h>
#pragma comment(lib, "dwrite.lib")
#include <d2d1_1.h>   // ID2D1Factory1 / ID2D1DeviceContext（d2d1.h も取り込まれる）
#pragma comment(lib, "d2d1.lib")

#include "toml.hpp"

#include <string>
#include <string_view>
#include <vector>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <optional>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <cstdio>
#include <cmath>
#include <ctime>
#include <climits>

#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "propsys.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
// システムライブラリのリンク指定は本ファイルの pragma に集約する。（build.ps1 には書かない）
// テスト exe は tests/test_main.cpp が本ファイルを include するため、同じ pragma を継承する。
// vcpkg のパスに依存する ebur128.lib だけは build.ps1 のリンク引数に置く。

#include "resource.h"
#include "version.h"  // ビルド時生成（APP_VERSION を定義）

// アプリケーション識別子（Toast 通知に使用）
static const wchar_t* APP_AUMID = L"com.redntfy";

// エラー時のリトライ待機時間（ミリ秒）
static constexpr DWORD RETRY_WAIT_MS = 60u * 1000u;

// 多重起動制御で旧インスタンスの終了を待つ上限（ms）
// 旧プロセスの HTTP・WASAPI の後始末が長引くことがあるため 100ms では足りない。
static constexpr DWORD PREV_INSTANCE_WAIT_MS = 5000;
// 多重起動制御で Job 名の解放を確かめる再試行の間隔（ms）
static constexpr DWORD PREV_INSTANCE_POLL_MS = 50;

// ホバーで一覧を表示するまでの追加遅延（ms）。0 はホバー検出と同時に表示
// OS がホバー検出（NIN_POPUPOPEN）した時点から数え、OS 自体のホバー判定時間に上乗せする
static constexpr long long DEFAULT_HOVER_DELAY_MS = 100;
static constexpr long long MIN_HOVER_DELAY_MS     = 0;
static constexpr long long MAX_HOVER_DELAY_MS     = 5000;

// ホバー自動表示直後にアイコン左クリックの「閉じる」を無視する猶予（ms）。0 で無効
// （一覧を出すつもりのクリックが、先行したホバー表示により「閉じる」へ化けるのを防ぐ）
static constexpr long long DEFAULT_HOVER_CLICK_GUARD_MS = 300;
static constexpr long long MIN_HOVER_CLICK_GUARD_MS     = 0;
static constexpr long long MAX_HOVER_CLICK_GUARD_MS     = 5000;

// 一覧の表示・非表示を切り替えるグローバルショートカットキーの既定値（[app] toggle_hotkey の未指定時）
// 書式は parseHotkey を参照。Windows 標準の Win+R（ファイル名を指定して実行）と重ならないよう Ctrl+Shift を足した。
static constexpr wchar_t DEFAULT_TOGGLE_HOTKEY[] = L"Ctrl+Shift+Win+R";

// トレイアイコン用メッセージ ID
static constexpr UINT WM_TRAYICON        = WM_USER + 1;
static constexpr UINT WM_UPDATE_TOOLTIP  = WM_USER + 2;

// 無効モード遷移をメインスレッドへ委譲するメッセージ（wParam = DisabledReason）
// トレイアイコン更新（Shell_NotifyIconW）をメインスレッドに限定する不変条件を守るため、
// ポーリングスレッドは直接 UI を触らずこのメッセージを投函する
static constexpr UINT WM_ENTER_DISABLED  = WM_USER + 3;

// ポーリング成功後の一覧組み直し依頼（表示中の一覧だけを同じ位置で組み直す）
// WM_UPDATE_TOOLTIP は行操作からも投函されるため流用しない。（行の右クリック直後に並びが変わるのを防ぐ）
static constexpr UINT WM_LIST_REFRESH    = WM_USER + 4;
// 登録スレッド（registerIssueThreadFunc）→ トレイ WndProc の完了通知（wParam 1 = 成功、0 = 失敗）
static constexpr UINT WM_REGISTER_DONE   = WM_USER + 5;
// 更新スレッド（issueUpdateThreadFunc）→ トレイ WndProc の完了通知（wParam 1 = 変更がサーバーに残り得る（成功、終了できなくてもコメントは記録済み、応答なし）、0 = それ以外の失敗）
static constexpr UINT WM_ISSUE_UPDATE_DONE = WM_USER + 6;

// コンテキストメニューコマンド ID
static constexpr UINT IDM_EXIT             = 40002;
static constexpr UINT IDM_MUTE_IN_MEETING  = 40004;
static constexpr UINT IDM_SOUND_ENABLED       = 40005;
static constexpr UINT IDM_OPEN_CONFIG         = 40006;
static constexpr UINT IDM_OPEN_LOG            = 40007;
static constexpr UINT IDM_OPEN_GITHUB         = 40008; // GitHub のリポジトリページを開く（新版あり時はリリースページ）
static constexpr UINT IDM_OPEN_QUERY          = 40009; // Redmine の代表画面（保存クエリ画面、フォールバック時は担当一覧）を開く
static constexpr UINT IDM_STARTUP             = 40010; // Windows スタートアップ登録トグル
static constexpr UINT IDM_ASSIGNED_TO_ME      = 40011; // 担当が自分個人以外（グループ・他ユーザ・未割当）のチケットを一覧・バッジ・通知から除外するトグル
static constexpr UINT IDM_UPDATE_NOW          = 40012; // 休止時間帯・クールダウンを無視した即時ポーリング
// 40013（旧 IDM_SORT_BY_DUE）は欠番。並び順はサブメニュー「並び順」のラジオへ移行した
static constexpr UINT IDM_EXCLUDE_NO_VERSION  = 40014; // バージョン未指定を一覧・バッジ・通知から除外するトグル（期日ありは例外的に残す）
static constexpr UINT IDM_MUTE_OWN_CHANGES    = 40015; // 自分の操作による起票・更新を通知抑止するトグル（一覧に出す行は変更しない）
static constexpr UINT IDM_OPEN_GUIDE          = 40016; // セットアップガイド（GitHub Pages）を開く
static constexpr UINT IDM_EXCLUDE_HIDDEN      = 40017; // 非表示チケットを一覧から除外するトグル（OFF はグレー＋取消線で表示）
static constexpr UINT IDM_HOVER_POPUP         = 40018; // ホバーで一覧を自動表示するトグル（OFF でも左クリックでは開ける）
// 一覧の並び順（サブメニュー「並び順」のラジオ項目。ListSort の値順に連番で、
// CheckMenuRadioItem の範囲指定と IDM_SORT_UPDATED + 値 の対応に依存する）
static constexpr UINT IDM_SORT_UPDATED        = 40019; // 更新日順（既定。updated_on 降順）
static constexpr UINT IDM_SORT_DUE            = 40020; // 期日順（昇順、期日なしは末尾）
static constexpr UINT IDM_SORT_CREATED        = 40021; // 作成日順（created_on 降順、同順位は期日順）
static constexpr UINT IDM_SORT_PRIORITY       = 40022; // 優先度順（高→低、同順位は期日順）
static constexpr UINT IDM_SORT_PRIORITY_DUE   = 40023; // 優先度順（期日考慮）。期日が当日以前の行を「最上位の 1 つ下」へ繰り上げる

static constexpr wchar_t GITHUB_URL[]                 = L"https://github.com/aviscaerulea/redntfy";
// セットアップガイド（GitHub Pages。docs/ 配下の内容が公開される）
static constexpr wchar_t GUIDE_URL[]                  = L"https://aviscaerulea.github.io/redntfy/";
static constexpr wchar_t GITHUB_RELEASES_URL[]        = L"https://github.com/aviscaerulea/redntfy/releases";
static constexpr wchar_t GITHUB_API_RELEASES_LATEST[] = L"https://api.github.com/repos/aviscaerulea/redntfy/releases/latest";

// 一覧の最大行数（ピン・非表示込みのハードキャップ。旧メニュー実装の 50 を踏襲）
// buildListRows が適用し、バッジの計数と一覧が同じ行集合を見る。
// 超過分は非表示行 → ピン行 → 通常行の順に落とす。（list_limit 内の通常行を優先して残す）
static constexpr UINT LIST_ROW_MAX = 50;

// ホバー表示のワンショット遅延タイマーと、一覧ポップアップの監視用ポーリングタイマー
// IDT_HOVER_TRIGGER は NIN_POPUPOPEN 受信から hover_delay_ms 経過後の表示を担う。
// NIN_POPUPCLOSE（カーソルのアイコン離脱）の受信処理がこのタイマーを取り消す。
// IDT_LIST_WATCH は表示中の離脱検出を担う。
static constexpr UINT  IDT_HOVER_TRIGGER  = 1;
static constexpr UINT  IDT_LIST_WATCH     = 2;
static constexpr DWORD LIST_WATCH_POLL_MS = 200;
// カーソルがアイコン・ポップアップの外に連続でこの tick 数（約 400ms）観測されたら閉じる
static constexpr int   LIST_LEAVE_TICKS   = 2;
// 表示直後に離脱カウントを据え置く tick 数（約 1 秒）
// 高 DPI 環境で、OS のホバー通知が届く前の左クリックで一覧を開いた場合の防御。
// アイコン上の判定材料（g_iconHovered とアイコン矩形）が両方とも未成立でも、
// この据え置きの間に NIN_POPUPOPEN が届けば閉じずに済む
static constexpr int   LIST_SHOW_GRACE_TICKS = 5;

// 即時ポーリングの抑制間隔（前回のポーリング試行から、成否を問わずこの時間内は即時ポーリングを延期する）
static constexpr DWORD FORCE_POLL_COOLDOWN_MS = 60'000;

// 通知音のデフォルトファイル名（exe 同フォルダに配置）
static constexpr wchar_t DEFAULT_SOUND_FILE[] = L"sound.wav";

// 通知音 WAV ファイルの最大サイズ（バイト）。これを超えると不正ファイル扱いで読み込みを拒否する。
static constexpr DWORD MAX_WAV_FILE_BYTES = 16u * 1024 * 1024;

// 円周率（MSVC では M_PI に _USE_MATH_DEFINES が必要なため自前定義）
static constexpr double PI = 3.14159265358979323846;

// エラー Toast の最小間隔（30 分）
static constexpr ULONGLONG ERROR_TOAST_COOLDOWN_MS = 30uLL * 60 * 1000;

// stale 判定のしきい値（1 時間）
// ループが目覚めた時点で前回ポーリングからこの時間が経過していた場合、stale としてログに残す。
// スリープ復帰は WM_POWERBROADCAST の forcePoll が主経路で、本判定はその補足検知にあたる。
static constexpr ULONGLONG STALE_POLL_THRESHOLD_MS = 3'600'000ULL;

// チケットなし時の一覧表示文言（クリックでクエリ画面を開く）
static constexpr wchar_t NO_ISSUES[] = L"チケットはありません";

// 設定ファイル名（exe 同フォルダ。local が同名キーをキー単位で上書きする）
static constexpr wchar_t CONFIG_FILENAME[]       = L"redntfy.toml";
static constexpr wchar_t CONFIG_LOCAL_FILENAME[] = L"redntfy.local.toml";

// データディレクトリ名（%LOCALAPPDATA% 直下。getDataDir を参照）
static constexpr wchar_t DATA_DIR_NAME[] = L"redntfy";

static constexpr wchar_t TRAY_CLASS_NAME[] = L"redntfy_tray";

// 検知済み状態の永続化ファイル名（データディレクトリに保存）
static constexpr wchar_t STATE_FILENAME[] = L"state.json";

// ピン留めの永続化ファイル名（データディレクトリに保存）
static constexpr wchar_t PINS_FILENAME[] = L"pins.json";

// 非表示チケットの永続化ファイル名（データディレクトリに保存。チケット id の JSON 配列のみ）
static constexpr wchar_t HIDDEN_FILENAME[] = L"hidden.json";

// シャットダウンフラグ（メインスレッド・WndProc・ポーリングスレッドから参照）
static std::atomic<bool> g_shutdownRequested{false};

// 音声通知の有効/無効フラグ（レジストリで永続化、トレイメニューの親項目）
static std::atomic<bool> g_soundEnabled{true};

// マイク/カメラ使用中の音声自動ミュートフラグ（レジストリで永続化）
static std::atomic<bool> g_muteInMeeting{true};

// 担当者が自分個人のチケットだけを対象とするフラグ（レジストリで永続化、トレイメニュー）
// グループ担当（query_ids 設定時は未割当・他ユーザ担当も）のチケットを一覧・バッジ・通知から外すためのもの。
// 取得と state.json は常に全件のまま扱い、表示と通知の直前だけで絞る。
// 追跡集合そのものを絞ると、OFF に戻したとき state.json に無い id が「新規」と誤検知される。
// 対価として、ON 中に抑止した更新は state.json に記録済みのため OFF に戻しても再通知されない。
static std::atomic<bool> g_assignedToMeOnly{false};

// 一覧の並び順（トレイメニュー「並び順」のラジオ 5 択。レジストリ ListSort で永続化）
// 値は IDM_SORT_* の連番と CheckMenuRadioItem の対応に使うため、0 から欠番なく振る。
// PriorityDue（優先度順（期日考慮））は、期日が当日以前の行の順位を「最上位の 1 つ下」まで繰り上げて
// 優先度順に並べる。（優先度が低いまま期日を過ぎた行が埋もれるのを防ぐ。詳細は buildListRows）
// 繰り上げで多数の行が上位に集まると結局埋もれるため、優先度順とは独立の方式にして使うかを選べるようにする。
enum class ListSort { Updated = 0, Due = 1, Created = 2, Priority = 3, PriorityDue = 4 };
static constexpr ListSort LIST_SORT_LAST = ListSort::PriorityDue;  // 範囲判定の上端（末尾の値）
// 現在の並び順（ListSort の整数値。範囲外は buildListRows が Updated として扱う）
// 期日順のタイブレークは期日昇順・期日なし末尾・同日は更新日時降順。作成日順と優先度順の
// 同順位はこの期日順規則で安定させる。
static std::atomic<int> g_listSort{static_cast<int>(ListSort::Updated)};

// バージョン未指定のチケットを一覧・バッジ・通知から除外するトグル（レジストリ永続化）
// 期日が設定されているチケットは「時限のある未来課題」として、バージョン未指定でも残す。
// 取得と state.json は常に全件のまま扱い、表示と通知の直前だけで絞る。
// 追跡集合そのものを絞ると、OFF に戻したとき state.json に無い id が「新規」と誤検知される。
// 対価として、ON 中に抑止した更新は state.json に記録済みのため OFF に戻しても再通知されない。
static std::atomic<bool> g_excludeNoVersion{false};

// 非表示チケットを一覧から除外するトグル（レジストリ永続化。既定 OFF ＝グレー＋取消線で表示）
// ON で g_hiddenIds のチケットを一覧に出さない。OFF では非活性色（グレー）＋取消線で参考表示する。
// 未処理件数・未読件数・通知は本トグルと無関係に常に非表示チケットを除外する。
// （「見なくて良いもの」の意思表示は id 単位の g_hiddenIds 側が持ち、本トグルは見え方だけを変える）
static std::atomic<bool> g_excludeHidden{false};

// ホバーで一覧を自動表示するトグル（レジストリ永続化。既定 ON）
// OFF は hover_delay_ms を無視してホバーでは表示しない。（左クリックでの表示は従来どおり）
static std::atomic<bool> g_hoverPopupEnabled{true};

// 自分の操作による起票・更新を通知抑止するトグル（レジストリ永続化。既定 ON）
// selectNotifyTargets の 3 か所の判定（新規流入の起票者、新規流入の直近更新者、既存更新の更新者）を
// 一括で ON/OFF する。抑止対象になったチケットも state.json には全件記録するため、
// OFF に戻したときに再通知は起きない。抑止した件数は「今すぐ更新」の応答 Toast に出す。
// 一覧に出す行と並び順は本トグルの影響を受けない。
// 抑止したチケットは未読に記録しないため、以後のポーリングのバッジと一覧の太字には影響する。
static std::atomic<bool> g_muteOwnChanges{true};

// トレイウィンドウのハンドル（メインスレッドで作成し、ポーリングスレッドなどのワーカースレッドが参照）
static HWND g_hWnd = nullptr;

// トレイのポップアップ表示中フラグ（一覧ポップアップ可視、または右クリックメニュー表示中。
// ツールチップ・バッジ更新の抑制用）
static std::atomic<bool> g_popupShowing{false};

// ホバー遅延（ms、0〜5000 にクランプ済み）。起動時に loadConfig の値を反映し以降不変
static std::atomic<DWORD> g_hoverDelayMs{static_cast<DWORD>(DEFAULT_HOVER_DELAY_MS)};

// ホバー自動表示直後のクリック猶予（ms、0〜5000 にクランプ済み）。
// 起動時に loadConfig の値を反映し以降不変
static std::atomic<DWORD> g_hoverClickGuardMs{static_cast<DWORD>(DEFAULT_HOVER_CLICK_GUARD_MS)};

// 一覧ポップアップの開閉制御。トレイ WndProc スレッドのみが読み書きするため atomic 不要
// g_listOutsideTicks：カーソルがアイコン・ポップアップ矩形の外に居た連続 tick 数
// g_hoverShownAt：ホバーで自動表示した時刻（GetTickCount64）。左クリック表示とクローズで
//   0 に戻す。（不変条件：非 0 はホバー起点の一覧が表示中のときだけ）
//   ホバー自動表示直後の左クリックを「閉じる」と解釈しないための判定に使う
// g_iconHovered：カーソルがアイコン上に留まっていると OS が通知中か。NIN_POPUPOPEN で
//   立て、NIN_POPUPCLOSE で下ろす。離脱監視の「アイコン上」判定に使う。（DPI 非対応
//   プロセスではカーソル座標とアイコン矩形の突き合わせが高 DPI で成立しないため、
//   OS の判定を正とする）
// g_hoverSuppressed：明示クローズ後、カーソルがアイコンを離れる（NIN_POPUPCLOSE）まで
//   ホバー再表示を抑止するフラグ。（NIN_POPUPOPEN の再送条件は文書化されておらず、
//   閉じた直後の微動で再送されても開き直さないための備え）
// g_trayV4：NIM_SETVERSION(NOTIFYICON_VERSION_4) の成否。失敗時は旧方式（生マウス
//   メッセージ）のコールバックが届くため、右クリック・左クリックの判定を旧方式へ切り替える
static int       g_listOutsideTicks  = 0;
static ULONGLONG g_hoverShownAt      = 0;
static bool      g_iconHovered       = false;
static bool      g_hoverSuppressed   = false;
static bool      g_trayV4            = false;

// 行の右クリックメニュー（と終了の確認ダイアログ）の表示中
// モーダルループ中も IDT_LIST_WATCH は配送され、カーソルがメニュー上（一覧の矩形外）にあると
// 離脱と数えて一覧を閉じてしまうため、この間は離脱監視を止める。
static bool  g_rowMenuOpen = false;

// スリープ復帰・ロック解除・NIC 変化時の即時ポーリングフラグ
static std::atomic<bool> g_forcePoll{false};

// スリープ復帰起点のポーリングを示すフラグ（g_forcePoll と同時に立て、取得時に消費する）
// 復帰直後は回線の再確立前で取得が失敗しやすいため、この取得の失敗は接続エラー Toast を出さない。
// 取得中に復帰して立った場合は、進行中の取得と復帰後の最初の取得の両方で失敗を抑止する。
// （60 秒後の自動リトライで失敗が続けば通常どおり出す。「今すぐ更新」が重なった場合は Toast を優先する）
static std::atomic<bool> g_resumePoll{false};

// トレイメニュー「今すぐ更新」の即時ポーリングフラグ
// 明示のユーザ操作のため、g_forcePoll と違い休止時間帯・クールダウンの抑止を受けない
static std::atomic<bool> g_manualPoll{false};

// 操作の結果を一覧へ反映する即時ポーリングのフラグ
// 登録欄でチケットを登録した直後と、一覧の行メニューでチケットを更新した直後に立てる。
// 明示操作の結果を一覧へ反映するため休止時間帯・クールダウンを無視するが、
// 「今すぐ更新」と違い応答 Toast・エラー Toast の強制・メタ情報の再取得は行わない
static std::atomic<bool> g_reflectPoll{false};

// 前回ポーリング成功時刻（GetTickCount64、stale 判定専用。取得成功時のみ更新する）
// 即時ポーリングのクールダウンには使わない。そちらは試行時刻（g_lastPollAttemptTick）が基準。
static std::atomic<ULONGLONG> g_lastPollTick{0};

// 前回ポーリング試行時刻（GetTickCount64、即時ポーリングのクールダウン判定用。0 = 未試行）
// 成功時刻（g_lastPollTick）と分ける理由は、初回成功前でも NIC 変化の連発を抑止するため。
// 成功時刻を基準にすると、初回が失敗し続ける間はクールダウンが一度も成立しない。
// GetTickCount64 はシステム起動からの経過時間のため、0 との減算は意味を持たない。
// 未試行（0）はクールダウン対象外として扱う。
static std::atomic<ULONGLONG> g_lastPollAttemptTick{0};

// 前回エラー Toast 表示時刻（GetTickCount64、スパム防止用。0 = 未表示）
// GetTickCount64 はシステム起動からの経過時間のため、初期値 0 との減算比較は
// 「起動後 30 分間はすべて抑制」という誤動作になる。0 は必ずセンチネルとして特別扱いする。
static std::atomic<ULONGLONG> g_lastErrorToastTime{0};

// 無効モードの原因（設定不備の分類）
// None 以外のとき無効モード：ポーリング停止・トレイは app-disable.ico・「今すぐ更新」非活性。
// 起動時の静的検査（wmain）または実行時の確定的判定（401/404）で一度だけ None 以外になり、
// ホットリロードしない仕様のため復帰は再起動のみ。（プロセス生存中に None へは戻らない）
// atomic<int> にするのは atomic<enum class> が処理系依存で non lock-free になり得るため。
enum class DisabledReason : int {
    None            = 0,
    InvalidUrl      = 1,  // url 未設定または非 http(s)（静的検査のみ）
    InvalidApiKey   = 2,  // api_key 未設定（静的）または実行時 HTTP 401
    InvalidQueryIds = 3,  // 実行時 HTTP 404（query_ids 設定時のみ。未設定はフォールバックモードで正常動作）
};
static std::atomic<int> g_disabledReason{ static_cast<int>(DisabledReason::None) };

// 現在の無効モード原因を返す
static DisabledReason disabledReason() {
    return static_cast<DisabledReason>(g_disabledReason.load());
}

// 無効モード中かを返す
static bool isDisabled() {
    return disabledReason() != DisabledReason::None;
}

// TaskbarCreated メッセージ ID（エクスプローラ再起動対策）
static UINT WM_TASKBAR_CREATED = 0;

// ==================== データ構造 ====================

// 一覧の表示に使うチケットの属性（Issue と PinEntry の共通部分）
// 取得集合のチケット（Issue）とピン留めのキャッシュ（PinEntry）が同じ属性を持つため、
// 基底にまとめて一覧行の組み立て（buildListRows）とピンへの複写（setIssueState）を 1 経路にする。
// フィールドを足すときはここに足せば、両方の型と setIssueState でのピンへの複写に同時に効く。
// （個別の追記が要るのは、永続化の形式を持つ savePins・loadPins の入出力、未確定の値で保存済みの値を
// 潰さないよう項目ごとに書き込む refreshPins、一覧の行に使う属性なら ListRow と buildListRows の baseRow）
// updated_on は UTC ISO 8601（"YYYY-MM-DDTHH:MM:SSZ"）のため、文字列の辞書順比較で新旧を判定できる。
struct IssueView {
    int         id        = 0;
    std::string subject;
    std::string projectName;       // 一覧の表示専用。通知判定にも state.json にも使わない。ピンは集合外でも表示できるよう永続化
    std::string updatedOn;
    bool        closed    = false; // status.is_closed（一覧で打ち消し線表示）
    std::string dueDate;           // due_date（"YYYY-MM-DD"、期限なしは空。一覧の日付表示に使う）
    std::string createdOn;         // created_on（UTC ISO 8601。作成日順の並べ替えと ✨ の判定に使う。辞書順比較可。旧形式のピンは空で ✨ なし）
    int         priorityId = 0;    // priority.id（優先度順の並べ替え・行背景の強調・行メニューの現在値に使う。0 = 不明）
    bool assignedToGroup = false;  // 担当がグループ（一覧の 👥 マーカー。取得後にグループ id 集合と突合して設定）
    bool isBugTracker    = false;  // トラッカーが bug_trackers に一致（一覧の 💥 マーカー。パース時に判定）
    // 最終更新者・起票者・最後のコメント投稿者の表示名（resolveUpdaters が journals から確定する）
    std::string updaterDisplay;    // 一覧の {lastname} 用（姓。取得できない場合はフルネーム）
    std::string updaterFirst;      // 一覧の {firstname} 用（姓と違いフォールバックせず、未取得は空）
    std::string authorDisplay;     // 一覧の {author} 用（起票者の姓。取得できない場合はフルネーム）
    std::string commenterDisplay;  // 一覧の {commenter} 用（最後のコメント投稿者の姓。コメントなしは空）

    bool operator==(const IssueView&) const = default;
};

// Redmine チケット 1 件分
struct Issue : IssueView {
    // 等価比較は禁止する。（基底の == に解決されて表示属性しか比べず、全体比較と誤認するため）
    bool operator==(const Issue&) const = delete;

    int         authorId  = 0;     // 自分の起票を通知対象から外すために保持する
    std::string authorName;        // 起票者名（新規流入 Toast の表示用。更新者名が取れない場合のフォールバック）
    int         assignedToId = 0;  // 担当者 id（0 = 未割当）
                                   // Redmine はユーザとグループが同一 id 空間のため、自分の id と
                                   // 一致するかを見るだけでグループ担当を弾ける。型の判別は不要。
    std::vector<int> queryIds;     // このチケットが現れた保存クエリ id（昇順）。クエリ流入の検知に使う
    bool hasFixedVersion = false;  // fixed_version が JSON に含まれ非 null。バージョンフィルタで見る
    int  trackerId = 0;            // トラッカー id（バージョン欄の有無判定用。0 = 不明）
    int  projectId = 0;            // プロジェクト id（バージョン欄の有無判定用。0 = 不明）
    // バージョン欄がこのチケットに設けられているか（取得後にポーリングスレッドが付与）
    // トラッカーで欄が無効、またはプロジェクトに open のバージョンがなければ false。
    // false のチケットは「バージョン未指定の除外」の対象にしない。（設定しようがないため）
    // 不明・判定不能時は true = 従来どおり除外対象。
    bool hasVersionField = true;
    // 最終更新者（resolveUpdaters が journals から確定する。journal なし・journal を伴わない更新では 0 と空のまま。
    // 起票者で代替するのは IssueView の表示名だけ）
    int         updaterId = 0;     // 自分の操作による通知の抑止判定に使う（0 = 未確定）
    std::string updaterName;       // フルネーム（Toast の「更新：○○」表示用）
    // 最終更新者が自分のとき、前回ポーリング以降に主要変更をした未返信の他人（selectOthersChange の結果。
    // 0 と空 = なし）。自分の操作による抑止から外し、Toast に名前を出すために使う
    int         otherChangerId = 0;
    std::string otherChangerName;
    // 最後の主要変更（説明・担当者・ステータスの変更かコメントの journal。一覧の 🆙 用。resolveUpdaters が確定）
    std::string changeOn;          // その journal の created_on（UTC ISO 8601。主要変更なし・未取得は空）
    int         changerId = 0;     // その journal の投稿者 id（0 = 主要変更なし・未取得）
};

// ピン留め 1 件分（IssueView の全属性を永続化する）
// id 以外もキャッシュするのは、起動直後や API 失敗時にもピンだけは一覧に出せるようにするため。
// 等価比較は IssueView の既定実装（全フィールド一致）で、refreshPins の変更検知が使う。
// 既定実装にする理由は、フィールド追加時に比較の追記漏れで更新が黙って捨てられるのを防ぐため。
struct PinEntry : IssueView {
    bool operator==(const PinEntry&) const = default;
};

// 一覧行フォーマットの要素種別（FormatToken::element の値）
enum FormatElement {
    FMT_LITERAL = -1,  // リテラル文字列（未知プレースホルダの原文もこれで保持）
    FMT_ID, FMT_LASTNAME, FMT_FIRSTNAME, FMT_AUTHOR, FMT_COMMENTER, FMT_GROUP, FMT_PROJECT,
    FMT_DUE, FMT_NEW, FMT_BUG, FMT_SUBJECT, FMT_AGO, FMT_LEFT,
};

// list_format の解析済みトークン
// 起動時に 1 回解析して保持し、行組み立て（buildIssueLabel）はこの列の走査だけで済ませる。
struct FormatToken {
    std::wstring literal;              // FMT_LITERAL のときの出力文字列
    int          element = FMT_LITERAL;
    int          maxChars = 0;         // 最大文字数（0 = 切り詰めなし）
    int          sizePct  = 100;       // "@" 指定の文字サイズ（基準フォントに対する百分率。50〜100）
    bool         alert    = false;     // 末尾 "!" 指定。期限切れ行でこの要素を赤の半太字にする
};

// list_format の既定値
// 番号、新規・更新マーカー、起票者/最後のコメント投稿者、グループ担当マーカー、[プロジェクト名]、期日、
// バグマーカー、件名、残り日数の並び。名前を最終更新者でなく起票者と
// コメント投稿者にするのは、優先度・期日の変更だけで名前が操作者に変わらないようにするため。
// マーカーを番号の直後に空白なしで置くのは、マーカーのない行も同じ幅を確保する {new} と組み合わせて
// 起票者名の位置を全行で揃えるため。
// 期限切れ行で赤にするのは期日、件名、残り日数とする。
// 残り日数は件名より目立たせないため 90% に縮めて末尾に置く。
// 経過日数 {ago} は既定に含めない。（トークン自体は有効）
static constexpr wchar_t LIST_FORMAT_DEFAULT[] =
    L"#{id}{new}{author}/{commenter}  {group}[{project:5}] {due!} {bug}{subject:40!}{left@90!}";

// フォールバックモード（query_ids 省略）の擬似クエリ id
// Redmine のクエリ id は正の整数のため 0 は衝突しない。state.json の queries／
// 各チケットの所属クエリにそのまま流し、流入検知・黙って採用の既存ロジックに乗せる
static constexpr int FALLBACK_QUERY_ID = 0;

// loadConfig の戻り値
struct Config {
    // [redmine] 接続設定（url・api_key は必須。いずれか欠けると無効モードで常駐する）
    std::wstring redmineUrl;       // Redmine の URL（末尾スラッシュを除去して保持する）
    std::wstring apiKey;           // 個人 API アクセスキー（環境変数 REDMINE_API_KEY が設定ファイルより優先）
    bool apiKeyFromEnv = false;    // apiKey を環境変数から採ったか（無効モードの案内文言の切り替えに使う）
    // 追跡対象のグローバル保存クエリ id（省略可。設定の記述順を保持し std::set にしない）
    // 先頭要素は「代表クエリ」で、複数件 Toast と一覧フッタから開く URL に使う。
    // 空のときはフォールバックモードとして、自分（と所属グループ）が担当のチケットを追跡する。
    std::vector<int> queryIds;
    // 登録欄へ明示する登録先（識別子または数値 id）。空ならログイン名から自動判定する（g_registerProject を参照）
    std::wstring registerProject;
    // 一覧の行メニュー「チケットを終了」で設定するステータス id（0 = 未設定。メニューに項目を出さない）
    // Redmine のステータス id はサーバごとに異なり、名前からの推測は誤った状態へ更新しかねないため明示設定とする。
    int closeStatusId = 0;

    // 添字は JST（UTC+9）固定の時。OS のタイムゾーン設定に依存しない。
    // 待機時間の計算と、ログに出す次回ポーリング予定時刻はローカル時刻基準。
    std::vector<int>          schedule;         // 24 要素（0 時〜23 時の 1 時間あたりポーリング回数、0 で休止）
    int                       listLimit;        // 一覧の非ピン表示件数（デフォルト 20。ピンと非表示は本値の予算外）
    // 一覧の行フォーマット（解析済みトークン列。既定は LIST_FORMAT_DEFAULT）
    std::vector<FormatToken>  listFormat;
    // 💥 を付けるトラッカー名（* のワイルドカード可。既定は空＝どのチケットにも付けない）
    // 比較対象の Redmine のトラッカー名が UTF-8 のため、wstring へ変換せず持つ
    std::vector<std::string>  bugTrackers;
    std::vector<std::wstring> duckTargets;      // 通知音再生中にミュートするプロセス名
    // バージョン欄判定情報（トラッカー定義・プロジェクトのバージョン定義）の再取得間隔（時間）
    // 超過していたら次のポーリングで直ちに再取得する。デフォルト 24。（1〜168）
    int versionMetaRefreshHours;
    // 一覧の ✨ と 🆙 を付ける期間（✨ は起票から、🆙 は他人の最後の主要変更からの時間。0〜720、0 でどちらも付けない、デフォルト 24）
    int newMarkHours;
    // ホバーで一覧を表示するまでの遅延（ms、0〜5000、0 で即時、デフォルト 100）
    long long hoverDelayMs;

    // ホバー自動表示直後にアイコン左クリックを無視する猶予（ms、0〜5000、0 で無効、デフォルト 300）
    long long hoverClickGuardMs;

    // 一覧の表示・非表示を切り替えるグローバルショートカットキー（"Ctrl+Shift+Win+R" 形式の未解析の文字列）
    // キー不在は DEFAULT_TOGGLE_HOTKEY、空文字は無効。書式の検証と登録は registerToggleHotkey が行う。
    std::wstring toggleHotkey;

    // [guard] ガードトーン設定（BLE ヘッドホン対処）
    int   guardToneMs;      // ガードトーン長（冒頭・末尾共通、ms。0 で無効、デフォルト 1500）

    // [loudness] ラウドネスノーマライズ設定
    bool  loudnessEnabled;      // ノーマライズ有効/無効（デフォルト true）
    float loudnessTarget;       // 目標ラウドネス LUFS（デフォルト -16.0）
    float loudnessPeakCeiling;  // ピーク上限（デフォルト 0.891 = -1dBFS）

    // [update] 更新チェック設定
    bool  updateCheckEnabled;   // 起動時の GitHub リリースチェック有効/無効（デフォルト true）
};

// ノーマライズ済み WAV データキャッシュ（起動時に 1 回だけ構築する）
struct WavCache {
    std::vector<int16_t> samples;
    WAVEFORMATEX         fmt;
    bool                 valid = false;
};
static WavCache g_wavCache;

// ポーリングスレッド → WndProc スレッド：チケット一覧の受け渡し（g_mtx で保護）
static std::mutex              g_mtx;
static std::vector<Issue>      g_issues;   // updated_on 降順ソート済み
static std::vector<PinEntry>   g_pins;     // ピン留め（g_mtx で保護。上限なし）
// Redmine の優先度 1 件分（/enumerations/issue_priorities.json の 1 要素）
struct PriorityEntry {
    int         id = 0;
    std::string name;             // 登録欄の優先度コンボの表示名
    int         position = 0;     // 順位（大きいほど高優先。API が position を返さないため配列の添字 + 1）
    bool        isDefault = false; // is_default（登録欄の既定選択）
    bool        active = true;     // active（false は新規登録に選べない。並べ替えの順位表には残す）
};
// 登録に選べる優先度の一覧（g_mtx で保護。active のみ、順位昇順＝低→高。登録欄の優先度コンボの選択肢になる）
// ポーリングスレッドが resolvePollMetadata で /enumerations/issue_priorities.json から
// セッション 1 回だけ確定してコピーする。空 = 未取得または有効な優先度なしで、登録欄は優先度コンボを隠して
// priority_id を送らない。（Redmine の既定に任せる）永続化しない。（Redmine 側の変更は再起動で追従する）
static std::vector<PriorityEntry> g_priorities;
// 優先度 id → 順位（g_mtx で保護。g_priorities と同時に確定する。buildListRows が優先度順の並べ替えに読む）
// 無効化済み（active = false）の優先度も含める。（その優先度を持つ既存チケットを正しい順位で並べるため）
// 空（未取得）や未知 id は priority id を順位に使って縮退する。
static std::unordered_map<int, int> g_priorityPositions;

// 起動設定（wmain で loadConfig 直後・スレッド起動前に 1 回だけ設定し、以降は不変。
// ホットリロードしないため、スレッド起動後は全スレッドからロック無しで読み取ってよい）
static Config                  g_currentConfig;

// 未読チケットの id 集合（g_mtx で保護。一覧の太字表示とバッジ（未読あり）の唯一の根拠）
// 通知対象になった id を入れ、一覧の行クリックかホット行の Enter でそのチケットを開いた時だけ取り除く。
// 今回の取得の後に開いたチケット（g_openedSinceFetch）は、通知対象になっても入れない。
// 一覧を開いただけでは既読にしない。（開いたことは読んだことではない）
// バッジは buildListRows が返す行、すなわち一覧に出る行だけから判定する。
// そのため list_limit の窓外と LIST_ROW_MAX の打ち切りで落ちた id は数にも太字にも出ない。
// （打ち切りは非表示・ピンを先に落とすため、通常行の未読が落ちるのは両者を使い切った後だけ）
// （表示できない行でバッジが消せなくなるのを防ぐため、表示範囲を件数の基準に揃えた）
// 追跡集合から外れた id も同様に出ないが、ピン留め行は一覧に残るため数に入る。
// 刈り取りはしないので、再び一覧に出た時点で未読として現れる。
// 永続化しない。
static std::unordered_set<int> g_unreadIds;

// 直近に成功した取得の後に一覧から開いたチケットの id 集合（g_mtx で保護）
// 取得から未読の記録までの間に開いたチケットを、後から未読に戻さないために使う。
// ポーリングスレッドが取得の成功直後に空にする。（取得の開始時に空にすると、取得中に開いたチケットの、開いた後の更新を見落とす）
static std::unordered_set<int> g_openedSinceFetch;

// 非表示チケットの id 集合（g_mtx で保護。hidden.json で永続化）
// 一覧の行右クリックメニューの状態ラジオ（setIssueState）で出入りする。
// 含まれる id は通知（Toast・音・未読）の対象外で、未処理件数にも数えない。
// ピン留めとは排他。（非表示にするとピンは解除され、ピン留めにすると非表示は解除される）
// クエリの取得集合から外れた id はポーリング成功時に自動削除する。（pruneHidden。
// 後日クエリへ戻ったチケットは通常状態で再出現し、必要なら改めて非表示にする）
static std::unordered_set<int> g_hiddenIds;

// 登録先プロジェクトの表示名（g_mtx で保護。空 = 未確定または登録先なし）
// 一覧ではこの名前のチケットの {project} を空にする。（通常は自分の個人プロジェクトで、名前が情報にならないため）
// 判定は名前の一致で行う。集合外ピン（PinEntry）はプロジェクト id を持たず名前しか比べられないため、
// 取得集合の行も同じ規則に揃える。同名の別プロジェクトの名前も省くが、登録先プロジェクト名の重複は起きないものとして許容する。
// ポーリングスレッドが resolvePollMetadata でセッション 1 回だけ確定する。
static std::string g_personalProjectName;

// 自分の Redmine user id（0 = 未取得＝自分の操作の除外判定なし。passesAssigneeFilter も全件通す）
// ポーリングスレッドが resolvePollMetadata で /users/current.json から取得し、成功するまで毎周回再試行する。確定後は再取得しない。
// ポーリングスレッドが書き込み、担当者フィルタのため WndProc スレッドも読むので atomic とする。
static std::atomic<int>        g_myUserId{0};

// 一覧・バッジ・通知に出す対象かを判定する（トレイメニューの「担当がグループのチケットを除外」）
// ON のときは担当者が自分個人のチケットだけを通し、グループ担当・他ユーザ担当・未割当は除外する。
// メニュー名がグループだけを挙げるのは、既定の取得（assigned_to_id=me）で自分以外に残るのが
// グループ担当だけだからだ。query_ids で未割当や他ユーザ担当を含むクエリを追跡する場合は、それらも除外される。
// user id が未取得（0）の間はフィルタを一時的に無効化して全件通す。判定不能を理由に
// 一覧が空になる方が実害が大きいため、既存の「判定できないものは通知側に倒す」方針と揃える。
static bool passesAssigneeFilter(const Issue& is) {
    int me = g_myUserId.load();
    if (!g_assignedToMeOnly.load() || me == 0) return true;
    return is.assignedToId == me;
}

// 一覧・バッジ・通知に出す対象かを判定する（トレイメニューの「バージョン未指定のチケットを除外」）
// バージョン未指定でも以下は通す：
// - 期日あり（時限のある未来課題）
// - バージョン欄がそもそも無いチケット（トラッカーで欄が無効、またはプロジェクトに
//   open のバージョンがない。設定しようがないものは「将来の課題」と見なせない）
// 「将来の課題として起票しておいた」チケットを日常の一覧から外すのが本フィルタの意図。
static bool passesVersionFilter(const Issue& is) {
    if (!g_excludeNoVersion.load()) return true;
    return is.hasFixedVersion || !is.dueDate.empty() || !is.hasVersionField;
}

// トレイアイコンの表示状態（通常／未読バッジ付き／無効モード）
// NIM_MODIFY の無駄な呼び出しを抑制するために直前の状態を保持する
enum class TrayIconStyle { Normal, NormalBadged, Disabled };
static TrayIconStyle           g_trayIconStyle    = TrayIconStyle::Normal;
// updateTrayTooltip のリエントランシーガード
// Shell_NotifyIconW が内部でメッセージポンプして WM_TIMER 等を呼ぶことへの対処
static bool                    g_tooltipUpdating  = false;

// 更新チェック結果（起動時に 1 回書き込まれ、以降は読み取り専用）
static std::atomic<bool>  g_updateAvailable { false };
static std::wstring        g_latestVersion;   // g_mtx で保護

// 通知音再生スレッドのハンドル
//
// アクセスは launchSound（呼び出し元は pollThreadFunc）と、wmain のシャットダウン処理
// （pollThread.join() の後）に限定する。ポーリングスレッド終了後にのみメインスレッドが
// 触るため並行アクセスがなく、ミューテックス保護は不要。新たな呼び出し箇所を追加する
// 場合はこの排他条件が保たれることを確認すること。
static HANDLE g_soundThread = nullptr;
static std::atomic<bool> g_ducking { false };

// exe ディレクトリパス（wmain 起動時に確定し、WndProc スレッドからも参照する）
// 設定ファイル・通知音の置き場。
static std::wstring g_exeDir;

// データディレクトリパス（wmain 起動時に確定し、WndProc スレッドからも参照する）
// state.json・pins.json・hidden.json・logs の置き場。内訳は getDataDir を参照。
static std::wstring g_dataDir;

// 一覧ポップアップのチケット行描画用フォント（initMenuFonts で初期化）
static HFONT g_hMenuFont     = nullptr;
static HFONT g_hMenuFontBold = nullptr;  // 未読行用の太字（フェイス・サイズは g_hMenuFont と同一）
static HFONT g_hMenuFontSemiBold = nullptr;  // ラベル内の部分強調用（同上）

// 通知音再生スレッドへの受け渡し用コンテキスト
// ダッキング操作（duck/unduck）はすべて soundThread 内で実行する。
// ISimpleAudioVolume を取得したスレッドと別スレッドで Release すると、
// COM スレッド境界をまたいだプロキシ解放となり潜在リスクがあるため、
// 取得・復元・解放をすべて同一スレッドに集約する。
struct SoundContext {
    Config cfg;
};

// ==================== テスト用の起動 ====================

static constexpr wchar_t TEST_DIR_OPTION[]  = L"--test-dir";
static constexpr wchar_t TOAST_RECORD_FILENAME[] = L"toasts.log";

static std::wstring g_testDir;

// 起動引数の解釈（--test-dir の指定に誤りがあれば false）
static bool parseArgs(int argc, wchar_t** argv) {
    if (argc < 2 || wcscmp(argv[1], TEST_DIR_OPTION) != 0) return true;
    if (argc != 3 || !PathIsDirectoryW(argv[2])) return false;
    g_testDir = argv[2];
    return true;
}

// 常用のインスタンスと衝突しない、Job・ウィンドウクラス・レジストリキーの名前
static std::wstring instanceName(const wchar_t* base) {
    return g_testDir.empty() ? std::wstring(base) : std::wstring(base) + L"_test";
}

// ==================== ユーティリティ ====================

// exe のあるディレクトリパスを取得する（テスト用の起動では --test-dir のディレクトリ）
static std::wstring getExeDir() {
    if (!g_testDir.empty()) return g_testDir;
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    PathRemoveFileSpecW(path);
    return path;
}

// データディレクトリ（%LOCALAPPDATA%\redntfy）のパスを取得し、無ければ作成する
// アプリが書き出すファイル（state.json・pins.json・hidden.json・logs）の置き場。
// exe 同フォルダに置かないのは、Scoop の更新でバージョン別ディレクトリが切り替わっても
// ピン留め・非表示・ログを引き継ぐためと、Program Files 等の書き込み不可の展開先でも
// 動かすため。ユーザが編集する設定ファイルは Scoop の persist と整合させて exe 同フォルダのまま。
// 既知フォルダを解決できない、またはディレクトリを作成できなければ空文字を返す。
// （ログも状態も残せないため呼び出し側は起動を中止する）
// テスト用の起動では --test-dir のディレクトリを返す。
static std::wstring getDataDir() {
    if (!g_testDir.empty()) return g_testDir;
    PWSTR base = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &base)))
        return {};
    std::wstring dir = std::wstring(base) + L"\\" + DATA_DIR_NAME;
    CoTaskMemFree(base);
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return {};
    return dir;
}

// SYSTEMTIME を ULARGE_INTEGER（100 ナノ秒単位）に変換する
static ULARGE_INTEGER systemTimeToUli(const SYSTEMTIME& st) {
    FILETIME ft = {};
    SystemTimeToFileTime(&st, &ft);
    return ULARGE_INTEGER{ ft.dwLowDateTime, ft.dwHighDateTime };
}

// ULARGE_INTEGER（100 ナノ秒単位）を SYSTEMTIME に変換する
static SYSTEMTIME uliToSystemTime(ULARGE_INTEGER uli) {
    FILETIME ft = { uli.LowPart, uli.HighPart };
    SYSTEMTIME st;
    FileTimeToSystemTime(&ft, &st);
    return st;
}

// SYSTEMTIME を指定時間（100 ナノ秒単位）だけシフトする
static SYSTEMTIME shiftSystemTime(SYSTEMTIME st, long long offsetHns) {
    auto uli = systemTimeToUli(st);
    uli.QuadPart += offsetHns;
    return uliToSystemTime(uli);
}

// JST オフセット（100 ナノ秒単位で +9 時間）
static constexpr long long JST_OFFSET_HNS = 9LL * 60 * 60 * 10000000LL;

// 100 ナノ秒単位の 1 日（通算日の算出用）
static constexpr long long HNS_PER_DAY = 24LL * 60 * 60 * 10000000LL;

// UTC SYSTEMTIME を JST SYSTEMTIME に変換する
static SYSTEMTIME utcToJst(SYSTEMTIME st) { return shiftSystemTime(st, +JST_OFFSET_HNS); }

// YYYYMMDD の整数と SYSTEMTIME の日付部分の相互変換
// 時刻部分は 0 で埋める。どちらも値の実在（2/31 等）は検証しない。
static int systemTimeToYmd(const SYSTEMTIME& st) {
    return st.wYear * 10000 + st.wMonth * 100 + st.wDay;
}
static SYSTEMTIME ymdToSystemTime(int ymd) {
    SYSTEMTIME st = {};
    st.wYear  = static_cast<WORD>(ymd / 10000);
    st.wMonth = static_cast<WORD>(ymd / 100 % 100);
    st.wDay   = static_cast<WORD>(ymd % 100);
    return st;
}

// ISO 8601（YYYY-MM-DDThh:mm:ss。末尾の Z は読み飛ばす）を SYSTEMTIME に読む
// 書式が合わなければ false。値の実在（2/31 等）は検証しない。
// （必要な呼び出し側が SystemTimeToFileTime の失敗で弾く）
static bool parseIsoDateTime(const std::string& iso, SYSTEMTIME& st) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
    if (sscanf_s(iso.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &s) != 6) return false;
    st = {};
    st.wYear   = static_cast<WORD>(y);
    st.wMonth  = static_cast<WORD>(mo);
    st.wDay    = static_cast<WORD>(d);
    st.wHour   = static_cast<WORD>(h);
    st.wMinute = static_cast<WORD>(mi);
    st.wSecond = static_cast<WORD>(s);
    return true;
}

// JST の今日を YYYYMMDD の整数で返す（期限日との比較用）
// 日付だけの比較なので、時刻を持たない due_date と粒度が揃う。JST 固定は utcToJst と同じ方針。
static int todayJstYmd() {
    SYSTEMTIME st;
    GetSystemTime(&st);
    return systemTimeToYmd(utcToJst(st));
}

// YYYYMMDD の日付に days 日を加えた日付を YYYYMMDD で返す（月末・年末・閏日をまたぐ加算用）
// 暦の計算は OS の FILETIME 変換に任せる。ymd が実在しない日付なら ymd をそのまま返す。
static int addDaysYmd(int ymd, int days) {
    SYSTEMTIME st = ymdToSystemTime(ymd);
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return ymd;
    ULARGE_INTEGER u;
    u.LowPart  = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    u.QuadPart += static_cast<ULONGLONG>(days) * HNS_PER_DAY;
    ft.dwLowDateTime  = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (!FileTimeToSystemTime(&ft, &st)) return ymd;
    return systemTimeToYmd(st);
}

// 期限日の表示情報
struct DueDateView {
    std::wstring text;            // 今年は "7/28"、他年は "2025/6/30"（期限なし・解釈不能なら空）
    bool         overdue = false; // 期限 ≦ 今日（JST）＝list_format で "!" を付けた要素を赤で描く
};

// Redmine の due_date（"YYYY-MM-DD"、期限なしは空）を表示情報へ変換する
// todayYmd は todayJstYmd() の値。呼び出し側で 1 回だけ求めて全行に使い、
// 一覧の途中で日付が変わって行ごとに判定が揺れることを防ぐ。
static DueDateView makeDueDateView(const std::string& due, int todayYmd) {
    DueDateView v;
    int y = 0, m = 0, d = 0;
    if (sscanf_s(due.c_str(), "%d-%d-%d", &y, &m, &d) != 3) return v;
    if (y < 1900 || m < 1 || m > 12 || d < 1 || d > 31) return v;
    // 今年以外は年を添える。月日だけでは期日順に並べた一覧が順不同に見える。
    // （例：2025-12-22 の次に 2026-04-09 が来ると「12/22 → 4/9」と読める）
    // 年込みも月日と同じ書式に揃える。（区切りは "/"、ゼロパディングなし）
    v.text = std::to_wstring(m) + L"/" + std::to_wstring(d);
    if (y != todayYmd / 10000) v.text = std::to_wstring(y) + L"/" + v.text;
    v.overdue = (y * 10000 + m * 100 + d) <= todayYmd;
    return v;
}

// UTC の SYSTEMTIME を JST の通算日（1601-01-01 起点の日数）へ変換する
// カレンダー日付差の算出用。YYYYMMDD 整数と違い月またぎの引き算がそのまま日数になる。
static long long jstDaySerial(const SYSTEMTIME& utc) {
    return static_cast<long long>(systemTimeToUli(utcToJst(utc)).QuadPart / HNS_PER_DAY);
}

// JST の今日を通算日で返す（経過日数表示の基準日）
// 呼び出し側で 1 回だけ求めて全行に使い、一覧の途中で日付が変わって表示が揺れることを防ぐ。
static long long todayJstDaySerial() {
    SYSTEMTIME st;
    GetSystemTime(&st);
    return jstDaySerial(st);
}

// updated_on（UTC ISO 8601）から一覧行の経過日数表示（{ago}）を作る
// JST のカレンダー日付差で「（今日）」「（昨日）」「（x 日前）」を返す。
// 解釈不能・空（旧形式 pins.json 由来のピン等）は空文字列を返し、何も表示しない。
// クロックずれで未来になったら「（今日）」へ丸める。
static std::wstring makeUpdatedAgoText(const std::string& updatedOn, long long todayDays) {
    SYSTEMTIME st;
    if (!parseIsoDateTime(updatedOn, st)) return L"";
    // 実在しない日付（2/31 等）や範囲外の時分秒は変換失敗で弾く。systemTimeToUli は
    // 変換失敗を検知せずゼロを返すため、ここで検証しないと通算日 0 との差が
    // 桁外れの「x 日前」表示になる
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return L"";
    long long diff = todayDays - jstDaySerial(st);
    if (diff <= 0) return L"（今日）";
    if (diff == 1) return L"（昨日）";
    return L"（" + std::to_wstring(diff) + L" 日前）";
}

// due_date（"YYYY-MM-DD"、期限なしは空）から一覧行の期日残り日数表示を作る
// JST のカレンダー日付差で、当日は「（今日中）」、未来は「（x 日前）」、過去は「（x 日遅れ）」を返す。
// 期限なし・解釈不能は空文字列を返し、何も表示しない。
// due_date は JST の日付そのものを表すため、utcToJst を通さず通算日へ換算して todayDays と比べる。
static std::wstring makeDueLeftText(const std::string& due, long long todayDays) {
    int y = 0, m = 0, d = 0;
    if (sscanf_s(due.c_str(), "%d-%d-%d", &y, &m, &d) != 3) return L"";
    // ymdToSystemTime を通さず直接入れる。（月・日が 2 桁を超える不正値を桁上がりで別の日付にしないため）
    SYSTEMTIME st = {};
    st.wYear  = static_cast<WORD>(y);
    st.wMonth = static_cast<WORD>(m);
    st.wDay   = static_cast<WORD>(d);
    // 実在しない日付（2/31 等）は変換失敗で弾く。（makeUpdatedAgoText と同じ理由）
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return L"";
    long long dueDays = static_cast<long long>(
        ULARGE_INTEGER{ ft.dwLowDateTime, ft.dwHighDateTime }.QuadPart / HNS_PER_DAY);
    long long diff = dueDays - todayDays;
    if (diff == 0) return L"（今日中）";
    if (diff > 0)  return L"（" + std::to_wstring(diff) + L" 日前）";
    return L"（" + std::to_wstring(-diff) + L" 日遅れ）";
}

// 現在時刻を Redmine の updated_on と同形式の UTC ISO 8601 文字列で返す
// ポーリングの取得開始時に呼び、state.json の polled_on に記録する。次回ポーリングで
// 「前回の取得開始以降の更新か」を辞書順比較で判定する。（取得〜保存の間に起きた更新を
// 次回の判定窓に含めるため、保存時刻ではなく取得開始時刻を記録する）
// ローカル時計とサーバ時計のずれはそのまま判定窓のずれになるが、秒〜分単位であり実害は無視できる。
static std::string nowUtcIso() {
    SYSTEMTIME st;
    GetSystemTime(&st);
    char buf[32];
    sprintf_s(buf, "%04u-%02u-%02uT%02u:%02u:%02uZ",
              st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

// Toast XML の特殊文字をエスケープし、XML 1.0 が禁じる文字を除去する
// 除去対象は 0x00〜0x1F のうち tab（0x09）・LF（0x0A）・CR（0x0D）を除く文字と、
// 非文字の U+FFFE・U+FFFF。
// 混入すると Toast XML パース失敗で通知全体が出なくなるため、ここで無音で落とす。
static std::wstring escapeXml(const std::wstring& s) {
    std::wstring r;
    r.reserve(s.size() + 16);
    for (wchar_t c : s) {
        switch (c) {
        case L'&':  r += L"&amp;";  break;
        case L'<':  r += L"&lt;";   break;
        case L'>':  r += L"&gt;";   break;
        case L'"':  r += L"&quot;"; break;
        default:
            if (c < 0x20 && c != L'\t' && c != L'\n' && c != L'\r') break;
            if (c == 0xFFFE || c == 0xFFFF) break;
            r += c;
            break;
        }
    }
    return r;
}

// https:// または http:// のみ許可する（任意プロトコルハンドラ悪用防止）
static bool isHttpUrl(const std::wstring& url) {
    return url.starts_with(L"https://") || url.starts_with(L"http://");
}

// UTF-8 std::string を UTF-16 std::wstring に変換する
// 変換 API が失敗（戻り値 0 以下）した場合は空文字列を返す。
// （n - 1 が size_t に負で渡ると巨大確保になり bad_alloc でスレッドが落ちるため）
static std::wstring toWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

// UTF-16 std::wstring を UTF-8 std::string に変換する
// 変換 API が失敗（戻り値 0 以下）した場合は空文字列を返す。（理由は toWide と同じ）
static std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
}

// ==================== ログ出力 ====================

// ログディレクトリパス（初期化後に設定）
static std::wstring g_logDir;

// ログファイルに追記する
// g_logDir\YYYY-MM-DD.log に "YYYY-MM-DD HH:mm:ss msg\n" を書き込む
static void writeLog(const std::string& msg) {
    if (g_logDir.empty()) return;

    SYSTEMTIME st;
    GetSystemTime(&st);
    st = utcToJst(st);

    // 日付部分（ファイル名とタイムスタンプ共通）
    char dateBuf[12];
    sprintf_s(dateBuf, sizeof(dateBuf), "%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);

    std::wstring path = g_logDir + L"\\" + toWide(dateBuf) + L".log";
    // FILE_APPEND_DATA でアトミックな末尾追記を保証する（SetFilePointer 不要）
    // FILE_SHARE_WRITE で再起動の一瞬だけ旧・新プロセスが並走しても SHARING_VIOLATION を防ぐ
    HANDLE hFile = CreateFileW(path.c_str(), FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;

    char tsBuf[24];
    sprintf_s(tsBuf, sizeof(tsBuf), "%s %02d:%02d:%02d",
        dateBuf, st.wHour, st.wMinute, st.wSecond);

    std::string line = std::string(tsBuf) + " " + msg + "\n";
    DWORD written;
    WriteFile(hFile, line.c_str(), static_cast<DWORD>(line.size()), &written, nullptr);
    CloseHandle(hFile);
}

// schedule 配列と 1 日の概算ポーリング回数をログ出力する
static void logSchedule(const std::vector<int>& schedule) {
    int total = 0;
    std::string s = "schedule: [";
    for (size_t i = 0; i < schedule.size(); ++i) {
        if (i > 0) s += ',';
        s += std::to_string(schedule[i]);
        total += schedule[i];
    }
    s += "] (" + std::to_string(total) + " polls/day, 0 = idle hour)";
    writeLog(s);
}

// 次のポーリング予定時刻（時・分）を計算する共通ロジック
// 60/pollsPerHour 分間隔で正時 :00 起点。次の境界が 60 分以上に達したら翌時 00 分へ繰り上げる。
// schedule の 0 は休止時間帯を表す正規値で、pollsPerHour == 0 は 1 回/時（次の正時まで）として
// 扱う。これは休止時間帯の待機が依存する契約であり、除算ゼロ回避の副作用ではない。
static void calcNextPollTime(int pollsPerHour, int& outHour, int& outMin) {
    if (pollsPerHour <= 0) pollsPerHour = 1;
    SYSTEMTIME now;
    GetLocalTime(&now);
    int intervalMin = 60 / pollsPerHour;
    int nextMin = intervalMin * (now.wMinute / intervalMin + 1);
    int nextHour = now.wHour;
    if (nextMin >= 60) {
        nextMin  = 0;
        nextHour = (now.wHour + 1) % 24;
    }
    outHour = nextHour;
    outMin  = nextMin;
}

// 次のポーリング予定時刻を "HH:MM" 形式で返す
static std::string nextPollTimeStr(int pollsPerHour) {
    int h = 0, m = 0;
    calcNextPollTime(pollsPerHour, h, m);
    char buf[6];
    sprintf_s(buf, sizeof(buf), "%02d:%02d", h, m);
    return buf;
}

// 次のポーリング予定時刻までのスリープ時間（ms）を計算
// 正時 :00 起点で 60/pollsPerHour 分間隔の次の予定分までの残り時間を返す
static DWORD calcSleepUntilNextPoll(int pollsPerHour) {
    SYSTEMTIME now;
    GetLocalTime(&now);
    int nextHour = 0, nextMin = 0;
    calcNextPollTime(pollsPerHour, nextHour, nextMin);
    // 翌時 00 分への繰り上がりは「現在時の 60 分時点」として扱う
    int targetMinFromNowHour = (nextHour == now.wHour) ? nextMin : 60;
    long long sleepMs = (long long)(targetMinFromNowHour - now.wMinute) * 60000LL
                        - (long long)now.wSecond * 1000LL
                        - (long long)now.wMilliseconds;
    if (sleepMs < 1000) sleepMs = 1000;
    return static_cast<DWORD>(sleepMs);
}

// ==================== HTTP ====================

// WinHTTP ハンドルの RAII ガード
// どの return 経路でも WinHttpCloseHandle を保証する。（セッション・接続・要求の 3 つを関数内で持ち、
// 宣言の逆順＝要求 → 接続 → セッションの順に閉じる）
struct WinHttpHandle {
    HINTERNET h = nullptr;
    explicit WinHttpHandle(HINTERNET v) : h(v) {}
    ~WinHttpHandle() { if (h) WinHttpCloseHandle(h); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

// WinHTTP で HTTPS リクエストを実行する
// method: L"GET"・L"POST"・L"PUT"
// authHeader: 空でなければ "名前: 値" 形式のヘッダ 1 行としてそのまま付与
// authHeader 付きのリクエストは自動リダイレクトを無効化し、3xx をそのままステータスとして返す。
// （WinHTTP の既定はカスタムヘッダを保持したまま追従するため、別ドメインへの 3xx で
// API キーが第三者に送られる。認証なしのリクエストは従来どおり追従する）
// outStatusCode が非 null の場合、最終 HTTP ステータスコードを書き込む
// （応答ヘッダ受信前の失敗は 0。ボディ受信途中の失敗はヘッダ確定値を保持して空ボディを返す）
static std::string httpRequest(const wchar_t* method, const std::wstring& url,
    const std::string& body, const wchar_t* contentType,
    const std::wstring& authHeader, DWORD* outStatusCode = nullptr)
{
    if (outStatusCode) *outStatusCode = 0;
    // AUTOMATIC_PROXY は OS のプロキシ設定（PAC・自動検出・ユーザ設定）を使う。
    // DEFAULT_PROXY は netsh winhttp の設定しか見ず、プロキシ必須の環境で全通信が失敗する。
    // 要求ごとにセッションを作るが、自動検出と PAC の結果は Windows 8.1 以降の WinHTTP
    // AutoProxy サービスがプロセス横断でキャッシュするため、毎回の検出待ちにはならない。
    WinHttpHandle session(WinHttpOpen(L"redntfy/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) return "";
    const HINTERNET hSession = session.h;
    // タイムアウト値（名前解決・接続・送信・受信の順、単位はミリ秒）
    // 名前解決の 0 は無制限を意味する。（タイムアウトの無効ではなく待ち続ける設定）
    // 既定値から変更しているのは接続の 15 秒のみで、送信・受信は既定の 30 秒をそのまま指定する。
    // 既定の接続 60 秒はトレイ常駐アプリのポーリング周期に対して長すぎるため短縮した。
    // 受信の 30 秒は読み取り 1 回ごとに適用されるため、応答全体の受信にかかる
    // 合計待ち時間には上限がない。（巨大な応答や細切れの応答では 30 秒を超えて待つ）
    WinHttpSetTimeouts(hSession, 0, 15000, 30000, 30000);

    URL_COMPONENTS uc = {};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {}, path[4096] = {};
    uc.lpszHostName     = host;
    uc.dwHostNameLength = _countof(host);
    uc.lpszUrlPath      = path;
    uc.dwUrlPathLength  = _countof(path);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return "";

    WinHttpHandle connect(WinHttpConnect(hSession, host, uc.nPort, 0));
    if (!connect) return "";

    DWORD reqFlags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    WinHttpHandle request(WinHttpOpenRequest(connect.h, method, path,
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, reqFlags));
    if (!request) return "";
    const HINTERNET hRequest = request.h;

    // 認証ヘッダ付きは自動リダイレクトを禁止（API キー漏洩防止。関数コメント参照）
    if (!authHeader.empty()) {
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    }

    // ヘッダ構築
    std::wstring headers;
    if (contentType && contentType[0]) headers += std::wstring(L"Content-Type: ") + contentType + L"\r\n";
    if (!authHeader.empty())           headers += authHeader + L"\r\n";

    auto* bodyData = body.empty() ? nullptr : static_cast<LPVOID>(const_cast<char*>(body.c_str()));
    auto  bodyLen  = static_cast<DWORD>(body.size());
    bool ok = WinHttpSendRequest(hRequest,
        headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
        headers.empty() ? 0 : static_cast<DWORD>(-1),
        bodyData, bodyLen, bodyLen, 0)
        && WinHttpReceiveResponse(hRequest, nullptr);
    if (!ok) return "";

    DWORD statusCode = 0, statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (outStatusCode) *outStatusCode = statusCode;

    // ボディ受信（受信途中の失敗はボディ破棄で失敗扱い）
    // 受信 API の失敗で抜けると途切れたボディを正常応答として返してしまい、呼び出し側が
    // 部分 JSON を正当な応答と誤解釈しかねないため、失敗時は空ボディを返す。
    // status はヘッダで確定済みの値を保持する。（401/404 による設定不備の確定的判定を
    // 接続エラーへ格下げしないため。正常終端は QueryDataAvailable 成功かつ avail == 0）
    std::string respBody;
    std::vector<char> buf;
    bool readOk = true;
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail)) { readOk = false; break; }
        if (avail == 0) break;
        if (buf.size() < avail) buf.resize(avail);
        DWORD read = 0;
        if (!WinHttpReadData(hRequest, buf.data(), avail, &read)) { readOk = false; break; }
        respBody.append(buf.data(), read);
    }

    if (!readOk) {
        writeLog("httpRequest: response body read failed: " + wideToUtf8(url)
                 + ", status=" + std::to_string(statusCode));
        return "";
    }
    return respBody;
}

// 汎用 GET（認証ヘッダなし。更新チェック等の外部 API 用）
static std::string httpGet(const std::wstring& url, DWORD* outStatusCode = nullptr) {
    return httpRequest(L"GET", url, "", nullptr, {}, outStatusCode);
}

// Redmine API の GET（API キーヘッダ付き）
static std::string redmineGet(const std::wstring& url, const std::wstring& apiKey,
    DWORD* outStatusCode = nullptr)
{
    return httpRequest(L"GET", url, "", nullptr,
                       L"X-Redmine-API-Key: " + apiKey, outStatusCode);
}

// Redmine API の POST（API キーヘッダ付き、JSON 本文）
static std::string redminePost(const std::wstring& url, const std::wstring& apiKey,
    const std::string& jsonBody, DWORD* outStatusCode = nullptr)
{
    return httpRequest(L"POST", url, jsonBody, L"application/json; charset=utf-8",
                       L"X-Redmine-API-Key: " + apiKey, outStatusCode);
}

// Redmine API の PUT（API キーヘッダ付き、JSON 本文。チケット更新は成功時 204 で本文なし）
static std::string redminePut(const std::wstring& url, const std::wstring& apiKey,
    const std::string& jsonBody, DWORD* outStatusCode = nullptr)
{
    return httpRequest(L"PUT", url, jsonBody, L"application/json; charset=utf-8",
                       L"X-Redmine-API-Key: " + apiKey, outStatusCode);
}

// ==================== 状態永続化 ====================

// JSON 文字列をアトミックにファイルへ書き出す（一時ファイル経由で MoveFileEx 置換）
// 電源断・クラッシュで本体ファイルが壊れる可能性を避ける。
// 一時ファイル名にはスレッド id を含める。同一ファイルへの並行書き込みは呼び出し側が
// 防ぐ（state はポーリングスレッド専用、pins・hidden は g_saveMtx で直列化）。
// 固定名 ".tmp" はこの呼び出し規約が崩れた瞬間に、片方の書き込み途中をもう片方が
// 切り詰めて壊れた JSON を本体へ公開する。tmp 名の一意性で衝突を構造的に排除する。
// logTag はエラー出力用の識別子（"state" / "pins" 等）。成功時 true、失敗時 false。
static bool atomicWriteJson(const std::wstring& path, const std::string& json,
    const char* logTag)
{
    auto tmpPath = path + L".tmp" + std::to_wstring(GetCurrentThreadId());
    HANDLE hFile = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        writeLog(std::string(logTag) + ": save failed (CreateFileW error "
            + std::to_string(GetLastError()) + ")");
        return false;
    }
    DWORD written = 0;
    BOOL  writeOk  = WriteFile(hFile, json.data(), static_cast<DWORD>(json.size()), &written, nullptr);
    DWORD writeErr = writeOk ? 0 : GetLastError();
    BOOL  flushOk  = TRUE;
    DWORD flushErr = 0;
    if (writeOk && written == static_cast<DWORD>(json.size())) {
        flushOk = FlushFileBuffers(hFile);
        if (!flushOk) flushErr = GetLastError();
    }
    CloseHandle(hFile);
    if (!writeOk || written != static_cast<DWORD>(json.size())) {
        writeLog(std::string(logTag) + ": write failed ("
            + std::to_string(written) + "/" + std::to_string(json.size())
            + " bytes, error " + std::to_string(writeErr) + ")");
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (!flushOk) {
        writeLog(std::string(logTag) + ": flush failed (error "
            + std::to_string(flushErr) + ")");
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), path.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        writeLog(std::string(logTag) + ": rename failed (error "
            + std::to_string(GetLastError()) + ")");
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

// JSON ファイルを丸ごと読み込む
// ファイル不在は正常系（nullopt を静かに返す）。サイズ 0・maxBytes 超・読み込み失敗は
// 破損とみなして nullopt を返す。（logTag 付きでログに残す）
static std::optional<std::string> readJsonFile(const std::wstring& path, const char* logTag,
    DWORD maxBytes = 1024 * 1024)
{
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND)
            writeLog(std::string(logTag) + ": open failed (CreateFileW error " + std::to_string(err) + ")");
        return std::nullopt;
    }

    SetLastError(0);
    DWORD fileSize = GetFileSize(hFile, nullptr);
    if (fileSize == INVALID_FILE_SIZE || fileSize == 0 || fileSize > maxBytes) {
        CloseHandle(hFile);
        writeLog(std::string(logTag) + ": unexpected file size");
        return std::nullopt;
    }
    std::string buf(fileSize, '\0');
    DWORD readBytes = 0;
    BOOL ok = ReadFile(hFile, buf.data(), fileSize, &readBytes, nullptr);
    CloseHandle(hFile);
    if (!ok || readBytes != fileSize) {
        writeLog(std::string(logTag) + ": read failed ("
            + std::to_string(readBytes) + "/" + std::to_string(fileSize) + " bytes)");
        return std::nullopt;
    }
    return buf;
}

// state.json の issues 要素 1 件分（前回ポーリング時点の検知済み状態）
struct StateEntry {
    std::string      updatedOn;
    std::vector<int> queryIds;           // 前回の所属クエリ id（昇順）
    bool             hasQueries = false; // queries キーがあったか（旧形式 v1 の判別）
    // 最終更新者のキャッシュ（updated_on が変わっていなければ journals を引き直さないため）
    int              updaterId = 0;
    std::string      updaterDisplay;
    std::string      updaterFirst;  // 名（旧形式はキー不在＝空で読まれるが、author も空のためキャッシュミスして取り直す）
    // 起票者と最後のコメント投稿者の姓（旧形式はキー不在＝空で読まれ、author が空のため
    // キャッシュミスして journals を取り直す）
    std::string      authorDisplay;
    std::string      commenterDisplay;
    // 最後の主要変更（🆙 用）。hasChange は change_on キーがあったか。（旧形式はキー不在で false となり、
    // キャッシュミスして journals を取り直す。主要変更なしは空文字で保存されるため、空かどうかでは判別できない）
    std::string      changeOn;
    int              changerId = 0;
    bool             hasChange = false;
};

// state.json の読み込み結果
struct PollState {
    bool                                baseline = false; // ベースライン確立済みか
    std::unordered_map<int, StateEntry> issues;
    std::vector<int>                    knownQueries;     // 前回追跡していたクエリ id（昇順）
    std::string                         polledOn;         // 前回ポーリングの取得開始時刻（UTC ISO 8601。旧形式は空）
};

// 検知済み状態の読み込み
// 戻り値の baseline はベースライン確立済みか。ファイル不在・パースエラーは未確立として扱い、
// 次回ポーリングで通知なしのベースライン再確立が走る。（誤通知より通知欠落側に倒す）
//
// v1（queries なし）互換：エントリの queries 欠落は hasQueries=false とし、そのエントリの
// クエリ流入検知を見送り、現所属を通知なしで採用する。ルートの queries 欠落は knownQueries を
// 空にし、全クエリを「今回追加されたクエリ」として流入検知の対象外にする。
// どちらも、バージョンアップや設定追加の直後に既存全チケットが「更新」通知になる嵐を防ぐため。
static PollState loadState(const std::wstring& dir) {
    using namespace winrt::Windows::Data::Json;
    PollState st;
    // state.json は追跡集合の件数に比例して育つため、書き込み側と非対称にならないよう
    // 上限を 16MB（v2 は 1 件約 200 バイトで約 8 万件相当）まで広げる
    auto buf = readJsonFile(dir + L"\\" + STATE_FILENAME, "state", 16u * 1024 * 1024);
    if (!buf) return st;
    try {
        auto obj = JsonObject::Parse(winrt::to_hstring(*buf));
        st.baseline = obj.GetNamedBoolean(L"baseline", false);
        st.polledOn = winrt::to_string(obj.GetNamedString(L"polled_on", L""));
        if (obj.HasKey(L"queries")) {
            for (auto q : obj.GetNamedArray(L"queries")) {
                int qid = static_cast<int>(q.GetNumber());
                // 0 はフォールバックモードの擬似クエリ（FALLBACK_QUERY_ID）として有効
                if (qid >= 0) st.knownQueries.push_back(qid);
            }
            std::sort(st.knownQueries.begin(), st.knownQueries.end());
        }
        if (obj.HasKey(L"issues")) {
            for (auto item : obj.GetNamedArray(L"issues")) {
                auto o  = item.GetObject();
                int  id = static_cast<int>(o.GetNamedNumber(L"id", 0));
                auto up = winrt::to_string(o.GetNamedString(L"updated_on", L""));
                if (id <= 0 || up.empty()) continue;
                StateEntry e;
                e.updatedOn      = std::move(up);
                e.updaterId      = static_cast<int>(o.GetNamedNumber(L"updater_id", 0));
                e.updaterDisplay = winrt::to_string(o.GetNamedString(L"updater", L""));
                e.updaterFirst   = winrt::to_string(o.GetNamedString(L"updater_first", L""));
                e.authorDisplay    = winrt::to_string(o.GetNamedString(L"author", L""));
                e.commenterDisplay = winrt::to_string(o.GetNamedString(L"commenter", L""));
                e.hasChange = o.HasKey(L"change_on");
                e.changeOn  = winrt::to_string(o.GetNamedString(L"change_on", L""));
                e.changerId = static_cast<int>(o.GetNamedNumber(L"changer_id", 0));
                if (o.HasKey(L"queries")) {
                    e.hasQueries = true;
                    for (auto q : o.GetNamedArray(L"queries")) {
                        int qid = static_cast<int>(q.GetNumber());
                        // 0 はフォールバックモードの擬似クエリ（FALLBACK_QUERY_ID）として有効
                        if (qid >= 0) e.queryIds.push_back(qid);
                    }
                    std::sort(e.queryIds.begin(), e.queryIds.end());
                }
                st.issues.emplace(id, std::move(e));
            }
        }
        return st;
    }
    catch (...) {
        writeLog("state: parse failed, re-establishing baseline");
        return PollState{};  // 破損時はベースライン未確立として通知せず作り直す
    }
}

// 今回追跡するクエリ id 集合を返す
// query_ids 省略（フォールバックモード）時は擬似クエリ FALLBACK_QUERY_ID の 1 件とし、
// state.json の queries・新規追跡ログを通常クエリと同じ仕組みで扱えるようにする。
static std::vector<int> trackedQueryIds(const Config& cfg) {
    if (cfg.queryIds.empty()) return {FALLBACK_QUERY_ID};
    return cfg.queryIds;
}

// 検知済み状態の保存
// ポーリング成功のたびに追跡集合全体で上書きする。（集合から消えた id は自然に落ちる）
// baseline フラグを明示するのは、保存クエリが正常に 0 件を返した状態と初回起動を区別するため。
// version は形式の目印で、読み込み側は参照しない。（旧形式 v1 からの移行は queries キーの有無で判別する）
// queries（今回追跡したクエリ id）を持つのは、次回に旧形式からの移行と
// query_ids へのクエリ追加を検出して通知の嵐を防ぐため。
// polledOn は今回の取得開始時刻（nowUtcIso 形式）で、polled_on にそのまま書く。保存時刻を
// 使うと取得〜保存の間の自分の更新が次回に「前回以降の更新」と判定されず新規通知になる。
// 戻り値は保存成否。書き込み不能環境ではログも残せない可能性があるため、呼び出し側が
// 失敗を Toast でユーザに知らせる。
static bool saveState(const std::wstring& dir, const Config& cfg, const std::vector<Issue>& issues,
                      const std::string& polledOn) {
    using namespace winrt::Windows::Data::Json;
    try {
        JsonObject root;
        root.Insert(L"version",  JsonValue::CreateNumberValue(2));
        root.Insert(L"baseline", JsonValue::CreateBooleanValue(true));
        root.Insert(L"polled_on", JsonValue::CreateStringValue(winrt::to_hstring(polledOn)));
        JsonArray qarr;
        for (int q : trackedQueryIds(cfg)) qarr.Append(JsonValue::CreateNumberValue(q));
        root.Insert(L"queries", qarr);
        JsonArray arr;
        for (const auto& is : issues) {
            JsonObject o;
            o.Insert(L"id",         JsonValue::CreateNumberValue(is.id));
            o.Insert(L"updated_on", JsonValue::CreateStringValue(winrt::to_hstring(is.updatedOn)));
            o.Insert(L"updater_id", JsonValue::CreateNumberValue(is.updaterId));
            o.Insert(L"updater",    JsonValue::CreateStringValue(winrt::to_hstring(is.updaterDisplay)));
            o.Insert(L"updater_first", JsonValue::CreateStringValue(winrt::to_hstring(is.updaterFirst)));
            o.Insert(L"author",     JsonValue::CreateStringValue(winrt::to_hstring(is.authorDisplay)));
            o.Insert(L"commenter",  JsonValue::CreateStringValue(winrt::to_hstring(is.commenterDisplay)));
            o.Insert(L"change_on",  JsonValue::CreateStringValue(winrt::to_hstring(is.changeOn)));
            o.Insert(L"changer_id", JsonValue::CreateNumberValue(is.changerId));
            JsonArray iq;
            for (int q : is.queryIds) iq.Append(JsonValue::CreateNumberValue(q));
            o.Insert(L"queries", iq);
            arr.Append(o);
        }
        root.Insert(L"issues", arr);
        return atomicWriteJson(dir + L"\\" + STATE_FILENAME, winrt::to_string(root.Stringify()), "state");
    }
    catch (...) {
        writeLog("state: save failed (exception)");
        return false;
    }
}

// pins.json / hidden.json の保存直列化用 mutex（1 つを共有）
// スナップショット取得から atomicWriteJson 完了までを直列化し、メインスレッドと
// ポーリングスレッドの並行保存で古いスナップショットが後から rename される
// ロスト・アップデートを防ぐ。ロック順は g_saveMtx → g_mtx の一方向のみ。
static std::mutex g_saveMtx;

// 上書きしてよいか（起動時に読み込めたか、元のファイルを退避した。起動後は g_saveMtx で保護する）
static bool g_pinsSafeToSave   = false;
static bool g_hiddenSafeToSave = false;

// 起動時に読み込めなかったファイルを、上書きする前に .bak へ退避する（g_saveMtx を保持して呼ぶ）
// 読み込みに失敗した後の保存は空か途中までの内容になり、元の内容を失うため。
// 前の退避が残っていれば上書きせず、.bak2、.bak3 と番号を付ける。
// 退避できなければ false を返し、呼び出し側は保存しない。ファイル不在は退避するものがないため成功とする。
static bool backupBeforeSave(const std::wstring& path, bool& safeToSave, const char* logTag) {
    if (safeToSave) return true;
    std::wstring suffix = L".bak";
    DWORD err = ERROR_SUCCESS;
    for (int n = 2; !CopyFileW(path.c_str(), (path + suffix).c_str(), TRUE); ++n) {
        err = GetLastError();
        if (err != ERROR_FILE_EXISTS) break;
        err = ERROR_SUCCESS;
        suffix = L".bak" + std::to_wstring(n);
    }
    if (err == ERROR_SUCCESS) {
        writeLog(std::string(logTag) + ": unreadable file backed up to " + wideToUtf8(suffix));
    }
    else if (err != ERROR_FILE_NOT_FOUND) {
        writeLog(std::string(logTag) + ": save skipped (backup failed, error " + std::to_string(err) + ")");
        return false;
    }
    safeToSave = true;
    return true;
}

// ピン留めの保存
// トグル操作とポーリング時の鮮度更新のたびに g_pins を上書き保存する。g_mtx ロック外で呼ぶこと。
// g_saveMtx で保存全体（スナップショット→書き込み）を直列化する。
static void savePins(const std::wstring& dir) {
    using namespace winrt::Windows::Data::Json;
    std::lock_guard<std::mutex> saveLk(g_saveMtx);
    try {
        JsonArray arr;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            for (const auto& p : g_pins) {
                JsonObject o;
                o.Insert(L"id",         JsonValue::CreateNumberValue(p.id));
                o.Insert(L"subject",    JsonValue::CreateStringValue(winrt::to_hstring(p.subject)));
                o.Insert(L"project",    JsonValue::CreateStringValue(winrt::to_hstring(p.projectName)));
                o.Insert(L"updated_on", JsonValue::CreateStringValue(winrt::to_hstring(p.updatedOn)));
                o.Insert(L"closed",     JsonValue::CreateBooleanValue(p.closed));
                o.Insert(L"due_date",   JsonValue::CreateStringValue(winrt::to_hstring(p.dueDate)));
                o.Insert(L"created_on", JsonValue::CreateStringValue(winrt::to_hstring(p.createdOn)));
                o.Insert(L"priority_id", JsonValue::CreateNumberValue(p.priorityId));
                o.Insert(L"assigned_to_group", JsonValue::CreateBooleanValue(p.assignedToGroup));
                o.Insert(L"bug_tracker", JsonValue::CreateBooleanValue(p.isBugTracker));
                o.Insert(L"updater",    JsonValue::CreateStringValue(winrt::to_hstring(p.updaterDisplay)));
                o.Insert(L"updater_first", JsonValue::CreateStringValue(winrt::to_hstring(p.updaterFirst)));
                o.Insert(L"author",     JsonValue::CreateStringValue(winrt::to_hstring(p.authorDisplay)));
                o.Insert(L"commenter",  JsonValue::CreateStringValue(winrt::to_hstring(p.commenterDisplay)));
                arr.Append(o);
            }
        }
        const std::wstring path = dir + L"\\" + PINS_FILENAME;
        if (!backupBeforeSave(path, g_pinsSafeToSave, "pins")) return;
        atomicWriteJson(path, winrt::to_string(arr.Stringify()), "pins");
    }
    catch (...) {
        writeLog("pins: save failed (exception)");
    }
}

// 表示用文字列の全角空白（U+3000、UTF-8 では E3 80 80）を半角空白に置換する
// Toast と一覧の表示幅を無駄にしないため、取込時点で正規化する。
static std::string normalizeSpaces(std::string s) {
    size_t pos = 0;
    while ((pos = s.find("\xE3\x80\x80", pos)) != std::string::npos) {
        s.replace(pos, 3, " ");
        ++pos;
    }
    return s;
}

// ピン留めの読み込み
// 起動時に 1 回呼び出し、g_pins へ復元する。（件数の上限はない）
// ファイル不在・パースエラー時は何もしない。（ピンなしで開始する）
static void loadPins(const std::wstring& dir) {
    using namespace winrt::Windows::Data::Json;
    auto buf = readJsonFile(dir + L"\\" + PINS_FILENAME, "pins");
    if (!buf) return;
    try {
        auto arr = JsonArray::Parse(winrt::to_hstring(*buf));
        std::lock_guard<std::mutex> lk(g_mtx);
        g_pins.clear();
        for (auto item : arr) {
            auto o = item.GetObject();
            PinEntry p;
            p.id        = static_cast<int>(o.GetNamedNumber(L"id", 0));
            p.subject   = normalizeSpaces(winrt::to_string(o.GetNamedString(L"subject", L"")));
            p.updatedOn = winrt::to_string(o.GetNamedString(L"updated_on", L""));
            p.closed    = o.GetNamedBoolean(L"closed", false);
            // 旧形式（キーなし）は既定値で開始し、次のポーリングの refreshPins で実値になる
            p.dueDate   = winrt::to_string(o.GetNamedString(L"due_date", L""));
            p.createdOn  = winrt::to_string(o.GetNamedString(L"created_on", L""));
            p.priorityId = static_cast<int>(o.GetNamedNumber(L"priority_id", 0));
            p.projectName     = normalizeSpaces(winrt::to_string(o.GetNamedString(L"project", L"")));
            p.assignedToGroup = o.GetNamedBoolean(L"assigned_to_group", false);
            p.isBugTracker    = o.GetNamedBoolean(L"bug_tracker", false);
            // updater・author・commenter は集合内ピンのみ refreshPins で実値になる。（集合外ピンの
            // 個別取得は journals を含まないため、保存値のまま維持される）
            p.updaterDisplay  = winrt::to_string(o.GetNamedString(L"updater", L""));
            p.updaterFirst    = winrt::to_string(o.GetNamedString(L"updater_first", L""));
            p.authorDisplay    = winrt::to_string(o.GetNamedString(L"author", L""));
            p.commenterDisplay = winrt::to_string(o.GetNamedString(L"commenter", L""));
            if (p.id > 0) g_pins.push_back(std::move(p));
        }
        g_pinsSafeToSave = true;
        writeLog("pins: loaded " + std::to_string(g_pins.size()) + " entries");
    }
    catch (...) {
        writeLog("pins: load failed (exception)");
    }
}

// 非表示チケットの保存
// 右クリックの状態遷移とポーリング時の自動削除（pruneHidden）のたびに g_hiddenIds を
// id の JSON 配列で上書き保存する。g_mtx ロック外で呼ぶこと。
// g_saveMtx で保存全体（スナップショット→書き込み）を直列化する。
static void saveHidden(const std::wstring& dir) {
    using namespace winrt::Windows::Data::Json;
    std::lock_guard<std::mutex> saveLk(g_saveMtx);
    try {
        JsonArray arr;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            for (int id : g_hiddenIds) arr.Append(JsonValue::CreateNumberValue(id));
        }
        const std::wstring path = dir + L"\\" + HIDDEN_FILENAME;
        if (!backupBeforeSave(path, g_hiddenSafeToSave, "hidden")) return;
        atomicWriteJson(path, winrt::to_string(arr.Stringify()), "hidden");
    }
    catch (...) {
        writeLog("hidden: save failed (exception)");
    }
}

// 非表示チケットの読み込み
// 起動時に 1 回呼び出し、g_hiddenIds へ復元する。id が正の数値だけを採用する。
// ファイル不在・パースエラー時は何もしない。（非表示なしで開始する）
static void loadHidden(const std::wstring& dir) {
    using namespace winrt::Windows::Data::Json;
    auto buf = readJsonFile(dir + L"\\" + HIDDEN_FILENAME, "hidden");
    if (!buf) return;
    try {
        auto arr = JsonArray::Parse(winrt::to_hstring(*buf));
        std::lock_guard<std::mutex> lk(g_mtx);
        g_hiddenIds.clear();
        for (auto item : arr) {
            int id = static_cast<int>(item.GetNumber());
            if (id > 0) g_hiddenIds.insert(id);
        }
        g_hiddenSafeToSave = true;
        writeLog("hidden: loaded " + std::to_string(g_hiddenIds.size()) + " entries");
    }
    catch (...) {
        writeLog("hidden: load failed (exception)");
    }
}

// ==================== 設定読み込み ====================

// list_format 文字列をトークン列へ解析する
// {要素名} または {要素名:最大文字数} を認識する。（最大文字数は 1 以上の 10 進整数のみ有効）
// {要素名@百分率} は文字サイズの指定で、基準フォントに対する 50〜100 の整数だけを有効とする。
// 最大文字数と併用するときは {subject:40@90!} の順に書く。
// 閉じ括弧の直前の "!"（{due!}・{subject:40!}）は赤指定で、期限切れ行でその要素を赤の半太字にする。
// 解釈できない部分（未知の要素名・不正な長さ・閉じ括弧なし）はリテラルとして原文のまま残し、
// ログに記録する。誤記が一覧にそのまま現れるため、ユーザが確実に気付ける。
static std::vector<FormatToken> parseListFormat(const std::wstring& fmt) {
    static const std::pair<const wchar_t*, int> NAMES[] = {
        { L"id", FMT_ID }, { L"lastname", FMT_LASTNAME }, { L"firstname", FMT_FIRSTNAME },
        { L"author", FMT_AUTHOR }, { L"commenter", FMT_COMMENTER },
        { L"group", FMT_GROUP }, { L"project", FMT_PROJECT }, { L"due", FMT_DUE },
        { L"new", FMT_NEW }, { L"bug", FMT_BUG }, { L"subject", FMT_SUBJECT },
        { L"ago", FMT_AGO }, { L"left", FMT_LEFT },
    };
    std::vector<FormatToken> tokens;
    std::wstring lit;  // 連続するリテラル文字の蓄積（プレースホルダ確定時にトークン化する）
    auto flushLiteral = [&]() {
        if (!lit.empty()) {
            tokens.push_back({.literal = std::move(lit)});
            lit.clear();
        }
    };
    size_t pos = 0;
    while (pos < fmt.size()) {
        if (fmt[pos] != L'{') {
            lit += fmt[pos++];
            continue;
        }
        size_t close = fmt.find(L'}', pos);
        if (close == std::wstring::npos) {
            // 閉じ括弧なし。残り全部をリテラルへ
            std::wstring raw = fmt.substr(pos);
            writeLog("config: list_format unrecognized placeholder: " + wideToUtf8(raw));
            lit += raw;
            break;
        }
        std::wstring inner = fmt.substr(pos + 1, close - pos - 1);
        bool alert = !inner.empty() && inner.back() == L'!';
        if (alert) inner.pop_back();
        // "@" 以降は文字サイズの百分率。縮小だけを許す。（拡大すると行の高さの計測まで変わるため）
        int  sizePct = 100;
        bool valid   = true;
        if (auto at = inner.find(L'@'); at != std::wstring::npos) {
            std::wstring pct = inner.substr(at + 1);
            inner.erase(at);
            valid = !pct.empty() && pct.size() <= 3
                && std::all_of(pct.begin(), pct.end(),
                               [](wchar_t c) { return c >= L'0' && c <= L'9'; });
            if (valid) {
                sizePct = std::stoi(pct);
                valid = sizePct >= 50 && sizePct <= 100;
            }
        }
        std::wstring name  = inner;
        int maxChars = 0;
        if (auto colon = inner.find(L':'); valid && colon != std::wstring::npos) {
            name = inner.substr(0, colon);
            std::wstring len = inner.substr(colon + 1);
            // 桁数を 4 桁までに抑えて stoi の桁あふれも防ぐ（実用上は 3 桁で十分）
            valid = !len.empty() && len.size() <= 4
                && std::all_of(len.begin(), len.end(),
                               [](wchar_t c) { return c >= L'0' && c <= L'9'; });
            if (valid) {
                maxChars = std::stoi(len);
                valid = maxChars >= 1;
            }
        }
        int element = FMT_LITERAL;
        if (valid) {
            valid = false;
            for (const auto& [n, e] : NAMES) {
                if (name == n) {
                    element = e;
                    valid   = true;
                    break;
                }
            }
        }
        if (valid) {
            flushLiteral();
            tokens.push_back({.element = element, .maxChars = maxChars, .sizePct = sizePct,
                              .alert = alert});
        }
        else {
            std::wstring raw = fmt.substr(pos, close - pos + 1);
            writeLog("config: list_format unrecognized placeholder: " + wideToUtf8(raw));
            lit += raw;
        }
        pos = close + 1;
    }
    flushLiteral();
    return tokens;
}

// TOML ファイルをパースして table を返す（ファイル不在・パースエラーは nullopt）
static std::optional<toml::table> loadToml(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return std::nullopt;
    try {
        return toml::parse_file(path);
    }
    catch (const toml::parse_error& e) {
        writeLog("TOML parse error in " + wideToUtf8(path)
            + ": " + std::string(e.description()));
        return std::nullopt;
    }
}

// 1 時間あたりのポーリング回数を 60 の約数へ丸める
// calcNextPollTime は 60 / N 分の等間隔で正時起点に刻むため、N が 60 の約数でないと
// 間隔が切り捨てられて回数が設定より増える。（7 → 8 分間隔で 8 回、45 → 1 分間隔で 60 回）
// 差が同じ 2 つの約数があれば小さい方（回数の少ない方）を採る。0（休止）はそのまま返す。
static int roundToDivisorOf60(int n) {
    if (n <= 0) return 0;
    // 最小の約数から昇順に走査し差が縮んだときだけ更新するため、同差なら先に見つかった小さい方が残る
    static constexpr int divisors[] = {1, 2, 3, 4, 5, 6, 10, 12, 15, 20, 30, 60};
    int best = divisors[0];
    for (int d : divisors) {
        if (std::abs(d - n) < std::abs(best - n)) best = d;
    }
    return best;
}

// schedule 配列（[app] の schedule の値）を読み込む（配列でなければ nullopt）
// 各要素は [0, 60] にクランプし、60 の約数へ丸める。（0 = その時間帯は休止。丸めはログに残す）
// 戻り値は常に 24 要素とする。（超過分は切り捨て、不足分は 1 で補完、非整数要素は 1 扱い）
// 呼び出し側は時をそのまま添字に使い範囲検査をしないため、この要素数が前提になる。
static std::optional<std::vector<int>> readSchedule(const toml::array* arr) {
    if (!arr) return std::nullopt;
    std::vector<int> sched;
    for (const auto& el : *arr) {
        if (sched.size() >= 24) break;
        int n = (std::min)(60, (std::max)(0, el.is_integer() ? el.value_or(1) : 1));
        int r = roundToDivisorOf60(n);
        if (r != n) {
            writeLog("schedule[" + std::to_string(sched.size()) + "]: " + std::to_string(n)
                + " is not a divisor of 60; rounded to " + std::to_string(r));
        }
        sched.push_back(r);
    }
    while (sched.size() < 24) sched.push_back(1);
    return sched;
}

// api_key を上書きする環境変数の名前
static constexpr wchar_t API_KEY_ENV_VAR[] = L"REDMINE_API_KEY";

// 環境変数の値を返す（未設定・空・取得失敗はいずれも空文字列）
static std::wstring readEnvVar(const wchar_t* name) {
    DWORD size = GetEnvironmentVariableW(name, nullptr, 0);  // 終端 NUL を含む必要サイズ
    if (size == 0) return {};
    std::wstring value(size, L'\0');
    DWORD len = GetEnvironmentVariableW(name, value.data(), size);
    if (len == 0 || len >= size) return {};  // 2 回の呼び出しの間に値が消えたか長くなった場合も空扱い
    value.resize(len);
    return value;
}

// redntfy.toml と redntfy.local.toml を読み込んで Config を構築する
//
// api_key だけは環境変数 REDMINE_API_KEY が両ファイルより優先する。（起動時に 1 回だけ読む）
//
// local.toml のキーが優先。（キー単位でオーバーライド）
// 配列は「local にキーが存在するか」で採否を決める。（空配列でも local を採用）
// 結果が空なら base に戻す方式だと local から base の設定を無効化できないため。
static Config loadConfig(const std::wstring& exeDir) {
    auto base  = loadToml(exeDir + L"\\" + CONFIG_FILENAME);
    auto local = loadToml(exeDir + L"\\" + CONFIG_LOCAL_FILENAME);
    if (local) writeLog("Loaded redntfy.local.toml (override active)");

    // local → base の順でキーを探し、最初に見つかった側のノードを返す。（どちらにも無ければ空のビュー）
    // 採否はキーの有無だけで決め、見つかった側の値の型が合わなくても他方へは進まない。
    // （local の不正値で黙って base の値を拾わないため。型不一致は各読み込みが既定値へ落とす）
    // セクション直下のキーだけを対象とする。（トップレベルへの記述は無視する）
    auto findNode = [&](const char* section, const char* key) -> toml::node_view<const toml::node> {
        for (const auto* tbl : { local ? &*local : nullptr, base ? &*base : nullptr }) {
            if (!tbl) continue;
            auto node = (*tbl)[section][key];
            if (node) return node;
        }
        return {};
    };

    // 型不一致のログ。キーはあるが値の型が違うとき、既定値へ落とした事実を残す。
    // （採否をキーの有無で決めるため、書き間違いが黙って既定値になる。ログで気付けるようにする）
    auto logTypeMismatch = [](const char* section, const char* key, const char* expected) {
        writeLog(std::string("config: [") + section + "] " + key + " must be " + expected
            + "; using default");
    };

    // [app] の文字列配列（キーが存在する側を採用する。空配列でも local を採る。配列でなければ空）
    auto readStrArray = [&](const char* key) -> std::vector<std::string> {
        std::vector<std::string> out;
        auto node = findNode("app", key);
        if (node && !node.is_array()) logTypeMismatch("app", key, "an array of strings");
        if (const auto* arr = node.as_array()) {
            for (const auto& el : *arr) {
                if (auto s = el.value<std::string>()) out.push_back(*s);
            }
        }
        return out;
    };

    Config cfg;
    // schedule も他のキーと同じく、キーが存在する側を採用する。（配列でなければログを残して全時間帯 1 回/時）
    {
        auto node = findNode("app", "schedule");
        if (node && !node.is_array()) logTypeMismatch("app", "schedule", "an array of 24 integers");
        if (auto s = readSchedule(node.as_array())) cfg.schedule = std::move(*s);
        else cfg.schedule.resize(24, 1);
    }

    cfg.bugTrackers = readStrArray("bug_trackers");
    // ダッキング対象はプロセス名の比較に wstring を使うため、ここで変換する
    for (const auto& s : readStrArray("duck_targets")) cfg.duckTargets.push_back(toWide(s));

    // スカラー読み込み（findNode の側の値が型に合わなければログを残して既定値）
    auto readBool = [&](const char* section, const char* key, bool def) -> bool {
        auto node = findNode(section, key);
        if (node && !node.is_boolean()) logTypeMismatch(section, key, "true or false");
        return node.is_boolean() ? **node.as_boolean() : def;
    };
    auto readFloat = [&](const char* section, const char* key, float def, float lo, float hi) -> float {
        auto node = findNode(section, key);
        if (node && !node.is_number()) logTypeMismatch(section, key, "a number");
        const double v = node.is_number() ? node.value_or(static_cast<double>(def)) : def;
        return static_cast<float>((std::max)((double)lo, (std::min)((double)hi, v)));
    };
    auto readInt = [&](const char* section, const char* key, int def, int lo, int hi) -> int {
        auto node = findNode(section, key);
        if (node && !node.is_integer()) logTypeMismatch(section, key, "an integer");
        const long long v = node.is_integer() ? **node.as_integer() : def;
        return static_cast<int>((std::max)((long long)lo, (std::min)((long long)hi, v)));
    };
    auto readString = [&](const char* section, const char* key) -> std::wstring {
        auto node = findNode(section, key);
        if (node && !node.is_string()) logTypeMismatch(section, key, "a string");
        return node.is_string() ? toWide(**node.as_string()) : std::wstring{};
    };

    // [redmine] 接続設定（url・api_key の欠落チェックは wmain で行い、欠けていれば無効モードで常駐する。
    // query_ids は省略可でフォールバックモードになる）
    cfg.redmineUrl = readString("redmine", "url");
    while (!cfg.redmineUrl.empty() && cfg.redmineUrl.back() == L'/')
        cfg.redmineUrl.pop_back();  // 末尾スラッシュを除去して URL 連結を単純化する
    // api_key は環境変数 REDMINE_API_KEY が空でなければそちらを優先する。
    // （空の環境変数は未設定とみなして設定ファイルの値を使う）
    // ログには取得元だけを残し、値は書かない。
    cfg.apiKey = readEnvVar(API_KEY_ENV_VAR);
    cfg.apiKeyFromEnv = !cfg.apiKey.empty();
    if (cfg.apiKeyFromEnv) writeLog("config: api_key taken from environment variable REDMINE_API_KEY");
    else cfg.apiKey = readString("redmine", "api_key");
    // register_project は識別子の文字列、または数値 id の整数。
    // 整数は 10 進文字列に変換して識別子と同じ扱いにする。（Redmine の API はどちらも受ける。
    // 整数を黙って無視すると、ログイン名由来の別プロジェクトへ登録されるため）
    {
        auto node = findNode("redmine", "register_project");
        if (node.is_string())       cfg.registerProject = toWide(**node.as_string());
        else if (node.is_integer()) cfg.registerProject = std::to_wstring(**node.as_integer());
        else if (node)              logTypeMismatch("redmine", "register_project", "a string or an integer");
    }
    // close_status_id は 1〜INT_MAX の整数だけ採用する（範囲外・非整数はログを残して未設定扱い）
    if (auto node = findNode("redmine", "close_status_id")) {
        auto v = node.value<int64_t>();
        if (node.is_integer() && v && *v > 0 && *v <= INT_MAX) cfg.closeStatusId = static_cast<int>(*v);
        else logTypeMismatch("redmine", "close_status_id", "a positive integer");
    }
    // query_ids は 0 以下・非整数の要素と重複 id を除外する。（同じ HTTP を 2 回叩かない）
    // 配列でなければログを残して空（フォールバックモード）にする
    auto queryNode = findNode("redmine", "query_ids");
    if (queryNode && !queryNode.is_array()) logTypeMismatch("redmine", "query_ids", "an array of integers");
    if (const auto* arr = queryNode.as_array()) {
        for (const auto& el : *arr) {
            if (!el.is_integer()) continue;
            auto v = el.value<int64_t>();
            if (!v || *v <= 0 || *v > INT_MAX) continue;
            int id = static_cast<int>(*v);
            if (std::find(cfg.queryIds.begin(), cfg.queryIds.end(), id) == cfg.queryIds.end())
                cfg.queryIds.push_back(id);
        }
    }

    // 旧キー query_id は廃止。設定エラー Toast だけでは移行漏れの原因が分からないためログで補う
    if (findNode("redmine", "query_id").is_integer())
        writeLog("config: [redmine] query_id is obsolete; use query_ids = [12, 34]");

    // 一覧の表示件数と行フォーマット
    // 上限 40 は LIST_ROW_MAX（50 行）の内側に、ピン・非表示の行を足す余地を残す値
    cfg.listLimit = readInt("app", "list_limit", 20, 1, 40);

    // 一覧の行フォーマット（空・未指定は既定テンプレート）
    std::wstring fmtStr = readString("app", "list_format");
    if (fmtStr.empty()) fmtStr = LIST_FORMAT_DEFAULT;
    cfg.listFormat = parseListFormat(fmtStr);

    // 旧キーは廃止。読み捨てられていることをログで補う（query_id の前例に倣う）
    for (const char* obsolete : { "subject_max_chars", "project_max_chars" }) {
        if (findNode("app", obsolete).is_integer()) {
            writeLog(std::string("config: [app] ") + obsolete
                + " is obsolete; use list_format placeholders like {subject:40}");
        }
    }

    // バージョン欄判定情報の再取得間隔（時間）
    cfg.versionMetaRefreshHours = readInt("app", "version_meta_refresh_hours", 24, 1, 168);

    // 一覧の ✨ と 🆙 を付ける期間（✨ は起票から、🆙 は他人の最後の主要変更からの時間）
    cfg.newMarkHours = readInt("app", "new_mark_hours", 24, 0, 720);

    // hover_delay_ms（OS のホバー検出から一覧を表示するまでの追加遅延、ms 単位。
    // デフォルト 100、0〜5000 にクランプ、0 でホバー検出と同時に表示）
    cfg.hoverDelayMs = readInt("app", "hover_delay_ms",
        static_cast<int>(DEFAULT_HOVER_DELAY_MS),
        static_cast<int>(MIN_HOVER_DELAY_MS),
        static_cast<int>(MAX_HOVER_DELAY_MS));

    // ホバー自動表示直後に左クリックを無視する猶予（ms 単位。デフォルト 300、0〜5000 にクランプ、0 で無効）
    cfg.hoverClickGuardMs = readInt("app", "hover_click_guard_ms",
        static_cast<int>(DEFAULT_HOVER_CLICK_GUARD_MS),
        static_cast<int>(MIN_HOVER_CLICK_GUARD_MS),
        static_cast<int>(MAX_HOVER_CLICK_GUARD_MS));

    // 一覧のトグルのグローバルショートカットキー
    // 空文字は「無効」の明示なので、キーの有無で既定値と区別する。（readString は区別できない）
    // 文字列以外の値は書式の誤りとして既定値を使い、ログに残す。
    cfg.toggleHotkey = DEFAULT_TOGGLE_HOTKEY;
    if (auto node = findNode("app", "toggle_hotkey")) {
        if (node.is_string()) cfg.toggleHotkey = toWide(**node.as_string());
        else writeLog("config: [app] toggle_hotkey must be a string like \"Ctrl+Shift+Win+R\"; using default");
    }

    // [guard] ガードトーン設定（整数・小数のどちらでも書けるよう数値として読む）
    cfg.guardToneMs = static_cast<int>(readFloat("guard", "tone_ms", 1500.0f, 0.0f, 10000.0f));

    // [loudness] ラウドネスノーマライズ設定
    cfg.loudnessEnabled     = readBool("loudness", "enabled", true);
    cfg.loudnessTarget      = readFloat("loudness", "target", -16.0f, -60.0f, 0.0f);
    cfg.loudnessPeakCeiling = readFloat("loudness", "peak_ceiling", 0.891f, 0.1f, 1.0f);

    // [update] 更新チェック設定
    cfg.updateCheckEnabled = readBool("update", "enabled", true);

    return cfg;
}

// ==================== Redmine API ====================

// チケット画面の URL（{url}/issues/{id}。API 用途は末尾に ".json" 等を連結する）
static std::wstring issueUrl(const Config& cfg, int id) {
    return cfg.redmineUrl + L"/issues/" + std::to_wstring(id);
}

// 代表画面の URL（複数件 Toast と一覧フッタの遷移先）
// 通常は代表クエリ（query_ids の先頭）の画面。和集合を表す URL は Redmine に無いため先頭で代表する。
// フォールバックモード（query_ids 空）は担当フィルタ付き一覧。Web 側も me を
// 自分＋所属グループに展開するため、アプリの表示集合と同じ範囲が開く。
static std::wstring queryUrl(const Config& cfg) {
    if (cfg.queryIds.empty())
        return cfg.redmineUrl + L"/issues?set_filter=1&assigned_to_id=me";
    return cfg.redmineUrl + L"/issues?query_id=" + std::to_wstring(cfg.queryIds.front());
}

// ワイルドカード照合（`*` は 0 文字以上の任意列に一致する）
// トラッカー名にリテラルの `*` は来ない前提のため、エスケープ機構は持たない。
// UTF-8 のバイト単位で比較する。`*` はマルチバイト文字の継続バイトに現れないため、
// バイト単位でも文字境界を跨いだ誤一致は起きない。
// PathMatchSpecW を使わないのは、ファイル名向けの MS-DOS 由来の特例を持ち込まないため。
static bool matchWildcard(const std::string& text, const std::string& pattern) {
    size_t t = 0, p = 0, mark = 0;
    size_t star = std::string::npos;  // 直近に読んだ `*` の位置（npos = まだ無い）
    while (t < text.size()) {
        if (p < pattern.size() && pattern[p] == text[t]) {
            ++t;
            ++p;
        }
        else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            mark = t;
        }
        else if (star != std::string::npos) {
            // 直近の `*` に 1 文字多く食わせてやり直す（後戻り）
            p = star + 1;
            t = ++mark;
        }
        else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

// トラッカー名が bug_trackers のいずれかに一致するか（一覧の 💥 マーカー用）
// 判定材料を引数で受ける形は isGroupAssignee と揃える。
static bool matchesBugTracker(const std::vector<std::string>& patterns, const std::string& name) {
    return std::any_of(patterns.begin(), patterns.end(),
                       [&](const std::string& pat) { return matchWildcard(name, pat); });
}

// issue JSON オブジェクトを Issue に変換する
// status.is_closed はキー不在を「未クローズ」として扱う。（Redmine の版による差異対策）
static Issue parseIssueObject(const Config& cfg,
                              const winrt::Windows::Data::Json::JsonObject& obj) {
    using namespace winrt::Windows::Data::Json;
    Issue is;
    is.id        = static_cast<int>(obj.GetNamedNumber(L"id", 0));
    is.subject   = normalizeSpaces(winrt::to_string(obj.GetNamedString(L"subject", L"")));
    is.updatedOn = winrt::to_string(obj.GetNamedString(L"updated_on", L""));
    if (obj.HasKey(L"author")) {
        auto author = obj.GetNamedObject(L"author", nullptr);
        if (author) {
            is.authorId   = static_cast<int>(author.GetNamedNumber(L"id", 0));
            is.authorName = winrt::to_string(author.GetNamedString(L"name", L""));
        }
    }
    // project は include 指定なしでも issues.json と issues/{id}.json の双方に常に含まれる。
    // name は一覧表示用、id はバージョン欄の有無判定用。
    if (obj.HasKey(L"project")) {
        auto proj = obj.GetNamedObject(L"project", nullptr);
        if (proj) {
            is.projectName = normalizeSpaces(winrt::to_string(proj.GetNamedString(L"name", L"")));
            is.projectId   = static_cast<int>(proj.GetNamedNumber(L"id", 0));
        }
    }
    // tracker も include 指定なしで常に含まれる。
    // 名前は bug_trackers 照合だけに使い残さない。id はバージョン欄の有無判定用。
    if (obj.HasKey(L"tracker")) {
        auto tracker = obj.GetNamedObject(L"tracker", nullptr);
        if (tracker) {
            is.isBugTracker = matchesBugTracker(
                cfg.bugTrackers, winrt::to_string(tracker.GetNamedString(L"name", L"")));
            is.trackerId = static_cast<int>(tracker.GetNamedNumber(L"id", 0));
        }
    }
    // assigned_to はキー自体が無ければ未割当。ユーザとグループで形は同じ。（id と name のみ）
    if (obj.HasKey(L"assigned_to")) {
        auto assignee = obj.GetNamedObject(L"assigned_to", nullptr);
        if (assignee) is.assignedToId = static_cast<int>(assignee.GetNamedNumber(L"id", 0));
    }
    // fixed_version は include 指定なしでも常に返り、未設定ならキー自体が現れない。
    // 除外判定にしか使わないため name は保持せず、有無だけを持つ。
    if (obj.HasKey(L"fixed_version")) {
        auto ver = obj.GetNamedObject(L"fixed_version", nullptr);
        if (ver) is.hasFixedVersion = true;
    }
    // closed 判定は status.is_closed を根拠とする。closed_on は再オープン時に null へ
    // 戻らない（過去のクローズ日時として残る）ため、判定に使うと再開後も取消線が残る。
    if (obj.HasKey(L"status")) {
        auto st = obj.GetNamedObject(L"status", nullptr);
        if (st) is.closed = st.GetNamedBoolean(L"is_closed", false);
    }
    // due_date はキー不在と null（期限なし）の両方を空として扱う。
    // GetNamedString は値が null のとき例外になるため、GetNamedValue で型を確かめてから読む。
    if (obj.HasKey(L"due_date")) {
        auto v = obj.GetNamedValue(L"due_date", nullptr);
        if (v && v.ValueType() == JsonValueType::String) is.dueDate = winrt::to_string(v.GetString());
    }
    // created_on は作成日順の並べ替えと ✨ の判定に使う。updated_on と同じ UTC ISO 8601 で辞書順比較できる
    is.createdOn = winrt::to_string(obj.GetNamedString(L"created_on", L""));
    // priority は include 指定なしで常に含まれる。name は使わず id だけを保持する
    if (obj.HasKey(L"priority")) {
        auto pr = obj.GetNamedObject(L"priority", nullptr);
        if (pr) is.priorityId = static_cast<int>(pr.GetNamedNumber(L"id", 0));
    }
    return is;
}

// Redmine API へ GET し JSON オブジェクトを得る（取得系関数の共通骨格）
// 非 200・空応答・パース失敗は nullptr を返し、logTag 付きの失敗ログを残す。
// outStatus は省略可。HTTP ステータスをそのまま書き込む。（401・403・404 の判別用）
// パース成功後のフィールド抽出は本関数の範囲外。キー欠落はデフォルト値アクセスで安全に扱える。
// 型不一致は WinRT が例外を投げるため、配列走査などを行う呼び出し側は従来どおり
// try-catch で囲む。
static winrt::Windows::Data::Json::JsonObject redmineGetJson(
    const Config& cfg, const std::wstring& url, const std::string& logTag,
    DWORD* outStatus = nullptr)
{
    DWORD status = 0;
    auto body = redmineGet(url, cfg.apiKey, &status);
    if (outStatus) *outStatus = status;
    if (status != 200 || body.empty()) {
        writeLog(logTag + ": request failed, status=" + std::to_string(status));
        return nullptr;
    }
    try {
        return winrt::Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(body));
    }
    catch (...) {
        writeLog(logTag + ": JSON parse failed");
        return nullptr;
    }
}

// /users/current.json から自分の user id と所属グループ id を取得する
// resolvePollMetadata が成功するまで毎周回呼び、確定後は呼ばない。
// 失敗時は 0 を返す。0 のときは自分の操作の除外判定を行わない。（通知欠落より過剰通知側に倒す）
// outOwnGroups は成功時のみ上書きする。グループ担当判定（/groups.json）が権限不足で
// 使えない場合のフォールバック用。
// outLogin は成功時のみ自分のログイン名で上書きする。（登録先プロジェクトの自動判定用）
static int fetchMyUserId(const Config& cfg, std::vector<int>& outOwnGroups, std::wstring& outLogin) {
    auto obj = redmineGetJson(cfg, cfg.redmineUrl + L"/users/current.json?include=groups",
                              "fetchMyUserId");
    if (!obj) return 0;
    try {
        auto user = obj.GetNamedObject(L"user", nullptr);
        if (!user) return 0;
        if (user.HasKey(L"groups")) {
            outOwnGroups.clear();
            for (auto g : user.GetNamedArray(L"groups")) {
                int gid = static_cast<int>(g.GetObject().GetNamedNumber(L"id", 0));
                if (gid > 0) outOwnGroups.push_back(gid);
            }
        }
        outLogin = user.GetNamedString(L"login", L"").c_str();
        return static_cast<int>(user.GetNamedNumber(L"id", 0));
    }
    catch (...) {
        writeLog("fetchMyUserId: unexpected JSON structure");
        return 0;
    }
}

// /groups.json から全グループの id を取得する（グループ担当マーカーの判定用）
// resolvePollMetadata が確定するまで毎周回呼び、確定後は呼ばない。
// この API は admin 権限が必要。403（権限なし）は確定的な失敗として outStatus で呼び出し側に
// 伝え、所属グループへのフォールバックを促す。接続エラー等は nullopt で再試行対象とする。
// この API はページングされず全グループを一括で返す。（groups_controller.rb の
// format.api が scope.to_a で全件取得するため。limit/offset 対応は API 側に無い）
static std::optional<std::vector<int>> fetchAllGroupIds(const Config& cfg, DWORD* outStatus) {
    auto obj = redmineGetJson(cfg, cfg.redmineUrl + L"/groups.json", "fetchAllGroupIds", outStatus);
    if (!obj) return std::nullopt;
    try {
        std::vector<int> ids;
        if (obj.HasKey(L"groups")) {
            for (auto g : obj.GetNamedArray(L"groups")) {
                int gid = static_cast<int>(g.GetObject().GetNamedNumber(L"id", 0));
                if (gid > 0) ids.push_back(gid);
            }
        }
        return ids;
    }
    catch (...) {
        writeLog("fetchAllGroupIds: unexpected JSON structure");
        return std::nullopt;
    }
}

// 担当者 id がグループかどうかを判定する（一覧の 👥 マーカー用）
// groupIds は resolvePollMetadata が確定した判定集合。（全グループ、または権限不足時は自分の所属グループ。確定前は空で、全行がグループ担当なしになる）
static bool isGroupAssignee(const std::vector<int>& groupIds, int assignedToId) {
    return assignedToId != 0
        && std::find(groupIds.begin(), groupIds.end(), assignedToId) != groupIds.end();
}

// /trackers.json からバージョン欄（fixed_version_id）が有効なトラッカー id 集合を取得する
//
// 戻り値 true = 取得成功（結果を out に確定）。false = 接続失敗等（呼び出し側が再試行）。
// enabled_standard_fields は Redmine 5.0 以降のみ返る。1 件も現れない旧版は判定不能として
// out = nullopt で成功扱いにし、全トラッカー有効（従来動作）へ縮退する。
// admin 権限は不要。（/groups.json と異なり認証済みユーザなら取得できる）
static bool fetchVersionedTrackerIds(const Config& cfg,
                                     std::optional<std::unordered_set<int>>& out) {
    auto obj = redmineGetJson(cfg, cfg.redmineUrl + L"/trackers.json", "fetchVersionedTrackerIds");
    if (!obj) return false;
    try {
        std::unordered_set<int> ids;
        bool sawFields = false;
        if (obj.HasKey(L"trackers")) {
            for (auto t : obj.GetNamedArray(L"trackers")) {
                auto tr = t.GetObject();
                if (!tr.HasKey(L"enabled_standard_fields")) continue;
                sawFields = true;
                for (auto f : tr.GetNamedArray(L"enabled_standard_fields")) {
                    if (f.GetString() == L"fixed_version_id") {
                        int tid = static_cast<int>(tr.GetNamedNumber(L"id", 0));
                        if (tid > 0) ids.insert(tid);
                        break;
                    }
                }
            }
        }
        if (sawFields) out = std::move(ids);
        else           out = std::nullopt;
        return true;
    }
    catch (...) {
        writeLog("fetchVersionedTrackerIds: unexpected JSON structure");
        return false;
    }
}

// /enumerations/issue_priorities.json から優先度の一覧（順位昇順＝低→高）を取得する
//
// 戻り値 true = 取得成功（結果を out に確定）。false = 接続失敗・構造不一致（呼び出し側が再試行）。
// Redmine の本 API は position を返さないが、配列は position 昇順（低→高）で並ぶため、
// 添字 + 1 を順位にする。将来 position が返る版に備え、キーがあればその値を優先する。
// active が false の項目も採る。（呼び出し側が順位表には残し、登録の選択肢からは外す）
// 項目 0 件でも成功扱い。（縮退は呼び出し側が担う）admin 権限は不要。
static bool fetchPriorities(const Config& cfg, std::vector<PriorityEntry>& out) {
    auto obj = redmineGetJson(cfg, cfg.redmineUrl + L"/enumerations/issue_priorities.json",
                              "fetchPriorities");
    if (!obj) return false;
    try {
        std::vector<PriorityEntry> list;
        if (obj.HasKey(L"issue_priorities")) {
            int index = 0;
            for (auto v : obj.GetNamedArray(L"issue_priorities")) {
                auto p = v.GetObject();
                ++index;
                PriorityEntry e;
                e.id = static_cast<int>(p.GetNamedNumber(L"id", 0));
                if (e.id <= 0) continue;
                e.active    = p.GetNamedBoolean(L"active", true);
                e.name      = normalizeSpaces(winrt::to_string(p.GetNamedString(L"name", L"")));
                e.position  = p.HasKey(L"position")
                    ? static_cast<int>(p.GetNamedNumber(L"position", index)) : index;
                e.isDefault = p.GetNamedBoolean(L"is_default", false);
                list.push_back(std::move(e));
            }
        }
        out = std::move(list);
        return true;
    }
    catch (...) {
        writeLog("fetchPriorities: unexpected JSON structure");
        return false;
    }
}

// プロジェクトに open のバージョンが 1 件でもあるかを判定する（セッション内キャッシュ付き）
//
// /projects/:id/versions.json は他プロジェクトからの共有バージョンも含めて返す。チケットに設定できるのは
// open のものだけのため、open が無い（空配列を含む）＝設定不能と判定できる。status の無い要素は open とみなす。
// 取得失敗時は true（除外対象）を返す。（判定できない間は通知しない側に倒す）
// 403・404 と想定外の JSON 構造は確定的な失敗としてキャッシュし、次の再取得契機（「今すぐ更新」・
// 間隔超過・再起動）まで問合せを繰り返さない。
// 接続失敗・5xx などの一時的な失敗は failedThisPoll にだけ記録し、次回ポーリングで再試行する。
// failedThisPoll は呼び出し側がポーリングごとに空で渡す。（同じ回にチケット件数分の再試行をしないため）
static bool projectHasOpenVersion(const Config& cfg, int projectId,
                                  std::unordered_map<int, bool>& cache,
                                  std::unordered_set<int>& failedThisPoll) {
    if (projectId <= 0) return true;
    auto it = cache.find(projectId);
    if (it != cache.end()) return it->second;
    if (failedThisPoll.count(projectId) != 0) return true;
    DWORD status = 0;
    auto obj = redmineGetJson(cfg,
        cfg.redmineUrl + L"/projects/" + std::to_wstring(projectId) + L"/versions.json",
        "projectHasOpenVersion(project=" + std::to_string(projectId) + ")", &status);
    if (!obj) {
        if (status == 403 || status == 404) cache[projectId] = true;
        else failedThisPoll.insert(projectId);
        return true;
    }
    try {
        bool has = false;
        if (obj.HasKey(L"versions")) {
            for (auto v : obj.GetNamedArray(L"versions")) {
                if (v.GetObject().GetNamedString(L"status", L"open") != L"open") continue;
                has = true;
                break;
            }
        }
        cache[projectId] = has;
        return has;
    }
    catch (...) {
        writeLog("projectHasOpenVersion: unexpected JSON structure, project="
            + std::to_string(projectId));
        cache[projectId] = true;
        return true;
    }
}

// /issues.json のフィルタクエリ文字列を組み立てる（純粋関数。単体テスト対象）
// 通常クエリは query_id=N。FALLBACK_QUERY_ID は assigned_to_id=me とする。
// me は Redmine がサーバ側で「自分の user id ＋所属グループ id」に展開するため
// （query.rb の me 置換。Redmine 2.1 以降）、グループ宛チケットも取得に含まれる。
static std::wstring issuesFilterQuery(int queryId) {
    if (queryId != FALLBACK_QUERY_ID)
        return L"query_id=" + std::to_wstring(queryId);
    return L"assigned_to_id=me";
}

// 保存クエリ 1 件の結果を total_count に達するまでページングして取得する
// 成功時 true。表示順のソートは行わない。（呼び出し側が和集合を作ってからまとめてソートする）
// API には sort=id を明示指定する。既定やクエリ設定のソート（updated_on 等）は
// ページ取得の合間にチケットが更新されると順位が動き、オフセット走査で同一チケットの
// 重複や取りこぼしが起きる。取りこぼしは次回ポーリングで「新規」誤通知になるため、
// ページング中に順位が変わらない安定キー id で走査する。（表示順には使わない）
// ただし保存クエリに group_by があると、Redmine はその列を sort=id より優先し、API からは解除できない。
// 走査中にその列の値が変わると順位が動き、総数が同じまま重複と取りこぼしが起きるため、
// 同じ id を 2 回受信したら部分結果を破棄して先頭ページから取り直す。
// また順位の安定は「走査済みページからのチケット離脱による前詰め」を防げない。
// 前詰めが起きると offset 境界の 1 件が飛び、total_count も同数減るため
// 末尾の offset < total チェックでは構造的に検出できない。そこで全ページで
// total_count の不変を検証し、変化したら部分結果を破棄して先頭ページから取り直す。
// 取り直しは PAGING_RESTART_MAX 回までで、超えたら失敗を返して次回ポーリングに委ねる。
// （空振りのコストは誤「新規」通知よりはるかに軽い。取り直さずに失敗にすると、集合の
// 正常な更新が接続エラーの Toast として通知されるため、関数内で取り直す）
// 失敗ログにクエリ id を含めるのは、複数クエリ運用でどのクエリが壊れているかを
// ログだけで切り分けられるようにするため。
// outAuthError は省略可（nullptr）。HTTP 401 検出時に true を書き込む。呼び出し側が
// 認証エラー（api_key 無効）と一般的な取得失敗を区別するために使う。
// outQueryError は省略可（nullptr）。HTTP 404 検出時に true を書き込む。
// Redmine は、存在しないクエリ、削除済みのクエリ、プロジェクト配下にある非グローバルなクエリのいずれでも 404 を返し、
// どれも query_ids の修正なしにはリトライで解決しない確定的な失敗。
// outForbiddenQueryId は省略可（nullptr）。HTTP 403（表示する権限のないクエリ）の検出時に queryId を書き込む。
// 権限は Redmine 側の設定で戻り得るため、404 と違って確定的な失敗とはしない。
// ただし queryId が FALLBACK_QUERY_ID のときは、どちらにも書き込まない。（担当フィルタの 404 と 403 は
// 設定不備を意味しないため、通常の接続エラーとして扱う）
// ネットワーク断は status 0、サーバ障害は 5xx になるため 404・403 と混同しない。
static bool fetchQueryIssues(const Config& cfg, int queryId, std::vector<Issue>& outIssues,
                             bool* outAuthError = nullptr, bool* outQueryError = nullptr,
                             int* outForbiddenQueryId = nullptr) {
    outIssues.clear();

    const std::string logTag = "fetchQueryIssues(" + std::to_string(queryId) + ")";
    // total_count の変化か id の重複による先頭からの取り直しの上限。超えたら失敗を返し次回ポーリングに委ねる。
    // （更新の多い Redmine で毎回失敗にならないよう 3 回まで許す。1 回の取り直しは 100 件単位の
    // 数ページで、変化がそれだけ続くのはまれ）
    static constexpr int PAGING_RESTART_MAX = 3;
    int restarts = 0;
    int offset = 0;
    int total  = -1;  // 初回ページの total_count で確定する（-1 は未確定）
    std::unordered_set<int> seenIds;  // 受信済みのチケット id（ページ間の重複の検出用）
    // do-while にしないのは、取り直しの continue が末尾条件（offset < total）へ飛び、
    // 0 < -1 でループを抜けて空の結果を成功にしてしまうため。終了判定は末尾に明示する
    for (;;) {
        std::wstring url = cfg.redmineUrl + L"/issues.json?" + issuesFilterQuery(queryId)
            + L"&sort=id&limit=100&offset=" + std::to_wstring(offset);
        DWORD status = 0;
        auto obj = redmineGetJson(cfg, url, logTag + " offset=" + std::to_string(offset), &status);
        if (!obj) {
            if (status == 401 && outAuthError)  *outAuthError  = true;
            if (status == 404 && queryId != FALLBACK_QUERY_ID && outQueryError) *outQueryError = true;
            if (status == 403 && queryId != FALLBACK_QUERY_ID && outForbiddenQueryId)
                *outForbiddenQueryId = queryId;
            return false;
        }
        try {
            if (obj.HasKey(L"errors")) {
                writeLog(logTag + ": API error response");
                return false;
            }
            // total_count がページ間で変化した＝走査中に集合が増減した。同じ id を 2 回受信した＝走査中に
            // 順位が動いた。どちらも取りこぼしの可能性があるため、部分結果を破棄して先頭ページから取り直す
            std::string restartReason;
            const int pageTotal = static_cast<int>(obj.GetNamedNumber(L"total_count", 0));
            if (total < 0) {
                total = pageTotal;
            }
            else if (pageTotal != total) {
                restartReason = "total_count changed during paging (" + std::to_string(total)
                    + " -> " + std::to_string(pageTotal) + ")";
            }
            if (restartReason.empty()) {
                auto arr = obj.GetNamedArray(L"issues");
                if (arr.Size() == 0) break;  // total_count 不整合による無限ループ防止
                for (auto item : arr) {
                    auto is = parseIssueObject(cfg, item.GetObject());
                    if (is.id > 0 && !seenIds.insert(is.id).second) {
                        restartReason = "duplicate issue id " + std::to_string(is.id) + " during paging";
                        break;
                    }
                    if (is.id > 0 && !is.updatedOn.empty()) outIssues.push_back(std::move(is));
                }
                offset += static_cast<int>(arr.Size());
            }
            if (!restartReason.empty()) {
                writeLog(logTag + ": " + restartReason + ", "
                    + (restarts < PAGING_RESTART_MAX ? "restarting" : "discarded"));
                if (restarts++ >= PAGING_RESTART_MAX || g_shutdownRequested) return false;
                outIssues.clear();
                seenIds.clear();
                offset = 0;
                total  = -1;
                continue;
            }
        }
        catch (...) {
            writeLog(logTag + ": unexpected JSON structure");
            return false;
        }
        if (offset >= total || g_shutdownRequested) break;
    }

    // シャットダウンによる中断や total_count 不整合で全件に達しなかった場合は失敗扱いとする。
    // 部分集合のまま成功を返すと state.json が欠落込みで上書きされ、次回に「新規」誤通知が出る
    if (offset < total) {
        writeLog(logTag + ": incomplete (" + std::to_string(offset) + "/"
            + std::to_string(total) + "), discarded");
        return false;
    }
    return true;
}

// query_ids の全クエリを取得し、チケット id で重複排除した和集合を返す
// 成功時 true。outIssues は updated_on 降順ソート済みで、各要素の queryIds に
// 「そのチケットが現れたクエリ id」を昇順で保持する。
// query_ids 省略（フォールバックモード）時は擬似クエリ FALLBACK_QUERY_ID の 1 件として
// 自分（と所属グループ）が担当のチケットを取得し、所属は {FALLBACK_QUERY_ID} になる。
// 1 クエリでも失敗したら全体を false として部分結果を破棄する。欠落込みの集合で
// state.json を上書きすると次回に「新規」誤通知が出るため。（単一クエリ時代の方針を維持）
// outAuthError は省略可。fetchQueryIssues のいずれかで HTTP 401 を観測したときに true を書く。
// outQueryError は省略可。同じく HTTP 404（query_id 不正）を観測したときに true を書く。
// outForbiddenQueryId は省略可。同じく HTTP 403 を観測したときに、そのクエリ id を書く。
static bool fetchIssues(const Config& cfg, std::vector<Issue>& outIssues,
                        bool* outAuthError = nullptr, bool* outQueryError = nullptr,
                        int* outForbiddenQueryId = nullptr) {
    outIssues.clear();
    std::unordered_map<int, size_t> indexById;  // チケット id → outIssues の位置
    for (int qid : trackedQueryIds(cfg)) {
        std::vector<Issue> part;
        if (!fetchQueryIssues(cfg, qid, part, outAuthError, outQueryError, outForbiddenQueryId))
            return false;
        for (auto& is : part) {
            auto [it, inserted] = indexById.try_emplace(is.id, outIssues.size());
            if (inserted) {
                is.queryIds = {qid};
                outIssues.push_back(std::move(is));
                continue;
            }
            // 重複チケットの表示フィールドは最初に現れたクエリの値を採用する。
            // 同一時刻に同一 API から取るため内容は一致し、差はポーリング中の更新時だけ。
            auto& dst = outIssues[it->second];
            if (std::find(dst.queryIds.begin(), dst.queryIds.end(), qid) == dst.queryIds.end())
                dst.queryIds.push_back(qid);
        }
        if (g_shutdownRequested) return false;  // 途中終了は部分集合なので失敗扱い
    }
    // 所属クエリは state.json 上で前回値と比較するため、query_ids の記述順に依存しない昇順へ正規化
    for (auto& is : outIssues) std::sort(is.queryIds.begin(), is.queryIds.end());
    std::sort(outIssues.begin(), outIssues.end(), [](const Issue& a, const Issue& b) {
        return a.updatedOn > b.updatedOn;
    });
    return true;
}

// 単一チケットを取得する（保存クエリの集合から外れたピンの表示用）
// 成功時 true。404（削除済み等）や接続エラーは false。
static bool fetchIssue(const Config& cfg, int id, Issue& out) {
    auto obj = redmineGetJson(cfg, issueUrl(cfg, id) + L".json",
                              "fetchIssue(" + std::to_string(id) + ")");
    if (!obj) return false;
    try {
        auto issue = obj.GetNamedObject(L"issue", nullptr);
        if (!issue) return false;
        out = parseIssueObject(cfg, issue);
        return out.id > 0;
    }
    catch (...) {
        writeLog("fetchIssue: unexpected JSON structure (id=" + std::to_string(id) + ")");
        return false;
    }
}

// UTC ISO 8601（YYYY-MM-DDThh:mm:ssZ）を epoch 秒に変換する
// 解釈不能なら -1 を返す。journal と updated_on の突き合わせに使う。
static long long isoUtcToEpoch(const std::string& iso) {
    SYSTEMTIME st;
    if (!parseIsoDateTime(iso, st)) return -1;
    struct tm t = {};
    t.tm_year = st.wYear - 1900;
    t.tm_mon  = st.wMonth - 1;
    t.tm_mday = st.wDay;
    t.tm_hour = st.wHour;
    t.tm_min  = st.wMinute;
    t.tm_sec  = st.wSecond;
    long long e = static_cast<long long>(_mkgmtime(&t));
    return e < 0 ? -1 : e;
}

// UTC ISO 8601 の時刻 isoUtc から hours 時間以内か（一覧の ✨・🆙 マーカーの判定）
// hours が 0 以下（new_mark_hours = 0 で無効）、または isoUtc が解釈不能（空・未取得）なら false。
// 未来の時刻（サーバとローカルの時計のずれ）は差が負になり、時間内とみなす。
static bool isWithinHours(const std::string& isoUtc, long long nowEpoch, int hours) {
    if (hours <= 0) return false;
    long long t = isoUtcToEpoch(isoUtc);
    if (t < 0) return false;
    return nowEpoch - t < static_cast<long long>(hours) * 3600;
}

// 一覧の {new} に出すマーカーの種別（Created = ✨、Updated = 🆙）
enum class NewMark { None, Created, Updated };

// {new} のマーカー種別を返す
// changeOn・changerId は最後の主要変更（説明・担当者・ステータスの変更かコメントの journal）の
// created_on と投稿者 id。（主要変更なし・未取得は空と 0）
// 主要変更から hours 時間以内で、投稿者が自分（myUserId。0 = 未取得は自分とみなさない）でなければ Updated。
// それ以外で起票から hours 時間以内なら Created。両方に当たる行は Updated を優先する。
// （既存チケットへの他人の更新を見落とさないことを、起票直後の目印より重く見るため）
static NewMark newMarkOf(const std::string& createdOn, const std::string& changeOn, int changerId,
                         int myUserId, long long nowEpoch, int hours) {
    const bool ownChange = myUserId != 0 && changerId == myUserId;
    if (!ownChange && isWithinHours(changeOn, nowEpoch, hours)) return NewMark::Updated;
    if (isWithinHours(createdOn, nowEpoch, hours)) return NewMark::Created;
    return NewMark::None;
}

// 一覧の行背景で強調する優先度の段階
enum class PriorityHighlight { None, Second, Top };

// 優先度 id の強調段階を返す
// priorities は有効な優先度の順位昇順（g_priorities と同じ並び）で、末尾が Top（標準構成の「今すぐ」）、
// 末尾から 2 番目が Second（標準構成の「急いで」）。名前で探さないのは表記の違うサーバでも効かせるためだ。
// （優先度順（期日考慮）の繰り上げ先と同じ位置規則）
// 有効な優先度が 1 つだけなら Top のみ、空（未取得）なら常に None。id 0（不明）と無効化済みの優先度も None。
static PriorityHighlight priorityHighlightOf(int priorityId, const std::vector<PriorityEntry>& priorities) {
    if (priorityId == 0 || priorities.empty()) return PriorityHighlight::None;
    if (priorityId == priorities.back().id) return PriorityHighlight::Top;
    if (priorities.size() >= 2 && priorityId == priorities[priorities.size() - 2].id)
        return PriorityHighlight::Second;
    return PriorityHighlight::None;
}

// journal がチケットの updated_on を作った更新かを判定する
// Redmine は issue を保存してから journal を保存するため同じ操作でも数秒ずれ得る。
// 差が JOURNAL_MATCH_TOLERANCE_SEC を超える場合は、journal を作らない更新（子チケットの
// 変更に伴う親の再計算や、閲覧権限のない private notes など）で updated_on だけが進んだと
// みなし、その journal の作者を最終更新者として扱わない。
// どちらかが解釈不能なら一致とみなす。（判定不能を理由に既存の挙動を変えない）
static constexpr long long JOURNAL_MATCH_TOLERANCE_SEC = 5;
static bool journalMatchesUpdate(const std::string& journalCreatedOn, const std::string& updatedOn) {
    long long a = isoUtcToEpoch(journalCreatedOn);
    long long b = isoUtcToEpoch(updatedOn);
    if (a < 0 || b < 0) return true;
    long long diff = b - a;
    return diff <= JOURNAL_MATCH_TOLERANCE_SEC && diff >= -JOURNAL_MATCH_TOLERANCE_SEC;
}

// 一覧取得時点の updated_on（listUpdatedOn）を作った journal の候補を選ぶ
// createdOns は昇順に並べた journal の created_on で、戻り値はその添字。（候補がなければ nullopt）
// 通常は、listUpdatedOn に許容幅を足した時刻までで最も新しい journal を選ぶ。
// 詳細応答の updated_on（detailUpdatedOn）が listUpdatedOn より新しければ、一覧の取得後に更新が入っている。
// その場合は listUpdatedOn との差が最小の journal を選び、同差なら新しい方を採る。
// さらに listUpdatedOn が起票日時（issueCreatedOn）と同じなら、一覧の取得時点では起票したままなので、
// 許容幅を使わず、listUpdatedOn より後の journal を選ばない。
// 日時を解釈できない journal は候補に含める。（journalMatchesUpdate と同じく既存の挙動に倒す）
static std::optional<size_t> selectUpdaterJournal(const std::vector<std::string>& createdOns,
                                                  const std::string& listUpdatedOn,
                                                  const std::string& detailUpdatedOn,
                                                  const std::string& issueCreatedOn)
{
    const long long listEpoch = isoUtcToEpoch(listUpdatedOn);
    const bool updatedAfterList = listEpoch >= 0 && isoUtcToEpoch(detailUpdatedOn) > listEpoch;
    const bool untouchedAtList  = updatedAfterList && listUpdatedOn == issueCreatedOn;
    const long long latest = listEpoch + (untouchedAtList ? 0 : JOURNAL_MATCH_TOLERANCE_SEC);
    std::optional<size_t> best;
    long long bestDiff = 0;
    for (size_t i = createdOns.size(); i-- > 0;) {
        const long long created = isoUtcToEpoch(createdOns[i]);
        if (created < 0 || listEpoch < 0) {
            if (!best) best = i;
            break;
        }
        if (created > latest) continue;
        const long long diff = created > listEpoch ? created - listEpoch : listEpoch - created;
        if (!best || diff < bestDiff) {
            best     = i;
            bestDiff = diff;
        }
        if (!updatedAfterList) break;
    }
    return best;
}

// 通知判定に使う journal 1 件分の要約
struct JournalSummary {
    std::string createdOn;
    int  userId         = 0;
    bool hasNote        = false;  // 空白以外を含むコメントがあるか
    bool changesKeyAttr = false;  // 説明・担当者・ステータスのいずれかを変えたか
};

// 他人の主要変更を探す期間の開始時刻（epoch 秒、この時刻を含む。判定できなければ -1）
// 既知のチケットは、前回の updated_on に JOURNAL_MATCH_TOLERANCE_SEC を足した時刻の次の秒とする。
// 前回の判定が updated_on と同じ更新とみなした journal を、今回もう一度通知しないため。
// 新規流入のチケットは前回ポーリングの取得開始時刻とする。
static long long othersChangeSince(int issueId, const PollState& prev) {
    auto it = prev.issues.find(issueId);
    if (it == prev.issues.end()) return isoUtcToEpoch(prev.polledOn);
    const long long last = isoUtcToEpoch(it->second.updatedOn);
    return last < 0 ? -1 : last + JOURNAL_MATCH_TOLERANCE_SEC + 1;
}

// 前回ポーリング以降にあった、未返信の他人の主要変更（コメントか説明・担当者・ステータスの変更）で最も新しいものを選ぶ
// journals は created_on の昇順で、戻り値はその添字。（なければ nullopt）
// 自分のコメントより前の変更は、読んで返信したとみなして選ばない。
// 一覧の取得後（listUpdatedOn に許容幅を足した時刻より後）の変更は、次回のポーリングで扱うため選ばない。
// 投稿者不明（0）の journal と、日時を解釈できない journal も選ばない。
static std::optional<size_t> selectOthersChange(const std::vector<JournalSummary>& journals,
                                                long long sinceEpoch, const std::string& listUpdatedOn,
                                                int myUserId)
{
    const long long listEpoch = isoUtcToEpoch(listUpdatedOn);
    if (myUserId == 0 || sinceEpoch < 0 || listEpoch < 0) return std::nullopt;
    for (size_t i = journals.size(); i-- > 0;) {
        const JournalSummary& j = journals[i];
        const long long created = isoUtcToEpoch(j.createdOn);
        if (created < 0) continue;
        if (created < sinceEpoch) break;
        if (j.userId == myUserId) {
            if (j.hasNote) break;
            continue;
        }
        if (created > listEpoch + JOURNAL_MATCH_TOLERANCE_SEC) continue;
        if (j.userId != 0 && (j.hasNote || j.changesKeyAttr)) return i;
    }
    return std::nullopt;
}

// 最終更新者（一覧取得時点の updated_on を作った journal の更新者）
// ok は journals を取得できたか。（空でも成功。通信失敗と区別する。更新者を特定できたかは userId で見る）
// userId 0 は journals 空（journal の無い新規チケット等）、一覧取得時点の updated_on に対応する journal が
// 無い（journal を伴わない更新）、または取得失敗を表す。
struct LastUpdater {
    bool        ok     = false;
    int         userId = 0;
    std::string userName;
    // notes が空白以外を含む最後の journal の投稿者（一覧の {commenter} 用。0 = コメントなし）
    // updated_on との突き合わせはしない。（一覧の表示専用で、抑止判定に使わないため）
    int         commenterId = 0;
    std::string commenterName;
    // 最後の主要変更の journal（一覧の 🆙 用。updated_on との突き合わせはしない。0・空 = 主要変更なし）
    int         changerId = 0;
    std::string changeOn;
    // userId が自分のとき、前回ポーリング以降に主要変更をした未返信の他人（0 = なし）
    int         otherChangerId = 0;
    std::string otherChangerName;
};

// journal が空白以外を含むコメント（notes）を持つか
// null・欠落はコメントなし。（GetNamedString は null で例外を投げるため型を見る）
static bool journalHasNote(const winrt::Windows::Data::Json::JsonObject& j) {
    auto nv = j.GetNamedValue(L"notes", nullptr);
    if (!nv || nv.ValueType() != winrt::Windows::Data::Json::JsonValueType::String) return false;
    std::wstring notes(nv.GetString());
    return notes.find_first_not_of(L" \t\r\n　") != std::wstring::npos;
}

// journal が説明・担当者・ステータスのいずれかを変えたか（🆙 の対象。優先度・期日などだけの変更は対象外）
// details の property "attr" が標準フィールドの変更で、name は API のフィールド名。
static bool journalChangesKeyAttr(const winrt::Windows::Data::Json::JsonObject& j) {
    using namespace winrt::Windows::Data::Json;
    auto dv = j.GetNamedValue(L"details", nullptr);
    if (!dv || dv.ValueType() != JsonValueType::Array) return false;
    for (auto d : dv.GetArray()) {
        if (d.ValueType() != JsonValueType::Object) continue;
        auto o = d.GetObject();
        if (o.GetNamedString(L"property", L"") != L"attr") continue;
        auto name = o.GetNamedString(L"name", L"");
        if (name == L"description" || name == L"assigned_to_id" || name == L"status_id") return true;
    }
    return false;
}

// 指定チケットの、一覧取得時点の updated_on（listUpdatedOn）を作った journal の更新者を取得する
// journals は API キーの持ち主の「コメントの表示順」の設定によって降順でも返るため、昇順に並べ直してから使う。
// 自分の操作の抑止判定（userId 比較）と Toast の更新者表示（userName）で 1 回の取得を共用する。
// 取得失敗時は userId 0 のまま返し、呼び出し側の抑止判定は通知する側に倒れる。
// 比較相手は詳細応答の updated_on でなく一覧側の値とする。（一覧の取得後に入った更新の投稿者を、
// 一覧時点の updated_on と組にして state.json に残すと、同じ更新を 2 回通知するため）
// 一覧の取得後に入った更新は、次回のポーリングで updated_on が進んだときに扱う。
// 選んだ journal（selectUpdaterJournal）が listUpdatedOn と一致しない（journalMatchesUpdate が false）場合も
// userId 0 で返す。自分の古い journal を根拠に他人の更新を自分の操作として抑止しないため。
// 一覧の {commenter} 用の最後のコメント投稿者と、🆙 用の最後の主要変更（説明・担当者・ステータスの変更かコメント）も同じ取得で返す。
// 更新者が自分（myUserId）なら、sinceEpoch 以降に主要変更をした未返信の他人（selectOthersChange）も返す。
static LastUpdater fetchLastUpdater(const Config& cfg, int id, const std::string& listUpdatedOn,
                                    long long sinceEpoch, int myUserId) {
    LastUpdater lu;
    auto obj = redmineGetJson(cfg, issueUrl(cfg, id) + L".json?include=journals",
                              "fetchLastUpdater(" + std::to_string(id) + ")");
    if (!obj) return lu;
    try {
        auto issue = obj.GetNamedObject(L"issue", nullptr);
        if (!issue || !issue.HasKey(L"journals")) return lu;
        using winrt::Windows::Data::Json::JsonObject;
        auto arr = issue.GetNamedArray(L"journals");
        lu.ok = true;  // journals を取得できた（空でも成功。呼び出し側が失敗時の再解決を判断する）
        if (arr.Size() == 0) return lu;
        // 返る順序が設定で変わるため、作成順（昇順）に並べ直す。created_on は UTC ISO 8601 で辞書順比較できる
        std::vector<JsonObject> journals;
        for (uint32_t i = 0; i < arr.Size(); ++i) journals.push_back(arr.GetObjectAt(i));
        std::sort(journals.begin(), journals.end(), [](const JsonObject& a, const JsonObject& b) {
            const auto ca = a.GetNamedString(L"created_on", L"");
            const auto cb = b.GetNamedString(L"created_on", L"");
            if (ca != cb) return ca < cb;
            return a.GetNamedNumber(L"id", 0) < b.GetNamedNumber(L"id", 0);
        });
        // 末尾から遡り、一覧の {commenter} 用の最後のコメント投稿者と、🆙 用の最後の主要変更を探す
        // （最終更新者の journal の突き合わせ失敗でも確定させるため、早期 return より前に置く）
        // コメントは主要変更に含まれるため、主要変更は最後のコメントと同じか、それより新しい journal になる。
        bool changeFound = false;
        for (size_t i = journals.size(); i-- > 0;) {
            const JsonObject& j = journals[i];
            const bool hasNote = journalHasNote(j);
            if (!hasNote && !journalChangesKeyAttr(j)) continue;
            auto ju = j.GetNamedObject(L"user", nullptr);
            if (!changeFound) {
                changeFound  = true;
                lu.changeOn  = winrt::to_string(j.GetNamedString(L"created_on", L""));
                lu.changerId = ju ? static_cast<int>(ju.GetNamedNumber(L"id", 0)) : 0;
            }
            if (hasNote && ju) {
                lu.commenterId   = static_cast<int>(ju.GetNamedNumber(L"id", 0));
                lu.commenterName = winrt::to_string(ju.GetNamedString(L"name", L""));
                break;
            }
        }
        std::vector<std::string> createdOns;
        for (const auto& j : journals)
            createdOns.push_back(winrt::to_string(j.GetNamedString(L"created_on", L"")));
        const auto selected = selectUpdaterJournal(createdOns, listUpdatedOn,
            winrt::to_string(issue.GetNamedString(L"updated_on", L"")),
            winrt::to_string(issue.GetNamedString(L"created_on", L"")));
        if (!selected || !journalMatchesUpdate(createdOns[*selected], listUpdatedOn)) {
            writeLog("fetchLastUpdater(" + std::to_string(id)
                + "): no journal matches updated_on; updater unknown");
            return lu;
        }
        auto user = journals[*selected].GetNamedObject(L"user", nullptr);
        if (!user) return lu;
        lu.userId   = static_cast<int>(user.GetNamedNumber(L"id", 0));
        lu.userName = winrt::to_string(user.GetNamedString(L"name", L""));
        if (myUserId == 0 || lu.userId != myUserId) return lu;
        std::vector<JournalSummary> summaries;
        for (size_t i = 0; i < journals.size(); ++i) {
            auto ju = journals[i].GetNamedObject(L"user", nullptr);
            summaries.push_back({createdOns[i], ju ? static_cast<int>(ju.GetNamedNumber(L"id", 0)) : 0,
                                 journalHasNote(journals[i]), journalChangesKeyAttr(journals[i])});
        }
        if (const auto other = selectOthersChange(summaries, sinceEpoch, listUpdatedOn, myUserId)) {
            lu.otherChangerId   = summaries[*other].userId;
            lu.otherChangerName = winrt::to_string(
                journals[*other].GetNamedObject(L"user").GetNamedString(L"name", L""));
        }
        return lu;
    }
    catch (...) {
        return lu;
    }
}

// ユーザの姓・名（/users/{id}.json の lastname / firstname）
struct UserNames {
    std::string lastName;
    std::string firstName;
};

// ユーザ id から姓・名を取得する（セッション内キャッシュ）
// Redmine のユーザ名文字列は姓名が無区切りで分割できない。一覧の {lastname} と {firstname} に
// 使うため /users/{id}.json を引く。
// 403・404（参照権限なし・ロック済みなど）と想定外の JSON 構造は確定的な失敗として両方空を
// キャッシュし、毎回の再試行を抑える。（呼び出し側が姓をフルネームへフォールバックする）
// 接続失敗・5xx などの一時的な失敗はキャッシュせず nullopt を返す。呼び出し側は表示名を
// 確定せず、次回ポーリングで再解決する。（フルネームへの縮退を state.json に保存しないため）
static std::optional<UserNames> resolveUserNames(const Config& cfg, int userId,
                                                 std::unordered_map<int, UserNames>& cache)
{
    if (userId <= 0) return UserNames{};
    auto it = cache.find(userId);
    if (it != cache.end()) return it->second;
    UserNames names;
    DWORD status = 0;
    auto obj = redmineGetJson(cfg, cfg.redmineUrl + L"/users/" + std::to_wstring(userId) + L".json",
                              "resolveUserNames(user=" + std::to_string(userId) + ")", &status);
    if (!obj && status != 403 && status != 404) return std::nullopt;
    if (obj) {
        try {
            auto user = obj.GetNamedObject(L"user", nullptr);
            if (user) {
                names.lastName  = winrt::to_string(user.GetNamedString(L"lastname", L""));
                names.firstName = winrt::to_string(user.GetNamedString(L"firstname", L""));
            }
        }
        catch (...) {
            writeLog("resolveUserNames: unexpected JSON structure (user="
                + std::to_string(userId) + ")");
        }
    }
    cache[userId] = names;
    return names;
}

// 前回状態（state.json）のキャッシュから最終更新者などを写す
// updated_on が変わらず、必要な値がそろっているときだけ写して true を返す。false なら is は変えない。
static bool applyCachedUpdater(Issue& is, const PollState& prev) {
    auto it = prev.issues.find(is.id);
    if (it == prev.issues.end()) return false;
    const StateEntry& e = it->second;
    if (e.updatedOn != is.updatedOn || e.updaterDisplay.empty() || e.authorDisplay.empty() || !e.hasChange)
        return false;
    is.updaterId        = e.updaterId;
    is.updaterDisplay   = e.updaterDisplay;
    is.updaterFirst     = e.updaterFirst;
    is.authorDisplay    = e.authorDisplay;
    is.commenterDisplay = e.commenterDisplay;
    is.changeOn         = e.changeOn;
    is.changerId        = e.changerId;
    return true;
}

// 一覧・Toast 用に各チケットの最終更新者を確定する
// updated_on が前回ポーリングから変わっていないチケットは state.json のキャッシュを使う。
// 変わったチケットと新規のチケットだけ journals を取得する。（定常時の追加 HTTP は変化分のみ）
// journal の無いチケットと、一覧取得時点の updated_on に対応する journal が無いチケット（journal を伴わない
// 更新）は起票者を表示名にし、updaterId は 0 のまま抑止しない。取得失敗（journals と、姓・名の
// 一時的な失敗）は表示名を空のまま残して次回ポーリングで再解決する。通知抑止（deliverPollResults）もここで確定した updaterId を
// 使うため、journals の取得は本関数だけで行う。
// 一覧の {author}（起票者の姓）と {commenter}（最後のコメント投稿者の姓）、🆙 用の最後の主要変更も同じ取得で確定する。
static void resolveUpdaters(const Config& cfg, std::vector<Issue>& issues,
                            const PollState& prev,
                            std::unordered_map<int, UserNames>& nameCache)
{
    for (auto& is : issues) {
        if (g_shutdownRequested) return;
        if (applyCachedUpdater(is, prev)) continue;
        LastUpdater lu = fetchLastUpdater(cfg, is.id, is.updatedOn,
                                          othersChangeSince(is.id, prev), g_myUserId.load());
        is.updaterId   = lu.userId;
        is.updaterName = lu.userName;
        is.otherChangerId   = lu.otherChangerId;
        is.otherChangerName = lu.otherChangerName;
        // 取得失敗は表示名を空のまま残し、次回ポーリングのキャッシュミスで再解決する。
        // （誤った名前を state.json に保存しない。抑止判定は userId 0 で通知側に倒れる）
        if (!lu.ok) continue;
        is.changeOn  = lu.changeOn;
        is.changerId = lu.changerId;
        // journal の無いチケットと journal を伴わない更新は起票者を表示名にする。
        // （表示名を空にすると次回もキャッシュミスして毎回 journals を引き直すため）
        int         dispId   = lu.userId != 0 ? lu.userId : is.authorId;
        std::string dispName = lu.userId != 0 ? lu.userName : is.authorName;
        auto names       = resolveUserNames(cfg, dispId, nameCache);
        auto authorNames = resolveUserNames(cfg, is.authorId, nameCache);
        std::optional<UserNames> commenterNames = UserNames{};
        if (lu.commenterId != 0) commenterNames = resolveUserNames(cfg, lu.commenterId, nameCache);
        // 姓・名の一時的な取得失敗は journals の取得失敗と同じく表示名を空のまま残し、次回ポーリングで
        // 再解決する。（フルネームへの縮退が state.json のキャッシュに残り、更新まで戻らなくなるため）
        if (!names || !authorNames || !commenterNames) continue;
        is.updaterDisplay   = names->lastName;
        is.updaterFirst = names->firstName;
        if (is.updaterDisplay.empty()) is.updaterDisplay = dispName;
        // 起票者と最後のコメント投稿者の姓（{author}・{commenter}）。姓が取れなければフルネーム
        is.authorDisplay = authorNames->lastName.empty() ? is.authorName : authorNames->lastName;
        is.commenterDisplay.clear();
        if (lu.commenterId != 0) {
            is.commenterDisplay = commenterNames->lastName.empty() ? lu.commenterName : commenterNames->lastName;
        }
    }
}

// ==================== ダッキング ====================

// プロセス ID からプロセス名（小文字）を取得する
// アクセス不可・取得失敗時は空文字列を返す
static std::wstring getProcessName(DWORD pid) {
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    wchar_t buf[MAX_PATH];
    DWORD size = MAX_PATH;
    bool ok = QueryFullProcessImageNameW(hProc, 0, buf, &size) != 0;
    CloseHandle(hProc);
    if (!ok) return {};
    std::wstring name = PathFindFileNameW(buf);
    CharLowerW(name.data());
    return name;
}

// 対象プロセスのオーディオセッションをミュートし、復元用リストを返す
//
// targets が空の場合は空リストを返す。（ダッキング無効）
// COM デバイス取得失敗時はログ出力して空リストを返す。
// 元々ミュート済みのセッションはスキップする。（復元時にアンミュートしない）
// 呼び出し元は COM が初期化済みであること。（STA/MTA 問わず）
static std::vector<winrt::com_ptr<ISimpleAudioVolume>> duckAudioSessions(
    const std::vector<std::wstring>& targets)
{
    std::vector<winrt::com_ptr<ISimpleAudioVolume>> muted;
    if (targets.empty()) return muted;

    // targets を小文字化した比較セットを作成
    std::set<std::wstring> targetSet;
    for (const auto& t : targets) {
        std::wstring lower = t;
        CharLowerW(lower.data());
        targetSet.insert(lower);
    }

    // デフォルト再生デバイスの取得
    winrt::com_ptr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator), enumerator.put_void()))) {
        writeLog("duckAudioSessions: failed to create IMMDeviceEnumerator");
        return muted;
    }

    winrt::com_ptr<IMMDevice> device;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, device.put()))) {
        writeLog("duckAudioSessions: failed to get default audio endpoint");
        return muted;
    }

    // セッションマネージャ取得
    winrt::com_ptr<IAudioSessionManager2> mgr;
    if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL,
            nullptr, mgr.put_void()))) {
        writeLog("duckAudioSessions: failed to activate IAudioSessionManager2");
        return muted;
    }

    // セッション列挙
    winrt::com_ptr<IAudioSessionEnumerator> sessionEnum;
    if (FAILED(mgr->GetSessionEnumerator(sessionEnum.put()))) {
        writeLog("duckAudioSessions: failed to get session enumerator");
        return muted;
    }

    int count = 0;
    if (FAILED(sessionEnum->GetCount(&count))) {
        writeLog("duckAudioSessions: failed to get session count");
        return muted;
    }

    for (int i = 0; i < count; i++) {
        winrt::com_ptr<IAudioSessionControl> ctrl;
        if (FAILED(sessionEnum->GetSession(i, ctrl.put()))) continue;

        auto ctrl2 = ctrl.try_as<IAudioSessionControl2>();
        if (!ctrl2) continue;

        DWORD pid = 0;
        ctrl2->GetProcessId(&pid);
        if (pid == 0) continue;

        auto name = getProcessName(pid);
        if (name.empty() || targetSet.find(name) == targetSet.end()) continue;

        auto vol = ctrl.try_as<ISimpleAudioVolume>();
        if (!vol) continue;

        // 元々ミュート済みのセッションはスキップ
        BOOL alreadyMuted = FALSE;
        vol->GetMute(&alreadyMuted);
        if (alreadyMuted) continue;

        vol->SetMute(TRUE, nullptr);
        muted.push_back(vol);
    }

    if (!muted.empty()) {
        writeLog("duckAudioSessions: muted " + std::to_string(muted.size()) + " session(s)");
    }
    return muted;
}

// ミュートしたセッションを復元する
static void unduckAudioSessions(std::vector<winrt::com_ptr<ISimpleAudioVolume>>& muted) {
    for (auto& vol : muted) {
        vol->SetMute(FALSE, nullptr);
    }
    muted.clear();
}

// ==================== レジストリ設定 ====================

// レジストリパス（ユーザ設定の永続化先）
static constexpr const wchar_t* REG_KEY_PATH        = L"SOFTWARE\\redntfy";
static constexpr const wchar_t* REG_SOUND_ENABLED     = L"SoundEnabled";
static constexpr const wchar_t* REG_MUTE_IN_MEETING   = L"MuteInMeeting";
static constexpr const wchar_t* REG_ASSIGNED_TO_ME    = L"AssignedToMeOnly";
static constexpr const wchar_t* REG_LIST_SORT         = L"ListSort";   // 一覧の並び順（ListSort の値）
static constexpr const wchar_t* REG_SORT_BY_DUE       = L"SortByDue";  // 旧トグル。ListSort 不在時の移行読み込み専用で書き込まない
static constexpr const wchar_t* REG_EXCLUDE_NO_VERSION = L"ExcludeNoVersion";
static constexpr const wchar_t* REG_MUTE_OWN_CHANGES  = L"MuteOwnChanges";
static constexpr const wchar_t* REG_EXCLUDE_HIDDEN    = L"ExcludeHidden";
static constexpr const wchar_t* REG_HOVER_POPUP       = L"HoverPopupEnabled";
static constexpr const wchar_t* REG_NOTIFIED_VERSION  = L"NotifiedUpdateVersion";

// Windows スタートアップ登録用レジストリ（HKCU Run キー）
static constexpr const wchar_t* REG_RUN_KEY_PATH    = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static constexpr const wchar_t* REG_RUN_VALUE_NAME  = L"redntfy";

// レジストリ DWORD 値の読み取り
// キーまたは値が存在しない場合は defaultVal を返す
static DWORD readRegDword(const wchar_t* valueName, DWORD defaultVal) {
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, instanceName(REG_KEY_PATH).c_str(), valueName,
            RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS)
        return value;
    return defaultVal;
}

// レジストリ DWORD 値の書き込み
// キーが存在しない場合は自動作成する
static void writeRegDword(const wchar_t* valueName, DWORD value) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, instanceName(REG_KEY_PATH).c_str(), 0, nullptr,
            0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        writeLog("registry key create failed: " + wideToUtf8(valueName));
        return;
    }
    if (RegSetValueExW(hKey, valueName, 0, REG_DWORD,
            reinterpret_cast<const BYTE*>(&value), sizeof(value)) != ERROR_SUCCESS)
        writeLog("registry write failed: " + wideToUtf8(valueName));
    RegCloseKey(hKey);
}

// レジストリ REG_SZ 値の読み取り
// キーまたは値が存在しない場合は空文字列を返す
static std::wstring readRegString(const wchar_t* valueName) {
    DWORD type = 0, size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, instanceName(REG_KEY_PATH).c_str(), valueName,
            RRF_RT_REG_SZ, &type, nullptr, &size) != ERROR_SUCCESS || size == 0)
        return {};
    std::wstring value(size / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, instanceName(REG_KEY_PATH).c_str(), valueName,
            RRF_RT_REG_SZ, &type, value.data(), &size) != ERROR_SUCCESS)
        return {};
    value.resize(size / sizeof(wchar_t));
    // RegGetValueW は null 終端を含むサイズを返すため、末尾の null を除去
    if (!value.empty() && value.back() == L'\0') value.pop_back();
    return value;
}

// レジストリ REG_SZ 値の書き込み
// キー REG_KEY_PATH が存在しない場合は RegCreateKeyExW が自動作成する。
static void writeRegString(const wchar_t* valueName, const std::wstring& value) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, instanceName(REG_KEY_PATH).c_str(), 0, nullptr,
            0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        writeLog("registry key create failed: " + wideToUtf8(valueName));
        return;
    }
    DWORD byteSize = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    if (RegSetValueExW(hKey, valueName, 0, REG_SZ,
            reinterpret_cast<const BYTE*>(value.c_str()), byteSize) != ERROR_SUCCESS)
        writeLog("registry write failed: " + wideToUtf8(valueName));
    RegCloseKey(hKey);
}

// スタートアップ登録の有無判定
// HKCU Run キーに redntfy 値が存在すれば登録済みとみなす
static bool isStartupRegistered() {
    return RegGetValueW(HKEY_CURRENT_USER, REG_RUN_KEY_PATH, REG_RUN_VALUE_NAME,
        RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

// スタートアップへ登録
// 現在の実行ファイルパスを二重引用符で括って HKCU Run キーに書き込む
static void registerStartup() {
    wchar_t exePath[MAX_PATH];
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0) {
        writeLog("startup register: GetModuleFileNameW failed");
        return;
    }
    std::wstring quoted = std::wstring(L"\"") + exePath + L"\"";
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_RUN_KEY_PATH, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        writeLog("startup register: RegOpenKeyExW failed");
        return;
    }
    DWORD byteSize = static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t));
    if (RegSetValueExW(hKey, REG_RUN_VALUE_NAME, 0, REG_SZ,
            reinterpret_cast<const BYTE*>(quoted.c_str()), byteSize) != ERROR_SUCCESS)
        writeLog("startup register: RegSetValueExW failed");
    RegCloseKey(hKey);
}

// スタートアップ登録を解除
// HKCU Run キーから redntfy 値を削除する。値が存在しない場合はエラーを無視
static void unregisterStartup() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_RUN_KEY_PATH, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        writeLog("startup unregister: RegOpenKeyExW failed");
        return;
    }
    LONG r = RegDeleteValueW(hKey, REG_RUN_VALUE_NAME);
    if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND)
        writeLog("startup unregister: RegDeleteValueW failed");
    RegCloseKey(hKey);
}

// ==================== マイク/カメラ使用検出 ====================

// レジストリ（CapabilityAccessManager）でデバイス使用中かを判定する
//
// deviceType: "microphone" または "webcam"
// LastUsedTimeStop == 0 のサブキーがあれば使用中。（UWP 配下 + NonPackaged 配下の両方を走査）
static bool isRegistryDeviceInUse(const wchar_t* deviceType) {
    std::wstring basePath = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion"
        L"\\CapabilityAccessManager\\ConsentStore\\";
    basePath += deviceType;

    auto checkSubKeys = [](const std::wstring& keyPath, bool skipNonPackaged) -> bool {
        // RAII ガード：例外（std::bad_alloc 等）でもハンドルを確実に閉じる
        struct Guard { HKEY h = nullptr; ~Guard() { if (h) RegCloseKey(h); } };

        Guard kg;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, keyPath.c_str(), 0, KEY_READ, &kg.h) != ERROR_SUCCESS)
            return false;

        bool inUse = false;
        wchar_t subName[256];
        DWORD subNameSize;

        for (DWORD idx = 0; !inUse; idx++) {
            subNameSize = _countof(subName);
            if (RegEnumKeyExW(kg.h, idx, subName, &subNameSize,
                    nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            if (skipNonPackaged && wcscmp(subName, L"NonPackaged") == 0) continue;

            Guard sg;
            std::wstring subPath = keyPath + L"\\" + subName;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, subPath.c_str(), 0, KEY_READ, &sg.h) != ERROR_SUCCESS)
                continue;

            DWORD64 lastUsedTimeStop = 0;
            DWORD dataSize = sizeof(lastUsedTimeStop);
            DWORD dataType;
            if (RegQueryValueExW(sg.h, L"LastUsedTimeStop", nullptr, &dataType,
                    reinterpret_cast<LPBYTE>(&lastUsedTimeStop), &dataSize) == ERROR_SUCCESS
                && dataType == REG_QWORD && lastUsedTimeStop == 0) {
                inUse = true;
            }
        }
        return inUse;
    };

    if (checkSubKeys(basePath, true))                              return true; // UWP
    if (checkSubKeys(basePath + L"\\NonPackaged", false))          return true; // Win32
    return false;
}

// WASAPI でマイクキャプチャセッションがアクティブかを判定する
//
// ポーリングスレッドの MTA COM を利用。（呼び出し元スレッドで CoInitializeEx 済み前提）
// レジストリで検出できない仮想オーディオデバイス経由の使用を補完検出する。
static bool isMicCaptureActive() {
    winrt::com_ptr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator), enumerator.put_void())))
        return false;

    winrt::com_ptr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, collection.put())))
        return false;

    UINT deviceCount = 0;
    collection->GetCount(&deviceCount);

    for (UINT i = 0; i < deviceCount; i++) {
        winrt::com_ptr<IMMDevice> device;
        if (FAILED(collection->Item(i, device.put()))) continue;

        winrt::com_ptr<IAudioSessionManager2> mgr;
        if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL,
                nullptr, mgr.put_void()))) continue;

        winrt::com_ptr<IAudioSessionEnumerator> sessionEnum;
        if (FAILED(mgr->GetSessionEnumerator(sessionEnum.put()))) continue;

        int sessionCount = 0;
        sessionEnum->GetCount(&sessionCount);

        for (int si = 0; si < sessionCount; si++) {
            winrt::com_ptr<IAudioSessionControl> ctrl;
            if (FAILED(sessionEnum->GetSession(si, ctrl.put()))) continue;

            // システムサウンドセッションはスキップ
            auto ctrl2 = ctrl.try_as<IAudioSessionControl2>();
            if (ctrl2 && ctrl2->IsSystemSoundsSession() == S_OK) continue;

            AudioSessionState state;
            if (SUCCEEDED(ctrl->GetState(&state)) && state == AudioSessionStateActive)
                return true;
        }
    }
    return false;
}

// マイクまたはカメラの使用状態を判定する
//
// レジストリ → WASAPI の順で検出し、いずれかが true なら使用中。
// WASAPI 補完（isMicCaptureActive）はマイクのみ対象。（カメラはレジストリ検出のみ）
static bool isMeetingActive() {
    if (isRegistryDeviceInUse(L"microphone")) return true;
    if (isRegistryDeviceInUse(L"webcam"))     return true;
    return isMicCaptureActive(); // レジストリ未検出分の補完
}

// ==================== 通知音前処理 ====================

// WAV の 16bit PCM サンプルにラウドネスノーマライズを適用する
//
// EBU R128 に基づく統合ラウドネス測定（libebur128）でゲインを算出し、
// 全サンプルに乗算する。ピークが peak_ceiling を超えないようゲインを制限する。
// ほぼ無音（ピーク < 1e-6f）ならスキップする。
static void normalizeLoudness(std::vector<int16_t>& samples, int channels,
                              int sampleRate, float target, float peakCeiling) {
    if (samples.empty()) return;

    UINT32 frames = static_cast<UINT32>(samples.size()) / channels;
    std::vector<float> flt(samples.size());
    for (size_t i = 0; i < samples.size(); i++)
        flt[i] = static_cast<float>(samples[i]) / 32768.0f;

    // ピーク確認（ほぼ無音はスキップ）
    float peak = 0.0f;
    for (float s : flt) {
        float v = std::fabs(s);
        if (v > peak) peak = v;
    }
    if (peak < 1e-6f) return;

    // 統合ラウドネス測定
    ebur128_state* state = ebur128_init(
        static_cast<unsigned>(channels),
        static_cast<unsigned long>(sampleRate),
        EBUR128_MODE_I);
    if (!state) return;

    if (ebur128_add_frames_float(state, flt.data(), frames) != EBUR128_SUCCESS) {
        ebur128_destroy(&state);
        return;
    }

    double loudness = 0.0;
    int result = ebur128_loudness_global(state, &loudness);
    ebur128_destroy(&state);

    if (result != EBUR128_SUCCESS || std::isinf(loudness)) return;

    float gain = static_cast<float>(std::pow(10.0, (target - loudness) / 20.0));
    if (peak * gain > peakCeiling) gain = peakCeiling / peak;

    for (int16_t& s : samples) {
        float v = static_cast<float>(s) * gain;
        if (v > 32767.0f)  v = 32767.0f;
        if (v < -32768.0f) v = -32768.0f;
        s = static_cast<int16_t>(v);
    }
}

// WAV ファイルを読み込み、ラウドネスノーマライズを適用して g_wavCache に格納する
//
// 起動時（設定読み込み後）に 1 回だけ呼び出す。以降の再生は g_wavCache を使い回す。
// 16bit PCM WAV のみ対応。ファイルが存在しない場合は g_wavCache.valid = false のまま。
static void loadWavAndNormalize(const std::wstring& exeDir, const Config& cfg) {
    g_wavCache = WavCache{};

    std::wstring soundPath = exeDir + L"\\" + DEFAULT_SOUND_FILE;
    HANDLE hFile = CreateFileW(soundPath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        writeLog("loadWavAndNormalize: sound.wav not found");
        return;
    }

    // ファイルサイズ上限の検証（不正ファイルでの過大メモリ確保を防止）
    {
        LARGE_INTEGER fsz = {};
        if (!GetFileSizeEx(hFile, &fsz) || fsz.QuadPart <= 0
                || static_cast<ULONGLONG>(fsz.QuadPart) > MAX_WAV_FILE_BYTES) {
            writeLog("loadWavAndNormalize: sound.wav size out of range");
            CloseHandle(hFile);
            return;
        }
    }

    WAVEFORMATEX wavFmt = {};
    std::vector<int16_t> samples;

    // RIFF/WAVE ヘッダ検証
    {
        char buf[12] = {};
        DWORD nRead = 0;
        ReadFile(hFile, buf, 12, &nRead, nullptr);
        if (nRead != 12 || memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0) {
            writeLog("loadWavAndNormalize: invalid RIFF/WAVE header");
            goto cleanup;
        }
    }

    // チャンク走査
    {
        bool hasFmt  = false;
        bool hasData = false;
        while (!hasData) {
            char  id[4]     = {};
            DWORD chunkSize = 0;
            DWORD nRead     = 0;
            if (!ReadFile(hFile, id, 4, &nRead, nullptr) || nRead != 4) break;
            if (!ReadFile(hFile, &chunkSize, 4, &nRead, nullptr) || nRead != 4) break;

            if (memcmp(id, "fmt ", 4) == 0) {
                DWORD readSize = min(chunkSize, (DWORD)sizeof(WAVEFORMATEX));
                if (!ReadFile(hFile, &wavFmt, readSize, &nRead, nullptr) || nRead != readSize) {
                    writeLog("loadWavAndNormalize: failed to read fmt chunk");
                    goto cleanup;
                }
                // LONG 範囲超過・シーク失敗は走査終了として扱う（不明チャンクの読み飛ばしと同じ）
                if (chunkSize > readSize) {
                    const DWORD skipSize = chunkSize - readSize;
                    if (skipSize > (DWORD)LONG_MAX) break;
                    if (SetFilePointer(hFile, (LONG)skipSize, nullptr, FILE_CURRENT) == INVALID_SET_FILE_POINTER)
                        break;
                }
                // nBlockAlign は再生時の memcpy の長さに使うため nChannels×2（16bit）と一致を要求する。
                // （不整合なファイルでは samples の末尾を越えて読む）
                if (wavFmt.wFormatTag != WAVE_FORMAT_PCM || wavFmt.wBitsPerSample != 16
                        || wavFmt.nSamplesPerSec == 0 || wavFmt.nChannels == 0
                        || wavFmt.nBlockAlign != wavFmt.nChannels * 2) {
                    writeLog("loadWavAndNormalize: unsupported format, only 16bit PCM WAV is supported");
                    goto cleanup;
                }
                wavFmt.cbSize = 0;  // PCM に拡張部はない。（WASAPI は PCM でも cbSize を参照する）
                hasFmt = true;
            }
            else if (memcmp(id, "data", 4) == 0) {
                if (!hasFmt) {
                    writeLog("loadWavAndNormalize: data chunk before fmt chunk");
                    goto cleanup;
                }
                // data チャンク全体を一括読み込み（チャンクサイズも上限で防御）
                if (chunkSize > MAX_WAV_FILE_BYTES) {
                    writeLog("loadWavAndNormalize: data chunk size out of range");
                    goto cleanup;
                }
                // 奇数サイズの WAV で ReadFile がバッファ境界外を要求しないよう int16_t に整列
                DWORD totalBytes = chunkSize & ~1u;
                samples.resize(totalBytes / sizeof(int16_t));
                // 短読みは破損 WAV の許容範囲として実測バイト数を採るが、
                // ReadFile 自体の失敗は無音再生になるため打ち切る
                if (!ReadFile(hFile, samples.data(), totalBytes, &nRead, nullptr)) {
                    writeLog("loadWavAndNormalize: failed to read data chunk");
                    goto cleanup;
                }
                samples.resize(nRead / sizeof(int16_t));
                hasData = true;
            }
            else {
                // 奇数サイズのチャンクは 1 バイトパディングを含む（RIFF 仕様）
                // chunkSize+1 のオーバーフロー・LONG 範囲超過・シーク失敗は走査終了として扱う
                DWORD skipSize = chunkSize + 1;
                if (skipSize < chunkSize || skipSize > (DWORD)LONG_MAX) break;
                skipSize &= ~1u;
                if (SetFilePointer(hFile, (LONG)skipSize, nullptr, FILE_CURRENT) == INVALID_SET_FILE_POINTER)
                    break;
            }
        }
        if (!hasFmt || !hasData) {
            writeLog("loadWavAndNormalize: fmt or data chunk not found");
            goto cleanup;
        }
    }

    // ラウドネスノーマライズ
    if (cfg.loudnessEnabled) {
        normalizeLoudness(samples, wavFmt.nChannels, (int)wavFmt.nSamplesPerSec,
                          cfg.loudnessTarget, cfg.loudnessPeakCeiling);
        writeLog("loadWavAndNormalize: normalization applied (target="
            + std::to_string((int)cfg.loudnessTarget) + " LUFS)");
    }

    g_wavCache.samples = std::move(samples);
    g_wavCache.fmt     = wavFmt;
    g_wavCache.valid   = true;
    writeLog("loadWavAndNormalize: loaded sound.wav");

cleanup:
    CloseHandle(hFile);
}

// ==================== 通知音再生 ====================

// WASAPI バッファに不可聴正弦波を書き込む
//
// トーン周波数がナイキスト周波数（サンプルレートの半分）以上の場合はゼロ埋めにフォールバックする。
// phase はバッファ分割供給間で位相を維持するための参照引数。
static void fillToneBuffer(BYTE* buf, UINT32 frames,
                           const WAVEFORMATEX& wavFmt, double& phase) {
    // BLE 省電力モード抑止用の不可聴高周波トーン固定パラメータ
    constexpr float FREQ      = 19000.0f; // 周波数 Hz（成人不可聴域）
    constexpr float AMPLITUDE = 0.001f;   // 振幅（約 -60dB）

    // ナイキスト周波数チェック（例：44.1kHz のナイキスト = 22.05kHz）
    if (static_cast<double>(FREQ) >= static_cast<double>(wavFmt.nSamplesPerSec) / 2.0) {
        // フォールバック：完全無音（ナイキスト以上の周波数は表現不可）
        memset(buf, 0, frames * wavFmt.nBlockAlign);
        return;
    }

    int16_t* samples   = reinterpret_cast<int16_t*>(buf);
    double   phaseStep = 2.0 * PI * FREQ / wavFmt.nSamplesPerSec;
    float    ampFloat  = AMPLITUDE * 32767.0f;

    for (UINT32 i = 0; i < frames; i++) {
        int16_t sampleValue = static_cast<int16_t>(ampFloat * std::sin(phase));
        for (int ch = 0; ch < wavFmt.nChannels; ch++) {
            samples[i * wavFmt.nChannels + ch] = sampleValue;
        }
        phase += phaseStep;
    }

    // 位相を [0, 2π) に正規化（精度維持）
    phase = std::fmod(phase, 2.0 * PI);
}

// g_wavCache のノーマライズ済み PCM データを WASAPI 共有モードで再生する
//
// 再生フロー（ガードトーン長 tone_ms が 0 より大きい場合）：
//   ガードトーン（リードイン） → 通知音（チャイム）→ ガードトーン（リードアウト）
// g_wavCache.valid == false（sound.wav なし）の場合は何もしない。
// WASAPI 共有モードで再生するため、OS のオーディオエンジンがリサンプリングを自動処理する。
// g_shutdownRequested が true になると再生を中断する。
static bool playWavToWasapi(const Config& cfg) {
    if (!g_wavCache.valid) return false;

    const WAVEFORMATEX& wavFmt     = g_wavCache.fmt;
    const int16_t*      pcmData    = g_wavCache.samples.data();
    UINT32              totalFrames = static_cast<UINT32>(g_wavCache.samples.size())
                                      / wavFmt.nChannels;

    bool   ok     = false;
    HANDLE hEvent = nullptr;

    // WASAPI デバイス初期化・再生
    {
        winrt::com_ptr<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                __uuidof(IMMDeviceEnumerator), enumerator.put_void()))) {
            writeLog("playWavToWasapi: CoCreateInstance IMMDeviceEnumerator failed");
            goto cleanup;
        }

        winrt::com_ptr<IMMDevice> device;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, device.put()))) {
            writeLog("playWavToWasapi: GetDefaultAudioEndpoint failed");
            goto cleanup;
        }

        winrt::com_ptr<IAudioClient> client;
        if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.put_void()))) {
            writeLog("playWavToWasapi: Activate IAudioClient failed");
            goto cleanup;
        }

        hEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!hEvent) goto cleanup;

        constexpr REFERENCE_TIME bufDuration = 500'000; // 50ms = 500,000 * 100ns
        // AUTOCONVERTPCM + SRC_DEFAULT_QUALITY で BLE 等フォーマットが異なるデバイスにも対応する。
        constexpr DWORD initFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK
                                  | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
                                  | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, initFlags,
                bufDuration, 0, &wavFmt, nullptr))) {
            writeLog("playWavToWasapi: IAudioClient::Initialize failed");
            goto cleanup;
        }

        client->SetEventHandle(hEvent);

        winrt::com_ptr<IAudioRenderClient> render;
        if (FAILED(client->GetService(__uuidof(IAudioRenderClient), render.put_void()))) {
            writeLog("playWavToWasapi: GetService IAudioRenderClient failed");
            goto cleanup;
        }

        UINT32 bufFrames = 0;
        if (FAILED(client->GetBufferSize(&bufFrames))) {
            writeLog("playWavToWasapi: GetBufferSize failed");
            goto cleanup;
        }

        // ガードトーン供給ループ（冒頭・末尾共用）
        auto runToneLoop = [&](UINT32 toneFrames) {
            UINT32 written = 0;
            double phase   = 0.0;
            while (written < toneFrames && !g_shutdownRequested) {
                WaitForSingleObject(hEvent, 200);
                UINT32 padding = 0;
                if (FAILED(client->GetCurrentPadding(&padding))) {
                    writeLog("playWavToWasapi: GetCurrentPadding failed in guard tone, aborting tone");
                    break;
                }
                UINT32 avail  = bufFrames - padding;
                UINT32 frames = min(avail, toneFrames - written);
                if (frames == 0) continue;
                BYTE* buf = nullptr;
                if (FAILED(render->GetBuffer(frames, &buf))) {
                    writeLog("playWavToWasapi: GetBuffer failed in guard tone, aborting tone");
                    break;
                }
                fillToneBuffer(buf, frames, wavFmt, phase);
                render->ReleaseBuffer(frames, 0);
                written += frames;
            }
        };

        // 冒頭ガードトーン（BLE ヘッドホン対処：省電力移行防止）
        if (cfg.guardToneMs > 0) {
            UINT32 toneFrames = wavFmt.nSamplesPerSec * cfg.guardToneMs / 1000;
            client->Start();
            runToneLoop(toneFrames);
            client->Stop();
            client->Reset();
        }

        // WAV PCM 供給ループ（メモリバッファから読み込み）
        // GetCurrentPadding / GetBuffer の失敗（BLE ヘッドホン切断等のデバイス無効化。
        // AUDCLNT_E_DEVICE_INVALIDATED は恒久エラーで自然回復しない）は中断して抜ける。
        // 放置すると本ループが無限ループし、ダッキング解除が永久に行われない。
        UINT32 sentFrames = 0;
        bool   eof        = false;
        client->Start();
        while (!eof && !g_shutdownRequested) {
            WaitForSingleObject(hEvent, 200);
            UINT32 padding = 0;
            if (FAILED(client->GetCurrentPadding(&padding))) {
                writeLog("playWavToWasapi: GetCurrentPadding failed, aborting playback");
                break;
            }
            UINT32 avail = bufFrames - padding;
            if (avail == 0) continue;

            UINT32 frames = min(avail, totalFrames - sentFrames);
            if (frames == 0) {
                // 全フレーム送信済み。残りバッファが再生されるまで待機（最大約 1 秒）
                // シャットダウン要求時は排出を待たず抜け、終了時の 5 秒待ちを圧迫しない
                for (int i = 0; i < 100 && !g_shutdownRequested; i++) {
                    UINT32 rem = 0;
                    client->GetCurrentPadding(&rem);
                    if (rem == 0) break;
                    Sleep(10);
                }
                eof = true;
                break;
            }

            BYTE*   buf   = nullptr;
            HRESULT hrBuf = render->GetBuffer(frames, &buf);
            if (FAILED(hrBuf)) {
                writeLog("playWavToWasapi: GetBuffer failed, aborting playback");
                break;
            }
            memcpy(buf, pcmData + sentFrames * wavFmt.nChannels,
                   frames * wavFmt.nBlockAlign);
            render->ReleaseBuffer(frames, 0);
            sentFrames += frames;
        }

        // 末尾ガードトーン（BLE ヘッドホン対処：省電力移行防止、ダッキング解除前の緩衝）
        if (cfg.guardToneMs > 0 && eof) {
            UINT32 trailFrames = wavFmt.nSamplesPerSec * cfg.guardToneMs / 1000;
            runToneLoop(trailFrames);
        }

        client->Stop();
        ok = eof;
    }

cleanup:
    if (hEvent) CloseHandle(hEvent);
    return ok;
}

// 通知音を再生し、ダッキングの開始・解除を行うスレッド関数
//
// MTA で COM 初期化し、ダッキング開始 → playWavToWasapi 同期呼び出し → ダッキング解除の順で実行する。
// ISimpleAudioVolume の取得・復元・解放をすべて本スレッド内に閉じ込めることで、
// COM スレッド境界をまたいだプロキシ操作を回避する。
static DWORD WINAPI soundThread(LPVOID param) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    auto* ctx  = static_cast<SoundContext*>(param);
    bool comOk = (hr == S_OK || hr == S_FALSE);

    if (comOk) {
        g_ducking.store(true);
        if (!g_shutdownRequested) {
            auto muted = duckAudioSessions(ctx->cfg.duckTargets);
            playWavToWasapi(ctx->cfg);
            if (!muted.empty()) {
                unduckAudioSessions(muted);
                writeLog("unduckAudioSessions: restored");
            }
        }
        g_ducking.store(false);
    }
    else {
        writeLog("soundThread: CoInitializeEx failed");
    }

    delete ctx;
    if (comOk) CoUninitialize();
    return 0;
}

// 通知音再生スレッドの非同期起動
//
// soundThread を起動して即時に戻る。（再生・ダッキングの開始と解除は soundThread 内で完結し、
// 呼び出し元は再生完了を待たない。Toast 表示は呼び出し元が別途行う）
// g_wavCache.valid == false（sound.wav なし）の場合は起動せずに戻る。
// 前回の再生スレッドが残っていれば最大 10 秒 join を待つ。（重ねて起動すると旧スレッドの
// unduck が新スレッドの duck を打ち消すため）待ちきれない場合、シャットダウン要求時、
// 待機失敗時は今回の再生を見送る。見送りはログのみで呼び出し元へは通知しない。
// 起動したスレッドのハンドルは g_soundThread に保持し、次回呼び出しかシャットダウン時に join する。
// g_soundThread を排他なしで触るため、呼び出しは pollThreadFunc からに限る。（g_soundThread の宣言コメント参照）
static void launchSound(const Config& cfg) {
    if (!g_wavCache.valid) {
        writeLog("launchSound: sound.wav not loaded, skipping sound");
        return;
    }

    // 前回スレッドの完了を待ってから新スレッドを起動する
    // 旧スレッドが再生中に新スレッドを起動すると、旧スレッドの unduck と新スレッドの duck が競合し、
    // 新スレッド再生中に他プロセスが意図せずミュート解除される問題が起きる。
    // タイムアウト時はハンドルを保持したまま今回の再生を諦める（強制終了するとスレッド固有 COM/WASAPI
    // リソースが宙に浮くため）。次回 launchSound 呼び出し時に再度 join を試みる。
    // 待機ループは 1 秒単位で g_shutdownRequested を監視し、シャットダウン要求があれば即時放棄する。
    // WAIT_OBJECT_0 以外（WAIT_FAILED 等）は異常終了として再生を見送る。
    if (g_soundThread) {
        DWORD waitResult = WAIT_TIMEOUT;
        for (int waited = 0; waited < 10; ++waited) {
            if (g_shutdownRequested.load()) {
                writeLog("launchSound: shutdown requested while waiting previous thread, skipping this play");
                return;
            }
            waitResult = WaitForSingleObject(g_soundThread, 1000);
            if (waitResult != WAIT_TIMEOUT) break;
        }
        if (waitResult == WAIT_TIMEOUT) {
            writeLog("launchSound: previous sound thread did not finish within 10s, skipping this play");
            return;
        }
        if (waitResult != WAIT_OBJECT_0) {
            // WAIT_FAILED はハンドル無効の可能性があるため、クリアして次回の再試行を可能にする。
            // WAIT_TIMEOUT は上記で処理済みなので、ここに来るのは WAIT_FAILED のみ。（実質）
            DWORD failErr = (waitResult == WAIT_FAILED) ? GetLastError() : 0;
            writeLog("launchSound: WaitForSingleObject returned " + std::to_string(waitResult)
                + " (error " + std::to_string(failErr) + "), skipping this play");
            CloseHandle(g_soundThread);
            g_soundThread = nullptr;
            return;
        }
        CloseHandle(g_soundThread);
        g_soundThread = nullptr;
    }

    // スレッドで再生（ダッキング開始 → 通知音 → ダッキング解除を soundThread 内で完結）
    auto* ctx = new SoundContext{ .cfg = cfg };

    HANDLE hThread = CreateThread(nullptr, 0, soundThread, ctx, 0, nullptr);
    if (!hThread) {
        delete ctx;
        return;
    }
    g_soundThread = hThread;  // ハンドルを保持（シャットダウン時 join に使用）
}

// ==================== ショートカット ====================

// AUMID 付きスタートメニューショートカットを作成する（Toast 通知に必要）
// Windows 10/11 ではデスクトップアプリの Toast に AUMID 付き .lnk が必要。既存の場合はスキップ。
static void ensureShortcut() {
    wchar_t appData[MAX_PATH] = {};
    if (!GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH)) return;

    std::wstring linkPath = std::wstring(appData)
        + L"\\Microsoft\\Windows\\Start Menu\\Programs\\redntfy.lnk";

    if (GetFileAttributesW(linkPath.c_str()) != INVALID_FILE_ATTRIBUTES) return;

    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);

    winrt::com_ptr<IShellLinkW> psl;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(psl.put())))) return;

    psl->SetPath(exePath);

    if (auto pps = psl.as<IPropertyStore>()) {
        PROPVARIANT pv;
        if (SUCCEEDED(InitPropVariantFromString(APP_AUMID, &pv))) {
            pps->SetValue(PKEY_AppUserModel_ID, pv);
            PropVariantClear(&pv);
        }
        pps->Commit();
    }

    if (auto ppf = psl.as<IPersistFile>()) {
        ppf->Save(linkPath.c_str(), TRUE);
    }
}

// ==================== Toast 通知 ====================

// アプリアイコンの Toast XML タグを生成する
//
// exe 同フォルダの app.ico が存在する場合のみタグを返す。存在しない場合は空文字列。
// 初回呼び出し時に結果をキャッシュする。（app.ico は起動後に変化しない）
static std::wstring buildIconTag() {
    static const std::wstring tag = []() -> std::wstring {
        auto iconPath = getExeDir() + L"\\app.ico";
        if (!PathFileExistsW(iconPath.c_str())) return {};
        return L"<image placement=\"appLogoOverride\" src=\"" + escapeXml(iconPath) + L"\"/>";
    }();
    return tag;
}

// テスト用の起動で、Toast の XML を 1 行 1 通で記録する
static void recordToast(const std::wstring& xml) {
    std::ofstream(g_testDir + L"\\" + TOAST_RECORD_FILENAME, std::ios::binary | std::ios::app)
        << wideToUtf8(xml) + "\n";
}

// Toast XML を WinRT に渡して通知を表示する
//
// https:// / http:// 以外のスキームは拒否して任意プロトコルハンドラの悪用を防ぐ。
// xml は </visual> まで構築済みの文字列を渡す。（</toast> は内部で付加する）
// buttonLabel はボタンの表示文言。既定はチケット通知向けで、新版通知など開く先が
// チケットでない Toast は呼び出し側が文言を差し替える。
// 例外は投げない。WinRT の失敗は Toast の 1 行目を添えてログに残し、呼び出し側の処理は続ける。
// （どの呼び出し側も Toast の失敗で処理を変えないため、例外処理をここに集約する）
// テスト用の起動では表示せず、recordToast で記録する。
static void dispatchToastXml(std::wstring xml, const std::wstring& permalink,
                             const std::wstring& line1,
                             const std::wstring& buttonLabel = L"チケットを開く")
{
    if (!permalink.empty() && isHttpUrl(permalink)) {
        xml += L"<actions>"
               L"<action activationType=\"protocol\" content=\"" + escapeXml(buttonLabel) + L"\""
               L" arguments=\"" + escapeXml(permalink) + L"\"/>"
               L"</actions>";
    }
    xml += L"</toast>";

    try {
        winrt::Windows::Data::Xml::Dom::XmlDocument doc;
        doc.LoadXml(xml);
        if (!g_testDir.empty()) {
            recordToast(xml);
            return;
        }

        auto notifier = winrt::Windows::UI::Notifications::ToastNotificationManager
            ::CreateToastNotifier(APP_AUMID);
        auto notification = winrt::Windows::UI::Notifications::ToastNotification(doc);

        notifier.Show(notification);
    }
    catch (winrt::hresult_error const& e) {
        writeLog("toast failed (" + wideToUtf8(line1) + "): " + winrt::to_string(e.message()));
    }
    catch (...) {
        writeLog("toast failed (" + wideToUtf8(line1) + "): unknown exception");
    }
}

// Toast 通知を表示する
//
// OS に通知を登録して即 return する。（コールバック待機なし。失敗はログのみで例外は投げない）
// アプリアイコン（exe 同フォルダの app.ico）を含む通知を表示する。
// permalink が非空かつ http(s) のときだけ「チケットを開く」ボタンが付く。空で渡すとボタンなし。
// silent=true（デフォルト）：OS 通知音を無効化する。（アプリ側で sound.wav を鳴らすため）
// silent=false：<audio> タグを省略し OS 標準通知音を鳴らす。
static void showToast(const std::wstring& line1, const std::wstring& line2,
                      const std::wstring& permalink, bool silent = true)
{
    std::wstring xml =
        L"<toast>"
        L"<visual><binding template=\"ToastGeneric\">"
        + buildIconTag() +
        L"<text>" + escapeXml(line1) + L"</text>"
        L"<text>" + escapeXml(line2) + L"</text>"
        L"</binding></visual>"
        + (silent ? L"<audio silent=\"true\"/>" : L"");

    dispatchToastXml(std::move(xml), permalink, line1);
}

// 3 行 Toast 通知を表示する（更新チェックの新版通知、無効モードの案内用）
//
// line1 を title スタイル（太字大）で表示する。
// silent=true（デフォルト false）で OS 通知音を無効化する。
// buttonLabel は permalink 付き Toast のボタン文言。（dispatchToastXml の既定と同じ）
static void showToast3(const std::wstring& line1, const std::wstring& line2,
                       const std::wstring& line3, const std::wstring& permalink,
                       bool silent = false, const std::wstring& buttonLabel = L"チケットを開く")
{
    std::wstring xml =
        L"<toast>"
        L"<visual><binding template=\"ToastGeneric\">"
        + buildIconTag() +
        L"<text hint-style=\"title\">" + escapeXml(line1) + L"</text>"
        L"<text>" + escapeXml(line2) + L"</text>"
        L"<text>" + escapeXml(line3) + L"</text>"
        L"</binding></visual>"
        + (silent ? L"<audio silent=\"true\"/>" : L"");

    dispatchToastXml(std::move(xml), permalink, line1, buttonLabel);
}

// エラー Toast 表示（クールダウン制御付き）
//
// 前回通知から ERROR_TOAST_COOLDOWN_MS 以内は抑制する。
// showToast の 1 行目にエラー種別、2 行目に本文を表示する。
// force=true でクールダウンを無視する。「今すぐ更新」など明示操作への応答は、
// 無音で失敗すると操作が届いたか判断できないため抑制しない。
// force で出した場合もクールダウンの起点は更新する。取得失敗の 60 秒後には自動リトライが
// 走るため、起点を据え置くと同じ内容の Toast が続けて 2 通出る。
static void showErrorToast(const std::wstring& title, const std::wstring& body,
                           bool force = false)
{
    ULONGLONG now  = GetTickCount64();
    ULONGLONG last = g_lastErrorToastTime.load();
    if (!force && last != 0 && now - last < ERROR_TOAST_COOLDOWN_MS) return;
    g_lastErrorToastTime.store(now);
    showToast(title, body, L"");
}

// ==================== ポーリングの待機 ====================

// バックグラウンドスレッド用の中断可能 Sleep
//
// メッセージは処理しない。（呼び出し元がメインスレッドではないため）
// g_shutdownRequested・g_forcePoll・g_manualPoll・g_reflectPoll のいずれかが true になった時点で即座にリターンする。
// 100ms 単位で各フラグをポーリングするため、最大 100ms の中断遅延が発生する。
static void waitInterruptible(DWORD ms) {
    ULONGLONG end = GetTickCount64() + ms;
    while (!g_shutdownRequested && !g_forcePoll.load() && !g_manualPoll.load()
           && !g_reflectPoll.load()) {
        ULONGLONG now = GetTickCount64();
        if (end <= now) break;
        ULONGLONG remain = end - now;
        DWORD chunk = static_cast<DWORD>((std::min)(remain, static_cast<ULONGLONG>(100)));
        Sleep(chunk);
    }
}

// ==================== トレイアイコン ====================

// NOTIFYICONDATAW の共通フィールドを初期化する
static NOTIFYICONDATAW makeTrayNid(HWND hWnd) {
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd   = hWnd;
    nid.uID    = 1;
    return nid;
}

// トレイアイコンの登録
// NOTIFYICON_VERSION_4 を宣言する。これによりコールバックの lParam は生のマウスメッセージ
// でなくイベント通知（LOWORD が NIN_SELECT / NIN_POPUPOPEN / WM_CONTEXTMENU 等）になる。
// ホバーの開始・終了は OS が NIN_POPUPOPEN / NIN_POPUPCLOSE で明示的に通知してくる。
// これによりアプリ側でのカーソル座標とアイコン矩形の突き合わせが不要になる。
// （DPI 非対応プロセスではアイコン矩形が実ピクセル座標、カーソルが仮想化座標となる。
// 表示スケール 100% 超で突き合わせが成立しないため、座標判定に依存しない方式を採る）
//
// v4 では OS が標準ツールチップを既定で抑止する。szTip の「読み込み中...」は無効モードにだけ入れる。
// （通常モードの szTip は空のままのため、旧方式フォールバック時にも tooltip は見えない）
// 標準ツールチップの表示指定（NIF_SHOWTIP）は無効モードの案内にだけ付ける。（NIN_POPUPOPEN は本来ツールチップの代替 UI を出すための通知で、
// NIF_SHOWTIP との併用時の挙動は文書化されていない。表示指定は一覧ポップアップを出さない
// 無効モードに限定し、両者の衝突を避ける。updateTrayTooltip を参照）
static void addTrayIcon(HWND hWnd) {
    // 無効モードなら最初から無効アイコンで登録する（後からの差し替えによるチラつき防止）
    // TaskbarCreated（エクスプローラ再起動）の再登録でも同じ経路を通り状態が一致する
    g_trayIconStyle   = isDisabled() ? TrayIconStyle::Disabled : TrayIconStyle::Normal;
    g_iconHovered     = false;  // ホバー状態は再登録で初期化する（通知の取りこぼし対策）
    g_hoverSuppressed = false;
    KillTimer(hWnd, IDT_HOVER_TRIGGER);  // 旧アイコン由来の表示予約は再登録で無効
    auto nid = makeTrayNid(hWnd);
    nid.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    // 件数ツールチップは全廃のため、通常時は初期 tooltip も出さない。（一覧はホバーで出る）
    // 無効モードのみ表示し、直後の案内 tooltip 更新に引き継ぐ
    if (isDisabled()) {
        wcscpy_s(nid.szTip, L"読み込み中...");
        nid.uFlags |= NIF_SHOWTIP;
    }
    UINT iconId = isDisabled() ? IDI_APP_ICON_DISABLE : IDI_APP_ICON;
    // LoadIconW が返す共有アイコンは DestroyIcon しない。（API の契約。破棄は createBadgedIcon の生成物だけ）
    nid.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(iconId));
    Shell_NotifyIconW(NIM_ADD, &nid);
    nid.uVersion = NOTIFYICON_VERSION_4;
    g_trayV4 = Shell_NotifyIconW(NIM_SETVERSION, &nid) != FALSE;
    if (!g_trayV4) {
        // 失敗すると旧方式（生マウスメッセージ）のままとなり、ホバー通知が届かない。
        // クリック判定はメッセージ処理側が g_trayV4 を見て旧方式（WM_LBUTTONUP /
        // WM_RBUTTONUP）へ切り替えるため、一覧表示とメニュー（終了操作を含む）は維持する。
        // Windows 7 以降で v4 が失敗する状況は想定外のため、記録に留めて続行する
        writeLog("tray: NIM_SETVERSION(NOTIFYICON_VERSION_4) failed");
    }
}

// バッジ付きトレイアイコンの生成
// ベースアイコンの右下に白リング付きの赤い円バッジを合成した HICON を返す。
// 32bpp DIBSection にピクセルを直接書き込むことで alpha=255 を確実に設定する。
// GDI Ellipse では alpha バイトが 0 のままになり DWM 合成で透明化されるため使わない。
// 呼び出し側が DestroyIcon で解放する責務を持つ。失敗時は nullptr を返す。
static HICON createBadgedIcon() {
    int cx = GetSystemMetrics(SM_CXSMICON);
    int cy = GetSystemMetrics(SM_CYSMICON);

    // 32bpp BGRA の DIBSection を作成（pixels ポインタで直接アクセスできる）
    HDC hdcScreen = GetDC(nullptr);
    HDC hdcMem    = CreateCompatibleDC(hdcScreen);
    BITMAPINFO bmi              = {};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = cx;
    bmi.bmiHeader.biHeight      = -cy;  // top-down（y=0 が左上）
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    UINT32* pixels = nullptr;
    HBITMAP hbm  = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, (void**)&pixels, nullptr, 0);
    if (!hbm || !pixels) {
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return nullptr;
    }
    HBITMAP hOld = (HBITMAP)SelectObject(hdcMem, hbm);

    // ベースアイコンを DIBSection に描画（DrawIconEx は 32bpp DIB に premultiplied alpha で書き込む）
    HICON hBase = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP_ICON),
                                    IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR);
    if (!hBase) {
        SelectObject(hdcMem, hOld);
        DeleteObject(hbm);
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return nullptr;
    }
    DrawIconEx(hdcMem, 0, 0, hBase, cx, cy, 0, nullptr, DI_NORMAL);
    DestroyIcon(hBase);

    // CreateIconIndirect は straight alpha を受けるため、半透明画素の色をアルファで割り戻す
    for (int i = 0; i < cx * cy; ++i) {
        const UINT32 px = pixels[i];
        const UINT32 a  = px >> 24;
        if (a == 0 || a == 255) continue;
        auto unmul = [a](UINT32 c) { return (std::min)(255u, (c * 255u + a / 2u) / a); };
        pixels[i] = (a << 24) | (unmul((px >> 16) & 0xFF) << 16) | (unmul((px >> 8) & 0xFF) << 8)
                  | unmul(px & 0xFF);
    }

    // バッジ円のパラメータ（赤丸をアイコン十字 4 等分の右下領域に収める。
    // 白リングが 1px、外周 AA がさらに 1px、中心から最大 r + 1.5px まで掛かる）
    // 原点の +1 オフセットは白リング導入時に廃止した。リング拡張分（+1.5px）を
    // アイコン下端に収めるため。
    int badgeSize = (std::max)(cx / 2 - 2, 3);
    int ox   = cx / 2;
    int oy   = cy / 2;
    float midX = ox + badgeSize / 2.0f;
    float midY = oy + badgeSize / 2.0f;
    float r    = badgeSize / 2.0f;

    // 赤丸の外側に 1px の白リングを足す。アイコンが Redmine ロゴ（レンガ色）のため、
    // 純赤バッジは同系色で埋没する。赤丸は従来と同寸・同色のまま残す。
    // 赤と白の境界は AA せず硬いエッジとする。AA を挟むと 16px では 1px 幅のリングが
    // 内外の AA に食われ、不透明な白画素が 1 つも残らないため。（外周の透明境界のみ AA）
    float rOuter = r + 1.0f;  // 白リング外周の半径

    // 距離ベースのアルファブレンドで円エッジを滑らかに描画（アンチエイリアス）
    int scanPad = static_cast<int>(rOuter) + 1;
    for (int y = oy - scanPad; y < oy + scanPad + badgeSize; ++y) {
        if (y < 0 || y >= cy) continue;
        for (int x = ox - scanPad; x < ox + scanPad + badgeSize; ++x) {
            if (x < 0 || x >= cx) continue;
            float d     = sqrtf((x - midX) * (x - midX) + (y - midY) * (y - midY));
            float alpha = (d <= rOuter - 0.5f) ? 1.0f : (d <= rOuter + 0.5f) ? (rOuter + 0.5f - d) : 0.0f;
            if (alpha <= 0.0f) continue;
            // 赤丸（d <= r - 0.5）の外側は白リング（G/B 成分を立てて白にする）
            float w = (d <= r - 0.5f) ? 0.0f : 255.0f;
            // 外周 AA 帯は代入でなく src-over 合成にする。代入だと半透明の白画素が
            // ロゴ画素を置き換えて透過の欠けになり、バッジ周囲のロゴが削れて見えるため。
            // ベース・バッジとも straight alpha。（ベースは描画直後に戻してある）
            // alpha = 1 の画素は da = 0 で結果が代入と同値になるため、不透明側の分岐は設けない。
            UINT32 dst = pixels[y * cx + x];
            float da = ((dst >> 24) & 0xFF) / 255.0f * (1.0f - alpha);  // 合成後に残るベースの寄与
            float oa = alpha + da;  // 合成後のアルファ（alpha > 0 なので 0 除算はない）
            UINT32 a  = static_cast<UINT32>(oa * 255.0f + 0.5f);
            UINT32 rr = static_cast<UINT32>((255.0f * alpha + ((dst >> 16) & 0xFF) * da) / oa + 0.5f);
            UINT32 gg = static_cast<UINT32>((w * alpha + ((dst >> 8) & 0xFF) * da) / oa + 0.5f);
            UINT32 bb = static_cast<UINT32>((w * alpha + (dst & 0xFF) * da) / oa + 0.5f);
            pixels[y * cx + x] = (a << 24) | (rr << 16) | (gg << 8) | bb;
        }
    }

    SelectObject(hdcMem, hOld);

    // モノクロマスク（黒 = 不透明）を作成
    HBITMAP hbmMask  = CreateBitmap(cx, cy, 1, 1, nullptr);
    HDC hdcMono      = CreateCompatibleDC(hdcScreen);
    HBITMAP hOldMono = (HBITMAP)SelectObject(hdcMono, hbmMask);
    PatBlt(hdcMono, 0, 0, cx, cy, BLACKNESS);
    SelectObject(hdcMono, hOldMono);
    DeleteDC(hdcMono);

    ICONINFO ii   = { TRUE, 0, 0, hbmMask, hbm };
    HICON hResult = CreateIconIndirect(&ii);

    DeleteObject(hbmMask);
    DeleteDC(hdcMem);
    DeleteObject(hbm);
    ReleaseDC(nullptr, hdcScreen);
    return hResult;
}

// トレイアイコンの状態切り替え（無効モード最優先、次いでバッジ = 未読チケットあり）
// 望ましい状態が前回と同じなら NIM_MODIFY をスキップする。
// 無効モード中はポーリングが止まっており未読は増えないため、バッジとの複合状態は無い。
static void updateTrayIcon(HWND hWnd, bool hasUnread) {
    TrayIconStyle style = isDisabled() ? TrayIconStyle::Disabled
                        : hasUnread    ? TrayIconStyle::NormalBadged
                                       : TrayIconStyle::Normal;
    if (style == g_trayIconStyle) return;

    auto nid   = makeTrayNid(hWnd);
    // NIF_SHOWTIP（NOTIFYICON_VERSION_4 の標準ツールチップ表示指定）は無効モードにだけ付ける。
    // シェルが表示指定を呼び出しごとの状態と解釈しても、案内のツールチップを消さないため。
    // 付与条件は updateTrayTooltip の無効モード分岐と一致させること
    nid.uFlags = NIF_ICON | (isDisabled() ? NIF_SHOWTIP : 0u);
    // createBadgedIcon の生成物だけを DestroyIcon する。（LoadIconW の共有アイコンは破棄しない契約）
    HICON badged = nullptr;
    switch (style) {
    case TrayIconStyle::Disabled:
        nid.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP_ICON_DISABLE));
        break;
    case TrayIconStyle::NormalBadged:
        badged = createBadgedIcon();
        nid.hIcon = badged ? badged
                           : LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP_ICON));
        break;
    default:
        nid.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP_ICON));
        break;
    }
    // 成功時のみ前回状態を更新する。失敗時に先へ進めると、次回同じ状態の要求が差分なしと
    // 判定されてスキップされ、実アイコンが古いまま残り続けるため
    if (Shell_NotifyIconW(NIM_MODIFY, &nid)) g_trayIconStyle = style;
    if (badged) DestroyIcon(badged);
}

// トレイアイコンのツールチップをクリアする（ポップアップ表示前に呼ぶ）
static void clearTrayTooltip(HWND hWnd) {
    auto nid = makeTrayNid(hWnd);
    nid.uFlags  = NIF_TIP;
    nid.szTip[0] = L'\0';
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

// ==================== 一覧の行モデルとラベル ====================

// 一覧に出す 1 行の素材（表示文字列の組み立て前）
// 生成側は指定初期化子で書く。同じ型のメンバが連続するため、位置指定だと
// 順序の取り違えが型エラーにならず表示バグとして黙って現れる
struct ListRow {
    int         id = 0;
    std::string subject;
    std::string projectName;          // 空 = 未取得（旧形式の pins.json 由来など）または登録先プロジェクト
    std::string updater;              // 最終更新者の姓（{lastname}。取得できない場合はフルネーム）
    std::string updaterFirst;         // 最終更新者の名（{firstname}。未取得は空）
    std::string author;               // 起票者の姓（{author}。取得できない場合はフルネーム）
    std::string commenter;            // 最後のコメント投稿者の姓（{commenter}。コメントなしは空）
    std::string dueDate;              // "YYYY-MM-DD"（期日なしは空）
    std::string updatedOn;
    std::string createdOn;            // created_on（作成日順の並べ替え用。未取得は空で末尾側へ。✨・🆙 は newMark で判定済み）
    int         priorityRank = 0;     // 優先度の順位（大きいほど高優先。順位表に無ければ priority id）
    PriorityHighlight priorityHighlight = PriorityHighlight::None;  // 行背景の強調段階（実際の優先度で決め、期日の繰り上げは反映しない）
    bool        assignedToGroup = false;
    bool        isBugTracker    = false;
    bool        pinned          = false;
    bool        hidden          = false;  // 非表示チケット（グレー＋取消線描画。件数・未読に数えない）
    bool        closed          = false;
    bool        unread          = false;
    NewMark     newMark         = NewMark::None;  // {new} のマーカー（✨ / 🆙。非表示行は常に None）
};

// 一覧に出す行を選定し、並べ替えて list_limit 件へ絞る
//
//   1. g_issues から表示フィルタ（担当者フィルタ AND バージョンフィルタ）を通った行をすべて採る
//      （フィルタで外れてもピン留め済みなら残す。ピンはすべてのフィルタより優先する）
//   2. 1 に含まれないピンを追加する（保存クエリの集合外ピンはキャッシュ内容で表示）
//   3. 全体を g_listSort の方式で並べ替える（ピンも同じ規則で本来の位置に置く）
//      更新日順：updated_on 降順（既定）／期日順：期日昇順、期日なし末尾、同日は更新日時降順／
//      作成日順：created_on 降順、同順位は期日順の規則／優先度順：順位降順、同順位は期日順の規則／
//      優先度順（期日考慮）：期日が当日以前（JST）の未クローズ行の順位を「最上位の 1 つ下」まで繰り上げたうえで優先度順。
//      優先度の順位は g_priorityPositions（未取得・未知 id は priority id で縮退）。
//      「最上位の 1 つ下」は有効な優先度（順位昇順の g_priorities）の末尾から 2 番目の順位で、標準構成の「急いで」に当たる。
//      名前で探さないのは表記の違うサーバでも効かせるためだ。有効な優先度が 1 つならその順位、
//      未取得なら繰り上げずに優先度順と同じに縮退する。繰り上げは下げる方向には働かない。（最上位の行はそのまま）
//   4. 先頭 list_limit 件へ絞る（ピン留めと非表示チケットは上限適用外で常に残す）
//   5. 全体を LIST_ROW_MAX 件へ打ち切る（ピン・非表示も含めた行数上限。超過分は
//      非表示行 → ピン行 → 通常行の順に、各種別の末尾から落とす）
// 非表示チケット（g_hiddenIds）は「非表示チケットを除外」トグル ON なら行に出さず、
// OFF なら hidden フラグ付きで通す。（グレー＋取消線の参考表示。フィルタは通常行と同じく適用するが、
// list_limit の予算には数えない。枠を消費させると更新の多い非表示チケットが上位に浮上して
// 未読の通常行を窓外へ押し出し、バッジ・未読件数から消してしまうため）
// visible には表示フィルタを通った未処理件数（絞り込み前）を返す。フィルタを通ったピンは
// 通常行と同じく数える。数えないのはフィルタで外れたピンと取得集合外のピンだけだ。
// （ピン留めは明示の意思表示であって未処理件数ではないため、件数に足し戻さない）
// 非表示チケットもトグルにかかわらず数えない。（「見なくて良い」の意思表示のため）
// バッジ（未読あり）も本関数の結果から判定する。表示と同じ選定を通すことでバッジの有無と
// 画面上の未読行の有無を一致させる。（一覧に出ない未読は数に出さず、バッジも点けない）
// 非表示チケットの unread は常に false、newMark は常に None にする。（太字にも未読件数にも ✨・🆙 にも出さない）
// 行背景の強調段階（priorityHighlight）は実際の優先度だけで決め、優先度順（期日考慮）の繰り上げは反映しない。
static std::vector<ListRow> buildListRows(int& visible) {
    std::vector<Issue>      issues;
    std::vector<PinEntry>   pins;
    std::unordered_set<int> unread;
    std::unordered_set<int> hiddenIds;
    std::unordered_map<int, int> priorityPositions;
    std::vector<PriorityEntry> priorities;
    std::string personalProject;
    int urgentRank = 0;  // 優先度順（期日考慮）の繰り上げ先の順位（0 = 未取得で繰り上げない）
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        issues    = g_issues;
        pins      = g_pins;
        unread    = g_unreadIds;
        hiddenIds = g_hiddenIds;
        priorityPositions = g_priorityPositions;
        priorities        = g_priorities;
        personalProject   = g_personalProjectName;
        // g_priorities は順位昇順のため、末尾の 1 つ手前が「最上位の 1 つ下」
        if (!g_priorities.empty())
            urgentRank = g_priorities[g_priorities.size() >= 2 ? g_priorities.size() - 2 : 0].position;
    }
    // 登録先プロジェクトの行はプロジェクト名を空にする（{project} が括弧ごと消える。g_personalProjectName を参照）
    auto projectLabel = [&personalProject](const std::string& name) {
        return (!personalProject.empty() && name == personalProject) ? std::string() : name;
    };
    // 優先度の順位。順位表に無い id（未取得・未知）は id そのものを順位にして縮退する
    auto rankOf = [&priorityPositions](int priorityId) {
        auto it = priorityPositions.find(priorityId);
        return it != priorityPositions.end() ? it->second : priorityId;
    };

    // {new} のマーカー。✨ は起票から、🆙 は他人の最後の主要変更から new_mark_hours 時間以内の行に付ける。
    // （通知の有無・既読によらない）
    const long long nowEpoch = static_cast<long long>(_time64(nullptr));
    const int myUserId = g_myUserId.load();

    auto isPinned = [&pins](int id) {
        for (const auto& p : pins) {
            if (p.id == id) return true;
        }
        return false;
    };

    // 一覧行の共通部分（IssueView から写す属性）。ピン・非表示・未読・マーカーは呼び出し側が決める
    auto baseRow = [&](const IssueView& v) {
        return ListRow{.id = v.id, .subject = v.subject, .projectName = projectLabel(v.projectName),
                       .updater = v.updaterDisplay, .updaterFirst = v.updaterFirst,
                       .author = v.authorDisplay, .commenter = v.commenterDisplay,
                       .dueDate = v.dueDate,
                       .updatedOn = v.updatedOn, .createdOn = v.createdOn,
                       .priorityRank = rankOf(v.priorityId),
                       .priorityHighlight = priorityHighlightOf(v.priorityId, priorities),
                       .assignedToGroup = v.assignedToGroup,
                       .isBugTracker = v.isBugTracker,
                       .closed = v.closed};
    };

    std::vector<ListRow>    rows;
    std::unordered_set<int> shown;
    visible = 0;
    for (const auto& is : issues) {
        // 非表示チケットはトグル ON なら行ごと出さず、OFF ならグレー＋取消線の参考表示で通す。
        // どちらでも未処理件数（visible）には数えない。（ピンと違いフィルタは免除しない）
        bool hidden = hiddenIds.count(is.id) != 0;
        if (hidden && g_excludeHidden.load()) continue;
        // 表示フィルタで外れた行は出さない。ただしピン留め済みは明示の意思表示として常に残す
        // （クローズ済・集合外でも表示する既存のピン仕様と揃える）
        bool pinned = isPinned(is.id);
        bool excluded = !passesAssigneeFilter(is) || !passesVersionFilter(is);
        if (excluded) {
            if (!pinned) continue;
        }
        else if (!hidden) {
            ++visible;
        }
        ListRow row = baseRow(is);
        row.pinned  = pinned;
        row.hidden  = hidden;
        row.unread  = !hidden && unread.count(is.id) != 0;
        row.newMark = hidden ? NewMark::None
                             : newMarkOf(is.createdOn, is.changeOn, is.changerId, myUserId,
                                         nowEpoch, g_currentConfig.newMarkHours);
        rows.push_back(std::move(row));
        shown.insert(is.id);
    }
    for (const auto& p : pins) {
        if (shown.count(p.id)) continue;
        // 集合外ピンは個別取得が journals を含まず主要変更が分からないため、✨ だけを判定する
        ListRow row = baseRow(p);
        row.pinned  = true;
        row.unread  = unread.count(p.id) != 0;
        row.newMark = isWithinHours(p.createdOn, nowEpoch, g_currentConfig.newMarkHours)
                      ? NewMark::Created : NewMark::None;
        rows.push_back(std::move(row));
    }

    // 期日順の比較規則。期日は ISO 形式のため文字列辞書順で昇順に比較でき、期日なしは末尾、
    // 同日は更新日時降順で安定させる。作成日順・優先度順の同順位もこの規則で揃える
    auto dueLess = [](const ListRow& a, const ListRow& b) {
        bool aNone = a.dueDate.empty(), bNone = b.dueDate.empty();
        if (aNone != bNone) return bNone;
        if (a.dueDate != b.dueDate) return a.dueDate < b.dueDate;
        return a.updatedOn > b.updatedOn;
    };
    switch (static_cast<ListSort>(g_listSort.load())) {
    case ListSort::Due:
        std::sort(rows.begin(), rows.end(), dueLess);
        break;
    case ListSort::Created:
        std::sort(rows.begin(), rows.end(), [&dueLess](const ListRow& a, const ListRow& b) {
            if (a.createdOn != b.createdOn) return a.createdOn > b.createdOn;
            return dueLess(a, b);
        });
        break;
    case ListSort::Priority:
        std::sort(rows.begin(), rows.end(), [&dueLess](const ListRow& a, const ListRow& b) {
            if (a.priorityRank != b.priorityRank) return a.priorityRank > b.priorityRank;
            return dueLess(a, b);
        });
        break;
    case ListSort::PriorityDue: {
        // 期日が当日以前の行は順位を urgentRank まで繰り上げる。（表示や Redmine 上の優先度は変えない）
        // 当日以前の判定は一覧の期限切れ表示（makeDueDateView の overdue）と同じ基準にする。
        // クローズ済み（ピンで一覧に残る行）は対応不要のため繰り上げない。（期日超過のまま閉じた行が上位に居座らないため）
        const int todayYmd = todayJstYmd();
        auto effRank = [&](const ListRow& r) {
            if (urgentRank > 0 && !r.closed && makeDueDateView(r.dueDate, todayYmd).overdue)
                return (std::max)(r.priorityRank, urgentRank);  // windows.h の max マクロを避ける
            return r.priorityRank;
        };
        std::sort(rows.begin(), rows.end(), [&](const ListRow& a, const ListRow& b) {
            const int ra = effRank(a), rb = effRank(b);
            if (ra != rb) return ra > rb;
            return dueLess(a, b);
        });
        break;
    }
    default:  // Updated と範囲外
        std::sort(rows.begin(), rows.end(),
            [](const ListRow& a, const ListRow& b) { return a.updatedOn > b.updatedOn; });
        break;
    }

    // 並べ替えの後に list_limit 件へ絞る。（ピン留めは上限適用外で常に残す）
    // 絞り込みを並べ替えの前に行うと、更新日順以外のとき「更新は古いが期日が近い」チケットが
    // 更新日時降順の窓から落ちて一覧に出ない。
    size_t limit = static_cast<size_t>(g_currentConfig.listLimit);
    if (rows.size() > limit) {
        std::vector<ListRow> kept;
        kept.reserve(rows.size());
        // 上限の予算は通常行（非ピン・非 hidden）だけで数える。kept.size() で判定すると
        // ピン行・非表示行が枠を消費し、通常行が list_limit より少なくなる。
        // （「最大 list_limit ＋ピン件数＋非表示件数」の約束が破れる）
        size_t normal = 0;
        for (auto& r : rows) {
            if (r.pinned || r.hidden) {
                kept.push_back(std::move(r));
            }
            else if (normal < limit) {
                kept.push_back(std::move(r));
                ++normal;
            }
        }
        rows = std::move(kept);
    }
    // 一覧の行数上限（LIST_ROW_MAX）もここで適用する。（ピン・非表示込み）
    // showListPopup 側で打ち切ると、打ち切られた行の未読がバッジに残りクリックで消せなくなる。
    // 超過分は非表示行 → ピン行 → 通常行の順に落とし、各種別とも並べ替え順の末尾から落とす。
    // （list_limit の予算外にした非表示・ピンが、予算内の未読通常行を押し出さないため。
    // 通常行が落ちるのは非表示とピンをすべて落としてもまだ超過するときだけ）
    // 末尾から落とすため、更新日順なら更新の古い行、期日順なら期日の遠い行と期日なしの行、
    // 作成日順・優先度順（期日考慮を含む）なら作成の古い行・優先度の低い行から落ちる。残す行の並び順は変えない。
    if (rows.size() > LIST_ROW_MAX) {
        size_t excess = rows.size() - LIST_ROW_MAX;
        auto dropFromTail = [&rows, &excess](auto pred) {
            for (size_t i = rows.size(); i > 0 && excess > 0; --i) {
                if (pred(rows[i - 1])) {
                    rows.erase(rows.begin() + static_cast<ptrdiff_t>(i - 1));
                    --excess;
                }
            }
        };
        dropFromTail([](const ListRow& r) { return r.hidden; });
        dropFromTail([](const ListRow& r) { return r.pinned; });
        dropFromTail([](const ListRow&) { return true; });
    }
    return rows;
}

// トレイアイコンの状態表示（ツールチップ・バッジ）を更新する
// 件数ツールチップは全廃済みで、通常時は空 tooltip の維持と赤バッジ（未読あり）の更新のみを行う。
// （件数は一覧ポップアップのフッタが、未読の有無はバッジが担う。ツールチップを出すと
// 同じホバー操作で一覧と重なって衝突する）
// 未読件数は一覧に出る行から数えるため、バッジの有無と画面上の未読行の有無が一致する。
// 無効モード中は原因別の設定確認案内をツールチップに表示する。（一覧が開けないため例外）
// ポップアップ表示中は更新しない
static void updateTrayTooltip(HWND hWnd) {
    if (g_popupShowing.load()) return;
    if (g_tooltipUpdating) return;
    g_tooltipUpdating = true;

    // 無効モード：件数の代わりに設定確認の案内を出す（一覧は開けないため件数計算も不要）
    // NIF_SHOWTIP は、v4 で OS が抑止する標準ツールチップの表示指定。無効モードはホバーの
    // 一覧ポップアップを出さないため、NIN_POPUPOPEN との衝突なくツールチップを表示できる
    if (isDisabled()) {
        std::wstring dtip;
        switch (disabledReason()) {
        case DisabledReason::InvalidUrl:      dtip = L"設定ファイルの url を確認してください"; break;
        // api_key を環境変数から採ったときは、無効なキーの在りかである環境変数を案内する
        case DisabledReason::InvalidApiKey:
            dtip = g_currentConfig.apiKeyFromEnv ? L"環境変数 REDMINE_API_KEY を確認してください"
                                                 : L"設定ファイルの api_key を確認してください";
            break;
        default:                              dtip = L"設定ファイルの query_ids を確認してください"; break;
        }
        auto dnid = makeTrayNid(hWnd);
        dnid.uFlags = NIF_TIP | NIF_SHOWTIP;
        wcscpy_s(dnid.szTip, dtip.c_str());
        Shell_NotifyIconW(NIM_MODIFY, &dnid);
        updateTrayIcon(hWnd, false);
        g_tooltipUpdating = false;
        return;
    }

    int visible = 0;
    auto rows = buildListRows(visible);
    int unread = 0;
    for (const auto& r : rows) {
        if (r.unread) ++unread;
    }

    // szTip は makeTrayNid のゼロ初期化で空文字列のまま送る。（tooltip なしを維持する。
    // NIF_SHOWTIP は付けず、通常時は標準ツールチップを抑止したままにする）
    auto nid = makeTrayNid(hWnd);
    nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
    updateTrayIcon(hWnd, unread > 0);
    g_tooltipUpdating = false;
}

// トレイアイコンを除去する（一覧ポップアップ関連タイマーも道連れに破棄する）
static void removeTrayIcon(HWND hWnd) {
    KillTimer(hWnd, IDT_HOVER_TRIGGER);
    KillTimer(hWnd, IDT_LIST_WATCH);
    auto nid = makeTrayNid(hWnd);
    Shell_NotifyIconW(NIM_DELETE, &nid);
}


// 一覧・メニュー描画用フォントの初期化
// OS のメニューフォント設定を取得して、一覧ポップアップの行描画用フォントを作成する。
// （右クリックメニューのバージョン更新通知行のオーナードローも g_hMenuFont を共用する）
static void initMenuFonts() {
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    g_hMenuFont = CreateFontIndirectW(&ncm.lfMenuFont);
    // 未読行の太字はメニューフォントのウェイトだけ変えて作る（フェイス・サイズは揃える）
    LOGFONTW lfBold = ncm.lfMenuFont;
    lfBold.lfWeight = FW_BOLD;
    g_hMenuFontBold = CreateFontIndirectW(&lfBold);
    // ラベル内の一部だけ強調する用（期日と、期限切れ行で "!" を付けた要素）。未読行の太字より控えめな
    // ウェイトにして、行全体の太字（未読）と部分強調を見分けられるようにする。
    // 半太字は「<フェイス> Semibold」という別ファミリで、ウェイト値だけ FW_SEMIBOLD にしても
    // GDI は同一ファミリ内の近いウェイト＝太字へ丸める。（実測：Yu Gothic UI・Segoe UI とも 600 → 700）
    // そのためフェイス名で指定し、得られたウェイトとフェイスを検証して駄目なら太字へ落とす。
    LOGFONTW lfSemi = ncm.lfMenuFont;
    lfSemi.lfWeight = FW_SEMIBOLD;
    wcsncat_s(lfSemi.lfFaceName, L" Semibold", _TRUNCATE);
    g_hMenuFontSemiBold = CreateFontIndirectW(&lfSemi);
    if (g_hMenuFontSemiBold) {
        // フェイスが無い環境では GDI が別書体で代替してしまうため、フェイス名も突き合わせる
        HDC   hdc = GetDC(nullptr);
        HFONT old = static_cast<HFONT>(SelectObject(hdc, g_hMenuFontSemiBold));
        TEXTMETRICW tm = {};
        wchar_t     face[LF_FACESIZE] = {};
        GetTextMetricsW(hdc, &tm);
        GetTextFaceW(hdc, LF_FACESIZE, face);
        SelectObject(hdc, old);
        ReleaseDC(nullptr, hdc);
        if (tm.tmWeight >= FW_BOLD || _wcsicmp(face, lfSemi.lfFaceName) != 0) {
            DeleteObject(g_hMenuFontSemiBold);
            g_hMenuFontSemiBold = nullptr;
            writeLog("menu font: semibold face unavailable, using bold for emphasis");
        }
    }
    // フォントは明示解放せずプロセス終了まで保持するため、太字ハンドルの共有で問題ない
    if (!g_hMenuFontSemiBold) g_hMenuFontSemiBold = g_hMenuFontBold;
}

// 注意を促す文字色（期限切れ行で list_format の "!" を付けた要素と、バグマーカー。更新通知メニューの新バージョン表示と同じ赤）
static constexpr COLORREF ALERT_TEXT_COLOR = RGB(220, 0, 0);

// 新規マーカー（✨）の文字色（金色。既定の黒では絵文字として目に留まらないため）
static constexpr COLORREF NEW_MARK_COLOR = RGB(0xD4, 0x9A, 0x00);

// 更新マーカー（🆙）の文字色（青と水色の中間。✨ の金色、期限切れ・💥 の赤と区別する）
static constexpr COLORREF UPDATED_MARK_COLOR = RGB(0x1E, 0x90, 0xFF);

// 高優先度行の背景に混ぜる色と混色率（%）。COLOR_MENU に混ぜて作り、テーマの背景明度に追随させる。
// 「今すぐ」（Top）を濃く、「急いで」（Second）を淡くして 2 段階を見分けられるようにする
static constexpr COLORREF PRIORITY_ROW_TINT        = RGB(255, 0, 0);
static constexpr int      PRIORITY_ROW_TINT_TOP    = 25;
static constexpr int      PRIORITY_ROW_TINT_SECOND = 12;

// 検索に一致した行の背景に混ぜる色と混色率（%）。優先度の薄赤と見分けるため黄色にする。
// 作り方は高優先度行と同じく COLOR_MENU への混色。（テーマの背景明度に追随させる）
static constexpr COLORREF SEARCH_ROW_TINT     = RGB(255, 215, 0);
static constexpr int      SEARCH_ROW_TINT_PCT = 40;

// ラベル内で文字色、ウェイト、サイズを変える範囲、または描かない範囲（オフセットと長さは UTF-16 コードユニット単位）
// bold と keepColor を組み合わせて「色は据え置き、ウェイトだけ変える」ような部分強調にも使える。
struct ColorRange {
    size_t   offset    = 0;
    size_t   len       = 0;
    COLORREF color     = 0;
    bool     bold      = false;  // 半太字で描く（範囲外との幅の差は走査側が吸収する）
    bool     keepColor = false;  // true なら color を無視して範囲外と同じ色で描く
    int      sizePct   = 100;    // 文字サイズの百分率（100 未満は縮小フォントで描く）
    bool     invisible = false;  // true なら幅だけ進めて描かない（{new} のマーカーなし行でマーカーと同じ幅を確保する）
};

// 一覧ポップアップのチケット項目（行レイアウトの index に対応、トレイ WndProc スレッドのみ使用）
struct IssueItem {
    int          id     = 0;
    std::wstring url;            // {redmine.url}/issues/{id}
    std::wstring label;          // 描画テキスト（drawIssueRow / measureIssueRow で使用）
    // label 内で文字色、ウェイト、サイズを変える範囲（空 = 分割描画しない）。buildIssueLabel が組み立てる
    std::vector<ColorRange> ranges;
    bool         unread     = false; // 未読（まだ一覧から開いていない）。太字の条件の 1 つ（issueRowBold）
    bool         hasDue     = false; // 期日あり。太字の条件の 1 つ（issueRowBold）。非表示中は効かない
    bool         pinned = false; // ピン留め中（マーカー列の描画条件。行メニューでの遷移時にもその場で更新する）
    bool         hidden = false; // 非表示（グレー＋取消線描画の条件。行メニューでの遷移時にもその場で更新する）
    bool         closed = false; // クローズ済（打ち消し線の描画条件）
    PriorityHighlight priorityHighlight = PriorityHighlight::None;  // 行背景の強調段階（非表示・クローズ済み・検索一致・hot の行では描画側が無視する）
    bool         searchHit = false;  // 検索欄の文字列を label の描かない範囲を除いた部分に含む（行背景の検索色の条件。applySearchHits が更新する）
};
static std::vector<IssueItem> g_issueItems;

// ピンマーカーの文字列（一覧行の先頭マーカー列。全行で同じ幅を確保し、ピン留め行のみ描く）
// 📌 は非 BMP でフォントリンク（Segoe UI Emoji へのフォールバック）に頼る。
// 列幅の計測は GDI に一本化する。GDI のフォントリンクは GetTextExtentPoint32W にも効き、
// 実描画幅と一致するため DT_CALCRECT は不要。（メニューフォント Yu Gothic UI で実測確認済み）
// 実描画は drawPinMarkColor（DirectWrite/Direct2D）で行い、GDI はカラーフォントを解釈せず
// 単色になるため、D2D が使えない場合のみ従来の GDI DrawTextW にフォールバックする。
static constexpr wchar_t PIN_MARK[] = L"📌 ";

// ピンマーカーのカラー絵文字描画資源（初回描画時に遅延生成し、以降は再利用する）
// 明示解放はしない。プロセス終了まで保持する。（g_hMenuFont と同じ扱い）
// アクセスはトレイ WndProc スレッド（paintListWindow → drawIssueRow）のみでロック不要。
static ID2D1Factory1*        g_pD2DFactory  = nullptr;  // デバイス非依存（作り直し不要）
static IDWriteTextFormat*    g_pPinFormat   = nullptr;  // 同上（メニューフォント由来）
static ID2D1DCRenderTarget*  g_pPinRT       = nullptr;  // BindDC / BeginDraw / EndDraw 用
static ID2D1DeviceContext*   g_pPinCtx      = nullptr;  // g_pPinRT の QI。カラー描画に必須
static ID2D1SolidColorBrush* g_pPinBrush    = nullptr;
static bool                  g_pinD2DFailed = false;    // 失敗を記憶して行ごとの再試行を避ける

// COLORREF を D2D の正規化 RGB へ変換する
// D2D1::ColorF(UINT32) は 0xRRGGBB 前提で COLORREF（0x00BBGGRR）とバイト順が逆のため成分指定で作る。
static D2D1_COLOR_F toD2DColor(COLORREF c) {
    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f);
}

// ピンマーカー描画のデバイス依存資源の解放
// EndDraw が D2DERR_RECREATE_TARGET（表示構成変更等）を返した際に作り直すため一括で解放する。
static void releasePinD2DTarget() {
    if (g_pPinBrush) { g_pPinBrush->Release(); g_pPinBrush = nullptr; }
    if (g_pPinCtx)   { g_pPinCtx->Release();   g_pPinCtx   = nullptr; }
    if (g_pPinRT)    { g_pPinRT->Release();    g_pPinRT    = nullptr; }
}

// ピンマーカー描画資源の遅延初期化
// hdc は描画先の DC で、DirectWrite のフォントサイズをメニューフォントの
// 実効 em 高（px）へ合わせる計測にのみ使う。戻り値 false は GDI フォールバックを表す。
static bool ensurePinD2D(HDC hdc) {
    if (g_pinD2DFailed) return false;
    if (g_pPinCtx)      return true;

    // デバイス非依存資源（初回のみ）
    if (!g_pD2DFactory) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_pD2DFactory))) {
            g_pinD2DFailed = true;
            writeLog("pin marker: D2D1CreateFactory failed, fallback to GDI");
            return false;
        }
        // フェイス名と em 高は実際に GDI が描画に使う g_hMenuFont 自身から引く。（二重管理を避ける）
        // RT を 96 DPI 固定にするため 1 DIP = 1px。lfHeight の符号解釈を避け、
        // GDI の実効 em 高（セル高 - internal leading）を渡して送り幅を GDI 計測値と揃える。
        LOGFONTW    lf = {};
        TEXTMETRICW tm = {};
        GetObjectW(g_hMenuFont, sizeof(lf), &lf);
        HFONT oldFont = static_cast<HFONT>(SelectObject(hdc, g_hMenuFont));
        GetTextMetricsW(hdc, &tm);
        SelectObject(hdc, oldFont);
        float emSize = static_cast<float>(tm.tmHeight - tm.tmInternalLeading);

        IDWriteFactory* pDWrite = nullptr;
        HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                         reinterpret_cast<IUnknown**>(&pDWrite));
        if (SUCCEEDED(hr)) {
            hr = pDWrite->CreateTextFormat(lf.lfFaceName, nullptr,
                     DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                     DWRITE_FONT_STRETCH_NORMAL, emSize, L"", &g_pPinFormat);
            pDWrite->Release();  // テキストフォーマットが内部でファクトリを保持するため手放して良い
        }
        if (FAILED(hr)) {
            g_pinD2DFailed = true;
            writeLog("pin marker: CreateTextFormat failed, fallback to GDI");
            return false;
        }
        g_pPinFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        g_pPinFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        // 行矩形内での縦センタリング（GDI 側 DrawTextW の DT_VCENTER と揃える）
        g_pPinFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    // デバイス依存資源（D2DERR_RECREATE_TARGET 後はここから作り直す）
    // 96 DPI 固定で 1 DIP = 1px とし、GDI 計測の px 矩形・フォントサイズと揃える。
    // SOFTWARE 指定は、20px 程度の矩形に GPU 経路は無駄で、RDP 等での初期化失敗も避けるため。
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f);
    HRESULT hr = g_pD2DFactory->CreateDCRenderTarget(&props, &g_pPinRT);
    // ENABLE_COLOR_FONT を解釈するのは D2D 1.1 のデバイスコンテキストのみ。
    // レガシー RT を QI して同一オブジェクトを 1.1 インタフェースとして扱う。
    if (SUCCEEDED(hr)) {
        hr = g_pPinRT->QueryInterface(__uuidof(ID2D1DeviceContext),
                                      reinterpret_cast<void**>(&g_pPinCtx));
    }
    if (SUCCEEDED(hr)) {
        hr = g_pPinRT->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &g_pPinBrush);
    }
    if (FAILED(hr)) {
        releasePinD2DTarget();
        g_pinD2DFailed = true;
        writeLog("pin marker: DC render target setup failed, fallback to GDI");
        return false;
    }
    return true;
}

// ピンマーカー（📌）をカラー絵文字で描画する
// rect はマーカー列の矩形。（幅は GDI 計測値）bgColor は行の背景色（AA の合成先を実背景に
// 一致させる）、fgColor はカラーフォント非対応で単色描画に落ちた場合の文字色。
// 戻り値 false は GDI フォールバックが必要なことを表す。
static bool drawPinMarkColor(HDC hdc, const RECT& rect, COLORREF bgColor, COLORREF fgColor) {
    if (!ensurePinD2D(hdc)) return false;
    // BindDC のサブ矩形でマーカー列だけを描画対象にする。RT 原点が rect 左上に対応し、
    // EndDraw のブリット範囲もこの矩形に限られるためラベル側の描画を壊さない。
    if (FAILED(g_pPinRT->BindDC(hdc, &rect))) return false;
    g_pPinBrush->SetColor(toD2DColor(fgColor));
    g_pPinRT->BeginDraw();
    g_pPinRT->Clear(toD2DColor(bgColor));  // BindDC は DC の既存内容を引き継がないため下地を塗る
    D2D1_RECT_F layout = D2D1::RectF(0.0f, 0.0f,
        static_cast<float>(rect.right - rect.left),
        static_cast<float>(rect.bottom - rect.top));
    g_pPinCtx->DrawText(PIN_MARK, static_cast<UINT32>(wcslen(PIN_MARK)), g_pPinFormat,
                        layout, g_pPinBrush, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    if (FAILED(g_pPinRT->EndDraw())) {
        releasePinD2DTarget();  // ターゲット失効時は解放し、次回描画で作り直す
        return false;
    }
    return true;
}

// 表示用文字列を最大文字数で省略する（超過分を切り詰める）
// UTF-16 単位で数えるため、サロゲートペアの途中で切らないよう上位サロゲート終わりは 1 つ手前で切る。
// 先頭のサロゲートペアだけは、上限が 1 でもペアごと残す。（空になって絵文字のマーカーが消えるのを防ぐ）
// ellipsis=true（デフォルト）で切り詰めた印の "…" を末尾に付ける。
static std::wstring truncateText(const std::wstring& s, size_t maxChars, bool ellipsis = true) {
    if (s.size() <= maxChars) return s;
    size_t cut = maxChars;
    if (cut > 0 && s[cut - 1] >= 0xD800 && s[cut - 1] <= 0xDBFF) cut = (cut == 1) ? 2 : cut - 1;
    if (cut >= s.size()) return s;
    return ellipsis ? s.substr(0, cut) + L"…" : s.substr(0, cut);
}

// 一覧行のラベル（描画テキストと、その中で色、ウェイト、サイズを変える範囲）
// セグメント文字列を別々に持つと text 全体との不整合が起き得るため、text を単一の真実とし
// 位置だけを保持する。幅計測と打ち消し線の長さは walkIssueLabel の走査で求める。
// ranges はオフセット昇順で重なりなく並べる。（描画側が順に走査する前提）
struct IssueLabel {
    std::wstring            text;
    std::vector<ColorRange> ranges;
};

// グループ担当マーカー（👥 + 半角スペース）
// ラベルに埋め込み GDI で描く。フォントリンク経由の単色描画で足りるため、
// 📌 のような D2D カラー描画はしない。（単色でも輪郭が明瞭で意味が通る）
static constexpr wchar_t GROUP_MARK[] = L"👥 ";

// バグ・障害トラッカーのマーカー（💥 + 半角スペース）
// 扱いは GROUP_MARK と同じ。（ラベル埋め込みの GDI 単色描画）
static constexpr wchar_t BUG_MARK[] = L"💥 ";

// 新規マーカー（✨。起票から new_mark_hours 時間以内の行に付ける）
// 扱いは GROUP_MARK と同じ。（ラベル埋め込みの GDI 単色描画）
// 色は NEW_MARK_COLOR（金色）とする。赤は期限切れと 💥 に予約済みで、緊急度ではない新規に使うと
// 意味が混ざるためだ。
// 前後に空白を付けない。既定書式で番号の直後に置き、マーカーのない行と幅を揃えるため。
static constexpr wchar_t NEW_MARK[] = L"✨";

// 更新マーカー（🆙。他人の最後の主要変更から new_mark_hours 時間以内の行に付け、✨ より優先する）
// 扱いは NEW_MARK と同じで、{new} の枠に ✨ と排他で出す。色は UPDATED_MARK_COLOR。
// マーカーのない行では、この文字を透明（ColorRange::invisible）で置いて同じ幅を確保する。
static constexpr wchar_t UPDATED_MARK[] = L"🆙";

// 一覧行のラベルを組み立てる
//   並びは list_format（g_currentConfig.listFormat）のトークン列に従う。
//   既定は「番号、新規・更新マーカー、起票者/最後のコメント投稿者、グループ担当マーカー、[プロジェクト名]、期日、
//   バグマーカー、件名、期日の残り日数」
//   （例："#12345✨山田/佐藤  👥 [サンプル] 7/28 💥 件名…（6 日遅れ）"）。
//   {要素:N} の最大文字数で切り詰める。「…」は自由文の {subject} のみ付け、
//   識別子的な要素（プロジェクト名・姓・名など）は横幅を優先して付けない。
//   空に展開された要素（期限なし・更新者不明など）は、直後のリテラル先頭空白を
//   出力末尾が空白または行頭なら取り除いて詰める。（従来の「詰めて省く」を再現）
//   空に展開された要素をリテラルの括弧対（[] ［］ () （） 【】 「」）が直接囲んでいれば、括弧ごと取り除く。
//   （登録先プロジェクトや旧形式ピンで {project} が空のとき、既定書式の "[]" を残さないため。
//   直前の要素の値が開き括弧で終わる場合は値の一部として残し、後続リテラルの閉じ括弧も削らない）
//   入れ子の括弧対は内側から何重でも続けて取り除く。（外側のリテラルの括弧対が空要素だけを直接囲む形になれば
//   同じ規則で取り除く。"[({a})]"・"[({a}){b}]"）
//   空に展開された要素の直前がリテラル末尾の "/"・"／" なら区切りごと取り除く。（コメントなしの {commenter}。
//   直前の要素の値が "/" で終わる場合は値の一部として残す）
//   {group}＝"👥 "・{bug}＝"💥 "・{ago}＝"（3 日前）"・{left}＝"（2 日遅れ）" は
//   装飾込みで展開し、
//   空なら装飾ごと消える。
//   {new} は ✨・🆙 を空白なしで展開し、マーカーのない行も 🆙 を透明（invisible の範囲）で置くため空にならない。
//   （行ごとにマーカーの有無が違っても、後続の要素の位置を揃えるため）
//   期限切れ行の "!" 指定要素と、常に赤いバグマーカーは ALERT_TEXT_COLOR で描くため、
//   位置を ranges に記録する。新規・更新マーカーも NEW_MARK_COLOR・UPDATED_MARK_COLOR で描くため範囲を持つ。
//   マーカーのない行にある透明の 🆙 も、描画を省くために範囲を持つ。期日は "!" の有無によらず常に半太字の範囲を持つ。
//   "@" で縮小した要素も、サイズを描画側へ渡すため範囲を持つ。
//   （ranges はオフセット昇順で並べる契約。展開順の追記がそのまま昇順になる）
// 引数に ListRow を丸ごと取るのは、同じ型の要素が増えて位置引数では取り違えを防げないため。
// ピン記号はラベルに含めない。drawIssueRow が IssueItem::pinned を見てマーカー列に描く。
// 組み立ては 3 段で行う。第 1 段で書式のトークン列を片（リテラルか値）の列へ展開し、第 2 段で
// 空の値を起点に区切りと括弧対を片の列の上で取り除き、第 3 段で連結して範囲のオフセットを確定する。
// （1 回の走査で状態変数を持ち回る方式は、括弧対や区切りの規則を足すたびに条件の相互依存が増えて
// 修正を繰り返したため、規則ごとに独立した段へ分けた）
static IssueLabel buildIssueLabel(const ListRow& row, const DueDateView& due,
                                  long long todayDays) {
    // 空要素を囲む括弧対（開き → 閉じ）
    static constexpr std::pair<wchar_t, wchar_t> BRACKETS[] = {
        { L'[', L']' }, { L'［', L'］' }, { L'(', L')' }, { L'（', L'）' }, { L'【', L'】' }, { L'「', L'」' },
    };
    // 展開した片（リテラルか値）。値の片は色・ウェイト・サイズの指定を持ち、offset は第 3 段で確定する
    struct Piece {
        bool         literal    = false;
        std::wstring text;
        bool         emptyValue = false;  // 空に展開された値（区切り・括弧対の除去の起点）
        bool         sepRemoved = false;  // 空の値の直前の区切りを取り除いたか（1 つの空の値につき 1 文字だけ）
        bool         hasRange   = false;  // 範囲を持つ値（色・ウェイト・サイズ・透明のいずれかが既定でない）
        ColorRange   range{};
    };

    // 第 1 段：トークンを片へ展開する
    std::vector<Piece> pieces;
    for (const auto& tk : g_currentConfig.listFormat) {
        if (tk.element == FMT_LITERAL) {
            pieces.push_back({.literal = true, .text = tk.literal});
            continue;
        }
        std::wstring val;
        switch (tk.element) {
        case FMT_ID:        val = std::to_wstring(row.id); break;
        case FMT_LASTNAME:  val = toWide(row.updater); break;
        case FMT_FIRSTNAME: val = toWide(row.updaterFirst); break;
        case FMT_AUTHOR:    val = toWide(row.author); break;
        case FMT_COMMENTER: val = toWide(row.commenter); break;
        case FMT_GROUP:     if (row.assignedToGroup) val = GROUP_MARK; break;
        case FMT_PROJECT:   val = toWide(row.projectName); break;
        case FMT_DUE:       val = due.text; break;
        case FMT_NEW:       val = row.newMark == NewMark::Created ? NEW_MARK : UPDATED_MARK; break;
        case FMT_BUG:       if (row.isBugTracker) val = BUG_MARK; break;
        case FMT_SUBJECT:   val = toWide(row.subject); break;
        case FMT_AGO:       val = makeUpdatedAgoText(row.updatedOn, todayDays); break;
        case FMT_LEFT:      val = makeDueLeftText(row.dueDate, todayDays); break;
        }
        if (tk.maxChars > 0)
            val = truncateText(val, static_cast<size_t>(tk.maxChars), tk.element == FMT_SUBJECT);
        if (val.empty()) {
            pieces.push_back({.emptyValue = true});
            continue;
        }
        bool alertNow = tk.alert && due.overdue;  // "!" 指定かつ期限切れ行
        ColorRange range{.offset = 0, .len = val.size(), .color = ALERT_TEXT_COLOR,
                         .keepColor = true, .sizePct = tk.sizePct};
        if (tk.element == FMT_DUE) {
            // 期日は常に半太字で強調する。（一覧の中で期日行を素早く拾えるようにする）
            // 赤は "!" 指定の期限切れ行だけで、それ以外は色を据え置く。（範囲外と同じ色で描く）
            range.bold      = true;
            range.keepColor = !alertNow;
        }
        else if (alertNow) {
            // "!" 指定の要素は期限切れ行で赤の半太字にする。（期日だけでは行全体の緊急度に気付けない）
            // 判定は期日と同じ overdue を使うため、{due} を持たない書式でも効く。
            range.bold      = true;
            range.keepColor = false;
        }
        else if (tk.element == FMT_BUG) {
            // マーカー自体を赤くする。（絵文字は GDI が現在の文字色で単色描画するため色が乗る）
            // 末尾の空白は色を変えても見えないので範囲に含めない
            range.len       = val.size() - (val.back() == L' ' ? 1 : 0);
            range.keepColor = false;
        }
        else if (tk.element == FMT_NEW) {
            // 💥 と同じ仕組みで ✨ を金色、🆙 を青にする。（マーカーは空白を含まないため全体が範囲）
            range.color     = row.newMark == NewMark::Created ? NEW_MARK_COLOR : UPDATED_MARK_COLOR;
            range.keepColor = false;
        }
        // マーカーのない行は幅だけ確保して描かない。（"!" の期限切れ指定でも描かない）
        if (tk.element == FMT_NEW && row.newMark == NewMark::None) range.invisible = true;
        // 色、ウェイト、サイズ、透明のいずれも既定のままなら範囲を持たない（範囲外と同じ描画で足りる）。
        const bool hasRange = range.len > 0
            && (range.bold || !range.keepColor || range.sizePct != 100 || range.invisible);
        pieces.push_back({.text = std::move(val), .hasRange = hasRange, .range = range});
    }

    // 第 2 段：空の値を起点に区切りと括弧対を取り除く。対象はリテラルの片だけで、値の片の末尾は削らない。
    // （直前の要素の値が "/" や開き括弧で終わるとき＝"docs/" で終わる件名や "Alpha[" に切り詰めた
    // プロジェクト名は値の一部）
    // 区切りの除去は、"{author}/{commenter}" でコメントが無い行に "山田/" を残さないために行い、
    // 空の値 1 つにつき直前の 1 文字だけを取り除く。{author} が空で "/佐藤" になる場合は、
    // "/" が空の値の後ろにあるため対象外。
    // 括弧対の除去は、空の値をリテラルの括弧対が直接囲んでいれば括弧ごと取り除く。
    // 区切りと括弧対の除去は変化がなくなるまで繰り返し、入れ子の括弧対は内側から何重でも取り除く。
    // （"[({a})]" の a が空なら全体が消える。"{a}/({b})" の b が空なら括弧の除去で "/" が直前に出て、
    // 次の繰り返しで区切りとして消える）
    // 繰り返しの先頭で、空になったリテラルを除き、隣り合う空の値を 1 つにまとめる。
    // （"[{a}{b}]" の両方が空なら括弧ごと消す。"[({a}){b}]" は内側の除去で a と b が隣り合う）
    for (bool changed = true; changed;) {
        changed = false;
        std::vector<Piece> merged;
        for (auto& p : pieces) {
            if (p.literal && p.text.empty()) continue;
            // まとめた片の区切りの判定は先頭の空の値のものを保つ。（後続の空の値の直前は値であって
            // リテラルの区切りではないため、その判定を持ち込むと先頭の値の区切りが残る）
            if (p.emptyValue && !merged.empty() && merged.back().emptyValue) continue;
            merged.push_back(std::move(p));
        }
        pieces = std::move(merged);
        for (size_t i = 1; i < pieces.size(); ++i) {
            if (!pieces[i].emptyValue || pieces[i].sepRemoved) continue;
            std::wstring& prev = pieces[i - 1].text;
            if (pieces[i - 1].literal && !prev.empty() && (prev.back() == L'/' || prev.back() == L'／')) {
                prev.pop_back();
                pieces[i].sepRemoved = true;
                changed = true;
            }
        }
        for (size_t i = 1; i + 1 < pieces.size(); ++i) {
            if (!pieces[i].emptyValue) continue;
            Piece& l = pieces[i - 1];
            Piece& r = pieces[i + 1];
            if (!l.literal || !r.literal || l.text.empty() || r.text.empty()) continue;
            for (const auto& [open, close] : BRACKETS) {
                if (l.text.back() != open || r.text.front() != close) continue;
                l.text.pop_back();
                r.text.erase(0, 1);
                changed = true;
                break;
            }
        }
    }

    // 第 3 段：連結して範囲のオフセットを確定する。
    // 空の値の直後のリテラル先頭空白は、出力末尾が空白か行頭なら取り除く。（二重空白と行頭空白を残さない）
    IssueLabel r;
    bool prevEmpty = false;  // 直前の値が空に展開されたか（リテラルの先頭空白を整理する条件）
    for (auto& p : pieces) {
        if (p.emptyValue) {
            prevEmpty = true;
            continue;
        }
        std::wstring text = std::move(p.text);
        if (p.literal && prevEmpty && (r.text.empty() || r.text.back() == L' ')) {
            size_t i = 0;
            while (i < text.size() && text[i] == L' ') ++i;
            text.erase(0, i);
        }
        if (text.empty()) continue;
        if (p.hasRange) {
            p.range.offset = r.text.size();
            r.ranges.push_back(p.range);
        }
        r.text += text;
        prevEmpty = false;
    }
    while (!r.text.empty() && r.text.back() == L' ') r.text.pop_back();
    return r;
}

// トレイポップアップの表示位置とアライメントを算出する
//
// タスクバーが配置された辺（下・上・左・右）にポップアップを密着させて表示する。
// タスクバーに沿った軸（水平タスクバーなら X、垂直なら Y）はカーソル位置を起点とする。
// 画面端超過の扱いは呼び出し側の責務。（右クリックメニューは TrackPopupMenu の自動反転、
// 一覧ポップアップは showListPopup がタスクバー沿いの軸を画面中央方向へ展開し直し
// （アイコンがフライアウト内ならフライアウトの横へ並べ）たうえでモニタ作業領域へクランプする）
// SHAppBarMessage 失敗時や uEdge が想定外なら現状挙動（カーソル位置＋左上アライメント）
// に戻し、必ずポップアップが出るようにする。
struct TrayPopupPos {
    int  x;
    int  y;
    UINT alignFlags;  // TPM_ アライメントのみ。ボタン系（TPM_LEFTBUTTON 等）は呼び出し側で OR する
    bool alongX;      // タスクバーに沿った軸が X か（水平タスクバーと失敗時は true、垂直タスクバーは false）
};
static TrayPopupPos computeTrayPopupPos(const POINT& cursor) {
    APPBARDATA abd = { sizeof(abd) };
    if (!SHAppBarMessage(ABM_GETTASKBARPOS, &abd)) {
        return { cursor.x, cursor.y, TPM_LEFTALIGN | TPM_TOPALIGN, true };
    }
    switch (abd.uEdge) {
    case ABE_BOTTOM:
        // 底辺をタスクバー上端に密着、カーソル X から右方向に展開
        return { cursor.x, abd.rc.top,    TPM_LEFTALIGN  | TPM_BOTTOMALIGN, true };
    case ABE_TOP:
        // 上辺をタスクバー下端に密着、カーソル X から右方向に展開
        return { cursor.x, abd.rc.bottom, TPM_LEFTALIGN  | TPM_TOPALIGN, true };
    case ABE_LEFT:
        // 左辺をタスクバー右端に密着、カーソル Y から下方向に展開
        return { abd.rc.right, cursor.y, TPM_LEFTALIGN  | TPM_TOPALIGN, false };
    case ABE_RIGHT:
        // 右辺をタスクバー左端に密着、カーソル Y から下方向に展開
        return { abd.rc.left,  cursor.y, TPM_RIGHTALIGN | TPM_TOPALIGN, false };
    default:
        return { cursor.x, cursor.y, TPM_LEFTALIGN | TPM_TOPALIGN, true };
    }
}

// 一覧ポップアップのタスクバー沿い軸の始点算出
// cursor が作業領域 [workLo, workHi) の中央以降にあれば、パネルの奥側の辺を cursor + margin に
// 合わせて中央方向（手前）へ広げる。中央より手前なら手前側の辺を cursor - margin に合わせて奥へ広げる。
// margin はアイコンの外側の辺までの距離の上限で、アイコンをパネルの範囲に収めるために足す。
// （アイコン矩形は DPI 非対応プロセスでカーソル座標と突き合わせられないため、カーソル基準にする。
// ショートカットキーで開くときは cursor に trayListAnchor の基準点が入る）
// 作業領域外へのはみ出しは呼び出し側がクランプする
static int alignTowardCenter(int cursor, int size, int workLo, int workHi, int margin) {
    if (cursor >= workLo + (workHi - workLo) / 2) return cursor + margin - size;
    return cursor - margin;
}

// オーバーフロー（隠れているインジケーター）のフライアウト矩形の取得
// cursor 直下のトップレベルウィンドウがタスクバー（Shell_TrayWnd / Shell_SecondaryTrayWnd）でなければ、
// アイコンはフライアウト内にあるとみなしてそのウィンドウ矩形を返す。
// 新規表示時のカーソルはアイコン上にある前提のため、タスクバー以外ならフライアウトと判断できる。
// ショートカットキーで開くときは、全画面アプリがタスクバーを覆い、基準点（trayListAnchor）の直下が
// そのウィンドウになり得るため、呼び出し側（showListPopup）が本判定を使わない。
// フライアウトのクラス名は OS で異なる（Win11 と Win10）ため、タスクバー側のクラスで判定する。
// cursor と戻り値はともに本プロセスの仮想化座標系で、GetCursorPos と突き合わせてよい
static bool getOverflowFlyoutRect(const POINT& cursor, RECT& rcOut) {
    HWND root = GetAncestor(WindowFromPoint(cursor), GA_ROOT);
    if (!root) return false;
    wchar_t cls[64] = {};
    GetClassNameW(root, cls, static_cast<int>(_countof(cls)));
    if (wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) return false;
    return GetWindowRect(root, &rcOut) != FALSE;
}

// トレイアイコンの画面矩形を取得する
// 失敗（アイコン未登録・過渡状態）は false を返し、呼び出し側は g_iconHovered の判定に委ねる。
// 注意：返す矩形は実ピクセル座標であり、DPI 非対応の本プロセスでは表示スケール 100% 超の
// 環境で GetCursorPos（仮想化座標）との突き合わせが成立しない。高 DPI では OS のホバー状態
// （g_iconHovered）を正とし、本矩形は 100% 環境と旧方式フォールバックの補完に使う。
// 座標を本プロセスの座標系で使うときは、trayListAnchor のように PhysicalToLogicalPointForPerMonitorDPI で変換する
static bool getTrayIconRect(HWND hWnd, RECT& rcOut) {
    NOTIFYICONIDENTIFIER nii = { sizeof(nii) };
    nii.hWnd = hWnd;
    nii.uID  = 1;
    return SUCCEEDED(Shell_NotifyIconGetRect(&nii, &rcOut));
}

// 一覧ポップアップの表示・非表示・可視判定（実装は walkIssueLabel 等の描画基盤の後方にある）
static void showListPopup(HWND trayWnd, bool refresh = false, const POINT* anchor = nullptr);
static void hideListPopup(HWND trayWnd);
static bool isListPopupVisible();

// ==================== 更新チェック ====================

// バージョン文字列から数値の MAJOR.MINOR.PATCH を抽出する
// "v2.7.4" / "2.7.4-dirty" / "2.7.4-5-gHASH" のいずれにも対応する
static bool parseVersion(const std::wstring& ver, int& major, int& minor, int& patch) {
    std::wstring s = ver;
    if (!s.empty() && (s[0] == L'v' || s[0] == L'V')) s = s.substr(1);
    auto dashPos = s.find(L'-');
    if (dashPos != std::wstring::npos) s = s.substr(0, dashPos);
    int a = 0, b = 0, c = 0;
    if (swscanf_s(s.c_str(), L"%d.%d.%d", &a, &b, &c) != 3) return false;
    major = a; minor = b; patch = c;
    return true;
}

// a が b より新しいバージョンなら true を返す
// どちらかが解釈不能なら false（新しくない側）へ倒す。（更新誤検知を防ぐ安全側）
static bool isNewerVersion(const std::wstring& a, const std::wstring& b) {
    int aMaj, aMin, aPat, bMaj, bMin, bPat;
    if (!parseVersion(a, aMaj, aMin, aPat)) return false;
    if (!parseVersion(b, bMaj, bMin, bPat)) return false;
    if (aMaj != bMaj) return aMaj > bMaj;
    if (aMin != bMin) return aMin > bMin;
    return aPat > bPat;
}

// ワーカースレッド用 WinRT アパートメントの RAII ガード
// init_apartment は hresult_error を投げ得る。スレッドの未捕捉例外は std::terminate で
// プロセス全体を落とすため、例外を吸収して成否を ok に持つ。
// checkForUpdates と pollThreadFunc は ok が false ならログを残してスレッドを終える。
// 送信スレッド（registerIssueThreadFunc・issueUpdateThreadFunc）は HTTP 送信と完了通知を続け、
// Toast など ok を条件にした処理だけを飛ばす。
// デストラクタは初期化成功時のみ uninit_apartment を呼ぶので、早期 return でも解放漏れ・過剰解放が起きない。
struct WinRtApartment {
    bool ok = false;
    WinRtApartment() {
        try {
            winrt::init_apartment();
            ok = true;
        }
        catch (...) {}
    }
    ~WinRtApartment() {
        if (ok) winrt::uninit_apartment();
    }
};

// GitHub の最新リリースを確認し、新版があれば Toast 通知とグローバル状態を更新する
// 成果物（zip）の添付が済んでいないリリースは新版として扱わず、次回の起動で判定し直す。
// 起動時のスレッドで 1 回だけ実行する。スレッドは detach せず wmain が終了時に join する。
// （detach だとプロセス終了時の静的破棄と実行中の本関数が競合し、破棄済みの
// g_mtx・g_latestVersion・g_logDir 等に触れる未定義動作になり得るため）
static void checkForUpdates() {
    WinRtApartment apartment;
    if (!apartment.ok) {
        writeLog("update check: WinRT init failed");
        return;
    }
    // 予期しない例外でスレッドが std::terminate しないよう全体を保護する
    try {
        do {
            DWORD status = 0;
            std::string body = httpGet(GITHUB_API_RELEASES_LATEST, &status);
            // HTTP 中にシャットダウンが始まっていたら以降（Toast・レジストリ書き込み）を
            // 行わない。終了操作の直後に更新 Toast が出る違和感と、join 待ちの延伸を防ぐ
            if (g_shutdownRequested) break;
            if (status != 200 || body.empty()) {
                writeLog("update check: request failed, status=" + std::to_string(status));
                break;
            }

            std::wstring tagName;
            bool hasAssets = false;
            try {
                auto json = winrt::Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(body));
                tagName   = json.GetNamedString(L"tag_name");
                hasAssets = json.GetNamedArray(L"assets").Size() > 0;
            }
            catch (...) {
                writeLog("update check: JSON parse failed");
                break;
            }
            if (tagName.empty()) {
                writeLog("update check: tag_name empty");
                break;
            }

            // 現在版より新しければグローバル状態を更新
            if (!isNewerVersion(tagName, APP_VERSION)) break;
            if (!hasAssets) {
                writeLog("update check: " + wideToUtf8(tagName) + " has no assets yet");
                break;
            }

            {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_latestVersion = tagName;
            }
            g_updateAvailable.store(true);
            writeLog("update available: " + wideToUtf8(tagName));

            // Toast：同一版は 1 回のみ（通知済み版をレジストリに先書きし、変化があれば通知）
            std::wstring notifiedVer = readRegString(REG_NOTIFIED_VERSION);
            writeRegString(REG_NOTIFIED_VERSION, tagName);
            if (notifiedVer != tagName) {
                showToast3(L"新しいバージョンがあります",
                           std::wstring(L"v") + APP_VERSION + L" → " + tagName,
                           L"ボタンからリリースページを開いてください",
                           GITHUB_RELEASES_URL, false, L"リリースページを開く");
            }
        } while (false);
    }
    catch (...) {
        writeLog("update check: unexpected exception");
    }
}

// 更新通知メニュー項目の文言（現行版のプレフィックスと新版の 2 部。計測と描画で共有する）
struct VersionMenuText {
    std::wstring prefix;  // "redntfy v1.2.3 → "
    std::wstring latest;  // 新版のタグ名（g_latestVersion）
};
static VersionMenuText versionMenuText() {
    VersionMenuText t;
    t.prefix = std::wstring(L"redntfy v") + APP_VERSION + L" → ";
    std::lock_guard<std::mutex> lk(g_mtx);
    t.latest = g_latestVersion;
    return t;
}

// 更新通知メニュー項目のサイズを計算する
// GetDC 失敗時は既定サイズ（200×20）とし、項目自体は必ず描かせる。
static void measureVersionMenuItem(HWND hWnd, MEASUREITEMSTRUCT* mis) {
    const VersionMenuText t = versionMenuText();
    const std::wstring full = t.prefix + t.latest;
    HDC hdc = GetDC(hWnd);
    if (!hdc) {
        mis->itemWidth  = 200;
        mis->itemHeight = 20;
        return;
    }
    HFONT old = static_cast<HFONT>(SelectObject(hdc, g_hMenuFont));
    SIZE  sz  = {};
    GetTextExtentPoint32W(hdc, full.c_str(), static_cast<int>(full.size()), &sz);
    SelectObject(hdc, old);
    ReleaseDC(hWnd, hdc);
    mis->itemWidth  = static_cast<UINT>(sz.cx) + 32;
    mis->itemHeight = static_cast<UINT>(sz.cy) + 6;
}

// 更新通知メニュー項目を描画する
// プレフィックス部分を通常色、新バージョン部分を赤色で描く
static void drawVersionMenuItem(DRAWITEMSTRUCT* dis) {
    const VersionMenuText t = versionMenuText();
    const std::wstring& prefix = t.prefix;
    const std::wstring& latest = t.latest;
    bool selected = (dis->itemState & ODS_SELECTED) != 0;
    FillRect(dis->hDC, &dis->rcItem,
        reinterpret_cast<HBRUSH>(
            static_cast<INT_PTR>(selected ? COLOR_HIGHLIGHT + 1 : COLOR_MENU + 1)));

    RECT textRect = dis->rcItem;
    textRect.left += 16;
    SetBkMode(dis->hDC, TRANSPARENT);
    HFONT oldFont = static_cast<HFONT>(SelectObject(dis->hDC, g_hMenuFont));

    // プレフィックス部分（通常色）
    SetTextColor(dis->hDC, GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_MENUTEXT));
    SIZE prefixSz = {};
    GetTextExtentPoint32W(dis->hDC, prefix.c_str(), static_cast<int>(prefix.size()), &prefixSz);
    RECT prefixRect = textRect;
    DrawTextW(dis->hDC, prefix.c_str(), -1, &prefixRect, DT_SINGLELINE | DT_VCENTER | DT_LEFT);

    // 新バージョン部分（選択時はハイライトテキスト色、通常時は赤）
    RECT newVerRect = textRect;
    newVerRect.left += prefixSz.cx;
    SetTextColor(dis->hDC, selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : ALERT_TEXT_COLOR);
    DrawTextW(dis->hDC, latest.c_str(), -1, &newVerRect, DT_SINGLELINE | DT_VCENTER | DT_LEFT);

    SelectObject(dis->hDC, oldFont);
}

// ==================== トレイメニューとコマンド ====================

// トレイ右クリックメニューの構築と表示
// メニュー項目はトグル状態（音声通知・スタートアップ等）を読み取り、
// その場で構築する。（チェック状態は呼び出し時の最新値を反映）
static void showTrayContextMenu(HWND hWnd) {
    // 一覧ポップアップが出ていれば先に閉じる。（メニューと重なるのを防ぎ、メニュー終了時の
    // g_popupShowing.store(false) が可視の一覧とフラグを食い違わせるのも防ぐ）
    if (isListPopupVisible()) hideListPopup(hWnd);
    g_popupShowing.store(true);
    clearTrayTooltip(hWnd);
    POINT pt;
    GetCursorPos(&pt);
    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) {
        writeLog("showTrayContextMenu: CreatePopupMenu failed");
        g_popupShowing.store(false);
        updateTrayTooltip(hWnd);
        return;
    }
    if (g_updateAvailable.load()) {
        // 新版あり：オーナードローで "redntfy vX.Y.Z → vNew" を赤文字で表示する
        MENUITEMINFOW mii = { sizeof(mii) };
        mii.fMask = MIIM_FTYPE | MIIM_ID;
        mii.fType = MFT_OWNERDRAW;
        mii.wID   = IDM_OPEN_GITHUB;
        InsertMenuItemW(hMenu, 0, TRUE, &mii);
    }
    else {
        AppendMenuW(hMenu, MF_STRING, IDM_OPEN_GITHUB, L"redntfy v" APP_VERSION);
    }
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    // 即時ポーリング（明示操作のため休止時間帯・クールダウンを無視する。g_manualPoll 経由）
    // 無効モード中は消費するポーリングスレッドが存在しないため非活性にする
    UINT updateNowFlags = MF_STRING | (isDisabled() ? (MF_DISABLED | MF_GRAYED) : 0u);
    AppendMenuW(hMenu, updateNowFlags, IDM_UPDATE_NOW, L"今すぐ更新");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    // 担当者フィルタ（レジストリ永続化。一覧・バッジ・通知のすべてに効く）
    AppendMenuW(hMenu, MF_STRING | (g_assignedToMeOnly ? MF_CHECKED : MF_UNCHECKED),
        IDM_ASSIGNED_TO_ME, L"担当がグループのチケットを除外");

    // バージョンフィルタ（レジストリ永続化。期日ありは例外的に残す）
    AppendMenuW(hMenu, MF_STRING | (g_excludeNoVersion ? MF_CHECKED : MF_UNCHECKED),
        IDM_EXCLUDE_NO_VERSION, L"バージョン未指定のチケットを除外");

    // 非表示チケットの除外（レジストリ永続化。OFF はグレー＋取消線で参考表示）
    AppendMenuW(hMenu, MF_STRING | (g_excludeHidden ? MF_CHECKED : MF_UNCHECKED),
        IDM_EXCLUDE_HIDDEN, L"非表示チケットを除外");

    // 自分の操作による起票・更新の通知抑止（レジストリ永続化。既定 ON）
    AppendMenuW(hMenu, MF_STRING | (g_muteOwnChanges ? MF_CHECKED : MF_UNCHECKED),
        IDM_MUTE_OWN_CHANGES, L"自分の操作による更新を通知しない");

    // 一覧の並び順（サブメニューのラジオ 5 択。レジストリ永続化。既定は更新日順）
    // 子メニューは MF_POPUP で親に預けるため、親の DestroyMenu が一緒に破棄する
    HMENU hSort = CreatePopupMenu();
    if (hSort) {
        AppendMenuW(hSort, MF_STRING, IDM_SORT_UPDATED,  L"更新日順");
        AppendMenuW(hSort, MF_STRING, IDM_SORT_DUE,      L"期日順");
        AppendMenuW(hSort, MF_STRING, IDM_SORT_CREATED,  L"作成日順");
        AppendMenuW(hSort, MF_STRING, IDM_SORT_PRIORITY, L"優先度順");
        AppendMenuW(hSort, MF_STRING, IDM_SORT_PRIORITY_DUE, L"優先度順（期日考慮）");
        int sort = g_listSort.load();
        if (sort < 0 || sort > static_cast<int>(LIST_SORT_LAST)) sort = 0;
        CheckMenuRadioItem(hSort, IDM_SORT_UPDATED, IDM_SORT_PRIORITY_DUE,
                           IDM_SORT_UPDATED + static_cast<UINT>(sort), MF_BYCOMMAND);
        AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hSort), L"並び順");
    }

    // 音声通知（親：レジストリ永続化）
    AppendMenuW(hMenu, MF_STRING | (g_soundEnabled ? MF_CHECKED : MF_UNCHECKED),
        IDM_SOUND_ENABLED, L"通知音を鳴らす");

    // 子項目：親が OFF なら非活性
    UINT childFlags = g_soundEnabled ? 0u : (MF_DISABLED | MF_GRAYED);
    AppendMenuW(hMenu, MF_STRING | childFlags | (g_muteInMeeting ? MF_CHECKED : MF_UNCHECKED),
        IDM_MUTE_IN_MEETING, L"　　マイク/カメラ使用中は無効にする");

    // ホバーで一覧を自動表示するトグル（レジストリ永続化。既定 ON。OFF でも左クリックでは開ける）
    AppendMenuW(hMenu, MF_STRING | (g_hoverPopupEnabled ? MF_CHECKED : MF_UNCHECKED),
        IDM_HOVER_POPUP, L"マウスホバーで一覧を自動表示");

    // スタートアップ登録トグル（HKCU Run キー）
    AppendMenuW(hMenu, MF_STRING | (isStartupRegistered() ? MF_CHECKED : MF_UNCHECKED),
        IDM_STARTUP, L"スタートアップ登録");

    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    // 設定に詰まったユーザの導線のため、無効モードでも活性のままにする
    AppendMenuW(hMenu, MF_STRING, IDM_OPEN_GUIDE,  L"使い方ガイド");
    AppendMenuW(hMenu, MF_STRING, IDM_OPEN_CONFIG, L"設定ファイルを開く");
    AppendMenuW(hMenu, MF_STRING, IDM_OPEN_LOG,    L"ログファイルを開く");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, IDM_EXIT,    L"終了");
    auto pos = computeTrayPopupPos(pt);
    SetForegroundWindow(hWnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | pos.alignFlags, pos.x, pos.y, 0, hWnd, nullptr);
    // 通知領域のメニューの定石（KB135788）。前面化した所有者へ空メッセージを送り、
    // メニュー外クリックで閉じない症状と、2 回目がすぐ閉じる症状を防ぐ
    PostMessage(hWnd, WM_NULL, 0, 0);
    DestroyMenu(hMenu);
    g_popupShowing.store(false);
    updateTrayTooltip(hWnd);
}

// トレイアイコンホバー時のチケット一覧表示
// 契約：IDT_HOVER_TRIGGER の発火（または hover_delay_ms = 0 の即時経路）からのみ呼ばれる。
// 行メニューと終了の確認ダイアログの表示中・無効モード・トグル OFF（「マウスホバーで一覧を自動表示」）・
// 一覧かトレイの右クリックメニューの表示中・再表示抑止中・
// 非ホバー状態は無反応。
// カーソルがアイコン上にあることは OS のホバー状態（g_iconHovered）で確認する。
// 遅延中にアイコンを離れたケースは NIN_POPUPCLOSE がタイマーを取り消すため通常はここへ来ない。
// 取り消しの取りこぼし（タスクバー再生成等）に備えて g_iconHovered も見る。
// （カーソル座標とアイコン矩形の突き合わせは、DPI 非対応プロセスでは表示スケール 100% 超の
// 環境で座標系が食い違い成立しないため行わない）
static void handleTrayHover(HWND hWnd) {
    if (g_rowMenuOpen)                return;
    if (isDisabled())                 return;
    if (!g_hoverPopupEnabled.load())  return;
    if (g_popupShowing.load())        return;
    if (g_hoverSuppressed)            return;
    if (!g_iconHovered)               return;

    showListPopup(hWnd);
    // ホバー起点の時刻を記録する。（左クリックの「閉じる」猶予判定用）
    // 表示が成立したときだけ記録し、不変条件「非 0 はホバー起点の一覧が表示中のときだけ」を
    // 保つ。（クローズ側の hideListPopup が 0 に戻す）
    if (g_popupShowing.load()) g_hoverShownAt = GetTickCount64();
}

// トレイアイコン左クリック時の処理
// 一覧ポップアップのトグル：表示中なら閉じ、非表示なら遅延なしで即表示する。
// ただしホバー自動表示から hover_click_guard_ms（0 で無効）以内の左クリックは無視する。
// （一覧を出すつもりのクリックの直前にホバー表示が割り込むと、クリックが「閉じる」に
// 化けて「クリックしたのに何も出ない」体験になるため。左クリックで表示した場合は
// 意図が明確なので猶予なしで直ちに閉じられる。右クリックメニューは対象外）
// ポップアップは非アクティブでマウスキャプチャも取らないため、アイコンのクリックは
// 表示中でも通常どおりここへ届く。（モーダルメニュー時代の解除補正は不要）
// 無効モード中は表示しない。（ポーリング停止中で出すものがない）
// 行メニューと終了の確認ダイアログの表示中（g_rowMenuOpen）は、開閉とも何もしない。
// （ダイアログの表示中に開き直すと、無効化した一覧が最前面に重なるため）
static void handleTrayLeftClick(HWND hWnd) {
    if (g_rowMenuOpen) return;
    if (g_popupShowing.load()) {
        DWORD guard = g_hoverClickGuardMs.load();
        if (g_hoverShownAt != 0 && guard != 0 &&
            GetTickCount64() - g_hoverShownAt < guard) {
            return;
        }
        hideListPopup(hWnd);
        return;
    }
    if (isDisabled()) return;
    showListPopup(hWnd);
    g_hoverShownAt = 0;  // 左クリック起点は猶予なし（直ちに左クリックで閉じられる）
}

// 当日ログファイルのパスを取得し、存在しなければ logs フォルダのパスを返す
//
// 「当日」は JST 基準で判定する。（writeLog の日付ロールオーバ判定と同じ基準）
static std::wstring getCurrentLogTarget() {
    if (g_logDir.empty()) return {};
    SYSTEMTIME st;
    GetSystemTime(&st);
    st = utcToJst(st);
    char dateBuf[12];
    sprintf_s(dateBuf, sizeof(dateBuf), "%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
    std::wstring logPath = g_logDir + L"\\" + toWide(dateBuf) + L".log";
    DWORD attr = GetFileAttributesW(logPath.c_str());
    bool logExists = (attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    return logExists ? logPath : g_logDir;
}

// 開いたチケット 1 件を既読にする
// 行クリックか Enter の時点では一覧ポップアップがまだ可視で、g_popupShowing 中の直接呼びは
// updateTrayTooltip に捨てられる。PostMessage でキューに積んでおけば、
// この後の hideListPopup（フラグ解除）を経てから必ず反映される。
// Ctrl+クリック・Ctrl+Enter で一覧を開いたままにした場合は積んだ分も updateTrayTooltip が捨てるため、
// 一覧を閉じたときの hideListPopup がバッジへ反映する。
// ✨ は起票日時だけで決まるため、既読化では外れない。
static void markIssueRead(int issueId) {
    bool wasUnread;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        wasUnread = g_unreadIds.erase(issueId) != 0;
        g_openedSinceFetch.insert(issueId);
    }
    if (wasUnread && g_hWnd) PostMessage(g_hWnd, WM_UPDATE_TOOLTIP, 0, 0);
}

// WM_COMMAND ディスパッチ
// 右クリックメニューの選択（IDM_*）を処理する。（一覧の行操作は listWndProc が直接扱う）
static void handleTrayCommand(UINT id) {
    if (id == IDM_UPDATE_NOW) {
        if (isDisabled()) return;  // メニュー非活性と揃えた二重ガード
        // 明示のユーザ操作のため、休止時間帯・クールダウンを無視して直ちに再取得する
        g_manualPoll.store(true);
        return;
    }
    if (id >= IDM_SORT_UPDATED && id <= IDM_SORT_PRIORITY_DUE) {
        // ラジオ項目の id は ListSort の値と連番で対応する
        g_listSort.store(static_cast<int>(id - IDM_SORT_UPDATED));
        writeRegDword(REG_LIST_SORT, id - IDM_SORT_UPDATED);
        // 並べ替えで list_limit の窓に入る行が入れ替わり未読件数が変わるため、
        // 他のフィルタ系トグルと同じくバッジを即時更新する。（一覧は次に開いた時点で組み直される）
        if (g_hWnd) PostMessage(g_hWnd, WM_UPDATE_TOOLTIP, 0, 0);
        return;
    }
    if (id == IDM_EXIT) {
        g_shutdownRequested = true;
        PostQuitMessage(0);
        return;
    }
    if (id == IDM_ASSIGNED_TO_ME) {
        g_assignedToMeOnly.store(!g_assignedToMeOnly.load());
        writeRegDword(REG_ASSIGNED_TO_ME, g_assignedToMeOnly.load() ? 1u : 0u);
        // 未読は消さない。未読件数は一覧に出る行から数えるため、切り替えても件数と
        // 一覧の太字は食い違わない。（表示条件を変えただけで読んだことにはならない）
        // 一覧は次に開いた時点で g_issues から組み直されるが、バッジは即時に更新する。
        // 取得済みの全件を保持しているため再ポーリングは不要。
        if (g_hWnd) PostMessage(g_hWnd, WM_UPDATE_TOOLTIP, 0, 0);
        return;
    }
    if (id == IDM_MUTE_OWN_CHANGES) {
        g_muteOwnChanges.store(!g_muteOwnChanges.load());
        writeRegDword(REG_MUTE_OWN_CHANGES, g_muteOwnChanges.load() ? 1u : 0u);
        // 切り替えた時点では一覧・バッジは変わらない。
        // 表示側の再計算も再ポーリングも不要。次回ポーリング以降の通知と未読の記録に効く。
        return;
    }
    if (id == IDM_EXCLUDE_NO_VERSION) {
        g_excludeNoVersion.store(!g_excludeNoVersion.load());
        writeRegDword(REG_EXCLUDE_NO_VERSION, g_excludeNoVersion.load() ? 1u : 0u);
        // 担当者フィルタと同じ扱い。未読は消さず、バッジは即時更新、再ポーリングは不要
        if (g_hWnd) PostMessage(g_hWnd, WM_UPDATE_TOOLTIP, 0, 0);
        return;
    }
    if (id == IDM_EXCLUDE_HIDDEN) {
        g_excludeHidden.store(!g_excludeHidden.load());
        writeRegDword(REG_EXCLUDE_HIDDEN, g_excludeHidden.load() ? 1u : 0u);
        // 件数・未読・通知はトグルと無関係に常に非表示チケットを除外しているため変化しない。
        // （非表示行は list_limit の予算外で、切り替えても通常行の窓は動かない）
        // 一覧は次に開いた時点で組み直されるが、経路は他のフィルタ系トグルと揃えておく
        if (g_hWnd) PostMessage(g_hWnd, WM_UPDATE_TOOLTIP, 0, 0);
        return;
    }
    if (id == IDM_SOUND_ENABLED) {
        g_soundEnabled.store(!g_soundEnabled.load());
        writeRegDword(REG_SOUND_ENABLED, g_soundEnabled.load() ? 1u : 0u);
        return;
    }
    if (id == IDM_MUTE_IN_MEETING) {
        // 音声通知 OFF 中はグレーアウト項目への誤クリックを無視する
        if (g_soundEnabled.load()) {
            g_muteInMeeting.store(!g_muteInMeeting.load());
            writeRegDword(REG_MUTE_IN_MEETING, g_muteInMeeting.load() ? 1u : 0u);
        }
        return;
    }
    if (id == IDM_HOVER_POPUP) {
        // ホバー発火のゲート 2 箇所（trayWndProc の NIN_POPUPOPEN のアーム条件と
        // handleTrayHover の先頭ガード）に効く。KillTimer は投函済み WM_TIMER を
        // 除去しないが、遅れて発火しても先頭ガードが止めるため OFF は直ちに効く。
        g_hoverPopupEnabled.store(!g_hoverPopupEnabled.load());
        writeRegDword(REG_HOVER_POPUP, g_hoverPopupEnabled.load() ? 1u : 0u);
        return;
    }
    if (id == IDM_STARTUP) {
        if (isStartupRegistered()) unregisterStartup();
        else                       registerStartup();
        return;
    }
    if (id == IDM_OPEN_GUIDE) {
        ShellExecuteW(nullptr, L"open", GUIDE_URL, nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (id == IDM_OPEN_GITHUB) {
        const wchar_t* url = g_updateAvailable.load() ? GITHUB_RELEASES_URL : GITHUB_URL;
        ShellExecuteW(nullptr, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (id == IDM_OPEN_QUERY) {
        // Redmine の代表画面（queryUrl）をブラウザで開く。
        // 無効モード中は一覧が開けず本来到達しないが、url が isHttpUrl 未検証のまま
        // ShellExecuteW へ渡る経路を将来にわたり残さないための直接ガード
        if (isDisabled()) return;
        std::wstring url = queryUrl(g_currentConfig);
        ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (id == IDM_OPEN_CONFIG) {
        // 設定ファイルを OS デフォルトのエディタで開く。（変更反映には再起動が必要）
        // 実質的な設定（接続情報）は local 側にあるため、存在すれば local を優先して開く
        std::wstring localToml = getExeDir() + L"\\" + CONFIG_LOCAL_FILENAME;
        std::wstring toml = PathFileExistsW(localToml.c_str())
            ? localToml : getExeDir() + L"\\" + CONFIG_FILENAME;
        ShellExecuteW(nullptr, L"open", toml.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (id == IDM_OPEN_LOG) {
        auto target = getCurrentLogTarget();
        if (!target.empty())
            ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
}

// 縮小フォントの取得
// src と同じフェイス・ウェイトで、高さを pct% にしたフォントを返す。pct が 100 なら src をそのまま返す。
// 生成したフォントは (src, pct) ごとにキャッシュし、g_hMenuFont と同じくプロセス終了まで保持する。
// 百分率は list_format の解析結果で有限個のため、キャッシュは増え続けない。
// 生成に失敗したら src を返す。（サイズ指定だけが効かず、一覧の表示は続く）
// 呼び出しはトレイの WndProc スレッドだけのため、ロックは要らない。
static HFONT scaledFont(HFONT src, int pct) {
    if (pct == 100) return src;
    static std::map<std::pair<HFONT, int>, HFONT> cache;
    auto key = std::make_pair(src, pct);
    if (auto it = cache.find(key); it != cache.end()) return it->second;
    LOGFONTW lf = {};
    if (!GetObjectW(src, sizeof(lf), &lf) || lf.lfHeight == 0) return src;
    lf.lfHeight = MulDiv(lf.lfHeight, pct, 100);
    lf.lfWidth  = MulDiv(lf.lfWidth, pct, 100);
    HFONT f = CreateFontIndirectW(&lf);
    if (!f) {
        writeLog("list font: scaled font creation failed (" + std::to_string(pct) + "%)");
        return src;
    }
    cache.emplace(key, f);
    return f;
}

// ラベルを色範囲の境界でセグメントに分けて走査し、総幅を返す
//
// 範囲ごとにフォントを切り替えるため、幅は各セグメントの合算になる。計測と描画で同じ走査を
// 通すことが要点で、片方だけ「ラベル全体を 1 回計測」に戻すと行幅・取消線と実描画幅が食い違う。
// セグメント境界は空白位置に来ることが多いが、期限切れの件名のように本文中で分かれる場合もある。
// 分割による字形整形の差は数 px にとどまるため受容する。
// 範囲の sizePct が 100 未満なら縮小フォントで描き、ベースラインを基準フォントに揃える。
// サイズ 100 のセグメントは従来どおり DT_VCENTER の中央配置のまま。
// 先頭のセグメント（既定の書式では番号）は、半角数字をすべて 0 とみなした幅だけ進める。
// 太字の「1」だけ幅の狭いフォント（Yu Gothic UI）でも、後ろの要素の位置を全行で揃えるため。
// textRect が nullptr なら描画せず幅だけを返す。（measureIssueRow 用）
// 範囲の invisible が true なら、その範囲は描かずに幅だけ進める。（計測と描画で幅が一致する）
// uniformColor=true は範囲の色を無視して textColor 一色で描く。要求元はホット行と非表示行の
// 両方だ。（ハイライト背景上の赤は読みにくい。ウェイトは幅が変わるためホット行でも維持する）
// 非表示行は「見なくて良い」ことを示すグレー一色を範囲色より優先する。
static int walkIssueLabel(HDC hdc, const IssueItem& item, const RECT* textRect,
                          COLORREF textColor, HFONT baseFont, HFONT emphFont,
                          bool uniformColor) {
    // DT_NOPREFIX がないと件名中の & がニーモニック指定として食われ、次の文字に下線が付く
    // （幅は & を 1 文字として計測するため、描画幅とのずれで取消線も伸び過ぎる）
    constexpr UINT DT_ROW = DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX;
    const wchar_t* base = item.label.c_str();
    int x = 0;
    // 縮小セグメントのベースラインを基準フォントに合わせるため、基準の縦寸法を先に得る
    TEXTMETRICW baseTm = {};
    SelectObject(hdc, baseFont);
    GetTextMetricsW(hdc, &baseTm);
    auto segment = [&](size_t from, size_t to, COLORREF color, HFONT font, int sizePct, bool visible) {
        // 範囲の指定を信用せずラベル長で丸める。（境界外読み取りと位置の巻き戻りを防ぐ）
        to = (std::min)(to, item.label.size());
        if (from >= to) return;
        font = scaledFont(font, sizePct);
        SelectObject(hdc, font);
        int len = static_cast<int>(to - from);
        std::wstring widthText = item.label.substr(from, to - from);
        auto isHalfDigit = [](wchar_t c) { return c >= L'0' && c <= L'9'; };
        if (from == 0) std::replace_if(widthText.begin(), widthText.end(), isHalfDigit, L'0');
        SIZE sz = {};
        GetTextExtentPoint32W(hdc, widthText.c_str(), len, &sz);
        if (textRect && visible) {
            RECT seg = *textRect;
            seg.left += x;
            if (sizePct != 100) {
                // DT_VCENTER は字面の枠を行の中央に置くため、小さいフォントは基準より文字の下端が上がる。
                // 両者のベースライン（中央配置時の枠上端＋アセント）の差だけ下げて揃える
                TEXTMETRICW tm = {};
                GetTextMetricsW(hdc, &tm);
                int dy = (baseTm.tmAscent - baseTm.tmHeight / 2) - (tm.tmAscent - tm.tmHeight / 2);
                seg.top    += dy;
                seg.bottom += dy;
            }
            SetTextColor(hdc, uniformColor ? textColor : color);
            DrawTextW(hdc, base + from, len, &seg, DT_ROW);
        }
        x += sz.cx;
    };
    size_t done = 0;
    for (const auto& r : item.ranges) {
        segment(done, r.offset, textColor, baseFont, 100, true);
        segment(r.offset, r.offset + r.len,
                r.keepColor ? textColor : r.color, r.bold ? emphFont : baseFont, r.sizePct, !r.invisible);
        done = r.offset + r.len;
    }
    segment(done, item.label.size(), textColor, baseFont, 100, true);
    return x;
}

// 一覧行を行全体太字で描くかを返す
// 未読行と期日ありの行を太字にする。未読は「まだ読んでいない」、期日ありは「期日が迫りうる」を
// 示し、どちらも目を止めるべき行として同じ強調にまとめる。
// 非表示行はグレー＋取消線の参考行なので、期日があっても太字にしない。（未読は buildListRows と
// setIssueState が非表示中は false に落とすため、ここでは hasDue 側だけ hidden を見る）
static bool issueRowBold(const IssueItem& item) {
    return item.unread || (item.hasDue && !item.hidden);
}

// 一覧行の背景色
// 優先順は hot（ハイライト色）→ 検索一致 → 高優先度の強調。
// 検索一致は探している行を示すため、非表示行・クローズ済み行でも着色する。
// 高優先度の強調は、非表示行とクローズ済み行が対応不要の行のため付けない。
static COLORREF issueRowBackground(const IssueItem& item, bool hot) {
    if (hot) return GetSysColor(COLOR_HIGHLIGHT);
    const COLORREF menu = GetSysColor(COLOR_MENU);
    auto tint = [menu](COLORREF color, int pct) {
        auto mix = [pct](int base, int c) { return (base * (100 - pct) + c * pct) / 100; };
        return RGB(mix(GetRValue(menu), GetRValue(color)),
                   mix(GetGValue(menu), GetGValue(color)),
                   mix(GetBValue(menu), GetBValue(color)));
    };
    if (item.searchHit) return tint(SEARCH_ROW_TINT, SEARCH_ROW_TINT_PCT);
    if (item.hidden || item.closed) return menu;
    switch (item.priorityHighlight) {
        case PriorityHighlight::Top:    return tint(PRIORITY_ROW_TINT, PRIORITY_ROW_TINT_TOP);
        case PriorityHighlight::Second: return tint(PRIORITY_ROW_TINT, PRIORITY_ROW_TINT_SECOND);
        case PriorityHighlight::None:   break;
    }
    return menu;
}

// 一覧行のラベルに使うフォントの組を返す
// 太字行は行全体が太字のため、部分強調にはそれ以上のウェイトが無い。太字のまま据え置く。
static void issueLabelFonts(bool bold, HFONT& baseFont, HFONT& emphFont) {
    baseFont = bold ? g_hMenuFontBold : g_hMenuFont;
    emphFont = bold ? g_hMenuFontBold : g_hMenuFontSemiBold;
}

// 一覧行のサイズ計算
// ラベル幅は描画と同じ走査を太字フォントで行って求める。（走査を別経路にすると行幅が
// 実描画幅と食い違う。取消線の長さは drawIssueRow が描画時の走査で求めるため、ここの
// フォント選択には依存しない）
// 幅にはピンマーカー列（全行で同幅）と左 4px・右 16px のパディングを含める。
static SIZE measureIssueRow(HDC hdc, const IssueItem& item) {
    HFONT old = static_cast<HFONT>(SelectObject(hdc, g_hMenuFont));
    HFONT baseFont = nullptr, emphFont = nullptr;
    // 幅は常に太字で測る。右クリックの状態遷移（非表示 → 通常）で細字から太字に変わっても
    // ウィンドウ幅を超えないようにするため。（当該行だけを再描画する設計を保ち、組み直しで
    // 並びが変わるのを避ける。細字行の右に太字との差分の余白が付くが数 px で見た目に出ない）
    issueLabelFonts(true, baseFont, emphFont);
    SIZE sz = {};
    sz.cx = walkIssueLabel(hdc, item, nullptr, 0, baseFont, emphFont, false);
    // 行の高さはフォント由来でセグメント分割に依存しないため、metrics から直接得る
    SelectObject(hdc, baseFont);
    TEXTMETRICW tm = {};
    GetTextMetricsW(hdc, &tm);
    sz.cy = tm.tmHeight;
    // ピンマーカー列は全行で同幅を保つため、常に通常フォントで測る
    SelectObject(hdc, g_hMenuFont);
    // ピンマーカー列の幅（ピン有無で行幅が変わらないよう全行に確保する）
    // 実描画は D2D だが幅計測は GDI に一本化する。フォールバック先の Segoe UI Emoji と em
    // サイズが GDI・DirectWrite で同一のため送り幅は一致し、末尾スペース分が丸め差を吸収する。
    // ここを DWrite 計測に替えると、GDI フォールバック時に行幅と描画幅が食い違う。
    SIZE markSz = {};
    GetTextExtentPoint32W(hdc, PIN_MARK, static_cast<int>(wcslen(PIN_MARK)), &markSz);
    SelectObject(hdc, old);
    // パディングは左 4px + 右 16px。（左はピンマーカー列が続くため控えめにする）
    sz.cx += markSz.cx + 20;
    sz.cy += 6;
    return sz;
}

// 一覧行の描画
// 背景色は issueRowBackground（hot・検索一致・高優先度の強調）で決め、テキスト色は hot に応じて切り替える。closed または hidden
// フラグが立つ項目には DrawTextW 後に 2px の取消線を手動で重ね描画する。
// （非表示はグレー一色だけでは通常行との差が分かりにくいため、取消線で「除外済」を示す）
// IssueLabel::ranges に色付け範囲がある行は、範囲ごとに文字色を変えて分割描画する。
// hidden フラグが立つ項目は非活性の慣例に合わせて全体を COLOR_GRAYTEXT 一色で描く。
// （期日超過などの範囲色より優先する）ホット時はハイライト背景に GRAYTEXT が沈んで
// 読めないため、GRAYTEXT と HIGHLIGHTTEXT の中間色へ明度を上げる。（非活性感は保つ）
static void drawIssueRow(HDC hdc, const RECT& rcItem, const IssueItem& item, bool hot) {
    const COLORREF bgColor = issueRowBackground(item, hot);
    HBRUSH hBgBrush = CreateSolidBrush(bgColor);
    FillRect(hdc, &rcItem, hBgBrush);
    DeleteObject(hBgBrush);

    RECT textRect  = rcItem;
    textRect.left += 4;  // 左パディング（measureIssueRow の確保幅と揃える）
    SetBkMode(hdc, TRANSPARENT);
    COLORREF textColor;
    if (item.hidden) {
        textColor = GetSysColor(COLOR_GRAYTEXT);
        if (hot) {
            // ハイライト背景上でも読めるよう HIGHLIGHTTEXT と 1:1 で混色する。
            // 固定色でなくシステム色から作ることでテーマ（ダーク・ハイコントラスト）に追随する
            COLORREF hi = GetSysColor(COLOR_HIGHLIGHTTEXT);
            textColor = RGB((GetRValue(textColor) + GetRValue(hi)) / 2,
                            (GetGValue(textColor) + GetGValue(hi)) / 2,
                            (GetBValue(textColor) + GetBValue(hi)) / 2);
        }
    }
    else {
        textColor = GetSysColor(hot ? COLOR_HIGHLIGHTTEXT : COLOR_MENUTEXT);
    }
    SetTextColor(hdc, textColor);
    HFONT oldFont = static_cast<HFONT>(SelectObject(hdc, g_hMenuFont));
    // ピンマーカー列（measureIssueRow と同じ幅を全行に確保し、ピン留め行のみ 📌 を描く）
    SIZE markSz = {};
    GetTextExtentPoint32W(hdc, PIN_MARK, static_cast<int>(wcslen(PIN_MARK)), &markSz);
    if (item.pinned) {
        // マーカー列だけ Direct2D で描いてカラー絵文字にする。列幅は GDI 計測値のまま使い、
        // 行幅・インデント・取消線の座標計算（measureIssueRow と共有）を変えない。
        RECT markRect  = textRect;
        markRect.right = markRect.left + markSz.cx;
        if (!drawPinMarkColor(hdc, markRect, bgColor, textColor)) {
            // D2D が使えない環境では従来どおり GDI で単色の 📌 を描く
            DrawTextW(hdc, PIN_MARK, -1, &textRect,
                DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        }
    }
    textRect.left += markSz.cx;
    // ラベルは色範囲ごとにフォントと色を切り替えて描く。（ピンマーカー列の幅は通常フォント基準）
    // 走査を measureIssueRow と共有するため、描画幅は計測した行幅を超えない。
    // （一覧の幅は作業領域までに抑えるため、行幅がそれを超える行の末尾は窓の端で切れる。showListPopup）
    HFONT baseFont = nullptr, emphFont = nullptr;
    issueLabelFonts(issueRowBold(item), baseFont, emphFont);
    int labelWidth = walkIssueLabel(hdc, item, &textRect, textColor,
                                   baseFont, emphFont, hot || item.hidden);
    if (item.closed || item.hidden) {
        constexpr int STRIKE_THICKNESS = 2;
        // 中央から 1px だけ下寄せにして視認性を上げる
        constexpr int STRIKE_Y_OFFSET  = 1;
        // テキスト左端より 3px、右端より 4px 外側まで線を伸ばす
        constexpr int STRIKE_MARGIN_LEFT  = 3;
        constexpr int STRIKE_MARGIN_RIGHT = 4;
        int lineY = (textRect.top + textRect.bottom) / 2 + STRIKE_Y_OFFSET;
        RECT strikeRect = {
            textRect.left - STRIKE_MARGIN_LEFT,
            lineY - STRIKE_THICKNESS / 2,
            textRect.left + labelWidth + STRIKE_MARGIN_RIGHT,
            lineY - STRIKE_THICKNESS / 2 + STRIKE_THICKNESS
        };
        HBRUSH hLineBrush = CreateSolidBrush(textColor);
        FillRect(hdc, &strikeRect, hLineBrush);
        DeleteObject(hLineBrush);
    }
    SelectObject(hdc, oldFont);
}

// ==================== 一覧の登録欄 ====================
// 登録先の確定時に一覧の末尾へ置く「件名 Edit・優先度コンボ・期日 DTP・登録ボタン・説明トグル・説明 Edit」の簡易チケット登録。
// 登録先は register_project の明示値、未設定ならログイン名と同じ識別子の実在プロジェクト。
// 送信は POST /issues.json で、担当は自分、トラッカー・ステータスはプロジェクト既定に任せる。
// 優先度は g_priorities（取得済みのとき）から選び、既定は is_default の項目。未取得の間はコンボを隠して
// priority_id を送らず Redmine の既定に任せる。（接続不可でも登録操作は止めない）
// 送信は専用スレッド（registerIssueThreadFunc）で行い、完了を WM_REGISTER_DONE でメインへ返す。
// 説明は任意で、トグルで開閉する。閉じていても入力があれば送る。新規表示では入力の有無でトグルを合わせ、
// 登録成功で消して閉じる。（状態の永続化はしない）

// 件名の最小文字数（前後の空白を除いた文字数。空白だけ・短すぎる件名の誤登録を防ぐ）
static constexpr size_t REG_SUBJECT_MIN_CHARS = 3;
// 件名の最大文字数（Redmine の subject の上限。Edit の入力上限に使う）
static constexpr int    REG_SUBJECT_MAX_CHARS = 255;
// 登録欄の余白（行の上下と、コントロール同士・左右端の間隔。px）
static constexpr int    REG_PAD = 4;
// 件名欄の最小幅（px。一覧の幅がこれより狭いときは一覧側を広げる）
static constexpr int    REG_EDIT_MIN_WIDTH = 240;
// 説明欄の行数（表示時の高さ＝文字高 × 行数 + 枠。超える分は縦スクロール）
static constexpr int    REG_DESC_ROWS = 4;
// 説明欄の最大文字数（Edit の入力上限。Redmine の description は text 型で実質上限がないため UI 側で制限する）
static constexpr int    REG_DESC_MAX_CHARS = 65535;
// 説明トグルの表示記号（閉＝下向きで「下に開く」、開＝上向きで「畳む」）
// 文字で「説明」と書くより登録ボタンと並べたときに主張が弱く、開閉の向きも伝わるため記号にした。
// 小三角はドロップダウンや折りたたみの表示として見慣れた形のため選んだ。
static constexpr wchar_t REG_DESC_MARK_CLOSED[] = L"▾";
static constexpr wchar_t REG_DESC_MARK_OPEN[]   = L"▴";

// 入力文字列の前後から空白（全角空白を含む）を除去する
// 登録欄の件名・説明のほか、終了ダイアログのコメント、ショートカットキーの書式、検索語にも使う。
static std::wstring trimText(const std::wstring& s) {
    static constexpr wchar_t SPACES[] = L" \t\r\n　";
    const size_t b = s.find_first_not_of(SPACES);
    if (b == std::wstring::npos) return {};
    const size_t e = s.find_last_not_of(SPACES);
    return s.substr(b, e - b + 1);
}

// 登録欄の件名が登録可能か（trim 済みの件名が REG_SUBJECT_MIN_CHARS 文字以上）
// 文字数はサロゲートペアを 1 文字と数える。（低位サロゲートを数えない）
static bool isRegisterSubjectValid(const std::wstring& trimmed) {
    size_t chars = 0;
    for (wchar_t c : trimmed) {
        if (c < 0xDC00 || c > 0xDFFF) ++chars;
    }
    return chars >= REG_SUBJECT_MIN_CHARS;
}

// JSON 文字列値のエスケープ（UTF-8 の入力をそのまま通し、" \ と制御文字だけを変換する）
static std::string jsonEscape(const std::string& utf8) {
    std::string out;
    out.reserve(utf8.size());
    for (unsigned char c : utf8) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b";  break;
        case '\f': out += "\\f";  break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (c < 0x20) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            }
            else {
                out += static_cast<char>(c);
            }
        }
    }
    return out;
}

// YYYYMMDD の整数を Redmine の日付形式 "YYYY-MM-DD" へ変換する
static std::string ymdToIsoDate(int ymd) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d", ymd / 10000, ymd / 100 % 100, ymd % 100);
    return buf;
}

// チケット作成 API（POST /issues.json）の要求本文
// project は識別子または数値 id の文字列、dueIso は "YYYY-MM-DD"、assigneeId は担当者（自分）の user id。
// priorityId は 0 なら送らない。（優先度一覧が未取得のとき。Redmine の既定に任せる）
// description は trim して空なら送らない。（説明なしのチケットに空文字の説明を持たせない。改行は jsonEscape が通す）
// tracker_id は送らない。（プロジェクトで有効な先頭のトラッカー＝プロジェクト既定に任せる）
static std::string buildIssueCreateBody(const std::wstring& project, const std::wstring& subject,
                                        const std::string& dueIso, int assigneeId, int priorityId,
                                        const std::wstring& description) {
    std::string body = "{\"issue\":{\"project_id\":\"" + jsonEscape(wideToUtf8(project))
        + "\",\"subject\":\"" + jsonEscape(wideToUtf8(subject))
        + "\",\"due_date\":\"" + jsonEscape(dueIso)
        + "\",\"assigned_to_id\":" + std::to_string(assigneeId);
    if (priorityId > 0) body += ",\"priority_id\":" + std::to_string(priorityId);
    const std::wstring desc = trimText(description);
    if (!desc.empty()) body += ",\"description\":\"" + jsonEscape(wideToUtf8(desc)) + "\"";
    return body + "}}";
}

// ログイン名から登録先プロジェクトの識別子を作る（register_project 未設定時の自動判定）
// "@" より前を英小文字にした値。Redmine の識別子の形（英小文字で始まり、英小文字・数字・-・_ のみ）に
// 合わなければ空を返す。（URL へ入れる前に弾き、存在確認の HTTP を打たない）
static std::wstring registerProjectFromLogin(const std::wstring& login) {
    std::wstring id = login.substr(0, login.find(L'@'));
    for (auto& c : id) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    if (id.empty() || id[0] < L'a' || id[0] > L'z') return {};
    for (wchar_t c : id) {
        const bool ok = (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'_';
        if (!ok) return {};
    }
    return id;
}

// 確定した登録先プロジェクト（g_mtx で保護。空 = 登録欄なし）
// register_project の明示値は wmain が起動時に設定し、未設定ならポーリングスレッドが
// ログイン名から自動判定して存在を確かめたときに設定する。
static std::wstring g_registerProject;

// 確定した登録先の取得（空 = 未確定または登録欄なし）
static std::wstring currentRegisterProject() {
    std::lock_guard<std::mutex> lk(g_mtx);
    return g_registerProject;
}

// 登録欄の子コントロール（登録先の確定後に showListPopup が生成する。未生成なら nullptr）
static HWND g_regEdit     = nullptr; // 件名
static HWND g_regPriority = nullptr; // 優先度（ComboBox、ドロップダウンリスト。g_priorities が空の間は非表示）
static HWND g_regDate     = nullptr; // 期日（DateTimePicker）
static HWND g_regButton   = nullptr; // 登録ボタン（id = IDOK。Enter と同じ WM_COMMAND 経路にする）
static HWND g_regDescToggle = nullptr; // 説明欄の開閉トグル（BS_AUTOCHECKBOX | BS_PUSHLIKE。押下＝表示。表示状態の唯一の根拠）
static HWND g_regDesc       = nullptr; // 説明（複数行 Edit。閉じている間は非表示だが入力内容は保持して送る）
static constexpr int IDC_REG_EDIT     = 101;
static constexpr int IDC_REG_DATE     = 102;
static constexpr int IDC_REG_PRIORITY = 103;
static constexpr int IDC_REG_DESC_TOGGLE = 104;
static constexpr int IDC_REG_DESC        = 105;
static constexpr UINT_PTR REG_DESC_SUBCLASS_ID = 1;  // 説明欄のサブクラス識別子（SetWindowSubclass）
// 優先度コンボに入れた優先度 id（表示順。空 = 未投入で非表示）。g_priorities との差分検知と、
// 選択項目から id を引くのに使う。（メインスレッド専用）
static std::vector<int> g_regPriorityIds;
static bool g_registerBusy = false;  // 登録要求の送信中（メインスレッド専用。完了通知で戻す）
// 登録要求の送信スレッド。WM_REGISTER_DONE を投函し得るため、wmain の終了処理で
// DestroyWindow より前に join する。（joinable のまま静的破棄すると std::terminate になる）
static std::thread g_registerThread;

// 期日を JST の当日に戻す（登録欄の既定値）
static void resetRegisterDate() {
    if (!g_regDate) return;
    SYSTEMTIME st = ymdToSystemTime(todayJstYmd());
    DateTime_SetSystemtime(g_regDate, GDT_VALID, &st);
}

// 優先度コンボの選択を既定（is_default の項目。無ければ先頭）に戻す
static void resetRegisterPriority() {
    if (!g_regPriority || g_regPriorityIds.empty()) return;
    std::vector<PriorityEntry> list;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        list = g_priorities;
    }
    int sel = 0;
    for (size_t i = 0; i < list.size() && i < g_regPriorityIds.size(); ++i) {
        if (list[i].isDefault) { sel = static_cast<int>(i); break; }
    }
    SendMessageW(g_regPriority, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
}

// 優先度コンボの選択肢を g_priorities に合わせる（showListPopup が表示のたびに呼ぶ）
// 戻り値は優先度コンボを表示するか（= 一覧を取得済みか）。未取得なら隠す。
// id の並びが前回と同じなら選択を保ち、違えば入れ直して既定を選ぶ。（表示中の組み直しで選択を失わない）
static bool syncRegisterPriorities() {
    if (!g_regPriority) return false;
    std::vector<PriorityEntry> list;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        list = g_priorities;
    }
    if (list.empty()) {
        ShowWindow(g_regPriority, SW_HIDE);
        return false;
    }
    std::vector<int> ids;
    for (const auto& e : list) ids.push_back(e.id);
    if (ids != g_regPriorityIds) {
        SendMessageW(g_regPriority, CB_RESETCONTENT, 0, 0);
        for (const auto& e : list) {
            SendMessageW(g_regPriority, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(toWide(e.name).c_str()));
        }
        g_regPriorityIds = std::move(ids);
        resetRegisterPriority();
    }
    ShowWindow(g_regPriority, SW_SHOW);
    return true;
}

// 説明欄を表示中か（トグルの押下状態。未生成は非表示）
static bool isRegisterDescShown() {
    return g_regDescToggle && SendMessageW(g_regDescToggle, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

// 優先度コンボの選択項目の優先度 id（非表示・未選択は 0 = 送らない）
static int getRegisterPriorityId() {
    if (!g_regPriority || g_regPriorityIds.empty() || !IsWindowVisible(g_regPriority)) return 0;
    const LRESULT sel = SendMessageW(g_regPriority, CB_GETCURSEL, 0, 0);
    if (sel == CB_ERR || sel < 0 || static_cast<size_t>(sel) >= g_regPriorityIds.size()) return 0;
    return g_regPriorityIds[static_cast<size_t>(sel)];
}

// 子コントロールの文字列全体を取得する（件名・説明の Edit で共用）
static std::wstring getControlText(HWND h) {
    const int len = GetWindowTextLengthW(h);
    std::wstring s(static_cast<size_t>(len) + 1, L'\0');
    const int got = GetWindowTextW(h, s.data(), len + 1);
    s.resize(static_cast<size_t>((std::max)(got, 0)));
    return s;
}

// 件名欄の入力を trim して返す
static std::wstring getRegisterSubject() {
    return g_regEdit ? trimText(getControlText(g_regEdit)) : std::wstring{};
}

// 説明欄の入力をそのまま返す（trim と空の省略は buildIssueCreateBody が行う。未生成なら空）
static std::wstring getRegisterDescription() {
    return g_regDesc ? getControlText(g_regDesc) : std::wstring{};
}

// 登録欄の有効・無効を状態に合わせる
// 送信中は全体を無効にする。（成功時に入力をクリアするため、送信中の編集を受け付けない）
// 登録ボタンは件名が有効なときだけ有効にする。
static void updateRegisterControls() {
    if (!g_regEdit) return;
    EnableWindow(g_regEdit, !g_registerBusy);
    EnableWindow(g_regPriority, !g_registerBusy);
    EnableWindow(g_regDate, !g_registerBusy);
    EnableWindow(g_regDescToggle, !g_registerBusy);
    EnableWindow(g_regDesc, !g_registerBusy);
    EnableWindow(g_regButton, !g_registerBusy && isRegisterSubjectValid(getRegisterSubject()));
}

// Redmine の検証エラー応答（422）の errors[] を「／」で連結する（解析できない・空なら空文字）
static std::wstring joinRedmineErrors(const std::string& resp) {
    std::wstring msg;
    try {
        auto obj = winrt::Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(resp));
        for (auto e : obj.GetNamedArray(L"errors")) {
            if (!msg.empty()) msg += L"／";
            msg += e.GetString().c_str();
        }
    }
    catch (...) {
        return {};
    }
    return msg;
}

// 登録・更新の応答を得られず、要求が反映済みの可能性があるか
// 502 と 504 は中継サーバーが Redmine の応答を受け取れなかったことを示し、Redmine 側では処理が済んでいる場合がある。
static bool isNoResponse(DWORD status) {
    return status == 0 || status == HTTP_STATUS_BAD_GATEWAY || status == HTTP_STATUS_GATEWAY_TIMEOUT;
}

// 送信失敗の Toast 本文（登録と更新で共通。403・404・422 の既定文言だけが操作ごとに違う）
// 422 は Redmine の検証エラー文言をそのまま示し、取れなければ unprocessable を使う。
static std::wstring describeHttpError(DWORD status, const std::string& resp,
                                      const wchar_t* forbidden, const wchar_t* notFound,
                                      const wchar_t* unprocessable) {
    if (isNoResponse(status))
        return L"Redmine から応答がありません。反映済みの場合があるため、Redmine で確かめてから操作し直してください";
    switch (status) {
    case 403: return forbidden;
    case 404: return notFound;
    case 422:
        if (auto msg = joinRedmineErrors(resp); !msg.empty()) return msg;
        return unprocessable;
    default:
        return L"HTTP ステータス " + std::to_wstring(status);
    }
}

// 送信スレッドを起動する（登録と更新で共通）
// 前回分の join → 起動 → busy を立てる。前回分は完了通知の受信後（busy = false）に限って
// 呼ばれるため join は即座に戻る。起動に失敗したらログを残して false を返し、busy は立てない。
template <class F>
static bool startWorkerThread(std::thread& worker, bool& busy, const char* tag, F&& fn) {
    if (worker.joinable()) worker.join();
    try {
        worker = std::thread(std::forward<F>(fn));
    }
    catch (const std::system_error& e) {
        writeLog(std::string(tag) + ": failed to start thread: " + e.what());
        return false;
    }
    busy = true;
    return true;
}

// 登録要求の送信スレッド本体（submitRegistration が 1 回の送信ごとに起動する）
// 成否はログに残し、失敗時は Toast で知らせる。最後に必ず WM_REGISTER_DONE を投函する。
// 応答がないとき（isNoResponse）は登録済みの場合があるため、即時ポーリングで一覧へ反映する。
// 失敗 Toast は showErrorToast を使わない。（ポーリングの接続エラー Toast の 30 分クールダウンと共有させないため）
static void registerIssueThreadFunc(std::string body) {
    WinRtApartment apartment;  // 応答の JSON 解析と Toast のため
    const Config& cfg = g_currentConfig;
    DWORD status = 0;
    const std::string resp = redminePost(cfg.redmineUrl + L"/issues.json", cfg.apiKey, body, &status);
    const bool ok = (status == 201);
    if (ok) {
        int id = 0;
        if (apartment.ok) {
            try {
                auto obj = winrt::Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(resp));
                id = static_cast<int>(obj.GetNamedObject(L"issue").GetNamedNumber(L"id", 0));
            }
            catch (...) {}
        }
        writeLog(id > 0 ? "register: created #" + std::to_string(id) : std::string("register: created"));
    }
    else {
        writeLog("register: failed, status=" + std::to_string(status));
        if (apartment.ok) {
            showToast(L"チケットを登録できません",
                      describeHttpError(status, resp, L"登録先プロジェクトへの登録権限がありません",
                                        L"register_project のプロジェクトが見つかりません",
                                        L"入力内容が受け付けられませんでした"),
                      L"");
        }
    }
    if (isNoResponse(status)) g_reflectPoll.store(true);
    if (g_hWnd) PostMessage(g_hWnd, WM_REGISTER_DONE, ok ? 1 : 0, 0);
}

// 登録ボタン・Enter の処理（メインスレッド）
// 件名が無効・送信中は何もしない。自分の user id が未確定（初回ポーリング前・接続不可）なら
// 担当を決められないため Toast で知らせて送らない。
static void submitRegistration() {
    if (g_registerBusy || !g_regEdit) return;
    const std::wstring subject = getRegisterSubject();
    if (!isRegisterSubjectValid(subject)) return;
    const int me = g_myUserId.load();
    if (me <= 0) {
        showToast(L"チケットを登録できません", L"ユーザ情報を取得できていません。接続を確認してください", L"");
        return;
    }
    SYSTEMTIME st = {};
    if (DateTime_GetSystemtime(g_regDate, &st) != GDT_VALID) return;
    const std::string body = buildIssueCreateBody(currentRegisterProject(), subject,
        ymdToIsoDate(systemTimeToYmd(st)), me, getRegisterPriorityId(),
        getRegisterDescription());
    if (startWorkerThread(g_registerThread, g_registerBusy, "register",
                          [body] { registerIssueThreadFunc(body); }))
        updateRegisterControls();
}

// ==================== 一覧の行メニューからのチケット更新 ====================
// 優先度・期日・終了（close_status_id）を PUT /issues/{id}.json で 1 項目ずつ更新する。
// 送信は専用スレッド（issueUpdateThreadFunc）で行い、完了を WM_ISSUE_UPDATE_DONE でメインへ返す。
// 成功時は g_reflectPoll で即時ポーリングし、一覧の組み直しを更新の応答とする。（成功 Toast は出さない）
// 終了できなくてもコメントが記録された場合と、応答がなく反映の有無が分からない場合は、同じく即時ポーリングで一覧へ反映する。
// 自分の操作による更新は g_muteOwnChanges（既定 ON）が通知を抑止するため、更新で Toast は鳴らない。
// （前回ポーリング以降に未返信の他人の主要変更があったチケットだけは、その変更を知らせる Toast が鳴る）

// チケット更新 API（PUT /issues/{id}.json）の要求本文
// key は issue の属性名、jsonValue は JSON の値表現そのもの。（数値 "3"、文字列 "\"2026-10-12\""、"null"）
// 値の書式を呼び出し側に任せるのは、期日なし（null）と数値・文字列を 1 つの関数で扱うため。
static std::string buildIssueUpdateBody(const char* key, const std::string& jsonValue) {
    return std::string("{\"issue\":{\"") + key + "\":" + jsonValue + "}}";
}

// チケット終了の要求本文（status_id と、コメントがあれば notes を 1 回の PUT で送る）
// notes は trim して空なら送らない。（空コメントの journal を作らない。改行は jsonEscape が通す）
static std::string buildIssueCloseBody(int statusId, const std::wstring& notes) {
    std::string body = "{\"issue\":{\"status_id\":" + std::to_string(statusId);
    const std::wstring trimmed = trimText(notes);
    if (!trimmed.empty()) body += ",\"notes\":\"" + jsonEscape(wideToUtf8(trimmed)) + "\"";
    return body + "}}";
}

// 終了後のステータス照合の結果
enum class StatusVerify { Matched, Mismatched, Unknown };

// チケットを取得し直し、ステータスが expectStatusId になったかを照合する
// 取得に失敗したときと応答の形が想定外のときは Unknown。（確かめようがないため、
// 呼び出し側は更新を成功として扱う）不一致はログに実際の id を残す。
static StatusVerify verifyIssueStatus(const Config& cfg, int issueId, int expectStatusId) {
    auto obj = redmineGetJson(cfg, issueUrl(cfg, issueId) + L".json", "issue update verify");
    const std::string tag = "issue update: #" + std::to_string(issueId);
    if (!obj) {
        writeLog(tag + " status verify skipped (fetch failed)");
        return StatusVerify::Unknown;
    }
    int actual = 0;
    try {
        actual = static_cast<int>(
            obj.GetNamedObject(L"issue").GetNamedObject(L"status").GetNamedNumber(L"id", 0));
    }
    catch (...) {
        writeLog(tag + " status verify skipped (unexpected response)");
        return StatusVerify::Unknown;
    }
    if (actual == expectStatusId) return StatusVerify::Matched;
    writeLog(tag + " status not changed (expected " + std::to_string(expectStatusId)
        + ", actual " + std::to_string(actual) + ")");
    return StatusVerify::Mismatched;
}

// 更新要求の送信スレッド。WM_ISSUE_UPDATE_DONE を投函し得るため、wmain の終了処理で
// DestroyWindow より前に join する。（メインスレッド専用で起動・join する）
static std::thread g_issueUpdateThread;
static bool g_issueUpdateBusy = false;  // 更新要求の送信中（メインスレッド専用。完了通知で戻す）
static std::unordered_map<int, std::wstring> g_unsentCloseNotes;

// 更新要求の送信スレッド本体（startIssueUpdate が 1 回の送信ごとに起動する）
// 成否はログに残し、失敗時は Toast で知らせる。最後に必ず WM_ISSUE_UPDATE_DONE を投函する。
// 失敗 Toast は showErrorToast を使わない。（ポーリングの接続エラー Toast の 30 分クールダウンと共有させないため）
// 終了の要求（expectStatusId が正）が受理されてコメントが記録されたら、完了通知の lParam でチケット id を返す。
// expectStatusId が正なら、更新の成功後にチケットを取得し直し、ステータスがその id になったかを照合する。
// Redmine はワークフローで許可されない遷移・未完了の子チケット・ブロック関連などで選べない status_id を
// エラーにせず黙って捨て、204 を返すため。（ステータスだけの更新では何も変わらないまま成功に見える）
// 照合の取得に失敗したときは確かめようがないため、更新は成功として扱う。
// notesSent は本文に notes を含めたかで、照合不一致の Toast にコメントが記録済みである旨を添える。
// （Redmine は捨てた status_id と同じ PUT の notes を記録するため。再試行でコメントを二重に投稿させない）
// notesSent のときはログに本文を書かず、status_id とコメントの有無だけを書く。（コメントはユーザの自由記述のため）
static void issueUpdateThreadFunc(int issueId, std::string body, int expectStatusId, bool notesSent) {
    WinRtApartment apartment;  // 応答の JSON 解析と Toast のため
    const Config& cfg = g_currentConfig;
    DWORD status = 0;
    const std::string resp = redminePut(issueUrl(cfg, issueId) + L".json", cfg.apiKey, body, &status);
    // Redmine は 204 を返すが、版やプロキシによっては 200 になるため両方を成功とする
    bool ok = (status == 204 || status == 200);
    const int closeAcceptedId = (ok && expectStatusId > 0) ? issueId : 0;
    bool reflect = ok || isNoResponse(status);  // 一覧へ反映すべき変更がサーバーに残り得るか（完了通知で即時ポーリングを求める）
    // notes（ユーザが書いたコメント）はログに残さず、有無だけを書く。（登録が説明文をログに出さないのと揃える）
    const std::string logBody = notesSent
        ? "status_id=" + std::to_string(expectStatusId) + " with notes" : body;
    writeLog("issue update: #" + std::to_string(issueId) + " " + logBody
        + (ok ? " ok" : " failed, status=" + std::to_string(status)));
    std::wstring title = L"チケットを更新できません";
    std::wstring reason;
    if (ok && expectStatusId > 0 && apartment.ok
            && verifyIssueStatus(cfg, issueId, expectStatusId) == StatusVerify::Mismatched) {
        ok = false;
        reflect = notesSent;  // status_id は捨てられても、同じ PUT の notes は記録される
        title  = L"チケットを終了できません";
        reason = L"ステータスが変わりませんでした（ワークフローや、未完了の子チケット・ブロック関連の状態によっては終了できません）。";
        if (notesSent) reason += L"コメントは記録されました。";
    }
    else if (!ok) {
        reason = describeHttpError(status, resp, L"このチケットを更新する権限がありません",
                                   L"チケットが見つかりません", L"変更内容が受け付けられませんでした");
    }
    if (!ok && apartment.ok) showToast(title, L"#" + std::to_wstring(issueId) + L"：" + reason, L"");
    if (g_hWnd) PostMessage(g_hWnd, WM_ISSUE_UPDATE_DONE, reflect ? 1 : 0, closeAcceptedId);
}

// チケット更新の送信を開始する（メインスレッド。送信中は何もしない）
// expectStatusId はステータス更新のときだけ正の id を渡し、送信後の照合に使う。（issueUpdateThreadFunc を参照）
// notesSent は本文に notes を含めたときだけ true を渡す。（issueUpdateThreadFunc を参照）
static void startIssueUpdate(int issueId, const std::string& body, int expectStatusId = 0,
                             bool notesSent = false) {
    if (g_issueUpdateBusy) return;
    startWorkerThread(g_issueUpdateThread, g_issueUpdateBusy, "issue update",
        [issueId, body, expectStatusId, notesSent] {
            issueUpdateThreadFunc(issueId, body, expectStatusId, notesSent);
        });
}

// ==================== 一覧ポップアップウィンドウ ====================
// TrackPopupMenu のモーダルメニューをやめ、フォーカスを奪わない非アクティブの
// 自前ポップアップ（WS_EX_NOACTIVATE）で一覧を表示する。
// 非モーダルのため、フォーカス復元・EndMenu・クローズ直後のクリック猶予といった
// モーダルメニュー時代の補正処理は存在しない。
// チケット行はマウスと、上下キー・Enter・Esc で操作する。（キーは、入力モードでない表示中はホットキーで受ける。
// updateListNavHotkeys。入力モード中の受け口は listWndProc を参照）
// 行の右クリックメニューだけは TrackPopupMenu を使い、表示中は離脱監視を止める。（showRowContextMenu）
// 例外として、次の操作では WS_EX_NOACTIVATE を外して一覧をアクティブ化し、キー入力を受ける。（入力モード）
// 末尾の登録欄（登録先の確定時のみ）か検索欄のクリック・表示中の Ctrl+F（先頭に検索欄を出す。toggleListSearch）・
// 開閉のショートカットキー（toggleListByHotkey）。
// 入力モード中は離脱で閉じず、他アプリへの切り替えで入力モードだけ抜ける。
// 開く：ホバー（OS の NIN_POPUPOPEN 通知から hover_delay_ms 後）または
// アイコン左クリック（NIN_SELECT、即時）、またはショートカットキー（toggleListByHotkey。検索欄へ入力できる状態で開く）。
// 閉じる：アイコンとポップアップ両方からの離脱（IDT_LIST_WATCH が監視。入力モード中と、Ctrl+Enter で
// 行を開いてからカーソルがどちらかに入るまで（g_listKeepOpen）は除く）・
// アイコン左クリックのトグル・行クリックかホット行の Enter でチケットかクエリ画面（フッタ・0 件行）を開いたとき（Ctrl 押下中を除く）・
// 検索モードでないときの Esc・表示中のショートカットキー・入力モード中の Alt+F4・
// トレイの右クリックメニューの表示・無効モードへの遷移。（検索モード中の Esc は検索の解除）
// 起点によらず同一ルール。
// 例外として、ホバー自動表示から hover_click_guard_ms 以内のアイコン左クリックは無視する。
// 行メニューと終了の確認ダイアログの表示中は、アイコンの左クリックとホバー、開閉のショートカットキーを無視する。
// トレイの右クリックメニューの表示中は、ホバーと開閉のショートカットキーを無視する。
// （詳細は handleTrayLeftClick・handleTrayHover・toggleListByHotkey を参照）

// 一覧ポップアップのウィンドウクラス名
static constexpr wchar_t LIST_WND_CLASS[] = L"redntfy_list";

// 一覧ポップアップのウィンドウスタイル（CreateWindowExW と AdjustWindowRectEx で共有する）
// 3 箇所で食い違うと枠サイズと実ウィンドウのレイアウトがずれるため 1 箇所に集約する。
// WS_POPUP | WS_BORDER：メニュー相当の枠付きポップアップ。
// WS_CLIPCHILDREN：全面描画（WM_PAINT の BitBlt）が登録欄の子コントロールを上書きしない。
// WS_EX_NOACTIVATE：表示・クリックでもフォアグラウンドを奪わない。（本ウィンドウの核。
// 入力モードの間だけ外す）
// WS_EX_TOOLWINDOW：タスクバー・Alt+Tab に出さない。
// WS_EX_TOPMOST：タスクバー近傍でも手前に出す。
static constexpr DWORD LIST_WND_STYLE   = WS_POPUP | WS_BORDER | WS_CLIPCHILDREN;
static constexpr DWORD LIST_WND_EXSTYLE = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;

// 一覧の行種別と配置（クライアント座標）。表示のたびに構築する
// Register は末尾の登録欄、Search は先頭の検索欄。（どちらも描画とクリックは子コントロールが担い、行としてはヒットしない）
enum class ListRowKind { Issue, Separator, Footer, Empty, Register, Search };
struct ListRowLayout {
    ListRowKind kind;
    int         top;
    int         height;
    size_t      index;  // Issue のとき g_issueItems のインデックス（他種別は未使用の 0）
};
static HWND g_listWnd = nullptr;                 // 初回表示時に生成して以降使い回す
static std::vector<ListRowLayout> g_listLayout;  // トレイ WndProc スレッド専用
static std::wstring g_listFooterText;            // フッタ行の文言（0 件時は未使用）
static int g_listHotRow = -1;                    // ホット行（g_listLayout の添字。-1 = なし）
static POINT g_listAnchor = {};                  // 表示位置の基準（新規表示時のカーソル座標。組み直しで再利用）
static bool  g_listInOverflow = false;           // 新規表示時にアイコンがフライアウト内にあったか（組み直しで再利用）
static RECT  g_listOverflowRect = {};            // そのときのフライアウト矩形
static bool  g_listInputMode = false;            // 入力モード（登録欄・検索欄のクリック、Ctrl+F、開閉のショートカットキーで一覧をアクティブ化している間）
// 一覧の検索（Ctrl+F）
// 一覧は非アクティブでキーが届かないため、Ctrl+F は表示中だけトレイウィンドウのホットキーとして登録する。
// （表示中は前面アプリの Ctrl+F より優先する。登録は showListPopup の新規表示時、解除は hideListPopup）
static constexpr int HOTKEY_ID_SEARCH = 1;
static constexpr int IDC_SEARCH_EDIT  = 106;
// 検索欄の最小幅（px。0 件表示など一覧が狭いときに入力欄が潰れないようにする）
static constexpr int SEARCH_EDIT_MIN_WIDTH = 240;
static HWND g_searchEdit   = nullptr;  // 検索欄（初めて検索を開いたときに生成し、以降は使い回す。未生成なら nullptr）
static bool g_searchActive = false;    // 検索欄を表示中＝検索モード（Ctrl+F のトグルで切り替え、開閉のショートカットキーで開くと true、Esc と一覧のクローズで false）
// 検索の解除（Ctrl+F・Esc）でフォアグラウンドを返す先（検索を開いた時点の前面窓。検索欄などのクリックで
// 入力を再開したときは、その時点の前面窓に更新する）
// nullptr は開いた時点で入力モードだったことを示し、解除後も入力モードに留まる。
static HWND g_searchReturnFg = nullptr;
// ショートカットキー（toggleListByHotkey）で開いた一覧か（hideListPopup で false に戻す）
// カーソルが一覧から離れているため、検索を解除しても一覧はアクティブのまま残し、一覧自体が上下キー・Enter・Esc を受ける。
// （前面窓へフォアグラウンドを返すと、離脱監視が直ちに一覧を閉じるため）
static bool g_listKeyboardOpened = false;
static bool g_listKeepOpen = false;

// 一覧のキー操作（上下キーで行を選び、Enter で開き、Esc で検索の解除か一覧のクローズ）
// 入力モードでない表示中は一覧にキーが届かないため、上下キー・Enter・Ctrl+Enter・Esc をトレイウィンドウの
// ホットキーとして登録する。（表示中は前面アプリのこれらのキーより優先する。ユーザ判断）
// 入力モード中は登録しない。（登録欄の Enter＝登録、優先度・期日の上下キーと衝突するため。検索欄では
// searchEditSubclassProc が上下キーと Enter を、listWndProc の IDCANCEL が Esc を受ける）
// 行メニュー・終了の確認ダイアログの表示中も登録しない。（メニューのキー操作とコメント欄の改行を妨げるため）
// 登録の要否は updateListNavHotkeys が状態から決める。
static constexpr int HOTKEY_ID_NAV_UP         = 2;
static constexpr int HOTKEY_ID_NAV_DOWN       = 3;
static constexpr int HOTKEY_ID_NAV_ENTER      = 4;
static constexpr int HOTKEY_ID_NAV_CTRL_ENTER = 5;
static constexpr int HOTKEY_ID_NAV_ESC        = 6;
// 一覧の表示・非表示を切り替えるグローバルショートカットキー（[app] toggle_hotkey。起動時に 1 回登録し、無効モードへの遷移で解除するまで保持する）
static constexpr int HOTKEY_ID_TOGGLE         = 7;
static bool  g_navHotkeysRegistered = false;
// ホット行をキーで選んだか（組み直しで選択をチケット id で引き継ぎ、マウスの離脱で選択を消さない判定。
// マウスを実際に動かすと false に戻す）
// 検索の一致がなく「選択なし」に決まったときも true にする。
static bool  g_listKeySelected = false;
// 一覧上で最後に観測したカーソルのスクリーン座標（再配置で届く移動なしの WM_MOUSEMOVE を無視するため）
static POINT g_listLastMouse = { LONG_MIN, LONG_MIN };

// ショートカットキーの文字列を RegisterHotKey の修飾キーと仮想キーへ変換する
// 書式は「修飾キー+…+キー」で、大文字小文字と + の前後の空白は問わない。（例："Ctrl+Shift+Win+R"、"alt + f9"）
// 修飾キーは Ctrl（Control）・Shift・Alt・Win。キーは英字 1 文字・数字 1 文字・F1〜F24 のいずれか 1 つ。
// 修飾キーが無い指定は false を返す。（修飾なしのグローバル登録は、全アプリでその文字の入力を奪うため）
// キーが無い・2 つ以上・解釈できない語を含む指定も false を返す。
static bool parseHotkey(const std::wstring& spec, UINT& mods, UINT& vk) {
    mods = 0;
    vk = 0;
    size_t pos = 0;
    while (pos <= spec.size()) {
        const size_t plus = spec.find(L'+', pos);
        const size_t end = (plus == std::wstring::npos) ? spec.size() : plus;
        std::wstring tok = trimText(spec.substr(pos, end - pos));
        for (auto& c : tok) {
            if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');  // ASCII だけ大文字化する（ロケール非依存）
        }
        if (tok == L"CTRL" || tok == L"CONTROL") mods |= MOD_CONTROL;
        else if (tok == L"SHIFT")                mods |= MOD_SHIFT;
        else if (tok == L"ALT")                  mods |= MOD_ALT;
        else if (tok == L"WIN")                  mods |= MOD_WIN;
        else {
            UINT key = 0;
            if (tok.size() == 1 && ((tok[0] >= L'A' && tok[0] <= L'Z') || (tok[0] >= L'0' && tok[0] <= L'9'))) {
                key = tok[0];  // 英字（大文字）と数字は仮想キーコードが文字コードと一致する
            }
            else if (tok.size() >= 2 && tok[0] == L'F') {
                int n = 0;
                for (size_t i = 1; i < tok.size(); ++i) {
                    if (tok[i] < L'0' || tok[i] > L'9' || n > 24) { n = 0; break; }
                    n = n * 10 + (tok[i] - L'0');
                }
                if (n >= 1 && n <= 24) key = VK_F1 + static_cast<UINT>(n - 1);
            }
            if (key == 0 || vk != 0) return false;  // 解釈できない語、またはキーが 2 つ以上
            vk = key;
        }
        if (plus == std::wstring::npos) break;
        pos = plus + 1;
    }
    return mods != 0 && vk != 0;
}

// 一覧ポップアップが画面に出ているか（ウィンドウ未生成は非表示扱い）
static bool isListPopupVisible() {
    return g_listWnd && IsWindowVisible(g_listWnd);
}

// 一覧のキー操作のホットキーを、現在の状態に合わせて登録・解除する
// 登録するのは「一覧の表示中・入力モードでない・行メニュー等の表示中でない」をすべて満たす間だけ。
// 表示・非表示、入力モードの出入り、行メニューの開閉のたびに呼ぶ。
// 上下キーは押し続けで連続移動させるため MOD_NOREPEAT を付けず、Enter・Esc は 1 回の押下で 1 回だけ働くよう付ける。
// 他アプリが登録済みのキーは失敗し、そのキーが効かないだけで一覧は使える。（失敗のログは起動後の初回だけ）
static void updateListNavHotkeys() {
    const bool want = g_hWnd && isListPopupVisible() && !g_listInputMode && !g_rowMenuOpen;
    if (want == g_navHotkeysRegistered) return;
    if (want) {
        bool ok = RegisterHotKey(g_hWnd, HOTKEY_ID_NAV_UP, 0, VK_UP) != FALSE;
        ok = (RegisterHotKey(g_hWnd, HOTKEY_ID_NAV_DOWN, 0, VK_DOWN) != FALSE) && ok;
        ok = (RegisterHotKey(g_hWnd, HOTKEY_ID_NAV_ENTER, MOD_NOREPEAT, VK_RETURN) != FALSE) && ok;
        ok = (RegisterHotKey(g_hWnd, HOTKEY_ID_NAV_CTRL_ENTER, MOD_CONTROL | MOD_NOREPEAT, VK_RETURN) != FALSE) && ok;
        ok = (RegisterHotKey(g_hWnd, HOTKEY_ID_NAV_ESC, MOD_NOREPEAT, VK_ESCAPE) != FALSE) && ok;
        static bool logged = false;
        if (!ok && !logged) {
            writeLog("list: RegisterHotKey(navigation) failed: " + std::to_string(GetLastError()));
            logged = true;
        }
    }
    else {
        for (int id : { HOTKEY_ID_NAV_UP, HOTKEY_ID_NAV_DOWN, HOTKEY_ID_NAV_ENTER, HOTKEY_ID_NAV_CTRL_ENTER,
                        HOTKEY_ID_NAV_ESC })
            UnregisterHotKey(g_hWnd, id);
    }
    g_navHotkeysRegistered = want;
}

// 一覧行の表示文字列が検索語を含むか（部分一致の AND 検索）
// 検索語は空白（半角・全角・タブ）で区切った語ごとに部分一致を調べ、すべての語を含む行だけ true を返す。
// （「山田 設定」は「山田」と「設定」の両方を含む行に一致する。語の順序は問わない）
// 大文字小文字・全角半角・ひらがなカタカナを区別しない。（「abc」で「ＡＢＣ」、「けんさく」で「ケンサク」にも一致する）
// 語が 1 つも無い（空・空白だけ）なら常に false を返す。（空欄で全行を着色しない）
// ロケールは不変ロケールに固定し、ユーザの地域設定で結果を変えない。
static bool issueLabelMatches(const std::wstring& label, const std::wstring& query) {
    static constexpr wchar_t SEPARATORS[] = L" \t　";
    if (label.empty()) return false;
    bool anyTerm = false;
    size_t pos = query.find_first_not_of(SEPARATORS);
    while (pos != std::wstring::npos) {
        const size_t end = query.find_first_of(SEPARATORS, pos);
        const size_t len = (end == std::wstring::npos ? query.size() : end) - pos;
        constexpr DWORD FLAGS = NORM_IGNORECASE | NORM_IGNOREWIDTH | NORM_IGNOREKANATYPE;
        const std::wstring term = query.substr(pos, len);
        // 照合で重みを持たない文字だけの語（異体字セレクタや一部の絵文字）は、FindNLSStringEx がどの文字列にも
        // 一致とするため、文字そのものの一致で調べる。（空文字列と等しいと判定されることで見分ける）
        const bool weightless = CompareStringEx(LOCALE_NAME_INVARIANT, FLAGS,
                                                term.c_str(), static_cast<int>(term.size()),
                                                L"", -1, nullptr, nullptr, 0) == CSTR_EQUAL;
        const bool found = weightless
            ? label.find(term) != std::wstring::npos
            : FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | FLAGS,
                              label.c_str(), static_cast<int>(label.size()),
                              term.c_str(), static_cast<int>(term.size()),
                              nullptr, nullptr, nullptr, 0) >= 0;
        if (!found) return false;
        anyTerm = true;
        pos = (end == std::wstring::npos) ? end : query.find_first_not_of(SEPARATORS, end);
    }
    return anyTerm;
}

// 一覧の全行の検索一致を、検索欄の文字列で判定し直す（検索欄の非表示中はすべて外す）
// 判定するのは一覧に出ている行だけだ。（list_limit などで一覧から外れたチケットは対象外）
static void applySearchHits() {
    const std::wstring query = (g_searchActive && g_searchEdit) ? getControlText(g_searchEdit) : std::wstring{};
    for (auto& it : g_issueItems) {
        // 描かない範囲は同じ長さの空白に置き換える。（削ると前後の文字がつながり、見えない並びに一致する）
        std::wstring shown = it.label;
        for (const auto& r : it.ranges) {
            if (r.invisible) shown.replace(r.offset, r.len, r.len, L' ');
        }
        it.searchHit = issueLabelMatches(shown, query);
    }
}

// 入力モードへ入る（登録欄・検索欄のクリック時と、Ctrl+F か開閉のショートカットキーで検索を開くとき）
// WS_EX_NOACTIVATE を外してから前面化し、一覧をアクティブにしてキー入力を受けられるようにする。
static void enterListInputMode(HWND hWnd) {
    SetWindowLongPtrW(hWnd, GWL_EXSTYLE, GetWindowLongPtrW(hWnd, GWL_EXSTYLE) & ~WS_EX_NOACTIVATE);
    g_listInputMode = true;
    g_listKeepOpen  = false;
    updateListNavHotkeys();  // 入力欄のキー（Enter・上下）を奪わないよう、キー操作のホットキーを外す
    SetForegroundWindow(hWnd);
}

// 入力モードを抜ける（非アクティブ化・一覧の非表示時）
// WS_EX_NOACTIVATE を戻し、離脱監視を最初から数え直させる。入力内容は保持する。
static void exitListInputMode() {
    if (g_listWnd) {
        SetWindowLongPtrW(g_listWnd, GWL_EXSTYLE,
                          GetWindowLongPtrW(g_listWnd, GWL_EXSTYLE) | WS_EX_NOACTIVATE);
    }
    g_listInputMode   = false;
    g_listOutsideTicks = 0;
    updateListNavHotkeys();  // 表示中なら非アクティブでもキー操作できるよう、ホットキーを戻す
}

// 後方定義の関数を一覧ウィンドウの WndProc から呼ぶための前方宣言
static void showRowContextMenu(int issueId, POINT screenPt);
static void handleListEsc(HWND trayWnd);

// クライアント座標 y の行ヒットテスト（セパレータ・登録欄・検索欄は対象外）。ヒットなしは -1
// 登録欄・検索欄の行背景のクリックでホット表示やクエリ画面遷移を起こさないため、入力欄の行も除く。
static int listRowHitTest(int y) {
    for (size_t i = 0; i < g_listLayout.size(); ++i) {
        const auto& row = g_listLayout[i];
        if (row.kind == ListRowKind::Separator || row.kind == ListRowKind::Register
            || row.kind == ListRowKind::Search) continue;
        if (y >= row.top && y < row.top + row.height) return static_cast<int>(i);
    }
    return -1;
}

// カーソルが入力欄の行（登録欄・検索欄。子コントロール上を含む）にあるか
static bool cursorOnInputRow(HWND hWnd) {
    POINT pt;
    GetCursorPos(&pt);
    ScreenToClient(hWnd, &pt);
    for (const auto& row : g_listLayout) {
        if ((row.kind == ListRowKind::Register || row.kind == ListRowKind::Search)
            && pt.y >= row.top && pt.y < row.top + row.height)
            return true;
    }
    return false;
}

// 行のクライアント矩形（横幅はウィンドウ全幅）
static RECT listRowRect(HWND hWnd, const ListRowLayout& row) {
    RECT rc;
    GetClientRect(hWnd, &rc);
    rc.top    = row.top;
    rc.bottom = row.top + row.height;
    return rc;
}

// 一覧の 1 行の再描画
// kind と index（チケット行では g_issueItems の添字、ほかの行では 0）に対応する行だけを再描画する。（一覧に無ければ何もしない）
// erase は FALSE：行描画が背景ごと塗るため消去は不要で、TRUE だと全面消去→再描画の
// 白フラッシュ（チラつき）が見える。
static void redrawListRow(ListRowKind kind, size_t index) {
    if (!g_listWnd) return;
    for (const auto& row : g_listLayout) {
        if (row.kind == kind && row.index == index) {
            RECT rc = listRowRect(g_listWnd, row);
            InvalidateRect(g_listWnd, &rc, FALSE);
            UpdateWindow(g_listWnd);
            return;
        }
    }
}

// 一覧のチケット行の再描画（itemIndex は g_issueItems の添字）
static void redrawIssueRow(size_t itemIndex) {
    redrawListRow(ListRowKind::Issue, itemIndex);
}

// 一覧のフッタの文言（visible は buildListRows が返す未処理件数）
// 右クリックの案内は項目を列挙せず総称にする。（フッタ幅が一覧の最小幅を決めるため短く保ち、
// 行メニューの項目が増えても文言を追随させずに済ませる）
static std::wstring listFooterText(int visible) {
    return L"未処理 " + std::to_wstring(visible) + L" 件（クリックでブラウザ表示 ／ 右クリックでメニュー）";
}

// 開いたままの一覧で、フッタに出る件数を更新
static void refreshListFooter() {
    int visible = 0;
    buildListRows(visible);
    g_listFooterText = listFooterText(visible);
    redrawListRow(ListRowKind::Footer, 0);
}

// ホット行（マウスとキー操作で共用する選択行）を変える
// 変化した行だけ再描画してチラつきを抑える。（erase FALSE：行描画が背景ごと塗る）
static void setListHotRow(int hit) {
    if (hit == g_listHotRow) return;
    const int prev = g_listHotRow;
    g_listHotRow = hit;
    if (!g_listWnd) return;
    for (int i : { prev, hit }) {
        if (i < 0 || i >= static_cast<int>(g_listLayout.size())) continue;
        RECT rc = listRowRect(g_listWnd, g_listLayout[i]);
        InvalidateRect(g_listWnd, &rc, FALSE);
    }
}

// 検索語でキー操作の移動先を絞るか（検索欄の表示中で、語が 1 つ以上あるとき）
static bool listSearchHasTerms() {
    return g_searchActive && g_searchEdit && !trimText(getControlText(g_searchEdit)).empty();
}

// キー操作の移動先になる行か（チケット行だけ。filter のときは検索に一致した行だけ）
static bool isListNavTarget(int layoutIndex, bool filter) {
    const auto& row = g_listLayout[static_cast<size_t>(layoutIndex)];
    if (row.kind != ListRowKind::Issue || row.index >= g_issueItems.size()) return false;
    return !filter || g_issueItems[row.index].searchHit;
}

// ホット行を上下へ 1 つ移す（dir：-1 で上、+1 で下）
// 現在のホット行から dir 方向で最初の移動先へ移る。ホット行が無ければ、下は先頭から、上は末尾から探す。
// 端では止まり、反対側へは回らない。移動先が無ければ何もしない。
static void moveListSelection(int dir) {
    const bool filter = listSearchHasTerms();
    const int n = static_cast<int>(g_listLayout.size());
    int i = (g_listHotRow >= 0) ? g_listHotRow : (dir > 0 ? -1 : n);
    for (i += dir; i >= 0 && i < n; i += dir) {
        if (!isListNavTarget(i, filter)) continue;
        setListHotRow(i);
        g_listKeySelected = true;
        return;
    }
}

// 先頭の移動先を選ぶ（検索語を入力するたび。すぐ Enter で開けるようにする。移動先が無ければ選択を外す）
static void selectFirstListTarget() {
    const bool filter = listSearchHasTerms();
    for (int i = 0; i < static_cast<int>(g_listLayout.size()); ++i) {
        if (!isListNavTarget(i, filter)) continue;
        setListHotRow(i);
        g_listKeySelected = true;
        return;
    }
    setListHotRow(-1);
    g_listKeySelected = true;  // 「選択なし」もキー操作の結果として扱う（restoreHotRowAfterRefresh）
}

// 一覧の行を開く（行の左クリックと、ホット行での Enter の共通経路）
// チケット行はブラウザで開いて既読化し、フッタ・0 件行はクエリ画面を開く。
// keepOpen（Ctrl 押下中）でなければ一覧を閉じる。（複数のチケットを続けて開くため Ctrl 押下中は残す。フッタ・0 件行も同じ）
// Ctrl+Enter で残した一覧は、カーソルが離れていても閉じない。（ブラウザが前面に出て入力モードを抜けるため。g_listKeepOpen）
static void openListRow(int layoutIndex, bool keepOpen) {
    if (layoutIndex < 0 || layoutIndex >= static_cast<int>(g_listLayout.size())) return;
    const auto& row = g_listLayout[static_cast<size_t>(layoutIndex)];
    if (keepOpen) g_listKeepOpen = true;
    if (row.kind == ListRowKind::Issue && row.index < g_issueItems.size()) {
        // 参照はメッセージポンプ越しに持ち越さない。ShellExecuteW は
        // 内部でポンプを回し得るため、実行中に g_issueItems が差し替わると
        // 参照が dangling になる。id と URL を値でコピーしてから呼ぶ。
        const int          id  = g_issueItems[row.index].id;
        const std::wstring url = g_issueItems[row.index].url;
        // URL 検証を通った行だけ開いて既読化する（誤既読の防止。旧メニュー実装と同じ契約）
        if (isHttpUrl(url)) {
            ShellExecuteW(nullptr, L"open", url.c_str(),
                          nullptr, nullptr, SW_SHOWNORMAL);
            markIssueRead(id);
            // 開いたままの一覧では当該行の未読表示をその場で外す。（ポンプ越しに
            // g_issueItems が差し替わり得るため、添字でなく id で探し直す）
            if (keepOpen) {
                for (size_t i = 0; i < g_issueItems.size(); ++i) {
                    if (g_issueItems[i].id != id) continue;
                    g_issueItems[i].unread = false;
                    redrawIssueRow(i);
                    break;
                }
            }
        }
    }
    else if (row.kind == ListRowKind::Footer || row.kind == ListRowKind::Empty) {
        // フッタ・0 件行はクエリ画面を開く（既存の IDM_OPEN_QUERY 処理を共用）
        handleTrayCommand(IDM_OPEN_QUERY);
    }
    else {
        return;  // セパレータ・入力欄の行は開く対象ではない
    }
    if (!keepOpen && g_hWnd) hideListPopup(g_hWnd);
}

// フッタ・0 件行の描画（単色テキスト行。クリック可能なためホット時はハイライトする）
static void drawTextRow(HDC hdc, const RECT& rc, const wchar_t* text, bool hot) {
    FillRect(hdc, &rc, reinterpret_cast<HBRUSH>(
        static_cast<INT_PTR>(hot ? COLOR_HIGHLIGHT + 1 : COLOR_MENU + 1)));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, GetSysColor(hot ? COLOR_HIGHLIGHTTEXT : COLOR_MENUTEXT));
    RECT textRect = rc;
    textRect.left += 4;  // チケット行と同じ左パディング
    HFONT old = static_cast<HFONT>(SelectObject(hdc, g_hMenuFont));
    DrawTextW(hdc, text, -1, &textRect, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    SelectObject(hdc, old);
}

// 一覧ウィンドウの全面描画
// メモリ DC にダブルバッファで全行を描いてから転送し、チラつきを防ぐ。
// （drawPinMarkColor の D2D は BindDC で任意の HDC に描けるため、メモリ DC でも成立する）
static void paintListWindow(HWND hWnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hWnd, &ps);
    RECT client;
    GetClientRect(hWnd, &client);
    HDC     hMem    = CreateCompatibleDC(hdc);
    HBITMAP hBmp    = CreateCompatibleBitmap(hdc, client.right, client.bottom);
    HBITMAP hOldBmp = static_cast<HBITMAP>(SelectObject(hMem, hBmp));
    FillRect(hMem, &client, reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(COLOR_MENU + 1)));
    for (size_t i = 0; i < g_listLayout.size(); ++i) {
        const auto& row = g_listLayout[i];
        RECT rc = client;
        rc.top    = row.top;
        rc.bottom = row.top + row.height;
        bool hot = (static_cast<int>(i) == g_listHotRow);
        switch (row.kind) {
        case ListRowKind::Issue:
            if (row.index < g_issueItems.size())
                drawIssueRow(hMem, rc, g_issueItems[row.index], hot);
            break;
        case ListRowKind::Separator: {
            // メニューのセパレータ相当の 1px 水平線
            int  y    = (rc.top + rc.bottom) / 2;
            RECT line = { rc.left + 2, y, rc.right - 2, y + 1 };
            HBRUSH br = CreateSolidBrush(GetSysColor(COLOR_GRAYTEXT));
            FillRect(hMem, &line, br);
            DeleteObject(br);
            break;
        }
        case ListRowKind::Footer:
            drawTextRow(hMem, rc, g_listFooterText.c_str(), hot);
            break;
        case ListRowKind::Empty:
            drawTextRow(hMem, rc, NO_ISSUES, hot);
            break;
        case ListRowKind::Register:
        case ListRowKind::Search:
            break;  // 背景は全面塗りつぶし済み。子コントロールは自分で描く
        }
    }
    BitBlt(hdc, 0, 0, client.right, client.bottom, hMem, 0, 0, SRCCOPY);
    SelectObject(hMem, hOldBmp);
    DeleteObject(hBmp);
    DeleteDC(hMem);
    EndPaint(hWnd, &ps);
}

// 一覧ポップアップのウィンドウプロシージャ
// 通常は非アクティブ（WS_EX_NOACTIVATE + MA_NOACTIVATE）のためキー入力は届かない。
// キー入力を受けるのは登録欄・検索欄のクリック、Ctrl+F、ショートカットキーで入った入力モードの間だけで、
// 入力欄にフォーカスがあれば Tab・Enter・Esc をメッセージループの IsDialogMessageW が WM_COMMAND（IDOK・IDCANCEL）へ変換する。
// 一覧自体にフォーカスがあるとき（ショートカットキーで開いた一覧の検索解除後など）は、WM_GETDLGCODE で全キーを受け、
// 上下キー・Enter・Esc を WM_KEYDOWN で処理する。（入力モード外のホットキーと同じ働き）
// 説明欄では Enter は改行で、Ctrl+Enter が IDOK になる。（regDescSubclassProc）
// 検索欄では Enter はホット行を開き、登録はしない。（searchEditSubclassProc）
// Esc（IDCANCEL）は検索モード中なら検索を解除し（Ctrl+F の解除と同じ）、それ以外は一覧を閉じる。（handleListEsc）
// 入力モードでない表示中の Esc はトレイ側のホットキーで受け、同じ handleListEsc を呼ぶ。（検索モード中でも一覧を閉じる）
// WM_CLOSE（入力モード中の Alt+F4）は破棄ではなく非表示で閉じる。（g_listWnd は使い回すため）
// 行の左クリック＝チケットを開いて既読化して閉じる。フッタ・0 件行＝クエリ画面を開いて閉じる。
// Ctrl+左クリックはどちらも閉じずに開く。（既読化した行はその場で再描画する。openListRow）
// ホット行はマウスとキー操作（上下キー）で共用し、Enter はホット行をクリックと同じく開く。
// 検索欄での上下キーと Enter は searchEditSubclassProc、一覧自体にフォーカスがあるときは WM_KEYDOWN、
// 入力モード外の表示中はトレイ側の WM_HOTKEY で受ける。
// 行の右クリック＝行メニュー（showRowContextMenu）を開き、一覧は開いたまま。
// 離脱による自動クローズはトレイ側の IDT_LIST_WATCH が担い、ここでは扱わない。
static LRESULT CALLBACK listWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_PAINT) {
        paintListWindow(hWnd);
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) {
        // 入力欄の行（登録欄・検索欄。子コントロール上を含む）のクリックでだけ入力モードへ入り、アクティブ化する。
        // （検索欄のクリックは、他アプリへの切り替えで入力モードを抜けた後に入力を再開する経路）
        // それ以外はアクティブ化しない（WS_EX_NOACTIVATE の補強。フォーカス非奪取の要）
        if (!g_listInputMode && cursorOnInputRow(hWnd)) {
            // 検索の解除で返す先を今の前面窓に更新する。（前面化の後では一覧自身になるため先に控える。
            // nullptr は「解除後も入力モードに留まる」の意味なので上書きしない）
            if (g_searchActive && g_searchReturnFg) g_searchReturnFg = GetForegroundWindow();
            enterListInputMode(hWnd);
        }
        return g_listInputMode ? MA_ACTIVATE : MA_NOACTIVATE;
    }
    if (msg == WM_SETFOCUS) {
        // アクティブ化時に一覧自体へ来たフォーカスを入力欄へ渡す。（子のクリックなら続けて子へ移る）
        // 検索欄の表示中は検索欄、それ以外は件名欄へ渡す。
        // ショートカットキーで開いた一覧の検索解除後は、一覧自体がキーを受けるため渡さない。（closeListSearch）
        if (g_listKeyboardOpened && !g_searchActive) return 0;
        HWND target = g_searchActive ? g_searchEdit : g_regEdit;
        if (target) {
            SetFocus(target);
            return 0;
        }
    }
    if (msg == WM_GETDLGCODE) {
        // 一覧自体にフォーカスがあるとき（ショートカットキーで開いた一覧の検索解除後）は、Tab 以外の全キーを自分で受ける。
        // （IsDialogMessageW に上下キーをコントロール間の移動、Enter・Esc を IDOK・IDCANCEL へ変換させない。
        // Tab だけは IsDialogMessageW に渡し、登録欄へ移れるようにする）
        const MSG* m = reinterpret_cast<const MSG*>(lParam);
        if (m && m->message == WM_KEYDOWN && m->wParam == VK_TAB) return 0;
        return DLGC_WANTALLKEYS;
    }
    if (msg == WM_KEYDOWN) {
        // 一覧自体にフォーカスがあるときのキー操作。（入力モード外のホットキーと同じ働き）
        // Enter・Esc はキーリピート（lParam の bit 30）を無視し、1 回の押下で 1 回だけ働かせる。（ホットキーの MOD_NOREPEAT と揃える）
        const bool repeat = (lParam & 0x40000000) != 0;
        if (wParam == VK_UP || wParam == VK_DOWN)        moveListSelection(wParam == VK_UP ? -1 : 1);
        else if (wParam == VK_RETURN && !repeat)         openListRow(g_listHotRow, GetKeyState(VK_CONTROL) < 0);
        else if (wParam == VK_ESCAPE && !repeat && g_hWnd) handleListEsc(g_hWnd);
        return 0;
    }
    if (msg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE && g_listInputMode) {
        // 他アプリへ切り替わったら入力モードだけ抜け、以後は離脱監視に閉じる判断を任せる。
        // 自スレッドの窓（DTP のカレンダー等）へ移る場合は抜けない。（抜けるとカレンダー操作中に
        // 離脱監視が一覧を閉じるため）
        // カレンダーを開いたまま他アプリへ切り替わった場合はここに届かないため、
        // IDT_LIST_WATCH がフォアグラウンドを見て抜ける。
        HWND other = reinterpret_cast<HWND>(lParam);
        if (!other || GetWindowThreadProcessId(other, nullptr) != GetCurrentThreadId())
            exitListInputMode();
        return 0;
    }
    if (msg == WM_CLOSE) {
        // Alt+F4（入力モード中はアクティブなため届く）は非表示で閉じる。
        // DefWindowProcW に落とすと DestroyWindow され、使い回している g_listWnd と
        // 登録欄の子コントロールのハンドルが失効して再起動まで一覧を開けなくなる
        if (g_hWnd) hideListPopup(g_hWnd);
        return 0;
    }
    if (msg == WM_COMMAND) {
        const UINT id = LOWORD(wParam);
        if (id == IDOK) {  // 登録ボタン・Enter（検索欄の Enter は searchEditSubclassProc が受け、ここへは来ない）
            submitRegistration();
            return 0;
        }
        if (id == IDCANCEL) {  // Esc（検索モード中は検索の解除、それ以外は一覧のクローズ。handleListEsc）
            if (g_hWnd) handleListEsc(g_hWnd);
            return 0;
        }
        if (id == IDC_SEARCH_EDIT && HIWORD(wParam) == EN_CHANGE) {
            // 入力のたびに一致を判定し直して全面を描き直す。（行数は変わらないため組み直さない）
            // 先頭の一致行（語が無ければ先頭のチケット行）を選び、すぐ Enter で開けるようにする。
            // 検索の解除と一覧のクローズで文字列を消したときは選ばない。（どちらも先に g_searchActive を落とす）
            applySearchHits();
            if (g_searchActive) selectFirstListTarget();
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        }
        if (id == IDC_REG_EDIT && HIWORD(wParam) == EN_CHANGE) {
            updateRegisterControls();
            return 0;
        }
        if (id == IDC_REG_DESC_TOGGLE && HIWORD(wParam) == BN_CLICKED) {
            // 説明欄の開閉（クリック・Space）。組み直しで行高と位置を取り直し、開いたら説明欄へフォーカスを移す
            if (g_hWnd) showListPopup(g_hWnd, true);
            if (isRegisterDescShown()) SetFocus(g_regDesc);
            return 0;
        }
    }
    if (msg == WM_MOUSEMOVE) {
        // カーソルが実際に動いたときだけホット行を追従させる。（一覧の再配置でも移動なしの WM_MOUSEMOVE が
        // 届き、カーソル下の行がキーで選んだ行を上書きしてしまうため）
        POINT screen;
        GetCursorPos(&screen);
        if (screen.x != g_listLastMouse.x || screen.y != g_listLastMouse.y) {
            g_listLastMouse = screen;
            setListHotRow(listRowHitTest(static_cast<short>(HIWORD(lParam))));
            g_listKeySelected = false;
        }
        // ウィンドウ外へ出たときのホット解除用（毎回の再登録は無害）
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hWnd, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    if (msg == WM_MOUSELEAVE) {
        // キーで選んだ行はマウスが離れても残す（キー操作中にカーソルが一覧の外にあっても選択を保つ）
        if (!g_listKeySelected) setListHotRow(-1);
        return 0;
    }
    if (msg == WM_LBUTTONUP) {
        // Ctrl 押下中のクリックは一覧を閉じない。（openListRow を参照）
        openListRow(listRowHitTest(static_cast<short>(HIWORD(lParam))), (wParam & MK_CONTROL) != 0);
        g_listKeepOpen = false;
        return 0;
    }
    if (msg == WM_RBUTTONUP) {
        int hit = listRowHitTest(static_cast<short>(HIWORD(lParam)));
        if (hit >= 0 && g_listLayout[hit].kind == ListRowKind::Issue) {
            POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
            ClientToScreen(hWnd, &pt);
            showRowContextMenu(g_issueItems[g_listLayout[hit].index].id, pt);
        }
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

// 複数行 Edit のキー処理（SetWindowSubclass。登録欄の説明欄と終了ダイアログのコメント欄で共用）
// 複数行 Edit は WM_GETDLGCODE で DLGC_WANTALLKEYS を返し、Tab・Esc も自分で処理して親へ渡さない。
// Tab・Esc・Ctrl+Enter の 3 キーだけ DLGC_WANTALLKEYS を落とし、件名欄と同じく IsDialogMessageW に
// Tab 移動・Esc（IDCANCEL）・Enter（IDOK）へ変換させる。Enter 単独は Edit に残して改行にする。（ES_WANTRETURN）
// IsDialogMessageW が処理したキーは TranslateMessage を通らないため、Ctrl+Enter の WM_CHAR による改行は混ざらない。
static LRESULT CALLBACK regDescSubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                            UINT_PTR, DWORD_PTR) {
    if (msg == WM_GETDLGCODE) {
        LRESULT code = DefSubclassProc(hWnd, msg, wParam, lParam);
        const MSG* m = reinterpret_cast<const MSG*>(lParam);
        if (m && m->message == WM_KEYDOWN &&
            (m->wParam == VK_TAB || m->wParam == VK_ESCAPE ||
             (m->wParam == VK_RETURN && GetKeyState(VK_CONTROL) < 0))) {
            code &= ~DLGC_WANTALLKEYS;
        }
        return code;
    }
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hWnd, regDescSubclassProc, REG_DESC_SUBCLASS_ID);
    return DefSubclassProc(hWnd, msg, wParam, lParam);
}

// 登録欄の子コントロール（件名・優先度・期日・登録・説明トグル・説明）を生成する
// 登録先の確定後、最初の一覧表示時に 1 回。失敗時は次の表示で再試行する。
// 位置と大きさは showListPopup が表示のたびに決める。
// 1 つでも生成に失敗したら全部破棄して登録欄なしで動かす。（一覧そのものは使えるようにする）
static void createRegisterControls(HWND parent, HINSTANCE hInst) {
    const DWORD base = WS_CHILD | WS_VISIBLE | WS_TABSTOP;
    g_regEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", base | ES_AUTOHSCROLL,
        0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REG_EDIT)), hInst, nullptr);
    // 優先度は選択肢が入るまで隠す。（WS_VISIBLE を付けず、syncRegisterPriorities が表示を決める）
    g_regPriority = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REG_PRIORITY)), hInst, nullptr);
    g_regDate = CreateWindowExW(0, DATETIMEPICK_CLASSW, L"", base | DTS_SHORTDATEFORMAT,
        0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REG_DATE)), hInst, nullptr);
    g_regButton = CreateWindowExW(0, L"BUTTON", L"登録", base | BS_DEFPUSHBUTTON,
        0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), hInst, nullptr);
    // 説明欄の開閉トグル（Tab 順は生成順。登録ボタンの次、説明欄の前）
    // 表示記号は開閉に合わせて showListPopup が切り替える
    g_regDescToggle = CreateWindowExW(0, L"BUTTON", REG_DESC_MARK_CLOSED, base | BS_AUTOCHECKBOX | BS_PUSHLIKE,
        0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REG_DESC_TOGGLE)), hInst, nullptr);
    // 説明欄はトグル ON の間だけ表示する。（WS_VISIBLE を付けず、showListPopup が表示を決める）
    // ES_WANTRETURN で Enter は改行。送信は Ctrl+Enter（regDescSubclassProc）
    g_regDesc = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL,
        0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REG_DESC)), hInst, nullptr);
    if (!g_regEdit || !g_regPriority || !g_regDate || !g_regButton || !g_regDescToggle || !g_regDesc) {
        writeLog("list: register controls creation failed: " + std::to_string(GetLastError()));
        for (HWND* h : { &g_regEdit, &g_regPriority, &g_regDate, &g_regButton, &g_regDescToggle, &g_regDesc }) {
            if (*h) DestroyWindow(*h);
            *h = nullptr;
        }
        return;
    }
    for (HWND h : { g_regEdit, g_regPriority, g_regDate, g_regButton, g_regDescToggle, g_regDesc })
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(g_hMenuFont), FALSE);
    SendMessageW(g_regEdit, EM_LIMITTEXT, REG_SUBJECT_MAX_CHARS, 0);
    SendMessageW(g_regEdit, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(L"新しいチケットの件名"));
    // 説明欄にキューバナーは置かない。（EM_SETCUEBANNER は ES_MULTILINE に効かない。欄の用途はトグルの開閉と位置で示す）
    SendMessageW(g_regDesc, EM_LIMITTEXT, REG_DESC_MAX_CHARS, 0);
    if (!SetWindowSubclass(g_regDesc, regDescSubclassProc, REG_DESC_SUBCLASS_ID, 0))
        writeLog("list: SetWindowSubclass(description) failed");  // Ctrl+Enter・Esc・Tab が効かないだけで入力はできる
    // 書式はロケールに依存させない（幅の計測を固定の見本文字列で行うため）
    SendMessageW(g_regDate, DTM_SETFORMATW, 0, reinterpret_cast<LPARAM>(L"yyyy/MM/dd"));
    SendMessageW(g_regDate, DTM_SETMCFONT, reinterpret_cast<WPARAM>(g_hMenuFont), FALSE);
    resetRegisterDate();
    updateRegisterControls();
}

// 検索欄のキー処理（SetWindowSubclass）
// 上下キーでホット行を移し、Enter でホット行を開く。（Ctrl+Enter は一覧を残す。openListRow）
// 入力モード中はキー操作のホットキーを外しているため、検索欄で受ける。
// 1 行 Edit は上下キーと Enter を使わないため、横取りしても入力の操作は失われない。
// Enter は WM_GETDLGCODE で DLGC_WANTALLKEYS を返して IsDialogMessageW に変換させない。
// （変換先の既定ボタンは登録欄の登録ボタン（IDOK）で、件名が空の間は無効のため、
// IsDialogMessageW が警告音だけ鳴らして IDOK を送らず、Enter が効かなかった）
// Enter が生む WM_CHAR（Enter は '\r'、Ctrl+Enter は '\n'）も捨てる。（1 行 Edit が警告音を鳴らすため）
static constexpr UINT_PTR SEARCH_EDIT_SUBCLASS_ID = 1;  // 検索欄の SetWindowSubclass 識別子
static LRESULT CALLBACK searchEditSubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                               UINT_PTR, DWORD_PTR) {
    if (msg == WM_GETDLGCODE) {
        const MSG* m = reinterpret_cast<const MSG*>(lParam);
        LRESULT code = DefSubclassProc(hWnd, msg, wParam, lParam);
        if (m && m->message == WM_KEYDOWN && m->wParam == VK_RETURN) code |= DLGC_WANTALLKEYS;
        return code;
    }
    if (msg == WM_KEYDOWN && (wParam == VK_UP || wParam == VK_DOWN)) {
        moveListSelection(wParam == VK_UP ? -1 : 1);
        return 0;
    }
    if (msg == WM_KEYDOWN && wParam == VK_RETURN) {
        // キーリピート（lParam の bit 30）は無視し、1 回の押下で 1 回だけ開く。（押し続けで同じチケットを連続で開かない）
        if ((lParam & 0x40000000) == 0) openListRow(g_listHotRow, GetKeyState(VK_CONTROL) < 0);
        return 0;
    }
    if (msg == WM_CHAR && (wParam == L'\r' || wParam == L'\n')) return 0;
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hWnd, searchEditSubclassProc, SEARCH_EDIT_SUBCLASS_ID);
    return DefSubclassProc(hWnd, msg, wParam, lParam);
}

// 検索欄（1 行 Edit）を生成する（初めて検索を開いたときに 1 回。失敗時は次に検索を開いたときに再試行する）
// 表示・位置・大きさは showListPopup が g_searchActive に合わせて決める。
static bool createSearchEdit(HWND parent) {
    g_searchEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SEARCH_EDIT)),
        GetModuleHandleW(nullptr), nullptr);
    if (!g_searchEdit) {
        writeLog("list: search edit creation failed: " + std::to_string(GetLastError()));
        return false;
    }
    SendMessageW(g_searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(g_hMenuFont), FALSE);
    SendMessageW(g_searchEdit, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(L"一覧に表示中の文字を検索（Ctrl+F・Esc で解除）"));
    // 失敗しても検索はできるが、上下キーの移動と Enter で開く操作が効かない。（件名が入力済みなら Enter は登録になる）
    if (!SetWindowSubclass(g_searchEdit, searchEditSubclassProc, SEARCH_EDIT_SUBCLASS_ID, 0))
        writeLog("list: SetWindowSubclass(search) failed");
    return true;
}

// 一覧ポップアップウィンドウの生成（初回のみ。以降は表示/非表示で使い回す）
// WS_EX_NOACTIVATE：表示・クリックでもフォアグラウンドを奪わない（本ウィンドウの核。入力モード中は外す）
// WS_EX_TOOLWINDOW：タスクバー・Alt+Tab に出さない
// WS_EX_TOPMOST：タスクバー近傍でも手前に出す
// 背景ブラシ（メニュー色）は、v6 の Button・DTP が親の背景を描かせる際の WM_ERASEBKGND 用。
// （一覧自体は WM_PAINT で全面を描くため、見た目は変わらない）
static HWND ensureListWindow() {
    if (g_listWnd) return g_listWnd;
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_DROPSHADOW;
    wc.lpfnWndProc   = listWndProc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(COLOR_MENU + 1));
    // UNICODE 未定義ビルドのため IDC_ARROW（MAKEINTRESOURCE）は LPSTR に展開される。W 版へ読み替える
    wc.hCursor       = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.lpszClassName = LIST_WND_CLASS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        writeLog("list: RegisterClassExW failed: " + std::to_string(GetLastError()));
        return nullptr;
    }
    g_listWnd = CreateWindowExW(LIST_WND_EXSTYLE,
        LIST_WND_CLASS, nullptr, LIST_WND_STYLE,
        0, 0, 0, 0, g_hWnd, nullptr, wc.hInstance, nullptr);
    if (!g_listWnd) {
        writeLog("list: CreateWindowExW failed: " + std::to_string(GetLastError()));
        return nullptr;
    }
    return g_listWnd;
}

// メニューフォント（g_hMenuFont）での文字列の幅を計測する（DC の選択状態に依存させない）
static int textWidthWithMenuFont(HDC hdc, const wchar_t* text) {
    HFONT prev = static_cast<HFONT>(SelectObject(hdc, g_hMenuFont));
    SIZE sz = {};
    GetTextExtentPoint32W(hdc, text, static_cast<int>(wcslen(text)), &sz);
    SelectObject(hdc, prev);
    return static_cast<int>(sz.cx);
}

// 登録欄の寸法（measureRegisterRow が計測し、showListPopup の打ち切り予約と placeRegisterControls が使う）
struct RegisterLayout {
    bool enabled = false;  // 登録欄あり（登録先の確定時。g_regEdit の有無）
    bool prio    = false;  // 優先度コンボあり（g_priorities が取得済み）
    bool desc    = false;  // 説明欄を開いている
    int  ctrlH   = 0;      // コントロール行の高さ（文字高＋枠。検索欄も同じ高さで、登録欄が無くても求める）
    int  descH   = 0;      // 説明欄の高さ（REG_DESC_ROWS 行分）
    int  rowH    = 0;      // 登録欄の行高（コントロール行＋余白。説明欄の表示中はその分を足す）
    int  dateW   = 0;      // 期日 DTP の幅
    int  buttonW = 0;      // 登録ボタンの幅
    int  toggleW = 0;      // 説明トグルの幅
    int  prioW   = 0;      // 優先度コンボの幅（非表示なら 0）
    int  minW    = 0;      // 登録欄が要る一覧の最小幅
    int  tailH   = 0;      // 登録欄とその上のセパレータの高さ（無効時は 0。打ち切りの予約に使う）
};

// 登録欄の寸法を計測する
// コントロールの高さは文字高＋枠、DTP の幅は固定書式の見本＋ドロップダウンボタン、
// 優先度コンボの幅は最長の優先度名＋ドロップダウンボタン。（未取得で隠すときは幅 0 で余白も詰める）
// 説明トグルの幅は記号＋左右の余白で、行高より細くしない。
// 新規表示（refresh=false）では書きかけの説明があるときだけ説明欄を開き、トグルの表示記号も合わせる。
// （組み直しではトグルの状態を保つ。行高が表示状態に依存するため、ここで先に決める）
static RegisterLayout measureRegisterRow(HDC hdc, int fontHeight, bool refresh) {
    RegisterLayout rl;
    // コントロール行の高さは登録欄が無くても求める。（検索欄の行高と Edit の高さに使う）
    rl.ctrlH   = fontHeight + 8;
    rl.descH   = fontHeight * REG_DESC_ROWS + 8;
    rl.enabled = (g_regEdit != nullptr);
    if (!rl.enabled) return rl;
    rl.prio = syncRegisterPriorities();
    if (!refresh) {
        SendMessageW(g_regDescToggle, BM_SETCHECK,
                     GetWindowTextLengthW(g_regDesc) > 0 ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    rl.desc    = isRegisterDescShown();
    rl.rowH    = rl.ctrlH + 2 * REG_PAD + (rl.desc ? rl.descH + REG_PAD : 0);
    rl.dateW   = textWidthWithMenuFont(hdc, L"0000/00/00") + GetSystemMetrics(SM_CXVSCROLL) + 8;
    rl.buttonW = textWidthWithMenuFont(hdc, L"登録") + 32;
    rl.toggleW = (std::max)(textWidthWithMenuFont(hdc, REG_DESC_MARK_CLOSED) + 16, rl.ctrlH);
    SetWindowTextW(g_regDescToggle, rl.desc ? REG_DESC_MARK_OPEN : REG_DESC_MARK_CLOSED);
    if (rl.prio) {
        std::vector<PriorityEntry> list;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            list = g_priorities;
        }
        for (const auto& e : list)
            rl.prioW = (std::max)(rl.prioW, textWidthWithMenuFont(hdc, toWide(e.name).c_str()));
        rl.prioW += GetSystemMetrics(SM_CXVSCROLL) + 12;
    }
    const int prioSpan = rl.prio ? REG_PAD + rl.prioW : 0;
    rl.minW  = REG_PAD * 5 + REG_EDIT_MIN_WIDTH + prioSpan + rl.dateW + rl.buttonW + rl.toggleW;
    rl.tailH = 9 + rl.rowH;
    return rl;
}

// 登録欄の子コントロールを配置する（regTop は登録欄の行の上端、width は一覧のクライアント幅）
// 右から「説明トグル・登録・期日・優先度」と詰め、件名欄を残りの幅に広げる。
// 説明欄はその下に全幅で置き、閉じている間は隠す。（隠しても入力内容は保持し、送信にも含める）
// 新規表示（refresh=false）で書きかけの件名が無ければ期日と優先度を既定に戻す。（日をまたいで開き直した場合の既定値）
static void placeRegisterControls(const RegisterLayout& rl, int regTop, int width, bool refresh) {
    const int cy = regTop + REG_PAD;
    int x = width - REG_PAD - rl.toggleW;
    SetWindowPos(g_regDescToggle, nullptr, x, cy, rl.toggleW, rl.ctrlH, SWP_NOZORDER | SWP_NOACTIVATE);
    x -= REG_PAD + rl.buttonW;
    SetWindowPos(g_regButton, nullptr, x, cy, rl.buttonW, rl.ctrlH, SWP_NOZORDER | SWP_NOACTIVATE);
    x -= REG_PAD + rl.dateW;
    SetWindowPos(g_regDate, nullptr, x, cy, rl.dateW, rl.ctrlH, SWP_NOZORDER | SWP_NOACTIVATE);
    if (rl.prio) {
        x -= REG_PAD + rl.prioW;
        // ドロップダウンリストのコンボは高さがリスト込みのため、行高の 8 倍を与える。
        // （選択欄の高さはフォントから決まり、行高には影響しない）
        SetWindowPos(g_regPriority, nullptr, x, cy, rl.prioW, rl.ctrlH * 8,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    SetWindowPos(g_regEdit, nullptr, REG_PAD, cy, x - REG_PAD * 2, rl.ctrlH,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(g_regDesc, nullptr, REG_PAD, cy + rl.ctrlH + REG_PAD, width - 2 * REG_PAD, rl.descH,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(g_regDesc, rl.desc ? SW_SHOWNA : SW_HIDE);
    if (!refresh && GetWindowTextLengthW(g_regEdit) == 0) {
        resetRegisterDate();
        resetRegisterPriority();
    }
}

// 一覧ウィンドウの左上座標を求める（cursor は基準点、mi はそのモニタ情報で null なら作業領域のクランプなし）
// 位置はタスクバーの辺に密着させる。computeTrayPopupPos のアライメント指示
// （BOTTOMALIGN＝底辺を y に、RIGHTALIGN＝右辺を x に合わせる）を座標へ翻訳する。
// タスクバー沿いの軸は、アイコンを範囲に収めたまま画面中央方向へ展開し直す。
// （トレイは画面端にあり、端方向へ広げると隅に張り付くため）
// ただしアイコンがフライアウト内（g_listInOverflow）なら、タスクバー沿いの軸はフライアウトの横（画面中央方向）へ並べる。
// （従来の位置ではタスクバー際に出るフライアウトを覆い、アイコンのドラッグや右クリックを妨げるため）
// 最後にメニューの自動反転の代わりにモニタ作業領域内へクランプして画面外を防ぐ
static POINT listWindowOrigin(const POINT& cursor, const MONITORINFO* mi, int w, int h) {
    auto pos = computeTrayPopupPos(cursor);
    int wx = pos.x;
    int wy = pos.y;
    if (pos.alignFlags & TPM_RIGHTALIGN)  wx -= w;
    if (pos.alignFlags & TPM_BOTTOMALIGN) wy -= h;
    if (!mi) return { wx, wy };
    const RECT& work = mi->rcWork;
    if (g_listInOverflow) {
        // フライアウトの中心が作業領域の中央以降なら手前側へ、中央より手前なら奥側へ置く
        const RECT& fo = g_listOverflowRect;
        if (pos.alongX) {
            wx = (fo.left + fo.right) / 2 >= (work.left + work.right) / 2 ? fo.left - w : fo.right;
        }
        else {
            wy = (fo.top + fo.bottom) / 2 >= (work.top + work.bottom) / 2 ? fo.top - h : fo.bottom;
        }
    }
    else if (pos.alongX) {
        wx = alignTowardCenter(cursor.x, w, work.left, work.right, GetSystemMetrics(SM_CXSMICON));
    }
    else {
        wy = alignTowardCenter(cursor.y, h, work.top, work.bottom, GetSystemMetrics(SM_CYSMICON));
    }
    wx = (std::max)(static_cast<int>(work.left), (std::min)(wx, static_cast<int>(work.right) - w));
    wy = (std::max)(static_cast<int>(work.top),  (std::min)(wy, static_cast<int>(work.bottom) - h));
    return { wx, wy };
}

// 組み直し後のホット行を復元する（離脱監視は引き継ぐ）
// -1 のままだと次のマウス移動までハイライトが消え、猶予を戻すと離脱判定が遅れる。
// keepSelectedId（キーで選んでいたチケット id。0 = なし）があれば同じチケットの行へ移す。
// （並びが変わっても選択を保つ。一覧から消えたら選択を外す）それ以外はカーソル位置の行にする。
// 検索語があり、キー操作で「選択なし」に決まっている間は選択なしのままにする。
// （検索に一致しないカーソル下の行を、Enter で開かせないため）
static void restoreHotRowAfterRefresh(HWND hWnd, int keepSelectedId) {
    if (keepSelectedId != 0) {
        for (size_t i = 0; i < g_listLayout.size(); ++i) {
            const auto& row = g_listLayout[i];
            if (row.kind == ListRowKind::Issue && row.index < g_issueItems.size()
                && g_issueItems[row.index].id == keepSelectedId) {
                g_listHotRow = static_cast<int>(i);
                break;
            }
        }
        g_listKeySelected = g_listHotRow >= 0 || listSearchHasTerms();
        return;
    }
    if (g_listKeySelected && listSearchHasTerms()) return;  // 検索で決まった「選択なし」を保つ
    g_listKeySelected = false;
    POINT pt;
    GetCursorPos(&pt);
    ScreenToClient(hWnd, &pt);
    RECT client;
    GetClientRect(hWnd, &client);
    g_listHotRow = PtInRect(&client, pt) ? listRowHitTest(pt.y) : -1;
}

// 新規表示の離脱監視とホットキーを開始する（表示直後に 1 回だけ呼ぶ）
// 離脱監視（IDT_LIST_WATCH）の開始に失敗したら表示を諦めて閉じる。（閉じる手段が離脱かクリックしかなく、
// 監視なしでは出しっぱなしになるため）
// 検索の Ctrl+F を表示中だけ登録する。他アプリが登録済みなら失敗し、検索できないだけで一覧は使える。
// （ホバー表示のたびに失敗を書くとログが埋まるため、失敗のログは起動後の初回だけにする）
static void startListWatch(HWND trayWnd, HWND hWnd) {
    g_popupShowing.store(true);
    // 負値から数え始め、表示直後の約 1 秒は離脱と数えない（LIST_SHOW_GRACE_TICKS を参照）
    g_listOutsideTicks = -LIST_SHOW_GRACE_TICKS;
    if (!SetTimer(trayWnd, IDT_LIST_WATCH, LIST_WATCH_POLL_MS, nullptr)) {
        writeLog("list: SetTimer(IDT_LIST_WATCH) failed");
        ShowWindow(hWnd, SW_HIDE);
        g_popupShowing.store(false);
        return;
    }
    if (!RegisterHotKey(trayWnd, HOTKEY_ID_SEARCH, MOD_CONTROL | MOD_NOREPEAT, 'F')) {
        static bool logged = false;
        if (!logged) {
            writeLog("list: RegisterHotKey(Ctrl+F) failed: " + std::to_string(GetLastError()));
            logged = true;
        }
    }
    updateListNavHotkeys();  // 上下キー・Enter のキー操作（updateListNavHotkeys を参照）
}

// 一覧ポップアップの表示（ホバー・左クリック・ショートカットキー共通）
// 表示行の選定・並べ替え・絞り込みは buildListRows に委ねる。（バッジの未読判定と同じ根拠）
// 行の左クリックかホット行の Enter でチケットを開いてその 1 件だけ既読にする。（非表示のグレー行も同様に開ける）
// フッタの「未処理 N 件」はフィルタを通った件数で、フィルタで外れたピンと非表示チケットは数えない。
// 表示中は IDT_LIST_WATCH（トレイ側タイマー）が離脱を監視して閉じる。
// refresh は表示中の一覧を最新の状態で組み直す指定だ。
// 位置は新規表示時のカーソル座標を基準に同じ規則で求め直す。
// anchor は新規表示の基準点をカーソル座標の代わりに与える指定だ。（ショートカットキーで開くときのトレイアイコンの位置。
// 組み直しでは無視する）
// 離脱監視の状態（猶予・タイマー）は引き継ぐ。ホット行は、キーで選んだ行なら同じチケットの行へ移し
// （一覧から消えたら選択を外す）、検索の一致がなく選択なしならそのまま、それ以外は現在のカーソル位置から求め直す。
// 登録欄（登録先の確定時）は常に末尾の行で、作業領域による打ち切りでも必ず残す。
// 検索欄（検索モード中のみ）は常に先頭の行に置き、一致した行の着色は組み直しのたびに判定し直す。
// 子コントロールは組み直しのたびに置き直し、入力中の内容とフォーカスはそのまま保つ。
// 新規表示では検索の Ctrl+F をホットキー登録する。（解除は hideListPopup）
// 組み直しでは Z 順を変えない。（最前面へ上げ直すと、表示中の行メニュー・終了の確認ダイアログを一覧が覆うため）
static void showListPopup(HWND trayWnd, bool refresh, const POINT* anchor) {
    HWND hWnd = ensureListWindow();
    if (!hWnd) return;

    // 登録先が確定していれば登録欄を生成する（自動判定は起動後のポーリングで確定するため、初回表示時とは限らない）
    if (!g_regEdit && !currentRegisterProject().empty())
        createRegisterControls(hWnd, GetModuleHandleW(nullptr));

    const Config& cfg = g_currentConfig;
    int visible = 0;
    auto rows = buildListRows(visible);

    // 「今日」（期日の赤判定用）と経過日数の基準日は 1 回だけ求めて全行に使う。
    // 行ごとに求めると日付境界をまたいだ瞬間に同じ一覧内で判定が揺れる
    const int todayYmd = todayJstYmd();
    const long long todayDays = todayJstDaySerial();
    auto makeItem = [&](const ListRow& row) {
        IssueItem it;
        it.id  = row.id;
        it.url = issueUrl(cfg, row.id);
        auto lbl = buildIssueLabel(row, makeDueDateView(row.dueDate, todayYmd), todayDays);
        it.label  = std::move(lbl.text);
        it.ranges = std::move(lbl.ranges);
        it.unread = row.unread;
        it.hasDue = !row.dueDate.empty();
        it.pinned = row.pinned;
        it.hidden = row.hidden;
        it.closed = row.closed;
        it.priorityHighlight = row.priorityHighlight;
        return it;
    };

    // 組み直しでキーで選んだ行を引き継ぐため、そのチケット id を控える（0 = 引き継がない）
    int keepSelectedId = 0;
    if (refresh && g_listKeySelected && g_listHotRow >= 0 && g_listHotRow < static_cast<int>(g_listLayout.size())) {
        const auto& hot = g_listLayout[static_cast<size_t>(g_listHotRow)];
        if (hot.kind == ListRowKind::Issue && hot.index < g_issueItems.size()) keepSelectedId = g_issueItems[hot.index].id;
    }

    // カーソル位置のモニタ作業領域を先に取得する。（行の打ち切り判定と位置クランプの両方に使う）
    POINT cursor;
    if (refresh) {
        cursor = g_listAnchor;
    }
    else {
        if (anchor) cursor = *anchor;
        else GetCursorPos(&cursor);
        g_listAnchor = cursor;
        g_listInOverflow = !anchor && getOverflowFlyoutRect(cursor, g_listOverflowRect);
    }
    MONITORINFO mi = { sizeof(mi) };
    const bool haveMi =
        GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &mi) != FALSE;
    // WS_BORDER の枠を差し引いたクライアント領域の高さと幅の上限（取得失敗時は制限なし）
    // 高さは収まらない行を打ち切り、幅は超えた行末が窓の端で切れる。
    RECT frame = { 0, 0, 0, 0 };
    AdjustWindowRectEx(&frame, LIST_WND_STYLE, FALSE, LIST_WND_EXSTYLE);
    const int maxClientH = haveMi
        ? static_cast<int>(mi.rcWork.bottom - mi.rcWork.top) - (frame.bottom - frame.top)
        : INT_MAX;
    const int maxClientW = haveMi
        ? static_cast<int>(mi.rcWork.right - mi.rcWork.left) - (frame.right - frame.left)
        : INT_MAX;

    // 行レイアウトの構築と全体サイズの計測
    // GetDC 失敗（GDI ハンドル枯渇）時は一覧を出さずに諦める。以降の計測が全滅し、
    // パディングの下駄だけが残った幅 20px・行高 6px の判読不能な極小ウィンドウが出るためだ。
    // 次のホバー・左クリックで再試行するので操作は失われない。
    // 行データの消去は GetDC の成功後に行う。（先に消すと、組み直しの失敗で表示中の一覧が空白になる）
    HDC hdc = GetDC(hWnd);
    if (!hdc) {
        writeLog("list: GetDC failed; popup skipped");
        return;
    }
    g_issueItems.clear();
    g_listLayout.clear();
    g_listHotRow = -1;
    int width = 0;
    int y     = 0;
    auto pushRow = [&](ListRowKind kind, int h, size_t index) {
        g_listLayout.push_back({ kind, y, h, index });
        y += h;
    };
    // テキスト行（フッタ・0 件行）の高さと幅（チケット行と同じ左 4・右 16 のパディング込み）
    // 計測は描画（drawTextRow）と同じ g_hMenuFont で行う。（DC の選択状態に依存させない）
    HFONT oldFont = static_cast<HFONT>(SelectObject(hdc, g_hMenuFont));
    TEXTMETRICW tm = {};
    GetTextMetricsW(hdc, &tm);
    const int textRowHeight = tm.tmHeight + 6;
    SelectObject(hdc, oldFont);
    auto textRowWidth = [&](const wchar_t* text) { return textWidthWithMenuFont(hdc, text) + 20; };

    const RegisterLayout rl = measureRegisterRow(hdc, tm.tmHeight, refresh);

    // 検索欄は先頭に置く。（画面下のタスクバーでは一覧が上へ伸びるため、出し入れしても既存の行の位置が変わらない）
    // 高さは登録欄のコントロール行と揃える。先に積むため、チケット行の打ち切り判定にも含まれる。
    // 検索欄とチケット行の間に区切り線は引かない。（欄の余白だけで区切りは足り、線は目障りなため。ユーザ判断）
    const bool searchShown = g_searchActive && g_searchEdit;
    int searchTop = 0;
    if (searchShown) {
        searchTop = y;
        pushRow(ListRowKind::Search, rl.ctrlH + 2 * REG_PAD, 0);
        width = (std::max)(width, SEARCH_EDIT_MIN_WIDTH + 2 * REG_PAD);
    }

    if (rows.empty()) {
        g_listFooterText.clear();
        width = (std::max)(width, textRowWidth(NO_ISSUES));
        pushRow(ListRowKind::Empty, textRowHeight, 0);
    }
    else {
        // セパレータとフッタ（と登録欄）は必ず出すため、その高さを先に予約して行を詰める
        const int tailHeight = 9 + textRowHeight + rl.tailH;
        size_t idx = 0;
        for (const auto& row : rows) {
            g_issueItems.push_back(makeItem(row));
            SIZE sz = measureIssueRow(hdc, g_issueItems.back());
            // 作業領域に収まらない行は打ち切る。（スクロールを持たないため、
            // 画面外へはみ出して操作不能な行を作らない。この打ち切りだけはバッジの計数と
            // 揃えられない。表示時のフォントとモニタに依存するためで、既定の list_limit 20 と
            // 通常の作業領域なら、list_limit に数えないピン・非表示の行が多いときに限り起きる）
            if (y + static_cast<int>(sz.cy) + tailHeight > maxClientH) {
                g_issueItems.pop_back();
                break;
            }
            width = (std::max)(width, (std::min)(static_cast<int>(sz.cx), maxClientW));
            pushRow(ListRowKind::Issue, static_cast<int>(sz.cy), idx);
            ++idx;
        }
        g_listFooterText = listFooterText(visible);
        width = (std::max)(width, textRowWidth(g_listFooterText.c_str()));
        pushRow(ListRowKind::Separator, 9, 0);  // メニューのセパレータ相当（余白込み）
        pushRow(ListRowKind::Footer, textRowHeight, 0);
    }
    applySearchHits();
    int regTop = 0;
    if (rl.enabled) {
        width = (std::max)(width, rl.minW);
        pushRow(ListRowKind::Separator, 9, 0);
        regTop = y;
        pushRow(ListRowKind::Register, rl.rowH, 0);
    }
    ReleaseDC(hWnd, hdc);

    if (rl.enabled) placeRegisterControls(rl, regTop, width, refresh);
    // 検索欄は全幅に広げる。（非表示中は隠すだけで、文字列は閉じる経路が消す）
    if (g_searchEdit) {
        if (searchShown) {
            SetWindowPos(g_searchEdit, nullptr, REG_PAD, searchTop + REG_PAD, width - 2 * REG_PAD, rl.ctrlH,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        ShowWindow(g_searchEdit, searchShown ? SW_SHOWNA : SW_HIDE);
    }

    // クライアントサイズ → ウィンドウサイズ（WS_BORDER の枠分を上乗せ）
    RECT wr = { 0, 0, width, y };
    AdjustWindowRectEx(&wr, LIST_WND_STYLE, FALSE, LIST_WND_EXSTYLE);
    const int w = wr.right - wr.left;
    const int h = wr.bottom - wr.top;
    const POINT origin = listWindowOrigin(cursor, haveMi ? &mi : nullptr, w, h);

    // SWP_NOACTIVATE でフォーカスを奪わずに表示する。組み直し（refresh）では Z 順を変えない
    SetWindowPos(hWnd, HWND_TOPMOST, origin.x, origin.y, w, h,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW | (refresh ? SWP_NOZORDER : 0));
    InvalidateRect(hWnd, nullptr, FALSE);

    if (refresh) {
        restoreHotRowAfterRefresh(hWnd, keepSelectedId);
        return;
    }
    startListWatch(trayWnd, hWnd);
}

// 一覧ポップアップを閉じる（閉じる条件は「一覧ポップアップウィンドウ」節の冒頭コメントを参照）
// カーソルがまだアイコン上にある閉じ操作では、ホバー再表示を抑止する
// （g_hoverSuppressed。NIN_POPUPCLOSE で解除）。閉じた直後の微動で NIN_POPUPOPEN が
// 再送されても開き直さないための備えだ。（再送条件は文書化されていない）
// 入力モードは非表示化より先に抜ける。（非表示化で届く WM_ACTIVATE の再入を避ける。登録欄の入力内容は保持する）
// 検索は解除して検索語も消す。（次に開いたときに前回の着色を残さない）
static void hideListPopup(HWND trayWnd) {
    if (g_listInputMode) exitListInputMode();
    if (g_listWnd) ShowWindow(g_listWnd, SW_HIDE);
    UnregisterHotKey(trayWnd, HOTKEY_ID_SEARCH);
    updateListNavHotkeys();  // 非表示になったため、キー操作のホットキーも外れる
    g_listKeySelected = false;
    g_listKeyboardOpened = false;
    g_listKeepOpen = false;
    g_searchActive = false;
    if (g_searchEdit) {
        ShowWindow(g_searchEdit, SW_HIDE);
        SetWindowTextW(g_searchEdit, L"");
    }
    g_popupShowing.store(false);
    g_listHotRow = -1;
    // ホバー起点の記録を破棄する。（クリック猶予は表示中の一覧にだけ効かせる。
    // 残すと右クリックメニュー表示中など後続の g_popupShowing = true で猶予が誤発動する）
    g_hoverShownAt = 0;
    g_hoverSuppressed = g_iconHovered;
    KillTimer(trayWnd, IDT_LIST_WATCH);
    // バッジ（未読の有無）を最新化する
    updateTrayTooltip(trayWnd);
}

// 一覧の検索を開始する（検索欄の非表示中の Ctrl+F と、開閉のショートカットキーで一覧を開いたとき）
// 先頭に検索欄を出し、入力モードへ入って検索欄へフォーカスを渡す。
// 入力モードでなかったときは、その時点の前面窓を解除時に返す先として控える。（入力の再開時に listWndProc が更新する）
// 入力モード（登録欄の入力中や、検索の解除後に入力モードが残っている間）から開いたときは控えず、解除後も入力モードに留める。
static void openListSearch(HWND trayWnd) {
    if (!g_searchEdit && !createSearchEdit(g_listWnd)) return;
    g_searchReturnFg = g_listInputMode ? nullptr : GetForegroundWindow();
    g_searchActive = true;
    showListPopup(trayWnd, true);  // 検索欄の行を足して組み直す
    if (!g_listInputMode) enterListInputMode(g_listWnd);
    SetFocus(g_searchEdit);
}

// 一覧の検索を解除する（検索欄の表示中の Ctrl+F と Esc。どちらもこの関数で同じ動作にする）
// 検索欄と着色を消して一覧は残す。入力モード中の扱いは次のとおり。
// ・ショートカットキーで開いた一覧（g_listKeyboardOpened）は入力モードに留め、一覧自体へフォーカスを渡す。
//   （カーソルが一覧から離れているため、前面窓へ返すと離脱監視が直ちに閉じる。一覧自体が上下キー・Enter・Esc を受ける）
// ・それ以外で、控えた前面窓（g_searchReturnFg）が他スレッドの窓なら、入力モードを抜けてそこへフォアグラウンドを返す。
//   （ホバー表示中の Ctrl+F で奪ったフォーカスを戻し、離脱監視に閉じる判断を任せる）
// ・どちらでもなければ入力モードに留め、件名欄（無ければ一覧自体）へフォーカスを渡す。
// 入力モードでないとき（他アプリへの切り替えで抜けた後）はフォーカスに触れない。（ユーザの切り替えを尊重する）
static void closeListSearch(HWND trayWnd) {
    g_searchActive = false;
    SetWindowTextW(g_searchEdit, L"");
    const HWND back = g_searchReturnFg;
    g_searchReturnFg = nullptr;
    if (g_listInputMode) {
        if (g_listKeyboardOpened) {
            SetFocus(g_listWnd);
        }
        else if (back && IsWindow(back) && GetWindowThreadProcessId(back, nullptr) != GetCurrentThreadId()) {
            exitListInputMode();
            SetForegroundWindow(back);
        }
        else {
            SetFocus(g_regEdit ? g_regEdit : g_listWnd);
        }
    }
    showListPopup(trayWnd, true);  // 検索欄の行を除いて組み直す
}

// 一覧の検索を切り替える（表示中の Ctrl+F。トレイウィンドウの WM_HOTKEY から呼ぶ）
// 検索欄が出ていれば解除し、出ていなければ開始する。（検索欄へ入力できる間の Esc も closeListSearch で同じく解除する）
static void toggleListSearch(HWND trayWnd) {
    if (g_searchActive) closeListSearch(trayWnd);
    else openListSearch(trayWnd);
}

// 一覧の Esc（入力モード中は listWndProc の IDCANCEL、それ以外の表示中はトレイウィンドウの WM_HOTKEY から呼ぶ）
// 入力モードの検索モード中は Ctrl+F の解除と同じく検索を解除し、それ以外は一覧を閉じる。
// Ctrl+Enter でチケットを開いて残した一覧は、入力モードを抜けているため検索モード中でも 1 回で閉じる。（spec.md の LST-4）
static void handleListEsc(HWND trayWnd) {
    if (g_searchActive && g_listInputMode) closeListSearch(trayWnd);
    else hideListPopup(trayWnd);
}

// ショートカットキーで開く一覧の基準点（新規表示時のカーソル座標の代わり）
// トレイアイコンの中心を返す。（アイコンを開いたときと同じ位置規則に乗せるため）
// アイコンがタスクバー上に無い（隠れているインジケーター内）か矩形を取れないときは、
// タスクバーの通知領域側の端（水平なら右端、垂直なら下端）を返す。タスクバーの位置も取れなければカーソル座標を返す。
// アイコン矩形は実ピクセル座標のため、PhysicalToLogicalPointForPerMonitorDPI で DPI 非対応の本プロセスの座標系
// （カーソル座標・タスクバー矩形と同じ）へ直してから使う。変換の基準はタスクバー（Shell_TrayWnd）のモニタの DPI だ。
// （本プロセスのトレイウィンドウは不可視の 0×0 で、基準にすると変換が失敗して常にタスクバーの端へ退避し、
// ホバーで開いたときと位置が食い違った。通知領域は主タスクバーにしか無いため Shell_TrayWnd で足りる）
// 変換に失敗したとき、または変換後の点がタスクバー上に無いときは、アイコン矩形を使わずタスクバーの端へ退避し、
// 退避した理由をログに残す。
// （表示スケール 100% 超・モニタ別スケールでの変換結果は実機で未確認。ずれても showListPopup が作業領域へ収める）
static POINT trayListAnchor(HWND trayWnd) {
    APPBARDATA abd = { sizeof(abd) };
    const bool haveBar = SHAppBarMessage(ABM_GETTASKBARPOS, &abd) != FALSE;
    RECT icon = {};
    if (getTrayIconRect(trayWnd, icon)) {
        POINT c = { (icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2 };
        HWND bar = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (!PhysicalToLogicalPointForPerMonitorDPI(bar ? bar : trayWnd, &c))
            writeLog("list: anchor fallback (PhysicalToLogicalPoint failed)");
        else if (haveBar && !PtInRect(&abd.rc, c))
            writeLog("list: anchor fallback (icon point outside taskbar: " + std::to_string(c.x) + "," + std::to_string(c.y) + ")");
        else
            return c;
    }
    else {
        writeLog("list: anchor fallback (Shell_NotifyIconGetRect failed)");
    }
    if (haveBar) {
        if (abd.uEdge == ABE_LEFT || abd.uEdge == ABE_RIGHT)
            return { (abd.rc.left + abd.rc.right) / 2, abd.rc.bottom - 1 };
        return { abd.rc.right - 1, (abd.rc.top + abd.rc.bottom) / 2 };
    }
    POINT pt = {};
    GetCursorPos(&pt);
    return pt;
}

// ショートカットキーでの一覧のトグル（[app] toggle_hotkey の WM_HOTKEY）
// 表示中なら閉じる。非表示ならトレイアイコンの位置に開き、検索欄へ入力できる状態にする。（Ctrl+F と同じ openListSearch）
// 無効モードへの遷移時は enterDisabledMode が登録を解除するため、isDisabled の判定は解除前に届いた分への備えだ。
// 検索欄で入力モードに入るため、カーソルが一覧から離れていても閉じず、他アプリへ切り替えると離脱監視が閉じる。
// （Ctrl+Enter でチケットを開いたときは、ブラウザへ切り替わっても残す。openListRow）
// 検索を解除しても一覧はアクティブのまま残る。（g_listKeyboardOpened）
// 無効モード中と、行メニュー・終了の確認ダイアログ・トレイの右クリックメニューの表示中は何もしない。
// （右クリックメニューは一覧を閉じて g_popupShowing を立てたままモーダルループに入る。ここで一覧を開くと、
// メニュー終了時の g_popupShowing = false が可視の一覧とフラグを食い違わせる）
static void toggleListByHotkey(HWND trayWnd) {
    if (isDisabled() || g_rowMenuOpen) return;
    if (g_popupShowing.load() && !isListPopupVisible()) return;  // トレイの右クリックメニューの表示中
    if (isListPopupVisible()) {
        hideListPopup(trayWnd);
        return;
    }
    const POINT anchor = trayListAnchor(trayWnd);
    showListPopup(trayWnd, false, &anchor);
    if (!g_popupShowing.load()) return;  // 表示に失敗した（GetDC・タイマーの失敗）
    g_hoverShownAt = 0;                   // ホバー起点ではない（クリック猶予を効かせない）
    g_listKeyboardOpened = true;
    openListSearch(trayWnd);
}

// 一覧のトグルのグローバルショートカットキーを登録する（起動時に 1 回。無効モードでは登録しない）
// 空文字は無効。書式の誤りと登録の失敗（他アプリが使用中など）は Toast とログで知らせ、アプリはそのまま動く。
static void registerToggleHotkey(HWND hWnd, const std::wstring& spec) {
    if (spec.empty()) {
        writeLog("toggle_hotkey: (disabled)");
        return;
    }
    UINT mods = 0, vk = 0;
    std::wstring reason;
    if (!parseHotkey(spec, mods, vk)) {
        reason = L"書き方が正しくありません（例：Ctrl+Shift+Win+R）";
    }
    else if (!RegisterHotKey(hWnd, HOTKEY_ID_TOGGLE, mods | MOD_NOREPEAT, vk)) {
        writeLog("toggle_hotkey: RegisterHotKey failed: " + std::to_string(GetLastError()));
        reason = L"他のアプリか Windows が同じキーを使っています";
    }
    if (reason.empty()) {
        writeLog("toggle_hotkey: " + wideToUtf8(spec));
        return;
    }
    writeLog("toggle_hotkey: not registered: " + wideToUtf8(spec));
    showToast(L"ショートカットキーを登録できません",
              L"toggle_hotkey の「" + spec + L"」は" + reason + L"。設定を変えて再起動してください", L"");
}

// 一覧行の状態（排他。行の右クリックメニューのラジオ項目に対応する）
enum class IssueRowState { Normal, Pinned, Hidden };

// チケット項目を指定の状態へ遷移させる（一覧ポップアップの行右クリックメニュー）
// g_pins・g_hiddenIds と item.pinned/hidden を更新し、当該行とフッタの件数を再描画する。
// （マーカー・グレーの描画自体は drawIssueRow が pinned/hidden を参照して行う）
// 対象は id で探す。メニューのモーダルループ中にポーリングが g_issueItems を組み直し得るため、
// 添字は使わない。一覧から消えた id、現在と同じ状態の指定は何もしない。
// 状態は排他で、非表示にするとピンは解除される。ピンの件数に上限はない。
// 取得集合外の行（クローズ・担当変更でクエリから外れた集合外ピン）はピン留めにも非表示にもしない。
// 集合外のチケットは非表示にしても一覧に出ず、pruneHidden が次のポーリングで非表示設定ごと消すため、
// 非表示は一覧に出るチケットにしか意味がない。（メニュー側も両項目を灰色にする）
// 非表示への遷移で g_unreadIds には触らない。非表示は「見なくて良い」の意思表示で
// あって既読（開いた）ではないため、非表示を解除すれば未読の太字は戻る。
// ✨・🆙 も、解除時点で new_mark_hours 時間以内なら戻る。
// 非表示中に太字・✨・🆙・未読件数へ出ないのは buildListRows の hidden 判定が担う。
// 開いたままの一覧でも同じ見え方にするため、非表示への遷移で item.unread を落とし、
// 解除では g_unreadIds の現況から復元する。
// 遷移直後の再描画では、太字は item.unread と hidden（issueRowBold）で即座に切り替わるが、
// 組み立て済みラベルが保持する ✨・🆙 は非表示中も残る。（IssueItem にマーカー用のフラグを持たせていないため。
// グレー＋取消線の行なので誤読はなく、次に一覧を開くかポーリングで組み直せば消えるため許容する）
static void setIssueState(int issueId, IssueRowState target) {
    size_t itemIndex = 0;
    while (itemIndex < g_issueItems.size() && g_issueItems[itemIndex].id != issueId) ++itemIndex;
    if (itemIndex >= g_issueItems.size()) return;

    auto& item = g_issueItems[itemIndex];
    const IssueRowState current = item.pinned ? IssueRowState::Pinned
                                : item.hidden ? IssueRowState::Hidden : IssueRowState::Normal;
    if (current == target) return;
    bool nowPinned = false, nowHidden = false, nowUnread = false;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        // 取得集合に居るかで遷移の可否が変わるため先に引く。（一覧行のラベルは省略済みで
        // 復元できないため、ピンの内容も同じ探索結果から写す）
        const Issue* cur = nullptr;
        for (const auto& is : g_issues) {
            if (is.id == issueId) {
                cur = &is;
                break;
            }
        }
        if (target != IssueRowState::Normal && !cur) {
            // ピン留め・非表示は取得集合に居る行だけ受け付ける
            // 一覧表示中にポーリングが g_issues を差し替えると、古い行が集合外になる。
            // その行をピン留めすると件名・更新日時が空のピンを保存してしまうため、
            // 何もせず次の組み直し（WM_LIST_REFRESH）に任せる。
            writeLog("issue state: #" + std::to_string(issueId) + " not in current set; skipped");
            return;
        }
        auto it = std::find_if(g_pins.begin(), g_pins.end(),
            [&](const PinEntry& p) { return p.id == issueId; });
        if (target == IssueRowState::Normal) {
            // 非表示中も g_unreadIds には残しているため、集合の現況から太字を復元する。
            // （ここで復元しないと、一覧を開き直すまで未読なのに細字のままになる）
            if (it != g_pins.end()) g_pins.erase(it);
            g_hiddenIds.erase(issueId);
            nowUnread = g_unreadIds.count(issueId) != 0;
        }
        else if (target == IssueRowState::Hidden) {
            if (it != g_pins.end()) g_pins.erase(it);
            g_hiddenIds.insert(issueId);
            nowHidden = true;  // 非表示行は太字にしない（buildListRows と同じ扱い）
        }
        else {
            // ピン留め（未読には影響しない）
            g_hiddenIds.erase(issueId);
            nowUnread = g_unreadIds.count(issueId) != 0;
            // 表示属性は IssueView の共通部分ごと複写する。（フィールド追加時の追記漏れを防ぐ）
            PinEntry p;
            static_cast<IssueView&>(p) = *cur;
            if (it == g_pins.end()) g_pins.push_back(std::move(p));
            nowPinned = true;
        }
    }
    // 描画は drawIssueRow が pinned/hidden/unread（と hasDue）を参照するため、フラグ更新と再描画だけで見た目が切り替わる
    item.pinned = nowPinned;
    item.hidden = nowHidden;
    item.unread = nowUnread;

    redrawIssueRow(itemIndex);
    refreshListFooter();
    // 遷移で必ずどちらかの集合が変わるが、片側だけの変化を追う分岐より両方の保存の方が単純で、
    // 書き出しはどちらも小さい。（tmp 経由の atomicWriteJson で破損もしない）
    savePins(g_dataDir);
    saveHidden(g_dataDir);
    // 非表示への遷移で未読が消えることがあるため、バッジを追随させる
    if (g_hWnd) PostMessage(g_hWnd, WM_UPDATE_TOOLTIP, 0, 0);
    writeLog("issue state: #" + std::to_string(item.id)
        + (nowPinned ? " pinned" : nowHidden ? " hidden" : " normal"));
}

// HTML 断片をクリップボードの CF_HTML（"HTML Format"）の書式で包む
// fragmentUtf8 は UTF-8 の HTML 断片。戻り値は UTF-8 のヘッダ＋本文で、ヘッダの各オフセットは先頭からのバイト数。
// オフセットを 10 桁ゼロ埋めの固定長にして、ヘッダ長がオフセットの値に依存しないようにする。
static std::string buildClipboardHtml(const std::string& fragmentUtf8) {
    static constexpr char kHeaderFmt[] =
        "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\n"
        "StartFragment:%010zu\r\nEndFragment:%010zu\r\n";
    static constexpr char kPrefix[] = "<html><body><!--StartFragment-->";
    static constexpr char kSuffix[] = "<!--EndFragment--></body></html>";
    // 固定長のため、仮の値で書式化した長さがそのままヘッダ長になる
    char header[160];
    const size_t headerLen = static_cast<size_t>(snprintf(header, sizeof(header), kHeaderFmt,
                                                          size_t{0}, size_t{0}, size_t{0}, size_t{0}));
    const size_t startFragment = headerLen + sizeof(kPrefix) - 1;
    const size_t endFragment   = startFragment + fragmentUtf8.size();
    const size_t endHtml       = endFragment + sizeof(kSuffix) - 1;
    snprintf(header, sizeof(header), kHeaderFmt, headerLen, endHtml, startFragment, endFragment);
    return std::string(header) + kPrefix + fragmentUtf8 + kSuffix;
}

// Markdown のリンク "[label](url)" を組み立てる
// label 中の "\"・"["・"]" はバックスラッシュでエスケープする。（件名の角括弧でリンク記法が壊れるのを防ぐ）
// url はチケット URL（Redmine の URL ＋ /issues/{id}）で丸括弧・空白を含まない前提のため、手を加えない。
static std::wstring buildMarkdownLink(const std::wstring& label, const std::wstring& url) {
    std::wstring r = L"[";
    for (wchar_t c : label) {
        if (c == L'\\' || c == L'[' || c == L']') r += L'\\';
        r += c;
    }
    return r + L"](" + url + L")";
}

// クリップボードへ文字列を置く（失敗はログのみ。ユーザには貼り付け結果で分かるため通知しない）
// html が空でなければ、同じ内容の CF_HTML（buildClipboardHtml の出力）も併せて置く。
// 貼り付け先は、リッチテキストを受けるなら HTML を、受けなければ text を使う。
static void setClipboardText(HWND owner, const std::wstring& text, const std::string& html = {}) {
    if (!OpenClipboard(owner)) {
        writeLog("clipboard: open failed");
        return;
    }
    EmptyClipboard();
    // data（NUL 終端込みで bytes バイト）を format で置く
    auto put = [](UINT format, const void* data, size_t bytes) {
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        void* p = mem ? GlobalLock(mem) : nullptr;
        if (p) {
            memcpy(p, data, bytes);
            GlobalUnlock(mem);
            // 成功時はメモリの所有がシステムへ移る。失敗時だけ自分で解放する
            if (SetClipboardData(format, mem)) mem = nullptr;
            else writeLog("clipboard: set failed, format=" + std::to_string(format));
        }
        else {
            writeLog("clipboard: alloc failed");
        }
        if (mem) GlobalFree(mem);
    };
    put(CF_UNICODETEXT, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
    if (!html.empty()) {
        const UINT cfHtml = RegisterClipboardFormatW(L"HTML Format");
        if (cfHtml) put(cfHtml, html.c_str(), html.size() + 1);
        else writeLog("clipboard: HTML Format registration failed");
    }
    CloseClipboard();
}

// ==================== チケット終了ダイアログ ====================
// 行メニュー「チケットを終了」の確認とコメント入力を 1 つのダイアログ（IDD_CLOSE_ISSUE）で行う。
// コメントは任意で、空ならステータスだけ変える。（従来の確認 MessageBox と同じ結果）

// ダイアログとの受け渡し（WM_INITDIALOG の lParam で渡し、[終了] でコメントを書き戻す）
struct CloseIssueDialogData {
    int          issueId;
    std::wstring notes;              // コメント欄の初期値。[終了] 時に入力内容へ書き換える（未 trim）
    bool         notesEmpty = true;  // コメント欄が空だったか（表示時と EN_CHANGE で更新。案内文の出し入れの判定用）
};

// コメント欄の未入力時の案内文（件名欄のキューバナーと同じく、空の間だけ灰色で表示する）
static constexpr wchar_t CLOSE_NOTES_CUE[] = L"チケット終了時のコメント（Ctrl+Enter）";
static constexpr UINT_PTR CUE_BANNER_SUBCLASS_ID = 1;  // 複数行 Edit の案内文のサブクラス識別子（SetWindowSubclass）

// 複数行 Edit の案内文表示（SetWindowSubclass。dwRefData は表示する文字列 const wchar_t*）
// EM_SETCUEBANNER は ES_MULTILINE に効かないため、既定の描画の後に、空のときだけ書式矩形へ灰色で描く。
// フォーカス中も表示する。（件名欄の EM_SETCUEBANNER の TRUE 指定と揃える）
// 空⇔非空の切り替わりでの出し入れは、既定の描画が変更箇所しか塗り直さないため、
// 親が EN_CHANGE で全体を無効化して行う。（closeIssueDlgProc）
// 重ね描きは既定の描画が塗り直した範囲（更新領域）に限る。（塗り直していない範囲へ透過で重ねると、
// 一部だけの再描画のたびに文字が濃く太って見えるため）
// 描画中はキャレットを隠す。（XOR 描画のキャレットに重ね描きすると、点滅で欠けが残るため）
static LRESULT CALLBACK cueBannerSubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                              UINT_PTR, DWORD_PTR refData) {
    if (msg == WM_PAINT) {
        // 更新領域は既定の描画（BeginPaint）が空にするため、その前に写し取る
        HRGN rgn = nullptr;
        if (GetWindowTextLengthW(hWnd) == 0) {
            rgn = CreateRectRgn(0, 0, 0, 0);
            if (rgn && GetUpdateRgn(hWnd, rgn, FALSE) <= NULLREGION) {
                DeleteObject(rgn);
                rgn = nullptr;
            }
        }
        LRESULT r = DefSubclassProc(hWnd, msg, wParam, lParam);
        if (rgn) {
            if (HDC dc = GetDC(hWnd)) {
                RECT rc;
                SendMessageW(hWnd, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&rc));
                SelectClipRgn(dc, rgn);
                HFONT old = static_cast<HFONT>(SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(hWnd, WM_GETFONT, 0, 0))));
                SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
                SetBkMode(dc, TRANSPARENT);
                HideCaret(hWnd);
                DrawTextW(dc, reinterpret_cast<const wchar_t*>(refData), -1, &rc, DT_LEFT | DT_TOP | DT_NOPREFIX | DT_WORDBREAK);
                ShowCaret(hWnd);
                SelectObject(dc, old);
                ReleaseDC(hWnd, dc);
            }
            DeleteObject(rgn);
        }
        return r;
    }
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hWnd, cueBannerSubclassProc, CUE_BANNER_SUBCLASS_ID);
    return DefSubclassProc(hWnd, msg, wParam, lParam);
}

// 終了ダイアログのプロシージャ
// コメント欄は登録欄の説明欄と同じく regDescSubclassProc で Enter＝改行、Ctrl+Enter＝終了、Esc＝キャンセルにする。
// 未入力時は cueBannerSubclassProc が案内文（CLOSE_NOTES_CUE）を表示する。
// 入力上限は説明欄と同じ REG_DESC_MAX_CHARS。（Redmine の notes は text 型で実質上限がないため UI 側で制限する）
static INT_PTR CALLBACK closeIssueDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_INITDIALOG) {
        auto* data = reinterpret_cast<CloseIssueDialogData*>(lParam);
        SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
        SetWindowTextW(hDlg, (L"#" + std::to_wstring(data->issueId) + L" を終了").c_str());
        HWND edit = GetDlgItem(hDlg, IDC_CLOSE_NOTES);
        SendMessageW(edit, EM_LIMITTEXT, REG_DESC_MAX_CHARS, 0);
        SetWindowTextW(edit, data->notes.c_str());
        SendMessageW(edit, EM_SETSEL, data->notes.size(), data->notes.size());
        data->notesEmpty = data->notes.empty();
        if (!SetWindowSubclass(edit, regDescSubclassProc, REG_DESC_SUBCLASS_ID, 0))
            writeLog("close dialog: SetWindowSubclass failed");  // Ctrl+Enter・Esc が効かないだけでボタンは使える
        if (!SetWindowSubclass(edit, cueBannerSubclassProc, CUE_BANNER_SUBCLASS_ID,
                               reinterpret_cast<DWORD_PTR>(CLOSE_NOTES_CUE)))
            writeLog("close dialog: SetWindowSubclass(cue) failed");  // 案内文が出ないだけで入力はできる
        SetFocus(edit);
        return FALSE;  // フォーカスを自分で決めたため既定の設定をさせない
    }
    if (msg == WM_COMMAND) {
        const UINT id = LOWORD(wParam);
        if (id == IDC_CLOSE_NOTES && HIWORD(wParam) == EN_CHANGE) {
            // 空⇔非空が切り替わったときだけ、案内文を出し入れするため全体を描き直す
            // （毎回の全体消去は入力のたびにちらつくため）
            auto* data = reinterpret_cast<CloseIssueDialogData*>(GetWindowLongPtrW(hDlg, DWLP_USER));
            HWND edit = reinterpret_cast<HWND>(lParam);
            const bool empty = (GetWindowTextLengthW(edit) == 0);
            if (data && empty != data->notesEmpty) {
                data->notesEmpty = empty;
                InvalidateRect(edit, nullptr, TRUE);
            }
            return TRUE;
        }
        if (id == IDOK) {
            auto* data = reinterpret_cast<CloseIssueDialogData*>(GetWindowLongPtrW(hDlg, DWLP_USER));
            data->notes = getControlText(GetDlgItem(hDlg, IDC_CLOSE_NOTES));
            EndDialog(hDlg, IDOK);
            return TRUE;
        }
        if (id == IDCANCEL) {
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
    }
    return FALSE;
}

// 終了ダイアログを表示する（メインスレッド。モーダル）
// notes はコメント欄の初期値。[終了] なら true を返し、notes をコメント欄の内容に書き換える。キャンセル・表示失敗は false。
// 所有者は前面化済みのトレイウィンドウ。（呼び出し側が閉じた後のフォアグラウンドを元の窓へ戻す）
// 表示中は一覧を無効化して操作させない。DialogBoxParamW が無効化するのは所有者だけで、
// TOPMOST の一覧は裏でクリックでき、行メニューの入れ子・登録欄の入力（モーダルループ中は
// メインループの IsDialogMessageW を通らず Tab・Enter・Esc が効かない）を許してしまうため。
static bool showCloseIssueDialog(int issueId, std::wstring& notes) {
    CloseIssueDialogData data{ issueId, notes };
    if (g_listWnd) EnableWindow(g_listWnd, FALSE);
    const INT_PTR r = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_CLOSE_ISSUE),
                                      g_hWnd, closeIssueDlgProc, reinterpret_cast<LPARAM>(&data));
    if (g_listWnd) EnableWindow(g_listWnd, TRUE);
    if (r == -1) {
        writeLog("close dialog: DialogBoxParamW failed: " + std::to_string(GetLastError()));
        return false;
    }
    if (r != IDOK) return false;
    notes = std::move(data.notes);
    return true;
}

// 一覧の行の右クリックメニューのコマンド ID（TPM_RETURNCMD で受け、トレイの IDM_* とは混ぜない）
// サブメニュー「コピー」（ID は追加順の採番で、値の連続には依存しない）
static constexpr UINT IDM_ROW_COPY_ID  = 41001;  // 番号（#123）をコピー
static constexpr UINT IDM_ROW_COPY_URL = 41002;  // チケットの URL をコピー
static constexpr UINT IDM_ROW_COPY_LINK = 41007; // 「#123 件名」を URL へのリンクとしてコピー（CF_HTML＋テキスト）
static constexpr UINT IDM_ROW_COPY_TEXT = 41008; // 「#123 件名」と URL の 2 行テキストとしてコピー
static constexpr UINT IDM_ROW_COPY_MARKDOWN = 41009; // Markdown のリンク [#123 件名](URL) としてコピー
// 状態のラジオ項目（CheckMenuRadioItem の範囲指定のため連番にする）
static constexpr UINT IDM_ROW_PIN      = 41003;
static constexpr UINT IDM_ROW_HIDE     = 41004;
static constexpr UINT IDM_ROW_NORMAL   = 41005;
static constexpr UINT IDM_ROW_CLOSE    = 41006;  // close_status_id へ更新（コメント入力を兼ねた確認ダイアログあり）
// 期日のプリセット（サブメニュー「期日」）
static constexpr UINT IDM_ROW_DUE_TODAY    = 41010;
static constexpr UINT IDM_ROW_DUE_TOMORROW = 41011;
static constexpr UINT IDM_ROW_DUE_WEEK     = 41012;  // 1 週間後（今日 + 7 日）
static constexpr UINT IDM_ROW_DUE_NONE     = 41013;  // 期日なし（due_date を null にする）
// 優先度（サブメニュー「優先度」。g_priorities の添字を加える）
static constexpr UINT IDM_ROW_PRIORITY_BASE = 41100;

// 一覧の行の右クリックメニューを表示して、選ばれた操作を実行する（メインスレッド）
// issueId は右クリックした行のチケット id、screenPt はメニューを出すスクリーン座標。
// 所有ウィンドウはトレイウィンドウとし、前面化してから開く。（前面化しないとメニュー外の
// クリックで閉じない。一覧は WS_EX_NOACTIVATE のため所有者にしない）
// TrackPopupMenu はモーダルループでメッセージを回し、その間にポーリングが一覧を組み直し得る。
// そのため対象は id で持ち、行の添字は使わない。表示中は g_rowMenuOpen で離脱監視を止める。
// （終了ダイアログの表示中も、メニューと同じ理由で立てたままにする）
// コピー系（番号・URL・テキスト・Markdown・リンク）はサブメニュー「コピー」にまとめる。
// リンクのコピーだけは CF_HTML とプレーンテキストを同時に置く。（貼り付け先に応じてリンクかテキストになる）
// 優先度・期日・終了は Redmine への更新で、startIssueUpdate へ渡す。送信中は灰色にして重ねて送らない。
// 優先度は g_priorities が空（未取得・有効 0 件）なら項目ごと出さず、終了は close_status_id 未設定なら出さない。
static void showRowContextMenu(int issueId, POINT screenPt) {
    // メニュー・終了ダイアログの表示中は入れ子で開かない。（入れ子側の終了処理が g_rowMenuOpen を戻し、
    // 外側の表示中に離脱監視が再開してしまう。終了ダイアログ中は一覧を無効化して右クリック自体を止めるが、守りとして残す）
    if (!g_hWnd || g_rowMenuOpen) return;
    // メニュー構築時点の状態（集合外の行はピン留め・非表示にできない。setIssueState を参照）
    // 優先度・クローズ済みは取得集合を優先し、集合外ピンはピンのキャッシュから引く。
    bool pinned = false, hidden = false, inSet = false, closed = false;
    int priorityId = 0;
    std::string subject;  // コピー系の表示文字列用（UTF-8）
    std::vector<PriorityEntry> priorities;
    for (const auto& it : g_issueItems) {
        if (it.id == issueId) {
            pinned = it.pinned;
            hidden = it.hidden;
            break;
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        auto cur = std::find_if(g_issues.begin(), g_issues.end(),
                                [&](const Issue& is) { return is.id == issueId; });
        inSet = (cur != g_issues.end());
        if (inSet) {
            closed     = cur->closed;
            priorityId = cur->priorityId;
            subject    = cur->subject;
        }
        else {
            auto pin = std::find_if(g_pins.begin(), g_pins.end(),
                                    [&](const PinEntry& p) { return p.id == issueId; });
            if (pin != g_pins.end()) {
                closed     = pin->closed;
                priorityId = pin->priorityId;
                subject    = pin->subject;
            }
        }
        priorities = g_priorities;  // モーダルループ中の差し替えに備え、選んだ添字の解釈用に写す
    }
    const int closeStatusId = g_currentConfig.closeStatusId;
    const UINT updateFlags  = MF_STRING | (g_issueUpdateBusy ? MF_GRAYED : 0);

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const std::wstring idText = L"#" + std::to_wstring(issueId);
    // コピー系はサブメニュー「コピー」へまとめる（親の DestroyMenu がサブメニューも破棄する）
    if (HMENU sub = CreatePopupMenu()) {
        AppendMenuW(sub, MF_STRING, IDM_ROW_COPY_ID, (L"番号（" + idText + L"）").c_str());
        AppendMenuW(sub, MF_STRING, IDM_ROW_COPY_URL, L"URL");
        AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(sub, MF_STRING, IDM_ROW_COPY_TEXT, L"テキストとしてコピー");
        AppendMenuW(sub, MF_STRING, IDM_ROW_COPY_MARKDOWN, L"Markdown としてコピー");
        AppendMenuW(sub, MF_STRING, IDM_ROW_COPY_LINK, L"リンクとしてコピー");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), L"コピー");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    const UINT stateFlags = MF_STRING | (inSet ? 0 : MF_GRAYED);
    AppendMenuW(menu, stateFlags, IDM_ROW_PIN, L"ピン留め");
    AppendMenuW(menu, stateFlags, IDM_ROW_HIDE, L"非表示");
    AppendMenuW(menu, MF_STRING, IDM_ROW_NORMAL, L"通常");
    CheckMenuRadioItem(menu, IDM_ROW_PIN, IDM_ROW_NORMAL,
                       pinned ? IDM_ROW_PIN : hidden ? IDM_ROW_HIDE : IDM_ROW_NORMAL, MF_BYCOMMAND);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    // サブメニューは AppendMenuW(MF_POPUP) で親へ渡した後、親の DestroyMenu で一緒に破棄される
    if (!priorities.empty()) {
        if (HMENU sub = CreatePopupMenu()) {
            for (size_t i = 0; i < priorities.size(); ++i) {
                const UINT id = IDM_ROW_PRIORITY_BASE + static_cast<UINT>(i);
                AppendMenuW(sub, updateFlags, id, toWide(priorities[i].name).c_str());
                if (priorities[i].id == priorityId)
                    CheckMenuRadioItem(sub, id, id, id, MF_BYCOMMAND);
            }
            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), L"優先度");
        }
    }
    if (HMENU sub = CreatePopupMenu()) {
        AppendMenuW(sub, updateFlags, IDM_ROW_DUE_TODAY, L"今日");
        AppendMenuW(sub, updateFlags, IDM_ROW_DUE_TOMORROW, L"明日");
        AppendMenuW(sub, updateFlags, IDM_ROW_DUE_WEEK, L"1 週間後");
        AppendMenuW(sub, updateFlags, IDM_ROW_DUE_NONE, L"期日なし");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), L"期日");
    }
    if (closeStatusId > 0) {
        AppendMenuW(menu, updateFlags | (closed ? MF_GRAYED : 0), IDM_ROW_CLOSE, L"チケットを終了");
    }

    // 前面化で奪うフォアグラウンドを閉じた後に返すため、元の窓を控える
    const HWND prevFg = GetForegroundWindow();
    const HWND prevFocus = GetFocus();  // 入力モード中なら、閉じた後に戻す入力欄
    g_rowMenuOpen = true;
    updateListNavHotkeys();  // メニューの上下キー・Enter とコメント欄の Enter を奪わないよう外す
    SetForegroundWindow(g_hWnd);
    const UINT cmd = static_cast<UINT>(TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD,
                                                      screenPt.x, screenPt.y, 0, g_hWnd, nullptr));
    PostMessage(g_hWnd, WM_NULL, 0, 0);  // 通知領域のメニューの定石（showTrayContextMenu と同じ）
    DestroyMenu(menu);

    // コピー系の共通素材（表示文字列は「#123 件名」、件名が空なら「#123」のみ）
    const std::wstring url   = issueUrl(g_currentConfig, issueId);
    const std::wstring label = subject.empty() ? idText : idText + L" " + toWide(subject);
    if (cmd == IDM_ROW_COPY_ID)       setClipboardText(g_hWnd, idText);
    else if (cmd == IDM_ROW_COPY_URL) setClipboardText(g_hWnd, url);
    else if (cmd == IDM_ROW_COPY_TEXT) setClipboardText(g_hWnd, label + L"\r\n" + url);
    else if (cmd == IDM_ROW_COPY_MARKDOWN) setClipboardText(g_hWnd, buildMarkdownLink(label, url));
    else if (cmd == IDM_ROW_COPY_LINK) {
        // 「#123 件名」を URL へリンクした HTML と、「#123 件名 URL」のテキストを同時に置く
        // （Google Chat などリッチテキストの貼り付け先ではリンクになり、それ以外ではテキストで貼れる）
        const std::string fragment = "<a href=\"" + wideToUtf8(escapeXml(url)) + "\">"
                                   + wideToUtf8(escapeXml(label)) + "</a>";
        setClipboardText(g_hWnd, label + L" " + url, buildClipboardHtml(fragment));
    }
    else if (cmd == IDM_ROW_PIN)      setIssueState(issueId, IssueRowState::Pinned);
    else if (cmd == IDM_ROW_HIDE)     setIssueState(issueId, IssueRowState::Hidden);
    else if (cmd == IDM_ROW_NORMAL)   setIssueState(issueId, IssueRowState::Normal);
    else if (cmd >= IDM_ROW_PRIORITY_BASE && cmd < IDM_ROW_PRIORITY_BASE + priorities.size()) {
        const int newId = priorities[cmd - IDM_ROW_PRIORITY_BASE].id;
        if (newId != priorityId)
            startIssueUpdate(issueId, buildIssueUpdateBody("priority_id", std::to_string(newId)));
    }
    else if (cmd == IDM_ROW_DUE_NONE) {
        startIssueUpdate(issueId, buildIssueUpdateBody("due_date", "null"));
    }
    else if (cmd == IDM_ROW_DUE_TODAY || cmd == IDM_ROW_DUE_TOMORROW || cmd == IDM_ROW_DUE_WEEK) {
        // 期日の基準は登録欄と同じ JST の当日
        const int days = (cmd == IDM_ROW_DUE_TODAY) ? 0 : (cmd == IDM_ROW_DUE_TOMORROW) ? 1 : 7;
        const int ymd  = addDaysYmd(todayJstYmd(), days);
        startIssueUpdate(issueId, buildIssueUpdateBody("due_date", "\"" + ymdToIsoDate(ymd) + "\""));
    }
    else if (cmd == IDM_ROW_CLOSE) {
        // 取り消しにくい操作のため終了だけ確認する。（優先度・期日は選び直せるため確認しない）
        // 確認はコメント入力を兼ねたダイアログで行い、コメントは notes として同じ PUT で送る。
        // 閉じた後のフォアグラウンドは自スレッドに残り、下の返却処理が元の窓へ戻す。
        const auto unsent = g_unsentCloseNotes.find(issueId);
        std::wstring notes = unsent != g_unsentCloseNotes.end() ? unsent->second : std::wstring{};
        if (showCloseIssueDialog(issueId, notes)) {
            g_unsentCloseNotes[issueId] = notes;
            startIssueUpdate(issueId, buildIssueCloseBody(closeStatusId, notes), closeStatusId,
                             !trimText(notes).empty());
        }
    }

    g_rowMenuOpen = false;
    updateListNavHotkeys();
    g_listOutsideTicks = 0;
    // メニューの表示中に無効モードへ遷移していたら、enterDisabledMode が見送った一覧のクローズをここで行う。
    // （残すと古いデータの一覧が開いたままで、無効化した api_key で更新を送ってしまう）
    if (isDisabled() && isListPopupVisible()) hideListPopup(g_hWnd);
    // フォアグラウンドを返す。（一覧はフォーカスを奪わない設計のため、前面化はメニューの間だけに留める）
    // メニュー外で他アプリをクリックして閉じた場合は、ユーザの切り替えを尊重して何もしない。
    // 自スレッドに残っていれば、入力モード中は一覧（登録欄のキー入力先）へ、それ以外は元の窓へ戻す。
    HWND fg = GetForegroundWindow();
    if (fg && GetWindowThreadProcessId(fg, nullptr) == GetCurrentThreadId()) {
        if (g_listInputMode && g_listWnd) {
            SetForegroundWindow(g_listWnd);
            // 元の入力欄へ戻す。（メニュー中に隠れたか無効になった欄には戻さず、WM_SETFOCUS の渡し先に任せる）
            if (prevFocus && IsChild(g_listWnd, prevFocus)
                && IsWindowVisible(prevFocus) && IsWindowEnabled(prevFocus))
                SetFocus(prevFocus);
        }
        else if (prevFg && IsWindow(prevFg)) SetForegroundWindow(prevFg);
    }
}

// redntfy.local.toml のテンプレートを生成する（既存ファイルは絶対に上書きしない）
//
// 無効モード遷移時に「設定ファイルを開く」先を保証するためのブートストラップ。
// BOM なし UTF-8・LF。内容は redntfy.toml の [redmine] セクションのコメントに準拠する。
// CREATE_NEW により既存ファイル・同時生成との競合を排他する。
// 生成失敗は警告ログのみで続行する。（redntfy.toml を直接編集する道が残るため）
static void ensureLocalTomlTemplate(const std::wstring& exeDir) {
    std::wstring path = exeDir + L"\\" + CONFIG_LOCAL_FILENAME;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;

    static const char kTemplate[] =
        "# vim: set ft=toml fenc=utf-8 ff=unix sw=4 ts=4 et :\n"
        "##################################################\n"
        "# redntfy ローカル設定ファイル\n"
        "##################################################\n"
        "# redntfy.toml と同名のキーをキー単位で上書きする。接続情報はこちらに書く。\n"
        "\n"
        "# Redmine 接続設定（url と api_key は必須）\n"
        "# url       ：Redmine の URL（http:// または https:// で始まる）\n"
        "# api_key   ：Redmine の「個人設定」→「API アクセスキー」で取得した値\n"
        "#             環境変数 REDMINE_API_KEY に値があれば、そちらを優先する。\n"
        "# query_ids ：プロジェクトを指定せずに保存したグローバル保存クエリの id を配列で指定する。\n"
        "#             省略時は自分（と所属グループ）が担当のオープンチケットを対象にする。\n"
        "[redmine]\n"
        "# url       = \"https://redmine.example.com\"\n"
        "# api_key   = \"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\"\n"
        "# query_ids = [12, 34]\n";

    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        writeLog("ensureLocalTomlTemplate: CreateFileW failed, err=" + std::to_string(GetLastError()));
        return;
    }
    DWORD written = 0;
    WriteFile(h, kTemplate, static_cast<DWORD>(sizeof(kTemplate) - 1), &written, nullptr);
    CloseHandle(h);
    writeLog("ensureLocalTomlTemplate: created template");
}

// 無効モードへ移行する（案内 Toast・設定ファイル/ブラウザ起動・トレイ表示の一式）
//
// メインスレッドから呼ぶ。（Shell_NotifyIconW をメインスレッドに限定する不変条件のため。
// ポーリングスレッドからは WM_ENTER_DISABLED の投函で本関数に委譲する）
// 呼び出し前に g_disabledReason が設定済みであること。
// 全分岐共通でセットアップガイド（定数 URL）を開き、原因別の Redmine ページ誘導と併用する。
// InvalidApiKey / InvalidQueryIds は url の有効性が検証済みの場合のみ到達するため、
// ここでの ShellExecuteW は http(s) URL しか受け取らない。
static void enterDisabledMode(HWND hWnd, DisabledReason reason,
                              const Config& cfg, const std::wstring& exeDir) {
    // 一覧のトグルのショートカットキーを解除する。（無効モードでは一覧を出さず、復帰は再起動のみのため、
    // 登録を残すと他アプリからキーを奪ったまま何もしない。起動時から無効モードなら未登録で、解除は失敗するだけ）
    UnregisterHotKey(hWnd, HOTKEY_ID_TOGGLE);
    // 表示中の一覧も閉じる。（古いデータの一覧と、登録欄・行メニュー・キー操作のホットキーを残さない）
    // 非表示のときは呼ばない。（右クリックメニューの表示中に届くと g_popupShowing を落としてしまう）
    // 行メニュー・終了の確認ダイアログの表示中（g_rowMenuOpen）も閉じない。（モーダルループの戻り後に
    // 非表示の一覧へ行の操作が走るため。一覧は無効化した api_key で更新を送るだけで実害はない）
    if (g_listWnd && IsWindowVisible(g_listWnd) && !g_rowMenuOpen) hideListPopup(hWnd);

    // 設定ファイルを開く（不在ならテンプレートを生成してから）
    ensureLocalTomlTemplate(exeDir);
    std::wstring configPath = exeDir + L"\\" + CONFIG_LOCAL_FILENAME;
    ShellExecuteW(nullptr, L"open", configPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);

    // 設定不備の解消手順を示すセットアップガイドを開く（原因別の Redmine ページ誘導と併用）
    ShellExecuteW(nullptr, L"open", GUIDE_URL, nullptr, nullptr, SW_SHOWNORMAL);

    // 原因別のブラウザ誘導と Toast（permalink 空 = ボタンなし。silent=false で OS 通知音）
    if (reason == DisabledReason::InvalidUrl) {
        showToast3(L"無効な Redmine URL",
                   L"設定ファイルに url を設定してください",
                   L"設定後は redntfy を再起動してください", L"");
    }
    else if (reason == DisabledReason::InvalidApiKey) {
        std::wstring accountUrl = cfg.redmineUrl + L"/my/account";
        ShellExecuteW(nullptr, L"open", accountUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        // 環境変数のキーは設定ファイルより優先するため、環境変数から採ったときは環境変数の修正を案内する
        showToast3(L"認証エラー",
                   cfg.apiKeyFromEnv ? L"Redmine の API アクセスキーを環境変数 REDMINE_API_KEY に設定してください"
                                     : L"Redmine の API アクセスキーを api_key に設定してください",
                   L"設定後は redntfy を再起動してください", L"");
    }
    else {
        std::wstring issuesUrl = cfg.redmineUrl + L"/issues";
        ShellExecuteW(nullptr, L"open", issuesUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        showToast3(L"設定エラー",
                   L"グローバル保存クエリ（プロジェクト未指定で保存したクエリ）の id を query_ids に設定してください",
                   L"設定後は redntfy を再起動してください", L"");
    }

    // トレイ表示を無効モードへ（アイコンは updateTrayTooltip 経由で切り替わる）
    updateTrayTooltip(hWnd);
}

// トレイ用ウィンドウプロシージャ
// トレイアイコン操作（左クリックトグル・右クリックメニュー・ホバー一覧）、一覧関連タイマー、一覧検索の Ctrl+F、
// tooltip・バッジ更新、無効モード遷移、右クリックメニューのオーナードロー（新版通知）、
// スリープ復帰・ロック解除の即時ポーリング、エクスプローラ再起動時のアイコン再登録を振り分ける。
static LRESULT CALLBACK trayWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_TRAYICON) {
        // NOTIFYICON_VERSION_4 のコールバック形式：LOWORD(lParam) がイベント種別、
        // HIWORD(lParam) がアイコン ID（単一アイコンのため未使用）、wParam がアンカー座標。
        // v4 では OS が WM_LBUTTONUP を NIN_SELECT に、WM_RBUTTONUP を WM_CONTEXTMENU に
        // 置き換えて送る。（置き換え対象外の WM_MOUSEMOVE 等は生のまま届くが使わない）
        // NIM_SETVERSION 失敗時（g_trayV4 = false）は置き換えのない旧方式となるため、
        // クリック判定を WM_LBUTTONUP / WM_RBUTTONUP へ切り替える。ホバー通知は届かず、
        // 一覧は左クリックでのみ開ける。
        // WM_CONTEXTMENU は旧方式でもキーボード操作（アプリケーションキー等）で届くため、
        // 方式によらず受ける。（メニュー位置がカーソル基準になる点は旧来からの挙動）
        // キーボード選択（NIN_KEYSELECT）は扱わない。（一覧の表示位置と離脱監視がカーソル
        // 位置基準のため、カーソルがトレイ外にあるキーボード操作では正しく機能しない。
        // 旧方式でも無反応であり、挙動を維持する）
        const UINT event = LOWORD(lParam);
        if (event == WM_CONTEXTMENU || (!g_trayV4 && event == WM_RBUTTONUP)) {
            KillTimer(hWnd, IDT_HOVER_TRIGGER);  // 保留中のホバートリガーを取消（クリック優先）
            showTrayContextMenu(hWnd);
        }
        else if (g_trayV4 ? (event == NIN_SELECT) : (event == WM_LBUTTONUP)) {
            KillTimer(hWnd, IDT_HOVER_TRIGGER);  // 同上
            handleTrayLeftClick(hWnd);
        }
        else if (event == NIN_POPUPOPEN) {
            // OS のホバー検出。カーソルがアイコン上に留まったと OS が判定した時点で届く。
            // hover_delay_ms はここからの追加遅延として効かせる。
            // 抑止判定（無効モード・トグル OFF・一覧かトレイの右クリックメニューの表示中・再表示抑止）は handleTrayHover が
            // 行うため、ここでは該当時にタイマーを張らないだけの早期判定とする
            g_iconHovered = true;
            if (!isDisabled() && g_hoverPopupEnabled.load()
                && !g_popupShowing.load() && !g_hoverSuppressed) {
                DWORD delay = g_hoverDelayMs.load();
                if (delay == 0) {
                    KillTimer(hWnd, IDT_HOVER_TRIGGER);
                    handleTrayHover(hWnd);
                }
                else {
                    SetTimer(hWnd, IDT_HOVER_TRIGGER, delay, nullptr);
                }
            }
        }
        else if (event == NIN_POPUPCLOSE) {
            // カーソルがアイコンを離れた。遅延中の表示予約と明示クローズ後の再表示抑止を
            // 解除する。表示済みの一覧はここでは閉じない。（アイコンから一覧へカーソルを
            // 移す途中でも届くため、閉じ判定は IDT_LIST_WATCH の離脱監視に任せる）
            g_iconHovered     = false;
            g_hoverSuppressed = false;
            KillTimer(hWnd, IDT_HOVER_TRIGGER);
        }
        return 0;
    }
    if (msg == WM_HOTKEY && wParam == HOTKEY_ID_TOGGLE) {
        toggleListByHotkey(hWnd);  // 一覧の表示・非表示の切り替え（[app] toggle_hotkey）
        return 0;
    }
    if (msg == WM_HOTKEY && wParam == HOTKEY_ID_SEARCH) {
        // 一覧の表示中だけ登録している Ctrl+F。行メニュー・終了の確認ダイアログの表示中は、
        // モーダルループ越しに一覧を前面化するとメニューやダイアログを覆うため無視する。
        if (isListPopupVisible() && !g_rowMenuOpen) toggleListSearch(hWnd);
        return 0;
    }
    if (msg == WM_HOTKEY && (wParam == HOTKEY_ID_NAV_UP || wParam == HOTKEY_ID_NAV_DOWN
                             || wParam == HOTKEY_ID_NAV_ENTER || wParam == HOTKEY_ID_NAV_CTRL_ENTER
                             || wParam == HOTKEY_ID_NAV_ESC)) {
        // 一覧の表示中（入力モード以外）だけ登録している上下キー・Enter・Esc。（updateListNavHotkeys）
        // 登録を外す直前にキューへ入った分が後から届き得るため、登録条件を満たすときだけ処理する。
        if (!g_navHotkeysRegistered) return 0;
        if (wParam == HOTKEY_ID_NAV_UP)        moveListSelection(-1);
        else if (wParam == HOTKEY_ID_NAV_DOWN) moveListSelection(1);
        else if (wParam == HOTKEY_ID_NAV_ESC)  handleListEsc(hWnd);
        else openListRow(g_listHotRow, wParam == HOTKEY_ID_NAV_CTRL_ENTER);
        return 0;
    }
    if (msg == WM_TIMER && wParam == IDT_HOVER_TRIGGER) {
        // ワンショット化：発火したら即座に殺してから表示に進む
        KillTimer(hWnd, IDT_HOVER_TRIGGER);
        handleTrayHover(hWnd);
        return 0;
    }
    if (msg == WM_TIMER && wParam == IDT_LIST_WATCH) {
        POINT pt;
        GetCursorPos(&pt);
        if (g_listWnd && IsWindowVisible(g_listWnd)) {
            if (g_rowMenuOpen) {
                g_listOutsideTicks = 0;  // 行メニュー表示中は離脱と数えない（g_rowMenuOpen を参照）
                return 0;
            }
            if (g_listInputMode) {
                // 入力モード中は離脱で閉じない。（入力中にカーソルが外れても消さない。
                // 離脱で閉じるのは、非アクティブ化で入力モードを抜けた後だけ）
                // ただしフォアグラウンドが自スレッドの窓（一覧・登録欄・DTP のカレンダー）でなければ
                // ここで入力モードを抜ける。カレンダーを開いたまま他アプリへ切り替わると、一覧自身には
                // WM_ACTIVATE が届かず入力モードが残るため、タイマー側で検出する。
                // （抜けた tick は離脱と数えず、次の tick から離脱監視に移る）
                HWND fg = GetForegroundWindow();
                if (!fg || GetWindowThreadProcessId(fg, nullptr) != GetCurrentThreadId())
                    exitListInputMode();
                g_listOutsideTicks = 0;
                return 0;
            }
            // 表示中：アイコンとポップアップの両方から離れた状態が連続したら閉じる。（g_listKeepOpen の間は除く）
            // アイコン上の判定は多層防御とする。OS のホバー状態（g_iconHovered。高 DPI でも
            // 正しい）と、アイコン矩形との突き合わせ（100% 環境と旧方式フォールバックで正しい）
            // のどちらかが成立すればアイコン上とみなす。片方の弱点をもう片方が補う。
            // ポップアップ矩形は自プロセスの座標系（GetWindowRect と GetCursorPos が同じ空間）
            // のため、突き合わせで常に正しく判定できる
            bool onIcon = g_iconHovered;
            RECT icon = {};
            if (!onIcon && getTrayIconRect(hWnd, icon) && PtInRect(&icon, pt)) {
                onIcon = true;
            }
            RECT wnd = {};
            GetWindowRect(g_listWnd, &wnd);
            if (onIcon || PtInRect(&wnd, pt)) {
                g_listOutsideTicks = 0;
                g_listKeepOpen = false;
            }
            else if (!g_listKeepOpen && ++g_listOutsideTicks >= LIST_LEAVE_TICKS) {
                hideListPopup(hWnd);
            }
        }
        else {
            KillTimer(hWnd, IDT_LIST_WATCH);  // 非表示の迷子タイマーは止める
        }
        return 0;
    }
    if (msg == WM_UPDATE_TOOLTIP) {
        updateTrayTooltip(hWnd);
        return 0;
    }
    // ポーリングスレッドからの無効モード遷移依頼（Toast・ブラウザ誘導・トレイ更新を実施）
    if (msg == WM_ENTER_DISABLED) {
        enterDisabledMode(hWnd, static_cast<DisabledReason>(wParam), g_currentConfig, g_exeDir);
        return 0;
    }
    // ポーリングスレッドからの組み直し依頼（閉じている一覧は次に開いた時点で組み立てるため何もしない）
    if (msg == WM_LIST_REFRESH) {
        if (isListPopupVisible()) showListPopup(hWnd, true);
        return 0;
    }
    // 登録スレッドの完了通知（成功なら件名・説明をクリアして説明欄を閉じ、即時ポーリングで新チケットを一覧へ反映する）
    if (msg == WM_REGISTER_DONE) {
        g_registerBusy = false;
        if (wParam && g_regEdit) {
            SetWindowTextW(g_regEdit, L"");
            SetWindowTextW(g_regDesc, L"");
            SendMessageW(g_regDescToggle, BM_SETCHECK, BST_UNCHECKED, 0);
            resetRegisterDate();
            resetRegisterPriority();
            g_reflectPoll.store(true);
            if (isListPopupVisible()) showListPopup(hWnd, true);  // 説明欄を閉じた行高で組み直す
        }
        updateRegisterControls();
        const bool searchFocused = g_searchActive && GetFocus() == g_searchEdit;
        // ショートカットキーで開いた一覧で、一覧自体が行選択のキーを受けている（WM_SETFOCUS と同じ条件）
        const bool rowFocused = g_listKeyboardOpened && !g_searchActive && GetFocus() == g_listWnd;
        if (g_listInputMode && g_regEdit && !g_rowMenuOpen && !searchFocused && !rowFocused)
            SetFocus(g_regEdit);  // 送信中の無効化で失ったフォーカスを戻す
        return 0;
    }
    // 行メニューからの更新の完了通知（変更がサーバーに残り得る場合に、即時ポーリングで一覧へ反映する。
    // 終了の要求が受理されたチケットは、再入力用に残したコメントを消す）
    if (msg == WM_ISSUE_UPDATE_DONE) {
        g_issueUpdateBusy = false;
        g_unsentCloseNotes.erase(static_cast<int>(lParam));
        if (wParam) g_reflectPoll.store(true);
        return 0;
    }
    if (msg == WM_COMMAND) {
        handleTrayCommand(LOWORD(wParam));
        return 0;
    }
    // オーナードローは右クリックメニューのバージョン更新通知行のみ（一覧は自前ウィンドウ描画）
    if (msg == WM_MEASUREITEM) {
        auto* mis = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (mis->CtlType == ODT_MENU && mis->itemID == IDM_OPEN_GITHUB) {
            measureVersionMenuItem(hWnd, mis);
            return TRUE;
        }
    }
    if (msg == WM_DRAWITEM) {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (dis->CtlType == ODT_MENU && dis->itemID == IDM_OPEN_GITHUB) {
            drawVersionMenuItem(dis);
            return TRUE;
        }
    }
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    // ログオフ・シャットダウン。本処理から戻ると OS がいつでもプロセスを終えるため、ここでミュートの解除を待つ。
    if (msg == WM_ENDSESSION && wParam) {
        g_shutdownRequested = true;
        for (int i = 0; i < 30 && g_ducking.load(); ++i) Sleep(100);
        PostQuitMessage(0);
        return 0;
    }
    // スリープ復帰・ロック解除：即時ポーリングをトリガー（復帰起点の失敗時は Toast を抑止する。g_resumePoll を参照）
    if ((msg == WM_POWERBROADCAST && wParam == PBT_APMRESUMEAUTOMATIC) ||
        (msg == WM_WTSSESSION_CHANGE && wParam == WTS_SESSION_UNLOCK)) {
        if (msg == WM_POWERBROADCAST) g_resumePoll.store(true);
        g_forcePoll.store(true);
        writeLog(msg == WM_POWERBROADCAST ? "resume from sleep" : "session unlock");
        return msg == WM_POWERBROADCAST ? TRUE : 0;
    }
    if (WM_TASKBAR_CREATED != 0 && msg == WM_TASKBAR_CREATED) {
        addTrayIcon(hWnd);
        updateTrayTooltip(hWnd);  // バッジ状態とツールチップをエクスプローラ再起動後も復元
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

// 非表示トップレベルウィンドウを作成してトレイメッセージ受信に使用する
// HWND_MESSAGE ではなく nullptr 親（トップレベル）にすることで WM_POWERBROADCAST を受信できる
// 失敗時は nullptr を返す。（GetLastError 込みでログを残す）トレイ UI はこのアプリの
// 唯一の操作面かつ唯一の終了経路のため、呼び出し側は失敗時に常駐へ進まず終了すること。
// （ウィンドウ無しでメッセージループに入ると、終了手段のない不可視常駐になる）
static HWND createTrayWindow() {
    const std::wstring className = instanceName(TRAY_CLASS_NAME);
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = trayWndProc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.lpszClassName = className.c_str();
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        writeLog("RegisterClassExW failed: " + std::to_string(GetLastError()));
        return nullptr;
    }
    HWND hWnd = CreateWindowExW(0, className.c_str(), nullptr, 0,
        0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hWnd)
        writeLog("CreateWindowExW failed: " + std::to_string(GetLastError()));
    return hWnd;
}

// ==================== ポーリングの後処理と通知 ====================

// ネットワークインターフェース変化コールバック
//
// MibAddInstance（新規追加）と MibParameterNotification（パラメータ変更）で発火する。
// MibParameterNotification はルーティング変更等でも頻発するが、60 秒クールダウン期間中の
// トリガーはポーリングループでスキップされる。（クールダウン後に 1 回ポーリングが走る）
// MibDeleteInstance（切断）は無視する。後続の MibAddInstance で対応されるため不要。
// ※ システムスレッドプールから呼ばれるため、ここでは atomic 操作のみ行う。
static VOID WINAPI onNetworkChange(PVOID, PMIB_IPINTERFACE_ROW, MIB_NOTIFICATION_TYPE type) {
    if (type != MibAddInstance && type != MibParameterNotification) return;
    g_forcePoll.store(true);
}

// ピン留めの鮮度維持
//
// 取得集合に居るピンは集合側の内容で更新し、集合から外れたピン（クローズ・担当変更等）は
// 個別取得で最新化する。（集合外ピンの件数分の HTTP/ポーリング）個別取得の失敗時（削除済み・
// 接続エラー）は前回キャッシュの内容のまま表示を継続する。
static void refreshPins(const std::wstring& dataDir, const Config& cfg,
                        const std::vector<Issue>& issues, const std::vector<int>& groupIds,
                        bool groupIdsResolved)
{
    std::vector<PinEntry> pinsSnapshot;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        pinsSnapshot = g_pins;
    }
    bool changed = false;
    std::unordered_map<int, const Issue*> byId;
    for (const auto& is : issues) byId[is.id] = &is;
    for (auto& p : pinsSnapshot) {
        if (g_shutdownRequested) return;  // 個別取得は HTTP を伴うため中断可能にする
        Issue fetched;
        const Issue* src = nullptr;
        auto it = byId.find(p.id);
        if (it != byId.end()) {
            src = it->second;
        }
        else if (fetchIssue(cfg, p.id, fetched)) {
            // 個別取得分にもグループ担当を付与する（取得集合と同じ判定を通す）
            fetched.assignedToGroup = isGroupAssignee(groupIds, fetched.assignedToId);
            src = &fetched;
        }
        if (!src) continue;
        // 反映後の姿を候補として組み、元の値と 1 回だけ比較する。（変更検知と反映の列挙を一元化）
        PinEntry candidate = p;
        candidate.subject     = src->subject;
        // project は journals と違って include 不要で常に含まれるため、updaterDisplay の
        // ような「非空のときだけ更新」ガードは要らない。（別プロジェクトへの移動を追随する）
        candidate.projectName = src->projectName;
        candidate.updatedOn   = src->updatedOn;
        candidate.closed      = src->closed;
        candidate.dueDate     = src->dueDate;
        // 作成日と優先度は取得集合・個別取得のどちらにも常に含まれる。（未解決状態なし）
        candidate.createdOn   = src->createdOn;
        candidate.priorityId  = src->priorityId;
        // トラッカー判定は設定との照合だけで決まり、グループ判定のような未解決状態がない
        candidate.isBugTracker = src->isBugTracker;
        // 判定集合が未解決の間はグループフラグを書き込まない。空集合との突合結果（全 false）で
        // 保存済みの true を潰してしまうため。（解決後のポーリングで追いつく）
        if (groupIdsResolved) candidate.assignedToGroup = src->assignedToGroup;
        // 最終更新者・起票者・最後のコメント投稿者は src 側で確定している場合だけ書き込む。集合外ピンの個別取得
        // （fetchIssue）は journals を含まず updaterDisplay が空のため、保存済みの値を保つ
        if (!src->updaterDisplay.empty()) {
            candidate.updaterDisplay   = src->updaterDisplay;
            candidate.updaterFirst     = src->updaterFirst;
            candidate.authorDisplay    = src->authorDisplay;
            candidate.commenterDisplay = src->commenterDisplay;
        }
        if (candidate != p) {
            p       = candidate;
            changed = true;
        }
    }
    if (!changed) return;

    // HTTP 中に WndProc スレッドがトグルした可能性があるため、丸ごと置換せず
    // id 一致分のフィールドだけを書き戻す（追加・削除を失わない）
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (auto& gp : g_pins) {
            for (const auto& sp : pinsSnapshot) {
                // id 一致分は丸ごと代入で足りる。（id は等しく、残りは全て更新対象）
                // フィールド単位に複写すると、PinEntry へ項目を足したときに追記を忘れて
                // ポーリングの更新結果が黙って捨てられる
                if (gp.id == sp.id) {
                    gp = sp;
                    break;
                }
            }
        }
    }
    savePins(dataDir);
}

// 非表示チケットの自動削除
// ポーリング成功時に呼び、取得集合に無い id を g_hiddenIds から取り除いて保存する。
// クローズ・担当変更等でクエリから外れたチケットの非表示設定を残さないための掃除。
// 同じチケットが後日クエリへ戻ったときは通常状態で再出現する。（改めて非表示にすれば良い）
// fetchIssues は 1 クエリでも失敗すると全体を失敗にするため、成功時の issues は完全な集合で
// 誤削除は起きない。（本関数は成功パスからのみ呼ぶこと）
static void pruneHidden(const std::wstring& dataDir, const std::vector<Issue>& issues) {
    bool changed = false;
    {
        std::unordered_set<int> current;
        for (const auto& is : issues) current.insert(is.id);
        std::lock_guard<std::mutex> lk(g_mtx);
        for (auto it = g_hiddenIds.begin(); it != g_hiddenIds.end();) {
            if (current.count(*it) == 0) {
                writeLog("hidden: pruned #" + std::to_string(*it) + " (left query set)");
                it = g_hiddenIds.erase(it);
                changed = true;
            }
            else {
                ++it;
            }
        }
    }
    if (changed) saveHidden(dataDir);
}

// 通知理由（1 件時の Toast 文言切替とログ内訳に使う）
enum class NotifyKind { New, Updated, QueryEntered };

// 通知対象 1 件（prev の再検索を省くため理由を持たせる）
struct NotifyTarget {
    const Issue* issue = nullptr;
    NotifyKind   kind  = NotifyKind::Updated;
    std::string  updaterName;  // Toast に添える表示名。新規は前回ポーリング以降の更新者
                               //（居なければ起票者）、更新は最終更新者。クエリ流入は空。
};

// now に有り prev に無いクエリ id があるか（＝新たなクエリへの流入があるか）
// known（前回追跡していたクエリ id）に無いクエリは流入と見なさない。query_ids に追加した
// 直後、そのクエリの全件が「更新」通知になるのを防ぐため。（v1 移行と同じ「黙って採用」方針）
static bool hasNewQueryEntry(const std::vector<int>& now, const std::vector<int>& prev,
                             const std::vector<int>& known)
{
    for (int q : now) {
        if (std::find(prev.begin(), prev.end(), q) != prev.end()) continue;
        if (std::find(known.begin(), known.end(), q) == known.end()) continue;
        return true;
    }
    return false;
}

// 通知対象を選定する（I/O・共有状態の変更を持たない純粋ロジック。単体テスト対象）
//
// 前回状態（state.json）と突合して「新規流入」「updated_on の進行」「既知チケットの
// 新クエリ流入」を検知する。クエリ流入は「更新」として通知する。ただし前回追跡して
// いなかったクエリについては、そのクエリへの流入も、そのクエリだけに属するチケットの
// 新規流入も検知しない。（設定追加直後の通知の嵐を防ぐ）
// 自分が起票したチケットの流入は author.id で、自分の操作による更新と自分の更新が原因の
// 流入は、一覧取得時点の updated_on を作った journal の更新者 id で除外する。（myUserId == 0 のときは除外せず通知側に倒す）
// 自分の起票でも、前回ポーリング以降の更新者が他人と確定した流入は通知する。（他人が担当を自分へ戻した、再オープンしたなど）
// 最後の更新が自分でも、前回ポーリング以降に未返信の他人の主要変更（otherChangerId）があれば抑止せず、
// その投稿者を更新者として通知する。（自分の更新が他人の更新を隠して、通知が失われるのを防ぐ）
// この抑止は muteOwnChanges で一括 ON/OFF できる。OFF なら自分の起票・更新も通知する。
// 担当者フィルタ ON なら、自分が担当でないチケットもあわせて除外する。
// バージョンフィルタ ON なら、fixed_version 未指定かつ期日なしのチケットもあわせて除外する。（バージョン欄が無いチケットは除外しない）
// hiddenIds（非表示チケット）は「見なくて良い」の意思表示のため無条件に除外する。
// （state.json への記録は呼び出し側が全件で行うので、非表示解除時に溜まった更新が
// 一斉通知される「通知の嵐」は起きない）
// mutedOwn（任意）には自分の操作として抑止した件数を書き戻す。「今すぐ更新」の応答 Toast が
// 「更新はあったが自分の操作だった」と「更新がなかった」を出し分けるために使う。
// フィルタ・非表示による除外は数えない。（それらは「見なくて良い」の意思表示で、更新の
// 有無を知らせる対象ではない）
// issues の最終更新者は resolveUpdaters が確定済みであることを前提とする。
// 戻り値の NotifyTarget::issue は issues の要素を指す。（issues より長く保持しない）
// 終了要求による中断は nullopt を返す。（呼び出し側は state.json を書かずに抜ける）
static std::optional<std::vector<NotifyTarget>> selectNotifyTargets(
    const std::vector<Issue>& issues, const PollState& prev,
    bool muteOwnChanges, int myUserId,
    const std::unordered_set<int>& hiddenIds = {}, int* mutedOwn = nullptr)
{
    std::vector<NotifyTarget> targets;
    int muted = 0;
    for (const auto& is : issues) {
        if (g_shutdownRequested) return std::nullopt;
        // 非表示チケットは通知しない
        if (hiddenIds.count(is.id) != 0) continue;
        // 担当者フィルタで外れたチケットは通知しない
        if (!passesAssigneeFilter(is)) continue;
        // バージョン未指定は「将来の課題」なので通知しない（期日あり・バージョン欄なしは通す）
        if (!passesVersionFilter(is)) continue;
        const bool ownUpdate       = myUserId != 0 && is.updaterId == myUserId;
        const bool othersBeforeOwn = ownUpdate && is.otherChangerId != 0;
        const std::string& updaterName =
            muteOwnChanges && othersBeforeOwn ? is.otherChangerName : is.updaterName;
        auto it = prev.issues.find(is.id);
        if (it == prev.issues.end()) {
            // 前回追跡していたクエリのいずれにも属さないチケットは、query_ids へ追加した
            // 直後のクエリ固有の既存チケットなので黙って採用する。（既知チケットの流入抑止と
            // 同じ方針。通知するとサマリ Toast・通知音・未読バッジが件数分跳ね上がる）
            // v1 移行時は knownQueries が空で判定できないため、従来どおり通知側に倒す。
            bool inKnown = prev.knownQueries.empty();
            for (int q : is.queryIds) {
                if (std::find(prev.knownQueries.begin(), prev.knownQueries.end(), q)
                        != prev.knownQueries.end()) {
                    inKnown = true;
                    break;
                }
            }
            if (!inKnown) continue;
            // 取得開始と同じ秒は「以降」に含める。polled_on と updated_on は共に秒精度で、
            // 取得開始と同じ秒の更新は次回に同値で現れるため。（同じ秒に取得済みの
            // チケットは prev.issues にあり、この分岐には来ない）
            const bool recentUpdate   = !prev.polledOn.empty() && is.updatedOn >= prev.polledOn;
            const bool updatedByOther = recentUpdate && is.updaterId != 0 && (!ownUpdate || othersBeforeOwn);
            // 新規流入（自分の起票は、他人の直近の更新による流入を除いて通知しない。muteOwnChanges OFF なら通知に倒す）
            if (muteOwnChanges && myUserId != 0 && is.authorId == myUserId && !updatedByOther) {
                ++muted;
                continue;
            }
            // 自分の更新が原因の流入は通知しない。既存チケットは自分の操作（期日削除等）で
            // 保存クエリの条件に入り直すことがある。起票者チェックだけでは弾けないため、
            // 前回ポーリングの取得開始以降に更新されたチケットは最終更新者でも判定する。
            // それより古い更新の流入は時間経過（期日接近等）によるもので、最終更新者が
            // 自分でも通知する。（既知チケットのクエリ流入の扱いと揃える）
            // polled_on の無い旧形式 state.json では判定せず通知側に倒す。
            if (muteOwnChanges && recentUpdate && ownUpdate && !othersBeforeOwn) {
                ++muted;
                continue;
            }
            // 表示名も同じ基準で選ぶ。直近の更新が原因の流入はその更新者、時間経過の流入は
            // 起票者を出す。（古い最終更新者を「新規：○○」と出すと起票者と誤読される）
            targets.push_back({&is, NotifyKind::New,
                recentUpdate && !updaterName.empty() ? updaterName : is.authorName});
            continue;
        }
        const StateEntry& pv = it->second;
        bool updated = is.updatedOn > pv.updatedOn;
        // 既知チケットの新クエリ流入（期限が近づいて期限クエリに入った等）。「更新」扱いで通知する
        bool entered = pv.hasQueries
            && hasNewQueryEntry(is.queryIds, pv.queryIds, prev.knownQueries);
        if (!updated && !entered) continue;
        // 自分の操作による更新は通知しない。（muteOwnChanges OFF なら通知に倒す）
        // 最終更新者は resolveUpdaters が確定済み。
        // updated_on が進んでいない純粋な流入では判定しない：時間経過による流入が典型で
        // 「自分の操作」ではないため。（クエリ流入の Toast は更新者名も出さない）
        if (muteOwnChanges && updated && ownUpdate && !othersBeforeOwn) {
            ++muted;
            continue;
        }
        targets.push_back({&is, updated ? NotifyKind::Updated : NotifyKind::QueryEntered,
                           updated ? updaterName : std::string()});
    }
    if (mutedOwn) *mutedOwn = muted;
    return targets;
}

// 選定済みの通知対象をユーザへ届ける（未読記録・Toast・通知音・内訳ログ）
// targets は 1 件以上を前提とする。Toast の失敗（showToast がログに残す）でも通知音は続行する。
// （音と未読バッジだけでも更新の発生は伝わるため）
// 未読の記録（g_unreadIds）は Toast より先に行い、今回の取得の後に開いたチケットを除く。（一覧から開いたチケットを、後から未読に戻さないため）
static void emitNotifications(const Config& cfg, const std::vector<NotifyTarget>& targets) {
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (const auto& t : targets) {
            if (g_openedSinceFetch.count(t.issue->id) == 0) g_unreadIds.insert(t.issue->id);
        }
    }
    if (targets.size() == 1) {
        // 1 件：チケット番号＋件名を出し、クリックでそのチケットを開く。
        // 種別に更新者名を添える。（例「更新：山田太郎」。名前が取れない場合は種別のみ）
        const NotifyTarget& nt = targets[0];
        const Issue* t = nt.issue;
        std::wstring kind = nt.kind == NotifyKind::New ? L"新規" : L"更新";
        if (!nt.updaterName.empty()) kind += L"：" + toWide(nt.updaterName);
        showToast(L"#" + std::to_wstring(t->id) + L" " + toWide(t->subject),
                  kind, issueUrl(cfg, t->id));
    }
    else {
        // 複数件：合計件数のみのサマリ 1 通とし、クリックで代表画面（queryUrl）を開く
        showToast(L"チケットが " + std::to_wstring(targets.size()) + L" 件更新されました",
                  L"",
                  queryUrl(cfg));
    }
    // 通知音（ミーティング中ミュートの判定は発火時点の状態で行う）
    if (g_soundEnabled.load() && !(g_muteInMeeting.load() && isMeetingActive()))
        launchSound(cfg);
    int nNew = 0, nUpd = 0, nEnt = 0;
    for (const auto& t : targets) {
        if (t.kind == NotifyKind::New)          ++nNew;
        else if (t.kind == NotifyKind::Updated) ++nUpd;
        else                                    ++nEnt;
    }
    // 内訳を残すのは、クエリ流入だけで通知が出た回を後から切り分けるため
    writeLog("notify: " + std::to_string(targets.size()) + " issue(s) (new="
        + std::to_string(nNew) + " updated=" + std::to_string(nUpd)
        + " entered=" + std::to_string(nEnt) + ")");
}

// ポーリング結果の処理（共有状態の公開 → 通知対象の選定 → 通知 → 状態保存）
//
// 選定基準は selectNotifyTargets、通知内容は emitNotifications のコメントを参照。
// ベースライン未確立（初回起動・state.json 破損）の場合は通知せず状態保存のみ行う。
// 終了要求で選定が中断された場合は state.json を書かずに抜ける。前回のまま残るため、
// 未通知分は次回ポーリングで再検知される。（通知は失われない）
// prev は呼び出し側が loadState で読んだ前回状態。（resolveUpdaters のキャッシュと共有するため外で読む）
// polledOn は今回の取得開始時刻で、saveState にそのまま渡す。
// 戻り値：通知した件数と、自分の操作として抑止した件数。「今すぐ更新」の応答 Toast の出し分けに使う。
// ベースライン未確立・中断時はどちらも 0。
struct PollOutcome {
    int notified = 0;  // 通知対象と判定した件数（0 は通知 Toast なし）
    int mutedOwn = 0;  // 自分の操作として通知を抑止した件数
};
static PollOutcome deliverPollResults(const std::wstring& dataDir, const Config& cfg,
                                      const std::vector<Issue>& issues, const PollState& prev,
                                      const std::string& polledOn)
{
    // 一覧・バッジ用の共有状態を更新する
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_issues = issues;
    }

    if (!prev.baseline) {
        // 保存失敗を放置すると baseline が永久に確立せず無言で通知ゼロになるため、Toast で知らせる
        // （データディレクトリが書き込み不可の場合など、ログ自体が残せない環境を想定）
        if (!saveState(dataDir, cfg, issues, polledOn))
            showErrorToast(L"状態保存エラー", L"state.json を書き込めません。%LOCALAPPDATA%\\redntfy の書き込み権限を確認してください");
        if (g_hWnd) PostMessage(g_hWnd, WM_UPDATE_TOOLTIP, 0, 0);
        writeLog("baseline established (" + std::to_string(issues.size()) + " issues)");
        return {};
    }

    // 旧形式からの移行と query_ids への追加分をログに残す。
    // どちらも「流入検知を見送った回」で、通知が出ないことの説明になる
    if (prev.knownQueries.empty()) {
        writeLog("state: v1 format (no query membership), adopting membership silently");
    }
    else {
        for (int q : trackedQueryIds(cfg)) {
            if (std::find(prev.knownQueries.begin(), prev.knownQueries.end(), q)
                    == prev.knownQueries.end())
                writeLog("state: query " + std::to_string(q)
                    + " newly tracked, adopting membership silently");
        }
    }

    // 非表示チケットは通知から除外する。（スナップショットを取り、選定中のロック競合を避ける）
    std::unordered_set<int> hiddenIds;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        hiddenIds = g_hiddenIds;
    }
    int mutedOwn = 0;
    auto targets = selectNotifyTargets(issues, prev, g_muteOwnChanges.load(), g_myUserId.load(),
                                       hiddenIds, &mutedOwn);
    if (!targets) return {};  // 終了要求による中断

    if (!targets->empty()) emitNotifications(cfg, *targets);

    // 保存に失敗すると次回も同じ更新を再検知して通知が重複するため、Toast で知らせる
    if (!saveState(dataDir, cfg, issues, polledOn))
        showErrorToast(L"状態保存エラー", L"state.json を書き込めません。通知が重複する可能性があります");
    if (g_hWnd) PostMessage(g_hWnd, WM_UPDATE_TOOLTIP, 0, 0);

    return {static_cast<int>(targets->size()), mutedOwn};
}

// 「今すぐ更新」の応答 Toast
//
// 明示のユーザ操作に対し、通知した更新がなかったことを 1 行で知らせる。
// mutedOwn（自分の操作として抑止した件数）が非 0 なら、その件数を添える。
// 「新しい更新はありません」だけでは、自分が直前に起票・更新したチケットが取得できたのか
// 判別できないため。（フィルタ・非表示で除外した分は数えない。selectNotifyTargets を参照）
// 「更新が完了しました」等の正常終了文言や未処理件数は出さない。
// （件数は一覧フッタが担うため、Toast に出すと二重表示になる）
// 更新を検知した回は通知 Toast 自体が応答の合図になるため、呼び出し側で出し分ける。
// 通知音は鳴らさない。（チケットの更新通知と違い、ユーザが待っている場面での応答のため）
static void showPollDoneToast(int mutedOwn)
{
    if (mutedOwn > 0)
        showToast(L"自分の操作による更新 " + std::to_wstring(mutedOwn) + L" 件（通知なし）",
                  L"", L"", true);
    else
        showToast(L"新しい更新はありません", L"", L"", true);
}

// shutdown と明示操作の即時ポーリング（g_manualPoll・g_reflectPoll）だけを監視して待つ（100ms 刻み）
// waitInterruptible と違い forcePoll では起きない。休止時間帯とクールダウン待ちで使う。
// （forcePoll で即復帰すると NIC 変化の連発時に周回して待機の目的が破れるため）
// waitInterruptible と同じ GetTickCount64 の期限方式とする。Sleep の積算方式は
// サスペンド中に実時間が進まず、復帰後に残り全量を待ち直して休止時間帯明けの
// ポーリングが最大 1 時間遅れるため使わない。（GetTickCount64 はサスペンド時間を含む）
static void waitIgnoringForcePoll(ULONGLONG ms) {
    ULONGLONG end = GetTickCount64() + ms;
    while (!g_shutdownRequested && !g_manualPoll.load() && !g_reflectPoll.load()) {
        ULONGLONG now = GetTickCount64();
        if (end <= now) break;
        ULONGLONG remain = end - now;
        DWORD chunk = static_cast<DWORD>((std::min)(remain, static_cast<ULONGLONG>(100)));
        Sleep(chunk);
    }
}

// ポーリングスレッドがセッション中に確定・キャッシュする判定材料
// 本スレッド専用でロック不要。resolvePollMetadata が休止時間帯の判定後に毎周回更新する。
struct PollSession {
    std::vector<int> ownGroups;        // 自分の所属グループ（fetchMyUserId が設定）
    std::wstring login;                // 自分のログイン名（fetchMyUserId が設定）
    bool registerProjectResolved = false;  // 登録先の自動判定が確定したか（明示設定時は判定しない）
    bool personalProjectResolved = false;  // 登録先プロジェクトの表示名（g_personalProjectName）が確定したか
    std::vector<int> groupIds;         // グループ担当判定に使う集合（全グループ、権限不足時は所属グループ）
    bool groupIdsResolved = false;

    // ユーザ id → 姓・名のセッション内キャッシュ（最終更新者・起票者・最後のコメント投稿者の表示名。resolveUserNames が使う）
    std::unordered_map<int, UserNames> userNames;

    // バージョン欄が有効なトラッカー id 集合
    // nullopt = 未取得または enabled_standard_fields 非対応（Redmine 5.0 未満）。
    // nullopt の間は全トラッカー有効（従来動作）として扱う
    std::optional<std::unordered_set<int>> versionedTrackers;
    bool versionedTrackersResolved = false;

    // 優先度の一覧を確定したか（fetchPriorities の成功で true。結果は g_priorities・g_priorityPositions へ公開する）
    // セッション中 1 回だけ取得し、再取得はしない。失敗分は次回ポーリングで再試行する
    bool prioritiesResolved = false;

    // プロジェクト id → open のバージョンの有無のセッション内キャッシュ（projectHasOpenVersion が使う）
    std::unordered_map<int, bool> projectHasVersions;

    // バージョン欄判定情報を最後に取得した時刻（GetTickCount64。0 = 未取得）
    // プロセス内のみ保持し永続化しない。（起動時は必ず取得する）
    ULONGLONG versionMetaFetchTick = 0;
};

// ポーリングの判定材料（user id・グループ集合・登録先の自動判定・バージョン欄情報・優先度順位）を確定・更新する
// 未確定分の取得を毎周回試み、失敗分は次回ポーリングで再試行する。HTTP を伴うため、
// 呼び出し側は休止時間帯の判定より後に呼ぶこと。（休止中はネットワークに触れない）
// manualTriggered はバージョン欄情報のキャッシュ破棄条件。（「今すぐ更新」で強制再取得）
static void resolvePollMetadata(const Config& cfg, PollSession& s, bool manualTriggered) {
    if (g_shutdownRequested) return;  // 各取得は HTTP を伴うため、終了要求が来たら残りを始めない
    // 自分の user id を確定する。（失敗時 0 = 自分の操作の除外判定なし）
    // 自動起動直後などネットワーク未接続で失敗した場合に備え、取得できるまで毎回試みる
    if (g_myUserId == 0) {
        g_myUserId = fetchMyUserId(cfg, s.ownGroups, s.login);
        if (g_myUserId != 0) writeLog("my user id: " + std::to_string(g_myUserId.load()));
    }

    if (g_shutdownRequested) return;
    // グループ担当マーカーの判定集合を確定する（user id 取得後に 1 回）
    // /groups.json は admin 権限が必要なため、403 なら自分の所属グループへ縮退する。
    // （他グループ宛の判定は漏れるが誤判定はしない）接続エラーは次回ポーリングで再試行。
    if (!s.groupIdsResolved && g_myUserId != 0) {
        DWORD status = 0;
        if (auto all = fetchAllGroupIds(cfg, &status)) {
            s.groupIds = std::move(*all);
            s.groupIdsResolved = true;
            writeLog("group ids: " + std::to_string(s.groupIds.size()) + " (all groups)");
        }
        else if (status == 403) {
            s.groupIds = s.ownGroups;
            s.groupIdsResolved = true;
            writeLog("group ids: " + std::to_string(s.groupIds.size()) + " (own groups fallback)");
        }
    }

    if (g_shutdownRequested) return;
    // 登録先の自動判定（register_project 未設定時のみ。user id 取得後に確定するまで毎回試みる）
    // ログイン名から作った識別子のプロジェクトが実在すれば登録先とする。403・404 は「無い」で確定し、
    // それ以外の失敗は次回ポーリングで再試行する。確定した回のポーリング後の組み直しで登録欄が現れる
    if (cfg.registerProject.empty() && !s.registerProjectResolved && g_myUserId != 0) {
        const std::wstring id = registerProjectFromLogin(s.login);
        if (id.empty()) {
            s.registerProjectResolved = true;
            writeLog("register project: login is not a valid project identifier (disabled)");
        }
        else {
            DWORD status = 0;
            redmineGet(cfg.redmineUrl + L"/projects/" + id + L".json", cfg.apiKey, &status);
            if (status == 200) {
                {
                    std::lock_guard<std::mutex> lk(g_mtx);
                    g_registerProject = id;
                }
                s.registerProjectResolved = true;
                writeLog("register project: " + wideToUtf8(id) + " (auto)");
            }
            else if (status == 403 || status == 404) {
                s.registerProjectResolved = true;
                writeLog("register project: " + wideToUtf8(id) + " not found (disabled)");
            }
        }
    }

    if (g_shutdownRequested) return;
    // 登録先プロジェクトの表示名を確定する（一覧で {project} を省く判定用。セッション 1 回）
    // 明示値と自動判定の確定値を同じ経路で扱うため、上の存在確認の応答は流用しない。
    // 403・404 は名前なしで確定（省略しない）、それ以外の失敗は次回ポーリングで再試行する。
    // 登録先が「無し」で確定した場合は currentRegisterProject() が空のため何もしない。
    if (!s.personalProjectResolved) {
        const std::wstring project = currentRegisterProject();
        if (!project.empty()) {
            DWORD status = 0;
            const std::string resp = redmineGet(cfg.redmineUrl + L"/projects/" + project + L".json",
                                                cfg.apiKey, &status);
            if (status == 200) {
                std::string name;
                try {
                    auto obj = winrt::Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(resp));
                    // 一覧側の projectName と同じ正規化を通す（全角空白の有無で名前一致が外れないため）
                    name = normalizeSpaces(wideToUtf8(obj.GetNamedObject(L"project").GetNamedString(L"name").c_str()));
                }
                catch (...) {}
                if (!name.empty()) {
                    {
                        std::lock_guard<std::mutex> lk(g_mtx);
                        g_personalProjectName = name;
                    }
                    s.personalProjectResolved = true;
                    writeLog("personal project name: " + name);
                }
            }
            else if (status == 403 || status == 404) {
                s.personalProjectResolved = true;
                writeLog("personal project: not found");
            }
        }
    }

    // バージョン欄判定情報の鮮度管理
    // 「今すぐ更新」または設定間隔（version_meta_refresh_hours）の超過で破棄して
    // 再取得する。トラッカー・バージョン定義の変更を再起動なしで反映するため。
    // versionedTrackers の中身は破棄しない。直後の再取得が失敗しても前回の集合で
    // 判定を継続するためで、成功時に上書きされる
    if (manualTriggered
        || (s.versionedTrackersResolved
            && GetTickCount64() - s.versionMetaFetchTick
                >= static_cast<ULONGLONG>(cfg.versionMetaRefreshHours) * 3600000ULL)) {
        s.versionedTrackersResolved = false;
        s.projectHasVersions.clear();
        writeLog(manualTriggered ? "version metadata cache cleared (manual poll)"
                                 : "version metadata cache cleared (interval)");
    }

    if (g_shutdownRequested) return;
    // バージョン欄が有効なトラッカー集合を確定する（起動時と、上のキャッシュ破棄後）
    // バージョンフィルタが「欄の無いチケット」を誤って除外しないための判定材料。
    // 接続エラーは次回ポーリングで再試行する。（その間は前回の集合を使い続ける）
    if (!s.versionedTrackersResolved) {
        if (fetchVersionedTrackerIds(cfg, s.versionedTrackers)) {
            s.versionedTrackersResolved = true;
            s.versionMetaFetchTick = GetTickCount64();
            writeLog(s.versionedTrackers
                ? "versioned trackers: " + std::to_string(s.versionedTrackers->size())
                : "versioned trackers: not supported (treat all as versioned)");
        }
    }

    if (g_shutdownRequested) return;
    // 優先度の一覧と順位表を確定する（セッション 1 回。接続エラーは次回ポーリングで再試行）
    // 未確定の間は buildListRows が priority id を順位にして縮退し、登録欄は優先度コンボを隠す
    if (!s.prioritiesResolved) {
        std::vector<PriorityEntry> list;
        if (fetchPriorities(cfg, list)) {
            s.prioritiesResolved = true;
            // 順位表は無効化済みも含めた全件、登録の選択肢は active のみ
            std::unordered_map<int, int> positions;
            std::vector<PriorityEntry>   selectable;
            for (const auto& e : list) {
                positions[e.id] = e.position;
                if (e.active) selectable.push_back(e);
            }
            const size_t count = list.size(), active = selectable.size();
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_priorityPositions = std::move(positions);
                g_priorities        = std::move(selectable);
            }
            writeLog("priorities: " + std::to_string(count) + " (active " + std::to_string(active) + ")");
        }
    }
}

// 現在の時（JST）に対応する schedule の値（1 時間あたりのポーリング回数。0 = 休止）を返す
// 取得には時間がかかり時の境界をまたぎ得るため、次回の計算では取得後に呼び直す。
static int currentPollsPerHour(const Config& cfg) {
    SYSTEMTIME st;
    GetSystemTime(&st);
    return cfg.schedule[utcToJst(st).wHour];
}

// ポーリングスレッド本体
//
// メインスレッドからポーリング処理（HTTP I/O）を分離し、UI（右クリックメニュー等）の
// 応答性をネットワーク状態に依存させないことが目的。
// 実行内容：保存クエリの全件取得 → 通知判定・Toast・通知音 → 状態保存。
// 中断は g_shutdownRequested の atomic フラグ経由。（waitInterruptible が 100ms 単位で監視）
static void pollThreadFunc(std::wstring dataDir, Config cfg) {
    // WinRT アパートメント初期化
    // 本スレッドは JSON パースと Toast 表示（deliverPollResults / showErrorToast）を持つため、
    // WinRT 呼び出しに先立ってアパートメントを初期化する。
    // 失敗はログのみ残して本スレッドだけ終える。（ポーリングなしで常駐は継続）
    WinRtApartment apartment;
    if (!apartment.ok) {
        writeLog("pollThreadFunc: WinRT init failed - polling unavailable");
        return;
    }

    bool startupPoll = true;  // 起動直後の 1 回だけ schedule・クールダウンに関わらずポーリングする

    // セッション中に確定・キャッシュする判定材料（内訳は PollSession のコメントを参照）
    PollSession session;

    while (!g_shutdownRequested) {
        try {
            const int pollsPerHour = currentPollsPerHour(cfg);

            // 休止時間帯（0）は取得せず次の正時まで待機する。強制・stale 判定より先に評価する
            // ことで、休止中はどのトリガーでもポーリングしない。（schedule の 0 を最優先とする）
            // 起動直後の 1 回だけは例外として実行し、一覧を出せる状態にする。
            // calcSleepUntilNextPoll(0) は内部ガードで 1 回/時扱いになり「次の正時まで」を返す。
            // 「今すぐ更新」は明示のユーザ操作のため、休止時間帯・クールダウンの抑止を受けない。
            // 登録欄での登録直後、または行メニューでの更新直後の反映（reflectTriggered）も同じ扱いとする。（応答 Toast は出さない）
            bool manualTriggered   = g_manualPoll.exchange(false);
            bool reflectTriggered = g_reflectPoll.exchange(false);
            bool immediate         = manualTriggered || reflectTriggered;

            if (pollsPerHour == 0 && !startupPoll && !immediate) {
                g_forcePoll.store(false);   // 休止中に積まれたトリガーは破棄する（次の稼働正時に自然に取得される）
                g_resumePoll.store(false);  // 復帰起点の印も破棄する（残すと翌朝の無関係な取得失敗の Toast を抑止してしまう）
                waitIgnoringForcePoll(calcSleepUntilNextPoll(0));
                continue;
            }

            // 即時ポーリング判定。（forcePoll フラグ or 1 時間以上未ポーリング）
            // 前回ポーリングからクールダウン以内の即時要求は、残り時間を待ってから取得し直す
            // （NIC 変化の連発による連続ポーリングの抑止。トリガー自体は消費してよい）
            // stale は「最後に取得できてから」の経過で判定し、クールダウンは成否を問わない
            // 「最後に試行してから」の経過で判定する。（初回成功前も抑止を効かせる）
            bool forceTriggered = g_forcePoll.exchange(false);
            ULONGLONG tickNow   = GetTickCount64();
            ULONGLONG lastTick  = g_lastPollTick.load();
            ULONGLONG lastAttempt = g_lastPollAttemptTick.load();
            bool stale = (lastTick > 0) && (tickNow - lastTick >= STALE_POLL_THRESHOLD_MS);

            if (!immediate && (forceTriggered || stale) && !startupPoll && lastAttempt > 0
                && (tickNow - lastAttempt < FORCE_POLL_COOLDOWN_MS)) {
                writeLog("force poll deferred (cooldown)");
                // クールダウンの残り時間は forcePoll を無視して待つ。
                // 手動更新はクールダウンの対象外なので waitIgnoringForcePoll が監視して即座に抜ける
                waitIgnoringForcePoll(FORCE_POLL_COOLDOWN_MS - (tickNow - lastAttempt));
                continue;
            }
            // 判定材料の確定・更新（HTTP を伴う）。休止時間帯とクールダウンの判定より後に置き、
            // 休止中と、NIC 変化の連発で延期した回には HTTP 要求を送らない。
            resolvePollMetadata(cfg, session, manualTriggered);
            if (g_shutdownRequested) break;

            // 復帰起点の判定はクールダウンの延期より後で消費する。（延期した回に消費すると、
            // 延期後の取得が復帰起点と分からず、回線の再確立前の失敗で Toast が出る）
            bool resumeTriggered = g_resumePoll.exchange(false);
            if (manualTriggered) writeLog("manual poll triggered");
            if (reflectTriggered) writeLog("reflect poll triggered");
            if (forceTriggered && !startupPoll) writeLog("force poll triggered");
            if (stale && !startupPoll)
                writeLog("stale poll triggered (" + std::to_string((tickNow - lastTick) / 1000) + "s since last poll)");

            std::vector<Issue> issues;
            ULONGLONG t0    = GetTickCount64();
            bool authError  = false;
            bool queryError = false;
            int forbiddenQueryId = 0;
            // 取得の成否によらずクールダウンの起点を進める。（失敗の連発も抑止対象とする）
            g_lastPollAttemptTick.store(t0);
            // state.json の polled_on に書く取得開始時刻。（保存時刻ではない。saveState のコメントを参照）
            std::string polledOn = nowUtcIso();
            bool ok = fetchIssues(cfg, issues, &authError, &queryError, &forbiddenQueryId);
            ULONGLONG elapsed = GetTickCount64() - t0;

            // 取得試行をもって「起動直後の 1 回」は消費とする。（成功を待たない）
            // オフラインのまま休止時間帯に入った場合に、朝まで 60 秒間隔のリトライを続けないため
            startupPoll = false;

            if (!ok) {
                if (g_shutdownRequested) break;  // 終了による取得中断は接続エラーではない
                writeLog("HTTP request failed");
                // 401/404 は設定不備の確定的なシグナルのためリトライせず無効モードへ遷移する。
                // Toast・ブラウザ誘導・トレイ更新はメインスレッド（WM_ENTER_DISABLED）に委譲し、
                // 本スレッドは終了する。（復帰は再起動のみ。ホットリロードしない仕様のため）
                if (authError || queryError) {
                    DisabledReason reason = authError ? DisabledReason::InvalidApiKey
                                                      : DisabledReason::InvalidQueryIds;
                    writeLog(authError ? "HTTP 401 - entering disabled mode (api_key)"
                                       : "HTTP 404 - entering disabled mode (query_ids)");
                    g_disabledReason.store(static_cast<int>(reason));
                    // 他の投函箇所と同様に null を検査する。（PostMessage(nullptr) は
                    // 呼び出しスレッド自身のキューへ投函され、通知が黙って消えるため）
                    if (g_hWnd) PostMessage(g_hWnd, WM_ENTER_DISABLED, static_cast<WPARAM>(reason), 0);
                    break;
                }
                // 手動更新の失敗はクールダウンを無視して必ず知らせる。無音のままだと
                // 操作が届いたのか失敗したのか区別できず、応答 Toast の目的を果たせない。
                // スリープ復帰起点の失敗は回線の再確立前が大半のため知らせない。（g_resumePoll のコメントを参照）
                // 取得中に立った印は読むだけにして残し、復帰を受けた次の取得でも使う。
                if ((resumeTriggered || g_resumePoll.load()) && !manualTriggered)
                    writeLog("connection error toast suppressed (resume)");
                else if (forbiddenQueryId != 0)
                    showErrorToast(L"チケットを取得できません",
                                   L"保存クエリ " + std::to_wstring(forbiddenQueryId)
                                       + L" を表示する権限がない可能性があります。Redmine でクエリの公開範囲を確認してください",
                                   manualTriggered);
                else
                    showErrorToast(L"接続エラー", L"Redmine API に接続できません", manualTriggered);
                waitInterruptible(RETRY_WAIT_MS);
                continue;
            }

            {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_openedSinceFetch.clear();
            }

            writeLog("poll: " + std::to_string(issues.size()) + " issues ("
                + std::to_string(elapsed) + "ms), next: " + nextPollTimeStr(currentPollsPerHour(cfg)));

            // 表示・判定用の属性を取得後に一括で付与する
            // assignedToGroup：一覧の 👥 マーカー用
            // hasVersionField：バージョン欄の有無（バージョンフィルタの誤除外防止）。
            //   バージョン設定済みなら欄は自明に在るため判定を省き、プロジェクト単位の
            //   キャッシュで 2 回目以降のポーリングは HTTP なしで済む
            std::unordered_set<int> versionFetchFailed;
            for (auto& is : issues) {
                if (g_shutdownRequested) break;
                is.assignedToGroup = isGroupAssignee(session.groupIds, is.assignedToId);
                if (is.hasFixedVersion) continue;  // hasVersionField は既定 true のまま
                // trackerId 不明（0）は「欄あり」に倒す。（従来どおり除外対象。Issue のコメントと整合）
                bool trackerHas = is.trackerId <= 0 || !session.versionedTrackers
                    || session.versionedTrackers->count(is.trackerId) != 0;
                is.hasVersionField = trackerHas
                    && projectHasOpenVersion(cfg, is.projectId, session.projectHasVersions,
                                             versionFetchFailed);
            }

            // 前回状態はここで 1 回だけ読み、先行公開・最終更新者の解決・通知判定で共有する
            PollState prevState = loadState(dataDir);

            // 一覧は最終更新者の解決を待たずに先行公開する。初回起動や移行直後は
            // resolveUpdaters が全件分の HTTP を打つため、完了を待つと一覧が空のまま待たされる。
            // 変化のないチケットの名前と 🆙 は、公開の前に前回状態から写す。
            // （変化分と新規の行の名前と 🆙 は解決後、deliverPollResults の再公開で入る）
            for (auto& is : issues) applyCachedUpdater(is, prevState);
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                g_issues = issues;
            }
            const bool firstFetch = (lastTick == 0);
            if (firstFetch && g_hWnd) PostMessage(g_hWnd, WM_LIST_REFRESH, 0, 0);
            resolveUpdaters(cfg, issues, prevState, session.userNames);
            if (g_shutdownRequested) break;  // resolveUpdaters は HTTP を伴うため中断を確認する

            PollOutcome outcome = deliverPollResults(dataDir, cfg, issues, prevState, polledOn);
            refreshPins(dataDir, cfg, issues, session.groupIds, session.groupIdsResolved);
            pruneHidden(dataDir, issues);
            // 一覧が表示中なら最新の状態で組み直させる。（チケット・ピン・非表示がすべて確定した後）
            if (g_hWnd) PostMessage(g_hWnd, WM_LIST_REFRESH, 0, 0);

            // 「今すぐ更新」の応答 Toast。更新を検知した回は通知 Toast が出ているため重ねない
            if (manualTriggered && outcome.notified == 0 && !g_shutdownRequested)
                showPollDoneToast(outcome.mutedOwn);

            g_lastPollTick.store(GetTickCount64());
            waitInterruptible(calcSleepUntilNextPoll(currentPollsPerHour(cfg)));
        }
        catch (...) {
            writeLog("unexpected error in polling loop");
            waitInterruptible(RETRY_WAIT_MS);
        }
    }

    // 通知音スレッドの終了待ちはここでは行わない。wmain のシャットダウン処理が
    // pollThread.join() の後に一元的に待つ。（401/404 の break で本スレッドが先に
    // 終了する経路でも、実際のプロセス終了時に必ず待たれることを保証するため）
}

// 通知音スレッドの完了を待つ（ダッキング復元を保証）
// pollThread の join 後に呼ぶこと。（g_soundThread への並行アクセスを避ける排他条件）
// タイムアウト時は静的オブジェクト（g_wavCache・g_logDir）の破棄と走行中スレッドが
// 競合して use-after-free になるのを防ぐため、CRT の静的破棄を走らせず
// ExitProcess(exitCode) で即終了する。正常終了と catch の異常終了の両経路から呼ぶ。
static void waitSoundThreadOrExit(UINT exitCode) {
    if (!g_soundThread) return;
    DWORD r = WaitForSingleObject(g_soundThread, 5000);
    if (r != WAIT_TIMEOUT) {
        CloseHandle(g_soundThread);
        g_soundThread = nullptr;
    }
    else {
        writeLog("shutdown: sound thread did not finish within 5s, exiting without static destruction");
        ExitProcess(exitCode);
    }
}

// ==================== エントリポイント ====================

// エントリポイント
// ログ初期化 → 多重起動制御（Job Object、新プロセス優先）→ WinRT・トレイ・NIC 監視の初期化
// → 設定読込と必須キーの静的検証 → ポーリングスレッド起動 → メッセージループ → 終了処理の順。
// 設定不備では終了せず無効モードで常駐する。
// 引数 --test-dir <dir> は通しテスト用で、設定・状態・ログを <dir> に置き、常用のインスタンスと共存する。
// 終了コード：0 = 正常、1 = トレイウィンドウ生成失敗（fail-fast）、2 = 予期しない初期化エラーか引数の誤り。
int wmain(int argc, wchar_t** argv) {
    if (!parseArgs(argc, argv)) return 2;

    // ログ初期化（Job Object 処理前に実施してすべてのイベントをログに残す）
    auto exeDir = getExeDir();
    g_exeDir = exeDir;
    g_dataDir = getDataDir();
    if (g_dataDir.empty()) return 2;  // ログも状態も残せないため起動しない
    g_logDir = g_dataDir + L"\\logs";
    CreateDirectoryW(g_logDir.c_str(), nullptr);

    // 多重起動制御（新プロセス優先）
    // 名前付き Job Object で旧プロセスを見つけ、終了メニューと同じ経路で正常終了させる。
    // 応じなければ Job ごと強制終了する。
    // JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE により hJob は閉じずプロセス終了まで保持する。
    // 旧インスタンスの終了完了は Job 名の解放で判定する。（判定方法は下のブロック内コメント）
    // Job に入れるのは自プロセスだけとする。ShellExecuteW で起動したブラウザやエディタが Job を
    // 継承すると、終了メニュー・次インスタンスの TerminateJobObject・task build の kill で
    // 道連れに強制終了し未保存の編集を失うため、JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK で
    // 子プロセスを自動的に Job 外へ出す。（BREAKAWAY_OK は CREATE_BREAKAWAY_FROM_JOB を
    // 指定した子にしか効かず、ShellExecuteW 経由の子には効かない）
    bool prevAlive = false;
    const std::wstring jobName = instanceName(L"Local\\redntfy_job");
    HANDLE hJob = CreateJobObjectW(nullptr, jobName.c_str());
    if (hJob && GetLastError() == ERROR_ALREADY_EXISTS) {
        writeLog("terminating previous instance");
        // Job 名は旧 redntfy が Job ハンドルを閉じる（プロセス終了でハンドルテーブルが解放される）
        // まで残るため、Job 名の解放が旧 redntfy の終了完了を示す。子プロセスは Job ハンドルを
        // 持たないので解放を妨げない。（SILENT_BREAKAWAY_OK 以前の版が Job 内に残した子も同じ）
        // 待ちは自分の hJob を閉じてから CreateJobObjectW を再試行し、ERROR_ALREADY_EXISTS の間は
        // 閉じて PREV_INSTANCE_POLL_MS 置く。（Job 内プロセスの列挙で待つ方式は、列挙が失敗すると
        // 待たずに進んで Job 外常駐になるため採らない）
        // 戻り値 true：待ちを終える。Job 名が解放され hJob が自分の新しい Job になったか、
        // 作成が ERROR_ALREADY_EXISTS 以外で失敗し hJob が nullptr（待っても解消しないため打ち切る）。
        // 戻り値 false：上限に達し hJob は最後に開いた既存 Job で、TerminateJobObject に使える。
        auto waitJobNameReleased = [&hJob, &jobName]() {
            ULONGLONG deadline = GetTickCount64() + PREV_INSTANCE_WAIT_MS;
            for (;;) {
                CloseHandle(hJob);
                Sleep(PREV_INSTANCE_POLL_MS);
                hJob = CreateJobObjectW(nullptr, jobName.c_str());
                if (!hJob || GetLastError() != ERROR_ALREADY_EXISTS) return true;
                if (GetTickCount64() >= deadline) return false;
            }
        };
        // まず旧インスタンスのトレイウィンドウへ「終了」を投函して正常終了を促す。
        // 強制終了だと通知音再生中のダッキング（他プロセスのミュート）が復元されず、
        // 対象アプリがミュートのまま残るため。待ちきれない場合だけ TerminateJobObject に切り替える。
        HWND prevWnd = FindWindowW(instanceName(TRAY_CLASS_NAME).c_str(), nullptr);
        bool exited = false;
        if (prevWnd && PostMessageW(prevWnd, WM_COMMAND, IDM_EXIT, 0)) {
            exited = waitJobNameReleased();
            if (!exited) writeLog("warning: previous instance ignored exit request; terminating");
        }
        if (!exited) {
            TerminateJobObject(hJob, 0);
            exited = waitJobNameReleased();
        }
        // 待ちきれなかった場合は Job 外で続行する。（起動不能より多重起動の方が害が小さい。
        // 次の起動は名前の空いた Job を新規作成するため、このインスタンスは終了させられない）
        if (!exited) {
            writeLog("warning: previous instance still alive; running outside job");
            CloseHandle(hJob);
            hJob = nullptr;
            prevAlive = true;
        }
    }
    if (hJob) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli = {};
        jeli.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
        if (!SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli))) {
            writeLog("warning: failed to set job object limits");
        }
        if (!AssignProcessToJobObject(hJob, GetCurrentProcess())) {
            writeLog("warning: failed to assign to job object");
        }
    }
    else if (!prevAlive) {
        writeLog("warning: failed to create job object");
    }

    // スレッド変数は try の外に置く。try 内ローカルにすると、スレッド生成後の例外で
    // catch へ入る前に joinable なまま破棄され std::terminate になり、
    // catch のログも終了コード 2 も残らない。（[thread.thread.destr]）
    std::thread updateThread;
    std::thread pollThread;
    HANDLE hNetNotify = nullptr;  // NIC 変化監視の登録ハンドル（未登録・解除済みは nullptr）

    // 正常終了と例外終了で共通の後始末（順序に意味がある。片方だけ変えないためここに集約する）
    // 1. 停止要求を立て、NIC 変化監視を解除する。（コールバック発火を先に止める。CancelMibChangeNotify2 は
    //    実行中コールバックの完了を待ってリターンするため UAF は発生しない。MSDN 保証）
    // 2. トレイアイコンを消す。（ユーザから見た終了を、スレッドの join より先に完了させる）
    // 3. PostMessage(g_hWnd, ...) を発火し得るスレッドを DestroyWindow より前に join する。
    //    （無効モード起動時はポーリングスレッド未起動のため joinable で判定する。
    //    joinable のまま静的破棄すると std::terminate になるため必ず join する）
    // 4. ウィンドウを破棄し、ハンドルを null に戻す。（破棄済みハンドルの再利用を防ぐ）
    // 5. 更新チェックスレッドを待つ。（HTTP がブロック中だとそのタイムアウト分だけ待ち得るため最後に置く）
    auto teardown = [&]() {
        g_shutdownRequested = true;
        if (hNetNotify) {
            CancelMibChangeNotify2(hNetNotify);
            hNetNotify = nullptr;
        }
        if (g_hWnd) {
            WTSUnRegisterSessionNotification(g_hWnd);
            removeTrayIcon(g_hWnd);
        }
        if (pollThread.joinable()) pollThread.join();
        if (g_registerThread.joinable()) g_registerThread.join();
        if (g_issueUpdateThread.joinable()) g_issueUpdateThread.join();
        if (g_hWnd) {
            DestroyWindow(g_hWnd);
            g_hWnd = nullptr;
        }
        if (updateThread.joinable()) updateThread.join();
    };

    try {
        // メインスレッドは STA にする。ShellExecuteW（設定ファイル・ログ・URL を開く）と IShellLink は
        // STA を要求し、MTA からの呼び出しはシェル拡張によって失敗やハングを起こし得る。
        // Toast と JSON の WinRT 呼び出しは STA でも動く。（他のスレッドは各自 MTA を初期化する）
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        SetCurrentProcessExplicitAppUserModelID(APP_AUMID);
        if (g_testDir.empty()) ensureShortcut();
        WM_TASKBAR_CREATED = RegisterWindowMessageW(L"TaskbarCreated");
        g_hWnd = createTrayWindow();
        if (!g_hWnd) {
            // トレイウィンドウ無しの常駐は操作面も終了経路も持たず意味がないため、起動をやめる
            writeLog("fatal: tray window creation failed - exiting");
            return 1;
        }
        WTSRegisterSessionNotification(g_hWnd, NOTIFY_FOR_THIS_SESSION);

        // NIC 変化（Wi-Fi 接続/切断、LAN 抜き差し等）の監視を登録
        // FALSE: 登録時に既存インターフェースの初期通知は不要
        if (NotifyIpInterfaceChange(AF_UNSPEC, onNetworkChange, nullptr, FALSE, &hNetNotify) != NO_ERROR) {
            writeLog("NotifyIpInterfaceChange failed: " + std::to_string(GetLastError()));
            hNetNotify = nullptr;
        }

        auto cfg = loadConfig(exeDir);

        // 必須キーの静的検証（欠けていても終了せず、無効モードで常駐する）
        // 2 分岐（url・api_key）で原因ごとに案内する。url のスキームもここで検証する。
        // InvalidUrl のとき redmineUrl は ShellExecuteW を通るどの経路にも到達しない：
        // ポーリング停止・一覧非表示（フッタのクエリ画面も開けない）・enterDisabledMode は
        // InvalidUrl では Redmine 由来の URL を開かない。（定数のガイド URL は開く）
        // これにより http(s) 以外が ShellExecuteW に渡らない保証を維持する。
        DisabledReason initReason = DisabledReason::None;
        if (cfg.redmineUrl.empty() || !isHttpUrl(cfg.redmineUrl)) {
            writeLog("config error: [redmine] url is empty or not http(s) - disabled mode");
            initReason = DisabledReason::InvalidUrl;
        }
        else if (cfg.apiKey.empty()) {
            writeLog("config error: [redmine] api_key is empty and REDMINE_API_KEY is not set - disabled mode");
            initReason = DisabledReason::InvalidApiKey;
        }
        // query_ids 省略はフォールバックモード（担当チケット追跡）として正常動作する
        if (initReason == DisabledReason::None && cfg.queryIds.empty())
            writeLog("config: query_ids not set - assigned-to-me fallback mode");
        // addTrayIcon より前に確定させる（登録時から無効アイコンで出すため）
        g_disabledReason.store(static_cast<int>(initReason));

        g_currentConfig = cfg;  // スレッド起動前に 1 回だけ設定（以降は不変・ロック不要）
        // 明示の登録先。（スレッド起動前のためロック不要。未設定ならポーリングスレッドが自動判定する）
        g_registerProject = cfg.registerProject;

        // 通知音を読み込みノーマライズしてキャッシュに格納（以降の再生はキャッシュを使用）
        loadWavAndNormalize(exeDir, cfg);

        // toml のホバー遅延・クリック猶予を確定（0〜5000 にクランプ済みの値）
        g_hoverDelayMs.store(static_cast<DWORD>(cfg.hoverDelayMs));
        g_hoverClickGuardMs.store(static_cast<DWORD>(cfg.hoverClickGuardMs));

        addTrayIcon(g_hWnd);

        // レジストリから設定を復元（キー未作成時はデフォルト値）
        g_soundEnabled  = readRegDword(REG_SOUND_ENABLED, 1u) != 0;
        g_muteInMeeting = readRegDword(REG_MUTE_IN_MEETING, 1u) != 0;
        g_assignedToMeOnly = readRegDword(REG_ASSIGNED_TO_ME, 0u) != 0;
        // 並び順は ListSort を読み、無ければ旧 SortByDue（1 = 期日順）から移行する。範囲外は更新日順
        {
            constexpr DWORD kUnset = 0xFFFFFFFFu;
            DWORD sort = readRegDword(REG_LIST_SORT, kUnset);
            if (sort == kUnset) {
                sort = readRegDword(REG_SORT_BY_DUE, 0u) != 0
                    ? static_cast<DWORD>(ListSort::Due) : static_cast<DWORD>(ListSort::Updated);
            }
            if (sort > static_cast<DWORD>(LIST_SORT_LAST)) sort = static_cast<DWORD>(ListSort::Updated);
            g_listSort = static_cast<int>(sort);
        }
        g_excludeNoVersion = readRegDword(REG_EXCLUDE_NO_VERSION, 0u) != 0;
        g_muteOwnChanges   = readRegDword(REG_MUTE_OWN_CHANGES, 1u) != 0;
        g_excludeHidden    = readRegDword(REG_EXCLUDE_HIDDEN, 0u) != 0;
        g_hoverPopupEnabled = readRegDword(REG_HOVER_POPUP, 1u) != 0;

        writeLog("started");
        logSchedule(cfg.schedule);
        // どのクエリを追跡しているかは state.json の記録と通知挙動に直結するため起動時に残す
        {
            std::string s;
            for (int q : cfg.queryIds) s += (s.empty() ? "" : ",") + std::to_string(q);
            writeLog("query_ids: [" + s + "]"
                + (cfg.queryIds.empty() ? " (assigned-to-me fallback)" : ""));
        }
        writeLog("register_project: " + (cfg.registerProject.empty()
            ? std::string("(auto from login)") : wideToUtf8(cfg.registerProject)));
        writeLog("close_status_id: " + (cfg.closeStatusId > 0
            ? std::to_string(cfg.closeStatusId) : std::string("(unset)")));

        // 更新チェックスレッド起動（起動時に 1 回のみ実行）
        // detach しない。プロセス終了時の静的破棄と競合しないよう、シャットダウン時に join する。
        // （HTTP がブロック中なら join はそのタイムアウト分だけ待つため、起動直後に
        // 即終了した場合のみ待ちが目に見える）
        if (cfg.updateCheckEnabled) {
            try {
                updateThread = std::thread(checkForUpdates);
            }
            catch (const std::system_error& e) {
                writeLog(std::string("failed to start update check thread: ") + e.what());
            }
        }

        // 一覧・メニュー描画用フォントを初期化（一覧ポップアップとバージョン通知行が使用する）
        initMenuFonts();

        // 一覧の登録欄（DateTimePicker ほか）のクラス登録。失敗時は登録欄の生成が失敗し、
        // 登録欄なしで一覧が動く（createRegisterControls を参照）
        INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_DATE_CLASSES | ICC_STANDARD_CLASSES };
        if (!InitCommonControlsEx(&icc)) writeLog("InitCommonControlsEx failed");

        // ピン留めと非表示チケットを復元する（起動直後のポーリング前でも一覧に反映するため）
        loadPins(g_dataDir);
        loadHidden(g_dataDir);

        // ポーリングスレッド起動（無効モード時は起動しない：設定はホットリロードしないため
        // 何度試行しても結果が変わらず、案内はトレイ tooltip と Toast が担う）
        // メインスレッドはメッセージループに専念させるため、Redmine API ポーリング（HTTP I/O）を別スレッドへ分離する。
        // これによりネットワーク状態にかかわらずトレイアイコン右クリック等の UI が常時応答する。
        if (initReason == DisabledReason::None) {
            pollThread = std::thread(pollThreadFunc, g_dataDir, cfg);
            // 一覧のトグルのショートカットキー（無効モードでは一覧を出さないため登録しない）
            registerToggleHotkey(g_hWnd, cfg.toggleHotkey);
        }
        else {
            enterDisabledMode(g_hWnd, initReason, cfg, exeDir);
        }

        // メッセージループ
        // GetMessage は WM_QUIT で 0 を返してループを抜ける。
        // WM_QUIT は IDM_EXIT 等の終了経路で PostQuitMessage(0) により投函される。
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            // 一覧の登録欄の Tab（移動）・Enter（IDOK）・Esc（IDCANCEL。handleListEsc）をダイアログ同様に処理する。
            // 説明欄は regDescSubclassProc が Tab・Esc・Ctrl+Enter だけを同じ経路へ流す
            if (g_listWnd && IsDialogMessageW(g_listWnd, &msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        // メッセージループ終了 → シャットダウン処理（順序は teardown のコメントを参照）
        teardown();
        waitSoundThreadOrExit(0);

        writeLog("shutdown");
    }
    catch (...) {
        // 原因ログを最初に残す。後続の join（HTTP のタイムアウト分だけ待ち得る）や waitSoundThreadOrExit の
        // ExitProcess で、終了コード 2 の理由がログに残らないまま終わるのを防ぐ
        writeLog("unexpected initialization error");
        // joinable なスレッドを残したまま return すると静的破棄と競合するため、正常終了と同じ手順で畳む。
        // （トレイ登録の後始末を怠るとプロセス消滅後もゴーストアイコンが残る）
        // 通知音スレッドも待ち、静的破棄との競合を防ぐ
        teardown();
        waitSoundThreadOrExit(2);
        return 2;
    }

    return 0;
}
