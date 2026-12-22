#Requires -Version 7.0
param(
    [string] $Compiler = (Join-Path $PSScriptRoot '../build/toolchain/ArcticC.dll'),
    [Parameter(Mandatory)]
    [string] $Gcc,
    [string] $OutputDirectory = (Join-Path $PSScriptRoot '../build/uefi-ab-hardware'),
    [switch] $Healthy,
    [ValidateRange(1, 120)]
    [int] $HangAfterDesktopSeconds,
    [string] $Version,
    [string] $ReleaseFixtureTrust,
    [string] $GitHubTestReleaseVersion
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if ($HangAfterDesktopSeconds -and !$Healthy) {
    throw 'The post-desktop hang fixture requires a healthy A/B test kernel.'
}
if (!$Version) { $Version = (Get-Content -LiteralPath (Join-Path $repo 'VERSION') -Raw).Trim() }
if ($ReleaseFixtureTrust) {
    if (!$Healthy) { throw 'A release fixture requires a healthy A/B kernel.' }
    $ReleaseFixtureTrust = (Resolve-Path -LiteralPath $ReleaseFixtureTrust).Path
}
if ($GitHubTestReleaseVersion) {
    if (!$Healthy -or $ReleaseFixtureTrust -or
        $GitHubTestReleaseVersion -cnotmatch '^(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}$' -or
        ($GitHubTestReleaseVersion.Split('.') | Where-Object { [int]$_ -gt [ushort]::MaxValue })) {
        throw 'A GitHub test release requires a numeric version and a healthy A/B kernel with public trust.'
    }
}
$compilerPath = if (!$Healthy) { (Resolve-Path -LiteralPath $Compiler).Path }
$gccPath = (Get-Command -Name $Gcc -CommandType Application).Source
$outputPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
$candidateImage = Join-Path $outputPath $(if ($Healthy) { 'SLOTB-HEALTHY.BIN' } else { 'SLOTB.BIN' })
if (Test-Path -LiteralPath $candidateImage) {
    throw "The candidate image already exists: $candidateImage"
}

$fixture = Join-Path $outputPath ('kernel-source-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $fixture -Force | Out-Null
foreach ($entry in 'arcticc.json', 'src', 'ui') {
    Copy-Item -LiteralPath (Join-Path $repo $entry) -Destination $fixture -Recurse
}

function Edit-FixtureSource([string] $Path, [string] $Anchor, [string[]] $Lines,
    [ValidateSet('After', 'Before', 'Replace')][string] $Placement = 'After') {
    $source = [IO.File]::ReadAllText($Path)
    if ([Regex]::Matches($source, [Regex]::Escape($Anchor)).Count -ne 1) {
        throw "The expected test hook was not found exactly once: $Path"
    }
    $separator = if ($source.Contains("`r`n")) { "`r`n" } else { "`n" }
    $replacement = switch ($Placement) {
        'After' { (@($Anchor) + $Lines) -join $separator }
        'Before' { ($Lines + @($Anchor)) -join $separator }
        'Replace' { $Lines -join $separator }
    }
    [IO.File]::WriteAllText($Path, $source.Replace($Anchor, $replacement))
}

if ($Healthy) {
    $compilerSource = Join-Path $fixture 'compiler-source'
    $bundle = Join-Path $compilerSource 'compiler-source.tar'
    New-Item -ItemType Directory -Path $compilerSource | Out-Null
    git -C (Join-Path $repo 'toolchain/ArcticC') archive --format=tar "--output=$bundle" HEAD ArcticC Lib Examples global.json README.md LICENSE LICENSING.md LICENSES
    if ($LASTEXITCODE -ne 0) { throw 'Could not archive the pinned compiler source.' }
    tar -xf $bundle -C $compilerSource
    if ($LASTEXITCODE -ne 0) { throw 'Could not unpack the pinned compiler source.' }

    $healthSource = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'ArcticC-UefiAbKernelHealth.c'))
    $tcoSupport = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'ArcticC-UefiAbTco.h'))
    $abLayout = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'ArcticC-UefiInstalledAb.h'))
    $testFault = if ($HangAfterDesktopSeconds) { "#define ARCTICC_AB_DESKTOP_HANG_TICKS $($HangAfterDesktopSeconds * 100)u" } else { '' }
    $tcoMmioCheck = 'static int ab_tco_mmio_valid(unsigned address, unsigned bytes);' + "`n" +
        '#define ARCTICC_TCO_MMIO_VALID(address, size) ab_tco_mmio_valid((address), (size))'
    $projectAhci = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'ArcticC-ProjectAhci.c'))
    $ahciSource = Join-Path $compilerSource 'ArcticC/Compiler/FreestandingAhci.c'
    [IO.File]::AppendAllText($ahciSource, "`n$tcoMmioCheck`n$tcoSupport`n$abLayout`n$testFault`n$projectAhci`n$healthSource")
    $bootSource = Join-Path $compilerSource 'ArcticC/Compiler/FreestandingMultiboot2.c'
    Edit-FixtureSource $bootSource 'unsigned bootMultiboot2Present __asm__("boot_multiboot2_present");' @(
        'unsigned arcticcAbBootSlot __asm__("arcticc_ab_boot_slot");'
    )
    Edit-FixtureSource $bootSource '    bootMultiboot2Present = 1;' @(
        '    const unsigned command = boot_mb2_u32(output->information + 16);',
        '    static const unsigned char abPrefix[] = "arcticc.ab=";',
        '    arcticcAbBootSlot = 0;',
        '    if (command >= address && command <= address + total - sizeof(abPrefix) - 1)',
        '    {',
        '        const unsigned char *argument = block + (command - address);',
        '        unsigned length = 0;',
        '        while (length + 1 < sizeof(abPrefix) && argument[length] == abPrefix[length])',
        '            ++length;',
        '        if (length + 1 == sizeof(abPrefix) && (argument[length] == ''A'' || argument[length] == ''B'') &&',
        '            !argument[length + 1])',
        '            arcticcAbBootSlot = argument[length];',
        '    }'
    ) -Placement Before
    $projectSource = Join-Path $compilerSource 'ArcticC/Compiler/ProjectFs'
    New-Item -ItemType Directory -Path $projectSource | Out-Null
    $projectFiles = 'ff.c', 'ff.h', 'diskio.h', 'ffconf.h', 'ffunicode.c'
    foreach ($file in $projectFiles) {
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot "third-party/fatfs/$file") -Destination $projectSource
    }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'ArcticC-ProjectFs.c') -Destination $projectSource
    $nativeSource = Join-Path $compilerSource 'ArcticC/Compiler/NativeCompiler.FreestandingSupport.cs'
    Edit-FixtureSource $nativeSource '            ExtractModule("FreestandingNetworkCommands.c");' @(
        '            Directory.CreateDirectory(Path.Combine(workspace, "ProjectFs"));',
        '            foreach (string file in new[] { "ff.c", "ff.h", "diskio.h", "ffconf.h", "ffunicode.c", "ArcticC-ProjectFs.c" })',
        '                Extract($"ProjectFs/{file}", $"ArcticC.Compiler.ProjectFs.{file}");',
        '            includes.Add("#include \"ProjectFs/ArcticC-ProjectFs.c\"");'
    )
    Edit-FixtureSource (Join-Path $compilerSource 'ArcticC/ArcticC.csproj') '    <EmbeddedResource Include="Compiler/FreestandingAhci.c" LogicalName="ArcticC.Compiler.FreestandingAhci.c" />' @(
        '    <EmbeddedResource Include="Compiler/ProjectFs/*" LogicalName="ArcticC.Compiler.ProjectFs.%(Filename)%(Extension)" />'
    )
    $terminalSource = Join-Path $compilerSource 'ArcticC/Compiler/FreestandingCommandNetwork.s'
    Edit-FixtureSource $terminalSource '    network_dispatch update' @('    network_dispatch project')
    Edit-FixtureSource $terminalSource '    .asciz "update"' @('.Lnetwork_word_project:', '    .asciz "project"')
    $guiSource = Join-Path $compilerSource 'ArcticC/Compiler/FreestandingVisualLayout.cs'
    Edit-FixtureSource $guiSource '            Serial("boot_view_ready", ReadyMessage);' @(
        '            Line("    call arcticc_ab_kernel_health");'
    )
    Edit-FixtureSource $guiSource '            Line("boot_view_poll:");' @(
        '            Line("    call arcticc_ab_watchdog_progress");'
    )
    $systemSource = Join-Path $compilerSource 'ArcticC/Compiler/FreestandingCommandSystem.s'
    Edit-FixtureSource $systemSource '    # The reference QEMU PC has the PIIX4 ACPI function at 00:01.3. Access' @(
        '    testl %ebx, %ebx',
        '    jz .Lsys_power_legacy',
        '    call arcticc_ab_restart',
        '    testl %eax, %eax',
        '    jnz .Lsys_power_installed_restart_failed',
        '.Lsys_power_legacy:'
    ) -Placement Before
    Edit-FixtureSource $systemSource '.Lsys_power_unsupported:' @(
        '.Lsys_power_installed_restart_failed:',
        '    system_write power_installed_restart_failed, boot_terminal_pipeline_diagnostic',
        '    jmp .Lsys_handled'
    ) -Placement Before
    Edit-FixtureSource $systemSource '.Lsys_msg_power_restart_end:' @(
        '.Lsys_msg_power_installed_restart_failed: .ascii "ArcticC could not safely restart the installed system.\n"',
        '.Lsys_msg_power_installed_restart_failed_end:'
    )

    $updateSource = Join-Path $compilerSource 'ArcticC/Compiler/FreestandingUpdate.c'
    $updateSupport = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'ArcticC-UefiAbKernelUpdate.c')
    Edit-FixtureSource $updateSource 'static void update_status(void)' ($updateSupport + '') -Placement Before
    Edit-FixtureSource $updateSource '    NET_CMD_WRITE("Running ArcticC OS version: " ARCTICC_UPDATE_VERSION "\n");' @(
        '    if (update_slot_b_status())',
        '        return;'
    )
    Edit-FixtureSource $updateSource 'static void update_download(const BootUpdateManifest *manifest)' @(
        'static void update_download(const BootUpdateManifest *manifest, int newer)'
    ) -Placement Replace
    Edit-FixtureSource $updateSource '            NET_CMD_WRITE("Download verified by SHA-256.\n");' @() -Placement Replace
    Edit-FixtureSource $updateSource '            update_discard();' @(
        '            NET_CMD_WRITE("Download verified by SHA-256.\n");',
        '            if (newer && update_persist_verified(manifest, image))',
        '                return;'
    ) -Placement Before
    Edit-FixtureSource $updateSource '    if (comparison < 0 || (bootUpdateImage && update_compare(manifest.versionParts, bootUpdateStaged.versionParts) < 0))' @(
        '    if (comparison < 0 || ((bootUpdateImage || bootUpdateOnDisk) &&',
        '        update_compare(manifest.versionParts, bootUpdateStaged.versionParts) < 0))'
    ) -Placement Replace
    Edit-FixtureSource $updateSource '        update_download(&manifest);' @(
        '        update_download(&manifest, comparison > 0);'
    ) -Placement Replace
    Edit-FixtureSource $updateSource '        NET_CMD_WRITE(". Run update download to verify it and keep it in RAM.\n");' @(
        '        NET_CMD_WRITE(". Run update download to verify it and prepare a trial boot.\n");'
    ) -Placement Replace
    if ($ReleaseFixtureTrust -or $GitHubTestReleaseVersion) {
        $lastAlias = if ($GitHubTestReleaseVersion) { '0x0a000267u' } else { '0x0a000266u' }
        $networkSource = Join-Path $compilerSource 'ArcticC/Compiler/FreestandingNet.c'
        Edit-FixtureSource $networkSource '    if (((peer ^ address) & netLease.mask) == 0)' @(
            '    /* SLiRP sends IPv4 replies for its guestfwd aliases with the gateway MAC. */',
            "    if (address == 0x0a00020fu && peer >= 0x0a000264u && peer <= $lastAlias &&",
            '        boot_terminal_reference_qemu())',
            '        return 0x0a000202u;'
        ) -Placement Before
    }
    if ($ReleaseFixtureTrust) {
        Edit-FixtureSource $updateSource '        url.address = boot_dns_resolve(url.hostname, url.hostnameLength);' @(
            '        /* Only the loopback release fixture is reachable from this test image. */',
            '        static const char manifestPath[] = "/zannx/ArcticC-OS/releases/latest/download/ArcticC-OS.update?check=";',
            '        if (!boot_terminal_reference_qemu())',
            '            return BootHttpInvalidRedirect;',
            '        if (http_equal(url.hostname, url.hostnameLength, "release-assets.githubusercontent.com"))',
            '            url.address = 0x0a000266u;',
            '        else if (url.targetLength > sizeof(manifestPath) - 1 && net_equal((const unsigned char *)url.target,',
            '            (const unsigned char *)manifestPath, sizeof(manifestPath) - 1))',
            '            url.address = 0x0a000264u;',
            '        else',
            '            url.address = 0x0a000265u;'
        ) -Placement Replace
    } elseif ($GitHubTestReleaseVersion) {
        $taggedManifest = 'static const char bootUpdateManifestUrl[] = "https://github.com/zannx/ArcticC-OS/releases/download/v{0}/ArcticC-OS.update?check=";' -f $GitHubTestReleaseVersion
        Edit-FixtureSource $updateSource 'static const char bootUpdateManifestUrl[] = "https://github.com/zannx/ArcticC-OS/releases/latest/download/ArcticC-OS.update?check=";' @(
            $taggedManifest
        ) -Placement Replace
        Edit-FixtureSource $updateSource '    unsigned started = boot_get_ticks();' @(
            '    const unsigned originLength = sizeof("https://github.com") - 1;',
            '    const unsigned manifestPathLength = sizeof(bootUpdateManifestUrl) - 1 - originLength;',
            '    const int manifestRequest = url.targetLength > manifestPathLength && net_equal(',
            '        (const unsigned char *)url.target, (const unsigned char *)bootUpdateManifestUrl + originLength, manifestPathLength);'
        ) -Placement Before
        Edit-FixtureSource $updateSource '        url.address = boot_dns_resolve(url.hostname, url.hostnameLength);' @(
            '        /* The isolated guest has four TLS passthrough routes to the public release hosts. */',
            '        if (!boot_terminal_reference_qemu())',
            '            return BootHttpInvalidRedirect;',
            '        unsigned hostAlias = http_equal(url.hostname, url.hostnameLength, "github.com") ? 0x0a000264u : 0x0a000266u;',
            '        url.address = hostAlias + (manifestRequest ? 0 : 1);'
        ) -Placement Replace
    }

    $compilerOutput = Join-Path $compilerSource 'out'
    Push-Location -LiteralPath $compilerSource
    try {
        dotnet build (Join-Path $compilerSource 'ArcticC/ArcticC.csproj') --configuration Release --output $compilerOutput --nologo
        if ($LASTEXITCODE -ne 0) { throw 'The isolated health fixture compiler build failed.' }
    } finally {
        Pop-Location
    }
    $compilerPath = Join-Path $compilerOutput 'ArcticC.dll'
} else {
    Edit-FixtureSource (Join-Path $fixture 'src/sistem.arcticc') '    izpisi("ArcticC OS: pripravljeno\n");' @(
        '    izpisi("ARCTICC AB KERNEL HANG\n");'
        '    while (true) {}'
    )
}

$savedVersion = $env:ARCTICC_UPDATE_VERSION
$savedTestTrust = $env:ARCTICC_HTTPS_TEST_TRUST
$savedLocalTrust = $env:ARCTICC_HTTPS_LOCAL_TRUST
$savedPath = $env:Path
try {
    $env:ARCTICC_UPDATE_VERSION = $Version
    $env:ARCTICC_HTTPS_TEST_TRUST = if ($ReleaseFixtureTrust) { $ReleaseFixtureTrust } else { $null }
    $env:ARCTICC_HTTPS_LOCAL_TRUST = $null
    $env:Path = (Split-Path -Parent $gccPath) + [IO.Path]::PathSeparator + $env:Path
    dotnet $compilerPath image $fixture --format bin --hardware-preview --keyboard sl --gcc $gccPath -o $candidateImage
    if ($LASTEXITCODE -ne 0) { throw 'The watchdog fixture kernel build failed.' }
} finally {
    $env:ARCTICC_UPDATE_VERSION = $savedVersion
    $env:ARCTICC_HTTPS_TEST_TRUST = $savedTestTrust
    $env:ARCTICC_HTTPS_LOCAL_TRUST = $savedLocalTrust
    $env:Path = $savedPath
}

Write-Output "Candidate fixture $candidateImage"
Write-Output "SHA-256 $((Get-FileHash -LiteralPath $candidateImage -Algorithm SHA256).Hash.ToLowerInvariant())"
