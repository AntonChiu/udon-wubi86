$ErrorActionPreference = "Continue"

function Test-IsAdmin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $p = New-Object Security.Principal.WindowsPrincipal($id)
    return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

if (-not (Test-IsAdmin)) {
    Write-Host "正在请求管理员权限以卸载 乌冬五笔86..."
    Start-Process -FilePath "powershell.exe" -ArgumentList "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`"" -Verb RunAs
    exit 0
}

$ProgDir = Join-Path $env:ProgramFiles "UdonWubi86"
$TargetDir = if (Test-Path (Join-Path $ProgDir "Wubi86TSF_x64.dll")) { $ProgDir } else { $PSScriptRoot }

Write-Host "[1/4] 停止 Wubi86Daemon..."
Get-Process -Name "Wubi86Daemon" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 300

Write-Host "[2/4] 从输入法列表与注册表注销 TSF 组件..."
$reg64 = Join-Path $env:SystemRoot "System32\regsvr32.exe"
$reg32 = Join-Path $env:SystemRoot "SysWOW64\regsvr32.exe"
$dll64 = Join-Path $TargetDir "Wubi86TSF_x64.dll"
$dll32 = Join-Path $TargetDir "Wubi86TSF_x86.dll"

if (Test-Path $dll64) {
    Start-Process -FilePath $reg64 -ArgumentList "/u /s `"$dll64`"" -Wait | Out-Null
}
if ((Test-Path $reg32) -and (Test-Path $dll32)) {
    Start-Process -FilePath $reg32 -ArgumentList "/u /s `"$dll32`"" -Wait | Out-Null
}

Write-Host "[3/4] 清理开机自启与“应用和功能”注册表项..."
Remove-ItemProperty -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -Name "UdonWubi86" -ErrorAction SilentlyContinue
Remove-ItemProperty -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -Name "MoYunWubi86" -ErrorAction SilentlyContinue
Remove-Item -Path "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\UdonWubi86" -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -Path "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\MoYunWubi86" -Recurse -Force -ErrorAction SilentlyContinue

Write-Host "[4/4] 清理安装目录 $ProgDir..."
if (Test-Path $ProgDir) {
    Set-Location $env:TEMP
    try {
        Remove-Item -Path $ProgDir -Recurse -Force -ErrorAction Stop
    } catch {
        Write-Warning "部分已注入其他软件的 DLL 仍被占用，注销或重启系统后可彻底删除目录: $ProgDir"
    }
}

$UserDictPath = Join-Path $env:APPDATA "UdonWubi86\user_phrases.txt"
Write-Host ""
Write-Host "[OK] 乌冬五笔86 已从系统卸载。" -ForegroundColor Green
Write-Host "     您的个人自定义词库已安全保留在: $UserDictPath"