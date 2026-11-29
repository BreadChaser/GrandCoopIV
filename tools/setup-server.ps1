# Grand Coop IV - Windows Dedicated Server Setup Script
# Installs the standalone GrandCoopIV.Server.exe binary and writes a friends-only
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

Write-Header "Grand Coop IV - Dedicated Server Setup (Windows)"
Write-Host "Only ONE person runs the dedicated server (zero runtime dependencies)."
Write-Host "Every player (including the host) also needs GrandCoopIV.asi in GTAIV\plugins\."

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

$exeDest = Join-Path $ServerDir "GrandCoopIV.Server.exe"
$iniDest = Join-Path $ServerDir "GrandCoopIV.Server.ini"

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
        Write-Host "  Local server binary not found; fetching latest GitHub release..."
        $gcRelease = Invoke-GitHubReleaseApi $GrandCoopApiUrl
        $gcAsset = $gcRelease.assets | Where-Object { $_.name -like "GrandCoopIV*.zip" } | Select-Object -First 1
        if (-not $gcAsset) {
            $gcAsset = $gcRelease.assets | Where-Object { $_.name -like "*.zip" } | Select-Object -First 1
        }
        if (-not $gcAsset) {
            throw "Could not find a .zip asset in the latest GrandCoopIV release."
        }

        Write-Host "  Release: $($gcRelease.tag_name) ($($gcAsset.name))"
        $gcZip = Join-Path $tempRoot $gcAsset.name
        $gcExtract = Join-Path $tempRoot "grandcoopiv"
        Download-File $gcAsset.browser_download_url $gcZip
        Expand-Archive -LiteralPath $gcZip -DestinationPath $gcExtract -Force

        $foundExe = Get-ChildItem -LiteralPath $gcExtract -Recurse -File | Where-Object { $_.Name -ieq "GrandCoopIV.Server.exe" } | Select-Object -First 1
        if (-not $foundExe) {
            throw "Could not locate GrandCoopIV.Server.exe inside downloaded GrandCoopIV archive."
        }
        Copy-Item -LiteralPath $foundExe.FullName -Destination $exeDest -Force
        Write-Host "  Installed -> $exeDest" -ForegroundColor Green
    }

    # ------------------------------------------------------------------
    # 2. Write Friends-Only GrandCoopIV.Server.ini (non-destructive)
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
        } else {
            $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
            [System.IO.File]::WriteAllText($iniDest, ($DefaultServerIni.TrimEnd() + "`n"), $utf8NoBom)
        }
        Write-Host "  Wrote GrandCoopIV.Server.ini -> $iniDest" -ForegroundColor Green
    }
}
finally {
    if (Test-Path -LiteralPath $tempRoot) {
        Remove-Item -LiteralPath $tempRoot -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# ----------------------------------------------------------------------
# 3. Verification Checklist
# ----------------------------------------------------------------------
Write-Header "Verification Checklist ($ServerDir)"

$checks = @(
    @{ Label = "GrandCoopIV.Server.exe"; Ok = (Test-Path -LiteralPath $exeDest) },
    @{ Label = "GrandCoopIV.Server.ini"; Ok = (Test-Path -LiteralPath $iniDest) }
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
# 4. Next Steps & Friends-Only Reminder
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
Write-Host "  [SECURITY REMINDER - FRIENDS ONLY]" -ForegroundColor Yellow
Write-Host "  Grand Coop IV is built for private co-op sessions with trusted friends."
Write-Host "  There is no authentication, no anti-cheat, and no permission system --"
Write-Host "  any connected player can claim Host, trigger teleports/regroups, or"
Write-Host "  overwrite saved character profiles by username. Only share your server"
Write-Host "  IP or VPN with people you trust."
