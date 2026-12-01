#pragma once

#include "AmapVectorPngDownloader.h"

namespace gis_style
{
bool ParseCategory(const std::string &text, DownTool::AmapVectorRenderCategory &category);
const std::string &CategoryName(DownTool::AmapVectorRenderCategory category);
bool ParseCategories(const std::string &text,
                     std::set<DownTool::AmapVectorRenderCategory> &categories);
bool ParseColorOverride(const std::string &text, DownTool::AmapVectorRenderCategory &category,
                        DownTool::AmapVectorColor &color);
}
