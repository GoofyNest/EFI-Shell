#Requires -Version 5.1
[CmdletBinding()]
param([int]$DiskNumber = -1, [switch]$ValidateOnly, [switch]$LibraryOnly)

$ErrorActionPreference = 'Stop'
$updatePackageRoot = $PSScriptRoot

function Assert-UpdateDisk($Disk, $Expected = $null) {
    if ($Disk.BusType -ne 'USB' -or $Disk.IsBoot -or $Disk.IsSystem -or $Disk.IsOffline -or $Disk.IsReadOnly) {
        throw 'Select an online, writable USB disk that is not the running Windows/system disk.'
    }
    if ($Expected) {
        foreach ($field in @('Number', 'UniqueId', 'SerialNumber', 'FriendlyName', 'Size')) {
            if ($Disk.$field -ne $Expected.$field) { throw 'USB identity changed. Update stopped.' }
        }
    }
}

function Assert-UpdatePath([string]$Root, [string]$Relative) {
    $base = [IO.Path]::GetFullPath($Root).TrimEnd('\') + '\'
    $path = [IO.Path]::GetFullPath((Join-Path $base $Relative))
    if (!$path.StartsWith($base, [StringComparison]::OrdinalIgnoreCase)) { throw 'Path escapes USB root.' }
    $current = $path
    while ($current -and $current.Length -ge $base.TrimEnd('\').Length) {
        if (Test-Path -LiteralPath $current) {
            if ((Get-Item -LiteralPath $current -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Refusing linked path: $current"
            }
        }
        $parent = Split-Path -Parent $current
        if ($parent -eq $current) { break }
        $current = $parent
    }
    $path
}

function Assert-UpdateCopy([string]$Source, [string]$Destination) {
    if ((Get-FileHash -LiteralPath $Source).Hash -ne (Get-FileHash -LiteralPath $Destination).Hash) {
        throw "Copy verification failed: $Destination"
    }
}

function Get-UpdatePlan([string[]]$Roots, [string]$PackageRoot) {
    $menu = Join-Path $PackageRoot 'payload\menu.efi'
    $knownMenus = @('62D76640057EE7BBDC6BA938E2ED918B4AC35742AF41064568C23B7FEF6E474C', (Get-FileHash -LiteralPath $menu).Hash)
    $plan = @()
    foreach ($root in $Roots) {
        $boot = Assert-UpdatePath $root 'EFI\BOOT\BOOTX64.EFI'
        $chain = Assert-UpdatePath $root 'EFI\AnkhTech\BOOTX64.EFI'
        if (!(Test-Path -LiteralPath $boot -PathType Leaf)) { throw "Missing x64 EFI loader: $root" }
        $hasBcd = $false
        foreach ($relative in @('EFI\Microsoft\Boot\BCD', 'Boot\BCD')) {
            $bcd = Assert-UpdatePath $root $relative
            if (Test-Path -LiteralPath $bcd -PathType Leaf) { $hasBcd = $true }
        }
        if (!$hasBcd) { throw "No existing Windows boot store on $root. Unsupported layout." }
        $bootHash = (Get-FileHash -LiteralPath $boot).Hash
        if ($bootHash -in $knownMenus) {
            if (!(Test-Path -LiteralPath $chain -PathType Leaf) -or (Get-FileHash -LiteralPath $chain).Hash -in $knownMenus) {
                throw "Existing menu has no valid saved AnkhTech loader on $root."
            }
        } else {
            # Do not replace GRUB, Ventoy, or Rufus UEFI:NTFS with a recursive chain.
            $signature = Get-AuthenticodeSignature -LiteralPath $boot
            if (!$signature.SignerCertificate -or $signature.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation') {
                throw "Unrecognized EFI loader on $root. Only extracted Windows/AnkhTech loaders or our menu are supported."
            }
            if (Test-Path -LiteralPath $chain) {
                if ((Get-FileHash -LiteralPath $chain).Hash -ne $bootHash) {
                    throw "Saved AnkhTech loader differs on $root; refusing to overwrite it."
                }
            } else {
                $plan += [pscustomobject]@{ Root = $root; Relative = 'EFI\AnkhTech\BOOTX64.EFI'; Source = $boot }
            }
        }
        $plan += [pscustomobject]@{ Root = $root; Relative = 'EFI\Tools\EfiVarReview.efi'; Source = (Join-Path $PackageRoot 'payload\EfiVarReview.efi') }
        $list = Assert-UpdatePath $root 'EFI\Tools\efi-vars.txt'
        if (!(Test-Path -LiteralPath $list)) {
            $plan += [pscustomobject]@{ Root = $root; Relative = 'EFI\Tools\efi-vars.txt'; Source = (Join-Path $PackageRoot 'payload\efi-vars.txt') }
        }
    }
    # Install every dependency before replacing any boot entry point.
    foreach ($root in $Roots) {
        $plan += [pscustomobject]@{ Root = $root; Relative = 'EFI\BOOT\BOOTX64.EFI'; Source = $menu }
    }
    foreach ($item in $plan) { $null = Assert-UpdatePath $item.Root $item.Relative }
    $plan
}

function Invoke-UpdatePlan($Plan, [string]$BackupDirectory, [scriptblock]$CheckTarget) {
    New-Item -ItemType Directory -Path $BackupDirectory -ErrorAction Stop | Out-Null
    $journal = @()
    foreach ($item in $Plan) {
        & $CheckTarget $item.Root
        $destination = Assert-UpdatePath $item.Root $item.Relative
        $exists = Test-Path -LiteralPath $destination -PathType Leaf
        if ((Test-Path -LiteralPath $destination) -and !$exists) { throw "Destination is not a file: $destination" }
        $backup = Join-Path $BackupDirectory ($journal.Count.ToString() + '.bak')
        $attributes = $null
        if ($exists) {
            $attributes = (Get-Item -LiteralPath $destination -Force).Attributes
            Copy-Item -LiteralPath $destination -Destination $backup
            Assert-UpdateCopy $destination $backup
        }
        $journal += [pscustomobject]@{ Root = $item.Root; Relative = $item.Relative; Destination = $destination; Source = $item.Source; Existed = $exists; Backup = $backup; Attributes = $attributes }
    }
    # Persist recovery information before any USB write.
    $journal | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $BackupDirectory 'restore-manifest.json') -Encoding UTF8
    $changed = @()
    try {
        foreach ($entry in $journal) {
            & $CheckTarget $entry.Root
            $null = Assert-UpdatePath $entry.Root $entry.Relative
            $changed += $entry
            New-Item -ItemType Directory -Path (Split-Path -Parent $entry.Destination) -Force | Out-Null
            if ($entry.Existed) { (Get-Item -LiteralPath $entry.Destination -Force).IsReadOnly = $false }
            Copy-Item -LiteralPath $entry.Source -Destination $entry.Destination -Force
            Assert-UpdateCopy $entry.Source $entry.Destination
            if ($entry.Existed) { (Get-Item -LiteralPath $entry.Destination -Force).Attributes = $entry.Attributes }
        }
    } catch {
        $failure = $_
        $rollbackErrors = @()
        [array]::Reverse($changed)
        foreach ($entry in $changed) {
            try {
                & $CheckTarget $entry.Root
                $null = Assert-UpdatePath $entry.Root $entry.Relative
                if (Test-Path -LiteralPath $entry.Destination -PathType Leaf) {
                    (Get-Item -LiteralPath $entry.Destination -Force).IsReadOnly = $false
                }
                if ($entry.Existed) {
                    Copy-Item -LiteralPath $entry.Backup -Destination $entry.Destination -Force
                    Assert-UpdateCopy $entry.Backup $entry.Destination
                    (Get-Item -LiteralPath $entry.Destination -Force).Attributes = $entry.Attributes
                } elseif (Test-Path -LiteralPath $entry.Destination -PathType Leaf) {
                    Remove-Item -LiteralPath $entry.Destination -Force
                }
            } catch { $rollbackErrors += $_.Exception.Message }
        }
        if ($rollbackErrors.Count) { throw "Update failed: $failure. Recovery incomplete: $($rollbackErrors -join '; '). Backups: $BackupDirectory" }
        throw "Update failed; changed files restored: $failure. Backups: $BackupDirectory"
    }
}

if ($LibraryOnly) { return }
try {
    $admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if (!$admin -and !$ValidateOnly) { throw 'Right-click Start-Update.cmd and choose Run as administrator.' }
    $manifest = Get-Content -LiteralPath (Join-Path $updatePackageRoot 'SHA256.json') -Raw | ConvertFrom-Json
    foreach ($name in @('menu.efi', 'EfiVarReview.efi')) {
        $expected = @($manifest | Where-Object path -eq "payload\$name")
        if ($expected.Count -ne 1 -or (Get-FileHash -LiteralPath (Join-Path $updatePackageRoot "payload\$name")).Hash -ne $expected[0].sha256) {
            throw "Package integrity check failed: $name"
        }
    }
    Write-Host 'Update an existing AnkhTech USB: install EFI menu + variable tool.' -ForegroundColor Cyan
    Write-Host 'Keeps partitions, WinPE, BCD, user files and existing efi-vars.txt. No ISO needed.'
    Get-Disk | Where-Object { $_.BusType -eq 'USB' } | Select-Object Number, FriendlyName, SerialNumber, Size | Format-Table | Out-Host
    if ($DiskNumber -lt 0) {
        $answer = Read-Host 'Existing AnkhTech USB disk number'
        if (![int]::TryParse($answer, [ref]$DiskNumber)) { throw 'Invalid disk number.' }
    }
    $selected = Get-Disk -Number $DiskNumber
    Assert-UpdateDisk $selected
    $backupBase = Join-Path $env:LOCALAPPDATA 'AnkhTechUsbUpdate'
    foreach ($path in @($updatePackageRoot, $backupBase)) {
        if ($path -notmatch '^[A-Za-z]:\\') { throw 'Keep the update package and backup directory on a local Windows drive.' }
        $partition = @(Get-Partition -DriveLetter $path.Substring(0, 1))
        if ($partition.Count -ne 1 -or $partition[0].DiskNumber -eq $DiskNumber) { throw 'Run this updater from the Windows drive, outside the target USB.' }
    }
    $roots = @()
    $hasAnkhTech = $false
    foreach ($partition in @(Get-Partition -DiskNumber $DiskNumber)) {
        if (!$partition.DriveLetter) { continue }
        $volume = $partition | Get-Volume
        if ($volume.FileSystem -notin @('FAT32', 'NTFS')) { continue }
        $root = $partition.DriveLetter + ':\'
        if (Test-Path -LiteralPath (Assert-UpdatePath $root 'sources\AnkhTechWinPE10.wim') -PathType Leaf) { $hasAnkhTech = $true }
        if ((Test-Path -LiteralPath (Assert-UpdatePath $root 'EFI\BOOT\BOOTX64.EFI') -PathType Leaf) -and
            ((Test-Path -LiteralPath (Join-Path $root 'EFI\Microsoft\Boot\BCD') -PathType Leaf) -or
             (Test-Path -LiteralPath (Join-Path $root 'Boot\BCD') -PathType Leaf))) { $roots += $root }
    }
    if (!$hasAnkhTech -or !$roots.Count) {
        throw 'No supported extracted AnkhTech WinPE 10 USB found. Its WinPE and EFI partitions need drive letters. ISO-only/Ventoy layouts are not supported.'
    }
    $plan = @(Get-UpdatePlan $roots $updatePackageRoot)
    Write-Host "TARGET: Disk $DiskNumber | $($selected.FriendlyName) | Serial: $($selected.SerialNumber)"
    $plan | Select-Object Root, Relative | Format-Table -AutoSize | Out-Host
    Write-Host 'Custom EFI files are unsigned. Secure Boot may reject them. Existing boot configuration is retained.'
    if ($ValidateOnly) { Write-Host 'VALIDATION COMPLETE. No USB files changed.'; return }
    $confirmation = "UPDATE DISK $DiskNumber"
    if ((Read-Host "Type exactly $confirmation to install; anything else cancels") -cne $confirmation) { Write-Host 'Cancelled. USB unchanged.'; return }
    $checkTarget = {
        param($Root)
        Assert-UpdateDisk (Get-Disk -Number $DiskNumber) $selected
        $mapped = @(Get-Partition -DriveLetter $Root.Substring(0, 1))
        if ($mapped.Count -ne 1 -or $mapped[0].DiskNumber -ne $DiskNumber) { throw 'USB drive-letter mapping changed.' }
    }
    New-Item -ItemType Directory -Path $backupBase -Force | Out-Null
    $backupDirectory = Join-Path $backupBase ((Get-Date -Format 'yyyyMMdd-HHmmss') + '-' + [Guid]::NewGuid().ToString('N'))
    Invoke-UpdatePlan $plan $backupDirectory $checkTarget
    Write-Host "UPDATE COMPLETE. Original files and restore manifest: $backupDirectory" -ForegroundColor Green
    Write-Host 'Safely eject and boot the USB in UEFI mode. Choose 2 for the EFI Variable Tool.'
} catch {
    Write-Host "UPDATE FAILED: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
