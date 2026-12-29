// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "stimwaveform.h"
#include <QDialog>
#include <functional>
#include <vector>

class Channel;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QTableWidget;
class StimPulsePreview;

class StimMatrixDialog final : public QDialog
{
public:
    static bool available(SystemState* state);
    StimMatrixDialog(SystemState* state, std::function<void(Channel*)> upload, QWidget* parent = nullptr);
    void reject() override;

private:
    struct Row {
        QString name;
        StimEdit::Pulse original;
        bool enabled;
        QString trigger;
    };
    struct Editor {
        QCheckBox* use = nullptr;
        QComboBox* combo = nullptr;
        QDoubleSpinBox* number = nullptr;
    };

    SystemState* state;
    std::function<void(Channel*)> upload;
    StimEdit::Grid grid;
    std::vector<Row> rows;
    std::array<Editor, StimEdit::FieldCount> editors;
    QTableWidget* table;
    QLabel *selection, *caption, *status;
    QPushButton *apply, *save;
    QDoubleSpinBox* frequency;
    StimPulsePreview* preview;
    bool updating = false;
    bool busy = false;

    QWidget* makeEditor();
    void fillTable();
    void loadRow(bool checkAll);
    void setDraft(const StimEdit::Patch& patch);
    StimEdit::Patch draft() const;
    void edited(int field);
    void syncFrequency();
    void refresh();
    void commit();
    void saveTemplate();
    void openTemplate();
    Channel* channel(const Row& row) const;
    QString problem(const Row& row, const StimEdit::Pulse& next) const;
};
