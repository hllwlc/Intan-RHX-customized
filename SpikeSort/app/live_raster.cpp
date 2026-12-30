#include "live_raster.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

#include "hud.h"
#include "theme.h"

namespace app {

namespace {
constexpr int kLeft = 52, kRight = 10, kPop = 62, kGap = 8, kBottom = 20;
const QRgb kRowBg = qRgb(8, 20, 33), kRowAlt = qRgb(11, 26, 41), kRowBad = qRgb(38, 44, 52);
}

LiveRaster::LiveRaster(std::shared_ptr<StateStore> state, QWidget* parent) : QWidget(parent), state_(std::move(state)) {
    setMinimumSize(360, 110);
    setMouseTracking(true);
}

void LiveRaster::set_state(std::shared_ptr<StateStore> state) { state_ = std::move(state); rebuild(); }
void LiveRaster::set_window(double s) { if (s != seconds_) { seconds_ = s; rebuild(); } }
void LiveRaster::set_by_unit(bool on) { if (on != by_unit_) { by_unit_ = on; rebuild(); } }
void LiveRaster::set_trigger(int line, bool rising) { trig_line_ = line; trig_rising_ = rising; }
void LiveRaster::resizeEvent(QResizeEvent*) { rebuild(); }

QRectF LiveRaster::raster_area() const {
    return QRectF(kLeft, kPop + kGap, std::max(10, width() - kLeft - kRight), std::max(10, height() - kPop - kGap - kBottom));
}

int LiveRaster::channel_at(double y) const {
    const QRectF a = raster_area();
    const int n = static_cast<int>(names_.size());
    if (n == 0 || y < a.top() || y >= a.bottom()) return -1;
    return std::min(n - 1, static_cast<int>((y - a.top()) / a.height() * n));
}

void LiveRaster::rebuild() {
    const QRectF a = raster_area();
    ring_ = QImage(static_cast<int>(a.width()), static_cast<int>(a.height()), QImage::Format_RGB32);
    names_ = state_->channel_names();
    bad_ = state_->bad_channels();
    px_per_sample_ = ring_.width() / (seconds_ * state_->sample_rate());
    run_segment_ = state_->segment();
    int64_t from = 0;
    cursor_ = UINT64_MAX;                       // 先跳到最新，再把窗口内的整段补画
    state_->events_since(cursor_, t_end_);
    const auto events = state_->raster(seconds_, t_end_, from);
    t_from_ = from;
    last_col_ = static_cast<int64_t>(std::floor(t_end_ * px_per_sample_));
    clear_columns(last_col_ - ring_.width() + 1, last_col_);
    plot(events);
    update();
}

void LiveRaster::clear_columns(int64_t from, int64_t to) {
    const int w = ring_.width(), h = ring_.height(), n = static_cast<int>(names_.size());
    from = std::max(from, to - w + 1);
    if (from > to) return;
    std::vector<QRgb> column(h, kRowBg);
    if (n > 0)
        for (int y = 0; y < h; ++y) {
            const int ch = std::min(n - 1, static_cast<int>(static_cast<int64_t>(y) * n / h));
            column[y] = bad_[ch] ? kRowBad : (h / n >= 5 && ch % 2) ? kRowAlt : kRowBg;
        }
    for (int y = 0; y < h; ++y) {
        auto* line = reinterpret_cast<QRgb*>(ring_.scanLine(y));
        for (int64_t c = from; c <= to; ++c) line[((c % w) + w) % w] = column[y];
    }
}

void LiveRaster::plot(const std::vector<RasterEvent>& events) {
    const int w = ring_.width(), h = ring_.height(), n = static_cast<int>(names_.size());
    if (n == 0) return;
    const double row = static_cast<double>(h) / n;
    const int mark = std::max(1, static_cast<int>(row * 0.78));
    QRgb colors[9];
    for (int i = 0; i < 9; ++i) colors[i] = theme::unit_color(i).rgb();
    colors[0] = qRgb(150, 170, 188);
    const QRgb plain = qRgb(205, 232, 245);
    for (const auto& e : events) {
        if (e.ch < 0 || e.ch >= n) continue;
        const auto col = static_cast<int64_t>(std::floor(e.t * px_per_sample_));
        if (col > last_col_ || col <= last_col_ - w) continue;
        const int x = static_cast<int>(((col % w) + w) % w);
        const QRgb c = !by_unit_ ? plain : e.uid <= 0 ? colors[0] : colors[1 + (e.uid - 1) % 8];
        const int y0 = std::clamp(static_cast<int>(e.ch * row + (row - mark) / 2), 0, h - 1);
        for (int y = y0; y < std::min(h, y0 + mark); ++y) reinterpret_cast<QRgb*>(ring_.scanLine(y))[x] = c;
    }
}

void LiveRaster::refresh() {
    if (state_->segment() != run_segment_ || state_->num_channels() != static_cast<int>(names_.size())) rebuild();
    if (auto bad = state_->bad_channels(); bad != bad_) { bad_ = std::move(bad); rebuild(); }
    const auto events = state_->events_since(cursor_, t_end_);
    const auto col = static_cast<int64_t>(std::floor(t_end_ * px_per_sample_));
    if (col < last_col_) { rebuild(); return; }
    clear_columns(last_col_ + 1, col);
    last_col_ = col;
    plot(events);
    pop_ = state_->population(static_cast<int>(seconds_ / StateStore::kPopBinS), pop_end_);
    float hi = 5.0f;
    for (uint32_t v : pop_) hi = std::max(hi, static_cast<float>(v / StateStore::kPopBinS));
    pop_max_ += (hi - pop_max_) * (hi > pop_max_ ? 1.0f : 0.03f);  // 上限只慢慢往下收
    triggers_ = trig_line_ < 0 ? std::vector<int64_t>()
                               : state_->trigger_times(trig_line_, trig_rising_, t_end_ - static_cast<int64_t>(seconds_ * state_->sample_rate()));
    update();
}

void LiveRaster::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const QRectF a = raster_area();
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    const double fs = state_->sample_rate(), span = seconds_ * fs;
    auto xof = [&](double t) { return a.right() - (t_end_ - t) / span * a.width(); };

    // 群体发放
    const QRectF pop(a.left(), 20, a.width(), kPop - 22);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QColor(theme::GRID));
    p.drawLine(pop.bottomLeft(), pop.bottomRight());
    if (pop_.size() > 2) {
        QPainterPath line;
        const double bin = StateStore::kPopBinS * fs;
        for (size_t i = 0; i < pop_.size(); ++i) {
            const double t = (pop_end_ - static_cast<int64_t>(pop_.size()) + 1 + static_cast<int64_t>(i) + 0.5) * bin;
            const QPointF at(std::max(pop.left(), xof(t)), pop.bottom() - pop.height() * std::min(1.0, pop_[i] / StateStore::kPopBinS / pop_max_));
            if (i) line.lineTo(at); else line.moveTo(at);
        }
        QPainterPath area = line;
        area.lineTo(QPointF(line.currentPosition().x(), pop.bottom()));
        area.lineTo(pop.bottomLeft());
        area.closeSubpath();
        QLinearGradient g(pop.topLeft(), pop.bottomLeft());
        g.setColorAt(0, QColor(101, 244, 218, 120));
        g.setColorAt(1, QColor(101, 244, 218, 12));
        p.fillPath(area, g);
        p.setPen(QPen(QColor(theme::ACCENT_PRIMARY), 1.3));
        p.setBrush(Qt::NoBrush);
        p.drawPath(line);
    }
    p.setFont(theme::font(10));
    p.setPen(QColor(theme::PLOT_MUTED));
    p.drawText(QRectF(0, 16, kLeft - 6, 14), Qt::AlignRight | Qt::AlignVCenter, hud::compact(pop_max_));
    p.drawText(QRectF(0, pop.bottom() - 10, kLeft - 6, 14), Qt::AlignRight | Qt::AlignVCenter, "0");
    p.setPen(QColor("#b4c8d9"));
    p.drawText(QRectF(a.left(), 3, 320, 14), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("全部好道合计发放（次/秒，每格 20 毫秒）"));

    // 点阵：环形图像分两段贴
    const int w = ring_.width();
    if (w > 0 && !names_.empty()) {
        const int head = static_cast<int>((((last_col_ + 1) % w) + w) % w);  // 最旧一列的位置
        p.setRenderHint(QPainter::Antialiasing, false);
        p.drawImage(QPointF(a.left(), a.top()), ring_, QRectF(head, 0, w - head, ring_.height()));
        p.drawImage(QPointF(a.left() + w - head, a.top()), ring_, QRectF(0, 0, head, ring_.height()));
        const double x_have = xof(static_cast<double>(t_from_));
        if (x_have > a.left() + 1) {
            p.fillRect(QRectF(a.left(), a.top(), std::min(a.width(), x_have - a.left()), a.height()), QColor(20, 30, 42, 235));
            if (x_have - a.left() > 150) {
                p.setPen(QColor(theme::PLOT_MUTED));
                p.setFont(theme::font(11));
                p.drawText(QRectF(a.left() + 8, a.top() + 6, 220, 16), QStringLiteral("这段时间还没有数据"));
            }
        }
    }
    p.setRenderHint(QPainter::Antialiasing);
    if (trig_line_ >= 0) {
        p.setPen(QPen(QColor(255, 182, 94, 170), 1));
        for (int64_t t : triggers_) {
            const double x = xof(static_cast<double>(t));
            p.drawLine(QPointF(x, pop.top()), QPointF(x, a.bottom()));
            p.setBrush(QColor(theme::ACCENT_AMBER));
            p.drawPolygon(QPolygonF{{x - 4, pop.top() - 4}, {x + 4, pop.top() - 4}, {x, pop.top() + 2}});
        }
        p.setPen(QColor(theme::ACCENT_AMBER));
        p.setFont(theme::font(11));
        p.drawText(QRectF(a.right() - 220, 3, 214, 14), Qt::AlignRight | Qt::AlignVCenter,
                   QStringLiteral("▼ DIN-%1 %2沿").arg(trig_line_ + 1).arg(trig_rising_ ? QStringLiteral("上升") : QStringLiteral("下降")));
    }
    for (int64_t t : records_) {
        const double x = xof(static_cast<double>(t));
        if (x < a.left() || x > a.right() + 1) continue;
        p.setPen(QPen(QColor(theme::ACCENT_RECORD), 1.8));
        p.drawLine(QPointF(x, pop.top() - 2), QPointF(x, a.bottom()));
        const QRectF tag(std::min(x + 2, a.right() - 74), a.top() + 2, 72, 16);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(theme::ACCENT_RECORD));
        p.drawRoundedRect(tag, 3, 3);
        p.setPen(QColor("#ffffff"));
        p.setFont(theme::font(11));
        p.drawText(tag, Qt::AlignCenter, QStringLiteral("● 触发开录"));
    }
    // 选中的那一行
    const int n = static_cast<int>(names_.size());
    if (selected_ >= 0 && selected_ < n) {
        const double row = a.height() / n;
        const QRectF r(a.left(), a.top() + selected_ * row, a.width(), std::max(2.0, row));
        p.fillRect(r, QColor(101, 244, 218, 30));
        p.setPen(QPen(QColor(101, 244, 218, 170), 1));
        p.drawLine(r.topLeft(), r.topRight());
        p.drawLine(r.bottomLeft(), r.bottomRight());
        p.setBrush(QColor(theme::ACCENT_PRIMARY));
        p.setPen(Qt::NoPen);
        p.drawPolygon(QPolygonF{{a.left() - 2, r.center().y()}, {a.left() - 9, r.center().y() - 4}, {a.left() - 9, r.center().y() + 4}});
    }
    // 右缘的「现在」扫描线
    QLinearGradient scan(a.right() - 26, 0, a.right(), 0);
    scan.setColorAt(0, QColor(101, 244, 218, 0));
    scan.setColorAt(1, QColor(101, 244, 218, 46));
    p.fillRect(QRectF(a.right() - 26, a.top(), 26, a.height()), scan);
    p.setPen(QPen(QColor(101, 244, 218, 200), 1.4));
    p.drawLine(QPointF(a.right(), pop.top()), QPointF(a.right(), a.bottom()));

    hud::channel_axis(p, a, names_, 0, n);
    p.setFont(theme::num_font(10, false));
    p.setPen(QColor(theme::PLOT_MUTED));
    for (int k = 0; k <= 5; ++k) {
        const double x = a.left() + a.width() * k / 5.0;
        p.drawLine(QPointF(x, a.bottom()), QPointF(x, a.bottom() + 3));
        p.drawText(QRectF(x - 40, a.bottom() + 4, k == 5 ? 46 : 80, 14), k == 5 ? Qt::AlignRight : Qt::AlignHCenter,
                   k == 5 ? QStringLiteral("现在") : QStringLiteral("−%1 s").arg(seconds_ * (5 - k) / 5.0, 0, 'g', 3));
    }
}

void LiveRaster::mousePressEvent(QMouseEvent* e) {
    const int ch = channel_at(e->position().y());
    if (e->button() == Qt::LeftButton && ch >= 0) emit channelSelected(ch);
}
void LiveRaster::mouseDoubleClickEvent(QMouseEvent* e) {
    const int ch = channel_at(e->position().y());
    if (ch >= 0) emit channelActivated(ch);
}
void LiveRaster::mouseMoveEvent(QMouseEvent* e) {
    const int ch = channel_at(e->position().y());
    setToolTip(ch < 0 ? QString() : QStringLiteral("%1 · %2 Hz%3\n单击选中，双击看单通道")
                   .arg(QString::fromStdString(names_[ch])).arg(state_->channel_rate(ch), 0, 'f', 1)
                   .arg(bad_[ch] ? QStringLiteral(" · 坏道") : QString()));
}

}  // namespace app
