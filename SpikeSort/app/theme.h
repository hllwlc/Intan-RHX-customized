// 深色主题：底色、文字、强调色与 RHX 主窗口的 GUI/rhxtheme.h 同一套（本目录要能独立编译，所以这里另存一份）。
#ifndef APP_THEME_H
#define APP_THEME_H

#include <algorithm>
#include <cmath>
#include <QColor>
#include <QFont>
#include <QString>
#include <QWidget>

namespace app::theme {

inline const QString BG_DARK = "#0b1622";       // 窗口底
inline const QString BG_CARD = "#0f1d2b";       // 卡片底
inline const QString BG_PLOT = "#081421";       // 图底
inline const QString BORDER_COLOR = "#24394d";
inline const QString GRID = "#1b3042";
inline const QString PLOT_FG = "#c9d9e8";
inline const QString PLOT_MUTED = "#90a9be";
inline const QString PLOT_BORDER = "#2a3e52";
inline const QString TEXT_PRIMARY = "#dce8f4";
inline const QString TEXT_MUTED = "#90a9be";
inline const QString ACCENT_PRIMARY = "#65f4da";
inline const QString ACCENT_AMBER = "#ffb65e";
inline const QString ACCENT_DANGER = "#ff857b";
inline const QString ACCENT_RECORD = "#ff5d6c";

inline QFont font(int px, bool bold = false) {
    QFont f;
    f.setFamilies({"PingFang SC", "Microsoft YaHei UI", "Microsoft YaHei", "Noto Sans CJK SC"});
    f.setPixelSize(px);
    f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    return f;
}
// 数字用等宽数字字体，跳动时不左右晃。
inline QFont num_font(int px, bool bold = true) {
    QFont f;
    f.setFamilies({"DIN Alternate", "Bahnschrift", "SF Mono", "Consolas", "DejaVu Sans Mono"});
    f.setPixelSize(px);
    f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    return f;
}

// 单元配色：红绿色弱也能两两分开（与 Python 版 PR #24 同一套；Machado 模拟下最小色差 22.7）。
// 始终配合编号和形状（plots.h 的 draw_unit_marker）使用，不只靠颜色。
inline QColor unit_color(int uid) {
    static const char* palette[] = {"#E8B000", "#30D9FF", "#775CF9", "#D4FC9F",
                                    "#688000", "#8070A0", "#68A0F8", "#A0D0A0"};
    if (uid <= 0) return QColor("#7a8a99");  // 0 = 未归入任何单元
    return QColor(palette[(uid - 1) % 8]);
}

// 由低到高：深蓝 → 青 → 黄 → 近白，明度单调上升，灰度下也分得清高低；不用红绿对比。
inline QColor heat_color(float t) {
    static const float stops[][4] = {
        {0.00f, 16, 38, 58},    {0.20f, 20, 82, 112},   {0.45f, 34, 158, 170},
        {0.70f, 150, 214, 140}, {0.88f, 255, 226, 122}, {1.00f, 255, 250, 228},
    };
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    int i = 0;
    while (i < 4 && t > stops[i + 1][0]) ++i;
    const float f = (t - stops[i][0]) / (stops[i + 1][0] - stops[i][0]);
    auto mix = [&](int c) { return static_cast<int>(stops[i][c] + f * (stops[i + 1][c] - stops[i][c])); };
    return QColor(mix(1), mix(2), mix(3));
}

// 双向色：−1 蓝、0 底色、+1 黄；红绿色弱也分得开。
inline QColor diverging_color(float t) {
    static const int low[][3] = {{16, 38, 58}, {44, 112, 214}, {176, 214, 255}}, high[][3] = {{16, 38, 58}, {196, 124, 28}, {255, 222, 140}};
    const auto& s = t < 0 ? low : high;
    const float q = 2.0f * std::min(1.0f, t < 0 ? -t : t);
    const int i = q < 1.0f ? 0 : 1;
    const float f = q - i;
    auto mix = [&](int c) { return static_cast<int>(s[i][c] + f * (s[i + 1][c] - s[i][c])); };
    return QColor(mix(0), mix(1), mix(2));
}

// 写在色块上的字：按相对亮度选深字或浅字，两种都保证看得清。
inline QColor ink_on(const QColor& bg) {
    auto lin = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    const double y = 0.2126 * lin(bg.redF()) + 0.7152 * lin(bg.greenF()) + 0.0722 * lin(bg.blueF());
    return y > 0.18 ? QColor("#081421") : QColor("#eaf4fd");
}

inline QString stylesheet() {
    return QStringLiteral(R"(
QMainWindow, QDialog, QMessageBox, QFileDialog { background-color: #0b1622; }
QWidget {
    color: #dce8f4;
    font-family: "PingFang SC", "Microsoft YaHei UI", "Microsoft YaHei", "Noto Sans CJK SC", sans-serif;
    font-size: 12px;
}
QLabel { background: transparent; }
QLabel#MutedLabel { color: #90a9be; }
QFrame#ControlBar { background-color: #0f1d2b; border: 1px solid #24394d; border-radius: 6px; }
QWidget#NavRail { background-color: #0a131e; border-right: 1px solid #1d3042; }
QWidget#TopBar { background-color: #0a131e; border-bottom: 1px solid #1d3042; }
QCheckBox { spacing: 6px; }
QCheckBox::indicator { width: 13px; height: 13px; background: #0c1927; border: 1px solid #5d7a92; border-radius: 3px; }
QCheckBox::indicator:hover { border-color: #65f4da; }
QCheckBox::indicator:checked { background: #65f4da; border-color: #65f4da; image: url(:/images/theme-check.png); }
QPushButton, QToolButton {
    background-color: #16283a; color: #dce8f4;
    border: 1px solid #344b60; border-radius: 5px; padding: 4px 12px; min-height: 20px;
}
QWidget#TopBar QPushButton, QWidget#TopBar QToolButton { padding: 4px 9px; }
QToolButton#Segment { padding: 2px 9px; min-height: 18px; border-radius: 3px; }
QToolButton#Shut { padding: 0px 7px; min-height: 16px; border: none; background: transparent; font-size: 15px; }
QToolButton#Shut:hover { background-color: #24485a; }
QWidget#TopBar QToolButton#Arrow { padding: 4px 2px; }
QPushButton:hover, QToolButton:hover { background-color: #1b3547; border-color: #51838b; }
QPushButton:pressed, QToolButton:pressed { background-color: #215965; }
QPushButton:checked, QToolButton:checked { background-color: #174a50; border-color: #65f4da; color: #b8fff2; }
QPushButton:focus, QToolButton:focus { border-color: #51bdae; }
QPushButton:disabled, QToolButton:disabled { color: #6f879c; background-color: #111f2c; border-color: #22364a; }
QPushButton#PrimaryButton { background-color: #174a50; border-color: #65f4da; color: #d8fff8; font-weight: 600; }
QPushButton#PrimaryButton:hover { background-color: #1e5f64; }
QPushButton#RecordButton { border-color: #a34855; color: #ffc4ca; }
QPushButton#RecordButton:hover { background-color: #43232d; }
QPushButton#RecordButton:disabled { border-color: #22364a; color: #6f879c; }
QLineEdit, QDoubleSpinBox, QSpinBox, QComboBox {
    background-color: #0c1927; color: #dce8f4; selection-background-color: #215965;
    border: 1px solid #344b60; border-radius: 5px; padding: 3px 8px; min-height: 20px;
}
QLineEdit:hover, QDoubleSpinBox:hover, QSpinBox:hover, QComboBox:hover { border-color: #51838b; }
QLineEdit:focus, QDoubleSpinBox:focus, QSpinBox:focus, QComboBox:focus { border-color: #65f4da; }
QLineEdit:disabled, QDoubleSpinBox:disabled, QSpinBox:disabled, QComboBox:disabled { color: #6f879c; border-color: #22364a; }
QComboBox { padding-right: 20px; }
QComboBox::drop-down { width: 18px; border: none; }
QComboBox::down-arrow { image: url(:/images/theme-chevron.png); width: 11px; height: 11px; }
QComboBox QAbstractItemView {
    background-color: #122332; color: #dce8f4; border: 1px solid #3b556d;
    selection-background-color: #215965; selection-color: #edffff; outline: none;
}
QScrollArea { border: none; background: transparent; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; border: none; }
QScrollBar::handle:vertical { background: #2f4a61; min-height: 32px; border-radius: 4px; margin: 1px; }
QScrollBar::handle:vertical:hover { background: #51838b; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; border: none; }
QScrollBar::handle:horizontal { background: #2f4a61; min-width: 32px; border-radius: 4px; margin: 1px; }
QScrollBar::handle:horizontal:hover { background: #51838b; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; background: transparent; border: none; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QStatusBar { background-color: #0a131e; color: #adc5da; border-top: 1px solid #1d3042; }
QStatusBar::item { border: none; }
QStatusBar QLabel { padding: 0 8px; color: #adc5da; }
QSplitter::handle { background-color: #1d3042; }
QToolTip { color: #dff2ff; background-color: #142738; border: 1px solid #48677d; padding: 4px 6px; }
)");
}

}  // namespace app::theme

#endif  // APP_THEME_H
