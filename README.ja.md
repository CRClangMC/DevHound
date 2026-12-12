# DevHound

[中文](README.zh-CN.md) | [English](README.en.md) | [README](README.md)

DevHound は C++17 製の Windows 開発環境スキャナーです。1 回のコマンドで、インストール済みのコンパイラー、ランタイム、パッケージマネージャー、ビルドツール、AI ツール、Android ツール、リバースエンジニアリングツールを報告します。`PATH` に無いもの、バージョン問い合わせに応答しないもの、複数ドライブに複数コピーがあるものも対象です。

## プロジェクト構成

```
src-zh/main.cpp    中国語版（中国語カテゴリ・コンソール・HTML・JSON）
src-en/main.cpp    英語版
tools.csv          ツール一覧（CSV）
```

中国語版と英語版は独立したソースファイルで、それぞれ別の実行ファイルにビルドされます。

## ビルド

Windows 10/11、Visual Studio 2022（C++ デスクトップ開発）、CMake 3.20 以上が必要です。

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

出力:

- `build\bin\Release\devhound-zh.exe`
- `build\bin\Release\devhound-en.exe`

両言語のビルド済みバイナリは **GitHub Releases** に添付されます。ビルドせずにそのまま実行できます。

## 使用方法

```powershell
# tools.csv で完全スキャン
.\build\bin\Release\devhound-en.exe

# レポート
.\build\bin\Release\devhound-en.exe --json
.\build\bin\Release\devhound-en.exe --html
.\build\bin\Release\devhound-en.exe --json C:/reports/out
.\build\bin\Release\devhound-en.exe --html="C:\Reports\out.html"

# 独自の一覧
.\build\bin\Release\devhound-en.exe --list custom.csv
```

| オプション | 説明 |
| --- | --- |
| `--list [file]` | 一覧 CSV；値省略時は exe と同じ場所の `tools.csv` |
| `--json [file]` | JSON；値省略時は exe と同じ場所の `devhound-report.json` |
| `--html [file]` | HTML；値省略時は exe と同じ場所の `devhound-report.html` |
| `--pause` | 終了前に Enter 待ち。引数なしで直接実行した場合は自動で待機 |
| `--fast` | ファイル索引を省略（PATH・レジストリ・プロセスのみ） |
| `--refresh` | 残っている索引ファイルを無視 |
| `--keep-index` | 実行間で索引キャッシュを保持 |
| `--no-cache` | 索引ファイルを読み書きしない |

## v2.0.2 の変更

- `--json` と `--html` は値なしでも使え、`devhound-report.json` と
  `devhound-report.html` を exe と同じ場所に生成します。
- 引用符あり・なし、スラッシュ・バックスラッシュ、相対パス、環境変数、
  ディレクトリパス、`--json=...` / `--html=...` をサポートします。
- 引数なしで exe をダブルクリックすると完全スキャン後に Enter 待ちになります。
  ターミナルでは `--pause` を指定できます。
- 引数不足、無効な値、UTF-8 レポートパスの処理を強化しました。

### パス形式と直接実行

引用符あり・なし、スラッシュ・バックスラッシュ、相対パス、`%TEMP%` のような環境変数、
`--json=report.json`、既存ディレクトリを指定できます：

```powershell
devhound-en.exe --json
devhound-en.exe --html
devhound-en.exe --json "C:\Reports\result.json"
devhound-en.exe --html=C:/Reports/report.html
devhound-en.exe --json "%TEMP%"
devhound-en.exe --json C:\Reports\
```

`--json` / `--html` を付けない場合はレポートを生成しません。値を省略した場合は
`devhound-en.exe` / `devhound-zh.exe` と同じフォルダーに既定名で保存します。

引数なしで exe をダブルクリックすると結果表示後、Enter 待ちになります。ターミナルから
待機させるには `devhound-en.exe --pause` を使います。

## 検出パイプライン

1. **CLI 検出** — 一覧のコマンドと代替コマンドを 2.5 秒で実行し、stdout と stderr の両方を取得します（Java・Kotlin・MSVC のバージョンは stderr に出力されます）。
2. **レジストリ・パス集約** — App Paths、アンインストール情報（64 ビットと `WOW6432Node`）、実行中プロセス、Android SDK ルート。
3. **ファイル索引** — 固定ドライブを 1 回索引化し、各ツールの**すべての**一致ファイルを解決します。

`npm.cmd` や `yarn.cmd` などのバッチは `cmd.exe` 経由で実行します。実行するのは一覧の実行ファイル名と一致する候補のみで、アンインストーラー・セットアップ・再頒布パッケージは起動しません。

## パフォーマンス

索引は高速な順に 3 段階です。

1. **Everything SDK（組み込み）** — MIT ライセンスの SDK クライアント（`third_party/everything/src/Everything.c`）を実行ファイルに直接組み込んでいるため、DLL の同梱・読み込みは不要です。voidtools Everything が動作中なら、その索引をミリ秒で利用します。IPC は voidtools Everything 専用で、同名の別プログラムは無視されます。
2. **一時インデックス** — 一致パスと解決済みバージョンは実行中 `%TEMP%\DevHound\index-<pid>.tmp` に保存し、終了時に削除します。実行をまたいで再利用する場合は `--keep-index`（`%LOCALAPPDATA%\DevHound`）を使用します。
3. **並列スキャン** — どちらも無い場合は `FindFirstFileExW` と共有ワークキューで固定ドライブを走査します（最大 12 スレッド）。

3 ドライブ・約 270 万ファイルの環境で計測：完全実行は約 32 秒（索引約 20 秒、検出約 12 秒）。`--keep-index` 使用時の次回実行は約 3 秒です。

## 複数インストールの列挙

すべてのコピーを個別のバージョンとパスで表示します。

```text
[Installed] Language runtime / Java JDK (50 locations)
    - 11.0.22 | E:\Desktop\MINECRAFT\env\Java11\bin\java.exe | Indexed scan
    - 17.0.10 | E:\Desktop\MINECRAFT\env\Java17\bin\java.exe | Indexed scan
```

バージョンが取得できない場合は「インストール済み（バージョン不明）」として報告します。

## `tools.csv`

```text
id,name,category,command,alternatives,version_regex,executable,notes
python,Python,Language runtime,python --version,python3 --version,([0-9]+\.[0-9]+(?:\.[0-9]+)?),python.exe,Python interpreter
postman,Postman,API tool,,,,Postman.exe,GUI API client
```

- 標準 CSV の引用規則。`alternatives` はカンマ区切り。
- `version_regex` にはキャプチャグループを 1 つ含めます。空の場合は PE バージョンリソースのみを使用します。

| 列 | 必須 | 用途 |
| --- | --- | --- |
| `id` | はい | 小文字の一意な識別子。JSON のキーにもなります |
| `name` | はい | レポートに表示する名前 |
| `category` | はい | 既存カテゴリを再利用してください |
| `command` | いいえ | バージョン取得の主コマンド。GUI のみのツールは空欄可 |
| `alternatives` | いいえ | カンマ区切りの代替コマンド |
| `version_regex` | いいえ | キャプチャグループ 1 つ。空なら PE バージョン／特徴一致 |
| `executable` | はい | PATH 検索とディスク索引に使うファイル名 |
| `notes` | いいえ | 自由記述 |

### `tools.csv` への貢献

行の追加・修正の PR を歓迎します：

1. 1 ツールにつき 1 行を追加し、既存行は変更しないでください。
2. `devhound-en --list tools.csv --fast --no-cache` で確認し、新しいツールが報告され、他の結果が変わらないことを確かめてください。
3. 可能なら PATH に無い状態も確認してください（コマンド名を変える、PATH に無い環境で試す）。レジストリやファイル索引から解決できる必要があります。
4. 新しいカテゴリを追加する場合は、`src-zh/main.cpp` の `category()` に中国語訳を追加してください。
5. PR に関連するコンソール出力を添付してください。

ルール：環境固有のパスを書かない、バイナリを同梱しない、`id` は公開後変更しない（JSON の公開キー）、`version_regex` は無関係な文字列に一致させない。

## v2.0.3 の変更

- 既定の一覧はリソースとして実行ファイルに組み込まれ、リリースは 1 ファイルで完結します。
  `tools.csv` を同梱する必要はありません。
- 外部ファイルによる上書きは引き続き可能です。カレントディレクトリ、次に exe と同じ場所の
  `tools.csv` を優先し、`--list <file>` はそのどちらよりも優先されます。
- v2.0.2 の引数・パス処理の改良も含みます。

## 出力

既定ではディスクに何も書き込まず、コンソール出力のみです。`--json` と `--html` は明示的な
指定が必要で、HTML レポートは `--html <file>` を渡した場合にだけ生成されます。

コンソールには状態・カテゴリ・名前・バージョン・完全パス・検出ソースを表示し、最後に集計を出します。

```text
Scanned 99 tools, found 52 installed, 425 installations (CLI 27 / path aggregation 4 / indexed scan 394)
```

JSON（`devhound.compact-v2`）:

```json
{
  "format": "devhound.compact-v2",
  "language": "en-US",
  "summary": { "scanned": 99, "found": 52, "instances": 425, "cli": 27, "path": 4, "index": 394 },
  "catalog": { "python": ["Python", "Language runtime"] },
  "found": { "python": [["3.11.5", "D:\\...\\python.exe", "CLI"], ["3.9.5", "D:\\...\\python.exe", "Indexed scan"]] },
  "notFound": ["ruby", "nvm"]
}
```

`DEVHOUND_PROFILE=1` を設定すると、各段階の所要時間を stderr に出力します。

## AI コーディングエージェントでの利用

DevHound は、AI コーディングアシスタント（Copilot、Claude Code、Cursor、Aider など）が Windows マシン向けのコマンドを選ぶ前に呼び出す用途に向いています。次のプロンプトを貼り付けてください。

```text
何かを書いたり実行したりする前に、DevHound でこの Windows マシンを棚卸ししてください。

1. 実行: devhound-en --json devhound.json
   (閲覧用レポートが必要と私が言った場合のみ --html report.html を追加)
2. devhound.json を読む:
   - "notFound" は存在しないツールです。存在を前提にしないでください。
   - "found" はツール id から [バージョン, 完全パス, 検出ソース] の配列への対応です。
   - ソースが "CLI" の項目を優先し、"installed (version unknown)" も使用可能として扱ってください。
3. 使用予定のツールチェーンを短い表にまとめてください。
4. 同じツールが複数インストールされている場合は列挙し、どれを使うか確認してください。
5. 私の確認なしにインストール・更新・削除を行わないでください。
```

JSON は固定形式（`devhound.compact-v2`）で、そのマシン上のパスのみを含むため、同じセッション内で安全に渡せます。

## 類似ツールとの違い

- **envhound**: 環境変数とシェル状態の診断。
- **devmap**: ワークスペースと SDK のマップ。
- **runtime-scout**: ランタイムの棚卸し。

DevHound は Windows ツールの棚卸しに特化し、レジストリと App Paths、PE メタデータ、stderr のバージョン、全コピーの列挙、バッチ shim の実行、HTML/JSON レポートを備えます。

## ライセンス

MIT — [LICENSE](LICENSE) を参照してください。`third_party/everything/` の Everything SDK も MIT ライセンスで、著作権表示は `src/Everything.c` に残しています。