#pragma once

#include "note-expression-factory-pan-binary.hpp"

#include "note-expression-fixture-pins.hpp"

#include "note-expression-fixture-command-plan.hpp"

// A single exact existing Note with no native contents. No global GAction/engine/UI context.

// This constructs ORIGINAL factory action commands into detached storage, then queues to the

// same proven mode0 aggregate as CC curves. The caller owns full precommit/readback/receipt/Undo.

static MidiNoteBatchStage stageNoteExpressionFactoryPan(BridgeUnknown* event,BridgeUnknown* context,BridgeUnknown* edit,const unsigned char*h,BridgeUnknown*project,note_expression_fixture_plan::Plan*evidence=nullptr){

 MidiNoteBatchStage out;out.error="not_staged";BridgeUnknown *cp=nullptr,*ep=nullptr,*stream=nullptr,*preset=nullptr;

 alignas(16)unsigned char aggregate[0x30]{},adapter[0x50]{};bool aggregateMade=false,adapterMade=false;

 auto read=[](uintptr_t a,void*b,size_t n){return nativeWindowContextRead(a,b,n);};

 auto word=[&](uintptr_t a,uintptr_t&v){return a&&read(a,&v,8);};auto role=[&](uintptr_t a,uintptr_t r){uintptr_t v=0;return word(a,v)&&v==(uintptr_t)h+r;};

 auto clean=[&](){if(adapterMade)((void(*)(void*))(h+0x2c9b430))(adapter);if(preset)preset->release();if(aggregateMade)((void(*)(void*))(h+0x3180400))(aggregate);if(stream)stream->release();if(ep)ep->release();if(cp)cp->release();};

 auto fail=[&](const char*e){out.error=e;clean();return out;};

 unsigned char noteExpressionFactoryPanBinary[409]{};
 if(!note_fixture_local::load(noteExpressionFactoryPanBinary))return fail("factory_pan_xml_missing_or_not_recognized");
 if(!event||!context||!edit||!project||!h||!noteExpressionFixtureBinary(h)||!midiEventValueContext(context,h)||!midiNoteTimeEditModeZero(edit,h))return fail("one_shot_native_profile_context_mode_or_scope_required");

 unsigned char iid[16];memcpy(iid,h+0x7794438,16);

 if(context->query(iid,(void**)&cp)!=OK||!cp||edit->query(iid,(void**)&ep)!=OK||!ep)return fail("one_shot_context_edit_primary_QI_required");

 uintptr_t note=(uintptr_t)event-0x20,owner=0,noteOwner=0,contents=1,fn=0;

 if(!role((uintptr_t)event,0x5f3bcc8)||!role(note,0x5f3b8f8)||!role((uintptr_t)cp,0x61d4d78)||!role((uintptr_t)ep,0x61d3b68)||(uintptr_t)ep+0x10!=(uintptr_t)edit||!word((uintptr_t)cp+0x30,owner)||!owner||!word(note+0x38,noteOwner)||owner!=noteOwner||!word(note+0x90,contents)||contents)return fail("one_shot_exact_empty_Note_MContext_owner_required");

 uintptr_t noteVT=0;if(!word(note,noteVT)||!word(noteVT+115*8,fn)||fn!=(uintptr_t)h+0x1b72840)return fail("one_shot_empty_Note_extra_chain_profile_required");

 stream=((BridgeUnknown*(*)())(h+0x45e40f0))();

 if(!stream||!role((uintptr_t)stream,0x65a32b8)||!role((uintptr_t)stream+0x10,0x65a33b0))return fail("one_shot_detached_FMemoryStream_factory_identity_failed");

 void*io=(void*)((uintptr_t)stream+0x10);using Write=int64_t(*)(void*,const void*,int64_t);using Seek=int64_t(*)(void*,int64_t,int);

 if(slot<Write>((BridgeUnknown*)io,2)(io,noteExpressionFactoryPanBinary,sizeof(noteExpressionFactoryPanBinary))!=(int64_t)sizeof(noteExpressionFactoryPanBinary)||slot<Seek>((BridgeUnknown*)io,3)(io,0,0)!=0)return fail("one_shot_official_bin_stream_write_or_seek_failed");

 // Original2c9f590 consumes the wrapper's owned stream reference and nulls it.

 ((void*(*)(void**,void**))(h+0x2c9f590))((void**)&preset,(void**)&stream);

 if(stream||!preset||!role((uintptr_t)preset,0x61887f0)||!role((uintptr_t)preset-0x10,0x6188720))return fail("one_shot_detached_native_preset_parse_failed");

 uintptr_t actions=0,data=0,action=0,actionOwner=0,v1=0,v2=0,map=0;int count=0,function=0,index=-1;uint32_t parameter=0;

 if(!word((uintptr_t)preset+0x160,actions)||!read(actions+0x1c,&count,4)||count!=1||!word(actions+0x20,data)||!word(data,action)||!role(action,0x61852f8)||!word(action+0x10,actionOwner)||actionOwner!=(uintptr_t)preset-0x10||!read(action+0x20,&function,4)||function!=357||!word(action+0x28,v1)||!role(v1,0x6193a20)||!read(v1+0x40,&index,4)||index!=4||!word(v1+0x50,map)||map!=(uintptr_t)h+0x6187d60||!word(action+0x30,v2)||!role(v2,0x61857a0)||!read(v2+0x40,&parameter,4)||parameter!=1)return fail("one_shot_exact_official_Pan_action_not_matched");

 using AggregateCtor=void*(*)(void*,void*,void*,bool);((AggregateCtor)(h+0x31803b0))(aggregate,project,nullptr,false);aggregateMade=true;

 using Prepare=bool(*)(void*,void*,void*,void*,void*,void*);

 if(!slot<Prepare>(preset,3)(preset,aggregate,(void*)owner,cp,nullptr,nullptr))return fail("one_shot_native_detached_action_context_prepare_failed");

 uintptr_t boundAggregate=0,boundContext=0,boundData=0;

 if(!word((uintptr_t)preset+0x170,boundAggregate)||boundAggregate!=(uintptr_t)aggregate||!word((uintptr_t)preset+0x1b0,boundContext)||boundContext!=(uintptr_t)cp||!word((uintptr_t)preset+0x1b8,boundData)||boundData!=owner)return fail("one_shot_detached_action_context_binding_changed");

 ((void*(*)(void*,void*))(h+0x2c9b250))(adapter,(void*)note);adapterMade=true;

 if(((int(*)(void*,void*,void*))(h+0x2c8f8a0))((void*)action,adapter,(void*)((uintptr_t)preset+0x178))!=1)return fail("one_shot_original_action_return_unexpected");

 uintptr_t macro=0;if(!word((uintptr_t)aggregate+0x10,macro))return fail("one_shot_original_action_macro_unreadable");

 auto plan=note_expression_fixture_plan::decode(read,(uintptr_t)h,macro,note,owner);if(!plan.complete)return fail(plan.error);

 if(!word(note+0x90,contents)||contents||!midiNoteTimeEditModeZero(edit,h))return fail("one_shot_existing_Note_changed_before_queue");

 // Both lists use ownership policy1. Give the proven edit aggregate one owned reference;

 // the detached aggregate retains its original reference until its normal destructor.

 ((BridgeUnknown*)macro)->addRef();((void(*)(void*,void*))(h+0x3183740))(ep,(void*)macro);

 if(evidence)*evidence=plan;out.commands=3;out.targets=1;out.error=nullptr;clean();return out;

}

