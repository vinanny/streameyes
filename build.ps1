# 用本机已有的 g++ 或 cl 编译 streameye.exe，不引入 CMake。
$ErrorActionPreference = "Stop"
$Root = $PSScriptRoot
$Out = Join-Path $Root "streameye.exe"
$Sources = @(Get-ChildItem -LiteralPath (Join-Path $Root "src") -Filter *.cpp | ForEach-Object { $_.FullName })
if ($Sources.Count -eq 0) {
    Write-Error "没有找到源文件"
}

$gxx = Get-Command g++ -ErrorAction SilentlyContinue
if ($gxx) {
    & $gxx.Source -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8 -o $Out @Sources
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    Write-Host "已生成 $Out"
    exit 0
}

$cl = Get-Command cl -ErrorAction SilentlyContinue
if ($cl) {
    & $cl.Source /nologo /std:c++17 /EHsc /O2 /Fe:$Out /Fo:$Root\ @Sources
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    Write-Host "已生成 $Out"
    exit 0
}

Write-Error "找不到 g++ 或 cl"
