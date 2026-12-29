// SPDX-License-Identifier: GPL-3.0-or-later
#include "stimpulsepreview.h"
#include <QtWidgets>
#include <cmath>

using namespace StimEdit;

class PulsePlot final : public QWidget
{
public:
    explicit PulsePlot(QWidget* parent) : QWidget(parent) { setMinimumSize(310, 115); }
    Pulse pulse{};
    bool train = false;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QFontMetrics fm(font());
        const int h = fm.height();
        const QColor ink("#c9d8e6");
        const QColor trace("#5de1c4");
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#132333"));
        painter.drawRoundedRect(rect(), 6, 6);
        const double peak = std::max(pulse[A1], pulse[A2]);
        const double widthUs = duration(pulse);
        const bool repeat = train && pulse[Mode] == PulseTrain && pulse[Period] >= widthUs;
        const double span = widthUs + (repeat ? pulse[Period] : 0.0);
        if (!std::isfinite(span) || span <= 0 || !std::isfinite(peak)) {
            painter.setPen(ink);
            painter.drawText(rect(), Qt::AlignCenter, tr("No pulse to display"));
            return;
        }
        const QString scale = QString::number(peak, 'g', 6) + " " + MicroAmpsSymbol;
        const int left = fm.horizontalAdvance("-" + scale) + 24;
        const QRectF area(left, h, width() - left - 24, height() - 3 * h);
        const double zero = area.center().y();
        const auto x = [&](double us) { return area.left() + area.width() * us / span; };
        const auto y = [&](double ua) { return zero - (peak > 0 ? ua / peak : 0) * area.height() / 2; };

        painter.setPen(ink);
        auto label = [&](double ypos, const QString& s) {
            painter.drawText(QRectF(0, ypos - h * 0.5, left - 12, h), Qt::AlignRight | Qt::AlignVCenter, s);
        };
        if (peak > 0) {
            label(area.top(), "+" + scale);
            label(area.bottom(), "-" + scale);
        }
        label(zero, "0");
        painter.setPen(QPen(QColor("#496176"), 1));
        painter.drawLine(QPointF(left - 6, zero), QPointF(width() - 12, zero));
        const int divisions = area.width() > 480 ? 4 : 2;
        for (int i = 0; i <= divisions; ++i) {
            const double us = span * i / divisions;
            painter.setPen(QPen(QColor("#344d62"), 1, Qt::DashLine));
            painter.drawLine(QPointF(x(us), area.top()), QPointF(x(us), area.bottom()));
            painter.setPen(ink);
            const QString t = QString::number(us, 'g', 6) + " " + MicroSecondsSymbol;
            const double w = fm.horizontalAdvance(t);
            painter.drawText(QRectF(std::min(x(us) - w / 2, width() - w - 8), height() - h - 5, w + 2, h),
                             Qt::AlignCenter, t);
        }

        const int sign = pulse[Polarity] == NegativeFirst ? -1 : 1;
        QPainterPath path;
        path.moveTo(left - 6, zero);
        auto phase = [&](double startUs, double lengthUs, double ua) {
            path.lineTo(x(startUs), y(ua));
            path.lineTo(x(startUs + lengthUs), y(ua));
            painter.fillRect(QRectF(QPointF(x(startUs), zero), QPointF(x(startUs + lengthUs), y(ua))).normalized(),
                             QColor(93, 225, 196, 32));
        };
        for (int i = 0; i < (repeat ? 2 : 1); ++i) {
            const double start = i * pulse[Period];
            path.lineTo(x(start), zero);
            phase(start, pulse[D1], sign * pulse[A1]);
            double next = start + pulse[D1];
            if (pulse[Shape] == BiphasicWithInterphaseDelay) {
                phase(next, pulse[Gap], 0);
                next += pulse[Gap];
            }
            phase(next, pulse[D2], -sign * pulse[A2]);
            if (pulse[Shape] == Triphasic) phase(next + pulse[D2], pulse[D1], sign * pulse[A1]);
            path.lineTo(x(start + widthUs), zero);
        }
        path.lineTo(width() - 12, zero);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(trace, 2, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
        painter.drawPath(path);
    }
};

StimPulsePreview::StimPulsePreview(QWidget* parent) : QWidget(parent)
{
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto line = new QHBoxLayout;
    summary = new QLabel(this);
    summary->setWordWrap(true);
    twoPulses = new QCheckBox(tr("Show two pulses"), this);
    line->addWidget(summary, 1);
    line->addWidget(twoPulses);
    layout->addLayout(line);
    plot = new PulsePlot(this);
    layout->addWidget(plot, 1);
    connect(twoPulses, &QCheckBox::toggled, this, [this](bool checked) {
        plot->train = checked;
        plot->update();
    });
}

void StimPulsePreview::showPulse(const Pulse& raw, const Grid& grid)
{
    const Pulse p = grid.effective(raw);
    const double charge = netChargePc(p);
    QStringList detail{tr("Pulse %1 %2").arg(duration(p), 0, 'g', 7).arg(MicroSecondsSymbol)};
    if (p[Mode] == PulseTrain)
        detail << tr("%1 Hz  ×  %2").arg(reciprocal(p[Period]), 0, 'g', 7).arg(int(p[Count]));
    detail << (std::abs(charge) < 1e-7 ? tr("Charge balanced") :
               tr("Net charge %1 pC / pulse").arg(charge, 0, 'g', 6));
    summary->setText(detail.join("   ·   "));
    twoPulses->setEnabled(p[Mode] == PulseTrain && p[Period] >= duration(p));
    plot->pulse = p;
    plot->update();
}
