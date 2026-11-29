# Grand Coop IV - Windows Dedicated Server Setup Script
# Installs the standalone GrandCoopIV.Server.exe binary, copies the server-streamed
# client\GrandCoopIV.Client.dll payload, and writes a friends-only
# GrandCoopIV.Server.ini config without overwriting existing settings.

[CmdletBinding()]
param(
    [string]$ServerDir = "",
    [switch]$Yes
)

$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$GrandCoopApiUrl = "https://api.github.com/repos/BreadChaser/GrandCoopIV/releases/latest"
$UserAgent       = "GrandCoopIV-Setup"
$ScriptDir       = Split-Path -Parent $MyInvocation.MyCommand.Path
$RepoRoot        = Split-Path -Parent $ScriptDir

$DefaultServerIni = @'
; Grand Coop IV Dedicated Server Configuration
; Edit these values to customize your private co-op session.

[Server]
Port=4498
MaxPlayers=8
ServerName=Grand Coop IV Server
HostUsername=
PreferLocalhostHost=true
AutoAssignFirstHost=true
AllowLiveHostSwap=true
DebugTelemetry=false
ClientPayloadPath=client/GrandCoopIV.Client.dll
'@

function Write-Header([string]$Text) {
    Write-Host ""
    Write-Host "============================================================" -ForegroundColor Cyan
    Write-Host "  $Text" -ForegroundColor Cyan
    Write-Host "============================================================" -ForegroundColor Cyan
}

function Write-Step([string]$Text) {
    Write-Host ""
    Write-Host "==> $Text" -ForegroundColor Yellow
}

function Invoke-GitHubReleaseApi([string]$Url) {
    $headers = @{
        "User-Agent" = $UserAgent
        "Accept"     = "application/vnd.github+json"
    }
    return Invoke-RestMethod -Uri $Url -Headers $headers -Method Get
}

function Download-File([string]$Url, [string]$OutFile) {
    $headers = @{ "User-Agent" = $UserAgent }
    Invoke-WebRequest -Uri $Url -OutFile $OutFile -Headers $headers -UseBasicParsing
}

function Find-LocalServerExe {
    $candidates = @(
        (Join-Path $RepoRoot "server\windows\GrandCoopIV.Server.exe"),
        (Join-Path $RepoRoot "dist\server\windows\GrandCoopIV.Server.exe"),
        (Join-Path $RepoRoot "server\GrandCoopIV.Server.exe"),
        (Join-Path $ScriptDir "GrandCoopIV.Server.exe")
    )
    foreach ($cand in $candidates) {
        if (Test-Path -LiteralPath $cand) {
            return $cand
        }
    }
    return $null
}

function Find-LocalClientDll {
    $candidates = @(
        (Join-Path $RepoRoot "server\windows\client\GrandCoopIV.Client.dll"),
        (Join-Path $RepoRoot "server\linux\client\GrandCoopIV.Client.dll"),
        (Join-Path $RepoRoot "client\GrandCoopIV.Client.dll"),
        (Join-Path $RepoRoot "dist\server\windows\client\GrandCoopIV.Client.dll"),
        (Join-Path $RepoRoot "dist\server\linux\client\GrandCoopIV.Client.dll"),
        (Join-Path $RepoRoot "dist\client\GrandCoopIV.Client.dll"),
        (Join-Path $ScriptDir "GrandCoopIV.Client.dll")
    )
    foreach ($cand in $candidates) {
        if (Test-Path -LiteralPath $cand) {
            return $cand
        }
    }
    return $null
}

function Find-LocalServerIni {
    $candidates = @(
        (Join-Path $RepoRoot "server-template\GrandCoopIV.Server.ini"),
        (Join-Path $RepoRoot "server\windows\GrandCoopIV.Server.ini"),
        (Join-Path $RepoRoot "dist\server\windows\GrandCoopIV.Server.ini")
    )
    foreach ($cand in $candidates) {
        if (Test-Path -LiteralPath $cand) {
            return $cand
        }
    }
    return $null
}

$script:GcExtractDir = $null
function Ensure-ReleaseExtract([string]$TempRoot) {
    if ($script:GcExtractDir -and (Test-Path -LiteralPath $script:GcExtractDir)) {
        return $script:GcExtractDir
    }
    Write-Host "  Fetching latest GitHub release..."
    $gcRelease = Invoke-GitHubReleaseApi $GrandCoopApiUrl
    $gcAsset = $gcRelease.assets | Where-Object { $_.name -like "GrandCoopIV*.zip" } | Select-Object -First 1
    if (-not $gcAsset) {
        $gcAsset = $gcRelease.assets | Where-Object { $_.name -like "*.zip" } | Select-Object -First 1
    }
    if (-not $gcAsset) {
        throw "Could not find a .zip asset in the latest GrandCoopIV release."
    }

    Write-Host "  Release: $($gcRelease.tag_name) ($($gcAsset.name))"
    $gcZip = Join-Path $TempRoot $gcAsset.name
    $gcExtract = Join-Path $TempRoot "grandcoopiv"
    Download-File $gcAsset.browser_download_url $gcZip
    Expand-Archive -LiteralPath $gcZip -DestinationPath $gcExtract -Force
    $script:GcExtractDir = $gcExtract
    return $script:GcExtractDir
}

Write-Header "Grand Coop IV - Dedicated Server Setup (Windows)"
Write-Host "Only ONE person runs the dedicated server (zero runtime dependencies)."
Write-Host "Every player installs the permanent one-time GrandCoopIV.asi loader in GTAIV\plugins\;"
Write-Host "client updates stream automatically from this server's client\GrandCoopIV.Client.dll."

if ([string]::IsNullOrWhiteSpace($ServerDir)) {
    $defaultDir = Join-Path (Get-Location).Path "grandcoopiv-server"
    if ($Yes) {
        $ServerDir = $defaultDir
    } else {
        $entered = Read-Host "Target server directory [$defaultDir]"
        if ([string]::IsNullOrWhiteSpace($entered)) {
            $ServerDir = $defaultDir
        } else {
            $ServerDir = $entered.Trim().Trim('"')
        }
    }
} else {
    $ServerDir = $ServerDir.Trim().Trim('"')
}

$ServerDir = [System.IO.Path]::GetFullPath($ServerDir)
New-Item -ItemType Directory -Path $ServerDir -Force | Out-Null
Write-Host "Using server directory: $ServerDir" -ForegroundColor Green

$tempRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("grandcoopiv-server-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null

$exeDest       = Join-Path $ServerDir "GrandCoopIV.Server.exe"
$clientDir     = Join-Path $ServerDir "client"
$clientDllDest = Join-Path $clientDir "GrandCoopIV.Client.dll"
$iniDest       = Join-Path $ServerDir "GrandCoopIV.Server.ini"

try {
    # ------------------------------------------------------------------
    # 1. Install GrandCoopIV.Server.exe
    # ------------------------------------------------------------------
    Write-Step "Installing GrandCoopIV.Server.exe..."
    $localExe = Find-LocalServerExe
    if ($localExe) {
        Write-Host "  Using local binary: $localExe"
        Copy-Item -LiteralPath $localExe -Destination $exeDest -Force
        Write-Host "  Installed -> $exeDest" -ForegroundColor Green
    } else {
        Write-Host "  Local server binary not found."
        $gcExtract = Ensure-ReleaseExtract $tempRoot
        $foundExe = Get-ChildItem -LiteralPath $gcExtract -Recurse -File | Where-Object { $_.Name -ieq "GrandCoopIV.Server.exe" } | Select-Object -First 1
        if (-not $foundExe) {
            throw "Could not locate GrandCoopIV.Server.exe inside downloaded GrandCoopIV archive."
        }
        Copy-Item -LiteralPath $foundExe.FullName -Destination $exeDest -Force
        Write-Host "  Installed -> $exeDest" -ForegroundColor Green
    }

    # ------------------------------------------------------------------
    # 2. Install client\GrandCoopIV.Client.dll (server-streamed payload)
    # ------------------------------------------------------------------
    Write-Step "Installing client\GrandCoopIV.Client.dll (server-streamed client payload)..."
    New-Item -ItemType Directory -Path $clientDir -Force | Out-Null
    $localDll = Find-LocalClientDll
    if ($localDll) {
        Write-Host "  Using local payload: $localDll"
        Copy-Item -LiteralPath $localDll -Destination $clientDllDest -Force
        Write-Host "  Installed -> $clientDllDest" -ForegroundColor Green
    } else {
        Write-Host "  Local GrandCoopIV.Client.dll not found."
        $gcExtract = Ensure-ReleaseExtract $tempRoot
        $foundDll = Get-ChildItem -LiteralPath $gcExtract -Recurse -File | Where-Object { $_.Name -ieq "GrandCoopIV.Client.dll" } | Select-Object -First 1
        if (-not $foundDll) {
            throw "Could not locate GrandCoopIV.Client.dll inside downloaded GrandCoopIV archive."
        }
        Copy-Item -LiteralPath $foundDll.FullName -Destination $clientDllDest -Force
        Write-Host "  Installed -> $clientDllDest" -ForegroundColor Green
    }

    # ------------------------------------------------------------------
    # 3. Write Friends-Only GrandCoopIV.Server.ini (non-destructive)
    # ------------------------------------------------------------------
    Write-Step "Writing friends-only server config..."
    $writeIt = $true
    if (Test-Path -LiteralPath $iniDest) {
        if ($Yes) {
            Write-Host "  Keeping existing GrandCoopIV.Server.ini ($iniDest)" -ForegroundColor DarkYellow
            $writeIt = $false
        } else {
            $ans = Read-Host "GrandCoopIV.Server.ini already exists at '$iniDest'. Overwrite with template? (y/N)"
            if ($ans -notmatch '^[Yy]') {
                Write-Host "  Keeping existing GrandCoopIV.Server.ini." -ForegroundColor DarkYellow
                $writeIt = $false
            }
        }
    }

    if ($writeIt) {
        $localIni = Find-LocalServerIni
        if ($localIni) {
            Copy-Item -LiteralPath $localIni -Destination $iniDest -Force
            $iniRaw = Get-Content -LiteralPath $iniDest -Raw -ErrorAction SilentlyContinue
            if ($iniRaw -notmatch '(?im)^ClientPayloadPath=') {
                $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
                [System.IO.File]::WriteAllText($iniDest, ($iniRaw.TrimEnd() + "`nClientPayloadPath=client/GrandCoopIV.Client.dll`n"), $utf8NoBom)
            }
        } else {
            $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
            [System.IO.File]::WriteAllText($iniDest, ($DefaultServerIni.TrimEnd() + "`n"), $utf8NoBom)
        }
        Write-Host "  Wrote GrandCoopIV.Server.ini -> $iniDest" -ForegroundColor Green
    } else {
        $existingIniRaw = Get-Content -LiteralPath $iniDest -Raw -ErrorAction SilentlyContinue
        if ($existingIniRaw -notmatch '(?im)^ClientPayloadPath=') {
            Write-Host "  Note: Existing GrandCoopIV.Server.ini has no ClientPayloadPath key (defaults to client/GrandCoopIV.Client.dll)." -ForegroundColor DarkYellow
        }
    }
}
finally {
    if (Test-Path -LiteralPath $tempRoot) {
        Remove-Item -LiteralPath $tempRoot -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# ----------------------------------------------------------------------
# 4. Verification Checklist
# ----------------------------------------------------------------------
Write-Header "Verification Checklist ($ServerDir)"

$checks = @(
    @{ Label = "GrandCoopIV.Server.exe";                                        Ok = (Test-Path -LiteralPath $exeDest) },
    @{ Label = "GrandCoopIV.Server.ini";                                        Ok = (Test-Path -LiteralPath $iniDest) },
    @{ Label = "client\GrandCoopIV.Client.dll (server-streamed client payload)"; Ok = (Test-Path -LiteralPath $clientDllDest) }
)

$missingCount = 0
foreach ($item in $checks) {
    if ($item.Ok) {
        Write-Host ("  [OK]      " + $item.Label) -ForegroundColor Green
    } else {
        Write-Host ("  [MISSING] " + $item.Label) -ForegroundColor Red
        $missingCount++
    }
}

# ----------------------------------------------------------------------
# 5. Next Steps & Friends-Only Reminder
# ----------------------------------------------------------------------
Write-Step "Next steps"
Write-Host "  1. Start the dedicated server:"
Write-Host "       cd `"$ServerDir`"" -ForegroundColor Cyan
Write-Host "       .\GrandCoopIV.Server.exe" -ForegroundColor Cyan
Write-Host "     Look for '[GrandCoopIV] Listening on UDP 0.0.0.0:4498' in the console."
Write-Host ""
Write-Host "  2. Let friends connect (pick one):"
Write-Host "     - Port forwarding: forward UDP port 4498 on your router and allow UDP 4498"
Write-Host "       through Windows Firewall, then share <your-public-ip> (port 4498)."
Write-Host "     - Mesh VPN (no router config): install Tailscale or ZeroTier on everyone's PC"
Write-Host "       and connect via <vpn-ip> (port 4498)."
Write-Host "     - Connecting from the same PC as the server: 127.0.0.1 (port 4498)"
Write-Host ""
Write-Host "  3. Updating clients later (zero restart):"
Write-Host "     Drop a new GrandCoopIV.Client.dll into `"$clientDir\`" at any time."
Write-Host "     The server detects the update within ~2 seconds and live hot-reloads"
Write-Host "     connected players without restarting GTA IV or the server."
Write-Host ""
Write-Host "  [SECURITY REMINDER - TRUSTED FRIENDS ONLY]" -ForegroundColor Yellow
Write-Host "  Grand Coop IV is built for private co-op sessions with trusted friends."
Write-Host "  - This server automatically streams and loads a native client DLL"
Write-Host "    (GrandCoopIV.Client.dll) directly into GTA IV. Players should ONLY"
Write-Host "    connect to servers run by people they completely trust."
Write-Host "  - There is no authentication, no anti-cheat, and no permission system --"
Write-Host "    any connected player can claim Host, trigger teleports/regroups, or"
Write-Host "    overwrite saved character profiles by username. Only share your server"
Write-Host "    IP or VPN with people you trust."
