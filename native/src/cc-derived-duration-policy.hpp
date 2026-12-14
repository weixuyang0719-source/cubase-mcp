#pragma once
// MMidiController length is derived from the next native same-class/number
// event, or the native tail sentinel. This is NOT a stored musical length.
// Restrict the exception to the exact pinned original CC getter profile.
static bool ccDerivedDurationProfile(const unsigned char*h){
 if(!h||!midiControllerRawLayout(h))return false;
 struct Pin{size_t rva;const char*bytes;size_t size;};const Pin pins[]={
 {0x1baea30,::compat_pins::tokens.k149,60},
 {0x1bb4fe0,::compat_pins::tokens.k150,116},
 {0x3187b50,::compat_pins::tokens.k151,52},
 {0x31a9020,::compat_pins::tokens.k152,159},
 };
 for(auto&p:pins)if(!readableNative(h+p.rva,p.size)|| compat_pins::compare(h+p.rva,p.bytes,p.size))return false;
 struct Slot{size_t vt,offset,target;};const Slot slots[]={{0x5f3d078,0xe8,0x1baea30},{0x5f3d078,0x218,0x1bb4fe0},{0x5f3d448,22*8,0x31a9020},{0x61d4d78,0xf8,0x3187b50}};
 for(auto&s:slots){void*fn=nullptr;if(!nativePointerAt((void*)(h+s.vt),s.offset,&fn)||fn!=h+s.target)return false;}
 double sentinel=0;if(!readableNative(h+0x5f39578,8))return false;memcpy(&sentinel,h+0x5f39578,8);return sentinel==2147483647.0;
}
static bool ccSamePointRole(const MidiNoteRow&a,const MidiUnifiedEventExtra&x,const MidiNoteRow&b,const MidiUnifiedEventExtra&y){return a.isController&&b.isController&&!a.vtableMatchesNoteClass&&!b.vtableMatchesNoteClass&&x.kind==MidiUnifiedCC&&y.kind==MidiUnifiedCC;}
// Comparison-local only: never overwrite captured before/after facts.
template<class Frame> static bool ccNormalizeDerivedDurationProjection(const Frame&reference,Frame&projection,bool pinned){
 if(!pinned)return true;
 for(int i=0;i<reference.read.count;++i){auto&r=reference.read.rows[i];if(!r.isController)continue;auto x=midiUnifiedExtra(reference,r.eventId);auto y=midiUnifiedExtra(projection,r.eventId);MidiNoteRow*row=const_cast<MidiNoteRow*>(midiNoteTimeRow(projection.read,r.eventId));if(!row||!x||!y||!ccSamePointRole(r,*x,*row,*y))return false;row->duration=r.duration;}
 return true;
}
