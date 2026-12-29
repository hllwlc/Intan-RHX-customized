// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <bitset>
#include <QByteArray>
#include "stimparameters.h"

namespace StimEdit {
// Only waveform fields belong in a patch. Channel identity, stimulation enable,
// trigger, settling and recovery never enter a template or a batch write.
enum Field { Shape, Polarity, A1, A2, D1, D2, Gap, Mode, Count, Period, FieldCount };
using Pulse = std::array<double, FieldCount>;
using Mask = std::bitset<FieldCount>;
struct Patch {
    Pulse values{};
    Mask fields;
};

struct Grid {
    double tickUs;
    double stepUa;
    bool valid() const;
    double maximum(int field) const;
    double snap(int field, double value) const;
    Pulse effective(Pulse p) const;
    QString check(const Pulse& p) const;
};

Pulse read(const StimParameters& parameters);
void write(StimParameters& parameters, const Pulse& p, const Mask& fields);
Pulse merge(Pulse original, const Patch& patch, const Grid& grid);
double duration(const Pulse& p);
double netChargePc(const Pulse& p);
double reciprocal(double hzOrUs);
const char* key(int field);
QByteArray encode(const Patch& patch);
bool decode(const QByteArray& bytes, const Grid& grid, Patch& destination);
}
