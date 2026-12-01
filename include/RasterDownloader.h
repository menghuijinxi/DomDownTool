#pragma once

#include <memory>
#include <string_view>

#include "DownToolBase.h"

namespace DownTool
{
std::unique_ptr<DownToolBase> CreateRasterDownloader(std::string_view sourceId);
}
