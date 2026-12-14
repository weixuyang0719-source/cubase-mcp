#pragma once
// The same stage sequence is consumed by the native adapter and offline backend.
template<class Backend>bool runDeleteOrderStage(Backend&b){if(!b.removeWhole())return false;for(int i=0;i<b.size();++i)if(!b.target(i)&&!b.addSurvivor(i))return false;return true;}
