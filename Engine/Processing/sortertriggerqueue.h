// Trigger edges passed from the SpikeSort module to SaveToDiskThread, each with the sample time stamp at which it
// happened.  The disk thread compares them with its own read position, so a burst is recorded at the right place even if
// either thread is running late, and a burst that starts and ends between two polls is not lost.
#ifndef SORTERTRIGGERQUEUE_H
#define SORTERTRIGGERQUEUE_H

#include <algorithm>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>

class SorterTriggerQueue
{
public:
    void clear() { std::lock_guard<std::mutex> lock(mtx); edges.clear(); level = false; }

    void push(int64_t timeStamp, bool on)
    {
        std::lock_guard<std::mutex> lock(mtx);
        edges.emplace_back(static_cast<uint32_t>(timeStamp), on);
    }

    // Waiting for a burst: index of its start within the block [blockStart, blockStart + numSamples), or -1.
    // A start that is already in the past is reported at the beginning of the block.
    int findBegin(uint32_t blockStart, int numSamples)
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (level) return 0;
        while (!edges.empty() && offset(blockStart) < numSamples) {
            const int at = offset(blockStart);
            level = edges.front().second;
            edges.pop_front();
            if (level) return std::max(0, at);
        }
        return -1;
    }

    // Inside a burst: index of its end within the block, or -1 if it is still going (or started again) by the end of it.
    int findEnd(uint32_t blockStart, int numSamples)
    {
        std::lock_guard<std::mutex> lock(mtx);
        int at = 0;
        while (!edges.empty() && offset(blockStart) < numSamples) {
            at = std::max(0, offset(blockStart));
            level = edges.front().second;
            edges.pop_front();
        }
        return level ? -1 : at;
    }

private:
    // 32-bit time stamps wrap around after about 40 hours at 30 kS/s; the signed difference does not care.
    int32_t offset(uint32_t blockStart) const { return static_cast<int32_t>(edges.front().first - blockStart); }

    std::mutex mtx;
    std::deque<std::pair<uint32_t, bool>> edges;
    bool level = false;
};

#endif // SORTERTRIGGERQUEUE_H
