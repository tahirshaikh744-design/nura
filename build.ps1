# Cross-platform build, test, and release packaging script for Nura (Windows PowerShell)
[CmdletBinding()]
param(
    [switch]$Release,
    [switch]$Test,
    [switch]$Package,
    [switch]$Help
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if ($Help) {
    Write-Host @"
Nura Build Script (Windows PowerShell)

Usage:
  powershell -ExecutionPolicy Bypass -File "build.ps1" [-Release] [-Test] [-Package] [-Help]

Flags:
  (default)   Build build\nurac.exe from all 10 compiler\*.c files (warnings as errors)
  -Release    Build optimized build\nurac.exe (-O2 or /O2)
  -Test       Run all test suites (frontend, compiler, stdlib, tooling) and repo-wide 'nurac fmt --check'
  -Package    Build optimized build\nurac.exe and package build\dist\nura-0.1.0-alpha-windows-x64.zip
  -Help       Show this help message
"@
    exit 0
}

$RootDir = $PSScriptRoot
$CompilerDir = Join-Path $RootDir "compiler"
$BuildDir = Join-Path $RootDir "build"
$ExePath = Join-Path $BuildDir "nurac.exe"
$Version = "0.1.0-alpha"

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

function Find-CompilerToolchain {
    foreach ($candidate in @("clang", "gcc", "cc")) {
        $cmd = Get-Command $candidate -ErrorAction SilentlyContinue
        if ($null -ne $cmd) {
            return [PSCustomObject]@{
                Kind     = "c99"
                Compiler = $cmd.Source
                VcVars64 = ""
            }
        }
    }

    $clCmd = Get-Command "cl.exe" -ErrorAction SilentlyContinue
    if ($null -ne $clCmd) {
        return [PSCustomObject]@{
            Kind     = "msvc_direct"
            Compiler = $clCmd.Source
            VcVars64 = ""
        }
    }

    $vsWhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path -LiteralPath "$vsWhere")) {
        throw "No C compiler (clang/gcc/cc/cl.exe) on PATH and vswhere.exe not found at: $vsWhere"
    }

    $vsInstall = (& "$vsWhere" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1)
    if ([string]::IsNullOrWhiteSpace($vsInstall)) {
        throw "MSVC Build Tools not found via vswhere.exe."
    }
    $vsInstall = $vsInstall.Trim()
    $vcVars64 = Join-Path $vsInstall "VC\Auxiliary\Build\vcvars64.bat"
    if (-not (Test-Path -LiteralPath "$vcVars64")) {
        throw "vcvars64.bat not found at: $vcVars64"
    }

    return [PSCustomObject]@{
        Kind     = "msvc_vcvars"
        Compiler = ""
        VcVars64 = "$vcVars64"
    }
}

function Build-Nurac {
    param([Parameter(Mandatory = $true)][bool]$Optimized)

    if (-not (Test-Path -LiteralPath "$BuildDir")) {
        New-Item -ItemType Directory -Path "$BuildDir" | Out-Null
    }

    $tc = Find-CompilerToolchain
    $modeLabel = if ($Optimized) { "release" } else { "debug" }
    Write-Host "==> Building nurac.exe ($modeLabel)"

    $objDir = Join-Path $BuildDir "obj_build"
    if (-not (Test-Path -LiteralPath "$objDir")) {
        New-Item -ItemType Directory -Path "$objDir" | Out-Null
    }

    try {
        if ($tc.Kind -eq "c99") {
            Write-Host "Using C99 compiler: $($tc.Compiler)"
            $compileArgs = @("-std=c99", "-Wall", "-Wextra", "-Werror", "-pedantic", "-Wvla")
            if ($Optimized) {
                $compileArgs += "-O2"
            }
            $compileArgs += @("-o", "$ExePath")
            $compileArgs += $SourceFiles
            $res = Invoke-CapturedProcess -FilePath "$($tc.Compiler)" -Arguments $compileArgs
            if ($res.ExitCode -ne 0) {
                throw "C99 compilation failed (exit $($res.ExitCode)):`n$($res.Stdout)`n$($res.Stderr)"
            }
            if (-not [string]::IsNullOrWhiteSpace($res.Stdout) -or -not [string]::IsNullOrWhiteSpace($res.Stderr)) {
                throw "Expected zero compiler warnings/output, got:`n$($res.Stdout)`n$($res.Stderr)"
            }
        } else {
            $objDirForward = ($objDir -replace '\\', '/').TrimEnd('/') + '/'
            $quotedInputs = ($SourceFiles | ForEach-Object { "`"$_`"" }) -join " "
            $optFlag = if ($Optimized) { "/O2 " } else { "" }
            $batPath = Join-Path $objDir "build_nurac_tmp.bat"

            if ($tc.Kind -eq "msvc_vcvars") {
                Write-Host "Using MSVC via: $($tc.VcVars64)"
                $batLines = @(
                    "@echo off",
                    "call `"$($tc.VcVars64)`" >nul || exit /b 1",
                    "cl.exe /nologo /TC /std:c11 /W4 /WX /D_CRT_SECURE_NO_WARNINGS $optFlag/Fo:`"$objDirForward`" /Fe:`"$ExePath`" $quotedInputs"
                )
            } else {
                Write-Host "Using MSVC cl.exe: $($tc.Compiler)"
                $batLines = @(
                    "@echo off",
                    "`"$($tc.Compiler)`" /nologo /TC /std:c11 /W4 /WX /D_CRT_SECURE_NO_WARNINGS $optFlag/Fo:`"$objDirForward`" /Fe:`"$ExePath`" $quotedInputs"
                )
            }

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
                throw "MSVC compilation failed (exit $($proc.ExitCode)):`n$batStdout`n$batStderr"
            }
            if (-not [string]::IsNullOrWhiteSpace($batStderr)) {
                throw "Expected zero MSVC stderr warnings, got:`n$batStderr"
            }
        }
    } finally {
        if (Test-Path -LiteralPath "$objDir") {
            Remove-Item -LiteralPath "$objDir" -Recurse -Force -ErrorAction SilentlyContinue
        }
    }

    if (-not (Test-Path -LiteralPath "$ExePath")) {
        throw "Expected compiler binary was not produced: $ExePath"
    }
    Write-Host "[OK] Built $ExePath"
}

function Invoke-TestSuiteScript {
    param([Parameter(Mandatory = $true)][string]$ScriptRelativePath)
    $scriptPath = Join-Path $RootDir $ScriptRelativePath
    if (-not (Test-Path -LiteralPath "$scriptPath")) {
        throw "Missing test script: $scriptPath"
    }
    Write-Host "==> Running $ScriptRelativePath"
    & powershell -NoProfile -ExecutionPolicy Bypass -File "$scriptPath"
    if ($LASTEXITCODE -ne 0) {
        throw "Test script failed with exit code ${LASTEXITCODE}: $ScriptRelativePath"
    }
}

function Invoke-RepoFormatCheck {
    Write-Host "==> Running repo-wide 'nurac fmt --check'"
    $nuraFiles = @()
    foreach ($dirName in @("std", "examples", "tests\std", "benchmarks")) {
        $dirPath = Join-Path $RootDir $dirName
        if (Test-Path -LiteralPath "$dirPath") {
            $found = @(Get-ChildItem -LiteralPath "$dirPath" -Filter "*.nura" -File | Sort-Object Name)
            foreach ($f in $found) {
                $nuraFiles += "$($f.FullName)"
            }
        }
    }
    if ($nuraFiles.Count -eq 0) {
        throw "No .nura files found to format-check."
    }

    $fmtArgs = @("fmt", "--check") + $nuraFiles
    $res = Invoke-CapturedProcess -FilePath "$ExePath" -Arguments $fmtArgs
    if ($res.ExitCode -ne 0) {
        throw "Repo-wide 'nurac fmt --check' failed (exit $($res.ExitCode)):`n$($res.Stdout)`n$($res.Stderr)"
    }
    Write-Host "[PASS] Repo-wide nurac fmt --check ($($nuraFiles.Count) files)"
}

function Invoke-PackageRelease {
    $distDir = Join-Path $BuildDir "dist"
    $stageRoot = Join-Path $distDir "stage"
    $archiveBase = "nura-$Version-windows-x64"
    $stageDir = Join-Path $stageRoot $archiveBase
    $zipPath = Join-Path $distDir "$archiveBase.zip"

    Write-Host "==> Packaging release archive: $zipPath"
    if (-not (Test-Path -LiteralPath "$distDir")) {
        New-Item -ItemType Directory -Path "$distDir" | Out-Null
    }
    if (Test-Path -LiteralPath "$stageRoot") {
        Remove-Item -LiteralPath "$stageRoot" -Recurse -Force
    }
    if (Test-Path -LiteralPath "$zipPath") {
        Remove-Item -LiteralPath "$zipPath" -Force
    }

    try {
        $stageBin = Join-Path $stageDir "bin"
        $stageStd = Join-Path $stageDir "std"
        $stageExamples = Join-Path $stageDir "examples"
        $stageDocs = Join-Path $stageDir "docs"

        New-Item -ItemType Directory -Path "$stageBin" -Force | Out-Null
        New-Item -ItemType Directory -Path "$stageStd" -Force | Out-Null
        New-Item -ItemType Directory -Path "$stageExamples" -Force | Out-Null
        New-Item -ItemType Directory -Path "$stageDocs" -Force | Out-Null

        Copy-Item -LiteralPath "$ExePath" -Destination (Join-Path $stageBin "nurac.exe") -Force

        $stdFiles = @(Get-ChildItem -LiteralPath (Join-Path $RootDir "std") -Filter "*.nura" -File)
        foreach ($f in $stdFiles) {
            Copy-Item -LiteralPath "$($f.FullName)" -Destination (Join-Path $stageStd $f.Name) -Force
        }

        $exampleFiles = @(Get-ChildItem -LiteralPath (Join-Path $RootDir "examples") -Filter "*.nura" -File)
        foreach ($f in $exampleFiles) {
            Copy-Item -LiteralPath "$($f.FullName)" -Destination (Join-Path $stageExamples $f.Name) -Force
        }

        $specSrc = Join-Path $RootDir "docs\spec.md"
        Copy-Item -LiteralPath "$specSrc" -Destination (Join-Path $stageDocs "spec.md") -Force

        foreach ($rootDoc in @("README.md", "CHANGELOG.md", "LICENSE-MIT", "LICENSE-APACHE")) {
            $docSrc = Join-Path $RootDir $rootDoc
            if (-not (Test-Path -LiteralPath "$docSrc")) {
                throw "Missing required release file: $docSrc"
            }
            Copy-Item -LiteralPath "$docSrc" -Destination (Join-Path $stageDir $rootDoc) -Force
        }

        Compress-Archive -Path "$stageDir\*" -DestinationPath "$zipPath" -Force

        if (-not (Test-Path -LiteralPath "$zipPath")) {
            throw "Failed to create release archive: $zipPath"
        }

        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $zip = [System.IO.Compression.ZipFile]::OpenRead("$zipPath")
        try {
            $entryNames = @()
            foreach ($entry in $zip.Entries) {
                $entryNames += ($entry.FullName -replace '\\', '/')
            }
        } finally {
            $zip.Dispose()
        }

        foreach ($requiredEntry in @("bin/nurac.exe", "std/map.nura", "docs/spec.md", "README.md", "CHANGELOG.md", "LICENSE-MIT", "LICENSE-APACHE")) {
            if ($entryNames -notcontains $requiredEntry) {
                throw "Release archive missing required root-relative entry '$requiredEntry'. Found: $($entryNames -join ', ')"
            }
        }

        Write-Host "[PASS] Verified release archive entries in $zipPath ($($entryNames.Count) entries)"
    } finally {
        if (Test-Path -LiteralPath "$stageRoot") {
            Remove-Item -LiteralPath "$stageRoot" -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

$needOptimized = ($Release -or $Package)
Build-Nurac -Optimized $needOptimized

if ($Test) {
    Invoke-TestSuiteScript -ScriptRelativePath "tests\test_frontend.ps1"
    Invoke-TestSuiteScript -ScriptRelativePath "tests\test_compiler.ps1"
    Invoke-TestSuiteScript -ScriptRelativePath "tests\test_stdlib.ps1"
    Invoke-TestSuiteScript -ScriptRelativePath "tests\test_tooling.ps1"
    Invoke-RepoFormatCheck
}

if ($Package) {
    Build-Nurac -Optimized $true
    Invoke-PackageRelease
}
