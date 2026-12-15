param(
    [string]$Version = "1.0.0",
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$env:PYTHONUTF8 = "1"

$Root = Split-Path -Parent $PSScriptRoot
$VsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$VsDir = ""
if (Test-Path $VsWhere) {
    $VsDir = & $VsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
    if (-not $VsDir) {
        $VsDir = & $VsWhere -latest -products * -property installationPath | Select-Object -First 1
    }
}
if (-not $VsDir) { $VsDir = "C:\Program Files\Microsoft Visual Studio\2022\Community" }
$Vcvars64 = Join-Path $VsDir "VC\Auxiliary\Build\vcvars64.bat"
$Vcvars32 = Join-Path $VsDir "VC\Auxiliary\Build\vcvars32.bat"
$CmakeExe = Join-Path $VsDir "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (-not (Test-Path $CmakeExe)) {
    $cm = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cm) { $CmakeExe = $cm.Source }
}
$NinjaExe = Join-Path $VsDir "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
if (-not (Test-Path $NinjaExe)) {
    $nj = Get-Command ninja -ErrorAction SilentlyContinue
    if ($nj) { $NinjaExe = $nj.Source }
}

$YamlDict = Join-Path $Root "data\wubi86.dict.yaml"
$ExtraDir = Join-Path $Root "data\extra"
$BinDict = Join-Path $Root "data\wubi86.wbdic"
$Compiler = Join-Path $Root "tools\compile_dict.py"

$needsDictRebuild = -not (Test-Path $BinDict)
if (-not $needsDictRebuild) {
    $binTime = (Get-Item $BinDict).LastWriteTime
    $inputs = @((Get-Item $YamlDict), (Get-Item $Compiler))
    if (Test-Path $ExtraDir) {
        $inputs += Get-ChildItem $ExtraDir -File -ErrorAction SilentlyContinue
    }
    foreach ($inp in $inputs) {
        if ($inp.LastWriteTime -gt $binTime) {
            $needsDictRebuild = $true
            break
        }
    }
}

if ($needsDictRebuild) {
    Write-Host "[1/6] Compiling wubi86.wbdic (with data\extra)..."
    python $Compiler $YamlDict $BinDict
    if ($LASTEXITCODE -ne 0) { throw "compile_dict.py failed" }
} else {
    Write-Host "[1/6] wubi86.wbdic is up to date."
}

$Build64 = Join-Path $Root "build\x64"
$Build32 = Join-Path $Root "build\x86"
$DistDir = Join-Path $Root "dist"
if ($Clean) {
    Remove-Item -Path $Build64, $Build32 -Recurse -Force -ErrorAction SilentlyContinue
}
New-Item -ItemType Directory -Force -Path $Build64, $Build32, "$DistDir\data" | Out-Null

Write-Host "[2/6] Building x64 core, daemon & TSF..."
$cmd64 = "call `"$Vcvars64`" && chcp 65001 >nul && set VSLANG=1033 && `"$CmakeExe`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$NinjaExe`" -DCMAKE_BUILD_TYPE=Release -DWUBI_BUILD_INSTALLER=OFF -DUDON_VERSION=`"$Version`" -S `"$Root`" -B `"$Build64`" && `"$CmakeExe`" --build `"$Build64`""
cmd.exe /c $cmd64
if ($LASTEXITCODE -ne 0) { throw "x64 build failed" }

Write-Host "[3/6] Building x86 TSF DLL (for 32-bit Windows apps)..."
$cmd32 = "call `"$Vcvars32`" && chcp 65001 >nul && set VSLANG=1033 && `"$CmakeExe`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$NinjaExe`" -DCMAKE_BUILD_TYPE=Release -DWUBI_BUILD_TSF_ONLY=ON -S `"$Root`" -B `"$Build32`" && `"$CmakeExe`" --build `"$Build32`""
cmd.exe /c $cmd32
if ($LASTEXITCODE -ne 0) { throw "x86 TSF build failed" }

Write-Host "[4/6] Staging runtime artifacts to dist\..."
Copy-Item "$Build64\Wubi86Daemon.exe" "$DistDir\Wubi86Daemon.exe" -Force
Copy-Item "$Build64\core_tests.exe" "$DistDir\core_tests.exe" -Force
Copy-Item "$Build64\sandbox_cli.exe" "$DistDir\sandbox_cli.exe" -Force
Copy-Item "$Build64\Wubi86TSF.dll" "$DistDir\Wubi86TSF_x64.dll" -Force
Copy-Item "$Build32\Wubi86TSF.dll" "$DistDir\Wubi86TSF_x86.dll" -Force
Copy-Item $BinDict "$DistDir\data\wubi86.wbdic" -Force
Copy-Item "$Root\data\pinyin.txt" "$DistDir\data\pinyin.txt" -Force
Copy-Item "$Root\data\emoji.txt" "$DistDir\data\emoji.txt" -Force
Copy-Item "$PSScriptRoot\install.ps1" "$DistDir\install.ps1" -Force
Copy-Item "$PSScriptRoot\uninstall.ps1" "$DistDir\uninstall.ps1" -Force
Copy-Item "$PSScriptRoot\install_tsf.bat" "$DistDir\install_tsf.bat" -Force
Copy-Item "$PSScriptRoot\uninstall_tsf.bat" "$DistDir\uninstall_tsf.bat" -Force

foreach ($binName in @("Wubi86Daemon.exe", "Wubi86TSF_x64.dll", "Wubi86TSF_x86.dll")) {
    $binPath = Join-Path $DistDir $binName
    $utf16Text = [System.Text.Encoding]::Unicode.GetString([System.IO.File]::ReadAllBytes($binPath))
    if ($utf16Text.IndexOf("\\.\pipe\UdonWubi86_IPC", [System.StringComparison]::Ordinal) -lt 0) {
        throw "Pipe verification failed: $binName does not contain \\.\pipe\UdonWubi86_IPC"
    }
    if ($utf16Text.IndexOf("\\.\pipe\MoYunWubi86_IPC", [System.StringComparison]::Ordinal) -ge 0) {
        throw "Pipe verification failed: $binName still contains legacy \\.\pipe\MoYunWubi86_IPC"
    }
}

Write-Host "[5/6] Packing LZMS payload for single-EXE installer..."
python "$Root\tools\pack_payload.py" --dist-dir "$DistDir" --out-bin "$Build64\payload.bin" --out-rc "$Build64\installer_res.rc"
if ($LASTEXITCODE -ne 0) { throw "pack_payload.py failed" }

Write-Host "[6/6] Building UdonWubi86-Setup-v$Version.exe..."
$cmdInst = "call `"$Vcvars64`" && chcp 65001 >nul && set VSLANG=1033 && `"$CmakeExe`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$NinjaExe`" -DCMAKE_BUILD_TYPE=Release -DWUBI_BUILD_INSTALLER=ON -DUDON_VERSION=`"$Version`" -S `"$Root`" -B `"$Build64`" && `"$CmakeExe`" --build `"$Build64`" --target UdonWubi86Setup"
cmd.exe /c $cmdInst
if ($LASTEXITCODE -ne 0) { throw "Installer build failed" }

Remove-Item (Join-Path $DistDir "MoYunWubi86-Setup*.exe") -Force -ErrorAction SilentlyContinue
$SetupVersioned = Join-Path $DistDir "UdonWubi86-Setup-v$Version.exe"
$SetupAlias = Join-Path $DistDir "UdonWubi86-Setup.exe"
Copy-Item "$Build64\UdonWubi86Setup.exe" $SetupVersioned -Force
Copy-Item "$Build64\UdonWubi86Setup.exe" $SetupAlias -Force

Write-Host "Build completed successfully -> $DistDir"
Write-Host "  Installer : $SetupVersioned"
