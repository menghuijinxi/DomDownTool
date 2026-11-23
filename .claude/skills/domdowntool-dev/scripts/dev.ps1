<#
.SYNOPSIS
    在 Visual Studio x64/x86 开发者环境中配置、构建和测试 DomDownTool。

.DESCRIPTION
    通过 vswhere 定位最新的 Visual Studio，导入 VsDevCmd 环境变量后调用 cmake / ctest，
    因此可以在普通 PowerShell（包括 AI 代理的非交互 shell）中直接使用。
    构建目录沿用 CMakePresets.json：<仓库父目录>/out/DomDownTool/build/<Preset>。

.EXAMPLE
    .\dev.ps1 -Preset x64-release -Configure
    .\dev.ps1 -Preset x64-release -Target DomDownToolPreview
    .\dev.ps1 -Preset x64-release -Target DomDownToolPreview -CleanFirst
    .\dev.ps1 -Preset x64-release -Test "DownloadRegion|GisSpatial"
    .\dev.ps1 -Preset x64-release -Test "." -RealData
#>
[CmdletBinding()]
param(
    [ValidateSet('x64-debug', 'x64-release', 'x86-debug', 'x86-release')]
    [string]$Preset = 'x64-release',

    # 强制重新运行 CMake 配置（构建目录不存在时会自动配置）。
    [switch]$Configure,

    # 构建目标；为空时构建全部目标。
    [string]$Target = '',

    # 先清理再构建，用于修复头文件依赖丢失或类布局不一致问题。
    [switch]$CleanFirst,

    # 构建后运行与该正则匹配的 CTest 测试；"." 表示全部。
    [string]$Test = '',

    # 同时打开联网/真实数据测试。
    [switch]$RealData,

    # 跳过构建步骤，例如只配置，或只重跑已构建好的测试。
    [switch]$NoBuild
)

$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..')).Path
if (-not (Test-Path (Join-Path $repoRoot 'CMakePresets.json'))) {
    throw "未找到 CMakePresets.json，脚本应位于 <仓库>/.claude/skills/domdowntool-dev/scripts/：$repoRoot"
}
$buildDir = Join-Path (Split-Path $repoRoot -Parent) "out\DomDownTool\build\$Preset"
$arch = $Preset.Split('-')[0]

function Import-VsDevEnvironment {
    param([string]$Architecture)

    if ($env:VSCMD_VER -and $env:VSCMD_ARG_TGT_ARCH -eq $Architecture) {
        return
    }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) {
        throw '未找到 vswhere.exe，请安装 Visual Studio（含"使用 C++ 的桌面开发"工作负载）。'
    }
    $vsPath = & $vswhere -latest -products '*' `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) {
        throw '未找到带 MSVC 工具集的 Visual Studio。'
    }
    $devCmd = Join-Path $vsPath 'Common7\Tools\VsDevCmd.bat'

    # vcpkg 总是用已安装的最新 MSVC 工具集编译依赖；VsDevCmd 却可能被遗留的
    # Microsoft.VCToolsVersion.v143.default.txt 指向旧工具集。两者不一致时，依赖里引用的
    # 新版 STL 内部符号（如 __std_find_last_trivial_1）在链接旧版 libcpmt 时无法解析。
    # 因此显式选用最新工具集，与 vcpkg 保持一致。
    $toolsetFile = Join-Path $vsPath 'VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt'
    $vcvarsArgument = ''
    if (Test-Path $toolsetFile) {
        $toolset = (Get-Content -LiteralPath $toolsetFile -TotalCount 1).Trim()
        if ($toolset) {
            $vcvarsArgument = "-vcvars_ver=$toolset"
        }
    }
    Write-Host "使用 Visual Studio：$vsPath ($Architecture，MSVC $($vcvarsArgument -replace '-vcvars_ver=', ''))"

    # 在 cmd 中执行 VsDevCmd 并导出环境变量，再写回当前 PowerShell 进程。
    $envDump = & cmd.exe /s /c "`"$devCmd`" -no_logo -arch=$Architecture -host_arch=x64 $vcvarsArgument && set"
    if ($LASTEXITCODE -ne 0) {
        throw "VsDevCmd 执行失败：$devCmd"
    }
    foreach ($line in $envDump) {
        $separator = $line.IndexOf('=')
        if ($separator -gt 0) {
            [Environment]::SetEnvironmentVariable($line.Substring(0, $separator), $line.Substring($separator + 1))
        }
    }
}

function Invoke-Checked {
    param([string]$Exe, [string[]]$Arguments)

    Write-Host "> $Exe $($Arguments -join ' ')"
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "命令失败（退出码 $LASTEXITCODE）：$Exe"
    }
}

Import-VsDevEnvironment -Architecture $arch

$missingTools = @('cl', 'cmake', 'ninja', 'ctest') |
    Where-Object { -not (Get-Command $_ -ErrorAction SilentlyContinue) }
if ($missingTools) {
    throw ("开发者环境中找不到：$($missingTools -join ', ')。" +
        'cmake/ninja/ctest 由 VS Installer 中"适用于 Windows 的 C++ CMake 工具"组件提供，' +
        '也可以单独安装 CMake ≥ 3.24 和 Ninja 并加入 PATH。')
}

Push-Location $repoRoot
try {
    if ($Configure -or -not (Test-Path (Join-Path $buildDir 'CMakeCache.txt'))) {
        Write-Host '配置 CMake。首次配置会下载并编译 vcpkg 依赖，可能需要很长时间。'
        Invoke-Checked 'cmake' @('--preset', $Preset)
    }

    if (-not $NoBuild) {
        $buildArgs = @('--build', $buildDir)
        if ($Target) {
            $buildArgs += @('--target', $Target)
        }
        if ($CleanFirst) {
            $buildArgs += '--clean-first'
        }
        Invoke-Checked 'cmake' $buildArgs
    }

    if ($Test) {
        if ($RealData) {
            $env:DOMDOWNTOOL_RUN_REAL_DATA_TESTS = '1'
            $env:DOMDOWNTOOL_RUN_REAL_DATA_FBX_TESTS = '1'
        }
        Invoke-Checked 'ctest' @('--test-dir', $buildDir, '-R', $Test, '--output-on-failure')
    }
}
finally {
    Pop-Location
}
