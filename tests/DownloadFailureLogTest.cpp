#include "PostProcessTestSupport.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "AppLog.h"

#if defined(_WIN32)
#include "SlowTileHttpServer.h"
#endif

namespace
{
namespace fs = std::filesystem;
using postprocess_test::Require;

#if defined(_WIN32)
// 下载 z{zoom} 上从 (0, 0) 到 (maxX, maxY) 的矩形瓦片范围。
class RangeDown final : public DownTool::GoogleDownBase
{
  public:
    RangeDown(int32_t maxX, int32_t maxY) : maxX_(maxX), maxY_(maxY) {}

    void CalculateDownRange() override
    {
        MinTile = DownTool::Tile(0, 0, Zoom);
        MaxTile = DownTool::Tile(maxX_, maxY_, Zoom);
    }

  private:
    int32_t maxX_ = 0;
    int32_t maxY_ = 0;
};

std::string ReadText(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// 返回以 message 结尾的整行（不含换行），用来同时核对级别和正文；找不到时返回空串。
std::string FindLogLine(const std::string& text, const std::string& message)
{
    const size_t position = text.find(message + "\n");
    if (position == std::string::npos)
    {
        return {};
    }
    const size_t previousNewline = text.rfind('\n', position);
    const size_t lineStart = previousNewline == std::string::npos ? 0 : previousNewline + 1;
    return text.substr(lineStart, position + message.size() - lineStart);
}

size_t CountOccurrences(const std::string& text, const std::string& pattern)
{
    size_t count = 0;
    for (size_t position = text.find(pattern); position != std::string::npos;
         position = text.find(pattern, position + pattern.size()))
    {
        ++count;
    }
    return count;
}

bool StartFileLog(const fs::path& logPath)
{
    DownTool::AppLogOptions options;
    options.SetFilePath(logPath);
    std::string error;
    return Require(DownTool::InitializeAppLog(options, error), "测试日志文件打开失败：" + error);
}

// 关闭日志文件，测试目录下次才能清理。
void CloseAppLog()
{
    std::string error;
    DownTool::InitializeAppLog({}, error);
}

void ConfigureTool(DownTool::DownToolBase& tool, const fs::path& root, uint32_t zoom,
                   const std::string& urlTemplate)
{
    tool.SetZoom(zoom);
    tool.SetTileSize(32);
    tool.SetCachePath(postprocess_test::PathToUtf8String(root / "cache"));
    tool.SetMaxDownQueue(2);
    tool.SetProxy("");
    tool.SetUrlTemplate(urlTemplate);
}

std::vector<unsigned char> EncodeTileImage()
{
    const cv::Mat image(32, 32, CV_8UC4, cv::Scalar(23, 47, 89, 255));
    std::vector<unsigned char> encoded;
    cv::imencode(".png", image, encoded);
    return encoded;
}

// 首次请求返回 503、重试成功：日志要有状态码和打码后的地址，结束时汇总失败次数。
bool TestRecoveredHttpFailureIsLogged(const fs::path& root)
{
    tile_queue_test::SlowTileHttpServer server(EncodeTileImage());
    const fs::path testRoot = root / "recovered";
    const fs::path logPath = testRoot / "app.log";
    if (!postprocess_test::ResetDirectory(testRoot) || !StartFileLog(logPath))
    {
        return false;
    }
    RangeDown tool(0, 0);
    ConfigureTool(tool, testRoot, 2,
                  server.GetUrl() + "/retry-http-error?z={z}&x={x}&y={y}&tk=abcdef");
    tool.StartDown();
    const std::string text = ReadText(logPath);
    CloseAppLog();

    const std::string maskedUrl = server.GetUrl() + "/retry-http-error?z=2&x=0&y=0&tk=***";
    const std::string failureLine = FindLogLine(
        text, "[Download] 下载瓦片：z2 (0, 0) 请求失败：HTTP 503，地址：" + maskedUrl);
    return Require(tool.GetDownloadError().empty(),
                   "HTTP 503 重试成功后仍报告失败：" + tool.GetDownloadError()) &&
           Require(failureLine.find("] [warning] [") != std::string::npos,
                   "日志缺少 warning 级别的失败瓦片、状态码或打码后的地址：" + text) &&
           Require(text.find("abcdef") == std::string::npos, "日志泄露了地址里的 tk：" + text) &&
           Require(text.find("瓦片下载完成，共 1 个；期间请求失败统计：HTTP 503 ×1\n") !=
                       std::string::npos,
                   "日志缺少下载结束时的失败统计：" + text);
}

// 30 个瓦片持续返回 503，首轮加 3 轮重试共 120 次失败：逐条日志只记前 100 条，
// 错误提示带上失败原因统计，任务页上能直接看到。
bool TestExhaustedFailuresAreCappedAndSummarized(const fs::path& root)
{
    tile_queue_test::SlowTileHttpServer server(EncodeTileImage());
    const fs::path testRoot = root / "exhausted";
    const fs::path logPath = testRoot / "app.log";
    if (!postprocess_test::ResetDirectory(testRoot) || !StartFileLog(logPath))
    {
        return false;
    }
    RangeDown tool(5, 4);
    ConfigureTool(tool, testRoot, 5, server.GetUrl() + "/always-http-error?z={z}&x={x}&y={y}");
    tool.StartDown();
    const std::string text = ReadText(logPath);
    CloseAppLog();

    const std::string& error = tool.GetDownloadError();
    return Require(error.find("仍有 30 个瓦片不可用") != std::string::npos &&
                       error.find("；请求失败统计：HTTP 503 ×120") != std::string::npos,
                   "错误提示缺少失败瓦片数或失败原因统计：" + error) &&
           Require(CountOccurrences(text, "请求失败：HTTP 503，地址：") == 100,
                   "逐条失败日志没有限制在 100 条：" + text) &&
           Require(text.find("本次下载另有 20 条瓦片问题未逐条记录") != std::string::npos,
                   "日志缺少超出上限的条数汇总：" + text) &&
           Require(FindLogLine(text, "[Download] " + error).find("] [error] [") !=
                       std::string::npos,
                   "最终失败没有按 error 级别写入日志：" + text);
}
#endif

bool RunTest()
{
    const fs::path root = postprocess_test::MakeTestRoot("DownloadFailureLogTest");
    if (!postprocess_test::ResetDirectory(root))
    {
        return false;
    }
#if defined(_WIN32)
    if (!TestRecoveredHttpFailureIsLogged(root) ||
        !TestExhaustedFailuresAreCappedAndSummarized(root))
    {
        return false;
    }
#endif
    std::cout << "DownloadFailureLogTest passed\n";
    return true;
}
} // namespace

int main()
{
    return postprocess_test::RunGuarded(RunTest);
}
