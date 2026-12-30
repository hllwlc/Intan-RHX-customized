#include "spectrum_panel.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "analysis.h"
#include "hud.h"
#include "theme.h"

namespace app {

namespace {
constexpr int kFallCols = 300, kFallRows = 160;
float to_db(float v) { return 10.0f * std::log10(std::max(v, 1e-9f)); }
}  // namespace

// ---- PsdPlot ----
PsdPlot::PsdPlot(QWidget* parent) : QWidget(parent) {
    setMinimumSize(220, 130);
    setMouseTracking(true);
}

void PsdPlot::set_data(std::vector<float> psd, double fs, double lo, double hi, bool log_x, double mains) {
    const bool rescale = psd_.empty() || lo != lo_ || hi != hi_;
    psd_ = std::move(psd);
    fs_ = fs;
    lo_ = lo;
    hi_ = std::min(hi, fs / 2);
    log_ = log_x;
    mains_ = mains;
    if (!psd_.empty()) {
        const double df = fs_ / (2.0 * (psd_.size() - 1));
        float a = 1e9f, b = -1e9f;
        for (size_t k = 1; k < psd_.size(); ++k) {
            if (k * df < lo_ || k * df > hi_) continue;
            a = std::min(a, to_db(psd_[k]));
            b = std::max(b, to_db(psd_[k]));
        }
        const float want_top = 10.0f * std::ceil((b + 3) / 10.0f), want_bottom = 10.0f * std::floor(std::max(a, b - 80) / 10.0f);
        // 量程变大立即跟，变小要差出两格才收，坐标轴不来回抖
        if (rescale || want_top > top_ || want_top < top_ - 15) top_ = want_top;
        if (rescale || want_bottom < bottom_ || want_bottom > bottom_ + 15) bottom_ = std::min(want_bottom, top_ - 20);
    }
    update();
}

void PsdPlot::mouseMoveEvent(QMouseEvent* e) { cursor_ = e->position().x(); update(); }
void PsdPlot::leaveEvent(QEvent*) { cursor_ = -1; update(); }

void PsdPlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    if (psd_.empty()) { hud::placeholder(p, rect(), empty_); return; }
    const QRectF a(44, 14, width() - 56, height() - 48);
    const double df = fs_ / (2.0 * (psd_.size() - 1)), l0 = std::log10(lo_), l1 = std::log10(hi_);
    auto xof = [&](double f) { return a.left() + a.width() * (log_ ? (std::log10(f) - l0) / (l1 - l0) : (f - lo_) / (hi_ - lo_)); };
    auto yof = [&](float db) { return a.top() + a.height() * std::clamp((top_ - db) / (top_ - bottom_), 0.0f, 1.0f); };
    p.setFont(theme::num_font(10, false));
    for (float db = bottom_; db <= top_ + 0.1f; db += (top_ - bottom_ > 50 ? 20 : 10)) {
        p.setPen(QColor(theme::GRID));
        p.drawLine(QPointF(a.left(), yof(db)), QPointF(a.right(), yof(db)));
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(QRectF(0, yof(db) - 7, 40, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(std::lround(db)).replace('-', QChar(0x2212)));
    }
    std::vector<double> ticks;
    if (log_) for (double d = 1; d <= hi_; d *= 10) for (int m : {1, 2, 5}) { if (d * m >= lo_ && d * m <= hi_) ticks.push_back(d * m); }
    else {
        const double raw = (hi_ - lo_) / 6, mag = std::pow(10.0, std::floor(std::log10(raw)));
        const double step = raw / mag > 5 ? 10 * mag : raw / mag > 2 ? 5 * mag : raw / mag > 1 ? 2 * mag : mag;
        for (double f = 0; f <= hi_ + 1e-9; f += step) if (f >= lo_ - step * 0.01 || f == 0) ticks.push_back(std::max(f, lo_));
    }
    for (double f : ticks) {
        p.setPen(QColor(theme::GRID));
        p.drawLine(QPointF(xof(f), a.top()), QPointF(xof(f), a.bottom()));
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(QRectF(xof(f) - 28, a.bottom() + 4, 56, 14), Qt::AlignHCenter, f >= 1000 ? QStringLiteral("%1k").arg(f / 1000, 0, 'g', 3) : QString::number(f, 'g', 3));
    }
    p.setFont(theme::font(10));
    p.drawText(QRectF(4, 0, 40, 12), Qt::AlignLeft, "dB");
    p.drawText(QRectF(a.left(), a.bottom() + 18, a.width(), 14), Qt::AlignHCenter, QStringLiteral("频率 Hz"));
    p.setRenderHint(QPainter::Antialiasing);
    if (mains_ > 0) {
        p.setPen(QPen(QColor(255, 182, 94, 120), 1, Qt::DashLine));
        int n = 0;
        for (double f = mains_; f <= hi_ && n < 12; f += mains_, ++n) if (f >= lo_) p.drawLine(QPointF(xof(f), a.top()), QPointF(xof(f), a.bottom()));
        p.setPen(QColor(theme::ACCENT_AMBER));
        if (mains_ >= lo_ && mains_ <= hi_) p.drawText(QRectF(xof(mains_) + 3, a.top(), 90, 14), Qt::AlignLeft, QStringLiteral("工频 %1 Hz").arg(mains_));
    }
    // 每个像素列取最大值，窄的工频尖峰不会被跳过
    QPainterPath line;
    bool pen = false;
    double px = -1;
    float best = -1e9f;
    for (size_t k = 1; k < psd_.size(); ++k) {
        const double f = k * df;
        if (f < lo_ || f > hi_) continue;
        const double x = xof(f);
        best = std::max(best, to_db(psd_[k]));
        if (px >= 0 && x - px < 1.0) continue;
        if (pen) line.lineTo(x, yof(best)); else line.moveTo(x, yof(best));
        pen = true;
        px = x;
        best = -1e9f;
    }
    QPainterPath fill = line;
    fill.lineTo(QPointF(line.currentPosition().x(), a.bottom()));
    fill.lineTo(QPointF(a.left(), a.bottom()));
    fill.closeSubpath();
    QLinearGradient g(a.topLeft(), a.bottomLeft());
    g.setColorAt(0, QColor(115, 186, 250, 105));
    g.setColorAt(1, QColor(115, 186, 250, 8));
    p.fillPath(fill, g);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor("#8fd0ff"), 1.5));
    p.drawPath(line);
    if (cursor_ >= a.left() && cursor_ <= a.right()) {
        const double q = (cursor_ - a.left()) / a.width(), f = log_ ? std::pow(10.0, l0 + q * (l1 - l0)) : lo_ + q * (hi_ - lo_);
        const size_t k = std::clamp<size_t>(static_cast<size_t>(std::lround(f / df)), 1, psd_.size() - 1);
        p.setPen(QPen(QColor(220, 232, 244, 140), 1));
        p.drawLine(QPointF(cursor_, a.top()), QPointF(cursor_, a.bottom()));
        const QRectF tag(std::min(cursor_ + 8, a.right() - 128), a.top() + 18, 126, 18);
        p.setBrush(QColor(8, 20, 33, 225));
        p.drawRoundedRect(tag, 3, 3);
        p.setFont(theme::num_font(11));
        p.setPen(QColor("#f2f8fd"));
        p.drawText(tag, Qt::AlignCenter, QStringLiteral("%1 Hz · %2 dB").arg(k * df, 0, 'f', f < 100 ? 1 : 0).arg(to_db(psd_[k]), 0, 'f', 1));
    }
}

// ---- Waterfall ----
Waterfall::Waterfall(QWidget* parent) : QWidget(parent), image_(kFallCols, kFallRows, QImage::Format_RGB32) {
    setMinimumSize(220, 110);
    reset();
}
void Waterfall::reset() { image_.fill(QColor(theme::BG_PLOT)); head_ = filled_ = 0; top_ = -200; update(); }

void Waterfall::push(const std::vector<float>& psd, double fs, double hi_hz, double seconds) {
    if (hi_hz != hi_) { hi_ = hi_hz; reset(); }
    step_s_ = seconds;
    if (psd.size() < 2) {  // 这一刻没有波形：留一列空白，时间轴不错位
        for (int r = 0; r < kFallRows; ++r) reinterpret_cast<QRgb*>(image_.scanLine(r))[head_] = QColor(theme::BG_PLOT).rgb();
        head_ = (head_ + 1) % kFallCols;
        if (filled_ > 0) filled_ = std::min(filled_ + 1, kFallCols);
        update();
        return;
    }
    const double df = fs / (2.0 * (psd.size() - 1));
    std::vector<float> db(kFallRows, -200.0f);
    float peak = -200.0f;
    for (int r = 0; r < kFallRows; ++r) {
        const double f0 = hi_ * r / kFallRows, f1 = hi_ * (r + 1) / kFallRows;
        const size_t k0 = std::max<size_t>(1, static_cast<size_t>(f0 / df)), k1 = std::max<size_t>(k0 + 1, static_cast<size_t>(std::ceil(f1 / df)));
        for (size_t k = k0; k < std::min(k1, psd.size()); ++k) db[r] = std::max(db[r], to_db(psd[k]));
        peak = std::max(peak, db[r]);
    }
    top_ = top_ < -150 ? peak : top_ + (peak - top_) * (peak > top_ ? 0.3f : 0.03f);
    for (int r = 0; r < kFallRows; ++r)
        reinterpret_cast<QRgb*>(image_.scanLine(kFallRows - 1 - r))[head_] = theme::heat_color((db[r] - (top_ - 55.0f)) / 55.0f).rgb();
    head_ = (head_ + 1) % kFallCols;
    filled_ = std::min(filled_ + 1, kFallCols);
    update();
}

void Waterfall::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    const QRectF a(44, 18, width() - 44 - 66, height() - 40);
    if (filled_ == 0) { hud::placeholder(p, rect(), QStringLiteral("等待宽带波形")); return; }
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const double cw = a.width() / kFallCols;
    p.save();
    p.setClipRect(a);
    p.translate(-std::min<double>(lag_, kFallCols) * cw, 0);
    p.drawImage(QRectF(a.left(), a.top(), (kFallCols - head_) * cw, a.height()), image_, QRectF(head_, 0, kFallCols - head_, kFallRows));
    if (head_ > 0) p.drawImage(QRectF(a.left() + (kFallCols - head_) * cw, a.top(), head_ * cw, a.height()), image_, QRectF(0, 0, head_, kFallRows));
    p.restore();
    const double have = std::min(1.0, (filled_ + lag_) / kFallCols), none = a.width() * (1.0 - have);
    if (none > 2) {  // 还没有数据的一段铺斜纹，和点阵页一样
        p.fillRect(QRectF(a.left(), a.top(), none, a.height()), QBrush(QColor(120, 150, 175, 40), Qt::BDiagPattern));
        p.setPen(QColor(theme::PLOT_MUTED));
        p.setFont(theme::font(11));
        if (none > 110) p.drawText(QRectF(a.left() + 8, a.top() + 6, none, 16), QStringLiteral("还没有数据"));
    }
    const QRectF bar(width() - 54, a.top(), 11, a.height());
    for (int i = 0; i < static_cast<int>(bar.height()); ++i)
        p.fillRect(QRectF(bar.left(), bar.bottom() - i - 1, bar.width(), 1.3), theme::heat_color(i / static_cast<float>(bar.height())));
    p.setFont(theme::num_font(10, false));
    p.setPen(QColor(theme::PLOT_MUTED));
    p.drawText(QRectF(bar.left() - 14, 2, 66, 14), Qt::AlignLeft, "dB");
    p.drawText(QRectF(bar.right() + 3, bar.top() - 6, 38, 14), Qt::AlignLeft, QString::number(std::lround(top_)).replace('-', QChar(0x2212)));
    p.drawText(QRectF(bar.right() + 3, bar.bottom() - 9, 38, 14), Qt::AlignLeft, QString::number(std::lround(top_ - 55)).replace('-', QChar(0x2212)));
    p.drawText(QRectF(0, 2, 40, 14), Qt::AlignRight, "Hz");
    p.setFont(theme::num_font(10, false));
    p.setPen(QColor(theme::PLOT_MUTED));
    for (int k = 0; k <= 4; ++k) {
        const double y = a.bottom() - a.height() * k / 4, f = hi_ * k / 4;
        p.drawText(QRectF(0, y - (k == 0 ? 11 : 7), 40, 14), Qt::AlignRight | Qt::AlignVCenter, f >= 1000 ? QStringLiteral("%1k").arg(f / 1000, 0, 'g', 3) : QString::number(f, 'f', 0));
        const double x = a.left() + a.width() * k / 4;
        p.drawText(QRectF(x - 40, a.bottom() + 5, k == 4 ? 46 : 80, 14), k == 4 ? Qt::AlignRight : Qt::AlignHCenter,
                   k == 4 ? QStringLiteral("现在") : QStringLiteral("−%1 s").arg(kFallCols * step_s_ * (4 - k) / 4, 0, 'g', 3));
    }
}

// ---- SpectrumPanel ----
SpectrumPanel::SpectrumPanel(std::shared_ptr<StateStore> state, QWidget* parent) : QWidget(parent), state_(std::move(state)) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(8);
    auto* bar = new QFrame(this);
    bar->setObjectName("ControlBar");
    auto* h = new QHBoxLayout(bar);
    h->setContentsMargins(10, 6, 10, 6);
    h->setSpacing(8);
    h->addWidget(new QLabel(QStringLiteral("频率范围"), bar));
    range_ = new QComboBox(bar);
    range_->addItem(QStringLiteral("0–200 Hz"), 200);
    range_->addItem(QStringLiteral("0–1000 Hz"), 1000);
    range_->addItem(QStringLiteral("0–8000 Hz"), 8000);
    h->addWidget(range_);
    h->addWidget(new QLabel(QStringLiteral("工频"), bar));
    mains_ = new QComboBox(bar);
    mains_->addItem(QStringLiteral("50 Hz"), 50);
    mains_->addItem(QStringLiteral("60 Hz"), 60);
    h->addWidget(mains_);
    verdict_ = new QLabel(bar);
    h->addWidget(verdict_, 1);
    root->addWidget(bar);
    auto* top = new QHBoxLayout();
    top->setSpacing(8);
    psd_card_ = new Card(QStringLiteral("电压功率谱"), this);
    psd_card_->set_note(QStringLiteral("宽带波形，最近约 2 秒平均，纵轴 dB（相对 1 µV²/Hz）"));
    psd_ = new PsdPlot(psd_card_);
    psd_->set_empty_text(QStringLiteral("等待宽带波形"));
    psd_card_->body()->addWidget(psd_, 1);
    top->addWidget(psd_card_, 58);
    rhythm_card_ = new Card(QStringLiteral("放电节律谱"), this);
    rhythm_card_->set_note(QStringLiteral("放电时刻的功率谱，dB（相对 1 Hz²/Hz）；尖峰说明有固定节奏"));
    rhythm_ = new PsdPlot(rhythm_card_);
    rhythm_->set_empty_text(QStringLiteral("放电还不够，至少要 50 次、约 5 秒"));
    rhythm_card_->body()->addWidget(rhythm_, 1);
    top->addWidget(rhythm_card_, 42);
    root->addLayout(top, 55);
    fall_card_ = new Card(QStringLiteral("时频图"), this);
    fall_card_->set_note(QStringLiteral("越亮越强；横着的亮线是持续的单频干扰，竖着的是瞬时伪迹"));
    fall_ = new Waterfall(fall_card_);
    fall_card_->body()->addWidget(fall_, 1);
    root->addWidget(fall_card_, 45);
    connect(range_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { slow_.invalidate(); });
}

void SpectrumPanel::set_channel(int ch) {
    if (ch != channel_) { fall_->reset(); last_t_ = -1; }
    channel_ = ch;
    slow_.invalidate();
}

void SpectrumPanel::refresh() {
    int wide = -1;
    const double fs = state_->sample_rate(), hi = std::min(range_->currentData().toDouble(), fs / 2);
    const int64_t now = state_->now();
    const auto step = static_cast<int64_t>(0.1 * fs);  // 每 0.1 秒数据出一列
    if (hi != fall_hz_ || state_->segment() != segment_) {  // 换量程、清数据、换算法都从头画，旧的不留在图上
        fall_hz_ = hi;
        segment_ = state_->segment();
        last_t_ = -1;
        fall_->reset();
    }
    // 刚进这一页、刚切通道或刚换量程时，从缓存里把最近 30 秒补回来；每次刷新最多补几列，不卡界面。
    if (now < last_t_) fall_->reset();  // 清过数据，时钟从头走
    if (last_t_ < 0 || now < last_t_ || now - last_t_ > kFallCols * step) last_t_ = std::max<int64_t>(0, now - kFallCols * step);
    // 分辨率要够把 50 Hz 和邻近分开：低频范围用更长的窗。
    const int nfft = hi <= 1000 ? 16384 : 4096;
    QElapsedTimer spent;
    spent.start();
    while (now - last_t_ >= step && spent.elapsed() < 6) {
        last_t_ += step;
        const auto x = state_->wide_trace(wide, nfft, last_t_);
        const bool ok = wide == channel_ && static_cast<int>(x.size()) == nfft;
        fall_->push(ok ? welch_psd(x, fs, nfft) : std::vector<float>(), fs, hi, 0.1);
    }
    fall_->set_lag(static_cast<double>(now - last_t_) / step);
    if (slow_.isValid() && slow_.elapsed() < 300) return;
    slow_.restart();
    const QString name = QString::fromStdString(state_->channel_name(channel_));
    psd_card_->set_title(QStringLiteral("%1 电压功率谱").arg(name));
    rhythm_card_->set_title(QStringLiteral("%1 放电节律谱").arg(name));
    fall_card_->set_title(QStringLiteral("%1 时频图").arg(name));
    const auto x = state_->wide_trace(wide, 65536);
    psd_card_->set_note(QStringLiteral("宽带波形，最近 %1 秒平均，dB（相对 1 µV²/Hz）").arg(x.size() / fs, 0, 'f', 1));
    const double mains = mains_->currentData().toDouble();
    std::vector<float> psd;
    if (wide == channel_) psd = welch_psd(x, fs, 16384);
    if (psd.empty()) {
        verdict_->setText(QStringLiteral("正在攒 %1 的宽带波形…").arg(name));
        psd_->set_data({}, fs, 1, hi, false, mains);
    } else {
        share_ = mains_fraction(psd, fs, mains, 1, 1000);
        const QString notch = notch_ > 0 ? QStringLiteral("RHX 的 %1 Hz 陷波已开").arg(notch_, 0, 'f', 0) : QStringLiteral("RHX 的陷波没开");
        const QString how = share_ > 0.5f ? QStringLiteral("⚠ 工频很强，先查接地和参考") : share_ > 0.2f ? QStringLiteral("△ 有工频干扰") : QStringLiteral("✓ 工频不明显");
        verdict_->setText(QStringLiteral("%1：%2 Hz 及谐波占 1–1000 Hz 功率的 %3%　·　%4").arg(how).arg(mains).arg(100 * share_, 0, 'f', 0).arg(notch));
        psd_->set_data(std::move(psd), fs, 1, hi, false, mains);
    }
    // 放电节律：1 ms 一格的放电计数
    auto marks = state_->channel_history(channel_);
    if (!marks.empty()) {  // 只用最近一段没断过的数据，中间的空档会被误当成节奏
        const int span = marks.back().span;
        marks.erase(marks.begin(), std::find_if(marks.begin(), marks.end(), [&](const SpikeMark& m) { return m.span == span; }));
    }
    std::vector<float> train;
    if (marks.size() >= 50 && now - marks.front().t > static_cast<int64_t>(5 * fs)) {
        const int64_t t0 = marks.front().t;
        const auto n = std::min<int64_t>(120000, static_cast<int64_t>((now - t0) * 1000 / fs));
        const int64_t from = static_cast<int64_t>((now - t0) * 1000 / fs) - n;
        train.assign(static_cast<size_t>(n), 0.0f);
        for (const auto& m : marks) {
            const auto b = static_cast<int64_t>((m.t - t0) * 1000 / fs) - from;
            if (b >= 0 && b < n) train[static_cast<size_t>(b)] += 1000.0f;  // 以 Hz 计
        }
    }
    rhythm_->set_data(train.empty() ? std::vector<float>() : welch_psd(train, 1000, 4096), 1000, 0.5, 100, true, 0);
}

}  // namespace app
