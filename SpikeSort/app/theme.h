// Spike Sort shares RHX's widget theme. These colors are also used by its custom plots.
#ifndef APP_THEME_H
#define APP_THEME_H

#include "GUI/rhxtheme.h"
#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QString>

namespace app::theme {

inline const QString BG_PLOT = RhxTheme::Plot;
inline const QString PLOT_FG = RhxTheme::Text;
inline const QString PLOT_MUTED = RhxTheme::Muted;
inline const QString PLOT_BORDER = RhxTheme::Border;
inline const QString ACCENT_PRIMARY = RhxTheme::Accent;

inline QFont axis_font(int pixels) {
    static const QFont base = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    QFont font = base;
    font.setFamilies({"Menlo", "Consolas", "DejaVu Sans Mono", base.family()});
    font.setPixelSize(pixels);
    return font;
}

inline QFont title_font(QFont font) {
    font.setPixelSize(13);
    font.setWeight(QFont::DemiBold);
    return font;
}

inline QString stat_style(bool highlight) {
    return QString("color:%1; font-family:Menlo,Consolas,'DejaVu Sans Mono',monospace;"
                   "font-size:18px; font-weight:500; border: none; border-bottom:1px solid %2; padding:0 0 6px 0;")
        .arg(highlight ? ACCENT_PRIMARY : PLOT_FG, PLOT_BORDER);
}

inline QColor unit_color(int uid) {
    // Unit 0 remains neutral for unclassified events. All views share the same IDs.
    static const char* const palette[] = {
        RhxTheme::Muted, RhxTheme::Accent, RhxTheme::Amber, RhxTheme::Purple, RhxTheme::Blue,
        "#ff8fa8", "#c0df76", "#f48b62", "#71d3ff",
    };
    if (uid < 0) uid = 0;
    return QColor(QString(palette[uid % 9]));
}

}  // namespace app::theme

#endif  // APP_THEME_H
