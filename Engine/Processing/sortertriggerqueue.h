// Trigger edges passed from the SpikeSort module to SaveToDiskThread, each with the sample time stamp at which it
// happened.  The disk thread compares them with its own read position, so a burst is recorded at the right place even if
// either thread is running late, and a burst that starts and ends between two polls is not lost.
#ifndef SORTERTRIGGERQUEUE_H
#define SORTERTRIGGERQUEUE_H

#include <algorithm>
#include <climits>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>

class SorterTriggerQueue
{
public:
    static constexpr int NotFound = INT_MIN;

    // Accept triggers of this run only (see WaveformFifo::getRunNumber); the sorter may still be working on older data.
    void start(int run) { std::lock_guard<std::mutex> lock(mtx); edges.clear(); level = false; acceptedRun = run; }
    void stop() { start(-1); }

    void push(int64_t timeStamp, bool on, int run)
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (run == acceptedRun) edges.emplace_back(static_cast<uint32_t>(timeStamp), on);
    }

    // Waiting for a burst: index of its start relative to blockStart, or NotFound if there is none before the end of the
    // block.  Negative if the burst started in an earlier block, i.e. the sorter was running behind the disk thread.
    int findBegin(uint32_t blockStart, int numSamples)
    {
        std::lock_guard<std::mutex> lock(mtx);
        while (!level && !edges.empty() && offset(edges.front().first, blockStart) < numSamples) {
            level = edges.front().second;
            levelSince = edges.front().first;
            edges.pop_front();
        }
        return level ? offset(levelSince, blockStart) : NotFound;
    }

    // Inside a burst: index of its end within the block, or NotFound if it is still going (or started again) by the end of it.
    int findEnd(uint32_t blockStart, int numSamples)
    {
        std::lock_guard<std::mutex> lock(mtx);
        int at = 0;
        while (!edges.empty() && offset(edges.front().first, blockStart) < numSamples) {
            at = (std::max)(0, offset(edges.front().first, blockStart));
            level = edges.front().second;
            if (level) levelSince = edges.front().first;
            edges.pop_front();
        }
        return level ? NotFound : at;
    }

private:
    // 32-bit time stamps wrap around after about 40 hours at 30 kS/s; the signed difference does not care.
    static int32_t offset(uint32_t timeStamp, uint32_t blockStart) { return static_cast<int32_t>(timeStamp - blockStart); }

    std::mutex mtx;
    std::deque<std::pair<uint32_t, bool>> edges;
    bool level = false;
    uint32_t levelSince = 0;
    int acceptedRun = -1;
};

#endif // SORTERTRIGGERQUEUE_H
