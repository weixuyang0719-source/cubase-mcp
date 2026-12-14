#pragma once
template<class VerifyQueued,class Submit>
static bool ccEnvelopeSubmitOnce(bool staged,VerifyQueued verifyQueued,Submit submit){
 bool unchanged=verifyQueued();if(!staged||!unchanged)return false;submit();return true;
}
