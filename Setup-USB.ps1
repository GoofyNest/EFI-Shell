#Requires -Version 5.1
[CmdletBinding()]
param(
    [string]$IsoPath,
    [int]$DiskNumber = -1,
    [double]$UseGiB = 0,
    [string]$ToolsSize = 'Ask',
    [switch]$ValidateOnly,
    [switch]$LibraryOnly
)

# Functions are kept above the entry point so Test-Setup.ps1 can load them
# with -LibraryOnly without selecting or modifying a disk.
$ErrorActionPreference = 'Stop'
$packageRoot = $PSScriptRoot

function Round-UpMiB([double]$Bytes) {
    [UInt64]([math]::Ceiling($Bytes / 1MB) * 1MB)
}

function Get-Layout([UInt64]$DiskSize, [UInt64]$SourceBytes = 0, [UInt64]$EfiSourceBytes = 0,
    [double]$UseGiB = 0, [string]$ToolsSize = 'None') {
    if ($DiskSize -lt 1GB) {
        throw 'USB capacity is too small. Select a larger drive.'
    }
    if ($DiskSize -ge 2TB) {
        throw 'This MBR layout supports disks smaller than 2 TiB only.'
    }
    if ([double]::IsNaN($UseGiB) -or [double]::IsInfinity($UseGiB) -or $UseGiB -lt 0) {
        throw 'USB space must be a positive GiB amount, or 0 for the whole drive.'
    }
    # Leave room for MBR, alignment and the disk tail. Marketed GB are decimal;
    # calculate against actual bytes instead of assuming an 8 GB USB has 8 GiB.
    $available = [UInt64]([math]::Floor(($DiskSize - 4MB) / 1MB) * 1MB)
    $budget = $available
    if ($UseGiB -gt 0) {
        $requested = $UseGiB * 1GB
        if ($requested -gt $available) {
            throw ('Requested space exceeds this USB. Maximum: {0:N2} GiB; use 0 for the whole drive.' -f ($available / 1GB))
        }
        $budget = [UInt64]([math]::Floor($requested / 1MB) * 1MB)
    }
    $minimumAnkh = Round-UpMiB ([math]::Max([double]1GB, $SourceBytes + [math]::Max([double]256MB, $SourceBytes * 0.1)))
    $efiBytes = Round-UpMiB ([math]::Max([double]512MB, $EfiSourceBytes + 64MB))
    if ($efiBytes -gt 32GB) { throw 'EFI payload exceeds the FAT32 partition limit.' }
    if ($budget -lt ($minimumAnkh + $efiBytes)) {
        throw ('The WinPE payload needs at least {0:N2} GiB including boot files and free-space allowance. Select more space or a larger USB.' -f (($minimumAnkh + $efiBytes) / 1GB))
    }
    $toolsBytes = [UInt64]0
    $choice = $ToolsSize.Trim()
    if ($choice -ieq 'Remaining' -or $choice -ieq 'All') {
        $toolsBytes = $budget - $minimumAnkh - $efiBytes
    } elseif ($choice -ine 'None') {
        $amount = [double]0
        if (![double]::TryParse($choice, [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$amount) -or
            [double]::IsNaN($amount) -or [double]::IsInfinity($amount) -or $amount -lt 0 -or $amount * 1GB -gt $budget) {
            throw 'Tools size must be None, Remaining, or a GiB number such as 0.5, 1 or 2.'
        }
        $toolsBytes = Round-UpMiB ($amount * 1GB)
    }
    if (($choice -ieq 'Remaining' -or $choice -ieq 'All') -and $toolsBytes -lt 256MB) {
        throw 'There is not enough room for a tools partition. Choose None or select more USB space.'
    }
    if ($toolsBytes -gt 0 -and $toolsBytes -lt 256MB) {
        throw 'A tools partition must be at least 0.25 GiB (256 MiB).'
    }
    if (($minimumAnkh + $efiBytes + $toolsBytes) -gt $budget) {
        throw 'The tools partition leaves too little room for WinPE. Reduce its size, choose None, or use more USB space.'
    }
    [pscustomobject]@{
        AnkhBytes = [UInt64]($budget - $efiBytes - $toolsBytes)
        EfiBytes = $efiBytes
        ToolsBytes = $toolsBytes
        TotalBytes = $budget
        UnallocatedBytes = $DiskSize - $budget
        MinimumAnkhBytes = $minimumAnkh
        MaximumToolsBytes = $budget - $minimumAnkh - $efiBytes
        SourceBytes = $SourceBytes
        EfiSourceBytes = $EfiSourceBytes
    }
}

function Assert-Target($Disk) {
    if ($Disk.BusType -ne 'USB') {
        throw 'Only USB disks are supported.'
    }
    if ($Disk.IsBoot -or $Disk.IsSystem) {
        throw 'Refusing the running Windows/system disk.'
    }
    if ($Disk.IsReadOnly -or $Disk.IsOffline) {
        throw 'USB is read-only or offline.'
    }
    if ($Disk.Size -lt 1GB -or $Disk.Size -ge 2TB) {
        throw 'Select a USB with at least 1 GiB usable capacity and less than 2 TiB.'
    }
}

function Read-UsbLayout($Disk, [UInt64]$SourceBytes, [UInt64]$EfiSourceBytes,
    [double]$UseGiB = 0, [string]$ToolsSize = 'Ask', [switch]$PromptForSpace) {
    $noStorage = Get-Layout $Disk.Size $SourceBytes $EfiSourceBytes $UseGiB 'None'
    Write-Host ('USB capacity: {0:N2} GB / {1:N2} GiB usable. Minimum WinPE + EFI: {2:N2} GiB.' -f
        ($Disk.Size / 1000000000), ($Disk.Size / 1GB), (($noStorage.MinimumAnkhBytes + $noStorage.EfiBytes) / 1GB))
    if ($PromptForSpace) {
        while ($true) {
            $answer = (Read-Host 'How much USB space should setup use? GiB number, or Enter for the whole drive').Trim()
            if (!$answer -or $answer -ieq 'All') { $UseGiB = 0; break }
            $amount = [double]0
            if ([double]::TryParse($answer, [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$amount)) {
                try { $noStorage = Get-Layout $Disk.Size $SourceBytes $EfiSourceBytes $amount 'None'; $UseGiB = $amount; break } catch { Write-Host $_.Exception.Message -ForegroundColor Yellow }
            } else { Write-Host 'Enter a GiB number such as 6, 8, 12 or 16, or press Enter.' -ForegroundColor Yellow }
        }
    }
    $noStorage = Get-Layout $Disk.Size $SourceBytes $EfiSourceBytes $UseGiB 'None'
    if ($ToolsSize -ine 'Ask') { return Get-Layout $Disk.Size $SourceBytes $EfiSourceBytes $UseGiB $ToolsSize }
    if ($noStorage.MaximumToolsBytes -lt 256MB) {
        Write-Host 'This selection only has room for WinPE and EFI. No separate tools partition will be created.'
        return $noStorage
    }
    while ($true) {
        $answer = (Read-Host 'Create a separate storage partition for spoofing tools / ISO files? [y/N]').Trim()
        if (!$answer -or $answer -match '^(n|no)$') { return $noStorage }
        if ($answer -match '^(y|yes)$') { break }
        Write-Host 'Enter Y or N.'
    }
    $default = [math]::Floor(([math]::Min([double]1GB, $noStorage.MaximumToolsBytes) / 1GB) * 1000) / 1000
    $defaultText = $default.ToString('0.###', [Globalization.CultureInfo]::InvariantCulture)
    Write-Host ('Tools storage can use 0.25 to {0:N2} GiB.' -f ($noStorage.MaximumToolsBytes / 1GB))
    while ($true) {
        $size = (Read-Host "Tools partition size in GiB [Enter = $defaultText]; Remaining = all space after WinPE; None = skip").Trim()
        if (!$size) { $size = $defaultText }
        try { return Get-Layout $Disk.Size $SourceBytes $EfiSourceBytes $UseGiB $size } catch { Write-Host $_.Exception.Message -ForegroundColor Yellow }
    }
}

function New-UsbPartitions([int]$DiskNumber, $Layout) {
    $partition = New-Partition -DiskNumber $DiskNumber -Size $Layout.AnkhBytes -AssignDriveLetter
    $null = $partition | Format-Volume -FileSystem NTFS -NewFileSystemLabel ANKHTECH -Confirm:$false
    $ankhRoot = $partition.DriveLetter + ':\'
    $storageRoot = $null
    if ($Layout.ToolsBytes -gt 0) {
        $partition = New-Partition -DiskNumber $DiskNumber -Size $Layout.ToolsBytes -AssignDriveLetter
        $null = $partition | Format-Volume -FileSystem NTFS -NewFileSystemLabel TOOLS_ISOS -Confirm:$false
        $storageRoot = $partition.DriveLetter + ':\'
    }
    $partition = New-Partition -DiskNumber $DiskNumber -Size $Layout.EfiBytes -AssignDriveLetter
    $null = $partition | Format-Volume -FileSystem FAT32 -NewFileSystemLabel EFI_BOOT -Confirm:$false
    [pscustomobject]@{ AnkhRoot = $ankhRoot; StorageRoot = $storageRoot; EfiRoot = $partition.DriveLetter + ':\' }
}

function Assert-SameDisk($Before, $Now) {
    Assert-Target $Now
    if ($Before.Number -ne $Now.Number -or
        $Before.UniqueId -ne $Now.UniqueId -or
        $Before.Size -ne $Now.Size -or
        $Before.SerialNumber -ne $Now.SerialNumber -or
        $Before.FriendlyName -ne $Now.FriendlyName) {
        throw 'USB identity changed; stopped without erasing it.'
    }
}

function Assert-SourceOutsideTarget([string]$Path, [int]$TargetNumber) {
    $fullPath = [IO.Path]::GetFullPath($Path)
    if ($fullPath -notmatch '^[A-Za-z]:\\') {
        throw 'Keep the installer and ISO on a local drive, not a network path.'
    }
    $sourcePartitions = @(Get-Partition -DriveLetter $fullPath.Substring(0, 1) -ErrorAction Stop)
    if ($sourcePartitions.Count -ne 1) {
        throw "Cannot identify source drive for $Path"
    }
    if ($sourcePartitions[0].DiskNumber -eq $TargetNumber) {
        throw 'Installer/ISO cannot be on the USB that will be erased. Move them to the Windows drive first.'
    }
}

function Invoke-Bcd([string]$Store, [string[]]$BcdArgs) {
    # Every call uses an explicit offline store; never changes the host boot store.
    $output = & "$env:windir\System32\bcdedit.exe" /store $Store @BcdArgs 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "BCD command failed: $($BcdArgs -join ' ') $output"
    }
    $output
}

function New-WinPeBcd([string]$Store, [string]$ImageDrive, [string]$BootDrive) {
    if (Test-Path -LiteralPath $Store) {
        throw 'BCD staging file already exists.'
    }
    $output = & "$env:windir\System32\bcdedit.exe" /createstore $Store 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "Cannot create offline BCD: $output"
    }
    $loader = '{ce20af21-3e3e-416f-9ba9-b42d1394bd86}'
    $null = Invoke-Bcd $Store @('/create', '{bootmgr}', '/d', 'AnkhTech WinPE 10')
    $null = Invoke-Bcd $Store @('/set', '{bootmgr}', 'device', "partition=$BootDrive")
    $null = Invoke-Bcd $Store @('/create', '{ramdiskoptions}', '/d', 'WinPE RAM disk')
    $null = Invoke-Bcd $Store @('/set', '{ramdiskoptions}', 'ramdisksdidevice', "partition=$ImageDrive")
    $null = Invoke-Bcd $Store @('/set', '{ramdiskoptions}', 'ramdisksdipath', '\boot\boot.sdi')
    $null = Invoke-Bcd $Store @('/create', $loader, '/d', 'AnkhTech WinPE 10', '/application', 'osloader')
    $device = 'ramdisk=[' + $ImageDrive + ']\sources\AnkhTechWinPE10.wim,{ramdiskoptions}'
    foreach ($element in @('device', 'osdevice')) {
        $null = Invoke-Bcd $Store @('/set', $loader, $element, $device)
    }
    foreach ($pair in @(
            @('path', '\Windows\System32\Boot\winload.efi'),
            @('systemroot', '\Windows'),
            @('winpe', 'yes'),
            @('detecthal', 'yes'),
            @('bootmenupolicy', 'Legacy')
        )) {
        $null = Invoke-Bcd $Store @('/set', $loader, $pair[0], $pair[1])
    }
    $null = Invoke-Bcd $Store @('/default', $loader)
    $null = Invoke-Bcd $Store @('/displayorder', $loader)
    $null = Invoke-Bcd $Store @('/timeout', '5')
    $null = Invoke-Bcd $Store @('/set', '{bootmgr}', 'displaybootmenu', 'yes')
}

function Copy-Tree([string]$Source, [string]$Destination, [string]$Log, [switch]$ExcludeWin11) {
    $arguments = @($Source, $Destination, '/E', '/COPY:DAT', '/DCOPY:DAT', '/R:1', '/W:1', '/XJ', '/NFL', '/NDL', '/NP', "/LOG+:$Log")
    if ($ExcludeWin11) {
        $arguments += @('/XF', 'AnkhTechWinPE11.wim')
    }
    & "$env:windir\System32\robocopy.exe" @arguments | Out-Host
    if ($LASTEXITCODE -ge 8) {
        throw "Copy failed; see $Log"
    }
}

function Assert-FileCopy([string]$Source, [string]$Destination) {
    if (!(Test-Path -LiteralPath $Destination -PathType Leaf)) {
        throw "Missing destination: $Destination"
    }
    if ((Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash -ne (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash) {
        throw "Hash mismatch: $Destination"
    }
}

function Copy-EfiVariableList([string]$PackageDirectory, [string]$DestinationRoot) {
    # This file is intentionally editable. Verify the copy against the user's
    # current contents instead of requiring a fixed package checksum.
    $source = Join-Path $PackageDirectory 'payload\efi-vars.txt'
    if (!(Test-Path -LiteralPath $source -PathType Leaf)) {
        return
    }
    $destination = Join-Path $DestinationRoot 'EFI\Tools\efi-vars.txt'
    Copy-Item -LiteralPath $source -Destination $destination -Force
    Assert-FileCopy $source $destination
}

# Installer entry point: preflight, confirmation, partitioning, copy, verification.
if ($LibraryOnly) {
    return
}
$mountedHere = $false
$transcribing = $false
$destructiveStarted = $false
$isoFile = $null
$runDirectory = $null
try {
    # Check privileges, required commands, and executable integrity first.
    $admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if (!$admin -and !$ValidateOnly) {
        throw 'Right-click Start-Setup.cmd and choose Run as administrator.'
    }
    foreach ($command in @('Get-Disk', 'Get-Partition', 'Clear-Disk', 'Initialize-Disk', 'New-Partition', 'Format-Volume', 'Mount-DiskImage', 'Get-FileHash')) {
        $null = Get-Command $command -ErrorAction Stop
    }
    foreach ($name in @('menu.efi', 'EfiVarReview.efi')) {
        $file = Join-Path $packageRoot "payload\$name"
        $expected = if ($name -eq 'menu.efi') {
            '5D56D724C612A74C0C6003DDC82A43172D0A0D984EC47D620D3E97E7659E3E05'
        } else {
            '86E0FDBB2C82F92CC7CB2AFB79B7156316EF6CB8855F602C3038BC247DDE2D0D'
        }
        if ((Get-FileHash -LiteralPath $file).Hash -ne $expected) {
            throw "Package file failed integrity check: $name"
        }
    }

    # Resolve the ISO and target; source files must live outside the target disk.
    Write-Host 'AnkhTech WinPE 10 + EFI Variable Tool USB Setup' -ForegroundColor Cyan
    Write-Host 'The selected USB will be ERASED. No automatic firmware-variable deletion.'
    if (!$IsoPath) {
        $IsoPath = (Read-Host 'Full path to your AnkhTech.WinPE.V15.iso').Trim().Trim('"')
    }
    $isoFile = (Resolve-Path -LiteralPath $IsoPath).Path
    if ([IO.Path]::GetExtension($isoFile) -ne '.iso') {
        throw 'Select an ISO file.'
    }
    $drives = @(Get-Disk | Where-Object { $_.BusType -eq 'USB' -and !$_.IsBoot -and !$_.IsSystem -and !$_.IsReadOnly -and !$_.IsOffline -and $_.Size -ge 1GB -and $_.Size -lt 2TB })
    if (!$drives.Count) {
        throw 'No eligible USB disks found.'
    }
    $drives | Select-Object Number, FriendlyName, SerialNumber, @{
        N = 'GiB'
        E = { [math]::Round($_.Size / 1GB, 2) }
    }, PartitionStyle | Format-Table -AutoSize | Out-Host
    if ($DiskNumber -lt 0) {
        $answer = Read-Host 'USB disk number'
        if (![int]::TryParse($answer, [ref]$DiskNumber)) {
            throw 'Invalid disk number.'
        }
    }
    $selectedDisk = Get-Disk -Number $DiskNumber
    Assert-Target $selectedDisk
    Assert-SourceOutsideTarget $isoFile $DiskNumber
    Assert-SourceOutsideTarget $packageRoot $DiskNumber
    $reportRoot = Join-Path $env:LOCALAPPDATA 'AnkhTechUsbSetup'
    Assert-SourceOutsideTarget $reportRoot $DiskNumber
    $runDirectory = Join-Path $reportRoot ((Get-Date -Format 'yyyyMMdd-HHmmss') + '-' + [Guid]::NewGuid().ToString('N').Substring(0, 6))
    New-Item -ItemType Directory -Path $runDirectory -Force | Out-Null
    Start-Transcript -LiteralPath (Join-Path $runDirectory 'setup.log') | Out-Null
    $transcribing = $true

    # Mount only for reading, and verify the expected WinPE 10 payload.
    $image = Get-DiskImage -ImagePath $isoFile
    if (!$image.Attached) {
        $image = Mount-DiskImage -ImagePath $isoFile -PassThru
        $mountedHere = $true
    }
    $isoVolume = @($image | Get-Volume)
    if ($isoVolume.Count -ne 1 -or !$isoVolume[0].DriveLetter) {
        throw 'ISO does not expose one mounted filesystem.'
    }
    $isoRoot = $isoVolume[0].DriveLetter + ':\'
    foreach ($relative in @('sources\AnkhTechWinPE10.wim', 'efi\boot\bootx64.efi', 'boot\boot.sdi', 'efi\microsoft\boot')) {
        if (!(Test-Path -LiteralPath (Join-Path $isoRoot $relative))) {
            throw "Unsupported ISO: missing $relative. Expected AnkhTech WinPE V15."
        }
    }
    $sourceFiles = @(Get-ChildItem -LiteralPath $isoRoot -File -Recurse | Where-Object Name -ne 'AnkhTechWinPE11.wim')
    $sourceBytes = ($sourceFiles | Measure-Object Length -Sum).Sum
    $efiFiles = @(Get-ChildItem -LiteralPath (Join-Path $isoRoot 'efi') -File -Recurse)
    $efiFiles += Get-Item -LiteralPath (Join-Path $isoRoot 'boot\boot.sdi'), (Join-Path $isoRoot 'efi\boot\bootx64.efi')
    $efiFiles += Get-ChildItem -LiteralPath (Join-Path $packageRoot 'payload') -File
    if (@($efiFiles | Where-Object Length -ge 4GB).Count) {
        throw 'An EFI boot file exceeds the FAT32 file-size limit.'
    }
    $efiSourceBytes = ($efiFiles | Measure-Object Length -Sum).Sum
    $effectiveTools = if ($ValidateOnly -and $ToolsSize -ieq 'Ask') { 'None' } else { $ToolsSize }
    $promptForSpace = !$ValidateOnly -and !$PSBoundParameters.ContainsKey('UseGiB')
    $layout = Read-UsbLayout $selectedDisk $sourceBytes $efiSourceBytes $UseGiB $effectiveTools -PromptForSpace:$promptForSpace
    Write-Host "TARGET: Disk $DiskNumber | $($selectedDisk.FriendlyName) | Serial: $($selectedDisk.SerialNumber)" -ForegroundColor Yellow
    Get-Partition -DiskNumber $DiskNumber -ErrorAction SilentlyContinue | Select-Object PartitionNumber, DriveLetter, Size | Format-Table | Out-Host
    Write-Host ('New MBR layout: ANKHTECH {0:N2} GiB NTFS; EFI_BOOT {1:N0} MiB FAT32.' -f ($layout.AnkhBytes / 1GB), ($layout.EfiBytes / 1MB))
    if ($layout.ToolsBytes) { Write-Host ('TOOLS_ISOS: {0:N2} GiB NTFS.' -f ($layout.ToolsBytes / 1GB)) } else { Write-Host 'Separate tools storage: none.' }
    Write-Host ('Total allocated: {0:N2} GiB. Unallocated: {1:N2} GiB. ALL existing USB partitions are erased, including space left unallocated.' -f ($layout.TotalBytes / 1GB), ($layout.UnallocatedBytes / 1GB))
    $layout | ConvertTo-Json | Set-Content (Join-Path $runDirectory 'layout.json')
    Write-Host 'Menu: 1/Enter = AnkhTech WinPE 10; 2 = EFI Variable Tool v3 (review or clear all).'
    Write-Host 'EFI tool: Y immediately deletes the displayed variable. NO BACKUPS. Firmware protections remain.'
    if ($ValidateOnly) {
        Write-Host 'VALIDATION ONLY: no USB files, partitions or boot configuration changed.'
        return
    }

    # No USB changes occur before the typed confirmation and identity recheck.
    $confirmation = "ERASE DISK $DiskNumber"
    if ((Read-Host "Type exactly $confirmation to erase this USB; any other answer cancels") -cne $confirmation) {
        Write-Host 'Cancelled. USB unchanged.'
        return
    }
    Assert-SameDisk $selectedDisk (Get-Disk -Number $DiskNumber)
    $destructiveStarted = $true
    # The only disk wipe in the installer, gated by identity checks and typed confirmation.
    Clear-Disk -Number $DiskNumber -RemoveData -RemoveOEM -Confirm:$false
    Initialize-Disk -Number $DiskNumber -PartitionStyle MBR | Out-Null
    $roots = New-UsbPartitions $DiskNumber $layout
    $ankhRoot = $roots.AnkhRoot
    $storageRoot = $roots.StorageRoot
    $efiRoot = $roots.EfiRoot

    # Install WinPE and put the same menu, tool, and custom list on both
    # bootable partitions. Optional tools storage remains available for user files.
    Write-Host 'Copying WinPE 10 and shared programs; WinPE 11 is excluded...'
    Copy-Tree $isoRoot $ankhRoot (Join-Path $runDirectory 'copy.log') -ExcludeWin11
    Copy-Tree (Join-Path $isoRoot 'efi') (Join-Path $efiRoot 'efi') (Join-Path $runDirectory 'copy.log')
    New-Item -ItemType Directory -Path (Join-Path $efiRoot 'boot') -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $isoRoot 'boot\boot.sdi') -Destination (Join-Path $efiRoot 'boot\boot.sdi')
    $store = Join-Path $runDirectory 'usb.bcd'
    New-WinPeBcd $store $ankhRoot.Substring(0, 2) $efiRoot.Substring(0, 2)
    foreach ($destination in @($ankhRoot, $efiRoot)) {
        foreach ($directory in @('EFI\BOOT', 'EFI\AnkhTech', 'EFI\Tools', 'EFI\Microsoft\Boot', 'Boot')) {
            New-Item -ItemType Directory -Path (Join-Path $destination $directory) -Force | Out-Null
        }
        Copy-Item -LiteralPath (Join-Path $isoRoot 'efi\boot\bootx64.efi') -Destination (Join-Path $destination 'EFI\AnkhTech\BOOTX64.EFI')
        $bootPath = Join-Path $destination 'EFI\BOOT\BOOTX64.EFI'
        if (Test-Path -LiteralPath $bootPath) {
            (Get-Item -LiteralPath $bootPath).IsReadOnly = $false
        }
        Copy-Item -LiteralPath (Join-Path $packageRoot 'payload\menu.efi') -Destination $bootPath -Force
        Copy-Item -LiteralPath (Join-Path $packageRoot 'payload\EfiVarReview.efi') -Destination (Join-Path $destination 'EFI\Tools\EfiVarReview.efi') -Force
        Copy-EfiVariableList $packageRoot $destination
        foreach ($relative in @('EFI\Microsoft\Boot\BCD', 'Boot\BCD')) {
            $destinationFile = Join-Path $destination $relative
            if (Test-Path -LiteralPath $destinationFile) {
                (Get-Item -LiteralPath $destinationFile).IsReadOnly = $false
            }
            Copy-Item -LiteralPath $store -Destination $destinationFile -Force
            Assert-FileCopy $store $destinationFile
        }
        Assert-FileCopy (Join-Path $packageRoot 'payload\menu.efi') $bootPath
        Assert-FileCopy (Join-Path $packageRoot 'payload\EfiVarReview.efi') (Join-Path $destination 'EFI\Tools\EfiVarReview.efi')
        Assert-FileCopy (Join-Path $isoRoot 'efi\boot\bootx64.efi') (Join-Path $destination 'EFI\AnkhTech\BOOTX64.EFI')
    }

    # Compare all unchanged ISO files; replacement boot files were checked above.
    Write-Host 'Verifying copied files against the ISO. This can take several minutes...'
    $verified = 0
    foreach ($file in $sourceFiles) {
        $relative = $file.FullName.Substring($isoRoot.Length)
        if ($relative -in @('efi\boot\bootx64.efi', 'efi\microsoft\boot\bcd', 'boot\bcd')) {
            continue
        }
        Assert-FileCopy $file.FullName (Join-Path $ankhRoot $relative)
        $verified++
        Write-Progress -Activity 'Verifying USB files' -Status "$verified / $($sourceFiles.Count)" -PercentComplete ($verified * 100 / $sourceFiles.Count)
    }
    Write-Progress -Activity 'Verifying USB files' -Completed
    Invoke-Bcd (Join-Path $efiRoot 'EFI\Microsoft\Boot\BCD') @('/enum', 'all') | Out-File (Join-Path $runDirectory 'bcd-final.txt')
    [pscustomobject]@{
        success = $true
        disk = $DiskNumber
        serial = $selectedDisk.SerialNumber
        ankh = $ankhRoot
        tools = $storageRoot
        efi = $efiRoot
        layout = $layout
        isoFilesHashVerified = $verified
        windows11Included = $false
        firmwareVariablesModified = $false
        bootTested = $false
    } | ConvertTo-Json | Set-Content (Join-Path $runDirectory 'result.json')
    Write-Host "SETUP COMPLETE. AnkhTech: $ankhRoot  Storage: $storageRoot  EFI: $efiRoot" -ForegroundColor Green
    Write-Host 'Safely eject, then boot the USB in UEFI mode. Disable Secure Boot before using the unsigned EFI menu and variable-removal tool.'
} catch {
    Write-Host "FAILED: $($_.Exception.Message)" -ForegroundColor Red
    if ($destructiveStarted) {
        Write-Warning 'The USB may be partially prepared. Do not treat it as successfully installed.'
    }
    if ($runDirectory) {
        [pscustomobject]@{
            success = $false
            error = $_.Exception.Message
            usbChangesStarted = $destructiveStarted
        } | ConvertTo-Json | Set-Content (Join-Path $runDirectory 'result.json')
    }
    exit 1
} finally {
    if ($mountedHere -and $isoFile) {
        Dismount-DiskImage -ImagePath $isoFile -ErrorAction SilentlyContinue | Out-Null
    }
    if ($transcribing) {
        Stop-Transcript | Out-Null
    }
    if ($runDirectory) {
        Write-Host "Logs: $runDirectory"
    }
}
