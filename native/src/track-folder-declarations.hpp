static bool trackRemovePending();
static uint64_t trackRemoveSerial();
static uint64_t trackRemoveRevision();
static BridgeUnknown*trackRemoveOwnerRoot();
static void trackRemoveCleanup(const char*);
static void trackRemoveProjectChanged(uintptr_t);
static bool trackFolderPending();
static void trackFolderCleanup(const char*why);
static void trackFolderProjectChanged(uintptr_t root);
static BridgeUnknown*trackFolderOwnerRoot();
static uint64_t trackFolderRevision();

static uint64_t trackFolderSerial();

static bool trackSelectionPending();
static BridgeUnknown*trackSelectionOwnerRoot();
static uint64_t trackSelectionSerial();
static uint64_t trackSelectionRevision();
static void trackSelectionCleanup(const char*reason);
static void trackSelectionProjectChanged(uintptr_t);

#include "midi-part-create-declarations.hpp"
#include "midi-part-delete-declarations.hpp"
#include "midi-part-lock-declarations.hpp"
