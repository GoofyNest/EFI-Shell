// SPDX-License-Identifier: MIT
// Standalone x64 UEFI application. No firmware patches or protection bypasses.
#include <Uefi.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>

#define MAX_RECORDS 512
#define MAX_NAME_BYTES 65536
#define MAX_DATA_BYTES (1024*1024)
#define MAX_TOTAL_BYTES (32*1024*1024)
typedef struct {
  CHAR16 *name; EFI_GUID guid; UINT32 attrs; UINTN size; VOID *data;
  BOOLEAN boot, selected; EFI_STATUS readStatus;
} RECORD;
static EFI_SYSTEM_TABLE *st;
static EFI_BOOT_SERVICES *bs;
static EFI_RUNTIME_SERVICES *rt;
static RECORD records[MAX_RECORDS];
static UINTN count,total;
static EFI_FILE_PROTOCOL *root,*session,*logfile;
static EFI_GUID loadedGuid=EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID fsGuid=EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
static EFI_GUID unlockGuid={0xeaec226f,0xc9a3,0x477a,{0xa8,0x26,0xdd,0xc7,0x16,0xcd,0xc0,0xe3}};
// Keep a relocation so firmware PE loaders can relocate the image explicitly.
static EFI_GUID * volatile unlockProbeGuid=&unlockGuid;

void *memset(void *p,int c,UINTN n) { UINT8 *s=p; while(n--) *s++=(UINT8)c; return p; }
void *memcpy(void *p,const void *q,UINTN n) { UINT8 *d=p;const UINT8 *s=q;while(n--) *d++=*s++;return p; }
static BOOLEAN same(const VOID *a,const VOID *b,UINTN n) {const UINT8*x=a,*y=b;while(n--)if(*x++!=*y++)return FALSE;return TRUE;}
static UINTN length(const CHAR16 *s) {UINTN n=0;while(s[n])n++;return n;}
static VOID *alloc(UINTN n) {VOID*p=0;if(EFI_ERROR(bs->AllocatePool(EfiLoaderData,n?n:1,&p)))return 0;return p;}
static VOID release(VOID*p) {if(p)bs->FreePool(p);}
static CHAR16 lower(CHAR16 c) {return c>='A'&&c<='Z'?c+32:c;}
static BOOLEAN prefix(const CHAR16*s,const CHAR16*p) {while(*p)if(lower(*s++)!=lower(*p++))return FALSE;return TRUE;}
static BOOLEAN bootdigits(const CHAR16*s) {if(!prefix(s,L"Boot"))return FALSE;for(UINTN i=4;i<8;i++){CHAR16 c=lower(s[i]);if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return FALSE;}return TRUE;}
static BOOLEAN bootname(const CHAR16*s) {return length(s)==8&&bootdigits(s);}
#include "config.h"
// Matches HardwareReport rules plus ALL four-hex-digit Boot entries, per user request.
static BOOLEAN match(const CHAR16*s) {
  UINTN n=length(s);while(n&&(s[n-1]==' '||s[n-1]=='\t'))n--;
  while(n&&(*s==' '||*s=='\t')){s++;n--;}
  if(custom_match(s,n))return TRUE;
  if(n==12&&prefix(s,L"BugCheckCode"))return TRUE;
  if(n==13&&prefix(s,L"PBRDevicePath"))return TRUE;
  if(prefix(s,L"BugCheckParameter")&&(n==17||(n==18&&s[17]>='1'&&s[17]<='4')))return TRUE;
  if(prefix(s,L"UnlockID")||prefix(s,L"OfflineUniqueID")||prefix(s,L"DmiVar")||prefix(s,L"MacAddrVar")||prefix(s,L"OA3MSDM"))return TRUE;
  if((n==8&&bootdigits(s))||(n==16&&prefix(s,L"AUTOPILOT_MARKER"))||(n==10&&prefix(s,L"DeviceLink"))||(n==8&&prefix(s,L"IdkKeyId")))return TRUE;
  for(UINTN i=0;i+7<=n;i++)if(prefix(s+i,L"MacInfo"))return TRUE;
  return FALSE;
}
static BOOLEAN allowed(RECORD*r) {return !EFI_ERROR(r->readStatus)&&!(r->attrs&(0x10|0x20|0x80));}
static VOID print(const CHAR16*s) {st->ConOut->OutputString(st->ConOut,(CHAR16*)s);}
static VOID hexstr(UINT64 v,CHAR16*s,UINTN digits) {static const CHAR16 h[]=L"0123456789ABCDEF";s[digits]=0;while(digits){s[--digits]=h[v&15];v>>=4;}}
static VOID hx(UINT64 v,UINTN n) {CHAR16 b[17];hexstr(v,b,n);print(b);}
static VOID guidtext(EFI_GUID*g,CHAR16*s) {UINTN pos=0;hexstr(g->Data1,s,8);pos=8;s[pos++]='-';hexstr(g->Data2,s+pos,4);pos+=4;s[pos++]='-';hexstr(g->Data3,s+pos,4);pos+=4;s[pos++]='-';for(UINTN i=0;i<8;i++){if(i==2)s[pos++]='-';hexstr(g->Data4[i],s+pos,2);pos+=2;}s[pos]=0;}
static CHAR16 key(VOID) {EFI_INPUT_KEY k;UINTN idx;for(;;){if(!EFI_ERROR(st->ConIn->ReadKeyStroke(st->ConIn,&k)))return k.UnicodeChar;bs->WaitForEvent(1,&st->ConIn->WaitForKey,&idx);}}
static VOID details(RECORD*r) {CHAR16 g[37];guidtext(&r->guid,g);print(r->name);print(L"\r\n  GUID: ");print(g);print(L"  attrs: 0x");hx(r->attrs,8);print(L"  bytes: 0x");hx(r->size,8);print(L"\r\n");
 if(r->boot){print(L"  BOOT ENTRY - Loader description: ");if(r->data&&r->size>6){CHAR16 *d=(CHAR16*)((UINT8*)r->data+6);UINTN max=(r->size-6)/2;for(UINTN i=0;i<max&&i<100&&d[i];i++){CHAR16 ch[2]={d[i]>=32?d[i]:'?',0};print(ch);}}print(L"\r\n");}
}
static EFI_STATUS snapshot(RECORD*r) {
  UINTN n=0;UINT32 a=0;EFI_STATUS s=rt->GetVariable(r->name,&r->guid,&a,&n,0);
  if(s!=EFI_BUFFER_TOO_SMALL&&EFI_ERROR(s))return s;
  if(n>MAX_DATA_BYTES||total+n>MAX_TOTAL_BYTES)return EFI_OUT_OF_RESOURCES;
  r->data=alloc(n);if(!r->data)return EFI_OUT_OF_RESOURCES;
  r->size=n;s=rt->GetVariable(r->name,&r->guid,&a,&n,r->data);r->attrs=a;r->size=n;
  if(EFI_ERROR(s)){release(r->data);r->data=0;return s;}total+=n;return EFI_SUCCESS;
}
static EFI_STATUS add(CHAR16*n,EFI_GUID*g) {
  for(UINTN i=0;i<count;i++)if((length(records[i].name)==length(n)&&same(records[i].name,n,length(n)*2))&&same(&records[i].guid,g,16))return EFI_SUCCESS;
  if(count==MAX_RECORDS)return EFI_OUT_OF_RESOURCES;
  RECORD*r=&records[count++];memset(r,0,sizeof(*r));r->name=alloc((length(n)+1)*2);if(!r->name)return EFI_OUT_OF_RESOURCES;
  memcpy(r->name,n,(length(n)+1)*2);r->guid=*g;r->boot=bootname(n);r->readStatus=snapshot(r);return EFI_SUCCESS;
}
static EFI_STATUS enumerate(VOID) {
  CHAR16*n=alloc(MAX_NAME_BYTES);EFI_GUID g={0};EFI_STATUS s;if(!n)return EFI_OUT_OF_RESOURCES;n[0]=0;
  UINTN rounds=0;
  for(;;){UINTN cap=MAX_NAME_BYTES;s=rt->GetNextVariableName(&cap,n,&g);if(s==EFI_NOT_FOUND){s=EFI_SUCCESS;break;}if(EFI_ERROR(s))break;
    if(++rounds>65536||cap<2||cap>MAX_NAME_BYTES||(cap&1)||n[cap/2-1]){s=EFI_COMPROMISED_DATA;break;}
    if(match(n)){s=add(n,&g);if(EFI_ERROR(s))break;}
  }
  release(n);if(EFI_ERROR(s))return s;
  // Direct read as well as enumeration: boot-service-only variable may be present here.
  UINTN size=0;UINT32 attrs=0;s=rt->GetVariable(L"UnlockID",unlockProbeGuid,&attrs,&size,0);
  if(s==EFI_BUFFER_TOO_SMALL||s==EFI_SUCCESS)return add(L"UnlockID",unlockProbeGuid);
  print(L"UnlockID direct probe status: 0x");hx(s,16);print(L" (not bypassed)\r\n");return EFI_SUCCESS;
}
static EFI_STATUS writeall(EFI_FILE_PROTOCOL*f,VOID*p,UINTN size) {UINTN n=size;EFI_STATUS s=f->Write(f,&n,p);return EFI_ERROR(s)?s:(n==size?EFI_SUCCESS:EFI_DEVICE_ERROR);}
static EFI_STATUS logtext(CHAR16*t) {EFI_STATUS s=writeall(logfile,t,length(t)*2);if(!EFI_ERROR(s))s=logfile->Flush(logfile);return s;}
static EFI_STATUS logrecord(CHAR16*verb,RECORD*r,EFI_STATUS result) {CHAR16 g[37],h[17];guidtext(&r->guid,g);hexstr(result,h,16);EFI_STATUS s;
 if(EFI_ERROR(s=logtext(verb))||EFI_ERROR(s=logtext(L" "))||EFI_ERROR(s=logtext(r->name))||EFI_ERROR(s=logtext(L" "))||EFI_ERROR(s=logtext(g))||EFI_ERROR(s=logtext(L" status=0x"))||EFI_ERROR(s=logtext(h)))return s;return logtext(L"\r\n");}
static EFI_STATUS openstorage(EFI_HANDLE image) {
 EFI_LOADED_IMAGE_PROTOCOL*loaded;EFI_SIMPLE_FILE_SYSTEM_PROTOCOL*fs;EFI_STATUS s;EFI_FILE_PROTOCOL*base,*existing;
 s=bs->HandleProtocol(image,&loadedGuid,(VOID**)&loaded);if(EFI_ERROR(s))return s;
 s=bs->HandleProtocol(loaded->DeviceHandle,&fsGuid,(VOID**)&fs);if(EFI_ERROR(s))return s;
 s=fs->OpenVolume(fs,&root);if(EFI_ERROR(s))return s;
 s=root->Open(root,&base,L"EfiVarReviewLogs",EFI_FILE_MODE_READ|EFI_FILE_MODE_WRITE|EFI_FILE_MODE_CREATE,EFI_FILE_DIRECTORY);if(EFI_ERROR(s))return s;
 CHAR16 name[]=L"Session-0000";
 for(UINTN i=0;i<65536;i++){hexstr(i,name+8,4);s=base->Open(base,&existing,name,EFI_FILE_MODE_READ,0);if(!EFI_ERROR(s)){existing->Close(existing);continue;}if(s!=EFI_NOT_FOUND){base->Close(base);return s;}
 s=base->Open(base,&session,name,EFI_FILE_MODE_READ|EFI_FILE_MODE_WRITE|EFI_FILE_MODE_CREATE,EFI_FILE_DIRECTORY);break;}
 base->Close(base);if(!session)return EFI_OUT_OF_RESOURCES;if(EFI_ERROR(s))return s;
 print(L"Session directory on tool's own drive: \\EfiVarReviewLogs\\");print(name);print(L"\r\n");
 s=session->Open(session,&logfile,L"actions.txt",EFI_FILE_MODE_READ|EFI_FILE_MODE_WRITE|EFI_FILE_MODE_CREATE,0);if(EFI_ERROR(s))return s;
 return logtext(L"\xFEFF" L"EfiVarReview v2 - UTF-16LE log. No variable-data backups. Explicit user preference.\r\n");
}
static EFI_STATUS unchanged(RECORD*r) {UINTN n=r->size;UINT32 attrs=0;VOID*b=alloc(n);if(!b)return EFI_OUT_OF_RESOURCES;EFI_STATUS s=rt->GetVariable(r->name,&r->guid,&attrs,&n,b);if(!EFI_ERROR(s)&&(attrs!=r->attrs||n!=r->size||!same(b,r->data,n)))s=EFI_ABORTED;release(b);return s;}
static EFI_STATUS remove_record(RECORD*r) {
 if(!r->selected||!allowed(r))return EFI_ACCESS_DENIED;
 EFI_STATUS s=unchanged(r);if(EFI_ERROR(s))return s;
 // Standard deletion only: no retries with different attributes and no raw flash writes.
 s=rt->SetVariable(r->name,&r->guid,r->attrs,0,0);if(EFI_ERROR(s))return s;
 UINTN n=0;UINT32 a=0;s=rt->GetVariable(r->name,&r->guid,&a,&n,0);
 return s==EFI_NOT_FOUND?EFI_SUCCESS:(EFI_ERROR(s)&&s!=EFI_BUFFER_TOO_SMALL?s:EFI_ABORTED);
}

static BOOLEAN loggingEnabled=FALSE;
static VOID optional_log(CHAR16*verb,RECORD*r,EFI_STATUS result) {
 if(loggingEnabled && (!logfile || EFI_ERROR(logrecord(verb,r,result)))) loggingEnabled=FALSE;
}
static EFI_STATUS delete_now(RECORD*r) {
 r->selected=TRUE;
 optional_log(L"DELETE_ATTEMPT_NO_BACKUP",r,EFI_SUCCESS);
 EFI_STATUS s=remove_record(r);
 optional_log(EFI_ERROR(s)?L"DELETE_FAILED":L"DELETE_VERIFIED_ABSENT",r,s);
 return s;
}
static VOID number(UINTN n) {CHAR16 b[24];UINTN i=23;b[i]=0;do{b[--i]=(CHAR16)('0'+n%10);n/=10;}while(n);print(b+i);}
EFI_STATUS EFIAPI EfiMain(EFI_HANDLE image,EFI_SYSTEM_TABLE*table) {
 st=table;bs=st->BootServices;rt=st->RuntimeServices;
 UINTN attempted=0,deleted=0,failed=0,skipped=0,blocked=0;
 print(L"\r\nEFI Variable Review v2 (x64)\r\nY DELETES THE DISPLAYED VARIABLE IMMEDIATELY. No final confirmation.\r\nN/Enter skips. Q stops; previous deletions remain. NO BACKUPS.\r\nLogging is optional: write failures do not prevent deletion.\r\nMatches HardwareReport names plus ALL Boot0000-BootFFFF entries.\r\nFirmware protections are respected. This does not change the TPM EK.\r\n\r\n");
 EFI_STATUS s=load_config(image);
 if(s==EFI_NOT_FOUND)print(L"No efi-vars.txt beside this tool; using built-in matches.\r\n");
 else if(EFI_ERROR(s)){print(L"Custom list unreadable or invalid (0x");hx(s,16);print(L"); using built-in matches only.\r\n");}
 else{print(L"Additional exact names loaded from efi-vars.txt: ");number(customCount);print(L"\r\n");}
 s=enumerate();if(EFI_ERROR(s)){print(L"Enumeration incomplete; deletion disabled. Status 0x");hx(s,16);goto finish;}
 if(!count){print(L"No matching variables exposed by firmware.\r\n");goto finish;}
 s=openstorage(image);loggingEnabled=!EFI_ERROR(s);
 if(!loggingEnabled){print(L"Log unavailable (0x");hx(s,16);print(L"). Continuing WITHOUT a saved log.\r\n");}
 for(UINTN i=0;i<count;i++){
  RECORD*r=&records[i];print(L"\r\n[");number(i+1);print(L"/");number(count);print(L"] ");details(r);
  if(!allowed(r)){blocked++;print(L"BLOCKED: read error or authenticated attributes. Read status 0x");hx(r->readStatus,16);print(L"\r\n");continue;}
  // Discard queued input so a previous keypress does not select the next variable.
  st->ConIn->Reset(st->ConIn,FALSE);
  print(L"Delete THIS variable NOW? Y=delete, N/Enter=skip, Q=stop: ");
  CHAR16 k;do{k=lower(key());}while(k!='y'&&k!='n'&&k!='q'&&k!='\r');print(L"\r\n");
  if(k=='q'){print(L"Stopped by user.\r\n");break;}
  if(k!='y'){skipped++;print(L"Skipped.\r\n");continue;}
  BOOLEAN hadLog=loggingEnabled;attempted++;s=delete_now(r);
  if(EFI_ERROR(s)){failed++;print(L"FAILED / not verified absent. EFI status 0x");hx(s,16);print(L"\r\n");}
  else{deleted++;print(L"DELETED - verified absent.\r\n");}
  if(hadLog&&!loggingEnabled)print(L"Log write failed; continuing without a saved log.\r\n");
 }
finish:
 print(L"\r\nResults: ");number(deleted);print(L" deleted, ");number(failed);print(L" failed, ");number(skipped);print(L" skipped, ");number(blocked);print(L" blocked; ");number(attempted);print(L" attempts.\r\n");
 print(L"Press any key to return to the boot menu.\r\n");st->ConIn->Reset(st->ConIn,FALSE);key();
 if(logfile)logfile->Close(logfile);if(session)session->Close(session);if(root)root->Close(root);
 for(UINTN i=0;i<count;i++){release(records[i].name);release(records[i].data);}return EFI_SUCCESS;
}
