#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include "audio-event-string.hpp"
namespace media_browser_selected_path {
struct Pin{uintptr_t rva;size_t n;uint64_t hash;};
static const Pin pins[]={
{0x45bdce0,949,0x9d18b3c27d8cfcc7ULL},
{0x45cde30,101,0xb1887aae686a23eeULL},
{0x45cdeb0,8,0xf70f2a4b3223bb74ULL},
{0x45c09d4,9,0x646cf56a5d52d34cULL},
{0x45bf818,9,0x7fcaf82944d17bb8ULL},
{0x45c09e8,9,0x7fcaf82944d17bb8ULL},

{0x45509f0,121,0x2fbcacac1522c923ULL},
{0x19af0a0,24,0x1fe6e9e5024afab1ULL},
{0x19b73c0,4,0x1d4566f6ff6acefcULL},
{0x26681f0,8,0x3292eca6689f6b42ULL},
{0x2429980,278,0x3f49124577a09ba3ULL},
{0x247c200,58,0x967f715ac842adf6ULL},
{0x2434e30,91,0x8ee065eec28ba727ULL},
{0x2429d80,36,0x3b724d5fe411d17fULL},
{0x2429e50,14,0xc7f83ee2fc94412aULL},
{0x44c04a0,330,0xe0c6a3710a3bc281ULL},
{0x45c0960,116,0x19209c4811261627ULL},
{0x45bcd70,5,0x85e82411bfa26594ULL},
{0x45bd6c0,8,0x97aceffd1b970672ULL},
{0x2483d80,8,0xf202f4aecf6446e5ULL},
{0x2442620,8,0x3c7ebc090a105151ULL},
};
template<class Read>bool profile(uintptr_t b,Read read){for(auto&p:pins){std::vector<unsigned char>v(p.n);if(!read(b+p.rva,v.data(),v.size()))return false;uint64_t h=14695981039346656037ULL;for(auto c:v){h^=c;h*=1099511628211ULL;}if(h!=p.hash)return false;}return true;}

// Native MediaList primary+80 owns GObjectArray, not CmObjectList. Count/index
// dispatch2429e50/2429d80 and exact GObjectArray slots prove this shared layout.
struct MediumArray{uintptr_t container=0,storage=0;int capacity=0,count=0;std::vector<uintptr_t>objects,media;};
template<class Read>bool array(uintptr_t b,uintptr_t list,Read read,unsigned limit,MediumArray&s,const char*&error){s=MediumArray{};auto fail=[&](const char*e){error=e;return false;};uintptr_t vt=0,fn=0;
 if(!list||!read(list+0x80,&s.container,8)||!s.container||!read(s.container,&vt,8)||vt!=b+0x6595b28||!read(vt+0x30,&fn,8)||fn!=b+0x26681f0||!read(vt+0xd0,&fn,8)||fn!=b+0x19b73c0||!read(vt+0x108,&fn,8)||fn!=b+0x19af0a0)return fail("native_MediaList_GObjectArray_role_unverified");
 if(!read(s.container+0x10,&s.capacity,4)||!read(s.container+0x1c,&s.count,4)||!read(s.container+0x20,&s.storage,8)||s.capacity<0||s.count<0||s.count>s.capacity||((s.capacity>0)!=(s.storage!=0))||s.storage>UINTPTR_MAX-(uintptr_t)s.capacity*8)return fail("native_MediaList_GObjectArray_bounds_unverified");
 unsigned wanted=(unsigned)s.count<limit?(unsigned)s.count:limit;for(unsigned k=0;k<wanted;++k){uintptr_t object=0,medium=0;if(!read(s.storage+(uintptr_t)k*8,&object,8)||!object||!read(object+0x50,&medium,8)||!medium)return fail("native_MediaList_array_item_Medium_unreadable");s.objects.push_back(object);s.media.push_back(medium);}
 uintptr_t again=0;int capacity=-1,count=-1;if(!read(list+0x80,&again,8)||again!=s.container||!read(s.container+0x10,&capacity,4)||capacity!=s.capacity||!read(s.container+0x1c,&count,4)||count!=s.count||!read(s.container+0x20,&again,8)||again!=s.storage)return fail("native_MediaList_array_changed_during_read");for(unsigned k=0;k<wanted;++k){uintptr_t object=0,medium=0;if(!read(s.storage+(uintptr_t)k*8,&object,8)||object!=s.objects[k]||!read(object+0x50,&medium,8)||medium!=s.media[k])return fail("native_MediaList_array_item_changed_during_read");}error=nullptr;return true;
}

struct Selection{uintptr_t owner=0,list=0,selected=0,container=0,head=0,tail=0,nodeObject=0,medium=0,mediumVT=0;int count=0;bool operator==(const Selection&v)const{return owner==v.owner&&list==v.list&&selected==v.selected&&container==v.container&&head==v.head&&tail==v.tail&&nodeObject==v.nodeObject&&medium==v.medium&&mediumVT==v.mediumVT&&count==v.count;}};
template<class Read>bool selected(uintptr_t b,uintptr_t owner,Read read,Selection&s,const char*&error){s=Selection{};s.owner=owner;auto fail=[&](const char*e){error=e;return false;};auto field=[&](uintptr_t a,size_t off,void*out,size_t n){return a&&off<=UINTPTR_MAX-a&&n<=UINTPTR_MAX-(a+off)&&read(a+off,out,n);};auto ptr=[&](uintptr_t a,size_t off,uintptr_t&v){return field(a,off,&v,8);};uintptr_t vt=0,fn=0;
 if(!ptr(owner,0,vt)||vt!=b+0x604a430||!ptr(vt,0x30,fn)||fn!=b+0x2483d80)return fail("exact_MediaBrowser_owner_required");
 if(!ptr(owner,0x400,s.list)||!s.list)return fail("Browser_MediaList_not_present");if(!ptr(s.list,0,vt)||vt!=b+0x6043240||!ptr(vt,0x30,fn)||fn!=b+0x2442620)return fail("owned_MediaList_class_unverified");
 if(!ptr(s.list,0xd0,s.selected)||!s.selected)return fail("no_selected_medium_list");if(!ptr(s.selected,0,vt)||vt!=b+0x6041d88||!ptr(s.selected,0x10,vt)||vt!=b+0x6041e68)return fail("selected_ListMedium_class_unverified");if(!ptr(vt,0x18,fn)||fn!=b+0x2429e50||!ptr(vt,0x20,fn)||fn!=b+0x2429d80)return fail("selected_ListMedium_methods_unverified");
 // GObjectArray storage is a native pointer array of row objects; each object+50 is Medium.
 MediumArray items;if(!array(b,s.selected,read,1,items,error))return false;s.container=items.container;s.count=items.count;
 if(s.count!=1)return fail(s.count==0?"selection_empty":"exactly_one_selected_medium_required");
 s.head=items.storage;s.tail=items.storage;s.nodeObject=items.objects[0];s.medium=items.media[0];if(!ptr(s.medium,0,s.mediumVT))return fail("single_selected_Medium_interface_unreadable");
 error=nullptr;return true;
}
// Exact FPath and its native FNPath derived role. Both constructors preserve
// canonical String+18/native cache+c8; IFPath QI and three thunks prove +10.
// No generic IFPath cast or lazy conversion method is accepted.
template<class Read>bool exactPathRole(uintptr_t b,uintptr_t iface,Read read){
 if(iface<0x10)return false;uintptr_t vt=0,iv=0,fn=0;
 if(!read(iface-0x10,&vt,8)||!read(iface,&iv,8)||!((vt==b+0x65a03d0&&iv==b+0x65a0558)||(vt==b+0x65a17b8&&iv==b+0x65a1960)))return false;
 struct Slot{size_t offset;uintptr_t fn;};const Slot slots[]={{0,0x45c0960},{8,0x45bf810},{0x10,0x45c09e0},{0x30,vt==b+0x65a17b8?uintptr_t(0x45cdeb0):uintptr_t(0x45c0110)},{0xd0,0x45bcd70},{0x160,0x45bd6c0}};
 for(auto&s:slots)if(!read(vt+s.offset,&fn,8)||fn!=b+s.fn)return false;
 const Slot interfaceSlots[]={{0,0x45c09d4},{8,0x45bf818},{0x10,0x45c09e8},{0x18,0x45be0a0}};
 for(auto&s:interfaceSlots)if(!read(iv+s.offset,&fn,8)||fn!=b+s.fn)return false;return true;
}
static bool decodedTextAvailable(const audio_event_string::Snapshot&s);
// IFPath.slot18 native45be0a0 ->45bdce0 composes parent+c8 and leaf+18.
// These are two distinct path parts, not a full-path cache and canonical leaf.
struct PathParts{audio_event_string::Snapshot leaf,parent,full;bool captured=false,absolute=false;const char*error="not_read";};
static unsigned pathUnit(const audio_event_string::Snapshot&s,size_t k){return s.bytes[k*(s.wide?2:1)]|(s.wide?unsigned(s.bytes[k*2+1])<<8:0);}
static PathParts composePathParts(audio_event_string::Snapshot leaf,audio_event_string::Snapshot parent){PathParts p;p.leaf=leaf;p.parent=parent;
 if(!decodedTextAvailable(leaf)||!decodedTextAvailable(parent)){p.error="FilePath_parts_native_String_unavailable_or_encoding_unqualified";return p;}
 auto append=[&](const audio_event_string::Snapshot&s){for(size_t k=0;k<s.count;++k){unsigned c=pathUnit(s,k);p.full.bytes.push_back((unsigned char)c);p.full.bytes.push_back((unsigned char)(c>>8));}};
 append(parent);if(parent.count&&leaf.count&&pathUnit(parent,parent.count-1)!='\\'){p.full.bytes.push_back('\\');p.full.bytes.push_back(0);}append(leaf);
 p.full.vt=leaf.vt;p.full.wide=true;p.full.count=(uint32_t)p.full.bytes.size()/2;p.full.flags=0x40000000|p.full.count;p.full.complete=true;p.full.error=nullptr;p.captured=true;
 auto unit=[&](size_t k){return pathUnit(p.full,k);};const auto n=p.full.count;bool drive=n>=3&&((unit(0)>='A'&&unit(0)<='Z')||(unit(0)>='a'&&unit(0)<='z'))&&unit(1)==':'&&(unit(2)=='\\'||unit(2)=='/');bool unc=n>=5&&unit(0)=='\\'&&unit(1)=='\\';bool chars=n>0;
 for(size_t k=0;k<n;++k){unsigned c=unit(k);if(c<32||c=='"'||c=='<'||c=='>'||c=='|'||c=='*'||c=='?'||(c==':'&&!(drive&&k==1)))chars=false;if(c>=0xd800&&c<=0xdbff){if(++k>=n||unit(k)<0xdc00||unit(k)>0xdfff)chars=false;}else if(c>=0xdc00&&c<=0xdfff)chars=false;}
 if(unc){size_t server=2;while(server<n&&unit(server)!='\\')++server;size_t share=server+1;while(share<n&&unit(share)=='\\')++share;unc=server>2&&share<n;}
 p.absolute=chars&&(drive||unc);p.error=p.absolute?nullptr:"native_full_path_not_absolute_Windows_address_virtual_URI_unqualified";return p;
}
template<class Read>PathParts capturePathParts(uintptr_t b,uintptr_t primary,Read read){auto adapter=[](void*c,uintptr_t a,void*d,size_t n){return (*static_cast<Read*>(c))(a,d,n);};return composePathParts(audio_event_string::capture(adapter,&read,primary+0x18,b),audio_event_string::capture(adapter,&read,primary+0xc8,b));}
static bool samePathParts(const PathParts&a,const PathParts&z){return a.captured&&z.captured&&audio_event_string::same(a.leaf,z.leaf)&&audio_event_string::same(a.parent,z.parent)&&audio_event_string::same(a.full,z.full);}
struct Snapshot{bool ok=false,stable=false;Selection selection;PathParts parts;uintptr_t pathInterface=0,pathPrimary=0;audio_event_string::Snapshot canonical,nativeCache;bool nativeCacheComplete=false;const char*error="not_attempted";};
static bool decodedTextAvailable(const audio_event_string::Snapshot&s);
// acquirePath(Medium) follows native GetAttribute(FilePath)+IFPath QI and holds a
// balanced retained FPath lease until this whole snapshot/adapter returns.
template<class Read,class AcquirePath>Snapshot inspect(uintptr_t b,uintptr_t owner,Read read,AcquirePath acquirePath){Snapshot s;if(!profile(b,read)){s.error="MediaBrowser_selected_path_binary_profile_unverified";return s;}if(!selected(b,owner,read,s.selection,s.error))return s;
 s.pathInterface=acquirePath(s.selection.medium);if(!s.pathInterface||s.pathInterface<0x10){s.error="selected_Medium_formal_FilePath_unavailable";return s;}s.pathPrimary=s.pathInterface-0x10;uintptr_t vt=0,iv=0,fn=0;if(!exactPathRole(b,s.pathInterface,read)){s.error="selected_FilePath_exact_FPath_or_FNPath_role_unverified";return s;}
 s.parts=capturePathParts(b,s.pathPrimary,read);s.canonical=s.parts.full;s.nativeCache=s.parts.parent;s.nativeCacheComplete=s.parts.parent.complete;if(!s.parts.captured){s.error=s.parts.error;return s;}
 Selection after;const char*why=nullptr;if(!selected(b,owner,read,after,why)||!(after==s.selection)){s.error="selected_Medium_changed_during_FilePath_read";return s;}if(acquirePath(after.medium)!=s.pathInterface){s.error="selected_Medium_FilePath_attribute_changed";return s;}auto again=capturePathParts(b,s.pathPrimary,read);if(!samePathParts(s.parts,again)){s.error="selected_FilePath_String_changed_during_snapshot";return s;}s.stable=true;if(!s.parts.absolute){s.error=s.parts.error;return s;}if(!decodedTextAvailable(s.canonical)){s.error="native_narrow_codepage_or_embedded_NUL_unqualified";return s;}s.ok=true;s.error=nullptr;return s;
}
static void text(FILE*f,const audio_event_string::Snapshot&s){if(!s.complete){fputs("null",f);return;}fputc('"',f);if(s.wide){for(size_t k=0;k<s.bytes.size();k+=2){unsigned c=s.bytes[k]|unsigned(s.bytes[k+1])<<8;if(c=='"'||c=='\\'){fputc('\\',f);fputc((char)c,f);}else if(c>=32&&c<127)fputc((char)c,f);else fprintf(f,"\\u%04x",c);}}else for(auto c:s.bytes){if(c=='"'||c=='\\'){fputc('\\',f);fputc(c,f);}else if(c>=32&&c<127)fputc(c,f);else fprintf(f,"\\u%04x",unsigned(c));}fputc('"',f);}
static bool decodedTextAvailable(const audio_event_string::Snapshot&s){if(!s.complete)return false;for(size_t k=0;k<s.bytes.size();k+=s.wide?2:1){unsigned c=s.bytes[k]|(s.wide?unsigned(s.bytes[k+1])<<8:0);if(!c||(!s.wide&&c>=128))return false;}return true;}

// Resource identity is a request-local binding to official Medium/IFPath and exact
// native String parts. It is never a decoded URI, file path, content hash or loader.
static bool resourcePartsComplete(const PathParts&p){if(!p.captured)return false;for(auto*s:{&p.parent,&p.leaf}){if(!s->complete||s->count>4096||s->bytes.size()!=size_t(s->count)*(s->wide?2:1)||!decodedTextAvailable(*s))return false;for(size_t k=0;k<s->count;++k){unsigned c=pathUnit(*s,k);if(c<32||c==127)return false;if(c>=0xd800&&c<=0xdbff){if(++k>=s->count||pathUnit(*s,k)<0xdc00||pathUnit(*s,k)>0xdfff)return false;}else if(c>=0xdc00&&c<=0xdfff)return false;}}return p.parent.count||p.leaf.count;}
static std::string resourceRef(uintptr_t medium,uintptr_t iface,const PathParts&p){if(!medium||!iface||!resourcePartsComplete(p))return {};std::vector<unsigned char>v;auto add=[&](const void*a,size_t n){auto*b=(const unsigned char*)a;v.insert(v.end(),b,b+n);};const char tag[]="MediaBay.native.address.parts.v1";add(tag,sizeof(tag));add(&medium,8);add(&iface,8);for(auto*s:{&p.parent,&p.leaf}){add(&s->vt,8);add(&s->data,8);add(&s->flags,4);add(&s->count,4);if(!s->bytes.empty())add(s->bytes.data(),s->bytes.size());}auto h=stripBinaryIdentity(v);if(!h.valid)return {};char out[65]{};for(unsigned i=0;i<32;++i)snprintf(out+2*i,3,"%02x",h.digest[i]);return out;}
static void emitResource(FILE*f,uintptr_t medium,uintptr_t iface,const PathParts&p,bool stable){auto ref=stable?resourceRef(medium,iface,p):std::string{};fprintf(f,",\"resource_identity_qualified\":%s,\"resource_ref\":",ref.empty()?"false":"true");if(ref.empty())fputs("null",f);else fprintf(f,"\"%s\"",ref.c_str());fprintf(f,",\"address_kind\":\"%s\",\"resource_ref_scope\":\"current_process_Medium_IFPath_and_exact_native_parent_leaf_storage_not_persistent\",\"opaque_address_parts_preserved\":%s,\"filesystem_path_qualified\":%s,\"preset_loaded\":false,\"native_opaque_resource_load_available\":false,\"next_capability\":\"%s\"",p.absolute?"local_windows_path":"opaque_native_address_parts",ref.empty()?"false":"true",p.absolute&&stable?"true":"false",p.absolute?"inspect_explicit_local_file_format_and_target_compatibility_before_separate_apply":"native_resource_resolver_or_existing_Instrument_preset_loader_not_delivered_no_filesystem_import");}

static void emit(FILE*f,const Snapshot&s){fprintf(f,"\"ok\":%s,\"read_only\":true,\"scope\":\"direct_native_window_MediaBrowser_single_selection_FilePath\",\"browser_owner\":\"%llx\",\"MediaList\":\"%llx\",\"selected_Medium\":\"%llx\",\"IFPath\":\"%llx\",\"selection_and_path_stable\":%s,\"canonical_path_text\":",s.ok?"true":"false",(unsigned long long)s.selection.owner,(unsigned long long)s.selection.list,(unsigned long long)s.selection.medium,(unsigned long long)s.pathInterface,s.stable?"true":"false");if(s.ok&&decodedTextAvailable(s.canonical))text(f,s.canonical);else fputs("null",f);fputs(",\"leaf_name\":",f);if(s.parts.leaf.complete)text(f,s.parts.leaf);else fputs("null",f);fputs(",\"native_parent_path\":",f);if(s.parts.parent.complete)text(f,s.parts.parent);else fputs("null",f);fputs(",\"native_full_path_text\":",f);if(s.stable&&s.parts.captured)text(f,s.parts.full);else fputs("null",f);fprintf(f,",\"Medium_resource_identity_available\":%s,\"full_path_syntax_qualified\":%s,\"resource_resolution_verified\":false,\"import_address_verified\":false,\"full_path_text_is_composed\":true,\"native_path_getter_called\":false,\"native_path_composition\":\"parent_c8_plus_separator_if_needed_plus_leaf_18\"",s.selection.medium?"true":"false",s.ok?"true":"false");fprintf(f,",\"canonical_storage_utf16\":%s,\"native_parent_path_populated\":%s,\"filesystem_path_or_vstsound_URI_qualification_required\":true,\"file_hash_verified\":false,\"search_filter_audition_or_import_called\":false,\"factory_or_clone_called\":false,\"error\":",s.canonical.wide?"true":"false",s.nativeCacheComplete&&s.nativeCache.count?"true":"false");if(s.error)fprintf(f,"\"%s\"",s.error);else if(s.ok&&!decodedTextAvailable(s.canonical))fputs("\"native_narrow_codepage_or_embedded_NUL_unqualified\"",f);else fputs("null",f);emitResource(f,s.selection.medium,s.pathInterface,s.parts,s.stable);fputc('}',f);}
}
