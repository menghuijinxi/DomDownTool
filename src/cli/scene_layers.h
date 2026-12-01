#pragma once

#include <functional>
#include <map>
#include <string>

#include <opencv2/core.hpp>

#include "AmapVectorPngDownloader.h"
#include "scene_gis.h"

namespace scene_gis
{
using Options = std::map<std::string, std::string>;
using PixelProjection = std::function<cv::Point2d(const DownTool::LonLat &)>;

class Layers
{
  public:
    explicit Layers(const Options &options);
    bool Empty() const
    {
        return sources_.empty();
    }
    DownTool::AmapVectorDecodedData Load(const DownTool::AmapVectorDownloadOptions &region,
                                         const std::filesystem::path &cache) const;
    Overlay BuildingOverlay(const cv::Mat &image, const DownTool::LonLat &center, double radius,
                            const std::filesystem::path &cache, const std::filesystem::path &stage,
                            const PixelProjection &project) const;
    void Paint(cv::Mat &canvas, const DownTool::AmapVectorDecodedData &features,
               const PixelProjection &project) const;

  private:
    using Category = DownTool::AmapVectorRenderCategory;
    using Color = DownTool::AmapVectorColor;
    bool Includes(const std::string &provider, Category category) const;
    std::map<std::string, std::filesystem::path> sources_;
    std::map<std::string, std::set<Category>> categories_;
    std::map<std::pair<std::string, Category>, Color> colors_;
};
}
