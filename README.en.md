# DevHound

[中文](README.zh-CN.md) | [English](README.en.md) | [日本語](README.ja.md)

DevHound is a C++17 Windows development-environment scanner. One command reports every installed compiler, runtime, package manager, build tool, AI tool, Android tool and reverse-engineering utility — including the ones that are not on `PATH`, do not answer version queries, or exist in several parallel copies on different drives.

## Project layout

```
src-zh/main.cpp    Chinese build (Chinese categories, console, HTML, JSON)
src-en/main.cpp    English build
tools.csv          Tool catalog (CSV)
```

The two language builds are independent source files; each is compiled into its own executable.

## Build

Requirements: Windows 10/11, Visual Studio 2022 C++ workload, CMake 3.20+.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Output:

- `build\bin\Release\devhound-zh.exe`
- `build\bin\Release\devhound-en.exe`

Prebuilt binaries for both languages are attached to every **GitHub Release**, so you can run DevHound without compiling anything.

## Usage

```powershell
# full scan using tools.csv
.\build\bin\Release\devhound-en.exe

# reports
.\build\bin\Release\devhound-en.exe --json                 # devhound-report.json next to exe
.\build\bin\Release\devhound-en.exe --html                 # devhound-report.html next to exe
.\build\bin\Release\devhound-en.exe --json C:/reports/out  # also accepts relative paths, slashes or backslashes
.\build\bin\Release\devhound-en.exe --html="C:\Reports\out.html"

# custom catalog
.\build\bin\Release\devhound-en.exe --list custom.csv
```

| Flag | Meaning |
| --- | --- |
| `--list [file]` | Catalog CSV; no value uses `tools.csv` next to the executable |
| `--json [file]` | JSON report; no value writes `devhound-report.json` next to the executable |
| `--html [file]` | HTML report; no value writes `devhound-report.html` next to the executable |
| `--pause` | Wait for Enter before closing, useful after launching the exe without arguments |
| `--fast` | Skip the file index (PATH + registry + processes only) |
| `--refresh` | Ignore a leftover index file |
| `--keep-index` | Keep the index cache between runs |
| `--no-cache` | Neither read nor write any index file |

## v2.0.3 changes

- The default catalog is now compiled into the executable as a resource, so a release is a
  single file and no `tools.csv` needs to ship next to the binary.
- External override still works: `tools.csv` in the current directory, then next to the
  executable, is preferred; `--list <file>` overrides both.
- Includes the v2.0.2 argument and path handling improvements.

## v2.0.2 changes

- `--json` and `--html` accept a bare flag. They create `devhound-report.json` and
  `devhound-report.html` next to the executable.
- Both options accept quoted/unquoted paths, `--json=...` / `--html=...`, relative paths,
  forward/backslashes, environment variables, and directory paths.
- Double-clicking the executable without arguments runs the full console scan and waits for
  Enter before closing. Use `--pause` to request the same behavior in a terminal.
- Added clearer missing/invalid option handling and UTF-8 report paths.

### Path formats and direct launch

You can use quoted or unquoted paths, forward or backslashes, relative paths, environment
variables such as `%TEMP%`, `--html=report.html`, and existing directory paths:

```powershell
devhound-en.exe --json
devhound-en.exe --html
devhound-en.exe --json "C:\Reports\result.json"
devhound-en.exe --html=C:/Reports/report.html
devhound-en.exe --json "%TEMP%"
devhound-en.exe --json C:\Reports\
```

Without `--json` or `--html`, no report file is written. With those flags but no value, the
default report is created next to `devhound-en.exe` / `devhound-zh.exe`.

Double-clicking the exe without arguments starts a console scan and waits for Enter before
closing. In a terminal, use `devhound-en.exe --pause` to request the same behavior explicitly.

## Discovery pipeline

1. **CLI probe** — runs the catalog command and its alternatives (2.5 s timeout), capturing both stdout and stderr, so Java, Kotlin and MSVC versions are read correctly.
2. **Registry and path aggregation** — App Paths, uninstall entries (64-bit and `WOW6432Node`), running processes, and Android SDK roots.
3. **File index** — every fixed drive is indexed once; each tool then resolves **all** matching files, not just the first one.

`npm.cmd`, `yarn.cmd` and other batch shims are executed through `cmd.exe`, and candidates are only executed when their filename matches the expected executable — uninstallers, setup bootstrappers and redistributables are never launched.

## Performance

The file index uses three tiers, fastest first:

1. **Everything SDK (built in)** — the MIT-licensed SDK client (`third_party/everything/src/Everything.c`) is compiled into the executable, so no DLL is shipped or loaded. When voidtools Everything is running, filenames come from its index in milliseconds. The IPC only talks to voidtools Everything; unrelated programs that use the name "Everything" are ignored.
2. **Temporary index** — matched paths and resolved versions are kept in `%TEMP%\DevHound\index-<pid>.tmp` during the run and deleted on exit. Use `--keep-index` to keep a reusable cache in `%LOCALAPPDATA%\DevHound` instead.
3. **Parallel scan** — otherwise fixed drives are walked with `FindFirstFileExW` through a shared work queue (up to 12 threads).

Measured on a 3-drive / 2.7M-file machine: full run ≈ 32 s (index ≈ 20 s, detection ≈ 12 s); with `--keep-index`, the next run takes ≈ 3 s.

## Multiple installations

Every copy of a tool is listed, with per-instance version and path:

```text
[Installed] Language runtime / Java JDK (50 locations)
    - 11.0.22 | E:\Desktop\MINECRAFT\env\Java11\bin\java.exe | Indexed scan
    - 17.0.10 | E:\Desktop\MINECRAFT\env\Java17\bin\java.exe | Indexed scan
    ...
```

When a version cannot be read, the entry is reported as *installed (version unknown)* rather than missing.

## `tools.csv`

```text
id,name,category,command,alternatives,version_regex,executable,notes
python,Python,Language runtime,python --version,python3 --version,([0-9]+\.[0-9]+(?:\.[0-9]+)?),python.exe,Python interpreter
postman,Postman,API tool,,,,Postman.exe,GUI API client
```

- Standard CSV quoting; `alternatives` is comma separated.
- `version_regex` needs one capture group; empty means PE version resource or feature matching only.

| Column | Required | Purpose |
| --- | --- | --- |
| `id` | yes | lowercase slug, unique, also the JSON key |
| `name` | yes | display name shown in reports |
| `category` | yes | reuse an existing category |
| `command` | no | primary version command; empty for GUI-only tools |
| `alternatives` | no | comma-separated fallback commands |
| `version_regex` | no | one capture group; empty = PE version / feature match |
| `executable` | yes | file name used for PATH lookup and disk index |
| `notes` | no | free text |

### Contributing to `tools.csv`

Pull requests that add or fix rows are very welcome:

1. Add one row per tool and leave existing rows untouched.
2. Verify with `devhound-en --list tools.csv --fast --no-cache`: the new tool must be reported and no other result may change.
3. Test the off-PATH case if you can (rename the command or use a machine without it on `PATH`); the row should still resolve through the registry or the file index.
4. New category: add the Chinese translation inside `category()` in `src-zh/main.cpp`.
5. Attach the relevant console output to the pull request.

Guidelines: no machine-specific paths, no bundled binaries, `id` stays stable after release (it is a public JSON key), and `version_regex` must not match unrelated text.

## Output

By default DevHound writes nothing to disk; only the console output is produced. `--json` and
`--html` are opt-in, so an HTML report is created only when `--html <file>` is passed.

Console rows contain status, category, name, version, full path and discovery source, followed by a summary:

```text
Scanned 99 tools, found 52 installed, 425 installations (CLI 27 / path aggregation 4 / indexed scan 394)
```

JSON (`devhound.compact-v2`):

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

Set `DEVHOUND_PROFILE=1` to print phase timings to stderr.

## Use with AI coding agents

DevHound is meant to be called by AI coding assistants (Copilot, Claude Code, Cursor, Aider, …) before they choose commands for a Windows machine. Paste this prompt:

```text
Use DevHound to inventory this Windows machine before writing or running anything.

1. Run: devhound-en --json devhound.json
   (only add --html report.html if I ask for a browsable report)
2. Read devhound.json:
   - "notFound" lists tools that are NOT available; never assume them.
   - "found" maps a tool id to [version, full path, discovery source] entries.
   - Prefer entries whose source is "CLI"; treat "installed (version unknown)" as usable.
3. Summarise the toolchains you plan to use in a short table.
4. If a tool has several installations, list them and ask which one to use.
5. Never install, upgrade or uninstall anything without my confirmation.
```

The JSON is stable (`devhound.compact-v2`) and contains no absolute paths outside the machine that produced it, so it is safe to feed to an assistant in the same session.

## Relationship to similar tools

- **envhound** focuses on environment-variable and shell-state diagnosis.
- **devmap** focuses on workspace and SDK maps.
- **runtime-scout** focuses on runtime inventory.

DevHound focuses on Windows tool inventory: registry and App Paths discovery, PE metadata, stderr-captured versions, every installed copy of a tool, batch-shim execution, and HTML/JSON reporting.

## License

MIT — see [LICENSE](LICENSE). The vendored Everything SDK in `third_party/everything/` is also MIT licensed; its copyright notice is kept in `src/Everything.c`.