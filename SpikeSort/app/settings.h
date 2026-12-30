// 本模块记住的设置都走这里。环境变量 SPIKESORT_SETTINGS 指到一个 .ini 文件时改用它（自动测试用，不碰本机偏好）。
#ifndef APP_SETTINGS_H
#define APP_SETTINGS_H

#include <QSettings>

namespace app {

inline QSettings settings() {
    if (qEnvironmentVariableIsSet("SPIKESORT_SETTINGS"))
        return QSettings(qEnvironmentVariable("SPIKESORT_SETTINGS"), QSettings::IniFormat);
    return QSettings(QStringLiteral("IntanRHX"), QStringLiteral("SpikeSort"));
}

}  // namespace app

#endif  // APP_SETTINGS_H
