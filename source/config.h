// Optional, additive exact-name list loaded from beside the running EFI image.
#pragma once
#define MAX_CUSTOM_NAMES 128
#define MAX_CUSTOM_NAME 255
#define MAX_CONFIG_BYTES 65536
static CHAR16 customNames[MAX_CUSTOM_NAMES][MAX_CUSTOM_NAME+1];
static UINTN customCount;

static BOOLEAN custom_match(const CHAR16 *name, UINTN size) {
  for(UINTN i=0;i<customCount;i++) {
    if(length(customNames[i])!=size)continue;
    UINTN j=0;while(j<size&&lower(name[j])==lower(customNames[i][j]))j++;
    if(j==size)return TRUE;
  }
  return FALSE;
}
static EFI_STATUS config_line(const CHAR16 *line,UINTN size) {
  while(size&&(line[size-1]==' '||line[size-1]=='\t'))size--;
  while(size&&(*line==' '||*line=='\t')){line++;size--;}
  if(!size||line[0]=='#')return EFI_SUCCESS;
  if(size>MAX_CUSTOM_NAME)return EFI_BAD_BUFFER_SIZE;
  for(UINTN i=0;i<size;i++)if(line[i]=='*'||line[i]=='?')return EFI_INVALID_PARAMETER;
  if(custom_match(line,size))return EFI_SUCCESS;
  if(customCount==MAX_CUSTOM_NAMES)return EFI_OUT_OF_RESOURCES;
  memcpy(customNames[customCount],line,size*sizeof(CHAR16));
  customNames[customCount++][size]=0;
  return EFI_SUCCESS;
}
// UTF-8 (optional BOM) and UTF-16LE with BOM, including surrogate validation.
static EFI_STATUS parse_config(const UINT8 *data,UINTN size) {
  customCount=0;
  if(size>MAX_CONFIG_BYTES)return EFI_BAD_BUFFER_SIZE;
  CHAR16 *decoded=alloc((size+1)*sizeof(CHAR16));
  if(!decoded)return EFI_OUT_OF_RESOURCES;
  UINTN pos=0,used=0,start=0;
  BOOLEAN utf16=size>=2&&data[0]==0xff&&data[1]==0xfe;
  EFI_STATUS status=EFI_SUCCESS;
  if(utf16)pos=2;
  else if(size>=3&&data[0]==0xef&&data[1]==0xbb&&data[2]==0xbf)pos=3;
  while(pos<size) {
    UINT32 cp=0;
    if(utf16) {
      if(size-pos<2){status=EFI_COMPROMISED_DATA;break;}
      cp=data[pos]|((UINT32)data[pos+1]<<8);pos+=2;
      if(cp>=0xd800&&cp<=0xdbff) {
        if(size-pos<2){status=EFI_COMPROMISED_DATA;break;}
        UINT32 low=data[pos]|((UINT32)data[pos+1]<<8);pos+=2;
        if(low<0xdc00||low>0xdfff){status=EFI_COMPROMISED_DATA;break;}
        cp=0x10000+((cp-0xd800)<<10)+(low-0xdc00);
      } else if(cp>=0xdc00&&cp<=0xdfff){status=EFI_COMPROMISED_DATA;break;}
    } else {
      UINT8 lead=data[pos++];UINTN extra=0;UINT32 minimum=0;
      if(lead<0x80)cp=lead;
      else if(lead>=0xc2&&lead<=0xdf){cp=lead&31;extra=1;minimum=0x80;}
      else if(lead>=0xe0&&lead<=0xef){cp=lead&15;extra=2;minimum=0x800;}
      else if(lead>=0xf0&&lead<=0xf4){cp=lead&7;extra=3;minimum=0x10000;}
      else{status=EFI_COMPROMISED_DATA;break;}
      if(size-pos<extra){status=EFI_COMPROMISED_DATA;break;}
      for(UINTN i=0;i<extra;i++) {
        UINT8 next=data[pos++];
        if((next&0xc0)!=0x80){status=EFI_COMPROMISED_DATA;break;}
        cp=(cp<<6)|(next&63);
      }
      if(EFI_ERROR(status))break;
      if(cp<minimum||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)){status=EFI_COMPROMISED_DATA;break;}
    }
    if(!cp||(cp<32&&cp!='\t'&&cp!='\r'&&cp!='\n')||cp==127){status=EFI_COMPROMISED_DATA;break;}
    if(cp=='\r'||cp=='\n') {
      status=config_line(decoded+start,used-start);start=used;
      if(EFI_ERROR(status))break;
    } else if(cp<=0xffff)decoded[used++]=(CHAR16)cp;
    else {cp-=0x10000;decoded[used++]=(CHAR16)(0xd800+(cp>>10));decoded[used++]=(CHAR16)(0xdc00+(cp&1023));}
  }
  if(!EFI_ERROR(status))status=config_line(decoded+start,used-start);
  release(decoded);
  if(EFI_ERROR(status))customCount=0; // Never activate a partially parsed file.
  return status;
}

static EFI_STATUS config_path(const EFI_DEVICE_PATH_PROTOCOL *path,CHAR16 *out,UINTN capacity) {
  UINTN used=0,total=0;BOOLEAN found=FALSE,ended=FALSE;
  if(!path||capacity<16)return EFI_INVALID_PARAMETER;
  for(UINTN nodes=0;nodes<128;nodes++) {
    UINTN bytes=path->Length[0]|((UINTN)path->Length[1]<<8);
    if(bytes<4||total+bytes>MAX_NAME_BYTES)return EFI_COMPROMISED_DATA;
    total+=bytes;
    if(path->Type==END_DEVICE_PATH_TYPE) {
      if(path->SubType!=END_ENTIRE_DEVICE_PATH_SUBTYPE||bytes!=4)return EFI_UNSUPPORTED;
      ended=TRUE;break;
    }
    if(path->Type==MEDIA_DEVICE_PATH&&path->SubType==MEDIA_FILEPATH_DP) {
      if(bytes<6||(bytes&1))return EFI_COMPROMISED_DATA;
      const UINT8 *chars=(const UINT8*)path+4;UINTN count=(bytes-4)/2;
      for(UINTN i=0;i<count;i++) {
        CHAR16 ch=(CHAR16)(chars[i*2]|((UINT16)chars[i*2+1]<<8));
        if(!ch){if(i!=count-1)return EFI_COMPROMISED_DATA;break;}
        if(i==count-1||used+1>=capacity)return EFI_BAD_BUFFER_SIZE;
        out[used++]=ch;
      }
      found=TRUE;
    }
    path=(const EFI_DEVICE_PATH_PROTOCOL*)((const UINT8*)path+bytes);
  }
  if(!ended||!found||!used)return EFI_NOT_FOUND;
  UINTN directory=0;for(UINTN i=0;i<used;i++)if(out[i]=='\\')directory=i+1;
  const CHAR16 filename[]=L"efi-vars.txt";
  if(directory+length(filename)+1>capacity)return EFI_BAD_BUFFER_SIZE;
  memcpy(out+directory,filename,sizeof(filename));
  return EFI_SUCCESS;
}
static EFI_STATUS load_config(EFI_HANDLE image) {
  EFI_LOADED_IMAGE_PROTOCOL *loaded;EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs;
  EFI_FILE_PROTOCOL *volume=0,*file=0;CHAR16 path[1024];EFI_STATUS status;
  customCount=0;
  status=bs->HandleProtocol(image,&loadedGuid,(VOID**)&loaded);if(EFI_ERROR(status))return status;
  status=config_path(loaded->FilePath,path,1024);if(EFI_ERROR(status))return status;
  status=bs->HandleProtocol(loaded->DeviceHandle,&fsGuid,(VOID**)&fs);if(EFI_ERROR(status))return status;
  status=fs->OpenVolume(fs,&volume);if(EFI_ERROR(status))return status;
  status=volume->Open(volume,&file,path,EFI_FILE_MODE_READ,0);
  if(!EFI_ERROR(status)) {
    UINT8 *data=alloc(MAX_CONFIG_BYTES+1);
    if(!data)status=EFI_OUT_OF_RESOURCES;
    else {
      UINTN size=MAX_CONFIG_BYTES+1;
      status=file->Read(file,&size,data);
      if(!EFI_ERROR(status))status=parse_config(data,size);
      release(data);
    }
    file->Close(file);
  }
  volume->Close(volume);
  return status;
}
