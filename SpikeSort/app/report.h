// 一键小结：把当前（或冻结时刻）的统计、单元表和几张图写成一个自带图片的 HTML 文件，双击就能看。
#ifndef APP_REPORT_H
#define APP_REPORT_H

#include <QImage>
#include <QString>
#include <QStringList>
#include <utility>
#include <vector>

#include "state_store.h"

namespace app {

struct ReportInput {
    QString title;
    QString source;                                    // 实时设备 / 演示数据 / 文件回放
    std::vector<std::pair<QString, QString>> settings; // 名称、取值
    std::vector<std::pair<QString, QImage>> pictures;  // 图注、图
};

// 返回完整 HTML；纯文本拼装，可在后台线程调用。
QString build_report(const StateStore& state, const ReportInput& in, const QString& when);

}  // namespace app

#endif  // APP_REPORT_H
