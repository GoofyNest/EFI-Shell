#Requires -Version 5.1
[CmdletBinding()]
param([string]$IsoPath,[int]$DiskNumber=-1,[switch]$ValidateOnly,[switch]$LibraryOnly)
$ErrorActionPreference='Stop'
$packageRoot=$PSScriptRoot

function Get-Layout([UInt64]$DiskSize) {
    if($DiskSize -lt 20GB) {throw 'USB must have at least 20 GiB usable capacity; a 32 GB USB is recommended.'}
    if($DiskSize -ge 2TB) {throw 'This MBR layout supports disks smaller than 2 TiB only.'}
    [pscustomobject]@{AnkhBytes=8GB;EfiBytes=512MB;ToolsEstimate=$DiskSize-8GB-512MB-3MB}
}
function Assert-Target($Disk) {
    if($Disk.BusType -ne 'USB') {throw 'Only USB disks are supported.'}
    if($Disk.IsBoot -or $Disk.IsSystem) {throw 'Refusing the running Windows/system disk.'}
    if($Disk.IsReadOnly -or $Disk.IsOffline) {throw 'USB is read-only or offline.'}
    $null=Get-Layout $Disk.Size
}
function Assert-SameDisk($Before,$Now) {
    Assert-Target $Now
    if($Before.Number -ne $Now.Number -or $Before.UniqueId -ne $Now.UniqueId -or $Before.Size -ne $Now.Size -or $Before.SerialNumber -ne $Now.SerialNumber -or $Before.FriendlyName -ne $Now.FriendlyName) {throw 'USB identity changed; stopped without erasing it.'}
}
function Assert-SourceOutsideTarget([string]$Path,[int]$TargetNumber) {
    $full=[IO.Path]::GetFullPath($Path)
    if($full -notmatch '^[A-Za-z]:\\') {throw 'Keep the installer and ISO on a local drive, not a network path.'}
    $parts=@(Get-Partition -DriveLetter $full.Substring(0,1) -ErrorAction Stop)
    if($parts.Count -ne 1) {throw "Cannot identify source drive for $Path"}
    if($parts[0].DiskNumber -eq $TargetNumber) {throw 'Installer/ISO cannot be on the USB that will be erased. Move them to the Windows drive first.'}
}
function Invoke-Bcd([string]$Store,[string[]]$BcdArgs) {
    # Every call uses an explicit offline store; never changes the host boot store.
    $output=& "$env:windir\System32\bcdedit.exe" /store $Store @BcdArgs 2>&1
    if($LASTEXITCODE -ne 0) {throw "BCD command failed: $($BcdArgs -join ' ') $output"}
    $output
}
function New-WinPeBcd([string]$Store,[string]$ImageDrive,[string]$BootDrive) {
    if(Test-Path -LiteralPath $Store) {throw 'BCD staging file already exists.'}
    $output=& "$env:windir\System32\bcdedit.exe" /createstore $Store 2>&1
    if($LASTEXITCODE -ne 0) {throw "Cannot create offline BCD: $output"}
    $loader='{ce20af21-3e3e-416f-9ba9-b42d1394bd86}'
    $null=Invoke-Bcd $Store @('/create','{bootmgr}','/d','AnkhTech WinPE 10')
    $null=Invoke-Bcd $Store @('/set','{bootmgr}','device',"partition=$BootDrive")
    $null=Invoke-Bcd $Store @('/create','{ramdiskoptions}','/d','WinPE RAM disk')
    $null=Invoke-Bcd $Store @('/set','{ramdiskoptions}','ramdisksdidevice',"partition=$ImageDrive")
    $null=Invoke-Bcd $Store @('/set','{ramdiskoptions}','ramdisksdipath','\boot\boot.sdi')
    $null=Invoke-Bcd $Store @('/create',$loader,'/d','AnkhTech WinPE 10','/application','osloader')
    $device='ramdisk=['+$ImageDrive+']\sources\AnkhTechWinPE10.wim,{ramdiskoptions}'
    foreach($element in @('device','osdevice')) {$null=Invoke-Bcd $Store @('/set',$loader,$element,$device)}
    foreach($pair in @(@('path','\Windows\System32\Boot\winload.efi'),@('systemroot','\Windows'),@('winpe','yes'),@('detecthal','yes'),@('bootmenupolicy','Legacy'))) {$null=Invoke-Bcd $Store @('/set',$loader,$pair[0],$pair[1])}
    $null=Invoke-Bcd $Store @('/default',$loader)
    $null=Invoke-Bcd $Store @('/displayorder',$loader)
    $null=Invoke-Bcd $Store @('/timeout','5')
    $null=Invoke-Bcd $Store @('/set','{bootmgr}','displaybootmenu','yes')
}
function Copy-Tree([string]$Source,[string]$Destination,[string]$Log,[switch]$ExcludeWin11) {
    $arguments=@($Source,$Destination,'/E','/COPY:DAT','/DCOPY:DAT','/R:1','/W:1','/XJ','/NFL','/NDL','/NP',"/LOG+:$Log")
    if($ExcludeWin11) {$arguments+=@('/XF','AnkhTechWinPE11.wim')}
    & "$env:windir\System32\robocopy.exe" @arguments | Out-Host
    if($LASTEXITCODE -ge 8) {throw "Copy failed; see $Log"}
}
function Assert-FileCopy([string]$Source,[string]$Destination) {
    if(!(Test-Path -LiteralPath $Destination -PathType Leaf)) {throw "Missing destination: $Destination"}
    if((Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash -ne (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash) {throw "Hash mismatch: $Destination"}
}
function Copy-EfiVariableList([string]$PackageDirectory,[string]$DestinationRoot) {
    $source=Join-Path $PackageDirectory 'payload\efi-vars.txt'
    if(!(Test-Path -LiteralPath $source -PathType Leaf)) {return}
    $destination=Join-Path $DestinationRoot 'EFI\Tools\efi-vars.txt'
    Copy-Item -LiteralPath $source -Destination $destination -Force
    Assert-FileCopy $source $destination
}
if($LibraryOnly) {return}
$mountedHere=$false;$transcribing=$false;$destructiveStarted=$false;$iso=$null;$run=$null
try {
    $admin=([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if(!$admin -and !$ValidateOnly) {throw 'Right-click Start-Setup.cmd and choose Run as administrator.'}
    foreach($command in @('Get-Disk','Get-Partition','Clear-Disk','Initialize-Disk','New-Partition','Format-Volume','Mount-DiskImage','Get-FileHash')) {$null=Get-Command $command -ErrorAction Stop}
    foreach($name in @('menu.efi','EfiVarReview.efi')) {
        $file=Join-Path $packageRoot "payload\$name"
        $expected=if($name -eq 'menu.efi') {'62D76640057EE7BBDC6BA938E2ED918B4AC35742AF41064568C23B7FEF6E474C'} else {'BA172EF4D49B1AE27054C6FF2328D92BE3CB8E2269CF099A0C705EB77AAF7F1B'}
        if((Get-FileHash -LiteralPath $file).Hash -ne $expected) {throw "Package file failed integrity check: $name"}
    }
    Write-Host 'AnkhTech WinPE 10 + EFI Variable Tool USB Setup' -ForegroundColor Cyan
    Write-Host 'The selected USB will be ERASED. No automatic firmware-variable deletion.'
    if(!$IsoPath) {$IsoPath=(Read-Host 'Full path to your AnkhTech.WinPE.V15.iso').Trim().Trim('"')}
    $iso=(Resolve-Path -LiteralPath $IsoPath).Path
    if([IO.Path]::GetExtension($iso) -ne '.iso') {throw 'Select an ISO file.'}
    $drives=@(Get-Disk | Where-Object {$_.BusType -eq 'USB' -and !$_.IsBoot -and !$_.IsSystem -and $_.Size -ge 20GB})
    if(!$drives.Count) {throw 'No eligible USB disks found.'}
    $drives | Select-Object Number,FriendlyName,SerialNumber,@{N='GiB';E={[math]::Round($_.Size/1GB,2)}},PartitionStyle | Format-Table -AutoSize | Out-Host
    if($DiskNumber -lt 0) {$answer=Read-Host 'USB disk number'; if(![int]::TryParse($answer,[ref]$DiskNumber)) {throw 'Invalid disk number.'}}
    $selected=Get-Disk -Number $DiskNumber;Assert-Target $selected
    Assert-SourceOutsideTarget $iso $DiskNumber;Assert-SourceOutsideTarget $packageRoot $DiskNumber
    $reportRoot=Join-Path $env:LOCALAPPDATA 'AnkhTechUsbSetup'
    Assert-SourceOutsideTarget $reportRoot $DiskNumber
    $run=Join-Path $reportRoot ((Get-Date -Format 'yyyyMMdd-HHmmss')+'-'+[Guid]::NewGuid().ToString('N').Substring(0,6))
    New-Item -ItemType Directory -Path $run -Force | Out-Null
    Start-Transcript -LiteralPath (Join-Path $run 'setup.log') | Out-Null;$transcribing=$true
    $image=Get-DiskImage -ImagePath $iso
    if(!$image.Attached) {$image=Mount-DiskImage -ImagePath $iso -PassThru;$mountedHere=$true}
    $isoVolume=@($image | Get-Volume)
    if($isoVolume.Count -ne 1 -or !$isoVolume[0].DriveLetter) {throw 'ISO does not expose one mounted filesystem.'}
    $isoRoot=$isoVolume[0].DriveLetter+':\'
    foreach($relative in @('sources\AnkhTechWinPE10.wim','efi\boot\bootx64.efi','boot\boot.sdi','efi\microsoft\boot')) {
        if(!(Test-Path -LiteralPath (Join-Path $isoRoot $relative))) {throw "Unsupported ISO: missing $relative. Expected AnkhTech WinPE V15."}
    }
    $sourceFiles=@(Get-ChildItem -LiteralPath $isoRoot -File -Recurse | Where-Object Name -ne 'AnkhTechWinPE11.wim')
    $sourceBytes=($sourceFiles | Measure-Object Length -Sum).Sum
    if($sourceBytes -gt 7.5GB) {throw 'ISO contents exceed the 8 GiB AnkhTech partition budget.'}
    $layout=Get-Layout $selected.Size
    Write-Host "TARGET: Disk $DiskNumber | $($selected.FriendlyName) | Serial: $($selected.SerialNumber)" -ForegroundColor Yellow
    Get-Partition -DiskNumber $DiskNumber -ErrorAction SilentlyContinue | Select-Object PartitionNumber,DriveLetter,Size | Format-Table | Out-Host
    Write-Host ('New MBR layout: ANKHTECH 8 GiB NTFS; TOOLS_ISOS about {0:N1} GiB NTFS; EFI_BOOT about 512 MiB FAT32.' -f ($layout.ToolsEstimate/1GB))
    Write-Host 'Menu: 1/Enter = AnkhTech WinPE 10; 2 = EFI Variable Tool v2.'
    Write-Host 'EFI tool: Y immediately deletes the displayed variable. NO BACKUPS. Firmware protections remain.'
    if($ValidateOnly) {Write-Host 'VALIDATION ONLY: no USB files, partitions or boot configuration changed.';return}
    $confirmation="ERASE DISK $DiskNumber"
    if((Read-Host "Type exactly $confirmation to erase this USB; any other answer cancels") -cne $confirmation) {Write-Host 'Cancelled. USB unchanged.';return}
    Assert-SameDisk $selected (Get-Disk -Number $DiskNumber)
    $destructiveStarted=$true
    # The only disk wipe in the installer, gated by identity checks and typed confirmation.
    Clear-Disk -Number $DiskNumber -RemoveData -RemoveOEM -Confirm:$false
    Initialize-Disk -Number $DiskNumber -PartitionStyle MBR | Out-Null
    $part=New-Partition -DiskNumber $DiskNumber -Size 8GB -AssignDriveLetter
    $null=$part | Format-Volume -FileSystem NTFS -NewFileSystemLabel ANKHTECH -Confirm:$false
    $ankh=$part.DriveLetter+':\'
    $remaining=(Get-Disk -Number $DiskNumber).LargestFreeExtent
    $toolsBytes=[math]::Floor(($remaining-512MB-1MB)/1MB)*1MB
    if($toolsBytes -lt 8GB) {throw 'Unexpected remaining USB capacity.'}
    $part=New-Partition -DiskNumber $DiskNumber -Size $toolsBytes -AssignDriveLetter
    $null=$part | Format-Volume -FileSystem NTFS -NewFileSystemLabel TOOLS_ISOS -Confirm:$false
    $storage=$part.DriveLetter+':\'
    $part=New-Partition -DiskNumber $DiskNumber -UseMaximumSize -AssignDriveLetter
    $null=$part | Format-Volume -FileSystem FAT32 -NewFileSystemLabel EFI_BOOT -Confirm:$false
    $efi=$part.DriveLetter+':\'
    Write-Host 'Copying WinPE 10 and shared programs; WinPE 11 is excluded...'
    Copy-Tree $isoRoot $ankh (Join-Path $run 'copy.log') -ExcludeWin11
    Copy-Tree (Join-Path $isoRoot 'efi') (Join-Path $efi 'efi') (Join-Path $run 'copy.log')
    New-Item -ItemType Directory -Path (Join-Path $efi 'boot') -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $isoRoot 'boot\boot.sdi') -Destination (Join-Path $efi 'boot\boot.sdi')
    $store=Join-Path $run 'usb.bcd'
    New-WinPeBcd $store $ankh.Substring(0,2) $efi.Substring(0,2)
    foreach($destination in @($ankh,$efi)) {
        foreach($directory in @('EFI\BOOT','EFI\AnkhTech','EFI\Tools','EFI\Microsoft\Boot','Boot')) {New-Item -ItemType Directory -Path (Join-Path $destination $directory) -Force | Out-Null}
        Copy-Item -LiteralPath (Join-Path $isoRoot 'efi\boot\bootx64.efi') -Destination (Join-Path $destination 'EFI\AnkhTech\BOOTX64.EFI')
        $bootPath=Join-Path $destination 'EFI\BOOT\BOOTX64.EFI'
        if(Test-Path -LiteralPath $bootPath) {(Get-Item -LiteralPath $bootPath).IsReadOnly=$false}
        Copy-Item -LiteralPath (Join-Path $packageRoot 'payload\menu.efi') -Destination $bootPath -Force
        Copy-Item -LiteralPath (Join-Path $packageRoot 'payload\EfiVarReview.efi') -Destination (Join-Path $destination 'EFI\Tools\EfiVarReview.efi') -Force
        Copy-EfiVariableList $packageRoot $destination
        foreach($relative in @('EFI\Microsoft\Boot\BCD','Boot\BCD')) {
            $dest=Join-Path $destination $relative;if(Test-Path -LiteralPath $dest) {(Get-Item -LiteralPath $dest).IsReadOnly=$false}
            Copy-Item -LiteralPath $store -Destination $dest -Force;Assert-FileCopy $store $dest
        }
        Assert-FileCopy (Join-Path $packageRoot 'payload\menu.efi') $bootPath
        Assert-FileCopy (Join-Path $packageRoot 'payload\EfiVarReview.efi') (Join-Path $destination 'EFI\Tools\EfiVarReview.efi')
        Assert-FileCopy (Join-Path $isoRoot 'efi\boot\bootx64.efi') (Join-Path $destination 'EFI\AnkhTech\BOOTX64.EFI')
    }
    Write-Host 'Verifying copied files against the ISO. This can take several minutes...'
    $verified=0
    foreach($file in $sourceFiles) {
        $relative=$file.FullName.Substring($isoRoot.Length)
        if($relative -in @('efi\boot\bootx64.efi','efi\microsoft\boot\bcd','boot\bcd')) {continue}
        Assert-FileCopy $file.FullName (Join-Path $ankh $relative);$verified++
        Write-Progress -Activity 'Verifying USB files' -Status "$verified / $($sourceFiles.Count)" -PercentComplete ($verified*100/$sourceFiles.Count)
    }
    Write-Progress -Activity 'Verifying USB files' -Completed
    Invoke-Bcd (Join-Path $efi 'EFI\Microsoft\Boot\BCD') @('/enum','all') | Out-File (Join-Path $run 'bcd-final.txt')
    [pscustomobject]@{success=$true;disk=$DiskNumber;serial=$selected.SerialNumber;ankh=$ankh;tools=$storage;efi=$efi;isoFilesHashVerified=$verified;windows11Included=$false;firmwareVariablesModified=$false;bootTested=$false} | ConvertTo-Json | Set-Content (Join-Path $run 'result.json')
    Write-Host "SETUP COMPLETE. AnkhTech: $ankh  Storage: $storage  EFI: $efi" -ForegroundColor Green
    Write-Host 'Safely eject, then boot the USB in UEFI mode. The custom menu is unsigned; Secure Boot may reject it.'
} catch {
    Write-Host "FAILED: $($_.Exception.Message)" -ForegroundColor Red
    if($destructiveStarted) {Write-Warning 'The USB may be partially prepared. Do not treat it as successfully installed.'}
    if($run) {[pscustomobject]@{success=$false;error=$_.Exception.Message;usbChangesStarted=$destructiveStarted} | ConvertTo-Json | Set-Content (Join-Path $run 'result.json')}
    exit 1
} finally {
    if($mountedHere -and $iso) {Dismount-DiskImage -ImagePath $iso -ErrorAction SilentlyContinue | Out-Null}
    if($transcribing) {Stop-Transcript | Out-Null}
    if($run) {Write-Host "Logs: $run"}
}
