#pragma once
// Deterministic storage input order, not a quantization or delivery claim.
namespace ne_parameter_time_policy {
static bool follows(unsigned p,double t,unsigned previousParameter,double previousTime){
 return t>previousTime||(t==previousTime&&p>previousParameter);
}
template<class Rows>static bool distinctCanonical(const Rows&rows,unsigned p,double t){
 for(const auto&x:rows)if(x.nativeParameter==p&&x.native==t)return false;
 return true;
}
}
