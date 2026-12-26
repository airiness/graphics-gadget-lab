[CmdletBinding()]
param(
    [ValidateSet("Debug", "Develop", "Release")]
    [string]$Configuration = "Debug",

    [string[]]$Backend = @("vulkan"),

    [ValidateRange(5, 120)]
    [int]$SmokeTimeoutSeconds = 30,

    [switch]$RunSmoke
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

function Assert-Succeeded {
    param([string]$Operation)

    if ($LASTEXITCODE -ne 0) {
        throw "$Operation failed with exit code $LASTEXITCODE."
    }
}

function Remove-ContainedDirectory {
    param(
        [Parameter(Mandatory)] [string]$Path,
        [Parameter(Mandatory)] [string]$AllowedRoot
    )

    $fullPath = [System.IO.Path]::GetFullPath($Path).TrimEnd('\')
    $fullAllowedRoot = [System.IO.Path]::GetFullPath($AllowedRoot).TrimEnd('\')
    if (!$fullPath.StartsWith($fullAllowedRoot + '\', [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to remove path outside '$fullAllowedRoot': '$fullPath'."
    }
    if (Test-Path -LiteralPath $fullPath) {
        # Unlink reparse points before recursive cleanup so linked assets are preserved.
        if ((Get-Item -LiteralPath $fullPath -Force).Attributes -band
            [System.IO.FileAttributes]::ReparsePoint) {
            [System.IO.Directory]::Delete($fullPath)
            return
        }
        $pending = [System.Collections.Generic.Stack[string]]::new()
        $pending.Push($fullPath)
        while ($pending.Count -gt 0) {
            $directory = $pending.Pop()
            $item = Get-Item -LiteralPath $directory -Force
            if ($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
                [System.IO.Directory]::Delete($directory)
                continue
            }
            foreach ($child in Get-ChildItem -LiteralPath $directory -Force) {
                if ($child.PSIsContainer) {
                    $pending.Push($child.FullName)
                } elseif ($child.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
                    [System.IO.File]::Delete($child.FullName)
                }
            }
        }
        Remove-Item -LiteralPath $fullPath -Recurse -Force
    }
}

function Get-MSBuildPath {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
        $candidate = & $vswhere -latest -products '*' -version '[18.0,19.0)' `
            -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
            -find 'MSBuild\Current\Bin\amd64\MSBuild.exe'
        if ($candidate -and (Test-Path -LiteralPath $candidate -PathType Leaf)) {
            return $candidate
        }
    }
    throw "Visual Studio 2026 x64 MSBuild with the Desktop development with C++ workload was not found."
}

function Assert-ArtifactOnlyPackage {
    param(
        [Parameter(Mandatory)] [string]$PackageRoot,
        [Parameter(Mandatory)] [string]$IntermediateRoot,
        [Parameter(Mandatory)] [string]$TargetProfile
    )

    $requiredPaths = @(
        (Join-Path $PackageRoot "GraphicsGadgetLab.exe"),
        (Join-Path $PackageRoot "Assets\Models"),
        (Join-Path $PackageRoot "Assets\Textures"),
        (Join-Path $PackageRoot `
            "ShaderArtifacts\active\$TargetProfile\program-registry.ggsh.active")
    )
    foreach ($requiredPath in $requiredPaths) {
        if (!(Test-Path -LiteralPath $requiredPath)) {
            throw "Artifact-only package is missing '$requiredPath'."
        }
    }

    $forbiddenDirectories = @("Shaders", "ShaderCache", "ShaderToolchain", "Assets\Media")
    foreach ($directoryName in $forbiddenDirectories) {
        $candidate = Join-Path $PackageRoot $directoryName
        if (Test-Path -LiteralPath $candidate) {
            throw "Artifact-only package contains forbidden directory '$candidate'."
        }
    }

    $forbiddenFileNames = @(
        "dxcompiler.dll",
        "dxil.dll",
        "WinAppTests.exe",
        "GGLabTestCore.lib",
        "gglab-shaderc.exe",
        "ShaderToolchainCore.lib"
    )
    $forbiddenFiles = Get-ChildItem -LiteralPath $PackageRoot -Recurse -File | Where-Object {
        $_.Extension -in @(".hlsl", ".hlsli") -or $_.Name -in $forbiddenFileNames
    }
    if ($forbiddenFiles) {
        throw "Artifact-only package contains forbidden payload: $($forbiddenFiles.FullName -join ', ')."
    }

    $activeRoot = Join-Path $PackageRoot "ShaderArtifacts\active"
    $unexpectedActiveTargets = @(Get-ChildItem -LiteralPath $activeRoot -Directory | Where-Object {
        $_.Name -ne $TargetProfile
    })
    if ($unexpectedActiveTargets.Count -ne 0) {
        throw "Artifact-only package contains an active registry for another target: $($unexpectedActiveTargets.FullName -join ', ')."
    }

    $tlogRoot = Join-Path $IntermediateRoot "WinApp.tlog"
    foreach ($owner in @("WinApp", "WinAppHost")) {
        $ownerRoot = Join-Path $artifactOnlyRoot "Intermediate\$owner\x64\$Configuration\$owner.tlog"
        $compileCommand = Get-Content -LiteralPath (Join-Path $ownerRoot "CL.command.1.tlog") -Raw
        if ($compileCommand -match "Sources\\ShaderToolchain" -or
            $compileCommand -match "Microsoft\.Direct3D\.DXC" -or
            $compileCommand -match "(?:RenderingStartup|DevelopmentShaderBuildBridge|DevelopmentShaderBuildProcessClient)\.cpp") {
            throw "Artifact-only $owner compile command still consumes development shader compilation."
        }
    }
    $linkCommand = Get-Content -LiteralPath (Join-Path $tlogRoot "link.command.1.tlog") -Raw
    if ($linkCommand -match "ShaderToolchainCore\.lib" -or
        $linkCommand -match "dxcompiler\.lib") {
        throw "Artifact-only link command still consumes ShaderToolchainCore or DXC."
    }
}

function Invoke-PackageSmoke {
    param(
        [Parameter(Mandatory)] [string]$PackageRoot,
        [Parameter(Mandatory)] [string]$SelectedBackend,
        [Parameter(Mandatory)] [int]$TimeoutSeconds
    )

    $executable = Join-Path $PackageRoot "GraphicsGadgetLab.exe"
    $stdoutPath = Join-Path $PackageRoot "artifact-only-smoke.stdout.log"
    $stderrPath = Join-Path $PackageRoot "artifact-only-smoke.stderr.log"
    $arguments = @(
        "--lab", "gglab.lab.culling",
        "--no-devtools", "--hidden"
    )
    $process = Start-Process -FilePath $executable -WorkingDirectory $PackageRoot `
        -ArgumentList $arguments -RedirectStandardOutput $stdoutPath `
        -RedirectStandardError $stderrPath -WindowStyle Hidden -PassThru
    try {
        $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
        $succeeded = $false
        while ([DateTime]::UtcNow -lt $deadline) {
            if ($process.HasExited) {
                throw "Packaged runtime exited before the smoke contract completed (exit=$($process.ExitCode))."
            }
            $output = if (Test-Path -LiteralPath $stdoutPath) {
                Get-Content -LiteralPath $stdoutPath -Raw
            } else {
                ""
            }
            $targetProfile = if ($SelectedBackend -eq "vulkan") {
                "gglab-vulkan13"
            } else {
                "gglab-dx12"
            }
            $hasArtifactStartup = $output -match
                "Artifact-only shader startup selected the packaged $targetProfile active registry"
            $hasPreload = $output -match "Async artifact preload published 50 shaders"
            $hasBackendFrame = if ($SelectedBackend -eq "vulkan") {
                $output -match "Vulkan completed its first production submit/present frame transaction"
            } else {
                $output -match "DX12 completed its first production submit/present frame transaction"
            }
            if ($hasArtifactStartup -and $hasPreload -and $hasBackendFrame) {
                $succeeded = $true
                break
            }
            Start-Sleep -Milliseconds 250
            $process.Refresh()
        }
        if (!$succeeded) {
            throw "Packaged $SelectedBackend runtime did not satisfy the startup contract within $TimeoutSeconds seconds."
        }
    }
    finally {
        $process.Refresh()
        if (!$process.HasExited) {
            Stop-Process -Id $process.Id
            Wait-Process -Id $process.Id -ErrorAction SilentlyContinue
        }
    }

    $combinedDiagnostics =
        (Get-Content -LiteralPath $stdoutPath -Raw) + "`n" +
        (Get-Content -LiteralPath $stderrPath -Raw)
    if ($combinedDiagnostics -match "(?im)\[error\]|assertion failed|failed to prepare development shader artifacts") {
        throw "Packaged runtime smoke reported an error. Inspect '$stdoutPath' and '$stderrPath'."
    }
}

function Assert-PackageRuntimeStructure {
    param(
        [Parameter(Mandatory)] [string]$PackageRoot,
        [Parameter(Mandatory)] [string]$WorkingDirectory,
        [Parameter(Mandatory)] [string]$TestExecutable
    )

    $executable = Join-Path $PackageRoot "GraphicsGadgetLab.exe"
    foreach ($selection in @("app-path-composition", "artifact-package-closure")) {
        $stdoutPath = Join-Path $PackageRoot "$selection.stdout.log"
        $stderrPath = Join-Path $PackageRoot "$selection.stderr.log"
        try {
            $process = Start-Process -FilePath $TestExecutable -WorkingDirectory $WorkingDirectory `
                -ArgumentList @("--suite", $selection, "--application", ('"' + $executable + '"')) `
                -RedirectStandardOutput $stdoutPath -RedirectStandardError $stderrPath `
                -WindowStyle Hidden -Wait -PassThru
            if ($process.ExitCode -ne 0) {
                $diagnostics = (Get-Content -LiteralPath $stdoutPath -Raw) + "`n" +
                    (Get-Content -LiteralPath $stderrPath -Raw)
                throw "Artifact-only package structural self-test '$selection' failed:`n$diagnostics"
            }
        }
        finally {
            Remove-Item -LiteralPath $stdoutPath, $stderrPath `
                -Force -ErrorAction SilentlyContinue
        }
    }
}

function Assert-PackageBackendContract {
    param(
        [Parameter(Mandatory)] [string]$PackageRoot,
        [Parameter(Mandatory)] [string]$SelectedBackend
    )

    $mismatchedBackend = if ($SelectedBackend -eq "vulkan") { "dx12" } else { "vulkan" }
    $stdoutPath = Join-Path $PackageRoot "backend-mismatch.stdout.log"
    $stderrPath = Join-Path $PackageRoot "backend-mismatch.stderr.log"
    try {
        $process = Start-Process `
            -FilePath (Join-Path $PackageRoot "GraphicsGadgetLab.exe") `
            -WorkingDirectory $PackageRoot -ArgumentList @("--rhi", $mismatchedBackend) `
            -RedirectStandardOutput $stdoutPath -RedirectStandardError $stderrPath `
            -WindowStyle Hidden -Wait -PassThru
        $diagnostics = if (Test-Path -LiteralPath $stderrPath) {
            Get-Content -LiteralPath $stderrPath -Raw
        } else {
            ""
        }
        if ($process.ExitCode -eq 0 -or
            $diagnostics -notmatch "does not match the artifact-only package backend") {
            throw "Artifact-only package did not reject explicit backend '$mismatchedBackend'."
        }
    }
    finally {
        Remove-Item -LiteralPath $stdoutPath, $stderrPath -Force -ErrorAction SilentlyContinue
    }
}

# Accept comma-separated backend lists from powershell -File as well as native arrays.
$Backend = @($Backend | ForEach-Object { $_ -split ',' } | Select-Object -Unique)
if ($Backend.Count -eq 0 -or @($Backend | Where-Object { $_ -notin @('dx12', 'vulkan') }).Count) {
    throw 'Backend must contain dx12 or vulkan.'
}

$repositoryRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot ".."))
$artifactOnlyRoot = Join-Path $repositoryRoot "Build\ArtifactOnly"
$packageBaseRoot = Join-Path $repositoryRoot "Build\Packages\ArtifactOnly"
$artifactOutputRoot = Join-Path $artifactOnlyRoot "Output\x64\$Configuration"
$artifactIntermediateRoot =
    Join-Path $artifactOnlyRoot "Intermediate\WinApp\x64\$Configuration"
$msbuild = Get-MSBuildPath

& $msbuild (Join-Path $repositoryRoot "Projects\WinAppTests\WinAppTests.vcxproj") /m `
    /p:Configuration=$Configuration /p:Platform=x64 /p:PreferredToolArchitecture=x64 `
    "/p:SolutionDir=$($repositoryRoot.TrimEnd('\'))\" /p:GGLAB_ARTIFACT_ONLY_RUNTIME=0
Assert-Succeeded "Independent Windows host tests build"
$winAppTests = Join-Path $repositoryRoot "Build\Output\x64\$Configuration\WinAppTests.exe"

Remove-ContainedDirectory -Path $artifactOutputRoot -AllowedRoot $artifactOnlyRoot
foreach ($owner in @("WinApp", "WinAppHost", "WinAppTests")) {
    $ownerIntermediate = Join-Path $artifactOnlyRoot "Intermediate\$owner\x64\$Configuration"
    Remove-ContainedDirectory -Path $ownerIntermediate -AllowedRoot $artifactOnlyRoot
}

& $msbuild (Join-Path $repositoryRoot "Projects\ShaderCompiler\ShaderCompiler.vcxproj") /m `
    /p:Configuration=$Configuration /p:Platform=x64 /p:PreferredToolArchitecture=x64 `
    "/p:SolutionDir=$($repositoryRoot.TrimEnd('\'))\"
Assert-Succeeded "Shader compiler build"

# The C++ runtime reads the backend from each package's manifest; build it once.
& $msbuild (Join-Path $repositoryRoot "Projects\WinApp\WinApp.vcxproj") /m `
    /p:Configuration=$Configuration /p:Platform=x64 /p:PreferredToolArchitecture=x64 `
    "/p:SolutionDir=$($repositoryRoot.TrimEnd('\'))\" /p:GGLAB_ARTIFACT_ONLY_RUNTIME=1
Assert-Succeeded "Artifact-only WinApp build"

$developmentOutputRoot = Join-Path $repositoryRoot "Build\Output\x64\$Configuration"
$shaderCompiler = Join-Path $developmentOutputRoot "gglab-shaderc.exe"
foreach ($selectedBackend in $Backend) {
    $packageRoot = Join-Path $packageBaseRoot "$Configuration\$selectedBackend"
    $shaderCacheRoot = Join-Path $artifactOnlyRoot "ShaderCache\$Configuration\$selectedBackend"
    $shaderArtifactRoot = Join-Path $packageRoot "ShaderArtifacts"
    $shaderTarget = if ($selectedBackend -eq "dx12") { "gglab-dx12" } else { "gglab-vulkan13" }

    Remove-ContainedDirectory -Path $packageRoot -AllowedRoot $packageBaseRoot
    New-Item -ItemType Directory -Path $packageRoot, $shaderArtifactRoot, $shaderCacheRoot -Force |
        Out-Null

    & $shaderCompiler build-runtime --source-root (Join-Path $repositoryRoot "Shaders") `
        --target $shaderTarget --cache-root $shaderCacheRoot --artifact-root $shaderArtifactRoot `
        --result-format json
    Assert-Succeeded "$shaderTarget artifact publication"

    Copy-Item -LiteralPath (Join-Path $artifactOutputRoot "GraphicsGadgetLab.exe") `
        -Destination $packageRoot
    Get-ChildItem -LiteralPath $artifactOutputRoot -Filter *.dll -File | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination $packageRoot
    }
    $d3d12RuntimeRoot = Join-Path $artifactOutputRoot "D3D12"
    if (Test-Path -LiteralPath $d3d12RuntimeRoot) {
        Copy-Item -LiteralPath $d3d12RuntimeRoot -Destination $packageRoot -Recurse
    }
    $packageAssetsRoot = Join-Path $packageRoot "Assets"
    New-Item -ItemType Directory -Path $packageAssetsRoot -Force | Out-Null
    foreach ($assetDirectory in @("Models", "Textures")) {
        Copy-Item -LiteralPath (Join-Path $repositoryRoot "Assets\$assetDirectory") `
            -Destination $packageAssetsRoot -Recurse
    }
    New-Item -ItemType Directory -Path (Join-Path $packageRoot "DerivedDataCache\IBL"), `
        (Join-Path $packageRoot "DerivedDataCache\Texture") -Force | Out-Null

    $manifest = [ordered]@{
        schemaVersion = 1
        packageKind = "gglab.artifact-only-runtime"
        configuration = $Configuration
        backend = $selectedBackend
        shaderTarget = $shaderTarget
        executable = "GraphicsGadgetLab.exe"
        shaderArtifactRoot = "ShaderArtifacts"
    }
    $manifest | ConvertTo-Json | Set-Content -LiteralPath `
        (Join-Path $packageRoot "artifact-only-package.json") -Encoding utf8

    Assert-ArtifactOnlyPackage -PackageRoot $packageRoot `
        -IntermediateRoot $artifactIntermediateRoot -TargetProfile $shaderTarget
    Assert-PackageRuntimeStructure -PackageRoot $packageRoot -TestExecutable $winAppTests `
        -WorkingDirectory $repositoryRoot
    Assert-PackageBackendContract -PackageRoot $packageRoot -SelectedBackend $selectedBackend
    if ($RunSmoke) {
        Invoke-PackageSmoke -PackageRoot $packageRoot -SelectedBackend $selectedBackend `
            -TimeoutSeconds $SmokeTimeoutSeconds
    }

    Write-Host "Artifact-only $selectedBackend package validated: $packageRoot"
}
