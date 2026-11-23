#include "AdministrativeLabel.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <string>

namespace
{
    using DownTool::AdministrativeLevel;
    using DownTool::AmapVectorFeature;

    struct LevelInfo
    {
        AdministrativeLevel level;
        std::string_view key;
        std::string_view name;
    };

    constexpr std::array<LevelInfo, 7> kLevels = {{
        {AdministrativeLevel::Province, "province", "省"},
        {AdministrativeLevel::City, "city", "市"},
        {AdministrativeLevel::County, "county", "区/县"},
        {AdministrativeLevel::Town, "town", "镇/街道"},
        {AdministrativeLevel::Township, "township", "乡"},
        {AdministrativeLevel::Village, "village", "村"},
        {AdministrativeLevel::Unknown, "unknown", "未识别"}}};

    // 乡镇级样式统一先标记为该值，再由名称后缀细分。
    enum class StyleLevel
    {
        Province,
        City,
        County,
        TownGroup,
        Village
    };

    struct StyleCode
    {
        uint32_t code;
        StyleLevel level;
    };

    // 以下样式码来自 2026-11 对北京、河北易县城乡、杭州余杭各层级真实瓦片的抽样，
    // 依据见 docs/knowledge/administrative-label-level.md。图商均未公开这些内部编码，
    // 样式表升级后需要重新抽样核对。

    // 高德 mainKey=10002 的 subKey。
    constexpr std::array<StyleCode, 11> kAmapDistrictStyles = {{
        {22, StyleLevel::Province}, // 省、自治区
        {30, StyleLevel::Province}, // 首都
        {32, StyleLevel::Province}, // 直辖市
        {34, StyleLevel::Province}, // 特别行政区
        {5, StyleLevel::City},      // 地级市
        {27, StyleLevel::City},     // 盟、自治州
        {31, StyleLevel::City},     // 省会
        {6, StyleLevel::County},    // 县级市
        {8, StyleLevel::County},    // 县
        {37, StyleLevel::County},   // 市辖区
        {9, StyleLevel::TownGroup}, // 镇、乡、街道
    }};
    constexpr uint32_t kAmapDistrictMainKey = 10002;
    // 村名位于详细 POI（解码时缺省 mainKey 归一为 12024）。
    constexpr uint32_t kAmapDetailedPoiMainKey = 12024;
    constexpr uint32_t kAmapVillageSubKey = 1241;

    // 腾讯 layerId（解码时保存在 mainKey），来自官方 SDK 样式表；67176 为省全称，
    // SDK 标签表未收录。同一 village 标签下还有山名、岛名，所以按 layerId 而不是标签判断。
    constexpr std::array<StyleCode, 17> kTencentStyles = {{
        {65555, StyleLevel::Province},  // b_adm_capital
        {65558, StyleLevel::Province},  // b_adm_zhixiashi
        {67176, StyleLevel::Province},  // province_fullname
        {262157, StyleLevel::Province}, // b_adm_capital_text
        {262159, StyleLevel::Province}, // b_adm_zhixiashi_text
        {65543, StyleLevel::City},      // admlm_provcity
        {65557, StyleLevel::City},      // b_adm_shenghui
        {65559, StyleLevel::City},      // b_adm_city
        {65693, StyleLevel::City},      // b_adm_city_noicon
        {262158, StyleLevel::City},     // b_adm_shenghui_text
        {262160, StyleLevel::City},     // b_adm_city_text
        {65542, StyleLevel::County},    // admlm_county
        {262155, StyleLevel::County},   // admlm_county_text
        {65544, StyleLevel::TownGroup}, // admlm_town
        {262156, StyleLevel::TownGroup},// admlm_town_text
        {65545, StyleLevel::Village},   // admlm_village
        {262152, StyleLevel::Village},  // villagepoi_text
    }};

    // 百度点要素 styleId（解码时保存在 mainKey，v088 样式表）。
    constexpr std::array<StyleCode, 12> kBaiduStyles = {{
        {501725, StyleLevel::Province}, // 省级简称
        {2400, StyleLevel::City},       // 首都（低层级），由直辖市名单提升为省级
        {30, StyleLevel::City},         // 首都和省会，样本含北京市、杭州市
        {2396, StyleLevel::City},       // 省会
        {71016, StyleLevel::City},      // 地级市（低层级）
        {71020, StyleLevel::City},      // 自治州、盟
        {31, StyleLevel::City},         // 地级市
        {71017, StyleLevel::County},    // 县、县级市（低层级）
        {71018, StyleLevel::County},    // 区县（低层级）
        {32, StyleLevel::County},       // 区县
        {34, StyleLevel::TownGroup},    // 镇、乡
        {35, StyleLevel::Village},      // 村
    }};

    template <std::size_t Count>
    std::optional<StyleLevel> FindStyle(const std::array<StyleCode, Count>& styles, uint32_t code)
    {
        const auto match = std::ranges::find(styles, code, &StyleCode::code);
        if (match == styles.end())
        {
            return std::nullopt;
        }
        return match->level;
    }

    std::optional<StyleLevel> ClassifyAmapStyle(const AmapVectorFeature& feature)
    {
        if (feature.mainKey == kAmapDistrictMainKey)
        {
            return FindStyle(kAmapDistrictStyles, feature.subKey);
        }
        if (feature.mainKey == kAmapDetailedPoiMainKey && feature.subKey == kAmapVillageSubKey)
        {
            return StyleLevel::Village;
        }
        return std::nullopt;
    }

    std::optional<StyleLevel> ClassifyStyle(const AmapVectorFeature& feature)
    {
        switch (feature.GetDataSource())
        {
        case DownTool::VectorDataSource::Amap:
            return ClassifyAmapStyle(feature);
        case DownTool::VectorDataSource::Tencent:
            return FindStyle(kTencentStyles, feature.mainKey);
        case DownTool::VectorDataSource::Baidu:
            return FindStyle(kBaiduStyles, feature.mainKey);
        default:
            return std::nullopt;
        }
    }

    // 百度名称用 "\\" 表示换行，判断后缀前去掉。
    std::string GetChineseName(const AmapVectorFeature& feature)
    {
        const auto chinese = std::ranges::find_if(feature.names, [](const auto& name)
        {
            return name.language.starts_with("zh");
        });
        std::string name = chinese != feature.names.end() ? chinese->text :
            feature.names.empty() ? std::string{} : feature.names.front().text;
        std::erase(name, '\\');
        return name;
    }

    bool EndsWithAny(std::string_view text, std::initializer_list<std::string_view> suffixes)
    {
        return std::ranges::any_of(suffixes, [text](std::string_view suffix)
        {
            return text.ends_with(suffix);
        });
    }

    AdministrativeLevel ResolveTownGroup(std::string_view name)
    {
        if (EndsWithAny(name, {"镇", "街道"}))
        {
            return AdministrativeLevel::Town;
        }
        // 民族乡以"乡"结尾；苏木是内蒙古的乡级单位。
        if (EndsWithAny(name, {"乡", "苏木"}))
        {
            return AdministrativeLevel::Township;
        }
        if (EndsWithAny(name, {"村", "嘎查"}))
        {
            return AdministrativeLevel::Village;
        }
        return AdministrativeLevel::Unknown;
    }

    // 各等级行政地名出现在哪些数据层级，来自 2026-11 四地多层级抽样（见知识文档）。
    // 乡、镇/街道和未识别同属乡镇级样式，层级相同。
    struct LevelZooms
    {
        StyleLevel level;
        std::initializer_list<uint32_t> zooms;
    };

    std::initializer_list<uint32_t> FindLevelZooms(
        std::initializer_list<LevelZooms> table, StyleLevel level)
    {
        for (const LevelZooms& entry : table)
        {
            if (entry.level == level)
            {
                return entry.zooms;
            }
        }
        return {};
    }

    std::initializer_list<uint32_t> AvailableDataZooms(
        DownTool::VectorDataSource source, StyleLevel level)
    {
        switch (source)
        {
        case DownTool::VectorDataSource::Amap:
            return FindLevelZooms({{StyleLevel::Province, {3}},
                                   {StyleLevel::City, {6, 8}},
                                   {StyleLevel::County, {8, 10}},
                                   {StyleLevel::TownGroup, {10, 12, 14}},
                                   {StyleLevel::Village, {10, 12, 14}}},
                                  level);
        case DownTool::VectorDataSource::Tencent:
            return FindLevelZooms({{StyleLevel::Province, {4}},
                                   {StyleLevel::City, {6, 8, 10}},
                                   {StyleLevel::County, {8, 10, 12}},
                                   {StyleLevel::TownGroup, {10, 12}},
                                   {StyleLevel::Village, {12, 14, 16}}},
                                  level);
        case DownTool::VectorDataSource::Baidu:
            return FindLevelZooms({{StyleLevel::Province, {5}},
                                   {StyleLevel::City, {7, 10}},
                                   {StyleLevel::County, {9, 10, 12, 15}},
                                   {StyleLevel::TownGroup, {12, 15}},
                                   {StyleLevel::Village, {12, 15, 17}}},
                                  level);
        default:
            return {};
        }
    }

    StyleLevel ToStyleLevel(AdministrativeLevel level)
    {
        switch (level)
        {
        case AdministrativeLevel::Province:
            return StyleLevel::Province;
        case AdministrativeLevel::City:
            return StyleLevel::City;
        case AdministrativeLevel::County:
            return StyleLevel::County;
        case AdministrativeLevel::Village:
            return StyleLevel::Village;
        default:
            return StyleLevel::TownGroup;
        }
    }

    // 直辖市和特别行政区在部分图源中使用省会或地级市样式，按省级处理。
    bool IsProvinceLevelCity(std::string_view name)
    {
        constexpr std::array<std::string_view, 12> kNames = {
            "北京", "北京市", "上海", "上海市", "天津", "天津市", "重庆", "重庆市",
            "香港", "香港特别行政区", "澳门", "澳门特别行政区"};
        return std::ranges::find(kNames, name) != kNames.end();
    }
} // namespace

const std::vector<DownTool::AdministrativeLevel>& DownTool::GetAllAdministrativeLevels()
{
    static const std::vector<AdministrativeLevel> levels = []
    {
        std::vector<AdministrativeLevel> result;
        for (const auto& info : kLevels)
        {
            result.push_back(info.level);
        }
        return result;
    }();
    return levels;
}

DownTool::AdministrativeLevels DownTool::MakeAllAdministrativeLevels()
{
    const auto& levels = GetAllAdministrativeLevels();
    return {levels.begin(), levels.end()};
}

std::string_view DownTool::GetAdministrativeLevelKey(AdministrativeLevel level)
{
    return std::ranges::find(kLevels, level, &LevelInfo::level)->key;
}

std::string_view DownTool::GetAdministrativeLevelName(AdministrativeLevel level)
{
    return std::ranges::find(kLevels, level, &LevelInfo::level)->name;
}

std::optional<DownTool::AdministrativeLevel> DownTool::ParseAdministrativeLevelKey(
    std::string_view key)
{
    const auto match = std::ranges::find(kLevels, key, &LevelInfo::key);
    if (match == kLevels.end())
    {
        return std::nullopt;
    }
    return match->level;
}

std::optional<DownTool::AdministrativeLevel> DownTool::ClassifyAdministrativeLabel(
    const AmapVectorFeature& feature)
{
    if (feature.geometryType != AmapVectorGeometryType::Point)
    {
        return std::nullopt;
    }
    const std::optional<StyleLevel> style = ClassifyStyle(feature);
    if (!style)
    {
        return std::nullopt;
    }
    // 样式码已经确定的等级不被名称改写：村名里常见"西古县""西山林区"这类自然地名。
    switch (*style)
    {
    case StyleLevel::Province:
        return AdministrativeLevel::Province;
    case StyleLevel::City:
        return IsProvinceLevelCity(GetChineseName(feature)) ?
            AdministrativeLevel::Province : AdministrativeLevel::City;
    case StyleLevel::County:
        return AdministrativeLevel::County;
    case StyleLevel::TownGroup:
        return ResolveTownGroup(GetChineseName(feature));
    case StyleLevel::Village:
        return AdministrativeLevel::Village;
    }
    return std::nullopt;
}

bool DownTool::IsAdministrativeLabelSelected(
    const AmapVectorFeature& feature,
    const AdministrativeLevels& levels)
{
    const std::optional<AdministrativeLevel> level = ClassifyAdministrativeLabel(feature);
    return !level || levels.contains(*level);
}

DownTool::AdministrativeLevels DownTool::DefaultAdministrativeLevelsForZoom(uint32_t zoom)
{
    if (zoom <= 15)
    {
        return {AdministrativeLevel::Province, AdministrativeLevel::City,
                AdministrativeLevel::County};
    }
    return {AdministrativeLevel::Town, AdministrativeLevel::Township, AdministrativeLevel::Village,
            AdministrativeLevel::Unknown};
}

uint32_t DownTool::ResolveAdministrativeLabelDataZoom(
    VectorDataSource source,
    AdministrativeLevel level,
    uint32_t mainDataZoom)
{
    const auto zooms = AvailableDataZooms(source, ToStyleLevel(level));
    uint32_t best = mainDataZoom;
    uint32_t bestDistance = UINT32_MAX;
    for (const uint32_t zoom : zooms)
    {
        const uint32_t distance = zoom > mainDataZoom ? zoom - mainDataZoom : mainDataZoom - zoom;
        // 距离相同时取更低层级：瓦片更大、数量更少。
        if (distance < bestDistance)
        {
            best = zoom;
            bestDistance = distance;
        }
    }
    return best;
}

std::vector<DownTool::AdministrativeLabelSupplement> DownTool::PlanAdministrativeLabelSupplements(
    VectorDataSource source,
    const AdministrativeLevels& levels,
    uint32_t mainDataZoom)
{
    std::map<uint32_t, AdministrativeLevels> grouped;
    for (const AdministrativeLevel level : levels)
    {
        const uint32_t zoom = ResolveAdministrativeLabelDataZoom(source, level, mainDataZoom);
        if (zoom != mainDataZoom)
        {
            grouped[zoom].insert(level);
        }
    }
    std::vector<AdministrativeLabelSupplement> result;
    for (auto& [zoom, zoomLevels] : grouped)
    {
        result.push_back({zoom, std::move(zoomLevels)});
    }
    return result;
}
