$ErrorActionPreference = "Stop"

function Test-IsAdmin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $p = New-Object Security.Principal.WindowsPrincipal($id)
    return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

if (-not (Test-IsAdmin)) {
    Write-Host "正在请求管理员权限以安装 乌冬五笔86..."
    Start-Process -FilePath "powershell.exe" -ArgumentList "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`"" -Verb RunAs
    exit 0
}

$SourceDir = $PSScriptRoot
$InstallDir = Join-Path $env:ProgramFiles "UdonWubi86"
$DataDir = Join-Path $InstallDir "data"

$Required = @(
    (Join-Path $SourceDir "Wubi86Daemon.exe"),
    (Join-Path $SourceDir "Wubi86TSF_x64.dll"),
    (Join-Path $SourceDir "Wubi86TSF_x86.dll"),
    (Join-Path $SourceDir "data\wubi86.wbdic")
)
foreach ($req in $Required) {
    if (-not (Test-Path $req)) {
        throw "缺少安装文件: $req"
    }
}

Write-Host "[1/6] 停止运行中的 Wubi86Daemon..."
Get-Process -Name "Wubi86Daemon" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 300

Write-Host "[2/6] 部署文件到 $InstallDir..."
New-Item -ItemType Directory -Force -Path $InstallDir, $DataDir | Out-Null
Get-ChildItem -Path $InstallDir -Filter "*.old" -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue

function Copy-WithSafeDllSwap([string]$Src, [string]$Dst) {
    if (Test-Path $Dst) {
        try {
            Copy-Item -Path $Src -Destination $Dst -Force -ErrorAction Stop
            return
        } catch {
            $old = "$Dst.$([DateTimeOffset]::UtcNow.ToUnixTimeSeconds()).old"
            Move-Item -Path $Dst -Destination $old -Force
        }
    }
    Copy-Item -Path $Src -Destination $Dst -Force
}

Copy-Item -Path (Join-Path $SourceDir "Wubi86Daemon.exe") -Destination (Join-Path $InstallDir "Wubi86Daemon.exe") -Force
Copy-WithSafeDllSwap (Join-Path $SourceDir "Wubi86TSF_x64.dll") (Join-Path $InstallDir "Wubi86TSF_x64.dll")
Copy-WithSafeDllSwap (Join-Path $SourceDir "Wubi86TSF_x86.dll") (Join-Path $InstallDir "Wubi86TSF_x86.dll")
Copy-Item -Path (Join-Path $SourceDir "data\wubi86.wbdic") -Destination (Join-Path $DataDir "wubi86.wbdic") -Force
foreach ($auxFile in @("pinyin.txt", "emoji.txt")) {
    $auxSrc = Join-Path $SourceDir "data\$auxFile"
    if (Test-Path $auxSrc) {
        Copy-Item -Path $auxSrc -Destination (Join-Path $DataDir $auxFile) -Force
    }
}
if (Test-Path (Join-Path $SourceDir "uninstall.ps1")) {
    Copy-Item -Path (Join-Path $SourceDir "uninstall.ps1") -Destination (Join-Path $InstallDir "uninstall.ps1") -Force
}
if (Test-Path (Join-Path $SourceDir "uninstall_tsf.bat")) {
    Copy-Item -Path (Join-Path $SourceDir "uninstall_tsf.bat") -Destination (Join-Path $InstallDir "uninstall_tsf.bat") -Force
}

Write-Host "[3/6] 配置 AppContainer 沙箱读取权限 (Win11 UWP/新版记事本/终端)..."
& icacls.exe $InstallDir /grant "*S-1-15-2-1:(OI)(CI)(RX)" /grant "Users:(OI)(CI)(RX)" /T /Q | Out-Null

Write-Host "[4/6] 注册 64 位与 32 位 TSF 输入法组件并加入输入法列表..."
$reg64 = Join-Path $env:SystemRoot "System32\regsvr32.exe"
$reg32 = Join-Path $env:SystemRoot "SysWOW64\regsvr32.exe"

$p64 = Start-Process -FilePath $reg64 -ArgumentList "/s `"$InstallDir\Wubi86TSF_x64.dll`"" -Wait -PassThru
if ($p64.ExitCode -ne 0) {
    throw "注册 Wubi86TSF_x64.dll 失败 (ExitCode=$($p64.ExitCode))"
}
if (Test-Path $reg32) {
    $p32 = Start-Process -FilePath $reg32 -ArgumentList "/s `"$InstallDir\Wubi86TSF_x86.dll`"" -Wait -PassThru
    if ($p32.ExitCode -ne 0) {
        throw "注册 Wubi86TSF_x86.dll 失败 (ExitCode=$($p32.ExitCode))"
    }
}

Write-Host "[5/6] 写入系统“应用和功能”卸载信息与自启动项..."
$UninstKey = "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\UdonWubi86"
New-Item -Path $UninstKey -Force | Out-Null
Set-ItemProperty -Path $UninstKey -Name "DisplayName" -Value "乌冬五笔86"
Set-ItemProperty -Path $UninstKey -Name "DisplayVersion" -Value "1.0.0"
Set-ItemProperty -Path $UninstKey -Name "Publisher" -Value "UdonWubi86"
Set-ItemProperty -Path $UninstKey -Name "InstallLocation" -Value $InstallDir
Set-ItemProperty -Path $UninstKey -Name "DisplayIcon" -Value (Join-Path $InstallDir "Wubi86Daemon.exe")
Set-ItemProperty -Path $UninstKey -Name "UninstallString" -Value "powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$InstallDir\uninstall.ps1`""
Set-ItemProperty -Path $UninstKey -Name "NoModify" -Type DWord -Value 1
Set-ItemProperty -Path $UninstKey -Name "NoRepair" -Type DWord -Value 1

$RunKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
if (-not (Test-Path $RunKey)) { New-Item -Path $RunKey -Force | Out-Null }
Set-ItemProperty -Path $RunKey -Name "UdonWubi86" -Value "`"$InstallDir\Wubi86Daemon.exe`" --background"

# Clean up legacy MoYunWubi86 entries if upgrading
Remove-ItemProperty -Path $RunKey -Name "MoYunWubi86" -ErrorAction SilentlyContinue
Remove-Item -Path "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\MoYunWubi86" -Recurse -Force -ErrorAction SilentlyContinue
$LegacyDir = Join-Path $env:ProgramFiles "MoYunWubi86"
if (Test-Path $LegacyDir) {
    Remove-Item -Path $LegacyDir -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Host "[6/6] 启动 乌冬五笔86 守护进程..."
Start-Process -FilePath (Join-Path $InstallDir "Wubi86Daemon.exe") -ArgumentList "--background" -WorkingDirectory $InstallDir

$UserDictPath = Join-Path $env:APPDATA "UdonWubi86\user_phrases.txt"
Write-Host ""
Write-Host "============================================================" -ForegroundColor Green
Write-Host " [OK] 乌冬五笔86 已完成系统级安装与注册！" -ForegroundColor Green
Write-Host " - 安装目录 : $InstallDir"
Write-Host " - 切换输入 : 按 Win + Space 选择「乌冬五笔86」"
Write-Host " - 极速加词 : 任意软件下按 Ctrl + Alt + A"
Write-Host " - 个人词库 : $UserDictPath"
Write-Host " - 卸载方式 : Windows 设置 -> 应用 -> 乌冬五笔86"
Write-Host "============================================================" -ForegroundColor Green