#include "compat-pins.hpp"
#include "desktop-mailbox.hpp"
#include <cstdio>
#include <cassert>
#include <cstring>

int main() {
    using namespace compat_pins;
    static_assert(sizeof(certificates) >= 1, "nonempty catalog");
    assert(matches("abc",3,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    assert(!matches("abd",3,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    assert(compare("abc", "abc", 3)==0);
    assert(compare("abc", "abd", 3)<0);
    assert(compare(&tokens,&tokens,1)!=0);
    size_t previous = 0, index = 0;
    for (const auto& c : certificates) {
        assert(c.size && c.offset + c.size <= sizeof(tokens));
        assert(!index || previous <= c.offset);
        const auto* key = reinterpret_cast<const unsigned char*>(&tokens) + c.offset;
        assert(isToken(key));
        assert(compare(key, "abc", 0) != 0);
        assert(strlen(c.hash)==64 && strspn(c.hash,"0123456789abcdef")==64);
        previous = c.offset + c.size;
        ++index;
    }
    assert(wcsstr(desktop_mailbox::root(),L"\\Cubase MCP\\cubase-internals\\") != nullptr);
    printf("Checked %zu integrity records, comparison and mailbox resolution.\n", index);
}
