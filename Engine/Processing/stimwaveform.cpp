// SPDX-License-Identifier: GPL-3.0-or-later
#include "stimwaveform.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>

namespace StimEdit {
Pulse read(const StimParameters& s)
{
    return {double(s.stimShape->getIndex()), double(s.stimPolarity->getIndex()),
            s.firstPhaseAmplitude->getValue(), s.secondPhaseAmplitude->getValue(),
            s.firstPhaseDuration->getValue(), s.secondPhaseDuration->getValue(),
            s.interphaseDelay->getValue(), double(s.pulseOrTrain->getIndex()),
            double(s.numberOfStimPulses->getValue()), s.pulseTrainPeriod->getValue()};
}

void write(StimParameters& s, const Pulse& p, const Mask& fields)
{
    if (fields[Shape]) s.stimShape->setIndex(int(p[Shape]));
    if (fields[Polarity]) s.stimPolarity->setIndex(int(p[Polarity]));
    if (fields[A1]) s.firstPhaseAmplitude->setValue(p[A1]);
    if (fields[A2]) s.secondPhaseAmplitude->setValue(p[A2]);
    if (fields[D1]) s.firstPhaseDuration->setValue(p[D1]);
    if (fields[D2]) s.secondPhaseDuration->setValue(p[D2]);
    if (fields[Gap]) s.interphaseDelay->setValue(p[Gap]);
    if (fields[Mode]) s.pulseOrTrain->setIndex(int(p[Mode]));
    if (fields[Count]) s.numberOfStimPulses->setValue(int(p[Count]));
    if (fields[Period]) s.pulseTrainPeriod->setValue(p[Period]);
}

double duration(const Pulse& p)
{
    if (p[Shape] == Triphasic) return 2 * p[D1] + p[D2];
    if (p[Shape] == BiphasicWithInterphaseDelay) return p[D1] + p[Gap] + p[D2];
    return p[D1] + p[D2];
}

double netChargePc(const Pulse& p)
{
    const double first = p[A1] * p[D1] * (p[Shape] == Triphasic ? 2 : 1);
    return (p[Polarity] == NegativeFirst ? -1 : 1) * (first - p[A2] * p[D2]);
}

double reciprocal(double hzOrUs)
{
    return hzOrUs > 0.0 && std::isfinite(hzOrUs) ? 1.0e6 / hzOrUs : 0.0;
}

bool Grid::valid() const
{
    return std::isfinite(tickUs) && tickUs > 0 && std::isfinite(stepUa) && stepUa > 0;
}

double Grid::maximum(int field) const
{
    switch (field) {
    case Shape: return Triphasic;
    case Polarity: return PositiveFirst;
    case A1: case A2: return std::min(2550.0, 255 * std::round(stepUa * 1000) / 1000);
    case D1: case D2: case Gap: return 5000;
    case Mode: return PulseTrain;
    case Count: return 256;
    case Period: return 1.0e6;
    default: return 0;
    }
}

static bool inRange(const Grid& grid, int field, double v)
{
    if (!std::isfinite(v) || v < 0 || v > grid.maximum(field)) return false;
    if (field == Shape || field == Polarity || field == Mode || field == Count)
        return v == std::floor(v) && (field != Count || v >= 2);
    return field != Period || v >= grid.tickUs;
}

double Grid::snap(int field, double v) const
{
    if (field != A1 && field != A2 && field != D1 && field != D2 && field != Gap && field != Period)
        return v;
    const double step = (field == A1 || field == A2) ? stepUa : tickUs;
    // Preserve invalid inputs for validation. Never silently clamp a template to a smaller current range.
    if (!valid() || !std::isfinite(v) || v < 0 || v > maximum(field)) return v;
    const double steps = std::round(v / step);
    // All RHS current steps are integral nA. Avoid 255 * 0.09999... losing the top code.
    if (field == A1 || field == A2) return steps * std::round(stepUa * 1000) / 1000;
    return std::min(maximum(field), steps * step);
}

Pulse Grid::effective(Pulse p) const
{
    for (int i = 0; i < FieldCount; ++i) p[i] = snap(i, p[i]);
    return p;
}

Pulse merge(Pulse original, const Patch& patch, const Grid& grid)
{
    for (int i = 0; i < FieldCount; ++i)
        if (patch.fields[i]) original[i] = grid.snap(i, patch.values[i]);
    return original;
}

QString Grid::check(const Pulse& p) const
{
    if (!valid()) return "Invalid sample rate or current step.";
    for (int i = 0; i < FieldCount; ++i)
        if (!inRange(*this, i, p[i])) return QString("Out of range: %1").arg(key(i));

    // RHX validates stored times in microseconds, but the controller rounds
    // each phase independently. Check both before writing any channel.
    Pulse ticks = p;
    for (int i : {D1, D2, Gap, Period}) ticks[i] = std::round(p[i] / tickUs);
    if (ticks[D1] < 1 || ticks[D2] < 1) return "Each phase needs at least one sample.";
    if (ticks[Period] < duration(ticks) || p[Period] + 1e-8 < duration(p))
        return "Period too short for the pulse. Increase the period or shorten the phases.";
    return {};
}

const char* key(int field)
{
    static const char* const keys[FieldCount] = {
        "shape", "polarity", "a1_uA", "a2_uA", "d1_us", "d2_us", "gap_us", "mode", "count", "period_us"
    };
    return keys[field];
}

QByteArray encode(const Patch& patch)
{
    QJsonObject fields;
    for (int i = 0; i < FieldCount; ++i)
        if (patch.fields[i]) fields.insert(key(i), patch.values[i]);
    return QJsonDocument(QJsonObject{{"format", "rhx-stim-patch-v1"}, {"fields", fields}}).toJson();
}

bool decode(const QByteArray& bytes, const Grid& grid, Patch& destination)
{
    const auto root = QJsonDocument::fromJson(bytes).object();
    if (!grid.valid() || root.size() != 2 || root.value("format").toString() != "rhx-stim-patch-v1")
        return false;
    auto fields = root.value("fields").toObject();
    if (fields.isEmpty()) return false;
    Patch parsed;
    for (int i = 0; i < FieldCount; ++i) {
        const auto v = fields.take(key(i));
        if (v.isUndefined()) continue;
        if (!v.isDouble() || !inRange(grid, i, v.toDouble())) return false;
        parsed.values[i] = v.toDouble();
        parsed.fields.set(i);
    }
    if (!fields.isEmpty()) return false;
    destination = parsed;
    return true;
}
}
