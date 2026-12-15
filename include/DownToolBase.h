#pragma once
#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <fmt/base.h>
#include <GeographicLib/Geodesic.hpp>
#include "DataType.h"
#include "FbxDistanceLod.h"
#include "GeographicPolygon.h"
#include "TerrainFlattenRegion.h"
#include "TileCacheReader.h"
#include "curl/curl.h"

namespace cv
{
	class Mat;
}

namespace DownTool
{
	const std::string xReplace = "{x}";
	const std::string yReplace = "{y}";
	const std::string zReplace = "{z}";
	const std::string serverIndexReplace = "{s}";

	class DownToolBase;
    class FbxTerrainRegionClipper;

	enum class CurlRequestType
	{
		Tile,
		RepairParent
	};

	enum class TileCacheState
	{
		Ready,
		Missing,
		Unavailable,
		Invalid
	};

	struct TileHttpRequest
	{
		std::string url;
		std::vector<std::string> headers;
		std::string proxy;
	};

	struct DownToolProgress
	{
		std::string stage;
		uint64_t completed = 0;
		uint64_t total = 0;
		uint64_t failed = 0;
	};

	using DownToolProgressCallback = std::function<void(const DownToolProgress&)>;
	using DownToolCancellationCallback = std::function<bool()>;

	struct CurlMultiHandle
	{
		DownToolBase* owner = nullptr;
		CurlRequestType requestType = CurlRequestType::Tile;
		Tile tile;
		uint32_t repairTargetZoom = 0;
		std::string url;
		std::filesystem::path filePath;
		std::ofstream fileStream;
		curl_slist* requestHeaders = nullptr;
		std::map<std::string, std::string> responseHeaders;
	};

	class DownToolBase
	{
	protected:

		//以这里为中心点开始下载
		LonLat CenterLonLat;

		//设置负载服务器索引范围
		GetDownServerIndex ServerRange;

		//下载半径，单位米
		double Radius = 0.;

		//下载级别，如果服务器没有提供某个级别的瓦片，下载工具会自动降级下载更低级别的瓦片然后合并成更高等级的瓦片
		uint32_t Zoom = 18;

		//下载URL模板
		std::string UrlTemplate = "";

        //下载请求使用的代理，空字符串表示直连
        std::string Proxy = "";

		//计算得到的左上角和右下角经纬度
		LonLat MinLonLat, MaxLonLat;

		//非空时按与多边形相交的完整 WGS84 目标瓦片下载。
		Wgs84Polygons DownloadPolygonsWgs84;

		//计算得到的左上角和右下角瓦片坐标
		Tile MinTile, MaxTile;

		//最大下载线程数，默认使用硬件并发数
		uint32_t MaxDownQueue = std::thread::hardware_concurrency();

		//多线程下载时使用的CURLM句柄
		CURLM* curlMulti = nullptr;

		CURLSH* share = nullptr;

		//所有下载句柄
		std::map<CURL*, CurlMultiHandle> curlEasyHandles;

		//是否正在下载
		bool bDowning = false;

		//临时文件的缓存路径
		std::string CachePath = "cache";

		//下载完成后的瓦片后处理输出目录，空字符串时默认输出到 CachePath/Google_墨卡托
		std::string PostProcessOutputPath = "";

		//是否在下载完成后自动执行瓦片后处理
		bool PostProcessEnabled = false;

		//是否只生成最高层级后处理瓦片，不生成低层级金字塔和元数据
		bool PostProcessMaxZoomOnlyEnabled = false;

		//是否在下载完成后把请求范围合并成一张大图
		bool PostProcessMergedImageEnabled = false;

		//合并大图的目标最大边分辨率，小于真实范围时不会放大
		uint32_t PostProcessMergedImageResolution = 16384;

		//合并大图输出路径，空字符串时默认输出到 GetPostProcessRootPath()/merged.png
		std::string PostProcessMergedImageOutputPath = "";

		//是否在下载完成后生成 FBX 贴图和网格
		bool PostProcessFbxEnabled = false;

		//FBX 贴图目标边长，必须是 2 的次幂，最大 16384
		uint32_t FbxTextureSize = 4096;

        //FBX 贴图输出格式，支持 png 或 jpg
        std::string FbxTextureFormat = "png";

		//FBX 模型、贴图和清单的同级输出根路径，空字符串时默认输出到
		//GetPostProcessRootPath()
		std::string FbxOutputPath = "";

		//FBX 网格形态
		FbxPlanetShape FbxShape = FbxPlanetShape::Plane;

		//球面网格细分数
		uint32_t FbxMeshSubdivision = 64;

		//启用后，FBX 网格按高程采样结果生成相对地形起伏
		bool FbxTerrainHeightEnabled = false;

		//FBX 高程零面，单位米
		double FbxElevationReferenceMeters = 0.;

		//FBX 高程采样间距，单位米
		double FbxTerrainSampleRateMeters = 30.;
        uint32_t FbxTerrainMaximumTriangles = 0;

		//输入 WGS84 经纬度，返回相对同一垂直基准的高程米数
		std::function<std::optional<double>(const LonLat&)> FbxElevationSampler;

		//远距离贴图降级参数
		std::vector<FbxTextureDistanceOffset> FbxTextureDistanceOffsets;
        FbxDistanceLod fbxDistanceLod_;
        bool fbxPerTile_ = false;
        Wgs84Polygons fbxExcludedPolygonsWgs84_;
        std::vector<TerrainFlattenRegion> fbxFlattenRegions_;
        std::unique_ptr<FbxTerrainRegionClipper> fbxDownloadClipper_;

		//瓦片像素大小
		uint32_t TileSize = 256;

		//停止下载的标志，设置为true后，正在下载的线程会尽快停止下载
		std::atomic_bool bStop = false;

		//确定完成下载的数量
		std::int32_t DowningCount = 0;

		std::uint32_t TotalDownCount = 0;

		DownToolProgressCallback ProgressCallback;

		DownToolCancellationCallback CancellationRequestedCallback;

        std::string downloadStage_ = "下载瓦片";
        std::string downloadError_;
        // 本次下载按原因统计的请求失败次数，例如 "HTTP 403"；结束时写进日志和错误提示。
        std::map<std::string, uint32_t> requestFailureCounts_;
        // 本次下载遇到的瓦片级问题条数，只在下载线程读写。
        uint32_t tileIssueCount_ = 0;
        TileCacheReader tileCacheReader_;
        bool corruptTileFilesDetected_ = false;
        bool ReportCorruptTileFiles();

        // 记一条瓦片级问题，返回是否还应逐条写日志；大范围失败时只记前面一部分。
        [[nodiscard]] bool ShouldLogTileIssue();

        // 按次数从多到少列出请求失败原因，例如 "HTTP 403 ×120，Timeout was reached (curl 28) ×3"。
        [[nodiscard]] std::string FormatRequestFailureSummary() const;

        [[nodiscard]] bool IsStopRequested() const;

		void ReportProgress(std::string_view stage, uint64_t completed,
			uint64_t total, uint64_t failed = 0) const;

		void WaitDown();

        void DownloadTileBatch(const std::vector<Tile>& tiles);
        void RetryFailedTiles(std::vector<Tile>& failedTiles);
        bool WaitForDownloadRetry(uint32_t retryRound) const;

        void BuildTargetTiles(std::vector<Tile>& targetTiles);

		void BuildRequestedTiles(std::vector<Tile>& targetTiles) const;

        [[nodiscard]] std::vector<TileRange> BuildCandidateTileRanges(uint32_t zoom) const;

		[[nodiscard]] bool TargetTileIntersectsDownloadRange(const Tile& tile) const;

		virtual std::filesystem::path GetTileFilePath(const Tile& tile) const;

		std::filesystem::path GetFallbackTileFilePath(const Tile& tile) const;

		std::filesystem::path GetPostProcessRootPath() const;

		std::filesystem::path GetPostProcessTileFilePath(const Tile& tile) const;

		std::filesystem::path GetPostProcessMergedImagePath() const;

		std::filesystem::path GetFbxRootPath() const;

		TileCacheState GetTileCacheState(const Tile& tile, bool includeFallbackTiles) const;

		std::vector<Tile> ScanCacheAndCollectPendingTiles(
			const std::vector<Tile>& targetTiles,
			const std::string& phaseName,
			bool updateProgress,
			bool includeFallbackTiles);

		bool QueueTileDownload(
			const Tile& tile,
			const std::filesystem::path& tilePath,
			CurlRequestType requestType,
			uint32_t repairTargetZoom);

		bool RepairTileFromLowerZoom(const Tile& tile, const std::filesystem::path& tilePath);

		bool RepairTileFromLowerZoom(
			const Tile& tile,
			const std::filesystem::path& tilePath,
			uint32_t startParentZoom);

		bool RepairTilesFromParent(const Tile& parentTile, uint32_t targetZoom);

		bool IsTileDownloading(const Tile& tile) const;

		bool IsCoveredByPendingLowerZoomRepair(const Tile& tile) const;

		void RunPostProcess();
        bool PrepareFbxDownloadRange();

		bool GeneratePostProcessMaxZoomTiles(const std::vector<Tile>& targetTiles);

		void GeneratePostProcessLowerZoomTiles(std::vector<Tile> currentLevelTiles);

		uint32_t SelectPostProcessMergedImageSampleZoom() const;

		void BuildRequestedTilesAtZoom(uint32_t zoom, std::vector<Tile>& targetTiles) const;

		bool GeneratePostProcessTilesAtZoom(
			const std::vector<Tile>& targetTiles,
			uint32_t sourceZoom,
			const std::string& phaseName) const;

		bool GeneratePostProcessMergedImage(bool postProcessTilesAvailable) const;

		bool GeneratePostProcessFbx(bool postProcessTilesAvailable) const;

        struct FbxTileLayout;
        bool GenerateFbxMeshes(FbxTileLayout& layout) const;
        bool GenerateFbxTextures(const FbxTileLayout& layout) const;

		cv::Mat ReadPostProcessMaxZoomTile(const Tile& targetTile) const;

		cv::Mat ReadPostProcessTileRegion(
			const Tile& targetTile,
			int outputWidth,
			int outputHeight) const;

		cv::Mat ReadPostProcessTileRegion(
			const Tile& targetTile,
			uint32_t sourceZoom,
			int outputWidth,
			int outputHeight) const;

		bool WritePostProcessTileFromSourceZoom(
			const Tile& targetTile,
			const std::filesystem::path& outputPath,
			uint32_t sourceZoom) const;

		virtual bool WritePostProcessMaxZoomTile(
			const Tile& targetTile, const std::filesystem::path& outputPath) const;

		bool WritePostProcessMetadata() const;

		virtual bool CanCopyPostProcessTileDirectly() const { return !IsTileOffset(); }

		virtual LonLat ConvertTargetLonLatToSourceLonLat(const LonLat& lonLat) const
		{
			return lonLat;
		}

		virtual LonLat ConvertSourceLonLatToTargetLonLat(const LonLat& lonLat) const
		{
			return lonLat;
		}

		virtual std::filesystem::path GetPostProcessSourceTileFilePath(
			const Tile& tile) const;

		virtual bool TryGetLonLatForTilePixel(
			const Tile& tile, double pixelX, double pixelY, LonLat& lonLat) const
		{
			(void)tile;
			(void)pixelX;
			(void)pixelY;
			(void)lonLat;
			return false;
		}

		virtual bool TryGetTilePixelForLonLat(
			const LonLat& lonLat,
			uint32_t zoom,
			Tile& tile,
			double& pixelX,
			double& pixelY) const
		{
			(void)lonLat;
			(void)zoom;
			(void)tile;
			(void)pixelX;
			(void)pixelY;
			return false;
		}

		virtual bool TryGetSourceTilePixelForLonLat(
			const LonLat& lonLat,
			uint32_t zoom,
			Tile& tile,
			double& pixelX,
			double& pixelY) const
		{
			return TryGetTilePixelForLonLat(lonLat, zoom, tile, pixelX, pixelY);
		}

		virtual bool TryGetSourceLonLatForTilePixel(
			const Tile& tile, double pixelX, double pixelY, LonLat& lonLat) const
		{
			return TryGetLonLatForTilePixel(tile, pixelX, pixelY, lonLat);
		}

		virtual bool IsUnavailableTileFile(
			const std::filesystem::path& tilePath, const Tile& tile) const { return false; }

		virtual bool IsUnavailableTileResponseHeader(
			const std::map<std::string, std::string>& responseHeaders,
			const Tile& tile) const
		{
			(void)responseHeaders;
			(void)tile;
			return false;
		}

		virtual std::vector<std::string> GetRequestHeaders(const Tile& tile) const
		{
			(void)tile;
			return {};
		}

		virtual uint32_t GetMinFallbackZoom() const { return 0; }

		//std::map<std::string, int32_t> downTileCount;

	public:

        DownToolBase();
		virtual ~DownToolBase();

		//开始下载，做一些准备工作
		virtual void StartDown();

        const std::string& GetDownloadError() const
        {
            return downloadError_;
        }

        void DownloadTile(int32_t x, int32_t y);

		//对于经过了坐标偏移的瓦片来说，我们就可能会需要下载很多个瓦片了，比如火星偏移过的瓦片一般一个瓦片需要下载4个，然后再进行合并操作
		virtual bool IsTileOffset() const { return false; }

		//获取经过坐标偏移后的瓦片坐标，返回值是一个瓦片坐标的元组，分别代表了偏移后需要下载的瓦片坐标范围的左上角和右下角瓦片坐标
		virtual TileRange GetOffsetTiles(const Tile& tile) const { return { tile, tile }; }

		//根据瓦片坐标生成下载URL
		virtual std::string MakeUri(const Tile& tile);

		TileHttpRequest BuildTileHttpRequest(const Tile& tile);

		bool IsTileDownloadUnavailable(
			const std::filesystem::path& tilePath,
			const std::map<std::string, std::string>& responseHeaders,
			const Tile& tile) const;

		//计算下载范围
		virtual void CalculateDownRange();

		bool TryProjectToSourceTile(
			const LonLat& lonLat,
			uint32_t zoom,
			Tile& tile,
			double& pixelX,
			double& pixelY) const;

		bool TryUnprojectFromSourceTile(
			const Tile& tile,
			double pixelX,
			double pixelY,
			LonLat& lonLat) const;

		virtual bool TryGetSourceTileMatrixSize(
			uint32_t zoom,
			uint32_t& columnCount,
			uint32_t& rowCount) const;

        GEN_GETSET_FOR(CenterLonLat, Radius, UrlTemplate, Proxy, Zoom, MaxLonLat, MinLonLat, CachePath, MaxDownQueue, MinTile, MaxTile, DowningCount, PostProcessOutputPath, PostProcessEnabled, PostProcessMaxZoomOnlyEnabled, PostProcessMergedImageEnabled, PostProcessMergedImageResolution, PostProcessMergedImageOutputPath, PostProcessFbxEnabled, FbxTextureSize, FbxTextureFormat, FbxOutputPath, FbxShape, FbxMeshSubdivision, FbxTerrainHeightEnabled, FbxElevationReferenceMeters, FbxTerrainSampleRateMeters, FbxTerrainMaximumTriangles, FbxElevationSampler, FbxTextureDistanceOffsets, TileSize, ProgressCallback)

        const FbxDistanceLod& GetFbxDistanceLod() const { return fbxDistanceLod_; }
        void SetFbxDistanceLod(const FbxDistanceLod& value) { fbxDistanceLod_ = value; }
        bool GetFbxPerTile() const { return fbxPerTile_; }
        void SetFbxPerTile(bool value) { fbxPerTile_ = value; }
        const std::vector<TerrainFlattenRegion>& GetFbxFlattenRegions() const
        {
            return fbxFlattenRegions_;
        }
        void SetFbxFlattenRegions(const std::vector<TerrainFlattenRegion>& value)
        {
            fbxFlattenRegions_ = value;
        }
        const Wgs84Polygons& GetFbxExcludedPolygonsWgs84() const
        {
            return fbxExcludedPolygonsWgs84_;
        }
        void SetFbxExcludedPolygonsWgs84(const Wgs84Polygons& value);

		const Wgs84Polygons& GetDownloadPolygonsWgs84() const
		{
			return DownloadPolygonsWgs84;
		}

		void SetDownloadPolygonsWgs84(const Wgs84Polygons& polygons)
		{
			DownloadPolygonsWgs84 = polygons;
		}

		const DownToolCancellationCallback& GetCancellationRequestedCallback()
		{
			return CancellationRequestedCallback;
		}

		void SetCancellationRequestedCallback(
			const DownToolCancellationCallback& cancellationRequestedCallback)
		{
			CancellationRequestedCallback = cancellationRequestedCallback;
		}
		
			//停止下载，正在下载的线程会尽快停止下载
		void StopDown()
		{
			bStop = true;
		}
	};
}
