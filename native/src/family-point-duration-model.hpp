#pragma once
#include <cmath>
namespace family_point_duration_model {
struct Observation{bool available=false;int next=-1;double nativeLength=0;};
template<class R>auto key(const R&r,int i,int)->decltype(r.key(i)){return r.key(i);}
template<class R>int key(const R&,int,long){return -1;}
template<class Rows>Observation derive(const Rows&rows,int at){Observation o;if(at<0||at>=rows.count()||rows.kind(at)<3||rows.kind(at)>7||!std::isfinite(rows.start(at)))return o;if(rows.kind(at)==6&&key(rows,at,0)<0)return o;o.nativeLength=2147483647.0;
 for(int i=at+1;i<rows.count();++i)if(rows.kind(i)==rows.kind(at)&&(rows.kind(at)!=6||key(rows,i,0)==key(rows,at,0))){if(!std::isfinite(rows.start(i)))return o;o.next=i;o.nativeLength=rows.start(i)-rows.start(at);break;}
 o.available=std::isfinite(o.nativeLength);return o;
}
}
