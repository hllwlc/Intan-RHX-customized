// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include <QtWidgets>
#include "syntheticrhxcontroller.h"
#include "stimmatrixdialog.h"
#include "stimparamdialog.h"
#include "stimpulsepreview.h"

using namespace StimEdit;

namespace {
struct Session {
    SyntheticRHXController device{ControllerStimRecord, SampleRate30000Hz};
    SystemState state{&device, StimStepSize100nA, 4, false};
    SignalGroup* port = state.signalSources->portGroupByIndex(0);
    QList<QString> uploads;
    Session()
    {
        for (int i = 0; i < 3; ++i) {
            port->addAmplifierChannel(i, 0, 0, i);
            auto c = port->channelByIndex(i);
            c->setSelected(i != 1);
            c->stimParameters->triggerSource->setIndex(i);
            c->stimParameters->enabled->setValue(i == 0);
            c->stimParameters->secondPhaseAmplitude->setValue(1.0 + i);
            c->stimParameters->pulseOrTrain->setIndex(PulseTrain);
        }
        state.signalSources->updateChannelMap();
    }
    StimParameters* parameters(int i) { return port->channelByIndex(i)->stimParameters; }
    StimMatrixDialog matrix()
    {
        return StimMatrixDialog(&state, [this](Channel* c) { uploads.append(c->getNativeName()); });
    }
};
}

class StimulationTest : public QObject
{
    Q_OBJECT
private slots:
    void sampleGrid()
    {
        const Grid grid{1.0e6 / 30000, 0.1};
        QCOMPARE(grid.snap(Period, reciprocal(137)), 7300.0);
        QCOMPARE(grid.snap(Period, reciprocal(1)), 1.0e6);
        QCOMPARE(grid.snap(A1, 1.16), 1.2);
        const Grid rhs{grid.tickUs, 100.0e-9 * 1.0e6};
        QCOMPARE(rhs.maximum(A1), 25.5);
        QCOMPARE(rhs.snap(A1, 25.5), 25.5);
        QCOMPARE(rhs.snap(A1, 1), 1.0);
        QCOMPARE(reciprocal(0), 0.0);
        const Grid slow{40, 0.1};
        Pulse p{Biphasic, NegativeFirst, 2, 2, 100, 100, 0, PulseTrain, 2, 200};
        QVERIFY(grid.check(p).isEmpty());
        QVERIFY(!slow.check(p).isEmpty()); // 3 + 3 phase samples do not fit in 5
        p[Period] = 240;
        QVERIFY(slow.check(p).isEmpty());
        p[Shape] = BiphasicWithInterphaseDelay;
        p[Gap] = 80;
        QVERIFY(!slow.check(p).isEmpty());
        QCOMPARE(duration(p), 280.0);
        p[Shape] = Triphasic;
        QCOMPARE(duration(p), 300.0);
        QCOMPARE(netChargePc(p), -200.0);
        p[Polarity] = PositiveFirst;
        QCOMPARE(netChargePc(p), 200.0);
    }

    void templateRoundTrip()
    {
        const Grid grid{50, 0.1};
        Patch patch;
        patch.fields.set(A1).set(Period);
        patch.values[A1] = 3.2;
        patch.values[Period] = 12300;
        Patch loaded;
        QVERIFY(decode(encode(patch), grid, loaded));
        QVERIFY(loaded.fields == patch.fields);
        QCOMPARE(loaded.values[A1], 3.2);
        QCOMPARE(loaded.values[Period], 12300.0);
        QVERIFY(!decode(encode(patch), {50, 0.01}, loaded)); // new session max 2.55 µA
        for (auto bad : {"{}", R"({"format":"rhx-stim-patch-v1","fields":{"enabled":1}})",
                         R"({"format":"rhx-stim-patch-v1","fields":{"mode":0.5}})",
                         R"({"format":"rhx-stim-patch-v1","fields":{"a1_uA":-2}})",
                         R"({"format":"rhx-stim-patch-v1","fields":{"period_us":0}})"})
            QVERIFY(!decode(bad, grid, loaded));
        QVERIFY(loaded.fields == patch.fields);
        QCOMPARE(loaded.values[A1], 3.2);
    }

    void selectedFieldOnly()
    {
        Session s;
        auto matrix = s.matrix();
        auto table = matrix.findChild<QTableWidget*>("stimChannels");
        QCOMPARE(table->rowCount(), 3); // analog and digital ports excluded
        QCOMPARE(table->selectionModel()->selectedRows().size(), 2);
        auto apply = matrix.findChild<QPushButton*>("applyStim");
        QVERIFY(!apply->isEnabled());
        matrix.findChild<QDoubleSpinBox*>("a1_uA")->setValue(1.16);
        QCOMPARE(s.parameters(0)->firstPhaseAmplitude->getValue(), 0.0);
        QVERIFY(apply->isEnabled());
        apply->click();
        QCOMPARE(s.uploads, QStringList({"A-000", "A-002"}));
        QVERIFY(s.state.stimParamsHaveChanged);
        for (int i = 0; i < 3; ++i) {
            auto p = s.parameters(i);
            QCOMPARE(p->firstPhaseAmplitude->getValue(), i == 1 ? 0.0 : 1.2);
            QCOMPARE(p->secondPhaseAmplitude->getValue(), 1.0 + i);
            QCOMPARE(p->triggerSource->getIndex(), i);
            QCOMPARE(p->enabled->getValue(), i == 0);
        }
        QVERIFY(!apply->isEnabled());
    }

    void rejectWholeSelection()
    {
        Session s;
        s.parameters(2)->firstPhaseDuration->setValue(500);
        auto matrix = s.matrix();
        auto apply = matrix.findChild<QPushButton*>("applyStim");
        auto hz = matrix.findChild<QDoubleSpinBox*>("frequencyHz");
        hz->setValue(2500);
        QVERIFY(!apply->isEnabled());
        QVERIFY(matrix.findChild<QLabel*>("stimStatus")->text().contains("A-002"));
        hz->setValue(137);
        QVERIFY(apply->isEnabled());
        QCOMPARE(matrix.findChild<QDoubleSpinBox*>("period_us")->value(), 7300.0);
        QCOMPARE(hz->value(), 136.9863);
        s.parameters(2)->triggerSource->setIndex(7); // concurrent edit before click
        apply->click();
        QVERIFY(s.uploads.isEmpty());
        QCOMPARE(s.parameters(0)->pulseTrainPeriod->getValue(), 10000.0);
    }

    void allChannelsAndRunGuard()
    {
        Session s;
        auto matrix = s.matrix();
        matrix.findChild<QTableWidget*>()->selectAll();
        matrix.findChild<QDoubleSpinBox*>("frequencyHz")->setValue(2000);
        auto apply = matrix.findChild<QPushButton*>("applyStim");
        s.state.running = true;
        apply->click();
        QVERIFY(s.uploads.isEmpty());
        s.state.running = false;
        apply->click();
        QCOMPARE(s.uploads.size(), 3);
        for (int i = 0; i < 3; ++i) QCOMPARE(s.parameters(i)->pulseTrainPeriod->getValue(), 500.0);
        s.state.playback->setValue(true);
        QVERIFY(!StimMatrixDialog::available(&s.state));
    }

    void copyRowAndReset()
    {
        Session s;
        auto matrix = s.matrix();
        auto apply = matrix.findChild<QPushButton*>("applyStim");
        auto source = matrix.findChild<QPushButton*>("useCurrentRow");
        source->click();
        QVERIFY(apply->isEnabled());
        matrix.findChild<QPushButton*>("resetFields")->click();
        QVERIFY(!apply->isEnabled());
        QVERIFY(s.uploads.isEmpty());
        source->click();
        apply->click();
        QCOMPARE(s.uploads, QStringList({"A-002"})); // source row did not change
        QVERIFY(StimEdit::read(*s.parameters(0)) == StimEdit::read(*s.parameters(2)));
        QVERIFY(!s.parameters(2)->enabled->getValue());
        QCOMPARE(s.parameters(2)->triggerSource->getIndex(), 2);
    }

    void fractionalPeriodRoundTrip()
    {
        Session s;
        const double tick = 1.0e6 / 30000;
        auto p = s.parameters(0);
        p->firstPhaseDuration->setValue(tick);
        p->secondPhaseDuration->setValue(3 * tick);
        p->pulseTrainPeriod->setValue(4 * tick);
        StimParamDialog editor(&s.state, s.port->channelByIndex(0));
        editor.accept();
        QCOMPARE(editor.result(), int(QDialog::Accepted));
        QCOMPARE(p->pulseTrainPeriod->getValue(), 4 * tick);
        QVERIFY(p->validate().isEmpty());
        p->secondPhaseDuration->setValue(5 * tick);
        p->pulseTrainPeriod->setValue(6 * tick);
        QVERIFY(p->validate().isEmpty());
    }

    void singleChannelFrequency()
    {
        Session s;
        StimParamDialog editor(&s.state, s.port->channelByIndex(0));
        auto hz = editor.findChild<QDoubleSpinBox*>("frequencyHz");
        auto us = editor.findChild<QDoubleSpinBox*>("periodUs");
        QVERIFY(hz->isEnabled());
        hz->setValue(2000);
        QCOMPARE(us->value(), 500.0);
        hz->setValue(137);
        QCOMPARE(us->value(), 7300.0);
        QCOMPARE(hz->value(), 136.9863);
        us->setValue(25000);
        QCOMPARE(hz->value(), 40.0);
        editor.reject();
        QCOMPARE(s.parameters(0)->pulseTrainPeriod->getValue(), 10000.0);
    }
};

QTEST_MAIN(StimulationTest)
#include "tst_stimulation.moc"
