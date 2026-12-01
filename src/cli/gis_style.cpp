#include "gis_style.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace gis_style
{
namespace
{
const std::map<std::string, DownTool::AmapVectorRenderCategory> kCategories = {
    {"all", DownTool::AmapVectorRenderCategory::All},
    {"point", DownTool::AmapVectorRenderCategory::Point},
    {"road", DownTool::AmapVectorRenderCategory::Road},
    {"green", DownTool::AmapVectorRenderCategory::Green},
    {"highway", DownTool::AmapVectorRenderCategory::Highway},
    {"subway", DownTool::AmapVectorRenderCategory::Subway},
    {"building", DownTool::AmapVectorRenderCategory::Building},
    {"water", DownTool::AmapVectorRenderCategory::Water},
    {"boundary", DownTool::AmapVectorRenderCategory::Boundary},
    {"other", DownTool::AmapVectorRenderCategory::Other}};

std::string ToLowerAscii(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return text;
}

bool ParseHexByte(const std::string &text, size_t offset, uint8_t &value)
{
    const auto hexValue = [](char character) -> int {
        if (character >= '0' && character <= '9')
        {
            return character - '0';
        }
        if (character >= 'a' && character <= 'f')
        {
            return character - 'a' + 10;
        }
        if (character >= 'A' && character <= 'F')
        {
            return character - 'A' + 10;
        }
        return -1;
    };

    const int high = hexValue(text[offset]);
    const int low = hexValue(text[offset + 1]);
    if (high < 0 || low < 0)
    {
        return false;
    }
    value = static_cast<uint8_t>((high << 4) | low);
    return true;
}

bool ParseColor(const std::string &text, DownTool::AmapVectorColor &color)
{
    const std::string hex = !text.empty() && text.front() == '#' ? text.substr(1) : text;
    if (hex.size() != 6 && hex.size() != 8)
    {
        return false;
    }
    if (!ParseHexByte(hex, 0, color.red) || !ParseHexByte(hex, 2, color.green) ||
        !ParseHexByte(hex, 4, color.blue))
    {
        return false;
    }
    color.alpha = 255;
    return hex.size() == 6 || ParseHexByte(hex, 6, color.alpha);
}

}

bool ParseCategory(const std::string &text, DownTool::AmapVectorRenderCategory &category)
{
    auto name = ToLowerAscii(text);
    if (name == "transit")
    {
        name = "subway";
    }
    else if (name == "line")
    {
        name = "boundary";
    }
    const auto iterator = kCategories.find(name);
    if (iterator == kCategories.end())
    {
        return false;
    }
    category = iterator->second;
    return true;
}

const std::string &CategoryName(DownTool::AmapVectorRenderCategory category)
{
    const auto it = std::ranges::find_if(
        kCategories, [category](const auto &entry) { return entry.second == category; });
    if (it == kCategories.end())
    {
        throw std::invalid_argument("Unknown GIS category");
    }
    return it->first;
}

bool ParseCategories(const std::string &text,
                     std::set<DownTool::AmapVectorRenderCategory> &categories)
{
    categories.clear();
    size_t start = 0;
    while (start <= text.size())
    {
        const size_t separator = text.find(',', start);
        const std::string item = text.substr(
            start, separator == std::string::npos ? std::string::npos : separator - start);
        DownTool::AmapVectorRenderCategory category;
        if (item.empty() || !ParseCategory(item, category))
        {
            return false;
        }
        categories.insert(category);
        if (separator == std::string::npos)
        {
            break;
        }
        start = separator + 1;
    }
    return !categories.empty();
}

bool ParseColorOverride(const std::string &text, DownTool::AmapVectorRenderCategory &category,
                        DownTool::AmapVectorColor &color)
{
    const size_t separator = text.find('=');
    return separator != std::string::npos && ParseCategory(text.substr(0, separator), category) &&
           category != DownTool::AmapVectorRenderCategory::All &&
           ParseColor(text.substr(separator + 1), color);
}

}
