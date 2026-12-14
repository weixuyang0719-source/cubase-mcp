#pragma once

namespace p0_project_lifecycle {

using SetRecentFileTracking = void (*)(void*, unsigned char);
using OpenDocument = void* (*)(void*, void*, bool, void*, bool);

inline void* openPreservingActiveProject(void* app, void* file, unsigned char originalTracking,
                                         SetRecentFileTracking setTracking, OpenDocument openDocument) {
    struct RestoreTracking {
        void* app;
        unsigned char original;
        SetRecentFileTracking set;
        ~RestoreTracking() { set(app, original); }
    } restore{app, originalTracking, setTracking};

    // Stock open uses this scope to avoid the activation question with the third argument false.
    // Passing true would mark the old project for closure and suppress its Devices cache on deactivation.
    setTracking(app, 0);
    return openDocument(app, file, false, nullptr, true);
}

}  // namespace p0_project_lifecycle
