// Shared presentation colors for RHX and the embedded Spike Sort window.
#ifndef RHXTHEME_H
#define RHXTHEME_H

class QApplication;
class QWidget;

namespace RhxTheme {
inline constexpr char Window[] = "#111d2a";
inline constexpr char Plot[] = "#081421";
inline constexpr char Border[] = "#2a3e52";
inline constexpr char Grid[] = "#1b3042";
inline constexpr char Text[] = "#dce8f4";
inline constexpr char Muted[] = "#90a9be";
inline constexpr char Accent[] = "#65f4da";
inline constexpr char Amber[] = "#ffb65e";
inline constexpr char Blue[] = "#73bafa";
inline constexpr char Purple[] = "#bc9bff";
inline constexpr char Control[] = "#192b3c";
inline constexpr char Input[] = "#0c1927";
inline constexpr char Danger[] = "#ff857b";

void apply(QApplication &app);
void applyToWindow(QWidget &window);
}

#endif // RHXTHEME_H
