// 分析与显示数据的回归测试：全部用手工构造、答案已知的数据。由 core_tests.cpp 的 main() 调用。
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>

#include "analysis.h"
#include "channel_map.h"
#include "state_store.h"

extern int failures;
#define CHECK(cond, ...) do { const bool ok_ = (cond); if (!ok_) ++failures; \
    std::printf("  [%s] ", ok_ ? "通过" : "失败"); std::printf(__VA_ARGS__); std::printf("\n"); } while (0)

using namespace app;

namespace {
constexpr double kFs = 30000.0;

// 只喂状态仓：每块 128 点，给定放电时刻和数字输入电平。
struct Feeder {
    StateStore& st;
    int channels;
    int64_t t = 0;
    std::vector<std::pair<int64_t, int>> spikes{};  // (时刻, 通道)，已排序
    size_t next = 0;
    std::function<uint16_t(int64_t)> din = [](int64_t) { return uint16_t{0}; };
    void run(int64_t until) {
        while (t < until) {
            sorter::WaveformBlock b;
            b.num_channels = channels;
            b.block_len = 128;
            b.timestamp_start = t;
            for (int c = 0; c < channels; ++c) b.channel_indices.push_back(c);
            b.samples_uv.assign(size_t(channels) * 128, 0.0f);
            for (int i = 0; i < 128; ++i) b.digital_in.push_back(din(t + i));
            st.record_block(b);
            // 检波器要多等约 73 点才吐出峰，这里照样晚一块给。
            std::vector<sorter::SpikeSnippet> out;
            while (next < spikes.size() && spikes[next].first < t) {
                sorter::SpikeSnippet s;
                s.timestamp = spikes[next].first;
                s.channel_index = spikes[next].second;
                s.unit_id = 1;
                s.waveform_uv.assign(60, 0.0f);
                s.waveform_uv[20] = -80.0f;
                out.push_back(std::move(s));
                ++next;
            }
            st.record_snippets(out, 128);
            t += 128;
        }
    }
};
}  // namespace

void t_correlograms() {
    std::printf("间隔直方图、自相关、互相关\n");
    std::vector<int64_t> a;
    for (int i = 0; i < 1000; ++i) a.push_back(int64_t(i) * 300);  // 每 10 ms 一次
    const auto isi = isi_histogram(a, kFs, 1.0, 50.0);
    CHECK(isi.size() == 50 && isi[10] == 999, "规则 100 Hz：999 个间隔全落在 10–11 ms 格（实得 %d）", isi[10]);
    const auto ac = correlogram(a, a, kFs, 25.0, 1.0, true);
    int sum = 0;
    for (int v : ac) sum += v;
    CHECK(ac.size() == 50 && ac[35] == 999 && ac[15] == 999 && ac[25] == 0,
          "自相关在 ±10 ms 各 999、0 处为 0（%d / %d / %d）", ac[15], ac[35], ac[25]);
    CHECK(sum == 2 * 999 + 2 * 998, "±25 ms 内共 %d 对，应为 %d", sum, 2 * 999 + 2 * 998);
    std::vector<int64_t> b;
    for (int64_t t : a) b.push_back(t + 90);  // 晚 3 ms
    const auto cc = correlogram(a, b, kFs, 5.0, 1.0, false);
    CHECK(cc[5 + 3] == 1000, "b 比 a 晚 3 ms：峰在 +3 ms 格，%d 对", cc[8]);
}

void t_peri_stimulus() {
    std::printf("刺激响应\n");
    std::vector<int64_t> trig, spk;
    for (int i = 0; i < 40; ++i) {
        trig.push_back(30000 + int64_t(i) * 30000);
        spk.push_back(trig.back() + 30 * 12 + 15);  // 触发后 12.5 ms
    }
    const auto r = peri_stimulus(spk, trig, kFs, 25, 100, 2);
    CHECK(r.counts.size() == 125 && r.counts[25 + 6] == 40, "40 次触发、每次 12.5 ms 后放电：12–14 ms 格计 %d", r.counts[31]);
    std::vector<uint32_t> c(r.counts.begin(), r.counts.end());
    const auto s = summarize_response(c.data(), 125, 40, 25, 2, 2);
    CHECK(s.valid && std::fabs(s.peak_ms - 13.0f) < 1e-3 && std::fabs(s.peak_hz - 500.0f) < 0.5f && s.baseline_hz == 0,
          "峰在 %.1f ms、%.0f Hz，基线 %.1f Hz", s.peak_ms, s.peak_hz, s.baseline_hz);
    c[25] = 400;  // 0–2 ms 的刺激伪迹
    CHECK(std::fabs(summarize_response(c.data(), 125, 40, 25, 2, 2).peak_ms - 13.0f) < 1e-3, "遮挡 2 ms 后，0 ms 处的伪迹不当成响应");
    CHECK(!summarize_response(c.data(), 125, 4, 25, 2, 2).valid, "触发不到 5 次不给结论");
    // 与刺激无关的随机放电，1000 次里误报「有响应」应不超过约 1%；真有响应时要报得出来。
    std::mt19937 rng(11);
    int wrong = 0, found = 0;
    for (int rep = 0; rep < 1000; ++rep) {
        std::poisson_distribution<int> base(rep % 2 ? 0.4 : 4.0);
        std::vector<uint32_t> q(125);
        for (auto& v : q) v = base(rng);
        wrong += summarize_response(q.data(), 125, 100, 25, 2, 2).chance < 0.01f;
        q[33] += rep % 2 ? 8 : 20;
        found += summarize_response(q.data(), 125, 100, 25, 2, 2).chance < 0.01f;
    }
    CHECK(wrong <= 25, "纯随机 1000 次，误报 %d 次", wrong);
    CHECK(found >= 990, "真有响应 1000 次，报出 %d 次", found);
    // 界面上写着「碰巧的可能不到 1%」，那么各种放电密度下误报率都要守住 1%（基线只有 5 格，估得最不准）。
    double worst = 0;
    for (double mean : {1.0, 3.0, 10.0, 20.0, 800.0}) {
        std::poisson_distribution<int> d(mean);
        int bad = 0;
        const int reps = 20000;
        for (int rep = 0; rep < reps; ++rep) {
            uint32_t q[25];
            for (auto& v : q) v = d(rng);
            bad += summarize_response(q, 25, 100, 5, 10, 2).chance < 0.01f;
        }
        worst = std::max(worst, 100.0 * bad / reps);
    }
    CHECK(worst <= 1.15, "五种放电密度各 2 万次，误报率最高 %.2f%%", worst);
    std::vector<uint32_t> big(25, 800);
    big[12] = 1200;
    CHECK(summarize_response(big.data(), 25, 100, 5, 10, 2).chance < 1e-6f, "大计数不会算成 1（%.1e）", summarize_response(big.data(), 25, 100, 5, 10, 2).chance);
    CHECK(summarize_response(big.data(), 25, 100, 5, 10, 2, 1.0).issue == ResponseSummary::Issue::TooDense, "触发比一格还密时不下结论");
    std::vector<uint32_t> low(25, 1);
    for (int i = 0; i < 5; ++i) low[i] = 1000;
    CHECK(summarize_response(low.data(), 25, 1000, 5, 10, 2).chance > 0.99f, "刺激后比基线低得多时，不会说成「有响应」");
    CHECK(summarize_response(big.data(), 25, 100, 4, 10, 2).issue == ResponseSummary::Issue::FewBaseline, "基线格数不够时单独说明");
}

void t_response_store() {
    std::printf("数字输入触发的响应统计（经状态仓）\n");
    StateStore st(3);
    ResponseConfig cfg;
    cfg.line = 1;
    st.set_response(cfg);
    Feeder f{st, 3};
    // DIN-2 每秒一次、高电平 1 ms；通道 0 触发后 20 ms 放电；通道 1 与刺激无关，每 100 ms 一次。
    f.din = [](int64_t t) { return uint16_t((t % 30000) >= 15000 && (t % 30000) < 15030 ? 2 : 0); };
    for (int64_t s = 0; s < 40; ++s) f.spikes.push_back({s * 30000 + 15000 + 600, 0});
    for (int64_t k = 1; k < 400; ++k) f.spikes.push_back({k * 3000 + 7, 1});
    std::sort(f.spikes.begin(), f.spikes.end());
    f.run(20 * 30000);
    auto r = st.response();
    CHECK(r.trials.size() == 20 && r.skipped == 0, "20 秒内 20 次触发全部计入（%zu，跳过 %d）", r.trials.size(), r.skipped);
    CHECK(!r.trials.empty() && r.trials[0] == 15000, "触发时刻取上升沿那一点：%lld", r.trials.empty() ? -1LL : (long long)r.trials[0]);
    uint32_t other = 0, c1 = 0;
    for (int b = 0; b < r.bins; ++b) { if (b != 35) other += r.counts[b]; c1 += r.counts[r.bins + b]; }
    CHECK(r.counts[35] == 20 && other == 0, "通道 0 的 20 个峰全在 20–22 ms 格");
    CHECK(c1 == 20 * 3 || c1 == 20 * 2, "通道 1 每次触发窗口内 2–3 个，共 %u", c1);
    const auto lines = st.trigger_lines();
    CHECK(lines.size() == 1 && lines[0].line == 1 && std::fabs(lines[0].hz - 1.0) < 1e-6 && lines[0].rising == 20,
          "只列出 DIN-2，1.00 Hz、20 次");

    // 改条件：用保留的数据重算，结果应与一开始就用该条件一致。
    cfg.bin_ms = 5;
    st.set_response(cfg);
    CHECK(st.response().backlog == 20, "换条件后旧触发先排队（%d 次）", st.response().backlog);
    st.work_response(1000);
    r = st.response();
    CHECK(r.trials.size() == 20 && r.backlog == 0 && r.counts[(50 + 20) / 5] == 20, "改成 5 ms 一格后立即重算：%u", r.counts[14]);

    // 断点：触发刚到、窗口没走完就丢数据，这次不计入。
    f.run(20 * 30000 + 15000 + 1280);
    f.t += 9000;
    while (f.next < f.spikes.size() && f.spikes[f.next].first < f.t) ++f.next;
    f.run(23 * 30000);
    r = st.response();
    CHECK(r.trials.size() == 22 && r.skipped == 1, "窗口跨断点的 1 次不计入：计入 %zu，跳过 %d", r.trials.size(), r.skipped);

    // 串刺激：每秒 5 个脉冲、间隔 10 ms，只取第一个。
    StateStore st2(1);
    cfg = ResponseConfig{};
    cfg.line = 0;
    cfg.min_gap_ms = 100;
    st2.set_response(cfg);
    Feeder g{st2, 1};
    g.din = [](int64_t t) { const int64_t p = t % 30000 - 9000; return uint16_t(p >= 0 && p < 1500 && p % 300 < 30 ? 1 : 0); };
    g.run(10 * 30000);
    CHECK(st2.response().trials.size() == 10, "每秒 5 连脉冲、10 秒：只取每串第一个，共 %zu 次", st2.response().trials.size());
}

void t_live_views() {
    std::printf("总览用的增量事件、群体发放、历史和冻结\n");
    StateStore st(2);
    Feeder f{st, 2};
    for (int64_t k = 1; k < 2000; ++k) f.spikes.push_back({k * 600, int(k % 2)});  // 合计 50 Hz
    uint64_t cur = 0;
    int64_t te = 0, tf = 0;
    size_t got = 0;
    for (int i = 1; i <= 50; ++i) { f.run(int64_t(i) * 6000); got += st.events_since(cur, te).size(); }
    CHECK(got == st.raster(60, te, tf).size() && got == size_t(st.total_spikes()), "分 50 次增量取到 %zu 个，与整段一致", got);
    int64_t eb = 0;
    const auto pop = st.population(250, eb);  // 5 秒
    uint32_t sum = 0;
    for (uint32_t v : pop) sum += v;
    CHECK(sum == 250, "5 秒群体发放合计 %u，应为 250", sum);
    const auto h = st.rate_history(10);
    bool ok = h.size() == 20;
    for (float v : h) ok = ok && std::fabs(v - 25.0f) <= 2.0f;
    CHECK(ok, "两道最近 5 秒每 0.5 秒都约 25 Hz（首格 %.0f）", h.empty() ? -1.f : h[0]);
    CHECK(st.rate_history(100)[0] < 0, "开始之前的格标为没有数据");

    const auto snap = st.freeze();
    const int64_t n0 = snap->total_spikes();
    f.run(15 * 30000);
    CHECK(snap->total_spikes() == n0 && snap->now() == 300000 / 128 * 128 + 128 && st.total_spikes() > n0,
          "冻结副本停在 %lld 个峰，原数据继续涨到 %lld", (long long)n0, (long long)st.total_spikes());
    CHECK(std::fabs(snap->channel_rate(0) - 25.0f) < 1.0f, "冻结后发放率不衰减：%.1f Hz", snap->channel_rate(0));
    CHECK(snap->channel_history(0).size() == size_t(snap->channel_spike_count(0)), "通道历史与峰数一致");
}

void t_spectrum() {
    std::printf("功率谱\n");
    std::mt19937 rng(3);
    std::normal_distribution<float> g(0, 2.0f);
    std::vector<float> x(65536);
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = 10.0f * std::sin(2 * 3.14159265358979 * 50.0 * i / kFs) + g(rng) + 500.0f;  // 直流应被去掉
    const auto p = welch_psd(x, kFs, 16384);
    const double df = kFs / 16384;
    double total = 0, line = 0;
    for (size_t k = 1; k < p.size(); ++k) { total += p[k] * df; if (std::fabs(k * df - 50) < 8) line += p[k] * df; }
    CHECK(std::fabs(line - 50.0) < 1.0, "10 µV、50 Hz 正弦的功率 %.1f µV²，应为 50", line);
    CHECK(std::fabs(total - 54.0) < 1.5, "全频段合计 %.1f µV²，应为 50 + 4", total);
    const float m = mains_fraction(p, kFs, 50, 1, 1000);
    CHECK(m > 0.95f, "工频占比 %.3f", m);
    std::vector<float> y(65536);
    for (auto& v : y) v = g(rng);
    CHECK(mains_fraction(welch_psd(y, kFs, 16384), kFs, 50, 1, 1000) < 0.15f, "白噪声的工频占比 %.3f",
          mains_fraction(welch_psd(y, kFs, 16384), kFs, 50, 1, 1000));
    CHECK(welch_psd(std::vector<float>(100), kFs, 1024).empty(), "数据不足一段时返回空");
}

void t_wide_and_layout() {
    std::printf("宽带波形缓存与没有构型表时的排法\n");
    StateStore st(2);
    st.set_channels({"A-000", "A-001"}, kFs);
    auto block = [&](int64_t t, int focus) {
        sorter::WaveformBlock b;
        b.num_channels = 2;
        b.block_len = 128;
        b.timestamp_start = t;
        b.channel_indices = {0, 1};
        b.samples_uv.assign(256, 0.0f);
        b.wide_channel = focus;
        for (int i = 0; i < 128; ++i) b.wide_uv.push_back(static_cast<float>(t + i));  // 值 = 时刻，错位一眼看出
        st.record_block(b);
    };
    for (int64_t t = 0; t < 128 * 100; t += 128) block(t, 1);
    int ch = -1;
    auto x = st.wide_trace(ch, 500);
    CHECK(ch == 1 && x.size() == 500 && x.back() == 12799.0f && x.front() == 12300.0f, "最新 500 点对得上时刻");
    x = st.wide_trace(ch, 500, 10000);
    CHECK(x.size() == 500 && x.back() == 9999.0f && x.front() == 9500.0f, "回看到第 10000 点也对得上时刻");
    CHECK(st.wide_trace(ch, 500, 200).size() == 200 && st.wide_trace(ch, 500, 13000).empty(), "太早只给有的部分，还没到的时刻返回空");
    for (int64_t t = 128 * 105; t < 128 * 110; t += 128) block(t, 1);  // 丢了 5 块
    x = st.wide_trace(ch, 128 * 11);
    CHECK(x.size() == 128 * 5 && x.front() == 13440.0f && x.back() == 14079.0f, "丢块之后从头攒，不补零也不硬拼（%zu 点）", x.size());
    CHECK(st.wide_trace(ch, 500, 12800).empty(), "断点之前的时刻返回空，时频图上留白");
    block(128 * 110, 0);
    x = st.wide_trace(ch, 500);
    CHECK(ch == 0 && x.size() == 128, "换关注通道后从头攒，不混进上一道的波形");

    std::vector<std::string> names;
    for (const char* port : {"B", "A"}) for (int i = 0; i < 32; ++i) names.push_back(std::string(port) + "-" + (i < 10 ? "00" : "0") + std::to_string(i));
    const PortLayout g = port_layout(names);
    bool inside = g.boards.size() == 2 && g.boards[0].name == "A", apart = true;
    for (size_t i = 0; i < names.size(); ++i) {
        const auto& b = g.boards[names[i][0] == 'A' ? 0 : 1];
        const auto& q = g.pos[i];
        inside = inside && q.x > b.x && q.x < b.x + b.w && q.y > b.y && q.y < b.y + b.h;
        for (size_t j = i + 1; j < names.size(); ++j) apart = apart && std::hypot(q.x - g.pos[j].x, q.y - g.pos[j].y) > 0.99;
    }
    CHECK(inside && apart, "按端口分板：每道落在自己端口的板里，互不重叠");
    CHECK(port_layout({}).pos.empty(), "没有通道时不出错");
}

// 复核时找出来的几处：重启、重新累计、分箱、断点、统计口径。
void t_review_cases() {
    std::printf("断点与口径\n");
    {   // 左右两张图共用一套分格：窗口两头取整格，触发时刻落在格线上
        StateStore st(1);
        ResponseConfig cfg;
        cfg.line = 0;
        int bad = 0, combos = 0;
        for (auto win : {std::make_pair(20.0, 50.0), std::make_pair(50.0, 200.0), std::make_pair(100.0, 500.0), std::make_pair(500.0, 2000.0)})
            for (double bin : {1.0, 2.0, 5.0, 10.0, 20.0}) {
                cfg.pre_ms = win.first; cfg.post_ms = win.second; cfg.bin_ms = bin;
                StateStore one(1);
                one.set_response(cfg);
                Feeder f{one, 1};
                f.din = [](int64_t t) { return uint16_t(t >= 60000 && t < 60030 ? 1 : 0); };
                for (int64_t dt : {int64_t(-cfg.pre_bins() * bin * 30) - 1, int64_t(-cfg.pre_bins() * bin * 30), int64_t(-1), int64_t(0), int64_t(cfg.post_bins() * bin * 30) - 1, int64_t(cfg.post_bins() * bin * 30)})
                    f.spikes.push_back({60000 + dt, 0});
                std::sort(f.spikes.begin(), f.spikes.end());
                f.run(60000 + 30 * 2100);
                const auto r = one.response();
                std::vector<int64_t> t;
                for (const auto& m : one.channel_history(0)) t.push_back(m.t);
                const auto ps = peri_stimulus(t, r.trials, kFs, cfg.pre_bins(), cfg.post_bins(), bin);
                uint32_t left = 0;
                bool same = r.trials.size() == 1 && ps.counts.size() == r.counts.size();
                for (size_t i = 0; same && i < r.counts.size(); ++i) { same = r.counts[i] == uint32_t(ps.counts[i]); left += r.counts[i]; }
                // 窗口内 4 个：两头各一个在外面；零点前后各归各的格
                same = same && left == 4 && r.counts[cfg.pre_bins() - 1] >= 1 && r.counts[cfg.pre_bins()] >= 1;
                bad += !same;
                ++combos;
            }
        CHECK(bad == 0, "%d 种时间窗与格宽，全通道图和单通道图逐格一致（不一致 %d 种）", combos, bad);
    }
    {   // 停采再开，上一轮的触发不能限制新一轮的第一个
        StateStore st(1);
        ResponseConfig cfg;
        cfg.line = 0;
        cfg.min_gap_ms = 500;
        st.set_response(cfg);
        Feeder f{st, 1};
        f.din = [](int64_t t) { return uint16_t(t >= 30000 && t < 30030 ? 1 : 0); };
        f.run(38000);
        f.t = 0;
        f.din = [](int64_t t) { return uint16_t(t >= 3000 && t < 3030 ? 1 : 0); };
        f.run(20000);
        const auto r = st.response();
        CHECK(r.trials.size() == 2 && r.skipped == 0, "两轮采集各一次触发都算进来（%zu 次，跳过 %d）", r.trials.size(), r.skipped);
        st.restart_response();
        cfg.bin_ms = 5;
        st.set_response(cfg);
        st.work_response(1000);
        CHECK(st.response().trials.empty(), "点过「重新累计」后改格宽，清掉的触发不会回来");
    }
    {   // 丢块之后，波形不错位；跨段的两次放电不算一对；没有数据和没有放电分得开
        StateStore st(1);
        auto feed = [&](int64_t t, float mark) {
            sorter::WaveformBlock b;
            b.num_channels = 1; b.block_len = 128; b.timestamp_start = t; b.channel_indices = {0};
            b.samples_uv.assign(128, mark);
            st.record_block(b);
        };
        auto spike = [&](int64_t t) {
            sorter::SpikeSnippet s;
            s.timestamp = t; s.unit_id = 1; s.waveform_uv.assign(60, 0.0f); s.waveform_uv[20] = -80.0f;
            st.record_snippets({s}, 128);
        };
        feed(0, 1.0f); spike(100);
        feed(256, 2.0f); spike(300);
        const auto d = st.scope(0, 15000);
        CHECK(d.trace.size() == 128 && d.trace.front() == 2.0f && d.marks.size() == 1 && d.marks[0].t == 300, "丢块后波形只画断点之后的一段（%zu 点）", d.trace.size());
        std::vector<int64_t> t;
        for (const auto& m : st.channel_history(0)) t.push_back(apart(m, kFs));
        int pairs = 0;
        for (int v : correlogram(t, t, kFs, 50, 1, true)) pairs += v;
        CHECK(pairs == 0 && st.unit_summaries(0)[0].isi_pairs == 0, "跨断点的两次放电不配对（自相关 %d 对）", pairs);
        // 静默 1 秒，再缺 1 秒
        int64_t at = 384;
        for (; at < 45000; at += 128) { feed(at, 0); st.record_snippets({}, 128); }
        at += 128 * 300;
        for (const int64_t stop = at + 45000; at < stop; at += 128) { feed(at, 0); st.record_snippets({}, 128); }
        int silent = 0, missing = 0;
        for (float v : st.rate_history(7)) { silent += v == 0.0f; missing += v < 0; }
        CHECK(silent >= 3 && missing >= 2, "发放率历史里静默写 0（%d 格），缺数据标没有（%d 格）", silent, missing);
        // 清除数据后不能再取到旧的宽带波形
        sorter::WaveformBlock b;
        b.num_channels = 1; b.block_len = 128; b.timestamp_start = at; b.channel_indices = {0}; b.samples_uv.assign(128, 0); b.wide_channel = 0; b.wide_uv.assign(128, 3.0f);
        st.record_block(b);
        int ch = -1;
        const size_t before = st.wide_trace(ch, 1000).size();
        st.clear();
        CHECK(before == 128 && st.wide_trace(ch, 1000).empty(), "清除数据后宽带波形也清空");
        st.record_block(b);
        b.timestamp_start = 0;
        b.wide_uv.assign(128, 7.0f);
        st.record_block(b);
        const auto x = st.wide_trace(ch, 1000);
        CHECK(x.size() == 128 && x.front() == 7.0f, "停采再开，两轮的宽带波形不拼在一起（%zu 点）", x.size());
    }
    {   // 换条件后回算：和一直实时统计一致；中途断开也如实交代
        auto run = [](bool change, bool cut) {
            auto st = std::make_shared<StateStore>(1);
            ResponseConfig cfg;
            cfg.line = 0;
            st->set_response(change ? ResponseConfig{} : cfg);
            Feeder f{*st, 1};
            f.din = [](int64_t t) { const int64_t p = t % 3000; return uint16_t((p >= 1500 && p < 1505) || (p >= 1510 && p < 1515) ? 1 : 0); };  // 每次触发带一个抖动边沿
            for (int64_t t = 1; t < 60 * 30000 / 3000; ++t) f.spikes.push_back({t * 3000 + 1600, 0});
            f.run(20 * 30000);
            if (change) st->set_response(cfg);
            if (cut) { f.t += 128 * 10; while (f.next < f.spikes.size() && f.spikes[f.next].first < f.t) ++f.next; }
            f.run(30 * 30000);
            st->work_response(5000);
            return st->response();
        };
        const auto a = run(false, false), b = run(true, false), c = run(true, true);
        CHECK(a.trials == b.trials && a.counts == b.counts && b.trials.size() > 290, "中途换条件再回算 %zu 次，和一直统计的 %zu 次逐格一致", b.trials.size(), a.trials.size());
        CHECK(c.backlog == 0 && c.trials.size() + c.skipped + 3 >= a.trials.size() && c.trials.size() + c.skipped <= a.trials.size() + 2, "回算到一半断开：算进 %zu 次，如实标出漏掉 %d 次", c.trials.size(), c.skipped);
    }
    {   // 统一的数字：一次取齐，短时间内各处拿到同一份
        StateStore st(2);
        const auto a = st.numbers(), b = st.numbers();
        CHECK(a == b && a->version == 1 && a->live.ch.size() == 2, "同一时刻各页面拿到的是同一份数字");
        st.clear();
        CHECK(st.numbers() != a && st.numbers()->stats.segment == 2, "清除数据后立即换成新的一份");
    }
    {   // 构型表的可选列
        ChannelMap m;
        std::string err;
        CHECK(m.parse("原生通道名,x,y,深度,丝\nA-000,0,0,100,1\nA-001,0,0,300,1\n", err) && m.deep() && m.find("A-001")->z == 300 && m.find("A-001")->shank == "1", "带深度和丝号的构型表能读");
        CHECK(!m.parse("原生通道名,x,y,z\nA-000,0,0,\n", err) && m.deep(), "深度空着就整表拒绝：%s", err.c_str());
        CHECK(m.parse("原生通道名,x,y\nA-000,0,0\n", err) && !m.deep(), "没有深度列的旧表照常用");
    }
}
