# CMakeList.txt: DomDownTool 的 CMake 项目，在此处包括源代码并定义
# 项目特定的逻辑。
#
cmake_minimum_required (VERSION 3.24)

# 静态链接 MSVC 运行库，避免部署时依赖 VC++ Redistributable。
set(CMAKE_MSVC_RUNTIME_LIBRARY
    "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    CACHE STRING "MSVC runtime library" FORCE)

option(IS_AUTODOWNLOAD_VCPKG "是否自动下载vcpkg，并配置vcpkg为工具链" ON)
option(DOMDOWNTOOL_BUILD_PREVIEW "是否构建 SkiaUI 瓦块预览工具" ON)

list(APPEND VCPKG_OVERLAY_PORTS
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/vcpkg-overlays")
list(REMOVE_DUPLICATES VCPKG_OVERLAY_PORTS)

IF(IS_AUTODOWNLOAD_VCPKG)
    set(Vcpkg_DownloadPath ${CMAKE_CURRENT_SOURCE_DIR}/../out/vcpkg)
    #初始化vcpkg
    IF(IS_DIRECTORY ${Vcpkg_DownloadPath})
        IF(WIN32)
            set(VCPKG_EXECUTABLE ${Vcpkg_DownloadPath}/vcpkg.exe)
        ELSE()
            set(VCPKG_EXECUTABLE ${Vcpkg_DownloadPath}/vcpkg)
        ENDIF ()
        IF(EXISTS ${VCPKG_EXECUTABLE})
            message("vcpkg已经存在，不需要再次下载")
        ELSE()
            message("下载vcpkg中2...")
            IF(WIN32)
                execute_process(COMMAND ${Vcpkg_DownloadPath}/bootstrap-vcpkg.bat)
            ELSE()
                execute_process(COMMAND ${Vcpkg_DownloadPath}/bootstrap-vcpkg.sh)
            ENDIF()
        ENDIF()
    ELSE()
        message("下载vcpkg中...")
        execute_process(COMMAND git clone https://github.com/menghuijinxi/vcpkg.git ${Vcpkg_DownloadPath})
        IF(WIN32)
        	execute_process(COMMAND ${Vcpkg_DownloadPath}/bootstrap-vcpkg.bat)
        ELSE()
    	    execute_process(COMMAND ${Vcpkg_DownloadPath}/bootstrap-vcpkg.sh)
        ENDIF()
    ENDIF()

    set(CMAKE_TOOLCHAIN_FILE ${Vcpkg_DownloadPath}/scripts/buildsystems/vcpkg.cmake)
ENDIF ()

# 如果支持，请为 MSVC 编译器启用热重载。
if (POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<IF:$<AND:$<C_COMPILER_ID:MSVC>,$<CXX_COMPILER_ID:MSVC>>,$<$<CONFIG:Debug,RelWithDebInfo>:EditAndContinue>,$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>>")
endif()

IF(WIN32)
    # 必须在add_library ， add_executable 前设置，否则无效。让脚本的字符串使用utf8格式编译
    add_compile_options(/utf-8)
    #设置msvc的c++标准，不添加编译器会无法识别__cplusplus
    add_compile_options("$<$<CXX_COMPILER_ID:MSVC>:/Zc:__cplusplus>")
ENDIF()

project ("DomDownTool" VERSION 1.3.2.0)

function(domdowntool_configure_msvc_ninja_dependencies)
    if(NOT MSVC OR NOT CMAKE_GENERATOR MATCHES "^Ninja")
        return()
    endif()

    set(probe_directory "${CMAKE_BINARY_DIR}/CMakeFiles/DomDownToolShowIncludes")
    file(MAKE_DIRECTORY "${probe_directory}")
    file(WRITE "${probe_directory}/dependency.h" "\n")
    file(WRITE "${probe_directory}/main.c"
        "#include \"dependency.h\"\nint main(void) { return 0; }\n")
    execute_process(
        COMMAND "${CMAKE_CXX_COMPILER}" /nologo /showIncludes /c main.c
        WORKING_DIRECTORY "${probe_directory}"
        OUTPUT_VARIABLE compiler_output
        ERROR_VARIABLE compiler_error
        RESULT_VARIABLE compiler_result
        ENCODING UTF-8)
    if(NOT compiler_result EQUAL 0 OR
       NOT compiler_output MATCHES
           "(^|\n)([^:\n][^:\n]+:[^:\n]*[^: \n][^: \n]:?[ \t]+)([A-Za-z]:\\\\|\\./|\\.\\\\|/)")
        message(FATAL_ERROR
            "Failed to detect the MSVC /showIncludes prefix: ${compiler_error}")
    endif()

    set(CMAKE_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_2}" PARENT_SCOPE)
    set(CMAKE_C_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_2}" PARENT_SCOPE)
    set(CMAKE_CXX_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_2}" PARENT_SCOPE)
endfunction()

domdowntool_configure_msvc_ninja_dependencies()

if(MSVC)
    # 混合工具链环境中，CMake 可能误用 PATH 里的 GNU ar/ld。
    get_filename_component(DOMDOWNTOOL_MSVC_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    set(DOMDOWNTOOL_MSVC_LIBRARIAN "${DOMDOWNTOOL_MSVC_BIN_DIR}/lib.exe")
    set(DOMDOWNTOOL_MSVC_LINKER "${DOMDOWNTOOL_MSVC_BIN_DIR}/link.exe")
    if(EXISTS "${DOMDOWNTOOL_MSVC_LIBRARIAN}")
        set(CMAKE_AR "${DOMDOWNTOOL_MSVC_LIBRARIAN}")
    endif()
    if(EXISTS "${DOMDOWNTOOL_MSVC_LINKER}")
        set(CMAKE_LINKER "${DOMDOWNTOOL_MSVC_LINKER}")
    endif()
endif()

find_package(nlohmann_json CONFIG REQUIRED)
find_package(LibXml2 REQUIRED)

if(MSVC AND MSVC_VERSION GREATER_EQUAL 1950)
    # GeographicLib 和 Shapelib 的版本脚本还未适配 VS18 的 19.5x 编译器版本号。
    set(DOMDOWNTOOL_MSVC_TOOLSET_VERSION ${MSVC_TOOLSET_VERSION})
    set(MSVC_TOOLSET_VERSION 145)
endif()
find_package(GeographicLib CONFIG REQUIRED)
find_package(shapelib CONFIG REQUIRED)
if(DEFINED DOMDOWNTOOL_MSVC_TOOLSET_VERSION)
    set(MSVC_TOOLSET_VERSION ${DOMDOWNTOOL_MSVC_TOOLSET_VERSION})
endif()

find_package(fmt CONFIG REQUIRED)
find_package(CURL REQUIRED)
find_package(OpenCV REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(assimp CONFIG REQUIRED)
find_package(polyclipping CONFIG REQUIRED)
find_package(Ktx CONFIG REQUIRED)
find_package(Protobuf CONFIG REQUIRED)
find_package(TIFF REQUIRED)
find_package(ZLIB REQUIRED)

set(DOMDOWNTOOL_LIBRARIES
    nlohmann_json::nlohmann_json
    LibXml2::LibXml2
    ${GeographicLib_LIBRARIES}
    fmt::fmt-header-only
    CURL::libcurl
    ${OpenCV_LIBS}
    OpenSSL::Crypto
    assimp::assimp
    polyclipping::polyclipping
    KTX::ktx
    protobuf::libprotobuf
    TIFF::TIFF
    ZLIB::ZLIB
    shapelib::shp)

file(GLOB DOMDOWNTOOL_CORE_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
list(REMOVE_ITEM DOMDOWNTOOL_CORE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/amap_gis_main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview_main.cpp)

add_library(DomDownToolCore STATIC ${DOMDOWNTOOL_CORE_SOURCES})
target_sources(DomDownToolCore PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/MapViewport.cpp)
protobuf_generate(
    TARGET DomDownToolCore
    LANGUAGE cpp
    PROTOS ${CMAKE_CURRENT_SOURCE_DIR}/proto/amap_vector_tile.proto
    APPEND_PATH
    PROTOC_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_include_directories(DomDownToolCore PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/CDT/include
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>)
target_link_libraries(DomDownToolCore PUBLIC ${DOMDOWNTOOL_LIBRARIES})
if(WIN32)
  find_package(unofficial-skia CONFIG REQUIRED)
  target_sources(DomDownToolCore PRIVATE src/map/LabelText.cpp src/map/LineLabel.cpp
                 src/map/PointLabel.cpp src/map/PointSymbol.cpp)
  target_link_libraries(DomDownToolCore PRIVATE winhttp unofficial::skia::skia)
endif()

# 将源代码添加到此项目的可执行文件。
add_executable(DomDownTool ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)
target_link_libraries(DomDownTool PRIVATE DomDownToolCore)

add_executable(AmapGisDownload ${CMAKE_CURRENT_SOURCE_DIR}/src/amap_gis_main.cpp src/cli/gis_style.cpp)
target_link_libraries(AmapGisDownload PRIVATE DomDownToolCore)

add_executable(SceneSatellite src/cli/scene_satellite.cpp src/cli/scene_gis.cpp
    src/cli/gis_style.cpp src/cli/scene_layers.cpp src/cli/scene_output.cpp src/cli/scene_raster.cpp)
target_link_libraries(SceneSatellite PRIVATE DomDownToolCore)
target_compile_features(SceneSatellite PRIVATE cxx_std_20)

if (CMAKE_VERSION VERSION_GREATER 3.12)
  set_property(TARGET DomDownToolCore PROPERTY CXX_STANDARD 20)
  set_property(TARGET DomDownTool PROPERTY CXX_STANDARD 20)
  set_property(TARGET AmapGisDownload PROPERTY CXX_STANDARD 20)
endif()

if(MSVC)
  target_compile_definitions(DomDownToolCore PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
  target_compile_definitions(DomDownTool PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_compile_definitions(AmapGisDownload PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_compile_options(DomDownTool PRIVATE /EHsc)
endif()

if(DOMDOWNTOOL_BUILD_PREVIEW)
  include(FetchContent)

  set(WEBVIEW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
  set(WEBVIEW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(WEBVIEW_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
  set(WEBVIEW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(WEBVIEW_ENABLE_CHECKS OFF CACHE BOOL "" FORCE)
  set(WEBVIEW_USE_STATIC_MSVC_RUNTIME ON CACHE BOOL "" FORCE)

  FetchContent_Declare(
    webview
    GIT_REPOSITORY https://github.com/webview/webview
    GIT_TAG 0.12.0)
  FetchContent_MakeAvailable(webview)
endif()

if(DOMDOWNTOOL_BUILD_PREVIEW)
  if(NOT WIN32)
    message(FATAL_ERROR "DomDownToolPreview 当前仅支持 Windows")
  endif()

  find_package(SkiaUI CONFIG REQUIRED)
  configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/PreviewVersion.rc.in
    ${CMAKE_CURRENT_BINARY_DIR}/PreviewVersion.rc
    @ONLY)
  add_executable(DomDownToolPreview WIN32
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/PreviewResources.rc
    ${CMAKE_CURRENT_BINARY_DIR}/PreviewVersion.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview_main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/AmapPlaceSearch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/AmapWebViewSearch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/Dx12GisRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/Dx12FbxRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportComposer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/GitHubUpdate.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportDistanceLodUi.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportGroupedExport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportImageComposer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportTaskManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportTaskRecovery.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/FbxPreviewRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/GuiStandardStreams.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/GisOverlayRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/GisMeshBuilder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/MapRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/PreviewController.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/PreviewRangeEditor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/PreviewSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/SearchTrace.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/SkiaImageCodecs.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/TianDiTuMultidateWebViewSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/TileDownloadQueue.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/TileImageCache.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/WaybackCatalog.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/WaybackPreview.cpp)
  set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/PreviewResources.rc
    APPEND PROPERTY OBJECT_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/preview/index.html
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/preview/GitHubUpdate.ps1
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/preview/DomDownTool.ico)
  set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/src/preview_main.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS DOMDOWNTOOL_PREVIEW_VERSION=L"${PROJECT_VERSION}")
  target_link_libraries(DomDownToolPreview PRIVATE
    DomDownToolCore
    SkiaUI::SkuiWin32Dx12
    webview::core
    comctl32
    ole32
    shell32
    imm32
    dbghelp
    d3d12
    d3dcompiler)
  target_compile_definitions(DomDownToolPreview PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN)
  set_property(TARGET DomDownToolPreview PROPERTY CXX_STANDARD 23)
  set_property(TARGET DomDownToolPreview PROPERTY CXX_STANDARD_REQUIRED ON)
  if(MSVC)
    target_compile_options(DomDownToolPreview PRIVATE /EHsc /permissive-)
  endif()
endif()

# KTX 静态库也需要随发行文件保留其第三方许可证。
if(EXISTS "${Ktx_DIR}/copyright")
  foreach(target_name DomDownTool AmapGisDownload SceneSatellite DomDownToolPreview)
    if(TARGET ${target_name})
      add_custom_command(TARGET ${target_name} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory
          "$<TARGET_FILE_DIR:${target_name}>/licenses/ktx"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${Ktx_DIR}/copyright"
          "$<TARGET_FILE_DIR:${target_name}>/licenses/ktx/copyright"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${Ktx_DIR}/LICENSES"
          "$<TARGET_FILE_DIR:${target_name}>/licenses/ktx/LICENSES"
        VERBATIM)
    endif()
  endforeach()
endif()

if(EXISTS "${polyclipping_DIR}/copyright")
  foreach(target_name IN ITEMS DomDownTool AmapGisDownload SceneSatellite DomDownToolPreview)
    if(TARGET ${target_name})
      add_custom_command(TARGET ${target_name} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory
          "$<TARGET_FILE_DIR:${target_name}>/licenses/polyclipping"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${polyclipping_DIR}/copyright"
          "$<TARGET_FILE_DIR:${target_name}>/licenses/polyclipping/copyright"
        VERBATIM)
    endif()
  endforeach()
endif()

if(EXISTS "${shapelib_DIR}/copyright")
  foreach(target_name IN ITEMS DomDownTool AmapGisDownload SceneSatellite DomDownToolPreview)
    if(TARGET ${target_name})
      add_custom_command(TARGET ${target_name} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory
          "$<TARGET_FILE_DIR:${target_name}>/licenses/shapelib"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${shapelib_DIR}/copyright"
          "$<TARGET_FILE_DIR:${target_name}>/licenses/shapelib/copyright"
        VERBATIM)
    endif()
  endforeach()
endif()

enable_testing()

if(MSVC)
  get_filename_component(
    DOMDOWNTOOL_MSVC_TOOL_DIRECTORY "${CMAKE_LINKER}" DIRECTORY)
  set(DOMDOWNTOOL_DUMPBIN
      "${DOMDOWNTOOL_MSVC_TOOL_DIRECTORY}/dumpbin.exe")
  if(EXISTS "${DOMDOWNTOOL_DUMPBIN}")
    function(add_static_msvc_runtime_test target_name)
      add_test(
        NAME ${target_name}StaticMsvcRuntimeTest
        COMMAND "${CMAKE_COMMAND}"
          "-DDOMDOWNTOOL_DUMPBIN=${DOMDOWNTOOL_DUMPBIN}"
          "-DDOMDOWNTOOL_BINARY=$<TARGET_FILE:${target_name}>"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckStaticMsvcRuntime.cmake")
    endfunction()

    add_static_msvc_runtime_test(DomDownTool)
    add_static_msvc_runtime_test(AmapGisDownload)
    add_static_msvc_runtime_test(SceneSatellite)
    if(DOMDOWNTOOL_BUILD_PREVIEW)
      add_static_msvc_runtime_test(DomDownToolPreview)
    endif()
  endif()
endif()

add_test(NAME SatelliteDownloadHelpTest COMMAND DomDownTool --help)
add_test(NAME SatelliteDownloadDryRunTest
    COMMAND DomDownTool --provider baidu --lon 116.74 --lat 39.95
        --radius 20000 --zoom 16 --merged-format jpg --dry-run)
add_test(NAME SatelliteDownloadInvalidProviderTest
    COMMAND DomDownTool --provider ocean)
add_test(NAME SatelliteDownloadInvalidMapTypeTest
    COMMAND DomDownTool --provider baidu --map-type road-network)
add_test(NAME TencentElectronicDownloadDryRunTest
    COMMAND DomDownTool --provider tencent --map-type electronic --dry-run)
add_test(NAME BaiduElectronicDownloadDryRunTest
    COMMAND DomDownTool --provider baidu --map-type electronic --dry-run)
add_test(NAME SatelliteDownloadUnsupportedElectronicTest
    COMMAND DomDownTool --provider bing --map-type electronic --dry-run)
add_test(NAME SatelliteDownloadInvalidMergedFormatTest
    COMMAND DomDownTool --merged-format bmp)
set_tests_properties(
    SatelliteDownloadInvalidProviderTest
    SatelliteDownloadInvalidMapTypeTest
    SatelliteDownloadUnsupportedElectronicTest
    SatelliteDownloadInvalidMergedFormatTest
    PROPERTIES WILL_FAIL TRUE)

add_test(NAME SceneSatelliteHelp COMMAND SceneSatellite --help)
add_test(NAME SceneSatelliteOrigin COMMAND SceneSatellite --center-lon 116.4 --center-lat 39.9 --locate)
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME SceneSatelliteNativeCrop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/scene_satellite_cli.py $<TARGET_FILE:SceneSatellite>)
endif()
add_test(NAME AmapGisDownloadHelpTest COMMAND AmapGisDownload --help)
add_test(NAME AmapGisDownloadInvalidTypeTest COMMAND AmapGisDownload --types ocean)
add_test(NAME AmapGisDownloadInvalidConcurrencyTest
    COMMAND AmapGisDownload --concurrency invalid)
add_test(NAME AmapGisDownloadInvalidMergedFormatTest
    COMMAND AmapGisDownload --merged-format bmp)
add_test(NAME AmapGisDownloadInvalidSourceTest COMMAND AmapGisDownload --source unknown)
set_tests_properties(AmapGisDownloadInvalidTypeTest PROPERTIES WILL_FAIL TRUE)
set_tests_properties(AmapGisDownloadInvalidConcurrencyTest PROPERTIES WILL_FAIL TRUE)
set_tests_properties(AmapGisDownloadInvalidMergedFormatTest PROPERTIES WILL_FAIL TRUE)
set_tests_properties(AmapGisDownloadInvalidSourceTest PROPERTIES WILL_FAIL TRUE)

function(add_domdown_test target_name)
  add_executable(${target_name} ${ARGN})
  target_link_libraries(${target_name} PRIVATE DomDownToolCore)
  target_compile_definitions(${target_name} PRIVATE
    DOMDOWNTOOL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  if (CMAKE_VERSION VERSION_GREATER 3.12)
    set_property(TARGET ${target_name} PROPERTY CXX_STANDARD 20)
  endif()
  if(MSVC)
    target_compile_definitions(${target_name} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  endif()
  add_test(NAME ${target_name} COMMAND ${target_name})
endfunction()

add_domdown_test(PostProcessPyramidTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/PostProcessPyramidTest.cpp)
add_domdown_test(PostProcessMergedImageTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/PostProcessMergedImageTest.cpp)
add_domdown_test(PostProcessFbxTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/PostProcessFbxTest.cpp)
add_domdown_test(SphereFbxCoordinatesTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/SphereFbxCoordinatesTest.cpp)
add_domdown_test(FbxTerrainRegionClipperTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/FbxTerrainRegionClipperTest.cpp)
add_domdown_test(FbxDistanceLodTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/FbxDistanceLodTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportDistanceLodUi.cpp)
add_domdown_test(FbxTerrainTriangulatorTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/FbxTerrainTriangulatorTest.cpp)
add_domdown_test(CopernicusDemTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/CopernicusDemTest.cpp)
add_domdown_test(CesiumExportTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/CesiumExportTest.cpp)
add_domdown_test(GeoTiffExporterTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/GeoTiffExporterTest.cpp)
add_domdown_test(BaiduProjectionTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/BaiduProjectionTest.cpp)
add_domdown_test(TileProviderUrlTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/TileProviderUrlTest.cpp)
add_domdown_test(WaybackTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/WaybackTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/WaybackCatalog.cpp)
add_domdown_test(TianDiTuDownloadTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/TianDiTuDownloadTest.cpp)
add_domdown_test(TianDiTuMultidateDownloadTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/TianDiTuMultidateDownloadTest.cpp)
add_test(NAME TianDiTuMultidateEmptyHistoryTest
    COMMAND TianDiTuMultidateDownloadTest --empty-history)
add_domdown_test(RealDataIntegrationTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/RealDataIntegrationTest.cpp)
add_domdown_test(RealDataFbxIntegrationTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/RealDataFbxIntegrationTest.cpp)
add_domdown_test(AmapVectorGeoJsonTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/AmapVectorGeoJsonTest.cpp)
add_domdown_test(TencentVectorTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/TencentVectorTest.cpp)
add_domdown_test(BaiduVectorTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/BaiduVectorTest.cpp)
add_domdown_test(AmapVectorShapefileTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/AmapVectorShapefileTest.cpp)
add_domdown_test(Wgs84ShapefileReaderTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/Wgs84ShapefileReaderTest.cpp)
add_domdown_test(AmapBuildingChunkTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/AmapBuildingChunkTest.cpp)
add_domdown_test(MapViewportTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/MapViewportTest.cpp)
add_domdown_test(AmapPlaceSearchTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/AmapPlaceSearchTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/AmapPlaceSearch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/SearchTrace.cpp)
add_domdown_test(KmlDownloadRangeTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/KmlDownloadRangeTest.cpp)
add_domdown_test(DownloadRegionTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/DownloadRegionTest.cpp)
add_domdown_test(GisSpatialFilterTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/GisSpatialFilterTest.cpp)
add_domdown_test(GisSpatialIndexTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/GisSpatialIndexTest.cpp)
add_domdown_test(AdministrativeLabelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/AdministrativeLabelTest.cpp)
add_domdown_test(GisMergedImageScaleTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/GisMergedImageScaleTest.cpp)
if(WIN32)
  add_domdown_test(LineLabelRenderTest
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/LineLabelRenderTest.cpp)
endif()

if(DOMDOWNTOOL_BUILD_PREVIEW)
  get_target_property(DOMDOWNTOOL_PREVIEW_TEST_SOURCES DomDownToolPreview SOURCES)
  list(FILTER DOMDOWNTOOL_PREVIEW_TEST_SOURCES INCLUDE REGEX "/src/preview/.*\\.cpp$")
  list(FILTER DOMDOWNTOOL_PREVIEW_TEST_SOURCES EXCLUDE
    REGEX "/(AmapWebViewSearch|TianDiTuMultidateWebViewSession)\\.cpp$")
  get_target_property(DOMDOWNTOOL_PREVIEW_TEST_LIBRARIES DomDownToolPreview LINK_LIBRARIES)
  add_executable(PreviewRangeEditorTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/PreviewRangeEditorTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/PreviewOfflineWebView.cpp
    ${DOMDOWNTOOL_PREVIEW_TEST_SOURCES})
  target_link_libraries(PreviewRangeEditorTest PRIVATE ${DOMDOWNTOOL_PREVIEW_TEST_LIBRARIES})
  target_compile_definitions(PreviewRangeEditorTest PRIVATE
    DOMDOWNTOOL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" NOMINMAX WIN32_LEAN_AND_MEAN)
  set_property(TARGET PreviewRangeEditorTest PROPERTY CXX_STANDARD 23)
  set_property(TARGET PreviewRangeEditorTest PROPERTY CXX_STANDARD_REQUIRED ON)
  if(MSVC)
    target_compile_options(PreviewRangeEditorTest PRIVATE /EHsc /permissive-)
  endif()
  add_test(NAME PreviewRangeEditorTest COMMAND PreviewRangeEditorTest)
  add_test(NAME GitHubUpdateTest COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/GitHubUpdateTest.ps1" "$<TARGET_FILE:DomDownToolPreview>")

  add_executable(TileDownloadQueueTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/TileDownloadQueueTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/SkiaImageCodecs.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/TileDownloadQueue.cpp)
  target_link_libraries(TileDownloadQueueTest PRIVATE
    DomDownToolCore
    SkiaUI::SkuiWin32Dx12)
  target_compile_definitions(TileDownloadQueueTest PRIVATE
    DOMDOWNTOOL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    NOMINMAX
    WIN32_LEAN_AND_MEAN)
  set_property(TARGET TileDownloadQueueTest PROPERTY CXX_STANDARD 23)
  set_property(TARGET TileDownloadQueueTest PROPERTY CXX_STANDARD_REQUIRED ON)
  if(MSVC)
    target_compile_options(TileDownloadQueueTest PRIVATE /EHsc /permissive-)
  endif()
  add_test(NAME TileDownloadQueueTest COMMAND TileDownloadQueueTest)

  add_executable(PreviewSessionTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/PreviewSessionTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/PreviewSession.cpp)
  target_link_libraries(PreviewSessionTest PRIVATE DomDownToolCore)
  target_compile_definitions(PreviewSessionTest PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  set_property(TARGET PreviewSessionTest PROPERTY CXX_STANDARD 23)
  set_property(TARGET PreviewSessionTest PROPERTY CXX_STANDARD_REQUIRED ON)
  if(MSVC)
    target_compile_options(PreviewSessionTest PRIVATE /EHsc /permissive-)
  endif()
  add_test(NAME PreviewSessionTest COMMAND PreviewSessionTest)
  add_test(NAME PreviewHttpsTileIntegrationTest COMMAND TileDownloadQueueTest --https-tiles)

  add_executable(GisOverlayRendererTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/GisOverlayRendererTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/Dx12GisRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/GisOverlayRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/GisMeshBuilder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/SearchTrace.cpp)
  target_link_libraries(GisOverlayRendererTest PRIVATE
    DomDownToolCore
    SkiaUI::SkuiWin32Dx12
    d3d12
    d3dcompiler)
  target_compile_definitions(GisOverlayRendererTest PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN)
  set_property(TARGET GisOverlayRendererTest PROPERTY CXX_STANDARD 23)
  set_property(TARGET GisOverlayRendererTest PROPERTY CXX_STANDARD_REQUIRED ON)
  if(MSVC)
    target_compile_options(GisOverlayRendererTest PRIVATE /EHsc /permissive-)
  endif()
  add_test(NAME GisOverlayRendererTest COMMAND GisOverlayRendererTest)

  add_executable(GisMeshBuilderTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/GisMeshBuilderTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/GisMeshBuilder.cpp)
  target_link_libraries(GisMeshBuilderTest PRIVATE DomDownToolCore)
  target_compile_definitions(GisMeshBuilderTest PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  set_property(TARGET GisMeshBuilderTest PROPERTY CXX_STANDARD 23)
  set_property(TARGET GisMeshBuilderTest PROPERTY CXX_STANDARD_REQUIRED ON)
  if(MSVC)
    target_compile_options(GisMeshBuilderTest PRIVATE /EHsc /permissive-)
  endif()
  add_test(NAME GisMeshBuilderTest COMMAND GisMeshBuilderTest)

  add_executable(PreviewSearchUiTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/PreviewSearchUiTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportDistanceLodUi.cpp)
  target_link_libraries(PreviewSearchUiTest PRIVATE
    DomDownToolCore
    SkiaUI::SkuiWin32Dx12)
  target_compile_definitions(PreviewSearchUiTest PRIVATE
    DOMDOWNTOOL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    NOMINMAX
    WIN32_LEAN_AND_MEAN)
  set_property(TARGET PreviewSearchUiTest PROPERTY CXX_STANDARD 23)
  set_property(TARGET PreviewSearchUiTest PROPERTY CXX_STANDARD_REQUIRED ON)
  if(MSVC)
    target_compile_options(PreviewSearchUiTest PRIVATE /EHsc /permissive-)
  endif()
  add_test(NAME PreviewSearchUiTest COMMAND PreviewSearchUiTest)

  add_executable(FbxPreviewRendererTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/FbxPreviewRendererTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/Dx12FbxRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/FbxPreviewRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/SkiaImageCodecs.cpp)
  target_link_libraries(FbxPreviewRendererTest PRIVATE
    DomDownToolCore
    SkiaUI::SkuiWin32Dx12
    d3d12
    d3dcompiler)
  target_compile_definitions(FbxPreviewRendererTest PRIVATE
    DOMDOWNTOOL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    NOMINMAX
    WIN32_LEAN_AND_MEAN)
  set_property(TARGET FbxPreviewRendererTest PROPERTY CXX_STANDARD 23)
  set_property(TARGET FbxPreviewRendererTest PROPERTY CXX_STANDARD_REQUIRED ON)
  if(MSVC)
    target_compile_options(FbxPreviewRendererTest PRIVATE /EHsc /permissive-)
  endif()
  add_test(NAME FbxPreviewRendererTest COMMAND FbxPreviewRendererTest)

  add_executable(ExportTaskManagerTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/ExportTaskManagerTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportGroupedExport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportImageComposer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportTaskManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportTaskRecovery.cpp)
  target_link_libraries(ExportTaskManagerTest PRIVATE DomDownToolCore)
  target_compile_definitions(ExportTaskManagerTest PRIVATE
    DOMDOWNTOOL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    NOMINMAX
    WIN32_LEAN_AND_MEAN)
  set_property(TARGET ExportTaskManagerTest PROPERTY CXX_STANDARD 23)
  set_property(TARGET ExportTaskManagerTest PROPERTY CXX_STANDARD_REQUIRED ON)
  if(MSVC)
    target_compile_options(ExportTaskManagerTest PRIVATE /EHsc /permissive-)
  endif()
  add_test(NAME ExportTaskManagerTest COMMAND ExportTaskManagerTest)
  add_test(NAME BaiduVectorTaskTest COMMAND ExportTaskManagerTest --baidu-vector-task)

  add_executable(GeoTiffTaskTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/GeoTiffTaskTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportGroupedExport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportImageComposer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportTaskManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/ExportTaskRecovery.cpp)
  target_link_libraries(GeoTiffTaskTest PRIVATE DomDownToolCore)
  target_compile_definitions(GeoTiffTaskTest PRIVATE
    DOMDOWNTOOL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    NOMINMAX
    WIN32_LEAN_AND_MEAN)
  set_property(TARGET GeoTiffTaskTest PROPERTY CXX_STANDARD 23)
  set_property(TARGET GeoTiffTaskTest PROPERTY CXX_STANDARD_REQUIRED ON)
  if(MSVC)
    target_compile_options(GeoTiffTaskTest PRIVATE /EHsc /permissive-)
  endif()
  add_test(NAME GeoTiffTaskTest COMMAND GeoTiffTaskTest)

  add_executable(GuiStandardStreamsTest WIN32
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuiStandardStreamsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/preview/GuiStandardStreams.cpp)
  target_link_libraries(GuiStandardStreamsTest PRIVATE fmt::fmt-header-only)
  target_include_directories(GuiStandardStreamsTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_compile_definitions(GuiStandardStreamsTest PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  set_property(TARGET GuiStandardStreamsTest PROPERTY CXX_STANDARD 23)
  set_property(TARGET GuiStandardStreamsTest PROPERTY CXX_STANDARD_REQUIRED ON)
  if(MSVC)
    target_compile_options(GuiStandardStreamsTest PRIVATE /EHsc /permissive-)
  endif()
  add_test(NAME GuiStandardStreamsTest COMMAND GuiStandardStreamsTest)
endif()
add_domdown_test(AmapVectorPngTileTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/AmapVectorPngTileTest.cpp)
