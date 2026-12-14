#include <bcrypt.h>
#pragma comment(lib,"bcrypt.lib")
// 15.0.30 (8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763)
// File scope so the digest is a real .rdata object: with the array local to the
// function /O2 was free to materialise it as scattered immediates, which made the
// built DLL impossible to audit by byte search.  Semantics are unchanged.
static const unsigned char gPinnedHostDigest[32]={0x8d,0xa1,0xef,0x82,0xab,0x0d,0x00,0x5c,0xa8,0x75,0x68,0x30,0x82,0x12,0x62,0x9e,0xb5,0x5f,0xa4,0xa0,0xae,0x01,0xef,0x0a,0xef,0xc7,0x20,0xec,0xcf,0x37,0x37,0x63};
static bool supportedHostBinary(){
#ifdef CUBASE_BRIDGE_TEST
    return true;
#else
    wchar_t path[32768]={};if(!GetModuleFileNameW(nullptr,path,32768))return false;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    BCRYPT_ALG_HANDLE alg=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;bool ok=false;
    unsigned char digest[32]={},buffer[65536];DWORD count=0;BY_HANDLE_FILE_INFORMATION before={},after={};
    if(GetFileInformationByHandle(file,&before)&&BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0&&BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)>=0){
        ok=true;
        while(true){if(!ReadFile(file,buffer,sizeof(buffer),&count,nullptr)){ok=false;break;}if(!count)break;if(BCryptHashData(hash,buffer,count,0)<0){ok=false;break;}}
        if(ok)ok=BCryptFinishHash(hash,digest,32,0)>=0&&memcmp(digest,gPinnedHostDigest,32)==0;
        if(ok)ok=GetFileInformationByHandle(file,&after)&&before.nFileSizeHigh==after.nFileSizeHigh&&before.nFileSizeLow==after.nFileSizeLow&&CompareFileTime(&before.ftLastWriteTime,&after.ftLastWriteTime)==0;
    }
    if(hash)BCryptDestroyHash(hash);if(alg)BCryptCloseAlgorithmProvider(alg,0);CloseHandle(file);return ok;
#endif
}
