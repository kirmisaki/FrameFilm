<#
  FrameFilm 构建脚本（Ark 工程，四套编译配置）

    ink n4r2  : Ink 墨水屏冰箱贴 UI + 4MB Flash / Quad 2MB PSRAM   -> sdkconfig_ink_n4r2
    ink n16r8 : Ink 墨水屏冰箱贴 UI + 16MB Flash / Octal 8MB PSRAM -> sdkconfig_ink_n16r8
    ark n4r2  : Ark 经典通行证 UI + 4MB Flash / Quad 2MB PSRAM   -> sdkconfig_ark_n4r2
    ark n16r8 : Ark 经典通行证 UI + 16MB Flash / Octal 8MB PSRAM -> sdkconfig_ark_n16r8

  每套配置使用独立的 build_<ui>_<variant> 目录，来回切换不会触发全量重编。
  产物名随 UI 切换：build_<ui>_<variant>/frame_film_<ui>.bin（.elf / .map 同名）。

  用法：
    .\build.ps1 ink n4r2                 # 编译 Ink n4r2
    .\build.ps1 ink n16r8                # 编译 Ink n16r8
    .\build.ps1 ark n4r2                 # 编译 Ark n4r2
    .\build.ps1 ark n16r8                # 编译 Ark n16r8
    .\build.ps1 ink n16r8 flash COM15    # 编译并烧录到 COM15
    .\build.ps1 ink n4r2 monitor COM15   # 编译、烧录并打开串口监视
    .\build.ps1 ark n16r8 menuconfig     # 修改该配置的 sdkconfig
#>
param(
    [Parameter(Position = 0)]
    [ValidateSet('ink', 'ark')]
    [string]$Ui = 'ink',

    [Parameter(Position = 1)]
    [ValidateSet('n4r2', 'n16r8')]
    [string]$Variant = 'n4r2',

    [Parameter(Position = 2)]
    [ValidateSet('build', 'flash', 'monitor', 'menuconfig', 'size', 'fullclean')]
    [string]$Action = 'build',

    [Parameter(Position = 3)]
    [string]$Port = ''
)

$ErrorActionPreference = 'Stop'
$projectDir = $PSScriptRoot

if (-not (Get-Command idf.py -ErrorAction SilentlyContinue)) {
    throw "未找到 idf.py，请先加载 ESP-IDF 环境（export.ps1 或 ESP-IDF 终端）"
}

# 四套配置各用一份 sdkconfig：sdkconfig_<ui>_<variant>
$sdkconfig = Join-Path $projectDir "sdkconfig_${Ui}_${Variant}"
if (-not (Test-Path $sdkconfig)) {
    throw "找不到配置文件：$sdkconfig"
}

$buildDir = Join-Path $projectDir "build_${Ui}_${Variant}"
$idfArgs = @('-B', $buildDir, '-D', "SDKCONFIG=$sdkconfig")
if ($Port) {
    $idfArgs += @('-p', $Port)
}
$idfArgs += $Action

Write-Host "config   : $Ui $Variant" -ForegroundColor Cyan
Write-Host "sdkconfig: $sdkconfig" -ForegroundColor Cyan
Write-Host "build dir: $buildDir" -ForegroundColor Cyan
Write-Host "action   : $Action" -ForegroundColor Cyan

Push-Location $projectDir
try {
    & idf.py @idfArgs
    $code = $LASTEXITCODE
} finally {
    Pop-Location
}
exit $code
