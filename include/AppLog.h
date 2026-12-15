#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include <spdlog/logger.h>

namespace DownTool
{
// 日志写到哪里。默认什么都不写，未初始化的库调用和测试不会产生输出。
class AppLogOptions
{
  public:
    const std::filesystem::path& GetFilePath() const { return filePath_; }
    void SetFilePath(const std::filesystem::path& value) { filePath_ = value; }

    size_t GetMaxFileBytes() const { return maxFileBytes_; }
    void SetMaxFileBytes(size_t value) { maxFileBytes_ = value; }

    size_t GetMaxHistoryFiles() const { return maxHistoryFiles_; }
    void SetMaxHistoryFiles(size_t value) { maxHistoryFiles_ = value; }

    bool GetConsoleWarnings() const { return consoleWarnings_; }
    void SetConsoleWarnings(bool value) { consoleWarnings_ = value; }

  protected:
    // 按大小滚动的日志文件；为空时不写文件。
    std::filesystem::path filePath_;
    size_t maxFileBytes_ = 10 * 1024 * 1024;
    // 不含当前文件；超过后删除最旧的一份。
    size_t maxHistoryFiles_ = 4;
    // 命令行工具把警告和错误打印到标准输出，和改用日志前一致。
    bool consoleWarnings_ = false;
};

// 替换全部日志器的输出目标，可以重复调用；文件追加写入，不清空旧内容。
// 文件打不开时返回 false 并写入 error，其余输出照常生效，之后的日志调用也不会抛异常。
// 级别默认 info，可用环境变量 SPDLOG_LEVEL 调整，例如 debug 或 info,Download=debug。
bool InitializeAppLog(const AppLogOptions& options, std::string& error);

// 按模块取日志器，模块名写在每行日志里，例如 "Download"、"Export"。
[[nodiscard]] std::shared_ptr<spdlog::logger> GetLogger(std::string_view component);

// 把 URL 查询参数里的密钥（tk、key、ak、token 等）换成 ***，用于写日志。
// text 可以是单个 URL，也可以是夹带 URL 的一段说明；值到 &、#、空白或引号为止。
[[nodiscard]] std::string MaskUrlSecrets(std::string_view text);
} // namespace DownTool
