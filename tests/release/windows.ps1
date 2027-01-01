# Installs the archive of a release on Windows, uses it like a new user, and removes it as the
# README says. Needs only the PowerShell 5.1 that every Windows has.
# usage: windows.ps1 <archive>
# Prints "ok" and the name of the system, or what is wrong.
param([Parameter(Mandatory)][string]$Archive)
$ErrorActionPreference = 'Stop'

$Archive = (Resolve-Path $Archive).Path
$version = (Split-Path $Archive -Leaf) -replace '^runtell-([0-9.]+)-.*', '$1'
$control = Get-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control
$system = "$((Get-CimInstance Win32_OperatingSystem).Caption.Trim()), $env:PROCESSOR_ARCHITECTURE"
if ($control.PSObject.Properties['ContainerType']) { $system += ", in a container as $env:USERNAME" }
$old = [Environment]::CurrentDirectory
$top = Join-Path ([IO.Path]::GetTempPath()) "new user $PID"
$said = "$top\said.txt"

function Fail([string]$why) {
    if (Test-Path $said) { $why += "`n" + ((Get-Content $said | ForEach-Object { "    $_" }) -join "`n") }
    throw $why
}
# cmd joins both outputs. PowerShell would make errors of what comes on stderr.
function Expect([int]$wanted, [string]$line) {
    cmd /d /s /c "$line >""$said"" 2>&1"
    if ($LASTEXITCODE -ne $wanted) { Fail "exit code $LASTEXITCODE instead of $wanted from: $line" }
}
function Says([string]$pattern) {
    if (-not (Select-String -Path $said -Pattern $pattern -CaseSensitive -Quiet)) {
        Fail "it does not say ""$pattern"""
    }
}
function Complete {
    if (Select-String -Path $said -Pattern '^(Incomplete recording|Not recorded)' -Quiet) {
        Fail 'something is not recorded'
    }
}

function Try-It {
    # ---- Install ----

    $home_ = "$top\home"
    $program = "$home_\runtell"
    New-Item -ItemType Directory "$home_\project", "$top\temporary", "$top\unpacked" | Out-Null
    $env:USERPROFILE = $home_
    $env:TEMP = $env:TMP = "$top\temporary"
    $ProgressPreference = 'SilentlyContinue'
    Expand-Archive $Archive "$top\unpacked"
    Move-Item "$top\unpacked\runtell-*" $program
    foreach ($file in 'bin\runtell.exe', 'lib\runtell\runtell32.dll', 'lib\runtell\runtell64.dll',
        'share\doc\runtell\LICENSE', 'share\doc\runtell\LICENSE.miniz',
        'share\doc\runtell\LICENSE.detours', 'share\man\man1\runtell.1') {
        if (-not (Test-Path "$program\$file") -or (Get-Item "$program\$file").Length -eq 0) {
            Fail "$file is missing"
        }
    }
    $env:PATH = "$program\bin;$env:PATH"

    # ---- Use ----

    Set-Location "$home_\project"
    Expect 0 'runtell --version'
    Says "^runtell $([regex]::Escape($version))$"

    # The first run and comparison in the README use PowerShell and a cmd built-in.
    Set-Content config.txt hello
    Expect 0 'runtell -o good.rec cmd /d /c type config.txt'
    Complete
    Says '^hello$'
    Says '^  \./config\.txt$'
    Rename-Item config.txt config.bak
    Expect 1 'runtell -o bad.rec.gz cmd /d /c type config.txt'
    Complete
    Expect 1 'runtell diff good.rec bad.rec.gz'
    Says '^  \./config\.txt  *read in A, not found in B$'
    Remove-Item config.bak, good.rec, bad.rec.gz

    Set-Content config.txt one
    Set-Content log.txt start

    # Not ">>", because cmd opens the file for reading, too, and then nobody knows if it has changed.
    $work = 'cmd /d /c "type config.txt && echo run>log.txt && echo new>new.txt"'
    Expect 0 "runtell $work"
    Complete
    Says '^one$'
    Says '^exit code 0 after '
    Says '^  changed  *\./log\.txt$'
    Says '^  wrote  *\./new\.txt$'
    Says '^  \./config\.txt$'

    Expect 0 "runtell -o good.rec $work"
    Complete
    if ([IO.File]::ReadAllBytes("$home_\project\good.rec")[0] -ne 0x7b) { Fail 'good.rec is not JSON' }
    Remove-Item config.txt
    Expect 1 "runtell -o bad.rec.gz $work"
    Complete
    $start = [IO.File]::ReadAllBytes("$home_\project\bad.rec.gz")
    if ($start[0] -ne 0x1f -or $start[1] -ne 0x8b) { Fail 'bad.rec.gz is not compressed' }

    Expect 0 'runtell show good.rec'
    Says '^  changed  *\./log\.txt$'
    Expect 0 'runtell show bad.rec.gz'
    Says '^exit code 1 after '
    Says '^  \./config\.txt$'
    Expect 1 'runtell diff good.rec bad.rec.gz'
    Says '^  \./config\.txt  *read in A, not found in B$'
    Expect 1 'runtell diff good.rec bad.rec.gz --html report.html'
    $page = Get-Content report.html -Raw
    if (-not $page.Contains('config.txt') -or -not $page.Contains('</html>')) {
        Fail 'report.html is not complete'
    }

    Expect 3 'runtell cmd /d /c "exit 3"'
    Says '^exit code 3 after '
    Expect 127 'runtell no-such-program'

    # A program of 32 bits needs the other library.
    Expect 0 "runtell $env:SystemRoot\SysWOW64\cmd.exe /d /c ""echo 32>bits.txt"""
    Complete
    Says '^  wrote  *\./bits\.txt$'

    # ---- Remove: the same as in the README ----

    Remove-Item -Recurse $program

    Set-Location $top
    Remove-Item -Recurse "$home_\project"
    $places = @($home_, "$top\temporary") | ForEach-Object { Get-ChildItem $_ -Recurse -Force }
    $names = @($env:APPDATA, $env:LOCALAPPDATA, $env:ProgramData) | Where-Object { $_ } |
        ForEach-Object { Get-ChildItem $_ -Depth 1 -Force -Filter '*runtell*' -ErrorAction SilentlyContinue }
    $left = @($places) + @($names) | Where-Object { $_ } | ForEach-Object { $_.FullName }
    if ($left) {
        Remove-Item $said
        Fail "this is left after removing it: $($left -join ', ')"
    }
}

New-Item -ItemType Directory $top | Out-Null
$failed = $null
try { Try-It } catch { $failed = $_ }
Set-Location $old
Remove-Item -Recurse -Force $top -ErrorAction SilentlyContinue
if ($failed) {
    Write-Output "FAILED on ${system}: $failed"
    exit 1
}
Write-Output "ok: $system"
