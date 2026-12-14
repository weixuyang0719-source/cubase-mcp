#pragma once
#include "formal-selection-binding.hpp"
struct FormalSelectionStoreLease {
 FormalMidiSelectionBinding binding{};void(*drop)(const FormalMidiSelectionBinding&)=nullptr;bool owned=false;
 FormalSelectionStoreLease()=default;FormalSelectionStoreLease(const FormalSelectionStoreLease&)=delete;FormalSelectionStoreLease&operator=(const FormalSelectionStoreLease&)=delete;
 ~FormalSelectionStoreLease(){clear();}
 bool acquire(const FormalMidiSelectionBinding&b,bool(*retain)(const FormalMidiSelectionBinding&),void(*release)(const FormalMidiSelectionBinding&)){clear();if(!b.ordinaryMidiEvents||!retain||!release||!retain(b))return false;binding=b;drop=release;owned=true;return true;}
 void clear(){bool held=owned;owned=false;auto release=drop;drop=nullptr;if(held)release(binding);binding={};}
};
