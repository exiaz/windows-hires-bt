param([string]$Setup = "$PSScriptRoot\..\dist\WindowsAudioControlSetup-0.1.14-x64.exe")

$ErrorActionPreference = 'Stop'
$Setup = (Resolve-Path -LiteralPath $Setup).Path
$root = Join-Path ([IO.Path]::GetTempPath()) ("whbt setup " + [guid]::NewGuid().ToString('N'))

# CreateProcess cannot show UAC: a program that requires administrator fails with error 740 instead.
function Start-Setup([string]$Arguments, [switch]$RunAsInvoker) {
    $start = New-Object Diagnostics.ProcessStartInfo $Setup, $Arguments
    $start.UseShellExecute = $false
    if ($RunAsInvoker) { $start.EnvironmentVariables['__COMPAT_LAYER'] = 'RunAsInvoker' }
    [Diagnostics.Process]::Start($start)
}

$identity = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $identity.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    $code = 0
    try { (Start-Setup "/sandbox /quiet /uninstall /dir=`"$root`"").WaitForExit() }
    catch { $code = $_.Exception.GetBaseException().NativeErrorCode }
    if ($code -ne 740) { throw "Setup started without administrator rights (error $code)." }
}

# The sandbox changes only its own folder, so these runs do not need administrator rights.
function Invoke-SandboxSetup([string]$Action, [int]$Expected = 0) {
    $process = Start-Setup "/sandbox /quiet $Action /dir=`"$root`"" -RunAsInvoker
    $process.WaitForExit()
    if ($process.ExitCode -ne $Expected) {
        throw "$Action returned $($process.ExitCode), expected $Expected. Sandbox: $root"
    }
}

$manifest = Join-Path $root 'install-manifest.json'
function Test-AppOnly {
    $meta = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
    $expected = @('WindowsHiResBt.exe', 'README.md', 'THIRD_PARTY_NOTICES.txt')
    if ($meta.codecAddon -ne $false -or $meta.registerService -ne $false -or $meta.baselinePath -or
        (Compare-Object $expected $meta.files)) { throw 'Unexpected app-only manifest.' }
    $expected += 'Uninstall.exe', 'install-manifest.json', 'whbt-setup-last.log'
    if (Compare-Object $expected (Get-ChildItem -LiteralPath $root -Force -Name)) { throw 'Unexpected app-only files.' }
}
Invoke-SandboxSetup '/install'
Test-AppOnly
Invoke-SandboxSetup '/install'
Test-AppOnly
$original = [IO.File]::ReadAllText($manifest)
$modified = $original | ConvertFrom-Json
$modified.files += 'whbt_driver_ctl.exe'
[IO.File]::WriteAllText($manifest, ($modified | ConvertTo-Json))
Invoke-SandboxSetup '/uninstall' 1
[IO.File]::WriteAllText($manifest, $original)
Test-AppOnly
Invoke-SandboxSetup '/uninstall'
if (Test-Path -LiteralPath $root) { throw 'App-only uninstall left files behind.' }

Invoke-SandboxSetup '/install /mode=live'
$tray = Start-Process -FilePath "$root\WindowsHiResBt.exe" -ArgumentList '--demo' -PassThru
$crashed = $tray.WaitForExit(10000)
if (-not $crashed) { $tray.Kill(); $tray.WaitForExit() }
if ($crashed) { throw 'The packaged tray stopped at startup.' }
$baseline = Join-Path $root '_sandbox_data\baseline-preinstall.tsv'
& "$root\pnp_probe.exe" --verify-baseline $baseline
if ($LASTEXITCODE -ne 0) { throw 'The installed probe could not verify the baseline.' }
Set-Content -LiteralPath $baseline -Value 'original'
Set-Content -LiteralPath "$root\personal.txt" -Value 'keep'
if (-not (Test-Path -LiteralPath "$root\driver")) { $null = New-Item -ItemType Directory -Path "$root\driver" }
Set-Content -LiteralPath "$root\driver\note.txt" -Value 'keep'
Set-Content -LiteralPath "$root\README.md" -Value 'previous version'
$previous = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
$previous.PSObject.Properties.Remove('codecAddon')
$previous.product = 'Windows Hi-res BT' # The product name before 0.1.9.
[IO.File]::WriteAllText($manifest, ($previous | ConvertTo-Json))
$lock = [IO.File]::Open("$root\Uninstall.exe", 'Open', 'Read', 'None')
try {
    Invoke-SandboxSetup '/install' 1
} finally {
    $lock.Dispose()
}
if ((Get-Content -LiteralPath "$root\README.md" -First 1) -ne 'previous version') {
    throw 'Failed upgrade did not restore the previous files.'
}
if (Get-ChildItem -LiteralPath $root -Force -Filter '.whbt-*') { throw 'Upgrade left a staging directory.' }
Invoke-SandboxSetup '/install'
if ((Get-Content -LiteralPath "$root\README.md" -First 1) -eq 'previous version') {
    throw 'Upgrade did not replace the previous files.'
}
$installed = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
if ($installed.serviceMode -ne 'Live') { throw 'Upgrade without /mode did not keep Live mode.' }
if (-not $installed.codecAddon -or $installed.registerService) { throw 'Upgrade changed the legacy codec or service choice.' }
if ($installed.product -ne 'Windows Audio Control') { throw 'Upgrade did not write the new product name.' }
$preserved = (Get-Content -LiteralPath $baseline -First 1) -eq 'original'
$original = [IO.File]::ReadAllText($manifest)
$modified = $original | ConvertFrom-Json
$modified.files += 'personal.txt'
[IO.File]::WriteAllText($manifest, ($modified | ConvertTo-Json))
Invoke-SandboxSetup '/uninstall /remove-data' 1
if (-not (Test-Path -LiteralPath "$root\whbt_svc.exe")) { throw 'Invalid manifest allowed partial removal.' }
[IO.File]::WriteAllText($manifest, $original)
Invoke-SandboxSetup '/uninstall'
foreach ($relative in 'personal.txt', 'driver\note.txt', '_sandbox_data\baseline-preinstall.tsv') {
    if (-not (Test-Path -LiteralPath "$root\$relative")) { throw "Uninstall deleted $relative." }
}
if (-not $preserved) { throw 'Upgrade overwrote the original baseline.' }
if (Test-Path -LiteralPath "$root\whbt_svc.exe") { throw 'Uninstall left the service executable.' }
Invoke-SandboxSetup '/uninstall /remove-data' 1
Invoke-SandboxSetup '/install' 1
if (-not (Test-Path -LiteralPath $baseline)) { throw 'Uninstall without a manifest removed data.' }

# Remove only this test's fixtures before the clean install cycle.
Remove-Item -LiteralPath "$root\personal.txt", "$root\driver\note.txt", $baseline
[IO.Directory]::Delete("$root\driver")
[IO.Directory]::Delete("$root\_sandbox_data")
[IO.Directory]::Delete($root)
Invoke-SandboxSetup '/install'
Test-AppOnly
Invoke-SandboxSetup '/uninstall /remove-data'
if (Test-Path -LiteralPath $root) { throw 'Quiet uninstall recreated the sandbox or left files behind.' }
Write-Output 'PASS: administrator required, app-only install/repair, tray startup, locked-file rollback, legacy codec upgrade, service mode, data retention, invalid/missing manifest, occupied folder, clean uninstall.'
