#pragma once
// A queried plugin interface owns an object reference, not a Windows loader
// reference. Keep its implementation image loaded until every interface release
// has returned. Acquire/release on the ordinary GUI request/Service terminate
// paths only; never call these methods from DllMain.
namespace bridge_lifetime {
class InterfaceCodeLease {
    HMODULE module_=nullptr;
public:
    InterfaceCodeLease()=default;
    InterfaceCodeLease(const InterfaceCodeLease&)=delete;
    InterfaceCodeLease&operator=(const InterfaceCodeLease&)=delete;
    ~InterfaceCodeLease(){reset();}
    bool acquire(const void*object){
        if(module_||!object)return false;
        const void*vtable=*static_cast<const void*const*>(object);
        if(!vtable)return false;
        // Deliberately no GET_MODULE_HANDLE_EX_FLAG_PIN or UNCHANGED_REFCOUNT.
        HMODULE acquired=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(vtable),&acquired))return false;
        module_=acquired;return true;
    }
    void reset(){
        HMODULE owned=module_;module_=nullptr;
        if(owned)FreeLibrary(owned);
    }
};
}
