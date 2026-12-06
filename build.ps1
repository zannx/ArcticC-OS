#Requires -Version 7.0
param(
    [string] $Gcc = 'gcc',
    [string] $OutputDirectory = (Join-Path $PSScriptRoot 'build'),
    [switch] $AbTestRelease
)

$ErrorActionPreference = 'Stop'
$version = (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'VERSION') -Raw).Trim()
if ($version -cnotmatch '^(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}$' -or
    ($version.Split('.') | Where-Object { [int]$_ -gt [ushort]::MaxValue })) {
    throw 'VERSION must contain three canonical decimal version components.'
}
$toolchainRelative = 'toolchain/ArcticC'
$toolchain = Join-Path $PSScriptRoot $toolchainRelative
$pin = git -C $PSScriptRoot ls-files --stage -- $toolchainRelative
if ($LASTEXITCODE -ne 0 -or $pin -notmatch '^160000 ([0-9a-f]{40}) 0\ttoolchain/ArcticC$') {
    throw 'The repository does not contain a pinned ArcticC toolchain.'
}
$revision = $Matches[1]
if (!(Test-Path -LiteralPath (Join-Path $toolchain '.git'))) {
    git -C $PSScriptRoot submodule update --init -- $toolchainRelative
    if ($LASTEXITCODE -ne 0) { throw 'Could not download the pinned ArcticC toolchain.' }
}
$checkedOut = git -C $toolchain rev-parse HEAD
if ($LASTEXITCODE -ne 0 -or $checkedOut -ne $revision) {
    throw "Run 'git submodule update -- $toolchainRelative' to check out ArcticC $revision."
}
$changes = git -C $toolchain status --porcelain
if ($LASTEXITCODE -ne 0 -or $changes) {
    throw 'Build from a clean checkout of the pinned ArcticC toolchain.'
}

$gccPath = (Get-Command -Name $Gcc -CommandType Application).Source
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$cliOutput = Join-Path $output 'toolchain'
$image = Join-Path $output 'ArcticC-OS.bin'
$manifest = Join-Path $output 'ArcticC-OS.update'
$temporaryImage = Join-Path $output ('.arcticc-os-' + [Guid]::NewGuid().ToString('N') + '.bin')
New-Item -ItemType Directory -Force -Path $output | Out-Null

if (!$AbTestRelease) {
    Push-Location -LiteralPath $toolchain
    try {
        dotnet build (Join-Path $toolchain 'ArcticC/ArcticC.csproj') --configuration Release --output $cliOutput --nologo
        if ($LASTEXITCODE -ne 0) { throw 'ArcticC compiler build failed.' }
    } finally {
        Pop-Location
    }
}

$environmentOverrides = @{}
$environmentNames = 'ARCTICC_HTTPS_LOCAL_TRUST', 'ARCTICC_HTTPS_TEST_TRUST', 'ARCTICC_UPDATE_VERSION'
foreach ($name in $environmentNames) {
    $item = Get-Item -LiteralPath "Env:$name" -ErrorAction SilentlyContinue
    if ($null -ne $item) {
        $environmentOverrides[$name] = $item.Value
        Remove-Item -LiteralPath "Env:$name"
    }
}
try {
    $env:ARCTICC_UPDATE_VERSION = $version
    if ($AbTestRelease) {
        $abOutput = Join-Path $output ('.ab-kernel-' + [Guid]::NewGuid().ToString('N'))
        & (Join-Path $PSScriptRoot 'scripts/Build-ArcticC-UefiWatchdogKernel.ps1') -Gcc $gccPath -Healthy -Version $version -OutputDirectory $abOutput
        [IO.File]::Move((Join-Path $abOutput 'SLOTB-HEALTHY.BIN'), $temporaryImage)
    } else {
        dotnet (Join-Path $cliOutput 'ArcticC.dll') image $PSScriptRoot --format bin --hardware-preview --keyboard sl --gcc $gccPath -o $temporaryImage
        if ($LASTEXITCODE -ne 0) { throw 'ArcticC OS image build failed.' }
    }
    $digest = (Get-FileHash -LiteralPath $temporaryImage -Algorithm SHA256).Hash.ToLowerInvariant()
    $size = [IO.FileInfo]::new($temporaryImage).Length.ToString([Globalization.CultureInfo]::InvariantCulture)
    [IO.File]::WriteAllText("$temporaryImage.sha256", "$digest  ArcticC-OS.bin`n")
    [IO.File]::WriteAllText("$temporaryImage.update", "ArcticC-OS-Update-v1`nversion=$version`nsize=$size`nsha256=$digest`n")
    [IO.File]::Move($temporaryImage, $image, $true)
    [IO.File]::Move("$temporaryImage.sha256", "$image.sha256", $true)
    [IO.File]::Move("$temporaryImage.update", $manifest, $true)
} finally {
    foreach ($name in $environmentNames) {
        if ($environmentOverrides.ContainsKey($name)) {
            Set-Item -LiteralPath "Env:$name" -Value $environmentOverrides[$name]
        } else {
            Remove-Item -LiteralPath "Env:$name" -ErrorAction SilentlyContinue
        }
    }
    Remove-Item -LiteralPath $temporaryImage, "$temporaryImage.sha256", "$temporaryImage.update" -Force -ErrorAction SilentlyContinue
}

Write-Output "Image $image"
Write-Output "ArcticC toolchain $revision"
Write-Output "SHA-256 $digest"
