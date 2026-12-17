#pragma once
// Synthetic owner and scratch journal only. Block the worker deterministically
// until the caller has confirmed that dispatch returned without a commit.
#include <windows.h>
#include <cassert>
static HANDLE committing, allowCommit;
static void prepareCommit() {
    committing = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    allowCommit = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    assert(committing && allowCommit);
}
static void blockCommit() {
    assert(SetEvent(committing));
    assert(WaitForSingleObject(allowCommit, 10000) == WAIT_OBJECT_0);
}
static void resumeCommit() {
    assert(SetEvent(allowCommit));
}
