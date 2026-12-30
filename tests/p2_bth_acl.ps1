param([string]$Inf = "$PSScriptRoot\..\driver\WhbtBth.inf")

$ErrorActionPreference = 'Stop'
$lines = @(Get-Content -LiteralPath $Inf | ForEach-Object { $_.Trim() } |
    Where-Object { $_ -and !$_.StartsWith(';') })
$activeText = $lines -join "`n"
foreach ($forbidden in @('0000110b', '0000110e', '0000110c', 'LOCALMFG', 'VID_', 'PID_', 'BTHENUM\\')) {
    if ($activeText -match $forbidden) {
        throw "Forbidden wildcard or Bluetooth Hardware ID pattern found in INF: $forbidden"
    }
}
$models = @($lines -match '^\[Models\.')
if ($models.Count -ne 1 -or $models[0] -ne '[Models.NTamd64.10.0...22000]') {
    throw 'Unexpected model section'
}

function Get-BthSection([string]$name) {
    $start = [array]::IndexOf($lines, "[$name]")
    if ($start -lt 0 -or [array]::LastIndexOf($lines, "[$name]") -ne $start) {
        throw "Missing or duplicate section $name"
    }
    for ($i = $start + 1; $i -lt $lines.Count -and !$lines[$i].StartsWith('['); ++$i) {
        $lines[$i]
    }
}

if (((Get-BthSection 'Manufacturer') -join '|') -ne '%Provider%=Models,NTamd64.10.0...22000' -or
    ((Get-BthSection 'Models.NTamd64.10.0...22000') -join '|') -ne '%Description%=BthProfile,WhbtOptInA2dpSink' -or
    ((Get-BthSection 'BthProfile.NT.HW') -join '|') -ne 'AddReg=BthSecurity') {
    throw 'Only the opt-in A2DP profile ID may use this INF'
}
# SetupAPI lists class drivers only from the class of the sink, which is MEDIA.
if (@(Get-BthSection 'Version') -notcontains 'ClassGuid={4d36e96c-e325-11ce-bfc1-08002be10318}') {
    throw 'The INF class must match the Microsoft A2DP sink class (MEDIA)'
}
$security = @(Get-BthSection 'BthSecurity')
if ($security.Count -ne 3 -or $security[0] -ne 'HKR,,DeviceType,0x00010001,0x8337' -or
    $security[1] -ne 'HKR,,Characteristics,0x00010001,0x100' -or
    $security[2] -notmatch '^HKR,,Security,,"([^"]+)"$') {
    throw 'Unexpected device security settings'
}
$sd = [System.Security.AccessControl.RawSecurityDescriptor]::new($Matches[1])
$sc = & "$env:SystemRoot\System32\sc.exe" showsid WindowsHiResBtSvc
if ($LASTEXITCODE -or ($sc -join ' ') -notmatch 'S-1-5-80-(?:\d+-){4}\d+') {
    throw 'Cannot derive the WindowsHiResBtSvc SID'
}
$dacl = $sd.DiscretionaryAcl
if (!$sd.ControlFlags.HasFlag([System.Security.AccessControl.ControlFlags]::DiscretionaryAclProtected) -or
    $dacl.Count -ne 1 -or $dacl[0].AceType -ne 'AccessAllowed' -or
    $dacl[0].AceFlags -ne 'None' -or $dacl[0].AccessMask -ne 0xC0000000 -or
    $dacl[0].SecurityIdentifier.Value -ne $Matches[0]) {
    throw 'Expected exactly one protected service allow ACE for generic read and write'
}
Write-Output 'PASS: WhbtOptInA2dpSink, no wildcards, secure open, WindowsHiResBtSvc GR/GW only'
