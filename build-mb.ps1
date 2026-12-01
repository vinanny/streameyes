# 只编 H.264 和 MP4，生成宏块导出工具。解码器源码在旁边的 ffmpeg-9.1。
$ErrorActionPreference = "Stop"
$Root = $PSScriptRoot
$Src = "C:\Users\75513\Documents\AI_Project\ffmpeg-9.1\ffmpeg-9.1"
$Build = Join-Path $Src "build-mb"
$Bash = "C:\msys64\usr\bin\bash.exe"
$Gcc = "C:\msys64\ucrt64\bin\gcc.exe"
if (-not (Test-Path -LiteralPath $Bash)) { Write-Error "找不到 MSYS bash" }
if (-not (Test-Path -LiteralPath $Gcc)) { Write-Error "找不到 UCRT64 gcc" }

$srcUnix = "/c/Users/75513/Documents/AI_Project/ffmpeg-9.1/ffmpeg-9.1"
if (-not (Test-Path -LiteralPath (Join-Path $Build "config.h"))) {
    & $Bash -lc "export MSYSTEM=UCRT64; export PATH=/ucrt64/bin:`$PATH; cd '$srcUnix' && rm -rf build-mb && mkdir -p build-mb && cd build-mb && ../configure --disable-all --enable-avcodec --enable-avformat --enable-avutil --enable-decoder=h264 --enable-parser=h264 --enable-demuxer=h264 --enable-demuxer=mov --enable-protocol=file --enable-static --disable-shared --disable-doc --disable-programs --disable-autodetect --disable-w32threads --disable-x86asm --enable-zlib --extra-cflags=-O2"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

& $Bash -lc "export MSYSTEM=UCRT64; export PATH=/ucrt64/bin:/usr/bin:`$PATH; cd '$srcUnix/build-mb' && /usr/bin/make -j8"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$Out = Join-Path $Root "mbexport.exe"
$Tool = Join-Path $Root "tools\mbexport.c"
& $Gcc -O2 -std=c11 -finput-charset=UTF-8 -fexec-charset=UTF-8 -o $Out $Tool `
    "-I$Build" "-I$Src" "-I$Src\libavcodec" `
    "$Build\libavformat\libavformat.a" `
    "$Build\libavcodec\libavcodec.a" `
    "$Build\libavutil\libavutil.a" `
    -lz -lbcrypt -lws2_32 -lsecur32 -lcrypt32 -luser32
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "已生成 $Out"
