#include "plots.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QWheelEvent>
#include <algorithm>
#include <array>
#include <cmath>

#include "hud.h"
#include "theme.h"

namespace app {

void draw_unit_marker(QPainter& p, int uid, const QPointF& at, double r, const QColor& c) {
    p.save();
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    auto ring = [&](int n, double r0, double r1, double a0) {
        QPolygonF q;
        for (int i = 0; i < n; ++i) {
            const double a = a0 + 2 * 3.14159265 * i / n, k = i % 2 ? r1 : r0;
            q << at + QPointF(k * std::cos(a), k * std::sin(a));
        }
        p.drawPolygon(q);
    };
    const double up = -3.14159265 / 2;
    if (uid <= 0) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(c, std::max(1.0, r * 0.35)));
        p.drawEllipse(at, r * 0.75, r * 0.75);
    } else {
        switch ((uid - 1) % 8) {
        case 0: p.drawEllipse(at, r, r); break;
        case 1: p.drawRect(QRectF(at.x() - r * 0.88, at.y() - r * 0.88, 1.76 * r, 1.76 * r)); break;
        case 2: ring(3, r * 1.2, r * 1.2, up); break;
        case 3: ring(4, r * 1.2, r * 1.2, up); break;
        case 4: ring(10, r * 1.3, r * 0.55, up); break;
        case 5: ring(3, r * 1.2, r * 1.2, -up); break;
        case 6: p.drawRect(QRectF(at.x() - r * 1.1, at.y() - r * 0.36, 2.2 * r, 0.72 * r));
                p.drawRect(QRectF(at.x() - r * 0.36, at.y() - r * 1.1, 0.72 * r, 2.2 * r)); break;
        default: ring(6, r * 1.1, r * 1.1, 0); break;
        }
    }
    p.restore();
}

// 单元名用偏亮的同色写，太暗的颜色在深底上当文字看不清。
static QColor text_tint(int uid) {
    QColor c = theme::unit_color(uid);
    return c.lightnessF() < 0.62 ? QColor::fromHslF(std::max(0.0f, c.hslHueF()), c.hslSaturationF(), 0.74f) : c;
}

float nice_scale(float v) {
    static const float steps[] = {20, 30, 50, 80, 100, 150, 200, 300, 400, 500, 800, 1000, 1500, 2000, 3000, 5000, 7000};
    for (float s : steps) if (v <= s) return s;
    return std::ceil(v / 1000.0f) * 1000.0f;
}

// ---- ScopePlot ----
ScopePlot::ScopePlot(QWidget* parent) : QWidget(parent) { setMinimumHeight(96); }

void ScopePlot::set_data(ScopeData d) {
    data_ = std::move(d);
    float hi = data_.has_threshold ? 1.4f * std::fabs(data_.threshold) : 20.0f;
    for (float v : data_.trace) hi = std::max(hi, std::fabs(v));
    const float want = nice_scale(hi * 1.05f);
    // 变大立刻跟；变小要连着约 1 秒都用不上才收，刻度始终是整数
    small_ = hi * 1.6f < scale_ ? small_ + 1 : 0;
    if (!dragging_ && (want >= scale_ || small_ > 25)) { scale_ = want; small_ = 0; }
    update();
}

QRectF ScopePlot::area() const { return QRectF(46, 8, width() - 54, height() - 30); }

bool ScopePlot::near_threshold(const QPointF& at) const {
    if (!editable_ || !data_.has_threshold || data_.trace.size() < 2) return false;
    const QRectF a = area();
    const double y = a.center().y() - a.height() / 2 * std::clamp(data_.threshold / scale_, -1.0f, 1.0f);
    return a.contains(QPointF(at.x(), a.center().y())) && std::fabs(at.y() - y) <= 7;
}
void ScopePlot::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton || !near_threshold(e->position())) { e->ignore(); return; }
    dragging_ = true;
    drag_uv_ = data_.threshold;
    update();
}
void ScopePlot::mouseMoveEvent(QMouseEvent* e) {
    if (!editable_) { e->ignore(); return; }
    if (!dragging_) { setCursor(near_threshold(e->position()) ? Qt::SizeVerCursor : Qt::ArrowCursor); return; }
    const QRectF a = area();
    drag_uv_ = std::clamp(static_cast<float>((a.center().y() - e->position().y()) / (a.height() / 2) * scale_), -scale_, -5.0f);
    update();
}
void ScopePlot::mouseReleaseEvent(QMouseEvent* e) {
    if (!dragging_) { e->ignore(); return; }
    dragging_ = false;
    if (std::fabs(drag_uv_ - data_.threshold) > 0.05f) emit thresholdDragged(drag_uv_);
    update();
}

void ScopePlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    const QRectF a = area();
    if (data_.trace.size() < 2) { hud::placeholder(p, rect(), QStringLiteral("等待波形")); return; }
    const double mid = a.center().y(), amp = a.height() / 2;
    auto yof = [&](float v) { return mid - amp * std::clamp(v / scale_, -1.0f, 1.0f); };
    p.setFont(theme::num_font(10, false));
    for (int k = -1; k <= 1; ++k) {
        p.setPen(QColor(theme::GRID));
        p.drawLine(QPointF(a.left(), mid - k * amp), QPointF(a.right(), mid - k * amp));
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(QRectF(0, mid - k * amp - 7, 42, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(std::lround(k * scale_)));
    }
    const double n = static_cast<double>(data_.trace.size()), ms = n * 1000.0 / data_.fs;
    const int div = a.width() >= 330 ? 5 : a.width() >= 140 ? 2 : 1;  // 窄图少标几个，字不挤在一起
    for (int k = 0; k <= div; ++k) {
        const double x = a.left() + a.width() * k / div;
        p.setPen(QColor(theme::GRID));
        p.drawLine(QPointF(x, a.top()), QPointF(x, a.bottom()));
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(QRectF(x - 34, a.bottom() + 9, k == div ? 40 : 68, 13), k == div ? Qt::AlignRight : Qt::AlignHCenter,
                   k == div ? QStringLiteral("现在") : QStringLiteral("−%1 ms").arg(ms * (div - k) / div, 0, 'f', 0));
    }
    p.setRenderHint(QPainter::Antialiasing);
    // 每个像素列取最小到最大画一段竖线，1 毫秒的尖峰也不会被抽掉。
    const int w = std::max(1, static_cast<int>(a.width()));
    QVector<QLineF> env;
    env.reserve(w);
    double prev = yof(data_.trace[0]);
    for (int x = 0; x < w; ++x) {
        const size_t i0 = static_cast<size_t>(x * n / w), i1 = std::max(i0 + 1, static_cast<size_t>((x + 1) * n / w));
        float lo = data_.trace[i0], hi = lo;
        for (size_t i = i0; i < std::min(i1, data_.trace.size()); ++i) { lo = std::min(lo, data_.trace[i]); hi = std::max(hi, data_.trace[i]); }
        const double y0 = std::max(yof(lo), prev), y1 = yof(hi);
        env.push_back(QLineF(a.left() + x + 0.5, std::max(y0, y1 + 0.8), a.left() + x + 0.5, y1));
        prev = yof(lo) > prev ? y1 : yof(lo);
    }
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(QColor(120, 205, 220, 210), 1));
    p.drawLines(env);
    p.setRenderHint(QPainter::Antialiasing);
    // 检出的峰：把那一小段重新描成单元颜色，下方标形状
    const int64_t t0 = data_.t_end - static_cast<int64_t>(data_.trace.size());
    const int pre = static_cast<int>(0.4e-3 * data_.fs), post = static_cast<int>(0.9e-3 * data_.fs);
    for (const auto& m : data_.marks) {
        const auto at = static_cast<int64_t>(m.t - t0);
        const QColor c = theme::unit_color(m.uid);
        QPolygonF seg;
        for (int64_t i = std::max<int64_t>(0, at - pre); i < std::min<int64_t>(static_cast<int64_t>(n), at + post); ++i)
            seg << QPointF(a.left() + a.width() * i / n, yof(data_.trace[i]));
        p.setPen(QPen(c, 1.8));
        p.drawPolyline(seg);
        draw_unit_marker(p, m.uid, QPointF(a.left() + a.width() * at / n, a.bottom() + 4), 3.2, c);
    }
    if (data_.has_threshold) {
        const float shown = dragging_ ? drag_uv_ : data_.threshold;
        const double y = yof(shown);
        p.setPen(QPen(QColor(theme::ACCENT_AMBER), dragging_ ? 2.0 : 1.2, dragging_ ? Qt::SolidLine : Qt::DashLine));
        p.drawLine(QPointF(a.left(), y), QPointF(a.right(), y));
        p.setFont(theme::num_font(dragging_ ? 12 : 10, false));
        const QString t = (dragging_ ? QStringLiteral("松手后阈值改为 %1 µV") : QStringLiteral("阈值 %1 µV")).arg(shown, 0, 'f', 1).replace('-', QChar(0x2212));
        const double tw = p.fontMetrics().horizontalAdvance(t) + 8;
        const QRectF tag(a.right() - tw - 2, a.top() + 1, tw, dragging_ ? 17 : 13);
        p.fillRect(tag, QColor(8, 20, 33, 225));
        p.drawText(tag, Qt::AlignCenter, t);
    }
    p.setPen(QColor(theme::PLOT_MUTED));
    p.setFont(theme::font(10));
    p.drawText(QRectF(2, a.top() + a.height() * 0.25 - 7, 40, 14), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("µV"));
}

// ---- OverlayPlot ----
OverlayPlot::OverlayPlot(QWidget* parent) : QWidget(parent) { setMinimumSize(150, 130); }

void OverlayPlot::set_waves(std::vector<LabeledWave> waves, int64_t now, double fs) {
    waves_ = std::move(waves);
    now_ = now;
    fs_ = fs;
    update();
}

void OverlayPlot::keep_reference(const QString& label) { reference_ = means_; reference_at_ = label; update(); }
void OverlayPlot::clear_reference() { reference_.clear(); update(); }

void OverlayPlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    const double top = title_.isEmpty() ? 8 : 24;
    if (!title_.isEmpty()) {
        p.setPen(QColor(theme::PLOT_MUTED));
        p.setFont(theme::font(11));
        p.drawText(QRectF(8, 4, width() - 12, 16), Qt::AlignLeft | Qt::AlignVCenter, title_);
    }
    if (waves_.empty() || waves_.front().waveform.size() < 2) { hud::placeholder(p, rect(), QStringLiteral("还没有检出放电")); return; }
    const QRectF a(40, top, width() - 48, height() - top - 20);
    std::map<int, std::pair<std::vector<double>, int>> mean;
    float hi = 20.0f;
    const size_t W = waves_.front().waveform.size();
    for (const auto& w : waves_) {
        if (w.waveform.size() != W) continue;
        auto& m = mean[w.unit_id];
        m.first.resize(W, 0.0);
        for (size_t i = 0; i < W; ++i) { m.first[i] += w.waveform[i]; hi = std::max(hi, std::fabs(w.waveform[i])); }
        ++m.second;
    }
    const float scale = nice_scale(hi);
    const double mid = a.center().y(), amp = a.height() / 2;
    auto yof = [&](double v) { return mid - amp * v / scale; };
    auto xof = [&](double i) { return a.left() + a.width() * i / (W - 1); };
    p.setFont(theme::num_font(10, false));
    for (int k = -2; k <= 2; ++k) {
        p.setPen(QColor(theme::GRID));
        p.drawLine(QPointF(a.left(), yof(k * scale / 2)), QPointF(a.right(), yof(k * scale / 2)));
        if (k % 2 == 0 || a.height() > 130) {
            p.setPen(QColor(theme::PLOT_MUTED));
            p.drawText(QRectF(0, yof(k * scale / 2) - 7, 36, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(std::lround(k * scale / 2)));
        }
    }
    const double total = (W - 1) * 1000.0 / fs_;
    for (double ms = 0; ms <= total + 1e-6; ms += 0.5) {
        const double x = xof(ms * fs_ / 1000.0);
        p.setPen(QColor(theme::GRID));
        p.drawLine(QPointF(x, a.top()), QPointF(x, a.bottom()));
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(QRectF(x - 20, a.bottom() + 3, 40, 14), Qt::AlignHCenter, QString::number(ms, 'g', 2));
    }
    p.drawText(QRectF(a.right() - 60, a.bottom() - 15, 58, 14), Qt::AlignRight, QStringLiteral("µV / ms"));
    p.setRenderHint(QPainter::Antialiasing);
    const double ty = yof(threshold_);
    p.setPen(QPen(QColor(theme::ACCENT_AMBER), 1, Qt::DashLine));
    if (ty > a.top() && ty < a.bottom()) p.drawLine(QPointF(a.left(), ty), QPointF(a.right(), ty));
    for (const auto& w : waves_) {
        if (w.waveform.size() != W) continue;
        const double age = std::max(0.0, (now_ - w.timestamp) / fs_);
        QColor c = theme::unit_color(w.unit_id);
        c.setAlpha(static_cast<int>(26 + 170 * std::exp(-age / 1.2)));
        p.setPen(QPen(c, devicePixelRatioF() > 1.0 ? 0 : 1));  // 高分屏上用单像素细线，画得快得多
        QPolygonF poly;
        poly.reserve(static_cast<int>(W));
        for (size_t i = 0; i < W; ++i) poly << QPointF(xof(static_cast<double>(i)), yof(w.waveform[i]));
        p.drawPolyline(poly);
    }
    for (const auto& r : reference_) {
        if (r.second.size() != W) continue;
        QPolygonF poly;
        for (size_t i = 0; i < W; ++i) poly << QPointF(xof(static_cast<double>(i)), yof(r.second[i]));
        p.setPen(QPen(theme::unit_color(r.first).lighter(135), 1.8, Qt::DashLine));
        p.drawPolyline(poly);
    }
    if (!reference_.empty()) {
        p.setFont(theme::font(11));
        p.setPen(QColor("#b4c8d9"));
        p.drawText(QRectF(a.left(), a.top() + 2, a.width() - 4, 15), Qt::AlignRight, QStringLiteral("虚线 = %1 留的对照").arg(reference_at_));
    }
    means_.clear();
    p.setFont(theme::num_font(12));
    std::vector<QRectF> used;
    for (auto& m : mean) {
        if (m.first <= 0) continue;
        QPolygonF poly;
        size_t low = 0;
        for (size_t i = 0; i < W; ++i) {
            m.second.first[i] /= m.second.second;
            poly << QPointF(xof(static_cast<double>(i)), yof(m.second.first[i]));
            if (m.second.first[i] < m.second.first[low]) low = i;
        }
        means_[m.first] = m.second.first;
        p.setPen(QPen(QColor(4, 12, 20, 200), 4.6));
        p.drawPolyline(poly);
        p.setPen(QPen(theme::unit_color(m.first), 2.4));
        p.drawPolyline(poly);
        QRectF tag(poly[static_cast<int>(low)].x() + 6, std::min(poly[static_cast<int>(low)].y() - 2, a.bottom() - 15), 40, 15);
        for (const auto& u : used) if (u.intersects(tag)) tag.moveTop(u.top() - 15);
        used.push_back(tag);
        draw_unit_marker(p, m.first, QPointF(tag.left() + 5, tag.center().y()), 4, theme::unit_color(m.first));
        p.setPen(text_tint(m.first));
        p.drawText(tag.adjusted(13, 0, 12, 0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("U%1").arg(m.first));
    }
}

// ---- FeaturePlot ----
FeaturePlot::FeaturePlot(QWidget* parent) : QWidget(parent) {
    setMinimumSize(150, 130);
    setCursor(Qt::OpenHandCursor);
    setToolTip(QStringLiteral("每个点是一次放电，坐标为波形的前三个主成分。\n按住拖动旋转，滚轮缩放，双击复位"));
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
void FeaturePlot::mouseDoubleClickEvent(QMouseEvent*) { yaw_ = kYaw; pitch_ = kPitch; zoom_ = 1.0f; update(); }
void FeaturePlot::wheelEvent(QWheelEvent* e) {
    zoom_ = std::clamp(zoom_ * std::exp(e->angleDelta().y() / 900.0f), 0.5f, 5.0f);
    e->accept();
    update();
}

void FeaturePlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    QRadialGradient bg(rect().center(), std::max(width(), height()) * 0.7);
    bg.setColorAt(0, QColor("#0f2434"));
    bg.setColorAt(1, QColor("#081421"));
    p.fillRect(rect(), bg);
    if (!title_.isEmpty()) {
        p.setPen(QColor(theme::PLOT_MUTED));
        p.setFont(theme::font(11));
        p.drawText(QRectF(8, 4, width() - 12, 16), Qt::AlignLeft | Qt::AlignVCenter, title_);
    }
    // 量程按 1%–99% 分位取，个别离群点不会把整团点压到中间。
    std::array<std::vector<float>, 3> v;
    for (const auto& w : waves_)
        if (w.coords.size() >= 3) for (int k = 0; k < 3; ++k) v[k].push_back(w.coords[k]);
    if (v[0].size() < 8) { hud::placeholder(p, rect(), QStringLiteral("攒够约 64 个峰后出现")); return; }
    float lo[3], hi[3], span = 1e-3f;
    for (int k = 0; k < 3; ++k) {
        const size_t n = v[k].size(), a = n / 100, b = n - 1 - n / 100;
        std::nth_element(v[k].begin(), v[k].begin() + a, v[k].end());
        lo[k] = v[k][a];
        std::nth_element(v[k].begin(), v[k].begin() + b, v[k].end());
        hi[k] = v[k][b];
        span = std::max(span, hi[k] - lo[k]);  // 三轴同一比例，不把小的一轴拉大造成「分得很开」的错觉
    }
    const float cy = std::cos(yaw_), sy = std::sin(yaw_), cp = std::cos(pitch_), sp = std::sin(pitch_);
    const QPointF mid(width() / 2.0, (title_.isEmpty() ? 0 : 10) + height() / 2.0);
    const float half = 0.60f * std::min(width() - 10, height() - 24) * zoom_;
    auto project = [&](float x, float y, float z, float& depth) {
        const float x1 = cy * x + sy * z, z1 = -sy * x + cy * z;
        const float y1 = cp * y - sp * z1;
        depth = sp * y + cp * z1;
        const float k = 2.6f / (2.6f + depth);
        return mid + QPointF(x1 * half * k, -y1 * half * k);
    };
    p.setRenderHint(QPainter::Antialiasing);
    float dz;
    auto line = [&](float x0, float y0, float z0, float x1, float y1, float z1, int alpha) {
        p.setPen(QPen(QColor(110, 180, 200, alpha), 1));
        p.drawLine(project(x0, y0, z0, dz), project(x1, y1, z1, dz));
    };
    constexpr float h = 0.55f;
    for (int i = 0; i <= 4; ++i) {  // 底面网格
        const float q = -h + 2 * h * i / 4;
        line(q, -h, -h, q, -h, h, 46);
        line(-h, -h, q, h, -h, q, 46);
    }
    for (int sx : {-1, 1}) for (int sz : {-1, 1}) line(sx * h, -h, sz * h, sx * h, h, sz * h, 34);
    for (int s : {-1, 1}) { line(-h, h, s * h, h, h, s * h, 34); line(s * h, h, -h, s * h, h, h, 34); }
    p.setFont(theme::num_font(10, false));
    p.setPen(QColor(theme::PLOT_MUTED));
    const QPointF ax[3] = {project(h * 1.12f, -h, -h, dz), project(-h, h * 1.12f, -h, dz), project(-h, -h, h * 1.14f, dz)};
    for (int k = 0; k < 3; ++k) p.drawText(QRectF(ax[k].x() - 16, ax[k].y() - 7, 32, 14), Qt::AlignCenter, QStringLiteral("PC%1").arg(k + 1));

    struct Dot { float depth; QPointF at, floor; int uid; };
    std::vector<Dot> dots;
    std::map<int, std::pair<QPointF, int>> center;
    for (const auto& w : waves_) {
        if (w.coords.size() < 3) continue;
        float q[3];
        for (int k = 0; k < 3; ++k) q[k] = std::clamp((w.coords[k] - 0.5f * (lo[k] + hi[k])) / span, -0.75f, 0.75f);
        Dot d;
        d.floor = project(q[0], -h, q[2], dz);
        d.at = project(q[0], q[1], q[2], d.depth);
        d.uid = w.unit_id;
        dots.push_back(d);
        auto& c = center[d.uid];
        c.first += d.at;
        ++c.second;
    }
    std::sort(dots.begin(), dots.end(), [](const Dot& a, const Dot& b) { return a.depth > b.depth; });
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 70));
    for (const auto& d : dots) p.drawEllipse(d.floor, 1.6, 0.9);  // 投在底面上的影子，看得出前后高低
    for (const auto& d : dots) {
        QColor c = theme::unit_color(d.uid);
        const double r = std::clamp(2.7f - 1.1f * d.depth, 1.6f, 4.4f);
        c.setAlpha(46);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawEllipse(d.at, r * 2.0, r * 2.0);
        c.setAlpha(d.uid > 0 ? 235 : 150);
        draw_unit_marker(p, d.uid, d.at, r, c);
    }
    p.setFont(theme::num_font(13));
    for (const auto& c : center) {
        if (c.first <= 0 || c.second.second < 5) continue;
        const QPointF at = c.second.first / c.second.second + QPointF(10, -12);
        const QRectF tag(at.x() + 44 > width() ? at.x() - 60 : at.x(), at.y() - 9, 40, 17);  // 靠右边时写在左侧
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(8, 20, 33, 190));
        p.drawRoundedRect(tag, 3, 3);
        draw_unit_marker(p, c.first, QPointF(tag.left() + 8, tag.center().y()), 4, theme::unit_color(c.first));
        p.setPen(text_tint(c.first));
        p.drawText(tag.adjusted(16, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("U%1").arg(c.first));
    }
}

// ---- HistPlot ----
HistPlot::HistPlot(QWidget* parent) : QWidget(parent) { setMinimumSize(110, 90); }

void HistPlot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(theme::BG_PLOT));
    p.setFont(theme::font(11));
    p.setPen(QColor("#b4c8d9"));
    p.drawText(QRectF(8, 3, width() - 12, 16), Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(d_.title, Qt::ElideRight, width() - 14));
    const QRectF a(36, 26, width() - 46, height() - 26 - 28);
    float hi = 0.0f;
    for (float v : d_.y) hi = std::max(hi, v);
    if (d_.y.empty() || hi <= 0) { hud::placeholder(p, rect(), d_.empty_text.isEmpty() ? QStringLiteral("放电还不够") : d_.empty_text); return; }
    const double tick = hud::nice_step(hi, 2);
    hi = static_cast<float>(std::ceil(hi / tick - 1e-6) * tick);  // 顶上一定有刻度，柱子不冲出去
    p.setRenderHint(QPainter::Antialiasing);
    p.setFont(theme::num_font(10, false));
    for (double v = tick; v <= hi * 1.0001; v += tick) {
        const double y = a.bottom() - a.height() * v / hi;
        p.setPen(QColor(theme::GRID));
        p.drawLine(QPointF(a.left(), y), QPointF(a.right(), y));
        p.setPen(QColor(theme::PLOT_MUTED));
        p.drawText(QRectF(0, y - 7, 32, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(v, 'g', 4));
    }
    p.setPen(QColor(theme::PLOT_MUTED));
    p.drawText(QRectF(0, a.bottom() - 11, 32, 14), Qt::AlignRight | Qt::AlignVCenter, "0");
    if (!d_.y_unit.isEmpty()) p.drawText(QRectF(0, a.top() - 16, 32, 14), Qt::AlignRight | Qt::AlignVCenter, d_.y_unit);
    auto xof = [&](double v) { return a.left() + a.width() * (v - d_.x0) / (d_.x1 - d_.x0); };
    const double bw = a.width() / d_.y.size();
    p.setPen(Qt::NoPen);
    QLinearGradient g(a.topLeft(), a.bottomLeft());
    g.setColorAt(0, d_.color);
    QColor low = d_.color;
    low.setAlpha(120);
    g.setColorAt(1, low);
    p.setBrush(g);
    for (size_t i = 0; i < d_.y.size(); ++i) {
        const double h = a.height() * d_.y[i] / hi;
        if (h > 0) p.drawRect(QRectF(a.left() + i * bw + (bw > 3 ? 0.5 : 0), a.bottom() - h, std::max(1.0, bw - (bw > 3 ? 1 : 0)), h));
    }
    if (d_.shade_x1 > d_.shade_x0) {
        p.setBrush(QBrush(QColor(255, 182, 94, 150), Qt::BDiagPattern));
        p.drawRect(QRectF(QPointF(xof(d_.shade_x0), a.top()), QPointF(xof(d_.shade_x1), a.bottom())));
    }
    if (d_.level >= 0) {
        const double y = a.bottom() - a.height() * std::min(1.0f, d_.level / hi);
        p.setPen(QPen(QColor("#dce8f4"), 1, Qt::DotLine));
        p.drawLine(QPointF(a.left(), y), QPointF(a.right(), y));
    }
    if (d_.mark_x >= d_.x0 && d_.mark_x <= d_.x1) {
        p.setPen(QPen(QColor(theme::ACCENT_AMBER), 1.2, Qt::DashLine));
        p.drawLine(QPointF(xof(d_.mark_x), a.top()), QPointF(xof(d_.mark_x), a.bottom()));
    }
    p.setPen(QColor(theme::PLOT_BORDER));
    p.drawLine(a.bottomLeft(), a.bottomRight());
    p.setPen(QColor(theme::PLOT_MUTED));
    const double step = hud::nice_step(d_.x1 - d_.x0, a.width() > 260 ? 6 : 4);
    for (double x = std::ceil(d_.x0 / step - 1e-6) * step; x <= d_.x1 + step * 1e-6; x += step)
        p.drawText(QRectF(xof(x) - 26, a.bottom() + 2, 52, 13), Qt::AlignHCenter, QString::number(std::fabs(x) < step * 1e-6 ? 0.0 : x, 'g', 4).replace('-', QChar(0x2212)));
    p.setFont(theme::font(10));
    p.drawText(QRectF(a.left(), a.bottom() + 13, a.width(), 13), Qt::AlignHCenter, d_.x_label);
}

}  // namespace app
