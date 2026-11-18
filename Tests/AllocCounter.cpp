// Global operator new/delete replacement that counts allocations while enabled.
// Used to prove the audio path does not allocate.
#include <atomic>
#include <cstdlib>
#include <new>

namespace vftest
{
    std::atomic<bool> countAllocations { false };
    std::atomic<long> allocationCount { 0 };
}

static void* countedAlloc (std::size_t size)
{
    if (vftest::countAllocations.load (std::memory_order_relaxed))
        vftest::allocationCount.fetch_add (1, std::memory_order_relaxed);
    if (void* p = std::malloc (size == 0 ? 1 : size))
        return p;
    throw std::bad_alloc();
}

void* operator new (std::size_t size)                  { return countedAlloc (size); }
void* operator new[] (std::size_t size)                { return countedAlloc (size); }
void operator delete (void* p) noexcept                { std::free (p); }
void operator delete[] (void* p) noexcept              { std::free (p); }
void operator delete (void* p, std::size_t) noexcept   { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }
