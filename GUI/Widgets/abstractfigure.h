//------------------------------------------------------------------------------
//
//  Intan Technologies RHX Data Acquisition Software
//  Version 3.5.2
//
//  Copyright (c) 2020-2026 Intan Technologies
//
//  This file is part of the Intan Technologies RHX Data Acquisition Software.
//
//  This program is free software: you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published
//  by the Free Software Foundation, either version 3 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program.  If not, see <https://www.gnu.org/licenses/>.
//
//  This software is provided 'as-is', without any express or implied warranty.
//  In no event will the authors be held liable for any damages arising from
//  the use of this software.
//
//  See <https://www.intantech.com> for documentation and product information.
//
//------------------------------------------------------------------------------

#ifndef ABSTRACTFIGURE_H
#define ABSTRACTFIGURE_H

#include <QWidget>
#include "systemstate.h"
#include "GUI/rhxtheme.h"

// Abstract Figure is a superclass that DigFigure, StimFigure, and AnOutFigure inherit from.
// Contains general functions that are inherited, and virtual functions that are reimplemented uniquely for each class.

class AbstractFigure : public QWidget
{
    Q_OBJECT

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent* event) override;

    void generalSetup(StimParameters *stimParameters, QWidget*);
    void generalRedraw();
    void drawDashedHorizontalLine(QPainter &painter, int xLeft, int xRight, int y, QColor color, int dashSize = 4);
    QRect drawHorizontalArrow(QPainter &painter, int xLeft, int xRight, int y, QColor color, QString label = "", bool labelTop = true);
    void drawStimPulse(QPainter &painter, int xLeft, int xRight, int y, int yMaxAmplitude);
    QRect drawVerticalArrow(QPainter &painter, int x, int yTop, int yBottom, QColor color, QString label, bool labelLeft);

    // Colors used to draw the figure
    const QColor backgroundColor = QColor(RhxTheme::Plot);
    const QColor frameColor = QColor(RhxTheme::Border);
    const QColor currentColor = QColor(RhxTheme::Text);
    const QColor currentColorHL = QColor(RhxTheme::Danger);
    const QColor durationLabelColor = QColor(RhxTheme::Muted);
    const QColor durationLabelColorHL = QColor(RhxTheme::Danger);
    const QColor amplitudeLabelColor = QColor(RhxTheme::Muted);
    const QColor amplitudeLabelColorHL = QColor(RhxTheme::Danger);
    const QColor ampSettleColor = QColor(RhxTheme::Muted);
    const QColor ampSettleColorHL = QColor(RhxTheme::Amber);
    const QColor chargeRecovColor = QColor(RhxTheme::Muted);
    const QColor chargeRecovColorHL = QColor(RhxTheme::Accent);

    // Sizes used to draw the figure
    const int figureXSize = 320;
    const int figureYSize = 250; 
    const int ArrowSize = 4;

    // Variables used to draw the figure
    QPixmap pixmap;
    QRect frame;

    // Access to the StimParameters object from any function in this class or any inherited class
    StimParameters* parameters;

    // Boolean variables used to store the state of the figure and draw it
    bool highlitFirstPhaseDuration;
    bool highlitPostTriggerDelay;
    bool highlitPulseTrainPeriod;
    bool highlitRefractoryPeriod;
    bool highlitStimTrace;
    bool highlitSecondPhaseDuration;
    bool highlitInterphaseDelay;
    bool highlitFirstPhaseAmplitude;
    bool highlitSecondPhaseAmplitude;
    bool highlitPreStimAmpSettle;
    bool highlitPostStimAmpSettle;
    bool highlitPostStimChargeRecovOn;
    bool highlitPostStimChargeRecovOff;
    bool highlitBaselineVoltage;
    bool noAmplitude;

    // Local variables used to store the state of the figure and draw it
    StimShape localStimShape;
    StimPolarity localStimPolarity;
    PulseOrTrain localPulseOrTrain;

    // Variables accessible to this class and any inherited classes, used to draw the figure
    int triggerLabelWidth;
    int EndOfLineabelWidth;
    int x0;
    int xEnd;
    int xLength;
    QRect stimFrame;
    int xStimBegin;
    int y0;
    QString triggerLabel;
    QString EndOfLineabel;

private:
    virtual void uniqueRedraw(QPainter& painter) = 0;

public slots:
    void updateStimShape(int stimShape);
    void updateStimPolarity(int stimPolarity);
    void updatePulseOrTrain(int pulseOrTrain);
    void highlightPostTriggerDelay(bool highlight);
    void highlightPulseTrainPeriod(bool highlight);
    void highlightRefractoryPeriod(bool highlight);
    void highlightStimTrace(bool highlight);
    void highlightFirstPhaseDuration(bool highlight);
};

#endif // ABSTRACTFIGURE_H
