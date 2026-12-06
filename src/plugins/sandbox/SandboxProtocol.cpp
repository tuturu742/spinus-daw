#include "SandboxProtocol.h"

#if JUCE_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <tlhelp32.h>
#else
#include <cerrno>
#include <csignal>
#include <ctime>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

#include <map>

namespace spinus::plugins::sandbox
{

SharedMemory::SharedMemory (juce::String n, Shared* s, bool o) : name (std::move (n)), shared (s), owner (o) {}

#if JUCE_WINDOWS
namespace
{
std::wstring wide (const juce::String& s) { return s.toWideCharPointer(); }
} // namespace

std::unique_ptr<SharedMemory> SharedMemory::create()
{
    static std::atomic<int> counter { 0 };
    const auto name = "Local\\spinus-sandbox-" + juce::String ((int)GetCurrentProcessId()) + "-" +
                      juce::String (++counter) + "-" +
                      juce::String::toHexString (juce::Random::getSystemRandom().nextInt());

    auto* mapping = CreateFileMappingW (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, (DWORD)sizeof (Shared),
                                        wide (name).c_str());
    if (mapping == nullptr || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (mapping != nullptr)
            CloseHandle (mapping);
        return nullptr;
    }
    auto* work = CreateSemaphoreW (nullptr, 0, 0x7fffffff, wide (name + "-work").c_str());
    auto* finished = CreateSemaphoreW (nullptr, 0, 0x7fffffff, wide (name + "-finished").c_str());
    auto* memory = MapViewOfFile (mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof (Shared));
    if (work == nullptr || finished == nullptr || memory == nullptr)
    {
        for (auto* h : { mapping, work, finished })
            if (h != nullptr)
                CloseHandle (h);
        return nullptr;
    }

    auto* shared = new (memory) Shared();
    shared->magic = expectedMagic;
    std::unique_ptr<SharedMemory> result (new SharedMemory (name, shared, true));
    result->mapping = mapping;
    result->work = work;
    result->finished = finished;
    return result;
}

std::unique_ptr<SharedMemory> SharedMemory::open (const juce::String& name)
{
    auto* mapping = OpenFileMappingW (FILE_MAP_ALL_ACCESS, FALSE, wide (name).c_str());
    if (mapping == nullptr)
        return nullptr;
    auto* memory = MapViewOfFile (mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof (Shared));
    auto* work = OpenSemaphoreW (SEMAPHORE_ALL_ACCESS, FALSE, wide (name + "-work").c_str());
    auto* finished = OpenSemaphoreW (SEMAPHORE_ALL_ACCESS, FALSE, wide (name + "-finished").c_str());
    auto* shared = static_cast<Shared*> (memory);
    if (memory == nullptr || work == nullptr || finished == nullptr || shared->magic != expectedMagic)
    {
        if (memory != nullptr)
            UnmapViewOfFile (memory);
        for (auto* h : { mapping, work, finished })
            if (h != nullptr)
                CloseHandle (h);
        return nullptr;
    }
    std::unique_ptr<SharedMemory> result (new SharedMemory (name, shared, false));
    result->mapping = mapping;
    result->work = work;
    result->finished = finished;
    return result;
}

// Windows removes the name with the last handle; each side holds its own until it is done.
void SharedMemory::unlink() { linked = false; }

SharedMemory::~SharedMemory()
{
    if (owner)
        shared->~Shared();
    UnmapViewOfFile (shared);
    for (auto* h : { mapping, work, finished })
        if (h != nullptr)
            CloseHandle (h);
}

void SharedMemory::postWork() noexcept { ReleaseSemaphore (work, 1, nullptr); }
void SharedMemory::postFinished() noexcept { ReleaseSemaphore (finished, 1, nullptr); }
bool SharedMemory::waitForWork (int milliseconds) noexcept
{
    return WaitForSingleObject (work, (DWORD)milliseconds) == WAIT_OBJECT_0;
}
bool SharedMemory::waitForFinished (int milliseconds) noexcept
{
    return WaitForSingleObject (finished, (DWORD)milliseconds) == WAIT_OBJECT_0;
}

int64_t currentProcessId() noexcept { return (int64_t)GetCurrentProcessId(); }

ProcessWatch::ProcessWatch (int64_t processId)
    : process (processId > 0 ? OpenProcess (SYNCHRONIZE, FALSE, (DWORD)processId) : nullptr)
{
}

ProcessWatch::~ProcessWatch()
{
    if (process != nullptr)
        CloseHandle (process);
}

bool ProcessWatch::hasEnded() const noexcept
{
    return process != nullptr && WaitForSingleObject (process, 0) == WAIT_OBJECT_0;
}

#else
namespace
{
/** Waits on a semaphore for up to `milliseconds` (sem_timedwait takes a time of day). */
bool waitFor (sem_t& semaphore, int milliseconds) noexcept
{
    timespec until {};
    clock_gettime (CLOCK_REALTIME, &until);
    until.tv_sec += milliseconds / 1000;
    until.tv_nsec += (long)(milliseconds % 1000) * 1'000'000;
    if (until.tv_nsec >= 1'000'000'000)
    {
        until.tv_sec += 1;
        until.tv_nsec -= 1'000'000'000;
    }
    while (sem_timedwait (&semaphore, &until) != 0)
        if (errno != EINTR)
            return false;
    return true;
}
} // namespace

std::unique_ptr<SharedMemory> SharedMemory::create()
{
    static std::atomic<int> counter { 0 };
    const auto name = "/spinus-sandbox-" + juce::String (getpid()) + "-" + juce::String (++counter) + "-" +
                      juce::String::toHexString (juce::Random::getSystemRandom().nextInt());
    const int fd = shm_open (name.toRawUTF8(), O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0)
        return nullptr;
    if (ftruncate (fd, (off_t)sizeof (Shared)) != 0)
    {
        close (fd);
        shm_unlink (name.toRawUTF8());
        return nullptr;
    }
    auto* memory = mmap (nullptr, sizeof (Shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close (fd);
    if (memory == MAP_FAILED)
    {
        shm_unlink (name.toRawUTF8());
        return nullptr;
    }

    auto* shared = new (memory) Shared();
    sem_init (&shared->work, 1, 0);
    sem_init (&shared->finished, 1, 0);
    shared->magic = expectedMagic;
    return std::unique_ptr<SharedMemory> (new SharedMemory (name, shared, true));
}

std::unique_ptr<SharedMemory> SharedMemory::open (const juce::String& name)
{
    const int fd = shm_open (name.toRawUTF8(), O_RDWR, 0600);
    if (fd < 0)
        return nullptr;
    auto* memory = mmap (nullptr, sizeof (Shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close (fd);
    if (memory == MAP_FAILED)
        return nullptr;
    auto* shared = static_cast<Shared*> (memory);
    if (shared->magic != expectedMagic)
    {
        munmap (memory, sizeof (Shared));
        return nullptr;
    }
    return std::unique_ptr<SharedMemory> (new SharedMemory (name, shared, false));
}

void SharedMemory::unlink()
{
    if (owner && linked)
        shm_unlink (name.toRawUTF8());
    linked = false;
}

SharedMemory::~SharedMemory()
{
    if (owner)
    {
        sem_destroy (&shared->work);
        sem_destroy (&shared->finished);
        shared->~Shared();
        unlink();
    }
    munmap (shared, sizeof (Shared));
}

void SharedMemory::postWork() noexcept { sem_post (&shared->work); }
void SharedMemory::postFinished() noexcept { sem_post (&shared->finished); }
bool SharedMemory::waitForWork (int milliseconds) noexcept { return waitFor (shared->work, milliseconds); }
bool SharedMemory::waitForFinished (int milliseconds) noexcept { return waitFor (shared->finished, milliseconds); }
int64_t currentProcessId() noexcept { return (int64_t)getpid(); }

ProcessWatch::ProcessWatch (int64_t) {}
bool ProcessWatch::hasEnded() const noexcept { return false; }

#endif

namespace
{
/** Every process started by `processId` and by those, parents before children, given each process's parent. */
std::vector<int64_t> startedBy (const std::multimap<int64_t, int64_t>& children, int64_t processId)
{
    std::vector<int64_t> result;
    if (processId <= 1)
        return result;
    std::vector<int64_t> todo { processId };
    for (size_t i = 0; i < todo.size() && todo.size() < 4096; ++i)
    {
        const auto [first, last] = children.equal_range (todo[i]);
        for (auto it = first; it != last; ++it)
        {
            result.push_back (it->second);
            todo.push_back (it->second);
        }
    }
    return result;
}
} // namespace

#if JUCE_LINUX
std::vector<int64_t> processesStartedBy (int64_t processId)
{
    // Every process's parent, from /proc/<pid>/stat: "pid (name) state ppid ..."; the name may hold spaces and
    // brackets.
    std::multimap<int64_t, int64_t> children;
    for (const auto& entry :
         juce::RangedDirectoryIterator (juce::File ("/proc"), false, "*", juce::File::findDirectories))
    {
        const auto name = entry.getFile().getFileName();
        if (! name.containsOnly ("0123456789"))
            continue;
        const auto stat = entry.getFile().getChildFile ("stat").loadFileAsString();
        const auto fields =
            juce::StringArray::fromTokens (stat.fromLastOccurrenceOf (")", false, false).trim(), " ", "");
        if (fields.size() >= 2)
            children.emplace (fields[1].getLargeIntValue(), name.getLargeIntValue());
    }
    return startedBy (children, processId);
}

void endProcessTree (int64_t processId, bool andItself)
{
    if (processId <= 1 || processId == (int64_t)getpid())
        return;
    // Its own first, so a host that notices its children going cannot start them again; then theirs. One that
    // is stopped (SIGSTOP) or deadlocked ends too: SIGKILL needs no cooperation.
    const auto started = processesStartedBy (processId);
    if (andItself)
        ::kill ((pid_t)processId, SIGKILL);
    for (auto child : started)
        ::kill ((pid_t)child, SIGKILL);
}

void endThisProcess() noexcept { _exit (1); }
#elif JUCE_WINDOWS
std::vector<int64_t> processesStartedBy (int64_t processId)
{
    // Every process's parent, from a snapshot of the processes there are now.
    std::multimap<int64_t, int64_t> children;
    auto* snapshot = CreateToolhelp32Snapshot (TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return {};
    PROCESSENTRY32W entry {};
    entry.dwSize = sizeof (entry);
    if (Process32FirstW (snapshot, &entry) != FALSE)
    {
        do
        {
            if (entry.th32ProcessID != 0 && entry.th32ProcessID != entry.th32ParentProcessID)
                children.emplace ((int64_t)entry.th32ParentProcessID, (int64_t)entry.th32ProcessID);
        } while (Process32NextW (snapshot, &entry) != FALSE);
    }
    CloseHandle (snapshot);
    return startedBy (children, processId);
}

void endProcessTree (int64_t processId, bool andItself)
{
    // Only the process itself: a plugin's process starts none of its own here (no Wine side), and Windows
    // keeps a parent's number in its children after the parent has gone and the number is used again, so
    // "started by" could name a stranger's processes. Ended without its cooperation (a process whose message
    // thread a plugin holds never reads the connection's request to end).
    if (! andItself || processId <= 0 || processId == (int64_t)GetCurrentProcessId())
        return;
    if (auto* process = OpenProcess (PROCESS_TERMINATE, FALSE, (DWORD)processId))
    {
        TerminateProcess (process, 1);
        CloseHandle (process);
    }
}

void endThisProcess() noexcept { TerminateProcess (GetCurrentProcess(), 1); }
#else
std::vector<int64_t> processesStartedBy (int64_t) { return {}; }
void endProcessTree (int64_t, bool) {}
void endThisProcess() noexcept { _exit (1); }
#endif

} // namespace spinus::plugins::sandbox
