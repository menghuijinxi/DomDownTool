#include <cstdlib>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <windows.h>
#include <dbghelp.h>

#include "skui_win32_app.h"

#include "AppLog.h"
#include "preview/PreviewController.h"
#include "preview/GuiStandardStreams.h"
#include "preview/PreviewResourceIds.h"

namespace
{
std::wstring crashDumpDirectory;

std::string pathToUtf8(const std::filesystem::path& path)
{
    const std::u8string value = path.u8string();
    return std::string(reinterpret_cast<const char*>(value.data()), value.size());
}

void initializeApplicationLog(const std::filesystem::path& applicationRoot)
{
    const std::filesystem::path logPath = applicationRoot / "logs" / "DomDownToolPreview.log";
    DownTool::AppLogOptions options;
    options.SetFilePath(logPath);
    std::string error;
    // 日志文件打不开（例如程序目录只读）时照常运行，只是排查时没有记录。
    DownTool::InitializeAppLog(options, error);
    DownTool::GetLogger("App")->info("预览器启动，版本 {}，程序目录 {}",
                                     DOMDOWNTOOL_PREVIEW_VERSION_UTF8,
                                     pathToUtf8(applicationRoot));
}

void setPreviewWindowIcons(HWND window, HINSTANCE instance)
{
    const auto setIcon = [&](WPARAM kind, int widthMetric, int heightMetric)
    {
        const auto icon = LoadImageW(instance, MAKEINTRESOURCEW(DOMDOWNTOOL_PREVIEW_ICON_RESOURCE_ID),
                                     IMAGE_ICON, GetSystemMetrics(widthMetric),
                                     GetSystemMetrics(heightMetric), LR_SHARED);
        if (icon != nullptr)
        {
            SendMessageW(window, WM_SETICON, kind, reinterpret_cast<LPARAM>(icon));
        }
    };
    setIcon(ICON_SMALL, SM_CXSMICON, SM_CYSMICON);
    setIcon(ICON_BIG, SM_CXICON, SM_CYICON);
}

std::filesystem::path executableDirectory()
{
    std::vector<wchar_t> pathBuffer(32768);
    const DWORD pathLength =
        GetModuleFileNameW(nullptr, pathBuffer.data(), static_cast<DWORD>(pathBuffer.size()));
    if (pathLength == 0 || pathLength >= pathBuffer.size())
    {
        return {};
    }

    return std::filesystem::path(std::wstring(pathBuffer.data(), pathLength)).parent_path();
}

std::optional<std::string> loadEmbeddedPreviewDocument(HINSTANCE instance)
{
    const HRSRC resource = FindResourceW(
        instance, MAKEINTRESOURCEW(DOMDOWNTOOL_PREVIEW_HTML_RESOURCE_ID), RT_RCDATA);
    if (resource == nullptr)
    {
        return std::nullopt;
    }

    const DWORD resourceSize = SizeofResource(instance, resource);
    const HGLOBAL resourceHandle = LoadResource(instance, resource);
    if (resourceSize == 0 || resourceHandle == nullptr)
    {
        return std::nullopt;
    }

    const void* resourceBytes = LockResource(resourceHandle);
    if (resourceBytes == nullptr)
    {
        return std::nullopt;
    }

    return std::string(static_cast<const char*>(resourceBytes), resourceSize);
}

bool tryBuildCrashDumpPath(wchar_t* outputPath, size_t outputPathLength)
{
    if (crashDumpDirectory.empty() || outputPath == nullptr || outputPathLength == 0)
    {
        return false;
    }

    SYSTEMTIME localTime{};
    GetLocalTime(&localTime);

    wchar_t fileName[128]{};
    swprintf_s(
        fileName,
        L"DomDownToolPreview-%04u%02u%02u-%02u%02u%02u-%lu.dmp",
        localTime.wYear,
        localTime.wMonth,
        localTime.wDay,
        localTime.wHour,
        localTime.wMinute,
        localTime.wSecond,
        GetCurrentProcessId());

    if (crashDumpDirectory.size() + 1 + wcslen(fileName) >= outputPathLength)
    {
        return false;
    }

    wcscpy_s(outputPath, outputPathLength, crashDumpDirectory.c_str());
    const wchar_t lastCharacter = outputPath[wcslen(outputPath) - 1];
    if (lastCharacter != L'\\' && lastCharacter != L'/')
    {
        wcscat_s(outputPath, outputPathLength, L"\\");
    }
    wcscat_s(outputPath, outputPathLength, fileName);
    return true;
}

LONG WINAPI writeUnhandledExceptionDump(EXCEPTION_POINTERS* exceptionPointers)
{
    wchar_t dumpPath[32768]{};
    if (!tryBuildCrashDumpPath(dumpPath, sizeof(dumpPath) / sizeof(dumpPath[0])))
    {
        return EXCEPTION_EXECUTE_HANDLER;
    }
    const HANDLE dumpFile = CreateFileW(
        dumpPath,
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (dumpFile == INVALID_HANDLE_VALUE)
    {
        return EXCEPTION_EXECUTE_HANDLER;
    }

    MINIDUMP_EXCEPTION_INFORMATION dumpException{};
    dumpException.ThreadId = GetCurrentThreadId();
    dumpException.ExceptionPointers = exceptionPointers;
    dumpException.ClientPointers = FALSE;

    // 崩溃后进程状态不可信，只写足够排查栈和堆破坏线索的小型 dump。
    MiniDumpWriteDump(
        GetCurrentProcess(),
        GetCurrentProcessId(),
        dumpFile,
        MiniDumpWithDataSegs,
        exceptionPointers == nullptr ? nullptr : &dumpException,
        nullptr,
        nullptr);
    CloseHandle(dumpFile);
    return EXCEPTION_EXECUTE_HANDLER;
}

bool configureCrashDumpWriter(const std::filesystem::path& dumpDirectory)
{
    std::error_code directoryError;
    std::filesystem::create_directories(dumpDirectory, directoryError);
    if (directoryError)
    {
        return false;
    }

    crashDumpDirectory = dumpDirectory.wstring();
    SetUnhandledExceptionFilter(writeUnhandledExceptionDump);
    return true;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    if (!DomDownToolPreview::initializeGuiStandardStreams())
    {
        MessageBoxW(nullptr, L"Failed to initialize application output streams.",
                    L"DomDownTool", MB_OK | MB_ICONERROR);
        return EXIT_FAILURE;
    }

    const std::filesystem::path applicationRoot = executableDirectory();
    if (applicationRoot.empty())
    {
        MessageBoxW(nullptr, L"无法确定程序运行目录。", L"DomDownTool", MB_OK | MB_ICONERROR);
        return EXIT_FAILURE;
    }
    initializeApplicationLog(applicationRoot);
    const auto appLogger = DownTool::GetLogger("App");

    const std::filesystem::path dumpDirectory = applicationRoot / "cache" / "crash-dumps";
    if (!configureCrashDumpWriter(dumpDirectory))
    {
        appLogger->warn("无法创建崩溃转储目录，程序崩溃时不会生成转储文件：{}",
                        pathToUtf8(dumpDirectory));
    }

    std::error_code pathError;
    std::filesystem::current_path(applicationRoot, pathError);
    if (pathError)
    {
        appLogger->error("无法切换到程序目录，错误码 {}", pathError.value());
        MessageBoxW(nullptr, L"无法确定程序运行目录。", L"DomDownTool", MB_OK | MB_ICONERROR);
        return EXIT_FAILURE;
    }

    const std::optional<std::string> embeddedDocument =
        loadEmbeddedPreviewDocument(instance);
    if (!embeddedDocument.has_value())
    {
        appLogger->error("找不到内嵌的界面文档");
        MessageBoxW(nullptr, L"Failed to load the embedded preview UI.", L"DomDownTool",
                    MB_OK | MB_ICONERROR);
        return EXIT_FAILURE;
    }

    DomDownToolPreview::PreviewController controller;
    skui::win32::WindowOptions options;
    options.title = L"DomDownTool Tile Preview v" DOMDOWNTOOL_PREVIEW_VERSION;
    options.logicalWidth = 1440;
    options.logicalHeight = 900;
    options.clearColor = RGB(31, 34, 33);
    options.onRuntimeReady = [&controller, &embeddedDocument, &appLogger](skui::Runtime& runtime)
    {
        if (!runtime.loadDocumentFromString(*embeddedDocument))
        {
            appLogger->error("内嵌界面文档解析失败：{}", runtime.lastError());
            throw std::runtime_error("Failed to parse the embedded preview UI.");
        }
        controller.attachRuntime(runtime);
    };
    options.onRuntimeResize = [&controller](skui::Runtime& runtime)
    { controller.resizeRuntime(runtime); };
    options.onAfterUiRender =
        [&controller](SkCanvas& canvas, int width, int height, float dpiScale)
    { controller.draw(canvas, width, height, dpiScale); };
    options.onWindowMessage = [&controller, instance](HWND window, UINT message, WPARAM wParam,
                                                      LPARAM lParam, skui::Runtime& runtime)
    {
        if (message == WM_CREATE)
        {
            setPreviewWindowIcons(window, instance);
        }
        return controller.handleWindowMessage(window, message, wParam, lParam, runtime);
    };

    try
    {
        skui::win32::Dx12WindowApp application(std::move(options));
        application.setFrameRateLimit(120.);
        const int exitCode = application.run(instance, showCommand);
        // 日志最后没有这一行，说明程序是崩溃或被强制结束的。
        appLogger->info("预览器退出，返回码 {}", exitCode);
        return exitCode;
    }
    catch (const std::exception& exception)
    {
        appLogger->error("预览界面异常退出：{}", exception.what());
        MessageBoxW(nullptr, L"Failed to start the embedded preview UI.", L"DomDownTool",
                    MB_OK | MB_ICONERROR);
        return EXIT_FAILURE;
    }
}
