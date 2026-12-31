# Compiler automated build and test runner for Nura (Windows PowerShell)
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$ScriptDir = $PSScriptRoot
$RootDir = Split-Path -Parent $ScriptDir
$CompilerDir = Join-Path $RootDir "compiler"
$ExamplesDir = Join-Path $RootDir "examples"
$BuildDir = Join-Path $RootDir "build"
$TmpDir = Join-Path $BuildDir "tmp_compiler_tests"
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
        $compileArgs = @("-std=c99", "-Wall", "-Wextra", "-Werror", "-pedantic", "-o", "$OutputExePath") + $InputCFiles
        $res = Invoke-CapturedProcess -FilePath $CCompiler -Arguments $compileArgs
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

Write-Host "==> Building nurac (compiler suite)"
if ($ToolchainKind -eq "c99") {
    Write-Host "Using C99 compiler: $CCompiler"
} elseif ($ToolchainKind -eq "msvc_direct") {
    Write-Host "Using MSVC cl.exe: $CCompiler"
} else {
    Write-Host "Using MSVC via: $VcVars64"
}

$BuildObjDir = Join-Path $BuildDir "obj_compiler"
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

function Normalize-Lines {
    param([AllowEmptyString()][string]$Text)
    if ($null -eq $Text) {
        return ""
    }
    return ($Text -replace "`r`n", "`n").TrimEnd("`n")
}

function Assert-ExactStdout {
    param(
        [Parameter(Mandatory = $true)][string]$Label,
        [Parameter(Mandatory = $true)][PSCustomObject]$Result,
        [Parameter(Mandatory = $true)][string[]]$ExpectedLines,
        [Parameter(Mandatory = $false)][bool]$RequireEmptyStderr = $false
    )
    if ($Result.ExitCode -ne 0) {
        throw "[$Label] Expected exit code 0, got $($Result.ExitCode).`nStdout:`n$($Result.Stdout)`nStderr:`n$($Result.Stderr)"
    }
    if ($RequireEmptyStderr -and -not [string]::IsNullOrWhiteSpace($Result.Stderr)) {
        throw "[$Label] Expected empty stderr, got:`n$($Result.Stderr)"
    }
    $actualNorm = Normalize-Lines -Text $Result.Stdout
    $expectedNorm = ($ExpectedLines -join "`n")
    if ($actualNorm -cne $expectedNorm) {
        throw "[$Label] Exact stdout mismatch.`n--- Expected ---`n$expectedNorm`n--- Actual ---`n$actualNorm"
    }
    Write-Host "[PASS] $Label"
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
    $Examples = @(
        [PSCustomObject]@{
            Name = "hello"
            Path = (Join-Path $ExamplesDir "hello.nura")
            Expected = @(
                "=== Nura v0.1 Hello Example ===",
                "Welcome to Nura",
                "INFO",
                "accum=19",
                "status=ok"
            )
        },
        [PSCustomObject]@{
            Name = "arena_demo"
            Path = (Join-Path $ExamplesDir "arena_demo.nura")
            Expected = @(
                "arena_used_before=32",
                "arena_used_after_reset=0",
                "arena_used_after_helper=16",
                "window_len=5",
                "slice_sum=50",
                "scaled_len=96",
                "mask=175",
                "arena_demo_ok=true"
            )
        },
        [PSCustomObject]@{
            Name = "import_demo"
            Path = (Join-Path $ExamplesDir "import_demo.nura")
            Expected = @(
                "Mul",
                "add=12",
                "sub=2",
                "mul=35",
                "dot=41",
                "combined=49"
            )
        }
    )

    Write-Host "==> Running example check, emit, build, and run tests"
    foreach ($ex in $Examples) {
        Assert-CheckZero -Label "nurac check examples/$($ex.Name).nura" -InputFile "$($ex.Path)"

        $emittedC = Join-Path $TmpDir "$($ex.Name)_emitted.c"
        $emitRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("emit", "$($ex.Path)", "-o", "$emittedC")
        if ($emitRes.ExitCode -ne 0) {
            throw "[nurac emit $($ex.Name)] Expected exit 0, got $($emitRes.ExitCode). Stderr: $($emitRes.Stderr)"
        }
        if (-not (Test-Path -LiteralPath "$emittedC")) {
            throw "[nurac emit $($ex.Name)] Emitted C file missing: $emittedC"
        }

        $emitObjDir = Join-Path $TmpDir "emit_obj_$($ex.Name)"
        New-Item -ItemType Directory -Path "$emitObjDir" | Out-Null
        $emitExe = Join-Path $TmpDir "$($ex.Name)_strict_c.exe"
        Invoke-StrictCCompile -Label "strict C compile emitted $($ex.Name)" -InputCFiles @("$emittedC") -OutputExePath "$emitExe" -ObjDir "$emitObjDir"
        $strictExecRes = Invoke-CapturedProcess -FilePath "$emitExe" -WorkingDirectory "$TmpDir"
        Assert-ExactStdout -Label "emitted C exe examples/$($ex.Name).nura" -Result $strictExecRes -ExpectedLines $ex.Expected -RequireEmptyStderr $true

        $builtExe = Join-Path $TmpDir "$($ex.Name)_built.exe"
        $buildRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("build", "$($ex.Path)", "-o", "$builtExe")
        if ($buildRes.ExitCode -ne 0) {
            throw "[nurac build $($ex.Name)] Expected exit 0, got $($buildRes.ExitCode).`nStdout:`n$($buildRes.Stdout)`nStderr:`n$($buildRes.Stderr)"
        }
        if (-not (Test-Path -LiteralPath "$builtExe")) {
            throw "[nurac build $($ex.Name)] Built executable missing: $builtExe"
        }
        $genCArtifact = "$builtExe.gen.c"
        if (Test-Path -LiteralPath "$genCArtifact") {
            throw "[nurac build $($ex.Name)] Intermediate .gen.c should be removed without --keep-c: $genCArtifact"
        }
        $builtRunRes = Invoke-CapturedProcess -FilePath "$builtExe" -WorkingDirectory "$TmpDir"
        Assert-ExactStdout -Label "nurac build + exec examples/$($ex.Name).nura" -Result $builtRunRes -ExpectedLines $ex.Expected -RequireEmptyStderr $true

        $runRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$($ex.Path)")
        Assert-ExactStdout -Label "nurac run examples/$($ex.Name).nura" -Result $runRes -ExpectedLines $ex.Expected -RequireEmptyStderr $true
    }

    $emitStdoutRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("emit", "$($Examples[0].Path)")
    if ($emitStdoutRes.ExitCode -ne 0 -or [string]::IsNullOrWhiteSpace($emitStdoutRes.Stdout) -or ($emitStdoutRes.Stdout -notlike "*nura_fn_main*")) {
        throw "[nurac emit stdout] Expected valid C99 on stdout."
    }
    Write-Host "[PASS] nurac emit stdout"

    Write-Host "==> Running compiler regression tests"

    # 1. Nested arena blocks with early return, break, and continue
    $NestedArenaFile = Join-Path $TmpDir "reg_nested_arena.nura"
    $NestedArenaSrc = @(
        "fn early_ret(flag: bool) -> i32 {",
        "    arena outer {",
        "        let a = arena_alloc(&outer, 16)",
        "        a[0] = 7 as u8",
        "        arena inner {",
        "            let b = arena_alloc(&inner, 32)",
        "            b[0] = 5 as u8",
        "            if flag {",
        "                return (a[0] as i32) + (b[0] as i32)",
        "            }",
        "        }",
        "    }",
        "    return 0",
        "}",
        "",
        "fn loop_arenas() -> i32 {",
        "    var sum: i32 = 0",
        "    for i in 0..5 {",
        "        arena loop_outer {",
        "            let p = arena_alloc(&loop_outer, 8)",
        "            p[0] = i as u8",
        "            if i == 1 {",
        "                continue",
        "            }",
        "            arena loop_inner {",
        "                let q = arena_alloc(&loop_inner, 8)",
        "                q[0] = 10 as u8",
        "                if i == 3 {",
        "                    break",
        "                }",
        "                sum += (p[0] as i32) + (q[0] as i32)",
        "            }",
        "        }",
        "    }",
        "    return sum",
        "}",
        "",
        "fn main() -> i32 {",
        "    print_i32(early_ret(true))",
        "    println_str(`"`")",
        "    print_i32(loop_arenas())",
        "    println_str(`"`")",
        "    return 0",
        "}",
        ""
    ) -join "`n"
    [System.IO.File]::WriteAllText($NestedArenaFile, $NestedArenaSrc, $Utf8NoBom)
    $nestedRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$NestedArenaFile")
    Assert-ExactStdout -Label "reg nested arena return/break/continue" -Result $nestedRes -ExpectedLines @("12", "22") -RequireEmptyStderr $true

    # 2. Caller-owned *Arena helper returning pointer/struct safely
    $ArenaHelperFile = Join-Path $TmpDir "reg_arena_helper.nura"
    $ArenaHelperSrc = @(
        "struct Node {",
        "    val: i32",
        "    label: *u8",
        "}",
        "",
        "fn make_node(mem: *Arena, v: i32, s: str) -> *Node {",
        "    let n = arena_alloc(mem, 32) as *Node",
        "    (*n).val = v",
        "    (*n).label = str_cstr(mem, s)",
        "    return n",
        "}",
        "",
        "fn sub_slice(items: []i32, start: i32, end: i32) -> []i32 {",
        "    return items[start..end]",
        "}",
        "",
        "fn main() -> i32 {",
        "    let arr: [4]i32 = [10, 20, 30, 40]",
        "    arena mem {",
        "        let node = make_node(&mem, 99, `"caller_owned`")",
        "        let sl = sub_slice(arr[0..4], 1, 3)",
        "        print_i32((*node).val)",
        "        println_str(`"`")",
        "        print_i32(sl.len)",
        "        println_str(`"`")",
        "        print_i32(sl[1])",
        "        println_str(`"`")",
        "    }",
        "    return 0",
        "}",
        ""
    ) -join "`n"
    [System.IO.File]::WriteAllText($ArenaHelperFile, $ArenaHelperSrc, $Utf8NoBom)
    $helperRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$ArenaHelperFile")
    Assert-ExactStdout -Label "reg caller-owned *Arena helper" -Result $helperRes -ExpectedLines @("99", "2", "30") -RequireEmptyStderr $true

    # 3. Arrays, slices, .len, slicing, str ==/!=, str_contains, str_len, extern fn C interop
    $CoreFeaturesFile = Join-Path $TmpDir "reg_core_features.nura"
    $CoreFeaturesSrc = @(
        "extern fn abs(x: i32) -> i32",
        "extern fn strlen(s: *u8) -> u64",
        "",
        "fn main() -> i32 {",
        "    var arr: [5]i32 = [5, 10, 15, 20, 25]",
        "    arr[2] = 16",
        "    let sl: []i32 = arr[1..4]",
        "    let s1: str = `"nura lang`"",
        "    let s2: str = `"nura lang`"",
        "    let s3: str = `"other`"",
        "    let eq_ok: bool = s1 == s2",
        "    let ne_ok: bool = s1 != s3",
        "    let has_ok: bool = str_contains(s1, `"lang`")",
        "    let slen: i32 = str_len(s1)",
        "    var clen: u64 = 0 as u64",
        "    arena tmp {",
        "        clen = strlen(str_cstr(&tmp, s1))",
        "    }",
        "    print_i32(arr.len)",
        "    println_str(`"`")",
        "    print_i32(sl.len)",
        "    println_str(`"`")",
        "    print_i32(sl[1])",
        "    println_str(`"`")",
        "    print_bool(eq_ok && ne_ok && has_ok)",
        "    println_str(`"`")",
        "    print_i32(slen)",
        "    println_str(`"`")",
        "    print_u64(clen)",
        "    println_str(`"`")",
        "    print_i32(abs(-7))",
        "    println_str(`"`")",
        "    return 0",
        "}",
        ""
    ) -join "`n"
    [System.IO.File]::WriteAllText($CoreFeaturesFile, $CoreFeaturesSrc, $Utf8NoBom)
    $coreRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$CoreFeaturesFile")
    Assert-ExactStdout -Label "reg arrays/slices/str/extern fn" -Result $coreRes -ExpectedLines @("5", "3", "16", "true", "9", "9", "7") -RequireEmptyStderr $true

    # 4. Diamond import deduplication
    $DiamondDir = Join-Path $TmpDir "diamond"
    New-Item -ItemType Directory -Path "$DiamondDir" | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $DiamondDir "shared.nura"), @(
        "struct SharedBox { v: i32 }",
        "fn shared_add(x: i32, y: i32) -> i32 { return x + y }",
        ""
    ) -join "`n", $Utf8NoBom)
    [System.IO.File]::WriteAllText((Join-Path $DiamondDir "a.nura"), @(
        "import `"shared.nura`"",
        "fn from_a(x: i32) -> SharedBox { return SharedBox { v: shared_add(x, 10) } }",
        ""
    ) -join "`n", $Utf8NoBom)
    [System.IO.File]::WriteAllText((Join-Path $DiamondDir "b.nura"), @(
        "import `"shared.nura`"",
        "fn from_b(x: i32) -> i32 { return shared_add(x, 20) }",
        ""
    ) -join "`n", $Utf8NoBom)
    $DiamondMain = Join-Path $DiamondDir "main.nura"
    [System.IO.File]::WriteAllText($DiamondMain, @(
        "import `"a.nura`"",
        "import `"b.nura`"",
        "fn main() -> i32 {",
        "    let bx = from_a(5)",
        "    let bv = from_b(5)",
        "    print_i32(shared_add(bx.v, bv))",
        "    println_str(`"`")",
        "    return 0",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    $diamondRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$DiamondMain")
    Assert-ExactStdout -Label "reg diamond import deduplication" -Result $diamondRes -ExpectedLines @("40") -RequireEmptyStderr $true

    # 5. Runtime bounds-check trap
    $BoundsTrapFile = Join-Path $TmpDir "reg_bounds_trap.nura"
    [System.IO.File]::WriteAllText($BoundsTrapFile, @(
        "fn main() -> i32 {",
        "    let arr: [3]i32 = [1, 2, 3]",
        "    let sl: []i32 = arr[0..2]",
        "    let idx: i32 = 2",
        "    print_i32(sl[idx])",
        "    return 0",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    $boundsExe = Join-Path $TmpDir "reg_bounds_trap.exe"
    $boundsBuild = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("build", "$BoundsTrapFile", "-o", "$boundsExe")
    if ($boundsBuild.ExitCode -ne 0) {
        throw "[reg runtime bounds trap build] Expected exit 0, got $($boundsBuild.ExitCode). Stderr: $($boundsBuild.Stderr)"
    }
    $boundsExec = Invoke-CapturedProcess -FilePath "$boundsExe" -WorkingDirectory "$TmpDir"
    if ($boundsExec.ExitCode -eq 0) {
        throw "[reg runtime bounds trap] Expected non-zero exit code on out-of-bounds slice index."
    }
    if ($boundsExec.Stderr -notlike "*out of bounds*") {
        throw "[reg runtime bounds trap] Expected bounds error on stderr, got:`n$($boundsExec.Stderr)"
    }
    Write-Host "[PASS] reg runtime bounds-check trap"

    # 6. nurac run non-zero child exit code forwarding
    $ExitCodeFile = Join-Path $TmpDir "reg_exit_code.nura"
    [System.IO.File]::WriteAllText($ExitCodeFile, @(
        "fn main() -> i32 {",
        "    return 42",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    $exitRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$ExitCodeFile")
    if ($exitRes.ExitCode -ne 42) {
        throw "[reg nurac run exit code forwarding] Expected exit 42, got $($exitRes.ExitCode). Stderr: $($exitRes.Stderr)"
    }
    Write-Host "[PASS] reg nurac run non-zero exit code forwarding"

    # 7. Positive regressions: trigraph string, read-only pointer helper, expanded stdlib extern fn
    $InteropPosFile = Join-Path $TmpDir "reg_interop_pos.nura"
    $InteropPosSrc = @(
        "extern fn getenv(name: *u8) -> *u8",
        "",
        "struct Box {",
        "    v: i32",
        "}",
        "",
        "fn cmp_boxes(a: *Box, b: *Box) -> bool {",
        "    return (*a).v == (*b).v",
        "}",
        "",
        "fn main() -> i32 {",
        "    let tri: str = `"??!??=`"",
        "    let tri_ok: bool = str_len(tri) == 6 && tri == `"??!??=`"",
        "",
        "    var outer_box = Box { v: 77 }",
        "    var cmp_ok: bool = false",
        "    var env_checked: bool = false",
        "",
        "    arena mem {",
        "        let inner_box = Box { v: 77 }",
        "        cmp_ok = cmp_boxes(&outer_box, &inner_box)",
        "        let ev = getenv(str_cstr(&mem, `"NURA_TEST_UNSET_ENV_VAR`"))",
        "        env_checked = (ev == null) || (ev != null)",
        "    }",
        "",
        "    print_bool(tri_ok)",
        "    println_str(`"`")",
        "    print_bool(cmp_ok)",
        "    println_str(`"`")",
        "    print_bool(env_checked)",
        "    println_str(`"`")",
        "    return 0",
        "}",
        ""
    ) -join "`n"
    [System.IO.File]::WriteAllText($InteropPosFile, $InteropPosSrc, $Utf8NoBom)

    $interopPosC = Join-Path $TmpDir "reg_interop_pos.c"
    $interopEmitRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("emit", "$InteropPosFile", "-o", "$interopPosC")
    if ($interopEmitRes.ExitCode -ne 0) {
        throw "[reg interop positive emit] Expected exit 0, got $($interopEmitRes.ExitCode). Stderr: $($interopEmitRes.Stderr)"
    }
    $interopObjDir = Join-Path $TmpDir "interop_pos_obj"
    New-Item -ItemType Directory -Path "$interopObjDir" | Out-Null
    $interopExe = Join-Path $TmpDir "reg_interop_pos.exe"
    Invoke-StrictCCompile -Label "strict C compile reg_interop_pos" -InputCFiles @("$interopPosC") -OutputExePath "$interopExe" -ObjDir "$interopObjDir"
    $interopExecRes = Invoke-CapturedProcess -FilePath "$interopExe" -WorkingDirectory "$TmpDir"
    Assert-ExactStdout -Label "reg trigraph/readonly-ptr/getenv (strict C)" -Result $interopExecRes -ExpectedLines @("true", "true", "true") -RequireEmptyStderr $true
    $interopRunRes = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments @("run", "$InteropPosFile")
    Assert-ExactStdout -Label "reg trigraph/readonly-ptr/getenv (nurac run)" -Result $interopRunRes -ExpectedLines @("true", "true", "true") -RequireEmptyStderr $true

    Write-Host "==> Running compiler negative compile-time diagnostic suite"

    $Neg1 = Join-Path $TmpDir "neg_type_mismatch.nura"
    [System.IO.File]::WriteAllText($Neg1, "fn main() -> void {`n    let x: i32 = `"oops`"`n}`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag type mismatch" -Subcommand "check" -InputFile "$Neg1" -ExpectedErrorText "type mismatch"

    $Neg2 = Join-Path $TmpDir "neg_immutable_let.nura"
    [System.IO.File]::WriteAllText($Neg2, "fn main() -> void {`n    let x = 1`n    x = 2`n}`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag immutable let mutation" -Subcommand "check" -InputFile "$Neg2" -ExpectedErrorText "cannot assign to immutable binding 'x'"

    $Neg3a = Join-Path $TmpDir "neg_unknown_ident.nura"
    [System.IO.File]::WriteAllText($Neg3a, "fn main() -> void {`n    let x = missing_name`n}`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag unknown identifier" -Subcommand "check" -InputFile "$Neg3a" -ExpectedErrorText "unknown identifier 'missing_name'"

    $Neg3b = Join-Path $TmpDir "neg_unknown_field.nura"
    [System.IO.File]::WriteAllText($Neg3b, "struct Pt { x: i32 }`nfn main() -> void {`n    let p = Pt { x: 1 }`n    let y = p.nope`n}`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag unknown struct field" -Subcommand "check" -InputFile "$Neg3b" -ExpectedErrorText "has no field 'nope'"

    $Neg4 = Join-Path $TmpDir "neg_missing_return.nura"
    [System.IO.File]::WriteAllText($Neg4, "fn f(b: bool) -> i32 {`n    if b {`n        return 1`n    }`n}`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag missing return in non-void fn" -Subcommand "check" -InputFile "$Neg4" -ExpectedErrorText "may not return a value on all paths"

    $Neg5 = Join-Path $TmpDir "neg_break_outside_loop.nura"
    [System.IO.File]::WriteAllText($Neg5, "fn main() -> void {`n    break`n}`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag break outside loop" -Subcommand "check" -InputFile "$Neg5" -ExpectedErrorText "'break' used outside of a loop"

    $Neg6 = Join-Path $TmpDir "neg_arena_escape_return.nura"
    [System.IO.File]::WriteAllText($Neg6, "fn leak() -> *u8 {`n    arena mem {`n        return arena_alloc(&mem, 16)`n    }`n}`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag arena escape return" -Subcommand "check" -InputFile "$Neg6" -ExpectedErrorText "cannot return pointer/slice referencing scoped arena or local variable"

    $Neg7 = Join-Path $TmpDir "neg_arena_escape_outer_var.nura"
    [System.IO.File]::WriteAllText($Neg7, "fn main() -> void {`n    var p: *u8 = null`n    arena mem {`n        p = arena_alloc(&mem, 16)`n    }`n}`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag arena escape outer var" -Subcommand "check" -InputFile "$Neg7" -ExpectedErrorText "cannot escape into outer scope"

    $CycA = Join-Path $TmpDir "cyc_a.nura"
    $CycB = Join-Path $TmpDir "cyc_b.nura"
    [System.IO.File]::WriteAllText($CycA, "import `"cyc_b.nura`"`nfn a() -> void {}`n", $Utf8NoBom)
    [System.IO.File]::WriteAllText($CycB, "import `"cyc_a.nura`"`nfn b() -> void {}`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag circular import" -Subcommand "check" -InputFile "$CycA" -ExpectedErrorText "circular import detected"

    $NegNull = Join-Path $TmpDir "neg_bare_null.nura"
    [System.IO.File]::WriteAllText($NegNull, "fn main() -> void {`n    let p = null`n}`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag bare null without type" -Subcommand "check" -InputFile "$NegNull" -ExpectedErrorText "cannot infer pointer type for 'null'"

    $NegExternArena = Join-Path $TmpDir "neg_extern_arena.nura"
    [System.IO.File]::WriteAllText($NegExternArena, "extern fn bad_ext(a: Arena) -> void`nfn main() -> void {}`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag extern fn Arena by value" -Subcommand "check" -InputFile "$NegExternArena" -ExpectedErrorText "cannot pass or return 'Arena' by value in extern fn"

    $NegIndirectAlias = Join-Path $TmpDir "neg_indirect_alias_escape.nura"
    [System.IO.File]::WriteAllText($NegIndirectAlias, @(
        "struct Box { p: *u8 }",
        "fn main() -> void {",
        "    var outer_ptr: *u8 = null",
        "    arena m {",
        "        var box = Box { p: null }",
        "        let bp = &box",
        "        bp.p = arena_alloc(&m, 16)",
        "        outer_ptr = box.p",
        "    }",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag indirect alias escape" -Subcommand "check" -InputFile "$NegIndirectAlias" -ExpectedErrorText "cannot escape into outer scope"

    $NegHelperAlias = Join-Path $TmpDir "neg_helper_alias_escape.nura"
    [System.IO.File]::WriteAllText($NegHelperAlias, @(
        "struct Box { p: *u8 }",
        "fn set_box(b: *Box, p: *u8) -> void {",
        "    b.p = p",
        "}",
        "fn main() -> void {",
        "    var outer_box = Box { p: null }",
        "    arena m {",
        "        set_box(&outer_box, arena_alloc(&m, 16))",
        "    }",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag helper fn alias escape" -Subcommand "check" -InputFile "$NegHelperAlias" -ExpectedErrorText "cannot escape into outer scope"

    $NegRvalueSlice = Join-Path $TmpDir "neg_rvalue_array_slice_return.nura"
    [System.IO.File]::WriteAllText($NegRvalueSlice, @(
        "fn make_arr() -> [3]i32 {",
        "    return [10, 20, 30]",
        "}",
        "fn bad() -> []i32 {",
        "    return make_arr()[0..2]",
        "}",
        "fn main() -> void {}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag rvalue [N]T slice return" -Subcommand "check" -InputFile "$NegRvalueSlice" -ExpectedErrorText "cannot return pointer/slice referencing scoped arena or local variable"

    $NegCallRetAlias = Join-Path $TmpDir "neg_call_ret_alias_escape.nura"
    [System.IO.File]::WriteAllText($NegCallRetAlias, @(
        "struct Box { p: *u8 }",
        "fn id_box(b: *Box) -> *Box {",
        "    return b",
        "}",
        "fn main() -> void {",
        "    var outer_ptr: *u8 = null",
        "    arena m {",
        "        var box = Box { p: null }",
        "        id_box(&box).p = arena_alloc(&m, 16)",
        "        outer_ptr = box.p",
        "    }",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag call-return alias escape" -Subcommand "check" -InputFile "$NegCallRetAlias" -ExpectedErrorText "cannot escape into outer scope"

    $NegStructWrapAlias = Join-Path $TmpDir "neg_struct_wrap_alias_escape.nura"
    [System.IO.File]::WriteAllText($NegStructWrapAlias, @(
        "struct Box { p: *u8 }",
        "struct PtrWrap { bp: *Box }",
        "fn main() -> void {",
        "    var outer_ptr: *u8 = null",
        "    arena m {",
        "        var box = Box { p: null }",
        "        let pw = PtrWrap { bp: &box }",
        "        pw.bp.p = arena_alloc(&m, 16)",
        "        outer_ptr = box.p",
        "    }",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag struct-field alias escape" -Subcommand "check" -InputFile "$NegStructWrapAlias" -ExpectedErrorText "cannot escape into outer scope"

    $NegCompoundPairEscape = Join-Path $TmpDir "neg_compound_pair_escape.nura"
    [System.IO.File]::WriteAllText($NegCompoundPairEscape, @(
        "struct Box { p: *u8 }",
        "struct Pair { dst: *Box, a: *Arena }",
        "fn sneaky(pair: Pair) -> void {",
        "    pair.dst.p = arena_alloc(pair.a, 16)",
        "}",
        "fn main() -> void {",
        "    var outer_box = Box { p: null }",
        "    arena m {",
        "        sneaky(Pair { dst: &outer_box, a: &m })",
        "    }",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag compound struct pair arena escape" -Subcommand "check" -InputFile "$NegCompoundPairEscape" -ExpectedErrorText "cannot escape into outer scope"

    $NegMixedDepthArrayEscape = Join-Path $TmpDir "neg_mixed_depth_array_escape.nura"
    [System.IO.File]::WriteAllText($NegMixedDepthArrayEscape, @(
        "struct Box { p: *u8 }",
        "fn main() -> void {",
        "    var outer_box = Box { p: null }",
        "    arena m {",
        "        var inner_box = Box { p: arena_alloc(&m, 16) }",
        "        let boxes: [2]*Box = [&outer_box, &inner_box]",
        "        boxes[0].p = boxes[1].p",
        "    }",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag mixed-depth [2]*Box array element escape" -Subcommand "check" -InputFile "$NegMixedDepthArrayEscape" -ExpectedErrorText "cannot escape into outer scope"

    $NegCondReassignWrapEscape = Join-Path $TmpDir "neg_cond_reassign_wrap_escape.nura"
    [System.IO.File]::WriteAllText($NegCondReassignWrapEscape, @(
        "struct Box { p: *u8 }",
        "struct Wrap { bp: *Box }",
        "fn main() -> void {",
        "    var outer_box = Box { p: null }",
        "    arena m {",
        "        var inner_box = Box { p: null }",
        "        var w = Wrap { bp: &inner_box }",
        "        if true {",
        "            w = Wrap { bp: &outer_box }",
        "        }",
        "        w.bp.p = arena_alloc(&m, 16)",
        "    }",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag conditional reassignment pointer-containing struct escape" -Subcommand "check" -InputFile "$NegCondReassignWrapEscape" -ExpectedErrorText "cannot escape into outer scope"

    $NegBadStdlibExtern = Join-Path $TmpDir "neg_bad_stdlib_extern.nura"
    [System.IO.File]::WriteAllText($NegBadStdlibExtern, @(
        "extern fn puts(x: i32) -> i32",
        "fn main() -> void {}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag incompatible stdlib extern fn signature" -Subcommand "check" -InputFile "$NegBadStdlibExtern" -ExpectedErrorText "incompatible with C standard library signature"

    $NegSlicePairEscape = Join-Path $TmpDir "neg_slice_pair_escape.nura"
    [System.IO.File]::WriteAllText($NegSlicePairEscape, @(
        "struct Box { p: *u8 }",
        "struct Pair { dst: *Box, a: *Arena }",
        "fn sneaky_sl(ps: []Pair) -> void {",
        "    ps[0].dst.p = arena_alloc(ps[0].a, 16)",
        "}",
        "fn main() -> void {",
        "    var outer_box = Box { p: null }",
        "    arena m {",
        "        let pairs: [1]Pair = [Pair { dst: &outer_box, a: &m }]",
        "        sneaky_sl(pairs[0..1])",
        "    }",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag slice of Pair array arena escape" -Subcommand "check" -InputFile "$NegSlicePairEscape" -ExpectedErrorText "cannot escape into outer scope"

    $NegSliceBoxPtrEscape = Join-Path $TmpDir "neg_slice_box_ptr_escape.nura"
    [System.IO.File]::WriteAllText($NegSliceBoxPtrEscape, @(
        "struct Box { p: *u8 }",
        "fn sneaky_bs(bs: []*Box, a: *Arena) -> void {",
        "    bs[0].p = arena_alloc(a, 16)",
        "}",
        "fn main() -> void {",
        "    var outer_box = Box { p: null }",
        "    arena m {",
        "        let s: [1]*Box = [&outer_box]",
        "        let sl = s[0..1]",
        "        sneaky_bs(sl, &m)",
        "    }",
        "}",
        ""
    ) -join "`n", $Utf8NoBom)
    Assert-NegativeDiagnostic -Label "diag slice of *Box array alias escape" -Subcommand "check" -InputFile "$NegSliceBoxPtrEscape" -ExpectedErrorText "cannot escape into outer scope"
} finally {
    if (Test-Path -LiteralPath "$TmpDir") {
        Remove-Item -LiteralPath "$TmpDir" -Recurse -Force -ErrorAction SilentlyContinue
    }
}

Write-Host "All compiler tests passed."
