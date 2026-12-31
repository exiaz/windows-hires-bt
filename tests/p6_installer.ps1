param([string]$Setup = "$PSScriptRoot\..\dist\WindowsHiResBtSetup-0.1.9-x64.exe")

$ErrorActionPreference = 'Stop'
$Setup = (Resolve-Path -LiteralPath $Setup).Path
$root = Join-Path ([IO.Path]::GetTempPath()) ("whbt setup " + [guid]::NewGuid().ToString('N'))

function Invoke-SandboxSetup([string]$Action, [int]$Expected = 0) {
    $process = Start-Process -FilePath $Setup -WindowStyle Hidden -Wait -PassThru `
        -ArgumentList "/sandbox /quiet $Action /dir=`"$root`""
    if ($process.ExitCode -ne $Expected) {
        throw "$Action returned $($process.ExitCode), expected $Expected. Sandbox: $root"
    }
}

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
Set-Content -LiteralPath "$root\driver\note.txt" -Value 'keep'
Set-Content -LiteralPath "$root\README.md" -Value 'previous version'
$manifest = Join-Path $root 'install-manifest.json'
$previous = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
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
Invoke-SandboxSetup '/uninstall /remove-data'
if (Test-Path -LiteralPath $root) { throw 'Quiet uninstall recreated the sandbox or left files behind.' }
Write-Output 'PASS: sandbox install, tray startup, locked-file rollback, upgrade from the old product name, service mode, data retention, invalid/missing manifest, occupied folder, clean uninstall.'
