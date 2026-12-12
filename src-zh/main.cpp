// DevHound - 中文版
#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <ctime>
#include <cwchar>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// Everything SDK is compiled into this executable (third_party/everything/src/Everything.c),
// so the declarations must resolve to the local definitions instead of an imported DLL.
#define EVERYTHINGUSERAPI
#include "Everything.h"

namespace fs = std::filesystem;

// 内置清单的资源 ID（见 devhound.rc）。
#ifndef IDR_TOOLS_CSV
#define IDR_TOOLS_CSV 101
#endif

namespace l10n {
constexpr const char* installedLabel = "已安装";
constexpr const char* notFoundLabel = "未发现";
constexpr const char* versionUnknown = "已安装（版本未知）";
constexpr const char* sourceCli = "CLI 确认";
constexpr const char* sourcePath = "路径聚合";
constexpr const char* sourceIndex = "索引扫描";
constexpr const char* reportTitle = "DevHound 开发环境报告";
constexpr const char* columnStatus = "状态";
constexpr const char* columnCategory = "类别";
constexpr const char* columnName = "名称";
constexpr const char* columnVersion = "版本";
constexpr const char* columnPath = "完整路径";
constexpr const char* columnSource = "发现来源";
constexpr const char* labelInstances = "处安装";
const char* languageTag() { return "zh-CN"; }
std::string category(const std::string& value) {
    static const std::map<std::string, std::string> translations = {
        {"Language runtime", "语言运行时"}, {"Compiler", "编译器"},
        {"Version manager", "版本管理器"},  {"Environment manager", "环境管理器"},
        {"Package manager", "包管理器"},    {"Build system", "构建系统"},
        {"Database", "数据库"},             {"GPU", "GPU 工具链"},
        {"AI framework", "AI 框架"},        {"AI runtime", "AI 运行时"},
        {"AI tool", "AI 工具"},             {"AI coding agent", "AI 编程助手"},
        {"AI image", "AI 图像工具"},        {"AI GUI", "AI 图形界面"},
        {"AI web UI", "AI 网页界面"},       {"Container", "容器"},
        {"Cloud native", "云原生"},         {"Cloud", "云服务"},
        {"Infrastructure", "基础设施"},     {"Virtualization", "虚拟化"},
        {"Network", "网络工具"},            {"API tool", "API 工具"},
        {"Media", "媒体处理"},              {"Document", "文档处理"},
        {"Version control", "版本控制"},    {"Command-line tool", "命令行工具"},
        {"Archive", "压缩工具"},            {"Mobile debugging", "移动端调试"},
        {"Mobile development", "移动端开发"}, {"Mobile security", "移动端安全"},
        {"Reverse engineering", "逆向工程"}};
    auto it = translations.find(value);
    return it == translations.end() ? value : it->second;
}
}  // namespace l10n

struct ToolEntry {
    std::string id;
    std::string name;
    std::string category;
    std::string command;
    std::vector<std::string> alternatives;
    std::string versionRegex;
    std::string executable;
    std::string note;
};

struct Instance {
    std::string version;
    std::string path;
    std::string source;
    int priority = 3;
};

struct Result {
    ToolEntry tool;
    std::vector<Instance> instances;
    bool found() const { return !instances.empty(); }
};

struct UninstallEntry {
    std::string displayName;
    std::string displayLower;
    std::string installLocation;
    std::string displayIcon;
};

struct GlobalIndex {
    std::map<std::string, std::vector<std::string>> filesByName;
    std::map<std::string, std::string> appPaths;
    std::vector<UninstallEntry> uninstall;
    std::map<std::string, std::vector<std::string>> processes;
    std::map<std::string, std::vector<std::string>> pathIndex;
    std::map<std::string, std::string> versions;
    size_t filesScanned = 0;
    long long cacheTimestamp = 0;
    bool fullScanDone = false;
    std::mutex versionsMutex;
};

static std::string utf8(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, out.data(), n - 1, nullptr, nullptr);
    return out;
}

static std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n - 1);
    return out;
}

static std::string trim(const std::string& s) {
    const char* ws = " \t\r\n";
    size_t b = s.find_first_not_of(ws);
    if (b == std::string::npos) return {};
    size_t e = s.find_last_not_of(ws);
    return s.substr(b, e - b + 1);
}

static std::string executableDirectory() {
    wchar_t module[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, module, MAX_PATH)) {
        return fs::path(module).parent_path().u8string();
    }
    std::error_code ec;
    return fs::current_path(ec).u8string();
}

static std::string normalizePathArgument(const std::string& raw,
                                         const std::string& defaultName,
                                         const std::string& defaultExtension) {
    std::string value = trim(raw);
    if (value.size() >= 2 &&
        ((value.front() == '"' && value.back() == '"') ||
         (value.front() == '\'' && value.back() == '\''))) {
        value = value.substr(1, value.size() - 2);
    }
    value = trim(value);
    if (value.empty()) {
        return (fs::u8path(executableDirectory()) / defaultName).u8string();
    }

    if (value == "~" || value.rfind("~/", 0) == 0 || value.rfind("~\\", 0) == 0) {
        wchar_t buf[MAX_PATH] = {};
        DWORD size = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
        const std::string home = size ? utf8(buf) : std::string();
        value = home + value.substr(1);
    }
    const std::wstring source = wide(value);
    DWORD expandedSize = ExpandEnvironmentStringsW(source.c_str(), nullptr, 0);
    if (expandedSize > 0) {
        std::vector<wchar_t> expanded(expandedSize);
        if (ExpandEnvironmentStringsW(source.c_str(), expanded.data(), expandedSize) > 0) {
            value = utf8(expanded.data());
        }
    }
    for (char& c : value) {
        if (c == '/') c = '\\';
    }

    fs::path path = fs::u8path(value);
    std::error_code ec;
    if (fs::is_directory(path, ec)) {
        path /= defaultName;
    } else if (!value.empty() && value.back() == '\\') {
        path = fs::u8path(value) / defaultName;
    } else if (!path.has_extension()) {
        path += defaultExtension;
    }

    if (!path.is_absolute()) {
        path = fs::absolute(path, ec);
    }
    return path.u8string();
}

static std::string toLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

static bool iequals(const std::string& a, const std::string& b) {
    return toLowerAscii(a) == toLowerAscii(b);
}

static std::string versionKey(const std::string& toolId, const std::string& path) {
    return toolId + '\x1f' + toLowerAscii(path);
}

static bool icontains(const std::string& hay, const std::string& needle) {
    return toLowerAscii(hay).find(toLowerAscii(needle)) != std::string::npos;
}

static std::string extensionOf(const std::string& path) {
    std::string ext = fs::u8path(path).extension().u8string();
    return toLowerAscii(ext);
}

static bool isScriptFile(const std::string& path) {
    const std::string ext = extensionOf(path);
    return ext == ".cmd" || ext == ".bat" || ext == ".ps1";
}

static std::vector<std::string> splitCsvRow(const std::string& line) {
    std::vector<std::string> fields;
    std::string field;
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"') {
            if (quoted && i + 1 < line.size() && line[i + 1] == '"') {
                field.push_back('"');
                ++i;
            } else {
                quoted = !quoted;
            }
        } else if (c == ',' && !quoted) {
            fields.push_back(trim(field));
            field.clear();
        } else {
            field.push_back(c);
        }
    }
    fields.push_back(trim(field));
    return fields;
}

static std::vector<std::string> splitList(const std::string& value, char sep) {
    std::vector<std::string> out;
    std::stringstream ss(value);
    std::string part;
    while (std::getline(ss, part, sep)) {
        part = trim(part);
        if (!part.empty()) out.push_back(part);
    }
    return out;
}

static std::string externalCatalogPath() {
    std::error_code ec;
    const fs::path local = fs::u8path("tools.csv");
    if (fs::is_regular_file(local, ec)) return local.u8string();
    const fs::path besideExe = fs::u8path(executableDirectory()) / "tools.csv";
    if (fs::is_regular_file(besideExe, ec)) return besideExe.u8string();
    return {};
}

static std::vector<ToolEntry> parseTools(std::istream& in) {
    std::vector<ToolEntry> entries;
    std::string line;
    bool firstLine = true;
    while (std::getline(in, line)) {
        if (firstLine) {
            firstLine = false;
            if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF) {
                line = line.substr(3);
            }
        }
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        auto fields = splitCsvRow(line);
        if (fields.size() < 8 || fields[0] == "id") continue;
        ToolEntry entry;
        entry.id = fields[0];
        entry.name = fields[1];
        entry.category = fields[2];
        entry.command = fields[3];
        entry.alternatives = splitList(fields[4], ',');
        entry.versionRegex = fields[5];
        entry.executable = fields[6];
        entry.note = fields[7];
        entries.push_back(std::move(entry));
    }
    return entries;
}

static std::vector<ToolEntry> loadTools(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    return parseTools(in);
}

static std::vector<ToolEntry> loadEmbeddedTools() {
    const HRSRC resource =
        FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_TOOLS_CSV), MAKEINTRESOURCEW(10));
    if (!resource) return {};
    const HGLOBAL loaded = LoadResource(nullptr, resource);
    if (!loaded) return {};
    const DWORD size = SizeofResource(nullptr, resource);
    const void* data = LockResource(loaded);
    if (!data || size == 0) return {};
    const std::string text(static_cast<const char*>(data), size);
    std::istringstream stream(text);
    return parseTools(stream);
}

struct CommandResult {
    DWORD exitCode = 1;
    bool timedOut = false;
    bool started = false;
    std::string output;
};

static void drainPipe(HANDLE pipe, std::string& output) {
    char buffer[4096];
    while (true) {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) return;
        if (available == 0) return;
        const DWORD toRead =
            available < sizeof(buffer) ? available : static_cast<DWORD>(sizeof(buffer));
        DWORD got = 0;
        if (!ReadFile(pipe, buffer, toRead, &got, nullptr) || got == 0) return;
        output.append(buffer, got);
    }
}

struct ProcessGate {
    HANDLE handle = nullptr;
    ProcessGate() {
        const unsigned hardwareThreads = (std::max)(4u, std::thread::hardware_concurrency());
        const LONG limit = static_cast<LONG>(std::min<unsigned>(12, hardwareThreads));
        handle = CreateSemaphoreW(nullptr, limit, limit, nullptr);
    }
    ~ProcessGate() {
        if (handle) CloseHandle(handle);
    }
    ProcessGate(const ProcessGate&) = delete;
    ProcessGate& operator=(const ProcessGate&) = delete;
};

static ProcessGate& processGate() {
    static ProcessGate gate;
    return gate;
}

struct GateLease {
    HANDLE handle = nullptr;
    explicit GateLease(HANDLE semaphore) : handle(semaphore) {
        if (handle) WaitForSingleObject(handle, INFINITE);
    }
    ~GateLease() {
        if (handle) ReleaseSemaphore(handle, 1, nullptr);
    }
    GateLease(const GateLease&) = delete;
    GateLease& operator=(const GateLease&) = delete;
};

static CommandResult runProcess(const std::wstring& cmdline, DWORD timeoutMs) {
    GateLease lease(processGate().handle);
    CommandResult cr;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) return cr;
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;
    si.hStdInput = nullptr;

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutableCmd(cmdline.begin(), cmdline.end());
    mutableCmd.push_back(L'\0');
    const BOOL created = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(writePipe);
    if (!created) {
        CloseHandle(readPipe);
        return cr;
    }
    cr.started = true;

    const ULONGLONG start = GetTickCount64();
    while (true) {
        drainPipe(readPipe, cr.output);
        if (WaitForSingleObject(pi.hProcess, 15) == WAIT_OBJECT_0) break;
        if (GetTickCount64() - start >= timeoutMs) {
            cr.timedOut = true;
            TerminateProcess(pi.hProcess, 124);
            WaitForSingleObject(pi.hProcess, 1000);
            break;
        }
    }
    for (int i = 0; i < 20; ++i) {
        drainPipe(readPipe, cr.output);
        Sleep(5);
    }
    GetExitCodeProcess(pi.hProcess, &cr.exitCode);
    CloseHandle(readPipe);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return cr;
}

static std::string firstToken(const std::string& command) {
    const std::string s = trim(command);
    if (s.empty()) return {};
    if (s[0] == '"') {
        const size_t end = s.find('"', 1);
        if (end == std::string::npos) return s.substr(1);
        return s.substr(1, end - 1);
    }
    const size_t end = s.find(' ');
    return end == std::string::npos ? s : s.substr(0, end);
}

static std::string remainingArgs(const std::string& command) {
    const std::string s = trim(command);
    if (s.empty()) return {};
    if (s[0] == '"') {
        const size_t end = s.find('"', 1);
        if (end == std::string::npos) return {};
        return trim(s.substr(end + 1));
    }
    const size_t end = s.find(' ');
    return end == std::string::npos ? std::string() : trim(s.substr(end + 1));
}

static bool hasUnsafeShellSyntax(const std::string& command) {
    // tools.csv is user editable; anything that cmd.exe would treat as a second command or a
    // redirection is rejected before it can reach the shell.
    for (const char c : command) {
        if (c == '&' || c == '|' || c == '<' || c == '>' || c == '^') return true;
        // A newline can start a second command in some shell contexts; tools.csv is one row
        // per command, so there is no legitimate reason to embed one.
        if (c == '\r' || c == '\n') return true;
    }
    return false;
}

static bool isShellProgram(const std::string& program) {
    const size_t slash = program.find_last_of("\\/");
    const std::string name =
        toLowerAscii(slash == std::string::npos ? program : program.substr(slash + 1));
    return name == "cmd.exe" || name == "powershell.exe" || name == "pwsh.exe" ||
           name == "wscript.exe" || name == "cscript.exe" || name == "mshta.exe";
}

static CommandResult runCommand(const std::string& command, DWORD timeoutMs = 5000) {
    const std::string program = firstToken(command);
    if (program.empty()) return {};
    // scanTool() resolves a catalog token through PATH first, so a shell can arrive here as
    // C:\Windows\System32\cmd.exe; check the file name before the .exe shortcut.
    if (isShellProgram(program) && hasUnsafeShellSyntax(command)) return {};
    const std::string ext = extensionOf(program);
    if (ext == ".exe" || ext == ".com") return runProcess(wide(command), timeoutMs);
    if (hasUnsafeShellSyntax(command)) return {};
    return runProcess(L"cmd.exe /d /s /c \"" + wide(command) + L"\"", timeoutMs);
}

static std::string extractVersion(const std::string& text, const std::string& pattern) {
    if (pattern.empty() || text.empty()) return {};
    try {
        const std::regex re(pattern, std::regex::ECMAScript | std::regex::icase);
        std::smatch match;
        if (std::regex_search(text, match, re)) {
            return trim(match.size() > 1 ? match[1].str() : match[0].str());
        }
    } catch (const std::exception&) {
    }
    return {};
}

static bool isMzArchive(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    char sig[2] = {};
    if (!in.read(sig, 2)) return false;
    return sig[0] == 'M' && sig[1] == 'Z';
}

static std::string peVersion(const fs::path& path) {
    const std::wstring wpath = path.wstring();
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(wpath.c_str(), &handle);
    if (!size) return {};
    std::vector<BYTE> buffer(size);
    if (!GetFileVersionInfoW(wpath.c_str(), 0, size, buffer.data())) return {};
    LPVOID value = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(buffer.data(), L"\\", &value, &len) || !value ||
        len < sizeof(VS_FIXEDFILEINFO)) {
        return {};
    }
    const auto* info = static_cast<VS_FIXEDFILEINFO*>(value);
    const DWORD ms = info->dwFileVersionMS;
    const DWORD ls = info->dwFileVersionLS;
    std::ostringstream ss;
    ss << ((ms >> 16) & 0xffff) << '.' << (ms & 0xffff) << '.' << ((ls >> 16) & 0xffff) << '.'
       << (ls & 0xffff);
    return ss.str();
}

static bool existsFile(const std::string& path) {
    std::error_code ec;
    return !path.empty() && fs::is_regular_file(fs::u8path(path), ec);
}

static bool isUnsafeCandidate(const std::string& path) {
    const std::string name = toLowerAscii(fs::u8path(path).filename().u8string());
    for (const char* banned : {"unins", "uninstall", "setup", "redist", "msiexec", "repair",
                               "installer.exe", "install.exe"}) {
        if (name.find(banned) != std::string::npos) return true;
    }
    // "Un_A.exe" style shims (the Windows uninstall stub) and bare un/install names slip past a
    // plain substring list, so treat a leading un_/un- stem as unsafe too.
    if (name.rfind("un_", 0) == 0 || name.rfind("un-", 0) == 0 || name == "un.exe") return true;
    return false;
}

static bool matchesExpectedExecutable(const ToolEntry& tool, const std::string& path) {
    if (tool.executable.empty()) return false;
    return iequals(fs::u8path(path).filename().u8string(), tool.executable);
}

static std::string environmentValue(const wchar_t* name) {
    const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (!size) return {};
    std::wstring value(size, L'\0');
    GetEnvironmentVariableW(name, value.data(), size);
    value.resize(wcslen(value.c_str()));
    return utf8(value);
}

static std::wstring joinPath(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) return name;
    const wchar_t last = dir.back();
    if (last == L'\\' || last == L'/') return dir + name;
    return dir + L'\\' + name;
}

static void collectPathIndex(GlobalIndex& index) {
    for (const std::string& dir : splitList(environmentValue(L"PATH"), ';')) {
        const std::wstring pattern = joinPath(wide(dir), L"*");
        WIN32_FIND_DATAW data{};
        HANDLE handle = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data,
                                         FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (handle == INVALID_HANDLE_VALUE) continue;
        do {
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
            index.pathIndex[toLowerAscii(utf8(data.cFileName))].push_back(
                utf8(joinPath(wide(dir), data.cFileName)));
        } while (FindNextFileW(handle, &data));
        FindClose(handle);
    }
}

static std::vector<std::string> findOnPath(const std::string& executable, const GlobalIndex& index) {
    std::vector<std::string> found;
    if (executable.empty()) return found;
    std::vector<std::string> candidates;
    if (fs::u8path(executable).has_extension()) {
        candidates.push_back(toLowerAscii(executable));
    } else {
        for (const char* ext : {".exe", ".cmd", ".bat", ".com"}) {
            candidates.push_back(toLowerAscii(executable + ext));
        }
    }
    for (const std::string& name : candidates) {
        auto it = index.pathIndex.find(name);
        if (it == index.pathIndex.end()) continue;
        for (const std::string& path : it->second) {
            if (std::find(found.begin(), found.end(), path) == found.end()) found.push_back(path);
        }
    }
    return found;
}

static std::string queryStringValue(HKEY root, const std::wstring& subKey, const wchar_t* valueName,
                                    REGSAM view) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subKey.c_str(), 0, KEY_READ | view, &key) != ERROR_SUCCESS) return {};
    DWORD type = 0;
    DWORD size = 32768;
    std::wstring buffer(size / sizeof(wchar_t), L'\0');
    const LSTATUS status = RegQueryValueExW(key, valueName, nullptr, &type,
                                            reinterpret_cast<BYTE*>(buffer.data()), &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return {};
    buffer.resize(size / sizeof(wchar_t));
    while (!buffer.empty() && buffer.back() == L'\0') buffer.pop_back();
    return utf8(buffer);
}

static void collectAppPaths(GlobalIndex& index) {
    const wchar_t* path = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths";
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        for (REGSAM view : {REGSAM(KEY_WOW64_64KEY), REGSAM(KEY_WOW64_32KEY)}) {
            HKEY key = nullptr;
            if (RegOpenKeyExW(root, path, 0, KEY_READ | view, &key) != ERROR_SUCCESS) continue;
            wchar_t name[512];
            DWORD i = 0;
            while (true) {
                DWORD len = 512;
                if (RegEnumKeyExW(key, i++, name, &len, nullptr, nullptr, nullptr, nullptr) !=
                    ERROR_SUCCESS) {
                    break;
                }
                const std::string value =
                    queryStringValue(root, std::wstring(path) + L"\\" + name, nullptr, view);
                if (value.empty()) continue;
                index.appPaths.emplace(toLowerAscii(utf8(name)), value);
            }
            RegCloseKey(key);
        }
    }
}

static void collectUninstall(GlobalIndex& index) {
    const wchar_t* subKeys[] = {
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
        L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"};
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        for (REGSAM view : {REGSAM(KEY_WOW64_64KEY), REGSAM(KEY_WOW64_32KEY)}) {
            for (const wchar_t* subKey : subKeys) {
                HKEY key = nullptr;
                if (RegOpenKeyExW(root, subKey, 0, KEY_READ | view, &key) != ERROR_SUCCESS) continue;
                wchar_t name[512];
                DWORD i = 0;
                while (true) {
                    DWORD len = 512;
                    if (RegEnumKeyExW(key, i++, name, &len, nullptr, nullptr, nullptr, nullptr) !=
                        ERROR_SUCCESS) {
                        break;
                    }
                    const std::wstring itemPath = std::wstring(subKey) + L"\\" + name;
                    UninstallEntry entry;
                    entry.displayName = queryStringValue(root, itemPath, L"DisplayName", view);
                    entry.installLocation =
                        queryStringValue(root, itemPath, L"InstallLocation", view);
                    entry.displayIcon = queryStringValue(root, itemPath, L"DisplayIcon", view);
                    if (!entry.displayName.empty()) {
                        entry.displayLower = toLowerAscii(entry.displayName);
                        index.uninstall.push_back(std::move(entry));
                    }
                }
                RegCloseKey(key);
            }
        }
    }
}

static void collectProcesses(GlobalIndex& index) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            HANDLE process =
                OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (!process) continue;
            wchar_t path[MAX_PATH * 2] = {};
            DWORD len = MAX_PATH * 2;
            if (QueryFullProcessImageNameW(process, 0, path, &len)) {
                const std::string full = utf8(path);
                index.processes[toLowerAscii(fs::u8path(full).filename().u8string())].push_back(
                    full);
            }
            CloseHandle(process);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
}

static std::vector<std::wstring> fixedDrives() {
    std::vector<std::wstring> drives;
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if ((mask & (1u << i)) == 0) continue;
        const wchar_t letter = static_cast<wchar_t>(L'A' + i);
        const std::wstring root = {letter, L':', L'\\'};
        if (GetDriveTypeW(root.c_str()) == DRIVE_FIXED) drives.push_back(root);
    }
    return drives;
}

static const std::set<std::string>& skippedDirectoryNames() {
    static const std::set<std::string> names = {
        "$recycle.bin", "system volume information", "winsxs",        "servicing", "driverstore",
        "installer",    "assembly",                 "microsoft.net", "prefetch",  "node_modules",
        "$windows.~bt", "$windows.~ws",             "config.msi",    "msocache",  "windows.old"};
    return names;
}

static std::string volumeKey() {
    std::string key;
    for (const std::wstring& drive : fixedDrives()) {
        if (!key.empty()) key += ',';
        key += static_cast<char>('A' + (drive[0] - L'A'));
    }
    return key;
}

static bool persistentIndex = false;

static std::string tempIndexPath() {
    std::string base = environmentValue(L"TEMP");
    if (base.empty()) base = environmentValue(L"LOCALAPPDATA");
    if (base.empty()) return {};
    const fs::path dir = fs::u8path(base) / "DevHound";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return (dir / ("index-" + std::to_string(GetCurrentProcessId()) + ".tmp")).u8string();
}

static std::string persistentIndexPath() {
    std::string base = environmentValue(L"LOCALAPPDATA");
    if (base.empty()) base = environmentValue(L"USERPROFILE");
    if (base.empty()) return {};
    const fs::path dir = fs::u8path(base) / "DevHound";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return (dir / "fileindex-v2.cache").u8string();
}

static std::string indexCachePath() {
    return persistentIndex ? persistentIndexPath() : tempIndexPath();
}

static void removeIndexCache() {
    std::error_code ec;
    const std::string path = indexCachePath();
    if (!path.empty()) fs::remove(fs::u8path(path), ec);
}

static void removeLegacyIndex() {
    std::string base = environmentValue(L"LOCALAPPDATA");
    if (base.empty()) return;
    std::error_code ec;
    fs::remove(fs::u8path(base) / "DevHound" / "fileindex-v1.cache", ec);
}

static long long indexCacheTtl() {
    const std::string value = environmentValue(L"DEVHOUND_INDEX_TTL");
    if (!value.empty()) {
        try {
            return std::stoll(value);
        } catch (const std::exception&) {
        }
    }
    return 24 * 60 * 60;
}

static void listDirectory(const std::pair<std::wstring, int>& item,
                          const std::set<std::string>& targets,
                          std::vector<std::pair<std::wstring, int>>& subdirectories,
                          std::map<std::string, std::vector<std::string>>& out,
                          std::atomic<size_t>& counter) {
    constexpr int maxDepth = 20;
    if (item.second >= maxDepth) return;

    WIN32_FIND_DATAW data{};
    const std::wstring pattern = joinPath(item.first, L"*");
    HANDLE handle = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data,
                                     FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (handle == INVALID_HANDLE_VALUE) return;
    do {
        if (data.cFileName[0] == L'.' &&
            (data.cFileName[1] == L'\0' ||
             (data.cFileName[1] == L'.' && data.cFileName[2] == L'\0'))) {
            continue;
        }
        const std::wstring full = joinPath(item.first, data.cFileName);
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) continue;
            if (skippedDirectoryNames().count(toLowerAscii(utf8(data.cFileName)))) continue;
            subdirectories.emplace_back(full, item.second + 1);
        } else {
            counter.fetch_add(1, std::memory_order_relaxed);
            const std::string name = toLowerAscii(utf8(data.cFileName));
            if (targets.count(name)) out[name].push_back(utf8(full));
        }
    } while (FindNextFileW(handle, &data));
    FindClose(handle);
}

struct DirectoryQueue {
    std::mutex mutex;
    std::condition_variable cv;
    std::vector<std::pair<std::wstring, int>> pending;
    size_t active = 0;
};

static void scanDrivesParallel(GlobalIndex& index, const std::set<std::string>& targets) {
    DirectoryQueue queue;
    for (const std::wstring& drive : fixedDrives()) queue.pending.emplace_back(drive, 0);

    std::atomic<size_t> counter{0};
    std::atomic<bool> finished{false};
    std::thread reporter([&]() {
        while (!finished.load()) {
            Sleep(1000);
            if (finished.load()) break;
            std::cerr << "\r已扫描 " << counter.load() << " 个文件" << std::flush;
        }
    });

    std::mutex mergeMutex;
    std::vector<std::thread> workers;
    const unsigned hardwareThreads = (std::max)(4u, std::thread::hardware_concurrency());
    const size_t workerCount = std::min<size_t>(12, hardwareThreads);
    for (size_t i = 0; i < workerCount; ++i) {
        workers.emplace_back([&]() {
            std::map<std::string, std::vector<std::string>> local;
            std::vector<std::pair<std::wstring, int>> subdirectories;
            while (true) {
                std::pair<std::wstring, int> item;
                {
                    std::unique_lock<std::mutex> lock(queue.mutex);
                    queue.cv.wait(lock, [&]() {
                        return !queue.pending.empty() || queue.active == 0;
                    });
                    if (queue.pending.empty()) break;
                    item = std::move(queue.pending.back());
                    queue.pending.pop_back();
                    ++queue.active;
                }
                subdirectories.clear();
                listDirectory(item, targets, subdirectories, local, counter);
                {
                    std::lock_guard<std::mutex> lock(queue.mutex);
                    for (auto& subdirectory : subdirectories) {
                        queue.pending.push_back(std::move(subdirectory));
                    }
                    --queue.active;
                }
                queue.cv.notify_all();
            }
            std::lock_guard<std::mutex> lock(mergeMutex);
            for (auto& entry : local) {
                auto& destination = index.filesByName[entry.first];
                destination.insert(destination.end(), entry.second.begin(), entry.second.end());
            }
        });
    }
    for (std::thread& worker : workers) worker.join();
    finished.store(true);
    reporter.join();
    std::cerr << "\r";
    index.filesScanned = counter.load();
}

static bool queryEverythingIndex(GlobalIndex& index, const std::set<std::string>& targets) {
    Everything_SetRequestFlags(EVERYTHING_REQUEST_FULL_PATH_AND_FILE_NAME);
    Everything_SetMax(0);
    Everything_SetSearchW(L"");
    if (!Everything_QueryW(TRUE)) return false;

    for (const std::string& target : targets) {
        const std::wstring phrase = L"\"" + wide(target) + L"\"";
        Everything_SetSearchW(phrase.c_str());
        if (!Everything_QueryW(TRUE)) continue;
        const DWORD count = Everything_GetNumResults();
        for (DWORD i = 0; i < count; ++i) {
            wchar_t buffer[32768] = {};
            if (!Everything_GetResultFullPathNameW(i, buffer, 32768)) continue;
            const std::string full = utf8(buffer);
            if (toLowerAscii(fs::u8path(full).filename().u8string()) != target) continue;
            if (icontains(full, "\\$recycle.bin\\") || icontains(full, "\\node_modules\\")) continue;
            index.filesByName[target].push_back(full);
        }
    }
    return true;
}

static bool loadIndexCache(GlobalIndex& index, const std::set<std::string>& targets) {
    const std::string cachePath = indexCachePath();
    if (cachePath.empty()) return false;
    std::ifstream in(fs::u8path(cachePath), std::ios::binary);
    if (!in) return false;

    std::string line;
    if (!std::getline(in, line) || line != "devhound-index 2") return false;
    if (!std::getline(in, line) || line.rfind("volumes ", 0) != 0) return false;
    if (line.substr(8) != volumeKey()) return false;
    if (!std::getline(in, line) || line.rfind("timestamp ", 0) != 0) return false;
    long long timestamp = 0;
    try {
        timestamp = std::stoll(line.substr(10));
    } catch (const std::exception&) {
        return false;
    }
    const long long now = static_cast<long long>(time(nullptr));
    if (timestamp <= 0 || now - timestamp > indexCacheTtl()) return false;
    index.cacheTimestamp = timestamp;

    bool inVersions = false;
    while (std::getline(in, line)) {
        if (line == "files") {
            inVersions = false;
            continue;
        }
        if (line == "versions") {
            inVersions = true;
            continue;
        }
        if (inVersions) {
            const size_t first = line.find('\t');
            if (first == std::string::npos) continue;
            const size_t second = line.find('\t', first + 1);
            if (second == std::string::npos) continue;
            index.versions[line.substr(0, first) + '\x1f' +
                           toLowerAscii(line.substr(first + 1, second - first - 1))] =
                line.substr(second + 1);
            continue;
        }
        const size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        const std::string name = line.substr(0, tab);
        if (!targets.count(name)) continue;
        // A persistent cache (--keep-index) survives 24 h; the default temp index is removed on exit.
        const std::string cachedPath = line.substr(tab + 1);
        std::error_code ec;
        if (!fs::is_regular_file(fs::u8path(cachedPath), ec)) continue;
        index.filesByName[name].push_back(cachedPath);
    }
    return !index.filesByName.empty();
}

static void saveIndexCache(const GlobalIndex& index) {
    const std::string cachePath = indexCachePath();
    if (cachePath.empty()) return;
    std::ofstream out(fs::u8path(cachePath), std::ios::binary | std::ios::trunc);
    if (!out) return;
    out << "devhound-index 2\n"
        << "volumes " << volumeKey() << "\n"
        << "timestamp "
        << (index.cacheTimestamp > 0 ? index.cacheTimestamp
                                     : static_cast<long long>(time(nullptr)))
        << "\n"
        << "count " << index.filesScanned << "\n"
        << "files\n";
    for (const auto& entry : index.filesByName) {
        for (const std::string& path : entry.second) out << entry.first << '\t' << path << '\n';
    }
    out << "versions\n";
    for (const auto& entry : index.versions) {
        const size_t sep = entry.first.find('\x1f');
        if (sep == std::string::npos) continue;
        out << entry.first.substr(0, sep) << '\t' << entry.first.substr(sep + 1) << '\t'
            << entry.second << '\n';
    }
}

static std::string buildFileIndex(GlobalIndex& index, const std::set<std::string>& targets,
                                  bool useCache, bool refresh) {
    if (queryEverythingIndex(index, targets)) {
        index.fullScanDone = true;
        return "Everything SDK";
    }
    if (useCache && !refresh && loadIndexCache(index, targets)) {
        index.fullScanDone = true;
        return persistentIndex ? "local cache" : "temporary index";
    }
    scanDrivesParallel(index, targets);
    index.fullScanDone = true;
    return "parallel disk scan";
}

static std::string probeVersion(const ToolEntry& tool, const std::string& exePath,
                                std::atomic<int>& budget) {
    if (budget.load() <= 0) return {};
    std::vector<std::string> commands;
    if (!tool.command.empty()) commands.push_back(tool.command);
    commands.insert(commands.end(), tool.alternatives.begin(), tool.alternatives.end());
    for (const std::string& command : commands) {
        if (budget.fetch_sub(1) <= 0) break;
        const CommandResult result =
            runCommand("\"" + exePath + "\" " + remainingArgs(command), 3000);
        if (result.timedOut || !result.started) continue;
        const std::string version = extractVersion(result.output, tool.versionRegex);
        if (!version.empty()) return version;
    }
    return {};
}

static std::string describeVersion(const ToolEntry& tool, const std::string& path,
                                   std::atomic<int>& budget, GlobalIndex& index) {
    static const std::string unknownMarker = "\x01";
    const std::string key = versionKey(tool.id, path);
    {
        std::lock_guard<std::mutex> lock(index.versionsMutex);
        auto cached = index.versions.find(key);
        if (cached != index.versions.end()) {
            return cached->second == unknownMarker ? std::string() : cached->second;
        }
    }
    std::string version = probeVersion(tool, path, budget);
    if (version.empty() && !isScriptFile(path) && isMzArchive(fs::u8path(path))) {
        version = peVersion(fs::u8path(path));
    }
    {
        std::lock_guard<std::mutex> lock(index.versionsMutex);
        index.versions[key] = version.empty() ? unknownMarker : version;
    }
    return version;
}

static std::string describeIndexedVersion(const ToolEntry& tool, const std::string& path,
                                          std::atomic<int>& budget, GlobalIndex& index,
                                          std::atomic<int>& fallbackProbes) {
    const std::string key = versionKey(tool.id, path);
    {
        std::lock_guard<std::mutex> lock(index.versionsMutex);
        auto cached = index.versions.find(key);
        if (cached != index.versions.end()) {
            return cached->second == "\x01" ? std::string() : cached->second;
        }
    }

    std::string version;
    if (!isScriptFile(path)) {
        const fs::path file = fs::u8path(path);
        if (isMzArchive(file)) version = peVersion(file);
    }
    if (version.empty() && fallbackProbes.fetch_sub(1) > 0) {
        version = probeVersion(tool, path, budget);
    }

    std::lock_guard<std::mutex> lock(index.versionsMutex);
    index.versions[key] = version.empty() ? "\x01" : version;
    return version;
}

static void addInstance(Result& result, const std::string& path, const std::string& version,
                        const char* source, int priority) {
    if (path.empty() || result.instances.size() >= 300) return;
    for (Instance& instance : result.instances) {
        if (iequals(instance.path, path)) {
            if (instance.version.empty() && !version.empty()) instance.version = version;
            if (priority < instance.priority) {
                instance.source = source;
                instance.priority = priority;
            }
            return;
        }
    }
    result.instances.push_back({version, path, source, priority});
}

static std::vector<std::string> registryCandidates(const ToolEntry& tool, const GlobalIndex& index) {
    std::vector<std::string> out;
    auto appPaths = index.appPaths.find(toLowerAscii(tool.executable));
    if (appPaths != index.appPaths.end() && matchesExpectedExecutable(tool, appPaths->second)) {
        out.push_back(appPaths->second);
    }

    static const std::set<std::string> genericWords = {
        "microsoft", "visual", "studio", "runtime", "compiler", "client",
        "server",    "tools",  "tool",   "suite",   "package",  "manager"};
    std::vector<std::string> needles;
    if (tool.name.size() >= 4) needles.push_back(toLowerAscii(tool.name));
    if (tool.id.size() >= 4) needles.push_back(toLowerAscii(tool.id));
    for (const std::string& part : splitList(tool.name, '/')) {
        if (part.size() >= 5 && !genericWords.count(toLowerAscii(part))) {
            needles.push_back(toLowerAscii(part));
        }
    }

    for (const UninstallEntry& entry : index.uninstall) {
        const std::string& display = entry.displayLower;
        bool matched = false;
        for (const std::string& needle : needles) {
            if (display.find(needle) != std::string::npos) {
                matched = true;
                break;
            }
        }
        if (!matched) continue;
        if (!entry.installLocation.empty() && !tool.executable.empty()) {
            const fs::path candidate = fs::u8path(entry.installLocation) / tool.executable;
            if (matchesExpectedExecutable(tool, candidate.u8string())) {
                out.push_back(candidate.u8string());
            }
        }
        if (!entry.displayIcon.empty()) {
            std::string icon = entry.displayIcon;
            const size_t comma = icon.find(',');
            if (comma != std::string::npos) icon.erase(comma);
            icon = trim(icon);
            if (matchesExpectedExecutable(tool, icon)) out.push_back(icon);
        }
    }
    return out;
}

static std::vector<std::string> androidCandidates(const ToolEntry& tool) {
    std::vector<std::string> out;
    for (const wchar_t* name : {L"ANDROID_HOME", L"ANDROID_SDK_ROOT"}) {
        const std::string root = environmentValue(name);
        if (root.empty()) continue;
        const fs::path base = fs::u8path(root);
        const fs::path subdirs[] = {base, base / "platform-tools", base / "emulator",
                                    base / "cmdline-tools" / "latest" / "bin",
                                    base / "tools" / "bin"};
        for (const fs::path& sub : subdirs) {
            const fs::path candidate = sub / tool.executable;
            if (existsFile(candidate.u8string())) out.push_back(candidate.u8string());
        }
    }
    return out;
}

static bool cachedVersion(const ToolEntry& tool, const std::string& path, GlobalIndex& index,
                          std::string& out) {
    std::lock_guard<std::mutex> lock(index.versionsMutex);
    auto it = index.versions.find(versionKey(tool.id, path));
    if (it == index.versions.end()) return false;
    out = it->second == "\x01" ? std::string() : it->second;
    return true;
}

static Result scanTool(const ToolEntry& tool, GlobalIndex& index, bool fullScan) {
    Result result;
    result.tool = tool;
    std::atomic<int> budget{120};
    std::string cliVersionOnly;

    const std::vector<std::string> pathEntries = findOnPath(tool.executable, index);

    std::vector<std::string> candidates = registryCandidates(tool, index);
    auto processIt = index.processes.find(toLowerAscii(tool.executable));
    if (processIt != index.processes.end()) {
        candidates.insert(candidates.end(), processIt->second.begin(), processIt->second.end());
    }
    const std::vector<std::string> android = androidCandidates(tool);
    candidates.insert(candidates.end(), android.begin(), android.end());

    bool installed = !pathEntries.empty();
    if (!installed && !tool.executable.empty()) {
        installed = index.filesByName.count(toLowerAscii(tool.executable)) != 0;
    }
    if (!installed) {
        for (const std::string& candidate : candidates) {
            if (existsFile(candidate)) {
                installed = true;
                break;
            }
        }
    }
    if (!installed && !tool.command.empty()) {
        const std::string token = firstToken(tool.command);
        if (!token.empty() && !findOnPath(token, index).empty()) installed = true;
    }
    if (!installed) return result;

    std::vector<std::string> commands;
    if (!tool.command.empty()) commands.push_back(tool.command);
    commands.insert(commands.end(), tool.alternatives.begin(), tool.alternatives.end());
    if (tool.id == "frida" || tool.id == "objection" || tool.id == "mitmproxy" || tool.id == "aider") {
        commands.push_back("python -m " + tool.id + " --version");
    }

    bool cacheSatisfied = false;
    if (!pathEntries.empty()) {
        std::vector<std::string> cachedVersions;
        bool allKnown = true;
        for (const std::string& path : pathEntries) {
            std::string value;
            if (!cachedVersion(tool, path, index, value)) {
                allKnown = false;
                break;
            }
            cachedVersions.push_back(value);
        }
        if (allKnown) {
            for (size_t i = 0; i < pathEntries.size(); ++i) {
                addInstance(result, pathEntries[i], cachedVersions[i], l10n::sourceCli, 0);
            }
            cacheSatisfied = true;
        }
    }

    if (!cacheSatisfied) {
        bool cliVersionFound = false;
        for (const std::string& command : commands) {
            if (command.empty()) continue;
            const std::string token = firstToken(command);
            const std::vector<std::string> resolved =
                token.empty() ? std::vector<std::string>() : findOnPath(token, index);
            const std::string invocation =
                resolved.empty() ? command
                                 : "\"" + resolved.front() + "\" " + remainingArgs(command);
            const CommandResult run = runCommand(invocation, 3000);
            if (run.timedOut || !run.started) continue;
            const std::string version = extractVersion(run.output, tool.versionRegex);
            if (version.empty()) continue;
            if (pathEntries.empty()) {
                cliVersionOnly = version;
                cliVersionFound = true;
                break;
            }
            for (const std::string& path : pathEntries) {
                addInstance(result, path, version, l10n::sourceCli, 0);
                std::lock_guard<std::mutex> lock(index.versionsMutex);
                index.versions[versionKey(tool.id, path)] = version;
            }
            cliVersionFound = true;
            break;
        }
        const bool importProbe = tool.command.rfind("python -c", 0) == 0 ||
                                 tool.command.rfind("python3 -c", 0) == 0;
        if (!cliVersionFound && importProbe && !pathEntries.empty()) {
            std::lock_guard<std::mutex> lock(index.versionsMutex);
            for (const std::string& path : pathEntries) {
                index.versions[versionKey(tool.id, path)] = "\x01";
            }
        }
    }

    std::set<std::string> seen;
    for (const std::string& candidate : candidates) {
        if (!existsFile(candidate)) continue;
        if (!matchesExpectedExecutable(tool, candidate) || isUnsafeCandidate(candidate)) continue;
        if (!seen.insert(toLowerAscii(candidate)).second) continue;
        addInstance(result, candidate, describeVersion(tool, candidate, budget, index),
                    l10n::sourcePath, 1);
    }

    if (fullScan && !tool.executable.empty()) {
        auto files = index.filesByName.find(toLowerAscii(tool.executable));
        if (files != index.filesByName.end()) {
            std::vector<std::string> paths;
            for (const std::string& path : files->second) {
                if (!matchesExpectedExecutable(tool, path) || isUnsafeCandidate(path)) continue;
                if (isScriptFile(path) || isMzArchive(fs::u8path(path))) paths.push_back(path);
            }
            std::sort(paths.begin(), paths.end());

            std::vector<std::string> versions(paths.size());
            std::atomic<int> fallbackProbes{2};
            std::atomic<size_t> next{0};
            const unsigned hardwareThreads = (std::max)(2u, std::thread::hardware_concurrency());
            const size_t workerCount = std::min<size_t>(8, hardwareThreads);
            std::vector<std::thread> pool;
            for (size_t i = 0; i < workerCount; ++i) {
                pool.emplace_back([&]() {
                    while (true) {
                        const size_t slot = next.fetch_add(1);
                        if (slot >= paths.size()) break;
                        versions[slot] = describeIndexedVersion(tool, paths[slot], budget, index,
                                                                fallbackProbes);
                    }
                });
            }
            for (std::thread& worker : pool) worker.join();

            for (size_t i = 0; i < paths.size(); ++i) {
                if (!seen.insert(toLowerAscii(paths[i])).second) continue;
                addInstance(result, paths[i], versions[i], l10n::sourceIndex, 2);
            }
        }
    }

    if (result.instances.empty() && !cliVersionOnly.empty()) {
        addInstance(result, "-", cliVersionOnly, l10n::sourceCli, 0);
    }
    return result;
}

static std::string jsonEscape(const std::string& value) {
    std::ostringstream out;
    for (unsigned char c : value) {
        switch (c) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\b': out << "\\b"; break;
            case '\f': out << "\\f"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default:
                if (c < 0x20) {
                    out << "\\u" << std::hex << std::uppercase << static_cast<int>(c) << std::dec;
                } else {
                    out << static_cast<char>(c);
                }
        }
    }
    return out.str();
}

struct Summary {
    size_t scanned = 0;
    size_t found = 0;
    size_t instances = 0;
    size_t cli = 0;
    size_t path = 0;
    size_t index = 0;
};

static Summary summarize(const std::vector<Result>& results) {
    Summary summary;
    summary.scanned = results.size();
    for (const Result& result : results) {
        if (result.found()) ++summary.found;
        for (const Instance& instance : result.instances) {
            ++summary.instances;
            if (instance.source == l10n::sourceCli) ++summary.cli;
            else if (instance.source == l10n::sourcePath) ++summary.path;
            else if (instance.source == l10n::sourceIndex) ++summary.index;
        }
    }
    return summary;
}

static bool writeJson(const fs::path& file, const std::vector<Result>& results) {
    const Summary summary = summarize(results);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << "{\n"
        << "  \"format\":\"devhound.compact-v2\",\n"
        << "  \"language\":\"" << l10n::languageTag() << "\",\n"
        << "  \"summary\":{\"scanned\":" << summary.scanned << ",\"found\":" << summary.found
        << ",\"instances\":" << summary.instances << ",\"cli\":" << summary.cli
        << ",\"path\":" << summary.path << ",\"index\":" << summary.index << "},\n"
        << "  \"catalog\":{";
    for (size_t i = 0; i < results.size(); ++i) {
        if (i) out << ",";
        const Result& result = results[i];
        out << "\"" << jsonEscape(result.tool.id) << "\":[\"" << jsonEscape(result.tool.name)
            << "\",\"" << jsonEscape(l10n::category(result.tool.category)) << "\"]";
    }
    out << "},\n  \"found\":{";
    bool first = true;
    for (const Result& result : results) {
        if (!result.found()) continue;
        if (!first) out << ",";
        first = false;
        out << "\"" << jsonEscape(result.tool.id) << "\":[";
        for (size_t i = 0; i < result.instances.size(); ++i) {
            if (i) out << ",";
            const Instance& instance = result.instances[i];
            out << "[\""
                << jsonEscape(instance.version.empty() ? l10n::versionUnknown : instance.version)
                << "\",\"" << jsonEscape(instance.path) << "\",\"" << jsonEscape(instance.source)
                << "\"]";
        }
        out << "]";
    }
    out << "},\n  \"notFound\":[";
    first = true;
    for (const Result& result : results) {
        if (result.found()) continue;
        if (!first) out << ",";
        first = false;
        out << "\"" << jsonEscape(result.tool.id) << "\"";
    }
    out << "]\n}\n";
    return static_cast<bool>(out);
}

static std::string htmlEscape(const std::string& value) {
    std::string out;
    for (char c : value) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

static bool writeHtml(const fs::path& file, const std::vector<Result>& results) {
    const Summary summary = summarize(results);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << "<!doctype html><html lang=\"zh-CN\"><meta charset=\"utf-8\"><head><title>DevHound</title>"
        << "<style>body{font:14px Segoe UI,Arial,sans-serif;margin:24px;color:#202124}"
        << "table{border-collapse:collapse;width:100%}th,td{border:1px solid #ddd;padding:7px 9px;"
        << "text-align:left;vertical-align:top}th{background:#f4f6f8}.ok{color:#137333}"
        << ".no{color:#888}code{font:12px Consolas,monospace;word-break:break-all;white-space:pre-wrap}</style></head><body>"
        << "<h1>" << l10n::reportTitle << "</h1><p>共扫描 "
        << summary.scanned << " 个工具，找到 " << summary.found << " 个已安装工具，共 "
        << summary.instances << " 处安装（" << l10n::sourceCli << " " << summary.cli << " / "
        << l10n::sourcePath << " " << summary.path << " / " << l10n::sourceIndex << " "
        << summary.index << "）</p><table><thead><tr><th>" << l10n::columnStatus << "</th><th>"
        << l10n::columnCategory << "</th><th>" << l10n::columnName << "</th><th>"
        << l10n::columnVersion << "</th><th>" << l10n::columnPath << "</th><th>"
        << l10n::columnSource << "</th></tr></thead><tbody>";

    for (const Result& result : results) {
        const std::string category = htmlEscape(l10n::category(result.tool.category));
        const std::string name = htmlEscape(result.tool.name);
        if (!result.found()) {
            out << "<tr><td class=\"no\">" << l10n::notFoundLabel << "</td><td>" << category
                << "</td><td>" << name << "</td><td>-</td><td>-</td><td>-</td></tr>";
            continue;
        }
        const size_t rowSpan = result.instances.size();
        for (size_t i = 0; i < result.instances.size(); ++i) {
            const Instance& instance = result.instances[i];
            out << "<tr>";
            if (i == 0) {
                out << "<td class=\"ok\" rowspan=\"" << rowSpan << "\">" << l10n::installedLabel
                    << (rowSpan > 1 ? " (" + std::to_string(rowSpan) + ")" : "")
                    << "</td><td rowspan=\"" << rowSpan << "\">" << category
                    << "</td><td rowspan=\"" << rowSpan << "\">" << name << "</td>";
            }
            out << "<td>"
                << htmlEscape(instance.version.empty() ? l10n::versionUnknown : instance.version)
                << "</td><td><code>" << htmlEscape(instance.path) << "</code></td><td>"
                << htmlEscape(instance.source) << "</td></tr>";
        }
    }
    out << "</tbody></table></body></html>";
    return static_cast<bool>(out);
}

static std::string argumentValue(int argc, char** argv, const std::string& option) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg.rfind(option + "=", 0) == 0) {
            return arg.substr(option.size() + 1);
        }
        if (option == arg) {
            if (i + 1 >= argc) return {};
            const std::string value = argv[i + 1];
            // A flag is not a value: `--json --no-cache` must fail instead of writing a file
            // literally named "--no-cache".
            if (!value.empty() && value[0] == '-') return {};
            return value;
        }
    }
    return {};
}

static bool hasFlag(int argc, char** argv, const std::string& flag) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (flag == arg || arg.rfind(flag + "=", 0) == 0) return true;
    }
    return false;
}

// Convert a wide-char argument to UTF-8 so non-ASCII paths (e.g. Chinese directory names)
// survive argv decoding. Windows hands narrow main() an ANSI-decoded argv, which turns any
// non-ACP character into '?' and made --json/--html silently write nothing.
static std::string toUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size,
                        nullptr, nullptr);
    return out;
}

static int runApp(int argc, char** argv) {
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);

    if (hasFlag(argc, argv, "--help") || hasFlag(argc, argv, "-h")) {
        std::cout << "DevHound - Windows 开发环境扫描工具\n\n"
                  << "  --list [文件]   工具清单 CSV（默认使用 DevHound 同目录 tools.csv）\n"
                  << "  --html [文件]   生成 HTML（不带值时生成到 DevHound 同目录 devhound-report.html）\n"
                  << "  --json [文件]   生成 JSON（不带值时生成到 DevHound 同目录 devhound-report.json）\n"
                  << "  --pause         扫描结束后等待回车再关闭\n"
                  << "  --fast          跳过全盘索引（仅 PATH 与注册表）\n"
                  << "  --refresh       忽略遗留的索引文件\n"
                  << "  --keep-index    在多次运行之间保留索引缓存\n"
                  << "  --no-cache      不读写任何索引文件\n";
        return 0;
    }

    const std::string rawList = argumentValue(argc, argv, "--list");
    const std::string rawHtml = argumentValue(argc, argv, "--html");
    const std::string rawJson = argumentValue(argc, argv, "--json");
    const std::string listFile =
        (hasFlag(argc, argv, "--list") && !rawList.empty())
            ? normalizePathArgument(rawList, "tools.csv", ".csv")
            : externalCatalogPath();
    const std::string htmlFile = hasFlag(argc, argv, "--html")
                                     ? normalizePathArgument(rawHtml, "devhound-report.html", ".html")
                                     : "";
    const std::string jsonFile = hasFlag(argc, argv, "--json")
                                     ? normalizePathArgument(rawJson, "devhound-report.json", ".json")
                                     : "";
    const bool fullScan = !hasFlag(argc, argv, "--fast");
    persistentIndex = hasFlag(argc, argv, "--keep-index");
    removeLegacyIndex();

    const std::vector<ToolEntry> entries =
        listFile.empty() ? loadEmbeddedTools() : loadTools(fs::u8path(listFile));
    if (entries.empty()) {
        std::cerr << "未能加载工具条目"
                  << (listFile.empty() ? "（内置清单缺失）" : ": " + listFile) << "\n";
        return 1;
    }

    GlobalIndex index;
    const ULONGLONG profileStart = GetTickCount64();
    const bool profile = !environmentValue(L"DEVHOUND_PROFILE").empty();
    auto mark = [&](const char* label) {
        if (profile) std::cerr << "[profile] " << label << ": " << (GetTickCount64() - profileStart)
                               << " ms\n";
    };
    collectAppPaths(index);
    collectUninstall(index);
    collectProcesses(index);
    collectPathIndex(index);
    mark("registry+processes");

    if (fullScan) {
        std::set<std::string> targets;
        for (const ToolEntry& entry : entries) {
            if (!entry.executable.empty()) targets.insert(toLowerAscii(entry.executable));
        }
        std::cerr << "正在建立全盘文件索引...\n";
        const std::string backend = buildFileIndex(index, targets,
                                                   !hasFlag(argc, argv, "--no-cache"),
                                                   hasFlag(argc, argv, "--refresh"));
        size_t matched = 0;
        for (const auto& entry : index.filesByName) matched += entry.second.size();
        std::cerr << "索引来源: " << backend << "（" << matched << " 个匹配文件）\n";
    }
    mark("file index");

    std::vector<Result> results(entries.size());
    {
        std::atomic<size_t> next{0};
        const unsigned hardwareThreads = (std::max)(2u, std::thread::hardware_concurrency());
        const size_t workerCount = std::min<size_t>(12, hardwareThreads);
        std::vector<std::thread> pool;
        for (size_t i = 0; i < workerCount; ++i) {
            pool.emplace_back([&]() {
                while (true) {
                    const size_t slot = next.fetch_add(1);
                    if (slot >= entries.size()) break;
                    const ULONGLONG toolStart = GetTickCount64();
                    results[slot] = scanTool(entries[slot], index, fullScan);
                    if (profile) {
                        std::lock_guard<std::mutex> lock(index.versionsMutex);
                        std::cerr << "[profile]   " << entries[slot].id << ": "
                                  << (GetTickCount64() - toolStart) << " ms\n";
                    }
                }
            });
        }
        for (std::thread& worker : pool) worker.join();
    }
    mark("tool scan");

    for (size_t i = 0; i < entries.size(); ++i) {
        const ToolEntry& entry = entries[i];
        Result& result = results[i];
        std::sort(result.instances.begin(), result.instances.end(),
                  [](const Instance& a, const Instance& b) { return a.path < b.path; });

        if (!result.found()) {
            std::cout << "[" << l10n::notFoundLabel << "] " << l10n::category(entry.category)
                      << " / " << entry.name << "\n";
        } else {
            std::cout << "[" << l10n::installedLabel << "] " << l10n::category(entry.category)
                      << " / " << entry.name;
            if (result.instances.size() > 1) {
                std::cout << " (" << result.instances.size() << " " << l10n::labelInstances << ")";
            }
            std::cout << "\n";
            for (const Instance& instance : result.instances) {
                std::cout << "    - "
                          << (instance.version.empty() ? l10n::versionUnknown : instance.version)
                          << " | " << instance.path << " | " << instance.source << "\n";
            }
        }
    }

    bool reportsWritten = true;
    if (!htmlFile.empty() && !writeHtml(fs::u8path(htmlFile), results)) {
        std::cerr << "Could not write the HTML report to " << htmlFile << "\n";
        reportsWritten = false;
    }
    if (!jsonFile.empty() && !writeJson(fs::u8path(jsonFile), results)) {
        std::cerr << "Could not write the JSON report to " << jsonFile << "\n";
        reportsWritten = false;
    }
    if (fullScan && !hasFlag(argc, argv, "--no-cache")) saveIndexCache(index);
    if (!persistentIndex) removeIndexCache();
    mark("reports+cache");

    const Summary summary = summarize(results);
    std::cout << "\n共扫描 " << summary.scanned << " 个工具，找到 " << summary.found
              << " 个已安装工具，共 " << summary.instances << " 处安装（" << l10n::sourceCli << " "
              << summary.cli << " / " << l10n::sourcePath << " " << summary.path << " / "
              << l10n::sourceIndex << " " << summary.index << "）\n";
    return reportsWritten ? 0 : 2;
}

int wmain(int argc, wchar_t** wideArgv) {
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> storage;
    storage.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) storage.push_back(toUtf8(wideArgv[i]));
    std::vector<char*> argv;
    argv.reserve(storage.size());
    for (std::string& item : storage) argv.push_back(item.data());
    try {
        const int argcUtf8 = static_cast<int>(argv.size());
        const int result = runApp(argcUtf8, argv.data());
        if (argcUtf8 == 1 || hasFlag(argcUtf8, argv.data(), "--pause")) {
            if (result == 0) {
                std::cout << "\n按回车键退出...";
                std::cout.flush();
                std::cin.get();
            }
        }
        return result;
    } catch (const std::exception& error) {
        std::cerr << "Fatal: " << error.what() << "\n";
        return 1;
    } catch (...) {
        std::cerr << "Fatal: unknown error\n";
        return 1;
    }
}
