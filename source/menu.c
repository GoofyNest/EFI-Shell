// SPDX-License-Identifier: MIT
// USB-local UEFI menu. Does not modify firmware variables or boot entries.
#include <Uefi.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/DevicePath.h>
static EFI_GUID loadedImageProtocolGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID devicePathProtocolGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;
static CHAR16 *volatile bootTargets[] = {L"\\EFI\\AnkhTech\\BOOTX64.EFI",
                                         L"\\EFI\\Tools\\EfiVarReview.efi"};

void *memcpy(void *destination, const void *source, UINTN size) {
    UINT8 *writeByte = destination;
    const UINT8 *readByte = source;
    while (size--) {
        *writeByte++ = *readByte++;
    }
    return destination;
}

void *memset(void *destination, int value, UINTN size) {
    UINT8 *bytes = destination;
    while (size--) {
        *bytes++ = (UINT8)value;
    }
    return destination;
}

static UINTN utf16_length(const CHAR16 *text) {
    UINTN size = 0;
    while (text[size]) {
        size++;
    }
    return size;
}

static EFI_STATUS build_file_device_path(EFI_BOOT_SERVICES *bootServices,
                                         EFI_DEVICE_PATH_PROTOCOL *devicePath, CHAR16 *fileName,
                                         EFI_DEVICE_PATH_PROTOCOL **result) {
    UINTN offset = 0;
    *result = 0;
    // Protocol-provided device path is trusted firmware data; reject malformed lengths.
    for (;;) {
        if (offset > 65528) {
            return EFI_BAD_BUFFER_SIZE;
        }
        EFI_DEVICE_PATH_PROTOCOL *node = (VOID *)((UINT8 *)devicePath + offset);
        UINTN nodeLength = node->Length[0] | ((UINTN)node->Length[1] << 8);
        if (nodeLength < 4 || nodeLength > 65532 - offset) {
            return EFI_COMPROMISED_DATA;
        }
        if (node->Type == END_DEVICE_PATH_TYPE) {
            if (node->SubType != END_ENTIRE_DEVICE_PATH_SUBTYPE || nodeLength != 4) {
                return EFI_UNSUPPORTED;
            }
            break;
        }
        offset += nodeLength;
    }
    UINTN fileNameBytes = (utf16_length(fileName) + 1) * 2, nodeSize = 4 + fileNameBytes;
    if (nodeSize > 65535) {
        return EFI_BAD_BUFFER_SIZE;
    }
    UINT8 *pathBytes = 0;
    EFI_STATUS status =
        bootServices->AllocatePool(EfiLoaderData, offset + nodeSize + 4, (VOID **)&pathBytes);
    if (EFI_ERROR(status)) {
        return status;
    }
    memcpy(pathBytes, devicePath, offset);
    pathBytes[offset] = MEDIA_DEVICE_PATH;
    pathBytes[offset + 1] = MEDIA_FILEPATH_DP;
    pathBytes[offset + 2] = (UINT8)nodeSize;
    pathBytes[offset + 3] = (UINT8)(nodeSize >> 8);
    memcpy(pathBytes + offset + 4, fileName, fileNameBytes);
    UINT8 *endNode = pathBytes + offset + nodeSize;
    endNode[0] = END_DEVICE_PATH_TYPE;
    endNode[1] = END_ENTIRE_DEVICE_PATH_SUBTYPE;
    endNode[2] = 4;
    endNode[3] = 0;
    *result = (VOID *)pathBytes;
    return EFI_SUCCESS;
}

static EFI_STATUS launch_selection(EFI_HANDLE parent, EFI_BOOT_SERVICES *bootServices,
                                   UINTN choice) {
    if (choice > 1) {
        return EFI_INVALID_PARAMETER;
    }
    EFI_LOADED_IMAGE_PROTOCOL *loadedImage = 0;
    EFI_DEVICE_PATH_PROTOCOL *devicePath = 0, *fileDevicePath = 0;
    EFI_HANDLE child = 0;
    EFI_STATUS status =
        bootServices->HandleProtocol(parent, &loadedImageProtocolGuid, (VOID **)&loadedImage);
    if (EFI_ERROR(status)) {
        return status;
    }
    status = bootServices->HandleProtocol(loadedImage->DeviceHandle, &devicePathProtocolGuid,
                                          (VOID **)&devicePath);
    if (EFI_ERROR(status)) {
        return status;
    }
    status = build_file_device_path(bootServices, devicePath, bootTargets[choice], &fileDevicePath);
    if (EFI_ERROR(status)) {
        return status;
    }
    status = bootServices->LoadImage(FALSE, parent, fileDevicePath, 0, 0, &child);
    bootServices->FreePool(fileDevicePath);
    if (EFI_ERROR(status)) {
        if (child) {
            bootServices->UnloadImage(child);
        }
        return status;
    }
    UINTN exitDataSize = 0;
    CHAR16 *exitData = 0;
    status = bootServices->StartImage(child, &exitDataSize, &exitData);
    if (exitData) {
        bootServices->FreePool(exitData);
    }
    return status;
}

static VOID print_text(EFI_SYSTEM_TABLE *systemTable, CHAR16 *text) {
    systemTable->ConOut->OutputString(systemTable->ConOut, text);
}

static EFI_INPUT_KEY read_key(EFI_SYSTEM_TABLE *systemTable) {
    EFI_INPUT_KEY pressedKey;
    UINTN eventIndex;
    for (;;) {
        if (!EFI_ERROR(systemTable->ConIn->ReadKeyStroke(systemTable->ConIn, &pressedKey))) {
            return pressedKey;
        }
        systemTable->BootServices->WaitForEvent(1, &systemTable->ConIn->WaitForKey, &eventIndex);
    }
}

EFI_STATUS EFIAPI EfiMain(EFI_HANDLE parent, EFI_SYSTEM_TABLE *systemTable) {
    for (;;) {
        systemTable->ConOut->SetAttribute(systemTable->ConOut,
                                          EFI_LIGHTGRAY | EFI_BACKGROUND_BLACK);
        systemTable->ConOut->ClearScreen(systemTable->ConOut);
        print_text(
            systemTable,
            L"\r\n              USB BOOT MENU\r\n\r\n  [1] AnkhTech WinPE 10\r\n\r\n  [2] EFI "
            L"Variable Tool\r\n      Review variables or clear ALL (DANGER). NO BACKUPS.\r\n\r\n  "
            L"Enter = AnkhTech     Esc = Return to firmware\r\n\r\n  Select 1 or 2: ");
        EFI_INPUT_KEY pressedKey = read_key(systemTable);
        if (pressedKey.ScanCode == 0x17) {
            return EFI_SUCCESS;
        }
        UINTN choice;
        if (pressedKey.UnicodeChar == '1' || pressedKey.UnicodeChar == '\r') {
            choice = 0;
        } else if (pressedKey.UnicodeChar == '2') {
            choice = 1;
        } else {
            continue;
        }
        print_text(systemTable, L"\r\nLoading...\r\n");
        EFI_STATUS status = launch_selection(parent, systemTable->BootServices, choice);
        if (EFI_ERROR(status)) {
            CHAR16 statusText[17];
            static CHAR16 hexDigits[] = L"0123456789ABCDEF";
            UINT64 statusValue = status;
            statusText[16] = 0;
            for (UINTN i = 16; i; i--) {
                statusText[i - 1] = hexDigits[statusValue & 15];
                statusValue >>= 4;
            }
            print_text(systemTable, L"Could not start selection. EFI status 0x");
            print_text(systemTable, statusText);
            print_text(systemTable, L"\r\nCheck the target file and firmware Secure Boot "
                                    L"policy.\r\nPress any key to return to the menu.");
            read_key(systemTable);
        }
    }
}
