#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <tuple>
namespace midi_track_routing_read {
struct Text { bool storage=false,decoded=false,wide=false;uint32_t flags=0;uintptr_t data=0;std::vector<unsigned char>bytes;std::wstring label;std::string error;bool operator==(const Text&z)const{return std::tie(storage,decoded,wide,flags,data,bytes,label,error)==std::tie(z.storage,z.decoded,z.wide,z.flags,z.data,z.bytes,z.label,z.error);} };
struct Peer {uintptr_t id=0,vt=0,owner=0;uint32_t flags=0;bool counterKnown=false;int32_t cachedCounter=0;Text text;bool operator==(const Peer&z)const{return std::tie(id,vt,owner,flags,counterKnown,cachedCounter,text)==std::tie(z.id,z.vt,z.owner,z.flags,z.counterKnown,z.cachedCounter,z.text);} };
struct Port {Peer self;uintptr_t storage=0;int32_t count=0,capacity=0;bool complete=false;std::vector<Peer>connections;std::string error;bool operator==(const Port&z)const{return std::tie(self,storage,count,capacity,complete,connections,error)==std::tie(z.self,z.storage,z.count,z.capacity,z.complete,z.connections,z.error);} };
struct Snapshot {uintptr_t primary=0,data=0,playback=0,binding=0;Port input,output;bool role=false,complete=false;std::string error;bool operator==(const Snapshot&z)const{return std::tie(primary,data,playback,binding,input,output,role,complete,error)==std::tie(z.primary,z.data,z.playback,z.binding,z.input,z.output,z.role,z.complete,z.error);} };
template<class Read>bool field(Read&read,uintptr_t p,size_t off,void*out,size_t n){return p&&p<=UINTPTR_MAX-off&&read(p+off,out,n);}
template<class Read>bool pointer(Read&read,uintptr_t p,size_t off,uintptr_t&out){return field(read,p,off,&out,8);}
// The exact PDevice Count3342fe0/GetIndex3343090 accessors use +270.
// Preserve the shared bounded array contract; zero count is not a failed graph.
template<class Read>bool inputDirectoryHeader(Read&read,uintptr_t owner,uintptr_t image,uintptr_t&storage,int32_t&count,int32_t&capacity){uintptr_t vt=0;return pointer(read,owner,0x270,vt)&&vt==image+0x6595b28&&field(read,owner,0x280,&capacity,4)&&field(read,owner,0x28c,&count,4)&&pointer(read,owner,0x290,storage)&&count>=0&&count<=64&&capacity>=count&&capacity<=4096&&(!count||storage);}
template<class Read>Text text(Read&read,uintptr_t image,uintptr_t p,uintptr_t vt){Text t;uintptr_t method=0,svt=0;uint32_t flags=0;
 if(!pointer(read,vt,0xf8,method)||method!=image+0x3332b40){t.error="GetName_role_unknown_no_formatter_called";return t;}
 if(!pointer(read,p,0x50,svt)||svt!=image+0x5ec8c78||!pointer(read,p,0x58,t.data)||!field(read,p,0x60,&flags,4)){t.error="native_String_header_unavailable";return t;}
 t.flags=flags;t.wide=(flags&0x40000000)!=0;uint32_t count=flags&0x3fffffff;if(count>512||(count&&!t.data)){t.error="native_name_storage_exceeds512_code_units_or_unavailable";return t;}size_t size=size_t(count)*(t.wide?2:1);t.bytes.resize(size);if(size&&!read(t.data,t.bytes.data(),size)){t.error="native_name_code_units_unavailable";return t;}
 uintptr_t checkVT=0,checkData=0;uint32_t checkFlags=0;if(!pointer(read,p,0x50,checkVT)||!pointer(read,p,0x58,checkData)||!field(read,p,0x60,&checkFlags,4)||checkVT!=svt||checkData!=t.data||checkFlags!=flags){t.error="native_name_header_changed";return t;}t.storage=true;
 if(!t.wide){for(auto c:t.bytes){if(c==0){t.error="embedded_null_name_kept_as_exact_storage";return t;}if(c>127){t.error="native8bit_codepage_unknown_exact_bytes_preserved";return t;}t.label.push_back((wchar_t)c);}t.decoded=true;return t;}
 for(size_t i=0;i<t.bytes.size();i+=2){uint16_t c=uint16_t(t.bytes[i])|(uint16_t(t.bytes[i+1])<<8);if(c==0){t.error="embedded_null_name_kept_as_exact_storage";return t;}if(c>=0xdc00&&c<=0xdfff){t.error="invalid_UTF16_low_surrogate";return t;}if(c>=0xd800&&c<=0xdbff){if(i+3>=t.bytes.size()){t.error="invalid_UTF16_high_surrogate";return t;}uint16_t d=uint16_t(t.bytes[i+2])|(uint16_t(t.bytes[i+3])<<8);if(d<0xdc00||d>0xdfff){t.error="invalid_UTF16_surrogate_pair";return t;}t.label.push_back((wchar_t)c);t.label.push_back((wchar_t)d);i+=2;}else t.label.push_back((wchar_t)c);}t.decoded=true;return t;
}
template<class Read>bool peer(Read&read,uintptr_t image,uintptr_t p,Peer&v){v.id=p;if(!p||!pointer(read,p,0,v.vt)||v.vt<image||v.vt-image>=0x8000000||!pointer(read,p,0x18,v.owner)||!field(read,p,0x48,&v.flags,4))return false;v.text=text(read,image,p,v.vt);if(v.vt==image+0x5ecd988){v.counterKnown=field(read,p,0x160,&v.cachedCounter,4);}return true;}
template<class Read>Port port(Read&read,uintptr_t image,uintptr_t p){Port s;if(!peer(read,image,p,s.self)){s.error="port_header_unreadable";return s;}uintptr_t connect=0,count=0,index=0,vt=0;
 if(!pointer(read,s.self.vt,0x148,connect)||connect!=image+0x3332de0||!pointer(read,s.self.vt,0x160,count)||count!=image+0x3332f60||!pointer(read,s.self.vt,0x168,index)||index!=image+0x3332f80){s.error="PPortValue_connection_graph_profile_unknown";return s;}
 if(!pointer(read,p,0x20,vt)||vt!=image+0x6595b28||!field(read,p,0x30,&s.capacity,4)||!field(read,p,0x3c,&s.count,4)||!pointer(read,p,0x40,s.storage)||s.count<0||s.count>64||s.capacity<s.count||s.capacity>4096||(s.count&&!s.storage)){s.error="native_connection_array_unavailable_or_bounded64_exceeded";return s;}
 for(int i=0;i<s.count;++i){uintptr_t id=0;Peer v;if(!pointer(read,s.storage,size_t(i)*8,id)||!peer(read,image,id,v)){s.error="connected_port_header_unavailable";return s;}for(auto&old:s.connections)if(old.id==id){s.error="duplicate_connected_port_identity";return s;}s.connections.push_back(v);}s.complete=true;return s;
}
template<class Read>Snapshot capture(Read&read,uintptr_t image,uintptr_t primary){Snapshot s;s.primary=primary;uintptr_t vt=0;
 if(!pointer(read,primary,0,vt)||vt!=image+0x5f414e8||!pointer(read,primary,0x50,s.data)||!pointer(read,s.data,0,vt)||vt!=image+0x5f41d70){s.error="ordinary_MMidiTrackEvent_to_MMidiTrack_role_unverified";return s;}s.role=true;uintptr_t input=0;if(!pointer(read,s.data,0x280,input)||!input||!pointer(read,input,0,vt)||vt!=image+0x5ecb120){s.error="formal_MIDI_input_role_unavailable";return s;}s.input=port(read,image,input);
 if(!pointer(read,s.data,0xc8,s.playback)||!s.playback||!pointer(read,s.playback,0,vt)||vt!=image+0x5f64bf8){s.error="PMidiChannel_playback_role_unavailable_not_Mixer";return s;}
 if(!pointer(read,s.playback,0x2550,s.binding)||!s.binding){s.error="MIDI_output_playback_binding_not_initialized";return s;}uintptr_t output=0;if(!pointer(read,s.binding,0xa8,output)||!output){s.error="formal_MIDI_output_route_port_not_initialized";return s;}s.output=port(read,image,output);s.complete=s.input.complete&&s.output.complete;if(!s.complete)s.error="one_or_more_current_route_graphs_unassessed";return s;
}
inline const char*className(uintptr_t image,uintptr_t vt){switch(vt-image){case 0x5ecb120:return "PMidiInput";case 0x5ecaee8:return "PMidiOutput";case 0x5ecd988:return "PMmeMidiOutSocket";case 0x5ecd108:return "PMmeMidiDevice";case 0x5f65a30:return "PCollectPort";case 0x5f22168:return "PEventReader";default:return nullptr;}}
}
