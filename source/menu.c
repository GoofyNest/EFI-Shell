// SPDX-License-Identifier: MIT
// USB-local UEFI menu. Does not modify firmware variables or boot entries.
#include <Uefi.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/DevicePath.h>
static EFI_GUID loadedGuid=EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID pathGuid=EFI_DEVICE_PATH_PROTOCOL_GUID;
static CHAR16 * volatile targets[]={L"\\EFI\\AnkhTech\\BOOTX64.EFI",L"\\EFI\\Tools\\EfiVarReview.efi"};
void *memcpy(void*d,const void*s,UINTN n){UINT8*a=d;const UINT8*b=s;while(n--)*a++=*b++;return d;}
void *memset(void*d,int c,UINTN n){UINT8*a=d;while(n--)*a++=(UINT8)c;return d;}
static UINTN textlen(const CHAR16*s){UINTN n=0;while(s[n])n++;return n;}
static EFI_STATUS makepath(EFI_BOOT_SERVICES*bs,EFI_DEVICE_PATH_PROTOCOL*base,CHAR16*name,EFI_DEVICE_PATH_PROTOCOL**out){
 UINTN offset=0;*out=0;
 // Protocol-provided device path is trusted firmware data; reject malformed lengths.
 for(;;){if(offset>65528)return EFI_BAD_BUFFER_SIZE;EFI_DEVICE_PATH_PROTOCOL*n=(VOID*)((UINT8*)base+offset);UINTN len=n->Length[0]|((UINTN)n->Length[1]<<8);if(len<4||len>65532-offset)return EFI_COMPROMISED_DATA;
 if(n->Type==END_DEVICE_PATH_TYPE){if(n->SubType!=END_ENTIRE_DEVICE_PATH_SUBTYPE||len!=4)return EFI_UNSUPPORTED;break;}offset+=len;}
 UINTN namesize=(textlen(name)+1)*2,nodeSize=4+namesize;if(nodeSize>65535)return EFI_BAD_BUFFER_SIZE;
 UINT8*p=0;EFI_STATUS s=bs->AllocatePool(EfiLoaderData,offset+nodeSize+4,(VOID**)&p);if(EFI_ERROR(s))return s;
 memcpy(p,base,offset);p[offset]=MEDIA_DEVICE_PATH;p[offset+1]=MEDIA_FILEPATH_DP;p[offset+2]=(UINT8)nodeSize;p[offset+3]=(UINT8)(nodeSize>>8);memcpy(p+offset+4,name,namesize);
 UINT8*end=p+offset+nodeSize;end[0]=END_DEVICE_PATH_TYPE;end[1]=END_ENTIRE_DEVICE_PATH_SUBTYPE;end[2]=4;end[3]=0;*out=(VOID*)p;return EFI_SUCCESS;
}
static EFI_STATUS launch(EFI_HANDLE parent,EFI_BOOT_SERVICES*bs,UINTN choice){
 if(choice>1)return EFI_INVALID_PARAMETER;
 EFI_LOADED_IMAGE_PROTOCOL*loaded=0;EFI_DEVICE_PATH_PROTOCOL*base=0,*full=0;EFI_HANDLE child=0;
 EFI_STATUS s=bs->HandleProtocol(parent,&loadedGuid,(VOID**)&loaded);if(EFI_ERROR(s))return s;
 s=bs->HandleProtocol(loaded->DeviceHandle,&pathGuid,(VOID**)&base);if(EFI_ERROR(s))return s;
 s=makepath(bs,base,targets[choice],&full);if(EFI_ERROR(s))return s;
 s=bs->LoadImage(FALSE,parent,full,0,0,&child);bs->FreePool(full);
 if(EFI_ERROR(s)){if(child)bs->UnloadImage(child);return s;}
 UINTN size=0;CHAR16*data=0;s=bs->StartImage(child,&size,&data);if(data)bs->FreePool(data);return s;
}
static VOID say(EFI_SYSTEM_TABLE*st,CHAR16*t){st->ConOut->OutputString(st->ConOut,t);}
static EFI_INPUT_KEY readkey(EFI_SYSTEM_TABLE*st){EFI_INPUT_KEY k;UINTN idx;for(;;){if(!EFI_ERROR(st->ConIn->ReadKeyStroke(st->ConIn,&k)))return k;st->BootServices->WaitForEvent(1,&st->ConIn->WaitForKey,&idx);}}
EFI_STATUS EFIAPI EfiMain(EFI_HANDLE parent,EFI_SYSTEM_TABLE*st){
 for(;;){st->ConOut->SetAttribute(st->ConOut,EFI_LIGHTGRAY|EFI_BACKGROUND_BLACK);st->ConOut->ClearScreen(st->ConOut);
 say(st,L"\r\n              USB BOOT MENU\r\n\r\n  [1] AnkhTech WinPE 10\r\n\r\n  [2] EFI Variable Tool\r\n      Y deletes each variable immediately. NO BACKUPS.\r\n\r\n  Enter = AnkhTech     Esc = Return to firmware\r\n\r\n  Select 1 or 2: ");
 EFI_INPUT_KEY k=readkey(st);if(k.ScanCode==0x17)return EFI_SUCCESS;
 UINTN choice;if(k.UnicodeChar=='1'||k.UnicodeChar=='\r')choice=0;else if(k.UnicodeChar=='2')choice=1;else continue;
 say(st,L"\r\nLoading...\r\n");EFI_STATUS s=launch(parent,st->BootServices,choice);
 if(EFI_ERROR(s)){CHAR16 hex[17];static CHAR16 digits[]=L"0123456789ABCDEF";UINT64 v=s;hex[16]=0;for(UINTN i=16;i;i--){hex[i-1]=digits[v&15];v>>=4;}
 say(st,L"Could not start selection. EFI status 0x");say(st,hex);say(st,L"\r\nCheck the target file and firmware Secure Boot policy.\r\nPress any key to return to the menu.");readkey(st);}
 }
}
