#pragma once
// Full census projection: only explicitly identified terminal leaves may differ.
namespace ne_collection {
using Frame=note_expression_census::Frame;
using Point=note_expression_census::Point;
static int pointIndex(const Frame&f,uintptr_t id){int found=-1;for(size_t i=0;i<f.points.size();++i)if(f.points[i].id==id){if(found>=0)return -1;found=(int)i;}return found;}
static bool contains(const std::vector<uintptr_t>&v,uintptr_t id){return std::find(v.begin(),v.end(),id)!=v.end();}
static bool projected(const Frame&f,const std::vector<uintptr_t>&omit,Frame&out){
 if(!f.complete)return false;*out.part=*f.part;out.complete=f.complete;out.notes=f.notes;std::vector<int>map(f.points.size(),-1);
 for(size_t i=0;i<f.points.size();++i){auto&x=f.points[i];if(contains(omit,x.id)){if(x.kind!=3||!x.complete||x.contents)return false;for(auto&y:f.points)if(y.parent==(int)i)return false;continue;}map[i]=(int)out.points.size();out.points.push_back(x);}
 for(size_t i=0;i<f.points.size();++i)if(map[i]>=0){int p=f.points[i].parent;if(p>=0){if(p>=(int)map.size()||map[p]<0)return false;out.points[map[i]].parent=map[p];}}
 for(auto&n:out.notes){int oldFirst=n.first,oldEnd=n.first+n.count;n.first=0;n.count=0;for(int j=0;j<oldFirst;++j)if(map[j]>=0)++n.first;for(int j=oldFirst;j<oldEnd;++j)if(map[j]>=0)++n.count;}
 return true;
}
struct Added{Point expected;uintptr_t stream=0;};
static bool effect(const Frame&before,const Frame&after,uintptr_t note,uintptr_t stream,
                   uint32_t parameter,const std::vector<uintptr_t>&deleted,const std::vector<Added>&added){
 if(!before.complete||!after.complete||deleted.size()+added.size()==0||deleted.size()>32||added.size()>32)return false;
 int streamBefore=pointIndex(before,stream),streamAfter=pointIndex(after,stream);if(streamBefore<0||streamAfter<0||before.points[streamBefore].kind!=4||!before.points[streamBefore].contents)return false;
 bool owned=false;for(auto&n:before.notes)if(n.id==note&&streamBefore>=n.first&&streamBefore<n.first+n.count)owned=true;if(!owned)return false;
 std::vector<uintptr_t>newIds;
 for(auto id:deleted){int i=pointIndex(before,id);if(i<0||pointIndex(after,id)>=0||before.points[i].parent!=streamBefore||before.points[i].nativeParameter!=parameter||before.points[i].contents||std::count(deleted.begin(),deleted.end(),id)!=1)return false;}
 for(auto&a:added){auto id=a.expected.id;int i=pointIndex(after,id);if(!id||pointIndex(before,id)>=0||i<0||contains(newIds,id)||a.stream!=stream)return false;newIds.push_back(id);auto actual=after.points[i],expected=a.expected;
  if(actual.parent!=streamAfter||actual.kind!=3||actual.nativeParameter!=parameter||actual.contents||!actual.complete)return false;
  // Use the exact same comprehensive Point comparison as the production census.
  actual.parent=expected.parent=0;Frame x,y;*x.part=*before.part;*y.part=*before.part;x.complete=y.complete=true;x.points.push_back(actual);y.points.push_back(expected);
  if(!note_expression_census::same(x,y))return false;
 }
 Frame b,a;if(!projected(before,deleted,b)||!projected(after,newIds,a))return false;
 return note_expression_census::same(b,a);
}
}
