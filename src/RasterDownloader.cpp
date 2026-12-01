#include "RasterDownloader.h"

#include "ArcGISDown.h"
#include "BaiduDown.h"
#include "BingDown.h"
#include "GaoDeDown.h"
#include "GoogleDown.h"
#include "TencentDown.h"
#include "TianDiTuDown.h"
#include "TianDiTuMultidateDown.h"

std::unique_ptr<DownTool::DownToolBase> DownTool::CreateRasterDownloader(std::string_view sourceId)
{
    if (sourceId == "gaode.satellite")
    {
        return std::make_unique<DownTool::GaoDeDown>(DownTool::GaoDeMapType::Satellite);
    }
    if (sourceId == "gaode.electronic")
    {
        return std::make_unique<DownTool::GaoDeDown>(DownTool::GaoDeMapType::Electronic);
    }
    if (sourceId == "gaode.roads")
    {
        return std::make_unique<DownTool::GaoDeDown>(DownTool::GaoDeMapType::RoadNetworkOverlay);
    }
    if (sourceId == "tencent.satellite")
    {
        return std::make_unique<DownTool::TencentDown>();
    }
    if (sourceId == "tencent.electronic")
    {
        return std::make_unique<DownTool::TencentDown>(DownTool::TencentMapType::Electronic);
    }
    if (sourceId == "tianditu.satellite")
    {
        return std::make_unique<DownTool::TianDiTuDown>();
    }
    if (sourceId == "tianditu.multidate")
    {
        return std::make_unique<DownTool::TianDiTuMultidateDown>();
    }
    if (sourceId == "baidu.satellite")
    {
        return std::make_unique<DownTool::BaiduDown>();
    }
    if (sourceId == "baidu.electronic")
    {
        return std::make_unique<DownTool::BaiduDown>(DownTool::BaiduMapType::Electronic);
    }
    if (sourceId == "google.satellite")
    {
        return std::make_unique<DownTool::GoogleDown>();
    }
    if (sourceId == "bing.satellite")
    {
        return std::make_unique<DownTool::BingDown>();
    }
    if (sourceId == "arcgis.satellite")
    {
        return std::make_unique<DownTool::ArcGISDown>();
    }
    return nullptr;
}
