$ErrorActionPreference = 'Stop'
$clang = 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin\clang.exe'
$linker = Join-Path (Split-Path $clang) 'lld-link.exe'
New-Item -ItemType Directory -Force -Path "$PSScriptRoot\build", "$PSScriptRoot\USB\EFI\BOOT" | Out-Null
& $clang --target=x86_64-pc-windows-msvc -ffreestanding -fshort-wchar -fno-stack-protector -mno-red-zone -O1 -Wall -Wextra -Werror -I "$PSScriptRoot\include" -I "$PSScriptRoot\include\X64" -c "$PSScriptRoot\app.c" -o "$PSScriptRoot\build\app.obj"
if ($LASTEXITCODE) { throw 'Compilation failed' }
& $linker /subsystem:efi_application /entry:EfiMain /nodefaultlib /machine:x64 /dynamicbase /nxcompat "/out:$PSScriptRoot\USB\EFI\BOOT\BOOTX64.EFI" "$PSScriptRoot\build\app.obj"
if ($LASTEXITCODE) { throw 'Link failed' }
Get-FileHash -LiteralPath "$PSScriptRoot\USB\EFI\BOOT\BOOTX64.EFI" -Algorithm SHA256
