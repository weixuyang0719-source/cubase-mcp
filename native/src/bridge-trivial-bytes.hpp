#pragma once
// Build 46a (R46): every remaining memset/memcpy over a STRUCT goes through bridgeTrivialBytes(p), which proves at
// compile time that the type is trivially copyable (plain bytes: no deque/vector/unordered_map/string member, no
// vtable). Clearing or copying a container-holding struct with raw bytes corrupts it (build 45, MidiNoteRead): such
// types are reset by value (X = T()). The build gate (check_raw_memory_gate.py) refuses a raw clear/copy of any
// name declared with a container-holding type, and the compile itself refuses a non-trivial type here.
#include <type_traits>
template<class T> inline T* bridgeTrivialBytes(T* p) {
    static_assert(std::is_trivially_copyable_v<std::remove_cv_t<T>>, "raw byte clear/copy of a non-trivially-copyable type: reset by value instead");
    return p;
}
