#pragma once

#include <cstdint>

#include <cstring>

namespace note_expression_storage_plan {

struct Plan{uintptr_t macro=0,noteData=0,stream=0,streamData=0,leaf=0,commands[3]{};bool complete=false;const char*error=nullptr;};

template<class Read>static Plan decode(Read read,uintptr_t h,uintptr_t macro,uintptr_t note,uintptr_t owner,uint32_t expectedParameter,double expectedValue,double expectedPosition){

 Plan p;p.macro=macro;auto get=[&](uintptr_t a,auto&v){return a&&a<=UINTPTR_MAX-sizeof(v)&&read(a,&v,sizeof(v));};

 auto reject=[&](const char*e){p.error=e;return p;};auto role=[&](uintptr_t a,uintptr_t r){uintptr_t vt=0;return get(a,vt)&&vt==h+r;};

 uintptr_t list=macro+0x30,node=0,tail=0;int count=0;uint16_t policy=0;

 if(!macro||!note||!owner||!role(macro,0x5ee1460)||!role(list,0x5f36738)||!get(list+0x10,count)||count!=3||!get(list+0x14,policy)||policy!=1||!get(list+0x18,node)||!get(list+0x20,tail))return reject("storage_scaffold_original_macro_three_commands_required");

 uintptr_t last=0,nodes[3]{};

 for(int i=0;i<3;++i){if(!node)return reject("storage_scaffold_macro_node_cycle");for(int j=0;j<i;++j)if(node==nodes[j])return reject("storage_scaffold_macro_node_cycle");nodes[i]=node;uintptr_t next=0;if(!get(node,next)||!get(node+8,p.commands[i]))return reject("storage_scaffold_macro_node_unreadable");last=node;node=next;}

 if(node||last!=tail)return reject("storage_scaffold_macro_tail_mismatch");

 uintptr_t target=0,notifier=0;uint16_t flags=0;

 if(!role(p.commands[0],0x5ed9558)||!get(p.commands[0]+0x20,flags)||flags!=1||!get(p.commands[0]+0x28,target)||target!=note||!get(p.commands[0]+0x30,notifier)||notifier!=owner||!get(p.commands[0]+0x38,p.noteData)||!role(p.noteData,0x5f32140))return reject("storage_scaffold_attach_target_owner_or_data_mismatch");

 if(!role(p.commands[1],0x6002678)||!get(p.commands[1]+0x20,flags)||flags!=1||!get(p.commands[1]+0x28,p.stream)||!role(p.stream,0x5f32bf8)||!role(p.stream+0x20,0x5f32fb0)||!get(p.commands[1]+0x30,target)||target!=p.noteData||!get(p.stream+0x68,p.streamData)||!role(p.streamData,0x5f32580))return reject("storage_scaffold_stream_not_owned_by_new_note_data");

 if(!role(p.commands[2],0x6002678)||!get(p.commands[2]+0x20,flags)||flags!=1||!get(p.commands[2]+0x28,p.leaf)||!role(p.leaf,0x5f3e810)||!role(p.leaf+0x20,0x5f3ebe0)||!get(p.commands[2]+0x30,target)||target!=p.streamData)return reject("storage_scaffold_leaf_not_owned_by_new_stream_data");

 double position=1,value=0;uint16_t word=1;uint32_t parameter=0;

 if(!get(p.leaf+0x58,position)||position!=expectedPosition||!get(p.leaf+0x68,value)||value!=expectedValue||!get(p.leaf+0xa0,word)||word!=0||!get(p.leaf+0xa4,parameter)||parameter!=expectedParameter)return reject("storage_scaffold_final_payload_mismatch");

 if(p.noteData==note||p.stream==note||p.leaf==note||p.noteData==p.stream||p.stream==p.leaf||p.noteData==p.leaf)return reject("storage_scaffold_new_resource_alias");

 p.complete=true;return p;

}

}

