#include "preview/ExportDistanceLodUi.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <vector>

#include "fmt/format.h"

namespace
{
std::optional<uint32_t> ParseRuleIndex(std::string_view value)
{
    if (value.empty())
    {
        return std::nullopt;
    }
    uint32_t result = 0;
    const auto [end, error] =
        std::from_chars(value.data(), value.data() + value.size(), result);
    if (error != std::errc() || end != value.data() + value.size())
    {
        return std::nullopt;
    }
    return result;
}

std::optional<double> ParseNonnegativeMeters(std::string_view value)
{
    if (value.empty())
    {
        return std::nullopt;
    }
    double result = 0.;
    const auto [end, error] =
        std::from_chars(value.data(), value.data() + value.size(), result);
    if (error != std::errc() || end != value.data() + value.size() ||
        !std::isfinite(result) || result < 0.)
    {
        return std::nullopt;
    }
    return result;
}

template <typename Value>
std::string RulesHtml(
    const DomDownToolPreview::ExportComponent& component,
    const std::vector<DownTool::FbxDistanceRule<Value>>& rules, std::string_view mode,
    std::string_view title, std::string_view valueLabel, bool enabled)
{
    const std::string disabled = enabled ? "" : " disabled";
    std::string html = fmt::format(
        "<div class=\"export-lod-section\"><div class=\"export-lod-head\">"
        "<span>{}</span><button id=\"export-act-lod-{}-add__{}\" "
        "class=\"export-icon-button\" type=\"button\" data-action=\"export-composer\" "
        "title=\"添加距离档位\" aria-label=\"添加距离档位\"{}>&#43;</button></div>"
        "<div class=\"export-lod-columns\"><span>半径（米）</span><span>{}</span>"
        "<span></span></div>",
        title, mode, component.id, disabled, valueLabel);
    for (size_t index = 0; index < rules.size(); ++index)
    {
        const auto& rule = rules[index];
        html += fmt::format(
            "<div class=\"export-lod-row\">"
            "<input id=\"export-act-lod-{}-radius__{}__{}\" type=\"number\" "
            "min=\"0\" step=\"1\" value=\"{}\" aria-label=\"半径（米）\"{}>",
            mode, component.id, index, rule.GetRadiusMeters(), disabled);
        if (mode == "texture")
        {
            html += fmt::format(
                "<select id=\"export-act-lod-texture-value__{}__{}\" "
                "class=\"export-select\" aria-label=\"贴图尺寸\">", component.id, index);
            for (uint32_t size : {128u, 256u, 512u, 1024u, 2048u, 4096u, 8192u, 16384u})
            {
                html += fmt::format("<option value=\"{}\"{}>{}</option>",
                    size, size == rule.GetValue() ? " selected" : "", size);
            }
            html += "</select>";
        }
        else
        {
            html += fmt::format(
                "<input id=\"export-act-lod-{}-value__{}__{}\" type=\"number\" "
                "{} value=\"{}\" aria-label=\"{}\"{}>",
                mode, component.id, index,
                mode == "triangles" ? "min=\"0\" max=\"4294967295\" step=\"1\""
                                    : "min=\"0\" step=\"any\"",
                rule.GetValue(), valueLabel, disabled);
        }
        html += fmt::format(
            "<button id=\"export-act-lod-{}-remove__{}__{}\" class=\"export-icon-button\" "
            "type=\"button\" data-action=\"export-composer\" "
            "title=\"删除距离档位\" aria-label=\"删除距离档位\"{}>&#215;</button></div>",
            mode, component.id, index, disabled);
    }
    html += "</div>";
    return html;
}

template <typename Value>
void UpdateRules(std::vector<DownTool::FbxDistanceRule<Value>>& rules, Value defaultValue,
                 std::string_view command, std::string_view rowIndex, std::string_view value)
{
    if (command == "add")
    {
        double radius = 0.;
        for (const auto& rule : rules)
        {
            radius = std::max(radius, rule.GetRadiusMeters());
        }
        rules.emplace_back(radius + 10000., defaultValue);
    }
    else
    {
        const auto index = ParseRuleIndex(rowIndex);
        if (!index || *index >= rules.size())
        {
            return;
        }
        if (command == "remove")
        {
            rules.erase(rules.begin() + *index);
        }
        else if (command == "radius")
        {
            if (const auto radius = ParseNonnegativeMeters(value))
            {
                rules[*index].SetRadiusMeters(*radius);
            }
        }
        else if (command == "value")
        {
            if constexpr (std::is_floating_point_v<Value>)
            {
                // 空值和非法输入由提交校验提示，避免沿用编辑前的误差。
                rules[*index].SetValue(ParseNonnegativeMeters(value).value_or(0.));
            }
            else if (const auto number = ParseRuleIndex(value))
            {
                rules[*index].SetValue(*number);
            }
        }
    }
}
}

std::string DomDownToolPreview::ExportDistanceLodHtml(const ExportComponent& component)
{
    const auto& lod = component.GetDistanceLod();
    std::string html = RulesHtml(component, lod.GetTextureRules(), "texture", "贴图距离档位",
                                 "贴图尺寸", true);
    html += RulesHtml(component, lod.GetTriangleRules(), "triangles", "面数距离档位",
                      "三角面上限（0不限）", component.exportElevation);
    if (component.exportElevation && component.shape != DownTool::FbxPlanetShape::Plane)
    {
        html += RulesHtml(component, lod.GetSphereErrorRules(), "error", "球面误差距离档位",
                          "允许误差（米）", true);
        html += "<p class=\"export-hint\">从指定半径起使用该误差，未匹配时为 0.5 米。</p>";
    }
    return html;
}

bool DomDownToolPreview::UpdateExportDistanceLod(
    ExportComponent& component, std::string_view verb,
    std::string_view rowIndex, std::string_view value)
{
    const auto separator = verb.rfind('-');
    if (separator == std::string_view::npos)
    {
        return false;
    }
    const auto group = verb.substr(0, separator);
    const auto command = verb.substr(separator + 1);
    if (command != "add" && command != "remove" && command != "radius" && command != "value")
    {
        return false;
    }
    auto settings = component.GetDistanceLod();
    if (group == "lod-texture")
    {
        auto rules = settings.GetTextureRules();
        UpdateRules(rules, std::min(component.textureSize, 2048u), command, rowIndex, value);
        settings.SetTextureRules(rules);
    }
    else if (group == "lod-triangles")
    {
        auto rules = settings.GetTriangleRules();
        UpdateRules(rules, 10000u, command, rowIndex, value);
        settings.SetTriangleRules(rules);
    }
    else if (group == "lod-error")
    {
        auto rules = settings.GetSphereErrorRules();
        UpdateRules(rules, DownTool::kDefaultSphereErrorMeters, command, rowIndex, value);
        settings.SetSphereErrorRules(rules);
    }
    else
    {
        return false;
    }
    component.SetDistanceLod(settings);
    return true;
}
