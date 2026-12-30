#include "response_panel.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <numeric>

#include "analysis.h"
#include "hud.h"
#include "plots.h"
#include "theme.h"

namespace app {

// ---- ResponseMap ----
ResponseMap::ResponseMap(QWidget* parent) : QWidget(parent) {
    setMinimumSize(300, 200);
    setMouseTracking(true);
}

QRectF ResponseMap::area() const { return QRectF(52, 10, width() - 52 - 78, height() - 10 - 36); }

void ResponseMap::set_data(ResponseResult r, std::vector<std::string> names, std::vector<char> bad, double mask_ms, bool sort_by_peak) {
    r_ = std::move(r);
    names_ = std::move(names);
    bad_ = std::move(bad);
    mask_ms_ = mask_ms;
    const int B = r_.bins, C = std::min<int>(r_.channels, static_cast<int>(names_.size()));
    order_.resize(C);
    std::iota(order_.begin(), order_.end(), 0);
    value_.assign(static_cast<size_t>(C) * B, 0.0f);
    max_ = 5.0f;
    if (B > 0 && !r_.trials.empty()) {
        const double per_hz = 1000.0 / (r_.cfg.bin_ms * r_.trials.size());
        const int zero = static_cast<int>(std::lround(r_.cfg.pre_ms / r_.cfg.bin_ms));
        std::vector<float> peak(C, 0.0f), best;
        for (int c = 0; c < C; ++c) {
            const uint32_t* q = &r_.counts[static_cast<size_t>(c) * B];
            double base = 0;
            for (int b = 0; b < zero; ++b) base += q[b];
            base = zero > 0 ? base / zero : 0;
            for (int b = 0; b < B; ++b) {
                const float v = static_cast<float>((q[b] - base) * per_hz);
                value_[static_cast<size_t>(c) * B + b] = v;
                if (b >= zero && (b - zero) * r_.cfg.bin_ms >= mask_ms_ && !bad_[c]) peak[c] = std::max(peak[c], v);
            }
        }
        best = peak;
        const size_t k = best.empty() ? 0 : static_cast<size_t>(0.98 * (best.size() - 1));
        if (!best.empty()) { std::nth_element(best.begin(), best.begin() + k, best.end()); max_ = std::max(max_, best[k]); }
        if (sort_by_peak) std::stable_sort(order_.begin(), order_.end(), [&](int a, int b) { return peak[a] > peak[b]; });
    }
    update();
}

int ResponseMap::channel_at(double y) const {
    const QRectF a = area();
    if (order_.empty() || y < a.top() || y >= a.bottom()) return -1;
    return order_[std::min<size_t>(order_.size() - 1, static_cast<size_t>((y - a.top()) / a.height() * order_.size()))];
}

void ResponseMap::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    const QRectF a = area();
    const int B = r_.bins, C = static_cast<int>(order_.size());
    if (B <= 0 || C == 0 || r_.trials.empty()) {
        hud::placeholder(p, rect(), r_.cfg.line < 0 ? QStringLiteral("还没有收到数字输入的触发。\n把刺激器或扫描仪的同步线接到控制器的 DIGITAL IN，开始采集后会自动识别")
                                                    : QStringLiteral("DIN-%1 还没有凑齐一次完整的触发窗口").arg(r_.cfg.line + 1));
        return;
    }
    // 图像按屏幕像素生成：一行不足一像素时取这几道里的最大值，不漏掉强响应。
    const int w = std::max(1, static_cast<int>(a.width())), h = std::max(1, static_cast<int>(a.height()));
    QImage img(w, h, QImage::Format_RGB32);
    std::vector<float> line(B);
    for (int y = 0; y < h; ++y) {
        const int r0 = static_cast<int>(static_cast<int64_t>(y) * C / h), r1 = std::max(r0 + 1, static_cast<int>(static_cast<int64_t>(y + 1) * C / h));
        std::fill(line.begin(), line.end(), -1e9f);
        bool bad = true;
        for (int r = r0; r < std::min(r1, C); ++r) {
            const int c = order_[r];
            if (bad_[c]) continue;
            bad = false;
            for (int b = 0; b < B; ++b) line[b] = std::max(line[b], value_[static_cast<size_t>(c) * B + b]);
        }
        auto* px = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w; ++x)
            px[x] = bad ? qRgb(38, 44, 52) : theme::heat_color(std::max(0.0f, line[static_cast<size_t>(static_cast<int64_t>(x) * B / w)]) / max_).rgb();
    }
    p.drawImage(a.topLeft(), img);
    const double total = r_.cfg.pre_ms + r_.cfg.post_ms;
    auto xof = [&](double ms) { return a.left() + a.width() * (ms + r_.cfg.pre_ms) / total; };
    if (mask_ms_ > 0) {
        p.setPen(Qt::NoPen);
        p.fillRect(QRectF(QPointF(xof(0), a.top()), QPointF(xof(mask_ms_), a.bottom())), QColor(20, 26, 34, 215));
        p.setBrush(QBrush(QColor(255, 182, 94, 150), Qt::BDiagPattern));
        p.drawRect(QRectF(QPointF(xof(0), a.top()), QPointF(xof(mask_ms_), a.bottom())));
    }
    p.setPen(QPen(QColor(theme::ACCENT_AMBER), 1.6, Qt::DashLine));
    p.drawLine(QPointF(xof(0), a.top()), QPointF(xof(0), a.bottom()));
    p.setFont(theme::num_font(10, false));
    p.setPen(QColor(theme::PLOT_MUTED));
    const double row = a.height() / C;
    const bool sorted = !std::is_sorted(order_.begin(), order_.end());
    if (sorted) {
        const int step = std::max(1, static_cast<int>(std::ceil(14.0 / row)));
        if (step == 1) for (int i = 0; i < C; ++i)
            p.drawText(QRectF(0, a.top() + i * row + (row - 13) / 2, 46, 13), Qt::AlignRight | Qt::AlignVCenter, QString::fromStdString(names_[order_[i]]));
        else {  // 排过序又放不下：上强下弱，具体哪一道看提示或点选
            p.drawText(QRectF(0, a.top(), 46, 14), Qt::AlignRight, QStringLiteral("最强"));
            p.drawText(QRectF(0, a.bottom() - 14, 46, 14), Qt::AlignRight, QStringLiteral("最弱"));
        }
    } else hud::channel_axis(p, a, names_, 0, C);
    for (int k = 0; k <= 5; ++k) {
        const double ms = -r_.cfg.pre_ms + total * k / 5;
        p.drawText(QRectF(xof(ms) - 30, a.bottom() + 3, 60, 14), Qt::AlignHCenter, QString::number(ms, 'f', 0).replace('-', QChar(0x2212)));
    }
    p.setFont(theme::font(10));
    p.drawText(QRectF(a.left(), a.bottom() + 17, a.width(), 14), Qt::AlignHCenter, QStringLiteral("相对触发的时间 ms"));
    for (int i = 0; i < C; ++i) {
        if (order_[i] != selected_) continue;
        const QRectF r(a.left(), a.top() + i * row, a.width(), std::max(2.0, row));
        p.setPen(QPen(QColor(theme::ACCENT_PRIMARY), 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r);
        p.setBrush(QColor(theme::ACCENT_PRIMARY));
        p.drawPolygon(QPolygonF{{a.right() + 2, r.center().y()}, {a.right() + 9, r.center().y() - 4}, {a.right() + 9, r.center().y() + 4}});
    }
    const QRectF bar(width() - 60, a.top() + 18, 11, std::max(40.0, a.height() * 0.6));
    for (int i = 0; i < static_cast<int>(bar.height()); ++i)
        p.fillRect(QRectF(bar.left(), bar.bottom() - i - 1, bar.width(), 1.3), theme::heat_color(i / static_cast<float>(bar.height())));
    p.setPen(QColor(theme::PLOT_MUTED));
    p.setFont(theme::num_font(10, false));
    p.drawText(QRectF(bar.right() + 3, bar.top() - 6, 46, 14), Qt::AlignLeft, QStringLiteral("+%1").arg(max_, 0, 'f', 0));
    p.drawText(QRectF(bar.right() + 3, bar.bottom() - 9, 46, 14), Qt::AlignLeft, QStringLiteral("0"));
    p.setFont(theme::font(10));
    p.drawText(QRectF(bar.left() - 14, bar.top() - 22, 74, 14), Qt::AlignLeft, QStringLiteral("比基线多 Hz"));
}

void ResponseMap::mousePressEvent(QMouseEvent* e) { const int c = channel_at(e->position().y()); if (c >= 0) emit channelSelected(c); }
void ResponseMap::mouseDoubleClickEvent(QMouseEvent* e) { const int c = channel_at(e->position().y()); if (c >= 0) emit channelActivated(c); }
void ResponseMap::mouseMoveEvent(QMouseEvent* e) {
    const int c = channel_at(e->position().y());
    setToolTip(c < 0 ? QString() : QString::fromStdString(names_[c]) + (bad_[c] ? QStringLiteral(" · 坏道") : QString()) + QStringLiteral("\n单击选中，双击看单通道"));
}

// ---- TrialPlot ----
TrialPlot::TrialPlot(QWidget* parent) : QWidget(parent) { setMinimumHeight(110); }
void TrialPlot::set_data(std::vector<Dot> dots, int trials, double pre, double post, double mask) {
    dots_ = std::move(dots);
    trials_ = trials;
    pre_ = pre;
    post_ = post;
    mask_ = mask;
    update();
}
void TrialPlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    const QRectF a(36, 8, width() - 44, height() - 26);
    if (trials_ <= 0) { hud::placeholder(p, rect(), QStringLiteral("还没有完整的触发")); return; }
    auto xof = [&](double ms) { return a.left() + a.width() * (ms + pre_) / (pre_ + post_); };
    if (mask_ > 0) p.fillRect(QRectF(QPointF(xof(0), a.top()), QPointF(xof(mask_), a.bottom())), QBrush(QColor(255, 182, 94, 110), Qt::BDiagPattern));
    const double row = a.height() / std::max(trials_, 10);
    const double mark = std::clamp(row * 0.8, 1.0, 9.0);
    for (const Dot& d : dots_) {
        QColor c = theme::unit_color(d.uid);
        if (d.uid <= 0) c = QColor(150, 170, 188);
        p.fillRect(QRectF(xof(d.ms), a.top() + d.trial * row + (row - mark) / 2, 1.8, mark), c);
    }
    p.setPen(QPen(QColor(theme::ACCENT_AMBER), 1.4, Qt::DashLine));
    p.drawLine(QPointF(xof(0), a.top()), QPointF(xof(0), a.bottom()));
    p.setPen(QColor(theme::PLOT_MUTED));
    p.setFont(theme::num_font(10, false));
    p.drawText(QRectF(0, a.top() - 4, 32, 14), Qt::AlignRight, "1");
    p.drawText(QRectF(0, a.top() + (trials_ - 1) * row - 2, 32, 14), Qt::AlignRight, trials_ > 1 ? QString::number(trials_) : QString());
    p.drawText(QRectF(a.left(), a.bottom() + 3, a.width(), 14), Qt::AlignLeft, QString::number(-pre_).replace('-', QChar(0x2212)));
    p.drawText(QRectF(xof(0) - 20, a.bottom() + 3, 40, 14), Qt::AlignHCenter, "0");
    p.drawText(QRectF(a.left(), a.bottom() + 3, a.width(), 14), Qt::AlignRight, QStringLiteral("%1 ms").arg(post_));
}

// ---- ResponsePanel ----
ResponsePanel::ResponsePanel(std::shared_ptr<StateStore> state, QWidget* parent) : QWidget(parent), state_(std::move(state)) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(8);
    auto* bar = new QFrame(this);
    bar->setObjectName("ControlBar");
    auto* h = new QHBoxLayout(bar);
    h->setContentsMargins(10, 6, 10, 6);
    h->setSpacing(7);
    auto label = [&](const QString& t) { h->addWidget(new QLabel(t, bar)); };
    label(QStringLiteral("触发线"));
    line_ = new QComboBox(bar);
    line_->setMinimumWidth(168);
    line_->setToolTip(QStringLiteral("只列出收到过电平变化的数字输入。频率取最近 20 个上升沿的平均"));
    h->addWidget(line_);
    edge_ = new QComboBox(bar);
    edge_->addItem(QStringLiteral("上升沿"), true);
    edge_->addItem(QStringLiteral("下降沿"), false);
    h->addWidget(edge_);
    label(QStringLiteral("时间窗"));
    window_ = new QComboBox(bar);
    window_->addItem(QStringLiteral("−20 … +50 ms"), QPointF(20, 50));
    window_->addItem(QStringLiteral("−50 … +200 ms"), QPointF(50, 200));
    window_->addItem(QStringLiteral("−100 … +500 ms"), QPointF(100, 500));
    window_->addItem(QStringLiteral("−500 … +2000 ms"), QPointF(500, 2000));
    window_->setCurrentIndex(1);
    h->addWidget(window_);
    label(QStringLiteral("每格"));
    bin_ = new QComboBox(bar);
    for (int b : {1, 2, 5, 10, 20}) bin_->addItem(QStringLiteral("%1 ms").arg(b), b);
    bin_->setCurrentIndex(1);
    h->addWidget(bin_);
    label(QStringLiteral("遮挡刺激后"));
    mask_ = new QDoubleSpinBox(bar);
    mask_->setRange(0, 50);
    mask_->setDecimals(1);
    mask_->setValue(2);
    mask_->setSuffix(QStringLiteral(" ms"));
    mask_->setToolTip(QStringLiteral("电刺激的伪迹常被当成放电。这段时间画斜纹、不参与找峰，但原始数据和计数都没有删"));
    h->addWidget(mask_);
    label(QStringLiteral("最短间隔"));
    gap_ = new QDoubleSpinBox(bar);
    gap_->setRange(0, 5000);
    gap_->setDecimals(0);
    gap_->setValue(20);
    gap_->setSuffix(QStringLiteral(" ms"));
    gap_->setKeyboardTracking(false);
    gap_->setToolTip(QStringLiteral("离上一次触发不到这么久的脉冲不算，串刺激时只取每串第一个"));
    h->addWidget(gap_);
    status_ = new QLabel(bar);
    status_->setObjectName("MutedLabel");
    h->addWidget(status_, 1);
    auto* again = new QPushButton(QStringLiteral("重新累计"), bar);
    again->setToolTip(QStringLiteral("清掉已累计的触发，从现在开始重新统计。不影响分选和录音"));
    h->addWidget(again);
    root->addWidget(bar);

    auto* columns = new QHBoxLayout();
    columns->setSpacing(8);
    map_card_ = new Card(QStringLiteral("全部通道的响应"), this);
    map_card_->set_note(QStringLiteral("颜色 = 比各道自己触发前的水平多出来的发放率"));
    sort_ = new QPushButton(QStringLiteral("按响应强弱排"), map_card_);
    sort_->setCheckable(true);
    map_card_->header()->addWidget(sort_);
    map_ = new ResponseMap(map_card_);
    map_card_->body()->addWidget(map_, 1);
    columns->addWidget(map_card_, 54);
    auto* right = new QVBoxLayout();
    right->setSpacing(8);
    trial_card_ = new Card(QStringLiteral("逐次点阵"), this);
    trial_card_->set_note(QStringLiteral("每行一次触发"));
    trials_ = new TrialPlot(trial_card_);
    trial_card_->body()->addWidget(trials_, 1);
    right->addWidget(trial_card_, 46);
    psth_card_ = new Card(QStringLiteral("刺激前后发放率"), this);
    unit_ = new QComboBox(psth_card_);
    unit_->addItem(QStringLiteral("全部放电"), -1);
    psth_card_->header()->addWidget(unit_);
    psth_ = new HistPlot(psth_card_);
    psth_card_->body()->addWidget(psth_, 1);
    verdict_ = new QLabel(psth_card_);
    verdict_->setWordWrap(true);
    verdict_->setStyleSheet(QString("color:%1; font-size:13px;").arg(theme::TEXT_PRIMARY));
    psth_card_->body()->addWidget(verdict_);
    right->addWidget(psth_card_, 54);
    columns->addLayout(right, 46);
    root->addLayout(columns, 1);

    connect(line_, QOverload<int>::of(&QComboBox::activated), this, [this] { auto_line_ = false; apply(); });
    for (QComboBox* c : {edge_, window_, bin_}) connect(c, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { apply(); });
    connect(gap_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this] { apply(); });
    connect(mask_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this] { timer_.invalidate(); });
    connect(sort_, &QPushButton::toggled, this, [this] { timer_.invalidate(); });
    connect(unit_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { timer_.invalidate(); });
    connect(again, &QPushButton::clicked, this, [this] { state_->restart_response(); timer_.invalidate(); });
    connect(map_, &ResponseMap::channelSelected, this, &ResponsePanel::channelSelected);
    connect(map_, &ResponseMap::channelActivated, this, &ResponsePanel::channelActivated);
}

void ResponsePanel::set_state(std::shared_ptr<StateStore> state) { state_ = std::move(state); timer_.invalidate(); }
void ResponsePanel::set_channel(int ch) { channel_ = ch; map_->set_selected(ch); timer_.invalidate(); }

void ResponsePanel::apply() {
    ResponseConfig c;
    c.line = line_->currentIndex() >= 0 ? line_->currentData().toInt() : -1;
    c.rising = edge_->currentData().toBool();
    c.pre_ms = window_->currentData().toPointF().x();
    c.post_ms = window_->currentData().toPointF().y();
    c.bin_ms = bin_->currentData().toDouble();
    c.min_gap_ms = gap_->value();
    if (c == cfg_) return;
    cfg_ = c;
    state_->set_response(c);
    emit triggerChanged(c.line, c.rising);
    timer_.invalidate();
}

void ResponsePanel::update_lines() {
    const auto lines = state_->trigger_lines();
    std::vector<int> ids;
    for (const auto& l : lines) ids.push_back(l.line);
    const QSignalBlocker block(line_);
    if (ids != lines_) {
        const int keep = line_->currentIndex() >= 0 ? line_->currentData().toInt() : -1;
        lines_ = ids;
        line_->clear();
        for (int id : ids) line_->addItem(QString(), id);
        const int at = line_->findData(keep);
        line_->setCurrentIndex(at >= 0 ? at : ids.empty() ? -1 : 0);
    }
    for (size_t i = 0; i < lines.size(); ++i) {
        const auto& l = lines[i];
        const QString text = l.hz > 0 ? QStringLiteral("DIN-%1 · %2 Hz · %3 次").arg(l.line + 1).arg(l.hz, 0, 'g', 3).arg(l.rising)
                                      : QStringLiteral("DIN-%1 · %2 次").arg(l.line + 1).arg(l.rising);
        if (line_->itemText(static_cast<int>(i)) != text) line_->setItemText(static_cast<int>(i), text);
    }
    line_->setEnabled(!lines.empty());
}

void ResponsePanel::refresh() {
    if (timer_.isValid() && timer_.elapsed() < 400) return;
    timer_.restart();
    if (!state_->frozen()) {
        update_lines();
        if (auto_line_ || cfg_.line < 0) apply();
    }
    ResponseResult r = state_->response();
    const double mask = mask_->value(), fs = state_->sample_rate();
    const auto marks = state_->channel_history(channel_);
    const QString name = QString::fromStdString(state_->channel_name(channel_));

    // 单元下拉框跟着当前通道走
    std::vector<int> ids{-1};
    for (const auto& u : state_->unit_summaries(channel_)) if (u.uid > 0) ids.push_back(u.uid);
    {
        const QSignalBlocker block(unit_);
        const int keep = unit_->currentData().toInt();
        bool same = unit_->count() == static_cast<int>(ids.size());
        for (int i = 0; same && i < unit_->count(); ++i) same = unit_->itemData(i).toInt() == ids[i];
        if (!same) {
            unit_->clear();
            for (int id : ids) unit_->addItem(id < 0 ? QStringLiteral("全部放电") : QStringLiteral("只看 U%1").arg(id), id);
            unit_->setCurrentIndex(std::max(0, unit_->findData(keep)));
        }
    }
    const int uid = unit_->currentData().toInt();

    // 每道只留最近 4096 个峰；更早的触发没有完整的峰，不拿来画，免得看着像「没有响应」。
    std::vector<int64_t> trig = r.trials;
    if (marks.size() >= 4096) {
        const int64_t from = marks.front().t + static_cast<int64_t>(r.cfg.pre_ms * fs / 1000);
        trig.erase(trig.begin(), std::lower_bound(trig.begin(), trig.end(), from));
    }
    const size_t kShow = 200;
    const std::vector<int64_t> recent(trig.end() - static_cast<long>(std::min(kShow, trig.size())), trig.end());
    std::vector<int64_t> times;
    std::vector<TrialPlot::Dot> dots;
    for (const auto& m : marks) if (uid < 0 || m.uid == uid) times.push_back(m.t);
    std::sort(times.begin(), times.end());
    for (const auto& m : marks) {
        if (uid >= 0 && m.uid != uid) continue;
        auto it = std::lower_bound(recent.begin(), recent.end(), m.t - static_cast<int64_t>(r.cfg.post_ms * fs / 1000));
        for (; it != recent.end(); ++it) {
            const double ms = (m.t - *it) * 1000.0 / fs;
            if (ms < -r.cfg.pre_ms) break;
            if (ms < r.cfg.post_ms) dots.push_back({static_cast<float>(ms), static_cast<int>(it - recent.begin()), m.uid});
        }
    }
    trials_->set_data(std::move(dots), static_cast<int>(recent.size()), r.cfg.pre_ms, r.cfg.post_ms, mask);
    trial_card_->set_title(QStringLiteral("%1 逐次点阵").arg(name));
    trial_card_->set_note(trig.size() > kShow ? QStringLiteral("每行一次触发，只画最近 %1 次").arg(kShow) : QStringLiteral("每行一次触发，新的在下面"));

    HistPlot::Data d;
    d.x0 = -r.cfg.pre_ms;
    d.x1 = r.cfg.post_ms;
    d.mark_x = 0;
    d.shade_x1 = mask;
    d.y_unit = "Hz";
    d.x_label = QStringLiteral("相对触发的时间 ms");
    d.color = uid > 0 ? theme::unit_color(uid) : QColor(theme::ACCENT_PRIMARY);
    d.empty_text = r.cfg.line < 0 ? QStringLiteral("等待数字输入触发") : QStringLiteral("窗口里还没有放电");
    psth_card_->set_title(QStringLiteral("%1 刺激前后发放率").arg(name));
    QString text = QStringLiteral("触发不到 5 次，先不下结论");
    if (r.cfg.line < 0) text = QStringLiteral("还没有触发");
    if (!trig.empty()) {
        const PeriStimulus ps = peri_stimulus(times, trig, fs, r.cfg.pre_ms, r.cfg.post_ms, r.cfg.bin_ms);
        const double per_hz = 1000.0 / (r.cfg.bin_ms * trig.size());
        for (int c : ps.counts) d.y.push_back(static_cast<float>(c * per_hz));
        const std::vector<uint32_t> cnt(ps.counts.begin(), ps.counts.end());
        const ResponseSummary s = summarize_response(cnt.data(), static_cast<int>(cnt.size()), static_cast<int>(trig.size()), r.cfg.pre_ms, r.cfg.bin_ms, mask);
        if (s.valid) {
            d.level = s.baseline_hz;
            text = s.chance < 0.01f
                ? QStringLiteral("有响应：触发后 %1 ms 最高，%2 Hz；触发前平均 %3 Hz。%4 次触发，随机放电碰巧这么高的可能不到 1%")
                      .arg(s.peak_ms, 0, 'f', 1).arg(s.peak_hz, 0, 'f', 1).arg(s.baseline_hz, 0, 'f', 1).arg(trig.size())
                : QStringLiteral("还看不出响应：最高一格 %1 Hz（触发后 %2 ms），触发前平均 %3 Hz，随机放电也可能这么高。已有 %4 次触发")
                      .arg(s.peak_hz, 0, 'f', 1).arg(s.peak_ms, 0, 'f', 1).arg(s.baseline_hz, 0, 'f', 1).arg(trig.size());
        }
    }
    psth_->set_data(std::move(d));
    verdict_->setText(text);
    status_->setText(r.cfg.line < 0 ? QString()
                     : QStringLiteral("已累计 %1 次%2").arg(r.trials.size())
                           .arg(r.skipped > 0 ? QStringLiteral("，另有 %1 次因为数据不完整没计入").arg(r.skipped) : QString()));
    map_->set_data(std::move(r), state_->channel_names(), state_->bad_channels(), mask, sort_->isChecked());
}

}  // namespace app
