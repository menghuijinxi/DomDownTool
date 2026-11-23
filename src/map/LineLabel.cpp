#include "LineLabel.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <unordered_map>
#include <utility>

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRSXform.h"

#include "LabelText.h"

namespace DownTool
{
namespace
{
const SkColor kOutlineColor = SkColorSetRGB(35, 39, 43);
// 相邻两个字的方向差、整条名称的方向变化超过这些角度时，路太弯，换个位置或放弃。
constexpr double kMaximumGlyphTurnRadians = 32. * std::numbers::pi / 180.;
constexpr double kMaximumLabelTurnRadians = 75. * std::numbers::pi / 180.;

// 高德路牌类型：110100 国家高速，110105 省级高速，110101 国道，110102 省道，
// 110103 县道，110104 乡道。颜色参照国标路牌。
struct ShieldStyle
{
    SkColor fill;
    SkColor text;
    SkColor border;
};

ShieldStyle GetShieldStyle(uint32_t shieldType)
{
    switch (shieldType)
    {
    case 110100:
    case 110105:
        return {SkColorSetRGB(31, 125, 76), SK_ColorWHITE, SK_ColorWHITE};
    case 110101:
        return {SkColorSetRGB(196, 46, 46), SK_ColorWHITE, SK_ColorWHITE};
    case 110102:
        return {SkColorSetRGB(240, 190, 40), kOutlineColor, SK_ColorWHITE};
    default:
        return {SK_ColorWHITE, kOutlineColor, kOutlineColor};
    }
}

// 优先级决定谁先占位：高速 > 国道 > 省道 > 铁路 > 县乡道 > 河流 > 其他道路。
int GetLinePriority(const AmapVectorFeature& feature, AmapVectorRenderCategory category)
{
    if (category == AmapVectorRenderCategory::Highway ||
        feature.shieldType == 110100 || feature.shieldType == 110105)
    {
        return 50;
    }
    switch (feature.shieldType)
    {
    case 110101:
        return 45;
    case 110102:
        return 40;
    case 110103:
        return 32;
    case 110104:
        return 30;
    default:
        break;
    }
    switch (category)
    {
    case AmapVectorRenderCategory::Other:
    case AmapVectorRenderCategory::Subway:
        return 35;
    case AmapVectorRenderCategory::Water:
        return 25;
    default:
        return 20;
    }
}

float GetFontSize(int priority)
{
    return priority >= 50 ? 14.F : priority >= 40 ? 13.F : 12.F;
}

std::string Trim(const std::string& text)
{
    const auto first = text.find_first_not_of(" \r\n\t");
    if (first == std::string::npos)
    {
        return {};
    }
    const auto last = text.find_last_not_of(" \r\n\t");
    return text.substr(first, last - first + 1);
}

GisSpatialBounds BoxAround(LineLabelPoint center, double halfWidth, double halfHeight)
{
    return {center.x - halfWidth, center.y - halfHeight, center.x + halfWidth,
            center.y + halfHeight};
}

GisSpatialBounds Join(const GisSpatialBounds& left, const GisSpatialBounds& right)
{
    return {std::min(left.GetWest(), right.GetWest()), std::min(left.GetSouth(), right.GetSouth()),
            std::max(left.GetEast(), right.GetEast()), std::max(left.GetNorth(), right.GetNorth())};
}

double Distance(LineLabelPoint left, LineLabelPoint right)
{
    return std::hypot(right.x - left.x, right.y - left.y);
}

// 折线的累计长度，按沿线距离取点。reversed 时从终点往起点量。
class PathMeasure
{
  public:
    explicit PathMeasure(const std::vector<LineLabelPoint>& points) : points_(points)
    {
        cumulative_.reserve(points.size());
        double length = 0.;
        for (size_t index = 0; index < points.size(); ++index)
        {
            if (index > 0)
            {
                length += Distance(points[index - 1], points[index]);
            }
            cumulative_.push_back(length);
        }
    }

    double GetLength() const { return cumulative_.empty() ? 0. : cumulative_.back(); }

    LineLabelPoint PointAt(double distance, bool reversed) const
    {
        const double length = GetLength();
        const double forward = std::clamp(reversed ? length - distance : distance, 0., length);
        const auto upper = std::upper_bound(cumulative_.begin(), cumulative_.end(), forward);
        if (upper == cumulative_.begin())
        {
            return points_.front();
        }
        if (upper == cumulative_.end())
        {
            return points_.back();
        }
        const size_t index = static_cast<size_t>(upper - cumulative_.begin());
        const double segment = cumulative_[index] - cumulative_[index - 1];
        const double t = segment > 0. ? (forward - cumulative_[index - 1]) / segment : 0.;
        const LineLabelPoint& from = points_[index - 1];
        const LineLabelPoint& to = points_[index];
        return {from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t};
    }

  private:
    const std::vector<LineLabelPoint>& points_;
    std::vector<double> cumulative_;
};

// 已占用的标注框，按固定网格分桶，排版时逐个检查新框是否与已有框重叠。
class LabelOccupancy
{
  public:
    explicit LabelOccupancy(double cellSize) : cellSize_(cellSize) {}

    bool Intersects(const GisSpatialBounds& box) const
    {
        bool found = false;
        VisitCells(box, [&](uint64_t key) {
            const auto cell = cells_.find(key);
            if (cell == cells_.end())
            {
                return;
            }
            found = found || std::ranges::any_of(cell->second, [&](const GisSpatialBounds& other) {
                return other.Intersects(box);
            });
        });
        return found;
    }

    void Add(const GisSpatialBounds& box)
    {
        VisitCells(box, [&](uint64_t key) { cells_[key].push_back(box); });
    }

  private:
    template <typename Visitor> void VisitCells(const GisSpatialBounds& box, Visitor visit) const
    {
        const auto cell = [this](double value) {
            return static_cast<int64_t>(std::floor(value / cellSize_));
        };
        for (int64_t x = cell(box.GetWest()); x <= cell(box.GetEast()); ++x)
        {
            for (int64_t y = cell(box.GetSouth()); y <= cell(box.GetNorth()); ++y)
            {
                visit((static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32U) |
                      static_cast<uint32_t>(y));
            }
        }
    }

    double cellSize_;
    std::unordered_map<uint64_t, std::vector<GisSpatialBounds>> cells_;
};
} // namespace

// 一条候选路径上的名称、路牌排版。按候选逐个调用，结果写入共享的占用表。
class LineLabelLayout
{
  public:
    LineLabelLayout(const std::vector<GisSpatialBounds>& occupied, double cellSize)
        : occupancy_(cellSize)
    {
        for (const GisSpatialBounds& box : occupied)
        {
            occupancy_.Add(box);
        }
    }

    void Place(const LineLabelCandidate& candidate, std::vector<PositionedLineLabel>& placed)
    {
        const LineLabel& label = *candidate.label;
        const PathMeasure path(candidate.path);
        std::optional<double> nameCenter;
        if (!label.text_.empty())
        {
            nameCenter = PlaceName(candidate, path, placed);
        }
        if (!label.shieldText_.empty())
        {
            PlaceShield(candidate, path, nameCenter, placed);
        }
    }

  private:
    struct GlyphLayout
    {
        std::vector<SkRSXform> transforms;
        std::vector<GisSpatialBounds> boxes;
        GisSpatialBounds bounds;
    };

    // 沿路径中点向两侧找能放下且不太弯、不压盖的位置。返回名称中心的沿线距离。
    std::optional<double> PlaceName(const LineLabelCandidate& candidate, const PathMeasure& path,
                                    std::vector<PositionedLineLabel>& placed)
    {
        const LineLabel& label = *candidate.label;
        const double length = path.GetLength();
        const double half = label.textWidth_ / 2.;
        const double margin = 2. * label.scale_;
        if (length < label.textWidth_ + 2. * margin)
        {
            return std::nullopt;
        }
        const double step = std::max(half, 20. * label.scale_);
        for (int attempt = 0; attempt < 7; ++attempt)
        {
            const int side = attempt % 2 == 1 ? 1 : -1;
            const double center = length / 2. + side * step * ((attempt + 1) / 2);
            if (center - half < margin || center + half > length - margin)
            {
                continue;
            }
            const LineLabelPoint anchor = path.PointAt(center, false);
            if (IsTooCloseToSameText(names_, label.text_, anchor, NameSpacing(label)))
            {
                return std::nullopt;
            }
            const std::optional<GlyphLayout> layout = LayoutGlyphs(label, path, center, anchor);
            if (!layout || std::ranges::any_of(layout->boxes, [this](const auto& box) {
                    return occupancy_.Intersects(box);
                }))
            {
                continue;
            }
            const SkFont font = MakeLabelFont(label.fontSize_);
            auto blob = SkTextBlob::MakeFromRSXformGlyphs(label.glyphs_, layout->transforms, font);
            if (!blob)
            {
                return std::nullopt;
            }
            for (const GisSpatialBounds& box : layout->boxes)
            {
                occupancy_.Add(box);
            }
            names_[label.text_].push_back(anchor);
            placed.emplace_back(candidate.label, anchor, std::move(blob), layout->bounds);
            return center;
        }
        return std::nullopt;
    }

    // 路牌水平摆放，优先放在名称旁边；没有名称时放在路径中段。
    void PlaceShield(const LineLabelCandidate& candidate, const PathMeasure& path,
                     std::optional<double> nameCenter, std::vector<PositionedLineLabel>& placed)
    {
        const LineLabel& label = *candidate.label;
        const double length = path.GetLength();
        const double halfWidth = label.shieldBox_.width() / 2. + label.scale_;
        const double halfHeight = label.shieldBox_.height() / 2. + label.scale_;
        std::vector<double> distances;
        if (nameCenter)
        {
            const double offset = label.textWidth_ / 2. + halfWidth + 10. * label.scale_;
            distances = {*nameCenter + offset, *nameCenter - offset};
        }
        else
        {
            distances = {length / 2., length / 3., length * 2. / 3.};
        }
        for (const double distance : distances)
        {
            if (distance < 0. || distance > length)
            {
                continue;
            }
            const LineLabelPoint anchor = path.PointAt(distance, false);
            if (IsTooCloseToSameText(shields_, label.shieldText_, anchor, ShieldSpacing(label)))
            {
                return;
            }
            const GisSpatialBounds box = BoxAround(anchor, halfWidth, halfHeight);
            if (occupancy_.Intersects(box))
            {
                continue;
            }
            occupancy_.Add(box);
            shields_[label.shieldText_].push_back(anchor);
            placed.emplace_back(candidate.label, anchor, nullptr, box);
            return;
        }
    }

    // 每个字取它在路径上覆盖的弦方向旋转；整体朝向保持从左往右读（竖直路从上往下读）。
    static std::optional<GlyphLayout> LayoutGlyphs(const LineLabel& label, const PathMeasure& path,
                                                   double center, LineLabelPoint anchor)
    {
        const double length = path.GetLength();
        const double half = label.textWidth_ / 2.;
        const LineLabelPoint first = path.PointAt(center - half, false);
        const LineLabelPoint last = path.PointAt(center + half, false);
        const bool reversed = last.x < first.x || (last.x == first.x && last.y < first.y);
        const double start = (reversed ? length - center : center) - half;
        const double glyphHalfHeight = label.fontSize_ / 2. + label.outlineWidth_;

        GlyphLayout layout;
        layout.transforms.reserve(label.glyphs_.size());
        layout.boxes.reserve(label.glyphs_.size());
        double offset = 0.;
        std::optional<double> previousAngle;
        double turn = 0.;
        double minimumTurn = 0.;
        double maximumTurn = 0.;
        for (const float advance : label.advances_)
        {
            const LineLabelPoint from = path.PointAt(start + offset, reversed);
            const LineLabelPoint to = path.PointAt(start + offset + advance, reversed);
            const LineLabelPoint middle = path.PointAt(start + offset + advance / 2., reversed);
            offset += advance;
            double angle = previousAngle.value_or(0.);
            if (Distance(from, to) > 1e-6)
            {
                angle = std::atan2(to.y - from.y, to.x - from.x);
            }
            if (previousAngle)
            {
                const double delta =
                    std::remainder(angle - *previousAngle, 2. * std::numbers::pi);
                if (std::abs(delta) > kMaximumGlyphTurnRadians)
                {
                    return std::nullopt;
                }
                turn += delta;
                minimumTurn = std::min(minimumTurn, turn);
                maximumTurn = std::max(maximumTurn, turn);
                if (maximumTurn - minimumTurn > kMaximumLabelTurnRadians)
                {
                    return std::nullopt;
                }
            }
            previousAngle = angle;

            const double cosine = std::cos(angle);
            const double sine = std::sin(angle);
            const double relativeX = middle.x - anchor.x;
            const double relativeY = middle.y - anchor.y;
            // 字形局部坐标 (advance/2, -baseline) 是字的中心，映射到路径上的 middle。
            layout.transforms.push_back(SkRSXform::Make(
                static_cast<float>(cosine), static_cast<float>(sine),
                static_cast<float>(relativeX - cosine * advance / 2. - sine * label.baseline_),
                static_cast<float>(relativeY - sine * advance / 2. + cosine * label.baseline_)));
            const double glyphHalfWidth = advance / 2. + label.outlineWidth_;
            const double extent = std::max(glyphHalfWidth, glyphHalfHeight);
            layout.boxes.push_back(BoxAround(middle, extent, extent));
            layout.bounds = layout.boxes.size() == 1 ? layout.boxes.front() :
                Join(layout.bounds, layout.boxes.back());
        }
        if (layout.boxes.empty())
        {
            return std::nullopt;
        }
        return layout;
    }

    static double NameSpacing(const LineLabel& label)
    {
        return label.textWidth_ + 300. * label.scale_;
    }

    static double ShieldSpacing(const LineLabel& label)
    {
        return 400. * label.scale_;
    }

    static bool IsTooCloseToSameText(
        const std::unordered_map<std::string, std::vector<LineLabelPoint>>& placedByText,
        const std::string& text, LineLabelPoint anchor, double spacing)
    {
        const auto found = placedByText.find(text);
        return found != placedByText.end() &&
            std::ranges::any_of(found->second, [&](LineLabelPoint other) {
                return Distance(other, anchor) < spacing;
            });
    }

    LabelOccupancy occupancy_;
    std::unordered_map<std::string, std::vector<LineLabelPoint>> names_;
    std::unordered_map<std::string, std::vector<LineLabelPoint>> shields_;
};

std::shared_ptr<const LineLabel> LineLabel::Create(const AmapVectorFeature& feature,
                                                   AmapVectorRenderCategory category, float scale)
{
    if (feature.geometryType != AmapVectorGeometryType::LineString || !HasLineLabels(category))
    {
        return {};
    }
    std::string text = GetFeatureDisplayName(feature);
    const std::string shield = Trim(feature.shield);
    if (text == shield)
    {
        text.clear();
    }
    if (text.empty() && shield.empty())
    {
        return {};
    }

    auto label = std::make_shared<LineLabel>();
    label->priority_ = GetLinePriority(feature, category);
    label->scale_ = scale;
    label->fontSize_ = GetFontSize(label->priority_) * scale;
    label->outlineWidth_ = 2.5F * scale;
    label->textColor_ = category == AmapVectorRenderCategory::Water ?
        SkColorSetRGB(196, 228, 255) : SK_ColorWHITE;
    if (!text.empty())
    {
        const SkFont font = MakeLabelFont(label->fontSize_);
        const size_t count = font.countText(text.data(), text.size(), SkTextEncoding::kUTF8);
        label->glyphs_.resize(count);
        font.textToGlyphs(text.data(), text.size(), SkTextEncoding::kUTF8, label->glyphs_);
        label->advances_.resize(count);
        font.getWidths(label->glyphs_, label->advances_);
        for (const float advance : label->advances_)
        {
            label->textWidth_ += advance;
        }
        SkRect ink = SkRect::MakeEmpty();
        font.measureText(text.data(), text.size(), SkTextEncoding::kUTF8, &ink);
        label->baseline_ = -ink.centerY();
        label->text_ = std::move(text);
    }
    if (!shield.empty())
    {
        const SkFont font = MakeLabelFont(11.F * scale);
        SkRect ink = SkRect::MakeEmpty();
        const float width =
            font.measureText(shield.data(), shield.size(), SkTextEncoding::kUTF8, &ink);
        const float paddingX = 4.F * scale;
        const float height = 15.F * scale;
        label->shieldBox_ =
            SkRect::MakeXYWH(-width / 2.F - paddingX, -height / 2.F, width + 2.F * paddingX, height);
        label->shieldTextX_ = -width / 2.F;
        label->shieldBaseline_ = -ink.centerY();
        label->shieldBlob_ = SkTextBlob::MakeFromString(shield.c_str(), font);
        const ShieldStyle style = GetShieldStyle(feature.shieldType);
        label->shieldFill_ = style.fill;
        label->shieldTextColor_ = style.text;
        label->shieldBorder_ = style.border;
        label->shieldText_ = shield;
    }
    return label;
}

PositionedLineLabel::PositionedLineLabel(std::shared_ptr<const LineLabel> label,
                                         LineLabelPoint anchor, sk_sp<SkTextBlob> text,
                                         GisSpatialBounds bounds)
    : label_(std::move(label)), anchor_(anchor), text_(std::move(text)), bounds_(bounds)
{
}

void PositionedLineLabel::Draw(SkCanvas& canvas, double originX, double originY) const
{
    const LineLabel& label = *label_;
    SkAutoCanvasRestore restore(&canvas, true);
    canvas.translate(static_cast<float>(anchor_.x - originX),
                     static_cast<float>(anchor_.y - originY));
    SkPaint paint;
    paint.setAntiAlias(true);
    if (text_)
    {
        paint.setColor(kOutlineColor);
        paint.setStyle(SkPaint::kStroke_Style);
        paint.setStrokeWidth(label.outlineWidth_);
        paint.setStrokeJoin(SkPaint::kRound_Join);
        canvas.drawTextBlob(text_, 0.F, 0.F, paint);
        paint.setColor(label.textColor_);
        paint.setStyle(SkPaint::kFill_Style);
        canvas.drawTextBlob(text_, 0.F, 0.F, paint);
        return;
    }
    const float radius = 2.5F * label.scale_;
    paint.setColor(label.shieldBorder_);
    canvas.drawRoundRect(label.shieldBox_.makeOutset(label.scale_, label.scale_), radius, radius,
                         paint);
    paint.setColor(label.shieldFill_);
    canvas.drawRoundRect(label.shieldBox_, radius, radius, paint);
    if (label.shieldBlob_)
    {
        paint.setColor(label.shieldTextColor_);
        canvas.drawTextBlob(label.shieldBlob_, label.shieldTextX_, label.shieldBaseline_, paint);
    }
}

std::vector<PositionedLineLabel> PlaceLineLabels(std::vector<LineLabelCandidate> candidates,
                                                 const std::vector<GisSpatialBounds>& occupied,
                                                 const std::function<bool()>& cancelled)
{
    std::erase_if(candidates, [](const LineLabelCandidate& candidate) {
        return !candidate.label || candidate.path.size() < 2;
    });
    // 同优先级里先排更长的路径：长路段更容易放下完整名称。
    std::vector<std::pair<double, size_t>> order;
    order.reserve(candidates.size());
    for (size_t index = 0; index < candidates.size(); ++index)
    {
        order.emplace_back(PathMeasure(candidates[index].path).GetLength(), index);
    }
    std::ranges::stable_sort(order, [&](const auto& left, const auto& right) {
        const int leftPriority = candidates[left.second].label->GetPriority();
        const int rightPriority = candidates[right.second].label->GetPriority();
        return leftPriority != rightPriority ? leftPriority > rightPriority :
                                               left.first > right.first;
    });
    LineLabelLayout layout(occupied, 64.);
    std::vector<PositionedLineLabel> placed;
    for (size_t index = 0; index < order.size(); ++index)
    {
        if (index % 256 == 0 && cancelled && cancelled())
        {
            return {};
        }
        layout.Place(candidates[order[index].second], placed);
    }
    return placed;
}
} // namespace DownTool
