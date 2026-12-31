# Frontend automated build and test runner for Nura (Windows PowerShell)
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$ScriptDir = $PSScriptRoot
$RootDir = Split-Path -Parent $ScriptDir
$CompilerDir = Join-Path $RootDir "compiler"
$ExamplesDir = Join-Path $RootDir "examples"
$BuildDir = Join-Path $RootDir "build"
$TmpDir = Join-Path $BuildDir "tmp_tests"
$ExePath = Join-Path $BuildDir "nurac.exe"

$SourceNames = @("diag.c", "lexer.c", "parser.c", "ast_print.c", "loader.c", "sema.c", "codegen_c.c", "driver.c", "fmt.c", "main.c")
$SourceFiles = @()
foreach ($name in $SourceNames) {
    $srcPath = Join-Path $CompilerDir $name
    if (-not (Test-Path -LiteralPath "$srcPath")) {
        throw "Missing required compiler source file: $srcPath"
    }
    $SourceFiles += $srcPath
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
        $escapedArgs += (Format-WinArg -Arg $a)
    }

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $FilePath
    $psi.Arguments = ($escapedArgs -join " ")
    $psi.WorkingDirectory = $WorkingDirectory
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

Write-Host "==> Building nurac (frontend suite)"
$CCompiler = $null
foreach ($candidate in @("clang", "gcc", "cc")) {
    $cmd = Get-Command $candidate -ErrorAction SilentlyContinue
    if ($null -ne $cmd) {
        $CCompiler = $cmd.Source
        break
    }
}

if ($null -ne $CCompiler) {
    Write-Host "Using C99 compiler: $CCompiler"
    $compileArgs = @("-std=c99", "-Wall", "-Wextra", "-Werror", "-pedantic", "-o", "$ExePath") + $SourceFiles
    $buildRes = Invoke-CapturedProcess -FilePath $CCompiler -Arguments $compileArgs
    if (-not [string]::IsNullOrWhiteSpace($buildRes.Stdout)) {
        Write-Host $buildRes.Stdout.TrimEnd()
    }
    if (-not [string]::IsNullOrWhiteSpace($buildRes.Stderr)) {
        Write-Host $buildRes.Stderr.TrimEnd()
    }
    if ($buildRes.ExitCode -ne 0) {
        throw "Compilation failed with exit code $($buildRes.ExitCode)"
    }
} else {
    $VsWhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path -LiteralPath "$VsWhere")) {
        throw "No C compiler (clang/gcc/cc) on PATH and vswhere.exe not found at: $VsWhere"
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

    Write-Host "Using MSVC via: $VcVars64"
    $BuildBat = Join-Path $BuildDir "build_msvc_tmp.bat"
    $BuildDirForward = ($BuildDir -replace '\\', '/') + '/'
    $QuotedSources = ($SourceFiles | ForEach-Object { "`"$_`"" }) -join " "
    $BatLines = @(
        "@echo off",
        "call `"$VcVars64`" >nul || exit /b 1",
        "cl.exe /nologo /TC /std:c11 /W4 /WX /D_CRT_SECURE_NO_WARNINGS /Fo:`"$BuildDirForward`" /Fe:`"$ExePath`" $QuotedSources"
    )

    try {
        Set-Content -LiteralPath "$BuildBat" -Value $BatLines -Encoding Ascii
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = "cmd.exe"
        $psi.Arguments = "/d /c `"`"$BuildBat`"`""
        $psi.WorkingDirectory = $RootDir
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

        if (-not [string]::IsNullOrWhiteSpace($stdoutTask.Result)) {
            Write-Host $stdoutTask.Result.TrimEnd()
        }
        if (-not [string]::IsNullOrWhiteSpace($stderrTask.Result)) {
            Write-Host $stderrTask.Result.TrimEnd()
        }
        if ($proc.ExitCode -ne 0) {
            throw "MSVC cl.exe failed with exit code $($proc.ExitCode)"
        }
    } finally {
        if (Test-Path -LiteralPath "$BuildBat") {
            Remove-Item -LiteralPath "$BuildBat" -Force -ErrorAction SilentlyContinue
        }
    }
}

if (-not (Test-Path -LiteralPath "$ExePath")) {
    throw "Expected compiler binary was not produced: $ExePath"
}

function Assert-PositiveCommand {
    param(
        [Parameter(Mandatory = $true)][string]$Label,
        [Parameter(Mandatory = $true)][string[]]$CliArgs,
        [Parameter(Mandatory = $false)][string]$ExpectedSubstring = ""
    )

    $res = Invoke-CapturedProcess -FilePath $ExePath -Arguments $CliArgs
    if ($res.ExitCode -ne 0) {
        throw "[$Label] Expected exit code 0, got $($res.ExitCode). Stderr: $($res.Stderr)"
    }
    if ([string]::IsNullOrWhiteSpace($res.Stdout)) {
        throw "[$Label] Expected non-empty stdout."
    }
    if ($ExpectedSubstring -ne "" -and ($res.Stdout -notlike "*$ExpectedSubstring*")) {
        throw "[$Label] Stdout did not contain expected text '$ExpectedSubstring'. Actual stdout:`n$($res.Stdout)"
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

    $res = Invoke-CapturedProcess -FilePath $ExePath -Arguments @($Subcommand, $InputFile)
    if ($res.ExitCode -ne 1) {
        throw "[$Label] Expected exit code 1, got $($res.ExitCode). Stdout:`n$($res.Stdout)`nStderr:`n$($res.Stderr)"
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

Write-Host "==> Running positive CLI and example tests"
Assert-PositiveCommand -Label "nurac --version" -CliArgs @("--version") -ExpectedSubstring "nurac 0.1.0-alpha"
Assert-PositiveCommand -Label "nurac --help" -CliArgs @("--help") -ExpectedSubstring "nurac"

$HelloExample = Join-Path $ExamplesDir "hello.nura"
$ArenaExample = Join-Path $ExamplesDir "arena_demo.nura"
Assert-PositiveCommand -Label "nurac lex examples/hello.nura" -CliArgs @("lex", "$HelloExample")
Assert-PositiveCommand -Label "nurac ast examples/hello.nura" -CliArgs @("ast", "$HelloExample") -ExpectedSubstring "Program"
Assert-PositiveCommand -Label "nurac lex examples/arena_demo.nura" -CliArgs @("lex", "$ArenaExample")
Assert-PositiveCommand -Label "nurac ast examples/arena_demo.nura" -CliArgs @("ast", "$ArenaExample") -ExpectedSubstring "Program"

Write-Host "==> Running temporary-file regression and negative diagnostic tests"
if (Test-Path -LiteralPath "$TmpDir") {
    Remove-Item -LiteralPath "$TmpDir" -Recurse -Force
}
New-Item -ItemType Directory -Path "$TmpDir" | Out-Null

$Utf8NoBom = New-Object System.Text.UTF8Encoding($false)

try {
    $PosMultiline = Join-Path $TmpDir "multiline_cont.nura"
    $PosMultilineText = @(
        "fn f(a",
        ": i32) -> i32 {",
        "    return (a",
        "+ 1)",
        "}",
        "",
        "fn main() -> i32 {",
        "    let grouped = (1",
        "+ 2)",
        "    let arr = [1",
        "+ 2, 3, 4]",
        "    let called = f(1",
        "+ 2)",
        "    let indexed = arr[0",
        "+ 1]",
        "    return grouped + called + indexed",
        "}",
        ""
    ) -join "`n"
    [System.IO.File]::WriteAllText($PosMultiline, $PosMultilineText, $Utf8NoBom)

    Assert-PositiveCommand -Label "reg lex multiline continuations" -CliArgs @("lex", "$PosMultiline")
    Assert-PositiveCommand -Label "reg ast multiline continuations" -CliArgs @("ast", "$PosMultiline") -ExpectedSubstring "Program"

    $NegUnterm = Join-Path $TmpDir "unterminated_string.nura"
    $NegUntermText = @(
        "fn main() -> i32 {",
        "    let s = `"unterminated",
        "    return 0",
        "}",
        ""
    ) -join "`n"
    [System.IO.File]::WriteAllText($NegUnterm, $NegUntermText, $Utf8NoBom)

    $NegMissingBrace = Join-Path $TmpDir "missing_brace.nura"
    $NegMissingBraceText = @(
        "fn main() -> i32 {",
        "    let x: i32 = 42",
        "    return x",
        ""
    ) -join "`n"
    [System.IO.File]::WriteAllText($NegMissingBrace, $NegMissingBraceText, $Utf8NoBom)

    $NegMalformedExpr = Join-Path $TmpDir "malformed_expr.nura"
    $NegMalformedExprText = @(
        "fn main() -> i32 {",
        "    let x = 1 + / 2",
        "    return x",
        "}",
        ""
    ) -join "`n"
    [System.IO.File]::WriteAllText($NegMalformedExpr, $NegMalformedExprText, $Utf8NoBom)

    Assert-NegativeDiagnostic -Label "diag lex unterminated string" -Subcommand "lex" -InputFile "$NegUnterm" -ExpectedErrorText "unterminated string"
    Assert-NegativeDiagnostic -Label "diag ast unterminated string" -Subcommand "ast" -InputFile "$NegUnterm" -ExpectedErrorText "unterminated string"
    Assert-NegativeDiagnostic -Label "diag ast missing closing brace" -Subcommand "ast" -InputFile "$NegMissingBrace" -ExpectedErrorText "expected '}'"
    Assert-NegativeDiagnostic -Label "diag ast malformed expression" -Subcommand "ast" -InputFile "$NegMalformedExpr" -ExpectedErrorText "expected expression"
} finally {
    if (Test-Path -LiteralPath "$TmpDir") {
        Remove-Item -LiteralPath "$TmpDir" -Recurse -Force -ErrorAction SilentlyContinue
    }
}

Write-Host "All frontend tests passed."
