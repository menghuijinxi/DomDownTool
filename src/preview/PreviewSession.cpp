#include "preview/PreviewSession.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>

#include "nlohmann/json.hpp"

namespace DomDownToolPreview
{
namespace
{
using Json = nlohmann::json;

constexpr int kSessionVersion = 1;

std::string RangeModeValue(ExportRangeMode mode)
{
    return mode == ExportRangeMode::CustomPolygon ? "polygon" : "radius";
}

bool IsKnownGisCategory(int value)
{
    return value >= static_cast<int>(GisOverlayCategory::None) &&
        value <= static_cast<int>(GisOverlayCategory::Other);
}

std::optional<DownTool::VectorDataSource> ParseVectorSource(const std::string& value)
{
    if (value == "amap")
    {
        return DownTool::VectorDataSource::Amap;
    }
    if (value == "tencent")
    {
        return DownTool::VectorDataSource::Tencent;
    }
    if (value == "baidu")
    {
        return DownTool::VectorDataSource::Baidu;
    }
    return std::nullopt;
}

std::string VectorSourceValue(DownTool::VectorDataSource source)
{
    switch (source)
    {
    case DownTool::VectorDataSource::Tencent:
        return "tencent";
    case DownTool::VectorDataSource::Baidu:
        return "baidu";
    default:
        return "amap";
    }
}

uint8_t ColorChannel(const Json& color, const char* name)
{
    const int value = color.value(name, 255);
    return static_cast<uint8_t>(std::clamp(value, 0, 255));
}
} // namespace

std::filesystem::path DefaultPreviewSessionPath()
{
    return std::filesystem::u8path("cache/preview-session.json");
}

std::string PreviewSessionToJson(const PreviewSessionState& state)
{
    Json categories = Json::array();
    for (const GisOverlayCategory category : state.gisCategories)
    {
        categories.push_back(static_cast<int>(category));
    }
    Json colors = Json::object();
    for (const auto& [category, color] : state.gisColors)
    {
        colors[std::to_string(static_cast<int>(category))] = {
            {"red", color.red}, {"green", color.green}, {"blue", color.blue}, {"alpha", color.alpha}};
    }
    const Json root = {
        {"version", kSessionVersion},
        {"center", {{"lon", state.center.lon}, {"lat", state.center.lat}}},
        {"zoom", state.zoom},
        {"mapSource", state.mapSourceId},
        {"gisSource", VectorSourceValue(state.gisSource)},
        {"gisCategories", std::move(categories)},
        {"gisColors", std::move(colors)},
        {"rangeMode", RangeModeValue(state.rangeMode)},
        {"radius", state.radiusValue},
        {"kmlFileName", state.kmlFileName},
        {"downloadRegions", DownTool::DownloadRegionsToJson(state.regions)}};
    return root.dump(2);
}

std::optional<PreviewSessionState> LoadPreviewSession(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open())
    {
        return std::nullopt;
    }
    const Json root = Json::parse(input, nullptr, false);
    if (!root.is_object() || !root.contains("center") || !root["center"].is_object())
    {
        return std::nullopt;
    }
    PreviewSessionState state;
    const Json& center = root["center"];
    state.center = {center.value("lon", 0.), center.value("lat", 0.)};
    state.zoom = root.value("zoom", state.zoom);
    if (!std::isfinite(state.center.lon) || !std::isfinite(state.center.lat) ||
        std::abs(state.center.lon) > 180. || std::abs(state.center.lat) > 85.06 ||
        !std::isfinite(state.zoom))
    {
        return std::nullopt;
    }
    state.mapSourceId = root.value("mapSource", std::string{});
    state.gisSource = ParseVectorSource(root.value("gisSource", std::string{}))
                          .value_or(DownTool::VectorDataSource::Amap);
    if (const auto categories = root.find("gisCategories");
        categories != root.end() && categories->is_array())
    {
        for (const Json& value : *categories)
        {
            if (value.is_number_integer() && IsKnownGisCategory(value.get<int>()))
            {
                state.gisCategories.insert(static_cast<GisOverlayCategory>(value.get<int>()));
            }
        }
    }
    if (const auto colors = root.find("gisColors"); colors != root.end() && colors->is_object())
    {
        for (const auto& [key, color] : colors->items())
        {
            const int category = std::atoi(key.c_str());
            if (!color.is_object() || !IsKnownGisCategory(category))
            {
                continue;
            }
            state.gisColors[static_cast<GisOverlayCategory>(category)] = {
                ColorChannel(color, "red"), ColorChannel(color, "green"),
                ColorChannel(color, "blue"), ColorChannel(color, "alpha")};
        }
    }
    state.rangeMode = root.value("rangeMode", std::string{}) == "polygon" ?
        ExportRangeMode::CustomPolygon : ExportRangeMode::CenterRadius;
    state.radiusValue = root.value("radius", state.radiusValue);
    state.kmlFileName = root.value("kmlFileName", std::string{});
    if (const auto regions = root.find("downloadRegions"); regions != root.end())
    {
        std::string error;
        if (!DownTool::ReadDownloadRegions(*regions, state.regions, error))
        {
            state.regions.clear();
        }
    }
    if (state.rangeMode == ExportRangeMode::CustomPolygon &&
        DownTool::GetRegionPolygons(state.regions, DownTool::DownloadRegionRole::Include).empty())
    {
        state.rangeMode = ExportRangeMode::CenterRadius;
    }
    return state;
}

bool SavePreviewSession(const std::filesystem::path& path, const std::string& json)
{
    std::error_code error;
    if (!path.parent_path().empty())
    {
        std::filesystem::create_directories(path.parent_path(), error);
        if (error)
        {
            return false;
        }
    }
    std::filesystem::path temporaryPath = path;
    temporaryPath += ".tmp";
    {
        std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
        if (!output.is_open())
        {
            return false;
        }
        output << json;
        if (!output.good())
        {
            return false;
        }
    }
    std::filesystem::rename(temporaryPath, path, error);
    if (error)
    {
        std::filesystem::remove(temporaryPath, error);
        return false;
    }
    return true;
}
} // namespace DomDownToolPreview
