// Host-only tests. All firmware services are mocks; never invokes EfiMain.
#include <stdlib.h>
#include <stdio.h>
#undef NULL
#define memcpy review_memcpy
#define memset review_memset
#include "app.c"
static EFI_BOOT_SERVICES fakeBs;
static EFI_RUNTIME_SERVICES fakeRt;
static UINT8 liveData[4]={1,2,3,4};
static UINT32 liveAttrs=7;
static BOOLEAN present=TRUE, refuse=FALSE, recreate=FALSE;
static unsigned calls,failures,checks;
static EFI_STATUS EFIAPI failwrite(EFI_FILE_PROTOCOL*f,UINTN*n,VOID*d){(void)f;(void)n;(void)d;return EFI_WRITE_PROTECTED;}
static EFI_STATUS EFIAPI pool(EFI_MEMORY_TYPE t,UINTN n,VOID**p){(void)t;*p=malloc(n);return *p?EFI_SUCCESS:EFI_OUT_OF_RESOURCES;}
static EFI_STATUS EFIAPI unpool(VOID*p){free(p);return EFI_SUCCESS;}
static EFI_STATUS EFIAPI get(CHAR16*n,EFI_GUID*g,UINT32*a,UINTN*z,VOID*d){
 (void)n;(void)g;if(!present)return EFI_NOT_FOUND;*a=liveAttrs;if(*z<4){*z=4;return EFI_BUFFER_TOO_SMALL;}*z=4;memcpy(d,liveData,4);return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI set(CHAR16*n,EFI_GUID*g,UINT32 a,UINTN z,VOID*d){
 (void)n;(void)g;calls++;if(a!=liveAttrs||z||d)return EFI_INVALID_PARAMETER;if(refuse)return EFI_WRITE_PROTECTED;present=recreate;return EFI_SUCCESS;
}
#define CHECK(x) do{checks++;if(!(x)){printf("FAIL line %d: %s\n",__LINE__,#x);failures++;}}while(0)
static EFI_LOADED_IMAGE_PROTOCOL configLoaded;
static EFI_SIMPLE_FILE_SYSTEM_PROTOCOL configFs;
static EFI_FILE_PROTOCOL configVolume,configFile;
static UINT8 testPath[4096];
static const UINT8 configBytes[]="CustomFromFile\n";
static EFI_STATUS configOpenStatus=EFI_SUCCESS,configReadStatus=EFI_SUCCESS;
static unsigned configCloses;
static CHAR16 openedPath[1024];
static EFI_STATUS EFIAPI config_handle(EFI_HANDLE h,EFI_GUID*g,VOID**p){
 (void)h;if(same(g,&loadedGuid,sizeof(*g)))*p=&configLoaded;
 else if(same(g,&fsGuid,sizeof(*g)))*p=&configFs;else return EFI_NOT_FOUND;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI config_volume(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL*f,EFI_FILE_PROTOCOL**p){(void)f;*p=&configVolume;return EFI_SUCCESS;}
static EFI_STATUS EFIAPI config_open(EFI_FILE_PROTOCOL*f,EFI_FILE_PROTOCOL**p,CHAR16*n,UINT64 mode,UINT64 attrs){
 (void)f;CHECK(mode==EFI_FILE_MODE_READ);CHECK(attrs==0);memcpy(openedPath,n,(length(n)+1)*2);
 if(EFI_ERROR(configOpenStatus))return configOpenStatus;*p=&configFile;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI config_read(EFI_FILE_PROTOCOL*f,UINTN*n,VOID*p){
 (void)f;if(EFI_ERROR(configReadStatus))return configReadStatus;
 if(*n<sizeof(configBytes)-1)return EFI_BUFFER_TOO_SMALL;
 *n=sizeof(configBytes)-1;memcpy(p,configBytes,*n);return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI config_close(EFI_FILE_PROTOCOL*f){(void)f;configCloses++;return EFI_SUCCESS;}
static VOID make_path(const CHAR16*name){
 UINTN bytes=4+(length(name)+1)*2;memset(testPath,0,sizeof(testPath));
 testPath[0]=MEDIA_DEVICE_PATH;testPath[1]=MEDIA_FILEPATH_DP;testPath[2]=(UINT8)bytes;testPath[3]=(UINT8)(bytes>>8);
 memcpy(testPath+4,name,bytes-4);testPath[bytes]=END_DEVICE_PATH_TYPE;testPath[bytes+1]=END_ENTIRE_DEVICE_PATH_SUBTYPE;testPath[bytes+2]=4;
 configLoaded.FilePath=(EFI_DEVICE_PATH_PROTOCOL*)testPath;
}
static VOID config_tests(VOID){
 const UINT8 sample[]="\xef\xbb\xbf# names\r\n  CustomOne \t\r\ncustomone\n\nCustomTwo\rLastName";
 CHECK(parse_config(sample,sizeof(sample)-1)==EFI_SUCCESS);CHECK(customCount==3);
 CHECK(match(L"CUSTOMONE"));CHECK(match(L"CustomTwo"));CHECK(match(L"LastName"));
 CHECK(!match(L"CustomOneCopy"));CHECK(!match(L"OtherCustomOne"));CHECK(match(L"PBRDevicePath"));
 const UINT8 unicode[]="T\xc3\xa9st\n";
 CHECK(parse_config(unicode,sizeof(unicode)-1)==EFI_SUCCESS);CHECK(match(L"T\u00e9st"));
 const UINT8 utf16[]={0xff,0xfe,'W',0,'i',0,'d',0,'e',0,'\r',0,'\n',0};
 CHECK(parse_config(utf16,sizeof(utf16))==EFI_SUCCESS);CHECK(match(L"Wide"));
 const UINT8 supplementary[]="Face\xf0\x9f\x98\x80";
 CHAR16 supplementaryName[]={'F','a','c','e',0xd83d,0xde00,0};
 CHECK(parse_config(supplementary,sizeof(supplementary)-1)==EFI_SUCCESS);CHECK(match(supplementaryName));
 const UINT8 bad[]={0xc0,0x80},zero[]={'A',0,'B'},odd[]={0xff,0xfe,'A'},surrogate[]={0xff,0xfe,0x00,0xd8};
 CHECK(parse_config(bad,sizeof(bad))==EFI_COMPROMISED_DATA);CHECK(customCount==0);
 CHECK(parse_config(zero,sizeof(zero))==EFI_COMPROMISED_DATA);
 CHECK(parse_config(odd,sizeof(odd))==EFI_COMPROMISED_DATA);
 CHECK(parse_config(surrogate,sizeof(surrogate))==EFI_COMPROMISED_DATA);
 const UINT8 wildcard[]="ValidName\nNot*Exact";
 CHECK(parse_config(wildcard,sizeof(wildcard)-1)==EFI_INVALID_PARAMETER);CHECK(customCount==0);CHECK(!match(L"ValidName"));
 UINT8 longName[MAX_CUSTOM_NAME+1];memset(longName,'A',sizeof(longName));
 CHECK(parse_config(longName,MAX_CUSTOM_NAME)==EFI_SUCCESS);
 CHECK(parse_config(longName,sizeof(longName))==EFI_BAD_BUFFER_SIZE);CHECK(customCount==0);
 CHECK(parse_config(sample,MAX_CONFIG_BYTES+1)==EFI_BAD_BUFFER_SIZE);
 UINT8 many[2048];UINTN used=0;
 for(unsigned i=0;i<MAX_CUSTOM_NAMES;i++)used+=(UINTN)sprintf((char*)many+used,"Name%u\n",i);
 CHECK(parse_config(many,used)==EFI_SUCCESS);CHECK(customCount==MAX_CUSTOM_NAMES);
 used+=(UINTN)sprintf((char*)many+used,"Overflow\n");CHECK(parse_config(many,used)==EFI_OUT_OF_RESOURCES);CHECK(customCount==0);
 CHECK(parse_config(sample,0)==EFI_SUCCESS);CHECK(customCount==0);
 CHAR16 path[1024];make_path(L"\\EFI\\Tools\\EfiVarReview.efi");
 CHECK(config_path(configLoaded.FilePath,path,1024)==EFI_SUCCESS);CHECK(same(path,L"\\EFI\\Tools\\efi-vars.txt",sizeof(L"\\EFI\\Tools\\efi-vars.txt")));
 make_path(L"\\Different\\Renamed.efi");CHECK(config_path(configLoaded.FilePath,path,1024)==EFI_SUCCESS);CHECK(same(path,L"\\Different\\efi-vars.txt",sizeof(L"\\Different\\efi-vars.txt")));
 make_path(L"BOOTX64.EFI");CHECK(config_path(configLoaded.FilePath,path,1024)==EFI_SUCCESS);CHECK(same(path,L"efi-vars.txt",sizeof(L"efi-vars.txt")));
 testPath[2]=3;CHECK(config_path(configLoaded.FilePath,path,1024)==EFI_COMPROMISED_DATA);
 make_path(L"\\EFI\\Tools\\EfiVarReview.efi");CHECK(config_path(configLoaded.FilePath,path,16)==EFI_BAD_BUFFER_SIZE);
 bs->HandleProtocol=config_handle;configFs.OpenVolume=config_volume;configVolume.Open=config_open;
 configVolume.Close=config_close;configFile.Read=config_read;configFile.Close=config_close;
 configCloses=0;CHECK(load_config((VOID*)1)==EFI_SUCCESS);CHECK(match(L"CustomFromFile"));CHECK(configCloses==2);
 CHECK(same(openedPath,L"\\EFI\\Tools\\efi-vars.txt",sizeof(L"\\EFI\\Tools\\efi-vars.txt")));
 configOpenStatus=EFI_NOT_FOUND;configCloses=0;CHECK(load_config((VOID*)1)==EFI_NOT_FOUND);CHECK(customCount==0);CHECK(configCloses==1);configOpenStatus=EFI_SUCCESS;
 configReadStatus=EFI_DEVICE_ERROR;configCloses=0;CHECK(load_config((VOID*)1)==EFI_DEVICE_ERROR);CHECK(customCount==0);CHECK(configCloses==2);configReadStatus=EFI_SUCCESS;
 CHECK(calls==0);customCount=0;
}
int main(void){
 bs=&fakeBs;rt=&fakeRt;bs->AllocatePool=pool;bs->FreePool=unpool;rt->GetVariable=get;rt->SetVariable=set;
 config_tests();
 CHECK(match(L"UnlockID"));CHECK(match(L"unlockidCopy"));CHECK(match(L"OfflineUniqueIDRandomSeed"));CHECK(match(L"OFFLINEUNIQUEIDEKPubCRC"));
 CHECK(!match(L"Offline"));CHECK(!match(L"OfflineOther"));CHECK(!match(L"OfflineUnique"));
 CHECK(match(L"PBRDevicePath"));CHECK(match(L"pbrdevicepath"));CHECK(match(L"  PBRDevicePath\t"));
 CHECK(!match(L"PBRDevice"));CHECK(!match(L"PBRDevicePathCopy"));CHECK(!match(L"OtherPBRDevicePath"));
 CHECK(match(L"BugCheckCode"));CHECK(match(L"bugcheckcode"));CHECK(match(L"BugCheckParameter"));
 CHECK(match(L"BugCheckParameter1"));CHECK(match(L"BugCheckParameter2"));CHECK(match(L"BugCheckParameter3"));CHECK(match(L"BugCheckParameter4"));
 CHECK(!match(L"BugCheckCodeOther"));CHECK(!match(L"BugCheckParameter5"));CHECK(!match(L"BugCheckParameterOther"));
 CHECK(match(L"DmiVar01"));CHECK(match(L"MacAddrVar9"));CHECK(match(L"TestMacInfoXYZ"));CHECK(match(L"OA3MSDM"));CHECK(match(L"oa3msdmCopy"));
 CHECK(match(L"AUTOPILOT_MARKER"));CHECK(!match(L"AUTOPILOT_MARKER_extra"));CHECK(match(L"DeviceLink"));CHECK(!match(L"DeviceLinkExtra"));CHECK(match(L"IdkKeyId"));
 for(CHAR16 c='0';c<='6';c++){CHAR16 n[]=L"Boot0000";n[7]=c;CHECK(match(n));CHECK(bootname(n));}
 CHECK(match(L"Boot0007"));CHECK(match(L"Boot000E"));CHECK(match(L"Boot000F"));CHECK(match(L"boot00af"));CHECK(match(L"BootFFFF"));CHECK(!match(L"Boot000G"));CHECK(!match(L"Boot00000"));CHECK(!match(L"BootABC"));CHECK(!match(L"BootOrder"));CHECK(!match(L"BootCurrent"));CHECK(!match(L"PK"));CHECK(!match(L"db"));CHECK(!match(L"KEK"));CHECK(match(L"  UnlockID\t"));
 RECORD r={0};UINT8 saved[4]={1,2,3,4};r.name=L"UnlockID";r.guid=unlockGuid;r.attrs=7;r.size=4;r.data=saved;
 CHECK(remove_record(&r)==EFI_ACCESS_DENIED);CHECK(calls==0);
 r.selected=TRUE;r.attrs=0x27;CHECK(remove_record(&r)==EFI_ACCESS_DENIED);CHECK(calls==0);r.attrs=7;
 r.readStatus=EFI_DEVICE_ERROR;CHECK(remove_record(&r)==EFI_ACCESS_DENIED);CHECK(calls==0);r.readStatus=EFI_SUCCESS;
 liveData[1]=9;CHECK(remove_record(&r)==EFI_ABORTED);CHECK(calls==0);liveData[1]=2;
 liveAttrs=3;CHECK(remove_record(&r)==EFI_ABORTED);CHECK(calls==0);liveAttrs=7;
 refuse=TRUE;CHECK(remove_record(&r)==EFI_WRITE_PROTECTED);CHECK(calls==1);refuse=FALSE;
 recreate=TRUE;CHECK(remove_record(&r)==EFI_ABORTED);CHECK(calls==2);recreate=FALSE;
 CHECK(remove_record(&r)==EFI_SUCCESS);CHECK(calls==3);CHECK(!present);
 present=TRUE;r.name=L"Boot0000";r.boot=TRUE;CHECK(remove_record(&r)==EFI_SUCCESS);CHECK(!present);
 present=TRUE;r.name=L"PBRDevicePath";r.boot=FALSE;CHECK(remove_record(&r)==EFI_SUCCESS);CHECK(!present);
 present=TRUE;r.selected=FALSE;loggingEnabled=FALSE;logfile=0;
 CHECK(delete_now(&r)==EFI_SUCCESS);CHECK(!present);CHECK(r.selected);
 EFI_FILE_PROTOCOL readonlyLog={0};readonlyLog.Write=failwrite;
 present=TRUE;r.selected=FALSE;loggingEnabled=TRUE;logfile=&readonlyLog;
 CHECK(delete_now(&r)==EFI_SUCCESS);CHECK(!present);CHECK(!loggingEnabled);
 present=TRUE;refuse=TRUE;loggingEnabled=FALSE;logfile=0;
 CHECK(delete_now(&r)==EFI_WRITE_PROTECTED);CHECK(present);refuse=FALSE;
 CHECK(delete_now(&r)==EFI_SUCCESS);CHECK(!present);
 printf("%u checks, %u failures. Mock firmware only.\n",checks,failures);return failures?1:0;
}
