// SPDX-License-Identifier: GPL-3.0-or-later
#include "stimmatrixdialog.h"
#include "rhxregisters.h"
#include "signalsources.h"
#include "stimpulsepreview.h"
#include <QtWidgets>
#include <cmath>
#include <utility>

using namespace StimEdit;

namespace {
enum Column { EnabledColumn, TriggerColumn, WaveformStart, FrequencyColumn = WaveformStart + FieldCount };

QStringList choices(int field)
{
    switch (field) {
    case Shape: return {"Biphasic", "Biphasic + gap", "Triphasic"};
    case Polarity: return {"Cathodic first", "Anodic first"};
    case Mode: return {"Single", "Train"};
    default: return {};
    }
}

QString display(int field, double value)
{
    const auto options = choices(field);
    return options.isEmpty() ? QString::number(value, 'g', 7) : options.value(int(value));
}

Grid gridFor(SystemState* state)
{
    return {reciprocal(state->sampleRate->getNumericValue()),
            1.0e6 * RHXRegisters::stimStepSizeToDouble(state->getStimStepSizeEnum())};
}
}

bool StimMatrixDialog::available(SystemState* state)
{
    return state->getControllerTypeEnum() == ControllerStimRecord && !state->running &&
           !state->sweeping && !state->recording && !state->playback->getValue() &&
           !state->uploadInProgress->getValue() && gridFor(state).valid() &&
           state->signalSources->numAmplifierChannels() > 0;
}

StimMatrixDialog::StimMatrixDialog(SystemState* state_, std::function<void(Channel*)> upload_, QWidget* parent) :
    QDialog(parent), state(state_), upload(std::move(upload_)), grid(gridFor(state))
{
    setWindowTitle(tr("Stimulation Matrix"));
    auto layout = new QVBoxLayout(this);
    auto toolbar = new QHBoxLayout;
    selection = new QLabel(this);
    auto all = new QPushButton(tr("Select all"), this);
    auto none = new QPushButton(tr("Clear selection"), this);
    auto open = new QPushButton(tr("Load template…"), this);
    save = new QPushButton(tr("Save template…"), this);
    toolbar->addWidget(selection);
    toolbar->addWidget(all);
    toolbar->addWidget(none);
    toolbar->addStretch();
    toolbar->addWidget(open);
    toolbar->addWidget(save);
    layout->addLayout(toolbar);

    auto content = new QHBoxLayout;
    auto left = new QVBoxLayout;
    table = new QTableWidget(this);
    table->setObjectName("stimChannels");
    fillTable();
    left->addWidget(table, 3);
    caption = new QLabel(this);
    left->addWidget(caption);
    preview = new StimPulsePreview(this);
    left->addWidget(preview, 2);
    content->addLayout(left, 1);
    auto scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(makeEditor());
    scroll->setMinimumWidth(scroll->widget()->sizeHint().width() + scroll->verticalScrollBar()->sizeHint().width() + 4);
    content->addWidget(scroll);
    layout->addLayout(content, 1);

    auto bottom = new QHBoxLayout;
    status = new QLabel(this);
    status->setWordWrap(true);
    status->setObjectName("stimStatus");
    status->setTextFormat(Qt::PlainText);
    auto close = new QPushButton(tr("Close"), this);
    apply = new QPushButton(tr("Apply"), this);
    apply->setObjectName("applyStim");
    bottom->addWidget(status, 1);
    bottom->addWidget(close);
    bottom->addWidget(apply);
    layout->addLayout(bottom);
    // Enter commits a spin box edit only. Applying the draft requires an explicit click.
    for (auto button : findChildren<QPushButton*>()) button->setAutoDefault(false);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(all, &QPushButton::clicked, table, &QTableWidget::selectAll);
    connect(none, &QPushButton::clicked, table, &QTableWidget::clearSelection);
    connect(save, &QPushButton::clicked, this, &StimMatrixDialog::saveTemplate);
    connect(open, &QPushButton::clicked, this, &StimMatrixDialog::openTemplate);
    connect(apply, &QPushButton::clicked, this, &StimMatrixDialog::commit);
    connect(table, &QTableWidget::itemSelectionChanged, this, &StimMatrixDialog::refresh);
    connect(table, &QTableWidget::currentCellChanged, this, [this] {
        if (draft().fields.none()) loadRow(false);
        else refresh();
    });
    connect(state, &SystemState::stateChanged, this, [this] {
        if (!busy && !available(state)) reject();
    });
    loadRow(false);
    resize(QSize(1280, 710).boundedTo(screen()->availableGeometry().size() * 0.94));
}

void StimMatrixDialog::fillTable()
{
    QStringList labels{"Stim", "Trigger", "Shape", "First phase", "A1 (µA)", "A2 (µA)",
                       "D1 (µs)", "D2 (µs)", "Gap (µs)", "Mode", "Count", "Period (µs)", "Hz"};
    table->setColumnCount(labels.size());
    table->setHorizontalHeaderLabels(labels);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    // A fixed row header keeps channel IDs visible when scrolling horizontally.
    table->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setMinimumSectionSize(54);
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setMinimumWidth(350);
    int first = -1;
    for (const auto& name : state->signalSources->amplifierChannelsNameList()) {
        auto c = state->signalSources->channelByName(name);
        if (!c || c->getSignalType() != AmplifierSignal || !c->isStimCapable()) continue;
        const int r = table->rowCount();
        rows.push_back({c->getNativeName(), StimEdit::read(*c->stimParameters), c->isStimEnabled(), c->getStimTrigger()});
        table->insertRow(r);
        for (int column = 0; column < table->columnCount(); ++column)
            table->setItem(r, column, new QTableWidgetItem);
        auto nameItem = new QTableWidgetItem(c->getNativeName());
        nameItem->setToolTip(c->getNativeAndCustomNames());
        table->setVerticalHeaderItem(r, nameItem);
        table->item(r, EnabledColumn)->setText(c->isStimEnabled() ? tr("On") : tr("Off"));
        table->item(r, TriggerColumn)->setText(c->getStimTrigger());
        if (c->isSelected()) {
            table->setRangeSelected(QTableWidgetSelectionRange(r, 0, r, FrequencyColumn), true);
            if (first < 0) first = r;
        }
    }
    if (first >= 0) table->setCurrentCell(first, 0, QItemSelectionModel::NoUpdate);
    else if (!rows.empty()) table->setCurrentCell(0, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
}

QWidget* StimMatrixDialog::makeEditor()
{
    auto box = new QGroupBox(tr("Fields to apply"), this);
    auto form = new QGridLayout(box);
    auto hint = new QLabel(tr("Only checked fields change. A1 and D1 also define phase 3 of a triphasic pulse."));
    hint->setWordWrap(true);
    form->addWidget(hint, 0, 0, 1, 2);
    const QStringList labels{"Shape", "Polarity", "A1", "A2", "D1", "D2", "Gap", "Mode", "Count", "Period"};
    for (int i = 0; i < FieldCount; ++i) {
        auto& e = editors[i];
        e.use = new QCheckBox(labels[i]);
        e.use->setObjectName("use_" + QString(key(i)));
        form->addWidget(e.use, i + 1, 0);
        connect(e.use, &QCheckBox::toggled, this, &StimMatrixDialog::refresh);
        const auto options = choices(i);
        if (!options.isEmpty()) {
            e.combo = new QComboBox;
            e.combo->setObjectName(key(i));
            e.combo->addItems(options);
            form->addWidget(e.combo, i + 1, 1);
            connect(e.combo, &QComboBox::currentIndexChanged, this, [this, i] { edited(i); });
        } else {
            e.number = new QDoubleSpinBox;
            e.number->setObjectName(key(i));
            const bool amp = i == A1 || i == A2;
            e.number->setDecimals(i == Count ? 0 : (amp ? 2 : 3));
            e.number->setRange(i == Count ? 2 : (i == Period ? grid.tickUs : 0), grid.maximum(i));
            e.number->setSingleStep(i == Count ? 1 : (amp ? grid.stepUa : grid.tickUs));
            if (i != Count) e.number->setSuffix(amp ? " µA" : " µs");
            form->addWidget(e.number, i + 1, 1);
            connect(e.number, &QDoubleSpinBox::valueChanged, this, [this, i] { edited(i); });
        }
    }
    frequency = new QDoubleSpinBox;
    frequency->setObjectName("frequencyHz");
    frequency->setDecimals(4);
    frequency->setRange(1, reciprocal(grid.tickUs));
    frequency->setSuffix(" Hz");
    frequency->setKeyboardTracking(false);
    form->addWidget(new QLabel(tr("Frequency")), FieldCount + 1, 0);
    form->addWidget(frequency, FieldCount + 1, 1);
    connect(frequency, &QDoubleSpinBox::valueChanged, this, [this](double hz) {
        if (updating) return;
        editors[Period].number->setValue(grid.snap(Period, reciprocal(hz)));
        edited(Period);
    });
    auto notes = new QLabel(tr("Frequency edits the period. Choose Train to repeat. Gap applies to Biphasic + gap only."));
    notes->setWordWrap(true);
    form->addWidget(notes, FieldCount + 2, 0, 1, 2);
    auto copy = new QPushButton(tr("Use row as template"));
    auto reset = new QPushButton(tr("Reset"));
    copy->setObjectName("useCurrentRow");
    reset->setObjectName("resetFields");
    form->addWidget(copy, FieldCount + 3, 0, 1, 2);
    form->addWidget(reset, FieldCount + 4, 0, 1, 2);
    form->setRowStretch(FieldCount + 5, 1);
    connect(copy, &QPushButton::clicked, this, [this] { loadRow(true); });
    connect(reset, &QPushButton::clicked, this, [this] { loadRow(false); });
    return box;
}

void StimMatrixDialog::loadRow(bool checkAll)
{
    const int row = table->currentRow();
    if (row < 0) {
        refresh();
        return;
    }
    Patch patch{rows[row].original, {}};
    if (checkAll) patch.fields.set();
    setDraft(patch);
}

void StimMatrixDialog::setDraft(const Patch& patch)
{
    updating = true;
    for (int i = 0; i < FieldCount; ++i) {
        auto& e = editors[i];
        e.use->setChecked(patch.fields[i]);
        if (e.combo) e.combo->setCurrentIndex(int(patch.values[i]));
        else e.number->setValue(patch.values[i]);
    }
    syncFrequency();
    updating = false;
    refresh();
}

Patch StimMatrixDialog::draft() const
{
    Patch patch;
    for (int i = 0; i < FieldCount; ++i) {
        const auto& e = editors[i];
        patch.fields[i] = e.use->isChecked();
        patch.values[i] = e.combo ? e.combo->currentIndex() : e.number->value();
    }
    return patch;
}

void StimMatrixDialog::edited(int field)
{
    if (updating) return;
    if (field == Period) syncFrequency();
    if (!editors[field].use->isChecked()) editors[field].use->setChecked(true);
    else refresh();
}

void StimMatrixDialog::syncFrequency()
{
    QSignalBlocker guard(frequency);
    frequency->setValue(reciprocal(grid.snap(Period, editors[Period].number->value())));
}

Channel* StimMatrixDialog::channel(const Row& row) const
{
    auto c = state->signalSources->channelByName(row.name);
    return c && c->getSignalType() == AmplifierSignal && c->isStimCapable() ? c : nullptr;
}

QString StimMatrixDialog::problem(const Row& row, const Pulse& next) const
{
    auto c = channel(row);
    if (!c || StimEdit::read(*c->stimParameters) != row.original ||
        c->isStimEnabled() != row.enabled || c->getStimTrigger() != row.trigger)
        return tr("Channel changed outside this window. Reopen the matrix.");
    auto timing = c->stimParameters->validateAmplifierTiming();
    return timing.isEmpty() ? grid.check(next) : timing;
}

void StimMatrixDialog::refresh()
{
    if (updating || busy) return;
    const Patch patch = draft();
    QString error;
    int selected = 0, changed = 0, unbalanced = 0;
    const int current = table->currentRow();
    int focus = -1;
    for (int r = 0; r < table->rowCount(); ++r) {
        const Row& row = rows[r];
        const bool target = table->item(r, EnabledColumn)->isSelected();
        const Pulse p = target ? merge(row.original, patch, grid) : row.original;
        if (target) {
            ++selected;
            if (focus == -1 || r == current) focus = r;
            if (p != row.original) {
                ++changed;
                if (std::abs(netChargePc(grid.effective(p))) > 1e-7) ++unbalanced;
            }
            if (patch.fields.any() && error.isEmpty()) {
                const auto reason = problem(row, p);
                if (!reason.isEmpty()) error = row.name + " — " + reason;
            }
        }
        for (int i = 0; i < FieldCount; ++i) {
            auto cell = table->item(r, WaveformStart + i);
            const bool editedValue = p[i] != row.original[i];
            cell->setText(display(i, p[i]));
            auto font = cell->font();
            font.setBold(editedValue);
            cell->setFont(font);
            cell->setToolTip(editedValue ? tr("Was %1").arg(display(i, row.original[i])) : QString());
        }
        table->item(r, FrequencyColumn)->setText(p[Mode] == PulseTrain ?
            QString::number(reciprocal(grid.snap(Period, p[Period])), 'g', 7) : "—");
    }
    if (focus < 0) focus = current;
    if (focus >= 0) {
        const auto& row = rows[focus];
        const bool pending = selected && patch.fields.any();
        const auto pulse = pending ? merge(row.original, patch, grid) : row.original;
        preview->showPulse(pulse, grid);
        caption->setText((pending ? tr("Preview  ·  ") : tr("Current  ·  ")) + row.name +
                         tr("    |    Sample %1 µs    ·    Step %2 µA").arg(grid.tickUs, 0, 'g', 6).arg(grid.stepUa));
    }
    selection->setText(tr("%1 of %2 channels").arg(selected).arg(table->rowCount()));
    save->setEnabled(patch.fields.any());
    apply->setEnabled(error.isEmpty() && changed > 0 && available(state));
    apply->setText(tr("Apply to %1").arg(changed));
    if (!error.isEmpty()) status->setText(error);
    else if (!selected) status->setText(tr("Select one or more channels."));
    else if (patch.fields.none()) status->setText(tr("Edit a value or check a field. Stimulation enable and triggers stay unchanged."));
    else if (!changed) status->setText(tr("Selected channels already match these values."));
    else if (unbalanced) status->setText(tr("Net charge is nonzero on %1 changed channels. Review the phase settings.").arg(unbalanced));
    else status->setText(tr("Bold values show changes after rounding. Hover to see the original values."));
}

void StimMatrixDialog::reject()
{
    if (!busy) QDialog::reject();
}

void StimMatrixDialog::commit()
{
    if (busy || !available(state)) return;
    const auto patch = draft();
    if (patch.fields.none()) return;
    // Plan the entire selection first. A timing conflict on the last row
    // must not leave earlier rows partly updated.
    std::vector<std::pair<int, Pulse>> changes;
    for (int r = 0; r < table->rowCount(); ++r) {
        if (!table->item(r, EnabledColumn)->isSelected()) continue;
        const Row& row = rows[r];
        const Pulse next = merge(row.original, patch, grid);
        if (!problem(row, next).isEmpty()) {
            refresh();
            return;
        }
        if (next != row.original) changes.emplace_back(r, next);
    }
    if (changes.empty()) return;
    busy = true;
    setEnabled(false);
    int doneCount = 0;
    for (const auto& change : changes) {
        // RHX may process events during an upload. Never retain pointers
        // across channels or overwrite a concurrent TCP edit.
        Row& row = rows[change.first];
        const Pulse& next = change.second;
        if (!available(state) || !problem(row, next).isEmpty()) break;
        auto c = channel(row);
        StimEdit::write(*c->stimParameters, next, patch.fields);
        if (StimEdit::read(*c->stimParameters) != next || !c->stimParameters->validate().isEmpty()) {
            StimEdit::write(*c->stimParameters, row.original, patch.fields);
            break;
        }
        row.original = next;
        state->stimParamsHaveChanged = true;
        upload(c);
        ++doneCount;
    }
    state->forceUpdate();
    setEnabled(true);
    busy = false;
    if (doneCount != int(changes.size())) {
        QMessageBox::warning(this, tr("Batch interrupted"),
            tr("Updated %1 of %2 channels before the session or channel settings changed. Reopen the matrix to review.")
                .arg(doneCount).arg(changes.size()));
        reject();
        return;
    }
    loadRow(false);
    status->setText(tr("Updated %1 channels. Trigger and enable settings were preserved.").arg(doneCount));
}

void StimMatrixDialog::saveTemplate()
{
    const auto patch = draft();
    if (patch.fields.none()) return;
    QFileDialog dialog(this, tr("Save waveform template"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setNameFilter(tr("Waveform template (*.json)"));
    dialog.setDefaultSuffix("json");
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) return;
    const auto name = dialog.selectedFiles().first();
    const auto data = encode(patch);
    QSaveFile file(name);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        QMessageBox::warning(this, tr("Cannot save template"), file.errorString());
}

void StimMatrixDialog::openTemplate()
{
    const auto name = QFileDialog::getOpenFileName(this, tr("Load waveform template"), {}, tr("Waveform template (*.json)"));
    if (name.isEmpty()) return;
    QFile file(name);
    Patch patch;
    if (!file.open(QIODevice::ReadOnly) || file.size() > 65536 || !decode(file.readAll(), grid, patch)) {
        QMessageBox::warning(this, tr("Cannot load template"),
            tr("Use a valid RHX waveform template within this session's current and timing ranges."));
        return;
    }
    const auto existing = draft();
    for (int i = 0; i < FieldCount; ++i)
        if (!patch.fields[i]) patch.values[i] = existing.values[i];
    setDraft(patch);
}
