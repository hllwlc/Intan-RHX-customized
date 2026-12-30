#include "hud.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QLocale>
#include <QPainterPath>
#include <QRadialGradient>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "theme.h"

namespace app {

// ---- Card ----
Card::Card(const QString& title, QWidget* parent) : QFrame(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 7, 10, 9);
    root->setSpacing(6);
    header_ = new QHBoxLayout();
    header_->setSpacing(8);
    title_ = new QLabel(title, this);
    title_->setFont(theme::font(13, true));
    title_->setStyleSheet(QString("color:%1; font-size:13px; font-weight:600;").arg(theme::TEXT_PRIMARY));
    setStyleSheet("app--Card QToolButton, app--Card QPushButton { padding: 2px 9px; min-height: 18px; } app--Card QComboBox { padding: 1px 20px 1px 8px; min-height: 19px; }");
    note_ = new QLabel(this);
    note_->setStyleSheet(QString("color:%1; font-size:11px;").arg(theme::TEXT_MUTED));
    header_->addWidget(title_);
    header_->addWidget(note_, 1);
    root->addLayout(header_);
    body_ = new QVBoxLayout();
    body_->setContentsMargins(0, 0, 0, 0);
    body_->setSpacing(6);
    root->addLayout(body_, 1);
}

void Card::set_title(const QString& text) { if (title_->text() != text) title_->setText(text); }
void Card::set_note(const QString& text) { if (note_->text() != text) note_->setText(text); }

void Card::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    g.setColorAt(0, QColor("#122435"));
    g.setColorAt(1, QColor("#0c1926"));
    p.setPen(QPen(QColor(theme::BORDER_COLOR), 1));
    p.setBrush(g);
    p.drawRoundedRect(r, 5, 5);
    // 四角的强调折线
    p.setPen(QPen(QColor(101, 244, 218, 150), 1.4));
    const double k = 11;
    const QPointF c[4] = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    const QPointF dx[4] = {{k, 0}, {-k, 0}, {-k, 0}, {k, 0}}, dy[4] = {{0, k}, {0, k}, {0, -k}, {0, -k}};
    for (int i = 0; i < 4; ++i) {
        QPainterPath path(c[i] + dx[i]);
        path.quadTo(c[i], c[i] + dy[i]);
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    }
}

// ---- KpiTile ----
KpiTile::KpiTile(const QString& label, QWidget* parent) : QWidget(parent), label_(label) {
    setMinimumSize(128, 74);
    setMaximumHeight(84);
}

void KpiTile::set(const QString& value, const QString& unit, const QString& sub, Tone tone) {
    if (value == value_ && unit == unit_ && sub == sub_ && tone == tone_) return;
    value_ = value;
    unit_ = unit;
    sub_ = sub;
    tone_ = tone;
    update();
}

void KpiTile::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    g.setColorAt(0, QColor("#14283a"));
    g.setColorAt(1, QColor("#0d1b29"));
    p.setPen(QPen(QColor(theme::BORDER_COLOR), 1));
    p.setBrush(g);
    p.drawRoundedRect(r, 5, 5);
    const QColor tone = tone_ == Tone::Good ? QColor(theme::ACCENT_PRIMARY)
                      : tone_ == Tone::Warn ? QColor(theme::ACCENT_AMBER)
                      : tone_ == Tone::Bad  ? QColor(theme::ACCENT_DANGER) : QColor("#eaf4fd");
    if (trend_.size() > 1 && width() >= 170) {  // 走势垫在数字后面，淡一些
        const float hi = std::max(1e-6f, *std::max_element(trend_.begin(), trend_.end()));
        QPainterPath line;
        const double w = r.width() * 0.40, h = 34, y0 = r.top() + 52, x0 = r.right() - w - 10;  // 放右侧，不压文字
        for (int i = 0; i < trend_.size(); ++i) {
            const QPointF at(x0 + w * i / (trend_.size() - 1), y0 - h * std::max(0.0f, trend_[i]) / hi);
            if (i) line.lineTo(at); else line.moveTo(at);
        }
        QPainterPath area = line;
        area.lineTo(x0 + w, y0);
        area.lineTo(x0, y0);
        area.closeSubpath();
        p.fillPath(area, QColor(101, 244, 218, 26));
        p.setPen(QPen(QColor(101, 244, 218, 150), 1.2));
        p.setBrush(Qt::NoBrush);
        p.drawPath(line);
    }
    p.setPen(QColor(theme::TEXT_MUTED));
    p.setFont(theme::font(11));
    p.drawText(QRectF(11, 7, width() - 16, 15), Qt::AlignLeft | Qt::AlignVCenter, label_);
    p.setFont(theme::num_font(25));
    p.setPen(tone);
    const QRectF vr(11, 21, width() - 16, 31);
    p.drawText(vr, Qt::AlignLeft | Qt::AlignVCenter, value_);
    const double vw = p.fontMetrics().horizontalAdvance(value_);
    p.setFont(theme::font(12));
    p.setPen(QColor(theme::TEXT_MUTED));
    p.drawText(QRectF(11 + vw + 5, 27, width() - vw - 18, 22), Qt::AlignLeft | Qt::AlignVCenter, unit_);
    p.setFont(theme::font(11));
    p.setPen(tone_ == Tone::Warn || tone_ == Tone::Bad ? tone : QColor("#a9bfd2"));
    p.drawText(QRectF(11, 52, width() - 14, 17), Qt::AlignLeft | Qt::AlignVCenter,
               p.fontMetrics().elidedText(sub_, Qt::ElideRight, width() - 16));
}

// ---- StatusLamp ----
StatusLamp::StatusLamp(QWidget* parent) : QWidget(parent) { setFixedHeight(42); setMinimumWidth(176); }

void StatusLamp::set(State s, const QString& text, const QString& detail) {
    if (s == state_ && text == text_ && detail == detail_) return;
    state_ = s;
    text_ = text;
    detail_ = detail;
    update();
}

void StatusLamp::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor c = state_ == State::Recording ? QColor(theme::ACCENT_RECORD)
                   : state_ == State::Running   ? QColor(theme::ACCENT_PRIMARY)
                   : state_ == State::Armed     ? QColor(theme::ACCENT_AMBER)
                   : state_ == State::Frozen    ? QColor("#73bafa") : QColor("#7a92a7");
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor fill = c;
    fill.setAlpha(state_ == State::Recording ? 52 : 26);
    p.setPen(QPen(c, 1));
    p.setBrush(fill);
    p.drawRoundedRect(r, 6, 6);
    const QPointF o(21, height() / 2.0);
    if (state_ != State::Stopped) p.drawPixmap(QPointF(o.x() - 17, o.y() - 17), hud::glow(c, 17));
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    switch (state_) {  // 每种状态图形不同，不只靠颜色
    case State::Recording: p.drawEllipse(o, 6.5, 6.5); break;
    case State::Running: p.drawPolygon(QPolygonF{o + QPointF(-4.5, -6.5), o + QPointF(7, 0), o + QPointF(-4.5, 6.5)}); break;
    case State::Armed: p.setBrush(Qt::NoBrush); p.setPen(QPen(c, 2.4)); p.drawEllipse(o, 5.5, 5.5); break;
    case State::Frozen: p.drawRect(QRectF(o.x() - 6, o.y() - 6.5, 4, 13)); p.drawRect(QRectF(o.x() + 2, o.y() - 6.5, 4, 13)); break;
    case State::Stopped: p.drawRect(QRectF(o.x() - 5.5, o.y() - 5.5, 11, 11)); break;
    }
    p.setPen(QColor("#f2f8fd"));
    p.setFont(theme::font(13, true));
    p.drawText(QRectF(40, 4, width() - 44, 18), Qt::AlignLeft | Qt::AlignVCenter, text_);
    p.setPen(QColor("#b4c8d9"));
    p.setFont(theme::num_font(12, false));
    p.drawText(QRectF(40, 21, width() - 44, 16), Qt::AlignLeft | Qt::AlignVCenter,
               p.fontMetrics().elidedText(detail_, Qt::ElideRight, width() - 46));
}

// ---- NavButton ----
NavButton::NavButton(Icon icon, const QString& text, QWidget* parent) : QAbstractButton(parent), icon_(icon) {
    setText(text);
    setCheckable(true);
    setAutoExclusive(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setFixedSize(sizeHint());
}

void NavButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool on = isChecked();
    if (on) {
        QLinearGradient g(0, 0, width(), 0);
        g.setColorAt(0, QColor(101, 244, 218, 56));
        g.setColorAt(1, QColor(101, 244, 218, 8));
        p.fillRect(rect(), g);
        p.fillRect(QRect(0, 0, 3, height()), QColor(theme::ACCENT_PRIMARY));
    } else if (underMouse()) {
        p.fillRect(rect(), QColor(255, 255, 255, 12));
    }
    if (hasFocus()) { p.setPen(QPen(QColor(theme::ACCENT_PRIMARY), 1, Qt::DotLine)); p.setBrush(Qt::NoBrush); p.drawRect(rect().adjusted(4, 2, -3, -3)); }
    const QColor c = on ? QColor(theme::ACCENT_PRIMARY) : QColor("#a9bfd2");
    p.setPen(QPen(c, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.save();
    p.translate(width() / 2.0 - 11, 8);
    auto dot = [&](double x, double y, double r) { p.save(); p.setPen(Qt::NoPen); p.setBrush(c); p.drawEllipse(QPointF(x, y), r, r); p.restore(); };
    switch (icon_) {
    case Icon::Overview:
        p.drawPolygon(QPolygonF{{11, 1}, {21, 6.5}, {11, 12}, {1, 6.5}});
        p.drawPolyline(QPolygonF{{1, 11.5}, {11, 17}, {21, 11.5}});
        p.drawPolyline(QPolygonF{{1, 16}, {11, 21.5}, {21, 16}});
        break;
    case Icon::Grid:
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) p.drawRect(QRectF(2 + i * 6.6, 2 + j * 6.6, 4.6, 4.6));
        break;
    case Icon::Rows:
        for (int j = 0; j < 3; ++j) { p.drawRect(QRectF(2, 2.5 + j * 6.8, 4, 4)); p.drawLine(QPointF(9, 4.5 + j * 6.8), QPointF(20, 4.5 + j * 6.8)); }
        break;
    case Icon::Single:
        p.drawPolyline(QPolygonF{{1, 9}, {6, 9}, {9, 20}, {12.5, 3}, {15, 9}, {21, 9}});
        break;
    case Icon::Raster:
        for (const auto& q : {QPointF(3, 3), QPointF(9, 3), QPointF(16, 3), QPointF(6, 9), QPointF(13, 9), QPointF(19, 9),
                              QPointF(4, 15), QPointF(10, 15), QPointF(17, 15)}) p.drawLine(q, q + QPointF(0, 4));
        break;
    case Icon::Map:
        for (int i = 0; i < 2; ++i) for (int j = 0; j < 4; ++j) dot(7 + i * 8, 3 + j * 5.4, 2.0);
        break;
    case Icon::Units:
        for (int i = 0; i < 7; ++i) { const double h[] = {5, 9, 14, 2, 14, 9, 5}; p.drawLine(QPointF(2 + i * 3, 20), QPointF(2 + i * 3, 20 - h[i])); }
        break;
    case Icon::Response:
        p.drawLine(QPointF(7, 2), QPointF(7, 20));
        p.drawPolyline(QPolygonF{{1, 17}, {8.5, 17}, {11, 5}, {14, 13}, {17, 16}, {21, 17}});
        break;
    case Icon::Spectrum:
        p.drawPolyline(QPolygonF{{2, 2}, {2, 20}, {21, 20}});
        p.drawPolyline(QPolygonF{{4, 6}, {7, 9}, {8.5, 4}, {10, 11}, {14, 13}, {15.5, 9.5}, {17, 15}, {20, 17}});
        break;
    }
    p.restore();
    p.setFont(theme::font(11, on));
    p.setPen(on ? QColor("#d8fff8") : QColor("#b9cddd"));
    p.drawText(QRectF(0, 34, width(), 18), Qt::AlignCenter, text());
}

// ---- hud ----
namespace hud {

QPixmap glow(const QColor& c, int radius) {
    QPixmap pm(2 * radius, 2 * radius);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    QRadialGradient g(radius, radius, radius);
    QColor a = c;
    a.setAlpha(220); g.setColorAt(0.0, a);
    a.setAlpha(110); g.setColorAt(0.25, a);
    a.setAlpha(32); g.setColorAt(0.6, a);
    a.setAlpha(0); g.setColorAt(1.0, a);
    p.fillRect(pm.rect(), g);
    return pm;
}

void placeholder(QPainter& p, const QRectF& r, const QString& text) {
    p.save();
    p.setPen(QColor(theme::PLOT_MUTED));
    p.setFont(theme::font(12));
    p.drawText(r.adjusted(12, 4, -12, -4), Qt::AlignCenter | Qt::TextWordWrap, text);
    p.restore();
}

void channel_axis(QPainter& p, const QRectF& a, const std::vector<std::string>& names, int first, int count) {
    if (count <= 0) return;
    const double row = a.height() / count;
    auto port = [&](int i) { return names[first + i].substr(0, names[first + i].find('-')); };
    p.save();
    p.setPen(QPen(QColor(110, 180, 200, 95), 1));
    std::vector<int> starts{0};
    for (int i = 1; i < count; ++i)
        if (port(i) != port(i - 1)) {
            starts.push_back(i);
            p.drawLine(QPointF(a.left() - 6, a.top() + i * row), QPointF(a.right(), a.top() + i * row));
        }
    p.setPen(QColor(theme::PLOT_MUTED));
    const int step = std::max(1, static_cast<int>(std::ceil(14.0 / row)));
    if (step > 8) {  // 一行不足两像素：逐道标没有意义，只标端口
        p.setFont(theme::num_font(13));
        for (size_t k = 0; k < starts.size(); ++k) {
            const double y0 = a.top() + starts[k] * row, y1 = a.top() + (k + 1 < starts.size() ? starts[k + 1] : count) * row;
            if (y1 - y0 >= 11) p.drawText(QRectF(0, y0, a.left() - 14, y1 - y0), Qt::AlignRight | Qt::AlignVCenter, QString::fromStdString(port(starts[k])));
        }
    } else {
        p.setFont(theme::num_font(10, false));
        for (int i = 0; i < count; i += step)
            p.drawText(QRectF(0, a.top() + i * row + (step > 1 ? -1 : (row - 13) / 2), a.left() - 11, 13), Qt::AlignRight | Qt::AlignVCenter, QString::fromStdString(names[first + i]));
    }
    p.restore();
}

double nice_step(double span, int want) {
    const double raw = span / std::max(1, want), mag = std::pow(10.0, std::floor(std::log10(raw))), q = raw / mag;
    return (q <= 1 ? 1 : q <= 2 ? 2 : q <= 2.5 ? 2.5 : q <= 5 ? 5 : 10) * mag;
}

QString compact(double v) {
    if (v >= 1e8) return QStringLiteral("%1 亿").arg(v / 1e8, 0, 'f', 2);
    if (v >= 1e5) return QStringLiteral("%1 万").arg(v / 1e4, 0, 'f', 1);
    return QLocale(QLocale::English).toString(static_cast<qlonglong>(std::llround(v)));
}

QString duration(double seconds) {
    const auto s = static_cast<long long>(std::max(0.0, seconds));
    return QStringLiteral("%1:%2:%3").arg(s / 3600, 2, 10, QChar('0')).arg(s / 60 % 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'));
}

}  // namespace hud

}  // namespace app
