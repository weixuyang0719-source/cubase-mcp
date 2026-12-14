#pragma once
// Original Audio GetDuration -> context +f8 -> duration conversion provider ->
// Audio +230 (GetSource) -> Source +100 (descriptor). No Note role relaxation.
namespace audio_effective_duration {
struct RateBinding {
 uintptr_t owner=0,provider=0,providerVtable=0,providerRateFn=0;
 bool operator==(const RateBinding&other)const{
  return owner==other.owner&&provider==other.provider&&providerVtable==other.providerVtable&&providerRateFn==other.providerRateFn;
 }
};
struct Result:EffectiveDurationDescriptor {
 float sampleRate=0;uintptr_t sourceVtable=0,rateFn=0;
 bool formalDescriptorGetterCalled=false,queryCacheMayChange=false,descriptorObserved=false;
 RateBinding independentRate;
};
template<class Read,class Rate,class Query>static Result acquire(Read read,Rate rate,Query query,uintptr_t pc,uintptr_t audio,uintptr_t source,uintptr_t h,size_t image){
 Result r;auto fail=[&](const char*e){r.error=e;return r;};auto ptr=[&](uintptr_t a,uintptr_t&v){return read(a,&v,8);};auto inImage=[&](uintptr_t x,size_t n){return x>=h&&x-h<=image&&n<=image-(x-h);};
 uintptr_t cv=0,av=0,owner=0,ov=0,fn=0,sourceNow=0,pv=0,ownerFn=0,providerFn=0;
 if(!ptr(pc,cv)||cv!=h+0x61d4d78||!ptr(audio,av)||av!=h+0x5f968e8||!ptr(audio+0x48,sourceNow)||!source||sourceNow!=source)return fail("Audio_context_primary_source_identity_mismatch");
 if(!ptr(cv+0xf8,fn)||fn!=h+0x3187b50||!ptr(av+0x230,fn)||fn!=h+0x1e291d0)return fail("Audio_formal_duration_GetSource_role_mismatch");
 if(!ptr(pc+0x28,owner)||!owner||!ptr(owner,ov)||!inImage(ov,0x2b0)||!ptr(ov+0x2a8,ownerFn))return fail("Audio_formal_duration_owner_provider_unassessed");
 // Exact derived provider roles. MAudioTrack provider delegates to the base
 // GetSource descriptor path when the already-verified Audio source is nonnull.
 if(ov==h+0x5fa2448&&ownerFn==h+0x1e83ea0){r.provider=h+0x76fc258;pv=h+0x5f85e28;providerFn=h+0x1e505c0;}
 else if(ov==h+0x5f968e8&&ownerFn==h+0x1e28d90){r.provider=h+0x76fa3e0;pv=h+0x5f964f8;providerFn=h+0x31969b0;}
 else if(ov==h+0x5f3f960&&ownerFn==h+0x1bc0420){r.provider=h+0x76ec7b0;pv=h+0x5f3f6e0;providerFn=h+0x31969b0;}
 else return fail("Audio_formal_duration_owner_provider_unassessed");
 uintptr_t observedProviderVT=0;
 if(!ptr(r.provider,observedProviderVT)||observedProviderVT!=pv||!ptr(pv+0x20,fn)||fn!=providerFn)return fail("Audio_formal_duration_provider_role_mismatch");
 r.associated=source;
 if(!ptr(source,r.sourceVtable)||!inImage(r.sourceVtable,0x228)||!ptr(r.sourceVtable+0x100,r.getter)||!inImage(r.getter,8)||!ptr(r.sourceVtable+0x220,r.rateFn)||!inImage(r.rateFn,1))return fail("Audio_source_descriptor_and_samplerate_roles_unavailable");
 r.associatedVtable=r.sourceVtable;
 unsigned char b[8]{};if(!read(r.getter,b,8))return fail("Audio_source_descriptor_getter_unreadable");int32_t offset=0;bool load=false;const bool formal=r.sourceVtable==h+0x5f97c08&&r.getter==h+0x1e36820&&r.rateFn==h+0x1e3d280;
 // The pinned descriptor getter follows the effective-rate owner at +30h
 // before consulting the clip file-rate provider at +1a8h. It uses the
 // original 31bf4c0 double getter, including its default if +128h is unset.
 // Read both branch identities around that existing descriptor query.
 auto readIndependentRate=[&](){
  RateBinding binding;
  if(!formal||!ptr(source+0x30,binding.owner)||!binding.owner||
     binding.owner>UINTPTR_MAX-0x128||!ptr(binding.owner+0x128,binding.provider))return RateBinding{};
  if(binding.provider&&(!ptr(binding.provider,binding.providerVtable)||!inImage(binding.providerVtable,8)||
      !ptr(binding.providerVtable,binding.providerRateFn)||!inImage(binding.providerRateFn,1)))return RateBinding{};
  return binding;
 };
 const auto effectiveRate=readIndependentRate();
 if(formal){r.formalDescriptorGetterCalled=true;r.queryCacheMayChange=true;if(!query(source,r.getter,r.pointer)||r.pointer!=source+0x38)return fail("Audio_formal_Source_descriptor_query_pointer_unverified");offset=0x38;}
 else if(b[0]==0x48&&(b[1]==0x8d||b[1]==0x8b)&&b[2]==0x81&&b[7]==0xc3){memcpy(&offset,b+3,4);load=b[1]==0x8b;}
 else if(b[0]==0x48&&(b[1]==0x8d||b[1]==0x8b)&&b[2]==0x41&&b[4]==0xc3){offset=(int8_t)b[3];load=b[1]==0x8b;}
 else return fail("Audio_source_descriptor_getter_not_literal_side_effect_free");
 if(offset<0||offset>0x10000)return fail("Audio_source_descriptor_offset_unassessed");if(!formal)r.pointer=source+(uintptr_t)offset;if(load&&!ptr(r.pointer,r.pointer))return fail("Audio_source_descriptor_pointer_unreadable");
 if(!r.pointer||!read(r.pointer,&r.descriptor,sizeof(r.descriptor)))return fail("Audio_source_effective_descriptor_unreadable");
 r.descriptorObserved=true;
 TimeRawDescriptor parentDescriptor{},parentOrigin{};bool dynamic=false;
 if(r.descriptor.kind==0){uintptr_t tempoVT=0,map=0,signatureVT=0;dynamic=formal&&r.descriptor.payload8&&r.descriptor.payload16&&read(pc+0x58,&parentDescriptor,24)&&read(pc+0x88,&parentOrigin,24)&&parentDescriptor.kind==0&&parentOrigin.kind==0&&r.descriptor.payload8==parentDescriptor.payload8&&r.descriptor.payload16==parentDescriptor.payload16&&r.descriptor.payload8==parentOrigin.payload8&&r.descriptor.payload16==parentOrigin.payload16&&ptr(r.descriptor.payload8,tempoVT)&&tempoVT==h+0x61dd1d0&&ptr(tempoVT+0x30,map)&&map==h+0x31dc850&&ptr(r.descriptor.payload16,signatureVT)&&signatureVT==h+0x61db2a0;if(!dynamic)return fail("Audio_dynamic_source_parent_descriptor_identity_unqualified");}
 else if(r.descriptor.kind!=10)return fail("Audio_source_duration_descriptor_kind_unsupported");
 if(!rate(source,r.rateFn,r.sampleRate)||!std::isfinite(r.sampleRate)||r.sampleRate<=0)return fail("Audio_formal_float_samplerate_unavailable");
 double scale=0;memcpy(&scale,&r.descriptor.payload8,8);
 const bool separateRates=!dynamic&&scale!=1.0/(double)r.sampleRate;
 if(separateRates&&(!effectiveRate.owner||!std::isfinite(scale)||scale<=0||!std::isfinite(1.0/scale)))
  return fail("Audio_formal_source_descriptor_samplerate_disagree");
 if(separateRates&&!(effectiveRate==readIndependentRate()))return fail("Audio_formal_effective_rate_provider_changed");
 uintptr_t v=0,ownerAgain=0;TimeRawDescriptor again{};float rateAgain=0;unsigned char codeAgain[8]{};uintptr_t pointerAgain=source+(uintptr_t)offset;
 if(formal&&(!query(source,r.getter,pointerAgain)||pointerAgain!=r.pointer))return fail("Audio_formal_Source_descriptor_query_pointer_changed");
 if((load&&!ptr(pointerAgain,pointerAgain))||pointerAgain!=r.pointer||!read(r.getter,codeAgain,8)|| compat_pins::compare(b,codeAgain,8))return fail("Audio_duration_source_descriptor_getter_or_pointer_changed");
 if(!ptr(pc,v)||v!=cv||!ptr(pc+0x28,ownerAgain)||ownerAgain!=owner||!ptr(owner,v)||v!=ov||!ptr(ov+0x2a8,v)||v!=ownerFn||!ptr(r.provider,v)||v!=pv||!ptr(pv+0x20,v)||v!=providerFn||!ptr(audio,v)||v!=av||!ptr(audio+0x48,v)||v!=source||!ptr(source,v)||v!=r.sourceVtable||!ptr(v+0x100,v)||v!=r.getter||!ptr(r.sourceVtable+0x220,v)||v!=r.rateFn||!read(r.pointer,&again,sizeof(again))|| compat_pins::compare(&again,&r.descriptor,sizeof(again))||!rate(source,r.rateFn,rateAgain)|| compat_pins::compare(&rateAgain,&r.sampleRate,sizeof(rateAgain)))return fail("Audio_duration_source_roles_descriptor_or_rate_changed");
 if(dynamic){TimeRawDescriptor a{},b{};if(!read(pc+0x58,&a,24)||!read(pc+0x88,&b,24)|| compat_pins::compare(&a,&parentDescriptor,24)|| compat_pins::compare(&b,&parentOrigin,24))return fail("Audio_dynamic_source_parent_descriptor_changed");}
 if(separateRates){
  if(!(effectiveRate==readIndependentRate()))return fail("Audio_formal_effective_rate_provider_changed");
  r.independentRate=effectiveRate;
 }
 r.available=true;r.error=nullptr;return r;
}
template<class Read,class Rate>static Result acquire(Read read,Rate rate,uintptr_t pc,uintptr_t audio,uintptr_t source,uintptr_t h,size_t image){return acquire(read,rate,[](uintptr_t,uintptr_t,uintptr_t&){return false;},pc,audio,source,h,image);}

}
