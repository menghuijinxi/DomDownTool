#include "PointLabel.h"

#include <algorithm>

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkPaint.h"

#include "AdministrativeLabel.h"
#include "LabelText.h"

namespace DownTool
{
namespace
{
// 按行政等级区分字号；字号同时决定避让优先级，等级越高越先占位。
float administrativeLabelSize(AdministrativeLevel level)
{
    switch (level)
    {
    case AdministrativeLevel::Province:
        return 22.F;
    case AdministrativeLevel::City:
        return 20.F;
    case AdministrativeLevel::County:
        return 17.F;
    case AdministrativeLevel::Village:
        return 13.F;
    default:
        return 15.F;
    }
}

} // namespace

std::shared_ptr<const PointLabel> PointLabel::Create(const AmapVectorFeature& feature,
                                                     float scale,
                                                     float administrativeScale)
{
    if (feature.geometryType != AmapVectorGeometryType::Point)
    {
        return {};
    }
    const std::string name = GetFeatureDisplayName(feature);
    const PointSymbol symbol = classifyPointSymbol(feature);
    const bool hasIcon = hasPointIcon(symbol);
    if (name.empty() && !hasIcon)
    {
        return {};
    }
    auto label = std::make_shared<PointLabel>();
    label->symbol_ = symbol;
    label->rank_ = feature.rank;
    label->categoryColor_ = GetDefaultAmapVectorRenderColor(ClassifyAmapVectorFeature(feature));
    label->size_ = symbol == PointSymbol::City ? 21.F : symbol == PointSymbol::District ? 16.F : 14.F;
    const std::optional<AdministrativeLevel> administrativeLevel =
        ClassifyAdministrativeLabel(feature);
    const bool textOnly = (administrativeLevel && !name.empty()) ||
        symbol == PointSymbol::District || symbol == PointSymbol::Address;
    label->textOnly_ = textOnly;
    if (symbol == PointSymbol::Address)
    {
        label->size_ = 12.F;
    }
    label->scale_ = scale;
    label->size_ *= scale;
    label->outlineWidth_ = 3.F * scale;
    if (administrativeLevel && !name.empty())
    {
        // 描边随字号放大，避免大字在卫星图上失去轮廓。
        label->size_ = administrativeLabelSize(*administrativeLevel) * scale * administrativeScale;
        label->outlineWidth_ = 3.F * scale * administrativeScale;
    }
    const SkFont font = MakeLabelFont(label->size_);
    SkRect ink = SkRect::MakeEmpty();
    const float width = font.measureText(name.data(), name.size(), SkTextEncoding::kUTF8, &ink);
    label->textX_ = textOnly ? -width / 2.F : (hasIcon ? 13.F : 7.F) * scale;
    label->baseline_ = -ink.centerY();
    ink.offset(label->textX_, label->baseline_);
    label->bounds_ = ink;
    if (!textOnly)
    {
        const float r = (hasIcon ? 10.F : 4.F) * scale;
        label->bounds_.join(SkRect::MakeLTRB(-r, -r, r, r));
    }
    label->bounds_.outset(label->outlineWidth_ * 0.85F, label->outlineWidth_ * 0.85F);
    label->text_ = SkTextBlob::MakeFromString(name.c_str(), font);
    return label;
}

GisSpatialBounds PointLabel::Bounds(double x, double y) const
{
    return {x + bounds_.left(), y + bounds_.top(), x + bounds_.right(), y + bounds_.bottom()};
}

void PointLabel::Draw(SkCanvas& canvas, float x, float y, AmapVectorColor color) const
{
    SkPaint paint;
    paint.setAntiAlias(true);
    const auto setColor = [&](SkColor rgb) { paint.setColor(SkColorSetA(rgb, color.alpha)); };
    const SkColor marker = SkColorSetRGB(color.red, color.green, color.blue);
    if (!textOnly_ && hasPointIcon(symbol_))
    {
        const bool usePalette = color.red == categoryColor_.red &&
            color.green == categoryColor_.green && color.blue == categoryColor_.blue;
        SkAutoCanvasRestore restore(&canvas, true);
        canvas.translate(x, y);
        canvas.scale(scale_, scale_);
        drawPointIcon(canvas, symbol_, color, usePalette);
    }
    else if (!textOnly_ && (symbol_ == PointSymbol::Dot || symbol_ == PointSymbol::City))
    {
        setColor(SK_ColorWHITE);
        canvas.drawCircle(x, y, 3.8F * scale_, paint);
        setColor(marker);
        canvas.drawCircle(x, y, 2.5F * scale_, paint);
    }
    if (text_)
    {
        setColor(SkColorSetRGB(35, 39, 43));
        paint.setStyle(SkPaint::kStroke_Style);
        paint.setStrokeWidth(outlineWidth_);
        paint.setStrokeJoin(SkPaint::kRound_Join);
        canvas.drawTextBlob(text_, x + textX_, y + baseline_, paint);
        setColor(SK_ColorWHITE);
        paint.setStyle(SkPaint::kFill_Style);
        canvas.drawTextBlob(text_, x + textX_, y + baseline_, paint);
    }
}

PositionedPointLabel::PositionedPointLabel(std::shared_ptr<const PointLabel> label, double x,
                                           double y, AmapVectorColor color)
    : label_(std::move(label)), x_(x), y_(y), color_(color), bounds_(label_->Bounds(x, y))
{
}

void PositionedPointLabel::Draw(SkCanvas& canvas, double originX, double originY) const
{
    label_->Draw(canvas, static_cast<float>(x_ - originX), static_cast<float>(y_ - originY),
                 color_);
}

std::vector<PositionedPointLabel> PlacePointLabels(std::vector<PositionedPointLabel> candidates,
                                                   const std::function<bool()>& cancelled)
{
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const auto& a, const auto& b) { return a.Priority() > b.Priority(); });
    std::vector<GisSpatialBounds> bounds;
    bounds.reserve(candidates.size());
    for (const auto& item : candidates)
    {
        bounds.push_back(item.GetBounds());
    }
    GisSpatialIndex index;
    if (!index.Build(std::move(bounds), cancelled))
    {
        return {};
    }
    std::vector<bool> hidden(candidates.size());
    std::vector<size_t> overlaps;
    std::vector<PositionedPointLabel> visible;
    for (size_t i = 0; i < candidates.size(); ++i)
    {
        if (!hidden[i])
        {
            if (!index.Query(index.GetBounds(i), overlaps, cancelled))
            {
                return {};
            }
            for (const size_t other : overlaps)
            {
                hidden[other] = true;
            }
            visible.push_back(std::move(candidates[i]));
        }
    }
    return visible;
}
} // namespace DownTool
