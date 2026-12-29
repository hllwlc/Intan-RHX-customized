// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QWidget>
#include "stimwaveform.h"

class QCheckBox;
class QLabel;
class PulsePlot;

class StimPulsePreview final : public QWidget
{
public:
    explicit StimPulsePreview(QWidget* parent = nullptr);
    void showPulse(const StimEdit::Pulse& pulse, const StimEdit::Grid& grid);
private:
    QLabel* summary;
    QCheckBox* twoPulses;
    PulsePlot* plot;
};
