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
Assert-Rejected { Get-Layout 8GB }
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
