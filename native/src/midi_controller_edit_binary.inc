static bool midiControllerEditBinary(const unsigned char* host){
static constexpr const auto& action = ::compat_pins::tokens.k422;
void* actionPointer=nullptr;if(!nativePointerAt((void*)(host+0x5ee2758),25*8,&actionPointer)||actionPointer!=host+0x1b759e0)return false;
return midiEventValueBinary(host)&&midiNoteTimeBinary(host)&&readableNative(host+0x1b759e0,sizeof(action))&&! compat_pins::compare(host+0x1b759e0,action,sizeof(action));
}
