#Requires -Version 5.1
param([string]$TestDirectory = $env:TEMP)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\Update-USB.ps1" -LibraryOnly
$checks = 0
function Check($Condition, [string]$Message) {
    if (!$Condition) { throw $Message }
    $script:checks++
}
function Reject([scriptblock]$Action) {
    $rejected = $false
    try { & $Action | Out-Null } catch { $rejected = $true }
    Check $rejected 'Expected rejection.'
}
# Only synthetic disks and temporary files. Never selects or writes a real USB.
$disk = [pscustomobject]@{ Number = 99; UniqueId = 'test'; SerialNumber = 'test'; FriendlyName = 'test'; Size = 8GB; BusType = 'USB'; IsBoot = $false; IsSystem = $false; IsOffline = $false; IsReadOnly = $false }
Assert-UpdateDisk $disk
$checks++
foreach ($field in @('IsBoot', 'IsSystem', 'IsOffline', 'IsReadOnly')) {
    $disk.$field = $true
    Reject { Assert-UpdateDisk $disk }
    $disk.$field = $false
}
$disk.BusType = 'SATA'
Reject { Assert-UpdateDisk $disk }
$disk.BusType = 'USB'
$other = $disk.PSObject.Copy()
$other.UniqueId = 'changed'
Reject { Assert-UpdateDisk $other $disk }
foreach ($name in @('Update-USB.ps1', 'Test-Update.ps1')) {
    $tokens = $null
    $errors = $null
    $null = [Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot $name), [ref]$tokens, [ref]$errors)
    Check (!$errors.Count) "Syntax error in $name"
}
$scratch = Join-Path $TestDirectory ('efi-update-tests-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $scratch | Out-Null
# Signature stub is used only for the synthetic original loader below.
function Get-AuthenticodeSignature { param([string]$LiteralPath) [pscustomobject]@{ SignerCertificate = [pscustomobject]@{ Subject = 'CN=Test, O=Microsoft Corporation' } } }
try {
    $root = Join-Path $scratch 'usb'
    foreach ($directory in @('EFI\BOOT', 'EFI\Microsoft\Boot', 'EFI\Tools', 'sources')) {
        New-Item -ItemType Directory -Path (Join-Path $root $directory) -Force | Out-Null
    }
    $boot = Join-Path $root 'EFI\BOOT\BOOTX64.EFI'
    $chain = Join-Path $root 'EFI\AnkhTech\BOOTX64.EFI'
    $tool = Join-Path $root 'EFI\Tools\EfiVarReview.efi'
    $list = Join-Path $root 'EFI\Tools\efi-vars.txt'
    $bcd = Join-Path $root 'EFI\Microsoft\Boot\BCD'
    Set-Content -LiteralPath $boot 'original-loader'
    Set-Content -LiteralPath $bcd 'original-bcd'
    Set-Content -LiteralPath $list 'UserCustomName'
    $originalHash = (Get-FileHash -LiteralPath $boot).Hash
    $bcdHash = (Get-FileHash -LiteralPath $bcd).Hash
    $listHash = (Get-FileHash -LiteralPath $list).Hash
    (Get-Item -LiteralPath $boot).IsReadOnly = $true
    Reject { Assert-UpdatePath $root '..\outside' }
    $plan = @(Get-UpdatePlan @($root) $PSScriptRoot)
    Check ($plan.Count -eq 3) 'Expected loader preservation, tool and menu.'
    Check ($plan[-1].Relative -eq 'EFI\BOOT\BOOTX64.EFI') 'Menu must be copied last.'
    Check (!(Test-Path -LiteralPath $tool)) 'Planning wrote to USB.'
    Invoke-UpdatePlan $plan (Join-Path $scratch 'backup1') { param($Root) }
    Check ((Get-FileHash -LiteralPath $chain).Hash -eq $originalHash) 'Original bootloader not preserved.'
    Check ((Get-FileHash -LiteralPath $boot).Hash -eq (Get-FileHash -LiteralPath (Join-Path $PSScriptRoot 'payload\menu.efi')).Hash) 'Menu not installed.'
    Check ((Get-FileHash -LiteralPath $list).Hash -eq $listHash) 'Custom list changed.'
    Check ((Get-FileHash -LiteralPath $bcd).Hash -eq $bcdHash) 'BCD changed.'
    Check ((Get-Item -LiteralPath $boot).IsReadOnly) 'Original attributes lost.'
    Check (Test-Path -LiteralPath (Join-Path $scratch 'backup1\restore-manifest.json')) 'Recovery manifest missing.'
    $plan = @(Get-UpdatePlan @($root) $PSScriptRoot)
    Check ($plan.Count -eq 2) 'Repeat update must preserve the saved loader and custom list.'
    Invoke-UpdatePlan $plan (Join-Path $scratch 'backup2') { param($Root) }
    Check ((Get-FileHash -LiteralPath $chain).Hash -eq $originalHash) 'Repeat update overwrote saved loader.'
    Remove-Item -LiteralPath $list
    $plan = @(Get-UpdatePlan @($root) $PSScriptRoot)
    Check ($plan.Count -eq 3) 'Missing custom list should receive defaults.'
    $beforeTool = (Get-FileHash -LiteralPath $tool).Hash
    $beforeBoot = (Get-FileHash -LiteralPath $boot).Hash
    $plan[-1].Source = Join-Path $scratch 'missing-source'
    Reject { Invoke-UpdatePlan $plan (Join-Path $scratch 'backup3') { param($Root) } }
    Check ((Get-FileHash -LiteralPath $tool).Hash -eq $beforeTool) 'Rollback failed to restore tool.'
    Check ((Get-FileHash -LiteralPath $boot).Hash -eq $beforeBoot) 'Rollback failed to restore bootloader.'
    Check (!(Test-Path -LiteralPath $list)) 'Rollback failed to remove newly created list.'
    Check ((Get-Item -LiteralPath $boot).IsReadOnly) 'Rollback lost attributes.'
    Reject { Invoke-UpdatePlan $plan (Join-Path $scratch 'backup4') { param($Root) throw 'USB identity changed' } }
    Check ((Get-FileHash -LiteralPath $boot).Hash -eq $beforeBoot) 'Identity failure modified USB.'
    Remove-Item -LiteralPath $chain -Force
    Reject { Get-UpdatePlan @($root) $PSScriptRoot }
    (Get-Item -LiteralPath $boot).IsReadOnly = $false
    Set-Content -LiteralPath $boot 'unknown third-party loader'
    function Get-AuthenticodeSignature { param([string]$LiteralPath) [pscustomobject]@{ SignerCertificate = $null } }
    Reject { Get-UpdatePlan @($root) $PSScriptRoot }
    Write-Host "$checks updater checks passed. Synthetic disks/files only."
} finally {
    # Resolve and constrain the recursive cleanup to this test's unique directory.
    $resolvedScratch = [IO.Path]::GetFullPath($scratch)
    $resolvedParent = [IO.Path]::GetFullPath($TestDirectory).TrimEnd('\') + '\'
    if (!$resolvedScratch.StartsWith($resolvedParent, [StringComparison]::OrdinalIgnoreCase) -or
        (Split-Path -Leaf $resolvedScratch) -notlike 'efi-update-tests-*') { throw 'Unsafe test cleanup path.' }
    Remove-Item -LiteralPath $resolvedScratch -Recurse -Force
}
