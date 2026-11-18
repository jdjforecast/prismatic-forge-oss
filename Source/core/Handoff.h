#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <atomic>
#include <memory>

namespace vf
{

// Lock-free ownership handoff of heap objects from the message thread to the audio thread,
// with a handback FIFO so objects are always destroyed on the message thread.
//
//   message: publish(obj) / requestClear() ... collectGarbage() periodically
//   audio:   T* current = acquire();  (call once per block, use the pointer for that block)
template <typename T>
class Handoff
{
public:
    Handoff() = default;
    ~Handoff()
    {
        delete pending.exchange (nullptr);
        delete current;
        collectGarbage();
    }

    // Message thread.
    void publish (std::unique_ptr<T> obj)
    {
        clearRequested.store (false, std::memory_order_release);
        delete pending.exchange (obj.release(), std::memory_order_acq_rel);   // never seen by the audio thread
    }

    void requestClear()
    {
        delete pending.exchange (nullptr, std::memory_order_acq_rel);
        clearRequested.store (true, std::memory_order_release);
    }

    void collectGarbage()
    {
        int start1, size1, start2, size2;
        fifo.prepareToRead (fifo.getNumReady(), start1, size1, start2, size2);
        for (int i = 0; i < size1; ++i) delete slots[(size_t) (start1 + i)];
        for (int i = 0; i < size2; ++i) delete slots[(size_t) (start2 + i)];
        fifo.finishedRead (size1 + size2);
    }

    // Audio thread.
    T* acquire() noexcept
    {
        if (clearRequested.exchange (false, std::memory_order_acq_rel))
            retire (std::exchange (current, nullptr));

        if (T* p = pending.exchange (nullptr, std::memory_order_acq_rel))
            retire (std::exchange (current, p));

        return current;
    }

    T* audioCurrent() const noexcept { return current; }

private:
    void retire (T* old) noexcept
    {
        if (old == nullptr)
            return;
        int start1, size1, start2, size2;
        fifo.prepareToWrite (1, start1, size1, start2, size2);
        if (size1 > 0)
        {
            slots[(size_t) start1] = old;
            fifo.finishedWrite (1);
        }
        else
        {
            jassertfalse; // return FIFO full: leak rather than free on the audio thread
        }
    }

    static constexpr int kCapacity = 64;
    std::atomic<T*> pending { nullptr };
    std::atomic<bool> clearRequested { false };
    T* current = nullptr;                              // audio thread only
    juce::AbstractFifo fifo { kCapacity };
    std::array<T*, kCapacity> slots {};
};

} // namespace vf
