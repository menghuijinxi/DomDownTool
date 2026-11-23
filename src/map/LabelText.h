#pragma once

#include <string>

#include "include/core/SkFont.h"

#include "AmapVectorDecoder.h"

namespace DownTool
{
// 地名、POI 和道路名称共用的字体：微软雅黑，亚像素定位，灰度抗锯齿。
SkFont MakeLabelFont(float size);

// 要素的显示名称：优先中文名，换行和制表符替换为空格，排成单行。
std::string GetFeatureDisplayName(const AmapVectorFeature& feature);
} // namespace DownTool
