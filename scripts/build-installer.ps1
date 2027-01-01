<#
.SYNOPSIS
    Builds Windows Audio Control C++ binaries, optional WDK x64 driver package,
    Windows 11 Fluent UI, and packages a single-file WindowsAudioControlSetup-x64.exe installer.
.DESCRIPTION
    Safe on daily Windows 11 hosts: builds and packages artifacts only; performs ZERO
    host driver installation, ZERO PnP changes, and ZERO certificate modifications.
#>
[CmdletBinding()]
param(
    [string]$Version = "0.1.17",
    [string]$BuildDir = "",
    [string]$LdacArchive = "",
    [string]$OutDir = "",
    [switch]$SkipDriverBuild,
    [switch]$SelfContained
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if ([string]::IsNullOrWhiteSpace($OutDir)) {
    $OutDir = Join-Path $RepoRoot "dist"
}
if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $defaultTempBuild = Join-Path $env:TEMP "whbt-kmdf-01a2c439"
    if (Test-Path (Join-Path $defaultTempBuild "CMakeCache.txt")) {
        $BuildDir = $defaultTempBuild
    } else {
        $BuildDir = Join-Path $RepoRoot "build\cmake-x64"
    }
}
if ([string]::IsNullOrWhiteSpace($LdacArchive)) {
    $candidateZip = Join-Path $env:TEMP "ldac-rea-01a2c26d\candidate.zip"
    if (Test-Path $candidateZip) {
        $LdacArchive = $candidateZip
    }
}

$VsCandidates = @(
    "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools",
    "C:\Program Files\Microsoft Visual Studio\18\Insiders",
    "C:\Program Files\Microsoft Visual Studio\18\Enterprise",
    "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools",
    "C:\Program Files\Microsoft Visual Studio\2022\Community"
)
$VsBase = $null
foreach ($cand in $VsCandidates) {
    if ((Test-Path (Join-Path $cand "VC\Auxiliary\Build\vcvars64.bat")) -and
        (Test-Path (Join-Path $cand "MSBuild\Microsoft\VC\v180\Platforms\x64\PlatformToolsets\WindowsKernelModeDriver10.0"))) {
        $VsBase = $cand
        break
    }
}
if (-not $VsBase) {
    foreach ($cand in $VsCandidates) {
        if (Test-Path (Join-Path $cand "VC\Auxiliary\Build\vcvars64.bat")) {
            $VsBase = $cand
            break
        }
    }
}
if (-not $VsBase) {
    $found = Get-ChildItem "C:\Program Files (x86)\Microsoft Visual Studio","C:\Program Files\Microsoft Visual Studio" -Recurse -Filter "vcvars64.bat" -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($found) {
        $VsBase = (Resolve-Path (Join-Path (Split-Path $found.FullName) "..\..\..")).Path
    } else {
        throw "Could not locate Visual Studio vcvars64.bat."
    }
}
$VcVars = Join-Path $VsBase "VC\Auxiliary\Build\vcvars64.bat"
Write-Host "Using Visual Studio toolset: $VsBase" -ForegroundColor DarkGray

$WdkBin = "C:\Program Files (x86)\Windows Kits\10\bin\10.0.28000.0\x86"
$Inf2Cat = Join-Path $WdkBin "inf2cat.exe"
if (-not (Test-Path $Inf2Cat)) {
    $Inf2Cat = "C:\Program Files (x86)\Windows Kits\10\bin\x86\inf2cat.exe"
}
$WdkPackages = Join-Path $RepoRoot "driver\packages"
if (-not (Test-Path $Inf2Cat) -and (Test-Path $WdkPackages)) {
    $Inf2Cat = (Get-ChildItem $WdkPackages -Recurse -Filter "inf2cat.exe" | Select-Object -First 1).FullName
}

function Invoke-VsCmd {
    param([string]$Command)
    $full = "`"$VcVars`" >nul && $Command"
    cmd.exe /d /s /c $full
    if ($LASTEXITCODE -ne 0) {
        throw "Command failed with exit code ${LASTEXITCODE}: $Command"
    }
}

Write-Host "==> [1/5] Building C++ x64 service, CLI, probe, and driver_ctl..." -ForegroundColor Cyan
if (-not (Test-Path (Join-Path $BuildDir "CMakeCache.txt"))) {
    $extra = if ($LdacArchive) { "-DLDAC_ARCHIVE=`"$LdacArchive`"" } else { "" }
    Invoke-VsCmd "cmake -S `"$RepoRoot`" -B `"$BuildDir`" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo $extra"
}
Invoke-VsCmd "cmake --build `"$BuildDir`" --target whbt_svc whbt_ctl pnp_probe whbt_driver_ctl p3_driver_ctl_tests --parallel 4"

$DriverOutDir = Join-Path $RepoRoot "build\WhbtBth"
$DriverIncluded = $false
if (-not $SkipDriverBuild) {
    Write-Host "==> [2/5] Building WDK x64 kernel driver package (WhbtBth.sys + WhbtBth.cat, offline)..." -ForegroundColor Cyan
    $DriverProj = Join-Path $RepoRoot "driver\WhbtBth.vcxproj"
    Invoke-VsCmd "msbuild `"$DriverProj`" /p:Configuration=Release /p:Platform=x64 /m /nologo /v:minimal"

    $PkgDir = Join-Path $DriverOutDir "package"
    New-Item -ItemType Directory -Path $PkgDir -Force | Out-Null
    Copy-Item (Join-Path $DriverOutDir "WhbtBth.sys") $PkgDir -Force
    Copy-Item (Join-Path $RepoRoot "driver\WhbtBth.inf") $PkgDir -Force
    if (Test-Path $Inf2Cat) {
        & $Inf2Cat "/driver:$PkgDir" "/os:10_VB_X64" "/uselocaltime" | Out-Host
        if ($LASTEXITCODE -ne 0) {
            throw "Inf2Cat failed with exit code $LASTEXITCODE"
        }
    }
    if ((Test-Path (Join-Path $PkgDir "WhbtBth.sys")) -and
        (Test-Path (Join-Path $PkgDir "WhbtBth.inf")) -and
        (Test-Path (Join-Path $PkgDir "whbtbth.cat"))) {
        $DriverIncluded = $true
    }
} else {
    Write-Host "==> [2/5] Skipping WDK driver build (-SkipDriverBuild)." -ForegroundColor Yellow
}

$DotnetSdkDir = Split-Path (& dotnet --info | Select-String 'Base Path:' | ForEach-Object { ($_ -split 'Base Path:\s*', 2)[1].Trim() } | Select-Object -First 1) -Parent
$DotnetBasePath = (& dotnet --info | Select-String 'Base Path:' | ForEach-Object { ($_ -split 'Base Path:\s*', 2)[1].Trim() } | Select-Object -First 1)
$BundlerProj = Join-Path $RepoRoot "installer\WhbtBundler\WhbtBundler.csproj"
$BundlerOut = Join-Path $RepoRoot "build\installer-stage\bundler"

function Publish-SingleFileOffline {
    param(
        [string]$ProjectPath,
        [string]$HostExeName,
        [string]$DestDir
    )
    $rawDir = "${DestDir}-raw"
    if (Test-Path $rawDir) { Remove-Item $rawDir -Recurse -Force }
    if (Test-Path $DestDir) { Remove-Item $DestDir -Recurse -Force }

    if ($SelfContained) {
        & dotnet publish $ProjectPath -c Release -r win-x64 --self-contained:true `
            -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true `
            -p:Version=$Version -p:DebugType=None -p:DebugSymbols=false -o $DestDir
        if ($LASTEXITCODE -ne 0) { throw "dotnet publish (self-contained) failed for $ProjectPath" }
        return
    }

    & dotnet publish $ProjectPath -c Release -p:Version=$Version -p:DebugType=None -p:DebugSymbols=false -o $rawDir
    if ($LASTEXITCODE -ne 0) { throw "dotnet publish failed for $ProjectPath" }

    & dotnet build $BundlerProj -c Release -o $BundlerOut
    if ($LASTEXITCODE -ne 0) { throw "Failed building WhbtBundler helper." }
    & dotnet (Join-Path $BundlerOut "WhbtBundler.dll") $HostExeName $rawDir $DestDir $DotnetBasePath
    if ($LASTEXITCODE -ne 0) { throw "Single-file bundling failed for $HostExeName" }
}

Write-Host "==> [3/5] Publishing Windows 11 Fluent UI (WindowsHiResBt.exe)..." -ForegroundColor Cyan
$UiProj = Join-Path $RepoRoot "ui\WindowsHiResBt.App\WindowsHiResBt.App.csproj"
$UiStage = Join-Path $RepoRoot "build\installer-stage\ui"
Publish-SingleFileOffline -ProjectPath $UiProj -HostExeName "WindowsHiResBt.exe" -DestDir $UiStage

Write-Host "==> [4/5] Assembling SHA-256 verified payload.zip..." -ForegroundColor Cyan
$StageRoot = Join-Path $RepoRoot "build\installer-stage\payload"
if (Test-Path $StageRoot) { Remove-Item $StageRoot -Recurse -Force }
New-Item -ItemType Directory -Path $StageRoot -Force | Out-Null

# Copy native C++ tools (static CRT /MT, zero DLL dependencies).
foreach ($exe in @("whbt_svc.exe", "whbt_ctl.exe", "pnp_probe.exe", "whbt_driver_ctl.exe")) {
    $src = Join-Path $BuildDir $exe
    if (-not (Test-Path $src)) { throw "Missing built binary: $src" }
    Copy-Item $src (Join-Path $StageRoot $exe) -Force
}

# Copy published UI files.
Get-ChildItem $UiStage -File | ForEach-Object {
    Copy-Item $_.FullName (Join-Path $StageRoot $_.Name) -Force
}

# Copy notices and README.
Copy-Item (Join-Path $RepoRoot "installer\THIRD_PARTY_NOTICES.txt") (Join-Path $StageRoot "THIRD_PARTY_NOTICES.txt") -Force
Copy-Item (Join-Path $RepoRoot "README.md") (Join-Path $StageRoot "README.md") -Force

# Copy staged driver package if built (never installed on host).
if ($DriverIncluded) {
    $drvDest = Join-Path $StageRoot "driver"
    New-Item -ItemType Directory -Path $drvDest -Force | Out-Null
    Copy-Item (Join-Path $DriverOutDir "package\WhbtBth.sys") (Join-Path $drvDest "WhbtBth.sys") -Force
    Copy-Item (Join-Path $DriverOutDir "package\WhbtBth.inf") (Join-Path $drvDest "WhbtBth.inf") -Force
    Copy-Item (Join-Path $DriverOutDir "package\whbtbth.cat") (Join-Path $drvDest "WhbtBth.cat") -Force
}

# Generate SHA-256 payload-manifest.json.
$manifestFiles = @()
Get-ChildItem $StageRoot -Recurse -File | Sort-Object FullName | ForEach-Object {
    $rel = $_.FullName.Substring($StageRoot.Length + 1).Replace('\', '/')
    $hash = (Get-FileHash -Path $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $manifestFiles += [ordered]@{
        path   = $rel
        sha256 = $hash
        size   = $_.Length
    }
}

$manifestObj = [ordered]@{
    product               = "Windows Audio Control"
    version               = $Version
    architecture          = "x64"
    builtUtc              = (Get-Date).ToUniversalTime().ToString("o")
    includesDriverPackage = $DriverIncluded
    files                 = $manifestFiles
}
$manifestPath = Join-Path $StageRoot "payload-manifest.json"
$manifestObj | ConvertTo-Json -Depth 4 | Set-Content -Path $manifestPath -Encoding UTF8

$PayloadDir = Join-Path $RepoRoot "installer\WindowsHiResBt.Setup\Payload"
New-Item -ItemType Directory -Path $PayloadDir -Force | Out-Null
$PayloadZip = Join-Path $PayloadDir "payload.zip"
if (Test-Path $PayloadZip) { Remove-Item $PayloadZip -Force }

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zipStream = [System.IO.File]::Create($PayloadZip)
try {
    $archive = New-Object System.IO.Compression.ZipArchive($zipStream, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        Get-ChildItem $StageRoot -Recurse -File | Sort-Object FullName | ForEach-Object {
            $rel = $_.FullName.Substring($StageRoot.Length + 1).Replace('\', '/')
            [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $archive,
                $_.FullName,
                $rel,
                [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
        }
    } finally {
        $archive.Dispose()
    }
} finally {
    $zipStream.Dispose()
}

Write-Host "==> [5/5] Building single-file WindowsAudioControlSetup-${Version}-x64.exe..." -ForegroundColor Cyan
$SetupProj = Join-Path $RepoRoot "installer\WindowsHiResBt.Setup\WindowsHiResBt.Setup.csproj"
$SetupPublish = Join-Path $RepoRoot "build\installer-stage\setup-out"
Publish-SingleFileOffline -ProjectPath $SetupProj -HostExeName "WindowsAudioControlSetup.exe" -DestDir $SetupPublish

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
$FinalExe = Join-Path $OutDir "WindowsAudioControlSetup-${Version}-x64.exe"
Copy-Item (Join-Path $SetupPublish "WindowsAudioControlSetup.exe") $FinalExe -Force

$finalInfo = Get-Item $FinalExe
$finalHash = (Get-FileHash -Path $FinalExe -Algorithm SHA256).Hash.ToLowerInvariant()
Write-Host ""
Write-Host "SUCCESS: Built installer package" -ForegroundColor Green
Write-Host "  File   : $FinalExe"
Write-Host "  Size   : $([math]::Round($finalInfo.Length / 1MB, 2)) MB ($($finalInfo.Length) bytes)"
Write-Host "  SHA256 : $finalHash"
Write-Host "  Driver : $(if ($DriverIncluded) { 'WhbtBth.sys + WhbtBth.inf + WhbtBth.cat staged' } else { 'User-mode only' })"
