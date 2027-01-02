# Asks Microsoft Defender about the Windows archive of a release: the file that people download,
# and the files in it. Runtell loads a library into other programs as malware does, so a scanner
# may object. Needs an administrator and only the PowerShell 5.1 that every Windows has.
# usage: defender.ps1 <archive>
# Prints "ok", the system and the versions of Defender, or what is wrong.
param([Parameter(Mandatory)][string]$Archive)
$ErrorActionPreference = 'Stop'

$Archive = (Resolve-Path $Archive).Path
$system = "$((Get-CimInstance Win32_OperatingSystem).Caption.Trim()), $env:PROCESSOR_ARCHITECTURE"
$top = Join-Path ([IO.Path]::GetTempPath()) "defender $PID"
$said = "$top\said.txt"

function Fail([string]$why) {
    if (Test-Path $said) { $why += "`n" + ((Get-Content $said | ForEach-Object { "    $_" }) -join "`n") }
    throw $why
}

# The newest Defender is in ProgramData. The one in Program Files came with Windows.
function Find-Defender {
    $platform = "$env:ProgramData\Microsoft\Windows Defender\Platform"
    # Next to the folders with versions there can be others, such as a link to the current one.
    $found = @(Get-ChildItem "$platform\*\MpCmdRun.exe" -ErrorAction SilentlyContinue |
        Where-Object { $_.Directory.Name -match '^\d+(\.\d+){1,3}(-|$)' } |
        Sort-Object { [version]($_.Directory.Name -replace '-.*$', '') } -Descending)
    if ($found) { return $found[0].FullName }
    $first = "$env:ProgramFiles\Windows Defender\MpCmdRun.exe"
    if (Test-Path $first) { return $first }
    Fail 'Microsoft Defender is not installed'
}

# cmd joins both outputs. PowerShell would make errors of what comes on stderr. Returns the exit
# code. What Defender said is in $said, whatever encoding it chose.
function Ask([string]$arguments) {
    cmd /d /s /c """$defender"" $arguments >""$said"" 2>&1"
    $code = $LASTEXITCODE
    $text = [Text.Encoding]::Default.GetString([IO.File]::ReadAllBytes($said)) -replace "`0", ''
    Set-Content $said $text
    return $code
}

# -DisableRemediation: nothing is removed, the folders that the machine excludes from scans are
# scanned anyway, and so is the inside of archives. 0 means nothing found, 2 a threat or an error.
function Scan([string]$path) {
    return Ask "-Scan -ScanType 3 -File ""$path"" -DisableRemediation"
}

function Try-It {
    $script:defender = Find-Defender

    # What Defender knows today, not on the day the machine was made.
    if ((Ask '-SignatureUpdate') -ne 0 -and (Ask '-SignatureUpdate -MMPC') -ne 0) {
        Fail 'Defender cannot update what it knows'
    }
    $status = Get-MpComputerStatus
    $script:versions = "Defender $($status.AMProductVersion), engine $($status.AMEngineVersion), " +
        "intelligence $($status.AntivirusSignatureVersion) of " +
        $status.AntivirusSignatureLastUpdated.ToUniversalTime().ToString('yyyy-MM-dd')

    # A scanner that is switched off finds nothing, and that must not look like a good result. So
    # it has to find the harmless file that every scanner knows. In two parts, so that nobody
    # takes this script for it.
    $test = "$top\test file.com"
    $known = 'X5O!P%@AP[4\PZX54(P^)7CC)7}$EICAR-' + 'STANDARD-ANTIVIRUS-TEST-FILE!$H+H*'
    # With all protections on, Defender refuses the file or takes it away before the scan. That is
    # an answer too.
    $code = 0
    try {
        [IO.File]::WriteAllText($test, $known, [Text.Encoding]::ASCII)
        $code = Scan $test
    } catch [IO.IOException], [UnauthorizedAccessException] { }
    if (Test-Path $test) {
        if ($code -ne 2 -or -not (Select-String -Path $said -Pattern 'EICAR' -Quiet)) {
            Fail "Defender does not find its test file, so its silence about Runtell means nothing (exit code $code)"
        }
        Remove-Item $test
    }
    Remove-Item $said -ErrorAction SilentlyContinue

    $ProgressPreference = 'SilentlyContinue'
    Expand-Archive $Archive "$top\unpacked"
    $files = @(Get-ChildItem "$top\unpacked" -Recurse -File)
    foreach ($file in 'bin\runtell.exe', 'lib\runtell\runtell32.dll', 'lib\runtell\runtell64.dll') {
        if (-not (Test-Path "$top\unpacked\runtell-*\$file")) { Fail "$file is missing" }
    }
    foreach ($path in $Archive, "$top\unpacked") {
        $code = Scan $path
        if ($code -ne 0) { Fail "Defender objects to $path or cannot scan it (exit code $code)" }
    }
    $script:scanned = "$(Split-Path $Archive -Leaf) and the $($files.Count) files in it"
}

New-Item -ItemType Directory $top | Out-Null
$failed = $null
try { Try-It } catch { $failed = $_ }
Remove-Item -Recurse -Force $top -ErrorAction SilentlyContinue
if ($failed) {
    Write-Output "FAILED on ${system}: $failed"
    exit 1
}
Write-Output "ok: $system, $versions, finds nothing in $scanned"
