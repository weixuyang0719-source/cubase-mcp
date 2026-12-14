#pragma once
struct UnifiedTrackKind{const char*kind;const char*factory;};
static const UnifiedTrackKind unifiedTrackKinds[]={{"audio","Audio"},{"midi","MIDI"},{"instrument","Instrument"},{"folder","folder"},{"group","Group Channel"},{"fx","FX Channel"},{"marker","Marker"}};
static const UnifiedTrackKind*unifiedTrackKind(const char*kind){for(const auto&r:unifiedTrackKinds)if(!strcmp(kind,r.kind))return &r;return nullptr;}
