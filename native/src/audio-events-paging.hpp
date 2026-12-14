#pragma once
// R38 / build 46a: the capture token of inspect_audio_events_all, header-only so a contract test runs the SAME code
// the bridge runs (fortysixth_paging_token_test.cpp). FNV-1a 64 over every node (id, parent, vtable) in walk order
// and over every Audio event's state token. A later page sends the first page's token back as expected_capture=;
// any difference refuses that page (project_changed_between_pages_restart_at_offset_0) -- a row deleted, added,
// moved or re-parented between pages can then never make a page silently skip or repeat a row.
#include <cstddef>
#include <string>

namespace audio_events_paging {

template <class G, class AudioToken>
inline unsigned long long captureToken(const G& g, AudioToken audioToken) {
    unsigned long long h = 14695981039346656037ULL;
    auto add = [&](const void* p, size_t n) { auto b = (const unsigned char*)p; for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ULL; } };
    for (const auto& n : g.nodes) { add(&n.id, sizeof n.id); add(&n.parent, sizeof n.parent); add(&n.vt, sizeof n.vt); }
    for (const auto& a : g.audio) { const std::string t = audioToken(a); add(t.data(), t.size()); }
    return h ? h : 1;
}

// build 46: a page after the first (offset > 0) without expected_capture= is REFUSED with kLaterPageNeedsToken
// (46a served it marked paging_unguarded; the Python client never sent the token, so the skip stayed silent).
inline constexpr const char* kLaterPageNeedsToken = "later_page_requires_expected_capture_from_offset_0_page";
inline bool unguardedLaterPage(size_t offset, bool hasExpectedCapture) { return offset > 0 && !hasExpectedCapture; }

}  // namespace audio_events_paging
