#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#if defined(_WIN32)
#include <io.h>
#endif

#include "AppLog.h"
#include "PostProcessTestSupport.h"
#include "preview/SearchTrace.h"

namespace
{
namespace fs = std::filesystem;
using postprocess_test::Require;

std::string ReadText(const fs::path& path, std::ios::openmode mode = std::ios::binary)
{
    std::ifstream input(path, mode);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

DownTool::AppLogOptions FileOptions(const fs::path& path)
{
    DownTool::AppLogOptions options;
    options.SetFilePath(path);
    return options;
}

// 每个用例结束时关闭日志文件，下次运行才能清理测试目录。
void CloseAppLog()
{
    std::string error;
    DownTool::InitializeAppLog({}, error);
}

bool TestWritesComponentLinesToChinesePath(const fs::path& root)
{
    const fs::path logPath = root / fs::u8path("中文目录") / "app.log";
    std::string error;
    const bool initialized = DownTool::InitializeAppLog(FileOptions(logPath), error);
    DownTool::GetLogger("Download")->warn("瓦片请求失败 HTTP {}", 403);
    DownTool::GetLogger("Export")->info("任务开始");
    DownTool::GetLogger("Download")->debug("默认级别不写调试信息");
    const std::string text = ReadText(logPath);
    CloseAppLog();

    return Require(initialized, "中文路径下的日志文件打开失败：" + error) &&
           Require(text.find("] [warning] [") != std::string::npos &&
                       text.find("[Download] 瓦片请求失败 HTTP 403\n") != std::string::npos,
                   "警告缺少级别、模块或内容：" + text) &&
           Require(text.find("[Export] 任务开始\n") != std::string::npos, "info 日志未写入：" + text) &&
           Require(text.rfind("[20", 0) == 0, "日志行没有以时间开头：" + text) &&
           Require(text.find("默认级别不写调试信息") == std::string::npos, "默认级别写入了调试信息");
}

bool TestAppendsAfterReinitialization(const fs::path& root)
{
    const fs::path logPath = root / "append" / "app.log";
    std::string error;
    DownTool::InitializeAppLog(FileOptions(logPath), error);
    DownTool::GetLogger("App")->info("第一次启动");
    DownTool::InitializeAppLog(FileOptions(logPath), error);
    DownTool::GetLogger("App")->info("第二次启动");
    const std::string text = ReadText(logPath);
    CloseAppLog();

    return Require(text.find("第一次启动") != std::string::npos &&
                       text.find("第二次启动") != std::string::npos,
                   "重新初始化后清空了旧日志：" + text);
}

bool TestRotatesBySize(const fs::path& root)
{
    const fs::path directory = root / "rotate";
    DownTool::AppLogOptions options = FileOptions(directory / "app.log");
    options.SetMaxFileBytes(2048);
    options.SetMaxHistoryFiles(2);
    std::string error;
    const bool initialized = DownTool::InitializeAppLog(options, error);
    for (int index = 0; index < 200; ++index)
    {
        DownTool::GetLogger("Download")->info("滚动测试第 {} 行", index);
    }
    CloseAppLog();

    return Require(initialized, "滚动日志打开失败：" + error) &&
           Require(fs::exists(directory / "app.log") && fs::exists(directory / "app.1.log") &&
                       fs::exists(directory / "app.2.log"),
                   "超过大小后没有滚动出历史文件") &&
           Require(!fs::exists(directory / "app.3.log"), "历史文件数超过上限") &&
           Require(fs::file_size(directory / "app.1.log") <= 2048, "单个历史文件超过大小上限") &&
           Require(ReadText(directory / "app.log").find("第 199 行") != std::string::npos,
                   "最新日志不在当前文件中");
}

bool TestUnopenableFileDoesNotThrow(const fs::path& root)
{
    // 父路径是普通文件，日志文件无法创建。
    const fs::path blocker = root / "blocker";
    std::ofstream(blocker) << "not a directory";
    std::string error;
    const bool initialized = DownTool::InitializeAppLog(FileOptions(blocker / "app.log"), error);
    DownTool::GetLogger("Download")->error("文件打不开时日志调用也不能抛异常");
    CloseAppLog();

    return Require(!initialized, "无法创建的日志文件被报告为成功") &&
           Require(!error.empty(), "日志文件打开失败时没有错误信息");
}

bool TestMasksUrlSecrets()
{
    const auto expectMasked = [](std::string_view url, std::string_view expected)
    {
        const std::string masked = DownTool::MaskUrlSecrets(url);
        return Require(masked == expected,
                       "URL 打码结果错误：" + std::string(url) + " -> " + masked);
    };
    return expectMasked("https://t0.tianditu.gov.cn/img_w/wmts?x=1&y=2&tk=abcdef",
                        "https://t0.tianditu.gov.cn/img_w/wmts?x=1&y=2&tk=***") &&
           expectMasked("https://host/api/tile?x=1&key=secret&gb=0",
                        "https://host/api/tile?x=1&key=***&gb=0") &&
           expectMasked("https://host/path?TK=ABC#frag", "https://host/path?TK=***#frag") &&
           expectMasked("https://host/path?flag&ak=1&token=",
                        "https://host/path?flag&ak=***&token=***") &&
           expectMasked("https://host/monkey?monkey=1&keyword=2",
                        "https://host/monkey?monkey=1&keyword=2") &&
           expectMasked("https://host/path?x=1&", "https://host/path?x=1&") &&
           expectMasked("https://host/path", "https://host/path") &&
           // 夹在一段说明里的 URL：值在空白或引号处结束，后面的文字原样保留。
           expectMasked("status=403 final_url=https://host/DataServer?T=img_w&tk=abc error=超时",
                        "status=403 final_url=https://host/DataServer?T=img_w&tk=*** error=超时") &&
           expectMasked(R"({"url":"https://restapi.amap.com/v3/place?keywords=a&key=abc"})",
                        R"({"url":"https://restapi.amap.com/v3/place?keywords=a&key=***"})") &&
           expectMasked("a?tk=1 b?key=2&x=3", "a?tk=*** b?key=***&x=3") &&
           expectMasked("note key=abc & tk value", "note key=abc & tk value");
}

bool TestSearchTraceWritesComponentAndMasksSecrets(const fs::path& root)
{
    const fs::path logPath = root / "trace" / "app.log";
    std::string error;
    DownTool::InitializeAppLog(FileOptions(logPath), error);
    DomDownToolPreview::writeSearchTrace(
        "Controller", "tianditu_timeline_response",
        "status=200 final_url=https://t0.tianditu.gov.cn/x?T=vec&tk=abcdef error=");
    DomDownToolPreview::writeSearchTrace("App", "event_only");
    DomDownToolPreview::writeSearchDebugTrace("TianDiTuWebView", "fetch_dispatch_start", "id=1");
    const std::string text = ReadText(logPath);
    CloseAppLog();

    return Require(text.find("[Controller] tianditu_timeline_response status=200 "
                             "final_url=https://t0.tianditu.gov.cn/x?T=vec&tk=*** error=\n") !=
                       std::string::npos,
                   "跟踪记录缺少模块、事件或打码后的地址：" + text) &&
           Require(text.find("abcdef") == std::string::npos, "跟踪记录泄露了天地图 tk：" + text) &&
           Require(text.find("[App] event_only\n") != std::string::npos,
                   "没有详情的跟踪记录格式错误：" + text) &&
           Require(text.find("fetch_dispatch_start") == std::string::npos,
                   "默认级别写入了逐瓦片的调试记录：" + text);
}

#if defined(_WIN32)
bool TestConsoleShowsOnlyWarnings(const fs::path& root)
{
    const fs::path capturePath = root / "console.txt";
    std::fflush(stdout);
    const int savedStdout = _dup(_fileno(stdout));
    FILE* captured = nullptr;
    if (savedStdout < 0 || _wfreopen_s(&captured, capturePath.c_str(), L"w", stdout) != 0)
    {
        return Require(false, "无法重定向标准输出");
    }

    DownTool::AppLogOptions options;
    options.SetConsoleWarnings(true);
    std::string error;
    const bool initialized = DownTool::InitializeAppLog(options, error);
    DownTool::GetLogger("Download")->info("控制台不显示的过程信息");
    DownTool::GetLogger("Download")->warn("控制台显示的警告 {}", 7);
    CloseAppLog();

    std::fflush(stdout);
    _dup2(savedStdout, _fileno(stdout));
    _close(savedStdout);
    // 文本模式读取，抵消 C 运行库写 stdout 时的换行转换。
    const std::string text = ReadText(capturePath, std::ios::in);
    return Require(initialized, "控制台日志初始化失败：" + error) &&
           Require(text == "\n控制台显示的警告 7\n", "控制台输出不符合预期：[" + text + "]");
}
#endif

bool RunTest()
{
    const fs::path root = postprocess_test::MakeTestRoot("AppLogTest");
    if (!postprocess_test::ResetDirectory(root))
    {
        return false;
    }
    if (!TestWritesComponentLinesToChinesePath(root) || !TestAppendsAfterReinitialization(root) ||
        !TestRotatesBySize(root) || !TestUnopenableFileDoesNotThrow(root) ||
        !TestMasksUrlSecrets() || !TestSearchTraceWritesComponentAndMasksSecrets(root))
    {
        return false;
    }
#if defined(_WIN32)
    if (!TestConsoleShowsOnlyWarnings(root))
    {
        return false;
    }
#endif
    std::cout << "AppLogTest passed\n";
    return true;
}
} // namespace

int main()
{
    return postprocess_test::RunGuarded(RunTest);
}
