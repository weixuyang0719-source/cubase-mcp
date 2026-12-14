#pragma once
// Payload values and iterator order may change between Set and Restore. Generic
// event identities and exact interface classes may not. Both snapshots are
// fresh Part censuses; primary references are retained separately by Session.
template<class Census>static bool formalSelectionSameMemberIdentities(const Census&oldRows,const Census&fresh){
 if(oldRows.count!=fresh.count)return false;
 for(int i=0;i<fresh.count;++i){unsigned matches=0;for(int j=0;j<oldRows.count;++j)if(fresh.rows[i].eventId==oldRows.rows[j].eventId&&fresh.rows[i].vtableRaw==oldRows.rows[j].vtableRaw)++matches;if(matches!=1)return false;for(int j=0;j<i;++j)if(fresh.rows[i].eventId==fresh.rows[j].eventId)return false;}return true;
}
