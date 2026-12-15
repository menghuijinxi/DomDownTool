#include "AppLog.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <exception>
#include <mutex>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <spdlog/cfg/env.h>
#include <spdlog/pattern_formatter.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/dist_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/spdlog.h>

namespace
{
// 文件中每行依次是时间、级别、线程、模块和内容。
constexpr std::string_view kFilePattern = "[%Y-%m-%d %H:%M:%S.%e] [%l] [%t] [%n] %v";
// 命令行沿用改用日志前的样子：只输出内容，并先换行，避免接在“\r下载进度”后面。
constexpr std::string_view kConsolePattern = "\n%v";

// spdlog 注册日志器时会把全局格式写进它的全部输出目标。包一层忽略这类修改，
// 让文件和控制台各自保持自己的格式。
class FixedPatternSink final : public spdlog::sinks::sink
{
  public:
    FixedPatternSink(std::shared_ptr<spdlog::sinks::sink> target, std::string_view pattern)
        : target_(std::move(target))
    {
        // 统一用 \n 换行：文件按二进制写入，控制台经 C 运行库文本模式输出时会自动转换。
        target_->set_formatter(std::make_unique<spdlog::pattern_formatter>(
            std::string(pattern), spdlog::pattern_time_type::local, std::string("\n")));
    }

    void log(const spdlog::details::log_msg& message) override
    {
        target_->log(message);
    }

    void flush() override
    {
        target_->flush();
    }

    void set_pattern(const std::string&) override {}

    void set_formatter(std::unique_ptr<spdlog::formatter>) override {}

  private:
    std::shared_ptr<spdlog::sinks::sink> target_;
};

// 经 fmt::print 写到 stdout：Windows 控制台下它按 UTF-16 输出中文，
// 并且和程序其余的 fmt::print 共用 stdout 缓冲，先后顺序不会乱。
class FmtStdoutSink final : public spdlog::sinks::base_sink<std::mutex>
{
  protected:
    void sink_it_(const spdlog::details::log_msg& message) override
    {
        spdlog::memory_buf_t formatted;
        formatter_->format(message, formatted);
        fmt::print(stdout, "{}", std::string_view(formatted.data(), formatted.size()));
    }

    void flush_() override
    {
        std::fflush(stdout);
    }
};

std::mutex& LoggerCreationMutex()
{
    static std::mutex mutex;
    return mutex;
}

// 全部模块的日志器共用这一个分发目标；重新初始化时只替换它下面的输出目标，
// 已经创建的日志器不用重建。
const std::shared_ptr<spdlog::sinks::dist_sink_mt>& SharedSink()
{
    static const auto sink = std::make_shared<spdlog::sinks::dist_sink_mt>();
    return sink;
}

spdlog::filename_t ToSpdlogFileName(const std::filesystem::path& path)
{
#ifdef SPDLOG_WCHAR_FILENAMES
    return path.wstring();
#else
    return path.string();
#endif
}

bool EqualsIgnoreCase(std::string_view left, std::string_view right)
{
    return std::equal(left.begin(), left.end(), right.begin(), right.end(),
                      [](char leftCharacter, char rightCharacter)
                      {
                          return std::tolower(static_cast<unsigned char>(leftCharacter)) ==
                                 std::tolower(static_cast<unsigned char>(rightCharacter));
                      });
}

bool IsSecretParameter(std::string_view name)
{
    constexpr std::array<std::string_view, 6> kSecretNames = {
        "tk", "key", "ak", "token", "access_token", "apikey"};
    return std::any_of(kSecretNames.begin(), kSecretNames.end(),
                       [name](std::string_view secret) { return EqualsIgnoreCase(name, secret); });
}
} // namespace

bool DownTool::InitializeAppLog(const AppLogOptions& options, std::string& error)
{
    std::vector<spdlog::sink_ptr> targets;
    if (options.GetConsoleWarnings())
    {
        auto console =
            std::make_shared<FixedPatternSink>(std::make_shared<FmtStdoutSink>(), kConsolePattern);
        console->set_level(spdlog::level::warn);
        targets.push_back(std::move(console));
    }

    bool fileOpened = true;
    if (!options.GetFilePath().empty())
    {
        try
        {
            auto file = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
                ToSpdlogFileName(options.GetFilePath()), options.GetMaxFileBytes(),
                options.GetMaxHistoryFiles());
            targets.push_back(std::make_shared<FixedPatternSink>(std::move(file), kFilePattern));
        }
        catch (const std::exception& exception)
        {
            error = exception.what();
            fileOpened = false;
        }
    }

    SharedSink()->set_sinks(std::move(targets));
    // 日志量不大，info 及以上逐条写盘，程序崩溃前的记录也能留在文件里。
    spdlog::flush_on(spdlog::level::info);
    spdlog::cfg::load_env_levels();
    return fileOpened;
}

std::shared_ptr<spdlog::logger> DownTool::GetLogger(std::string_view component)
{
    const std::string name(component);
    // 两个线程同时首次取同一模块时，spdlog 注册第二个同名日志器会抛异常。
    const std::lock_guard lock(LoggerCreationMutex());
    if (auto logger = spdlog::get(name))
    {
        return logger;
    }
    auto logger = std::make_shared<spdlog::logger>(name, SharedSink());
    // 由 spdlog 套用 SPDLOG_LEVEL 中的级别和逐条写盘设置，并注册到全局表。
    spdlog::initialize_logger(logger);
    return logger;
}

std::string DownTool::MaskUrlSecrets(std::string_view text)
{
    // 参数值的结束位置：URL 内的分隔符，或 URL 在一段说明中结束的位置。
    constexpr std::string_view kValueEnd = "&# \t\r\n\"'<>";
    // 参数名在 = 处结束；先遇到其他分隔符说明这里不是 name=value。
    constexpr std::string_view kNameEnd = "=?&# \t\r\n\"'<>";
    std::string masked;
    masked.reserve(text.size());
    size_t position = 0;
    while (position < text.size())
    {
        const char character = text[position++];
        masked.push_back(character);
        // 只认 ? 或 & 后面的 name=value，避免误伤 monkey=1 这类普通文字。
        if (character != '?' && character != '&')
        {
            continue;
        }
        const size_t equals = text.find_first_of(kNameEnd, position);
        if (equals == std::string_view::npos || text[equals] != '=' ||
            !IsSecretParameter(text.substr(position, equals - position)))
        {
            continue;
        }
        const size_t valueEnd = std::min(text.find_first_of(kValueEnd, equals + 1), text.size());
        masked.append(text.substr(position, equals + 1 - position)).append("***");
        position = valueEnd;
    }
    return masked;
}
