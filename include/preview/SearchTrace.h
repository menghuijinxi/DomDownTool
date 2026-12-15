#pragma once

#include <string_view>

namespace DomDownToolPreview
{
// 按 info 级别写入程序日志，component 作为模块名；detail 中 URL 的密钥参数会被打码。
void writeSearchTrace(std::string_view component, std::string_view event,
                      std::string_view detail = {});

// 按 debug 级别写入，用于逐个瓦片发生的高频记录；默认不写盘，避免挤掉失败记录。
void writeSearchDebugTrace(std::string_view component, std::string_view event,
                           std::string_view detail = {});
} // namespace DomDownToolPreview
