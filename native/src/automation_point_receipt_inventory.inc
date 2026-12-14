// Include after writer, before lifecycle/pending/owner-recovery inventories.
static bool automationPointReceiptPendingV11(){auto&r=apxReceipt;return r.valid||r.unowned||r.undone||r.entry||r.prior||r.project;}
static uint64_t automationPointReceiptRevisionV11(){
 auto&r=apxReceipt;uint64_t hash=1469598103934665603ull;
 auto bytes=[&](const void*p,size_t n){auto b=(const unsigned char*)p;for(size_t i=0;i<n;++i){hash^=b[i];hash*=1099511628211ull;}};
 bytes(&r.serial,sizeof(r.serial));bytes(&r.valid,sizeof(r.valid));bytes(&r.verified,sizeof(r.verified));bytes(&r.afterComplete,sizeof(r.afterComplete));bytes(&r.unowned,sizeof(r.unowned));bytes(&r.undone,sizeof(r.undone));
 for(auto pointer:{r.project,r.history,r.owner,r.entry,r.prior,r.collection,r.lane}){uintptr_t token=(uintptr_t)pointer;bytes(&token,sizeof(token));}
 for(auto frame:{&r.before,&r.after}){bytes(&frame->complete,sizeof(frame->complete));size_t count=frame->rows.size();bytes(&count,sizeof(count));for(auto&point:frame->rows){bytes(&point.id,sizeof(point.id));bytes(&point.time,sizeof(point.time));bytes(&point.value,sizeof(point.value));bytes(&point.flags,sizeof(point.flags));bytes(&point.propertyStore,sizeof(point.propertyStore));bytes(&point.shape,sizeof(point.shape));bytes(&point.shapeVT,sizeof(point.shapeVT));bytes(&point.interpolatorVT,sizeof(point.interpolatorVT));bytes(point.xyw,sizeof(point.xyw));}}
 return hash;
}
