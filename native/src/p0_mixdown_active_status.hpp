#pragma once

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace p0_mixdown_active_status {

constexpr char signature[8] = {'C', 'M', 'C', 'P', 'M', 'I', 'X', '1'};
enum class Phase : LONG { Unpublished = 0, Pending = 1, VendorCallActive = 2, Verifying = 3, Finished = 4 };

struct Snapshot {
    char signature[8];
    uint32_t version;
    volatile LONG phase;
    uint32_t pid, thread;
    uint64_t project, request, job, processCreated;
};
static_assert(sizeof(Snapshot) == 56 && offsetof(Snapshot, phase) == 12 && offsetof(Snapshot, project) == 24);

inline std::wstring name(uint32_t pid, std::string_view token) {
    std::wstring result = L"Local\\CubaseMCP.Mixdown.v1." + std::to_wstring(pid) + L".";
    result.append(token.begin(), token.end());
    return result;
}

// Bounded to a single synchronous export on the existing host thread. Peers
// only sample this mapping. It neither pumps the mailbox nor calls Cubase.
class ScopedStatus {
    HANDLE handle_ = nullptr;
    Snapshot* view_ = nullptr;

public:
    ScopedStatus() = default;
    ScopedStatus(const ScopedStatus&) = delete;
    ScopedStatus& operator=(const ScopedStatus&) = delete;

    ~ScopedStatus() {
        if (view_) {
            InterlockedCompareExchange(&view_->phase, LONG(Phase::Unpublished), LONG(Phase::Pending));
            InterlockedCompareExchange(&view_->phase, LONG(Phase::Unpublished), LONG(Phase::VendorCallActive));
            InterlockedCompareExchange(&view_->phase, LONG(Phase::Unpublished), LONG(Phase::Verifying));
            UnmapViewOfFile(view_);
        }
        if (handle_) CloseHandle(handle_);
    }

    bool open(std::string_view token, uint32_t pid, uint32_t thread, uint64_t project, uint64_t request, uint64_t job) {
        if (token.size() != 32 || token.find_first_not_of("0123456789abcdef") != token.npos ||
            pid != GetCurrentProcessId() || thread != GetCurrentThreadId() || !project || !request || !job || handle_)
            return false;
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return false;
        const auto mappingName = name(pid, token);
        SetLastError(ERROR_SUCCESS);
        handle_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Snapshot), mappingName.c_str());
        const auto error = GetLastError();
        if (!handle_ || error == ERROR_ALREADY_EXISTS) return false;
        view_ = static_cast<Snapshot*>(MapViewOfFile(handle_, FILE_MAP_WRITE, 0, 0, sizeof(Snapshot)));
        if (!view_) return false;
        std::memcpy(view_->signature, signature, sizeof(signature));
        view_->version = 1;
        view_->pid = pid;
        view_->thread = thread;
        view_->project = project;
        view_->request = request;
        view_->job = job;
        view_->processCreated = (uint64_t(created.dwHighDateTime) << 32) | created.dwLowDateTime;
        InterlockedExchange(&view_->phase, LONG(Phase::Pending));
        return true;
    }

    bool observable() const { return view_ != nullptr; }
    void enteredVendorCallback() {
        if (view_) InterlockedCompareExchange(&view_->phase, LONG(Phase::VendorCallActive), LONG(Phase::Pending));
    }
    void verifying() {
        if (view_) InterlockedExchange(&view_->phase, LONG(Phase::Verifying));
    }
    void finished() {
        if (view_) InterlockedCompareExchange(&view_->phase, LONG(Phase::Finished), LONG(Phase::Verifying));
    }
};

}  // namespace p0_mixdown_active_status
