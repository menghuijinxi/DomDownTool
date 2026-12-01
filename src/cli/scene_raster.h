#pragma once

#include <filesystem>

#include <opencv2/core.hpp>

#include "DownToolBase.h"

namespace scene_raster
{
bool IsNorthing(const DownTool::DownToolBase &source);
int TileIndex(int pixel);
cv::Mat Load(DownTool::DownToolBase &source, const cv::Rect &crop,
             const std::filesystem::path &cache, bool offline);
}
