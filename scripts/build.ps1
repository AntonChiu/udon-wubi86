$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
$VsDir = "C:\Program Files\Microsoft Visual Studio\2022\Community"
$Vcvars64 = Join-Path $VsDir "VC\Auxiliary\Build\vcvars64.bat"
$Vcvars32 = Join-Path $VsDir "VC\Auxiliary\Build\vcvars32.bat"
$CmakeExe = Join-Path $VsDir "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$NinjaExe = Join-Path $VsDir "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"

$YamlDict = Join-Path $Root "data\wubi86.dict.yaml"
$BinDict = Join-Path $Root "data\wubi86.wbdic"
$Compiler = Join-Path $Root "tools\compile_dict.py"

if (-not (Test-Path $BinDict) -or ((Get-Item $YamlDict).LastWriteTime -gt (Get-Item $BinDict).LastWriteTime)) {
    Write-Host "[1/4] Compiling wubi86.wbdic..."
    python $Compiler $YamlDict $BinDict
    if ($LASTEXITCODE -ne 0) { throw "compile_dict.py failed" }
} else {
    Write-Host "[1/4] wubi86.wbdic is up to date."
}

$Build64 = Join-Path $Root "build\x64"
$Build32 = Join-Path $Root "build\x86"
$DistDir = Join-Path $Root "dist"
New-Item -ItemType Directory -Force -Path $Build64, $Build32, "$DistDir\data" | Out-Null

Write-Host "[2/4] Building x64 targets..."
$cmd64 = "`"$Vcvars64`" && `"$CmakeExe`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$NinjaExe`" -DCMAKE_BUILD_TYPE=Release -S `"$Root`" -B `"$Build64`" && `"$CmakeExe`" --build `"$Build64`""
cmd.exe /c $cmd64
if ($LASTEXITCODE -ne 0) { throw "x64 build failed" }

Write-Host "[3/4] Building x86 TSF DLL (for 32-bit Windows apps)..."
$cmd32 = "`"$Vcvars32`" && `"$CmakeExe`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$NinjaExe`" -DCMAKE_BUILD_TYPE=Release -DWUBI_BUILD_TSF_ONLY=ON -S `"$Root`" -B `"$Build32`" && `"$CmakeExe`" --build `"$Build32`""
cmd.exe /c $cmd32
if ($LASTEXITCODE -ne 0) { throw "x86 TSF build failed" }

Write-Host "[4/4] Staging artifacts to dist\..."
Copy-Item "$Build64\Wubi86Daemon.exe" "$DistDir\Wubi86Daemon.exe" -Force
Copy-Item "$Build64\core_tests.exe" "$DistDir\core_tests.exe" -Force
Copy-Item "$Build64\sandbox_cli.exe" "$DistDir\sandbox_cli.exe" -Force
Copy-Item "$Build64\Wubi86TSF.dll" "$DistDir\Wubi86TSF_x64.dll" -Force
Copy-Item "$Build32\Wubi86TSF.dll" "$DistDir\Wubi86TSF_x86.dll" -Force
Copy-Item $BinDict "$DistDir\data\wubi86.wbdic" -Force
Copy-Item "$PSScriptRoot\install.ps1" "$DistDir\install.ps1" -Force
Copy-Item "$PSScriptRoot\uninstall.ps1" "$DistDir\uninstall.ps1" -Force
Copy-Item "$PSScriptRoot\install_tsf.bat" "$DistDir\install_tsf.bat" -Force
Copy-Item "$PSScriptRoot\uninstall_tsf.bat" "$DistDir\uninstall_tsf.bat" -Force

Write-Host "Build completed successfully -> $DistDir"
