#include "LabelText.h"

#include <algorithm>

#include "include/core/SkFontMgr.h"
#include "include/ports/SkTypeface_win.h"

SkFont DownTool::MakeLabelFont(float size)
{
    static const auto face = [] {
        const auto manager = SkFontMgr_New_DirectWrite();
        return manager->matchFamilyStyle("Microsoft YaHei", SkFontStyle::Normal());
    }();
    SkFont font(face, size);
    font.setSubpixel(true);
    font.setEdging(SkFont::Edging::kAntiAlias);
    return font;
}

std::string DownTool::GetFeatureDisplayName(const AmapVectorFeature& feature)
{
    std::string name;
    for (const auto& entry : feature.names)
    {
        if (entry.text.find_first_not_of(" \r\n\t") == std::string::npos)
        {
            continue;
        }
        if (entry.language.starts_with("zh"))
        {
            name = entry.text;
            break;
        }
        if (name.empty())
        {
            name = entry.text;
        }
    }
    // 百度样式文本用双反斜杠指定换行；地图标注在这里排为单行。
    if (feature.GetDataSource() == VectorDataSource::Baidu)
    {
        for (auto pos = name.find("\\\\"); pos != name.npos; pos = name.find("\\\\", pos + 1))
        {
            name.replace(pos, 2, " ");
        }
    }
    std::ranges::replace_if(
        name, [](char ch) { return ch == '\r' || ch == '\n' || ch == '\t'; }, ' ');
    return name;
}
