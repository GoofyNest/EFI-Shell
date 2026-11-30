#include <stdio.h>
#include <stdlib.h>
#undef NULL
#define memcpy menu_memcpy
#define memset menu_memset
#include "menu.c"
static EFI_BOOT_SERVICES bs;
static EFI_LOADED_IMAGE_PROTOCOL loaded;
static UINT8 device[]={1,1,4,0,0x7f,0xff,4,0};
static UINTN checks,failed,loads,starts;
static BOOLEAN reject;
static CHAR16 lastPath[128];
#define CHECK(x) do{checks++;if(!(x)){failed++;printf("FAIL %d: %s\n",__LINE__,#x);}}while(0)
static EFI_STATUS EFIAPI pool(EFI_MEMORY_TYPE t,UINTN n,VOID**p){(void)t;*p=malloc(n);return *p?EFI_SUCCESS:EFI_OUT_OF_RESOURCES;}
static EFI_STATUS EFIAPI unpool(VOID*p){free(p);return EFI_SUCCESS;}
static EFI_STATUS EFIAPI protocol(EFI_HANDLE h,EFI_GUID*g,VOID**p){(void)g;if(h==(VOID*)1){*p=&loaded;return EFI_SUCCESS;}if(h==(VOID*)2){*p=device;return EFI_SUCCESS;}return EFI_NOT_FOUND;}
static EFI_STATUS EFIAPI load(BOOLEAN policy,EFI_HANDLE parent,EFI_DEVICE_PATH_PROTOCOL*path,VOID*buffer,UINTN size,EFI_HANDLE*out){
 loads++;CHECK(!policy);CHECK(parent==(VOID*)1);CHECK(!buffer&&!size);UINT8*p=(VOID*)path;CHECK(p[0]==1&&p[2]==4);CHECK(p[4]==MEDIA_DEVICE_PATH&&p[5]==MEDIA_FILEPATH_DP);UINTN n=p[6]|((UINTN)p[7]<<8);CHECK(n>=6&&n<256);memcpy(lastPath,p+8,n-4);CHECK(p[4+n]==0x7f&&p[5+n]==0xff);*out=reject?0:(VOID*)3;return reject?EFI_SECURITY_VIOLATION:EFI_SUCCESS;
}
static EFI_STATUS EFIAPI start(EFI_HANDLE h,UINTN*n,CHAR16**d){CHECK(h==(VOID*)3);starts++;*n=0;*d=0;return EFI_SUCCESS;}
static BOOLEAN equal(CHAR16*a,CHAR16*b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
int main(void){loaded.DeviceHandle=(VOID*)2;bs.AllocatePool=pool;bs.FreePool=unpool;bs.HandleProtocol=protocol;bs.LoadImage=load;bs.StartImage=start;
 CHECK(launch((VOID*)1,&bs,0)==EFI_SUCCESS);CHECK(equal(lastPath,L"\\EFI\\AnkhTech\\BOOTX64.EFI"));
 CHECK(launch((VOID*)1,&bs,1)==EFI_SUCCESS);CHECK(equal(lastPath,L"\\EFI\\Tools\\EfiVarReview.efi"));
 CHECK(starts==2&&loads==2);CHECK(launch((VOID*)1,&bs,2)==EFI_INVALID_PARAMETER);CHECK(loads==2);
 reject=TRUE;CHECK(launch((VOID*)1,&bs,1)==EFI_SECURITY_VIOLATION);CHECK(starts==2);
 EFI_DEVICE_PATH_PROTOCOL*out=0;device[2]=0;CHECK(makepath(&bs,(VOID*)device,L"test",&out)==EFI_COMPROMISED_DATA);CHECK(!out);device[2]=4;device[5]=1;CHECK(makepath(&bs,(VOID*)device,L"test",&out)==EFI_UNSUPPORTED);
 printf("%llu menu checks, %llu failures. Mock firmware only.\n",(unsigned long long)checks,(unsigned long long)failed);return failed?1:0;}
