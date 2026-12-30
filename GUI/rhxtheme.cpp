#include "GUI/rhxtheme.h"
#include <QApplication>
#include <QFile>
#include <QPalette>
#include <QWidget>

void RhxTheme::apply(QApplication &app)
{
    QPalette palette = app.palette();
    palette.setColor(QPalette::Window, QColor(Window));
    palette.setColor(QPalette::WindowText, QColor(Text));
    palette.setColor(QPalette::Text, QColor(Text));
    palette.setColor(QPalette::ButtonText, QColor(Text));
    palette.setColor(QPalette::Base, QColor(Input));
    palette.setColor(QPalette::AlternateBase, QColor(Control));
    palette.setColor(QPalette::Button, QColor(Control));
    palette.setColor(QPalette::Light, QColor("#49627a"));
    palette.setColor(QPalette::Midlight, QColor("#384f64"));
    palette.setColor(QPalette::Mid, QColor(Border));
    palette.setColor(QPalette::Dark, QColor("#0a1520"));
    palette.setColor(QPalette::Shadow, QColor("#060f18"));
    palette.setColor(QPalette::Highlight, QColor("#215965"));
    palette.setColor(QPalette::HighlightedText, QColor("#edffff"));
    palette.setColor(QPalette::Link, QColor(Blue));
    palette.setColor(QPalette::LinkVisited, QColor(Purple));
    palette.setColor(QPalette::ToolTipBase, QColor(Control));
    palette.setColor(QPalette::ToolTipText, QColor(Text));
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        palette.setColor(QPalette::Disabled, role, QColor("#738ba1"));
    }
    app.setPalette(palette);
}

// Keep widget styling scoped to each window and its children.
void RhxTheme::applyToWindow(QWidget &window)
{
    QFile sheet(QStringLiteral(":/GUI/rhxtheme.qss"));
    if (sheet.open(QIODevice::ReadOnly)) {
        window.setStyleSheet(QString::fromUtf8(sheet.readAll()));
    }
}
