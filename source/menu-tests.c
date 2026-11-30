#include <stdio.h>
#include <stdlib.h>
#undef NULL
#define memcpy menu_memcpy
#define memset menu_memset
#include "menu.c"
static EFI_BOOT_SERVICES bootServices;
static EFI_LOADED_IMAGE_PROTOCOL mockLoadedImage;
static UINT8 mockDevicePath[] = {1, 1, 4, 0, 0x7f, 0xff, 4, 0};
static UINTN totalChecks, failedChecks, loadCalls, startCalls;
static BOOLEAN rejectImage;
static CHAR16 lastPath[128];
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        totalChecks++;                                                                             \
        if (!(x)) {                                                                                \
            failedChecks++;                                                                        \
            printf("FAIL %d: %s\n", __LINE__, #x);                                                 \
        }                                                                                          \
    } while (0)

static EFI_STATUS EFIAPI mock_allocate_pool(EFI_MEMORY_TYPE t, UINTN n, VOID **p) {
    (void)t;
    *p = malloc(n);
    return *p ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES;
}

static EFI_STATUS EFIAPI mock_free_pool(VOID *p) {
    free(p);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mock_handle_protocol(EFI_HANDLE h, EFI_GUID *g, VOID **p) {
    (void)g;
    if (h == (VOID *)1) {
        *p = &mockLoadedImage;
        return EFI_SUCCESS;
    }
    if (h == (VOID *)2) {
        *p = mockDevicePath;
        return EFI_SUCCESS;
    }
    return EFI_NOT_FOUND;
}

static EFI_STATUS EFIAPI mock_load_image(BOOLEAN policy, EFI_HANDLE parent,
                                         EFI_DEVICE_PATH_PROTOCOL *path, VOID *buffer, UINTN size,
                                         EFI_HANDLE *out) {
    loadCalls++;
    CHECK(!policy);
    CHECK(parent == (VOID *)1);
    CHECK(!buffer && !size);
    UINT8 *p = (VOID *)path;
    CHECK(p[0] == 1 && p[2] == 4);
    CHECK(p[4] == MEDIA_DEVICE_PATH && p[5] == MEDIA_FILEPATH_DP);
    UINTN n = p[6] | ((UINTN)p[7] << 8);
    CHECK(n >= 6 && n < 256);
    memcpy(lastPath, p + 8, n - 4);
    CHECK(p[4 + n] == 0x7f && p[5 + n] == 0xff);
    *out = rejectImage ? 0 : (VOID *)3;
    return rejectImage ? EFI_SECURITY_VIOLATION : EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mock_start_image(EFI_HANDLE h, UINTN *n, CHAR16 **d) {
    CHECK(h == (VOID *)3);
    startCalls++;
    *n = 0;
    *d = 0;
    return EFI_SUCCESS;
}

static BOOLEAN strings_equal(CHAR16 *a, CHAR16 *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

int main(void) {
    mockLoadedImage.DeviceHandle = (VOID *)2;
    bootServices.AllocatePool = mock_allocate_pool;
    bootServices.FreePool = mock_free_pool;
    bootServices.HandleProtocol = mock_handle_protocol;
    bootServices.LoadImage = mock_load_image;
    bootServices.StartImage = mock_start_image;
    CHECK(launch_selection((VOID *)1, &bootServices, 0) == EFI_SUCCESS);
    CHECK(strings_equal(lastPath, L"\\EFI\\AnkhTech\\BOOTX64.EFI"));
    CHECK(launch_selection((VOID *)1, &bootServices, 1) == EFI_SUCCESS);
    CHECK(strings_equal(lastPath, L"\\EFI\\Tools\\EfiVarReview.efi"));
    CHECK(startCalls == 2 && loadCalls == 2);
    CHECK(launch_selection((VOID *)1, &bootServices, 2) == EFI_INVALID_PARAMETER);
    CHECK(loadCalls == 2);
    rejectImage = TRUE;
    CHECK(launch_selection((VOID *)1, &bootServices, 1) == EFI_SECURITY_VIOLATION);
    CHECK(startCalls == 2);
    EFI_DEVICE_PATH_PROTOCOL *out = 0;
    mockDevicePath[2] = 0;
    CHECK(build_file_device_path(&bootServices, (VOID *)mockDevicePath, L"test", &out) ==
          EFI_COMPROMISED_DATA);
    CHECK(!out);
    mockDevicePath[2] = 4;
    mockDevicePath[5] = 1;
    CHECK(build_file_device_path(&bootServices, (VOID *)mockDevicePath, L"test", &out) ==
          EFI_UNSUPPORTED);
    printf("%llu menu checks, %llu failures. Mock firmware only.\n",
           (unsigned long long)totalChecks, (unsigned long long)failedChecks);
    return failedChecks ? 1 : 0;
}
