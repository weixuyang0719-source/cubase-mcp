#pragma once
#include "automation_point_transaction_core.hpp"
#include <memory>
// Next returns 0 only for the native iterator's End, 1 for an owned generic
// event reference, -1 for a failed read. IDs are generic-event identities;
// equal times and equal values are legal and never used as cycle detection.
template<class Point,class Next,class Read,class Validate,class Release>
static bool apxCollectRows(std::vector<ApxRow>&rows,std::vector<Point*>*held,Next next,Read read,Validate validate,Release release,const char**why){
 struct Refs{std::vector<Point*>points;Release&release;~Refs(){for(auto*p:points)release(p);}} refs{{},release};
 auto fail=[&](const char*error){if(why)*why=error;return false;};
 rows.clear();
 try{
  std::unordered_set<uintptr_t>ids;
  for(;;){
   Point*point=nullptr;
   // Guard even a failed query that returned a non-null owned pointer.
   struct Current{Point*&point;Release&release;~Current(){if(point)release(point);}}current{point,release};
   int state=next(point);
   if(state==0)break;
   if(state!=1||!point)return fail("point_generic_role_unavailable");
   ApxRow row;
   if(!read(point,row))return fail("point_payload_unsupported");
   if(!row.id||!ids.insert(row.id).second)return fail("point_duplicate_identity_or_iterator_cycle");
   if(!rows.empty()&&row.time<rows.back().time)return fail("point_order_unverified");
   if(!validate(row))return fail("point_value_domain_unsupported");
   rows.push_back(row);
   if(held){refs.points.push_back(point);point=nullptr;}
  }
  // Commit references only after all allocations succeeded. Existing caller
  // references survive failure; local references are released by the guard.
  if(held){if(refs.points.size()>held->max_size()-held->size())return fail("point_frame_resource_exhausted");held->reserve(held->size()+refs.points.size());held->insert(held->end(),refs.points.begin(),refs.points.end());refs.points.clear();}
  if(why)*why=nullptr;return true;
 }catch(const std::bad_alloc&){return fail("point_frame_resource_exhausted");}
 catch(const std::length_error&){return fail("point_frame_resource_exhausted");}
}
