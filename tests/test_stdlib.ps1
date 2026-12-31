# Standard library and test runner verification for Nura (Windows PowerShell)
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$ScriptDir = $PSScriptRoot
$RootDir = Split-Path -Parent $ScriptDir
$CompilerDir = Join-Path $RootDir "compiler"
$StdDir = Join-Path $RootDir "std"
$StdTestsDir = Join-Path $ScriptDir "std"
$ExamplesDir = Join-Path $RootDir "examples"
$BuildDir = Join-Path $RootDir "build"
$TmpDir = Join-Path $BuildDir "tmp_stdlib_tests"
$ExePath = Join-Path $BuildDir "nurac.exe"

$SourceNames = @(
    "diag.c",
    "lexer.c",
    "parser.c",
    "ast_print.c",
    "loader.c",
    "sema.c",
    "codegen_c.c",
    "driver.c",
    "fmt.c",
    "main.c"
)

$SourceFiles = @()
foreach ($name in $SourceNames) {
    $srcPath = Join-Path $CompilerDir $name
    if (-not (Test-Path -LiteralPath "$srcPath")) {
        throw "Missing required compiler source file: $srcPath"
    }
    $SourceFiles += "$srcPath"
}

if (-not (Test-Path -LiteralPath "$BuildDir")) {
    New-Item -ItemType Directory -Path "$BuildDir" | Out-Null
}

function Format-WinArg {
    param([Parameter(Mandatory = $true)][AllowEmptyString()][string]$Arg)
    if ($Arg.Length -eq 0) {
        return '""'
    }
    if ($Arg -notmatch '[\s"]') {
        return $Arg
    }
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.Append('"')
    $bsCount = 0
    for ($i = 0; $i -lt $Arg.Length; $i++) {
        $ch = $Arg[$i]
        if ($ch -eq '\') {
            $bsCount++
        } elseif ($ch -eq '"') {
            if ($bsCount -gt 0) {
                [void]$sb.Append(('\' * ($bsCount * 2)))
                $bsCount = 0
            }
            [void]$sb.Append('\"')
        } else {
            if ($bsCount -gt 0) {
                [void]$sb.Append(('\' * $bsCount))
                $bsCount = 0
            }
            [void]$sb.Append($ch)
        }
    }
    if ($bsCount -gt 0) {
        [void]$sb.Append(('\' * ($bsCount * 2)))
    }
    [void]$sb.Append('"')
    return $sb.ToString()
}

function Invoke-CapturedProcess {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [Parameter(Mandatory = $false)][string[]]$Arguments = @(),
        [Parameter(Mandatory = $false)][string]$WorkingDirectory = $RootDir
    )

    $escapedArgs = @()
    foreach ($a in $Arguments) {
        $escapedArgs += (Format-WinArg -Arg "$a")
    }

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = "$FilePath"
    $psi.Arguments = ($escapedArgs -join " ")
    $psi.WorkingDirectory = "$WorkingDirectory"
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true

    $proc = New-Object System.Diagnostics.Process
    $proc.StartInfo = $psi
    [void]$proc.Start()

    $stdoutTask = $proc.StandardOutput.ReadToEndAsync()
    $stderrTask = $proc.StandardError.ReadToEndAsync()
    $proc.WaitForExit()

    return [PSCustomObject]@{
        ExitCode = $proc.ExitCode
        Stdout   = $stdoutTask.Result
        Stderr   = $stderrTask.Result
    }
}

$ToolchainKind = ""
$CCompiler = $null
$VcVars64 = $null

foreach ($candidate in @("clang", "gcc", "cc")) {
    $cmd = Get-Command $candidate -ErrorAction SilentlyContinue
    if ($null -ne $cmd) {
        $ToolchainKind = "c99"
        $CCompiler = $cmd.Source
        break
    }
}

if ($ToolchainKind -eq "") {
    $clCmd = Get-Command "cl.exe" -ErrorAction SilentlyContinue
    if ($null -ne $clCmd) {
        $ToolchainKind = "msvc_direct"
        $CCompiler = $clCmd.Source
    } else {
        $VsWhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
        if (-not (Test-Path -LiteralPath "$VsWhere")) {
            throw "No C compiler (clang/gcc/cc/cl.exe) on PATH and vswhere.exe not found at: $VsWhere"
        }

        $VsInstall = (& "$VsWhere" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1)
        if ([string]::IsNullOrWhiteSpace($VsInstall)) {
            throw "MSVC Build Tools not found via vswhere.exe."
        }
        $VsInstall = $VsInstall.Trim()
        $VcVars64 = Join-Path $VsInstall "VC\Auxiliary\Build\vcvars64.bat"
        if (-not (Test-Path -LiteralPath "$VcVars64")) {
            throw "vcvars64.bat not found at: $VcVars64"
        }
        $ToolchainKind = "msvc_vcvars"
    }
}

function Invoke-StrictCCompile {
    param(
        [Parameter(Mandatory = $true)][string]$Label,
        [Parameter(Mandatory = $true)][string[]]$InputCFiles,
        [Parameter(Mandatory = $true)][string]$OutputExePath,
        [Parameter(Mandatory = $true)][string]$ObjDir
    )

    if ($ToolchainKind -eq "c99") {
        $compileArgs = @("-std=c99", "-Wall", "-Wextra", "-Werror", "-pedantic", "-Wvla", "-o", "$OutputExePath") + $InputCFiles
        $res = Invoke-CapturedProcess -FilePath "$CCompiler" -Arguments $compileArgs
        if ($res.ExitCode -ne 0) {
            throw "[$Label] C99 strict compilation failed (exit $($res.ExitCode)):`n$($res.Stdout)`n$($res.Stderr)"
        }
        if (-not [string]::IsNullOrWhiteSpace($res.Stdout) -or -not [string]::IsNullOrWhiteSpace($res.Stderr)) {
            throw "[$Label] Expected zero warnings/output from strict C99 compiler, got:`n$($res.Stdout)`n$($res.Stderr)"
        }
        return
    }

    $objDirForward = ($ObjDir -replace '\\', '/').TrimEnd('/') + '/'
    $quotedInputs = ($InputCFiles | ForEach-Object { "`"$_`"" }) -join " "
    $batPath = Join-Path $ObjDir "strict_cc_tmp.bat"
    if ($ToolchainKind -eq "msvc_vcvars") {
        $batLines = @(
            "@echo off",
            "call `"$VcVars64`" >nul || exit /b 1",
            "cl.exe /nologo /TC /std:c11 /W4 /WX /D_CRT_SECURE_NO_WARNINGS /Fo:`"$objDirForward`" /Fe:`"$OutputExePath`" $quotedInputs"
        )
    } else {
        $batLines = @(
            "@echo off",
            "`"$CCompiler`" /nologo /TC /std:c11 /W4 /WX /D_CRT_SECURE_NO_WARNINGS /Fo:`"$objDirForward`" /Fe:`"$OutputExePath`" $quotedInputs"
        )
    }

    try {
        Set-Content -LiteralPath "$batPath" -Value $batLines -Encoding Ascii
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = "cmd.exe"
        $psi.Arguments = "/d /c `"`"$batPath`"`""
        $psi.WorkingDirectory = "$RootDir"
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $psi.CreateNoWindow = $true

        $proc = New-Object System.Diagnostics.Process
        $proc.StartInfo = $psi
        [void]$proc.Start()
        $stdoutTask = $proc.StandardOutput.ReadToEndAsync()
        $stderrTask = $proc.StandardError.ReadToEndAsync()
        $proc.WaitForExit()
        $batStdout = $stdoutTask.Result
        $batStderr = $stderrTask.Result

        if ($proc.ExitCode -ne 0) {
            throw "[$Label] MSVC strict compilation failed (exit $($proc.ExitCode)):`n$batStdout`n$batStderr"
        }
        if (-not [string]::IsNullOrWhiteSpace($batStderr)) {
            throw "[$Label] Expected zero stderr warnings from MSVC /W4 /WX, got:`n$batStderr"
        }
    } finally {
        if (Test-Path -LiteralPath "$batPath") {
            Remove-Item -LiteralPath "$batPath" -Force -ErrorAction SilentlyContinue
        }
    }
}

Write-Host "==> Building nurac (stdlib suite)"
if ($ToolchainKind -eq "c99") {
    Write-Host "Using C99 compiler: $CCompiler"
} elseif ($ToolchainKind -eq "msvc_direct") {
    Write-Host "Using MSVC cl.exe: $CCompiler"
} else {
    Write-Host "Using MSVC via: $VcVars64"
}

$BuildObjDir = Join-Path $BuildDir "obj_stdlib"
if (-not (Test-Path -LiteralPath "$BuildObjDir")) {
    New-Item -ItemType Directory -Path "$BuildObjDir" | Out-Null
}
try {
    Invoke-StrictCCompile -Label "build nurac" -InputCFiles $SourceFiles -OutputExePath "$ExePath" -ObjDir "$BuildObjDir"
} finally {
    if (Test-Path -LiteralPath "$BuildObjDir") {
        Remove-Item -LiteralPath "$BuildObjDir" -Recurse -Force -ErrorAction SilentlyContinue
    }
}

if (-not (Test-Path -LiteralPath "$ExePath")) {
    throw "Expected compiler binary was not produced: $ExePath"
}

$ClangCmd = Get-Command "clang" -ErrorAction SilentlyContinue
if ($null -ne $ClangCmd) {
    Write-Host "==> Running optional Clang C99 syntax-only warning check on compiler sources"
    $clangArgs = @("--target=x86_64-pc-windows-msvc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-pedantic", "-Wvla", "-fsyntax-only", "-D_CRT_SECURE_NO_WARNINGS") + $SourceFiles
    $clangRes = Invoke-CapturedProcess -FilePath "$($ClangCmd.Source)" -Arguments $clangArgs
    if ($clangRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($clangRes.Stderr)) {
        throw "[clang -fsyntax-only compiler] Failed or emitted warnings:`n$($clangRes.Stdout)`n$($clangRes.Stderr)"
    }
    Write-Host "[PASS] clang -fsyntax-only compiler sources"
}

function Assert-CheckZero {
    param(
        [Parameter(Mandatory = $true)][string]$Label,
        [Parameter(Mandatory = $true)][string]$InputFile
    )
    $res = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("check", "$InputFile")
    if ($res.ExitCode -ne 0) {
        throw "[$Label] Expected exit code 0, got $($res.ExitCode).`nStdout:`n$($res.Stdout)`nStderr:`n$($res.Stderr)"
    }
    if (-not [string]::IsNullOrWhiteSpace($res.Stderr)) {
        throw "[$Label] Expected empty stderr on check, got:`n$($res.Stderr)"
    }
    Write-Host "[PASS] $Label"
}

function Assert-NegativeDiagnostic {
    param(
        [Parameter(Mandatory = $true)][string]$Label,
        [Parameter(Mandatory = $true)][string]$Subcommand,
        [Parameter(Mandatory = $true)][string]$InputFile,
        [Parameter(Mandatory = $true)][string]$ExpectedErrorText
    )
    $res = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("$Subcommand", "$InputFile")
    if ($res.ExitCode -ne 1) {
        throw "[$Label] Expected exit code 1, got $($res.ExitCode).`nStdout:`n$($res.Stdout)`nStderr:`n$($res.Stderr)"
    }
    if ($res.Stderr -match 'unexpected byte 0xEF') {
        throw "[$Label] Unexpected UTF-8 BOM diagnostic in stderr:`n$($res.Stderr)"
    }
    if ($res.Stderr -notmatch '-->\s+.*:\d+:\d+') {
        throw "[$Label] Stderr missing '--> file:line:col' span header. Actual stderr:`n$($res.Stderr)"
    }
    if ($res.Stderr -notmatch '\^') {
        throw "[$Label] Stderr missing '^' caret underline. Actual stderr:`n$($res.Stderr)"
    }
    if ($res.Stderr -notlike "*$ExpectedErrorText*") {
        throw "[$Label] Stderr missing expected diagnostic text '$ExpectedErrorText'. Actual stderr:`n$($res.Stderr)"
    }
    Write-Host "[PASS] $Label"
}

if (Test-Path -LiteralPath "$TmpDir") {
    Remove-Item -LiteralPath "$TmpDir" -Recurse -Force
}
New-Item -ItemType Directory -Path "$TmpDir" | Out-Null

$Utf8NoBom = New-Object System.Text.UTF8Encoding($false)

try {
    Write-Host "==> Checking std/ modules with nurac check"
    foreach ($mod in @("arena.nura", "str.nura", "vec.nura", "map.nura", "io.nura")) {
        $modPath = Join-Path $StdDir $mod
        Assert-CheckZero -Label "nurac check std/$mod" -InputFile "$modPath"
    }

    Write-Host "==> Running all 5 std/ native test suites in one nurac test invocation"
    $StdTestFiles = @(
        (Join-Path $StdTestsDir "test_arena.nura"),
        (Join-Path $StdTestsDir "test_str.nura"),
        (Join-Path $StdTestsDir "test_vec.nura"),
        (Join-Path $StdTestsDir "test_map.nura"),
        (Join-Path $StdTestsDir "test_io.nura")
    )
    $stdTestArgs = @("test") + $StdTestFiles
    $allSuitesRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments $stdTestArgs -WorkingDirectory "$RootDir"
    if ($allSuitesRes.ExitCode -ne 0) {
        throw "[nurac test all 5 std suites] Expected exit 0, got $($allSuitesRes.ExitCode).`nStdout:`n$($allSuitesRes.Stdout)`nStderr:`n$($allSuitesRes.Stderr)"
    }
    if (-not [string]::IsNullOrWhiteSpace($allSuitesRes.Stderr)) {
        throw "[nurac test all 5 std suites] Expected empty stderr, got:`n$($allSuitesRes.Stderr)"
    }
    if ($allSuitesRes.Stdout -notlike "*test result: 25 passed, 0 failed*") {
        throw "[nurac test all 5 std suites] Expected 'test result: 25 passed, 0 failed' in stdout:`n$($allSuitesRes.Stdout)"
    }
    Write-Host "[PASS] nurac test all 5 std suites (25 passed, 0 failed)"

    Write-Host "==> Running --filter test on tests/std/test_str.nura"
    $TestStrPath = Join-Path $StdTestsDir "test_str.nura"
    $filterRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("test", "$TestStrPath", "--filter", "parse") -WorkingDirectory "$RootDir"
    if ($filterRes.ExitCode -ne 0) {
        throw "[nurac test --filter parse] Expected exit 0, got $($filterRes.ExitCode).`nStdout:`n$($filterRes.Stdout)`nStderr:`n$($filterRes.Stderr)"
    }
    if (-not [string]::IsNullOrWhiteSpace($filterRes.Stderr)) {
        throw "[nurac test --filter parse] Expected empty stderr, got:`n$($filterRes.Stderr)"
    }
    if (-not $filterRes.Stdout.Contains("running 2 tests from") -or
        -not $filterRes.Stdout.Contains("[PASS] test_str_parse_i64_valid_and_limits") -or
        -not $filterRes.Stdout.Contains("[PASS] test_str_parse_i64_invalid_and_overflow") -or
        -not $filterRes.Stdout.Contains("test result: 2 passed, 0 failed")) {
        throw "[nurac test --filter parse] Unexpected filtered output:`n$($filterRes.Stdout)"
    }
    Write-Host "[PASS] nurac test --filter parse"

    Write-Host "==> Verifying strict C compilation of generated test harness (test_map.nura --keep-c)"
    $KeepCTmpDir = Join-Path $TmpDir "keep_c_harness"
    New-Item -ItemType Directory -Path "$KeepCTmpDir" | Out-Null
    $origTemp = $env:TEMP
    $origTmp = $env:TMP
    try {
        $env:TEMP = "$KeepCTmpDir"
        $env:TMP = "$KeepCTmpDir"
        $TestMapPath = Join-Path $StdTestsDir "test_map.nura"
        $keepRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("test", "$TestMapPath", "--keep-c") -WorkingDirectory "$RootDir"
        if ($keepRes.ExitCode -ne 0) {
            throw "[nurac test test_map --keep-c] Expected exit 0, got $($keepRes.ExitCode).`nStdout:`n$($keepRes.Stdout)`nStderr:`n$($keepRes.Stderr)"
        }
    } finally {
        $env:TEMP = $origTemp
        $env:TMP = $origTmp
    }
    $keptCFiles = @(Get-ChildItem -LiteralPath "$KeepCTmpDir" -Filter "*.c")
    if ($keptCFiles.Count -lt 1) {
        throw "[nurac test --keep-c] Expected kept .c harness file in $KeepCTmpDir"
    }
    $keptCPath = $keptCFiles[0].FullName
    $harnessObjDir = Join-Path $TmpDir "harness_obj"
    New-Item -ItemType Directory -Path "$harnessObjDir" | Out-Null
    $harnessExe = Join-Path $TmpDir "test_map_strict_harness.exe"
    Invoke-StrictCCompile -Label "strict C compile test_map harness" -InputCFiles @("$keptCPath") -OutputExePath "$harnessExe" -ObjDir "$harnessObjDir"
    Write-Host "[PASS] strict C compile test_map harness"

    Write-Host "==> Running test failure/trap isolation suite"
    $IsoFile = Join-Path $TmpDir "tmp_isolation_suite.nura"
    $IsoSrc = @(
        "fn test_first_pass() {",
        "    assert(true, `"first pass`")",
        "}",
        "",
        "fn test_second_fail() {",
        "    assert_eq_i32(10, 20, `"mismatch`")",
        "}",
        "",
        "fn test_third_trap() {",
        "    let arr: [3]i32 = [1, 2, 3]",
        "    let sl: []i32 = arr[0..2]",
        "    let idx: i32 = 2",
        "    print_i32(sl[idx])",
        "}",
        "",
        "fn test_fourth_pass() {",
        "    assert_eq_i64(42, 42, `"fourth pass`")",
        "}",
        ""
    ) -join "`n"
    [System.IO.File]::WriteAllText($IsoFile, $IsoSrc, $Utf8NoBom)
    try {
        $isoRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("test", "$IsoFile") -WorkingDirectory "$RootDir"
        if ($isoRes.ExitCode -ne 1) {
            throw "[test isolation] Expected exit 1, got $($isoRes.ExitCode).`nStdout:`n$($isoRes.Stdout)`nStderr:`n$($isoRes.Stderr)"
        }
        $isoCombined = "$($isoRes.Stdout)`n$($isoRes.Stderr)"
        if (-not $isoRes.Stdout.Contains("[PASS] test_first_pass") -or
            -not $isoRes.Stdout.Contains("[FAIL] test_second_fail") -or
            -not $isoRes.Stdout.Contains("[FAIL] test_third_trap") -or
            -not $isoRes.Stdout.Contains("[PASS] test_fourth_pass") -or
            -not $isoRes.Stdout.Contains("test result: 2 passed, 2 failed")) {
            throw "[test isolation] Missing expected status lines or summary in stdout:`n$($isoRes.Stdout)"
        }
        if ($isoCombined -notlike "*10*" -or $isoCombined -notlike "*20*" -or $isoCombined -notlike "*out of bounds*") {
            throw "[test isolation] Missing expected assertion/trap diagnostics (10, 20, out of bounds):`n$isoCombined"
        }
        Write-Host "[PASS] test failure/trap isolation (2 passed, 2 failed)"
    } finally {
        if (Test-Path -LiteralPath "$IsoFile") {
            Remove-Item -LiteralPath "$IsoFile" -Force -ErrorAction SilentlyContinue
        }
    }

    Write-Host "==> Verifying examples/word_count.nura"
    $WordCountPath = Join-Path $ExamplesDir "word_count.nura"
    $WordCountSample = Join-Path $RootDir "nura_word_count_sample.txt"
    if (Test-Path -LiteralPath "$WordCountSample") {
        Remove-Item -LiteralPath "$WordCountSample" -Force
    }

    Assert-CheckZero -Label "nurac check examples/word_count.nura" -InputFile "$WordCountPath"

    $WordCountC = Join-Path $TmpDir "word_count_emitted.c"
    $wcEmitRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("emit", "$WordCountPath", "-o", "$WordCountC") -WorkingDirectory "$RootDir"
    if ($wcEmitRes.ExitCode -ne 0 -or -not (Test-Path -LiteralPath "$WordCountC")) {
        throw "[nurac emit word_count] Failed (exit $($wcEmitRes.ExitCode)):`n$($wcEmitRes.Stderr)"
    }
    $wcObjDir = Join-Path $TmpDir "wc_obj"
    New-Item -ItemType Directory -Path "$wcObjDir" | Out-Null
    $wcStrictExe = Join-Path $TmpDir "word_count_strict.exe"
    Invoke-StrictCCompile -Label "strict C compile emitted word_count" -InputCFiles @("$WordCountC") -OutputExePath "$wcStrictExe" -ObjDir "$wcObjDir"

    if ($null -ne $ClangCmd) {
        $wcClangRes = Invoke-CapturedProcess -FilePath "$($ClangCmd.Source)" -Arguments @("--target=x86_64-pc-windows-msvc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-pedantic", "-Wvla", "-fsyntax-only", "-D_CRT_SECURE_NO_WARNINGS", "$WordCountC")
        if ($wcClangRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($wcClangRes.Stderr)) {
            throw "[clang -fsyntax-only word_count.c] Failed or emitted warnings:`n$($wcClangRes.Stdout)`n$($wcClangRes.Stderr)"
        }
        Write-Host "[PASS] clang -fsyntax-only word_count.c"
    }

    $wcStrictRun = Invoke-CapturedProcess -FilePath "$wcStrictExe" -WorkingDirectory "$RootDir"
    if ($wcStrictRun.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($wcStrictRun.Stderr)) {
        throw "[word_count strict exe] Failed (exit $($wcStrictRun.ExitCode)):`n$($wcStrictRun.Stdout)`n$($wcStrictRun.Stderr)"
    }
    foreach ($tok in @("lines=", "total_words=", "unique_words=", "count_nura=", "count_arena=")) {
        if ($wcStrictRun.Stdout -notlike "*$tok*") {
            throw "[word_count strict exe] Output missing '$tok':`n$($wcStrictRun.Stdout)"
        }
    }
    if (Test-Path -LiteralPath "$WordCountSample") {
        throw "[word_count strict exe] Expected $WordCountSample to be deleted after run"
    }
    Write-Host "[PASS] emitted C exe examples/word_count.nura"

    $wcRunRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$WordCountPath") -WorkingDirectory "$RootDir"
    if ($wcRunRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($wcRunRes.Stderr)) {
        throw "[nurac run word_count] Failed (exit $($wcRunRes.ExitCode)):`n$($wcRunRes.Stdout)`n$($wcRunRes.Stderr)"
    }
    foreach ($tok in @("lines=", "total_words=", "unique_words=", "count_nura=", "count_arena=")) {
        if ($wcRunRes.Stdout -notlike "*$tok*") {
            throw "[nurac run word_count] Output missing '$tok':`n$($wcRunRes.Stdout)"
        }
    }
    if (Test-Path -LiteralPath "$WordCountSample") {
        throw "[nurac run word_count] Expected $WordCountSample to be deleted after run"
    }
    Write-Host "[PASS] nurac run examples/word_count.nura"

    Write-Host "==> Running stdlib negative compile-time diagnostic suite"

    $NegBadTestSig = Join-Path $TmpDir "neg_bad_test_sig.nura"
    [System.IO.File]::WriteAllText($NegBadTestSig, @(
        "fn test_bad(x: i32) -> i32 {",
        "    return x",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag bad test_ signature" -Subcommand "test" -InputFile "$NegBadTestSig" -ExpectedErrorText "must take 0 parameters and return 'void'"

    $NegStrEscape = Join-Path $TmpDir "neg_local_arena_str_escape.nura"
    [System.IO.File]::WriteAllText($NegStrEscape, @(
        "fn leak_str() -> str {",
        "    arena m {",
        "        let p: *u8 = arena_alloc(&m, 4)",
        "        return str_from_parts(p, 4)",
        "    }",
        "}",
        "fn main() -> void {}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag local-arena str escape" -Subcommand "check" -InputFile "$NegStrEscape" -ExpectedErrorText "cannot return pointer/slice referencing scoped arena or local variable"

    $NegVecEscape = Join-Path $TmpDir "neg_local_arena_vec_escape.nura"
    [System.IO.File]::WriteAllText($NegVecEscape, @(
        "import `"std/vec.nura`"",
        "fn leak_vec() -> VecI64 {",
        "    arena m {",
        "        return vec_i64_new(&m)",
        "    }",
        "}",
        "fn main() -> void {}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag VecI64 escape from local arena" -Subcommand "check" -InputFile "$NegVecEscape" -ExpectedErrorText "cannot return pointer/slice referencing scoped arena or local variable"

    $NegMapEscape = Join-Path $TmpDir "neg_local_arena_map_escape.nura"
    [System.IO.File]::WriteAllText($NegMapEscape, @(
        "import `"std/map.nura`"",
        "fn leak_map() -> MapStrI64 {",
        "    arena m {",
        "        return map_i64_new(&m)",
        "    }",
        "}",
        "fn main() -> void {}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag MapStrI64 escape from local arena" -Subcommand "check" -InputFile "$NegMapEscape" -ExpectedErrorText "cannot return pointer/slice referencing scoped arena or local variable"

    $NegMissingStd = Join-Path $TmpDir "neg_missing_std_module.nura"
    [System.IO.File]::WriteAllText($NegMissingStd, @(
        "import `"std/nonexistent.nura`"",
        "fn main() -> void {}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag missing std/ module" -Subcommand "check" -InputFile "$NegMissingStd" -ExpectedErrorText "could not resolve standard library module"
} finally {
    $WordCountSampleCleanup = Join-Path $RootDir "nura_word_count_sample.txt"
    if (Test-Path -LiteralPath "$WordCountSampleCleanup") {
        Remove-Item -LiteralPath "$WordCountSampleCleanup" -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path -LiteralPath "$TmpDir") {
        Remove-Item -LiteralPath "$TmpDir" -Recurse -Force -ErrorAction SilentlyContinue
    }
}

Write-Host "All stdlib tests passed."
