AnkhTech WinPE 10 + EFI Variable Tool USB installer

1. Extract this entire ZIP onto your Windows drive.
2. Supply your own AnkhTech.WinPE.V15.iso. The ISO is not included.
3. Connect a spare USB (32 GB recommended; minimum 20 GiB usable).
4. Right-click Start-Setup.cmd and choose Run as administrator.
5. Enter the ISO path and the USB disk number shown by the installer.
6. Check the USB model, serial number and existing partitions carefully.
   Type ERASE DISK followed by the displayed number only for the correct USB.
   ALL existing partitions and files on that USB will be erased.
7. Wait for SETUP COMPLETE, safely eject and boot the USB in UEFI mode.

Requirements: Windows 10/11, Windows PowerShell 5.1, administrator rights,
and an x64 UEFI computer. The custom menu/tool are unsigned; Secure Boot
can reject them. This installer does not change firmware settings.

Layout (MBR):
  ANKHTECH   8 GiB NTFS: WinPE 10 and shared ISO programs (WinPE 11 excluded)
  TOOLS_ISOS remaining space NTFS: your tools and Windows installation ISOs
  EFI_BOOT   about 512 MiB FAT32: boot files, menu and EFI variable tool
Storing a Windows ISO on TOOLS_ISOS does not add it to the boot menu.

Menu: 1/Enter starts AnkhTech WinPE 10; 2 starts EFI Variable Tool.
The second option is NOT a general-purpose EFI shell.
The tool lists matching variables; Y deletes the displayed variable
immediately, N/Enter skips, Q stops. Previous deletions remain. NO BACKUPS.
Failure to write a log does not prevent deletion. Firmware protections
remain enforced. Boot-entry deletion can remove OS boot choices.
Matching includes HardwareReport-related names, Boot0000-BootFFFF,
BugCheckCode, BugCheckParameter, BugCheckParameter1 through 4, and
PBRDevicePath (exact name, case-insensitive).
Windows/firmware may recreate variables. The tool does not change TPM EK.

Adding your own EFI variable names (no rebuild required):
  Before setup: edit payload\efi-vars.txt in this package with Notepad.
  After setup: edit \EFI\Tools\efi-vars.txt beside EfiVarReview.efi on the USB.
  Setup copies the list to both ANKHTECH and EFI_BOOT. If you may boot either
  tool copy, keep the lists beside both copies updated.
  The tool always reads the list beside the executable you actually launch,
  even if you move or rename the executable.

Put one exact variable name per line. Blank lines and lines starting with #
are ignored. Surrounding spaces/tabs are trimmed. ASCII letters are matched
case-insensitively; other Unicode characters match exactly. No wildcards.
Save as UTF-8 (with or without BOM), or UTF-16LE with BOM. Limits: 128 unique
names, 255 UTF-16 characters per name, 64 KiB per file.
Example:
  PBRDevicePath
  AnotherVariableName

The file ADDS names to the built-in matches; it does not replace them.
Matching variables from any GUID namespace are shown with their GUID and
still require Y for each deletion. Adding a name never deletes it automatically.
An absent list uses the built-in matches. If a list cannot be read or is
invalid, the tool reports the issue and ignores the entire custom list.
The editable text file has no enforced fixed checksum in the installer.

The installer rejects the current Windows/system disk and non-USB disks,
checks source paths and target identity, and verifies copied file hashes.
Logs are stored under %LOCALAPPDATA%\AnkhTechUsbSetup on the Windows drive.
The selected USB is not backed up. Other USB disks may contain important
data too: verify the target even if the installer accepts it.

Optional read-only USB validation (mounts ISO and writes local logs only):
powershell -NoProfile -ExecutionPolicy Bypass -File .\Setup-USB.ps1 -IsoPath "C:\path\AnkhTech.WinPE.V15.iso" -DiskNumber NUMBER -ValidateOnly

Validation: EFI tool passes 149 mocked checks. Installer syntax, target
guards checked; ISO preflight was checked in the previous package validation. No complete fresh-USB installation or
boot test has been performed for this packaged installer. Boot compatibility
can vary by firmware. A failed install leaves a partially prepared USB.

payload contains the EFI executables; source contains their source and
EDK2 headers/provenance. Build scripts currently name the author's local
Visual Studio LLVM path; adjust that path to rebuild on another computer.
For the code layout, review flow, formatting, and build/test instructions,
read source\README.txt.
