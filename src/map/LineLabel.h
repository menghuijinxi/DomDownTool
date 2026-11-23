#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "include/core/SkColor.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkTextBlob.h"
#include "include/core/SkTypes.h"

#include "AmapVectorPngDownloader.h"
#include "GisSpatialIndex.h"

class SkCanvas;

namespace DownTool
{
struct LineLabelPoint
{
    double x = 0.;
    double y = 0.;
};

// 道路、铁路、河流等线要素的名称和路牌号（G6、S315）。字形在准备数据时测量一次，
// 排版时沿投影后的路径逐字旋转；预览重绘和多线程瓦片导出只读共享。
class LineLabel
{
  public:
    // 不是线要素、既无名称也无路牌号、或该类别不排沿线名称时返回空。
    // scale 整体缩放文字、描边和路牌（用于大图缩小前的补偿）。
    static std::shared_ptr<const LineLabel> Create(const AmapVectorFeature& feature,
                                                   AmapVectorRenderCategory category,
                                                   float scale = 1.F);
    const std::string& GetText() const { return text_; }
    const std::string& GetShieldText() const { return shieldText_; }
    int GetPriority() const { return priority_; }

  private:
    friend class LineLabelLayout;
    friend class PositionedLineLabel;

    std::string text_;
    std::vector<SkGlyphID> glyphs_;
    std::vector<float> advances_;
    float textWidth_ = 0.F;
    float fontSize_ = 12.F;
    float baseline_ = 0.F;
    float outlineWidth_ = 2.5F;
    float scale_ = 1.F;
    SkColor textColor_ = SK_ColorWHITE;
    int priority_ = 0;

    std::string shieldText_;
    sk_sp<SkTextBlob> shieldBlob_;
    SkRect shieldBox_{};
    float shieldTextX_ = 0.F;
    float shieldBaseline_ = 0.F;
    SkColor shieldFill_ = SK_ColorWHITE;
    SkColor shieldTextColor_ = SK_ColorBLACK;
    SkColor shieldBorder_ = SK_ColorBLACK;
};

// 排好的一处名称或路牌。字形坐标相对锚点保存，世界像素坐标用双精度，
// 超大范围导出时也不会因为单精度损失而抖动。
class PositionedLineLabel
{
  public:
    PositionedLineLabel(std::shared_ptr<const LineLabel> label, LineLabelPoint anchor,
                        sk_sp<SkTextBlob> text, GisSpatialBounds bounds);
    const GisSpatialBounds& GetBounds() const { return bounds_; }
    void Draw(SkCanvas& canvas, double originX, double originY) const;

  private:
    std::shared_ptr<const LineLabel> label_;
    LineLabelPoint anchor_;
    // 为空表示路牌，否则是沿线排好的名称。
    sk_sp<SkTextBlob> text_;
    GisSpatialBounds bounds_;
};

struct LineLabelCandidate
{
    std::shared_ptr<const LineLabel> label;
    // 世界像素坐标（导出层级的全局像素，或预览的显示像素）。
    std::vector<LineLabelPoint> path;
};

// 按优先级排沿线名称：高速、国道、省道、铁路依次先占位。名称避开 occupied（已排好的地名、POI）
// 和彼此；同名标注之间保持间距，长路按瓦片分段的数据会自然重复出现几次。
std::vector<PositionedLineLabel> PlaceLineLabels(std::vector<LineLabelCandidate> candidates,
                                                 const std::vector<GisSpatialBounds>& occupied,
                                                 const std::function<bool()>& cancelled = {});
} // namespace DownTool
