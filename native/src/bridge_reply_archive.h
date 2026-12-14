#pragma once
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>
#include <algorithm>
namespace bridge_reply_archive {
static constexpr unsigned keepCount=256;
static constexpr ULONGLONG keepTicks=7ull*86400*10000000;
struct Result{bool saved=false,retentionComplete=false;DWORD error=0;unsigned pruned=0;bool background=false;unsigned long long queueUs=0,openUs=0,flushUs=0,moveUs=0,pruneUs=0;};
inline bool plain(const wchar_t*p,bool directory){DWORD a=GetFileAttributesW(p);return a!=INVALID_FILE_ATTRIBUTES&&!(a&FILE_ATTRIBUTE_REPARSE_POINT)&&bool(a&FILE_ATTRIBUTE_DIRECTORY)==directory;}
// 1 equal, 0 different, -1 unreadable; do not label I/O failure as a byte collision.
inline int compareBytes(const wchar_t*a,const wchar_t*b){HANDLE x=CreateFileW(a,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);if(x==INVALID_HANDLE_VALUE)return -1;HANDLE y=CreateFileW(b,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);if(y==INVALID_HANDLE_VALUE){CloseHandle(x);return -1;}int result=1;unsigned char bx[65536],by[65536];for(;;){DWORD nx=0,ny=0;if(!ReadFile(x,bx,sizeof(bx),&nx,nullptr)||!ReadFile(y,by,sizeof(by),&ny,nullptr)){result=-1;break;}if(nx!=ny||(nx&& compat_pins::compare(bx,by,nx))){result=0;break;}if(!nx)break;}CloseHandle(x);CloseHandle(y);return result;}
inline bool archiveName(const wchar_t*n){DWORD p=0,t=0;unsigned long long id=0;int end=0;if(swscanf_s(n,L"p%lu-t%lu-r%llu.json%n",&p,&t,&id,&end)!=3||!end||n[end]||!p||!t||!id)return false;wchar_t expected[128];swprintf_s(expected,L"p%lu-t%lu-r%llu.json",p,t,id);return !wcscmp(n,expected);}
inline ULONGLONG ticks(FILETIME t){ULARGE_INTEGER x;x.LowPart=t.dwLowDateTime;x.HighPart=t.dwHighDateTime;return x.QuadPart;}
inline bool prune(const std::wstring&dir,const std::wstring&current,unsigned&removed){struct File{std::wstring path;ULONGLONG time;};std::vector<File>files;FILETIME clock;GetSystemTimeAsFileTime(&clock);ULONGLONG clockTicks=ticks(clock);WIN32_FIND_DATAW q;HANDLE it=FindFirstFileW((dir+L"\\*").c_str(),&q);if(it==INVALID_HANDLE_VALUE)return GetLastError()==ERROR_FILE_NOT_FOUND;bool complete=true;unsigned visited=0;do{if(++visited>4096){complete=false;break;}if(q.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))continue;std::wstring name(q.cFileName);if(name.size()>4&&name.substr(name.size()-4)==L".tmp"){auto raw=name.substr(0,name.size()-4);ULONGLONG time=ticks(q.ftLastWriteTime);if(archiveName(raw.c_str())&&clockTicks>time&&clockTicks-time>keepTicks){if(DeleteFileW((dir+L"\\"+name).c_str()))++removed;else complete=false;}continue;}if(!archiveName(q.cFileName))continue;files.push_back({dir+L"\\"+q.cFileName,ticks(q.ftLastWriteTime)});}while(FindNextFileW(it,&q));DWORD last=GetLastError();FindClose(it);if(complete&&last!=ERROR_NO_MORE_FILES)complete=false;std::sort(files.begin(),files.end(),[](const File&a,const File&b){return a.time<b.time;});FILETIME now;GetSystemTimeAsFileTime(&now);ULONGLONG n=ticks(now);size_t left=files.size();for(auto&f:files){bool expired=n>f.time&&n-f.time>keepTicks;if(f.path==current||(!expired&&left<=keepCount))continue;if(DeleteFileW(f.path.c_str())){--left;++removed;DeleteFileW((f.path+L".collision").c_str());}else complete=false;}return complete;}
inline void collision(const std::wstring&final){auto marker=final+L".collision";if(GetFileAttributesW(marker.c_str())!=INVALID_FILE_ATTRIBUTES)return;HANDLE h=CreateFileW(marker.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);if(h!=INVALID_HANDLE_VALUE){DWORD written=0;const char text[]="different_final_bytes_same_runtime_request_identity";WriteFile(h,text,sizeof(text)-1,&written,nullptr);FlushFileBuffers(h);CloseHandle(h);}}
inline Result save(const wchar_t*temp,const wchar_t*output,DWORD pid,DWORD thread,unsigned long long id) noexcept {
 Result r;try{std::wstring root(output);auto slash=root.find_last_of(L"\\/");if(slash==std::wstring::npos||!pid||!thread||!id){r.error=ERROR_INVALID_PARAMETER;return r;}root.resize(slash);std::wstring dir=root+L"\\bridge-results";if(!CreateDirectoryW(dir.c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS){r.error=GetLastError();return r;}if(!plain(dir.c_str(),true)){r.error=ERROR_REPARSE_TAG_INVALID;return r;}wchar_t name[128];swprintf_s(name,L"p%lu-t%lu-r%llu.json",pid,thread,id);std::wstring final=dir+L"\\"+name,pending=final+L".tmp";
 DWORD exists=GetFileAttributesW(final.c_str());if(exists!=INVALID_FILE_ATTRIBUTES){if(!plain(final.c_str(),false)){r.error=ERROR_REPARSE_TAG_INVALID;return r;}int match=compareBytes(temp,final.c_str());if(match<0){r.error=ERROR_READ_FAULT;return r;}if(!match){collision(final);r.error=ERROR_FILE_EXISTS;return r;}r.saved=true;r.retentionComplete=prune(dir,final,r.pruned);return r;}
 if(GetFileAttributesW(pending.c_str())!=INVALID_FILE_ATTRIBUTES&&!plain(pending.c_str(),false)){r.error=ERROR_REPARSE_TAG_INVALID;return r;}
 if(!CopyFileW(temp,pending.c_str(),FALSE)){r.error=GetLastError();DeleteFileW(pending.c_str());return r;}struct TempCleanup{const std::wstring&path;~TempCleanup(){DeleteFileW(path.c_str());}}cleanup{pending};HANDLE h=CreateFileW(pending.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);if(h==INVALID_HANDLE_VALUE){r.error=GetLastError();return r;}bool flushed=FlushFileBuffers(h)!=FALSE;if(!flushed)r.error=GetLastError();CloseHandle(h);if(!flushed)return r;
 if(!MoveFileExW(pending.c_str(),final.c_str(),MOVEFILE_WRITE_THROUGH)){r.error=GetLastError();return r;}r.saved=true;r.retentionComplete=prune(dir,final,r.pruned);return r;
 }catch(...){r.error=ERROR_NOT_ENOUGH_MEMORY;return r;}
}
// Deploy 31: the same archive in two halves so the reply can be renamed into place between them.
//   stage     everything save() does up to and including the byte copy into <final>.tmp (no flush)
//   complete  flush + write-through rename + retention prune (the slow part, ~10-20 ms measured live as the gap
//             between handler end and publish), run AFTER the reply is published.
// The archive still holds the exact published bytes (copied before the rename); only its durability moves later.
struct Staged{bool active=false;std::wstring dir,final,pending;Result r;};
inline Staged stage(const wchar_t*temp,const wchar_t*output,DWORD pid,DWORD thread,unsigned long long id) noexcept {
 Staged s;try{std::wstring root(output);auto slash=root.find_last_of(L"\\/");if(slash==std::wstring::npos||!pid||!thread||!id){s.r.error=ERROR_INVALID_PARAMETER;return s;}root.resize(slash);s.dir=root+L"\\bridge-results";if(!CreateDirectoryW(s.dir.c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS){s.r.error=GetLastError();return s;}if(!plain(s.dir.c_str(),true)){s.r.error=ERROR_REPARSE_TAG_INVALID;return s;}wchar_t name[128];swprintf_s(name,L"p%lu-t%lu-r%llu.json",pid,thread,id);s.final=s.dir+L"\\"+name;s.pending=s.final+L".tmp";
 DWORD exists=GetFileAttributesW(s.final.c_str());if(exists!=INVALID_FILE_ATTRIBUTES){if(!plain(s.final.c_str(),false)){s.r.error=ERROR_REPARSE_TAG_INVALID;return s;}int match=compareBytes(temp,s.final.c_str());if(match<0){s.r.error=ERROR_READ_FAULT;return s;}if(!match){collision(s.final);s.r.error=ERROR_FILE_EXISTS;return s;}s.r.saved=true;s.active=true;s.pending.clear();return s;}
 if(GetFileAttributesW(s.pending.c_str())!=INVALID_FILE_ATTRIBUTES&&!plain(s.pending.c_str(),false)){s.r.error=ERROR_REPARSE_TAG_INVALID;return s;}
 if(!CopyFileW(temp,s.pending.c_str(),FALSE)){s.r.error=GetLastError();DeleteFileW(s.pending.c_str());return s;}s.active=true;return s;
 }catch(...){s.r.error=ERROR_NOT_ENOUGH_MEMORY;s.active=false;return s;}
}
// Timings use the same units as previous_archive_after_publish_us.
// This clock has no shared state with the UI thread.
inline unsigned long long phaseUs() noexcept {
    LARGE_INTEGER t{},f{};
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return f.QuadPart ? (t.QuadPart/f.QuadPart)*1000000ull+
        (t.QuadPart%f.QuadPart)*1000000ull/f.QuadPart : 0;
}
inline Result complete(Staged& s) noexcept {
    if (!s.active) return s.r;
    s.active=false;
    Result r=s.r;
    try {
        if (!s.pending.empty()) {
            struct Cleanup {
                const std::wstring& path;
                bool active=true;
                ~Cleanup(){ if(active) DeleteFileW(path.c_str()); }
            } cleanup{s.pending};
            const auto t0=phaseUs();
            HANDLE h=CreateFileW(s.pending.c_str(),GENERIC_WRITE,FILE_SHARE_READ,
                                 nullptr,OPEN_EXISTING,0,nullptr);
            if (h==INVALID_HANDLE_VALUE) {
                r.error=GetLastError(); r.openUs=phaseUs()-t0;
                return r;
            }
            const auto t1=phaseUs();
            r.openUs=t1-t0;
#ifdef D98_ARCHIVE_TEST_HOOK
            D98_ARCHIVE_TEST_HOOK();
#endif
            const bool flushed=FlushFileBuffers(h)!=FALSE;
            if (!flushed) r.error=GetLastError();
            CloseHandle(h);
            const auto t2=phaseUs();
            r.flushUs=t2-t1;
            if (!flushed) return r;
            const bool moved=MoveFileExW(s.pending.c_str(),s.final.c_str(),MOVEFILE_WRITE_THROUGH)!=FALSE;
            if (!moved) r.error=GetLastError();
            r.moveUs=phaseUs()-t2;
            if (!moved) return r;
            cleanup.active=false;
            r.saved=true;
        }
        const auto t3=phaseUs();
        r.retentionComplete=prune(s.dir,s.final,r.pruned);
        r.pruneUs=phaseUs()-t3;
        return r;
    } catch (...) {
        r.error=ERROR_NOT_ENOUGH_MEMORY;
        return r;
    }
}

}
