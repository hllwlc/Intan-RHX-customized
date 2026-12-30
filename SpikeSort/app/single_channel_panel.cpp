#include "single_channel_panel.h"
#include "theme.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QScrollArea>
#include <QSplitter>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

namespace app {

// ---- TracePlot ----
TracePlot::TracePlot(QWidget* parent) : QWidget(parent) { setFixedHeight(120); }  // 固定高度，避免随刻度自适应导致布局向下撑开
void TracePlot::set_trace(std::vector<float> trace, float threshold) {
    trace_ = std::move(trace); threshold_ = threshold;
    update();
}
void TracePlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    const int left = 46, right = width() - 6, top = 4, bottom = height() - 4;
    // Y 轴自适应数据：≤100 按 10 分级（量程取整到 10），>100 按 100 分级。不锁最小 100。
    float max_abs = 0.0f;
    for (float v : trace_) max_abs = std::max(max_abs, std::fabs(v));
    float scale, step;
    if (max_abs <= 100.0f) { scale = std::max(10.0f, std::ceil(max_abs / 10.0f) * 10.0f); step = 10.0f; }
    else { scale = std::ceil(max_abs / 100.0f) * 100.0f; step = 100.0f; }
    float mid = (top + bottom) / 2.0f, amp = (bottom - top) / 2.0f;
    auto yof = [&](float v) { return mid - amp * (v / scale); };
    // 刻度（轴字 PLOT_FG 8pt，淡网格 alpha0.16）
    p.setFont(QFont("Microsoft YaHei", 8));
    QPen grid(QColor(255, 255, 255, 41));
    for (float tick = -scale; tick <= scale + 0.5f; tick += step) {
        float yy = yof(tick);
        p.setPen(grid);
        p.drawLine(QPointF(left, yy), QPointF(right, yy));
        p.setPen(QColor(theme::PLOT_FG));
        p.drawText(2, static_cast<int>(yy + 4), QString::number(static_cast<int>(tick)));
    }
    // 左坐标轴线（PLOT_FG）
    p.setPen(QColor(theme::PLOT_FG));
    p.drawLine(QPointF(left, top), QPointF(left, bottom));
    // 阈值线（原版 trace 用 #F59E0B 橙虚线）
    p.setPen(QPen(QColor("#F59E0B"), 1, Qt::DashLine));
    float ty = yof(threshold_);
    p.drawLine(QPointF(left, ty), QPointF(right, ty));
    // 波形
    p.setPen(QColor("#E5E5E5"));
    int n = static_cast<int>(trace_.size());
    for (int i = 1; i < n; ++i) {
        float x0 = left + (right - left) * (i - 1) / float(std::max(1, n - 1));
        float x1 = left + (right - left) * i / float(std::max(1, n - 1));
        p.drawLine(QPointF(x0, yof(trace_[i - 1])), QPointF(x1, yof(trace_[i])));
    }
}

// ---- OverlayPlot ----
OverlayPlot::OverlayPlot(QWidget* parent) : QWidget(parent) { setMinimumHeight(175); }
void OverlayPlot::set_waves(std::vector<LabeledWave> waves) { waves_ = std::move(waves); update(); }
void OverlayPlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    p.setPen(QColor(theme::PLOT_MUTED));
    p.setFont(QFont("Microsoft YaHei", 10));
    p.drawText(QRectF(0, 2, width(), 18), Qt::AlignHCenter | Qt::AlignVCenter, QStringLiteral("叠加波形"));
    const int left = 46, right = width() - 8, top = 24, bottom = height() - 28;
    if (waves_.empty()) {
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("暂无波形"));
        return;
    }
    float scale = 1.0f;
    for (const auto& w : waves_) for (float v : w.waveform) scale = std::max(scale, std::fabs(v));
    // 取整到便于读数的量程
    float nice = std::ceil(scale / 50.0f) * 50.0f;
    if (nice < 50.0f) nice = 50.0f;
    float mid = (top + bottom) / 2.0f, amp = (bottom - top) / 2.0f - 3;
    auto yof = [&](float v) { return mid - amp * (v / nice); };
    // Y 刻度（网格 alpha≈0.16，轴字 PLOT_FG）
    p.setFont(QFont("Microsoft YaHei", 8));
    QPen grid(QColor(255, 255, 255, 41));
    for (int k = -2; k <= 2; ++k) {
        float val = nice * k / 2.0f;
        float yy = yof(val);
        p.setPen(grid);
        p.drawLine(QPointF(left, yy), QPointF(right, yy));
        p.setPen(QColor(theme::PLOT_FG));
        p.drawText(14, static_cast<int>(yy + 4), QString::number(static_cast<int>(val)));
    }
    // µV 竖排左轴（与刻度数字分离）
    p.save();
    p.translate(7, (top + bottom) / 2);
    p.rotate(-90);
    p.drawText(QRectF(-18, -7, 36, 14), Qt::AlignCenter, QStringLiteral("µV"));
    p.restore();
    int W = static_cast<int>(waves_.front().waveform.size());
    // X 时间刻度（ms）：0 / 0.5 / 1 / 1.5 / 2
    auto xof_ms = [&](float ms) { return left + (right - left) * (ms * fs_per_ms_) / float(W - 1); };
    for (int t = 0; t <= 4; ++t) {
        float ms = t * 0.5f;
        float xx = xof_ms(ms);
        if (xx > right) break;
        p.setPen(grid);
        p.drawLine(QPointF(xx, top), QPointF(xx, bottom));
        p.setPen(QColor(theme::PLOT_FG));
        QString lab = (t % 2 == 0) ? QString("%1").arg(ms, 0, 'f', 0) : QString("%1").arg(ms, 0, 'f', 1);
        p.drawText(static_cast<int>(xx - 8), height() - 18, lab);
    }
    // ms 单位放刻度下方独立行（避免与刻度数字重合）
    p.drawText(QRectF(left, height() - 11, right - left, 11), Qt::AlignHCenter | Qt::AlignVCenter, QStringLiteral("ms"));
    // 阈值虚线（原版 zoom 用 #E2E8F0）
    p.setPen(QPen(QColor("#E2E8F0"), 1, Qt::DashLine));
    float ty = yof(threshold_);
    if (ty > top && ty < bottom) p.drawLine(QPointF(left, ty), QPointF(right, ty));
    for (const auto& w : waves_) {
        QColor c = theme::unit_color(w.unit_id); c.setAlpha(150); p.setPen(c);
        int n = static_cast<int>(w.waveform.size());
        QPolygonF poly; poly.reserve(n);
        for (int i = 0; i < n; ++i)
            poly << QPointF(left + (right - left) * i / float(W - 1), yof(w.waveform[i]));
        p.drawPolyline(poly);
    }
    // 无全框，仅左/下坐标轴线（PLOT_FG）
    p.setPen(QColor(theme::PLOT_FG));
    p.drawLine(QPointF(left, top), QPointF(left, bottom));
    p.drawLine(QPointF(left, bottom), QPointF(right, bottom));
}

// ---- FeaturePlot ----
FeaturePlot::FeaturePlot(QWidget* parent) : QWidget(parent) {
    setMinimumHeight(175);
    setCursor(Qt::OpenHandCursor);
    setToolTip(QStringLiteral("按住拖动可旋转，双击回到初始视角"));
}
void FeaturePlot::set_waves(std::vector<LabeledWave> waves) { waves_ = std::move(waves); update(); }
void FeaturePlot::mousePressEvent(QMouseEvent* e) { last_ = e->position(); setCursor(Qt::ClosedHandCursor); }
void FeaturePlot::mouseReleaseEvent(QMouseEvent*) { setCursor(Qt::OpenHandCursor); }
void FeaturePlot::mouseMoveEvent(QMouseEvent* e) {
    const QPointF d = e->position() - last_;
    last_ = e->position();
    yaw_ += static_cast<float>(d.x()) * 0.01f;
    pitch_ = std::clamp(pitch_ + static_cast<float>(d.y()) * 0.01f, -1.5f, 1.5f);
    update();
}
void FeaturePlot::mouseDoubleClickEvent(QMouseEvent*) { yaw_ = kYaw; pitch_ = kPitch; update(); }
void FeaturePlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    p.setPen(QColor(theme::PLOT_MUTED));
    p.setFont(QFont("Microsoft YaHei", 10));
    p.drawText(QRectF(0, 2, width(), 18), Qt::AlignHCenter | Qt::AlignVCenter,
               QStringLiteral("三维特征（PC1 / PC2 / PC3，拖动旋转，双击复位）"));
    p.setPen(QColor(theme::PLOT_BORDER));
    p.drawRect(QRectF(10, 22, width() - 20, height() - 32));
    float mn[3] = {1e9f, 1e9f, 1e9f}, mx[3] = {-1e9f, -1e9f, -1e9f};
    int cnt = 0;
    for (const auto& w : waves_) {
        if (w.coords.size() < 3) continue;
        ++cnt;
        for (int k = 0; k < 3; ++k) {
            mn[k] = std::min(mn[k], w.coords[k]);
            mx[k] = std::max(mx[k], w.coords[k]);
        }
    }
    if (cnt == 0) {
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("攒够约 64 个峰后出现"));
        return;
    }
    // 三轴用同一比例（单位都是 µV），不把小的一轴拉大造成「分得很开」的错觉。
    const float span = std::max({1e-3f, mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]});
    const float cy = std::cos(yaw_), sy = std::sin(yaw_), cp = std::cos(pitch_), sp = std::sin(pitch_);
    const QPointF mid(width() / 2.0, 22 + (height() - 32) / 2.0);
    const float half = 0.56f * std::min(width() - 20, height() - 32);
    auto project = [&](float x, float y, float z, float& depth) {
        const float x1 = cy * x + sy * z, z1 = -sy * x + cy * z;
        const float y1 = cp * y - sp * z1;
        depth = sp * y + cp * z1;
        return mid + QPointF(x1 * half, -y1 * half);
    };
    float dz;
    const QPointF o = project(-0.5f, -0.5f, -0.5f, dz);
    const char* names[3] = {"PC1", "PC2", "PC3"};
    p.setFont(QFont("Microsoft YaHei", 8));
    for (int k = 0; k < 3; ++k) {
        float v[3] = {-0.5f, -0.5f, -0.5f};
        v[k] = 0.5f;
        const QPointF e = project(v[0], v[1], v[2], dz);
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawLine(o, e);
        p.drawText(e + QPointF(3, -3), names[k]);
    }
    struct Dot { float depth; QPointF at; int uid; };
    std::vector<Dot> dots;
    dots.reserve(cnt);
    for (const auto& w : waves_) {
        if (w.coords.size() < 3) continue;
        float v[3];
        for (int k = 0; k < 3; ++k) v[k] = (w.coords[k] - 0.5f * (mn[k] + mx[k])) / span;
        Dot d;
        d.at = project(v[0], v[1], v[2], d.depth);
        d.uid = w.unit_id;
        dots.push_back(d);
    }
    std::sort(dots.begin(), dots.end(), [](const Dot& a, const Dot& b) { return a.depth > b.depth; });
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    for (const auto& d : dots) {
        QColor c = theme::unit_color(d.uid);
        c.setAlpha(210);
        p.setBrush(c);
        const float r = 2.4f - 0.9f * d.depth;  // 近大远小
        p.drawEllipse(d.at, r, r);
    }
}

// ---- SingleChannelPanel ----
SingleChannelPanel::SingleChannelPanel(std::shared_ptr<StateStore> state, QWidget* parent)
    : QWidget(parent), state_(std::move(state)) {
    setStyleSheet(QString(
        "QWidget { background-color: %1; color: %2; }"
        "QLabel { background: transparent; color: %2; }"
        "QComboBox { background-color: #F5F5F5; color: #000000; border: 1px solid #ADADAD; border-radius: 4px; padding: 3px 8px; }"
        "QComboBox QAbstractItemView { background-color: #F5F5F5; color: #000000; selection-background-color: #0067C0; selection-color: #FFFFFF; border: 1px solid #ADADAD; }"
        "QToolTip { color: #000000; background-color: #F5F5F5; border: 1px solid #ADADAD; padding: 3px 5px; }")
        .arg(theme::BG_PLOT, theme::PLOT_FG));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto* splitter = new QSplitter(Qt::Horizontal, this);

    // 左侧统计
    auto* stats_panel = new QWidget(splitter);
    stats_panel->setMinimumWidth(200); stats_panel->setMaximumWidth(320);
    stats_panel->setStyleSheet(QString("background-color:%1;").arg(theme::BG_PLOT));
    auto* sl = new QVBoxLayout(stats_panel);
    sl->setContentsMargins(10, 10, 10, 10); sl->setSpacing(2);
    auto* title = new QLabel(QStringLiteral("单通道统计"), stats_panel);
    title->setStyleSheet(QString("color:%1; font-size:15px; font-weight:600;").arg(theme::PLOT_MUTED));
    sl->addWidget(title); sl->addSpacing(6);
    const std::vector<std::pair<std::string, QString>> specs = {
        {"spikes", QStringLiteral("检测 Spike 数")},
        {"units", QStringLiteral("已分选单元")},
        {"rate", QStringLiteral("发放率")},
        {"mad", QStringLiteral("MAD")},
        {"threshold", QStringLiteral("阈值")},
        {"noise", QStringLiteral("噪声 σ")},
        {"std", QStringLiteral("波形标准差")},
        {"amplitude", QStringLiteral("波形幅值")},
        {"rms", QStringLiteral("RMS")},
        {"snr", QStringLiteral("信噪比")},
    };
    for (const auto& kv : specs) {
        auto* name = new QLabel(kv.second, stats_panel);
        name->setWordWrap(true);
        name->setStyleSheet(QString("color:%1; font-size:13px;").arg(theme::PLOT_MUTED));
        auto* value = new QLabel(QStringLiteral("—"), stats_panel);
        value->setWordWrap(true);
        value->setStyleSheet(QString("color:%1; font-size:20px; font-weight:600;").arg(theme::PLOT_FG));
        sl->addWidget(name); sl->addWidget(value); sl->addSpacing(8);
        stat_values_[kv.first] = value;
    }
    sl->addStretch(1);

    // 右侧
    auto* right = new QWidget(splitter);
    auto* rl = new QVBoxLayout(right);
    rl->setContentsMargins(6, 6, 6, 6); rl->setSpacing(5);
    auto* header = new QHBoxLayout();
    auto* ch_label = new QLabel(QStringLiteral("通道"), right);
    ch_label->setStyleSheet(QString("color:%1; font-size:12px;").arg(theme::PLOT_MUTED));
    channel_combo_ = new QComboBox(right);
    channel_combo_->setMinimumWidth(200); channel_combo_->setMaximumWidth(280);
    channel_combo_->setMaxVisibleItems(20);
    theme::apply_native_combo_style(channel_combo_);  // Fusion 会忽略 maxVisibleItems
    names_ = state_->channel_names();
    for (const auto& n : names_) channel_combo_->addItem(QString::fromStdString(n));
    connect(channel_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SingleChannelPanel::on_channel_changed);
    header->addWidget(ch_label); header->addWidget(channel_combo_); header->addStretch(1);
    rl->addLayout(header);

    trace_ = new TracePlot(right);
    rl->addWidget(trace_);

    auto* middle = new QHBoxLayout(); middle->setSpacing(6);
    overlay_ = new OverlayPlot(right);
    feature_ = new FeaturePlot(right);
    middle->addWidget(overlay_, 1); middle->addWidget(feature_, 1);
    rl->addLayout(middle, 1);

    auto* scroll = new QScrollArea(right);
    scroll->setWidgetResizable(false);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setFixedHeight(185);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    unit_container_ = new QWidget(scroll);
    unit_layout_ = new QHBoxLayout(unit_container_);
    unit_layout_->setContentsMargins(4, 4, 4, 4); unit_layout_->setSpacing(4);
    scroll->setWidget(unit_container_);
    rl->addWidget(scroll);

    splitter->addWidget(stats_panel); splitter->addWidget(right);
    splitter->setStretchFactor(0, 1); splitter->setStretchFactor(1, 4);
    splitter->setSizes({200, 920});
    root->addWidget(splitter, 1);
}

void SingleChannelPanel::on_channel_changed(int index) {
    channel_ = index;
    for (auto& kv : unit_boxes_) { unit_layout_->removeWidget(kv.second.box); kv.second.box->deleteLater(); }
    unit_boxes_.clear();
    refresh();
}

void SingleChannelPanel::set_channel(int ch) {
    if (ch < 0 || ch >= state_->num_channels()) return;
    channel_ = ch;
    channel_combo_->blockSignals(true);
    channel_combo_->setCurrentIndex(ch);
    channel_combo_->blockSignals(false);
    for (auto& kv : unit_boxes_) { unit_layout_->removeWidget(kv.second.box); kv.second.box->deleteLater(); }
    unit_boxes_.clear();
    refresh();
}

void SingleChannelPanel::rebuild_unit_row() {
    // unit 集合与「数量」用累计计数；波形缩略用每 unit 独立最近 30 条。
    auto counts = state_->channel_unit_counts(channel_);
    quality_.clear();
    for (const auto& q : state_->unit_summaries(channel_)) quality_[q.uid] = q;
    int64_t total = state_->channel_spike_count(channel_);
    // 移除累计计数中已不存在的 unit 盒子。
    for (auto it = unit_boxes_.begin(); it != unit_boxes_.end();) {
        if (counts.find(it->first) == counts.end()) {
            unit_layout_->removeWidget(it->second.box);
            it->second.box->deleteLater();
            it = unit_boxes_.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto& kv : counts) {
        int uid = kv.first;
        if (unit_boxes_.find(uid) == unit_boxes_.end()) {
            UnitBox ub;
            ub.box = new QFrame(unit_container_);
            ub.box->setFixedSize(300, 160);
            ub.box->setStyleSheet(QString("background:%1; border:1px solid #444;").arg(theme::BG_PLOT));
            auto* bl = new QVBoxLayout(ub.box);
            bl->setContentsMargins(4, 4, 4, 4); bl->setSpacing(2);
            auto* hdr = new QLabel(uid == 0 ? QStringLiteral("U0 未归类") : QStringLiteral("U%1").arg(uid), ub.box);
            hdr->setStyleSheet(QString("color:%1; font-size:12px; font-weight:600;")
                                   .arg(theme::unit_color(uid).name()));
            bl->addWidget(hdr);
            auto* body = new QHBoxLayout();
            body->setSpacing(4);
            ub.wave = new QLabel(ub.box);
            body->addWidget(ub.wave);
            ub.stats = new QLabel(ub.box);
            ub.stats->setStyleSheet(QString("color:%1; font-size:10px;").arg(theme::PLOT_FG));
            ub.stats->setWordWrap(true);
            ub.stats->setAlignment(Qt::AlignTop | Qt::AlignLeft);
            body->addWidget(ub.stats, 1);
            bl->addLayout(body, 1);
            unit_layout_->addWidget(ub.box);
            unit_boxes_[uid] = ub;
        }
        update_unit_box(uid, state_->channel_unit_waveforms(channel_, uid), kv.second, total);
    }
    unit_container_->adjustSize();
}

void SingleChannelPanel::update_unit_box(int uid, const std::vector<LabeledWave>& ws, int64_t count, int64_t total) {
    auto it = unit_boxes_.find(uid);
    if (it == unit_boxes_.end()) return;
    UnitBox& ub = it->second;
    // 波形缩略（左，近期 detail）
    const int img_w = 170, img_h = 120;
    QImage img(img_w, img_h, QImage::Format_RGB32);
    img.fill(QColor(theme::BG_PLOT));
    if (!ws.empty()) {
        QPainter pp(&img);
        float scale = 1.0f;
        for (const auto& w : ws) for (float v : w.waveform) scale = std::max(scale, std::fabs(v));
        float mid = img_h / 2.0f, amp = img_h / 2.0f - 4;
        const int W = static_cast<int>(ws.front().waveform.size());
        for (const auto& w : ws) {
            QColor c = theme::unit_color(uid); c.setAlpha(120); pp.setPen(c);
            int n = static_cast<int>(w.waveform.size());
            for (int i = 1; i < n; ++i)
                pp.drawLine(QPointF(img_w * (i - 1) / (W - 1), mid - amp * w.waveform[i - 1] / scale),
                            QPointF(img_w * i / (W - 1), mid - amp * w.waveform[i] / scale));
        }
        pp.end();
    }
    ub.wave->setPixmap(QPixmap::fromImage(img));
    // 统计（右侧竖排）：全部按本段累计，发放率分母是本段已分选时长。
    const UnitSummary q = quality_[uid];
    QString text = QStringLiteral("数量 %1（%2%）\n平均 %3 Hz\n波谷 %4 µV\n信噪比 %5")
                       .arg(count)
                       .arg(total > 0 ? 100.0 * count / total : 0.0, 0, 'f', 1)
                       .arg(q.rate_hz, 0, 'f', 1).arg(q.peak_uv, 0, 'f', 0).arg(q.snr, 0, 'f', 1);
    if (uid > 0) text += QStringLiteral("\n<2ms 间隔 %1/%2\n%3")
                             .arg(q.isi_short).arg(q.isi_pairs).arg(QString::fromUtf8(grade_text(q.grade)));
    ub.stats->setText(text);
}

void SingleChannelPanel::refresh() {
    if (auto names = state_->channel_names(); names != names_) {
        names_ = std::move(names);
        channel_combo_->blockSignals(true);
        channel_combo_->clear();
        for (const auto& n : names_) channel_combo_->addItem(QString::fromStdString(n));
        channel_ = 0;
        channel_combo_->blockSignals(false);
    }
    overlay_->set_samples_per_ms(static_cast<float>(state_->sample_rate() / 1000.0));
    auto waves = state_->channel_all_unit_waveforms(channel_);  // 叠加=各 unit 波形汇总
    auto trace = state_->channel_trace(channel_, 2000);     // 原版 trace max_points=2000
    float eff_thr = state_->channel_threshold(channel_, threshold_);  // 实际检波阈值（MAD 模式逐通道）
    trace_->set_trace(trace, eff_thr);
    overlay_->set_threshold(eff_thr);
    overlay_->set_waves(waves);
    feature_->set_waves(state_->channel_detail(channel_, 600));  // 特征散点 detail 600
    rebuild_unit_row();  // unit 缩略用每 unit 独立最近 30 条

    // 噪声/标准差/幅值与检波阈值、全通道页共用同一份统计（工作线程约 1 秒更新一次）。
    const ChannelNoise ns = state_->channel_noise(channel_);
    const bool has = ns.valid;
    const float noise = ns.sigma, stdv = ns.stdev, amp = ns.amp99, mad = ns.mad, rms = ns.rms;
    stat_values_["spikes"]->setText(QString::number(state_->channel_spike_count(channel_)));
    {
        auto uc = state_->channel_unit_counts(channel_);
        int sorted_units = 0;
        for (const auto& kv : uc) if (kv.first > 0) sorted_units++;
        stat_values_["units"]->setText(QString::number(sorted_units));
    }
    stat_values_["rate"]->setText(QString("%1 Hz").arg(state_->channel_rate(channel_), 0, 'f', 1));
    stat_values_["mad"]->setText(has ? QString("%1 µV").arg(mad, 0, 'f', 1) : QStringLiteral("—"));
    stat_values_["threshold"]->setText(QString("%1 µV").arg(state_->channel_threshold(channel_, threshold_), 0, 'f', 1));
    stat_values_["noise"]->setText(has ? QString("%1 µV").arg(noise, 0, 'f', 1) : QStringLiteral("—"));
    stat_values_["std"]->setText(has ? QString("%1 µV").arg(stdv, 0, 'f', 1) : QStringLiteral("—"));
    stat_values_["amplitude"]->setText(has ? QString("%1 µV").arg(amp, 0, 'f', 1) : QStringLiteral("—"));
    stat_values_["rms"]->setText(has ? QString("%1 µV").arg(rms, 0, 'f', 1) : QStringLiteral("—"));
    stat_values_["snr"]->setText(has && noise > 1e-6f ? QString("%1").arg(amp / noise, 0, 'f', 2)
                                                      : QStringLiteral("—"));
}

}  // namespace app
