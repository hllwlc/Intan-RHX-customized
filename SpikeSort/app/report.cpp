#include "report.h"

#include <QBuffer>
#include <algorithm>

#include "hud.h"

namespace app {

namespace {
QString cell(const QString& t) { return QStringLiteral("<td>%1</td>").arg(t.toHtmlEscaped()); }
QString num(double v, int d) { return QStringLiteral("<td class=n>%1</td>").arg(QString::number(v, 'f', d)); }
}  // namespace

QString build_report(const StateStore& state, const ReportInput& in, const QString& when) {
    const GlobalStats g = state.compute_stats();
    const auto names = state.channel_names();
    QString h = QStringLiteral(R"(<!doctype html><html lang="zh"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>%1</title><style>
body{margin:0;background:#f4f7fa;color:#17242f;font:14px/1.6 "PingFang SC","Microsoft YaHei",sans-serif}
main{max-width:1080px;margin:0 auto;padding:28px 20px}h1{font-size:22px;margin:0 0 2px}h2{font-size:16px;margin:28px 0 8px}
.sub{color:#5a6c7c}.k{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px;margin:18px 0}
.k div{background:#fff;border:1px solid #d9e2ea;border-radius:6px;padding:10px 12px}.k b{display:block;font-size:22px}
.k span{color:#5a6c7c;font-size:12px}table{border-collapse:collapse;width:100%;background:#fff;font-size:13px}
th,td{border-bottom:1px solid #e3eaf0;padding:5px 8px;text-align:left}th{background:#eaf0f5}.n{text-align:right;font-variant-numeric:tabular-nums}
img{max-width:100%;border:1px solid #d9e2ea;border-radius:6px}figure{margin:14px 0}figcaption{color:#5a6c7c;font-size:12px;margin-top:4px}
.w{overflow-x:auto}</style><main>)").arg(in.title.toHtmlEscaped());
    h += QStringLiteral("<h1>%1</h1><div class=sub>%2 · 数据来源：%3 · 第 %4 段，已分选 %5 秒</div>")
             .arg(in.title.toHtmlEscaped(), when.toHtmlEscaped(), in.source.toHtmlEscaped()).arg(g.segment).arg(g.seconds, 0, 'f', 1);
    auto card = [&](const QString& v, const QString& l) { h += QStringLiteral("<div><b>%1</b><span>%2</span></div>").arg(v, l); };
    h += "<div class=k>";
    card(QStringLiteral("%1 / %2").arg(g.valid_channels).arg(g.total_channels), QStringLiteral("好道 / 全部通道"));
    card(QString::number(g.abnormal_channels), QStringLiteral("坏道"));
    card(QStringLiteral("%1 / %2 / %3").arg(g.units_good).arg(g.units_provisional).arg(g.units_total), QStringLiteral("单元：合格 / 暂定 / 全部"));
    card(hud::compact(static_cast<double>(g.good_spikes)), QStringLiteral("好道放电总数"));
    card(QStringLiteral("%1 Hz").arg(g.good_rate_hz, 0, 'f', 2), QStringLiteral("好道平均发放率"));
    card(QStringLiteral("%1 µV").arg(g.global_noise, 0, 'f', 1), QStringLiteral("噪声 σ 中位数"));
    h += "</div>";
    h += QStringLiteral("<h2>设置</h2><div class=w><table>");
    for (const auto& s : in.settings) h += "<tr>" + cell(s.first) + cell(s.second) + "</tr>";
    h += "</table></div>";
    for (const auto& pic : in.pictures) {
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        pic.second.save(&buf, "PNG");
        h += QStringLiteral("<figure><img alt=\"%1\" src=\"data:image/png;base64,").arg(pic.first.toHtmlEscaped()) + QString::fromLatin1(png.toBase64()) +
             QStringLiteral("\"><figcaption>%1</figcaption></figure>").arg(pic.first.toHtmlEscaped());
    }
    struct Row { QString ch; UnitSummary u; };
    std::vector<Row> rows;
    QStringList bad;
    for (int c = 0; c < static_cast<int>(names.size()); ++c) {
        const QString n = QString::fromStdString(names[c]);
        if (state.channel_bad(c)) { bad << n; continue; }
        for (const auto& u : state.unit_summaries(c)) if (u.uid > 0) rows.push_back({n, u});
    }
    auto rank = [](UnitGrade x) { return x == UnitGrade::Good ? 0 : x == UnitGrade::Provisional ? 1 : x == UnitGrade::Multi ? 2 : 3; };
    std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
        const int ra = rank(a.u.grade), rb = rank(b.u.grade);
        return ra != rb ? ra < rb : a.u.snr > b.u.snr;
    });
    const size_t keep = std::min<size_t>(rows.size(), 200);
    h += QStringLiteral("<h2>单元（%1）</h2><p class=sub>单元是软件按波形分出的组，不等于神经元个数。平均发放率从该单元首次出现算起。</p>")
             .arg(rows.size() > keep ? QStringLiteral("共 %1 个，列出前 %2 个").arg(rows.size()).arg(keep) : QStringLiteral("共 %1 个").arg(rows.size()));
    h += QStringLiteral("<div class=w><table><tr><th>通道<th>单元<th>评定<th class=n>放电数<th class=n>平均发放 Hz<th class=n>平均波谷 µV<th class=n>信噪比<th class=n>&lt;2 ms 间隔</tr>");
    for (size_t i = 0; i < keep; ++i) {
        const auto& u = rows[i].u;
        h += "<tr>" + cell(rows[i].ch) + cell(QStringLiteral("U%1").arg(u.uid)) + cell(QString::fromUtf8(grade_text(u.grade))) + num(static_cast<double>(u.count), 0) +
             num(u.rate_hz, 2) + num(u.peak_uv, 1) + num(u.snr, 1) + QStringLiteral("<td class=n>%1 / %2</td></tr>").arg(u.isi_short).arg(u.isi_pairs);
    }
    h += "</table></div>";
    h += QStringLiteral("<h2>坏道</h2><p>%1</p>").arg(bad.isEmpty() ? QStringLiteral("没有发现") : bad.join(QStringLiteral("、")).toHtmlEscaped());
    h += QStringLiteral("<p class=sub>由 Spike Sort 自动生成，只汇总屏幕上的在线统计，不能代替离线分选。</p></main></html>");
    return h;
}

}  // namespace app
