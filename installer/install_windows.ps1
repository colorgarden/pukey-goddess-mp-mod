#Requires -Version 5.1
<#
.SYNOPSIS
    《酒鬼女神的酒诡》TCP 联机 Mod Windows 原生安装/卸载器（无需 Python）。
#>
param(
    [switch]$Install,
    [switch]$Uninstall,
    [switch]$Check,
    [switch]$Yes,
    [ValidateSet('host', 'client')]
    [string]$Mode = 'host',
    [string]$HostAddress = '127.0.0.1',
    [ValidateRange(1, 65535)]
    [int]$Port = 27420,
    [string]$PlayerName = 'Player',
    [ValidateSet('redirect', 'block')]
    [string]$SaveMode = 'redirect',
    [string]$GameDir = '',
    [string]$SteamRoot = '',
    [string]$Dll = '',
    [switch]$OverwriteConfig,
    [switch]$RemoveConfig
)

$ErrorActionPreference = 'Stop'
try { [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$script:AppId = '4150720'
$script:AppNameCn = '酒鬼女神的酒诡'
$script:InstallDir = 'PUKEY_GODDESS_SHOT_TRICK'
$script:ShippingExe = 'PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe'
$script:ModDll = 'version.dll'
$script:ModIni = 'pukey_mp.ini'
$script:DefaultPort = 27420

# ---------------------------------------------------------------------------
# Console helpers
# ---------------------------------------------------------------------------

function Write-Info([string]$Message) {
    Write-Host "[信息] $Message" -ForegroundColor Cyan
}

function Write-Ok([string]$Message) {
    Write-Host "[成功] $Message" -ForegroundColor Green
}

function Write-Warn([string]$Message) {
    Write-Host "[警告] $Message" -ForegroundColor Yellow
}

function Write-Err([string]$Message) {
    Write-Host "[错误] $Message" -ForegroundColor Red
}

function Show-Banner {
    Write-Host "============================================================" -ForegroundColor Cyan
    Write-Host "  《酒鬼女神的酒诡》联机 Mod 安装器" -ForegroundColor Cyan
    Write-Host "============================================================" -ForegroundColor Cyan
    Write-Host "⚠️  警告：当前为 Pre-Alpha 测试版本，联机功能仍处于早期阶段，" -ForegroundColor Yellow
    Write-Host "    可能出现崩溃、卡死、同步异常或存档问题。" -ForegroundColor Yellow
    Write-Host "    安装前请备份原版存档！" -ForegroundColor Yellow
    Write-Host "============================================================" -ForegroundColor Cyan
}

function Ask-YesNo([string]$Prompt, [bool]$Default = $false) {
    $suffix = if ($Default) { '[Y/n]' } else { '[y/N]' }
    $answer = Read-Host "$Prompt $suffix"
    if ([string]::IsNullOrWhiteSpace($answer)) { return $Default }
    $clean = $answer.Trim().ToLowerInvariant()
    return ($clean -eq 'y' -or $clean -eq 'yes' -or $clean -eq '是')
}

# ---------------------------------------------------------------------------
# Minimal VDF parser (libraryfolders.vdf modern + legacy formats)
# ---------------------------------------------------------------------------

function Get-VdfTokens([string]$Text) {
    $list = New-Object System.Collections.Generic.List[object]
    $i = 0
    $n = $Text.Length
    while ($i -lt $n) {
        $c = $Text[$i]
        if ([char]::IsWhiteSpace($c)) { $i++; continue }
        if ($c -eq '/' -and ($i + 1) -lt $n -and $Text[$i + 1] -eq '/') {
            while ($i -lt $n -and $Text[$i] -ne "`n") { $i++ }
            continue
        }
        if ($c -eq '{' -or $c -eq '}') {
            [void]$list.Add([pscustomobject]@{ Kind = 'brace'; Text = [string]$c })
            $i++
            continue
        }
        if ($c -eq '"') {
            $i++
            $sb = New-Object System.Text.StringBuilder
            while ($i -lt $n) {
                $ch = $Text[$i]
                if ($ch -eq '\' -and ($i + 1) -lt $n) {
                    $nxt = $Text[$i + 1]
                    if ($nxt -eq '"' -or $nxt -eq '\') {
                        [void]$sb.Append($nxt)
                        $i += 2
                        continue
                    }
                    [void]$sb.Append($ch)
                    $i++
                    continue
                }
                if ($ch -eq '"') { $i++; break }
                [void]$sb.Append($ch)
                $i++
            }
            [void]$list.Add([pscustomobject]@{ Kind = 'string'; Text = $sb.ToString() })
            continue
        }
        $start = $i
        while ($i -lt $n -and -not [char]::IsWhiteSpace($Text[$i]) -and $Text[$i] -ne '{' -and $Text[$i] -ne '}' -and $Text[$i] -ne '"') { $i++ }
        [void]$list.Add([pscustomobject]@{ Kind = 'word'; Text = $Text.Substring($start, $i - $start) })
    }
    return $list
}

function ConvertFrom-VdfText([string]$Text) {
    $tokens = @(Get-VdfTokens $Text)
    $root = New-Object psobject -Property @{
        Key = ''
        Value = $null
        Children = (New-Object System.Collections.Generic.List[object])
    }
    $stack = New-Object System.Collections.Generic.List[object]
    [void]$stack.Add($root)
    $i = 0
    while ($i -lt $tokens.Count) {
        $tok = $tokens[$i]
        if ($tok.Kind -eq 'brace' -and $tok.Text -eq '}') {
            if ($stack.Count -gt 1) { $stack.RemoveAt($stack.Count - 1) }
            $i++
            continue
        }
        if ($tok.Kind -eq 'brace') { $i++; continue }
        if ($tok.Text.StartsWith('[$')) { $i++; continue }
        $key = $tok.Text
        $i++
        if ($i -ge $tokens.Count) { break }
        $nxt = $tokens[$i]
        $node = New-Object psobject -Property @{
            Key = $key
            Value = $null
            Children = (New-Object System.Collections.Generic.List[object])
        }
        $parent = $stack[$stack.Count - 1]
        [void]$parent.Children.Add($node)
        if ($nxt.Kind -eq 'brace' -and $nxt.Text -eq '{') {
            [void]$stack.Add($node)
            $i++
        } else {
            $node.Value = $nxt.Text
            $i++
        }
    }
    return $root
}

function Get-VdfChild($Node, [string]$Key) {
    foreach ($child in $Node.Children) {
        if ($child.Key -ieq $Key) { return $child }
    }
    return $null
}

function Get-LibraryFolders([string]$Root) {
    $result = New-Object System.Collections.Generic.List[string]
    $vdfPath = Join-Path $Root 'steamapps\libraryfolders.vdf'
    if (-not (Test-Path -LiteralPath $vdfPath -PathType Leaf)) { return $result }
    try {
        $text = [System.IO.File]::ReadAllText($vdfPath)
        $rootNode = ConvertFrom-VdfText $text
        $container = $null
        foreach ($child in $rootNode.Children) {
            if ($child.Key -ieq 'libraryfolders') { $container = $child; break }
        }
        if ($null -eq $container) { $container = $rootNode }
        foreach ($entry in $container.Children) {
            if ($entry.Children.Count -gt 0) {
                $pathNode = Get-VdfChild $entry 'path'
                if ($null -ne $pathNode -and -not [string]::IsNullOrWhiteSpace($pathNode.Value)) {
                    [void]$result.Add($pathNode.Value)
                }
            } elseif ($entry.Key -match '^\d+$' -and -not [string]::IsNullOrWhiteSpace($entry.Value)) {
                [void]$result.Add($entry.Value)
            }
        }
    } catch { }
    return $result
}

# ---------------------------------------------------------------------------
# Steam / game discovery
# ---------------------------------------------------------------------------

function Get-SteamRoots([string]$Override = '') {
    $candidates = New-Object System.Collections.Generic.List[string]
    if (-not [string]::IsNullOrWhiteSpace($Override)) {
        [void]$candidates.Add($Override.Trim())
    } else {
        $registryLookups = @(
            @{ Path = 'HKCU:\Software\Valve\Steam'; Name = 'SteamPath' },
            @{ Path = 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam'; Name = 'InstallPath' },
            @{ Path = 'HKLM:\SOFTWARE\Valve\Steam'; Name = 'InstallPath' }
        )
        foreach ($item in $registryLookups) {
            try {
                $props = Get-ItemProperty -LiteralPath $item.Path -Name $item.Name -ErrorAction Stop
                $value = $props.($item.Name)
                if (-not [string]::IsNullOrWhiteSpace($value)) {
                    [void]$candidates.Add(([string]$value).Replace('/', '\'))
                }
            } catch { }
        }
        [void]$candidates.Add('C:\Program Files (x86)\Steam')
        [void]$candidates.Add('D:\SteamLibrary')
    }
    $result = New-Object System.Collections.Generic.List[string]
    $seen = @{}
    foreach ($candidate in $candidates) {
        if ([string]::IsNullOrWhiteSpace($candidate)) { continue }
        if (-not (Test-Path -LiteralPath $candidate -PathType Container)) { continue }
        $full = [System.IO.Path]::GetFullPath($candidate).TrimEnd('\').ToLowerInvariant()
        if ($seen.ContainsKey($full)) { continue }
        $seen[$full] = $true
        [void]$result.Add($candidate)
    }
    return $result
}

function Get-Libraries([string[]]$Roots) {
    $result = New-Object System.Collections.Generic.List[string]
    $seen = @{}
    $queue = New-Object System.Collections.Generic.Queue[string]
    foreach ($root in $Roots) {
        if (-not [string]::IsNullOrWhiteSpace($root)) { $queue.Enqueue($root) }
    }
    while ($queue.Count -gt 0) {
        $current = $queue.Dequeue()
        $key = $current.ToLowerInvariant()
        if ($seen.ContainsKey($key)) { continue }
        if (-not (Test-Path -LiteralPath $current -PathType Container)) { continue }
        $seen[$key] = $true
        [void]$result.Add($current)
        foreach ($lib in @(Get-LibraryFolders $current)) {
            if ([string]::IsNullOrWhiteSpace($lib)) { continue }
            $clean = $lib.Trim()
            if (-not $seen.ContainsKey($clean.ToLowerInvariant())) {
                $queue.Enqueue($clean)
            }
        }
    }
    return $result
}

function Resolve-GameDirOverride([string]$Value) {
    $base = $Value.Trim().TrimEnd('\', '/')
    $candidates = @(
        $base,
        (Join-Path $base "$InstallDir\Binaries\Win64"),
        (Join-Path $base 'Binaries\Win64'),
        (Join-Path $base "$InstallDir\$InstallDir\Binaries\Win64")
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath (Join-Path $candidate $ShippingExe) -PathType Leaf) {
            return $candidate
        }
    }
    return $null
}

function Get-GameDirs([string[]]$Roots) {
    $result = New-Object System.Collections.Generic.List[string]
    $seen = @{}
    foreach ($lib in @(Get-Libraries $Roots)) {
        $win64 = Join-Path $lib "steamapps\common\$InstallDir\$InstallDir\Binaries\Win64"
        $exe = Join-Path $win64 $ShippingExe
        if (Test-Path -LiteralPath $exe -PathType Leaf) {
            $key = $win64.ToLowerInvariant()
            if (-not $seen.ContainsKey($key)) {
                $seen[$key] = $true
                [void]$result.Add($win64)
            }
        }
    }
    return $result
}

function Find-DllPath([string]$Override) {
    if (-not [string]::IsNullOrWhiteSpace($Override)) {
        if (Test-Path -LiteralPath $Override -PathType Leaf) {
            return @{ Path = $Override; Source = '命令行指定 (-Dll)' }
        }
        Write-Warn "指定的 version.dll 不存在: $Override"
        return $null
    }
    $scriptDir = $PSScriptRoot
    if ([string]::IsNullOrWhiteSpace($scriptDir)) {
        $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
    }
    $candidates = @(
        @{ Path = (Join-Path $scriptDir '..\build\version.dll'); Source = '项目构建目录 (build\version.dll)' },
        @{ Path = (Join-Path $scriptDir '..\version.dll'); Source = '安装包根目录 (version.dll)' },
        @{ Path = (Join-Path $scriptDir 'version.dll'); Source = '安装器同目录 (version.dll)' }
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate.Path -PathType Leaf) {
            return @{
                Path = [System.IO.Path]::GetFullPath($candidate.Path)
                Source = $candidate.Source
            }
        }
    }
    return $null
}

# ---------------------------------------------------------------------------
# Config file generation & parsing
# ---------------------------------------------------------------------------

function New-IniContent([string]$ModeValue, [string]$HostValue, [int]$PortValue, [string]$NameValue, [string]$SaveModeValue) {
    $modeClean = $ModeValue.Trim().ToLowerInvariant()
    if ($modeClean -notin @('host', 'client')) { $modeClean = 'host' }
    $saveClean = $SaveModeValue.Trim().ToLowerInvariant()
    if ($saveClean -notin @('redirect', 'block')) { $saveClean = 'redirect' }
    $hostClean = ($HostValue -replace "[\r\n]", '').Trim()
    if ([string]::IsNullOrWhiteSpace($hostClean)) { $hostClean = '127.0.0.1' }
    $nameClean = ($NameValue -replace "[\r\n]", ' ').Trim()
    if ([string]::IsNullOrWhiteSpace($nameClean)) { $nameClean = 'Player' }
    if ($nameClean.Length -gt 31) { $nameClean = $nameClean.Substring(0, 31) }
    if ($PortValue -lt 1 -or $PortValue -gt 65535) { $PortValue = $DefaultPort }

    $content = @"
; 《酒鬼女神的酒诡》联机 Mod 配置文件
; 按 F8 打开/关闭联机控制面板，按 F9 强制同步棋盘/状态
; 联机存档默认隔离到 SaveGames_MP，不会影响原版单人存档

[Meta]
ConfigVersion=2

[Network]
; 联机模式：host = 主机（创建房间），client = 客户端（加入房间）
Mode=$modeClean
; 主机 IP 地址（客户端填写主机的局域网/公网 IP；主机可保持 127.0.0.1）
Host=$hostClean
; TCP 端口（主机与客户端必须一致，默认 27420）
Port=$PortValue
; 玩家显示名称（最长 31 个字符）
PlayerName=$nameClean
; 断线后自动重连（1 = 开启，0 = 关闭）
AutoReconnect=1
WaitTimeoutMs=45000

[Gameplay]
; 以下 7 项同步开关（1 = 同步，0 = 不同步）
SyncBoard=1
SyncCards=1
SyncCoins=1
SyncCoinFlip=1
SyncFamRules=1
SyncAlcohol=1
SyncSouls=1
; 公平 PvP（1 = 开启）
FairPvP=1
FallbackToAIOnTimeout=1
ShowOverlayOnStart=1

[Isolation]
; 存档保护（1 = 开启）：联机时不写入原版单人存档
SaveGuard=1
; 存档模式：redirect = 隔离到联机存档目录（推荐），block = 禁止联机写入存档
SaveMode=$saveClean
; 联机存档目录（位于游戏 Saved 目录下）
MPSaveFolder=SaveGames_MP
"@
    return $content
}

function Get-IniValue([string]$Path, [string]$Key) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
    $target = $Key.ToLowerInvariant()
    foreach ($line in [System.IO.File]::ReadAllLines($Path)) {
        $clean = ($line -split ';', 2)[0].Trim()
        if (-not $clean -or $clean.StartsWith('[')) { continue }
        $idx = $clean.IndexOf('=')
        if ($idx -lt 0) { continue }
        if ($clean.Substring(0, $idx).Trim().ToLowerInvariant() -eq $target) {
            return $clean.Substring($idx + 1).Trim()
        }
    }
    return $null
}

# ---------------------------------------------------------------------------
# Install / Uninstall / Check
# ---------------------------------------------------------------------------

function Invoke-Install {
    param(
        [string[]]$Roots,
        [string]$GameDirValue = '',
        [string]$DllValue = '',
        [string]$ModeValue = 'host',
        [string]$HostValue = '127.0.0.1',
        [int]$PortValue = 27420,
        [string]$NameValue = 'Player',
        [string]$SaveModeValue = 'redirect',
        [switch]$Overwrite,
        [switch]$Interactive
    )
    $game = $null
    if (-not [string]::IsNullOrWhiteSpace($GameDirValue)) {
        $game = Resolve-GameDirOverride $GameDirValue
        if ($null -eq $game) {
            Write-Err "指定的游戏目录无效: $GameDirValue（未找到 $ShippingExe）"
            return 1
        }
    } else {
        $found = @(Get-GameDirs $Roots)
        if ($found.Count -eq 0) {
            Write-Err "未找到《$AppNameCn》游戏目录。请确认游戏已通过 Steam 安装，或使用 -GameDir 指定 Binaries\Win64 路径。"
            return 1
        }
        $game = $found[0]
    }
    $exe = Join-Path $game $ShippingExe
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) {
        Write-Err "未找到游戏主程序: $exe"
        return 1
    }
    $dllInfo = Find-DllPath $DllValue
    if ($null -eq $dllInfo) {
        Write-Err "未找到 version.dll。请先构建，或使用 -Dll 指定 DLL 路径。"
        return 1
    }
    Write-Info "游戏目录: $game"
    Write-Info "DLL 来源: $($dllInfo.Path) ($($dllInfo.Source))"
    Write-Info "Steam 根目录: $(if ($Roots.Count -gt 0) { $Roots -join ', ' } else { '(未检测到)' })"

    $destDll = Join-Path $game $ModDll
    $same = $false
    if (Test-Path -LiteralPath $destDll -PathType Leaf) {
        $srcHash = (Get-FileHash -LiteralPath $dllInfo.Path -Algorithm SHA256).Hash
        $dstHash = (Get-FileHash -LiteralPath $destDll -Algorithm SHA256).Hash
        if ($srcHash -eq $dstHash) { $same = $true }
    }
    if ($same) {
        Write-Info "version.dll 已是最新，无需复制: $destDll"
    } else {
        Copy-Item -LiteralPath $dllInfo.Path -Destination $destDll -Force
        Write-Ok "已安装 version.dll -> $destDll"
    }

    $iniPath = Join-Path $game $ModIni
    $writeConfig = $true
    if ((Test-Path -LiteralPath $iniPath -PathType Leaf) -and -not $Overwrite) {
        if ($Interactive) {
            $writeConfig = Ask-YesNo "检测到已有 $ModIni，是否覆盖？" $false
        } else {
            $writeConfig = $false
            Write-Info "检测到已有 $ModIni，保留原配置（如需覆盖请添加 -OverwriteConfig）。"
        }
    }
    if ($writeConfig) {
        $content = New-IniContent $ModeValue $HostValue $PortValue $NameValue $SaveModeValue
        $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
        [System.IO.File]::WriteAllText($iniPath, $content, $utf8NoBom)
        Write-Ok "已写入配置文件: $iniPath"
    } else {
        Write-Info "已保留原配置文件: $iniPath"
    }

    Write-Host ""
    Write-Ok "《$AppNameCn》联机 Mod 安装完成！"
    Write-Info "启动游戏后按 F8 打开联机面板，按 F9 强制同步。"
    Write-Info "⚠️  当前为 Pre-Alpha 版本，联机功能可能不稳定，请自行备份存档。"
    return 0
}

function Invoke-Uninstall {
    param(
        [string[]]$Roots,
        [string]$GameDirValue = '',
        [switch]$RemoveConfigFlag
    )
    $game = $null
    if (-not [string]::IsNullOrWhiteSpace($GameDirValue)) {
        $game = Resolve-GameDirOverride $GameDirValue
        if ($null -eq $game) {
            Write-Warn "指定的游戏目录无效: $GameDirValue"
        }
    } else {
        $found = @(Get-GameDirs $Roots)
        if ($found.Count -gt 0) { $game = $found[0] }
    }
    if ($null -ne $game) {
        Write-Info "游戏目录: $game"
        $dllPath = Join-Path $game $ModDll
        if (Test-Path -LiteralPath $dllPath -PathType Leaf) {
            Remove-Item -LiteralPath $dllPath -Force
            Write-Ok "已移除 $dllPath"
        } else {
            Write-Info "未找到 $dllPath，可能尚未安装。"
        }
        $iniPath = Join-Path $game $ModIni
        if ($RemoveConfigFlag) {
            if (Test-Path -LiteralPath $iniPath -PathType Leaf) {
                Remove-Item -LiteralPath $iniPath -Force
                Write-Ok "已移除 $iniPath"
            } else {
                Write-Info "未找到 $iniPath，无需删除。"
            }
        } else {
            Write-Info "已保留配置文件 $ModIni（如需删除请添加 -RemoveConfig）。"
        }
        Write-Info "已保留原版与联机存档目录，未删除任何存档。"
    } else {
        Write-Warn "未找到游戏目录，跳过 version.dll 清理。可使用 -GameDir 手动指定。"
    }
    Write-Host ""
    Write-Ok "联机 Mod 卸载完成。"
    return 0
}

function Invoke-Check {
    param(
        [string[]]$Roots,
        [string]$GameDirValue = '',
        [string]$DllValue = ''
    )
    Show-Banner
    Write-Host ""
    Write-Host "[1/4] Steam 根目录"
    if ($Roots.Count -eq 0) {
        Write-Host "  (未找到 Steam 根目录)"
    } else {
        foreach ($root in $Roots) { Write-Host "  - $root" }
    }
    Write-Host "[2/4] Steam 库目录与游戏"
    $libraries = @(Get-Libraries $Roots)
    if ($libraries.Count -eq 0) {
        Write-Host "  (未发现 Steam 库)"
    } else {
        foreach ($lib in $libraries) {
            $manifest = Join-Path $lib "steamapps\appmanifest_$AppId.acf"
            $marker = if (Test-Path -LiteralPath $manifest -PathType Leaf) { "含 AppID $AppId 清单" } else { "无 AppID $AppId 清单" }
            Write-Host "  - $lib ($marker)"
        }
    }
    $game = $null
    if (-not [string]::IsNullOrWhiteSpace($GameDirValue)) {
        $game = Resolve-GameDirOverride $GameDirValue
        Write-Info "命令行指定游戏目录: $GameDirValue"
    } else {
        $found = @(Get-GameDirs $Roots)
        if ($found.Count -gt 0) { $game = $found[0] }
    }
    if ($null -ne $game) {
        Write-Ok "游戏目录: $game"
        $exe = Join-Path $game $ShippingExe
        if (Test-Path -LiteralPath $exe -PathType Leaf) {
            Write-Ok "主程序存在: $exe"
        } else {
            Write-Err "未找到主程序: $exe"
        }
        $dllPath = Join-Path $game $ModDll
        if (Test-Path -LiteralPath $dllPath -PathType Leaf) {
            Write-Ok "version.dll: 已安装 ($dllPath)"
        } else {
            Write-Host "  version.dll: 未安装"
        }
        $iniPath = Join-Path $game $ModIni
        if (Test-Path -LiteralPath $iniPath -PathType Leaf) {
            Write-Ok "pukey_mp.ini: 已存在 (Mode=$(Get-IniValue $iniPath 'Mode'), Host=$(Get-IniValue $iniPath 'Host'), Port=$(Get-IniValue $iniPath 'Port'), SaveMode=$(Get-IniValue $iniPath 'SaveMode'), AutoReconnect=$(Get-IniValue $iniPath 'AutoReconnect'))"
        } else {
            Write-Host "  pukey_mp.ini: 未创建"
        }
    } else {
        Write-Err "未找到《$AppNameCn》游戏安装目录。"
    }
    Write-Host "[3/4] 可用 version.dll"
    $dllInfo = Find-DllPath $DllValue
    if ($null -ne $dllInfo) {
        Write-Ok "$($dllInfo.Path) ($($dllInfo.Source))"
    } else {
        Write-Warn "未找到可用的 version.dll（可先构建或使用 -Dll 指定）"
    }
    Write-Host "[4/4] 安装状态"
    if ($null -ne $game) {
        Write-Ok "环境检测完成：已找到游戏，可以安装联机 Mod。"
        return 0
    }
    Write-Err "环境检测结果：未找到游戏，无法自动安装。"
    return 1
}

# ---------------------------------------------------------------------------
# Interactive menu
# ---------------------------------------------------------------------------

function Start-InteractiveMenu([string]$SteamRootValue = '') {
    Show-Banner
    Write-Host " [1] 一键安装联机 Mod"
    Write-Host " [2] 卸载联机 Mod"
    Write-Host " [3] 环境检测"
    Write-Host " [0] 退出"
    Write-Host "============================================================"
    while ($true) {
        $choice = Read-Host "请选择操作 [0-3]"
        if ($null -eq $choice) { break }
        $choice = $choice.Trim()
        if ($choice -eq '1') {
            Write-Host ""
            $roots = @(Get-SteamRoots $SteamRootValue)
            $found = @(Get-GameDirs $roots)
            if ($found.Count -gt 0) { Write-Info "检测到游戏目录: $($found[0])" }

            $modeInput = Read-Host "联机模式 host=主机 / client=客户端 [host]"
            $modeValue = if ([string]::IsNullOrWhiteSpace($modeInput)) { 'host' } else { $modeInput.Trim().ToLowerInvariant() }
            if ($modeValue -notin @('host', 'client')) { Write-Warn "无效模式，保留默认值 host"; $modeValue = 'host' }
            $hostInput = Read-Host "主机地址 [127.0.0.1]"
            $hostValue = if ([string]::IsNullOrWhiteSpace($hostInput)) { '127.0.0.1' } else { $hostInput.Trim() }
            $portInput = Read-Host "TCP 端口 [$DefaultPort]"
            $portValue = $DefaultPort
            if (-not [string]::IsNullOrWhiteSpace($portInput)) {
                $parsed = 0
                if ([int]::TryParse($portInput.Trim(), [ref]$parsed) -and $parsed -ge 1 -and $parsed -le 65535) {
                    $portValue = $parsed
                } else {
                    Write-Warn "端口无效，使用默认值 $DefaultPort"
                }
            }
            $nameInput = Read-Host "玩家名称 [Player]"
            $nameValue = if ([string]::IsNullOrWhiteSpace($nameInput)) { 'Player' } else { $nameInput.Trim() }
            $saveInput = Read-Host "存档模式 redirect=隔离存档 / block=禁止写入 [redirect]"
            $saveValue = if ([string]::IsNullOrWhiteSpace($saveInput)) { 'redirect' } else { $saveInput.Trim().ToLowerInvariant() }
            if ($saveValue -notin @('redirect', 'block')) { Write-Warn "无效存档模式，保留默认值 redirect"; $saveValue = 'redirect' }

            if (Ask-YesNo "确认安装联机 Mod？" $true) {
                $null = Invoke-Install -Roots $roots -GameDirValue $GameDir -DllValue $Dll -ModeValue $modeValue -HostValue $hostValue -PortValue $portValue -NameValue $nameValue -SaveModeValue $saveValue -Overwrite:$OverwriteConfig -Interactive
            } else {
                Write-Info "已取消安装。"
            }
        } elseif ($choice -eq '2') {
            Write-Host ""
            if (Ask-YesNo "确认卸载联机 Mod？将移除 version.dll（不会删除存档）" $false) {
                $roots = @(Get-SteamRoots $SteamRootValue)
                $null = Invoke-Uninstall -Roots $roots -GameDirValue $GameDir -RemoveConfigFlag:$RemoveConfig
            } else {
                Write-Info "已取消卸载。"
            }
        } elseif ($choice -eq '3') {
            Write-Host ""
            $roots = @(Get-SteamRoots $SteamRootValue)
            $null = Invoke-Check -Roots $roots -GameDirValue $GameDir -DllValue $Dll
        } elseif ($choice -eq '0' -or $choice -eq 'q' -or $choice -eq 'Q') {
            Write-Info "再见！祝游戏愉快。"
            return 0
        } else {
            Write-Warn "输入无效，请输入 0-3。"
        }
        Write-Host ""
    }
    return 0
}

# ---------------------------------------------------------------------------
# Entry point
# ---------------------------------------------------------------------------

$exitCode = 0
try {
    if ($Check) {
        $roots = @(Get-SteamRoots $SteamRoot)
        $exitCode = Invoke-Check -Roots $roots -GameDirValue $GameDir -DllValue $Dll
    } elseif ($Uninstall) {
        $roots = @(Get-SteamRoots $SteamRoot)
        $exitCode = Invoke-Uninstall -Roots $roots -GameDirValue $GameDir -RemoveConfigFlag:$RemoveConfig
    } elseif ($Install -or $Yes) {
        $roots = @(Get-SteamRoots $SteamRoot)
        $exitCode = Invoke-Install -Roots $roots -GameDirValue $GameDir -DllValue $Dll -ModeValue $Mode -HostValue $HostAddress -PortValue $Port -NameValue $PlayerName -SaveModeValue $SaveMode -Overwrite:$OverwriteConfig
    } else {
        $exitCode = Start-InteractiveMenu -SteamRootValue $SteamRoot
    }
} catch {
    Write-Err "操作失败: $($_.Exception.Message)"
    $exitCode = 1
}
exit $exitCode
