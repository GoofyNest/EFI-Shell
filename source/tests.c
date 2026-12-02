// Host-only tests. EfiMain is exercised only with mocked firmware services.
#include <stdlib.h>
#include <stdio.h>
#undef NULL
#define memcpy review_memcpy
#define memset review_memset
#include "app.c"
static EFI_BOOT_SERVICES mockBootServices;
static EFI_RUNTIME_SERVICES mockRuntimeServices;
static UINT8 liveData[4] = {1, 2, 3, 4};
static UINT32 liveAttributes = 7;
static BOOLEAN variablePresent = TRUE, refuseDeletion = FALSE, recreateVariable = FALSE;
static unsigned setVariableCalls, failedChecks, totalChecks;

static EFI_STATUS EFIAPI mock_write_failure(EFI_FILE_PROTOCOL *f, UINTN *n, VOID *d) {
    (void)f;
    (void)n;
    (void)d;
    return EFI_WRITE_PROTECTED;
}

static EFI_STATUS EFIAPI mock_allocate_pool(EFI_MEMORY_TYPE t, UINTN n, VOID **p) {
    (void)t;
    *p = malloc(n);
    return *p ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES;
}

static EFI_STATUS EFIAPI mock_free_pool(VOID *p) {
    free(p);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mock_get_variable(CHAR16 *n, EFI_GUID *g, UINT32 *a, UINTN *z, VOID *d) {
    (void)n;
    (void)g;
    if (!variablePresent) {
        return EFI_NOT_FOUND;
    }
    *a = liveAttributes;
    if (*z < 4) {
        *z = 4;
        return EFI_BUFFER_TOO_SMALL;
    }
    *z = 4;
    memcpy(d, liveData, 4);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mock_set_variable(CHAR16 *n, EFI_GUID *g, UINT32 a, UINTN z, VOID *d) {
    (void)n;
    (void)g;
    setVariableCalls++;
    if (a != liveAttributes || z || d) {
        return EFI_INVALID_PARAMETER;
    }
    if (refuseDeletion) {
        return EFI_WRITE_PROTECTED;
    }
    variablePresent = recreateVariable;
    return EFI_SUCCESS;
}

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        totalChecks++;                                                                             \
        if (!(x)) {                                                                                \
            printf("FAIL line %d: %s\n", __LINE__, #x);                                            \
            failedChecks++;                                                                        \
        }                                                                                          \
    } while (0)
static EFI_LOADED_IMAGE_PROTOCOL configLoaded;
static EFI_SIMPLE_FILE_SYSTEM_PROTOCOL configFs;
static EFI_FILE_PROTOCOL configVolume, configFile;
static UINT8 testPath[4096];
static const UINT8 configBytes[] = "CustomFromFile\n";
static EFI_STATUS configOpenStatus = EFI_SUCCESS, configReadStatus = EFI_SUCCESS;
static unsigned configCloses;
static CHAR16 openedPath[1024];

static EFI_STATUS EFIAPI mock_config_handle_protocol(EFI_HANDLE h, EFI_GUID *g, VOID **p) {
    (void)h;
    if (bytes_equal(g, &loadedImageProtocolGuid, sizeof(*g))) {
        *p = &configLoaded;
    } else if (bytes_equal(g, &fileSystemProtocolGuid, sizeof(*g))) {
        *p = &configFs;
    } else {
        return EFI_NOT_FOUND;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mock_open_volume(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *f,
                                          EFI_FILE_PROTOCOL **p) {
    (void)f;
    *p = &configVolume;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mock_open_file(EFI_FILE_PROTOCOL *f, EFI_FILE_PROTOCOL **p, CHAR16 *n,
                                        UINT64 mode, UINT64 attributes) {
    (void)f;
    CHECK(mode == EFI_FILE_MODE_READ);
    CHECK(attributes == 0);
    memcpy(openedPath, n, (utf16_length(n) + 1) * 2);
    if (EFI_ERROR(configOpenStatus)) {
        return configOpenStatus;
    }
    *p = &configFile;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mock_read_file(EFI_FILE_PROTOCOL *f, UINTN *n, VOID *p) {
    (void)f;
    if (EFI_ERROR(configReadStatus)) {
        return configReadStatus;
    }
    if (*n < sizeof(configBytes) - 1) {
        return EFI_BUFFER_TOO_SMALL;
    }
    *n = sizeof(configBytes) - 1;
    memcpy(p, configBytes, *n);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mock_close_file(EFI_FILE_PROTOCOL *f) {
    (void)f;
    configCloses++;
    return EFI_SUCCESS;
}

static VOID build_mock_image_path(const CHAR16 *name) {
    UINTN bytes = 4 + (utf16_length(name) + 1) * 2;
    memset(testPath, 0, sizeof(testPath));
    testPath[0] = MEDIA_DEVICE_PATH;
    testPath[1] = MEDIA_FILEPATH_DP;
    testPath[2] = (UINT8)bytes;
    testPath[3] = (UINT8)(bytes >> 8);
    memcpy(testPath + 4, name, bytes - 4);
    testPath[bytes] = END_DEVICE_PATH_TYPE;
    testPath[bytes + 1] = END_ENTIRE_DEVICE_PATH_SUBTYPE;
    testPath[bytes + 2] = 4;
    configLoaded.FilePath = (EFI_DEVICE_PATH_PROTOCOL *)testPath;
}

static VOID test_custom_names(VOID) {
    const UINT8 sample[] =
        "\xef\xbb\xbf# names\r\n  CustomOne \t\r\ncustomone\n\nCustomTwo\rLastName";
    CHECK(parse_custom_names(sample, sizeof(sample) - 1) == EFI_SUCCESS);
    CHECK(customNameCount == 3);
    CHECK(matches_variable_name(L"CUSTOMONE"));
    CHECK(matches_variable_name(L"CustomTwo"));
    CHECK(matches_variable_name(L"LastName"));
    CHECK(!matches_variable_name(L"CustomOneCopy"));
    CHECK(!matches_variable_name(L"OtherCustomOne"));
    CHECK(matches_variable_name(L"PBRDevicePath"));
    const UINT8 unicode[] = "T\xc3\xa9st\n";
    CHECK(parse_custom_names(unicode, sizeof(unicode) - 1) == EFI_SUCCESS);
    CHECK(matches_variable_name(L"T\u00e9st"));
    const UINT8 utf16[] = {0xff, 0xfe, 'W', 0, 'i', 0, 'd', 0, 'e', 0, '\r', 0, '\n', 0};
    CHECK(parse_custom_names(utf16, sizeof(utf16)) == EFI_SUCCESS);
    CHECK(matches_variable_name(L"Wide"));
    const UINT8 supplementary[] = "Face\xf0\x9f\x98\x80";
    CHAR16 supplementaryName[] = {'F', 'a', 'c', 'e', 0xd83d, 0xde00, 0};
    CHECK(parse_custom_names(supplementary, sizeof(supplementary) - 1) == EFI_SUCCESS);
    CHECK(matches_variable_name(supplementaryName));
    const UINT8 bad[] = {0xc0, 0x80}, zero[] = {'A', 0, 'B'}, odd[] = {0xff, 0xfe, 'A'},
                surrogate[] = {0xff, 0xfe, 0x00, 0xd8};
    CHECK(parse_custom_names(bad, sizeof(bad)) == EFI_COMPROMISED_DATA);
    CHECK(customNameCount == 0);
    CHECK(parse_custom_names(zero, sizeof(zero)) == EFI_COMPROMISED_DATA);
    CHECK(parse_custom_names(odd, sizeof(odd)) == EFI_COMPROMISED_DATA);
    CHECK(parse_custom_names(surrogate, sizeof(surrogate)) == EFI_COMPROMISED_DATA);
    const UINT8 wildcard[] = "ValidName\nNot*Exact";
    CHECK(parse_custom_names(wildcard, sizeof(wildcard) - 1) == EFI_INVALID_PARAMETER);
    CHECK(customNameCount == 0);
    CHECK(!matches_variable_name(L"ValidName"));
    UINT8 longName[MAX_CUSTOM_NAME + 1];
    memset(longName, 'A', sizeof(longName));
    CHECK(parse_custom_names(longName, MAX_CUSTOM_NAME) == EFI_SUCCESS);
    CHECK(parse_custom_names(longName, sizeof(longName)) == EFI_BAD_BUFFER_SIZE);
    CHECK(customNameCount == 0);
    CHECK(parse_custom_names(sample, MAX_CONFIG_BYTES + 1) == EFI_BAD_BUFFER_SIZE);
    UINT8 many[2048];
    UINTN used = 0;
    for (unsigned i = 0; i < MAX_CUSTOM_NAMES; i++) {
        used += (UINTN)sprintf((char *)many + used, "Name%u\n", i);
    }
    CHECK(parse_custom_names(many, used) == EFI_SUCCESS);
    CHECK(customNameCount == MAX_CUSTOM_NAMES);
    used += (UINTN)sprintf((char *)many + used, "Overflow\n");
    CHECK(parse_custom_names(many, used) == EFI_OUT_OF_RESOURCES);
    CHECK(customNameCount == 0);
    CHECK(parse_custom_names(sample, 0) == EFI_SUCCESS);
    CHECK(customNameCount == 0);
    CHAR16 path[1024];
    build_mock_image_path(L"\\EFI\\Tools\\EfiVarReview.efi");
    CHECK(get_config_path(configLoaded.FilePath, path, 1024) == EFI_SUCCESS);
    CHECK(bytes_equal(path, L"\\EFI\\Tools\\efi-vars.txt", sizeof(L"\\EFI\\Tools\\efi-vars.txt")));
    build_mock_image_path(L"\\Different\\Renamed.efi");
    CHECK(get_config_path(configLoaded.FilePath, path, 1024) == EFI_SUCCESS);
    CHECK(bytes_equal(path, L"\\Different\\efi-vars.txt", sizeof(L"\\Different\\efi-vars.txt")));
    build_mock_image_path(L"BOOTX64.EFI");
    CHECK(get_config_path(configLoaded.FilePath, path, 1024) == EFI_SUCCESS);
    CHECK(bytes_equal(path, L"efi-vars.txt", sizeof(L"efi-vars.txt")));
    testPath[2] = 3;
    CHECK(get_config_path(configLoaded.FilePath, path, 1024) == EFI_COMPROMISED_DATA);
    build_mock_image_path(L"\\EFI\\Tools\\EfiVarReview.efi");
    CHECK(get_config_path(configLoaded.FilePath, path, 16) == EFI_BAD_BUFFER_SIZE);
    bootServices->HandleProtocol = mock_config_handle_protocol;
    configFs.OpenVolume = mock_open_volume;
    configVolume.Open = mock_open_file;
    configVolume.Close = mock_close_file;
    configFile.Read = mock_read_file;
    configFile.Close = mock_close_file;
    configCloses = 0;
    CHECK(load_custom_names((VOID *)1) == EFI_SUCCESS);
    CHECK(matches_variable_name(L"CustomFromFile"));
    CHECK(configCloses == 2);
    CHECK(bytes_equal(openedPath, L"\\EFI\\Tools\\efi-vars.txt",
                      sizeof(L"\\EFI\\Tools\\efi-vars.txt")));
    configOpenStatus = EFI_NOT_FOUND;
    configCloses = 0;
    CHECK(load_custom_names((VOID *)1) == EFI_NOT_FOUND);
    CHECK(customNameCount == 0);
    CHECK(configCloses == 1);
    configOpenStatus = EFI_SUCCESS;
    configReadStatus = EFI_DEVICE_ERROR;
    configCloses = 0;
    CHECK(load_custom_names((VOID *)1) == EFI_DEVICE_ERROR);
    CHECK(customNameCount == 0);
    CHECK(configCloses == 2);
    configReadStatus = EFI_SUCCESS;
    CHECK(setVariableCalls == 0);
    customNameCount = 0;
}

static EFI_SYSTEM_TABLE bulkTable;
static EFI_SIMPLE_TEXT_INPUT_PROTOCOL bulkInput;
static EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL bulkOutput;
static const CHAR16 *bulkKeys;
static UINTN bulkKeyIndex, bulkEnumIndex;
static BOOLEAN bulkPresent[3], bulkEnumFailure, sawRecoveryWarning;
static UINTN bulkWrites;
static CHAR16 *bulkNames[] = {L"UnrelatedVendorSetting", L"BootOrder", L"PK"};

static EFI_STATUS EFIAPI bulk_print(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *out, CHAR16 *text) {
    (void)out;
    for (UINTN i = 0; text[i]; i++) {
        if (starts_with_ignore_case(text + i, L"Q-Flash Plus / BIOS Flashback")) {
            sawRecoveryWarning = TRUE;
        }
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI bulk_reset(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *in, BOOLEAN extended) {
    (void)in;
    (void)extended;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI bulk_read_key(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *in, EFI_INPUT_KEY *key) {
    (void)in;
    if (!bulkKeys[bulkKeyIndex]) {
        fprintf(stderr, "Mock key sequence exhausted\n");
        exit(2);
    }
    key->UnicodeChar = bulkKeys[bulkKeyIndex++];
    key->ScanCode = key->UnicodeChar == 27 ? 0x17 : 0;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI bulk_handle(EFI_HANDLE h, EFI_GUID *g, VOID **p) {
    (void)h;
    (void)g;
    (void)p;
    return EFI_UNSUPPORTED;
}

static EFI_STATUS EFIAPI bulk_next(UINTN *size, CHAR16 *name, EFI_GUID *guid) {
    if (bulkEnumFailure && bulkEnumIndex == 1) {
        return EFI_DEVICE_ERROR;
    }
    if (bulkEnumIndex == 3) {
        return EFI_NOT_FOUND;
    }
    CHAR16 *next = bulkNames[bulkEnumIndex++];
    *size = (utf16_length(next) + 1) * sizeof(CHAR16);
    memcpy(name, next, *size);
    memset(guid, 0, sizeof(*guid));
    return EFI_SUCCESS;
}

static UINTN bulk_index(CHAR16 *name) {
    for (UINTN i = 0; i < 3; i++) {
        if (utf16_length(name) == utf16_length(bulkNames[i]) &&
            bytes_equal(name, bulkNames[i], utf16_length(name) * sizeof(CHAR16))) {
            return i;
        }
    }
    return 3;
}

static EFI_STATUS EFIAPI bulk_get(CHAR16 *name, EFI_GUID *guid, UINT32 *attrs, UINTN *size, VOID *data) {
    (void)guid;
    UINTN index = bulk_index(name);
    if (index == 3 || !bulkPresent[index]) {
        return EFI_NOT_FOUND;
    }
    *attrs = index == 2 ? 0x27 : 7;
    if (*size < 4) {
        *size = 4;
        return EFI_BUFFER_TOO_SMALL;
    }
    *size = 4;
    memcpy(data, liveData, 4);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI bulk_set(CHAR16 *name, EFI_GUID *guid, UINT32 attrs, UINTN size, VOID *data) {
    (void)guid;
    bulkWrites++;
    UINTN index = bulk_index(name);
    CHECK(index < 2);
    CHECK(attrs == 7 && size == 0 && data == 0);
    if (index == 1) {
        return EFI_WRITE_PROTECTED;
    }
    bulkPresent[index] = FALSE;
    return EFI_SUCCESS;
}

static VOID run_bulk(const CHAR16 *keys, BOOLEAN enumFailure) {
    bulkKeys = keys;
    bulkKeyIndex = bulkEnumIndex = bulkWrites = 0;
    bulkEnumFailure = enumFailure;
    sawRecoveryWarning = FALSE;
    for (UINTN i = 0; i < 3; i++) {
        bulkPresent[i] = TRUE;
    }
    CHECK(EfiMain((VOID *)1, &bulkTable) == EFI_SUCCESS);
    CHECK(recordCount == 0 && snapshotBytes == 0);
}

static VOID test_bulk_flow(VOID) {
    bulkTable.BootServices = &mockBootServices;
    bulkTable.RuntimeServices = &mockRuntimeServices;
    bulkTable.ConIn = &bulkInput;
    bulkTable.ConOut = &bulkOutput;
    bulkInput.Reset = bulk_reset;
    bulkInput.ReadKeyStroke = bulk_read_key;
    bulkOutput.OutputString = bulk_print;
    mockBootServices.HandleProtocol = bulk_handle;
    mockRuntimeServices.GetNextVariableName = bulk_next;
    mockRuntimeServices.GetVariable = bulk_get;
    mockRuntimeServices.SetVariable = bulk_set;
    run_bulk(L"2\rx", FALSE);
    CHECK(bulkWrites == 0 && sawRecoveryWarning);
    run_bulk(L"2DELETE ALLX\rx", FALSE);
    CHECK(bulkWrites == 0);
    run_bulk(L"2\x1b" L"x", FALSE);
    CHECK(bulkWrites == 0);
    run_bulk(L"2delete all\rx", FALSE);
    CHECK(bulkWrites == 0);
    run_bulk(L"2DELETE ALL\rx", FALSE);
    CHECK(sawRecoveryWarning && bulkWrites == 2);
    CHECK(!bulkPresent[0] && bulkPresent[1] && bulkPresent[2]);
    run_bulk(L"2DELETE ALLX\b\rx", FALSE);
    CHECK(bulkWrites == 2);
    run_bulk(L"2x", TRUE);
    CHECK(bulkWrites == 0 && !sawRecoveryWarning);
    run_bulk(L"1x", FALSE);
    CHECK(bulkWrites == 0); // Default matching excludes all three bulk-only names.
    run_bulk(L"qx", FALSE);
    CHECK(bulkWrites == 0 && bulkEnumIndex == 0);
}

int main(void) {
    bootServices = &mockBootServices;
    runtimeServices = &mockRuntimeServices;
    bootServices->AllocatePool = mock_allocate_pool;
    bootServices->FreePool = mock_free_pool;
    runtimeServices->GetVariable = mock_get_variable;
    runtimeServices->SetVariable = mock_set_variable;
    test_custom_names();
    CHECK(matches_variable_name(L"UnlockID"));
    CHECK(matches_variable_name(L"unlockidCopy"));
    CHECK(matches_variable_name(L"OfflineUniqueIDRandomSeed"));
    CHECK(matches_variable_name(L"OFFLINEUNIQUEIDEKPubCRC"));
    CHECK(!matches_variable_name(L"Offline"));
    CHECK(!matches_variable_name(L"OfflineOther"));
    CHECK(!matches_variable_name(L"OfflineUnique"));
    CHECK(matches_variable_name(L"PBRDevicePath"));
    CHECK(matches_variable_name(L"pbrdevicepath"));
    CHECK(matches_variable_name(L"  PBRDevicePath\t"));
    CHECK(!matches_variable_name(L"PBRDevice"));
    CHECK(!matches_variable_name(L"PBRDevicePathCopy"));
    CHECK(!matches_variable_name(L"OtherPBRDevicePath"));
    CHECK(matches_variable_name(L"BugCheckCode"));
    CHECK(matches_variable_name(L"bugcheckcode"));
    CHECK(matches_variable_name(L"BugCheckParameter"));
    CHECK(matches_variable_name(L"BugCheckParameter1"));
    CHECK(matches_variable_name(L"BugCheckParameter2"));
    CHECK(matches_variable_name(L"BugCheckParameter3"));
    CHECK(matches_variable_name(L"BugCheckParameter4"));
    CHECK(!matches_variable_name(L"BugCheckCodeOther"));
    CHECK(!matches_variable_name(L"BugCheckParameter5"));
    CHECK(!matches_variable_name(L"BugCheckParameterOther"));
    CHECK(matches_variable_name(L"DmiVar01"));
    CHECK(matches_variable_name(L"MacAddrVar9"));
    CHECK(matches_variable_name(L"TestMacInfoXYZ"));
    CHECK(matches_variable_name(L"OA3MSDM"));
    CHECK(matches_variable_name(L"oa3msdmCopy"));
    CHECK(matches_variable_name(L"AUTOPILOT_MARKER"));
    CHECK(!matches_variable_name(L"AUTOPILOT_MARKER_extra"));
    CHECK(matches_variable_name(L"DeviceLink"));
    CHECK(!matches_variable_name(L"DeviceLinkExtra"));
    CHECK(matches_variable_name(L"IdkKeyId"));
    for (CHAR16 c = '0'; c <= '6'; c++) {
        CHAR16 n[] = L"Boot0000";
        n[7] = c;
        CHECK(matches_variable_name(n));
        CHECK(is_boot_entry_name(n));
    }
    CHECK(matches_variable_name(L"Boot0007"));
    CHECK(matches_variable_name(L"Boot000E"));
    CHECK(matches_variable_name(L"Boot000F"));
    CHECK(matches_variable_name(L"boot00af"));
    CHECK(matches_variable_name(L"BootFFFF"));
    CHECK(!matches_variable_name(L"Boot000G"));
    CHECK(!matches_variable_name(L"Boot00000"));
    CHECK(!matches_variable_name(L"BootABC"));
    CHECK(!matches_variable_name(L"BootOrder"));
    CHECK(!matches_variable_name(L"BootCurrent"));
    CHECK(!matches_variable_name(L"PK"));
    CHECK(!matches_variable_name(L"db"));
    CHECK(!matches_variable_name(L"KEK"));
    CHECK(matches_variable_name(L"  UnlockID\t"));
    VARIABLE_RECORD record = {0};
    UINT8 saved[4] = {1, 2, 3, 4};
    record.name = L"UnlockID";
    record.guid = unlockIdVendorGuid;
    record.attributes = 7;
    record.size = 4;
    record.data = saved;
    CHECK(delete_record(&record) == EFI_ACCESS_DENIED);
    CHECK(setVariableCalls == 0);
    record.selected = TRUE;
    record.attributes = 0x27;
    CHECK(delete_record(&record) == EFI_ACCESS_DENIED);
    CHECK(setVariableCalls == 0);
    record.attributes = 7;
    record.readStatus = EFI_DEVICE_ERROR;
    CHECK(delete_record(&record) == EFI_ACCESS_DENIED);
    CHECK(setVariableCalls == 0);
    record.readStatus = EFI_SUCCESS;
    liveData[1] = 9;
    CHECK(delete_record(&record) == EFI_ABORTED);
    CHECK(setVariableCalls == 0);
    liveData[1] = 2;
    liveAttributes = 3;
    CHECK(delete_record(&record) == EFI_ABORTED);
    CHECK(setVariableCalls == 0);
    liveAttributes = 7;
    refuseDeletion = TRUE;
    CHECK(delete_record(&record) == EFI_WRITE_PROTECTED);
    CHECK(setVariableCalls == 1);
    refuseDeletion = FALSE;
    recreateVariable = TRUE;
    CHECK(delete_record(&record) == EFI_ABORTED);
    CHECK(setVariableCalls == 2);
    recreateVariable = FALSE;
    CHECK(delete_record(&record) == EFI_SUCCESS);
    CHECK(setVariableCalls == 3);
    CHECK(!variablePresent);
    variablePresent = TRUE;
    record.name = L"Boot0000";
    record.isBootEntry = TRUE;
    CHECK(delete_record(&record) == EFI_SUCCESS);
    CHECK(!variablePresent);
    variablePresent = TRUE;
    record.name = L"PBRDevicePath";
    record.isBootEntry = FALSE;
    CHECK(delete_record(&record) == EFI_SUCCESS);
    CHECK(!variablePresent);
    variablePresent = TRUE;
    record.selected = FALSE;
    loggingEnabled = FALSE;
    actionLog = 0;
    CHECK(delete_selected_record(&record) == EFI_SUCCESS);
    CHECK(!variablePresent);
    CHECK(record.selected);
    EFI_FILE_PROTOCOL readonlyLog = {0};
    readonlyLog.Write = mock_write_failure;
    variablePresent = TRUE;
    record.selected = FALSE;
    loggingEnabled = TRUE;
    actionLog = &readonlyLog;
    CHECK(delete_selected_record(&record) == EFI_SUCCESS);
    CHECK(!variablePresent);
    CHECK(!loggingEnabled);
    variablePresent = TRUE;
    refuseDeletion = TRUE;
    loggingEnabled = FALSE;
    actionLog = 0;
    CHECK(delete_selected_record(&record) == EFI_WRITE_PROTECTED);
    CHECK(variablePresent);
    refuseDeletion = FALSE;
    CHECK(delete_selected_record(&record) == EFI_SUCCESS);
    CHECK(!variablePresent);
    test_bulk_flow();
    printf("%u checks, %u failures. Mock firmware only.\n", totalChecks, failedChecks);
    return failedChecks ? 1 : 0;
}
