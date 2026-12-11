#include "scene_raster.h"

#include <cmath>
#include <stdexcept>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "BaiduDown.h"
#include "TianDiTuMultidateDown.h"
#include "TileCacheReader.h"

namespace scene_raster
{
using namespace DownTool;
namespace fs = std::filesystem;
namespace
{
cv::Mat ReadTile(const fs::path &p, const TileCacheReader& reader)
{
    cv::Mat tile = reader.Read(p, cv::IMREAD_UNCHANGED);
    if (tile.size() != cv::Size(256, 256) || tile.depth() != CV_8U)
    {
        return {};
    }
    if (tile.channels() == 3 || tile.channels() == 1)
    {
        cv::cvtColor(tile, tile, tile.channels() == 3 ? cv::COLOR_BGR2BGRA : cv::COLOR_GRAY2BGRA);
    }
    return tile.channels() == 4 ? tile : cv::Mat{};
}

}
bool IsNorthing(const DownToolBase &source)
{
    return dynamic_cast<const BaiduDown *>(&source) != nullptr;
}

int TileIndex(int pixel)
{
    return static_cast<int>(std::floor(pixel / 256.));
}

cv::Mat Load(DownToolBase &source, const cv::Rect &crop, const fs::path &cache, bool offline)
{
    auto utf8 = cache.u8string();
    source.SetCachePath(std::string(utf8.begin(), utf8.end()));
    const auto zoom = source.GetZoom();
    auto *multidate = dynamic_cast<TianDiTuMultidateDown *>(&source);
    const bool historical = multidate && !multidate->GetYear().empty();
    fs::path tileCache = cache;
    if (multidate && !historical)
    {
        tileCache /= "latest";
    }
    const int firstX = TileIndex(crop.x), firstY = TileIndex(crop.y);
    const int lastX = TileIndex(crop.br().x - 1), lastY = TileIndex(crop.br().y - 1);
    const bool northing = IsNorthing(source);
    auto nativeY = [&](int row) { return northing ? -row - 1 : row; };
    auto tilePath = [&](int tx, int ty) {
        return tileCache / std::to_string(zoom) / std::to_string(tx) /
               (std::to_string(nativeY(ty)) + ".png");
    };
    cv::Mat image(crop.size(), CV_8UC4);
    std::vector<cv::Point> missing;
    TileCacheReader reader;
    auto reportDamage = [&reader, offline]() {
        const auto error = reader.RemoveCorruptFiles();
        if (!error.empty())
        {
            throw std::runtime_error(offline ? error + "离线运行时，请先补回瓦片或移除 --offline 再试。"
                                             : error);
        }
    };
    auto copy = [&](int tx, int ty) {
        const auto path = tilePath(tx, ty);
        if (!fs::exists(path) ||
            source.IsTileDownloadUnavailable(path, {}, Tile(tx, nativeY(ty), zoom)))
        {
            return false;
        }
        const auto tile = ReadTile(path, reader);
        if (tile.empty())
        {
            return false;
        }
        const cv::Rect bounds(tx * 256, ty * 256, 256, 256), part = crop & bounds;
        tile(part - bounds.tl()).copyTo(image(part - crop.tl()));
        return true;
    };
    for (int ty = firstY; ty <= lastY; ++ty)
    {
        for (int tx = firstX; tx <= lastX; ++tx)
        {
            if ((historical && !offline) || !copy(tx, ty))
            {
                missing.emplace_back(tx, ty);
            }
        }
    }
    reportDamage();
    if (!missing.empty() && !offline)
    {
        source.SetMaxDownQueue(12);
        source.StartDown();
        if (historical)
        {
            if (multidate->GetResolvedYear() != multidate->GetYear())
            {
                throw std::runtime_error("Requested multidate year is unavailable");
            }
            tileCache = cache / fs::u8path(multidate->GetLayerCacheName());
        }
        if (!source.GetDownloadError().empty())
        {
            throw std::runtime_error(source.GetDownloadError());
        }
    }
    for (auto p : missing)
    {
        if (!copy(p.x, p.y))
        {
            reportDamage();
            throw std::runtime_error("Missing native tile: " + std::to_string(zoom) + "/" +
                                     std::to_string(p.x) + "/" + std::to_string(nativeY(p.y)));
        }
    }

    return image;
}
}
