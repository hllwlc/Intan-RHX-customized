#include "unit_panel.h"

#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <map>

#include "analysis.h"
#include "hud.h"
#include "plots.h"
#include "theme.h"

namespace app {

// ---- DriftPlot ----
DriftPlot::DriftPlot(QWidget* parent) : QWidget(parent) { setMinimumHeight(120); }

void DriftPlot::set_data(std::vector<SpikeMark> marks, int64_t now, double fs, float threshold) {
    marks_ = std::move(marks);
    now_ = now;
    fs_ = fs;
    threshold_ = threshold;
    update();
}

void DriftPlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    const QRectF a(50, 10, width() - 62, height() - 34);
    if (marks_.size() < 5) { hud::placeholder(p, rect(), QStringLiteral("放电还不够")); return; }
    const double span = std::max(10.0 * fs_, static_cast<double>(now_ - marks_.front().t));
    std::vector<float> v;
    for (const auto& m : marks_) v.push_back(-m.peak_uv);
    std::nth_element(v.begin(), v.begin() + static_cast<long>(0.995 * (v.size() - 1)), v.end());
    const float hi = nice_scale(std::max(20.0f, 1.1f * v[static_cast<size_t>(0.995 * (v.size() - 1))]));
    auto xof = [&](double t) { return a.right() - (now_ - t) / span * a.width(); };
    auto yof = [&](float peak) { return a.top() + a.height() * std::clamp(-peak / hi, 0.0f, 1.0f); };
    p.setFont(theme::num_font(10, false));
    for (int k = 0; k <= 4; ++k) {
        const double y = a.top() + a.height() * k / 4;
        p.setPen(QColor(theme::GRID));
        p.drawLine(QPointF(a.left(), y), QPointF(a.right(), y));
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(QRectF(0, y - 7, 46, 14), Qt::AlignRight | Qt::AlignVCenter, k == 0 ? QStringLiteral("0 µV") : QStringLiteral("−%1").arg(std::lround(hi * k / 4)));
        const double x = a.left() + a.width() * k / 4;
        p.drawText(QRectF(x - 40, a.bottom() + 5, k == 4 ? 46 : 80, 14), k == 4 ? Qt::AlignRight : Qt::AlignHCenter,
                   k == 4 ? QStringLiteral("现在") : QStringLiteral("−%1 s").arg(span / fs_ * (4 - k) / 4, 0, 'f', 0));
    }
    p.setRenderHint(QPainter::Antialiasing);
    std::map<int, int> seen;
    for (const auto& m : marks_) ++seen[std::max(0, m.uid)];
    double lx = a.right();
    for (auto it = seen.rbegin(); it != seen.rend(); ++it) {  // 图例：形状、颜色、编号
        const QString t = it->first > 0 ? QStringLiteral("U%1").arg(it->first) : QStringLiteral("未归类");
        p.setFont(theme::font(11));
        lx -= p.fontMetrics().horizontalAdvance(t) + 6;
        p.setPen(QColor("#b4c8d9"));
        p.drawText(QPointF(lx, a.bottom() - 6), t);
        lx -= 9;
        draw_unit_marker(p, it->first, QPointF(lx, a.bottom() - 10), 3.6, theme::unit_color(it->first));
        lx -= 10;
    }
    p.setFont(theme::num_font(10, false));
    if (threshold_ < 0) {
        p.setPen(QPen(QColor(theme::ACCENT_AMBER), 1, Qt::DashLine));
        p.drawLine(QPointF(a.left(), yof(threshold_)), QPointF(a.right(), yof(threshold_)));
    }
    for (const auto& m : marks_) {
        QColor c = theme::unit_color(m.uid);
        c.setAlpha(m.uid > 0 ? 175 : 90);
        draw_unit_marker(p, m.uid, QPointF(xof(static_cast<double>(m.t)), yof(m.peak_uv)), m.uid > 0 ? 2.3 : 1.8, c);
    }
    // 各单元每 1/12 时段的中位幅值连线
    constexpr int kBins = 12;
    std::map<int, std::vector<std::vector<float>>> parts;
    for (const auto& m : marks_) {
        if (m.uid <= 0) continue;
        auto& q = parts[m.uid];
        q.resize(kBins);
        q[std::clamp(static_cast<int>((1.0 - (now_ - m.t) / span) * kBins), 0, kBins - 1)].push_back(m.peak_uv);
    }
    for (auto& kv : parts) {
        QPolygonF line;
        for (int b = 0; b < kBins; ++b) {
            auto& q = kv.second[b];
            if (q.size() < 3) continue;
            std::nth_element(q.begin(), q.begin() + q.size() / 2, q.end());
            line << QPointF(a.left() + a.width() * (b + 0.5) / kBins, yof(q[q.size() / 2]));
        }
        p.setPen(QPen(QColor(4, 12, 20, 220), 4.4));
        p.drawPolyline(line);
        p.setPen(QPen(theme::unit_color(kv.first).lighter(118), 2.2));
        p.drawPolyline(line);
    }
}

// ---- UnitPanel ----
UnitPanel::UnitPanel(std::shared_ptr<StateStore> state, QWidget* parent) : QWidget(parent), state_(std::move(state)) {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(8);
    matrix_card_ = new Card(QStringLiteral("自相关与互相关"), this);
    matrix_card_->setToolTip(QStringLiteral("对角线是单元自己的自相关：中间 ±2 毫秒应该是空的，有柱子说明可能混了别的来源。\n"
                                            "其余格是两个单元的互相关：如果中间也明显空一块，可能本来是同一个来源被拆成了两组"));
    window_combo_ = new QComboBox(matrix_card_);
    for (int w : {25, 50, 100, 250}) window_combo_->addItem(QStringLiteral("±%1 ms").arg(w), w);
    window_combo_->setCurrentIndex(1);
    connect(window_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { timer_.invalidate(); });
    matrix_card_->header()->addWidget(window_combo_);
    grid_host_ = new QWidget(matrix_card_);
    grid_ = new QGridLayout(grid_host_);
    grid_->setContentsMargins(0, 0, 0, 0);
    grid_->setSpacing(6);
    matrix_card_->body()->addWidget(grid_host_, 1);
    root->addWidget(matrix_card_, 58);

    auto* right = new QVBoxLayout();
    right->setSpacing(8);
    isi_card_ = new Card(QStringLiteral("相邻放电的间隔"), this);
    isi_card_->set_note(QStringLiteral("斜纹是 2 毫秒以内"));
    isi_combo_ = new QComboBox(isi_card_);
    for (int w : {50, 100, 200}) isi_combo_->addItem(QStringLiteral("0–%1 ms").arg(w), w);
    connect(isi_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { timer_.invalidate(); });
    isi_card_->header()->addWidget(isi_combo_);
    auto* isi_row = new QGridLayout();
    isi_row->setSpacing(6);
    for (int i = 0; i < kMaxUnits; ++i) {
        isi_.push_back(new HistPlot(isi_card_));
        isi_row->addWidget(isi_.back(), i / 2, i % 2);
    }
    isi_card_->body()->addLayout(isi_row, 1);
    right->addWidget(isi_card_, 55);
    drift_card_ = new Card(QStringLiteral("波谷幅值随时间"), this);
    drift_card_->set_note(QStringLiteral("粗线为各时段中位数；虚线为检出阈值"));
    drift_ = new DriftPlot(drift_card_);
    drift_card_->body()->addWidget(drift_, 1);
    right->addWidget(drift_card_, 45);
    root->addLayout(right, 42);
    rebuild_grid();
}

void UnitPanel::rebuild_grid() {
    for (HistPlot* c : cells_) { grid_->removeWidget(c); c->deleteLater(); }
    cells_.clear();
    const int n = std::max<int>(1, static_cast<int>(units_.size()));
    for (int r = 0; r < n; ++r)
        for (int c = 0; c < n; ++c) {
            HistPlot* h = nullptr;
            if (c >= r) { h = new HistPlot(grid_host_); grid_->addWidget(h, r, c); cells_.push_back(h); }
        }
    // 左下角空着的地方放看图说明
    delete guide_;
    guide_ = nullptr;
    if (n < 2) return;
    guide_ = new QLabel(QStringLiteral("<p style='line-height:150%'><b>怎么看</b><br>对角线（彩色）：单元自己两次放电相隔多久。正中间应该空出一段；有柱子，可能混进了别的来源。"
                                       "<br><br>灰色：两个单元之间。中间也空一段，可能是同一个来源被拆成两组；中间有尖峰，说明两者常一起放电。"
                                       "<br><br>这里只看这一道，相邻触点可能记到同一个细胞；写论文的结论要离线核对。</p>"), grid_host_);
    guide_->setWordWrap(true);
    guide_->setMargin(14);
    guide_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    guide_->setStyleSheet(QString("color:%1; font-size:12px;").arg(theme::TEXT_MUTED));
    grid_->addWidget(guide_, 1, 0, n - 1, 1);
}

void UnitPanel::refresh() {
    if (timer_.isValid() && timer_.elapsed() < 500) return;
    timer_.restart();
    const auto marks = state_->channel_history(channel_);
    const double fs = state_->sample_rate();
    std::map<int, std::vector<int64_t>> t;
    for (const auto& m : marks) if (m.uid > 0) t[m.uid].push_back(apart(m, fs));  // 跨断点的两次不算相邻
    for (auto& kv : t) std::sort(kv.second.begin(), kv.second.end());
    // 按放电数取前几个，再按编号排
    std::vector<int> ids;
    for (const auto& kv : t) if (kv.second.size() >= 10) ids.push_back(kv.first);
    const size_t all = ids.size();
    std::sort(ids.begin(), ids.end(), [&](int a, int b) { return t[a].size() != t[b].size() ? t[a].size() > t[b].size() : a < b; });
    if (ids.size() > size_t(kMaxUnits)) ids.resize(kMaxUnits);
    std::sort(ids.begin(), ids.end());
    if (ids != units_) { units_ = ids; rebuild_grid(); }

    const QString name = QString::fromStdString(state_->channel_name(channel_));
    const double span = marks.empty() ? 0 : (state_->now() - marks.front().t) / fs;
    matrix_card_->set_title(QStringLiteral("%1 的自相关与互相关").arg(name));
    matrix_card_->set_note(units_.empty() ? QString()
        : QStringLiteral("最近 %1 秒、%2 次放电%3").arg(span, 0, 'f', 0).arg(marks.size())
              .arg(all > units_.size() ? QStringLiteral("，只列放电最多的 %1 个单元").arg(units_.size()) : QString()));
    const double window = window_combo_->currentData().toDouble(), bin = window <= 50 ? 1.0 : window <= 100 ? 2.0 : 5.0;
    if (units_.empty()) {
        HistPlot::Data d;
        d.title = QString();
        d.empty_text = QStringLiteral("%1 还没有放电够 10 次的单元").arg(name);
        cells_[0]->set_data(d);
    }
    size_t k = 0;
    for (size_t r = 0; r < units_.size(); ++r)
        for (size_t c = r; c < units_.size(); ++c, ++k) {
            const auto h = correlogram(t[units_[r]], t[units_[c]], fs, window, bin, r == c);
            HistPlot::Data d;
            d.y.assign(h.begin(), h.end());
            d.x0 = -window;
            d.x1 = window;
            d.mark_x = 0;
            d.color = r == c ? theme::unit_color(units_[r]) : QColor("#7f9bb3");
            d.title = r == c ? QStringLiteral("U%1 自相关 · %2 次").arg(units_[r]).arg(t[units_[r]].size())
                             : QStringLiteral("U%1 → U%2").arg(units_[r]).arg(units_[c]);
            d.x_label = r == c ? QStringLiteral("相隔 ms") : QStringLiteral("U%2 相对 U%1 的时间 ms").arg(units_[r]).arg(units_[c]);
            cells_[k]->set_data(d);
        }
    const auto summaries = state_->unit_summaries(channel_);
    const double isi_max = isi_combo_->currentData().toDouble(), isi_bin = isi_max / 50;
    for (int i = 0; i < kMaxUnits; ++i) {
        const bool on = i < static_cast<int>(units_.size());
        isi_[i]->setVisible(on || i == 0);
        HistPlot::Data d;
        if (on) {
            const auto& q = t[units_[i]];
            const auto h = isi_histogram(q, fs, isi_bin, isi_max);
            d.y.assign(h.begin(), h.end());
            d.x1 = isi_max;
            d.shade_x1 = 2;
            d.color = theme::unit_color(units_[i]);
            const auto u = std::find_if(summaries.begin(), summaries.end(), [&](const UnitSummary& x) { return x.uid == units_[i]; });
            if (u != summaries.end())
                d.title = QStringLiteral("U%1 · <2 ms %2/%3，随机约 %4").arg(u->uid).arg(u->isi_short).arg(u->isi_pairs).arg(u->isi_expected, 0, 'f', 1);
            d.x_label = QStringLiteral("间隔 ms");
        }
        isi_[i]->set_data(d);
    }
    drift_->set_data(marks, state_->now(), fs, state_->channel_threshold(channel_, 0.0f));
}

}  // namespace app
