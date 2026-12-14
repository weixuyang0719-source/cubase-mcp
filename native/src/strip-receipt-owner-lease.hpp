#pragma once
#include <memory>
// Own only a formally queried standard identity acquired before native mutation.
// The saved raw token is never upgraded by looking it up later.
struct StripReceiptOwnerLease{
 std::shared_ptr<BridgeUnknown> identity;uint64_t serial=0;
 static uint64_t nextSerial(){static uint64_t value=0;return ++value;}
 bool acquire(BridgeUnknown*expected){
  if(identity||!expected)return false;
  BridgeUnknown*owned=pluginStandardIdentity(expected);
  if(!owned)return false;
  if(owned!=expected){owned->release();return false;}
  identity=std::shared_ptr<BridgeUnknown>(owned,[](BridgeUnknown*p){p->release();});serial=nextSerial();return true;
 }
 BridgeUnknown*get()const{return identity.get();}
 void reset(){identity.reset();serial=0;}
};

#ifndef STRIP_RECEIPT_ACQUIRE
#define STRIP_RECEIPT_ACQUIRE stripStandardAcquire
#endif

#ifndef STRIP_RECEIPT_SAME
#define STRIP_RECEIPT_SAME stripStandardSame
#endif

#ifndef STRIP_RECEIPT_SNAPSHOT
#define STRIP_RECEIPT_SNAPSHOT stripStandardSnapshot
#endif

#ifndef STRIP_RECEIPT_STANDARD_GESTURE
#define STRIP_RECEIPT_STANDARD_GESTURE stripStandardGesture
#endif

#ifndef STRIP_RECEIPT_STANDARD_RESTORE
#define STRIP_RECEIPT_STANDARD_RESTORE stripStandardRestoreBaseline
#endif

#ifndef STRIP_RECEIPT_EQ_PROFILE
#define STRIP_RECEIPT_EQ_PROFILE stripEqAliasProfile
#endif

#ifndef STRIP_RECEIPT_EQ_GESTURE
#define STRIP_RECEIPT_EQ_GESTURE stripEqAliasGesture
#endif

#ifndef STRIP_RECEIPT_EQ_RESTORE
#define STRIP_RECEIPT_EQ_RESTORE stripEqAliasRestoreBaseline
#endif

#ifndef STRIP_RECEIPT_CAPTURE
#define STRIP_RECEIPT_CAPTURE captureStripMenuOwner
#endif

#ifndef STRIP_RECEIPT_PARENT
#define STRIP_RECEIPT_PARENT stripModuleParent
#endif

#ifndef STRIP_RECEIPT_QUERY
#define STRIP_RECEIPT_QUERY queryStripModuleOptions
#endif
