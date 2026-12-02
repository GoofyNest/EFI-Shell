# AnkhTech WinPE 10 + EFI Variable Tool USB Installer

A Windows installer that prepares a USB drive with AnkhTech WinPE 10, a USB boot menu, and an EFI variable review tool.

**Bring your own `AnkhTech.WinPE.V15.iso`. The ISO is not included.**

[AnkhTech ISO download (external)](https://gofile.io/d/FcJubA) · [EFI-Shell on GitHub](https://github.com/GoofyNest/EFI-Shell)

> [!WARNING]
> Setup erases **all existing partitions and files on the selected USB**. The USB is not backed up.
>
> In the EFI Variable Tool, pressing **Y immediately deletes the displayed variable**, with no final confirmation or variable-data backup. Deleting boot entries can remove operating-system boot choices.
>
> **Clear ALL EFI variables can leave the PC unable to boot or POST.** Have the correct BIOS ROM for your exact motherboard/model/revision ready, and make sure the board supports **Q-Flash Plus / BIOS Flashback** or an equivalent recovery method that works without POST. Ordinary Q-Flash is not Q-Flash Plus. You may need to clear CMOS using the board's documented button/jumper or battery procedure, with power disconnected. CMOS reset or reflashing is **not guaranteed** to restore deleted variables.

## Requirements

- Windows 10 or Windows 11
- Windows PowerShell 5.1
- Administrator rights
- An x64 UEFI computer
- A spare USB drive: **8, 12, 16, 32 or 64 GB**, provided the selected ISO contents fit; **32 GB recommended**
- Your own `AnkhTech.WinPE.V15.iso`

**Disable Secure Boot in your UEFI/BIOS before booting this USB and removing EFI variables.** The custom boot menu and EFI tool are unsigned. The installer does not change firmware settings.

## Getting started

1. Extract the entire ZIP onto your Windows drive.
2. Locate your `AnkhTech.WinPE.V15.iso` file.
3. Connect the spare USB drive.
4. Right-click **`Start-Setup.cmd`** and choose **Run as administrator**.
5. Enter the ISO path and the USB disk number shown by the installer.
6. Choose how much USB space to use. Press **Enter** for the whole drive, or enter a size in **GiB**. Setup measures the ISO and rejects sizes that are too small before erasing anything.
7. When asked about a separate tools partition, press **Enter / N** to skip it, or **Y** to create it. Enter its size in GiB (for example **0.5** or **1**), or enter **Remaining** to use all space left after the minimum WinPE and EFI partitions.
8. Carefully check the USB model, serial number, existing partitions and proposed sizes. Type `ERASE DISK` followed by the displayed disk number—for example, `ERASE DISK 3`. **This erases the entire selected USB even if you only allocate part of its space.**
9. Wait for **SETUP COMPLETE**, safely eject the USB, disable Secure Boot, and boot it in **UEFI mode**.

## Steps after preparing the USB

1. Restart the PC with **Secure Boot disabled**.
2. Boot from the USB's **UEFI** entry, then press **2** for the EFI Variable Tool.
3. Review and remove the intended EFI variables. Review mode uses **Y** to delete, **N / Enter** to skip and **Q** to finish. Read the recovery warning above before any deletion; **Clear ALL** is irreversible and can prevent boot or POST.
4. Remove the USB after the operation finishes.
5. Press **CTRL + ALT + DELETE** to restart.
6. Boot into your new Windows installation. If its boot entry was removed, use your firmware's boot menu or Windows boot-repair tools.

## USB layout

Setup creates an **MBR** partition layout:

| Partition | Size | Filesystem | Contents |
| --- | --- | --- | --- |
| `ANKHTECH` | Selected space minus EFI and optional tools storage | NTFS | WinPE 10 and shared ISO programs; WinPE 11 is excluded |
| `TOOLS_ISOS` (optional) | Your choice, at least 0.25 GiB | NTFS | Your tools and Windows installation ISOs |
| `EFI_BOOT` | At least 512 MiB, grows if boot files require it | FAT32 | Boot files, boot menu, and EFI Variable Tool |

The installer accounts for the actual disk capacity, ISO file sizes, free-space allowance and partition alignment. An advertised **8 GB** drive has about **7.45 GiB**, so choose **Enter / whole drive** rather than typing `8`. Smaller drives work only if the selected payload fits. WinPE gets at least its payload size plus the larger of 256 MiB or 10% free space. Space outside your chosen total stays unallocated; existing data there is still erased. Without a separate tools partition, there are only two partitions.

Storing a Windows ISO on `TOOLS_ISOS` does **not** add it to the boot menu.

## Update an existing AnkhTech USB (no format)

Use **`Start-Update.cmd`**, not `Start-Setup.cmd`, to add or update our EFI menu and variable tool on an existing extracted AnkhTech WinPE 10 USB.

1. Extract this package onto your Windows drive and connect the existing USB.
2. Right-click **`Start-Update.cmd`** and choose **Run as administrator**.
3. Select the USB disk number and review the listed destination files.
4. Type **`UPDATE DISK N`**, replacing `N` with the displayed disk number.
5. Safely eject and boot the USB in UEFI mode. Select **2** for the EFI Variable Tool.

No ISO is needed. The updater preserves partitions, WinPE files, existing BCD boot configuration, user files and existing `efi-vars.txt` lists. It saves the original Windows EFI loader at `EFI\AnkhTech\BOOTX64.EFI` before installing our menu. A repeat update keeps that saved loader. Both recognized boot partitions are updated when they have drive letters.

Supported: an extracted AnkhTech WinPE 10 installation with `sources\AnkhTechWinPE10.wim` on the same USB, and a Microsoft-signed original x64 Windows EFI loader or our existing menu, with an existing BCD store. The WinPE and EFI partitions need drive letters. Unrecognized bootloaders, ISO-only/Ventoy setups, and layouts without those files are rejected. Rufus's separate UEFI:NTFS helper partition is left alone. The unsigned custom menu may be rejected by Secure Boot.

Before writing, the updater saves replaced files plus a `restore-manifest.json` under `%LOCALAPPDATA%\AnkhTechUsbUpdate`. It verifies copied hashes and attempts rollback on failure. If the USB disconnects or recovery fails, reconnect the same USB and use the manifest to restore the saved files to their recorded paths; files marked `Existed: false` were newly added. Keep this backup until you have boot-tested the updated USB. The backup covers replaced USB files, **not firmware variables**.

To inspect compatibility and the planned files without writing to the USB:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\Update-USB.ps1 -DiskNumber NUMBER -ValidateOnly
```

## Boot menu

| Key | Action |
| --- | --- |
| **1** or **Enter** | Start AnkhTech WinPE 10 |
| **2** | Start the EFI Variable Tool |

The EFI Variable Tool is not a general-purpose EFI shell.

## EFI Variable Tool

The tool first offers these modes:

| Key | Action |
| --- | --- |
| **1** or **Enter** | Review matching variables individually |
| **2** | Clear ALL EFI variables; show the recovery warning and require typing `DELETE ALL` followed by Enter |
| **Q** | Return to the boot menu |

Clear-all mode is a built-in bulk deletion operation, similar in scope to `dmpstore -all -d`; it does not launch a shell command. It collects every exposed name/GUID regardless of the matching rules or custom list, then attempts deletion after confirmation. There are no per-variable prompts in this mode. Esc or any text other than the exact confirmation cancels without deleting variables.

Authenticated variables and read errors are blocked. Firmware can refuse deletion or recreate variables; the final counts distinguish deleted, failed and blocked entries. A successful attempt is checked for absence. A snapshot is collected before any deletion; incomplete enumeration or more than 4,096 records aborts the operation. Snapshot limits are 1 MiB per variable and 32 MiB total; unreadable or oversized records are blocked. This is best effort, not a guarantee of an empty variable store.

For individual review, the keys are:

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

To preview a layout using 12 GiB total with 1 GiB for tools (on a drive with enough capacity):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\Setup-USB.ps1 -IsoPath "C:\path\AnkhTech.WinPE.V15.iso" -DiskNumber NUMBER -UseGiB 12 -ToolsSize 1 -ValidateOnly
```

`-UseGiB 0` uses the whole drive. `-ToolsSize None` skips tools storage; `-ToolsSize Remaining` gives it the space left after minimum WinPE and EFI allocations. Interactive setup asks these questions by default. Validation defaults to the whole drive without tools storage unless sizes are supplied, and saves `layout.json` alongside the local log. Remove `-ValidateOnly` to prepare the USB; the exact erase confirmation is still required.

## Validation status

- EFI Variable Tool: **185 mocked checks passed**, including bulk-mode confirmation, cancellation, all-name enumeration, firmware refusal, protected variables and incomplete enumeration.
- Boot menu: **35 mocked checks passed**.
- Installer: **50 checks passed on Windows PowerShell 5.1**, covering 8/12/16/32/64 GB layouts, payload fit, selected sizes, optional tools storage, input retries, mocked partition creation, syntax, target guards and custom-list copying.
- USB updater: **31 checks passed** using synthetic disks/files, including repeat updates, custom-list preservation, backups, rollback, identity guards and unsupported-loader rejection.
- ISO preflight was checked during an earlier package validation.

**A complete fresh-USB installation and firmware boot test have not been performed for this packaged installer.** Mock tests do not establish compatibility with actual firmware. Boot compatibility can vary, and a failed installation may leave the USB partially prepared.

## Source and development

| Path | Purpose |
| --- | --- |
| `Start-Setup.cmd` | Windows setup launcher |
| `Setup-USB.ps1` | USB installer |
| `Test-Setup.ps1` | Installer checks |
| `Start-Update.cmd` / `Update-USB.ps1` | Update an existing extracted AnkhTech USB without formatting |
| `Test-Update.ps1` | Updater checks using synthetic disks/files |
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

Reference: [UEFI Shell specification (`dmpstore`)](https://uefi.org/sites/default/files/resources/UEFI_Shell_2_2.pdf), [Gigabyte Q-Flash and Q-Flash Plus](https://download.gigabyte.com/FileList/Manual/mb_manual_intel700-X-features_e_n.pdf), and [ASUS CMOS reset guidance](https://www.asus.com/global/support/faq/1040820/). Always follow the recovery instructions for your exact board.
