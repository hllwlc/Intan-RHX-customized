#include "sorterdatathread.h"

#include "signalsources.h"
#include "channel.h"

namespace spikesort {

SorterDataThread::SorterDataThread(WaveformFifo* fifo, SystemState* state, QObject* parent)
    : QThread(parent), fifo_(fifo), state_(state) {
    collectAmpChannels();
    int n = numChannels_.load();
    // 默认全通道，与独立程序 Worker.start 传全通道一致。
    selection_.resize(n);
    for (int i = 0; i < n; ++i) selection_[i] = i;
}

SorterDataThread::~SorterDataThread() {
    stopThread();
    wait();
}

void SorterDataThread::stopThread() {
    stop_.store(true);
}

void SorterDataThread::setActiveChannels(const std::vector<int>& chans) {
    std::lock_guard<std::mutex> lk(selMtx_);
    selection_ = chans;
    planDirty_.store(true);
}

std::vector<int> SorterDataThread::activeChannels() const {
    std::lock_guard<std::mutex> lk(selMtx_);
    return selection_;
}

double SorterDataThread::sampleRate() const {
    return state_->sampleRate->getNumericValue();
}

void SorterDataThread::collectAmpChannels() {
    ampNames_.clear();
    std::vector<bool> enabled;
    SignalSources* ss = state_->signalSources;
    for (int g = 0; g < ss->numGroups(); ++g) {
        SignalGroup* grp = ss->groupByIndex(g);
        for (int c = 0; c < grp->numChannels(); ++c) {
            Channel* ch = grp->channelByIndex(c);
            if (ch->getSignalType() == AmplifierSignal) {
                ampNames_.push_back(ch->getNativeNameString());
                enabled.push_back(ch->isEnabled());
            }
        }
    }
    numChannels_.store(static_cast<int>(ampNames_.size()));
    {
        std::lock_guard<std::mutex> lk(enMtx_);
        channelEnabled_ = std::move(enabled);
    }
}

void SorterDataThread::collectEnabledStates() {
    std::vector<bool> enabled;
    SignalSources* ss = state_->signalSources;
    for (int g = 0; g < ss->numGroups(); ++g) {
        SignalGroup* grp = ss->groupByIndex(g);
        for (int c = 0; c < grp->numChannels(); ++c) {
            Channel* ch = grp->channelByIndex(c);
            if (ch->getSignalType() == AmplifierSignal) enabled.push_back(ch->isEnabled());
        }
    }
    std::lock_guard<std::mutex> lk(enMtx_);
    channelEnabled_ = std::move(enabled);
}

std::vector<bool> SorterDataThread::enabledStates() const {
    std::lock_guard<std::mutex> lk(enMtx_);
    return channelEnabled_;
}

void SorterDataThread::rebuildPlan() {
    collectAmpChannels();
    std::vector<int> sel;
    {
        std::lock_guard<std::mutex> lk(selMtx_);
        sel = selection_;
    }
    plan_.clear();
    for (int idx : sel) {
        if (idx < 0 || idx >= static_cast<int>(ampNames_.size())) continue;
        GpuWaveformAddress addr = fifo_->getGpuWaveformAddress(ampNames_[idx] + "|HIGH");
        if (addr.waveformIndex < 0) continue;
        plan_.push_back({idx, addr});
    }
    planDirty_.store(false);
}

void SorterDataThread::pushBounded(sorter::WaveformBlock&& blk) {
    std::lock_guard<std::mutex> lk(qMtx_);
    if (queue_.size() >= kMaxBlocks) {
        queue_.pop_front();
        dropped_.fetch_add(1);
    }
    queue_.push_back(std::move(blk));
}

std::vector<sorter::WaveformBlock> SorterDataThread::poll(int max_blocks) {
    std::lock_guard<std::mutex> lk(qMtx_);
    std::vector<sorter::WaveformBlock> out;
    while (static_cast<int>(out.size()) < max_blocks && !queue_.empty()) {
        out.push_back(std::move(queue_.front()));
        queue_.pop_front();
    }
    return out;
}

void SorterDataThread::run() {
    while (!stop_.load()) {
        if (enabledDirty_.exchange(false)) collectEnabledStates();
        if (!enabled_.load()) {
            // 停用：dummy-drain，保持 ReaderSorter 游标推进，FIFO 不被钉住。
            if (fifo_->requestReadNewData(WaveformFifo::ReaderSorter, FramesPerBlock))
                fifo_->freeOldData(WaveformFifo::ReaderSorter);
            else
                QThread::msleep(2);
            continue;
        }
        int totalAmp = state_->signalSources->numChannels(AmplifierSignal);
        if (planDirty_.load() || totalAmp != numChannels_.load())
            rebuildPlan();

        int n = FramesPerBlock * blocksPerRead_;
        if (fifo_->requestReadNewData(WaveformFifo::ReaderSorter, n)) {
            sorter::WaveformBlock blk;
            blk.num_channels = static_cast<int>(plan_.size());
            blk.block_len = n;
            blk.sample_rate_hz = sampleRate();
            blk.timestamp_start = fifo_->getTimeStamp(WaveformFifo::ReaderSorter, 0);
            blk.channel_indices.resize(plan_.size());
            blk.samples_uv.assign(plan_.size() * static_cast<size_t>(n), 0.0f);
            std::vector<uint16_t> tmp(n);
            for (size_t c = 0; c < plan_.size(); ++c) {
                blk.channel_indices[c] = plan_[c].channelIndex;
                fifo_->copyGpuAmplifierDataRaw(WaveformFifo::ReaderSorter, tmp.data(),
                                               plan_[c].high, 0, n);
                float* row = blk.row(static_cast<int>(c));
                for (int i = 0; i < n; ++i)
                    row[i] = (static_cast<float>(tmp[i]) - 32768.0f) * 0.195f;
            }
            fifo_->freeOldData(WaveformFifo::ReaderSorter);  // 先释放，再入队
            pushBounded(std::move(blk));
        } else {
            QThread::msleep(2);
        }
    }
}

}  // namespace spikesort
