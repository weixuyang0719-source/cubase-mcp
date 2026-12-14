#pragma once
#include <cstdint>
#include <cstring>
namespace project_repeat_frame {
struct Hash{uint64_t value=14695981039346656037ull;void bytes(const void*p,size_t n){auto b=(const unsigned char*)p;for(size_t i=0;i<n;++i){value^=b[i];value*=1099511628211ull;}}template<class T>void add(const T&t){bytes(&t,sizeof(t));}};
// x64 exact native scalar bits/identities, bounded known payload; not cryptographic,
// not a persistent ID and not a cross-request owned Undo receipt.
template<class Census>uint64_t fingerprint(const Census&c){Hash h;h.add(c.complete);uint64_t n=c.parts.size();h.add(n);for(const auto&p:c.parts){h.add(p.id);h.add(p.data);h.add(p.dataVT);h.add(p.depth);for(int i=0;i<p.depth;++i)h.add(p.path[i]);auto&s=p.snapshot;h.add(s.partStart);h.add(s.partDuration);h.add(s.read.count);for(int i=0;i<s.read.count;++i){auto&r=s.read.rows[i];auto&x=s.extra[i];h.add(r.eventId);h.add(r.start);h.add(x.kind);if(x.kind==1)h.add(r.duration);h.add(x.channel);h.add(x.typedWord);h.add(x.typedNorm);h.add(x.releaseNorm);h.add(x.releaseByte);h.add(x.releaseVelocity);}}return h.value;}
}
