# Nura v0.1.0-alpha Honest, Reproducible Benchmark Runner (Windows PowerShell)
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$BenchDir = $PSScriptRoot
$RootDir = Split-Path -Parent $BenchDir
$CompilerDir = Join-Path $RootDir "compiler"
$BuildDir = Join-Path $RootDir "build"
$BenchBuildDir = Join-Path $BuildDir "bench"
$NuracExe = Join-Path $BuildDir "nurac.exe"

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

function Invoke-TimedProcess {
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

    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    [void]$proc.Start()
    $stdoutTask = $proc.StandardOutput.ReadToEndAsync()
    $stderrTask = $proc.StandardError.ReadToEndAsync()
    $proc.WaitForExit()
    $sw.Stop()

    return [PSCustomObject]@{
        ExitCode  = $proc.ExitCode
        Stdout    = $stdoutTask.Result
        Stderr    = $stderrTask.Result
        ElapsedMs = $sw.Elapsed.TotalMilliseconds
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

function Invoke-ReleaseCCompile {
    param(
        [Parameter(Mandatory = $true)][string]$Label,
        [Parameter(Mandatory = $true)][string[]]$InputCFiles,
        [Parameter(Mandatory = $true)][string]$OutputExePath,
        [Parameter(Mandatory = $true)][string]$ObjDir
    )

    if ($ToolchainKind -eq "c99") {
        $compileArgs = @("-O2", "-std=c99", "-Wall", "-Wextra", "-Werror", "-pedantic", "-Wvla", "-o", "$OutputExePath") + $InputCFiles
        $res = Invoke-TimedProcess -FilePath "$CCompiler" -Arguments $compileArgs
        if ($res.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($res.Stdout) -or -not [string]::IsNullOrWhiteSpace($res.Stderr)) {
            throw "[$Label] C99 release compilation failed (exit $($res.ExitCode)):`n$($res.Stdout)`n$($res.Stderr)"
        }
        return
    }

    $objDirForward = ($ObjDir -replace '\\', '/').TrimEnd('/') + '/'
    $quotedInputs = ($InputCFiles | ForEach-Object { "`"$_`"" }) -join " "
    $batPath = Join-Path $ObjDir "bench_cc_tmp.bat"
    if ($ToolchainKind -eq "msvc_vcvars") {
        $batLines = @(
            "@echo off",
            "call `"$VcVars64`" >nul || exit /b 1",
            "cl.exe /nologo /TC /std:c11 /W4 /WX /O2 /D_CRT_SECURE_NO_WARNINGS /Fo:`"$objDirForward`" /Fe:`"$OutputExePath`" $quotedInputs"
        )
    } else {
        $batLines = @(
            "@echo off",
            "`"$CCompiler`" /nologo /TC /std:c11 /W4 /WX /O2 /D_CRT_SECURE_NO_WARNINGS /Fo:`"$objDirForward`" /Fe:`"$OutputExePath`" $quotedInputs"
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

        if ($proc.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($batStderr)) {
            throw "[$Label] MSVC release compilation failed (exit $($proc.ExitCode)):`n$batStdout`n$batStderr"
        }
    } finally {
        if (Test-Path -LiteralPath "$batPath") {
            Remove-Item -LiteralPath "$batPath" -Force -ErrorAction SilentlyContinue
        }
    }
}

function Measure-Benchmark {
    param(
        [Parameter(Mandatory = $true)][string]$Label,
        [Parameter(Mandatory = $true)][string]$ExePath,
        [Parameter(Mandatory = $false)][string[]]$ExeArgs = @(),
        [Parameter(Mandatory = $true)][string]$BinarySizeKb
    )

    $warmup = Invoke-TimedProcess -FilePath "$ExePath" -Arguments $ExeArgs -WorkingDirectory "$RootDir"
    if ($warmup.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($warmup.Stderr)) {
        throw "[$Label] Warmup failed (exit $($warmup.ExitCode)):`n$($warmup.Stderr)"
    }
    $expectedNorm = ($warmup.Stdout -replace "`r`n", "`n").Trim()

    $times = New-Object System.Collections.Generic.List[double]
    for ($run = 1; $run -le 5; $run++) {
        $res = Invoke-TimedProcess -FilePath "$ExePath" -Arguments $ExeArgs -WorkingDirectory "$RootDir"
        if ($res.ExitCode -ne 0 -or -not [string]::IsNullOrWhiteSpace($res.Stderr)) {
            throw "[$Label] Run $run failed (exit $($res.ExitCode)):`n$($res.Stderr)"
        }
        $actualNorm = ($res.Stdout -replace "`r`n", "`n").Trim()
        if ($actualNorm -ne $expectedNorm) {
            throw "[$Label] Non-deterministic output on run $run.`nExpected:`n$expectedNorm`nActual:`n$actualNorm"
        }
        [void]$times.Add($res.ElapsedMs)
    }

    $sorted = @($times | Sort-Object)
    $medianMs = $sorted[2]

    return [PSCustomObject]@{
        Label        = $Label
        MedianMs     = $medianMs
        BinarySizeKb = $BinarySizeKb
        Output       = $expectedNorm
    }
}

if (-not (Test-Path -LiteralPath "$BuildDir")) {
    New-Item -ItemType Directory -Path "$BuildDir" | Out-Null
}
if (Test-Path -LiteralPath "$BenchBuildDir") {
    Remove-Item -LiteralPath "$BenchBuildDir" -Recurse -Force
}
New-Item -ItemType Directory -Path "$BenchBuildDir" | Out-Null

try {
    if (-not (Test-Path -LiteralPath "$NuracExe")) {
        Write-Host "==> Building nurac.exe (release)"
        $SourceNames = @("diag.c", "lexer.c", "parser.c", "ast_print.c", "loader.c", "sema.c", "codegen_c.c", "driver.c", "fmt.c", "main.c")
        $SourceFiles = @()
        foreach ($name in $SourceNames) {
            $p = Join-Path $CompilerDir $name
            if (Test-Path -LiteralPath "$p") {
                $SourceFiles += "$p"
            }
        }
        $nuracObjDir = Join-Path $BenchBuildDir "nurac_obj"
        New-Item -ItemType Directory -Path "$nuracObjDir" | Out-Null
        Invoke-ReleaseCCompile -Label "build nurac" -InputCFiles $SourceFiles -OutputExePath "$NuracExe" -ObjDir "$nuracObjDir"
    }

    $ArenaTreeNura = Join-Path $BenchDir "arena_tree.nura"
    $ArenaTreeC = Join-Path $BenchDir "arena_tree.c"
    $MapBenchNura = Join-Path $BenchDir "map_bench.nura"
    $MapBenchC = Join-Path $BenchDir "map_bench.c"

    $ArenaTreeNuraExe = Join-Path $BenchBuildDir "arena_tree_nura.exe"
    $ArenaTreeCExe = Join-Path $BenchBuildDir "arena_tree_c.exe"
    $MapBenchNuraExe = Join-Path $BenchBuildDir "map_bench_nura.exe"
    $MapBenchCExe = Join-Path $BenchBuildDir "map_bench_c.exe"

    Write-Host "==> Compiling benchmarks (--release / -O2)"
    $nuraBuild1 = Invoke-TimedProcess -FilePath "$NuracExe" -Arguments @("build", "$ArenaTreeNura", "-o", "$ArenaTreeNuraExe", "--release") -WorkingDirectory "$RootDir"
    if ($nuraBuild1.ExitCode -ne 0) {
        throw "nurac build --release arena_tree.nura failed (exit $($nuraBuild1.ExitCode)):`n$($nuraBuild1.Stdout)`n$($nuraBuild1.Stderr)"
    }

    $nuraBuild2 = Invoke-TimedProcess -FilePath "$NuracExe" -Arguments @("build", "$MapBenchNura", "-o", "$MapBenchNuraExe", "--release") -WorkingDirectory "$RootDir"
    if ($nuraBuild2.ExitCode -ne 0) {
        throw "nurac build --release map_bench.nura failed (exit $($nuraBuild2.ExitCode)):`n$($nuraBuild2.Stdout)`n$($nuraBuild2.Stderr)"
    }

    $cObjDir = Join-Path $BenchBuildDir "c_obj"
    New-Item -ItemType Directory -Path "$cObjDir" | Out-Null
    Invoke-ReleaseCCompile -Label "compile arena_tree.c" -InputCFiles @("$ArenaTreeC") -OutputExePath "$ArenaTreeCExe" -ObjDir "$cObjDir"
    Invoke-ReleaseCCompile -Label "compile map_bench.c" -InputCFiles @("$MapBenchC") -OutputExePath "$MapBenchCExe" -ObjDir "$cObjDir"

    $szArenaNura = "{0:F1}" -f ((Get-Item -LiteralPath "$ArenaTreeNuraExe").Length / 1024.0)
    $szArenaC = "{0:F1}" -f ((Get-Item -LiteralPath "$ArenaTreeCExe").Length / 1024.0)
    $szMapNura = "{0:F1}" -f ((Get-Item -LiteralPath "$MapBenchNuraExe").Length / 1024.0)
    $szMapC = "{0:F1}" -f ((Get-Item -LiteralPath "$MapBenchCExe").Length / 1024.0)

    Write-Host "==> Running 1 warm-up + 5 timed runs per benchmark"
    $resArenaNura = Measure-Benchmark -Label "arena_tree (Nura)" -ExePath "$ArenaTreeNuraExe" -BinarySizeKb "$szArenaNura"
    $resArenaCMalloc = Measure-Benchmark -Label "arena_tree (C99 malloc/free)" -ExePath "$ArenaTreeCExe" -BinarySizeKb "$szArenaC"
    $resArenaCArena = Measure-Benchmark -Label "arena_tree (C99 arena)" -ExePath "$ArenaTreeCExe" -ExeArgs @("arena") -BinarySizeKb "$szArenaC"

    if ($resArenaNura.Output -ne $resArenaCMalloc.Output -or $resArenaNura.Output -ne $resArenaCArena.Output) {
        Write-Error ("Checksum mismatch in arena_tree:`nNura:`n{0}`nC99 malloc:`n{1}`nC99 arena:`n{2}" -f $resArenaNura.Output, $resArenaCMalloc.Output, $resArenaCArena.Output)
        exit 1
    }
    if ($resArenaNura.Output -notmatch 'checksum=\d+' -or $resArenaNura.Output -notmatch 'iterations=30') {
        Write-Error ("Unexpected arena_tree output format:`n{0}" -f $resArenaNura.Output)
        exit 1
    }

    $resMapNura = Measure-Benchmark -Label "map_bench (Nura)" -ExePath "$MapBenchNuraExe" -BinarySizeKb "$szMapNura"
    $resMapC = Measure-Benchmark -Label "map_bench (C99)" -ExePath "$MapBenchCExe" -BinarySizeKb "$szMapC"

    if ($resMapNura.Output -ne $resMapC.Output) {
        Write-Error ("Checksum mismatch in map_bench:`nNura:`n{0}`nC99:`n{1}" -f $resMapNura.Output, $resMapC.Output)
        exit 1
    }
    if ($resMapNura.Output -notmatch 'len=15000' -or $resMapNura.Output -notmatch 'checksum=\d+') {
        Write-Error ("Unexpected map_bench output format:`n{0}" -f $resMapNura.Output)
        exit 1
    }

    $arenaChecksum = ($resArenaNura.Output -split "`n" | Where-Object { $_ -like "checksum=*" }) -replace "checksum=", ""
    $mapChecksum = ($resMapNura.Output -split "`n" | Where-Object { $_ -like "checksum=*" }) -replace "checksum=", ""

    Write-Host ""
    Write-Host "| Benchmark | Implementation | Median Time (ms) | Binary Size (KB) | Checksum |"
    Write-Host "| :--- | :--- | ---: | ---: | :--- |"
    Write-Host ("| arena_tree | Nura (--release) | {0:F2} | {1} | {2} (PASS) |" -f $resArenaNura.MedianMs, $resArenaNura.BinarySizeKb, $arenaChecksum)
    Write-Host ("| arena_tree | C99 malloc/free (-O2) | {0:F2} | {1} | {2} (PASS) |" -f $resArenaCMalloc.MedianMs, $resArenaCMalloc.BinarySizeKb, $arenaChecksum)
    Write-Host ("| arena_tree | C99 arena (-O2) | {0:F2} | {1} | {2} (PASS) |" -f $resArenaCArena.MedianMs, $resArenaCArena.BinarySizeKb, $arenaChecksum)
    Write-Host ("| map_bench | Nura (--release) | {0:F2} | {1} | {2} (PASS) |" -f $resMapNura.MedianMs, $resMapNura.BinarySizeKb, $mapChecksum)
    Write-Host ("| map_bench | C99 (-O2) | {0:F2} | {1} | {2} (PASS) |" -f $resMapC.MedianMs, $resMapC.BinarySizeKb, $mapChecksum)
    Write-Host ""
    Write-Host "All benchmark checksums verified 100% identical."
} finally {
    if (Test-Path -LiteralPath "$BenchBuildDir") {
        Remove-Item -LiteralPath "$BenchBuildDir" -Recurse -Force -ErrorAction SilentlyContinue
    }
}
