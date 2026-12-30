#include "single_channel_panel.h"

#include <QToolButton>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPolygonF>
#include <QScrollArea>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "analysis.h"
#include "hud.h"
#include "plots.h"
#include "theme.h"

namespace app {

// ---- UnitCard ----
UnitCard::UnitCard(QWidget* parent) : QWidget(parent) { setFixedSize(292, 164); }

void UnitCard::set_data(UnitSummary u, int64_t total, std::vector<LabeledWave> waves, std::vector<int> acg, float scale) {
    u_ = u;
    total_ = total;
    waves_ = std::move(waves);
    acg_ = std::move(acg);
    scale_ = scale;
    update();
}

void UnitCard::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor c = theme::unit_color(u_.uid);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(QPen(QColor(theme::BORDER_COLOR), 1));
    p.setBrush(QColor("#0d1a28"));
    p.drawRoundedRect(r, 5, 5);
    p.fillRect(QRectF(1, 6, 3, 18), c);
    draw_unit_marker(p, u_.uid, QPointF(16, 15), 5, c);
    p.setFont(theme::num_font(15));
    p.setPen(QColor("#f2f8fd"));
    p.drawText(QRectF(28, 5, 60, 20), Qt::AlignLeft | Qt::AlignVCenter, u_.uid > 0 ? QStringLiteral("U%1").arg(u_.uid) : QStringLiteral("未归类"));
    p.setFont(theme::font(11));
    const bool warn = u_.grade == UnitGrade::Multi || u_.grade == UnitGrade::NearThreshold;
    p.setPen(u_.uid <= 0 ? QColor(theme::TEXT_MUTED) : u_.grade == UnitGrade::Good ? QColor(theme::ACCENT_PRIMARY) : warn ? QColor(theme::ACCENT_AMBER) : QColor("#b4c8d9"));
    p.drawText(QRectF(80, 5, width() - 90, 20), Qt::AlignRight | Qt::AlignVCenter,
               u_.uid <= 0 ? QStringLiteral("不算单元") : (u_.grade == UnitGrade::Good ? QStringLiteral("✓ ") : warn ? QStringLiteral("△ ") : QString()) + QString::fromUtf8(grade_text(u_.grade)));
    const QRectF wave(8, 30, 138, 84), hist(152, 30, 132, 84);
    p.fillRect(wave, QColor(theme::BG_PLOT));
    p.fillRect(hist, QColor(theme::BG_PLOT));
    const float hi = scale_;  // 同一道的几张卡用同一量程，可以直接比大小；个别离群的细线会被裁掉
    p.save();
    p.setClipRect(wave);
    std::vector<double> mean;
    auto poly = [&](const auto& w) {
        QPolygonF q;
        for (size_t i = 0; i < w.size(); ++i)
            q << QPointF(wave.left() + 3 + (wave.width() - 6) * i / std::max<size_t>(1, w.size() - 1), wave.center().y() - (wave.height() / 2 - 4) * w[i] / hi);
        return q;
    };
    for (const auto& w : waves_) {
        QColor q = c;
        q.setAlpha(60);
        p.setPen(QPen(q, 1));
        p.drawPolyline(poly(w.waveform));
        mean.resize(w.waveform.size(), 0.0);
        for (size_t i = 0; i < std::min(mean.size(), w.waveform.size()); ++i) mean[i] += w.waveform[i] / waves_.size();
    }
    if (!mean.empty()) { p.setPen(QPen(c.lighter(115), 2)); p.drawPolyline(poly(mean)); }
    p.restore();
    p.setFont(theme::num_font(10, false));
    p.setPen(QColor(theme::PLOT_MUTED));
    p.drawText(wave.adjusted(4, 1, -4, 0), Qt::AlignLeft | Qt::AlignTop, QStringLiteral("±%1 µV").arg(std::lround(hi)));
    int top = 0;
    for (int v : acg_) top = std::max(top, v);
    if (u_.uid > 0 && top > 0) {
        const double bw = (hist.width() - 6) / acg_.size();
        p.setPen(Qt::NoPen);
        QColor q = c;
        q.setAlpha(210);
        p.setBrush(q);
        for (size_t i = 0; i < acg_.size(); ++i) {
            const double h = (hist.height() - 24) * acg_[i] / top;
            if (h > 0) p.drawRect(QRectF(hist.left() + 3 + i * bw, hist.bottom() - 18 - h, std::max(1.0, bw - 0.4), h));
        }
        p.setPen(QPen(QColor(theme::ACCENT_AMBER), 1, Qt::DashLine));
        p.drawLine(QPointF(hist.center().x(), hist.top() + 4), QPointF(hist.center().x(), hist.bottom() - 18));
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(hist.adjusted(4, 0, -4, -1), Qt::AlignHCenter | Qt::AlignBottom, QStringLiteral("自相关 ±25 ms"));
    } else {
        hud::placeholder(p, hist, u_.uid > 0 ? QStringLiteral("放电还不够") : QStringLiteral("没归进任何单元的峰"));
    }
    p.setFont(theme::num_font(12, false));
    p.setPen(QColor("#dce8f4"));
    p.drawText(QRectF(9, 118, width() - 14, 19), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("%1 次（%2%） · 平均 %3 Hz").arg(u_.count).arg(total_ > 0 ? 100.0 * u_.count / total_ : 0, 0, 'f', 0).arg(u_.rate_hz, 0, 'f', 1));
    p.drawText(QRectF(9, 138, width() - 14, 19), Qt::AlignLeft | Qt::AlignVCenter,
               u_.uid > 0 ? QStringLiteral("波谷 %1 µV · 信噪比 %2 · <2ms %3/%4").arg(u_.peak_uv, 0, 'f', 0).arg(u_.snr, 0, 'f', 1).arg(u_.isi_short).arg(u_.isi_pairs)
                          : QStringLiteral("波谷 %1 µV").arg(u_.peak_uv, 0, 'f', 0));
}

// ---- SingleChannelPanel ----
SingleChannelPanel::SingleChannelPanel(std::shared_ptr<StateStore> state, QWidget* parent) : QWidget(parent), state_(std::move(state)) {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(8);
    stats_card_ = new Card(QStringLiteral("统计"), this);
    stats_card_->setFixedWidth(206);
    const std::vector<std::tuple<std::string, QString, QString>> specs = {
        {"rate", QStringLiteral("发放率（最近 2 秒）"), QString()},
        {"mean", QStringLiteral("发放率（本段平均）"), QStringLiteral("本段 = 上次清除数据或更换算法以来")},
        {"spikes", QStringLiteral("检出的放电（本段）"), QString()},
        {"units", QStringLiteral("分出的单元"), QStringLiteral("软件按波形分出的组，不等于神经元个数")},
        {"snr", QStringLiteral("最好的单元信噪比"), QStringLiteral("|平均波谷| ÷ 噪声 σ")},
        {"noise", QStringLiteral("噪声 σ"), QStringLiteral("1.4826 × 中位绝对偏差，约每秒重估一次")},
        {"threshold", QStringLiteral("检出阈值"), QString()},
        {"rms", QStringLiteral("RMS"), QStringLiteral("最近 0.4 秒滤波后波形的均方根，含放电")},
        {"amp", QStringLiteral("波形幅值（99 分位）"), QStringLiteral("最近 0.4 秒 |波形| 的 99 分位，多数时候反映的是噪声而不是放电")},
    };
    for (const auto& [key, text, tip] : specs) {
        auto* name = new QLabel(text, stats_card_);
        name->setStyleSheet(QString("color:%1; font-size:12px;").arg(theme::TEXT_MUTED));
        auto* value = new QLabel(QStringLiteral("—"), stats_card_);
        value->setFont(theme::num_font(20));
        value->setStyleSheet(QString("color:%1; font-size:20px;").arg("#eaf4fd"));
        name->setToolTip(tip);
        value->setToolTip(tip);
        stats_card_->body()->addWidget(name);
        stats_card_->body()->addWidget(value);
        values_[key] = value;
    }
    stats_card_->body()->addStretch(1);
    root->addWidget(stats_card_);

    auto* right = new QVBoxLayout();
    right->setSpacing(8);
    scope_card_ = new Card(QStringLiteral("连续波形"), this);
    scope_card_->set_note(QStringLiteral("检出的放电按单元上色，下方标形状；按住橙色阈值线可以上下拖"));
    scope_ = new ScopePlot(scope_card_);
    scope_card_->body()->addWidget(scope_, 1);
    scope_->set_threshold_editable(true);
    connect(scope_, &ScopePlot::thresholdDragged, this, &SingleChannelPanel::thresholdDragged);
    right->addWidget(scope_card_, 30);
    auto* mid = new QHBoxLayout();
    mid->setSpacing(8);
    auto* a = new Card(QStringLiteral("放电波形"), this);
    a->set_note(QStringLiteral("细线为各次放电，越新越亮；粗线为平均"));
    overlay_ = new OverlayPlot(a);
    keep_btn_ = new QToolButton(a);
    keep_btn_->setText(QStringLiteral("留对照"));
    keep_btn_->setCheckable(true);
    keep_btn_->setToolTip(QStringLiteral("把此刻各单元的平均波形留成虚线，给药、挪电极或刺激之后对着看有没有变。再点一次去掉"));
    connect(keep_btn_, &QToolButton::toggled, this, [this](bool on) {
        if (on) overlay_->keep_reference(QDateTime::currentDateTime().toString("HH:mm:ss"));
        else overlay_->clear_reference();
    });
    a->header()->addWidget(keep_btn_);
    a->body()->addWidget(overlay_, 1);
    auto* b = new Card(QStringLiteral("三维特征"), this);
    b->set_note(QStringLiteral("前三个主成分；拖动旋转，滚轮缩放，双击复位"));
    feature_ = new FeaturePlot(b);
    b->body()->addWidget(feature_, 1);
    mid->addWidget(a, 1);
    mid->addWidget(b, 1);
    right->addLayout(mid, 46);
    auto* scroll = unit_scroll_ = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setFixedHeight(180);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    unit_host_ = new QWidget(scroll);
    unit_row_ = new QHBoxLayout(unit_host_);
    unit_row_->setContentsMargins(0, 0, 0, 0);
    unit_row_->setSpacing(8);
    unit_row_->addStretch(1);
    scroll->setWidget(unit_host_);
    right->addWidget(scroll);
    root->addLayout(right, 1);
}

void SingleChannelPanel::set_channel(int ch) {
    if (ch < 0 || ch >= state_->num_channels()) return;
    if (ch != channel_) keep_btn_->setChecked(false);  // 对照只对这一道有意义
    channel_ = ch;
    mid_.invalidate();
}

void SingleChannelPanel::refresh_units() {
    const auto units = state_->unit_summaries(channel_);
    const int64_t total = state_->channel_spike_count(channel_);
    std::map<int, std::vector<int64_t>> t;
    for (const auto& m : state_->channel_history(channel_)) if (m.uid > 0) t[m.uid].push_back(apart(m, state_->sample_rate()));
    for (auto it = cards_.begin(); it != cards_.end();) {
        const bool alive = std::any_of(units.begin(), units.end(), [&](const UnitSummary& u) { return u.uid == it->first; });
        if (alive) { ++it; continue; }
        unit_row_->removeWidget(it->second);
        it->second->deleteLater();
        it = cards_.erase(it);
    }
    float scale = 20.0f;
    for (const auto& u : units) if (u.uid > 0) scale = std::max(scale, 1.5f * std::fabs(u.peak_uv));
    if (units.size() == 1 && units.front().uid <= 0) scale = std::max(scale, 1.5f * std::fabs(units.front().peak_uv));
    scale = nice_scale(scale);
    for (const auto& u : units) {
        auto& card = cards_[u.uid];
        if (!card) {
            card = new UnitCard(unit_host_);
            // 有编号的按编号排，未归类放最后
            int at = 0;
            for (const auto& kv : cards_) if (kv.first > 0 && (u.uid <= 0 || kv.first < u.uid) && kv.second != card) ++at;
            unit_row_->insertWidget(at, card);
        }
        auto& q = t[u.uid];
        std::sort(q.begin(), q.end());
        std::vector<int> acg;
        if (q.size() >= 10) acg = correlogram(q, q, state_->sample_rate(), 25, 1, true);
        card->set_data(u, total, state_->channel_unit_waveforms(channel_, u.uid), std::move(acg), scale);
    }
}

// 没有放电时把单元卡的地方让给上面的图。小屏又打开了设置、放不下整页时也先收起单元卡，保住波形。
void SingleChannelPanel::place_cards() {
    constexpr int kEnoughForCards = 480;
    unit_scroll_->setVisible(!cards_.empty() && window()->height() - mapTo(window(), QPoint(0, 0)).y() >= kEnoughForCards);
}

void SingleChannelPanel::refresh() {
    place_cards();
    scope_->set_data(state_->scope(channel_, 15000));
    if (mid_.isValid() && mid_.elapsed() < 200) return;
    mid_.restart();
    const float thr = state_->channel_threshold(channel_, -50.0f);
    overlay_->set_threshold(thr);
    overlay_->set_waves(state_->channel_all_unit_waveforms(channel_), state_->raw_time(), state_->sample_rate());
    feature_->set_waves(state_->channel_detail(channel_, 600));
    refresh_units();
    place_cards();  // 存小结只刷新这一次就截图，要按刚换好的卡片来
    const ChannelNoise n = state_->channel_noise(channel_);
    const QString name = QString::fromStdString(state_->channel_name(channel_));
    scope_card_->set_title(QStringLiteral("%1 连续波形").arg(name));
    stats_card_->set_title(name);
    stats_card_->set_note(state_->channel_bad(channel_) ? QStringLiteral("坏道") : QString());
    int units = 0;
    float best = 0;
    for (const auto& u : state_->unit_summaries(channel_)) if (u.uid > 0) { ++units; best = std::max(best, u.snr); }
    const double sec = state_->sorted_samples() / state_->sample_rate();
    auto uv = [&](float v) { return n.valid ? QStringLiteral("%1 µV").arg(v, 0, 'f', 1) : QStringLiteral("—"); };
    const auto shown = state_->numbers();
    const float rate = channel_ < static_cast<int>(shown->live.ch.size()) ? shown->live.ch[channel_].rate : 0.0f;
    values_["rate"]->setText(QStringLiteral("%1 Hz").arg(rate, 0, 'f', 1));
    values_["mean"]->setText(sec > 0.5 ? QStringLiteral("%1 Hz").arg(state_->channel_spike_count(channel_) / sec, 0, 'f', 1) : QStringLiteral("—"));
    values_["spikes"]->setText(hud::compact(static_cast<double>(state_->channel_spike_count(channel_))));
    values_["units"]->setText(QString::number(units));
    values_["snr"]->setText(units ? QString::number(best, 'f', 1) : QStringLiteral("—"));
    values_["noise"]->setText(uv(n.sigma));
    values_["threshold"]->setText(n.valid ? QStringLiteral("%1 µV").arg(thr, 0, 'f', 1).replace('-', QChar(0x2212)) : QStringLiteral("—"));
    values_["rms"]->setText(uv(n.rms));
    values_["amp"]->setText(uv(n.amp99));
}

}  // namespace app
