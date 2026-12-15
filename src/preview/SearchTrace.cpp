#include "preview/SearchTrace.h"

#include <memory>

#include <spdlog/logger.h>

#include "AppLog.h"

namespace
{
void writeTrace(spdlog::level::level_enum level, std::string_view component,
                std::string_view event, std::string_view detail)
{
    const std::shared_ptr<spdlog::logger> logger = DownTool::GetLogger(component);
    if (!logger->should_log(level))
    {
        return;
    }
    if (detail.empty())
    {
        logger->log(level, "{}", event);
        return;
    }
    // 记录里常带完整请求地址，高德 key、天地图 tk 不能原样写进日志。
    logger->log(level, "{} {}", event, DownTool::MaskUrlSecrets(detail));
}
} // namespace

void DomDownToolPreview::writeSearchTrace(std::string_view component, std::string_view event,
                                          std::string_view detail)
{
    writeTrace(spdlog::level::info, component, event, detail);
}

void DomDownToolPreview::writeSearchDebugTrace(std::string_view component,
                                               std::string_view event, std::string_view detail)
{
    writeTrace(spdlog::level::debug, component, event, detail);
}
