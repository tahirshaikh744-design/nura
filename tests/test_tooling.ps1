# Tooling, formatter, benchmarks, and release packaging verification for Nura (Windows PowerShell)
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$ScriptDir = $PSScriptRoot
$RootDir = Split-Path -Parent $ScriptDir
$CompilerDir = Join-Path $RootDir "compiler"
$StdDir = Join-Path $RootDir "std"
$StdTestsDir = Join-Path $ScriptDir "std"
$ExamplesDir = Join-Path $RootDir "examples"
$BenchDir = Join-Path $RootDir "benchmarks"
$EditorsDir = Join-Path $RootDir "editors"
$VsCodeDir = Join-Path $EditorsDir "vscode"
$BuildDir = Join-Path $RootDir "build"
$DistDir = Join-Path $BuildDir "dist"
$TmpDir = Join-Path $BuildDir "tmp_tooling_tests"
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

function Normalize-Lines {
    param([Parameter(Mandatory = $true)][AllowEmptyString()][string]$Text)
    $norm = $Text -replace "`r`n", "`n"
    return $norm.TrimEnd("`n")
}

function Assert-BytesEqual {
    param(
        [Parameter(Mandatory = $true)][string]$Label,
        [Parameter(Mandatory = $true)][byte[]]$Expected,
        [Parameter(Mandatory = $true)][byte[]]$Actual
    )
    if ($Expected.Length -ne $Actual.Length) {
        throw "[$Label] Byte length mismatch: expected $($Expected.Length), got $($Actual.Length)"
    }
    for ($i = 0; $i -lt $Expected.Length; $i++) {
        if ($Expected[$i] -ne $Actual[$i]) {
            throw "[$Label] Byte mismatch at offset $i (expected $($Expected[$i]), got $($Actual[$i]))"
        }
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

Write-Host "==> Building nurac (tooling suite)"
if ($ToolchainKind -eq "c99") {
    Write-Host "Using C99 compiler: $CCompiler"
} elseif ($ToolchainKind -eq "msvc_direct") {
    Write-Host "Using MSVC cl.exe: $CCompiler"
} else {
    Write-Host "Using MSVC via: $VcVars64"
}

$BuildObjDir = Join-Path $BuildDir "obj_tooling"
if (-not (Test-Path -LiteralPath "$BuildObjDir")) {
    New-Item -ItemType Directory -Path "$BuildObjDir" | Out-Null
}
try {
    Invoke-StrictCCompile -Label "build nurac (10 compiler/*.c)" -InputCFiles $SourceFiles -OutputExePath "$ExePath" -ObjDir "$BuildObjDir"
    Write-Host "[PASS] build nurac from all 10 compiler/*.c files"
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
    Write-Host "==> Running optional Clang C99 syntax-only warning check on all 10 compiler/*.c"
    $clangArgs = @("--target=x86_64-pc-windows-msvc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-pedantic", "-Wvla", "-fsyntax-only", "-D_CRT_SECURE_NO_WARNINGS") + $SourceFiles
    $clangRes = Invoke-CapturedProcess -FilePath "$($ClangCmd.Source)" -Arguments $clangArgs
    if ($clangRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($clangRes.Stderr)) {
        throw "[clang -fsyntax-only compiler] Failed or emitted warnings:`n$($clangRes.Stdout)`n$($clangRes.Stderr)"
    }
    Write-Host "[PASS] clang -fsyntax-only all 10 compiler/*.c"
}

if (Test-Path -LiteralPath "$TmpDir") {
    Remove-Item -LiteralPath "$TmpDir" -Recurse -Force
}
New-Item -ItemType Directory -Path "$TmpDir" | Out-Null

$Utf8NoBom = New-Object System.Text.UTF8Encoding($false)

try {
    Write-Host "==> Testing nurac fmt on messy temporary .nura input"
    $MessyFile = Join-Path $TmpDir "messy_fmt_test.nura"
    $SecondFile = Join-Path $TmpDir "second_fmt_test.nura"

    $MessyLines = @(
        "// standalone header comment",
        "/* outer block /* inner nested block */ still outer */",
        "",
        "",
        "",
        "struct Box { val : i32 }",
        "",
        "struct Point{x:i32,y:i32}",
        "",
        "",
        "",
        "fn noop( ) -> void { ; }",
        "",
        "fn make_point()->Point{",
        "`treturn Point{x:1,y:2,}",
        "}",
        "",
        "fn sum_boxes(bs:[]*Box,arr:[2]*Box)->i32{",
        "`treturn (*bs[0]).val+(*arr[1]).val",
        "}",
        "",
        "fn main()->i32{",
        "`tlet a:i32=10;",
        "`tvar b:i32=3;",
        "`tlet neg:i32=-1;  // inline unary neg",
        "`tlet flag:bool=!false;  // inline unary not",
        "`tlet inv:i32=~0;",
        "`tvar x:i32=5;",
        "`tlet px:*i32=&x;",
        "`tlet deref_x:i32=*px;",
        "`tlet diff:i32=a-b;",
        "`tlet prod:i32=a*b;",
        "`tlet masked:i32=a&b;",
        "`tvar b1=Box{val:4,}",
        "`tvar b2=Box{val:6,}",
        "`tlet arr:[2]*Box=[&b1,&b2]",
        "`tlet sl:[]*Box=arr[0..2]",
        "`tlet box_total:i32=sum_boxes(sl,arr)",
        "`tlet pt=make_point()",
        "`tnoop()",
        "`tif (pt.x+pt.y)==3&&flag{",
        "`t`tprint_i32(diff+prod+masked+box_total+deref_x+neg+inv)",
        "`t`tprintln_str(`"`")",
        "`t}",
        "`telse {",
        "`t`tprint_i32(0)",
        "`t}",
        "`treturn 0;",
        "}",
        "",
        ""
    )
    $MessySrc = ($MessyLines -join "`r`n")
    [System.IO.File]::WriteAllText($MessyFile, $MessySrc, $Utf8NoBom)
    [System.IO.File]::WriteAllText($SecondFile, "fn helper() -> void {}`n", $Utf8NoBom)

    $origMessyBytes = [System.IO.File]::ReadAllBytes("$MessyFile")
    $origSecondBytes = [System.IO.File]::ReadAllBytes("$SecondFile")

    # Capture AST before formatting
    $astBeforeRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("ast", "$MessyFile")
    if ($astBeforeRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($astBeforeRes.Stderr)) {
        throw "[nurac ast before fmt] Failed (exit $($astBeforeRes.ExitCode)):`n$($astBeforeRes.Stderr)"
    }
    $astBeforeNorm = Normalize-Lines -Text $astBeforeRes.Stdout

    # 1. nurac fmt --check on messy file exits 1 and outputs "needs formatting:"
    $chkMessyRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("fmt", "--check", "$MessyFile")
    if ($chkMessyRes.ExitCode -ne 1) {
        throw "[nurac fmt --check messy] Expected exit 1, got $($chkMessyRes.ExitCode).`nStdout:`n$($chkMessyRes.Stdout)`nStderr:`n$($chkMessyRes.Stderr)"
    }
    $chkCombined = "$($chkMessyRes.Stdout)`n$($chkMessyRes.Stderr)"
    if ($chkCombined -notlike "*needs formatting:*") {
        throw "[nurac fmt --check messy] Output missing 'needs formatting:':`n$chkCombined"
    }
    $afterChkBytes = [System.IO.File]::ReadAllBytes("$MessyFile")
    Assert-BytesEqual -Label "fmt --check did not modify file" -Expected $origMessyBytes -Actual $afterChkBytes
    Write-Host "[PASS] nurac fmt --check detects messy file (exit 1, needs formatting:)"

    # 2. nurac fmt --stdout formats cleanly without modifying file
    $stdoutRes1 = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("fmt", "--stdout", "$MessyFile")
    if ($stdoutRes1.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($stdoutRes1.Stderr)) {
        throw "[nurac fmt --stdout] Failed (exit $($stdoutRes1.ExitCode)):`n$($stdoutRes1.Stderr)"
    }
    $afterStdoutBytes = [System.IO.File]::ReadAllBytes("$MessyFile")
    Assert-BytesEqual -Label "fmt --stdout did not modify file" -Expected $origMessyBytes -Actual $afterStdoutBytes
    $stdoutLf1 = $stdoutRes1.Stdout -replace "`r`n", "`n"
    foreach ($commentText in @(
        "// standalone header comment",
        "/* outer block /* inner nested block */ still outer */",
        "// inline unary neg",
        "// inline unary not"
    )) {
        if (-not $stdoutLf1.Contains($commentText)) {
            throw "[nurac fmt --stdout] Lost or modified comment '$commentText'. Output:`n$stdoutLf1"
        }
    }
    Write-Host "[PASS] nurac fmt --stdout formats cleanly and leaves file untouched"

    # 3. nurac fmt --stdout with 2 files exits 1 cleanly
    $twoFilesRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("fmt", "--stdout", "$MessyFile", "$SecondFile")
    if ($twoFilesRes.ExitCode -ne 1) {
        throw "[nurac fmt --stdout 2 files] Expected exit 1, got $($twoFilesRes.ExitCode).`nStdout:`n$($twoFilesRes.Stdout)`nStderr:`n$($twoFilesRes.Stderr)"
    }
    if ([string]::IsNullOrWhiteSpace($twoFilesRes.Stderr)) {
        throw "[nurac fmt --stdout 2 files] Expected error message on stderr"
    }
    Assert-BytesEqual -Label "fmt --stdout 2 files left file1 untouched" -Expected $origMessyBytes -Actual ([System.IO.File]::ReadAllBytes("$MessyFile"))
    Assert-BytesEqual -Label "fmt --stdout 2 files left file2 untouched" -Expected $origSecondBytes -Actual ([System.IO.File]::ReadAllBytes("$SecondFile"))
    Write-Host "[PASS] nurac fmt --stdout rejects multiple files cleanly (exit 1)"

    # 4. nurac fmt formats in place (pure LF, zero \r, zero trailing whitespace, comments preserved)
    $fmtInPlaceRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("fmt", "$MessyFile")
    if ($fmtInPlaceRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($fmtInPlaceRes.Stderr)) {
        throw "[nurac fmt in-place] Failed (exit $($fmtInPlaceRes.ExitCode)):`n$($fmtInPlaceRes.Stderr)"
    }

    $formattedBytes = [System.IO.File]::ReadAllBytes("$MessyFile")
    if ($formattedBytes.Length -eq 0) {
        throw "[nurac fmt in-place] Formatted file is empty"
    }
    if ($formattedBytes -contains 13) {
        throw "[nurac fmt in-place] Formatted file contains CR (0x0D) bytes"
    }
    if ($formattedBytes[$formattedBytes.Length - 1] -ne 10) {
        throw "[nurac fmt in-place] Formatted file does not end with LF (0x0A)"
    }
    if ($formattedBytes.Length -ge 2 -and $formattedBytes[$formattedBytes.Length - 2] -eq 10) {
        throw "[nurac fmt in-place] Formatted file ends with extra trailing blank line"
    }

    $formattedText = $Utf8NoBom.GetString($formattedBytes)
    $formattedLines = $formattedText.Split("`n")
    for ($li = 0; $li -lt $formattedLines.Length; $li++) {
        $line = $formattedLines[$li]
        if ($line -match '[ \t]$') {
            throw "[nurac fmt in-place] Line $($li + 1) has trailing whitespace: '$line'"
        }
    }
    if ($formattedText.Contains("`n`n`n")) {
        throw "[nurac fmt in-place] Formatted file still contains 3+ consecutive newlines"
    }
    foreach ($expectedSnippet in @(
        "// standalone header comment",
        "/* outer block /* inner nested block */ still outer */",
        "// inline unary neg",
        "// inline unary not",
        "fn noop() -> void {}",
        "fn make_point() -> Point {",
        "return Point { x: 1, y: 2 }",
        "bs: []*Box",
        "arr: [2]*Box",
        "let neg: i32 = -1",
        "let flag: bool = !false",
        "let inv: i32 = ~0",
        "let px: *i32 = &x",
        "let deref_x: i32 = *px",
        "let diff: i32 = a - b",
        "let prod: i32 = a * b",
        "let masked: i32 = a & b",
        "} else {"
    )) {
        if (-not $formattedText.Contains($expectedSnippet)) {
            throw "[nurac fmt in-place] Formatted output missing canonical snippet '$expectedSnippet'.`n--- Actual ---`n$formattedText"
        }
    }

    # Verify Windows stdout CRLF normalized equals on-disk LF formatted bytes
    $stdoutBytesFromLf = $Utf8NoBom.GetBytes($stdoutLf1)
    Assert-BytesEqual -Label "fmt --stdout normalized LF == in-place disk bytes" -Expected $formattedBytes -Actual $stdoutBytesFromLf

    # 5. Subsequent nurac fmt --check exits 0
    $chkCleanRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("fmt", "--check", "$MessyFile")
    if ($chkCleanRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($chkCleanRes.Stderr) -or -not [string]::IsNullOrWhiteSpace($chkCleanRes.Stdout)) {
        throw "[nurac fmt --check after fmt] Expected exit 0 and empty output, got exit $($chkCleanRes.ExitCode).`nStdout:`n$($chkCleanRes.Stdout)`nStderr:`n$($chkCleanRes.Stderr)"
    }
    Write-Host "[PASS] nurac fmt in-place (pure LF, zero trailing whitespace, comments & spacing preserved, --check exits 0)"

    # 6. Idempotency: nurac fmt --stdout twice produces identical bytes
    $idemRes1 = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("fmt", "--stdout", "$MessyFile")
    $idemRes2 = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("fmt", "--stdout", "$MessyFile")
    if ($idemRes1.ExitCode -ne 0 -or $idemRes2.ExitCode -ne 0) {
        throw "[nurac fmt idempotency] Expected exit 0 on --stdout calls"
    }
    $idemBytes1 = $Utf8NoBom.GetBytes(($idemRes1.Stdout -replace "`r`n", "`n"))
    $idemBytes2 = $Utf8NoBom.GetBytes(($idemRes2.Stdout -replace "`r`n", "`n"))
    Assert-BytesEqual -Label "fmt idempotency (--stdout 1 vs --stdout 2)" -Expected $idemBytes1 -Actual $idemBytes2
    Assert-BytesEqual -Label "fmt idempotency (--stdout vs disk)" -Expected $formattedBytes -Actual $idemBytes1
    Write-Host "[PASS] nurac fmt idempotency"

    # 7. AST equivalence: nurac ast before == nurac ast after
    $astAfterRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("ast", "$MessyFile")
    if ($astAfterRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($astAfterRes.Stderr)) {
        throw "[nurac ast after fmt] Failed (exit $($astAfterRes.ExitCode)):`n$($astAfterRes.Stderr)"
    }
    $astAfterNorm = Normalize-Lines -Text $astAfterRes.Stdout
    if ($astBeforeNorm -cne $astAfterNorm) {
        throw "[nurac fmt AST equivalence] AST changed after formatting!`n--- Before ---`n$astBeforeNorm`n--- After ---`n$astAfterNorm"
    }
    Write-Host "[PASS] nurac fmt AST equivalence"

    # 8. Valid execution: nurac check and nurac run pass on formatted file
    $fmtChkValidRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("check", "$MessyFile")
    if ($fmtChkValidRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($fmtChkValidRes.Stderr)) {
        throw "[nurac check formatted file] Failed (exit $($fmtChkValidRes.ExitCode)):`n$($fmtChkValidRes.Stderr)"
    }
    $fmtRunRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$MessyFile")
    if ($fmtRunRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($fmtRunRes.Stderr)) {
        throw "[nurac run formatted file] Failed (exit $($fmtRunRes.ExitCode)):`n$($fmtRunRes.Stderr)"
    }
    if ((Normalize-Lines -Text $fmtRunRes.Stdout) -cne "52") {
        throw "[nurac run formatted file] Expected stdout '52', got:`n$($fmtRunRes.Stdout)"
    }
    Write-Host "[PASS] nurac check & run on formatted file (stdout=52)"

    # 8b. Formatter regression tests: multi-line enum, multi-line struct literal, and multi-line struct inside continuation/call
    Write-Host "==> Testing nurac fmt regression cases (multi-line enum, struct literal, continuation/call nesting)"
    $RegFmtFile = Join-Path $TmpDir "multiline_fmt_reg.nura"
    $RegFmtLines = @(
        "enum Color {",
        "Red,",
        "Green,",
        "Blue,",
        "}",
        "",
        "struct P {",
        "a: i32",
        "b: i32",
        "}",
        "",
        "struct Point {",
        "x: i32",
        "y: i32",
        "}",
        "",
        "fn id(p: P) -> P {",
        "return p",
        "}",
        "",
        "fn main() -> i32 {",
        "let c = Color::Green",
        "let p = Point {",
        "x: 1,",
        "y: 2,",
        "}",
        "let x =",
        "id(",
        "P {",
        "a: 1,",
        "b: 2",
        "}",
        ")",
        "if c == Color::Green {",
        "print_i32(p.x + p.y + x.a + x.b)",
        "println_str(`"`")",
        "}",
        "return 0",
        "}",
        ""
    )
    [System.IO.File]::WriteAllText($RegFmtFile, ($RegFmtLines -join "`n"), $Utf8NoBom)

    $regAstBeforeRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("ast", "$RegFmtFile")
    if ($regAstBeforeRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($regAstBeforeRes.Stderr)) {
        throw "[reg fmt ast before] Failed (exit $($regAstBeforeRes.ExitCode)):`n$($regAstBeforeRes.Stderr)"
    }
    $regAstBeforeNorm = Normalize-Lines -Text $regAstBeforeRes.Stdout

    $regFmtRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("fmt", "$RegFmtFile")
    if ($regFmtRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($regFmtRes.Stderr)) {
        throw "[reg fmt] Failed (exit $($regFmtRes.ExitCode)):`n$($regFmtRes.Stderr)"
    }
    $regBytes = [System.IO.File]::ReadAllBytes("$RegFmtFile")
    $regText = $Utf8NoBom.GetString($regBytes)
    $regOutLines = ($regText -replace "`r`n", "`n").Split("`n")

    # Assert enum Color variants indented by exactly 4 spaces (not 8)
    $enumIdx = [Array]::IndexOf($regOutLines, "enum Color {")
    if ($enumIdx -lt 0 -or ($enumIdx + 4) -ge $regOutLines.Length) {
        throw "[reg fmt enum Color] Missing 'enum Color {' block.`n$regText"
    }
    if ($regOutLines[$enumIdx + 1] -notmatch '^    Red,?$' -or
        $regOutLines[$enumIdx + 2] -notmatch '^    Green,?$' -or
        $regOutLines[$enumIdx + 3] -notmatch '^    Blue,?$' -or
        $regOutLines[$enumIdx + 4] -cne "}") {
        throw "[reg fmt enum Color] Expected 4-space variant indentation, got:`n$($regOutLines[$enumIdx..($enumIdx + 4)] -join "`n")"
    }

    # Assert multi-line struct literal inside fn indented at 4 / 8 / 8 / 4 spaces (not 12)
    $ptIdx = [Array]::IndexOf($regOutLines, "    let p = Point {")
    if ($ptIdx -lt 0 -or ($ptIdx + 3) -ge $regOutLines.Length) {
        throw "[reg fmt Point] Missing '    let p = Point {' block.`n$regText"
    }
    if ($regOutLines[$ptIdx + 1] -cne "        x: 1," -or
        $regOutLines[$ptIdx + 2] -notmatch '^        y: 2,?$' -or
        $regOutLines[$ptIdx + 3] -cne "    }") {
        throw "[reg fmt Point] Expected 8-space field indentation, got:`n$($regOutLines[$ptIdx..($ptIdx + 3)] -join "`n")"
    }

    # Assert multi-line struct literal inside continuation + call: 4 / 8 / 12 / 16 / 16 / 12 / 8
    $xIdx = [Array]::IndexOf($regOutLines, "    let x =")
    if ($xIdx -lt 0 -or ($xIdx + 6) -ge $regOutLines.Length) {
        throw "[reg fmt continuation/call P] Missing '    let x =' block.`n$regText"
    }
    $expectedXBlock = @(
        "    let x =",
        "        id(",
        "            P {",
        "                a: 1,",
        "                b: 2",
        "            }",
        "        )"
    )
    for ($k = 0; $k -lt $expectedXBlock.Length; $k++) {
        if ($regOutLines[$xIdx + $k] -cne $expectedXBlock[$k]) {
            throw "[reg fmt continuation/call P] Line mismatch at offset $k. Expected '$($expectedXBlock[$k])', got '$($regOutLines[$xIdx + $k])'.`n--- Full output ---`n$regText"
        }
    }

    # Assert fmt --check, idempotency, AST equivalence, and execution
    $regChkRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("fmt", "--check", "$RegFmtFile")
    if ($regChkRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($regChkRes.Stdout) -or -not [string]::IsNullOrWhiteSpace($regChkRes.Stderr)) {
        throw "[reg fmt --check] Expected exit 0 and empty output, got exit $($regChkRes.ExitCode)"
    }
    $regIdem1 = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("fmt", "--stdout", "$RegFmtFile")
    $regIdem2 = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("fmt", "--stdout", "$RegFmtFile")
    if ($regIdem1.ExitCode -ne 0 -or $regIdem2.ExitCode -ne 0) {
        throw "[reg fmt idempotency] --stdout failed"
    }
    $regIdemBytes1 = $Utf8NoBom.GetBytes(($regIdem1.Stdout -replace "`r`n", "`n"))
    $regIdemBytes2 = $Utf8NoBom.GetBytes(($regIdem2.Stdout -replace "`r`n", "`n"))
    Assert-BytesEqual -Label "reg fmt idempotency (--stdout 1 vs 2)" -Expected $regIdemBytes1 -Actual $regIdemBytes2
    Assert-BytesEqual -Label "reg fmt idempotency (--stdout vs disk)" -Expected $regBytes -Actual $regIdemBytes1

    $regAstAfterRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("ast", "$RegFmtFile")
    if ($regAstAfterRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($regAstAfterRes.Stderr)) {
        throw "[reg fmt ast after] Failed (exit $($regAstAfterRes.ExitCode)):`n$($regAstAfterRes.Stderr)"
    }
    if ($regAstBeforeNorm -cne (Normalize-Lines -Text $regAstAfterRes.Stdout)) {
        throw "[reg fmt AST equivalence] AST mismatch"
    }
    $regValidChk = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("check", "$RegFmtFile")
    if ($regValidChk.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($regValidChk.Stderr)) {
        throw "[reg fmt nurac check] Failed"
    }
    $regRunRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$RegFmtFile")
    if ($regRunRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($regRunRes.Stderr) -or (Normalize-Lines -Text $regRunRes.Stdout) -cne "6") {
        throw "[reg fmt nurac run] Expected stdout '6', got exit $($regRunRes.ExitCode):`n$($regRunRes.Stdout)`n$($regRunRes.Stderr)"
    }
    Write-Host "[PASS] nurac fmt multi-line enum, struct literal, and continuation/call indentation + idempotency"

    # 9. Syntax-safety check on broken .nura file
    Write-Host "==> Testing nurac fmt syntax-safety check on broken .nura file"
    $BrokenFile = Join-Path $TmpDir "broken_fmt_test.nura"
    $BrokenSrc = "fn broken( -> i32 {`r`n`tlet x = 1 +`r`n}`r`n"
    [System.IO.File]::WriteAllText($BrokenFile, $BrokenSrc, $Utf8NoBom)
    $brokenOrigBytes = [System.IO.File]::ReadAllBytes("$BrokenFile")

    foreach ($modeArgs in @(@("fmt", "$BrokenFile"), @("fmt", "--check", "$BrokenFile"))) {
        $brkRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments $modeArgs
        if ($brkRes.ExitCode -ne 1) {
            throw "[syntax-safety $($modeArgs -join ' ')] Expected exit 1, got $($brkRes.ExitCode)"
        }
        if ($brkRes.Stderr -notmatch '-->\s+.*:\d+:\d+' -or $brkRes.Stderr -notmatch '\^') {
            throw "[syntax-safety $($modeArgs -join ' ')] Missing caret diagnostic in stderr:`n$($brkRes.Stderr)"
        }
        $brokenAfterBytes = [System.IO.File]::ReadAllBytes("$BrokenFile")
        Assert-BytesEqual -Label "syntax-safety preserved broken file ($($modeArgs -join ' '))" -Expected $brokenOrigBytes -Actual $brokenAfterBytes
    }
    Write-Host "[PASS] nurac fmt syntax-safety check (exit 1, caret diagnostic, original bytes untouched)"

    # 10. Repo-wide format check
    Write-Host "==> Running repo-wide format check (nurac fmt --check across std/, examples/, tests/std/, benchmarks/)"
    $RepoNuraFiles = @()
    foreach ($dir in @("$StdDir", "$ExamplesDir", "$StdTestsDir", "$BenchDir")) {
        if (-not (Test-Path -LiteralPath "$dir")) {
            throw "[repo-wide fmt --check] Expected directory missing: $dir"
        }
        $found = Get-ChildItem -LiteralPath "$dir" -Filter "*.nura" -File | Sort-Object FullName
        foreach ($f in $found) {
            $RepoNuraFiles += "$($f.FullName)"
        }
    }
    if ($RepoNuraFiles.Count -lt 10) {
        throw "[repo-wide fmt --check] Expected at least 10 .nura files across std/, examples/, tests/std/, benchmarks/, found $($RepoNuraFiles.Count)"
    }
    $repoFmtArgs = @("fmt", "--check") + $RepoNuraFiles
    $repoFmtRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments $repoFmtArgs -WorkingDirectory "$RootDir"
    if ($repoFmtRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($repoFmtRes.Stdout) -or -not [string]::IsNullOrWhiteSpace($repoFmtRes.Stderr)) {
        throw "[repo-wide fmt --check] Failed (exit $($repoFmtRes.ExitCode)):`nStdout:`n$($repoFmtRes.Stdout)`nStderr:`n$($repoFmtRes.Stderr)"
    }
    Write-Host "[PASS] repo-wide nurac fmt --check ($($RepoNuraFiles.Count) .nura files)"

    # 11. --release mode tests
    Write-Host "==> Testing --release mode (build --release and run --release)"
    $ArenaDemoPath = Join-Path $ExamplesDir "arena_demo.nura"
    $ArenaDemoExpected = @(
        "arena_used_before=32",
        "arena_used_after_reset=0",
        "arena_used_after_helper=16",
        "window_len=5",
        "slice_sum=50",
        "scaled_len=96",
        "mask=175",
        "arena_demo_ok=true"
    ) -join "`n"
    $ArenaRelExe = Join-Path $TmpDir "arena_demo_rel.exe"
    $arenaBuildRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("build", "$ArenaDemoPath", "-o", "$ArenaRelExe", "--release") -WorkingDirectory "$RootDir"
    if ($arenaBuildRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($arenaBuildRes.Stderr) -or -not (Test-Path -LiteralPath "$ArenaRelExe")) {
        throw "[nurac build --release arena_demo] Failed (exit $($arenaBuildRes.ExitCode)):`n$($arenaBuildRes.Stderr)"
    }
    $arenaExeRunRes = Invoke-CapturedProcess -FilePath "$ArenaRelExe" -WorkingDirectory "$RootDir"
    if ($arenaExeRunRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($arenaExeRunRes.Stderr)) {
        throw "[arena_demo --release exe] Failed (exit $($arenaExeRunRes.ExitCode)):`n$($arenaExeRunRes.Stderr)"
    }
    if ((Normalize-Lines -Text $arenaExeRunRes.Stdout) -cne $ArenaDemoExpected) {
        throw "[arena_demo --release exe] Output mismatch:`n$($arenaExeRunRes.Stdout)"
    }
    $arenaRunRelRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$ArenaDemoPath", "--release") -WorkingDirectory "$RootDir"
    if ($arenaRunRelRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($arenaRunRelRes.Stderr)) {
        throw "[nurac run --release arena_demo] Failed (exit $($arenaRunRelRes.ExitCode)):`n$($arenaRunRelRes.Stderr)"
    }
    if ((Normalize-Lines -Text $arenaRunRelRes.Stdout) -cne $ArenaDemoExpected) {
        throw "[nurac run --release arena_demo] Output mismatch:`n$($arenaRunRelRes.Stdout)"
    }
    Write-Host "[PASS] arena_demo.nura build --release & run --release"

    $WordCountPath = Join-Path $ExamplesDir "word_count.nura"
    $WordCountSample = Join-Path $RootDir "nura_word_count_sample.txt"
    $WordCountExpected = @(
        "lines=3",
        "total_words=9",
        "unique_words=6",
        "count_nura=3",
        "count_arena=2"
    ) -join "`n"
    if (Test-Path -LiteralPath "$WordCountSample") {
        Remove-Item -LiteralPath "$WordCountSample" -Force
    }
    $WordCountRelExe = Join-Path $TmpDir "word_count_rel.exe"
    $wcBuildRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("build", "$WordCountPath", "-o", "$WordCountRelExe", "--release") -WorkingDirectory "$RootDir"
    if ($wcBuildRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($wcBuildRes.Stderr) -or -not (Test-Path -LiteralPath "$WordCountRelExe")) {
        throw "[nurac build --release word_count] Failed (exit $($wcBuildRes.ExitCode)):`n$($wcBuildRes.Stderr)"
    }
    $wcExeRunRes = Invoke-CapturedProcess -FilePath "$WordCountRelExe" -WorkingDirectory "$RootDir"
    if ($wcExeRunRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($wcExeRunRes.Stderr)) {
        throw "[word_count --release exe] Failed (exit $($wcExeRunRes.ExitCode)):`n$($wcExeRunRes.Stderr)"
    }
    if ((Normalize-Lines -Text $wcExeRunRes.Stdout) -cne $WordCountExpected) {
        throw "[word_count --release exe] Output mismatch:`n$($wcExeRunRes.Stdout)"
    }
    if (Test-Path -LiteralPath "$WordCountSample") {
        throw "[word_count --release exe] Expected $WordCountSample to be deleted after run"
    }
    $wcRunRelRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$WordCountPath", "--release") -WorkingDirectory "$RootDir"
    if ($wcRunRelRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($wcRunRelRes.Stderr)) {
        throw "[nurac run --release word_count] Failed (exit $($wcRunRelRes.ExitCode)):`n$($wcRunRelRes.Stderr)"
    }
    if ((Normalize-Lines -Text $wcRunRelRes.Stdout) -cne $WordCountExpected) {
        throw "[nurac run --release word_count] Output mismatch:`n$($wcRunRelRes.Stdout)"
    }
    if (Test-Path -LiteralPath "$WordCountSample") {
        throw "[nurac run --release word_count] Expected $WordCountSample to be deleted after run"
    }
    Write-Host "[PASS] word_count.nura build --release & run --release"

    # 12. VS Code extension JSON validation
    Write-Host "==> Validating VS Code extension JSON files under editors/vscode/"
    $VsCodeJsonFiles = @(
        (Join-Path $VsCodeDir "package.json"),
        (Join-Path $VsCodeDir "language-configuration.json"),
        (Join-Path (Join-Path $VsCodeDir "syntaxes") "nura.tmLanguage.json"),
        (Join-Path (Join-Path $VsCodeDir "snippets") "nura.json")
    )
    foreach ($jsonFile in $VsCodeJsonFiles) {
        if (-not (Test-Path -LiteralPath "$jsonFile")) {
            throw "[VS Code JSON] Missing file: $jsonFile"
        }
        $rawJson = [System.IO.File]::ReadAllText("$jsonFile", $Utf8NoBom)
        $parsedJson = $rawJson | ConvertFrom-Json
        if ($null -eq $parsedJson) {
            throw "[VS Code JSON] Parsed null from: $jsonFile"
        }
    }
    Write-Host "[PASS] VS Code extension JSON validation (4/4 files)"

    # 13. Benchmarks check
    Write-Host "==> Running benchmarks check (benchmarks/run_benchmarks.ps1)"
    $BenchScript = Join-Path $BenchDir "run_benchmarks.ps1"
    if (-not (Test-Path -LiteralPath "$BenchScript")) {
        throw "[benchmarks] Missing script: $BenchScript"
    }
    $benchRes = Invoke-CapturedProcess -FilePath "powershell.exe" -Arguments @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "$BenchScript") -WorkingDirectory "$RootDir"
    if ($benchRes.ExitCode -ne 0) {
        throw "[benchmarks] run_benchmarks.ps1 failed (exit $($benchRes.ExitCode)):`nStdout:`n$($benchRes.Stdout)`nStderr:`n$($benchRes.Stderr)"
    }
    Write-Host "[PASS] benchmarks/run_benchmarks.ps1 (exit 0)"

    # 14. Release packaging check
    Write-Host "==> Running release packaging check (build.ps1 -Package)"
    $BuildScript = Join-Path $RootDir "build.ps1"
    if (-not (Test-Path -LiteralPath "$BuildScript")) {
        throw "[package] Missing script: $BuildScript"
    }
    $pkgRes = Invoke-CapturedProcess -FilePath "powershell.exe" -Arguments @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "$BuildScript", "-Package") -WorkingDirectory "$RootDir"
    if ($pkgRes.ExitCode -ne 0) {
        throw "[package] build.ps1 -Package failed (exit $($pkgRes.ExitCode)):`nStdout:`n$($pkgRes.Stdout)`nStderr:`n$($pkgRes.Stderr)"
    }
    $ZipPath = Join-Path $DistDir "nura-0.1.0-alpha-windows-x64.zip"
    if (-not (Test-Path -LiteralPath "$ZipPath")) {
        throw "[package] Expected archive not found: $ZipPath"
    }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [System.IO.Compression.ZipFile]::OpenRead("$ZipPath")
    try {
        $entryNames = @()
        foreach ($entry in $zip.Entries) {
            $entryNames += ($entry.FullName -replace '\\', '/')
        }
    } finally {
        $zip.Dispose()
    }
    foreach ($reqEntry in @("bin/nurac.exe", "std/map.nura", "docs/spec.md", "LICENSE-MIT", "LICENSE-APACHE")) {
        if ($entryNames -notcontains $reqEntry) {
            throw "[package] Archive '$ZipPath' missing required entry '$reqEntry'. Entries:`n$($entryNames -join "`n")"
        }
    }
    Write-Host "[PASS] build.ps1 -Package archive verified ($ZipPath)"

    # 15. Extracted standalone release archive smoke test (outside repo, no pre-existing build/)
    Write-Host "==> Running extracted release archive smoke test"
    $SmokeDir = Join-Path ([System.IO.Path]::GetTempPath()) ("nura_zip_smoke_" + [System.Guid]::NewGuid().ToString("N"))
    [System.IO.Compression.ZipFile]::ExtractToDirectory("$ZipPath", "$SmokeDir")
    try {
        $SmokeBuildDir = Join-Path $SmokeDir "build"
        if (Test-Path -LiteralPath "$SmokeBuildDir") {
            throw "[smoke] Extracted release archive unexpectedly contains a build/ directory: $SmokeBuildDir"
        }
        $SmokeNurac = Join-Path (Join-Path $SmokeDir "bin") "nurac.exe"
        if (-not (Test-Path -LiteralPath "$SmokeNurac")) {
            throw "[smoke] Extracted release binary not found: $SmokeNurac"
        }

        $smokeVerRes = Invoke-CapturedProcess -FilePath "$SmokeNurac" -Arguments @("--version") -WorkingDirectory "$SmokeDir"
        if ($smokeVerRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($smokeVerRes.Stderr) -or (Normalize-Lines -Text $smokeVerRes.Stdout) -cne "nurac 0.1.0-alpha") {
            throw "[smoke --version] Failed (exit $($smokeVerRes.ExitCode)):`nStdout:`n$($smokeVerRes.Stdout)`nStderr:`n$($smokeVerRes.Stderr)"
        }

        $smokeFmtRes = Invoke-CapturedProcess -FilePath "$SmokeNurac" -Arguments @("fmt", "--check", "examples/word_count.nura", "std/map.nura") -WorkingDirectory "$SmokeDir"
        if ($smokeFmtRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($smokeFmtRes.Stdout) -or -not [string]::IsNullOrWhiteSpace($smokeFmtRes.Stderr)) {
            throw "[smoke fmt --check] Failed (exit $($smokeFmtRes.ExitCode)):`nStdout:`n$($smokeFmtRes.Stdout)`nStderr:`n$($smokeFmtRes.Stderr)"
        }

        $smokeRunRes = Invoke-CapturedProcess -FilePath "$SmokeNurac" -Arguments @("run", "--release", "examples/word_count.nura") -WorkingDirectory "$SmokeDir"
        if ($smokeRunRes.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($smokeRunRes.Stderr)) {
            throw "[smoke run --release examples/word_count.nura] Failed (exit $($smokeRunRes.ExitCode)):`nStdout:`n$($smokeRunRes.Stdout)`nStderr:`n$($smokeRunRes.Stderr)"
        }
        if ((Normalize-Lines -Text $smokeRunRes.Stdout) -cne $WordCountExpected) {
            throw "[smoke run --release examples/word_count.nura] Output mismatch:`n$($smokeRunRes.Stdout)"
        }
        $SmokeSamplePath = Join-Path $SmokeDir "nura_word_count_sample.txt"
        if (Test-Path -LiteralPath "$SmokeSamplePath") {
            throw "[smoke run --release examples/word_count.nura] Expected $SmokeSamplePath to be cleaned up after run"
        }
        Write-Host "[PASS] extracted release archive smoke test (--version, fmt --check, run --release word_count.nura)"
    } finally {
        for ($attempt = 0; $attempt -lt 6; $attempt++) {
            if (-not (Test-Path -LiteralPath "$SmokeDir")) {
                break
            }
            try {
                Remove-Item -LiteralPath "$SmokeDir" -Recurse -Force -ErrorAction Stop
                break
            } catch {
                if ($attempt -lt 5) {
                    Start-Sleep -Milliseconds 300
                } else {
                    Remove-Item -LiteralPath "$SmokeDir" -Recurse -Force -ErrorAction SilentlyContinue
                }
            }
        }
    }
} finally {
    $WordCountSampleCleanup = Join-Path $RootDir "nura_word_count_sample.txt"
    if (Test-Path -LiteralPath "$WordCountSampleCleanup") {
        Remove-Item -LiteralPath "$WordCountSampleCleanup" -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path -LiteralPath "$TmpDir") {
        Remove-Item -LiteralPath "$TmpDir" -Recurse -Force -ErrorAction SilentlyContinue
    }
}

Write-Host "All tooling tests passed."
