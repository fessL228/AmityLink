# AmityLink launcher smoke test (Windows host, PowerShell).
#
# Builds the launcher with a throwaway Ed25519 test key generated at runtime
# under %TEMP% (never stored in the repository) and drives the update, rollback
# and fallback flows with the stub clients. Also checks the default
# (placeholder-key) build rejects a validly signed package.
#
# Requires: PowerShell 5+, Python 3 + cryptography, the VC6 toolchain under
# %TEMP%\opencode\amity-vc6-sp3\VC98 (or a VC6 prompt), tools/update_package.py.
#
# Usage: powershell -File tablet\launcher\test\run_smoke.ps1
param([string]$ProjectRoot = '')

$ErrorActionPreference = 'Stop'
if ($ProjectRoot -eq '') {
    $ProjectRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
}
$root = (Resolve-Path $ProjectRoot).Path
$tools = Join-Path $root 'tools'
$src = Join-Path $root 'tablet\launcher'
$smoke = Join-Path $env:TEMP 'opencode\launcher-smoke'
$script:failures = @()

function Assert([string]$what, [bool]$cond) {
    if ($cond) { Write-Host "  PASS: $what" }
    else { Write-Host "  FAIL: $what"; $script:failures += $what }
}

function Invoke-Py([string]$toolsDir, [string]$mode, [string[]]$extraArgs) {
    $py = Join-Path $smoke 'up_helper.py'
    & python $py $toolsDir $mode @extraArgs
    if ($LASTEXITCODE -ne 0) { throw "python $mode failed" }
}

function New-Case([string]$name) {
    $d = Join-Path $smoke "cases\$name"
    New-Item -ItemType Directory -Force -Path $d | Out-Null
    Copy-Item (Join-Path $smoke 'build\launcher\AMITY.EXE') (Join-Path $d 'AMITY.EXE') -Force
    Copy-Item (Join-Path $smoke 'build\launcher\stub_ready.exe') (Join-Path $d 'CLIENTA.EXE') -Force
    Copy-Item (Join-Path $smoke 'build\launcher\stub_ready.exe') (Join-Path $d 'CLIENTB.EXE') -Force
    Set-Content -Path (Join-Path $d 'AMITY.INI') -Value "[net]`r`nHost=192.0.2.1`r`n" -Encoding ascii
    Set-State $d 'A' 'A' 0 0
    return $d
}

function Set-State([string]$dir, [string]$active, [string]$lastgood, [int]$va, [int]$vb) {
    Set-Content -Path (Join-Path $dir 'AMITY.STA') -Value (
        "ACTIVE=$active`r`nLASTGOOD=$lastgood`r`nVERA=$va`r`nVERB=$vb`r`n") -Encoding ascii
}

function Get-State([string]$dir) {
    $h = @{}
    foreach ($l in (Get-Content (Join-Path $dir 'AMITY.STA'))) {
        $p = $l -split '=', 2
        if ($p.Count -eq 2) { $h[$p[0]] = $p[1] }
    }
    return $h
}

function Invoke-Case([string]$dir, [int]$timeoutMs = 2000, [int]$handoffMs = -1) {
    $env:AMITY_READY_TIMEOUT_MS = "$timeoutMs"
    if ($handoffMs -ge 0) { $env:AMITY_HANDOFF_TIMEOUT_MS = "$handoffMs" }
    try {
        $p = Start-Process -FilePath (Join-Path $dir 'AMITY.EXE') -WorkingDirectory $dir -PassThru -Wait
    } finally {
        Remove-Item Env:\AMITY_READY_TIMEOUT_MS -ErrorAction SilentlyContinue
        Remove-Item Env:\AMITY_HANDOFF_TIMEOUT_MS -ErrorAction SilentlyContinue
    }
    return $p.ExitCode
}

function Get-Ldr([string]$dir) {
    return Get-Content (Join-Path $dir 'AMITY.LDR') -ErrorAction SilentlyContinue
}

function Ldr-Has([string[]]$lines, [string]$marker) {
    return (($lines | Select-String -SimpleMatch $marker).Count -gt 0)
}

function Stub-Log([string]$dir) {
    return Get-Content (Join-Path $dir 'stub.log') -ErrorAction SilentlyContinue
}

function Stub-Ran([string[]]$log, [string]$exe) {
    return (($log | Select-String -SimpleMatch $exe).Count -gt 0)
}

function Sha256([string]$path) {
    return (Get-FileHash -Algorithm SHA256 $path).Hash
}

Write-Host '== 0. build the default (placeholder-key) launcher in the project =='
& (Join-Path $src 'build_launcher.bat')
if ($LASTEXITCODE -ne 0) { throw 'default launcher build failed' }
$projectLoader = Join-Path $root 'build\launcher\AMITY.EXE'
Assert 'default build produced AMITY.EXE' (Test-Path $projectLoader)

Write-Host '== 1. prepare smoke tree and test key =='
if (Test-Path $smoke) { Remove-Item -Recurse -Force $smoke }
New-Item -ItemType Directory -Force -Path (Join-Path $smoke 'keys') | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $smoke 'keys2') | Out-Null
Copy-Item -Recurse -Force $src (Join-Path $smoke 'tablet\launcher')
Copy-Item (Join-Path $src 'test\up_helper.py') (Join-Path $smoke 'up_helper.py') -Force

Invoke-Py $tools 'keygen' @(
    (Join-Path $smoke 'keys\test_priv.pem'),
    (Join-Path $smoke 'keys\test_pub.raw'),
    (Join-Path $smoke 'keys\test_public_key.h'))
Invoke-Py $tools 'keygen' @(
    (Join-Path $smoke 'keys2\test_priv.pem'),
    (Join-Path $smoke 'keys2\test_pub.raw'),
    (Join-Path $smoke 'keys2\test_public_key.h'))

Write-Host '== 2. build the smoke launcher with the test key =='
$env:AMITY_PUBKEY_H = Join-Path $smoke 'keys\test_public_key.h'
try {
    & (Join-Path $smoke 'tablet\launcher\build_launcher.bat')
} finally {
    Remove-Item Env:\AMITY_PUBKEY_H -ErrorAction SilentlyContinue
}
if ($LASTEXITCODE -ne 0) { throw 'smoke launcher build failed' }
$smokeLoader = Join-Path $smoke 'build\launcher\AMITY.EXE'
Assert 'smoke build produced AMITY.EXE' (Test-Path $smokeLoader)

Write-Host '== 3. SHA-256 known-answer self test =='
& (Join-Path $smoke 'build\launcher\sha256_selftest.exe')
Assert 'sha256 self test exit 0' ($LASTEXITCODE -eq 0)

Write-Host '== 4. packages =='
$stubReady = Join-Path $smoke 'build\launcher\stub_ready.exe'
$stubCrash = Join-Path $smoke 'build\launcher\stub_crash.exe'
$stubHang = Join-Path $smoke 'build\launcher\stub_hang.exe'
Invoke-Py $tools 'pack' @($stubReady, 2, (Join-Path $smoke 'keys\test_priv.pem'), (Join-Path $smoke 'keys\pkg_v2_ready.amu'))
Invoke-Py $tools 'pack' @($stubCrash, 2, (Join-Path $smoke 'keys\test_priv.pem'), (Join-Path $smoke 'keys\pkg_v2_crash.amu'))
Invoke-Py $tools 'pack' @($stubReady, 1, (Join-Path $smoke 'keys\test_priv.pem'), (Join-Path $smoke 'keys\pkg_v1_ready.amu'))
Invoke-Py $tools 'pack' @($stubCrash, 3, (Join-Path $smoke 'keys\test_priv.pem'), (Join-Path $smoke 'keys\pkg_v3_crash.amu'))
Invoke-Py $tools 'pack' @($stubReady, 2, (Join-Path $smoke 'keys2\test_priv.pem'), (Join-Path $smoke 'keys\pkg_v2_badkey.amu'))
$pkgReadySha = Sha256 (Join-Path $smoke 'keys\pkg_v2_ready.amu')
$pkgCrashSha = Sha256 (Join-Path $smoke 'keys\pkg_v2_crash.amu')

Write-Host '== S1 normal start, active slot acknowledges =='
$d = New-Case 'S1_normal_ack'
Set-State $d 'A' 'A' 1 0
$rc = Invoke-Case $d
$st = Get-State $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S1 exit 0' ($rc -eq 0)
Assert 'S1 lastgood=A' ($st['LASTGOOD'] -eq 'A')
Assert 'S1 active=A' ($st['ACTIVE'] -eq 'A')
Assert 'S1 CLIENTA ran' (Stub-Ran $log 'CLIENTA.EXE')
Assert 'S1 readiness acknowledged' (Ldr-Has $ldr 'readiness acknowledged')
Assert 'S1 AMITY.INI preserved' ((Get-Content (Join-Path $d 'AMITY.INI')) -join '' -eq '[net]Host=192.0.2.1')

Write-Host '== S2 active crashes, fallback to last good =='
$d = New-Case 'S2_fallback'
Set-State $d 'B' 'A' 1 1
Copy-Item $stubCrash (Join-Path $d 'CLIENTB.EXE') -Force
$rc = Invoke-Case $d
$st = Get-State $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S2 exit 0' ($rc -eq 0)
Assert 'S2 fell back to A' ($st['ACTIVE'] -eq 'A')
Assert 'S2 lastgood=B (previously active preserved)' ($st['LASTGOOD'] -eq 'B')
Assert 'S2 CLIENTB tried first' (Stub-Ran $log 'CLIENTB.EXE')
Assert 'S2 CLIENTA ran as fallback' (Stub-Ran $log 'CLIENTA.EXE')
Assert 'S2 fallback logged' (Ldr-Has $ldr 'falling back to last good slot')

Write-Host '== S3 active slot is not a Win95 PE, switch to other =='
$d = New-Case 'S3_pe_switch'
Set-State $d 'A' 'A' 0 0
Set-Content -Path (Join-Path $d 'CLIENTA.EXE') -Value 'this is not an exe' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S3 exit 0' ($rc -eq 0)
Assert 'S3 switched to B' ($st['ACTIVE'] -eq 'B')
Assert 'S3 CLIENTB ran' (Stub-Ran $log 'CLIENTB.EXE')
Assert 'S3 PE switch logged' (Ldr-Has $ldr 'Win95/PE check; switching')

Write-Host '== S4 package signed by wrong key is rejected =='
$d = New-Case 'S4_bad_signature'
Set-State $d 'A' 'A' 1 0
Copy-Item (Join-Path $smoke 'keys\pkg_v2_badkey.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S4 exit 0' ($rc -eq 0)
Assert 'S4 INSTALL.REQ consumed' (-not (Test-Path (Join-Path $d 'INSTALL.REQ')))
Assert 'S4 UPDATE.PKG kept' (Test-Path (Join-Path $d 'UPDATE.PKG'))
Assert 'S4 state unchanged' ($st['ACTIVE'] -eq 'A' -and $st['VERA'] -eq '1')
Assert 'S4 CLIENTA ran' (Stub-Ran $log 'CLIENTA.EXE')
Assert 'S4 validation failure logged' (Ldr-Has $ldr 'failed validation')

Write-Host '== S5 package version not newer than active is rejected =='
$d = New-Case 'S5_version_reject'
Set-State $d 'A' 'A' 1 0
Copy-Item (Join-Path $smoke 'keys\pkg_v1_ready.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$ldr = Get-Ldr $d
Assert 'S5 exit 0' ($rc -eq 0)
Assert 'S5 INSTALL.REQ consumed' (-not (Test-Path (Join-Path $d 'INSTALL.REQ')))
Assert 'S5 UPDATE.PKG kept' (Test-Path (Join-Path $d 'UPDATE.PKG'))
Assert 'S5 state unchanged' ($st['ACTIVE'] -eq 'A' -and $st['VERA'] -eq '1')
Assert 'S5 not-newer rejection logged' (Ldr-Has $ldr 'not newer than active')

Write-Host '== S6 install success: trial acknowledges, promote =='
$d = New-Case 'S6_install_success'
Set-State $d 'A' 'A' 1 0
Copy-Item (Join-Path $smoke 'keys\pkg_v2_ready.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S6 exit 0' ($rc -eq 0)
Assert 'S6 promoted to B' ($st['ACTIVE'] -eq 'B')
Assert 'S6 last good preserved A' ($st['LASTGOOD'] -eq 'A')
Assert 'S6 VERB=2' ($st['VERB'] -eq '2')
Assert 'S6 INSTALL.REQ gone' (-not (Test-Path (Join-Path $d 'INSTALL.REQ')))
Assert 'S6 UPDATE.PKG gone' (-not (Test-Path (Join-Path $d 'UPDATE.PKG')))
Assert 'S6 CLIENTB == package payload' ((Sha256 (Join-Path $d 'CLIENTB.EXE')) -eq (Sha256 $stubReady))
Assert 'S6 CLIENTB ran (trial)' (Stub-Ran $log 'CLIENTB.EXE')
Assert 'S6 promotion logged' (Ldr-Has $ldr 'promoted: active B, last good A')

Write-Host '== S7 install trial fails, keep previous active =='
$d = New-Case 'S7_install_fail_trial'
Set-State $d 'A' 'A' 1 0
Copy-Item (Join-Path $smoke 'keys\pkg_v2_crash.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S7 exit 0' ($rc -eq 0)
Assert 'S7 active unchanged A' ($st['ACTIVE'] -eq 'A')
Assert 'S7 lastgood unchanged A' ($st['LASTGOOD'] -eq 'A')
Assert 'S7 VERB not promoted' ($st['VERB'] -eq '0')
Assert 'S7 INSTALL.REQ consumed' (-not (Test-Path (Join-Path $d 'INSTALL.REQ')))
Assert 'S7 UPDATE.PKG kept for retry' (Test-Path (Join-Path $d 'UPDATE.PKG'))
Assert 'S7 previous inactive CLIENTB restored, not left as crashing candidate' ((Sha256 (Join-Path $d 'CLIENTB.EXE')) -eq (Sha256 $stubReady))
Assert 'S7 CLIENTB.OLD backup removed' (-not (Test-Path (Join-Path $d 'CLIENTB.OLD')))
Assert 'S7 CLIENTA ran after failure' (Stub-Ran $log 'CLIENTA.EXE')
Assert 'S7 no-acknowledge logged' (Ldr-Has $ldr 'did not acknowledge readiness')

Write-Host '== S8 rollback request =='
$d = New-Case 'S8_rollback'
Set-State $d 'B' 'A' 1 2
Set-Content -Path (Join-Path $d 'ROLLBACK.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S8 exit 0' ($rc -eq 0)
Assert 'S8 active back to A' ($st['ACTIVE'] -eq 'A')
Assert 'S8 ROLLBACK.REQ gone' (-not (Test-Path (Join-Path $d 'ROLLBACK.REQ')))
Assert 'S8 CLIENTA ran after rollback' (Stub-Ran $log 'CLIENTA.EXE')
Assert 'S8 rollback logged' (Ldr-Has $ldr 'rolling back')

Write-Host '== S9 hang: timeout, terminate, fallback =='
$d = New-Case 'S9_hang_timeout'
Set-State $d 'B' 'A' 1 1
Copy-Item $stubHang (Join-Path $d 'CLIENTB.EXE') -Force
$rc = Invoke-Case $d 1500
$st = Get-State $d
$ldr = Get-Ldr $d
$log = Stub-Log $d
Assert 'S9 exit 0' ($rc -eq 0)
Assert 'S9 fell back to A' ($st['ACTIVE'] -eq 'A')
Assert 'S9 timeout logged' (Ldr-Has $ldr 'readiness timeout')
Assert 'S9 CLIENTA ran' (Stub-Ran $log 'CLIENTA.EXE')

Write-Host '== S10 corrupt state file resets to defaults =='
$d = New-Case 'S10_corrupt_state'
Set-Content -Path (Join-Path $d 'AMITY.STA') -Value "garbage`r`nACTIVE=X`r`n" -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$ldr = Get-Ldr $d
Assert 'S10 exit 0' ($rc -eq 0)
Assert 'S10 reset to A' ($st['ACTIVE'] -eq 'A' -and $st['LASTGOOD'] -eq 'A')
Assert 'S10 corrupt state logged' (Ldr-Has $ldr 'state file corrupt')

Write-Host '== S11 state temp (AMITY.ST1) restore after interrupted write =='
$d = New-Case 'S11_state_tmp_restore'
Remove-Item (Join-Path $d 'AMITY.STA') -Force
Set-Content -Path (Join-Path $d 'AMITY.ST1') -Value (
    "ACTIVE=B`r`nLASTGOOD=A`r`nVERA=1`r`nVERB=2`r`n") -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S11 exit 0' ($rc -eq 0)
Assert 'S11 state restored to B' ($st['ACTIVE'] -eq 'B')
Assert 'S11 state restore logged' (Ldr-Has $ldr 'state restored')
Assert 'S11 CLIENTB ran' (Stub-Ran $log 'CLIENTB.EXE')

Write-Host '== S12 interrupted commit: temp + INSTALL.REQ recover cleanly =='
$d = New-Case 'S12_interrupted_commit'
Set-State $d 'A' 'A' 1 0
Copy-Item (Join-Path $smoke 'keys\pkg_v2_ready.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
Remove-Item (Join-Path $d 'CLIENTB.EXE') -Force
Set-Content -Path (Join-Path $d 'CLIENTB.NEW') -Value 'junk partial write' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$ldr = Get-Ldr $d
Assert 'S12 exit 0' ($rc -eq 0)
Assert 'S12 promoted to B' ($st['ACTIVE'] -eq 'B')
Assert 'S12 CLIENTB == payload' ((Sha256 (Join-Path $d 'CLIENTB.EXE')) -eq (Sha256 $stubReady))
Assert 'S12 temp residue removed' (-not (Test-Path (Join-Path $d 'CLIENTB.NEW')))

Write-Host '== S13 first update accepted when active version unknown (0) =='
$d = New-Case 'S13_first_update_unknown_version'
Set-State $d 'A' 'A' 0 0
Copy-Item (Join-Path $smoke 'keys\pkg_v1_ready.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
Assert 'S13 exit 0' ($rc -eq 0)
Assert 'S13 promoted to B with VERA=1' ($st['ACTIVE'] -eq 'B' -and $st['VERB'] -eq '1')

Write-Host '== S14 update, several routine starts, then explicit rollback to previous slot =='
$d = New-Case 'S14_update_then_rollback'
Set-State $d 'A' 'A' 1 0
Copy-Item (Join-Path $smoke 'keys\pkg_v2_ready.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
Assert 'S14 install exit 0' ($rc -eq 0)
Assert 'S14 install promoted active=B, lastgood=A' ($st['ACTIVE'] -eq 'B' -and $st['LASTGOOD'] -eq 'A')
# routine startups after the update must preserve the distinct last-good slot
$rc = Invoke-Case $d
$st = Get-State $d
Assert 'S14 start1 exit 0' ($rc -eq 0)
Assert 'S14 start1 preserved lastgood=A' ($st['ACTIVE'] -eq 'B' -and $st['LASTGOOD'] -eq 'A')
$rc = Invoke-Case $d
$st = Get-State $d
Assert 'S14 start2 exit 0' ($rc -eq 0)
Assert 'S14 start2 preserved lastgood=A' ($st['ACTIVE'] -eq 'B' -and $st['LASTGOOD'] -eq 'A')
# explicit rollback now returns to the previously validated slot A
Set-Content -Path (Join-Path $d 'ROLLBACK.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S14 rollback exit 0' ($rc -eq 0)
Assert 'S14 active back to A' ($st['ACTIVE'] -eq 'A')
Assert 'S14 rollback logged' (Ldr-Has $ldr 'rolling back')
Assert 'S14 CLIENTA ran after rollback' (Stub-Ran $log 'CLIENTA.EXE')

Write-Host '== S15 fallback keeps the previously validated slot as rollback target =='
$d = New-Case 'S15_fallback_preserves_target'
Set-State $d 'A' 'A' 1 0
Copy-Item (Join-Path $smoke 'keys\pkg_v2_ready.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
Assert 'S15 promoted active=B, lastgood=A' ($st['ACTIVE'] -eq 'B' -and $st['LASTGOOD'] -eq 'A')
# active B fails at boot -> fallback to A; the distinct target must stay on B
Copy-Item $stubCrash (Join-Path $d 'CLIENTB.EXE') -Force
$rc = Invoke-Case $d
$st = Get-State $d
$ldr = Get-Ldr $d
Assert 'S15 fallback exit 0' ($rc -eq 0)
Assert 'S15 active fell back to A' ($st['ACTIVE'] -eq 'A')
Assert 'S15 lastgood points at previously active B' ($st['LASTGOOD'] -eq 'B')
Assert 'S15 fallback logged' (Ldr-Has $ldr 'falling back to last good slot')
# explicit rollback now returns to B
Copy-Item $stubReady (Join-Path $d 'CLIENTB.EXE') -Force
Set-Content -Path (Join-Path $d 'ROLLBACK.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S15 rollback exit 0' ($rc -eq 0)
Assert 'S15 active back to B' ($st['ACTIVE'] -eq 'B')
Assert 'S15 rollback logged' (Ldr-Has $ldr 'rolling back')
Assert 'S15 CLIENTB ran after rollback' (Stub-Ran $log 'CLIENTB.EXE')

Write-Host '== S16 previous client still alive: bounded handoff defers, never terminated =='
$d = New-Case 'S16_handoff_defer'
Set-State $d 'A' 'A' 1 0
Copy-Item (Join-Path $smoke 'keys\pkg_v2_ready.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
Copy-Item $stubHang (Join-Path $d 'CLIENTB.EXE') -Force
$blocker = $null
try {
    $blocker = Start-Process -FilePath (Join-Path $d 'CLIENTB.EXE') -WorkingDirectory $d -PassThru
    Start-Sleep -Milliseconds 400
    Set-Content -Path (Join-Path $d 'AMITY.PID') -Value ("{0}`r`n" -f $blocker.Id) -Encoding ascii
    $rc = Invoke-Case $d 2000 300
    $blocker.Refresh()
    $st = Get-State $d
    $ldr = Get-Ldr $d
    Assert 'S16 exit 0 (deferred)' ($rc -eq 0)
    Assert 'S16 previous client NOT terminated' (-not $blocker.HasExited)
    Assert 'S16 INSTALL.REQ kept' (Test-Path (Join-Path $d 'INSTALL.REQ'))
    Assert 'S16 UPDATE.PKG kept' (Test-Path (Join-Path $d 'UPDATE.PKG'))
    Assert 'S16 state not promoted' ($st['ACTIVE'] -eq 'A' -and $st['VERB'] -eq '0')
    Assert 'S16 deferral logged' (Ldr-Has $ldr 'deferring')
} finally {
    if ($blocker -and -not $blocker.HasExited) { Stop-Process -Id $blocker.Id -Force }
}

Write-Host '== S17 high DWORD PID (4294890177, > LONG_MAX as seen in QEMU) is parsed without signed truncation =='
$d = New-Case 'S17_high_pid'
Set-State $d 'A' 'A' 1 0
Set-Content -Path (Join-Path $d 'AMITY.PID') -Value "4294890177`r`n" -Encoding ascii
$rc = Invoke-Case $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S17 exit 0' ($rc -eq 0)
Assert 'S17 full PID recorded, not truncated to 2147483647' ((Ldr-Has $ldr '4294890177') -and -not (Ldr-Has $ldr '2147483647'))
Assert 'S17 stale high PID record replaced by client PID' (-not ((Get-Content (Join-Path $d 'AMITY.PID') -Raw) -match '4294890177'))
Assert 'S17 CLIENTA ran' (Stub-Ran $log 'CLIENTA.EXE')

Write-Host '== S18 malformed/negative PID file is ignored and removed =='
$d = New-Case 'S18_malformed_pid'
Set-State $d 'A' 'A' 1 0
Set-Content -Path (Join-Path $d 'AMITY.PID') -Value "-123`r`n" -Encoding ascii
$rc = Invoke-Case $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S18 exit 0' ($rc -eq 0)
Assert 'S18 malformed PID logged' (Ldr-Has $ldr 'malformed; ignoring')
Assert 'S18 malformed PID record replaced by client PID' (-not ((Get-Content (Join-Path $d 'AMITY.PID') -Raw) -match '-123'))
Assert 'S18 CLIENTA ran' (Stub-Ran $log 'CLIENTA.EXE')

Write-Host '== S19 second update crashes attempting inactive LASTGOOD slot; original executable preserved, explicit rollback still runs it =='
$d = New-Case 'S19_second_update_restores_lastgood'
Set-State $d 'A' 'A' 1 0
Copy-Item (Join-Path $smoke 'keys\pkg_v2_ready.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
Assert 'S19 first install exit 0' ($rc -eq 0)
Assert 'S19 promoted to B, last good A' ($st['ACTIVE'] -eq 'B' -and $st['LASTGOOD'] -eq 'A')
# second update: the candidate crashes on trial in slot A, the distinct LASTGOOD
Copy-Item (Join-Path $smoke 'keys\pkg_v3_crash.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$ldr = Get-Ldr $d
Assert 'S19 second install exit 0' ($rc -eq 0)
Assert 'S19 state not promoted (active B, last good A, VERA 1, VERB 2)' ($st['ACTIVE'] -eq 'B' -and $st['LASTGOOD'] -eq 'A' -and $st['VERA'] -eq '1' -and $st['VERB'] -eq '2')
Assert 'S19 original CLIENTA restored' ((Sha256 (Join-Path $d 'CLIENTA.EXE')) -eq (Sha256 $stubReady))
Assert 'S19 CLIENTA.OLD backup removed' (-not (Test-Path (Join-Path $d 'CLIENTA.OLD')))
Assert 'S19 restore logged' (Ldr-Has $ldr 'restoring previous inactive slot')
Assert 'S19 INSTALL.REQ consumed' (-not (Test-Path (Join-Path $d 'INSTALL.REQ')))
Assert 'S19 UPDATE.PKG kept for retry' (Test-Path (Join-Path $d 'UPDATE.PKG'))
# explicit rollback must run the original (restored) A client
Set-Content -Path (Join-Path $d 'ROLLBACK.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$st = Get-State $d
$log = Stub-Log $d
$ldr = Get-Ldr $d
Assert 'S19 rollback exit 0' ($rc -eq 0)
Assert 'S19 active back to A' ($st['ACTIVE'] -eq 'A')
Assert 'S19 CLIENTA ran after rollback' (Stub-Ran $log 'CLIENTA.EXE')
Assert 'S19 rollback logged' (Ldr-Has $ldr 'rolling back')

Write-Host '== P1 default (placeholder-key) loader rejects a valid package =='
$d = Join-Path $smoke 'cases\P1_placeholder_rejects'
New-Item -ItemType Directory -Force -Path $d | Out-Null
Copy-Item $projectLoader (Join-Path $d 'AMITY.EXE') -Force
Copy-Item (Join-Path $smoke 'build\launcher\stub_ready.exe') (Join-Path $d 'CLIENTA.EXE') -Force
Copy-Item (Join-Path $smoke 'build\launcher\stub_ready.exe') (Join-Path $d 'CLIENTB.EXE') -Force
Set-Content -Path (Join-Path $d 'AMITY.INI') -Value "[net]`r`nHost=192.0.2.1`r`n" -Encoding ascii
Set-State $d 'A' 'A' 1 0
Copy-Item (Join-Path $smoke 'keys\pkg_v2_ready.amu') (Join-Path $d 'UPDATE.PKG') -Force
Set-Content -Path (Join-Path $d 'INSTALL.REQ') -Value '' -Encoding ascii
$rc = Invoke-Case $d
$ldr = Get-Ldr $d
Assert 'P1 exit 0' ($rc -eq 0)
Assert 'P1 INSTALL.REQ consumed' (-not (Test-Path (Join-Path $d 'INSTALL.REQ')))
Assert 'P1 UPDATE.PKG kept' (Test-Path (Join-Path $d 'UPDATE.PKG'))
Assert 'P1 placeholder rejected valid package' (Ldr-Has $ldr 'failed validation')

Write-Host ''
Write-Host '== SUMMARY =='
if ($script:failures.Count -eq 0) {
    Write-Host 'ALL SMOKE TESTS PASSED'
    exit 0
} else {
    Write-Host ('FAILURES: ' + $script:failures.Count)
    $script:failures | ForEach-Object { Write-Host "  - $_" }
    exit 1
}
