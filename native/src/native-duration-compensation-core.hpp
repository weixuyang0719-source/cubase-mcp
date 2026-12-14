#pragma once
#include <cmath>
struct NativeDurationCompensation{bool available=false;double nativeLength=0,stagingSeconds=0;const char*error="not_computed";};
using DurationScalarMap=double(*)(void*,double);
static NativeDurationCompensation computeNativeDurationCompensation(void*map,DurationScalarMap toScalar,double beforeNative,double desiredStartNative,double desiredEndNative){NativeDurationCompensation r;if(!map||!toScalar||!std::isfinite(beforeNative)||!std::isfinite(desiredStartNative)||!std::isfinite(desiredEndNative)||desiredEndNative<=desiredStartNative){r.error="invalid_native_endpoints";return r;}r.nativeLength=desiredEndNative-desiredStartNative;r.stagingSeconds=toScalar(map,beforeNative+r.nativeLength)-toScalar(map,beforeNative);if(!std::isfinite(r.stagingSeconds)||r.stagingSeconds<=0){r.error="invalid_before_anchor_duration";return r;}r.available=true;r.error=nullptr;return r;}
