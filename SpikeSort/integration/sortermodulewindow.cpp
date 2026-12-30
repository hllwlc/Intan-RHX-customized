#include "sortermodulewindow.h"

#include <QThreadPool>
#include <QApplication>
#include <QAbstractItemView>
#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCompleter>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStringListModel>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

#include "channel.h"
#include "fifo_block_source.h"
#include "hud.h"
#include "live_raster.h"
#include "map_panel.h"
#include "multi_channel_panel.h"
#include "array_scene.h"
#include "overview_panel.h"
#include "raster_panel.h"
#include "report.h"
#include "response_panel.h"
#include "row_view_panel.h"
#include "settings.h"
#include "signalsources.h"
#include "single_channel_panel.h"
#include "sorterdatathread.h"
#include "spectrum_panel.h"
#include "systemstate.h"
#include "theme.h"
#include "unit_panel.h"

namespace spikesort {

namespace {
const char* kDefaultTitle = "高通量神经放电实时监测";

// Windows 的 fopen 不认中文路径，要走宽字符版本。
std::FILE* open_for_write(const QString& path) {
#ifdef _WIN32
    return _wfopen(reinterpret_cast<const wchar_t*>(path.utf16()), L"wb");
#else
    return std::fopen(QFile::encodeName(path).constData(), "wb");
#endif
}

void show_without_blocking(QDialog* dialog) {
    dialog->setWindowModality(Qt::NonModal);
    dialog->show();
    dialog->raise();
}

QFrame* vsep(QWidget* parent) {
    auto* s = new QFrame(parent);
    s->setFixedWidth(1);
    s->setStyleSheet(QString("background:%1;").arg(app::theme::BORDER_COLOR));
    return s;
}
}  // namespace

SorterModuleWindow::SorterModuleWindow(std::shared_ptr<app::StateStore> state,
                                       SorterDataThread* thread, SystemState* rhx, QWidget* parent)
    : QMainWindow(parent), state_(std::move(state)), thread_(thread), rhx_(rhx) {
    setStyleSheet(app::theme::stylesheet());
    setupUi();
    loadSettings();
    resize(1440, 900);
    setMinimumSize(1270, 640);  // 1080p 笔记本开 150% 缩放、扣掉标题栏和任务栏后剩 1280×640
    selectChannel(0);

    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &SorterModuleWindow::onTick);
    timer_->setInterval(40);  // startSorting 时启动，关窗后停
    fps_timer_.start();
}

SorterModuleWindow::~SorterModuleWindow() {
    stopSorting();
}

// ---------------- 界面搭建 ----------------

QWidget* SorterModuleWindow::buildTopBar() {
    auto* bar = new QWidget(this);
    bar->setObjectName("TopBar");
    bar->setAttribute(Qt::WA_StyledBackground);
    bar->setFixedHeight(58);
    auto* h = new QHBoxLayout(bar);
    h->setContentsMargins(14, 7, 12, 7);
    h->setSpacing(8);

    auto* brand = new QVBoxLayout();
    brand->setSpacing(1);
    title_label_ = new QLabel(QString::fromUtf8(kDefaultTitle), bar);
    title_label_->setStyleSheet("font-size:16px; font-weight:600; color:#f2f8fd;");
    source_label_ = new QLabel(bar);
    brand->addWidget(title_label_);
    brand->addWidget(source_label_);
    h->addLayout(brand);
    h->addSpacing(6);

    lamp_ = new app::StatusLamp(bar);
    h->addWidget(lamp_);
    run_btn_ = new QPushButton(QStringLiteral("开始采集"), bar);
    run_btn_->setObjectName("PrimaryButton");
    run_btn_->setToolTip(QStringLiteral("和 RHX 主窗口的 Run / Stop 是同一件事"));
    connect(run_btn_, &QPushButton::clicked, this, [this] { control(rhx_->running ? "stopControllerSlot" : "runControllerSlot"); });
    rec_btn_ = new QPushButton(QStringLiteral("录音"), bar);
    rec_btn_->setObjectName("RecordButton");
    rec_btn_->setToolTip(QStringLiteral("和 RHX 主窗口的 Record 是同一件事：开始采集并一直写盘，直到停止"));
    connect(rec_btn_, &QPushButton::clicked, this, [this] {
        if (rhx_->filename->isValid()) { control("recordControllerSlot"); return; }
        control("selectBaseFilenameSlot");  // 还没选文件名：先弹 RHX 的选择框，选好再点一次
        say(QStringLiteral("先选好存盘位置和文件名，再点一次「录音」"), false, 0, Topic::PickFile);
    });
    record_btn_ = new QPushButton(QStringLiteral("放电自动录"), bar);
    record_btn_->setToolTip(QStringLiteral("平时只看不录，检测到放电就自动开录，连触发前几秒一起存。条件在「设置」里改"));
    connect(record_btn_, &QPushButton::clicked, this, &SorterModuleWindow::onAutoRecord);
    h->addWidget(run_btn_);
    h->addWidget(rec_btn_);
    h->addWidget(record_btn_);
    h->addStretch(1);

    auto tool = [&](const QString& text, const QString& tip, bool check) {
        auto* b = new QToolButton(bar);
        b->setText(text);
        b->setToolTip(tip);
        b->setCheckable(check);
        h->addWidget(b);
        return b;
    };
    auto* prev = tool(QStringLiteral("‹"), QStringLiteral("上一个通道（←）"), false);
    search_ = new QLineEdit(bar);
    search_->setFixedWidth(104);
    search_->setPlaceholderText(QStringLiteral("找通道"));
    search_->setToolTip(QStringLiteral("输入通道名后回车，例如 A-017 或 a17（快捷键 Ctrl+F）"));
    names_model_ = new QStringListModel(this);
    completer_ = new QCompleter(names_model_, this);
    completer_->setCaseSensitivity(Qt::CaseInsensitive);
    completer_->setFilterMode(Qt::MatchContains);
    completer_->popup()->setStyleSheet(app::theme::stylesheet() + "QAbstractItemView{background:#122332;border:1px solid #3b556d;}");
    search_->setCompleter(completer_);
    connect(search_, &QLineEdit::returnPressed, this, [this] { findChannel(search_->text()); });
    connect(completer_, QOverload<const QString&>::of(&QCompleter::activated), this, [this](const QString& t) { findChannel(t); });
    h->addWidget(search_);
    auto* next = tool(QStringLiteral("›"), QStringLiteral("下一个通道（→）"), false);
    for (auto* b : {prev, next}) { b->setObjectName("Arrow"); b->setFixedWidth(30); }
    connect(prev, &QToolButton::clicked, this, [this] { stepChannel(-1); });
    connect(next, &QToolButton::clicked, this, [this] { stepChannel(1); });
    star_btn_ = tool(QStringLiteral("☆"), QStringLiteral("关注这个通道（S）。关注的通道可在「逐通道」页一起看"), true);
    connect(star_btn_, &QToolButton::clicked, this, &SorterModuleWindow::toggleStar);
    listen_btn_ = tool(QStringLiteral("监听"), QStringLiteral("用扬声器听当前通道的放电声。会在 RHX 主窗口里同时选中这个通道"), true);
    connect(listen_btn_, &QToolButton::toggled, this, [this] { applyMonitor(); });
    h->addWidget(vsep(bar));
    freeze_btn_ = tool(QStringLiteral("冻结画面"), QStringLiteral("所有页面停在同一刻，可以慢慢翻看（空格）。后台照常采集、分选和录音"), true);
    connect(freeze_btn_, &QToolButton::toggled, this, &SorterModuleWindow::setFrozen);
    auto* shot = tool(QStringLiteral("截图"), QStringLiteral("把当前画面存成图片"), false);
    connect(shot, &QToolButton::clicked, this, &SorterModuleWindow::saveScreenshot);
    auto* report = tool(QStringLiteral("小结"), QStringLiteral("把当前统计、单元表和图存成一个网页文件"), false);
    connect(report, &QToolButton::clicked, this, &SorterModuleWindow::saveReport);
    settings_btn_ = tool(QStringLiteral("设置"), QStringLiteral("阈值、分选算法、放电自动录的条件"), true);
    connect(settings_btn_, &QToolButton::toggled, this, [this](bool on) { settings_->setVisible(on); saveSettings(); });
    demo_btn_ = tool(QStringLiteral("全屏"), QStringLiteral("全屏展示（F11），Esc 退出"), true);
    connect(demo_btn_, &QToolButton::toggled, this, &SorterModuleWindow::setDemo);
    return bar;
}

QWidget* SorterModuleWindow::buildSettings() {
    auto* box = new QFrame(this);
    box->setObjectName("ControlBar");
    auto* v = new QVBoxLayout(box);
    v->setContentsMargins(12, 8, 12, 8);
    v->setSpacing(8);

    auto* a = new QHBoxLayout();
    a->setSpacing(8);
    a->addWidget(new QLabel(QStringLiteral("检出阈值"), box));
    threshold_mode_combo_ = new QComboBox(box);
    threshold_mode_combo_->addItem(QStringLiteral("噪声倍数"), 0);
    threshold_mode_combo_->addItem(QStringLiteral("固定值"), 1);
    a->addWidget(threshold_mode_combo_);
    multiplier_spin_ = new QDoubleSpinBox(box);
    multiplier_spin_->setRange(0.5, 10.0);
    multiplier_spin_->setSingleStep(0.5);
    multiplier_spin_->setDecimals(1);
    multiplier_spin_->setValue(4.5);
    multiplier_spin_->setSuffix(QStringLiteral(" ×σ"));
    multiplier_spin_->setToolTip(QStringLiteral("阈值 = −倍数 × 该通道噪声 σ，约每秒重估一次。改完立即生效"));
    a->addWidget(multiplier_spin_);
    threshold_spin_ = new QDoubleSpinBox(box);
    threshold_spin_->setRange(-1000.0, -5.0);
    threshold_spin_->setSingleStep(5.0);
    threshold_spin_->setDecimals(1);
    threshold_spin_->setValue(-50.0);
    threshold_spin_->setSuffix(QStringLiteral(" µV"));
    a->addWidget(threshold_spin_);
    // 手输时等回车或离开输入框再生效，点箭头立即生效；不会出现框里改了、实际没用上的情况。
    multiplier_spin_->setKeyboardTracking(false);
    threshold_spin_->setKeyboardTracking(false);
    connect(threshold_mode_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SorterModuleWindow::onThresholdEdited);
    connect(multiplier_spin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &SorterModuleWindow::onThresholdEdited);
    connect(threshold_spin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &SorterModuleWindow::onThresholdEdited);
    artifact_reject_check_ = new QCheckBox(QStringLiteral("剔除同步伪迹"), box);
    artifact_reject_check_->setToolTip(QStringLiteral("0.6 毫秒内超过一半通道同时过阈，判为电刺激或共模干扰，连同之后 3 毫秒内的余波整批剔除。做电刺激时请勾上"));
    connect(artifact_reject_check_, &QCheckBox::toggled, this, [this](bool on) {
        if (worker_) worker_->set_artifact_rejection(on);
        saveSettings();
    });
    a->addWidget(artifact_reject_check_);
    a->addWidget(vsep(box));
    a->addWidget(new QLabel(QStringLiteral("分选算法"), box));
    sorter_combo_ = new QComboBox(box);
    sorter_combo_->addItem(QStringLiteral("PCA + GMM"), QStringLiteral("pca_gmm"));
    sorter_combo_->addItem(QStringLiteral("PCA + K-means"), QStringLiteral("pca_kmeans"));
    sorter_combo_->addItem(QStringLiteral("PCA + Bayesian EM"), QStringLiteral("pca_bayes"));
    sorter_combo_->setToolTip(QStringLiteral("换算法不会中断采集；会开新的一段重新计数，新旧单元编号不混在一起"));
    connect(sorter_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SorterModuleWindow::onSorterEdited);
    a->addWidget(sorter_combo_);
    max_clusters_label_ = new QLabel(QStringLiteral("最多分"), box);
    max_clusters_spin_ = new QSpinBox(box);
    max_clusters_spin_->setRange(1, 8);
    max_clusters_spin_->setValue(4);
    max_clusters_spin_->setSuffix(QStringLiteral(" 组"));
    max_clusters_spin_->setToolTip(QStringLiteral("每道最多分成几个单元，三种算法都按这个上限"));
    max_clusters_spin_->setKeyboardTracking(false);
    connect(max_clusters_spin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SorterModuleWindow::onSorterEdited);
    a->addWidget(max_clusters_label_);
    a->addWidget(max_clusters_spin_);
    a->addStretch(1);
    a->addWidget(new QLabel(QStringLiteral("显示名称"), box));
    name_edit_ = new QLineEdit(box);
    name_edit_->setFixedWidth(186);
    name_edit_->setPlaceholderText(QString::fromUtf8(kDefaultTitle));
    name_edit_->setToolTip(QStringLiteral("左上角和窗口标题显示的名字，留空用默认的"));
    connect(name_edit_, &QLineEdit::editingFinished, this, [this] { updateSettingControls(); saveSettings(); });
    a->addWidget(name_edit_);
    log_btn_ = new QPushButton(QStringLiteral("导出放电事件…"), box);
    log_btn_->setToolTip(QStringLiteral("从现在起把每次放电的时间、通道、单元写进 CSV；停止时另存一份单元汇总表"));
    connect(log_btn_, &QPushButton::clicked, this, &SorterModuleWindow::onLogToggled);
    a->addWidget(log_btn_);
    clear_btn_ = new QPushButton(QStringLiteral("清除数据"), box);
    clear_btn_->setToolTip(QStringLiteral("清掉本窗口的统计和分选模型，重新开始一段。不会删除任何录音文件"));
    connect(clear_btn_, &QPushButton::clicked, this, &SorterModuleWindow::onClear);
    a->addWidget(clear_btn_);
    v->addLayout(a);

    auto* b = new QHBoxLayout();
    b->setSpacing(6);
    auto spin = [&](int lo, int hi, int val, const QString& suffix) {
        auto* w = new QSpinBox(box);
        w->setRange(lo, hi);
        w->setValue(val);
        w->setSuffix(suffix);
        w->setKeyboardTracking(false);
        connect(w, QOverload<int>::of(&QSpinBox::valueChanged), this, [this] { updateBurstPreview(); saveSettings(); });
        return w;
    };
    b->addWidget(new QLabel(QStringLiteral("放电自动录：半秒内至少"), box));
    b->addWidget(trig_channels_ = spin(1, 1024, 3, QStringLiteral(" 道")));
    b->addWidget(new QLabel(QStringLiteral("各放电"), box));
    b->addWidget(trig_spikes_ = spin(1, 100, 3, QStringLiteral(" 次")));
    b->addWidget(new QLabel(QStringLiteral("就开录；连同触发前"), box));
    b->addWidget(pre_spin_ = spin(1, 30, 10, QStringLiteral(" 秒")));
    b->addWidget(new QLabel(QStringLiteral("一起存，停止放电"), box));
    b->addWidget(post_spin_ = spin(1, 9999, 10, QStringLiteral(" 秒")));
    b->addWidget(new QLabel(QStringLiteral("后收尾"), box));
    record_label_ = new QLabel(box);
    record_label_->setStyleSheet(QString("color:%1;").arg(app::theme::ACCENT_AMBER));
    b->addStretch(1);
    v->addLayout(b);
    v->addWidget(record_label_);
    return box;
}

QWidget* SorterModuleWindow::buildNav() {
    using Icon = app::NavButton::Icon;
    auto* rail = new QWidget(this);
    rail->setObjectName("NavRail");
    rail->setAttribute(Qt::WA_StyledBackground);
    rail->setFixedWidth(79);
    auto* v = new QVBoxLayout(rail);
    v->setContentsMargins(0, 8, 1, 8);
    v->setSpacing(2);
    nav_group_ = new QButtonGroup(this);
    const std::pair<Icon, QString> items[PageCount] = {
        {Icon::Overview, QStringLiteral("总览")}, {Icon::Grid, QStringLiteral("多通道")}, {Icon::Rows, QStringLiteral("逐通道")},
        {Icon::Single, QStringLiteral("单通道")}, {Icon::Raster, QStringLiteral("点阵")}, {Icon::Map, QStringLiteral("电极图")},
        {Icon::Units, QStringLiteral("单元分析")}, {Icon::Response, QStringLiteral("刺激响应")}, {Icon::Spectrum, QStringLiteral("频谱")},
    };
    for (int i = 0; i < PageCount; ++i) {
        auto* b = new app::NavButton(items[i].first, items[i].second, rail);
        b->setToolTip(QStringLiteral("%1（快捷键 %2）").arg(items[i].second).arg(i + 1));
        nav_group_->addButton(b, i);
        v->addWidget(b);
    }
    v->addStretch(1);
    connect(nav_group_, &QButtonGroup::idClicked, this, &SorterModuleWindow::showPage);
    return rail;
}

void SorterModuleWindow::setupUi() {
    auto* central = new QWidget(this);
    setCentralWidget(central);
    auto* outer = new QVBoxLayout(central);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    settings_ = buildSettings();
    outer->addWidget(buildTopBar());

    auto* body = new QHBoxLayout();
    body->setSpacing(0);
    nav_ = buildNav();
    body->addWidget(nav_);
    auto* column = new QVBoxLayout();
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    auto* pad = new QVBoxLayout();
    pad->setContentsMargins(10, 8, 10, 0);
    pad->setSpacing(6);
    notice_ = new QFrame(central);
    notice_->setObjectName("Notice");
    auto* nh = new QHBoxLayout(notice_);
    nh->setContentsMargins(12, 5, 12, 5);
    notice_text_ = new QLabel(notice_);
    notice_text_->setTextFormat(Qt::RichText);
    notice_text_->setWordWrap(true);
    connect(notice_text_, &QLabel::linkActivated, this, [](const QString& link) { QDesktopServices::openUrl(QUrl(link)); });
    nh->addWidget(notice_text_, 1);
    auto* shut = new QToolButton(notice_);
    shut->setText(QStringLiteral("×"));
    shut->setObjectName("Shut");
    shut->setToolTip(QStringLiteral("收起这条提示"));
    connect(shut, &QToolButton::clicked, notice_, &QWidget::hide);
    nh->addWidget(shut);
    notice_->hide();
    notice_timer_ = new QTimer(this);
    notice_timer_->setSingleShot(true);
    connect(notice_timer_, &QTimer::timeout, notice_, &QWidget::hide);
    pad->addWidget(settings_);
    column->addLayout(pad);

    pages_ = new QStackedWidget(central);
    overview_ = new app::OverviewPanel(state_, pages_);
    multi_ = new app::MultiChannelPanel(state_, pages_);
    row_view_ = new app::RowViewPanel(state_, pages_);
    single_ = new app::SingleChannelPanel(state_, pages_);
    raster_ = new app::RasterPanel(state_, pages_);
    map_ = new app::MapPanel(state_, pages_);
    unit_ = new app::UnitPanel(state_, pages_);
    response_ = new app::ResponsePanel(state_, pages_);
    spectrum_ = new app::SpectrumPanel(state_, pages_);
    connect(overview_, &app::OverviewPanel::thresholdDragged, this, &SorterModuleWindow::onThresholdDragged);
    connect(single_, &app::SingleChannelPanel::thresholdDragged, this, &SorterModuleWindow::onThresholdDragged);
    for (QWidget* w : std::initializer_list<QWidget*>{overview_, multi_, row_view_, single_, raster_, map_, unit_, response_, spectrum_})
        pages_->addWidget(w);
    column->addWidget(pages_, 1);
    body->addLayout(column, 1);
    outer->addLayout(body, 1);

    auto hook = [this](auto* panel) {
        using P = std::remove_pointer_t<decltype(panel)>;
        connect(panel, &P::channelSelected, this, &SorterModuleWindow::selectChannel);
        connect(panel, &P::channelActivated, this, &SorterModuleWindow::openChannel);
    };
    hook(overview_);
    hook(multi_);
    hook(row_view_);
    hook(raster_);
    hook(map_);
    hook(response_);
    connect(map_, &app::MapPanel::mapChanged, this, [this] { overview_->set_map(map_->channel_map()); });
    overview_->set_map(map_->channel_map());
    connect(response_, &app::ResponsePanel::triggerChanged, this, [this](int line, bool rising) { overview_->set_trigger(line, rising); });

    auto* sb = new QStatusBar(this);
    sb->setSizeGripEnabled(false);
    setStatusBar(sb);
    coverage_label_ = new QLabel(sb);
    sb->addWidget(coverage_label_, 1);
    config_label_ = new QLabel(sb);
    filter_label_ = new QLabel(sb);
    filter_label_->setToolTip(QStringLiteral("分选用的是 RHX 高频段数据，滤波在 RHX 主窗口的 BW 页设置。\n有 50 Hz 工频干扰时先在那里打开陷波"));
    latency_label_ = new QLabel(sb);
    dropped_label_ = new QLabel(sb);
    artifact_label_ = new QLabel(sb);
    fps_label_ = new QLabel(sb);
    for (auto* w : {config_label_, filter_label_, latency_label_, dropped_label_, artifact_label_, fps_label_}) sb->addPermanentWidget(w);

    buildShortcuts();
    showPage(Overview);
}

void SorterModuleWindow::buildShortcuts() {
    // F1–F8 是 RHX 的手动刺激键，这里一律不用；录音和清除不设快捷键，免得误触。
    auto key = [this](const QKeySequence& k, auto fn) { connect(new QShortcut(k, this), &QShortcut::activated, this, fn); };
    for (int i = 0; i < PageCount; ++i) key(QKeySequence(Qt::Key_1 + i), [this, i] { showPage(i); });
    key(QKeySequence(Qt::Key_Space), [this] { freeze_btn_->toggle(); });
    key(QKeySequence(Qt::Key_Left), [this] { stepChannel(-1); });
    key(QKeySequence(Qt::Key_Right), [this] { stepChannel(1); });
    key(QKeySequence(Qt::Key_S), [this] { toggleStar(); });
    key(QKeySequence::Close, [this] { close(); });
    key(QKeySequence::Find, [this] { search_->setFocus(); search_->selectAll(); });
    key(QKeySequence(Qt::Key_F11), [this] { demo_btn_->toggle(); });
    key(QKeySequence(Qt::Key_Escape), [this] {
        if (search_->hasFocus()) { search_->clearFocus(); search_->setText(QString::fromStdString(state_->channel_name(channel_))); }
        else if (demo_) demo_btn_->setChecked(false);
        else if (frozen_) freeze_btn_->setChecked(false);
    });
}

// ---------------- 启停 ----------------

void SorterModuleWindow::startSorting() {
    if (worker_ && worker_->running()) return;
    // 每个分选会话从空状态开始，避免重开窗时直接显示上次累积的结果，看起来像没有预热逐渐填充的过程。
    layout_version_ = thread_->layoutVersion();
    state_->set_channels(thread_->channelNames(), thread_->sampleRate());
    worker_ = std::make_unique<app::Worker>(state_, std::make_unique<FifoBlockSource>(thread_));
    applySettings();
    worker_->accept_layout(layout_version_);
    worker_->start();
    loadStars();
    readImpedance();
    selectChannel(std::clamp(channel_, 0, std::max(0, state_->num_channels() - 1)));
    timer_->start();
}

void SorterModuleWindow::stopSorting() {
    if (worker_ && worker_->log()->active()) onLogToggled();  // 收尾并写单元汇总表
    if (worker_) worker_->stop();
    timer_->stop();
}

void SorterModuleWindow::closeEvent(QCloseEvent* event) {
    if (waiting_ && !close_confirmed_) {
        // 只关窗口不停采集的话，RHX 会一直停在「等待触发」，所以两件事一起做。
        event->ignore();
        if (close_box_) { close_box_->raise(); return; }
        auto* box = new QMessageBox(QMessageBox::Question, QStringLiteral("正在等待放电"),
                                    QStringLiteral("关掉这个窗口会同时停止采集，不再自动录；已经录下的文件不受影响。确定关闭？"),
                                    QMessageBox::Yes | QMessageBox::No, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        connect(box, &QMessageBox::finished, this, [this](int answer) {
            if (answer != QMessageBox::Yes) return;
            resume_run_ = false;
            if (waiting_) control("stopControllerSlot");
            close_confirmed_ = true;
            close();
        });
        close_box_ = box;
        show_without_blocking(box);
        return;
    }
    close_confirmed_ = false;
    arm_when_stopped_ = false;  // 还没来得及进入等待的自动录一并取消
    for (auto* d : findChildren<QDialog*>()) d->close();  // 窗口关了，没处理完的对话框一并收掉
    listen_btn_->setChecked(false);
    freeze_btn_->setChecked(false);
    demo_btn_->setChecked(false);
    stopSorting();
    QMainWindow::closeEvent(event);
}

void SorterModuleWindow::control(const char* slot) {
    QMetaObject::invokeMethod(parentWidget(), slot, Qt::QueuedConnection);
}

// ---------------- 设置 ----------------

void SorterModuleWindow::applySettings() {
    if (!worker_) return;
    worker_->set_threshold(static_cast<float>(threshold_spin_->value()));
    worker_->set_auto_threshold(threshold_mode_combo_->currentIndex() == 0);
    worker_->set_threshold_multiplier(static_cast<float>(multiplier_spin_->value()));
    worker_->set_sorter(method_, max_clusters_spin_->value());
    worker_->set_artifact_rejection(artifact_reject_check_->isChecked());
    updateBurstPreview();
}

void SorterModuleWindow::loadSettings() {
    QSettings s = app::settings();
    const QSignalBlocker b1(threshold_mode_combo_), b2(multiplier_spin_), b3(threshold_spin_), b4(artifact_reject_check_),
        b5(sorter_combo_), b6(max_clusters_spin_), b7(trig_channels_), b8(trig_spikes_), b9(pre_spin_), b10(post_spin_), b11(settings_btn_);
    trig_channels_->setValue(s.value("trig_channels", 3).toInt());
    trig_spikes_->setValue(s.value("trig_spikes", 3).toInt());
    pre_spin_->setValue(s.value("trig_pre_s", 10).toInt());
    post_spin_->setValue(s.value("trig_post_s", 10).toInt());
    threshold_mode_combo_->setCurrentIndex(s.value("threshold_mode", 0).toInt());
    multiplier_spin_->setValue(s.value("multiplier", 4.5).toDouble());
    threshold_spin_->setValue(s.value("threshold", -50.0).toDouble());
    artifact_reject_check_->setChecked(s.value("artifact_reject", false).toBool());
    sorter_combo_->setCurrentIndex(s.value("sorter", 0).toInt());
    max_clusters_spin_->setValue(s.value("max_clusters", 4).toInt());
    name_edit_->setText(s.value("app_title").toString());
    const bool open = s.value("show_settings", false).toBool();
    settings_btn_->setChecked(open);
    settings_->setVisible(open);
    stars_ = s.value("stars").toStringList();
    method_ = static_cast<sorter::ClusterMethod>(std::max(0, sorter_combo_->currentIndex()));
    updateSettingControls();
}

void SorterModuleWindow::saveSettings() {
    QSettings s = app::settings();
    s.setValue("threshold_mode", threshold_mode_combo_->currentIndex());
    s.setValue("multiplier", multiplier_spin_->value());
    s.setValue("threshold", threshold_spin_->value());
    s.setValue("artifact_reject", artifact_reject_check_->isChecked());
    s.setValue("sorter", sorter_combo_->currentIndex());
    s.setValue("max_clusters", max_clusters_spin_->value());
    s.setValue("trig_channels", trig_channels_->value());
    s.setValue("trig_spikes", trig_spikes_->value());
    s.setValue("trig_pre_s", pre_spin_->value());
    s.setValue("trig_post_s", post_spin_->value());
    s.setValue("app_title", name_edit_->text().trimmed());
    s.setValue("show_settings", settings_btn_->isChecked());
    s.setValue("stars", stars_);
}

void SorterModuleWindow::updateSettingControls() {
    const bool mad = threshold_mode_combo_->currentIndex() == 0;
    multiplier_spin_->setVisible(mad);
    threshold_spin_->setVisible(!mad);
    const QString name = name_edit_->text().trimmed().isEmpty() ? QString::fromUtf8(kDefaultTitle) : name_edit_->text().trimmed();
    // 名字再长也不能把顶栏撑开
    title_label_->ensurePolished();
    title_label_->setText(title_label_->fontMetrics().elidedText(name, Qt::ElideRight, 210));
    title_label_->setToolTip(name);
    setWindowTitle(name + QStringLiteral(" — Spike Sort"));
}

void SorterModuleWindow::onThresholdEdited() {
    dropNotice(Topic::Threshold);
    updateSettingControls();
    if (worker_) {
        worker_->set_threshold(static_cast<float>(threshold_spin_->value()));
        worker_->set_threshold_multiplier(static_cast<float>(multiplier_spin_->value()));
        worker_->set_auto_threshold(threshold_mode_combo_->currentIndex() == 0);
    }
    saveSettings();
    updateStatus();
}

// 在波形上拖阈值线：固定值就直接用；噪声倍数则按这一道的 σ 折算成倍数，对所有通道生效。
void SorterModuleWindow::onThresholdDragged(float uv) {
    if (frozen_) { say(QStringLiteral("画面冻结时不能改阈值，先按空格恢复"), true); return; }
    const QString name = QString::fromStdString(state_->channel_name(channel_));
    if (threshold_mode_combo_->currentIndex() != 0) {
        threshold_spin_->setValue(uv);
        say(QStringLiteral("阈值改为 %1 µV，所有通道一起生效").arg(threshold_spin_->value(), 0, 'f', 1), false, 0, Topic::Threshold);
        return;
    }
    const float sigma = state_->channel_noise(channel_).sigma;
    if (sigma <= 1e-3f) return;
    multiplier_spin_->setValue(std::fabs(uv) / sigma);
    say(QStringLiteral("阈值改为 %1 倍噪声（%2 上约 −%3 µV），所有通道按各自的噪声一起生效")
            .arg(multiplier_spin_->value(), 0, 'f', 1).arg(name).arg(multiplier_spin_->value() * sigma, 0, 'f', 1), false, 0, Topic::Threshold);
}

void SorterModuleWindow::onSorterEdited() {
    method_ = static_cast<sorter::ClusterMethod>(std::max(0, sorter_combo_->currentIndex()));
    updateSettingControls();
    if (worker_) {
        const int before = state_->segment();
        worker_->set_sorter(method_, max_clusters_spin_->value());
        if (state_->segment() != before)
            say(QStringLiteral("已换成 %1：采集没有中断，从第 %2 段重新计数").arg(sorter_combo_->currentText()).arg(state_->segment()));
    }
    saveSettings();
    updateStatus();
}

void SorterModuleWindow::updateBurstPreview() {
    if (!worker_) return;
    app::BurstConfig cfg;
    cfg.min_channels = trig_channels_->value();
    cfg.min_spikes = trig_spikes_->value();
    worker_->set_burst_preview(cfg);
    updateRecordState();
}

void SorterModuleWindow::onClear() {
    if (frozen_) freeze_btn_->setChecked(false);
    if (worker_) worker_->reset_data();
    else state_->clear();
    say(QStringLiteral("统计已清零，从第 %1 段重新开始。录音文件没有动").arg(state_->segment()));
    updateStatus();  // 底栏每秒才刷一次，这里立刻刷，免得还显示清除前的统计
}

// ---------------- 页面与当前通道 ----------------

void SorterModuleWindow::showPage(int page) {
    pages_->setCurrentIndex(page);
    if (auto* b = nav_group_->button(page)) b->setChecked(true);
    refreshPage();
}

void SorterModuleWindow::selectChannel(int ch) {
    const int n = state_->num_channels();
    if (n == 0) return;
    channel_ = std::clamp(ch, 0, n - 1);
    dropNotice(Topic::Search);
    thread_->setFocusChannel(channel_);
    overview_->set_channel(channel_);
    multi_->set_channel(channel_);
    single_->set_channel(channel_);
    raster_->set_channel(channel_);
    map_->set_channel(channel_);
    unit_->set_channel(channel_);
    response_->set_channel(channel_);
    spectrum_->set_channel(channel_);
    const QString name = QString::fromStdString(state_->channel_name(channel_));
    if (!search_->hasFocus()) search_->setText(name);
    const bool star = stars_.contains(name);
    star_btn_->setChecked(star);
    star_btn_->setText(star ? QStringLiteral("★") : QStringLiteral("☆"));
    if (listen_btn_->isChecked()) applyMonitor();
}

void SorterModuleWindow::openChannel(int ch) {
    selectChannel(ch);
    showPage(Single);
}

void SorterModuleWindow::stepChannel(int delta) {
    const int n = state_->num_channels();
    if (n > 0) selectChannel(((channel_ + delta) % n + n) % n);
}

// 认 A-017、a17、17（在当前端口里找）三种写法。
void SorterModuleWindow::findChannel(const QString& text) {
    const QString t = text.trimmed().toUpper();
    if (t.isEmpty()) return;
    const auto names = state_->channel_names();
    auto split = [](const QString& s, QString& port, int& number) {
        int i = 0;
        while (i < s.size() && s[i].isLetter()) ++i;
        port = s.left(i);
        bool ok = false;
        number = s.mid(i).remove('-').remove(' ').toInt(&ok);
        return ok;
    };
    QString port, current;
    int number = 0, ignore = 0;
    int found = -1;
    if (split(t, port, number)) {
        if (port.isEmpty() && split(QString::fromStdString(state_->channel_name(channel_)).toUpper(), current, ignore)) port = current;
        for (size_t i = 0; i < names.size() && found < 0; ++i) {
            QString p;
            int k = 0;
            if (split(QString::fromStdString(names[i]).toUpper(), p, k) && p == port && k == number) found = static_cast<int>(i);
        }
    }
    if (found < 0) {
        say(QStringLiteral("没有叫「%1」的通道。写法如 A-017 或 a17").arg(text.trimmed().toHtmlEscaped()), true, 0, Topic::Search);
        return;
    }
    search_->clearFocus();
    selectChannel(found);
}

void SorterModuleWindow::toggleStar() {
    const QString name = QString::fromStdString(state_->channel_name(channel_));
    if (name.isEmpty()) return;
    if (stars_.contains(name)) stars_.removeAll(name);
    else stars_ << name;
    saveSettings();
    loadStars();
    selectChannel(channel_);
}

void SorterModuleWindow::loadStars() {
    const auto names = state_->channel_names();
    std::vector<int> list;
    QStringList all;
    for (size_t i = 0; i < names.size(); ++i) {
        const QString n = QString::fromStdString(names[i]);
        all << n;
        if (stars_.contains(n)) list.push_back(static_cast<int>(i));
    }
    row_view_->set_starred(std::move(list));
    if (names_model_->stringList() != all) names_model_->setStringList(all);
}

// 用 RHX 自带的监听：它播放主窗口里唯一选中的那一道。
void SorterModuleWindow::applyMonitor() {
    const bool on = listen_btn_->isChecked();
    if (on) {
        QList<Channel*> old;
        rhx_->signalSources->getSelectedSignals(old);
        for (Channel* c : old) c->setSelected(false);
        rhx_->signalSources->setSelected(QString::fromStdString(state_->channel_name(channel_)), true);
    }
    if (rhx_->audioEnabled->getValue() != on) rhx_->audioEnabled->setValue(on);
    rhx_->forceUpdate();
}

void SorterModuleWindow::showStore(const std::shared_ptr<app::StateStore>& v) {
    overview_->set_state(v);
    multi_->set_state(v);
    row_view_->set_state(v);
    single_->set_state(v);
    raster_->set_state(v);
    map_->set_state(v);
    unit_->set_state(v);
    response_->set_state(v);
    spectrum_->set_state(v);
}

void SorterModuleWindow::setFrozen(bool on) {
    if (on == bool(frozen_)) return;
    if (on) frozen_settings_ = currentSettings();
    frozen_ = on ? state_->freeze() : nullptr;
    showStore(view());
    freeze_btn_->setText(on ? QStringLiteral("恢复实时") : QStringLiteral("冻结画面"));
    if (on) say(QStringLiteral("画面停在 %1。所有页面都是这一刻的数据；后台照常采集、分选和录音，按空格恢复").arg(QDateTime::currentDateTime().toString("HH:mm:ss")), false, 0, Topic::Frozen);
    else dropNotice(Topic::Frozen);
    updateRecordState();
    updateStatus();
    refreshPage();
}

// 全屏展示：收起导航和设置，阵列慢慢转。
void SorterModuleWindow::setDemo(bool on) {
    if (on == demo_) return;
    demo_ = on;
    nav_->setVisible(!on);
    statusBar()->setVisible(!on);
    settings_->setVisible(!on && settings_btn_->isChecked());
    overview_->scene()->set_orbit(on);
    if (on) { showPage(Overview); showFullScreen(); say(QStringLiteral("按 Esc 退出全屏")); }
    else showNormal();
}

void SorterModuleWindow::syncLayout() {
    if (layout_version_ == thread_->layoutVersion()) return;
    layout_version_ = thread_->layoutVersion();
    const auto names = thread_->channelNames();
    if (names == state_->channel_names() && thread_->sampleRate() == state_->sample_rate()) {
        if (worker_) worker_->accept_layout(layout_version_);
        readImpedance();
        return;
    }
    const std::string keep = state_->channel_name(channel_);
    freeze_btn_->setChecked(false);
    if (worker_ && worker_->log()->active()) onLogToggled();  // 旧通道名的文件先收尾
    if (worker_) worker_->change_layout(layout_version_, names, thread_->sampleRate());
    else state_->set_channels(names, thread_->sampleRate());
    readImpedance();  // 按新通道名读
    loadStars();
    const auto it = std::find(names.begin(), names.end(), keep);  // 按名字找回原来那一道
    selectChannel(it == names.end() ? 0 : static_cast<int>(it - names.begin()));
}

// 阻抗由 RHX 测，这里只读结果（在界面线程）。
void SorterModuleWindow::readImpedance() {
    std::vector<float> k;
    for (const auto& name : state_->channel_names()) {
        const Channel* c = rhx_->signalSources->channelByName(QString::fromStdString(name));
        k.push_back(c && c->isImpedanceValid() ? static_cast<float>(c->getImpedanceMagnitude() / 1000.0) : -1.0f);
    }
    map_->set_impedance(std::move(k));
}

void SorterModuleWindow::refreshPage() {
    switch (pages_->currentIndex()) {
    case Overview: overview_->refresh(); break;
    case Multi: multi_->refresh(); break;
    case Rows: row_view_->refresh(); break;
    case Single: single_->refresh(); break;
    case Raster: raster_->refresh(); break;
    case Map: map_->refresh(); break;
    case Units: unit_->refresh(); break;
    case Response: response_->refresh(); break;
    case Spectrum: spectrum_->refresh(); break;
    default: break;
    }
}

// ---------------- 提示、截图、小结 ----------------

// RHX 的采集循环跑在界面线程里：exec() 式的模态框会把它卡住，约 15 秒后缓冲区满、自动停录。
// 所以本模块的对话框都用 show_without_blocking()，不开嵌套事件循环，也不挡住 RHX 主窗口的停止按钮。
void SorterModuleWindow::notify(const QString& title, const QString& text) {
    auto* box = new QMessageBox(QMessageBox::Information, title, text, QMessageBox::Ok, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    show_without_blocking(box);
}

void SorterModuleWindow::dropNotice(Topic topic) {
    if (topic_ != topic) return;
    notice_->hide();
    topic_ = Topic::Other;
}

// 提示条浮在页面下沿，不占版面：它出现和消失时，按钮和图都不会跟着挪位置。
void SorterModuleWindow::placeNotice() {
    const QRect area(pages_->mapTo(centralWidget(), QPoint(0, 0)), pages_->size());
    const int most = std::max(320, area.width() - 60);
    notice_text_->setWordWrap(false);
    const QSize one = notice_->sizeHint();  // 一行放得下时的大小
    const int width = std::min(most, one.width() + 8);
    notice_text_->setWordWrap(true);
    const int height = one.width() <= most ? one.height() : notice_->layout()->totalHeightForWidth(width);
    notice_->setGeometry(area.center().x() - width / 2, area.bottom() - height - 14, width, height);
}

void SorterModuleWindow::resizeEvent(QResizeEvent* e) {
    QMainWindow::resizeEvent(e);
    QTimer::singleShot(0, this, [this] { if (notice_->isVisible()) placeNotice(); });  // 等版面排好
}

void SorterModuleWindow::say(const QString& text, bool warn, int seconds, Topic topic) {
    topic_ = topic;
    notice_->setStyleSheet(QString("QFrame#Notice{background:%1;border:1px solid %2;border-radius:5px;}")
                               .arg(warn ? "#33291a" : "#12313a", warn ? app::theme::ACCENT_AMBER : "#2f7f80"));
    notice_text_->setText((warn ? QStringLiteral("△　") : QStringLiteral("ⓘ　")) + text);
    placeNotice();
    notice_->show();
    notice_->raise();
    notice_timer_->start(1000 * (seconds > 0 ? seconds : warn ? 12 : 8));
}

void SorterModuleWindow::onSaveError(const QString& html) {
    QTextDocument plain;
    plain.setHtml(html);
    say(QStringLiteral("<b>录音没有在写盘。</b>") + plain.toPlainText().simplified().toHtmlEscaped(), true, 600);
}

void SorterModuleWindow::onDiskSpace(double gigabytes, double minutes) {
    disk_gb_ = gigabytes;
    disk_min_ = minutes;
    constexpr double kWarnMinutes = 30;
    if (minutes >= 0 && minutes < kWarnMinutes && !disk_warned_) {
        disk_warned_ = true;
        say(QStringLiteral("录音盘只剩 %1 GB，按现在的速度约 %2 分钟后写满").arg(gigabytes, 0, 'f', 1).arg(minutes, 0, 'f', 0), true, 60);
    }
}

QString SorterModuleWindow::outputFolder() const {
    // 跟着录音走；还没选过录音位置就放「文档」。
    QString dir = rhx_->filename->isValid() ? rhx_->filename->getPath() : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty() || !QDir(dir).exists()) dir = QDir::homePath();
    const QString out = dir + "/SpikeSort_output";
    return QDir().mkpath(out) ? out : dir;
}

void SorterModuleWindow::saveScreenshot() {
    const QString path = outputFolder() + "/spikesort_" + QDateTime::currentDateTime().toString("yyMMdd_HHmmss_zzz") + ".png";
    if (!grab().save(path)) { say(QStringLiteral("截图没有存成：%1 不能写").arg(path.toHtmlEscaped()), true); return; }
    say(QStringLiteral("截图已存到 %1　<a style='color:#65f4da' href='%2'>打开文件夹</a>")
            .arg(path.toHtmlEscaped(), QUrl::fromLocalFile(QFileInfo(path).absolutePath()).toString()));
}

QString SorterModuleWindow::sourceName() const {
    if (rhx_->playback->getValue()) return QStringLiteral("文件回放");
    if (rhx_->synthetic->getValue()) return QStringLiteral("演示数据");
    return QStringLiteral("实时设备");
}

std::vector<std::pair<QString, QString>> SorterModuleWindow::currentSettings() const {
    const double notch = rhx_->notchFreq->getNumericValue();
    return {
        {QStringLiteral("采样率"), QStringLiteral("%1 Hz").arg(state_->sample_rate(), 0, 'f', 0)},
        {QStringLiteral("检出阈值"), threshold_mode_combo_->currentIndex() == 0 ? QStringLiteral("−%1 × 各通道噪声 σ").arg(multiplier_spin_->value(), 0, 'f', 1)
                                                                               : QStringLiteral("%1 µV").arg(threshold_spin_->value(), 0, 'f', 1)},
        {QStringLiteral("分选算法"), QStringLiteral("%1，每道最多 %2 组").arg(sorter_combo_->currentText()).arg(max_clusters_spin_->value())},
        {QStringLiteral("剔除同步伪迹"), artifact_reject_check_->isChecked() ? QStringLiteral("开") : QStringLiteral("关")},
        {QStringLiteral("高通 / 陷波（RHX 设置）"), QStringLiteral("%1 Hz / %2").arg(rhx_->highSWCutoffFreq->getValue(), 0, 'f', 0)
                                                       .arg(notch > 0 ? QStringLiteral("%1 Hz").arg(notch, 0, 'f', 0) : QStringLiteral("关"))},
        {QStringLiteral("录音文件"), rhx_->filename->isValid() ? rhx_->filename->getBaseFilename() : QStringLiteral("没有选")},
        {QStringLiteral("丢失的数据块"), worker_ ? QString::number(worker_->dropped()) : QStringLiteral("—")},
    };
}

void SorterModuleWindow::saveReport() {
    // 统计、图和设置都取自同一刻：已冻结就用冻结那一刻的，没冻结就现场留一份。
    const auto v = frozen_ ? frozen_ : state_->freeze();
    app::ReportInput in;
    const QDateTime when = QDateTime::currentDateTime();
    in.title = QStringLiteral("放电监测小结 %1").arg(when.toString("yyyy-MM-dd HH:mm"));
    in.source = sourceName();
    in.settings = frozen_ ? frozen_settings_ : currentSettings();
    const QString name = QString::fromStdString(v->channel_name(channel_));
    auto picture = [&](QWidget* page, const QString& caption) {
        if (page->size() != pages_->size()) page->resize(pages_->size());
        in.pictures.push_back({caption, page->grab().toImage()});
    };
    if (!frozen_) showStore(v);
    overview_->refresh();
    picture(overview_, QStringLiteral("总览（当前通道 %1）").arg(name));
    single_->refresh();
    picture(single_, QStringLiteral("%1 单通道").arg(name));
    unit_->refresh();
    picture(unit_, QStringLiteral("%1 单元分析").arg(name));
    if (!v->trigger_lines().empty()) {
        response_->refresh();      // 先定下触发线和统计条件，再把旧触发算完
        v->work_response(60.0);
        response_->set_state(v);
        response_->refresh();
        const int left = v->response().backlog;
        picture(response_, left > 0 ? QStringLiteral("刺激响应（还有 %1 次触发没来得及算进来）").arg(left) : QStringLiteral("刺激响应"));
    }
    if (!frozen_) { showStore(state_); refreshPage(); }
    const QString path = outputFolder() + "/spikesort_" + when.toString("yyMMdd_HHmmss_zzz") + "_report.html";
    say(QStringLiteral("正在写小结…"));
    // 压缩图片和写文件要零点几秒，放到后台，不占界面线程。
    QPointer<SorterModuleWindow> self(this);
    QThreadPool::globalInstance()->start([self, v, in, path, when] {
        const QByteArray html = app::build_report(*v, in, when.toString("yyyy-MM-dd HH:mm:ss")).toUtf8();
        QFile f(path);
        const bool ok = f.open(QIODevice::WriteOnly) && f.write(html) == html.size() && f.flush();
        QMetaObject::invokeMethod(qApp, [self, ok, path] {
            if (!self) return;
            if (!ok) self->say(QStringLiteral("小结没有存成：%1 不能写").arg(path.toHtmlEscaped()), true);
            else self->say(QStringLiteral("小结已存到 %1　<a style='color:#65f4da' href='%2'>打开</a>").arg(path.toHtmlEscaped(), QUrl::fromLocalFile(path).toString()));
        }, Qt::QueuedConnection);
    });
}

// ---------------- 事件导出 ----------------

void SorterModuleWindow::onLogToggled() {
    if (!worker_) return;
    if (worker_->log()->active()) {
        // 立刻不再收新事件；剩下的写盘、对照表和汇总表放到后台，盘再慢也不卡界面。
        const auto log = worker_->detach_log();
        log_btn_->setText(QStringLiteral("导出放电事件…"));
        say(QStringLiteral("正在收尾写盘…"));
        const QFileInfo f(log_path_);
        const QString base = f.absolutePath() + "/" + f.completeBaseName();
        const QStringList own = logFiles(log_path_);
        closing_files_ += own;
        const QByteArray pairs = trigger_rows_.isEmpty() ? QByteArray()
            : QStringLiteral("\uFEFF第几段,run,录音文件,零点_rhx_timestamp,零点_time_s\n%1").arg(trigger_rows_.join(QString())).toUtf8();
        QPointer<SorterModuleWindow> self(this);
        QThreadPool::globalInstance()->start([self, log, f, base, pairs, own] {
            log->stop();
            bool side = true;
            if (!pairs.isEmpty()) {
                std::FILE* out = open_for_write(base + QStringLiteral("_录音对照.csv"));
                side = out && std::fwrite(pairs.constData(), 1, pairs.size(), out) == size_t(pairs.size());
                side = out && std::fclose(out) == 0 && side;
            }
            const bool table = log->write_summary(open_for_write(base + QStringLiteral("_单元汇总.csv")));
            QMetaObject::invokeMethod(qApp, [self, log, f, side, table, own] {
                if (!self) return;
                for (const QString& name : own) self->closing_files_.removeOne(name);
                if (!side) self->notify(QStringLiteral("录音对照表没有写成"), QStringLiteral("事件表已保存，但和自动录音文件的时间对照没有写下来。"));
                QString msg = QStringLiteral("已写 %1 个事件：%2").arg(log->written()).arg(f.fileName().toHtmlEscaped());
                if (log->dropped() > 0) msg += QStringLiteral("，另有 %1 个没写进去").arg(log->dropped());
                if (!table) msg += QStringLiteral("，单元汇总表没有写成");
                if (log->failed()) msg += QStringLiteral("，写盘出过错，文件可能不完整");
                self->say(msg + QStringLiteral("　<a style='color:#65f4da' href='%1'>打开文件夹</a>").arg(QUrl::fromLocalFile(f.absolutePath()).toString()),
                          log->dropped() > 0 || !table || log->failed());
            }, Qt::QueuedConnection);
        });
        return;
    }
    if (file_dialog_) { file_dialog_->raise(); return; }
    const QString dir = app::settings().value("log_dir", QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString();
    auto* dialog = new QFileDialog(this, QStringLiteral("放电事件存到哪里"), dir, "CSV (*.csv)");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setDefaultSuffix("csv");
    dialog->selectFile("spikes_" + QDateTime::currentDateTime().toString("yyMMdd_HHmmss") + ".csv");
    connect(dialog, &QFileDialog::fileSelected, this, &SorterModuleWindow::startLog);
    file_dialog_ = dialog;
    show_without_blocking(dialog);
}

// 一次导出会写的三个文件。Mac 和 Windows 的文件名不分大小写，统一成小写再比。
QStringList SorterModuleWindow::logFiles(const QString& path) {
    const QFileInfo f(path);
    const QString base = f.absolutePath() + "/" + f.completeBaseName();
    return {f.absoluteFilePath().toLower(), (base + QStringLiteral("_录音对照.csv")).toLower(), (base + QStringLiteral("_单元汇总.csv")).toLower()};
}

void SorterModuleWindow::startLog(const QString& path) {
    if (path.isEmpty() || !worker_ || worker_->log()->active()) return;
    for (const QString& name : logFiles(path))
        if (closing_files_.contains(name)) {
            notify(QStringLiteral("换个文件名"), QStringLiteral("上一份导出还在写盘，用同样的名字会互相覆盖。请换个名字，或等几秒再试。"));
            return;
        }
    if (!worker_->log()->start(open_for_write(path), state_->channel_names(), state_->sample_rate())) {
        notify(QStringLiteral("不能写文件"), QStringLiteral("打不开：%1").arg(path));
        return;
    }
    log_path_ = path;
    // 正在录的这一段早于导出开始，它的零点也要留着。
    if (!(waiting_ && rhx_->recording)) trigger_rows_.clear();
    app::settings().setValue("log_dir", QFileInfo(path).absolutePath());
    log_btn_->setText(QStringLiteral("停止导出"));
    say(QStringLiteral("从现在起每次放电都写进 %1").arg(QFileInfo(path).fileName().toHtmlEscaped()));
}

// 触发录制的 .rhd 以触发时刻为 0 点，和事件表里的 RHX 时间戳差一个固定值，每段都不同，必须记下来才能对齐。
void SorterModuleWindow::onRecordingTriggered(qint64 rhxTimestamp, const QString& fileStamp, bool newSegment) {
    if (!waiting_) return;
    if (newSegment) {
        ++trigger_count_;
        overview_->raster()->add_record_mark(rhxTimestamp + state_->clock_offset());
        if (!worker_ || !worker_->log()->active()) trigger_rows_.clear();  // 没在导出时只需保留当前这一段
    }
    // RHX 时间戳是 32 位，连续采集约 20 小时后变负；换算到与事件表同一圈。
    constexpr double kWrap = 4294967296.0;
    const qint64 zero = rhxTimestamp + static_cast<qint64>(std::llround((state_->raw_time() - rhxTimestamp) / kWrap) * kWrap);
    trigger_rows_ += QStringLiteral("%1,%2,%3,%4,%5\n")
                         .arg(trigger_count_).arg(state_->run_index())
                         .arg(rhx_->filename->getBaseFilename() + fileStamp).arg(zero)
                         .arg(zero / state_->sample_rate(), 0, 'f', 6);
    updateRecordState();
}

// ---------------- 放电自动录 ----------------

QString SorterModuleWindow::autoRecordProblem() const {
    if (rhx_->running && rhx_->recording) return QStringLiteral("正在录音，先停止再开自动录");
    if (trig_channels_->value() > state_->num_channels())
        return QStringLiteral("条件要至少 %1 道，但现在一共只有 %2 道，永远等不到。请把道数改小").arg(trig_channels_->value()).arg(state_->num_channels());
    if (!rhx_->filename->isValid()) return QStringLiteral("还没选存盘位置和文件名");
    if (rhx_->getFileFormatEnum() != FileFormatIntan && !rhx_->createNewDirectory->getValue())
        return QStringLiteral("现在的存盘格式每次都写同名文件，后一次会盖掉前一次。请在 RHX 的 Select File Format 里改用 Intan 格式，或勾选每次新建目录");
    return QString();
}

// 先设好触发前/后时长，再让 RHX 进入它自带的触发录制模式。
// 触发信号只在这一次采集期间有效（见 ControlWindow::sorterTriggeredRecordSlot），不会影响数字/模拟触发录制。
void SorterModuleWindow::onAutoRecord() {
    if (waiting_) {
        resume_run_ = true;  // 只停自动录，采集接着跑
        control("stopControllerSlot");
        return;  // 采集停下后由 finishAutoRecord 收尾
    }
    if (!worker_ || !isVisible()) return;
    const QString problem = autoRecordProblem();
    if (!problem.isEmpty()) {
        say(problem.toHtmlEscaped(), true);
        if (!rhx_->filename->isValid() && !rhx_->running && trig_channels_->value() <= state_->num_channels()) control("selectBaseFilenameSlot");
        return;
    }
    if (rhx_->running) {  // 只在看、没在录：先停一下，停稳后自动进入等待
        arm_when_stopped_ = true;
        control("stopControllerSlot");
        return;
    }
    saveSettings();
    rhx_->preTriggerBuffer->setValue(pre_spin_->value());
    rhx_->postTriggerBuffer->setValue(post_spin_->value());
    app::BurstConfig cfg;
    cfg.min_channels = trig_channels_->value();
    cfg.min_spikes = trig_spikes_->value();
    SystemState* rhx = rhx_;
    worker_->set_burst_trigger(true, cfg, [rhx](bool on, int64_t t, int run) { rhx->sorterTriggers.push(t, on, run); });
    waiting_ = true;
    saw_running_ = false;
    resume_run_ = false;
    trigger_count_ = 0;
    updateRecordState();
    // 这个调用要等采集停止才返回，所以排到事件循环里执行；返回就是这次自动录结束。
    QPointer<SorterModuleWindow> self(this);
    QWidget* control_window = parentWidget();
    QMetaObject::invokeMethod(control_window, [self, control_window] {
        QMetaObject::invokeMethod(control_window, "sorterTriggeredRecordSlot", Qt::DirectConnection);
        if (self) self->finishAutoRecord(self->saw_running_ ? QStringLiteral("自动录已停，共录下 %1 段").arg(self->trigger_count_)
                                                            : QStringLiteral("没有开始采集"));
    }, Qt::QueuedConnection);
}

void SorterModuleWindow::finishAutoRecord(const QString& note) {
    waiting_ = false;
    if (worker_) worker_->set_burst_trigger(false, {}, nullptr);
    updateBurstPreview();
    say(note + (resume_run_ ? QStringLiteral("，采集继续") : QString()));
    if (resume_run_) control("runControllerSlot");
    resume_run_ = false;
}

// RHX 把最后的数据写完、真正停稳之后才发这个信号；早一步重新开始，会和还没收尾的录音撞上。
void SorterModuleWindow::onControllerStopped() {
    if (!arm_when_stopped_) return;
    arm_when_stopped_ = false;
    QTimer::singleShot(0, this, &SorterModuleWindow::onAutoRecord);
}

void SorterModuleWindow::updateRecordState() {
    using State = app::StatusLamp::State;
    const bool running = rhx_->running, recording = running && rhx_->recording;
    if (running && !was_running_) run_clock_.start();
    if (recording && !was_recording_) { rec_clock_.start(); disk_min_ = -1; disk_warned_ = false; dropNotice(Topic::PickFile); }
    was_running_ = running;
    was_recording_ = recording;
    if (waiting_ && running) saw_running_ = true;

    const int have = worker_ ? worker_->burst_qualified() : 0, need = trig_channels_->value();
    const double behind = worker_ ? worker_->queued() * 128 / std::max(1.0, state_->sample_rate()) : 0;
    if (waiting_ && behind > 0.5 * pre_spin_->value() && topic_ != Topic::Behind)
        say(QStringLiteral("分选落后了 %1 秒，自动录的开头可能存不全。请把触发前时长调长，或减少通道").arg(behind, 0, 'f', 1), true, 30, Topic::Behind);
    // RHX 自己的缓冲满了会停采、停录；积压到一定程度就先说，留出处理时间。
    constexpr double kBufferWarn = 15, kBufferFine = 5;
    const double buffered = running && buffer_percent_ ? buffer_percent_() : 0;
    if (buffered > kBufferWarn && topic_ != Topic::Buffer)
        say(QStringLiteral("<b>电脑处理跟不上采集：</b>RHX 的数据缓冲已用 %1%，满了会自动停止采集和录音。请关掉其他占用电脑的程序，或减少通道、降低采样率").arg(buffered, 0, 'f', 0), true, 600, Topic::Buffer);
    else if (buffered < kBufferFine) dropNotice(Topic::Buffer);
    const QString run = app::hud::duration(run_clock_.isValid() && running ? run_clock_.elapsed() / 1000.0 : 0);
    const QString rec = app::hud::duration(rec_clock_.isValid() && recording ? rec_clock_.elapsed() / 1000.0 : 0);
    const QString room = disk_min_ < 0 ? QString() : disk_min_ < 120 ? QStringLiteral(" · 盘还够 %1 分钟").arg(disk_min_, 0, 'f', 0)
                                                                     : QStringLiteral(" · 盘还够 %1 小时").arg(disk_min_ / 60, 0, 'f', 0);
    lamp_->setToolTip(recording ? QStringLiteral("录到：%1/%2%3").arg(rhx_->filename->getPath(), rhx_->filename->getBaseFilename(),
                                      disk_gb_ < 0 ? QString() : QStringLiteral("\n盘上还剩 %1 GB").arg(disk_gb_, 0, 'f', 1)) : QString());
    if (recording && waiting_) lamp_->set(State::Recording, QStringLiteral("正在录 第 %1 段").arg(std::max(1, trigger_count_)), rec + room);
    else if (recording) lamp_->set(State::Recording, QStringLiteral("正在录音"), rec + room);
    else if (waiting_) lamp_->set(State::Armed, QStringLiteral("等待放电"), QStringLiteral("达标 %1/%2 道 · 已录 %3 段").arg(have).arg(need).arg(trigger_count_));
    else if (frozen_) lamp_->set(State::Frozen, QStringLiteral("画面已冻结"), running ? QStringLiteral("后台仍在采集") : QStringLiteral("采集已停"));
    else if (running) lamp_->set(State::Running, QStringLiteral("采集中，没有录音"), run);
    else lamp_->set(State::Stopped, QStringLiteral("采集已停"), QStringLiteral("点「开始采集」"));

    run_btn_->setText(recording && !waiting_ ? QStringLiteral("停止录音") : running ? QStringLiteral("停止采集") : QStringLiteral("开始采集"));
    run_btn_->setToolTip(recording && !waiting_ ? QStringLiteral("录音和采集一起停。只想接着看，停下后再点「开始采集」") : QStringLiteral("和 RHX 主窗口的 Run / Stop 是同一件事"));
    rec_btn_->setEnabled(!running);
    rec_btn_->setToolTip(running ? QStringLiteral("要先停止采集，才能开始录音") : QStringLiteral("和 RHX 主窗口的 Record 是同一件事：开始采集并一直写盘，直到停止"));
    record_btn_->setText(waiting_ ? QStringLiteral("停止自动录") : QStringLiteral("放电自动录"));
    record_btn_->setEnabled(waiting_ || !recording);
    for (QWidget* w : {static_cast<QWidget*>(trig_channels_), static_cast<QWidget*>(trig_spikes_),
                       static_cast<QWidget*>(pre_spin_), static_cast<QWidget*>(post_spin_)})
        w->setEnabled(!waiting_);
    const int fires = worker_ ? worker_->burst_fires() : 0;
    const QString problem = waiting_ ? QString() : autoRecordProblem();
    record_label_->setText(waiting_ ? QStringLiteral("此刻 %1/%2 道达标，已录 %3 段").arg(have).arg(need).arg(trigger_count_)
                           : (running ? QStringLiteral("试算：此刻 %1/%2 道达标，会触发 %3 次").arg(have).arg(need).arg(fires) : QString()) +
                                 (problem.isEmpty() ? QString() : (running ? QStringLiteral("　·　") : QString()) + problem));
    record_label_->setToolTip(QStringLiteral("没开自动录时也按同样条件试算，不会写盘，用来看条件设得合不合适"));

    const QString src = sourceName();
    const QString color = src == QStringLiteral("实时设备") ? app::theme::ACCENT_PRIMARY : app::theme::ACCENT_AMBER;
    // 演示和回放用实心底色标出来，离远也看得清不是真设备
    const QString badge = src == QStringLiteral("实时设备") ? QStringLiteral("<span style='color:%1'>● %2</span>").arg(color, src)
                                                            : QStringLiteral("<span style='background-color:%1; color:#1a1206; font-weight:600'>&nbsp;%2&nbsp;</span>").arg(color, src);
    source_label_->setText(QStringLiteral("%1　<span style='color:#90a9be'>%2 道 · %3 kHz</span>")
                               .arg(badge).arg(state_->num_channels()).arg(state_->sample_rate() / 1000.0, 0, 'g', 3));
}

void SorterModuleWindow::updateStatus() {
    const app::GlobalStats g = view()->numbers()->stats;
    QString text = QStringLiteral("已算 %1 / %2 道（坏道 %3）· 分出 %4 个单元，合格 %5、暂定 %6 · 第 %7 段 %8 秒")
                                 .arg(g.valid_channels + g.abnormal_channels).arg(g.total_channels).arg(g.abnormal_channels)
                                 .arg(g.units_total).arg(g.units_good).arg(g.units_provisional).arg(g.segment).arg(g.seconds, 0, 'f', 0);
    if (g.seconds > 10 && g.total_spikes == 0) text += QStringLiteral(" · 没有检出放电，请检查阈值");
    coverage_label_->setText(text);
    config_label_->setText(QStringLiteral("阈值 %1 · %2")
                               .arg(threshold_mode_combo_->currentIndex() == 0 ? QStringLiteral("%1×σ").arg(multiplier_spin_->value(), 0, 'f', 1)
                                                                              : QStringLiteral("%1 µV").arg(threshold_spin_->value(), 0, 'f', 0), sorter_combo_->currentText()));
    if (worker_) {
        latency_label_->setText(QStringLiteral("分选 %1 ms/块 · 积压 %2").arg(worker_->latency_ms(), 0, 'f', 2).arg(worker_->queued()));
        const qint64 lost = worker_->dropped();
        dropped_label_->setText(lost > 0 ? QStringLiteral("<b style='color:%1'>⚠ 丢块 %2，分选没跟上</b>").arg(app::theme::ACCENT_DANGER).arg(lost) : QStringLiteral("丢块 0"));
        artifact_label_->setText(QStringLiteral("剔除伪迹 %1").arg(worker_->artifacts_suppressed()));
        artifact_label_->setVisible(artifact_reject_check_->isChecked());
        if (worker_->log()->active())
            log_btn_->setText(QStringLiteral("停止导出（已写 %1）").arg(worker_->log()->written()));
        overview_->set_health(worker_->latency_ms(), worker_->queued(), lost);
    }
    const double notch = rhx_->notchFreq->getNumericValue();
    spectrum_->set_notch(notch);
    filter_label_->setText(QStringLiteral("高通 %1 Hz · 陷波 %2")
                               .arg(rhx_->highSWCutoffFreq->getValue(), 0, 'f', 0)
                               .arg(notch > 0 ? QStringLiteral("%1 Hz").arg(notch, 0, 'f', 0) : QStringLiteral("关")));
}

void SorterModuleWindow::onTick() {
    syncLayout();
    // 底栏先换成这一版数字，页面随后用同一版
    if (const auto v = view()->numbers()->version; v != shown_version_) { shown_version_ = v; updateStatus(); }
    refreshPage();
    ++fps_frames_;
    const qint64 elapsed = fps_timer_.elapsed();
    // 换过统计条件时，用空档把旧触发回算完；不看当前是哪一页。冻结时两份数据各算各的。
    if (frozen_) frozen_->work_response(2.0);
    state_->work_response(frozen_ ? 2.0 : 4.0);
    if (fps_frames_ % 6 == 0) updateRecordState();
    if (elapsed >= 1000) {
        fps_ = fps_frames_ * 1000.0 / elapsed;
        fps_label_->setText(QStringLiteral("%1 帧/秒").arg(fps_, 0, 'f', 0));
        fps_frames_ = 0;
        fps_timer_.restart();
    }
}

}  // namespace spikesort
