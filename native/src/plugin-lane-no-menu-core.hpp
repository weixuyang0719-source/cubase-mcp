#pragma once
#include <cstdint>
namespace plugin_lane_no_menu {
// Backend deliberately supplies the existing qualified resolver and fixture receipt.
// There is no generic collection/key discovery or unqualified public create flag.
struct Result {bool admitted=false,createCalled=false,typedEmptyLaneVerified=false,fixtureReceiptPreserved=false,historyChanged=false,recoveryRequired=false;uintptr_t lane=0;const char*error=nullptr;};
template<class Backend> Result createForOwnedFixture(Backend&b){Result r;
 if(!b.ownedFixture()){r.error="exact_original_owned_insert_fixture_required";return r;}
 if(!b.prepare()){r.error="complete_stable_SDK_owner_relative_collection_required";return r;}
 if(!b.missing()){r.error="qualified_missing_lane_required_no_create";return r;}
 if(!b.commitGuard()){r.error="fixture_parameter_or_collection_changed_no_create";return r;}
 r.admitted=true;r.createCalled=true;b.createOnce();
 r.lane=b.newLane();r.typedEmptyLaneVerified=r.lane&&b.verifyNewEmptyTypedLane();
 r.fixtureReceiptPreserved=b.ownedFixture();r.historyChanged=b.historyChanged();
 // Even a fully verified newly-created lane remains owned by the existing fixture.
 // This first pilot makes NO native Undo promise or automatic compensation.
 r.recoveryRequired=true;
 if(!r.typedEmptyLaneVerified)r.error="lane_creation_effect_unverified_keep_original_fixture_receipt";
 else if(!r.fixtureReceiptPreserved)r.error="original_owned_fixture_receipt_changed_after_create";
 else if(!b.protectedState())r.error="protected_state_changed_keep_original_fixture_receipt";
 return r;
}
}
