#Requires -Version 7.0
[CmdletBinding(SupportsShouldProcess)]
param(
    [ValidatePattern('^[A-Z]$')]
    [string] $DriveLetter = 'D',

    [ValidateNotNullOrEmpty()]
    [string] $ExpectedLabel = 'ARCTICCOS',

    [Parameter(Mandatory)]
    [ValidateNotNullOrEmpty()]
    [string] $ExpectedDiskUniqueId,

    [Parameter(Mandatory)]
    [ValidateRange(1, [long]::MaxValue)]
    [long] $ExpectedDiskSize,

    [Parameter(Mandatory)]
    [string] $InstallerEfi,

    [Parameter(Mandatory)]
    [string] $InstallerImage,

    [string] $BackupDirectory = (Join-Path $PSScriptRoot '../build/usb-backups')
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Get-UsbIdentity {
    $volume = @(Get-Volume -DriveLetter $DriveLetter -ErrorAction Stop)
    $partition = @(Get-Partition -DriveLetter $DriveLetter -ErrorAction Stop)
    if ($volume.Count -ne 1 -or $partition.Count -ne 1) {
        throw "Expected a single volume and partition on ${DriveLetter}:."
    }
    $volume = $volume[0]
    $partition = $partition[0]
    $disk = Get-Disk -Number $partition.DiskNumber -ErrorAction Stop
    if ($disk.BusType -ne 'USB' -or $disk.IsBoot -or $disk.IsSystem -or $disk.IsReadOnly -or
        $disk.IsOffline -or $volume.DriveType -ne 'Removable' -or $volume.FileSystem -ne 'FAT32' -or
        $volume.FileSystemLabel -cne $ExpectedLabel -or $disk.Size -ne $ExpectedDiskSize -or
        ([string] $disk.UniqueId).Trim() -cne $ExpectedDiskUniqueId.Trim()) {
        throw "${DriveLetter}: does not identify the expected removable ArcticC USB."
    }
    [pscustomobject] @{
        DiskNumber      = $disk.Number
        DiskUniqueId    = ([string] $disk.UniqueId).Trim()
        SerialNumber    = ([string] $disk.SerialNumber).Trim()
        PartitionNumber = $partition.PartitionNumber
        PartitionOffset = $partition.Offset
        VolumeUniqueId  = $volume.UniqueId
        AvailableBytes  = $volume.SizeRemaining
    }
}

function Assert-SameUsb {
    $current = Get-UsbIdentity
    foreach ($name in 'DiskNumber', 'DiskUniqueId', 'SerialNumber', 'PartitionNumber', 'PartitionOffset', 'VolumeUniqueId') {
        if ($current.$name -cne $identity.$name) {
            throw "${DriveLetter}: changed after the initial USB check."
        }
    }
}

function Get-PlainItem([string] $Path, [switch] $Directory) {
    $item = Get-Item -LiteralPath $Path -Force
    if ($item.PSIsContainer -ne $Directory.IsPresent -or
        ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a plain filesystem item at $Path."
    }
    $item
}

function Get-Hash([string] $Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}

function Get-BytesHash([byte[]] $Bytes) {
    $stream = [IO.MemoryStream]::new($Bytes, $false)
    try { (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
    finally { $stream.Dispose() }
}

function Get-OptionalHash([string] $Path) {
    if (Test-Path -LiteralPath $Path) {
        Get-Hash (Get-PlainItem $Path).FullName
    }
}

function Copy-Flushed([string] $Source, [string] $Destination) {
    $reader = [IO.File]::OpenRead($Source)
    try {
        $writer = [IO.File]::Open($Destination, 'CreateNew', 'Write', 'None')
        try {
            $reader.CopyTo($writer)
            $writer.Flush($true)
        } finally {
            $writer.Dispose()
        }
    } finally {
        $reader.Dispose()
    }
}

function Update-LimineSettings([string] $Header, [string] $NewLine) {
    $settings = [ordered] @{ timeout = '3'; remember_last_entry = 'no'; default_entry = '1' }
    foreach ($key in $settings.Keys) {
        $line = [regex]::new("(?im)^[ \t]*$key[ \t]*:[^\r\n]*")
        $count = $line.Matches($Header).Count
        if ($count -gt 1) {
            throw "Limine has more than one global $key setting."
        }
        $replacement = "${key}: $($settings[$key])"
        if ($count -eq 1) {
            $Header = $line.Replace($Header, $replacement, 1)
        } else {
            $Header = $replacement + $NewLine + $Header
        }
    }
    $Header
}

function New-LimineConfig([byte[]] $Bytes) {
    $encoding = [Text.UTF8Encoding]::new($false, $true)
    $hasBom = $Bytes.Length -ge 3 -and $Bytes[0] -eq 0xEF -and $Bytes[1] -eq 0xBB -and $Bytes[2] -eq 0xBF
    $start = if ($hasBom) { 3 } else { 0 }
    $config = $encoding.GetString($Bytes, $start, $Bytes.Length - $start)
    if ($config.Contains("`0")) { throw 'Unexpected NUL in limine.conf.' }
    $newline = if ($config.Contains("`r`n")) { "`r`n" } else { "`n" }

    $begin = '# BEGIN ARCTICC INSTALLER DEFAULT'
    $end = '# END ARCTICC INSTALLER DEFAULT'
    $managed = [regex]::new("(?ms)^$begin\r?\n.*?^$end(?:\r?\n|\z)")
    if ($config.Contains($begin) -or $config.Contains($end)) {
        if ($managed.Matches($config).Count -ne 1) {
            throw 'The previously managed Limine entry is incomplete or duplicated.'
        }
        $config = $managed.Replace($config, '', 1)
    }

    $firstEntry = [regex]::Match($config, '(?m)^/[^/\r\n][^\r\n]*')
    if (!$firstEntry.Success) { throw 'No existing top-level Limine menu entry was found.' }
    $header = Update-LimineSettings ($config.Substring(0, $firstEntry.Index)) $newline
    $section = @(
        $begin
        '/ArcticC - Pregled diska (samo branje)'
        '    protocol: efi'
        '    path: boot(1):/EFI/BOOT/INSTALL.EFI'
        $end
    ) -join $newline
    $result = $encoding.GetBytes($header + $section + $newline + $config.Substring($firstEntry.Index))
    if ($hasBom) { $result = [byte[]] (@(0xEF, 0xBB, 0xBF) + $result) }
    return ,$result
}

if ([string]::IsNullOrWhiteSpace($ExpectedDiskUniqueId)) { throw 'Expected a non-empty USB disk identity.' }
$identity = Get-UsbIdentity
$root = Get-PlainItem "${DriveLetter}:\" -Directory
$efi = Get-PlainItem (Join-Path $root.FullName 'EFI') -Directory
$boot = Get-PlainItem (Join-Path $efi.FullName 'BOOT') -Directory
$loader = Get-PlainItem (Join-Path $boot.FullName 'BOOTX64.EFI')
$config = Get-PlainItem (Join-Path $boot.FullName 'limine.conf')
$installer = Get-PlainItem $InstallerEfi
$image = Get-PlainItem $InstallerImage
$loaderHash = Get-Hash $loader.FullName
$installerBytes = [IO.File]::ReadAllBytes($installer.FullName)
if ($installerBytes.Length -lt 256 -or $installerBytes[0] -ne 0x4D -or $installerBytes[1] -ne 0x5A -or
    ![Text.Encoding]::ASCII.GetString($installerBytes).Contains('ARCTICC UEFI REVIEW READY')) {
    throw 'Expected the interactive x64 EFI installer with a read-only review screen.'
}
if ($image.Length -le 512 -or $image.Length -gt 64MB -or $image.Length % 512) {
    throw 'The install payload size is not valid.'
}

$originalConfig = [IO.File]::ReadAllBytes($config.FullName)
$newConfig = New-LimineConfig $originalConfig
$sources = @(
    [pscustomobject] @{ Source = $installer.FullName; Destination = (Join-Path $boot.FullName 'INSTALL.EFI'); Name = 'INSTALL.EFI'; Size = $installer.Length; Sha256 = Get-BytesHash $installerBytes }
    [pscustomobject] @{ Source = $image.FullName; Destination = (Join-Path $root.FullName 'INSTALL.IMG'); Name = 'INSTALL.IMG'; Size = $image.Length; Sha256 = Get-Hash $image.FullName }
    [pscustomobject] @{ Source = $null; Destination = $config.FullName; Name = 'limine.conf'; Size = $newConfig.Length; Sha256 = Get-BytesHash $newConfig }
)
$originalConfigHash = Get-BytesHash $originalConfig
$required = ($sources | Measure-Object -Property Size -Sum).Sum
if ($identity.AvailableBytes -lt $required) { throw 'The removable USB has insufficient room for staged files.' }
$backupRoot = $PSCmdlet.GetUnresolvedProviderPathFromPSPath($BackupDirectory)
$usbPrefix = $root.FullName.TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
if ($backupRoot.StartsWith($usbPrefix, [StringComparison]::OrdinalIgnoreCase) -or
    $backupRoot.TrimEnd('\', '/') -ieq $root.FullName.TrimEnd('\', '/')) {
    throw 'Keep the installer backup on the host filesystem.'
}

if (!$PSCmdlet.ShouldProcess("${DriveLetter}: $ExpectedLabel (disk $($identity.DiskNumber))", 'Stage ArcticC installer and set read-only disk review as the default UEFI entry')) {
    return
}

$token = [Guid]::NewGuid().ToString('N')
$backupPath = Join-Path $backupRoot "arcticc-usb-$token"
[void] [IO.Directory]::CreateDirectory($backupPath)
$configured = Join-Path $backupPath 'limine.new.conf'
[IO.File]::WriteAllBytes($configured, $newConfig)
$sources[2].Source = $configured
$staged = [Collections.Generic.List[object]]::new()
$committed = [Collections.Generic.List[object]]::new()

try {
    foreach ($item in $sources) {
        Assert-SameUsb
        $before = Get-OptionalHash $item.Destination
        if ($item.Name -eq 'limine.conf' -and $before -cne $originalConfigHash) {
            throw 'The original Limine menu changed while preparing the replacement.'
        }
        $backup = Join-Path $backupPath $item.Name
        if ($before) {
            Copy-Flushed $item.Destination $backup
            if ((Get-Hash $backup) -cne $before) { throw "Backup verification failed for $($item.Name)." }
        }
        if ($before -ceq $item.Sha256) { continue }
        $directory = [IO.Path]::GetDirectoryName($item.Destination)
        $stage = Join-Path $directory (".arcticc-$token-" + $item.Name + '.tmp')
        $state = [pscustomobject] @{ Name = $item.Name; Destination = $item.Destination; Stage = $stage; Backup = $backup; Before = $before; After = $item.Sha256 }
        $staged.Add($state)
        Copy-Flushed $item.Source $stage
        if ((Get-Hash $stage) -cne $state.After) { throw "Staging verification failed for $($item.Name)." }
    }

    # Keep the existing menu active until both installer files have been verified.
    foreach ($state in $staged) {
        Assert-SameUsb
        if ((Get-OptionalHash $state.Destination) -cne $state.Before) {
            throw "USB file changed during staging: $($state.Destination)."
        }
        if ($state.Name -eq 'limine.conf') {
            foreach ($item in $sources[0..1]) {
                if ((Get-OptionalHash $item.Destination) -cne $item.Sha256) {
                    throw "$($item.Name) changed before enabling the installer entry."
                }
            }
        }
        [IO.File]::Move($state.Stage, $state.Destination, $true)
        $committed.Add($state)
        if ((Get-Hash $state.Destination) -cne $state.After) {
            throw "Written file hash mismatch: $($state.Destination)."
        }
    }

    Assert-SameUsb
    if ((Get-Hash $loader.FullName) -cne $loaderHash) { throw 'The existing Limine EFI bootloader changed unexpectedly.' }
    foreach ($item in $sources) {
        if ((Get-OptionalHash $item.Destination) -cne $item.Sha256) {
            throw "Final verification failed for $($item.Name)."
        }
    }
    [pscustomobject] @{
        Usb                 = "${DriveLetter}:"
        DefaultEntry        = 'ArcticC - Pregled diska (samo branje)'
        ConfigurationBackup = Join-Path $backupPath 'limine.conf'
        InstallerSha256     = $sources[0].Sha256
        PayloadSha256       = $sources[1].Sha256
        LimineConfigSha256  = $sources[2].Sha256
    }
} catch {
    $publishError = $_
    for ($index = $committed.Count - 1; $index -ge 0; --$index) {
        $state = $committed[$index]
        try {
            Assert-SameUsb
            $current = Get-OptionalHash $state.Destination
            if ($current -cne $state.After) { throw 'The destination changed after publication.' }
            if ($state.Before) {
                Copy-Flushed $state.Backup $state.Stage
                if ((Get-Hash $state.Stage) -cne $state.Before) { throw 'The rollback copy did not match the backup.' }
                [IO.File]::Move($state.Stage, $state.Destination, $true)
            } else {
                [IO.File]::Delete($state.Destination)
            }
            if ((Get-OptionalHash $state.Destination) -cne $state.Before) { throw 'The rollback was not verified.' }
        } catch {
            Write-Warning "Could not restore $($state.Destination). Host backup: $backupPath. $($_.Exception.Message)"
        }
    }
    throw $publishError
} finally {
    foreach ($state in $staged) {
        try {
            Assert-SameUsb
            if (Test-Path -LiteralPath $state.Stage) { [IO.File]::Delete($state.Stage) }
        } catch {
            Write-Warning "Could not remove staging file $($state.Stage). $($_.Exception.Message)"
        }
    }
}
