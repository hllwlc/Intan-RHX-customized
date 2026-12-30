// SpikeSort 回归测试（无 Qt 依赖，全部用合成数据）。每一项都对应一个原来会错的场景。
// 运行：tests/run_tests.sh（Mac/Linux）或 qmake tests/core_tests.pro（Windows）。
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>

#include "sorter/model_fit.h"
#include "channel_map.h"
#include "clock_unwrap.h"
#include "sortertriggerqueue.h"
#include "worker.h"

using namespace sorter;

int failures = 0;
#define CHECK(cond, ...) do { const bool ok_ = (cond); if (!ok_) ++failures; \
    std::printf("  [%s] ", ok_ ? "通过" : "失败"); std::printf(__VA_ARGS__); std::printf("\n"); } while (0)

static float shape(int k, int w) {
    const float t = (w - 20) / 30.0f;
    if (k == 0) return -120 * std::exp(-t * t / 0.0072f) + 40 * std::exp(-(t - 0.35f) * (t - 0.35f) / 0.045f);
    return -70 * std::exp(-t * t / 0.0512f) + 10 * std::exp(-(t - 0.7f) * (t - 0.7f) / 0.125f);
}

struct Truth { int64_t ts; int ch; int k; };

// 连续合成：高斯噪声 + 每道两类形状不同的放电（至少间隔 3 ms）
struct Synth {
    int C; float noise; double rate; std::mt19937 rng; int64_t t = 0;
    std::vector<Truth> truth; std::vector<std::vector<float>> carry; std::vector<int64_t> next;
    std::vector<float> gain;
    Synth(int c, float n, double r, int seed = 1)
        : C(c), noise(n), rate(r), rng(seed), carry(c, std::vector<float>(256, 0.f)), next(c), gain(c, 1.f) {
        for (auto& x : next) x = gap() + 400;
    }
    int64_t gap() {
        if (rate <= 0) return int64_t(1) << 60;
        std::exponential_distribution<double> e(rate);
        return 90 + static_cast<int64_t>(e(rng) * 30000);
    }
    WaveformBlock block(int T = 128) {
        WaveformBlock b;
        b.num_channels = C; b.block_len = T; b.timestamp_start = t;
        b.channel_indices.resize(C); b.samples_uv.resize(size_t(C) * T);
        std::normal_distribution<float> g(0, noise);
        std::uniform_int_distribution<int> kind(0, 1);
        for (int c = 0; c < C; ++c) {
            b.channel_indices[c] = c;
            auto& cy = carry[c];
            while (next[c] < t + T) {
                const int k = kind(rng), off = static_cast<int>(next[c] - t);
                for (int w = 0; w < 60; ++w) if (off + w < 256) cy[off + w] += shape(k, w);
                truth.push_back({next[c] + 20, c, k});
                next[c] += gap();
            }
            float* r = b.row(c);
            for (int i = 0; i < T; ++i) r[i] = (cy[i] + g(rng)) * gain[c];
            std::copy(cy.begin() + T, cy.end(), cy.begin());
            std::fill(cy.end() - T, cy.end(), 0.f);
        }
        t += T;
        return b;
    }
};

struct QueueSource : app::BlockSource {
    std::mutex m; std::vector<WaveformBlock> q; int C; std::atomic<int> left{0}, idle{0};
    explicit QueueSource(int c) : C(c) {}
    bool start(std::string&) override { return true; }
    void stop() override {}
    void push(WaveformBlock b) { std::lock_guard<std::mutex> l(m); q.push_back(std::move(b)); ++left; }
    std::vector<WaveformBlock> poll_waveform_blocks(int n) override {
        std::lock_guard<std::mutex> l(m);
        std::vector<WaveformBlock> o;
        if (q.empty()) ++idle;  // 工作线程又来取、但已经没有了：上一批肯定处理完了
        while (!q.empty() && n-- > 0) { o.push_back(std::move(q.front())); q.erase(q.begin()); --left; }
        return o;
    }
    double sample_rate() const override { return 30000; }
    int num_channels() const override { return C; }
    int64_t dropped() const override { return 0; }
};

static void settle(QueueSource* s) {
    for (int i = 0; i < 12000 && s->left > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const int seen = s->idle;
    for (int i = 0; i < 12000 && s->idle < seen + 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

static void t_lifetime() {
    std::printf("拟合进行中清除数据、切换算法不崩溃\n");
    for (int rep = 0; rep < 10; ++rep) {
        auto s = std::make_unique<OnlineSorter>();
        Synth y(64, 5, 60, rep);
        std::vector<float> thr(64, -25);
        for (int i = 0; i < 330; ++i) s->process_block(y.block(), thr);
        if (rep % 2) s->reset();
        else { auto n = std::make_unique<OnlineSorter>(); n->adopt_stream(*s); s = std::move(n); }
        for (int i = 0; i < 40; ++i) s->process_block(y.block(), thr);
    }
    CHECK(true, "清除 5 次、切换 5 次，进程仍在");
}

static void t_accuracy() {
    const char* name[] = {"GMM", "K-means", "Bayes"};
    for (int m = 0; m < 3; ++m) {
        std::printf("%s：两类已知放电分得开\n", name[m]);
        SorterConfig cfg; cfg.method = static_cast<ClusterMethod>(m);
        OnlineSorter s(cfg);
        const int C = 4;
        Synth y(C, 5, 20, 7);
        std::vector<float> thr(C, -22.5f);
        std::vector<SpikeSnippet> all;
        for (int i = 0; i < 234 * 40; ++i) {
            auto r = s.process_block(y.block(), thr);
            if (i % 16 == 0) s.wait_fit();
            for (auto& x : r) if (x.timestamp > 15 * 30000) all.push_back(std::move(x));
        }
        std::map<std::pair<int, int>, std::array<int, 2>> vote;
        size_t zero = 0, hit = 0, late = 0;
        for (auto& t : y.truth) late += t.ts > 15 * 30000 && t.ts < y.t - 200;
        std::vector<std::vector<Truth>> by(C);
        for (auto& t : y.truth) by[t.ch].push_back(t);
        for (auto& x : all) {
            zero += x.unit_id == 0;
            for (auto& t : by[x.channel_index])
                if (std::llabs(t.ts - x.timestamp) <= 8) { ++hit; if (x.unit_id) vote[{x.channel_index, x.unit_id}][t.k]++; break; }
        }
        size_t agree = 0;
        for (auto& v : vote) agree += std::max(v.second[0], v.second[1]);
        CHECK(hit > 0.97 * late, "检出 %zu / %zu", hit, late);
        CHECK(zero < 0.10 * all.size(), "未归类 %.1f%%", 100.0 * zero / all.size());
        CHECK(agree > 0.95 * hit, "归类一致 %.1f%%", 100.0 * agree / hit);
    }
}

static void t_identity() {
    std::printf("形状相同、大小不同的两个单元，重新建模后不串号\n");
    std::mt19937 rng(5); std::normal_distribution<float> g(0, 6); std::uniform_real_distribution<float> u(0, 1);
    const int N = 512, W = 60; std::vector<UnitCenter> prev; int32_t next = 1; std::set<int32_t> big, small; int bad = 0;
    for (int fit = 0; fit < 40; ++fit) {
        const float share = fit % 2 ? 0.8f : 0.2f;  // 两个单元谁放得多，每次都不一样
        std::vector<float> x; std::vector<int> kind;
        for (int n = 0; n < N; ++n) { const int k = u(rng) < share; kind.push_back(k); const float a = (k ? 1.6f : 0.75f) * (1 + 0.05f * (u(rng) - .5f)); for (int w = 0; w < W; ++w) x.push_back(a * shape(0, w) + g(rng)); }
        const FitResult r = fit_model(x, N, W, ClusterMethod::Gmm, 4, prev, next);
        if (!r.ok) { ++bad; continue; }
        next = r.next_uid;
        for (const auto& c : r.unit_centers) { bool known = false; for (auto& p : prev) if (p.first == c.first) { p = c; known = true; } if (!known) prev.push_back(c); }
        RollingModel m; m.set_params(r.params); std::map<int32_t, int> v[2];
        for (int n = 0; n < N; ++n) ++v[kind[n]][m.predict(&x[size_t(n) * W])];
        auto top = [](const std::map<int32_t, int>& q) { return std::max_element(q.begin(), q.end(), [](auto& a, auto& b) { return a.second < b.second; })->first; };
        small.insert(top(v[0])); big.insert(top(v[1]));
    }
    CHECK(bad == 0 && big.size() == 1 && small.size() == 1 && *big.begin() != *small.begin(), "重新建模 40 次，大单元用过 %zu 个编号、小单元 %zu 个", big.size(), small.size());
}

static void t_switch() {
    std::printf("换算法不丢峰、新旧单元不混计\n");
    const int C = 8;
    std::vector<WaveformBlock> data;
    Synth y(C, 5, 30, 3);
    for (int i = 0; i < 234 * 8; ++i) data.push_back(y.block());
    std::vector<float> thr(C, -25);
    size_t n0 = 0, n1 = 0;
    { OnlineSorter s; for (auto& b : data) n0 += s.process_block(b, thr).size(); }
    { auto s = std::make_unique<OnlineSorter>();
      for (size_t i = 0; i < data.size(); ++i) {
          if (i % 101 == 100) { auto n = std::make_unique<OnlineSorter>(); n->adopt_stream(*s); s = std::move(n); }
          n1 += s->process_block(data[i], thr).size(); } }
    CHECK(n0 == n1 && n0 > 1000, "不切换检出 %zu，中途切换 %zu 次后仍检出 %zu", n0, data.size() / 101, n1);

    auto st = std::make_shared<app::StateStore>(C);
    auto src = std::make_unique<QueueSource>(C); auto* q = src.get();
    app::Worker w(st, std::move(src));
    w.set_auto_threshold(true); w.start();
    for (auto& b : data) q->push(b);
    settle(q);
    const int64_t before = st->total_spikes(); const int seg = st->segment();
    w.set_sorter(ClusterMethod::Bayes, 4);
    CHECK(before > 1000 && st->total_spikes() == 0 && st->segment() == seg + 1, "换算法后开新段：旧段 %lld 个峰不带入", (long long)before);
    int64_t sum = 0, tot = 0;
    for (auto& b : data) { b.timestamp_start += y.t; q->push(b); }
    settle(q);
    for (int c = 0; c < C; ++c) { for (auto& u : st->channel_unit_counts(c)) sum += u.second; tot += st->channel_spike_count(c); }
    CHECK(sum == tot && tot == st->total_spikes() && tot > 1000, "各单元之和 %lld = 通道峰数 %lld", (long long)sum, (long long)tot);
}

static SpikeSnippet at(int64_t ts, int ch, int uid = 1) {
    SpikeSnippet s; s.timestamp = ts; s.channel_index = ch; s.unit_id = uid;
    s.waveform_uv.assign(60, 0.f); s.waveform_uv[20] = -60; return s;
}
static WaveformBlock quiet(int64_t ts, int C, int n = 128) {
    WaveformBlock b; b.num_channels = C; b.block_len = n; b.timestamp_start = ts;
    b.samples_uv.assign(size_t(C) * n, 0.f); for (int c = 0; c < C; ++c) b.channel_indices.push_back(c); return b;
}

static void t_rates() {
    std::printf("发放率按样本时钟算\n");
    app::StateStore st(1);
    // 1 秒数据、10 个峰，一口气灌进去（模拟追赶积压）
    for (int64_t t = 0; t < 30000; t += 128) {
        st.record_block(quiet(t, 1));
        std::vector<SpikeSnippet> s;
        for (int64_t k = t; k < t + 128; ++k) if (k % 3000 == 100) s.push_back(at(k, 0));
        st.record_snippets(s, 128);
    }
    CHECK(std::fabs(st.channel_rate(0) - 10) < 0.5, "开头 1 秒 10 个峰显示 %.1f Hz（原来固定除以 2 秒，会显示 5）", st.channel_rate(0));
    // 停止后重新采集，时间戳从 0 开始：不产生负间隔，也不算成同一轮
    const int run = st.run_index();
    st.record_block(quiet(0, 1)); st.record_snippets({at(50, 0)}, 128);
    CHECK(st.run_index() == run + 1, "重新开始采集记为新一轮");
    const auto u = st.unit_summaries(0);
    CHECK(u.size() == 1 && u[0].isi_short == 0, "跨轮次不计入短间隔");
}

static void t_grading() {
    std::printf("发放率分母与合格评定\n");
    // 单元 10 秒后才出现（模型刚拟合好），真实 5 Hz
    app::StateStore st(1);
    std::mt19937 rng(1); std::exponential_distribution<double> gap(5.0);
    double next = 10.0;
    for (int64_t t = 0; t < 30000 * 30; t += 128) {
        st.record_block(quiet(t, 1)); std::vector<SpikeSnippet> s;
        while (next * 30000 < t + 128) { s.push_back(at(static_cast<int64_t>(next * 30000), 0)); next += 0.001 + gap(rng); }
        st.record_snippets(s, 128);
    }
    const float hz = st.unit_summaries(0)[0].rate_hz;
    CHECK(std::fabs(hz - 5) < 1.0, "第 10 秒才出现的 5 Hz 单元，30 秒时显示 %.2f Hz", hz);
    // 丢掉一半数据块，最近 2 秒发放率仍接近真值
    app::StateStore lost(1);
    for (int64_t b = 0; b < 1400; ++b) {
        if (b % 8 >= 4) continue;
        std::vector<SpikeSnippet> s;
        for (int64_t k = b * 128; k < b * 128 + 128; ++k) if (k % 1500 == 7) s.push_back(at(k, 0));
        lost.record_block(quiet(b * 128, 1)); lost.record_snippets(s, 128);
    }
    CHECK(std::fabs(lost.channel_rate(0) - 20) < 4, "真值 20 Hz、丢一半块时显示 %.1f Hz", lost.channel_rate(0));
    // 低发放率混合：随机放电 1 Hz × 60 秒，证据不足就不能评合格
    int good = 0, undecided = 0;
    for (int rep = 0; rep < 200; ++rep) {
        std::exponential_distribution<double> e(1.0); app::UnitEvidence v; double t = 0, last = -1;
        while ((t += e(rng)) < 60) { if (last >= 0 && t - last < 0.001) continue; if (last >= 0) { ++v.isi_pairs; v.isi_short += t - last < 0.002; } last = t; ++v.count; }
        v.snr = 10; v.threshold_sigmas = 4.5f; v.rate_hz = 1; float ratio; const auto g = app::grade_unit(v, ratio);
        good += g == app::UnitGrade::Good; undecided += g == app::UnitGrade::Provisional || g == app::UnitGrade::Insufficient;
    }
    CHECK(good == 0 && undecided > 190, "1 Hz 随机放电 60 秒 × 200 次：评合格 %d 次，暂定或样本不足 %d 次", good, undecided);
}

static void t_bad() {
    std::printf("坏道单独列出，不进平均值；纯噪声不评为合格\n");
    const int C = 16;
    Synth y(C, 5, 20, 5);
    y.gain[3] = 8.f; y.gain[7] = 0.01f;
    auto st = std::make_shared<app::StateStore>(C);
    auto src = std::make_unique<QueueSource>(C); auto* q = src.get();
    app::Worker w(st, std::move(src));
    w.set_auto_threshold(false); w.set_threshold(-22.5f); w.start();
    for (int i = 0; i < 234 * 12; ++i) q->push(y.block());
    settle(q);
    const auto g = st->compute_stats();
    CHECK(st->channel_bad(3) && st->channel_bad(7) && g.abnormal_channels == 2, "识别出高噪声道和无信号道，共 %d 条", g.abnormal_channels);
    CHECK(g.good_spikes == g.total_spikes - st->channel_spike_count(3) - st->channel_spike_count(7) && g.total_spikes > g.good_spikes,
          "好道 %lld 个峰，全部 %lld 个", (long long)g.good_spikes, (long long)g.total_spikes);
    CHECK(std::fabs(g.global_noise - 5) < 0.4, "噪声中位数 %.2f µV（真值 5）", g.global_noise);
    CHECK(g.units_good + g.units_provisional >= C, "好道上合格 %d 个、暂定 %d 个", g.units_good, g.units_provisional);

    // 接头松掉、没接电极占到一半以上时，好道不能被连累
    auto judge = [](const std::vector<float>& gain) {
        const int n = static_cast<int>(gain.size());
        auto s3 = std::make_shared<app::StateStore>(n);
        auto src3 = std::make_unique<QueueSource>(n); auto* q3 = src3.get();
        app::Worker w3(s3, std::move(src3)); w3.start();
        Synth z(n, 5, 0, 11); z.gain = gain;
        for (int i = 0; i < 234 * 3; ++i) q3->push(z.block());
        settle(q3);
        std::string o; for (int c = 0; c < n; ++c) o += s3->channel_bad(c) ? 'x' : '.';
        return o;
    };
    std::string got = judge({2, 2, 2, 2, 2, 2, 2, 2, 400, 400, 400, 400, 400, 400, 400, 400});
    CHECK(got == "........xxxxxxxx", "8 道好、8 道松掉乱跳：%s", got.c_str());
    got = judge({2, 1, 2, 3, 2, 60, 60, 60, 60, 60, 60, 60});
    CHECK(got == ".....xxxxxxx", "5 道好、7 道松掉：%s", got.c_str());
    got = judge({.48f, .48f, .48f, .48f, .48f, .48f, .48f, 2, 2, 1, 2, 3});
    CHECK(got == "xxxxxxx.....", "7 道没接电极（2.4 µV）、5 道好：%s", got.c_str());
    got = judge({.8f, .8f, .8f, .8f, .8f, 2.6f, 2.6f, 2.6f, 2.6f, 2.6f, 2.6f, 2.6f, 2.6f, 2.6f, 2.6f, 2.6f});
    CHECK(got == "................", "5 道 4 µV、11 道 13 µV：都是好道 %s", got.c_str());
    got = judge({.5f, .5f, .5f, .5f, .5f, .5f, .5f, 80});
    CHECK(got == ".......x", "7 道 2.5 µV、1 道 400 µV：只有吵的那道坏 %s", got.c_str());
    got = judge({20, 24, 18, 22, 20, 16, 25, 20});
    CHECK(got == "........", "全体噪声都偏大（皮层电极，约 100 µV）时不误判：%s", got.c_str());

    for (float mult : {3.5f, 4.5f}) {
        auto s2 = std::make_shared<app::StateStore>(C);
        auto src2 = std::make_unique<QueueSource>(C); auto* q2 = src2.get();
        app::Worker w2(s2, std::move(src2));
        w2.set_auto_threshold(true); w2.set_threshold_multiplier(mult); w2.start();
        Synth n(C, 5, 0, 9);
        for (int i = 0; i < 234 * 30; ++i) q2->push(n.block());
        settle(q2);
        const auto z = s2->compute_stats();
        CHECK(z.units_good + z.units_provisional == 0, "%.1f 倍噪声阈值，30 秒纯噪声检出 %lld 个假峰，合格 %d、暂定 %d", mult, (long long)z.total_spikes, z.units_good, z.units_provisional);
    }
}

static void t_artifact() {
    std::printf("同步伪迹：多通道同时过阈才剔除，单道大峰保留\n");
    const int C = 32;
    DetectorParams p; p.reject_coincident = true;
    StreamingDetector d(p);
    std::vector<float> thr(C, -30);
    int kept = 0;
    for (int b = 0; b < 40; ++b) {
        auto x = quiet(b * 128, C);
        if (b == 10) for (int c = 0; c < C; ++c) x.row(c)[60 + c % 5] = -400;  // 伪迹
        if (b == 20) x.row(4)[60] = -800;                                      // 单道大峰
        kept += static_cast<int>(d.process_block(x, thr).size());
    }
    CHECK(kept == 1 && d.artifacts_suppressed() == C, "剔除 %lld 个，保留 %d 个", (long long)d.artifacts_suppressed(), kept);

    // 伪迹分两半、相隔 4 点，落在块内任何位置都要整批剔除，且和整段一次算的结果一样。
    int leaked = 0, lost = 0, differ = 0;
    for (int phase = 0; phase < 128; ++phase) {
        const int C2 = 16;
        StreamingDetector split(p), whole(p);
        std::vector<float> th(C2, -30);
        auto all = quiet(0, C2, 128 * 12);
        for (int c = 0; c < 8; ++c) all.row(c)[128 * 5 + phase + (c < 4 ? 0 : 4)] = -100;  // 半数通道
        all.row(13)[128 * 5 + phase + 60] = -90;                                            // 伪迹后 2 毫秒的余波
        all.row(12)[128 * 8 + phase] = -300;                                                // 单道大峰
        std::vector<int64_t> a, b;
        for (int k = 0; k < 12; ++k) {
            auto x = quiet(k * 128, C2);
            for (int c = 0; c < C2; ++c) std::copy(all.row(c) + k * 128, all.row(c) + (k + 1) * 128, x.row(c));
            for (auto& s : split.process_block(x, th)) a.push_back(s.timestamp * 100 + s.channel_index);
        }
        for (auto& s : whole.process_block(all, th)) b.push_back(s.timestamp * 100 + s.channel_index);
        std::sort(a.begin(), a.end()); std::sort(b.begin(), b.end());
        differ += a != b;
        for (auto v : a) leaked += v % 100 < 8 || v % 100 == 13;
        lost += std::none_of(a.begin(), a.end(), [](int64_t v) { return v % 100 == 12; });
    }
    // 伪迹之前 25 点有一个独立峰：余波只能往后剔，不能把前面的峰也带走；分块和整段一致。
    int gone = 0, uneven = 0, back = 0;
    for (int phase = 0; phase < 128; ++phase)
        for (int on = 0; on < 2; ++on) {
            const int C2 = 8;
            DetectorParams q = p; q.reject_coincident = on == 1;
            StreamingDetector split(q), whole(q);
            std::vector<float> th(C2, -50);
            auto all = quiet(0, C2, 128 * 6);
            auto dip = [&](int c, int cross, int peak, float v) { for (int i = cross; i <= peak; ++i) all.row(c)[128 * 2 + phase + i] = -51.0f + (v + 51.0f) * (i - cross) / std::max(1, peak - cross); };
            dip(0, 59, 59, -200);
            for (int c = 2; c < 8; ++c) dip(c, 75, 84, -200);
            dip(1, 77, 78, -120);
            std::vector<int64_t> a, b, order;
            for (int k = 0; k < 6; ++k) {
                auto x = quiet(k * 128, C2);
                for (int c = 0; c < C2; ++c) std::copy(all.row(c) + k * 128, all.row(c) + (k + 1) * 128, x.row(c));
                for (auto& s : split.process_block(x, th)) { a.push_back(s.timestamp * 100 + s.channel_index); order.push_back(s.timestamp); }
            }
            for (auto& s : whole.process_block(all, th)) b.push_back(s.timestamp * 100 + s.channel_index);
            back += !std::is_sorted(order.begin(), order.end());
            std::sort(a.begin(), a.end()); std::sort(b.begin(), b.end());
            uneven += a != b;
            gone += std::none_of(a.begin(), a.end(), [](int64_t v) { return v % 100 == 0; });
        }
    CHECK(gone == 0 && uneven == 0 && back == 0, "伪迹前的独立峰：误删 %d 次；与整段不同 %d 次；输出时间倒退 %d 次（剔除开、关各 128 种相位）", gone, uneven, back);
    CHECK(leaked == 0 && lost == 0 && differ == 0, "128 种块内相位：漏剔 %d 个、误删单道大峰 %d 次、与整段结果不同 %d 次", leaked, lost, differ);
}

// 每秒一次电刺激：双相脉冲打满量程，随后几毫秒回落（ring：回落时来回振荡）；各道幅度不同。
static void add_stim(WaveformBlock& b, bool ring) {
    for (int i = 0; i < b.block_len; ++i) {
        const double ms = ((b.timestamp_start + i) % 30000) / 30.0;
        if (b.timestamp_start + i < 30000 || ms > 12) continue;
        for (int c = 0; c < b.num_channels; ++c) {
            const double far = 1.0 / (1 + 0.1 * c);
            b.row(c)[i] += static_cast<float>(far * (ms < .2 ? -6000 : ms < .4 ? 6000 : 1500 * std::exp(-(ms - .4) / 1.5) * (ring ? std::cos((ms - .4) * 2.2) : 1.0)));
        }
    }
}

static void t_stim() {
    std::printf("边刺激边分选\n");
    const int C = 8;
    for (int reject = 0; reject < 2; ++reject) {
        OnlineSorter s; s.set_coincident_rejection(reject == 1);
        Synth y(C, 5, 20, 17);
        std::vector<float> thr(C, -22.5f);
        std::map<std::pair<int, int>, std::array<int, 2>> vote;
        std::vector<SpikeSnippet> all;
        for (int i = 0; i < 234 * 40; ++i) {
            auto b = y.block(); add_stim(b, reject == 1);
            auto o = s.process_block(b, thr);
            if (i % 16 == 0) s.wait_fit();
            for (auto& x : o) if (x.timestamp > 15 * 30000) all.push_back(std::move(x));
        }
        std::vector<std::vector<Truth>> by(C);
        for (auto& t : y.truth) by[t.ch].push_back(t);
        size_t hit = 0, agree = 0, tail = 0;
        for (auto& x : all) {
            bool real = false;
            for (auto& t : by[x.channel_index])
                if (std::llabs(t.ts - x.timestamp) <= 8) { real = true; ++hit; if (x.unit_id) vote[{x.channel_index, x.unit_id}][t.k]++; break; }
            tail += !real && x.timestamp % 30000 < 150;
        }
        for (auto& v : vote) agree += std::max(v.second[0], v.second[1]);
        CHECK(agree > 0.93 * hit, "%s：两类放电归类一致 %.1f%%", reject ? "伪迹带余振，开抑制同步伪迹" : "单个大伪迹，没开抑制", 100.0 * agree / hit);
        if (reject) CHECK(tail == 0, "刺激后 5 毫秒内的余波也没留下（剩 %zu 个）", tail);
    }
    // 停采再开，时间戳从头计：旧的截止时刻不能把新数据挡掉
    DetectorParams p; p.reject_coincident = true; StreamingDetector d(p);
    std::vector<float> thr(C, -30); int kept = 0;
    for (int b = 0; b < 20; ++b) { auto x = quiet(9000000 + b * 128, C); if (b == 19) for (int c = 0; c < C; ++c) x.row(c)[30] = -400; d.process_block(x, thr); }
    for (int b = 0; b < 400; ++b) { auto x = quiet(b * 128, C); if (b % 4 == 2) x.row(b / 4 % C)[60] = -200; kept += static_cast<int>(d.process_block(x, thr).size()); }
    CHECK(kept == 100, "停采前最后一下是伪迹，重新采集后 100 个放电检出 %d 个", kept);
}

// 单元对号与被剪掉的小组：直接喂构造好的波形。
static void t_model() {
    std::printf("重新建模时的单元编号\n");
    const int W = 60;
    std::mt19937 rng(4);
    std::normal_distribution<float> g(0, 4.0f);
    auto shape = [](int i) { return std::exp(-0.5 * std::pow((i - 20) / 3.0, 2)); };
    auto make = [&](std::vector<std::pair<float, int>> parts) {
        std::vector<float> x;
        for (auto& p : parts) for (int n = 0; n < p.second; ++n) for (int i = 0; i < W; ++i) x.push_back(static_cast<float>(p.first * shape(i)) + g(rng));
        return x;
    };
    auto center = [&](float amp) { std::vector<float> v(W); for (int i = 0; i < W; ++i) v[i] = static_cast<float>(amp * shape(i)); return v; };
    auto uid_of = [&](const FitResult& r, float amp) { int best = -1; float d = 1e9f; for (auto& c : r.unit_centers) if (std::fabs(c.second[20] - amp) < d) { d = std::fabs(c.second[20] - amp); best = c.first; } return best; };
    const std::vector<UnitCenter> prev = {{1, center(-175)}, {2, center(-100)}};
    const auto grown = fit_model(make({{-240, 256}, {-140, 256}}), 512, W, ClusterMethod::Kmeans, 2, prev, 3);
    CHECK(uid_of(grown, -240) == 1 && uid_of(grown, -140) == 2, "两个单元一起变大，编号仍是 U1、U2（得到 U%d、U%d）", uid_of(grown, -240), uid_of(grown, -140));
    const auto swapped = fit_model(make({{-100, 256}, {-55, 256}}), 512, W, ClusterMethod::Kmeans, 2, prev, 3);
    CHECK(uid_of(swapped, -100) == 2, "大的消失、来了个更小的：没变的那个仍是 U2（得到 U%d）", uid_of(swapped, -100));
    const auto rare = fit_model(make({{-100, 253}, {-180, 254}, {-400, 5}}), 512, W, ClusterMethod::Bayes, 4, {}, 1);
    float worst = 0;
    for (auto& c : rare.unit_centers) worst = std::max(worst, std::min(std::fabs(c.second[20] + 100), std::fabs(c.second[20] + 180)));
    CHECK(rare.unit_centers.size() == 2 && worst < 3, "被剪掉的稀有组不混进正常模板（偏 %.1f µV）", worst);
}

static void t_trigger() {
    std::printf("放电触发\n");
    app::BurstTrigger t; t.configure({3, 3, 0.5, 1.0});
    bool on = false; int64_t first = -1, last = -1;
    for (int64_t now = 128; now < 30000 * 6; now += 128) {
        std::vector<std::pair<int64_t, int>> ev;
        if (now < 60000 && now % 6400 == 0) ev.emplace_back(now, 0);           // 只有一道在放电
        if (now >= 60000 && now < 75000 && now % 1280 == 0) for (int c = 0; c < 4; ++c) ev.emplace_back(now, c);
        on = t.update(ev, now, 30000);
        if (on && first < 0) first = now;
        if (on) last = now;
    }
    CHECK(first >= 60000 && first < 65000, "一道放电不触发；四道同时放电后 %.0f 毫秒触发", (first - 60000) / 30.0);
    CHECK(!on && last > 75000 && last < 75000 + 60000, "放电停止后 %.2f 秒结束", (last - 75000) / 30000.0);
}

// 写盘线程和分选线程各走各的快慢，触发都要录在实际发生的地方。
static void t_edges() {
    std::printf("放电触发传给写盘线程\n");
    SorterTriggerQueue q;
    auto walk = [&](std::vector<int64_t> blocks) {  // 依次读这些块，返回开始、结束各落在哪个时刻
        std::vector<int64_t> at; bool in = false;
        for (int64_t b : blocks) {
            const int i = in ? q.findEnd(static_cast<uint32_t>(b), 128) : q.findBegin(static_cast<uint32_t>(b), 128);
            if (i != SorterTriggerQueue::NotFound) { at.push_back(b + i); in = !in; }
        }
        return at;
    };
    std::vector<int64_t> all; for (int64_t b = 0; b < 128 * 100; b += 128) all.push_back(b);
    q.start(1); q.push(5000, true, 1); q.push(9000, false, 1);  // 写盘落后：开始和结束都已经在队里
    auto at = walk(all);
    CHECK(at == std::vector<int64_t>({5000, 9000}), "写盘线程落后时，仍在第 5000 点开始、第 9000 点结束（%lld、%lld）", at.size() > 0 ? (long long)at[0] : -1LL, at.size() > 1 ? (long long)at[1] : -1LL);
    q.start(1); for (int k = 0; k < 3; ++k) { q.push(1000 + 3000 * k, true, 1); q.push(2000 + 3000 * k, false, 1); }
    CHECK(walk(all).size() == 6, "积压期间三次独立触发，一次不少");
    q.start(1); q.push(100, true, 1); q.push(200, false, 1);
    at = walk({6400, 6528, 6656});
    CHECK(at.size() == 2 && at[0] == 100, "分选落后时，触发仍报在真正发生的第 100 点（得到 %lld），预录从那里往前取", at.empty() ? -1LL : (long long)at[0]);
    q.start(1); q.push(2147483600LL, true, 1); q.push(2147483600LL + 300, false, 1);
    CHECK(walk({2147483520LL, 2147483648LL, 2147483776LL}).size() == 2, "时间戳跨过 32 位有符号边界也认得");
    q.push(1, true, 1); q.start(2);
    CHECK(q.findBegin(0, 128) == SorterTriggerQueue::NotFound, "新一轮采集不留上一轮的触发");
    q.push(1800192, true, 1); q.push(30080, true, 2); q.push(75008, false, 2);  // 分选还在处理上一轮的积压
    at.clear(); for (int64_t b = 0; b < 80000 && at.empty(); b += 128) { const int i = q.findBegin(static_cast<uint32_t>(b), 128); if (i != SorterTriggerQueue::NotFound) at.push_back(b + i); }
    CHECK(at == std::vector<int64_t>({30080}), "上一轮迟到的触发不算数，挡不住这一轮第 30080 点的放电");
    q.stop(); q.push(5, true, 2);
    CHECK(q.findBegin(0, 128) == SorterTriggerQueue::NotFound, "停下以后再来的触发不收");
}

// 换头台：读线程已经在送新通道表的数据，界面还没换表。
static void t_rescan() {
    std::printf("换头台时的数据归属\n");
    auto st = std::make_shared<app::StateStore>(1); st->set_channels({"A-000"}, 30000);
    auto src = std::make_unique<QueueSource>(1); auto* q = src.get(); app::Worker w(st, std::move(src));
    w.set_auto_threshold(false); w.set_threshold(-50); w.accept_layout(1); w.start();
    auto feed = [&](int64_t from, int n, int layout, bool spike) {
        for (int i = 0; i < n; ++i) { auto b = quiet(from + i * 128, 1); b.layout = layout; if (spike && i % 4 == 2) b.row(0)[60] = -200; q->push(std::move(b)); }
    };
    feed(0, 200, 1, false);
    settle(q);
    feed(200 * 128, 200, 2, true);  // 新表的数据先到
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const auto before = st->total_spikes();
    const auto name = st->channel_name(0);
    w.change_layout(2, {"B-000"}, 30000);
    settle(q);
    CHECK(before == 0 && name == "A-000" && st->channel_name(0) == "B-000" && st->total_spikes() > 10, "新通道的峰没有记到 A-000（%lld 个），换表后记到 B-000（%lld 个）", (long long)before, (long long)st->total_spikes());
    feed(400 * 128, 100, 1, true);  // 迟到的旧表数据
    const auto n = st->total_spikes();
    settle(q);
    CHECK(st->total_spikes() == n, "迟到的旧通道数据整块丢掉");
}

// 停下再开：分选可能还在处理上一轮的积压，触发要说清是哪一轮的。
static void t_runs() {
    std::printf("两轮采集之间的触发\n");
    auto st = std::make_shared<app::StateStore>(1); st->set_channels({"A-000"}, 30000);
    auto src = std::make_unique<QueueSource>(1); auto* q = src.get(); app::Worker w(st, std::move(src));
    w.set_auto_threshold(false); w.set_threshold(-50);
    std::mutex m; std::vector<std::pair<bool, int>> got;
    std::mt19937 rng(5); std::normal_distribution<float> hiss(0, 6);  // 没有底噪会被判成坏道，不参与触发
    app::BurstConfig cfg; cfg.min_channels = 1;
    w.set_burst_trigger(true, cfg, [&](bool on, int64_t, int run) { std::lock_guard<std::mutex> lk(m); got.push_back({on, run}); });
    w.start();
    auto feed = [&](int64_t from, int n, int run, bool spike) {
        for (int i = 0; i < n; ++i) { auto b = quiet(from + i * 128, 1); b.run = run; for (int k = 0; k < 128; ++k) b.row(0)[k] = hiss(rng); if (spike && i % 4 == 2) b.row(0)[60] = -200; q->push(std::move(b)); }
    };
    feed(0, 200, 1, false); feed(200 * 128, 60, 1, true);      // 第一轮停在放电中途
    feed(260 * 128, 300, 2, false); feed(560 * 128, 60, 2, true);
    settle(q);
    std::lock_guard<std::mutex> lk(m);
    CHECK(got == (std::vector<std::pair<bool, int>>{{true, 1}, {true, 2}}), "两轮各触发一次，第一轮没完的放电不带进第二轮（收到 %zu 个边沿）", got.size());
}

static void t_log() {
    std::printf("事件落盘\n");
    const std::string path = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : ".") + "/spikesort_log_test.csv";
    app::SpikeLog log;
    CHECK(log.start(std::fopen(path.c_str(), "wb"), {"A-000", "B-031"}, 30000), "能打开文件");
    std::vector<app::SpikeRow> rows(1000);
    for (int i = 0; i < 1000; ++i) { rows[i].timestamp = i * 30; rows[i].channel = i % 2; rows[i].unit = 1; rows[i].peak_uv = -50.f; rows[i].sigma_uv = 5.f; rows[i].threshold_uv = -22.5f; }
    log.label_segment(1, "PCA + GMM"); log.label_segment(2, "PCA + Bayesian EM");
    for (int k = 0; k < 100; ++k) { if (k == 60) for (auto& x : rows) x.segment = 2; log.push(log.session(), rows, rows[0].segment, 0, 0); }
    const int session = log.session();
    log.stop();
    log.push(session, rows, 2, 0, 0);  // 停止之后才到的一批，整批不收
    const std::string table = path + ".sum";
    CHECK(log.write_summary(std::fopen(table.c_str(), "wb")), "汇总表写成");
    { std::ifstream t(table); std::string l; std::getline(t, l); long long total = 0; int lines = 0; bool labelled = true;
      while (std::getline(t, l)) { std::stringstream ss(l); std::string f[5]; for (auto& x : f) std::getline(ss, x, ','); total += std::atoll(f[4].c_str());
          labelled = labelled && f[1] == (f[0] == "1" ? "PCA + GMM" : "PCA + Bayesian EM"); ++lines; }
      CHECK(lines == 4 && total == 100000 && labelled, "换算法前后两段都在表里：%d 行，峰数合计 %lld，与 CSV 一致", lines, total); }
    std::remove(table.c_str());
    std::ifstream f(path, std::ios::binary); std::string line; int n = 0; std::string second;
    while (std::getline(f, line)) { if (n == 2) second = line; ++n; }
    CHECK(n == 100001 && log.written() == 100000 && log.dropped() == 0, "写入 10 万条，文件 %d 行", n);
    CHECK(second == "1,1,30,0.001000,B-031,1,-50.00", "第二条内容：%s", second.c_str());
    std::remove(path.c_str());
}

static void t_clock() {
    std::printf("RHX 32 位时间戳\n");
    app::ClockUnwrap c; int64_t t = 0; bool steady = true;
    for (int k = 0; k < 2400; ++k) { const int64_t x = c.next(static_cast<uint32_t>(-150000 + k * 128), 128); steady = steady && x == -150000 + k * 128; t = x; }
    CHECK(steady && t > 0, "触发录制的文件从 −5 秒连续走到 +%.1f 秒", t / 30000.0);
    c.reset(); steady = true; const uint32_t near = 0xFFFFFFFFu - 1000; int64_t first = c.next(near, 128);
    for (int k = 1; k < 40; ++k) steady = steady && c.next(near + k * 128u, 128) == first + k * 128;
    CHECK(steady, "回绕处仍连续");
    CHECK(c.next(0, 128) == 0, "重新开始采集从 0 起算");
}

static std::vector<std::vector<std::string>> read_csv(const std::string& path) {
    std::vector<std::vector<std::string>> rows; std::ifstream f(path); std::string l;
    while (std::getline(f, l)) { rows.emplace_back(); std::stringstream ss(l); std::string x; while (std::getline(ss, x, ',')) rows.back().push_back(x); }
    return rows;
}

static void t_summary() {
    std::printf("汇总表与界面口径一致\n");
    const std::string dir = std::getenv("TMPDIR") ? std::getenv("TMPDIR") : ".", ev = dir + "/ss_ev.csv", su = dir + "/ss_su.csv";
    const int C = 2; auto st = std::make_shared<app::StateStore>(C);
    auto src = std::make_unique<QueueSource>(C); auto* q = src.get(); app::Worker w(st, std::move(src));
    w.set_auto_threshold(true); w.set_threshold_multiplier(4.5f); w.start();
    w.log()->start(std::fopen(ev.c_str(), "wb"), st->channel_names(), 30000);
    Synth y(C, 5, 30, 21);
    for (int i = 0; i < 234 * 40; ++i) {
        auto b = y.block();
        if (i > 3000 && i % 64 >= 32) continue;  // 中途开始丢一半
        q->push(std::move(b));
        if (i == 234 * 8) {  // 数据灌得比实时快得多，等后台把模型建好再继续，结果不看机器快慢
            settle(q);
            for (int k = 0; k < 2000 && st->unit_summaries(0).size() < 3; ++k) { q->push(y.block()); settle(q); }
        }
    }
    settle(q);
    std::map<int, float> screen; for (auto& u : st->unit_summaries(0)) if (u.uid) screen[u.uid] = u.rate_hz;
    w.log()->stop(); CHECK(w.log()->write_summary(std::fopen(su.c_str(), "wb")), "写成");
    double worst = 0; int seen = 0;
    for (auto& r : read_csv(su)) if (r.size() > 7 && r[2] == "CH0" && std::atoi(r[3].c_str()) > 0 && std::atoi(r[4].c_str()) > 100) { ++seen; worst = std::max(worst, std::fabs(std::atof(r[7].c_str()) / screen[std::atoi(r[3].c_str())] - 1)); }
    CHECK(seen >= 2 && worst < 0.05, "丢一半数据块时，%d 个单元的发放率与界面最多差 %.1f%%", seen, 100 * worst);
    // 重新扫描头台后，段号重置，算法名仍要对
    w.set_sorter(ClusterMethod::Kmeans, 4);
    st->set_channels({"A-000", "A-001"}, 30000); w.reset_data();
    w.log()->start(std::fopen(ev.c_str(), "wb"), st->channel_names(), 30000);
    for (int i = 0; i < 234 * 5; ++i) q->push(y.block());
    settle(q); w.log()->stop(); w.log()->write_summary(std::fopen(su.c_str(), "wb"));
    const auto rows = read_csv(su); bool named = rows.size() > 1;
    for (size_t i = 1; i < rows.size(); ++i) named = named && rows[i][1].find("K-means") != std::string::npos;
    CHECK(named, "重新扫描后汇总表算法列：%s", rows.size() > 1 ? rows[1][1].c_str() : "空");
    std::remove(ev.c_str()); std::remove(su.c_str());
}

// 同一批事件分别进界面和 CSV 汇总：中间缺一块，间隔数和发放率两边都要一样。
static void t_gap_summary() {
    std::printf("缺一个数据块时，汇总表与界面的间隔数、发放率一致\n");
    const std::string dir = std::getenv("TMPDIR") ? std::getenv("TMPDIR") : ".", ev = dir + "/ss_gap_ev.csv", su = dir + "/ss_gap_su.csv";
    app::StateStore st(1);
    app::SpikeLog log;
    log.start(std::fopen(ev.c_str(), "wb"), st.channel_names(), 30000);
    for (int i = 0; i < 480; ++i) {
        if (i == 200) continue;
        auto b = quiet(i * 128, 1);
        st.record_block(b);
        std::vector<SpikeSnippet> sn;
        std::vector<app::SpikeRow> rows;
        if (i == 120 || i == 199 || i == 201 || i == 420)
            for (int u = 0; u < 2; ++u) {
                SpikeSnippet s; s.timestamp = i * 128 + 10 + u; s.unit_id = u; s.waveform_uv.assign(60, -50.f); sn.push_back(s);
            }
        st.record_snippets(sn, 128);
        for (auto& s : sn) {
            app::SpikeRow r; r.timestamp = s.timestamp; r.unit = s.unit_id; r.peak_uv = -50; r.segment = st.segment();
            r.run = st.run_index(); r.span = st.span_index(); r.exposure = st.sorted_samples(); rows.push_back(r);
        }
        log.push(log.session(), rows, st.segment(), st.sorted_samples(), 128);
    }
    log.stop(); log.write_summary(std::fopen(su.c_str(), "wb"));
    const auto csv = read_csv(su); const auto ui = st.unit_summaries(0);
    bool ok = csv.size() == 3 && ui.size() == 2;
    for (size_t k = 0; ok && k < 2; ++k)
        ok = std::atoi(csv[k + 1][13].c_str()) == ui[k].isi_pairs && ui[k].isi_pairs == 2 && std::fabs(std::atof(csv[k + 1][7].c_str()) - ui[k].rate_hz) < 0.002;
    CHECK(ok, "U0、U1 都是 2 对间隔；发放率界面 %.3f / %.3f Hz，汇总表 %s / %s Hz", ui[0].rate_hz, ui[1].rate_hz,
          csv.size() > 2 ? csv[1][7].c_str() : "?", csv.size() > 2 ? csv[2][7].c_str() : "?");
    std::remove(ev.c_str()); std::remove(su.c_str());
}

static void t_map() {
    std::printf("电极构型表\n");
    app::ChannelMap m; std::string err;
    CHECK(m.parse("\xEF\xBB\xBF原生通道名,器件,x,y,来源\r\nA-000,样件,0,0,\"合成,示意\"\r\na-001,样件,100,-20.5,合成\r\n", err), "中文表头、带引号字段能读");
    CHECK(m.size() == 2 && m.find("A-001") && m.find("A-001")->y == -20.5, "通道名不分大小写");
    CHECK(!m.parse("原生通道名,x,y\nA-000,0,0\nA-000,1,1\n", err) && m.size() == 2, "重复通道整表拒绝，原表保留：%s", err.c_str());
    CHECK(!m.parse("原生通道名,x,y\nA-000,,0\n", err), "空坐标拒绝：%s", err.c_str());
}

void t_correlograms();
void t_peri_stimulus();
void t_response_store();
void t_live_views();
void t_spectrum();
void t_wide_and_layout();
void t_review_cases();

// 不带参数跑全部；带组名（可多个）只跑那几组，run_tests.sh 用它并行。
int main(int argc, char** argv) {
    const std::vector<std::pair<std::string, void (*)()>> groups = {
        {"lifetime", t_lifetime}, {"accuracy", t_accuracy}, {"identity", t_identity}, {"switch", t_switch}, {"rates", t_rates},
        {"grading", t_grading}, {"bad", t_bad}, {"artifact", t_artifact}, {"stim", t_stim}, {"trigger", t_trigger}, {"edges", t_edges}, {"rescan", t_rescan}, {"runs", t_runs}, {"log", t_log},
        {"clock", t_clock}, {"summary", t_summary}, {"gap", t_gap_summary}, {"map", t_map}, {"correlograms", t_correlograms},
        {"peri", t_peri_stimulus}, {"response", t_response_store}, {"live", t_live_views}, {"spectrum", t_spectrum}, {"wide", t_wide_and_layout}, {"review", t_review_cases}, {"model", t_model},
    };
    if (argc == 2 && std::string(argv[1]) == "--list") {
        for (const auto& g : groups) std::printf("%s\n", g.first.c_str());
        return 0;
    }
    int ran = 0;
    for (const auto& g : groups) {
        bool want = argc < 2;
        for (int i = 1; i < argc; ++i) want = want || g.first == argv[i];
        if (want) { g.second(); ++ran; }
    }
    if (ran == 0) { std::printf("没有这个组\n"); return 2; }
    std::printf(failures ? "\n%d 项失败\n" : "\n全部通过\n", failures);
    return failures ? 1 : 0;
}
