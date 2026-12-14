#pragma once
// Shared by the actual native operation and offline phase-order/failure tests.
// Queuing is private mode0 work; this function never Submits or compensates.
template<class Plan,class Ready,class Queue,class Precommit>
static bool sizingBatchPrepare(unsigned count,Plan plan,Ready ready,Queue queue,Precommit precommit){
 if(!count||count>8)return false;
 for(unsigned i=0;i<count;++i)if(!plan(i))return false;
 if(!ready())return false;
 for(unsigned i=0;i<count;++i)if(!queue(i))return false;
 return precommit();
}
