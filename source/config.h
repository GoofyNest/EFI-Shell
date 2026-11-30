// Optional, additive exact-name list loaded from beside the running EFI image.
// Included by app.c after its private memory/string helpers; not a public API.
#pragma once
#define MAX_CUSTOM_NAMES 128
#define MAX_CUSTOM_NAME 255
#define MAX_CONFIG_BYTES 65536
static CHAR16 customNames[MAX_CUSTOM_NAMES][MAX_CUSTOM_NAME + 1];
static UINTN customNameCount;

static BOOLEAN matches_custom_name(const CHAR16 *name, UINTN size) {
    for (UINTN i = 0; i < customNameCount; i++) {
        if (utf16_length(customNames[i]) != size) {
            continue;
        }
        UINTN j = 0;
        while (j < size && ascii_lower(name[j]) == ascii_lower(customNames[i][j])) {
            j++;
        }
        if (j == size) {
            return TRUE;
        }
    }
    return FALSE;
}

static EFI_STATUS add_custom_name_line(const CHAR16 *line, UINTN size) {
    while (size && (line[size - 1] == ' ' || line[size - 1] == '\t')) {
        size--;
    }
    while (size && (*line == ' ' || *line == '\t')) {
        line++;
        size--;
    }
    if (!size || line[0] == '#') {
        return EFI_SUCCESS;
    }
    if (size > MAX_CUSTOM_NAME) {
        return EFI_BAD_BUFFER_SIZE;
    }
    for (UINTN i = 0; i < size; i++) {
        if (line[i] == '*' || line[i] == '?') {
            return EFI_INVALID_PARAMETER;
        }
    }
    if (matches_custom_name(line, size)) {
        return EFI_SUCCESS;
    }
    if (customNameCount == MAX_CUSTOM_NAMES) {
        return EFI_OUT_OF_RESOURCES;
    }
    memcpy(customNames[customNameCount], line, size * sizeof(CHAR16));
    customNames[customNameCount++][size] = 0;
    return EFI_SUCCESS;
}

// UTF-8 (optional BOM) and UTF-16LE with BOM, including surrogate validation.
static EFI_STATUS parse_custom_names(const UINT8 *data, UINTN size) {
    customNameCount = 0;
    if (size > MAX_CONFIG_BYTES) {
        return EFI_BAD_BUFFER_SIZE;
    }
    CHAR16 *decoded = allocate_pool((size + 1) * sizeof(CHAR16));
    if (!decoded) {
        return EFI_OUT_OF_RESOURCES;
    }
    UINTN position = 0, decodedLength = 0, lineStart = 0;
    BOOLEAN isUtf16 = size >= 2 && data[0] == 0xff && data[1] == 0xfe;
    EFI_STATUS status = EFI_SUCCESS;
    if (isUtf16) {
        position = 2;
    } else if (size >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf) {
        position = 3;
    }
    while (position < size) {
        UINT32 codePoint = 0;
        if (isUtf16) {
            if (size - position < 2) {
                status = EFI_COMPROMISED_DATA;
                break;
            }
            codePoint = data[position] | ((UINT32)data[position + 1] << 8);
            position += 2;
            if (codePoint >= 0xd800 && codePoint <= 0xdbff) {
                if (size - position < 2) {
                    status = EFI_COMPROMISED_DATA;
                    break;
                }
                UINT32 low = data[position] | ((UINT32)data[position + 1] << 8);
                position += 2;
                if (low < 0xdc00 || low > 0xdfff) {
                    status = EFI_COMPROMISED_DATA;
                    break;
                }
                codePoint = 0x10000 + ((codePoint - 0xd800) << 10) + (low - 0xdc00);
            } else if (codePoint >= 0xdc00 && codePoint <= 0xdfff) {
                status = EFI_COMPROMISED_DATA;
                break;
            }
        } else {
            UINT8 lead = data[position++];
            UINTN continuationBytes = 0;
            UINT32 minimumCodePoint = 0;
            if (lead < 0x80) {
                codePoint = lead;
            } else if (lead >= 0xc2 && lead <= 0xdf) {
                codePoint = lead & 31;
                continuationBytes = 1;
                minimumCodePoint = 0x80;
            } else if (lead >= 0xe0 && lead <= 0xef) {
                codePoint = lead & 15;
                continuationBytes = 2;
                minimumCodePoint = 0x800;
            } else if (lead >= 0xf0 && lead <= 0xf4) {
                codePoint = lead & 7;
                continuationBytes = 3;
                minimumCodePoint = 0x10000;
            } else {
                status = EFI_COMPROMISED_DATA;
                break;
            }
            if (size - position < continuationBytes) {
                status = EFI_COMPROMISED_DATA;
                break;
            }
            for (UINTN i = 0; i < continuationBytes; i++) {
                UINT8 next = data[position++];
                if ((next & 0xc0) != 0x80) {
                    status = EFI_COMPROMISED_DATA;
                    break;
                }
                codePoint = (codePoint << 6) | (next & 63);
            }
            if (EFI_ERROR(status)) {
                break;
            }
            if (codePoint < minimumCodePoint || codePoint > 0x10ffff ||
                (codePoint >= 0xd800 && codePoint <= 0xdfff)) {
                status = EFI_COMPROMISED_DATA;
                break;
            }
        }
        if (!codePoint ||
            (codePoint < 32 && codePoint != '\t' && codePoint != '\r' && codePoint != '\n') ||
            codePoint == 127) {
            status = EFI_COMPROMISED_DATA;
            break;
        }
        if (codePoint == '\r' || codePoint == '\n') {
            status = add_custom_name_line(decoded + lineStart, decodedLength - lineStart);
            lineStart = decodedLength;
            if (EFI_ERROR(status)) {
                break;
            }
        } else if (codePoint <= 0xffff) {
            decoded[decodedLength++] = (CHAR16)codePoint;
        } else {
            codePoint -= 0x10000;
            decoded[decodedLength++] = (CHAR16)(0xd800 + (codePoint >> 10));
            decoded[decodedLength++] = (CHAR16)(0xdc00 + (codePoint & 1023));
        }
    }
    if (!EFI_ERROR(status)) {
        status = add_custom_name_line(decoded + lineStart, decodedLength - lineStart);
    }
    free_pool(decoded);
    if (EFI_ERROR(status)) {
        customNameCount = 0; // Never activate a partially parsed file.
    }
    return status;
}

static EFI_STATUS get_config_path(const EFI_DEVICE_PATH_PROTOCOL *path, CHAR16 *output,
                                  UINTN capacity) {
    UINTN pathLength = 0, pathBytes = 0;
    BOOLEAN foundFilePath = FALSE, foundEndNode = FALSE;
    if (!path || capacity < 16) {
        return EFI_INVALID_PARAMETER;
    }
    for (UINTN nodes = 0; nodes < 128; nodes++) {
        UINTN bytes = path->Length[0] | ((UINTN)path->Length[1] << 8);
        if (bytes < 4 || pathBytes + bytes > MAX_NAME_BYTES) {
            return EFI_COMPROMISED_DATA;
        }
        pathBytes += bytes;
        if (path->Type == END_DEVICE_PATH_TYPE) {
            if (path->SubType != END_ENTIRE_DEVICE_PATH_SUBTYPE || bytes != 4) {
                return EFI_UNSUPPORTED;
            }
            foundEndNode = TRUE;
            break;
        }
        if (path->Type == MEDIA_DEVICE_PATH && path->SubType == MEDIA_FILEPATH_DP) {
            if (bytes < 6 || (bytes & 1)) {
                return EFI_COMPROMISED_DATA;
            }
            const UINT8 *characters = (const UINT8 *)path + 4;
            UINTN characterCount = (bytes - 4) / 2;
            for (UINTN i = 0; i < characterCount; i++) {
                CHAR16 character =
                    (CHAR16)(characters[i * 2] | ((UINT16)characters[i * 2 + 1] << 8));
                if (!character) {
                    if (i != characterCount - 1) {
                        return EFI_COMPROMISED_DATA;
                    }
                    break;
                }
                if (i == characterCount - 1 || pathLength + 1 >= capacity) {
                    return EFI_BAD_BUFFER_SIZE;
                }
                output[pathLength++] = character;
            }
            foundFilePath = TRUE;
        }
        path = (const EFI_DEVICE_PATH_PROTOCOL *)((const UINT8 *)path + bytes);
    }
    if (!foundEndNode || !foundFilePath || !pathLength) {
        return EFI_NOT_FOUND;
    }
    UINTN directoryLength = 0;
    for (UINTN i = 0; i < pathLength; i++) {
        if (output[i] == '\\') {
            directoryLength = i + 1;
        }
    }
    const CHAR16 filename[] = L"efi-vars.txt";
    if (directoryLength + utf16_length(filename) + 1 > capacity) {
        return EFI_BAD_BUFFER_SIZE;
    }
    memcpy(output + directoryLength, filename, sizeof(filename));
    return EFI_SUCCESS;
}

static EFI_STATUS load_custom_names(EFI_HANDLE image) {
    EFI_LOADED_IMAGE_PROTOCOL *loaded;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fileSystem;
    EFI_FILE_PROTOCOL *volume = 0, *file = 0;
    CHAR16 path[1024];
    EFI_STATUS status;
    customNameCount = 0;
    status = bootServices->HandleProtocol(image, &loadedImageProtocolGuid, (VOID **)&loaded);
    if (EFI_ERROR(status)) {
        return status;
    }
    status = get_config_path(loaded->FilePath, path, 1024);
    if (EFI_ERROR(status)) {
        return status;
    }
    status = bootServices->HandleProtocol(loaded->DeviceHandle, &fileSystemProtocolGuid,
                                          (VOID **)&fileSystem);
    if (EFI_ERROR(status)) {
        return status;
    }
    status = fileSystem->OpenVolume(fileSystem, &volume);
    if (EFI_ERROR(status)) {
        return status;
    }
    status = volume->Open(volume, &file, path, EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR(status)) {
        UINT8 *data = allocate_pool(MAX_CONFIG_BYTES + 1);
        if (!data) {
            status = EFI_OUT_OF_RESOURCES;
        } else {
            UINTN size = MAX_CONFIG_BYTES + 1;
            status = file->Read(file, &size, data);
            if (!EFI_ERROR(status)) {
                status = parse_custom_names(data, size);
            }
            free_pool(data);
        }
        file->Close(file);
    }
    volume->Close(volume);
    return status;
}
