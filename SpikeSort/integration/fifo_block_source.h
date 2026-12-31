// BlockSource 的内嵌 FIFO 实现：从 SorterDataThread 的有界队列取块。
// start/stop 只切换读线程的 enabled（线程常驻做 dummy-drain）。
#ifndef SPIKESORT_FIFOBLOCKSOURCE_H
#define SPIKESORT_FIFOBLOCKSOURCE_H

#include "block_source.h"
#include "sorterdatathread.h"

namespace spikesort {

class FifoBlockSource : public app::BlockSource {
public:
    explicit FifoBlockSource(SorterDataThread* thread) : thread_(thread) {}

    bool start(std::string& /*err*/) override { thread_->setEnabled(true); return true; }
    void stop() override { thread_->setEnabled(false); }

    std::vector<sorter::WaveformBlock> poll_waveform_blocks(int max_blocks) override {
        return thread_->poll(max_blocks);
    }
    double sample_rate() const override { return thread_->sampleRate(); }
    int num_channels() const override { return thread_->numChannels(); }
    int64_t dropped() const override { return thread_->dropped(); }
    void reset_dropped() override { thread_->reset_dropped(); }
    std::vector<bool> enabled_states() const override { return thread_->enabledStates(); }
    void refresh_enabled() override { thread_->refreshEnabled(); }

private:
    SorterDataThread* thread_;
};

}  // namespace spikesort

#endif  // SPIKESORT_FIFOBLOCKSOURCE_H
