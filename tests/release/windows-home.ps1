# Goes through the list in docs/windows.md on an ordinary Windows computer and prints a report that
# can be sent to the project. It installs the archive of a release in folders as home computers
# have them: with a space, with letters of other languages, and in OneDrive if there is one.
# Then it removes everything again. Needs no administrator and only the PowerShell 5.1 that every
# Windows has. Uses git, python and npm if they are installed.
# usage: windows-home.ps1 <archive>
# The report names the system, but not the computer, its user or any path.
param([Parameter(Mandatory)][string]$Archive)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$Archive = (Resolve-Path $Archive).Path
$version = (Split-Path $Archive -Leaf) -replace '^runtell-([0-9.]+)-.*', '$1'
$started = Get-Date
$old = [Environment]::CurrentDirectory
$kept = @{}
foreach ($name in 'USERPROFILE', 'TEMP', 'TMP', 'APPDATA', 'LOCALAPPDATA', 'PATH') {
    $kept[$name] = [Environment]::GetEnvironmentVariable($name)
}
$base = Join-Path $kept.TEMP "runtell try $PID"
$said = "$base\said.txt"
$report = New-Object System.Collections.Generic.List[string]
$checks = 0
$failures = 0

# This file is plain ASCII, so that every Windows reads it the same way.
function Letters([int[]]$codes) { return -join ($codes | ForEach-Object { [char]$_ }) }
$umlauts = 'J' + (Letters 0xF6) + 'rg M' + (Letters 0xFC) + 'ller'
$cyrillic = (Letters 0x418, 0x432, 0x430, 0x43D) + ' ' + (Letters 0x41F, 0x435, 0x442, 0x440, 0x43E, 0x432)
$odd = 'caf' + (Letters 0xE9) + ' ' + (Letters 0x434, 0x430) + '.txt'

function Note([string]$line) { $script:report.Add($line) }

# Takes out what tells who ran this.
function Private([string]$text) {
    $secrets = @($base, $script:cloud, $kept.USERPROFILE, $env:COMPUTERNAME, $env:USERNAME) |
        Where-Object { $_ -and $_.Length -gt 2 }
    foreach ($secret in $secrets) {
        $text = [regex]::Replace($text, [regex]::Escape($secret), '...', 'IgnoreCase')
    }
    return $text
}

function Fail([string]$why) {
    if (Test-Path $said) {
        $why += "`n" + ((Get-Content $said -Encoding UTF8 | ForEach-Object { "        $_" }) -join "`n")
    }
    throw $why
}
# cmd joins both outputs. PowerShell would make errors of what comes on stderr.
function Expect([int]$wanted, [string]$line) {
    cmd /d /s /c "$line >""$said"" 2>&1"
    if ($LASTEXITCODE -ne $wanted) { Fail "exit code $LASTEXITCODE instead of $wanted from: $line" }
}
function Says([string]$pattern) {
    if (-not (Select-String -Path $said -Pattern $pattern -CaseSensitive -Quiet -Encoding UTF8)) {
        Fail "it does not say ""$pattern"""
    }
}
function Names([string]$text) {
    if (-not (Select-String -Path $said -Pattern $text -SimpleMatch -Quiet -Encoding UTF8)) {
        Fail "it does not name ""$text"""
    }
}
function Complete {
    if (Select-String -Path $said -Pattern '^(Incomplete recording|Not recorded)' -Quiet -Encoding UTF8) {
        Fail 'something is not recorded'
    }
}
# A program can be on the PATH and still not work: Windows has a python that only opens the store.
function Works([string]$program) {
    if (-not (Get-Command $program -ErrorAction SilentlyContinue)) { return $false }
    cmd /d /s /c "$program --version >nul 2>&1"
    return $LASTEXITCODE -eq 0
}

# One line of the report. The body returns nothing, or why there was nothing to check.
function Check([string]$what, [scriptblock]$body) {
    $script:checks++
    Remove-Item $said -ErrorAction SilentlyContinue
    try {
        $why = & $body
        if ($why) { Note "  skipped  ${what}: $why" } else { Note "  ok       $what" }
    } catch {
        $script:failures++
        Note "  FAILED   ${what}: $(Private "$_")"
    }
}

# usage: Try-Place <what it is called in the report> <folder> [<folder of the project>]
# Without a folder for the project, the place is the home of a user: the project, TEMP and the
# folders for settings are in it, too.
function Try-Place([string]$kind, [string]$place, [string]$project) {
    Note ''
    Note "In ${kind}:"
    $program = "$place\runtell"
    $ownsHome = -not $project
    if ($ownsHome) { $project = "$place\project" }
    New-Item -ItemType Directory $project, "$place\unpacked" | Out-Null
    if ($ownsHome) {
        # What a user with such a name has: Runtell keeps its files of a run in TEMP.
        foreach ($name in 'home', 'temporary', 'roaming', 'local') {
            New-Item -ItemType Directory "$place\$name" | Out-Null
        }
        $env:USERPROFILE = "$place\home"
        $env:TEMP = $env:TMP = "$place\temporary"
        $env:APPDATA = "$place\roaming"
        $env:LOCALAPPDATA = "$place\local"
    }

    Check 'unpack the archive and add it to PATH' {
        Expand-Archive $Archive "$place\unpacked"
        Move-Item "$place\unpacked\runtell-*" $program
        foreach ($file in 'bin\runtell.exe', 'lib\runtell\runtell32.dll', 'lib\runtell\runtell64.dll') {
            if (-not (Test-Path "$program\$file")) { Fail "$file is missing" }
        }
        $env:PATH = "$program\bin;$($kept.PATH)"
        Set-Location $project
        Expect 0 'runtell --version'
        Says "^runtell $([regex]::Escape($version))$"
    }
    if (-not (Test-Path "$program\bin\runtell.exe")) { return }
    Set-Location $project
    Set-Content config.txt hello

    Check 'the first run of the README, saved with -o' {
        Expect 0 'runtell -o good.rec cmd /d /c type config.txt'
        Complete
        Says '^hello$'
        Says '^exit code 0 after '
        Says '^  \./config\.txt$'
    }
    Check 'diff finds the missing file' {
        Rename-Item config.txt config.bak
        try { Expect 1 'runtell -o bad.rec.gz cmd /d /c type config.txt' } finally { Rename-Item config.bak config.txt }
        Complete
        Expect 1 'runtell diff good.rec bad.rec.gz'
        Says '^  \./config\.txt  *read in A, not found in B$'
    }
    Check '--html makes a whole page' {
        Expect 1 'runtell diff good.rec bad.rec.gz --html report.html'
        $page = Get-Content report.html -Raw -Encoding UTF8
        if (-not $page.Contains('config.txt') -or -not $page.Contains('</html>')) { Fail 'report.html is not complete' }
    }
    Check 'a batch file' {
        Set-Content task.cmd '@echo off', 'type config.txt >copy.txt', 'echo done %~1 and %~2'
        Expect 0 'runtell .\task.cmd one "two words"'
        Complete
        Says '^done one and two words$'
        Says '^  wrote  *\./copy\.txt$'
    }
    Check 'PowerShell' {
        Expect 0 'runtell powershell -NoProfile -Command "Get-Content config.txt | Set-Content shell.txt"'
        Complete
        Says '^  wrote  *\./shell\.txt$'
    }
    Check 'a 32-bit program' {
        if (-not (Test-Path "$env:SystemRoot\SysWOW64\cmd.exe")) { return 'this Windows has none' }
        Expect 0 "runtell $env:SystemRoot\SysWOW64\cmd.exe /d /c ""echo 32>bits.txt"""
        Complete
        Says '^  wrote  *\./bits\.txt$'
    }
    Check 'a file name with letters of other languages' {
        Expect 0 "runtell cmd /d /c copy config.txt ""$odd"""
        Complete
        if (-not (Test-Path $odd)) { Fail 'the file is not there' }
        Names "./$odd"
    }
    Check 'exit codes' {
        Expect 3 'runtell cmd /d /c "exit 3"'
        Says '^exit code 3 after '
        Expect 127 'runtell no-such-program'
    }
    Check 'git status' {
        if (-not (Works git)) { return 'git is not installed' }
        Expect 0 'git init -q repository'
        Expect 0 'runtell git -C repository status --short'
        Complete
        Says '^exit code 0 after '
    }
    Check 'python' {
        if (-not (Works python)) { return 'python is not installed' }
        Expect 0 'runtell python -c "open(''python.txt'', ''w'').write(''x'')"'
        Complete
        Says '^  wrote  *\./python\.txt$'
    }
    Check 'npm install' {
        if (-not (Works npm)) { return 'npm is not installed' }
        New-Item -ItemType Directory package | Out-Null
        Set-Location package
        Set-Content package.json '{ "name": "try", "version": "1.0.0", "private": true }'
        $env:npm_config_update_notifier = $env:npm_config_audit = $env:npm_config_fund = 'false'
        Expect 0 'runtell npm install'
        Complete
        Says '^  wrote  *\./package-lock\.json$'
    }

    Check 'remove it, and nothing is left' {
        Set-Location $base
        Remove-Item -Recurse -Force $program, $project
        if (-not $ownsHome) { return }
        # Other programs keep caches there. Ours are the names with "runtell".
        $left = Get-ChildItem $place -Recurse -Force -Filter '*runtell*' | ForEach-Object { $_.Name }
        if ($left) { Fail "this is left: $($left -join ', ')" }
    }
}

function Restore {
    foreach ($name in $kept.Keys) { [Environment]::SetEnvironmentVariable($name, $kept[$name]) }
    Set-Location $old
}

# ---- The system, as far as it matters ----

$os = Get-CimInstance Win32_OperatingSystem
$current = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
$build = "$($os.Version).$($current.UBR)"
Note "Runtell $version on $($os.Caption.Trim()), $build, $env:PROCESSOR_ARCHITECTURE"
$pages = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Nls\CodePage'
Note "Language: $((Get-UICulture).Name), code pages $($pages.ACP) and $($pages.OEMCP)"
$console = 'the old console or another terminal'
if ($env:WT_SESSION) { $console = 'Windows Terminal' } elseif ($env:TERM_PROGRAM) { $console = $env:TERM_PROGRAM }
Note "Console: $console, PowerShell $($PSVersionTable.PSVersion)"
try {
    $defender = Get-MpComputerStatus
    $live = if ($defender.RealTimeProtectionEnabled) { 'on' } else { 'off' }
    Note "Defender: real-time protection $live, intelligence $($defender.AntivirusSignatureVersion)"
} catch {
    Note 'Defender: not there, or it does not answer'
}
$policy = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\CI\Policy' -ErrorAction SilentlyContinue
$smart = 'not there'
if ($policy -and $null -ne $policy.VerifiedAndReputablePolicyState) {
    $smart = @('off', 'on', 'evaluating')[$policy.VerifiedAndReputablePolicyState]
}
Note "Smart App Control: $smart"
$marked = [bool](Get-Item $Archive -Stream Zone.Identifier -ErrorAction SilentlyContinue)
Note "The archive is marked as downloaded from the internet: $(if ($marked) { 'yes' } else { 'no' })"

# ---- The list ----

$cloud = @($env:OneDrive, $env:OneDriveConsumer, $env:OneDriveCommercial) |
    Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
New-Item -ItemType Directory $base | Out-Null
try {
    $places = @(
        @('the home of a user with a plain name', "$base\anna", ''),
        @('the home of a user with a space in the name', "$base\Anna Lee", ''),
        @("the home of a user called $umlauts", "$base\$umlauts", ''),
        @("the home of a user called $cyrillic", "$base\$cyrillic", ''))
    # There the project is in OneDrive and the program is not, as after the install of the README.
    if ($cloud) { $places += , @('a project in OneDrive', "$base\cloud", "$cloud\runtell try $PID") }
    foreach ($place in $places) {
        try {
            New-Item -ItemType Directory $place[1] | Out-Null
            Try-Place $place[0] $place[1] $place[2]
        } catch {
            $failures++
            Note "  FAILED   $(Private "$_")"
        } finally {
            Restore
            Remove-Item -Recurse -Force $place[1] -ErrorAction SilentlyContinue
            if ($place[2]) { Remove-Item -Recurse -Force $place[2] -ErrorAction SilentlyContinue }
        }
    }
    if (-not $cloud) {
        Note ''
        Note 'This computer has no OneDrive folder.'
    }
} finally {
    Restore
    Remove-Item -Recurse -Force $base -ErrorAction SilentlyContinue
}

# ---- What the virus scanner thought of it ----

try {
    $threats = @(Get-MpThreatDetection | Where-Object {
        $_.InitialDetectionTime -ge $started -and "$($_.Resources)" -match 'runtell' })
    foreach ($threat in $threats) {
        $failures++
        $name = (Get-MpThreat -ThreatID $threat.ThreatID -ErrorAction SilentlyContinue).ThreatName
        Note "  FAILED   Defender took a file of Runtell for $name"
    }
} catch { }

Note ''
Note $(if ($failures) { "$failures of $checks checks FAILED" } else { "All $checks checks passed" })
# Otherwise the names with other letters arrive as question marks.
try { [Console]::OutputEncoding = [Text.Encoding]::UTF8 } catch { }
$report | ForEach-Object { Write-Output $_ }
exit $(if ($failures) { 1 } else { 0 })
