#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

#include "AmapVectorDecoder.h"

namespace DownTool
{
    // 中国行政地名标注的等级。街道与镇同属乡级且在地图上同样显示，归入 Town。
    // Unknown 表示样式能确认是乡镇级行政地名，但名称后缀无法判断具体等级。
    enum class AdministrativeLevel
    {
        Province,
        City,
        County,
        Town,
        Township,
        Village,
        Unknown
    };

    using AdministrativeLevels = std::set<AdministrativeLevel>;

    [[nodiscard]] const std::vector<AdministrativeLevel>& GetAllAdministrativeLevels();

    [[nodiscard]] AdministrativeLevels MakeAllAdministrativeLevels();

    // 用于任务记录和界面控件 ID 的稳定英文键，例如 "province"。
    [[nodiscard]] std::string_view GetAdministrativeLevelKey(AdministrativeLevel level);

    // 界面显示名称，例如 "省"、"镇/街道"。
    [[nodiscard]] std::string_view GetAdministrativeLevelName(AdministrativeLevel level);

    [[nodiscard]] std::optional<AdministrativeLevel> ParseAdministrativeLevelKey(
        std::string_view key);

    // 按图源样式码判断等级，只在乡镇级样式内用名称后缀细分镇、乡、村。
    // 返回空表示不是中国行政地名标注（普通 POI、山名、国家和海洋名称等）。
    [[nodiscard]] std::optional<AdministrativeLevel> ClassifyAdministrativeLabel(
        const AmapVectorFeature& feature);

    // 非行政地名始终保留；行政地名只在其等级被选中时保留。
    [[nodiscard]] bool IsAdministrativeLabelSelected(
        const AmapVectorFeature& feature,
        const AdministrativeLevels& levels);

    // 按导出显示层级给出默认等级：15 级及以下只画区/县及以上，16 级起只画乡镇级和村。
    [[nodiscard]] AdministrativeLevels DefaultAdministrativeLevelsForZoom(uint32_t zoom);

    // 某一等级的行政地名应从哪个数据层级读取。mainDataZoom 本身包含该等级时直接使用它，
    // 否则选包含该等级、且最接近 mainDataZoom 的层级。层级含义与各图源下载器一致：
    // 高德为 PBF 数据层级（3/6/8/10/12/14），腾讯为 XYZ 层级，百度为原生格网层级。
    [[nodiscard]] uint32_t ResolveAdministrativeLabelDataZoom(
        VectorDataSource source,
        AdministrativeLevel level,
        uint32_t mainDataZoom);

    struct AdministrativeLabelSupplement
    {
        uint32_t dataZoom = 0;
        AdministrativeLevels levels;
    };

    // 返回 mainDataZoom 无法提供、需要另行下载的等级，按数据层级从低到高分组。
    [[nodiscard]] std::vector<AdministrativeLabelSupplement> PlanAdministrativeLabelSupplements(
        VectorDataSource source,
        const AdministrativeLevels& levels,
        uint32_t mainDataZoom);
} // namespace DownTool
