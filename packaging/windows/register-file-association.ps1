# QingMo Windows 文件关联注册脚本（当前用户 HKCU，无需管理员权限）
# 用法：
#   powershell -ExecutionPolicy Bypass -File register-file-association.ps1 [-ExePath <QingMo.exe>] [-Unregister]
# 说明：
#   1. 默认依次查找脚本同目录、上级目录、%LOCALAPPDATA%\Programs\QingMo 与 %ProgramFiles%\QingMo 下的 QingMo.exe；
#   2. 注册 ProgID QingMo.Markdown 并把 .md/.markdown/.mdown/.mkd/.mkdn/.mdwn 指向它；
#   3. -Unregister 只移除指向 QingMo.Markdown 的扩展名，不影响其他编辑器。

param(
    [string]$ExePath = "",
    [switch]$Unregister
)

$ErrorActionPreference = "Stop"
$ProgId = "QingMo.Markdown"
$Extensions = @(".md", ".markdown", ".mdown", ".mkd", ".mkdn", ".mdwn")
$ClassesRoot = "HKCU:\Software\Classes"

if ($Unregister) {
    Remove-Item -Path "$ClassesRoot\$ProgId" -Recurse -Force -ErrorAction SilentlyContinue
    foreach ($ext in $Extensions) {
        $extKey = "$ClassesRoot\$ext"
        if (Test-Path $extKey) {
            $current = (Get-ItemProperty -Path $extKey -ErrorAction SilentlyContinue)."(default)"
            if ($current -eq $ProgId) {
                Remove-Item -Path $extKey -Recurse -Force -ErrorAction SilentlyContinue
            }
        }
    }
    Write-Host "已移除 QingMo 文件关联（仅移除指向 $ProgId 的扩展名）"
    exit 0
}

if ([string]::IsNullOrWhiteSpace($ExePath)) {
    $parentDir = Split-Path $PSScriptRoot -Parent
    $candidates = @(
        (Join-Path $PSScriptRoot "QingMo.exe"),
        (Join-Path $parentDir "QingMo.exe"),
        (Join-Path $env:LOCALAPPDATA "Programs\QingMo\QingMo.exe"),
        (Join-Path $env:ProgramFiles "QingMo\QingMo.exe")
    )
    foreach ($candidate in $candidates) {
        if (Test-Path $candidate) {
            $ExePath = $candidate
            break
        }
    }
}

if ([string]::IsNullOrWhiteSpace($ExePath) -or -not (Test-Path $ExePath)) {
    Write-Error "未找到 QingMo.exe，请通过 -ExePath 指定完整路径"
    exit 1
}
$ExePath = (Resolve-Path $ExePath).Path

New-Item -Path "$ClassesRoot\$ProgId" -Force | Out-Null
New-ItemProperty -Path "$ClassesRoot\$ProgId" -Name "(default)" -Value "QingMo Markdown Document" -PropertyType String -Force | Out-Null

New-Item -Path "$ClassesRoot\$ProgId\DefaultIcon" -Force | Out-Null
New-ItemProperty -Path "$ClassesRoot\$ProgId\DefaultIcon" -Name "(default)" -Value "`"$ExePath`",0" -PropertyType String -Force | Out-Null

New-Item -Path "$ClassesRoot\$ProgId\shell\open\command" -Force | Out-Null
New-ItemProperty -Path "$ClassesRoot\$ProgId\shell\open\command" -Name "(default)" -Value "`"$ExePath`" `"%1`"" -PropertyType String -Force | Out-Null

foreach ($ext in $Extensions) {
    New-Item -Path "$ClassesRoot\$ext" -Force | Out-Null
    New-ItemProperty -Path "$ClassesRoot\$ext" -Name "(default)" -Value $ProgId -PropertyType String -Force | Out-Null
}

Write-Host "已为当前用户注册 QingMo 文件关联：$ExePath"
Write-Host "扩展名: $($Extensions -join ', ')"
Write-Host "卸载请运行: powershell -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Unregister"
