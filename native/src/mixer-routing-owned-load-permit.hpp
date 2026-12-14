#pragma once
#include <cstring>
#include <functional>
#include <utility>
namespace mixer_routing_provider {
// Explicit stack capability only. The sidechain caller must independently join
// its retained receiver snapshot to this exact original load receipt first.
// No ambient/global permit: generic/reentrant routing calls keep nullptr.
class ScopedOwnedPluginReceiptPermit {
 const PluginReceipt*entry_=nullptr;PluginReceipt captured_{};
 unsigned long pid_=0,thread_=0;unsigned long long epoch_=0;bool receiverOnly_=false;std::function<bool()>receiverCurrent_;
public:
 explicit ScopedOwnedPluginReceiptPermit(const PluginReceipt*entry,std::function<bool()>receiverCurrent):receiverCurrent_(std::move(receiverCurrent)){
  for(const auto&r:pluginReceipts)if(&r==entry){entry_=&r;captured_=r;break;}
  pid_=GetCurrentProcessId();thread_=GetCurrentThreadId();epoch_=controlEpoch;receiverOnly_=entry==nullptr;
 }
 ScopedOwnedPluginReceiptPermit(const ScopedOwnedPluginReceiptPermit&)=delete;
 ScopedOwnedPluginReceiptPermit&operator=(const ScopedOwnedPluginReceiptPermit&)=delete;
 bool recordCurrent()const{
  if(receiverOnly_)return pid_==GetCurrentProcessId()&&thread_==GetCurrentThreadId()&&epoch_==controlEpoch;
  if(!entry_||pid_!=GetCurrentProcessId()||thread_!=GetCurrentThreadId()||!captured_.number||captured_.epoch!=controlEpoch||!captured_.project||!captured_.channel||!captured_.instance||captured_.index<0||captured_.index>15)return false;
  bool member=false;for(const auto&r:pluginReceipts)if(&r==entry_)member=true;
  if(!member)return false;const auto&r=*entry_;
  return captured_.loadVerifiedAndJournalCommitted&&r.loadVerifiedAndJournalCommitted&&r.number==captured_.number&&r.epoch==captured_.epoch&&r.project==captured_.project&&r.channel==captured_.channel&&r.instance==captured_.instance&&r.index==captured_.index&&! compat_pins::compare(&r.cid,&captured_.cid,sizeof(r.cid));
 }
 bool current()const{return recordCurrent()&&(receiverOnly_||pluginSameProject(captured_.project))&&receiverCurrent_&&receiverCurrent_();}
 bool allows()const{
  if(!current())return false;auto p=collectNativeEditPending(NativeEditConflictDomain::MixerRouting);
  return recordCurrent()&&!p.any();
 }
};
static bool pendingAllowed(const ScopedOwnedPluginReceiptPermit*permit=nullptr){
 return permit?permit->allows():!collectNativeEditPending(NativeEditConflictDomain::MixerRouting).any();
}
}
