#include "PostProcessTestSupport.h"

#include <iostream>
#include <optional>
#include <string>

#include "AdministrativeLabel.h"

namespace
{
using namespace DownTool;
using postprocess_test::Require;

AmapVectorFeature Label(VectorDataSource source, uint32_t mainKey, uint32_t subKey,
                        const std::string& name)
{
    AmapVectorFeature feature;
    feature.SetDataSource(source);
    feature.geometryType = AmapVectorGeometryType::Point;
    feature.layerName = "poi";
    feature.mainKey = mainKey;
    feature.subKey = subKey;
    feature.names = {{name, source == VectorDataSource::Amap ? "zh-Hans" : "zh"}};
    feature.geometryParts = {{{116.4, 39.9}}};
    return feature;
}

std::string Describe(const std::optional<AdministrativeLevel>& level)
{
    return level ? std::string(GetAdministrativeLevelKey(*level)) : "(非行政地名)";
}

bool Expect(const AmapVectorFeature& feature, std::optional<AdministrativeLevel> expected)
{
    const auto actual = ClassifyAdministrativeLabel(feature);
    const std::string name = feature.names.empty() ? "" : feature.names.front().text;
    return Require(actual == expected, name + " 应为 " + Describe(expected) + "，实际为 " +
                                           Describe(actual));
}

bool TestAmapLevels()
{
    using enum AdministrativeLevel;
    constexpr auto amap = VectorDataSource::Amap;
    return Expect(Label(amap, 10002, 22, "河北省"), Province) &&
        Expect(Label(amap, 10002, 30, "北京"), Province) &&
        Expect(Label(amap, 10002, 32, "天津市"), Province) &&
        Expect(Label(amap, 10002, 34, "香港"), Province) &&
        Expect(Label(amap, 10002, 31, "石家庄"), City) &&
        Expect(Label(amap, 10002, 5, "廊坊"), City) &&
        Expect(Label(amap, 10002, 27, "锡林郭勒盟"), City) &&
        Expect(Label(amap, 10002, 37, "朝阳区"), County) &&
        Expect(Label(amap, 10002, 8, "易县"), County) &&
        Expect(Label(amap, 10002, 6, "涿州市"), County) &&
        Expect(Label(amap, 10002, 9, "南口镇"), Town) &&
        Expect(Label(amap, 10002, 9, "新街口街道"), Town) &&
        Expect(Label(amap, 10002, 9, "渔山乡"), Township) &&
        Expect(Label(amap, 10002, 9, "东乌珠穆沁苏木"), Township) &&
        Expect(Label(amap, 10002, 9, "北山"), Unknown) &&
        Expect(Label(amap, 12024, 1241, "南口村"), Village) &&
        // 样式码已确定为村时，名称后缀不能把它改成区县。
        Expect(Label(amap, 12024, 1241, "西古县"), Village);
}

bool TestAmapNonAdministrativeLabels()
{
    constexpr auto amap = VectorDataSource::Amap;
    auto line = Label(amap, 10002, 22, "河北省");
    line.geometryType = AmapVectorGeometryType::LineString;
    // 公交站、片区名和水系名即使以"村"等结尾也不是行政地名。
    return Expect(Label(amap, 10001, 24, "西庄道村"), std::nullopt) &&
        Expect(Label(amap, 10005, 0, "西黄村"), std::nullopt) &&
        Expect(Label(amap, 10002, 13, "黄河"), std::nullopt) &&
        Expect(Label(amap, 10002, 19, "哈萨克斯坦"), std::nullopt) &&
        Expect(Label(amap, 12024, 554, "便民超市"), std::nullopt) &&
        Expect(line, std::nullopt);
}

bool TestTencentLevels()
{
    using enum AdministrativeLevel;
    constexpr auto tencent = VectorDataSource::Tencent;
    return Expect(Label(tencent, 67176, 0, "河北省"), Province) &&
        Expect(Label(tencent, 65555, 0, "北京市"), Province) &&
        Expect(Label(tencent, 65543, 0, "天津市"), Province) &&
        Expect(Label(tencent, 65543, 0, "杭州市"), City) &&
        Expect(Label(tencent, 65559, 0, "保定市"), City) &&
        Expect(Label(tencent, 262160, 0, "保定市"), City) &&
        Expect(Label(tencent, 65542, 0, "涞水县"), County) &&
        Expect(Label(tencent, 65544, 0, "王安镇"), Town) &&
        Expect(Label(tencent, 65544, 0, "坡仓乡"), Township) &&
        Expect(Label(tencent, 65544, 0, "白石山村"), Village) &&
        Expect(Label(tencent, 65545, 0, "秦峪"), Village) &&
        Expect(Label(tencent, 262152, 0, "下庄村"), Village) &&
        // 腾讯 village 标签下的山名、岛名不是行政村。
        Expect(Label(tencent, 65580, 0, "华盖山"), std::nullopt) &&
        Expect(Label(tencent, 66578, 0, "某岛"), std::nullopt) &&
        Expect(Label(tencent, 65601, 0, "某某饭店"), std::nullopt);
}

bool TestBaiduLevels()
{
    using enum AdministrativeLevel;
    constexpr auto baidu = VectorDataSource::Baidu;
    return Expect(Label(baidu, 501725, 3, "四川"), Province) &&
        Expect(Label(baidu, 30, 3, "北京市"), Province) &&
        Expect(Label(baidu, 30, 3, "杭州市"), City) &&
        Expect(Label(baidu, 2396, 3, "重庆"), Province) &&
        Expect(Label(baidu, 71016, 3, "洛阳"), City) &&
        Expect(Label(baidu, 71020, 3, "恩施土家族苗族自治州"), City) &&
        Expect(Label(baidu, 71017, 3, "准格尔旗"), County) &&
        Expect(Label(baidu, 32, 3, "满城区"), County) &&
        // 百度用 "\\" 标记换行，判断后缀时应忽略。
        Expect(Label(baidu, 34, 3, "大王店\\镇"), Town) &&
        Expect(Label(baidu, 34, 3, "大马坊乡"), Township) &&
        Expect(Label(baidu, 35, 3, "灰岭"), Village) &&
        Expect(Label(baidu, 2404, 3, "中华人民共和国"), std::nullopt) &&
        Expect(Label(baidu, 263, 3, "安格庄乡政府"), std::nullopt);
}

bool TestShapefileIsNeverAdministrative()
{
    return Expect(Label(VectorDataSource::Shapefile, 10002, 22, "河北省"), std::nullopt);
}

bool TestSelection()
{
    const auto county = Label(VectorDataSource::Amap, 10002, 8, "易县");
    const auto town = Label(VectorDataSource::Amap, 10002, 9, "南口镇");
    const auto shop = Label(VectorDataSource::Amap, 12024, 554, "便民超市");
    const AdministrativeLevels countyOnly = {AdministrativeLevel::County};
    return Require(IsAdministrativeLabelSelected(county, countyOnly) &&
                       !IsAdministrativeLabelSelected(town, countyOnly) &&
                       IsAdministrativeLabelSelected(shop, countyOnly) &&
                       IsAdministrativeLabelSelected(shop, {}) &&
                       !IsAdministrativeLabelSelected(county, {}),
                   "行政等级筛选不应影响普通 POI，且只保留选中等级");
}

bool TestDefaultLevelsForZoom()
{
    using enum AdministrativeLevel;
    const AdministrativeLevels countyAndAbove = {Province, City, County};
    const AdministrativeLevels townAndVillage = {Town, Township, Village, Unknown};
    return Require(DefaultAdministrativeLevelsForZoom(10) == countyAndAbove &&
                       DefaultAdministrativeLevelsForZoom(12) == countyAndAbove &&
                       DefaultAdministrativeLevelsForZoom(15) == countyAndAbove &&
                       DefaultAdministrativeLevelsForZoom(16) == townAndVillage &&
                       DefaultAdministrativeLevelsForZoom(18) == townAndVillage,
                   "导出层级 15 级及以下应默认县级以上，16 级起默认乡镇和村");
}

bool TestDataZoomRouting()
{
    using enum AdministrativeLevel;
    constexpr auto amap = VectorDataSource::Amap;
    constexpr auto tencent = VectorDataSource::Tencent;
    constexpr auto baidu = VectorDataSource::Baidu;
    // 当前层级已包含该等级时不再补充；否则取最接近的包含层级，距离相同取更低层级。
    if (!Require(ResolveAdministrativeLabelDataZoom(amap, Village, 14) == 14 &&
                     ResolveAdministrativeLabelDataZoom(amap, Town, 14) == 14 &&
                     ResolveAdministrativeLabelDataZoom(amap, County, 14) == 10 &&
                     ResolveAdministrativeLabelDataZoom(amap, County, 12) == 10 &&
                     ResolveAdministrativeLabelDataZoom(amap, City, 10) == 8 &&
                     ResolveAdministrativeLabelDataZoom(amap, Province, 10) == 3 &&
                     ResolveAdministrativeLabelDataZoom(tencent, Village, 18) == 16 &&
                     ResolveAdministrativeLabelDataZoom(tencent, Township, 18) == 12 &&
                     ResolveAdministrativeLabelDataZoom(tencent, County, 11) == 10 &&
                     ResolveAdministrativeLabelDataZoom(baidu, Village, 19) == 17 &&
                     ResolveAdministrativeLabelDataZoom(baidu, Province, 19) == 5,
                 "行政地名数据层级选择错误"))
    {
        return false;
    }
    const auto plan = PlanAdministrativeLabelSupplements(
        amap, {Province, City, County, Village}, 14);
    return Require(plan.size() == 3 && plan[0].dataZoom == 3 &&
                       plan[0].levels == AdministrativeLevels{Province} &&
                       plan[1].dataZoom == 8 && plan[1].levels == AdministrativeLevels{City} &&
                       plan[2].dataZoom == 10 && plan[2].levels == AdministrativeLevels{County},
                   "高德 14 级数据应从 3/8/10 级补充省、市、区县，村名直接使用当前层级");
}

bool TestKeys()
{
    for (const AdministrativeLevel level : GetAllAdministrativeLevels())
    {
        if (!Require(ParseAdministrativeLevelKey(GetAdministrativeLevelKey(level)) == level &&
                         !GetAdministrativeLevelName(level).empty(),
                     "行政等级键无法往返：" + std::string(GetAdministrativeLevelKey(level))))
        {
            return false;
        }
    }
    return Require(!ParseAdministrativeLevelKey("hamlet") &&
                       MakeAllAdministrativeLevels().size() == GetAllAdministrativeLevels().size(),
                   "未知行政等级键应被拒绝");
}
} // namespace

int main()
{
    if (!TestAmapLevels() || !TestAmapNonAdministrativeLabels() || !TestTencentLevels() ||
        !TestBaiduLevels() || !TestShapefileIsNeverAdministrative() || !TestSelection() ||
        !TestDefaultLevelsForZoom() || !TestDataZoomRouting() || !TestKeys())
    {
        return 1;
    }
    std::cout << "AdministrativeLabelTest passed\n";
    return 0;
}
