#Requires -Version 5.1
param(
    [switch]$TestOfflineBcd,
    [string]$ImageDrive = 'D:',
    [string]$BootDrive = 'F:',
    [string]$TestDirectory = $env:TEMP
)

# These checks use a synthetic disk and temporary directories. Only the optional
# BCD check invokes bcdedit, always against a separate offline store.
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\Setup-USB.ps1" -LibraryOnly
$checks = 0
function Assert-Rejected($Action) {
    $failed = $false
    try {
        & $Action
    } catch {
        $failed = $true
    }
    if (!$failed) {
        throw 'Expected rejection did not occur'
    }
    $script:checks++ 
}

# Target validation: only eligible USB disks, with unchanged identity.
$testDisk = [pscustomobject]@{
    Number = 99
    UniqueId = 'test'
    SerialNumber = 'test'
    FriendlyName = 'test'
    BusType = 'USB'
    Size = 32GB
    IsBoot = $false
    IsSystem = $false
    IsReadOnly = $false
    IsOffline = $false
}
Assert-Target $testDisk
$checks++
Assert-Rejected { Get-Layout 512MB }
Assert-Rejected { Get-Layout 2TB }
foreach ($field in @('IsBoot', 'IsSystem', 'IsReadOnly', 'IsOffline')) {
    $testDisk.$field = $true
    Assert-Rejected { Assert-Target $testDisk }
    $testDisk.$field = $false
}
$testDisk.BusType = 'SATA'
Assert-Rejected { Assert-Target $testDisk }
$testDisk.BusType = 'USB'
$changedDisk = $testDisk.PSObject.Copy()
$changedDisk.SerialNumber = 'changed'
Assert-Rejected { Assert-SameDisk $testDisk $changedDisk }
Assert-SameDisk $testDisk $testDisk
$checks++

# Layouts use marketed decimal capacities, not an imaginary 8 GiB on an 8 GB USB.
foreach ($capacity in @(8, 12, 16, 32, 64)) {
    foreach ($storage in @('None', '1', 'Remaining')) {
        $layout = Get-Layout ([UInt64]($capacity * 1000000000)) 3GB 100MB 0 $storage
        if ($layout.AnkhBytes -lt 3.3GB -or $layout.EfiBytes -lt 512MB -or
            ($layout.AnkhBytes + $layout.ToolsBytes + $layout.EfiBytes) -ne $layout.TotalBytes -or
            $layout.TotalBytes -gt ($capacity * 1000000000 - 4MB) -or
            $layout.AnkhBytes % 1MB -or $layout.ToolsBytes % 1MB -or $layout.EfiBytes % 1MB) {
            throw "Invalid layout for $capacity GB / $storage"
        }
        if ($storage -eq 'None' -and $layout.ToolsBytes -ne 0) { throw 'Unexpected storage partition' }
        if ($storage -eq '1' -and $layout.ToolsBytes -ne 1GB) { throw 'Wrong tools size' }
        $checks++
    }
}
$layout = Get-Layout 16GB 3GB 100MB 6 '0.5'
if ($layout.TotalBytes -ne 6GB -or $layout.UnallocatedBytes -ne 10GB -or $layout.ToolsBytes -ne 512MB) { throw 'Selected space ignored' }
$checks++
$largerEfi = Get-Layout 32GB 3GB 600MB
if ($largerEfi.EfiBytes -ne 664MB) { throw 'EFI payload not measured' }
$checks++
Assert-Rejected { Get-Layout 8000000000 7GB }
Assert-Rejected { Get-Layout 16GB 3GB 100MB 2 }
Assert-Rejected { Get-Layout 16GB 3GB 100MB 17 }
foreach ($invalid in @(-1, [double]::NaN, [double]::PositiveInfinity)) {
    Assert-Rejected { Get-Layout 16GB 3GB 100MB $invalid }
}
foreach ($invalid in @('-1', 'NaN', 'Infinity', 'oops', '0.1', '30')) {
    Assert-Rejected { Get-Layout 16GB 3GB 100MB 0 $invalid }
}
Assert-Rejected { Get-Layout 16GB 3GB 100MB 4 '1' }
Assert-Rejected { Get-Layout 16GB 1MB 1MB 1.5 'Remaining' }

# Exercise interactive choices without reading from a real console.
function Read-Host([string]$Prompt) {
    if (!$script:answers.Count) { throw "Unexpected prompt: $Prompt" }
    $script:answers.Dequeue()
}
$script:answers = [Collections.Generic.Queue[string]]::new()
foreach ($answer in @('bad', '99', '6', 'maybe', 'y', '999', '0.5')) { $script:answers.Enqueue($answer) }
$layout = Read-UsbLayout $testDisk 3GB 100MB -PromptForSpace
if ($layout.TotalBytes -ne 6GB -or $layout.ToolsBytes -ne 512MB -or $script:answers.Count) { throw 'Prompt retry/selection failed' }
$checks++
foreach ($answer in @('', '')) { $script:answers.Enqueue($answer) }
$layout = Read-UsbLayout $testDisk 3GB 100MB -PromptForSpace
if ($layout.ToolsBytes -ne 0 -or $layout.TotalBytes -lt 31GB -or $script:answers.Count) { throw 'Default choices failed' }
$checks++
$script:answers.Enqueue('y'); $script:answers.Enqueue('Remaining')
$layout = Read-UsbLayout $testDisk 3GB 100MB
if ($layout.AnkhBytes -ne $layout.MinimumAnkhBytes) { throw 'Remaining tools choice failed' }
$checks++
$script:answers.Enqueue('y'); $script:answers.Enqueue('')
$layout = Read-UsbLayout $testDisk 3GB 100MB -UseGiB 4.1
if ($layout.ToolsBytes -gt $layout.MaximumToolsBytes -or $layout.ToolsBytes -lt 256MB) { throw 'Small default tools size failed' }
$checks++
Remove-Item Function:\Read-Host

# Partition commands are mocked: these tests never touch any actual disk.
function New-Partition([int]$DiskNumber, [UInt64]$Size, [switch]$AssignDriveLetter) {
    $script:partitions.Add([pscustomobject]@{ DiskNumber = $DiskNumber; Size = $Size; DriveLetter = [char](82 + $script:partitions.Count) })
    $script:partitions[$script:partitions.Count - 1]
}
function Format-Volume {
    param([Parameter(ValueFromPipeline)]$Partition, [string]$FileSystem, [string]$NewFileSystemLabel, [switch]$Confirm)
    process { $script:formats.Add("${FileSystem}:$NewFileSystemLabel") }
}
foreach ($storage in @('None', '1')) {
    $script:partitions = [Collections.Generic.List[object]]::new()
    $script:formats = [Collections.Generic.List[string]]::new()
    $layout = Get-Layout 16GB 3GB 100MB 8 $storage
    $roots = New-UsbPartitions 99 $layout
    $expectedCount = if ($storage -eq 'None') { 2 } else { 3 }
    if ($script:partitions.Count -ne $expectedCount -or $script:formats.Count -ne $expectedCount -or
        @($script:partitions | Where-Object DiskNumber -ne 99).Count -or
        $script:partitions[0].Size -ne $layout.AnkhBytes -or $script:partitions[-1].Size -ne $layout.EfiBytes -or
        $script:formats[0] -ne 'NTFS:ANKHTECH' -or $script:formats[-1] -ne 'FAT32:EFI_BOOT' -or !$roots.EfiRoot) { throw 'Partition plan not respected' }
    if ($storage -eq 'None' -and $roots.StorageRoot) { throw 'Unexpected tools root' }
    if ($storage -eq '1' -and ($script:partitions[1].Size -ne 1GB -or $script:formats[1] -ne 'NTFS:TOOLS_ISOS' -or !$roots.StorageRoot)) { throw 'Tools partition incorrect' }
    $checks++
}
Remove-Item Function:\New-Partition, Function:\Format-Volume

# Parse the installer without executing its setup entry point.
$tokens = $null
$parseErrors = $null
$null = [Management.Automation.Language.Parser]::ParseFile("$PSScriptRoot\Setup-USB.ps1", [ref]$tokens, [ref]$parseErrors)
if ($parseErrors.Count) {
    throw ($parseErrors | Out-String)
}
$checks++

# Exercise optional config copying with ordinary folders standing in for a USB.
$configStage = Join-Path $TestDirectory ('AnkhConfigTest-' + [Guid]::NewGuid().ToString('N'))
$configPackage = Join-Path $configStage 'package'
$configUsb = Join-Path $configStage 'usb'
New-Item -ItemType Directory -Force -Path (Join-Path $configPackage 'payload'), (Join-Path $configUsb 'EFI\Tools') | Out-Null
# The optional list can be absent, and customized contents are copied verbatim.
Copy-EfiVariableList $configPackage $configUsb
if (Test-Path -LiteralPath (Join-Path $configUsb 'EFI\Tools\efi-vars.txt')) {
    throw 'Missing optional list unexpectedly created'
}
$checks++
$configInput = Join-Path $configPackage 'payload\efi-vars.txt'
[IO.File]::WriteAllText($configInput, "# custom list`r`nMyVariable`r`nPBRDevicePath`r`n", [Text.UTF8Encoding]::new($true))
Copy-EfiVariableList $configPackage $configUsb
Assert-FileCopy $configInput (Join-Path $configUsb 'EFI\Tools\efi-vars.txt')
$checks++
if ($TestOfflineBcd) {
    $stage = Join-Path $env:TEMP ('AnkhBcdTest-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $stage | Out-Null
    New-WinPeBcd "$stage\test.bcd" $ImageDrive $BootDrive
    $listing = Invoke-Bcd "$stage\test.bcd" @('/enum', 'all')
    if (($listing | Out-String) -notmatch 'AnkhTechWinPE10.wim') {
        throw 'BCD loader missing'
    }
    $listing | Set-Content "$PSScriptRoot\validation-bcd.txt"
    $checks++
}
"$checks checks passed; no disk formatting or firmware-variable changes." | Tee-Object -FilePath "$PSScriptRoot\validation-tests.txt"
