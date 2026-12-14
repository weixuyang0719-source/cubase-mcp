#pragma once
namespace ne_collection {
struct Command{bool remove=false;uintptr_t owner=0;std::vector<uintptr_t>primaries;};
struct PlanDiagnostic{const char*phase="mode0_or_not_run";int command=-1,item=-1;uint64_t observed=0,expected=0;bool readable=false;};
static void emitPlanDiagnostic(FILE*f,const PlanDiagnostic&d){fputs("{\"phase\":",f);jsonString(f,d.phase);fprintf(f,",\"command_index\":%d,\"item_index\":%d,\"field_readable\":%s,\"observed_hex\":\"%llx\",\"expected_hex\":\"%llx\",\"submit_called\":false}",d.command,d.item,d.readable?"true":"false",(unsigned long long)d.observed,(unsigned long long)d.expected);}
// Both the macro and the bulk command's copied payload are the original linked
// list class. The source temporary input array is NOT the copied representation.
static bool plan(BridgeUnknown*ep,const std::vector<Command>&expected,const unsigned char*h,PlanDiagnostic*out=nullptr){
 using note_expression_census::field;PlanDiagnostic d;auto fail=[&](const char*p,bool read,uint64_t actual,uint64_t want){d.phase=p;d.readable=read;d.observed=actual;d.expected=want;if(out)*out=d;return false;};
 uintptr_t macro=0,vt=0,node=0,tail=0;int count=0;uint16_t policy=0;
 if(expected.empty())return fail("nonempty_expected_plan",true,0,1);
 if(!field((uintptr_t)ep,0x28,macro)||!macro)return fail("macro_pointer",false,macro,1);
 if(!field(macro,0,vt)||vt!=(uintptr_t)h+0x5ee1460)return fail("macro_vtable",vt!=0,vt,(uintptr_t)h+0x5ee1460);
 if(!field(macro+0x30,0,vt)||vt!=(uintptr_t)h+0x5f36738)return fail("macro_list_vtable",vt!=0,vt,(uintptr_t)h+0x5f36738);
 if(!field(macro+0x30,0x10,count)||count!=(int)expected.size())return fail("macro_command_count",true,count,expected.size());
 if(!field(macro+0x30,0x14,policy)||policy!=1)return fail("macro_policy",true,policy,1);
 if(!field(macro+0x30,0x18,node)||!field(macro+0x30,0x20,tail))return fail("macro_endpoints",false,0,1);
 std::vector<uintptr_t>seen;uintptr_t last=0;
 for(size_t index=0;index<expected.size();++index){d.command=(int)index;d.item=-1;auto&e=expected[index];uintptr_t c=0,owner=0;uint16_t flags=0;
  if(!node||contains(seen,node)||!field(node,8,c)||!c)return fail("macro_node_identity",false,node,1);seen.push_back(node);
  if(!field(c,0,vt))return fail("command_vtable_read",false,0,1);
  if(!field(c,0x20,flags)||flags!=1)return fail("command_flags",true,flags,1);
  if(e.remove){int used=0;uintptr_t item=0,end=0;uint16_t mode=99;uintptr_t expectedVT=(uintptr_t)h+0x61d1758;
   if(vt!=expectedVT)return fail("bulk_command_vtable",true,vt,expectedVT);
   if(!field(c,0x50,owner)||owner!=e.owner)return fail("bulk_owner",true,owner,e.owner);
   if(!field(c+0x28,0,vt)||vt!=(uintptr_t)h+0x5f36738)return fail("bulk_copy_list_vtable",vt!=0,vt,(uintptr_t)h+0x5f36738);
   if(!field(c+0x28,0x14,mode)||mode!=0)return fail("bulk_copy_policy",true,mode,0);
   if(!field(c+0x28,0x10,used)||used!=(int)e.primaries.size())return fail("bulk_copy_count",true,used,e.primaries.size());
   if(!field(c+0x28,0x18,item)||!field(c+0x28,0x20,end))return fail("bulk_copy_endpoints",false,0,1);
   std::vector<uintptr_t>visited;uintptr_t previous=0;
   for(int j=0;j<used;++j){d.item=j;uintptr_t p=0,back=0,next=0;
    if(!item||contains(visited,item))return fail("bulk_copy_node_identity",true,item,1);visited.push_back(item);
    if(!field(item,8,p)||p!=e.primaries[j])return fail("bulk_copy_primary",true,p,e.primaries[j]);
    if(!field(item,0x10,back)||back!=previous)return fail("bulk_copy_previous",true,back,previous);
    if(!field(item,0,next))return fail("bulk_copy_next_read",false,0,1);previous=item;item=next;
   }
   if(item||previous!=end)return fail("bulk_copy_exact_end",true,item?item:previous,item?0:end);
  }else{uintptr_t target=0;
   if(vt!=(uintptr_t)h+0x6002678)return fail("add_command_vtable",true,vt,(uintptr_t)h+0x6002678);
   if(e.primaries.size()!=1)return fail("add_expected_target_count",true,e.primaries.size(),1);
   if(!field(c,0x28,target)||target!=e.primaries[0])return fail("add_primary",true,target,e.primaries[0]);
   if(!field(c,0x30,owner)||owner!=e.owner)return fail("add_owner",true,owner,e.owner);
  }
  last=node;if(!field(node,0,node))return fail("macro_next_read",false,0,1);
 }
 if(node||last!=tail)return fail("macro_exact_end",true,node?node:last,node?0:tail);
 if(out){d.phase="verified";d.command=d.item=-1;d.readable=true;d.observed=d.expected=0;*out=d;}return true;
}
}
