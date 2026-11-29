# Grand Coop IV - Windows Client Setup Script
# Detects GTA IV: The Complete Edition (1.2.0.59), checks FusionFix / dinput8.dll,
# installs the permanent one-time GrandCoopIV.asi loader into GTAIV\plugins\
# (future client updates stream automatically from the server on join),
# writes GrandCoopIV.ini non-destructively, and verifies every required file.

[CmdletBinding()]
param(
    [string]$GameDir = "",
    [string]$ServerIp = "",
    [string]$Username = "",
    [switch]$InstallFusionFix,
    [switch]$Yes
)

$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$GrandCoopApiUrl      = "https://api.github.com/repos/BreadChaser/GrandCoopIV/releases/latest"
$FusionFixApiUrl      = "https://api.github.com/repos/ThirteenAG/GTAIV.EFLC.FusionFix/releases/latest"
$FusionFixReleasesUrl = "https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix/releases/latest"
$AsiLoaderReleasesUrl = "https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/latest"
$UserAgent            = "GrandCoopIV-Setup"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RepoRoot  = Split-Path -Parent $ScriptDir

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

function Get-SteamLibraryFolders {
    $steamRoots = New-Object System.Collections.Generic.List[string]

    $regChecks = @(
        @{ Path = "HKCU:\Software\Valve\Steam"; Name = "SteamPath" },
        @{ Path = "HKLM:\SOFTWARE\WOW6432Node\Valve\Steam"; Name = "InstallPath" },
        @{ Path = "HKLM:\SOFTWARE\Valve\Steam"; Name = "InstallPath" }
    )

    foreach ($check in $regChecks) {
        try {
            if (Test-Path -LiteralPath $check.Path) {
                $val = (Get-ItemProperty -LiteralPath $check.Path -Name $check.Name -ErrorAction SilentlyContinue).$($check.Name)
                if (-not [string]::IsNullOrWhiteSpace($val)) {
                    $normalized = $val.Replace("/", "\").TrimEnd("\")
                    if ((Test-Path -LiteralPath $normalized) -and (-not $steamRoots.Contains($normalized))) {
                        $steamRoots.Add($normalized)
                    }
                }
            }
        } catch {
            # Ignore unreadable registry keys
        }
    }

    $libraries = New-Object System.Collections.Generic.List[string]
    foreach ($root in $steamRoots) {
        if (-not $libraries.Contains($root)) {
            $libraries.Add($root)
        }
        $vdfPath = Join-Path $root "steamapps\libraryfolders.vdf"
        if (Test-Path -LiteralPath $vdfPath) {
            try {
                $content = Get-Content -LiteralPath $vdfPath -Raw -ErrorAction SilentlyContinue
                $matches = [regex]::Matches($content, '"path"\s+"([^"]+)"')
                foreach ($m in $matches) {
                    $libPath = $m.Groups[1].Value.Replace("\\", "\").Replace("/", "\").TrimEnd("\")
                    if ((Test-Path -LiteralPath $libPath) -and (-not $libraries.Contains($libPath))) {
                        $libraries.Add($libPath)
                    }
                }
            } catch {
                # Ignore malformed VDF
            }
        }
    }

    return $libraries
}

function Find-GtaIVDir {
    $candidates = New-Object System.Collections.Generic.List[string]

    foreach ($lib in (Get-SteamLibraryFolders)) {
        $p1 = Join-Path $lib "steamapps\common\Grand Theft Auto IV\GTAIV"
        $p2 = Join-Path $lib "steamapps\common\Grand Theft Auto IV"
        if (-not $candidates.Contains($p1)) { $candidates.Add($p1) }
        if (-not $candidates.Contains($p2)) { $candidates.Add($p2) }
    }

    $rockstarReg = @(
        "HKLM:\SOFTWARE\WOW6432Node\Rockstar Games\Grand Theft Auto IV",
        "HKLM:\SOFTWARE\Rockstar Games\Grand Theft Auto IV"
    )
    foreach ($rp in $rockstarReg) {
        try {
            if (Test-Path -LiteralPath $rp) {
                $folder = (Get-ItemProperty -LiteralPath $rp -Name "InstallFolder" -ErrorAction SilentlyContinue).InstallFolder
                if (-not [string]::IsNullOrWhiteSpace($folder)) {
                    $norm = $folder.Replace("/", "\").TrimEnd("\")
                    $sub = Join-Path $norm "GTAIV"
                    if (-not $candidates.Contains($sub)) { $candidates.Add($sub) }
                    if (-not $candidates.Contains($norm)) { $candidates.Add($norm) }
                }
            }
        } catch {
            # Ignore unreadable registry keys
        }
    }

    $defaults = @(
        "C:\Program Files (x86)\Steam\steamapps\common\Grand Theft Auto IV\GTAIV",
        "C:\Program Files\Steam\steamapps\common\Grand Theft Auto IV\GTAIV",
        "D:\SteamLibrary\steamapps\common\Grand Theft Auto IV\GTAIV",
        "E:\SteamLibrary\steamapps\common\Grand Theft Auto IV\GTAIV",
        "C:\Program Files\Rockstar Games\Grand Theft Auto IV\GTAIV",
        "C:\Program Files\Rockstar Games\Grand Theft Auto IV",
        "C:\Program Files (x86)\Rockstar Games\Grand Theft Auto IV\GTAIV",
        "C:\Program Files\Epic Games\GTAIV\GTAIV",
        "D:\Games\Grand Theft Auto IV\GTAIV"
    )
    foreach ($p in $defaults) {
        if (-not $candidates.Contains($p)) { $candidates.Add($p) }
    }

    foreach ($dir in $candidates) {
        if ((Test-Path -LiteralPath $dir) -and (Test-Path -LiteralPath (Join-Path $dir "GTAIV.exe"))) {
            return $dir
        }
    }

    return $null
}

function Find-LocalAsi {
    $candidates = @(
        (Join-Path $RepoRoot "client\GrandCoopIV.asi"),
        (Join-Path $RepoRoot "dist\client\GrandCoopIV.asi"),
        (Join-Path $ScriptDir "GrandCoopIV.asi"),
        (Join-Path $RepoRoot "GrandCoopIV.asi")
    )
    foreach ($cand in $candidates) {
        if (Test-Path -LiteralPath $cand) {
            return $cand
        }
    }
    return $null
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

function Copy-TreeMerge([string]$SourceDir, [string]$DestDir) {
    $srcFull = [System.IO.Path]::GetFullPath($SourceDir).TrimEnd("\")
    New-Item -ItemType Directory -Path $DestDir -Force | Out-Null
    Get-ChildItem -LiteralPath $srcFull -Recurse -File | ForEach-Object {
        $rel = $_.FullName.Substring($srcFull.Length).TrimStart("\")
        $target = Join-Path $DestDir $rel
        $targetParent = Split-Path -Parent $target
        if (-not (Test-Path -LiteralPath $targetParent)) {
            New-Item -ItemType Directory -Path $targetParent -Force | Out-Null
        }
        Copy-Item -LiteralPath $_.FullName -Destination $target -Force
    }
}

function Install-FusionFix([string]$TargetDir, [string]$TempRoot) {
    Write-Step "Downloading latest GTAIV.EFLC.FusionFix..."
    $ffRelease = Invoke-GitHubReleaseApi $FusionFixApiUrl
    $ffAsset = $ffRelease.assets | Where-Object { $_.name -like "*FusionFix*.zip" } | Select-Object -First 1
    if (-not $ffAsset) {
        $ffAsset = $ffRelease.assets | Where-Object { $_.name -like "*.zip" } | Select-Object -First 1
    }
    if (-not $ffAsset) {
        throw "Could not find a .zip asset in the latest GTAIV.EFLC.FusionFix release."
    }

    Write-Host "  Release: $($ffRelease.tag_name) ($($ffAsset.name))"
    $ffZip = Join-Path $TempRoot $ffAsset.name
    $ffExtract = Join-Path $TempRoot "fusionfix"
    Download-File $ffAsset.browser_download_url $ffZip
    Expand-Archive -LiteralPath $ffZip -DestinationPath $ffExtract -Force

    $ffSource = $ffExtract
    $nestedGtaiv = Join-Path $ffExtract "GTAIV"
    if (Test-Path -LiteralPath $nestedGtaiv) {
        $ffSource = $nestedGtaiv
    }

    Copy-TreeMerge $ffSource $TargetDir
    Write-Host "  Installed FusionFix (and dinput8.dll) into $TargetDir" -ForegroundColor Green
}

function Resolve-TargetGameDir {
    if (-not [string]::IsNullOrWhiteSpace($GameDir)) {
        return $GameDir.Trim().Trim('"')
    }

    $detected = Find-GtaIVDir
    if ($detected) {
        Write-Host "Detected GTA IV folder:" -ForegroundColor Green
        Write-Host "  $detected"
        if ($Yes) {
            return $detected
        }
        $inputPath = Read-Host "Press Enter to use this folder, or paste another GTAIV path"
        if ([string]::IsNullOrWhiteSpace($inputPath)) {
            return $detected
        }
        return $inputPath.Trim().Trim('"')
    }

    Write-Host "Could not auto-detect your GTA IV folder." -ForegroundColor Yellow
    if ($Yes) {
        throw "GTA IV folder not found. Re-run with -GameDir '<path to Grand Theft Auto IV\GTAIV>'."
    }

    $entered = Read-Host "Enter the full path to your GTAIV folder (containing GTAIV.exe)"
    if ([string]::IsNullOrWhiteSpace($entered)) {
        throw "No GTA IV folder provided. Aborting."
    }
    return $entered.Trim().Trim('"')
}

Write-Header "Grand Coop IV - Client Setup (Windows)"
Write-Host "Installs the permanent one-time GrandCoopIV.asi loader into GTAIV\plugins\."
Write-Host "Future client updates stream automatically from the server on join (no manual updates)."
Write-Host "Targets GTA IV: The Complete Edition (1.2.0.59) - no downgrade required."

$targetDir = Resolve-TargetGameDir

# If user pointed to the parent "Grand Theft Auto IV" directory, step into GTAIV\
$nestedDir = Join-Path $targetDir "GTAIV"
if ((Test-Path -LiteralPath (Join-Path $nestedDir "GTAIV.exe")) -and (-not (Test-Path -LiteralPath (Join-Path $targetDir "GTAIV.exe")))) {
    $targetDir = $nestedDir
}

if (-not (Test-Path -LiteralPath $targetDir)) {
    throw "Directory does not exist: $targetDir"
}

$targetDir = [System.IO.Path]::GetFullPath($targetDir)

if (-not (Test-Path -LiteralPath (Join-Path $targetDir "GTAIV.exe"))) {
    Write-Host ""
    Write-Host "[WARNING] GTAIV.exe was not found in: $targetDir" -ForegroundColor Yellow
    if (-not $Yes) {
        $confirm = Read-Host "Continue anyway? (y/N)"
        if ($confirm -notmatch '^[Yy]') {
            Write-Host "Cancelled."
            exit 1
        }
    }
}

$tempRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("grandcoopiv-client-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null

$pluginsDir = Join-Path $targetDir "plugins"
$asiDest    = Join-Path $pluginsDir "GrandCoopIV.asi"
$iniDest    = Join-Path $pluginsDir "GrandCoopIV.ini"

try {
    # ------------------------------------------------------------------
    # 1. Check ASI Loader (FusionFix dinput8.dll)
    # ------------------------------------------------------------------
    Write-Step "Checking ASI Loader (dinput8.dll / FusionFix)..."
    $dinputPath = Join-Path $targetDir "dinput8.dll"
    if (Test-Path -LiteralPath $dinputPath) {
        Write-Host "  dinput8.dll is already present." -ForegroundColor Green
    } else {
        Write-Host "  dinput8.dll was not found in: $targetDir" -ForegroundColor Yellow
        Write-Host "  Grand Coop IV loads via FusionFix's Ultimate ASI Loader (dinput8.dll)."
        $wantFf = $false
        if ($InstallFusionFix) {
            $wantFf = $true
        } elseif (-not $Yes) {
            $ffAns = Read-Host "Download and install the latest GTAIV.EFLC.FusionFix (includes dinput8.dll)? (Y/n)"
            if ([string]::IsNullOrWhiteSpace($ffAns) -or ($ffAns -match '^[Yy]')) {
                $wantFf = $true
            }
        }

        if ($wantFf) {
            try {
                Install-FusionFix $targetDir $tempRoot
            } catch {
                Write-Host "  [WARNING] Automatic FusionFix install failed: $($_.Exception.Message)" -ForegroundColor Yellow
                Write-Host "  Install FusionFix manually from:" -ForegroundColor Yellow
                Write-Host "    $FusionFixReleasesUrl" -ForegroundColor Cyan
                Write-Host "  Or drop 32-bit dinput8.dll from Ultimate ASI Loader:" -ForegroundColor Yellow
                Write-Host "    $AsiLoaderReleasesUrl" -ForegroundColor Cyan
            }
        } else {
            Write-Host ""
            Write-Host "  To install an ASI loader manually, extract FusionFix into ${targetDir}:"
            Write-Host "    $FusionFixReleasesUrl" -ForegroundColor Cyan
            Write-Host "  Or drop 32-bit dinput8.dll from Ultimate ASI Loader into ${targetDir}:"
            Write-Host "    $AsiLoaderReleasesUrl" -ForegroundColor Cyan
        }
    }

    # ------------------------------------------------------------------
    # 2. Install permanent one-time GrandCoopIV.asi loader into GTAIV\plugins\
    # ------------------------------------------------------------------
    Write-Step "Installing permanent one-time GrandCoopIV.asi loader..."
    New-Item -ItemType Directory -Path $pluginsDir -Force | Out-Null

    $localAsi = Find-LocalAsi
    if ($localAsi) {
        Write-Host "  Using local plugin: $localAsi"
        Copy-Item -LiteralPath $localAsi -Destination $asiDest -Force
        Write-Host "  Installed -> $asiDest" -ForegroundColor Green
    } else {
        Write-Host "  Local GrandCoopIV.asi not found; fetching latest GitHub release..."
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

        $foundAsi = Get-ChildItem -LiteralPath $gcExtract -Recurse -File | Where-Object { $_.Name -ieq "GrandCoopIV.asi" } | Select-Object -First 1
        if (-not $foundAsi) {
            throw "Could not locate GrandCoopIV.asi inside downloaded GrandCoopIV archive."
        }
        Copy-Item -LiteralPath $foundAsi.FullName -Destination $asiDest -Force
        Write-Host "  Installed -> $asiDest" -ForegroundColor Green
    }

    # ------------------------------------------------------------------
    # 3. Create GrandCoopIV.ini (non-destructive if already present)
    # ------------------------------------------------------------------
    Write-Step "Configuring plugins\GrandCoopIV.ini..."
    if (Test-Path -LiteralPath $iniDest) {
        Write-Host "  Keeping existing config: $iniDest" -ForegroundColor DarkYellow
    } else {
        $cfgUser = if (-not [string]::IsNullOrWhiteSpace($Username)) { $Username.Trim() } else { "Player" }
        $cfgIp   = if (-not [string]::IsNullOrWhiteSpace($ServerIp)) { $ServerIp.Trim() } else { "127.0.0.1" }

        if (-not $Yes) {
            if ([string]::IsNullOrWhiteSpace($Username)) {
                $inUser = Read-Host "Your co-op username [Player]"
                if (-not [string]::IsNullOrWhiteSpace($inUser)) { $cfgUser = $inUser.Trim() }
            }
            if ([string]::IsNullOrWhiteSpace($ServerIp)) {
                $inIp = Read-Host "Server IP or hostname [127.0.0.1]"
                if (-not [string]::IsNullOrWhiteSpace($inIp)) { $cfgIp = $inIp.Trim() }
            }
        }

        $iniContent = @"
[GrandCoopIV]
ServerIP=$cfgIp
ServerPort=4498
Username=$cfgUser
AutoConnect=false
CleanWorld=true
CutsceneSync=true
PartnerHud=true
AutoFollowHost=true
DebugTelemetry=false
"@
        $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
        [System.IO.File]::WriteAllText($iniDest, ($iniContent.TrimEnd() + "`n"), $utf8NoBom)
        Write-Host "  Created config -> $iniDest (ServerIP=$cfgIp, Username=$cfgUser)" -ForegroundColor Green
    }
}
finally {
    if (Test-Path -LiteralPath $tempRoot) {
        Remove-Item -LiteralPath $tempRoot -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# ----------------------------------------------------------------------
# 4. Final Verification Checklist
# ----------------------------------------------------------------------
Write-Header "Verification Checklist ($targetDir)"

$checks = @(
    @{ Label = "GTAIV.exe (GTA IV Complete Edition)";                   Ok = (Test-Path -LiteralPath (Join-Path $targetDir "GTAIV.exe")) },
    @{ Label = "dinput8.dll (FusionFix / Ultimate ASI Loader)";         Ok = (Test-Path -LiteralPath (Join-Path $targetDir "dinput8.dll")) },
    @{ Label = "plugins\GrandCoopIV.asi (permanent one-time loader)";   Ok = (Test-Path -LiteralPath $asiDest) },
    @{ Label = "plugins\GrandCoopIV.ini";                               Ok = (Test-Path -LiteralPath $iniDest) }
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

Write-Host ""
if ($missingCount -eq 0) {
    Write-Host "All client files are in place! Launch GTA IV into Story Mode and press F9 to connect." -ForegroundColor Green
    Write-Host "You won't need to manually update GrandCoopIV.asi -- future client updates stream"
    Write-Host "automatically from the server on join (and hot-reload live without restarting GTA IV)."
} else {
    Write-Host "$missingCount required item(s) still missing (see [MISSING] lines above)." -ForegroundColor Yellow
    Write-Host "Once added, launch GTA IV into Story Mode and press F9 to connect."
}
Write-Host ""
Write-Host "[SECURITY NOTE] Connecting downloads and loads a native client DLL from the server" -ForegroundColor Yellow
Write-Host "into GTA IV. ONLY connect to servers run by people you completely trust." -ForegroundColor Yellow
