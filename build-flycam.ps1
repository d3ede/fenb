param([switch]$Tests,[string]$NativeTestImage)
$ErrorActionPreference='Stop'
Set-Location -LiteralPath $PSScriptRoot
$tool=Get-ChildItem -LiteralPath '.tools' -Directory -Filter 'llvm-mingw-*-ucrt-x86_64' | Sort-Object Name -Descending | Select-Object -First 1
$cxx=Join-Path $tool.FullName 'bin/i686-w64-mingw32-clang++.exe'
node tools/generate-proxies.mjs (Join-Path $tool.FullName 'include/d3d9.h') --flycam
if($LASTEXITCODE){throw 'FlyCam proxy generation failed'}
New-Item -ItemType Directory -Force dist/flycam/mods | Out-Null
$options=@('-std=c++20','-O2','-static','-Wall','-Wextra','-Isrc','-DFLYCAM_MODULE','-DFENB_CLANG_ASM_BLOCKS','-fms-extensions','-fasm-blocks')
$sources=@('src/proxy.cpp','src/flycam/runtime.cpp','src/flycam/display.cpp','src/flycam/screenshot.cpp','build/flycam/proxies.cpp')
$libs=@('-ld3d9','-ldxguid','-lcomctl32','-lgdi32','-lbcrypt','-lole32','-lwindowscodecs')
$binary='dist/flycam/mods/flycam.dll'
& $cxx @options -shared @sources @libs '-Wl,--kill-at,--exclude-all-symbols' build/flycam/flycam.def -o $binary
if($LASTEXITCODE){throw 'FlyCam build failed'}
node tools/verify-binary.mjs $binary --flycam
if($LASTEXITCODE){throw 'FlyCam binary verification failed'}
Copy-Item LICENSE dist/flycam/LICENSE
Copy-Item docs/FLYCAM.md dist/flycam/README.md
if($Tests){
    & $cxx @options -municode tests/flycam_test.cpp @sources @libs -o build/flycam/test.exe
    if($LASTEXITCODE){throw 'FlyCam test build failed'}
    & ./build/flycam/test.exe $NativeTestImage
    if($LASTEXITCODE){throw 'FlyCam tests failed'}
}
