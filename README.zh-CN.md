# DevHound

[English](README.en.md) | [日本語](README.ja.md) | [README](README.md)

DevHound 是一个 C++17 编写的 Windows 开发环境扫描工具。一条命令即可报告已安装的编译器、运行时、包管理器、构建工具、AI 工具、Android 工具与逆向工具，包括那些不在 `PATH` 上、不响应版本查询、或在多个磁盘上存在多份副本的工具。

## 项目结构

```
src-zh/main.cpp    中文版（中文类别、控制台、HTML、JSON）
src-en/main.cpp    英文版
tools.csv          工具清单（CSV）
```

中文版和英文版是两个独立源码文件，分别编译为各自的程序。

## 编译

需要 Windows 10/11、Visual Studio 2022（C++ 桌面开发）、CMake 3.20+。

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

产物：

- `build\bin\Release\devhound-zh.exe`
- `build\bin\Release\devhound-en.exe`

两个语言版本的构建产物都会随 **GitHub Release** 发布，可直接去 Releases 页面下载。

## 使用方法

```powershell
# 使用 tools.csv 完整扫描
.\build\bin\Release\devhound-zh.exe

# 生成报告
.\build\bin\Release\devhound-zh.exe --json                 # 在 exe 同目录生成 devhound-report.json
.\build\bin\Release\devhound-zh.exe --html                 # 在 exe 同目录生成 devhound-report.html
.\build\bin\Release\devhound-zh.exe --json C:/reports/out  # 支持相对路径、正斜杠或反斜杠
.\build\bin\Release\devhound-zh.exe --html="C:\Reports\out.html"

# 自定义清单
.\build\bin\Release\devhound-zh.exe --list custom.csv
```

| 参数 | 说明 |
| --- | --- |
| `--list [文件]` | 指定清单 CSV；不带值时使用 exe 同目录的 `tools.csv` |
| `--json [文件]` | 生成 JSON；不带值时在 exe 同目录生成 `devhound-report.json` |
| `--html [文件]` | 生成 HTML；不带值时在 exe 同目录生成 `devhound-report.html` |
| `--pause` | 扫描结束后等待回车退出；直接双击运行时会自动等待 |
| `--fast` | 跳过文件索引（仅 PATH + 注册表 + 进程） |
| `--refresh` | 忽略遗留的索引文件 |
| `--keep-index` | 在多次运行之间保留索引缓存 |
| `--no-cache` | 不读写任何索引文件 |

## v2.0.2 更新

- `--json` 和 `--html` 支持只写标志，不传路径时会在 exe 同目录生成
  `devhound-report.json` 和 `devhound-report.html`。
- 支持带/不带引号、正/反斜杠、相对路径、环境变量、目录路径以及
  `--json=...` / `--html=...` 写法。
- 双击 exe 不带参数时会运行完整控制台扫描，并等待回车后关闭；终端中可用
  `--pause` 明确要求相同行为。
- 补强了参数缺失、非法值和非 ASCII 报告路径处理。

### 路径格式与直接运行

支持带引号或不带引号、正斜杠或反斜杠、相对路径、`%TEMP%` 等环境变量，以及
`--json=report.json`、已存在目录等写法：

```powershell
devhound-zh.exe --json
devhound-zh.exe --html
devhound-zh.exe --json "C:\Reports\result.json"
devhound-zh.exe --html=C:/Reports/report.html
devhound-zh.exe --json "%TEMP%"
devhound-zh.exe --json C:\Reports\
```

不传 `--json` 或 `--html` 时不生成报告文件；只写标志、不写路径时，报告会生成到
`devhound-en.exe` / `devhound-zh.exe` 所在目录。

直接双击 exe（不带参数）会显示扫描结果并等待回车后关闭；在终端中可使用
`devhound-zh.exe --pause` 明确要求相同行为。

## 发现流程

1. **CLI 探测** —— 执行清单命令与备选命令（2.5 秒超时），同时捕获 stdout 与 stderr，因此 Java、Kotlin、MSVC 的版本能正确读取。
2. **注册表与路径聚合** —— App Paths、卸载项（64 位与 `WOW6432Node`）、运行中进程、Android SDK 根目录。
3. **文件索引** —— 对每个固定磁盘建立一次索引，每个工具会解析**全部**匹配文件，而不只是第一个。

`npm.cmd`、`yarn.cmd` 等批处理脚本通过 `cmd.exe` 执行；只有文件名与清单期望的可执行文件一致时才会运行候选文件 —— 卸载程序、安装引导程序和运行库安装包永远不会被启动。

## 性能

文件索引分三级，由快到慢：

1. **Everything SDK（内置）** —— MIT 许可的 SDK 客户端（`third_party/everything/src/Everything.c`）已直接编译进可执行文件，不再附带或加载任何 DLL。若 voidtools Everything 正在运行，直接复用其索引，毫秒级返回。SDK 只识别 voidtools 的 Everything，其他同名程序会被忽略。
2. **临时索引** —— 匹配路径与已解析版本在运行期间保存到 `%TEMP%\DevHound\index-<pid>.tmp`，退出时删除。需要跨运行复用时加 `--keep-index`，缓存在 `%LOCALAPPDATA%\DevHound`。
3. **多线程扫描** —— 以上都不可用时，用 `FindFirstFileExW` 通过共享工作队列并行遍历（最多 12 线程）。

在 3 个磁盘、约 270 万文件的机器上实测：完整运行约 32 秒（索引约 20 秒，探测约 12 秒）；使用 `--keep-index` 后再次运行约 3 秒。

## 多版本并列

每个安装副本都会列出，带有各自的版本与路径：

```text
[已安装] 语言运行时 / Java JDK (50 处安装)
    - 11.0.22 | E:\Desktop\MINECRAFT\env\Java11\bin\java.exe | 索引扫描
    - 17.0.10 | E:\Desktop\MINECRAFT\env\Java17\bin\java.exe | 索引扫描
    ...
```

无法读取版本时标记为“已安装（版本未知）”，不会误判为未安装。

## `tools.csv`

```text
id,name,category,command,alternatives,version_regex,executable,notes
python,Python,Language runtime,python --version,python3 --version,([0-9]+\.[0-9]+(?:\.[0-9]+)?),python.exe,Python interpreter
postman,Postman,API tool,,,,Postman.exe,GUI API client
```

- 标准 CSV 引号规则；`alternatives` 用逗号分隔。
- `version_regex` 需包含一个捕获组；留空则只使用 PE 版本资源或文件特征。

| 列 | 必填 | 说明 |
| --- | --- | --- |
| `id` | 是 | 小写短标识，唯一，同时作为 JSON 的键 |
| `name` | 是 | 报告中显示的名称 |
| `category` | 是 | 尽量复用已有类别 |
| `command` | 否 | 主版本探测命令；纯 GUI 工具可留空 |
| `alternatives` | 否 | 逗号分隔的备选命令 |
| `version_regex` | 否 | 一个捕获组；留空表示用 PE 版本资源或文件特征 |
| `executable` | 是 | 用于 PATH 查找与磁盘索引的文件名 |
| `notes` | 否 | 备注 |

### 参与完善 `tools.csv`

欢迎提交 PR 增补或修正条目：

1. 每个工具一行，不要改动已有行。
2. 用 `devhound-zh --list tools.csv --fast --no-cache` 自测：新工具必须被报告，且其他结果不变。
3. 尽量验证“不在 PATH”的情况（重命名命令，或换一台没装到 PATH 的机器），条目仍应通过注册表或文件索引被找到。
4. 新增类别时，需要在 `src-zh/main.cpp` 的 `category()` 中补充中文翻译。
5. PR 里附上相关控制台输出。

要求：不要写死本机路径，不要提交二进制文件，`id` 发布后不要改动（它是 JSON 的公开键），`version_regex` 不得匹配无关文本。

## v2.0.3 更新

- 默认清单已作为资源编译进可执行文件，发布版只需一个文件，不必再附带 `tools.csv`。
- 仍支持外部覆盖：当前目录或 exe 同目录存在 `tools.csv` 时优先使用它；
  `--list <文件>` 依然可以覆盖以上两者。
- 同时包含 v2.0.2 的参数与路径处理改进。

## 输出

默认不向磁盘写入任何文件，只输出控制台结果；`--json` 与 `--html` 均为显式启用，只有传入
`--html <file>` 时才会生成 HTML 报告。

控制台每条输出包含状态、类别、名称、版本、完整路径与发现来源，最后输出汇总：

```text
共扫描 99 个工具，找到 52 个已安装工具，共 425 处安装（CLI 确认 27 / 路径聚合 4 / 索引扫描 394）
```

JSON（`devhound.compact-v2`）：

```json
{
  "format": "devhound.compact-v2",
  "language": "zh-CN",
  "summary": { "scanned": 99, "found": 52, "instances": 425, "cli": 27, "path": 4, "index": 394 },
  "catalog": { "python": ["Python", "语言运行时"] },
  "found": { "python": [["3.11.5", "D:\\...\\python.exe", "CLI 确认"], ["3.9.5", "D:\\...\\python.exe", "索引扫描"]] },
  "notFound": ["ruby", "nvm"]
}
```

设置环境变量 `DEVHOUND_PROFILE=1` 可在 stderr 输出各阶段耗时。

## 配合 AI 编程助手使用（AI coding 适用）

DevHound 适合让 AI 编程助手（Copilot、Claude Code、Cursor、Aider 等）在决定命令之前先摸清这台 Windows 机器上有什么。直接把下面这段提示词交给它：

```text
在编写或执行任何东西之前，先用 DevHound 盘点这台 Windows 机器。

1. 运行：devhound-zh --json devhound.json
   （只有我要求可浏览报告时才加 --html report.html）
2. 读取 devhound.json：
   - "notFound" 表示本机没有该工具，不要假设它存在。
   - "found" 把工具 id 映射到若干条 [版本, 完整路径, 发现来源]。
   - 优先采用来源为 "CLI 确认" 的条目；"已安装（版本未知）" 仍视为可用。
3. 用一张简表总结你打算依赖的工具链。
4. 若某个工具有多个版本，全部列出并询问我要用哪一个。
5. 未经我确认，不要安装、升级或卸载任何东西。
```

JSON 结构固定（`devhound.compact-v2`），只包含本机路径，可在同一会话中放心提供给助手解析。

## 与类似工具的区别

- **envhound** 侧重环境变量与 shell 状态诊断。
- **devmap** 侧重工作区与 SDK 地图。
- **runtime-scout** 侧重运行时清点。

DevHound 侧重 Windows 工具清点：注册表与 App Paths 发现、PE 元数据、stderr 版本解析、多副本完整列出、批处理 shim 执行，以及 HTML/JSON 报告。

## 许可

MIT，见 [LICENSE](LICENSE)。`third_party/everything/` 中内置的 Everything SDK 同为 MIT 许可，其版权声明保留在 `src/Everything.c` 中。