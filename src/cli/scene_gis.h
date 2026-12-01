#pragma once
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <nlohmann/json.hpp>
#include <opencv2/core.hpp>
#include "AmapVectorDownloader.h"

namespace scene_gis
{
struct Overlay
{
    cv::Mat image;
    nlohmann::json features = nlohmann::json::array();
};

Overlay Draw(const cv::Mat &original, const std::map<std::string, std::filesystem::path> &sources,
             const std::function<cv::Point2d(const DownTool::LonLat &)> &toPixel);
DownTool::AmapVectorDownloadOptions DownloadOptions(const std::string &provider,
                                                    const DownTool::LonLat &center, double radius,
                                                    const std::filesystem::path &cache);
void Download(const std::string &provider, const DownTool::LonLat &center, double radius,
              const std::filesystem::path &cache, const std::filesystem::path &geojson);
} // namespace scene_gis
