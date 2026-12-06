#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
#include "media.hpp"
#include "media_bridge_binary.hpp"

namespace media {
namespace {
    HANDLE mapping{}, mutex{}, process{}, job{};
    shared_state* shared{};
    snapshot cached{};
    std::uint64_t retry_at{};
    std::uint64_t started_at{};
    std::wstring executable;
    bool start() {
        const auto pid = GetCurrentProcessId();
        const auto name = L"Local\\AmphsMedia-" + std::to_wstring(pid) + L"-" + std::to_wstring(GetTickCount64());
        mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(shared_state), name.c_str());
        mutex = CreateMutexW(nullptr, FALSE, (name + L"-mutex").c_str());
        if (!mapping || !mutex) return false;
        shared = static_cast<shared_state*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(shared_state)));
        if (!shared) return false;
        *shared = {}; shared->heartbeat = GetTickCount64();
        wchar_t temp[MAX_PATH]{};
        const auto length = GetTempPathW(MAX_PATH, temp);
        if (!length || length >= MAX_PATH) return false;
        executable = std::wstring(temp) + L"AmphsMedia-" + std::to_wstring(pid) + L"-" + std::to_wstring(GetTickCount64()) + L".exe";
        HANDLE file = CreateFileW(executable.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        DWORD written{};
        const bool ok = WriteFile(file, bridge_binary, sizeof(bridge_binary), &written, nullptr) && written == sizeof(bridge_binary);
        CloseHandle(file);
        if (!ok) return false;
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return false;
        auto args = L"\"" + executable + L"\" \"" + name + L"\" " + std::to_wstring(pid);
        STARTUPINFOW startup{sizeof(startup)};
        startup.dwFlags = STARTF_USESHOWWINDOW; startup.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(executable.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, temp, &startup, &child)) return false;
        process = child.hProcess;
        started_at = GetTickCount64();
        if (!AssignProcessToJobObject(job, process)) {
            TerminateProcess(process, 1); CloseHandle(child.hThread); return false;
        }
        const auto resumed = ResumeThread(child.hThread);
        CloseHandle(child.hThread);
        return resumed != static_cast<DWORD>(-1);
    }
}
void shutdown() {
    // Closing our job terminates only the isolated media helper, even if an RPC hangs.
    if (job) { CloseHandle(job); job = nullptr; }
    if (process) { WaitForSingleObject(process,100); CloseHandle(process); process = nullptr; }
    if (shared) { UnmapViewOfFile(shared); shared = nullptr; }
    if (mutex) { CloseHandle(mutex); mutex = nullptr; }
    if (mapping) { CloseHandle(mapping); mapping = nullptr; }
    if (!executable.empty()) { DeleteFileW(executable.c_str()); executable.clear(); }
    cached = {};
}
const snapshot& poll(bool enabled, const char* preferred_source) {
    if (!enabled) { if (mapping || process) shutdown(); return cached; }
    const auto now = GetTickCount64();
    if (process && WaitForSingleObject(process, 0) != WAIT_TIMEOUT) { shutdown(); retry_at = now + 5000; }
    if (!process && now >= retry_at) {
        retry_at = now + 5000;
        if (!start()) shutdown();
    }
    if (shared) {
        const auto lock = WaitForSingleObject(mutex, 0);
        if (lock == WAIT_OBJECT_0 || lock == WAIT_ABANDONED) {
            shared->heartbeat = now;
            if(strcmp(shared->preferred_source,preferred_source)!=0) {
                strncpy_s(shared->preferred_source,preferred_source,_TRUNCATE);
                shared->pending=command::none;shared->track={};
            }
            if (shared->version == protocol_version) cached = shared->track;
            ReleaseMutex(mutex);
        }
        const auto last_update=cached.updated?cached.updated:started_at;
        if(now>=last_update && now-last_update>6000) {shutdown();retry_at=now+5000;}
    }
    if (now >= cached.updated && now - cached.updated > 4000) cached = {};
    return cached;
}
void send(command action, std::uint64_t identity) {
    if (!shared || action == command::none) return;
    const auto lock = WaitForSingleObject(mutex, 0);
    if (lock == WAIT_OBJECT_0 || lock == WAIT_ABANDONED) {
        if (shared->track.available && shared->track.identity == identity && shared->pending == command::none) {
            shared->command_identity = identity; shared->pending = action;
        }
        ReleaseMutex(mutex);
    }
}
}
