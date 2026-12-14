#pragma once
#include <cstdint>
#include <cstring>
namespace family_undo_order {
inline uint64_t bits(double x){uint64_t u;memcpy(&u,&x,8);return u;}
struct Assessment{bool available=false,rawOrderChanged=false,sameOnsetPermutation=false,fieldsByIdExact=false;const char*error="not_assessed";};
// Compare a scratch expected frame; never mutate the captured before/current frames.
// Adapters reuse the exact existing NormalLeftFrame comparator, without duration projection.
template<class Frame,class Reorder,class Equal>Assessment assess(const Frame&before,const Frame&current,Frame&scratch,Reorder reorder,Equal equal){Assessment a;auto&b=before.part;auto&c=current.part;int n=b.all.read.count;if(n<1||n!=c.all.read.count||!b.all.complete||!c.all.complete){a.error="complete_same_event_count_required";return a;}a.available=true;
 for(int i=0;i<n;++i){auto id=c.all.read.rows[i].eventId;int old=-1;for(int j=0;j<n;++j)if(b.all.read.rows[j].eventId==id){if(old>=0){a.error="duplicate_before_ID";return a;}old=j;}if(old<0){a.error="event_ID_set_changed";return a;}for(int j=0;j<i;++j)if(c.all.read.rows[j].eventId==id){a.error="duplicate_current_ID";return a;}
  if(bits(b.childNativeStart[old])!=bits(c.childNativeStart[i])||bits(b.childNativeLength[old])!=bits(c.childNativeLength[i])){a.error="stored_native_start_or_length_bits_changed";return a;}
  if(old!=i){a.rawOrderChanged=true;if(bits(b.childNativeStart[i])!=bits(b.childNativeStart[old])){a.error="permutation_crosses_native_onset_bucket";return a;}}
 }
 a.sameOnsetPermutation=true;scratch=before;if(!reorder(scratch,current)){a.error="scratch_reorder_failed";return a;}a.fieldsByIdExact=equal(scratch,current);a.error=a.fieldsByIdExact?nullptr:"complete_NormalLeftFrame_fields_by_ID_differ";return a;
}
}
