# Real Setup and Service Control Manager test for the isolated Win11-BT-Lab guest only.
# It never stages or binds a driver. Run each phase elevated, in the listed order.
# Restart the guest before 'afterboot' and 'final'. They start at sign-in from a scheduled task.
param([Parameter(Mandatory)][ValidateSet('app', 'install', 'stuck', 'frozen', 'afterboot', 'final')][string]$Phase)

$ErrorActionPreference = 'Stop'
if ($env:COMPUTERNAME -ne 'Win11-BT-Lab' -or (Get-CimInstance Win32_ComputerSystem).Model -ne 'VirtualBox') {
    [Console]::Error.WriteLine('Run only in Win11-BT-Lab on VirtualBox.')
    exit 2
}

$OldVersion = '0.1.0'
$NewVersion = '0.1.16'
$OldSetup = "$PSScriptRoot\WindowsHiResBtSetup-$OldVersion-x64.exe"
$NewSetup = "$PSScriptRoot\WindowsAudioControlSetup-$NewVersion-x64.exe"
# 0.1.9 changed the product name. An upgrade keeps the program folder but replaces the shortcuts.
$dir = "$env:ProgramFiles\$(if ($Phase -eq 'final') { 'Windows Audio Control' } else { 'Windows Hi-res BT' })"
$data = "$env:ProgramData\WindowsHiResBT"
$programs = "$env:ProgramData\Microsoft\Windows\Start Menu\Programs"
$menu = "$programs\$(if ($Phase -eq 'install') { 'Windows Hi-res BT' } else { 'Windows Audio Control' })"
$reg = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\WindowsHiResBT'
$run = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$service = 'WindowsHiResBtSvc'
$setupLog = Join-Path ([IO.Path]::GetTempPath()) 'whbt-setup-last.log'
$logFile = "$PSScriptRoot\$Phase.log"
$script:checks = 0
$script:failures = 0

function Log([string]$Text) {
    # Share the file so that the host can read it while a phase runs.
    $bytes = [Text.Encoding]::UTF8.GetBytes(('{0:HH:mm:ss} {1}' -f (Get-Date), $Text) + "`r`n")
    $stream = [IO.File]::Open($logFile, 'Append', 'Write', 'ReadWrite')
    try { $stream.Write($bytes, 0, $bytes.Length) } finally { $stream.Dispose() }
}

function Check([string]$Name, [bool]$Ok, [string]$Detail = '') {
    $script:checks++
    if (-not $Ok) { $script:failures++ }
    Log ('{0} {1}{2}' -f $(if ($Ok) { 'PASS' } else { 'FAIL' }), $Name, $(if ($Detail) { " [$Detail]" }))
}

function Get-Svc { Get-CimInstance Win32_Service -Filter "Name='$service'" }

function Invoke-Setup([string]$Exe, [string]$Arguments, [int]$Expected, [scriptblock]$During) {
    Remove-Item -LiteralPath $setupLog -ErrorAction SilentlyContinue
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $process = Start-Process -FilePath $Exe -ArgumentList "$Arguments /quiet" -PassThru
    $null = $process.Handle
    if ($During) { & $During $process }
    $done = $process.WaitForExit(150000)
    if (-not $done) { $process.Kill() }
    if (Test-Path -LiteralPath $setupLog) { Get-Content -LiteralPath $setupLog | ForEach-Object { Log "    | $_" } }
    $code = if ($done) { $process.ExitCode } else { 'timeout' }
    Check "Setup $Arguments returns $Expected" ($code -eq $Expected) "exit=$code, $([int]$clock.Elapsed.TotalSeconds) s"
}

# Seconds until SCM reports Running with a new process, or $null.
function Wait-NewProcess([uint32]$OldPid, [int]$Seconds) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    while ($clock.Elapsed.TotalSeconds -lt $Seconds) {
        $svc = Get-Svc
        if ($svc -and $svc.State -eq 'Running' -and $svc.ProcessId -ne $OldPid) {
            return [math]::Round($clock.Elapsed.TotalSeconds, 1)
        }
        Start-Sleep -Milliseconds 250
    }
}

function Test-Healthy([string]$Label, [string]$Version, [string]$Mode = 'sim') {
    $svc = Get-Svc
    Check "$Label`: service is Running and automatic" ($svc.State -eq 'Running' -and $svc.StartMode -eq 'Auto') "$($svc.State), $($svc.StartMode)"
    $expected = "`"$dir\whbt_svc.exe`" " + $(if ($Mode -eq 'sim') { '--sim --audio sim' } else { '--audio loopback' })
    Check "$Label`: service command matches mode $Mode" ($svc.PathName -eq $expected) $svc.PathName
    $ping = "$(& "$dir\whbt_ctl.exe" ping)"
    Check "$Label`: IPC answers" ($LASTEXITCODE -eq 0 -and $ping -like "*simulated=$([int]($Mode -eq 'sim'))*") $ping
    $shown = (Get-ItemProperty $reg).DisplayVersion
    Check "$Label`: Installed Apps shows $Version" ($shown -eq $Version) $shown
    $manifest = (Get-Content -LiteralPath "$dir\install-manifest.json" -Raw | ConvertFrom-Json).version
    Check "$Label`: install manifest shows $Version" ($manifest -eq $Version) $manifest
    Check "$Label`: no staging folder remains" (-not (Get-ChildItem -LiteralPath $dir -Force -Filter '.whbt-*'))
}

function Get-ShortcutCount { @(Get-ChildItem -LiteralPath $menu -Filter *.lnk -ErrorAction SilentlyContinue).Count }

# 2 when the codec session is registered for each boot and runs now, and 0 when nothing is left.
function Get-CodecSession {
    $null = logman.exe query WindowsAudioControl-Codec -ets
    [int]($LASTEXITCODE -eq 0) + [int](Test-Path 'HKLM:\SYSTEM\CurrentControlSet\Control\WMI\Autologger\WindowsAudioControl-Codec')
}

function Test-Removed([string]$Label) {
    Check "$Label`: codec session is gone" ((Get-CodecSession) -eq 0)
    Check "$Label`: service is gone" ($null -eq (Get-Svc))
    Check "$Label`: Installed Apps entry is gone" (-not (Test-Path $reg))
    Check "$Label`: Start Menu folder is gone" (-not (Test-Path -LiteralPath $menu))
    Check "$Label`: sign-in entry is gone" (-not (Get-ItemProperty $run).WindowsHiResBT)
    Check "$Label`: tray is closed" (-not (Get-Process WindowsHiResBt -ErrorAction SilentlyContinue))
}

function Get-InstalledHashes {
    (Get-ChildItem -LiteralPath $dir -Recurse -File -Force | Sort-Object FullName |
        ForEach-Object { "$($_.FullName)=$((Get-FileHash -LiteralPath $_.FullName).Hash)" }) -join "`n"
}

function Get-DriverState {
    # Third-party driver packages and Bluetooth bindings must stay the same.
    $packages = Get-CimInstance Win32_PnPSignedDriver | Where-Object { $_.InfName -like 'oem*' -or $_.DeviceClass -eq 'BLUETOOTH' } |
        ForEach-Object { "$($_.DeviceID)|$($_.InfName)|$($_.DriverVersion)" }
    $store = Get-ChildItem "$env:SystemRoot\INF\oem*.inf" | ForEach-Object { "$($_.Name)|$((Get-FileHash $_.FullName).Hash)" }
    (@($packages) + @($store) | Sort-Object) -join "`n"
}

function Register-NextPhase([string]$Next) {
    $action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument "-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Phase $Next"
    $principal = New-ScheduledTaskPrincipal -UserId "$env:COMPUTERNAME\$env:USERNAME" -LogonType Interactive -RunLevel Highest
    $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
    $trigger = New-ScheduledTaskTrigger -AtLogOn -User "$env:COMPUTERNAME\$env:USERNAME"
    $null = Register-ScheduledTask -TaskName 'WhbtLabNext' -Action $action -Principal $principal -Settings $settings -Trigger $trigger -Force
}

Add-Type -Namespace Lab -Name Native -MemberDefinition @'
[DllImport("kernel32.dll", SetLastError = true)] public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
[DllImport("kernel32.dll", SetLastError = true)] public static extern IntPtr OpenThread(uint access, bool inherit, uint tid);
[DllImport("ntdll.dll")] public static extern int NtQueryInformationThread(IntPtr thread, int kind, ref IntPtr value, int size, IntPtr length);
[DllImport("kernel32.dll", SetLastError = true)] public static extern uint SuspendThread(IntPtr thread);
[DllImport("kernel32.dll", SetLastError = true)] public static extern uint ResumeThread(IntPtr thread);
[DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr handle);
[DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr process);
[DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr process);
'@

# Standalone M2 test on a clean snapshot. Requires the Desktop Runtime and Setup 0.1.8.
function Invoke-AppPhase {
    $script:dir = "$env:ProgramFiles\Windows Audio Control"
    if ((Get-Svc) -or (Test-Path $dir) -or (Test-Path $reg) -or (Test-Path $data) -or
        (Test-Path "$env:ProgramFiles\Windows Hi-res BT")) { throw 'Start with a clean lab snapshot.' }
    $before = Get-DriverState
    Check 'Wizard leaves the codec add-on off' (-not (Get-WizardChoice 'CodecCheck' 'TogglePattern'))
    foreach ($step in 'Install', 'Repair') {
        Invoke-Setup $NewSetup '/install' 0
        $meta = Get-Content -LiteralPath "$dir\install-manifest.json" -Raw | ConvertFrom-Json
        Check "$step without codec files" ($meta.codecAddon -eq $false -and !$meta.registerService -and
            !(Get-ChildItem -LiteralPath $dir -Force | Where-Object Name -match '^(whbt_|pnp_probe|driver$)'))
        Check "$step without service or codec data" (!(Get-Svc) -and !(Test-Path $data))
        Check "$step registers the app" ((Get-ItemProperty $reg).DisplayVersion -eq $NewVersion)
        Check "$step creates three shortcuts" ((Get-ShortcutCount) -eq 3 -and !(Test-Path "$menu\Bluetooth Driver Status.lnk"))
        Check "$step starts the codec session" ((Get-CodecSession) -eq 2)
        Check "$step enables tray at sign-in" ([bool](Get-ItemProperty $run).WindowsHiResBT)
    }
    Start-Process explorer.exe -ArgumentList ('"' + $menu + '\Windows Audio Control.lnk"')
    for ($i=0; $i -lt 60 -and !(Get-Process WindowsHiResBt -ErrorAction SilentlyContinue); $i++) { Start-Sleep 1 }
    Start-Sleep 8
    Check 'Tray runs without a service' ([bool](Get-Process WindowsHiResBt -ErrorAction SilentlyContinue) -and !(Get-Svc))
    Invoke-Setup "$dir\Uninstall.exe" '/uninstall' 0
    Test-Removed 'App-only uninstall'
    Check 'App-only folder is gone' (!(Test-Path $dir))
    Check 'App-only cycle leaves drivers unchanged' ((Get-DriverState) -eq $before)

    $script:dir = "$env:ProgramFiles\Windows Hi-res BT"
    Invoke-Setup "$PSScriptRoot\WindowsHiResBtSetup-0.1.8-x64.exe" '/install' 0
    Test-Healthy 'Legacy install' '0.1.8'
    Invoke-Setup $NewSetup '/install' 0
    Test-Healthy 'Legacy upgrade' $NewVersion
    Check 'Upgrade keeps codec components' ((Get-Content "$dir\install-manifest.json" -Raw | ConvertFrom-Json).codecAddon -eq $true)
    Check 'Upgrade replaces legacy shortcuts' ((Get-ShortcutCount) -eq 4 -and !(Test-Path "$programs\Windows Hi-res BT"))
    Check 'Upgrade registers the new name' ((Get-ItemProperty $reg).DisplayName -eq 'Windows Audio Control')
    Invoke-Setup "$dir\Uninstall.exe" '/uninstall /remove-data' 0
    Test-Removed 'Legacy uninstall'
    Check 'Legacy cycle leaves drivers unchanged' ((Get-DriverState) -eq $before)
}

function Invoke-InstallPhase {
    [IO.File]::WriteAllText("$PSScriptRoot\drivers-before.txt", (Get-DriverState))

    if (-not (Test-Path "$env:ProgramFiles\dotnet\shared\Microsoft.WindowsDesktop.App\10.*")) {
        $process = Start-Process -FilePath $OldSetup -ArgumentList '/install /quiet' -PassThru
        $null = $process.Handle
        $exited = $process.WaitForExit(20000)
        $process.Refresh()
        Log "INFO Setup /quiet without .NET 10: exited=$exited, exit=$(if ($exited) { $process.ExitCode }), window='$(if (-not $exited) { $process.MainWindowTitle })'"
        if (-not $exited) { $process.Kill(); $process.WaitForExit() }
        $env:DOTNET_DISABLE_GUI_ERRORS = '1'
        $process = Start-Process -FilePath $NewSetup -ArgumentList '/install /quiet' -PassThru
        $null = $process.Handle
        $exited = $process.WaitForExit(20000)
        if (-not $exited) { $process.Kill(); $process.WaitForExit() }
        Remove-Item Env:\DOTNET_DISABLE_GUI_ERRORS
        Check 'Setup without .NET 10 and without GUI errors exits with an error' ($exited -and $process.ExitCode -ne 0) "exited=$exited, exit=$($process.ExitCode)"
        Check 'Setup without .NET 10 changes nothing' ($null -eq (Get-Svc) -and -not (Test-Path -LiteralPath $dir))
        Copy-Item "$PSScriptRoot\dotnet" "$env:ProgramFiles\dotnet" -Recurse
    }

    # A pipe with one allowed instance makes the service start fail.
    $pipe = New-Object IO.Pipes.NamedPipeServerStream('WindowsHiResBtIpcV1', 'InOut', 1)
    try { Invoke-Setup $OldSetup '/install' 1 } finally { $pipe.Dispose() }
    Test-Removed 'Failed fresh install'
    Check 'Failed fresh install: program folder is empty or gone' (-not (Test-Path -LiteralPath $dir) -or -not (Get-ChildItem -LiteralPath $dir -Force))

    Invoke-Setup $OldSetup '/install' 0
    Test-Healthy 'Fresh install' $OldVersion
    $svc = Get-Svc
    Check 'Fresh install: service account is LocalSystem' ($svc.StartName -eq 'LocalSystem') $svc.StartName
    Check 'Fresh install: service SID type is unrestricted' ("$(sc.exe qsidtype $service)" -match 'UNRESTRICTED')
    $failure = "$(sc.exe qfailure $service)" -replace '\s+', ' '
    Check 'Fresh install: SCM recovery is two restarts' ($failure -match 'RESTART -- Delay = 5000 .*RESTART -- Delay = 15000 ') $failure
    Check 'Fresh install: four shortcuts' ((Get-ShortcutCount) -eq 4)
    Check 'Fresh install: tray starts at sign-in' ((Get-ItemProperty $run).WindowsHiResBT -eq "`"$dir\WindowsHiResBt.exe`"")
    $quiet = (Get-ItemProperty $reg).QuietUninstallString
    Check 'Fresh install: quiet uninstall command' ($quiet -eq "`"$dir\Uninstall.exe`" /uninstall /quiet") $quiet

    $out = "$(& "$dir\whbt_ctl.exe" profile ll)"
    Check 'Preference change is accepted' ($LASTEXITCODE -eq 0) $out
    Check 'Preference file exists' (Test-Path -LiteralPath "$data\prefs.cfg")
    $prefs = (Get-FileHash -LiteralPath "$data\prefs.cfg").Hash

    foreach ($crash in 1..3) {
        $old = (Get-Svc).ProcessId
        Stop-Process -Id $old -Force
        $seconds = Wait-NewProcess $old $(if ($crash -eq 3) { 20 } else { 35 })
        if ($crash -eq 3) {
            Check 'Crash 3: SCM stops retrying' ($null -eq $seconds -and (Get-Svc).State -eq 'Stopped') (Get-Svc).State
        } else {
            Check "Crash $crash`: SCM restarts the service" ($null -ne $seconds) "$seconds s"
            Test-Healthy "Crash $crash" $OldVersion
            Check "Crash $crash`: profile is kept" ("$(& "$dir\whbt_ctl.exe" status)" -match 'Profile: LowLatency')
        }
    }
    Invoke-Setup $OldSetup '/install' 0
    Test-Healthy 'Repair after repeated crashes' $OldVersion

    $before = Get-InstalledHashes
    $lock = [IO.File]::Open("$dir\Uninstall.exe", 'Open', 'Read', 'None')
    try { Invoke-Setup $NewSetup '/install' 1 } finally { $lock.Dispose() }
    Test-Healthy 'Upgrade with a locked file' $OldVersion
    Check 'Upgrade with a locked file: every file is restored' ((Get-InstalledHashes) -eq $before)

    $old = (Get-Svc).ProcessId
    Invoke-Setup $NewSetup '/install' 0
    Test-Healthy 'Upgrade' $NewVersion
    Check 'Upgrade: service process is new' ((Get-Svc).ProcessId -ne $old)
    $ui = (Get-Item -LiteralPath "$dir\WindowsHiResBt.exe").VersionInfo.FileVersion
    Check 'Upgrade: application file is new' ($ui -like "$NewVersion*") $ui
    Check 'Upgrade: Start Menu folder with the old name is gone' (-not (Test-Path -LiteralPath $menu))
    $script:menu = "$programs\Windows Audio Control"
    Check 'Upgrade: four shortcuts with the new name' ((Get-ShortcutCount) -eq 4)
    $shown = (Get-ItemProperty $reg).DisplayName
    Check 'Upgrade: Installed Apps shows the new name' ($shown -eq 'Windows Audio Control') $shown
    Check 'Upgrade: preferences are unchanged' ((Get-FileHash -LiteralPath "$data\prefs.cfg").Hash -eq $prefs)

    $autoStart = { [bool](Get-ItemProperty $run).WindowsHiResBT }
    Check 'Upgrade: tray still starts at sign-in' (& $autoStart)
    Check 'Setup window selects sign-in start' (Get-WizardChoice 'AutoStartCheck' 'TogglePattern')
    Invoke-Setup $NewSetup '/install /autostart=0' 0
    Check 'Sign-in start is off after /autostart=0' (-not (& $autoStart))
    Invoke-Setup $NewSetup '/install' 0
    Check 'Upgrade without /autostart keeps sign-in start off' (-not (& $autoStart))
    Check 'Setup window does not select sign-in start' (-not (Get-WizardChoice 'AutoStartCheck' 'TogglePattern'))
    Invoke-Setup $NewSetup '/install /autostart=1' 0
    Check 'Sign-in start is on after /autostart=1' (& $autoStart)

    Check 'Autostart changes and upgrades keep four shortcuts' ((Get-ShortcutCount) -eq 4)
    Check 'Setup window selects shortcuts' (Get-WizardChoice 'ShortcutsCheck' 'TogglePattern')
    Invoke-Setup $NewSetup '/install /shortcuts=0' 0
    Check 'Start Menu folder is gone after /shortcuts=0' (-not (Test-Path -LiteralPath $menu))
    Invoke-Setup $NewSetup '/install' 0
    Check 'Upgrade without /shortcuts does not add shortcuts' (-not (Test-Path -LiteralPath $menu))
    Check 'Shortcut changes keep sign-in start on' (& $autoStart)
    Check 'Setup window does not select shortcuts' (-not (Get-WizardChoice 'ShortcutsCheck' 'TogglePattern'))
    Invoke-Setup $NewSetup '/install /shortcuts=1' 0
    Check 'Four shortcuts are back after /shortcuts=1' ((Get-ShortcutCount) -eq 4)

    Invoke-Setup $NewSetup '/install /no-service' 0
    Check 'Service is gone after /no-service' ($null -eq (Get-Svc))
    Invoke-Setup $NewSetup '/install' 0
    Check 'Upgrade without a service option does not add the service' ($null -eq (Get-Svc))
    Invoke-Setup $NewSetup '/install /service=1' 0
    Test-Healthy 'Service is back after /service=1' $NewVersion
    Stop-Service $service
    $null = sc.exe delete $service
    Check 'Service was removed outside Setup' ($null -eq (Get-Svc))
    Invoke-Setup $NewSetup '/install' 0
    Test-Healthy 'Repair of a missing service' $NewVersion
    Check 'Service changes keep shortcuts, sign-in start and preferences' ((Get-ShortcutCount) -eq 4 -and (& $autoStart) -and
        (Get-FileHash -LiteralPath "$data\prefs.cfg").Hash -eq $prefs)
}

# The service accepts the stop request but does not finish it: its own worker threads (std::thread) do not end.
# The threads that Windows made for SCM control keep running.
function Invoke-StuckPhase {
    Set-Content -LiteralPath "$dir\README.md" -Value 'previous version'
    $before = Get-InstalledHashes
    foreach ($release in 'during the grace period', 'after Setup exits') {
        $process = Get-Process -Id (Get-Svc).ProcessId
        $exe = $process.MainModule
        $threads = @(foreach ($thread in $process.Threads) {
            $handle = [Lab.Native]::OpenThread(0x0042, $false, $thread.Id)
            $start = [IntPtr]::Zero
            $null = [Lab.Native]::NtQueryInformationThread($handle, 9, [ref]$start, [IntPtr]::Size, [IntPtr]::Zero)
            $offset = $start.ToInt64() - $exe.BaseAddress.ToInt64()
            if ($offset -ge 0 -and $offset -lt $exe.ModuleMemorySize -and $start -ne $exe.EntryPointAddress) { $handle }
            else { $null = [Lab.Native]::CloseHandle($handle) }
        })
        Log "INFO worker threads of the service: $($threads.Count) of $($process.Threads.Count)"
        if (-not $threads) { throw 'No worker thread found in the service.' }
        $threads | ForEach-Object { if ([Lab.Native]::SuspendThread($_) -eq [uint32]::MaxValue) { throw 'Cannot suspend a service thread.' } }
        $resume = { $threads | ForEach-Object { $null = [Lab.Native]::ResumeThread($_) } }
        # Setup waits 10 s for the stop, then 10 s more for a late stop.
        try {
            Invoke-Setup $NewSetup '/install' 1 {
                param($setup)
                $clock = [Diagnostics.Stopwatch]::StartNew()
                while ((Get-Svc).State -ne 'Stop Pending' -and $clock.Elapsed.TotalSeconds -lt 10) { Start-Sleep -Milliseconds 200 }
                Log "INFO service state after the stop request: $((Get-Svc).State)"
                if ($release -like 'during*') { Start-Sleep -Seconds 14; & $resume }
            }
        } finally {
            if ($release -like 'after*') { & $resume }
            $threads | ForEach-Object { $null = [Lab.Native]::CloseHandle($_) }
        }
        if ($release -like 'during*') {
            Check 'Late stop during the grace period: Setup starts the service again' ($null -ne (Wait-NewProcess $process.Id 5))
        } else {
            Start-Sleep -Seconds 3
            Log "INFO late stop after Setup exits: service state is $((Get-Svc).State)"
            if ((Get-Svc).State -ne 'Running') { Start-Service $service }
        }
        Test-Healthy "Late stop $release" $NewVersion
        Check "Late stop $release`: files are unchanged" ((Get-InstalledHashes) -eq $before)
    }
}

# The whole service process is frozen and cannot answer SCM.
function Invoke-FrozenPhase {
    Set-Content -LiteralPath "$dir\README.md" -Value 'previous version'
    $old = Get-Process -Id (Get-Svc).ProcessId
    $null = $old.Handle
    $handle = [Lab.Native]::OpenProcess(0x0800, $false, $old.Id)
    $status = [Lab.Native]::NtSuspendProcess($handle)
    Log "INFO suspend status=$status, pid=$($old.Id)"
    $clock = [Diagnostics.Stopwatch]::StartNew()
    try {
        Invoke-Setup $NewSetup '/install' 0 {
            param($setup)
            $last = ''
            while (-not $setup.HasExited -and $clock.Elapsed.TotalSeconds -lt 120) {
                $svc = Get-Svc
                $now = "service=$($svc.State) pid=$($svc.ProcessId) old process exited=$($old.HasExited)"
                if ($now -ne $last) { Log "INFO $([int]$clock.Elapsed.TotalSeconds) s: $now"; $last = $now }
                Start-Sleep -Milliseconds 500
            }
        }
    } finally {
        $null = [Lab.Native]::NtResumeProcess($handle)
        $null = [Lab.Native]::CloseHandle($handle)
    }
    # SCM reports Stopped after its control timeouts, but the frozen process stays until it can run again.
    Check 'Frozen service: the old process ends when it can run again' ($old.WaitForExit(5000))
    Test-Healthy 'Upgrade over a frozen service' $NewVersion
    Check 'Upgrade over a frozen service: files are replaced' ((Get-Content -LiteralPath "$dir\README.md" -First 1) -ne 'previous version')
}

function Get-WizardChoice([string]$Control, [string]$Pattern) {
    Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
    $setup = Start-Process -FilePath $NewSetup -PassThru
    try {
        $find = {
            param([string]$Id)
            $byProcess = New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::ProcessIdProperty, $setup.Id)
            $byId = New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::AutomationIdProperty, $Id)
            foreach ($try in 1..300) {
                $window = [Windows.Automation.AutomationElement]::RootElement.FindFirst('Children', $byProcess)
                $item = if ($window) { $window.FindFirst('Descendants', $byId) }
                if ($item -and $item.Current.IsEnabled) { return $item }
                Start-Sleep -Milliseconds 100
            }
            throw "Setup window has no $Id."
        }
        # Click at the first possible moment: Setup must have read the existing installation by then.
        (& $find 'PrimaryButton').GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        $state = (& $find $Control).GetCurrentPattern(("Windows.Automation.$Pattern" -as [type])::Pattern).Current
        if ($Pattern -eq 'TogglePattern') { "$($state.ToggleState)" -eq 'On' } else { $state.IsSelected }
    } finally { $setup.Kill(); $setup.WaitForExit() }
}

function Invoke-AfterBootPhase {
    $svc = Get-Svc
    Log "INFO service at sign-in: $($svc.State), guest boot $((Get-CimInstance Win32_OperatingSystem).LastBootUpTime)"
    Test-Healthy 'After restart' $NewVersion
    Check 'After restart: profile is kept' ("$(& "$dir\whbt_ctl.exe" status)" -match 'Profile: LowLatency')
    $clock = [Diagnostics.Stopwatch]::StartNew()
    while (-not (Get-Process WindowsHiResBt -ErrorAction SilentlyContinue) -and $clock.Elapsed.TotalSeconds -lt 90) { Start-Sleep -Seconds 1 }
    $tray = @(Get-Process WindowsHiResBt -ErrorAction SilentlyContinue)
    Start-Sleep -Seconds 10 # A tray that crashes at startup stays visible for some seconds while Windows reports the error.
    Check 'After restart: tray started from the sign-in entry and stays open' ($tray.Count -eq 1 -and -not $tray[0].HasExited) "$($tray.Count) process, waited $([int]$clock.Elapsed.TotalSeconds) s"

    Invoke-Setup $NewSetup '/install /mode=live' 0
    Test-Healthy 'Live mode without a driver' $NewVersion 'live'
    Check 'Live mode: running tray was closed for the update' (-not (Get-Process WindowsHiResBt -ErrorAction SilentlyContinue))
    Invoke-Setup $NewSetup '/install' 0
    $mode = if ((Get-Svc).PathName -like '*--sim*') { 'Simulation' } else { 'Live' }
    Check 'Upgrade without /mode keeps Live mode' ($mode -eq 'Live') $mode
    Check 'Setup window selects the installed Live mode' (Get-WizardChoice 'ModeLiveRadio' 'SelectionItemPattern')

    Set-Content -LiteralPath "$data\driver-transactions.tsv" -Value 'damaged'
    $before = Get-InstalledHashes
    Invoke-Setup "$dir\Uninstall.exe" '/uninstall' 1
    Test-Healthy 'Uninstall with a damaged driver record' $NewVersion $(if ($mode -eq 'Live') { 'live' } else { 'sim' })
    Check 'Uninstall with a damaged driver record: files are unchanged' ((Get-InstalledHashes) -eq $before)
    Remove-Item -LiteralPath "$data\driver-transactions.tsv"

    $prefs = (Get-FileHash -LiteralPath "$data\prefs.cfg").Hash
    Start-Process -FilePath "$dir\WindowsHiResBt.exe"
    Start-Sleep -Seconds 10
    Check 'Tray is running before uninstall' ([bool](Get-Process WindowsHiResBt -ErrorAction SilentlyContinue))
    Invoke-Setup "$dir\Uninstall.exe" '/uninstall' 0
    Test-Removed 'Uninstall'
    Check 'Uninstall: preferences are kept' ((Get-FileHash -LiteralPath "$data\prefs.cfg").Hash -eq $prefs)
    Check 'Uninstall: program folder is gone before restart' (-not (Test-Path -LiteralPath $dir))
    $moved = @(Get-ChildItem -LiteralPath $env:ProgramFiles -Force -Filter '.whbt-*.removed')
    Check 'Uninstall: only its moved program waits for restart' ($moved.Count -eq 1) "$($moved.Name)"

    $script:dir = "$env:ProgramFiles\Windows Audio Control"
    Invoke-Setup $NewSetup '/install /service=1' 0
    Test-Healthy 'Reinstall before restart' $NewVersion
    Check 'Reinstall before restart: tray starts at sign-in' ([bool](Get-ItemProperty $run).WindowsHiResBT)
    Check 'Reinstall before restart: four shortcuts' ((Get-ShortcutCount) -eq 4)
}

function Invoke-FinalPhase {
    Test-Healthy 'Reinstall, after restart' $NewVersion
    Check 'Reinstall, after restart: Uninstall.exe still exists' (Test-Path -LiteralPath "$dir\Uninstall.exe")
    Check 'Reinstall, after restart: the moved program is gone' (-not (Get-ChildItem -LiteralPath $env:ProgramFiles -Force -Filter '.whbt-*.removed'))
    Check 'Reinstall: kept preferences are used' ("$(& "$dir\whbt_ctl.exe" status)" -match 'Profile: LowLatency')
    Invoke-Setup $NewSetup '/uninstall /remove-data' 0
    Test-Removed 'Uninstall with data'
    Check 'Uninstall with data: program folder is gone' (-not (Test-Path -LiteralPath $dir))
    $left = @(Get-ChildItem -LiteralPath $data -Force -ErrorAction SilentlyContinue | ForEach-Object Name) -join ', '
    Check 'Uninstall with data: data folder is gone' (-not (Test-Path -LiteralPath $data)) $left
    Check 'Driver packages and Bluetooth bindings are unchanged' ((Get-DriverState) -eq [IO.File]::ReadAllText("$PSScriptRoot\drivers-before.txt"))

    $since = (Get-Item "$PSScriptRoot\drivers-before.txt").CreationTime
    Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Service Control Manager'; StartTime = $since } -ErrorAction SilentlyContinue |
        Where-Object { $_.Message -match 'Hi-res BT|Windows Audio Control|WindowsHiResBtSvc' } | Sort-Object TimeCreated |
        ForEach-Object { Log "INFO SCM $($_.Id) $($_.TimeCreated.ToString('HH:mm:ss')) $($_.Message -replace '\s+', ' ')" }
    Get-WinEvent -FilterHashtable @{ LogName = 'Application'; Level = 1, 2; StartTime = $since } -ErrorAction SilentlyContinue |
        Where-Object { $_.Message -match 'whbt|HiResBt' } |
        ForEach-Object { Log "INFO APP $($_.Id) $($_.TimeCreated.ToString('HH:mm:ss')) $(($_.Message -replace '\s+', ' ').Substring(0, [math]::Min(400, $_.Message.Length)))" }
}

Remove-Item -LiteralPath $logFile, "$PSScriptRoot\$Phase.rc" -ErrorAction SilentlyContinue
if ($Phase -ne 'app') { Unregister-ScheduledTask -TaskName 'WhbtLabNext' -Confirm:$false -ErrorAction SilentlyContinue }
try {
    switch ($Phase) {
        'app' { Invoke-AppPhase }
        'install' { Invoke-InstallPhase }
        'stuck' { Invoke-StuckPhase }
        'frozen' { Invoke-FrozenPhase }
        'afterboot' { Invoke-AfterBootPhase }
        'final' { Invoke-FinalPhase }
    }
    if ($Phase -notin 'app','final') { Register-NextPhase $(if ($Phase -eq 'afterboot') { 'final' } else { 'afterboot' }) }
} catch {
    $script:failures++
    Log "FAIL phase stopped: $($_.Exception.Message) at line $($_.InvocationInfo.ScriptLineNumber)"
}
Log "$Phase`: $($script:checks) checks, $($script:failures) failures"
Set-Content -LiteralPath "$PSScriptRoot\$Phase.rc" -Value $script:failures
exit [int]($script:failures -gt 0)
