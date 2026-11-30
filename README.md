# AnkhTech WinPE 10 + EFI Variable Tool USB Installer

A Windows installer that prepares a USB drive with AnkhTech WinPE 10, a USB boot menu, and an EFI variable review tool.

**Bring your own `AnkhTech.WinPE.V15.iso`. The ISO is not included.**

> [!WARNING]
> Setup erases **all existing partitions and files on the selected USB**. The USB is not backed up.
>
> In the EFI Variable Tool, pressing **Y immediately deletes the displayed variable**, with no final confirmation or variable-data backup. Deleting boot entries can remove operating-system boot choices.

## Requirements

- Windows 10 or Windows 11
- Windows PowerShell 5.1
- Administrator rights
- An x64 UEFI computer
- A spare USB drive: **32 GB recommended**, with at least **20 GiB usable capacity**
- Your own `AnkhTech.WinPE.V15.iso`

The custom boot menu and EFI tool are unsigned, so Secure Boot may reject them. The installer does not change firmware settings.

## Getting started

1. Extract the entire ZIP onto your Windows drive.
2. Locate your `AnkhTech.WinPE.V15.iso` file.
3. Connect the spare USB drive.
4. Right-click **`Start-Setup.cmd`** and choose **Run as administrator**.
5. Enter the ISO path and the USB disk number shown by the installer.
6. Carefully check the USB model, serial number, and existing partitions. To confirm, type `ERASE DISK` followed by the displayed disk number—for example, `ERASE DISK 3`. Confirm only when you have identified the correct USB.
7. Wait for **SETUP COMPLETE**, safely eject the USB, and boot it in **UEFI mode**.

## USB layout

Setup creates an **MBR** partition layout:

| Partition | Size | Filesystem | Contents |
| --- | --- | --- | --- |
| `ANKHTECH` | 8 GiB | NTFS | WinPE 10 and shared ISO programs; WinPE 11 is excluded |
| `TOOLS_ISOS` | Remaining space | NTFS | Your tools and Windows installation ISOs |
| `EFI_BOOT` | About 512 MiB | FAT32 | Boot files, boot menu, and EFI Variable Tool |

Storing a Windows ISO on `TOOLS_ISOS` does **not** add it to the boot menu.

## Boot menu

| Key | Action |
| --- | --- |
| **1** or **Enter** | Start AnkhTech WinPE 10 |
| **2** | Start the EFI Variable Tool |

The EFI Variable Tool is not a general-purpose EFI shell.

## EFI Variable Tool

The tool lists matching variables for individual review.

| Key | Action |
| --- | --- |
| **Y** | Delete the displayed variable immediately |
| **N** or **Enter** | Skip the displayed variable |
| **Q** | Stop reviewing; previous deletions remain |

Firmware protections remain enforced. Failure to write a log does not prevent deletion. Windows or firmware may recreate deleted variables. The tool does not change the TPM endorsement key (EK).

Built-in matching includes HardwareReport-related names and:

- `Boot0000` through `BootFFFF`
- `BugCheckCode`
- `BugCheckParameter` and `BugCheckParameter1` through `BugCheckParameter4`
- `PBRDevicePath` as an exact, case-insensitive name

### Adding custom variable names

No rebuild is required. Edit `efi-vars.txt` with a text editor such as Notepad:

| When | File to edit |
| --- | --- |
| Before setup | `payload\efi-vars.txt` in the package |
| After setup | `\EFI\Tools\efi-vars.txt` beside `EfiVarReview.efi` on the USB |

Setup copies the list to both `ANKHTECH` and `EFI_BOOT`. If you may launch either copy of the tool, keep both lists updated. The tool reads the list beside the executable you actually launch, even if you move or rename that executable.

Example:

```text
# One exact variable name per line
PBRDevicePath
AnotherVariableName
```

Formatting rules:

- Use one exact variable name per line; wildcards are not supported.
- Blank lines and lines starting with `#` are ignored.
- Surrounding spaces and tabs are trimmed.
- ASCII letters match case-insensitively; other Unicode characters match exactly.
- Save as UTF-8, with or without a byte-order mark (BOM), or UTF-16LE with a BOM.
- Limits: **128 unique names**, **255 UTF-16 code units per name**, and **64 KiB per file**.

Custom names **add to the built-in matches**; they do not replace them. Matching variables from any GUID namespace are displayed with their GUID and still require **Y** for each deletion. Adding a name never deletes it automatically.

If the list is absent, the tool uses the built-in matches. If the file cannot be read or is invalid, the tool reports the issue and ignores the entire custom list. The installer does not enforce a fixed checksum on this editable file.

## Installer checks and logs

The installer:

- Rejects the running Windows/system disk and non-USB disks.
- Checks source paths and target disk identity.
- Verifies copied file hashes.

Installer logs are saved on the Windows drive under:

```text
%LOCALAPPDATA%\AnkhTechUsbSetup
```

Verify the target yourself even if it passes the installer checks: another eligible USB may still contain important data.

### Validate without preparing the USB

The optional validation mode mounts the ISO and writes local logs, but does not modify USB files, partitions, or boot configuration.

Replace the ISO path and `NUMBER` with your actual values:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\Setup-USB.ps1 -IsoPath "C:\path\AnkhTech.WinPE.V15.iso" -DiskNumber NUMBER -ValidateOnly
```

## Validation status

- EFI Variable Tool: **149 mocked checks passed**.
- Boot menu: **35 mocked checks passed**.
- Installer: **13 checks passed**, covering syntax, target guards, and custom-list copying.
- The readability cleanup produced byte-identical compiled EFI code and data compared with the previous source.
- ISO preflight was checked during an earlier package validation.

**A complete fresh-USB installation and firmware boot test have not been performed for this packaged installer.** Mock tests do not establish compatibility with actual firmware. Boot compatibility can vary, and a failed installation may leave the USB partially prepared.

## Source and development

| Path | Purpose |
| --- | --- |
| `Start-Setup.cmd` | Windows setup launcher |
| `Setup-USB.ps1` | USB installer |
| `Test-Setup.ps1` | Installer checks |
| `payload/` | EFI executables and editable custom variable list |
| `source/` | C source, mock tests, build scripts, and EDK2 headers/provenance |
| `.clang-format` | C formatting rules |
| `PSScriptAnalyzerSettings.psd1` | PowerShell formatting rules |

Build scripts currently reference the author's local Visual Studio LLVM path. Adjust that path before rebuilding on another computer.

See [the source guide](source/README.txt) for the code layout, review flow, formatting conventions, and build/test instructions.

## Contributors

- **Project maintainer** — project direction, requirements, and configuration.
- **OpenAI Codex (AI assistant)** — assistance with implementation, code cleanup, mock tests, and documentation.

AnkhTech WinPE and the bundled EDK2 headers are third-party components; credit belongs to their respective authors. See [EDK2 header provenance](source/HEADER_SOURCE.txt).
