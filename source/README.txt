SOURCE GUIDE

Start here
  app.c          EFI variable review, matching, snapshots, prompts, deletion, logs.
  config.h       Private helpers for reading the optional efi-vars.txt list.
  menu.c         USB boot menu and launching either WinPE or the variable tool.
  tests.c        Host-side tests with mocked firmware and filesystem services.
  menu-tests.c   Host-side tests for device paths and menu launch behavior.
  include/       Vendored EDK2 headers; see HEADER_SOURCE.txt for provenance.
  ../Setup-USB.ps1   Windows installer and its reusable validation/copy helpers.
  ../Test-Setup.ps1  Installer checks using synthetic disks and temporary folders.

Variable review flow (app.c)
  EfiMain offers individual review or bulk clearing; Enter defaults to review.
  Review mode calls load_custom_names and collects only matching variables.
  enumerate_records(TRUE) collects all exposed names/GUIDs for bulk clearing.
  Both modes retain byte snapshots before deletion; incomplete enumeration aborts.
  Bulk mode displays the CMOS/BIOS recovery warning and requires DELETE ALL.
  matches_variable_name combines built-in rules with the exact custom names.
  The review loop displays each record and waits for Y, N/Enter, or Q.
  can_delete_record rejects read failures and authenticated attributes.
  delete_selected_record logs the attempt when logging is available.
  delete_record verifies the snapshot is unchanged, requests normal firmware
  deletion, then checks that the variable is absent. Logging is best effort.
  Bulk mode uses the same protection checks and deletion verification, with no
  per-variable prompts after the typed confirmation. Results include failures.

Custom names (config.h)
  get_config_path locates efi-vars.txt beside the actual loaded EFI image.
  load_custom_names opens that file read-only and closes its handles.
  parse_custom_names validates UTF-8 or UTF-16LE and processes each line.
  add_custom_name_line trims whitespace, ignores comments, rejects wildcards,
  and adds unique exact names. A parse failure discards the entire custom list.
  This header uses app.c's private allocation/string helpers and protocol GUIDs;
  it is deliberately included after those definitions, not compiled separately.

Conventions
  Four-space indentation, braces on control-flow blocks, descriptive helper names.
  C formatting: ../.clang-format (clang-format 21.1.8 used for this cleanup).
  PowerShell formatting: ../PSScriptAnalyzerSettings.psd1 (Invoke-Formatter).
  Keep memory sizes in bytes distinct from UTF-16 character counts.
  Keep source comments focused on firmware constraints and non-obvious behavior.
  Vendored headers retain their upstream formatting.

Build and test
  build.ps1 compiles app.c and writes USB\EFI\BOOT\BOOTX64.EFI under source/.
  test.cmd runs the variable-tool mock tests; menu-test.cmd runs the menu tests.
  These scripts name a Visual Studio LLVM installation; adjust its path first.
  They do not automatically replace the packaged payload executables.

  The source also builds with Zig 0.14.1. From this directory, with zig on PATH:
    zig cc -target x86_64-windows-gnu -nostdlib -ffreestanding -fshort-wchar -fno-stack-protector -mno-red-zone -O1 -Wall -Wextra -Werror -I include -I include/X64 -c app.c -o app.obj
    zig build-exe app.obj -target x86_64-uefi -fentry=EfiMain -O ReleaseSmall -femit-bin=EfiVarReview.efi
  Substitute menu.c, menu.obj, and menu.efi to build the boot menu.
  For host tests, compile tests.c or menu-tests.c with:
    zig cc -target x86_64-windows-gnu -fshort-wchar -fno-builtin -O0 -Wall -Wextra -Werror -I include -I include/X64 tests.c -o tests.exe
  Then run the resulting test executable. Firmware services are mocks.

  Run ../Test-Setup.ps1 for installer checks. -TestDirectory selects scratch space.
  Run ../Test-Update.ps1 for updater guards, preservation and rollback checks.
  The optional -TestOfflineBcd check creates a separate offline BCD store.

Packaging
  If executable behavior changes, rebuild the affected payload, update its
  expected hash in Setup-USB.ps1, and regenerate SHA256.json after validation.
  Do not pin the editable efi-vars.txt to a fixed installer checksum.
  Mock tests and PE checks do not establish compatibility with actual firmware.
