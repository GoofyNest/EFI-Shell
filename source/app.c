// SPDX-License-Identifier: MIT
// Standalone x64 UEFI application. No firmware patches or protection bypasses.
#include <Uefi.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>

#define MAX_RECORDS 4096
#define MAX_NAME_BYTES 65536
#define MAX_DATA_BYTES (1024 * 1024)
#define MAX_TOTAL_BYTES (32 * 1024 * 1024)

// Each record holds the bytes observed during enumeration. Before deletion,
// verify_record_unchanged compares firmware against this snapshot.
typedef struct {
    CHAR16 *name;
    EFI_GUID guid;
    UINT32 attributes;
    UINTN size;
    VOID *data;
    BOOLEAN isBootEntry, selected;
    EFI_STATUS readStatus;
} VARIABLE_RECORD;

static EFI_SYSTEM_TABLE *systemTable;
static EFI_BOOT_SERVICES *bootServices;
static EFI_RUNTIME_SERVICES *runtimeServices;
static VARIABLE_RECORD records[MAX_RECORDS];
static UINTN recordCount, snapshotBytes;
static EFI_FILE_PROTOCOL *logVolume, *logDirectory, *actionLog;
static EFI_GUID loadedImageProtocolGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID fileSystemProtocolGuid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
static EFI_GUID unlockIdVendorGuid = {
    0xeaec226f, 0xc9a3, 0x477a, {0xa8, 0x26, 0xdd, 0xc7, 0x16, 0xcd, 0xc0, 0xe3}};
// Keep a relocation so firmware PE loaders can relocate the image explicitly.
static EFI_GUID *volatile unlockIdProbeGuid = &unlockIdVendorGuid;

// Minimal memory and string helpers: this EFI image has no C runtime library.
void *memset(void *destination, int value, UINTN size) {
    UINT8 *bytes = destination;
    while (size--) {
        *bytes++ = (UINT8)value;
    }
    return destination;
}

void *memcpy(void *destination, const void *source, UINTN size) {
    UINT8 *writeByte = destination;
    const UINT8 *readByte = source;
    while (size--) {
        *writeByte++ = *readByte++;
    }
    return destination;
}

static BOOLEAN bytes_equal(const VOID *left, const VOID *right, UINTN size) {
    const UINT8 *leftByte = left, *rightByte = right;
    while (size--) {
        if (*leftByte++ != *rightByte++) {
            return FALSE;
        }
    }
    return TRUE;
}

static UINTN utf16_length(const CHAR16 *text) {
    UINTN size = 0;
    while (text[size]) {
        size++;
    }
    return size;
}

static VOID *allocate_pool(UINTN size) {
    VOID *buffer = 0;
    if (EFI_ERROR(bootServices->AllocatePool(EfiLoaderData, size ? size : 1, &buffer))) {
        return 0;
    }
    return buffer;
}

static VOID free_pool(VOID *buffer) {
    if (buffer) {
        bootServices->FreePool(buffer);
    }
}

static CHAR16 ascii_lower(CHAR16 character) {
    return character >= 'A' && character <= 'Z' ? character + 32 : character;
}

static BOOLEAN starts_with_ignore_case(const CHAR16 *text, const CHAR16 *prefixText) {
    while (*prefixText) {
        if (ascii_lower(*text++) != ascii_lower(*prefixText++)) {
            return FALSE;
        }
    }
    return TRUE;
}

static BOOLEAN has_boot_entry_digits(const CHAR16 *name) {
    if (!starts_with_ignore_case(name, L"Boot")) {
        return FALSE;
    }
    for (UINTN i = 4; i < 8; i++) {
        CHAR16 character = ascii_lower(name[i]);
        if (!((character >= '0' && character <= '9') || (character >= 'a' && character <= 'f'))) {
            return FALSE;
        }
    }
    return TRUE;
}

static BOOLEAN is_boot_entry_name(const CHAR16 *name) {
    return utf16_length(name) == 8 && has_boot_entry_digits(name);
}

// Config helpers share the allocation/string helpers and protocol GUIDs above.
#include "config.h"

// Matches HardwareReport rules plus ALL four-hex-digit Boot entries, per user request.
static BOOLEAN matches_variable_name(const CHAR16 *name) {
    UINTN nameLength = utf16_length(name);
    while (nameLength && (name[nameLength - 1] == ' ' || name[nameLength - 1] == '\t')) {
        nameLength--;
    }
    while (nameLength && (*name == ' ' || *name == '\t')) {
        name++;
        nameLength--;
    }
    if (matches_custom_name(name, nameLength)) {
        return TRUE;
    }
    if (nameLength == 12 && starts_with_ignore_case(name, L"BugCheckCode")) {
        return TRUE;
    }
    if (nameLength == 13 && starts_with_ignore_case(name, L"PBRDevicePath")) {
        return TRUE;
    }
    if (starts_with_ignore_case(name, L"BugCheckParameter") &&
        (nameLength == 17 || (nameLength == 18 && name[17] >= '1' && name[17] <= '4'))) {
        return TRUE;
    }
    if (starts_with_ignore_case(name, L"UnlockID") ||
        starts_with_ignore_case(name, L"OfflineUniqueID") ||
        starts_with_ignore_case(name, L"DmiVar") || starts_with_ignore_case(name, L"MacAddrVar") ||
        starts_with_ignore_case(name, L"OA3MSDM")) {
        return TRUE;
    }
    if ((nameLength == 8 && has_boot_entry_digits(name)) ||
        (nameLength == 16 && starts_with_ignore_case(name, L"AUTOPILOT_MARKER")) ||
        (nameLength == 10 && starts_with_ignore_case(name, L"DeviceLink")) ||
        (nameLength == 8 && starts_with_ignore_case(name, L"IdkKeyId"))) {
        return TRUE;
    }
    for (UINTN i = 0; i + 7 <= nameLength; i++) {
        if (starts_with_ignore_case(name + i, L"MacInfo")) {
            return TRUE;
        }
    }
    return FALSE;
}

static BOOLEAN can_delete_record(VARIABLE_RECORD *record) {
    // Authenticated, time-based authenticated, and enhanced authenticated writes
    // require firmware-specific authorization; never offer those for deletion.
    return !EFI_ERROR(record->readStatus) && !(record->attributes & (0x10 | 0x20 | 0x80));
}

static VOID print_text(const CHAR16 *text) {
    systemTable->ConOut->OutputString(systemTable->ConOut, (CHAR16 *)text);
}

static VOID format_hex(UINT64 value, CHAR16 *output, UINTN digits) {
    static const CHAR16 hexDigits[] = L"0123456789ABCDEF";
    output[digits] = 0;
    while (digits) {
        output[--digits] = hexDigits[value & 15];
        value >>= 4;
    }
}

static VOID print_hex(UINT64 value, UINTN digits) {
    CHAR16 buffer[17];
    format_hex(value, buffer, digits);
    print_text(buffer);
}

static VOID format_guid(EFI_GUID *guid, CHAR16 *output) {
    UINTN position = 0;
    format_hex(guid->Data1, output, 8);
    position = 8;
    output[position++] = '-';
    format_hex(guid->Data2, output + position, 4);
    position += 4;
    output[position++] = '-';
    format_hex(guid->Data3, output + position, 4);
    position += 4;
    output[position++] = '-';
    for (UINTN i = 0; i < 8; i++) {
        if (i == 2) {
            output[position++] = '-';
        }
        format_hex(guid->Data4[i], output + position, 2);
        position += 2;
    }
    output[position] = 0;
}

static CHAR16 read_key(VOID) {
    EFI_INPUT_KEY pressedKey;
    UINTN eventIndex;
    for (;;) {
        if (!EFI_ERROR(systemTable->ConIn->ReadKeyStroke(systemTable->ConIn, &pressedKey))) {
            return pressedKey.UnicodeChar;
        }
        bootServices->WaitForEvent(1, &systemTable->ConIn->WaitForKey, &eventIndex);
    }
}

static VOID print_record(VARIABLE_RECORD *record) {
    CHAR16 guidText[37];
    format_guid(&record->guid, guidText);
    print_text(record->name);
    print_text(L"\r\n  GUID: ");
    print_text(guidText);
    print_text(L"  attrs: 0x");
    print_hex(record->attributes, 8);
    print_text(L"  bytes: 0x");
    print_hex(record->size, 8);
    print_text(L"\r\n");
    if (record->isBootEntry) {
        print_text(L"  BOOT ENTRY - Loader description: ");
        if (record->data && record->size > 6) {
            CHAR16 *description = (CHAR16 *)((UINT8 *)record->data + 6);
            UINTN maxCharacters = (record->size - 6) / 2;
            for (UINTN i = 0; i < maxCharacters && i < 100 && description[i]; i++) {
                CHAR16 character[2] = {description[i] >= 32 ? description[i] : '?', 0};
                print_text(character);
            }
        }
        print_text(L"\r\n");
    }
}

static EFI_STATUS read_record_snapshot(VARIABLE_RECORD *record) {
    // Query the required size first, then retain the data for the later check.
    UINTN size = 0;
    UINT32 attributes = 0;
    EFI_STATUS status =
        runtimeServices->GetVariable(record->name, &record->guid, &attributes, &size, 0);
    if (status != EFI_BUFFER_TOO_SMALL && EFI_ERROR(status)) {
        return status;
    }
    if (size > MAX_DATA_BYTES || snapshotBytes + size > MAX_TOTAL_BYTES) {
        return EFI_OUT_OF_RESOURCES;
    }
    record->data = allocate_pool(size);
    if (!record->data) {
        return EFI_OUT_OF_RESOURCES;
    }
    record->size = size;
    status =
        runtimeServices->GetVariable(record->name, &record->guid, &attributes, &size, record->data);
    record->attributes = attributes;
    record->size = size;
    if (EFI_ERROR(status)) {
        free_pool(record->data);
        record->data = 0;
        return status;
    }
    snapshotBytes += size;
    return EFI_SUCCESS;
}

static EFI_STATUS add_record(CHAR16 *name, EFI_GUID *guid) {
    for (UINTN i = 0; i < recordCount; i++) {
        if ((utf16_length(records[i].name) == utf16_length(name) &&
             bytes_equal(records[i].name, name, utf16_length(name) * 2)) &&
            bytes_equal(&records[i].guid, guid, 16)) {
            return EFI_SUCCESS;
        }
    }
    if (recordCount == MAX_RECORDS) {
        return EFI_OUT_OF_RESOURCES;
    }
    VARIABLE_RECORD *record = &records[recordCount++];
    memset(record, 0, sizeof(*record));
    record->name = allocate_pool((utf16_length(name) + 1) * 2);
    if (!record->name) {
        return EFI_OUT_OF_RESOURCES;
    }
    memcpy(record->name, name, (utf16_length(name) + 1) * 2);
    record->guid = *guid;
    record->isBootEntry = is_boot_entry_name(name);
    record->readStatus = read_record_snapshot(record);
    return EFI_SUCCESS;
}

static EFI_STATUS enumerate_records(BOOLEAN allVariables) {
    CHAR16 *name = allocate_pool(MAX_NAME_BYTES);
    EFI_GUID guid = {0};
    EFI_STATUS status;
    if (!name) {
        return EFI_OUT_OF_RESOURCES;
    }
    name[0] = 0;
    UINTN enumerationCount = 0;
    for (;;) {
        UINTN nameCapacity = MAX_NAME_BYTES;
        status = runtimeServices->GetNextVariableName(&nameCapacity, name, &guid);
        if (status == EFI_NOT_FOUND) {
            status = EFI_SUCCESS;
            break;
        }
        if (EFI_ERROR(status)) {
            break;
        }
        if (++enumerationCount > 65536 || nameCapacity < 2 || nameCapacity > MAX_NAME_BYTES ||
            (nameCapacity & 1) || name[nameCapacity / 2 - 1]) {
            status = EFI_COMPROMISED_DATA;
            break;
        }
        if (allVariables || matches_variable_name(name)) {
            status = add_record(name, &guid);
            if (EFI_ERROR(status)) {
                break;
            }
        }
    }
    free_pool(name);
    if (EFI_ERROR(status)) {
        return status;
    }
    if (allVariables) {
        return EFI_SUCCESS;
    }
    // Direct read as well as enumeration: boot-service-only variable may be present here.
    UINTN size = 0;
    UINT32 attributes = 0;
    status = runtimeServices->GetVariable(L"UnlockID", unlockIdProbeGuid, &attributes, &size, 0);
    if (status == EFI_BUFFER_TOO_SMALL || status == EFI_SUCCESS) {
        return add_record(L"UnlockID", unlockIdProbeGuid);
    }
    print_text(L"UnlockID direct probe status: 0x");
    print_hex(status, 16);
    print_text(L" (not bypassed)\r\n");
    return EFI_SUCCESS;
}

static EFI_STATUS write_file_bytes(EFI_FILE_PROTOCOL *file, VOID *buffer, UINTN size) {
    UINTN bytesWritten = size;
    EFI_STATUS status = file->Write(file, &bytesWritten, buffer);
    return EFI_ERROR(status) ? status : (bytesWritten == size ? EFI_SUCCESS : EFI_DEVICE_ERROR);
}

static EFI_STATUS append_log_text(CHAR16 *text) {
    EFI_STATUS status = write_file_bytes(actionLog, text, utf16_length(text) * 2);
    if (!EFI_ERROR(status)) {
        status = actionLog->Flush(actionLog);
    }
    return status;
}

static EFI_STATUS append_record_log(CHAR16 *verb, VARIABLE_RECORD *record, EFI_STATUS result) {
    CHAR16 guidText[37], statusText[17];
    format_guid(&record->guid, guidText);
    format_hex(result, statusText, 16);
    EFI_STATUS status;
    if (EFI_ERROR(status = append_log_text(verb)) || EFI_ERROR(status = append_log_text(L" ")) ||
        EFI_ERROR(status = append_log_text(record->name)) ||
        EFI_ERROR(status = append_log_text(L" ")) ||
        EFI_ERROR(status = append_log_text(guidText)) ||
        EFI_ERROR(status = append_log_text(L" status=0x")) ||
        EFI_ERROR(status = append_log_text(statusText))) {
        return status;
    }
    return append_log_text(L"\r\n");
}

static EFI_STATUS open_log_storage(EFI_HANDLE image) {
    EFI_LOADED_IMAGE_PROTOCOL *loaded;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fileSystem;
    EFI_STATUS status;
    EFI_FILE_PROTOCOL *logBaseDirectory, *existingDirectory;
    status = bootServices->HandleProtocol(image, &loadedImageProtocolGuid, (VOID **)&loaded);
    if (EFI_ERROR(status)) {
        return status;
    }
    status = bootServices->HandleProtocol(loaded->DeviceHandle, &fileSystemProtocolGuid,
                                          (VOID **)&fileSystem);
    if (EFI_ERROR(status)) {
        return status;
    }
    status = fileSystem->OpenVolume(fileSystem, &logVolume);
    if (EFI_ERROR(status)) {
        return status;
    }
    status = logVolume->Open(logVolume, &logBaseDirectory, L"EfiVarReviewLogs",
                             EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                             EFI_FILE_DIRECTORY);
    if (EFI_ERROR(status)) {
        return status;
    }
    CHAR16 sessionName[] = L"Session-0000";
    for (UINTN i = 0; i < 65536; i++) {
        format_hex(i, sessionName + 8, 4);
        status = logBaseDirectory->Open(logBaseDirectory, &existingDirectory, sessionName,
                                        EFI_FILE_MODE_READ, 0);
        if (!EFI_ERROR(status)) {
            existingDirectory->Close(existingDirectory);
            continue;
        }
        if (status != EFI_NOT_FOUND) {
            logBaseDirectory->Close(logBaseDirectory);
            return status;
        }
        status = logBaseDirectory->Open(
            logBaseDirectory, &logDirectory, sessionName,
            EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, EFI_FILE_DIRECTORY);
        break;
    }
    logBaseDirectory->Close(logBaseDirectory);
    if (!logDirectory) {
        return EFI_OUT_OF_RESOURCES;
    }
    if (EFI_ERROR(status)) {
        return status;
    }
    print_text(L"Session directory on tool's own drive: \\EfiVarReviewLogs\\");
    print_text(sessionName);
    print_text(L"\r\n");
    status = logDirectory->Open(logDirectory, &actionLog, L"actions.txt",
                                EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
    if (EFI_ERROR(status)) {
        return status;
    }
    return append_log_text(
        L"\xFEFF"
        L"EfiVarReview v3 - UTF-16LE log. No variable-data backups.\r\n");
}

static EFI_STATUS verify_record_unchanged(VARIABLE_RECORD *record) {
    // Reject stale selections if the size, attributes, or bytes have changed.
    UINTN size = record->size;
    UINT32 attributes = 0;
    VOID *currentData = allocate_pool(size);
    if (!currentData) {
        return EFI_OUT_OF_RESOURCES;
    }
    EFI_STATUS status =
        runtimeServices->GetVariable(record->name, &record->guid, &attributes, &size, currentData);
    if (!EFI_ERROR(status) && (attributes != record->attributes || size != record->size ||
                               !bytes_equal(currentData, record->data, size))) {
        status = EFI_ABORTED;
    }
    free_pool(currentData);
    return status;
}

static EFI_STATUS delete_record(VARIABLE_RECORD *record) {
    if (!record->selected || !can_delete_record(record)) {
        return EFI_ACCESS_DENIED;
    }
    EFI_STATUS status = verify_record_unchanged(record);
    if (EFI_ERROR(status)) {
        return status;
    }
    // Standard deletion only: no retries with different attributes and no raw flash writes.
    status = runtimeServices->SetVariable(record->name, &record->guid, record->attributes, 0, 0);
    if (EFI_ERROR(status)) {
        return status;
    }
    UINTN size = 0;
    UINT32 attributes = 0;
    status = runtimeServices->GetVariable(record->name, &record->guid, &attributes, &size, 0);
    return status == EFI_NOT_FOUND
               ? EFI_SUCCESS
               : (EFI_ERROR(status) && status != EFI_BUFFER_TOO_SMALL ? status : EFI_ABORTED);
}

static BOOLEAN loggingEnabled = FALSE;

static VOID try_log_record(CHAR16 *verb, VARIABLE_RECORD *record, EFI_STATUS result) {
    // Logging is best effort. A failed write disables further log attempts.
    if (loggingEnabled && (!actionLog || EFI_ERROR(append_record_log(verb, record, result)))) {
        loggingEnabled = FALSE;
    }
}

static EFI_STATUS delete_selected_record(VARIABLE_RECORD *record) {
    record->selected = TRUE;
    try_log_record(L"DELETE_ATTEMPT_NO_BACKUP", record, EFI_SUCCESS);
    EFI_STATUS status = delete_record(record);
    try_log_record(EFI_ERROR(status) ? L"DELETE_FAILED" : L"DELETE_VERIFIED_ABSENT", record,
                   status);
    return status;
}

static VOID print_decimal(UINTN value) {
    CHAR16 buffer[24];
    UINTN position = 23;
    buffer[position] = 0;
    do {
        buffer[--position] = (CHAR16)('0' + value % 10);
        value /= 10;
    } while (value);
    print_text(buffer + position);
}

static BOOLEAN confirm_clear_all(VOID) {
    static const CHAR16 confirmation[] = L"DELETE ALL";
    CHAR16 input[32];
    UINTN length = 0;
    BOOLEAN overflow = FALSE;
    print_text(
        L"\r\nWARNING: CLEAR ALL EFI VARIABLES\r\n"
        L"This can erase boot entries and firmware settings and leave your PC\r\n"
        L"unable to boot or POST. NO VARIABLE BACKUP. No undo.\r\n"
        L"Have the correct BIOS ROM for your exact board/model/revision ready.\r\n"
        L"Make sure your board supports Q-Flash Plus / BIOS Flashback or an\r\n"
        L"equivalent recovery method that works when the PC cannot POST.\r\n"
        L"Ordinary Q-Flash is not the same as Q-Flash Plus. Check your manual.\r\n"
        L"You may need to clear CMOS (jumper/button or battery removal),\r\n"
        L"following the board manual with power disconnected. CMOS reset or\r\n"
        L"a BIOS reflash is NOT guaranteed to restore deleted variables.\r\n"
        L"All exposed names/GUIDs are included; protected/unreadable variables\r\n"
        L"are blocked and firmware may reject or recreate others.\r\n"
        L"Type DELETE ALL then Enter to proceed; Esc or any other text cancels: ");
    systemTable->ConIn->Reset(systemTable->ConIn, FALSE);
    for (;;) {
        EFI_INPUT_KEY key;
        UINTN eventIndex;
        if (EFI_ERROR(systemTable->ConIn->ReadKeyStroke(systemTable->ConIn, &key))) {
            bootServices->WaitForEvent(1, &systemTable->ConIn->WaitForKey, &eventIndex);
            continue;
        }
        if (key.ScanCode == 0x17) {
            print_text(L"\r\n");
            return FALSE;
        }
        if (key.UnicodeChar == '\r') {
            print_text(L"\r\n");
            return !overflow && length == utf16_length(confirmation) &&
                   bytes_equal(input, confirmation, length * sizeof(CHAR16));
        }
        if (key.UnicodeChar == '\b' && length) {
            length--;
            print_text(L"\b \b");
        } else if (key.UnicodeChar >= 32) {
            if (length < sizeof(input) / sizeof(input[0])) {
                input[length++] = key.UnicodeChar;
                CHAR16 echo[] = {key.UnicodeChar, 0};
                print_text(echo);
            } else {
                overflow = TRUE;
            }
        }
    }
}

EFI_STATUS EFIAPI EfiMain(EFI_HANDLE image, EFI_SYSTEM_TABLE *table) {
    systemTable = table;
    bootServices = systemTable->BootServices;
    runtimeServices = systemTable->RuntimeServices;
    UINTN attempted = 0, deleted = 0, failed = 0, skipped = 0, blocked = 0;
    print_text(L"\r\nEFI Variable Tool v3 (x64)\r\n"
               L"[1/Enter] Review matching variables individually\r\n"
               L"[2] Clear ALL EFI variables (DANGER; confirmation required)\r\n"
               L"[Q] Return to boot menu\r\nSelect: ");
    systemTable->ConIn->Reset(systemTable->ConIn, FALSE);
    CHAR16 mode;
    do {
        mode = ascii_lower(read_key());
    } while (mode != '1' && mode != '2' && mode != 'q' && mode != '\r');
    if (mode == 'q') {
        return EFI_SUCCESS;
    }
    BOOLEAN allVariables = mode == '2';
    EFI_STATUS status;
    if (!allVariables) {
        print_text(
            L"\r\nY DELETES THE DISPLAYED VARIABLE IMMEDIATELY. No "
            L"final confirmation.\r\nN/Enter skips. Q stops; previous deletions remain. NO "
            L"BACKUPS.\r\nLogging is optional: write failures do not prevent deletion.\r\nMatches "
            L"HardwareReport names plus ALL Boot0000-BootFFFF entries.\r\nFirmware protections are "
            L"respected. This does not change the TPM EK.\r\n\r\n");
        // Load optional additions before collecting the complete review list.
        status = load_custom_names(image);
        if (status == EFI_NOT_FOUND) {
            print_text(L"No efi-vars.txt beside this tool; using built-in matches.\r\n");
        } else if (EFI_ERROR(status)) {
            print_text(L"Custom list unreadable or invalid (0x");
            print_hex(status, 16);
            print_text(L"); using built-in matches only.\r\n");
        } else {
            print_text(L"Additional exact names loaded from efi-vars.txt: ");
            print_decimal(customNameCount);
            print_text(L"\r\n");
        }
    }
    status = enumerate_records(allVariables);
    if (EFI_ERROR(status)) {
        print_text(L"Enumeration incomplete; deletion disabled. Status 0x");
        print_hex(status, 16);
        goto finish;
    }
    if (!recordCount) {
        print_text(L"No matching variables exposed by firmware.\r\n");
        goto finish;
    }
    if (allVariables) {
        print_text(L"\r\nVariables collected: ");
        print_decimal(recordCount);
        print_text(L"\r\n");
        if (!confirm_clear_all()) {
            print_text(L"Cancelled. No variables deleted.\r\n");
            goto finish;
        }
    }
    status = open_log_storage(image);
    loggingEnabled = !EFI_ERROR(status);
    if (!loggingEnabled) {
        print_text(L"Log unavailable (0x");
        print_hex(status, 16);
        print_text(L"). Continuing WITHOUT a saved log.\r\n");
    }
    // Bulk mode requires the typed confirmation above; review mode requires Y.
    for (UINTN i = 0; i < recordCount; i++) {
        VARIABLE_RECORD *record = &records[i];
        print_text(L"\r\n[");
        print_decimal(i + 1);
        print_text(L"/");
        print_decimal(recordCount);
        print_text(L"] ");
        print_record(record);
        if (!can_delete_record(record)) {
            blocked++;
            print_text(L"BLOCKED: read error or authenticated attributes. Read status 0x");
            print_hex(record->readStatus, 16);
            print_text(L"\r\n");
            continue;
        }
        if (!allVariables) {
            // Discard queued input so a previous keypress does not select the next variable.
            systemTable->ConIn->Reset(systemTable->ConIn, FALSE);
            print_text(L"Delete THIS variable NOW? Y=delete, N/Enter=skip, Q=stop: ");
            CHAR16 answer;
            do {
                answer = ascii_lower(read_key());
            } while (answer != 'y' && answer != 'n' && answer != 'q' && answer != '\r');
            print_text(L"\r\n");
            if (answer == 'q') {
                print_text(L"Stopped by user.\r\n");
                break;
            }
            if (answer != 'y') {
                skipped++;
                print_text(L"Skipped.\r\n");
                continue;
            }
        }
        BOOLEAN hadLogBeforeDeletion = loggingEnabled;
        attempted++;
        status = delete_selected_record(record);
        if (EFI_ERROR(status)) {
            failed++;
            print_text(L"FAILED / not verified absent. EFI status 0x");
            print_hex(status, 16);
            print_text(L"\r\n");
        } else {
            deleted++;
            print_text(L"DELETED - verified absent.\r\n");
        }
        if (hadLogBeforeDeletion && !loggingEnabled) {
            print_text(L"Log write failed; continuing without a saved log.\r\n");
        }
    }
finish:
    print_text(L"\r\nResults: ");
    print_decimal(deleted);
    print_text(L" deleted, ");
    print_decimal(failed);
    print_text(L" failed, ");
    print_decimal(skipped);
    print_text(L" skipped, ");
    print_decimal(blocked);
    print_text(L" blocked; ");
    print_decimal(attempted);
    print_text(L" attempts.\r\n");
    print_text(L"Press any key to return to the boot menu.\r\n");
    systemTable->ConIn->Reset(systemTable->ConIn, FALSE);
    read_key();
    if (actionLog) {
        actionLog->Close(actionLog);
    }
    if (logDirectory) {
        logDirectory->Close(logDirectory);
    }
    if (logVolume) {
        logVolume->Close(logVolume);
    }
    for (UINTN i = 0; i < recordCount; i++) {
        free_pool(records[i].name);
        free_pool(records[i].data);
    }
    recordCount = snapshotBytes = 0;
    actionLog = logDirectory = logVolume = 0;
    loggingEnabled = FALSE;
    return EFI_SUCCESS;
}
