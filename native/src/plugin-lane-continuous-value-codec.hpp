#pragma once
#include <cmath>
#include <cfloat>
#include <cstdint>
// Read-only codec adapter. Caller retains the qualified controller/unit/descriptor
// and must use the existing exact SDK-ID/native key/relative owner resolver.
struct PluginLaneValueCodec {uintptr_t nativeParameterCanonical=0,descriptorCanonical=0;uint32_t descriptorKey=0;bool sourceVerified=false,descriptorOwnerKeyJoined=false,rangeObserved=false,currentValueCrossjoin=false;float minimum=0,maximum=0,nativeCurrent=0,normalizedCurrent=0;double sdkCurrent=0;int32_t stepCount=-1;const char*error="unobserved";bool complete()const{return sourceVerified&&descriptorOwnerKeyJoined&&rangeObserved&&currentValueCrossjoin&&!error;}};
// Build 53 (stepped parameters, DeepSeek blind round on 52.1): the codec was limited to a native range of exactly
// 0..32767 and refused every other range (switch / choice parameters answered
// continuous_native_parameter_range_not_observed_0_32767 after the lane existed). The pinned source getter (p0 below,
// 0x4583980) is linear for ANY range: normalized = (native - min) / (max - min) in binary32, and the pinned setter
// (p1, 0x45839b0) is native = normalized * (max - min) + min. The codec now accepts any finite measured range with
// min < max and keeps that exact binary32 arithmetic; the 0..32767 continuous case computes bit-identically as before.
static bool pluginLaneRangeUsable(float minimum,float maximum){return std::isfinite(minimum)&&std::isfinite(maximum)&&minimum<maximum&&std::isfinite(maximum-minimum);}
static bool pluginLaneContinuousEncode(float minimum,float maximum,double normalized,float&native,float&normalizedRoundtrip){
 if(!std::isfinite(normalized)||normalized<0||normalized>1||!pluginLaneRangeUsable(minimum,maximum))return false;
 // The source boundary is binary32 multiply/add. Never call primary.slot34: it
 // tailcalls the actual parameter setter and would change state during preview.
 volatile float n=(float)normalized;volatile float span=maximum-minimum;volatile float product=n*span;native=product+minimum;normalizedRoundtrip=(native-minimum)/span;return std::isfinite(native)&&native>=minimum&&native<=maximum&&std::isfinite(normalizedRoundtrip);
}
static bool pluginLaneContinuousDecode(float minimum,float maximum,float native,float&normalized){if(!pluginLaneRangeUsable(minimum,maximum)||!std::isfinite(native)||native<minimum||native>maximum)return false;volatile float span=maximum-minimum;normalized=(native-minimum)/span;return std::isfinite(normalized)&&normalized>=0&&normalized<=1;}
// Build 53: stepped (switch / N-choice) parameters. VST 3 discrete convention: step k of stepCount N has normalized k/N;
// a normalized n selects step min(N, floor(n * (N + 1))). The native point value is the linear codec of k/N; read-back
// recovers k from the stored native value (nearest step; the value must lie within 1/(4N) of that step).
static int pluginLaneStepOfNormalized(double normalized,int32_t steps){if(steps<=0||!std::isfinite(normalized)||normalized<0||normalized>1)return -1;double k=std::floor(normalized*(double(steps)+1.0));if(k>steps)k=steps;return int(k);}
static bool pluginLaneStepEncode(float minimum,float maximum,int32_t steps,int index,float&native,double&normalized){
 if(steps<=0||index<0||index>steps)return false;normalized=double(index)/double(steps);float roundtrip=0;
 if(!pluginLaneContinuousEncode(minimum,maximum,normalized,native,roundtrip))return false;
 const double back=double(roundtrip)*double(steps);return std::fabs(back-double(index))<=0.25;
}
static bool pluginLaneStepDecode(float minimum,float maximum,int32_t steps,float native,int&index){
 float n=0;if(steps<=0||!pluginLaneContinuousDecode(minimum,maximum,native,n))return false;const double x=double(n)*double(steps);const double k=std::floor(x+0.5);
 if(std::fabs(x-k)>0.25||k<0||k>steps)return false;index=int(k);return true;
}
static bool pluginLaneContinuousCodecProfile(uintptr_t base){
 static constexpr const auto& p0 = ::compat_pins::tokens.k1000;if(!readableNative((void*)(base+0x4583980),sizeof(p0))|| compat_pins::compare((void*)(base+0x4583980),p0,sizeof(p0)))return false;
 static constexpr const auto& p1 = ::compat_pins::tokens.k1001;if(!readableNative((void*)(base+0x45839b0),sizeof(p1))|| compat_pins::compare((void*)(base+0x45839b0),p1,sizeof(p1)))return false;
 static constexpr const auto& p2 = ::compat_pins::tokens.k692;if(!readableNative((void*)(base+0x1aa9f20),sizeof(p2))|| compat_pins::compare((void*)(base+0x1aa9f20),p2,sizeof(p2)))return false;
 static constexpr const auto& p3 = ::compat_pins::tokens.k693;if(!readableNative((void*)(base+0x1aa9f10),sizeof(p3))|| compat_pins::compare((void*)(base+0x1aa9f10),p3,sizeof(p3)))return false;
 static constexpr const auto& p4 = ::compat_pins::tokens.k1002;if(!readableNative((void*)(base+0x4583210),sizeof(p4))|| compat_pins::compare((void*)(base+0x4583210),p4,sizeof(p4)))return false;
 static constexpr const auto& p5 = ::compat_pins::tokens.k1003;if(!readableNative((void*)(base+0x2c5a63a),sizeof(p5))|| compat_pins::compare((void*)(base+0x2c5a63a),p5,sizeof(p5)))return false;
 static constexpr const auto& p6 = ::compat_pins::tokens.k1004;if(!readableNative((void*)(base+0x5ff9740),sizeof(p6))|| compat_pins::compare((void*)(base+0x5ff9740),p6,sizeof(p6)))return false;
 static constexpr const auto& p7 = ::compat_pins::tokens.k1005;if(!readableNative((void*)(base+0x5f238d0),sizeof(p7))|| compat_pins::compare((void*)(base+0x5f238d0),p7,sizeof(p7)))return false;
 static constexpr const auto& descriptorPin0 = ::compat_pins::tokens.k120;if(!readableNative((void*)(base+automation1530::descriptorKey),sizeof(descriptorPin0))|| compat_pins::compare((void*)(base+automation1530::descriptorKey),descriptorPin0,sizeof(descriptorPin0)))return false;
 static constexpr const auto& descriptorPin1 = ::compat_pins::tokens.k1006;if(!readableNative((void*)(base+0x2275c36),sizeof(descriptorPin1))|| compat_pins::compare((void*)(base+0x2275c36),descriptorPin1,sizeof(descriptorPin1)))return false;
 static constexpr const auto& descriptorPin2 = ::compat_pins::tokens.k1007;if(!readableNative((void*)(base+0x22757a0),sizeof(descriptorPin2))|| compat_pins::compare((void*)(base+0x22757a0),descriptorPin2,sizeof(descriptorPin2)))return false;
 return true;
}
static PluginLaneValueCodec pluginLaneCaptureContinuousCodec(void*node,BridgeUnknown*descriptor,const ControllerParameterInfo&info,double sdkCurrent,uintptr_t base,PluginOwnerCollectionScan&scan,const PluginOwnerKeyFields&fields,BridgeUnknown*lane){
 PluginLaneValueCodec out;out.stepCount=info.stepCount;out.sdkCurrent=sdkCurrent;auto fail=[&](const char*e){out.error=e;return out;};if(!node||!descriptor||!std::isfinite(sdkCurrent)||sdkCurrent<0||sdkCurrent>1)return fail("qualified_native_parameter_descriptor_and_SDK_value_required");
 uintptr_t primary=0,secondary=0;if(!stripOwnerRead((uintptr_t)node,&primary,8)||!stripOwnerRead((uintptr_t)node+0x10,&secondary,8)||primary!=base+0x617d5d0||secondary!=base+0x617d830)return fail("exact_plugin_native_parameter_class_required");
 auto view=(BridgeUnknown*)((uintptr_t)node+0x10);
 out.sourceVerified=pluginLaneContinuousCodecProfile(base)&&automationMethodRvaV2(view,24,base,automation1530::codecMin)&&automationMethodRvaV2(view,25,base,automation1530::codecMax)&&automationMethodRvaV2(view,28,base,automation1530::codecNormalized)&&automationMethodRvaV2(node,70,base,automation1530::codecNative)&&automationMethodRvaV2(node,34,base,automation1530::codecSetter);
 if(!out.sourceVerified)return fail("plugin_native_codec_method_profile_mismatch");
 uintptr_t descriptorVT=0,viewVT=0;auto descriptorView=(BridgeUnknown*)((uintptr_t)descriptor+0x18);
 if(!stripOwnerRead((uintptr_t)descriptor,&descriptorVT,8)||!stripOwnerRead((uintptr_t)descriptorView,&viewVT,8)||descriptorVT!=base+automation1530::descriptorPrimary||viewVT!=base+automation1530::descriptorView||!automationMethodRvaV2(descriptorView,3,base,automation1530::descriptorKey))return fail("exact_keyed_automation_property_descriptor_role_required");
 auto currentFields=pluginOwnerKeyFields(node,fields.owner,info.id,base);auto owner=pluginLaneCanonical((BridgeUnknown*)fields.owner);bool ownerSame=owner&&owner==scan.target;if(owner)owner->release();
 auto nodeIdentity=pluginLaneCanonical((BridgeUnknown*)node);out.nativeParameterCanonical=(uintptr_t)nodeIdentity;if(nodeIdentity)nodeIdentity->release();if(!out.nativeParameterCanonical)return fail("native_parameter_canonical_unavailable");out.descriptorCanonical=(uintptr_t)descriptor; auto key=slot<uint32_t(*)(void*)>(descriptorView,3)(descriptorView);out.descriptorKey=key;auto currentLane=pluginOwnerExistingLane(scan,(int)fields.key,base);bool typed=false;auto currentDescriptor=pluginOwnerLaneDescriptor(currentLane,typed);
 out.descriptorOwnerKeyJoined=pluginOwnerCollectionComplete(scan)&&pluginOwnerKeyFieldsSame(fields,currentFields)&&ownerSame&&key==fields.key&&currentLane==lane&&typed&&currentDescriptor==descriptor;
 if(currentDescriptor)currentDescriptor->release();if(currentLane)currentLane->release();if(!out.descriptorOwnerKeyJoined)return fail("lane_property_descriptor_key_relative_owner_or_parameter_join_failed");
 // Deploy 32: discrete parameters are no longer refused up front. The measured checks below (native range
 // 0..32767, native getter == source codec, native cache == SDK normalized) decide; a discrete domain that
 // differs fails there with the measured reason instead of an assumed one.
 using Get=float(*)(void*);out.minimum=slot<Get>(view,24)(view);out.maximum=slot<Get>(view,25)(view);out.nativeCurrent=slot<Get>(node,70)(node);out.normalizedCurrent=slot<Get>(view,28)(view);
 // Build 53: any finite linear range with min < max (stepped parameters included); the current value must lie in it.
 out.rangeObserved=pluginLaneRangeUsable(out.minimum,out.maximum)&&std::isfinite(out.nativeCurrent)&&out.nativeCurrent>=out.minimum&&out.nativeCurrent<=out.maximum;
 if(!out.rangeObserved)return fail("native_parameter_linear_range_not_observed");
 float decoded=0;if(!pluginLaneContinuousDecode(out.minimum,out.maximum,out.nativeCurrent,decoded)||decoded!=out.normalizedCurrent)return fail("native_parameter_normalized_getter_disagrees_with_source_codec");
 out.currentValueCrossjoin=std::isfinite(out.normalizedCurrent)&&fabs(double(out.normalizedCurrent)-sdkCurrent)<=8.0*FLT_EPSILON;
 if(!out.currentValueCrossjoin)return fail("native_parameter_cache_vs_SDK_normalized_value_not_joined");out.error=nullptr;return out;
}
