# Builds and runs the PC tests of the v1 firmware on Windows. Logic only: this
# does not flash or open the real board. Needs Visual Studio 2022 (C++ desktop
# workload) for cl.exe; the firmware build itself does not need it.
#   hw-model-tests : the real matrix_hw.c against an electrical model of the matrix
#   v1-logic       : key_engine.c, encoder.c, hid_report.c, link_proto.c
#   v1-app         : the whole app.c with fake clock, matrix, TMR, USB and UART
# On Linux, macOS or WSL use tools/test-host-v1.sh instead (same tests, plus
# sanitizers). Output goes to build\host-tests\.
# The 4 x 4 matrix keyboard's old tests (logic, noneager) moved with its
# sources to archive\matrix-4x4-keyboard\.
param([string]$CompilerPath = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (!$CompilerPath) {
    $tool = Get-ChildItem "${env:ProgramFiles}\Microsoft Visual Studio\2022" -Filter cl.exe -Recurse -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match '\\Hostx64\\x64\\cl.exe$' } | Select-Object -First 1
    if ($tool) { $CompilerPath = $tool.FullName }
}
if (!$CompilerPath) { throw 'Host tests need MSVC cl.exe (Visual Studio 2022); supply -CompilerPath. Firmware build does not require MSVC.' }
$versionRoot = Split-Path (Split-Path (Split-Path (Split-Path $CompilerPath)))
$out = Join-Path $root 'build\host-tests'
New-Item -ItemType Directory -Path $out -Force | Out-Null
$src = "$root\firmware\Core\Src"

# ---- matrix_hw.c model test: no C runtime, as before ----
$includes = @("/I$versionRoot\include", "/I$root\tests\host\fakes", "/I$root\firmware\Core\Inc")
$common = @('/nologo', '/TC', '/std:c11', '/W4', '/WX', '/GS-', '/Od', '/Zl') + $includes
$exe = Join-Path $out 'hw-model-tests.exe'
$objDir = (Join-Path $out 'hw-model-tests').Replace('\', '/') + '/'
New-Item -ItemType Directory -Path (Join-Path $out 'hw-model-tests') -Force | Out-Null
& $CompilerPath @common "$root\tests\host\harness_hw.c" "$src\matrix_hw.c" "/Fo$objDir" '/link' '/NODEFAULTLIB' '/ENTRY:main' '/SUBSYSTEM:CONSOLE' "/OUT:$exe"
if ($LASTEXITCODE) { throw 'hw-model-tests failed to compile' }
& $exe
if ($LASTEXITCODE) { throw "hw-model-tests FAILED at source line $LASTEXITCODE of harness_hw.c" }
Write-Output 'PASS: hw-model-tests'

# ---- v1 tests: these print their results, so they use the C runtime. ----
# vcvars64.bat sets up the Windows SDK and runtime library paths for cl.exe.
$vcvars = Get-ChildItem "${env:ProgramFiles}\Microsoft Visual Studio\2022" -Filter vcvars64.bat -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
if (!$vcvars) { throw 'Cannot find vcvars64.bat (Visual Studio 2022, VC\Auxiliary\Build).' }
function Build-And-Run-Crt($name, $incs, $sources) {
    $exe = Join-Path $out "$name.exe"
    $obj = (Join-Path $out $name) + '\'
    New-Item -ItemType Directory -Path $obj -Force | Out-Null
    $i = ($incs | ForEach-Object { "/I`"$_`"" }) -join ' '
    $s = ($sources | ForEach-Object { "`"$_`"" }) -join ' '
    cmd /c "call `"$($vcvars.FullName)`" >nul && cl /nologo /TC /std:c11 /W4 /WX /Od $i $s /Fo`"$obj`" /Fe`"$exe`""
    if ($LASTEXITCODE) { throw "$name failed to compile" }
    & $exe
    if ($LASTEXITCODE) { throw "$name FAILED (see the FAIL lines above)" }
}
Build-And-Run-Crt 'v1-logic' @("$root\firmware\Core\Inc") @(
    "$root\tests\host\harness_v1.c", "$src\key_engine.c", "$src\encoder.c", "$src\hid_report.c", "$src\link_proto.c")
Build-And-Run-Crt 'v1-app' @("$root\tests\host\fakes_app", "$root\firmware\Core\Inc") @(
    "$root\tests\host\harness_app.c", "$src\app.c", "$src\key_engine.c", "$src\encoder.c",
    "$src\hid_report.c", "$src\link_proto.c", "$src\tmr_analysis.c")
Write-Output 'ALL HOST TESTS PASSED'
