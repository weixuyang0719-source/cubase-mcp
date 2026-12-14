#pragma once
#include "folder-sidecar-pins.hpp"
#include "folder-data-sidecar-pins.hpp"
#include "folder-summary-core.hpp"
namespace folder_sidecar {
struct Identity {uintptr_t primaryVT=0,genericVT=0,children=0,getChildren=0,getSelected=0,setSelected=0,ownerModel=0,ownerUI=0,containerVT=0,countVT=0,head=0;uint32_t count=0;bool folderData=false,verified=false,empty=false,summaryRead=false;std::vector<folder_summary::Summary>summaries;};
inline bool same(const Identity&a,const Identity&b){return std::tie(a.primaryVT,a.genericVT,a.children,a.getChildren,a.getSelected,a.setSelected,a.ownerModel,a.ownerUI,a.containerVT,a.countVT,a.head,a.count,a.folderData,a.verified,a.empty,a.summaryRead,a.summaries)==std::tie(b.primaryVT,b.genericVT,b.children,b.getChildren,b.getSelected,b.setSelected,b.ownerModel,b.ownerUI,b.containerVT,b.countVT,b.head,b.count,b.folderData,b.verified,b.empty,b.summaryRead,b.summaries);}
template<class Read>Identity inspect(uintptr_t b,uintptr_t primary,uintptr_t generic,Read read){Identity i;auto ptr=[&](uintptr_t p,size_t off,uintptr_t&v){return p&&p<=UINTPTR_MAX-off&&read(p+off,&v,8);};
 if(!primary||primary>UINTPTR_MAX-0x20||generic!=primary+0x20||!folder_sidecar_pins::profile(read,b)||!ptr(primary,0,i.primaryVT)||!ptr(generic,0,i.genericVT))return i;
 bool base=i.primaryVT==b+0x5f40a78&&i.genericVT==b+0x5f40f38;
 i.folderData=i.primaryVT==b+0x61e4a78&&i.genericVT==b+0x61e4f38;
 if((!base&&!i.folderData)||!ptr(i.primaryVT,0x138,i.setSelected)||i.setSelected!=b+0x31e9fd0||!ptr(i.primaryVT,0x140,i.getSelected)||i.getSelected!=b+0x31a5bb0||!ptr(i.primaryVT,0x230,i.getChildren)||i.getChildren!=b+0x31eb980||!ptr(primary,0x58,i.children))return i;
 if(base){i.verified=true;i.empty=i.children==0;return i;}
 uintptr_t dispatch=0,getCount=0;
 if(!folder_data_sidecar_pins::profile(read,b)||!ptr(primary,0x1b0,i.ownerModel)||!ptr(i.ownerModel,0x38,i.ownerUI)||!ptr(i.children,0,i.containerVT)||i.containerVT!=b+0x61d79a0||!ptr(i.children,0x98,i.countVT)||i.countVT!=b+0x5f48e68||!ptr(i.containerVT,0xd8,dispatch)||dispatch!=b+0x31b8970||!ptr(i.countVT,0xd0,getCount)||getCount!=b+0x19b73d0||i.children>UINTPTR_MAX-0xa8||!read(i.children+0xa8,&i.count,4)||!ptr(i.children,0xb0,i.head))return i;
 i.verified=true;i.empty=i.count==0&&i.head==0;i.summaryRead=folder_summary::capture(read,b,primary,i.count,i.head,i.summaries);return i;
}
// Exact original Data/MTrackEvent property link is supplied by the existing
// Folder reader. Ownership additionally excludes every live tree and peer link.
template<class Tree,class Rows>void qualify(const Tree&tree,Rows&rows){for(auto&r:rows){if(!r.type)r.writable=false;r.ownedSidecar=false;if(!r.target||r.targetTrack||r.type||!r.sidecar.verified||(!r.sidecar.empty&&!(r.sidecar.folderData&&r.sidecar.summaryRead))||(r.sidecar.folderData&&r.sidecar.ownerUI!=r.folderPrimary))continue;bool safe=true;for(auto&n:tree.nodes)for(auto id:{n.id,n.selection.primary,n.type.primary})if(id&&(id==r.target||id==r.targetGeneric))safe=false;for(auto&other:rows)if(&other!=&r)for(auto id:{other.folder,other.folderPrimary,other.target,other.targetGeneric})if(id&&(id==r.target||id==r.targetGeneric))safe=false;if(safe&&r.sidecar.folderData&&!r.sidecar.empty){std::vector<size_t>stack;safe=folder_summary::joins(tree,rows,size_t(&r-&rows[0]),stack);}if(safe){r.ownedSidecar=true;r.writable=true;}}}
}
