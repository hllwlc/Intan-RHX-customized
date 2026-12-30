#include "sortermodulewindow.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStatusBar>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QCloseEvent>

#include <cmath>

#include "fifo_block_source.h"
#include "map_panel.h"
#include "multi_channel_panel.h"
#include "raster_panel.h"
#include "row_view_panel.h"
#include "single_channel_panel.h"
#include "sorterdatathread.h"
#include "systemstate.h"
#include "theme.h"

namespace spikesort {

static QFrame* vsep() {
    auto* s = new QFrame();
    s->setFrameShape(QFrame::VLine);
    s->setStyleSheet(QString("color:%1;").arg(app::theme::BORDER_COLOR));
    return s;
}

// Windows 的 fopen 不认中文路径，要走宽字符版本。
static std::FILE* open_for_write(const QString& path) {
#ifdef _WIN32
    return _wfopen(reinterpret_cast<const wchar_t*>(path.utf16()), L"wb");
#else
    return std::fopen(QFile::encodeName(path).constData(), "wb");
#endif
}

static void show_without_blocking(QDialog* dialog) {
    dialog->setWindowModality(Qt::NonModal);
    dialog->show();
    dialog->raise();
}

SorterModuleWindow::SorterModuleWindow(std::shared_ptr<app::StateStore> state,
                                     SorterDataThread* thread, SystemState* rhx, QWidget* parent)
    : QMainWindow(parent), state_(std::move(state)), thread_(thread), rhx_(rhx) {
    setupUi();
    loadSettings();
    setStyleSheet(app::theme::light_stylesheet());
    setWindowTitle(QStringLiteral("Spike Sort — 实时分选"));
    resize(1280, 800);
    // 用原生 Windows 风格（与独立程序一致），覆盖 RHX 全局的 Fusion；其他系统没有该样式，保持默认。
    app::theme::apply_native_combo_style(this);

    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &SorterModuleWindow::onTick);
    timer_->setInterval(40);  // startSorting 时启动，关窗后停
    fps_timer_.start();
}

SorterModuleWindow::~SorterModuleWindow() {
    stopSorting();
}

void SorterModuleWindow::setupUi() {
    auto* central = new QWidget(this);
    setCentralWidget(central);
    auto* root = new QVBoxLayout(central);
    root->setContentsMargins(8, 8, 8, 6);
    root->setSpacing(8);

    auto* control_bar = new QFrame(central);
    control_bar->setObjectName("ControlBar");
    auto* ctrl = new QHBoxLayout(control_bar);
    ctrl->setContentsMargins(8, 6, 8, 6);
    ctrl->setSpacing(8);

    clear_btn_ = new QPushButton(QStringLiteral("清除数据"), control_bar);
    connect(clear_btn_, &QPushButton::clicked, this, &SorterModuleWindow::onClear);

    ctrl->addWidget(new QLabel(QStringLiteral("阈值："), control_bar));
    threshold_mode_combo_ = new QComboBox(control_bar);
    app::theme::apply_native_combo_style(threshold_mode_combo_);
    threshold_mode_combo_->addItem(QStringLiteral("噪声倍数"), 0);
    threshold_mode_combo_->addItem(QStringLiteral("固定值"), 1);
    connect(threshold_mode_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SorterModuleWindow::onThresholdModeChanged);
    ctrl->addWidget(threshold_mode_combo_);

    multiplier_spin_ = new QDoubleSpinBox(control_bar);
    multiplier_spin_->setRange(0.5, 10.0);
    multiplier_spin_->setSingleStep(0.5);
    multiplier_spin_->setDecimals(1);
    multiplier_spin_->setValue(4.5);
    multiplier_spin_->setSuffix(QStringLiteral(" ×σ"));
    multiplier_spin_->setToolTip(QStringLiteral("阈值 = −倍数 × 该通道噪声 σ，约每秒重估一次。改完按回车生效"));
    connect(multiplier_spin_->findChild<QLineEdit*>(), &QLineEdit::returnPressed, this, [this] {
        onMultiplierChanged(multiplier_spin_->value());
        multiplier_spin_->clearFocus();
    });
    ctrl->addWidget(multiplier_spin_);

    threshold_spin_ = new QDoubleSpinBox(control_bar);
    threshold_spin_->setRange(-500.0, -5.0);
    threshold_spin_->setSingleStep(5.0);
    threshold_spin_->setDecimals(1);
    threshold_spin_->setValue(-50.0);
    threshold_spin_->setSuffix(QStringLiteral(" µV"));
    connect(threshold_spin_->findChild<QLineEdit*>(), &QLineEdit::returnPressed, this, [this] {
        onThresholdChanged(threshold_spin_->value());
        threshold_spin_->clearFocus();
    });
    threshold_spin_->setVisible(false);
    ctrl->addWidget(threshold_spin_);

    artifact_reject_check_ = new QCheckBox(QStringLiteral("抑制同步伪迹"), control_bar);
    artifact_reject_check_->setToolTip(QStringLiteral("0.6 毫秒内超过一半通道同时过阈，判为电刺激或共模干扰，连同之后 3 毫秒内的余波整批剔除。做电刺激时请勾上"));
    connect(artifact_reject_check_, &QCheckBox::toggled, this, &SorterModuleWindow::onArtifactToggled);
    ctrl->addWidget(artifact_reject_check_);

    ctrl->addWidget(vsep());

    ctrl->addWidget(new QLabel(QStringLiteral("分选算法："), control_bar));
    sorter_combo_ = new QComboBox(control_bar);
    app::theme::apply_native_combo_style(sorter_combo_);
    sorter_combo_->addItem(QStringLiteral("PCA + GMM"), QStringLiteral("pca_gmm"));
    sorter_combo_->addItem(QStringLiteral("PCA + K-means"), QStringLiteral("pca_kmeans"));
    sorter_combo_->addItem(QStringLiteral("PCA + Bayesian EM"), QStringLiteral("pca_bayes"));
    connect(sorter_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SorterModuleWindow::onSorterChanged);
    ctrl->addWidget(sorter_combo_);

    max_clusters_label_ = new QLabel(QStringLiteral("最大聚类数："), control_bar);
    ctrl->addWidget(max_clusters_label_);
    max_clusters_spin_ = new QSpinBox(control_bar);
    max_clusters_spin_->setRange(1, 8);
    max_clusters_spin_->setValue(4);
    connect(max_clusters_spin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SorterModuleWindow::onMaxClustersChanged);
    ctrl->addWidget(max_clusters_spin_);
    ctrl->addStretch(1);
    log_btn_ = new QPushButton(QStringLiteral("导出事件…"), control_bar);
    log_btn_->setToolTip(QStringLiteral("把之后每个放电的时间、通道、单元写进 CSV；停止时另存一份单元汇总表"));
    connect(log_btn_, &QPushButton::clicked, this, &SorterModuleWindow::onLogToggled);
    ctrl->addWidget(log_btn_);
    ctrl->addWidget(clear_btn_);  // 清除数据置于顶部最右
    root->addWidget(control_bar);

    // 放电自动录：条件满足时由 RHX 自己的触发录制写盘，触发前的数据一并保存。
    auto* record_bar = new QFrame(central);
    record_bar->setObjectName("ControlBar");
    auto* rec = new QHBoxLayout(record_bar);
    rec->setContentsMargins(8, 4, 8, 4);
    rec->setSpacing(6);
    auto spin = [&](int lo, int hi, int v, const QString& suffix) {
        auto* w = new QSpinBox(record_bar);
        w->setRange(lo, hi);
        w->setValue(v);
        w->setSuffix(suffix);
        return w;
    };
    rec->addWidget(new QLabel(QStringLiteral("放电自动录：半秒内至少"), record_bar));
    rec->addWidget(trig_channels_ = spin(1, 1024, 3, QStringLiteral(" 道")));
    rec->addWidget(new QLabel(QStringLiteral("各放电"), record_bar));
    rec->addWidget(trig_spikes_ = spin(1, 100, 3, QStringLiteral(" 次")));
    rec->addWidget(new QLabel(QStringLiteral("；连同触发前"), record_bar));
    rec->addWidget(pre_spin_ = spin(1, 30, 10, QStringLiteral(" 秒")));
    rec->addWidget(new QLabel(QStringLiteral("一起存，停止放电"), record_bar));
    rec->addWidget(post_spin_ = spin(1, 9999, 10, QStringLiteral(" 秒")));
    rec->addWidget(new QLabel(QStringLiteral("后收尾"), record_bar));
    record_btn_ = new QPushButton(QStringLiteral("开始等待放电"), record_bar);
    connect(record_btn_, &QPushButton::clicked, this, &SorterModuleWindow::onAutoRecord);
    rec->addWidget(record_btn_);
    record_label_ = new QLabel(record_bar);
    rec->addWidget(record_label_, 1);
    root->addWidget(record_bar);

    tabs_ = new QTabWidget(central);
    tabs_->setObjectName("RightTabs");
    multi_ = new app::MultiChannelPanel(state_, tabs_);
    row_view_ = new app::RowViewPanel(state_, tabs_);
    single_ = new app::SingleChannelPanel(state_, tabs_);
    raster_ = new app::RasterPanel(state_, tabs_);
    map_ = new app::MapPanel(state_, tabs_);
    tabs_->addTab(multi_, QStringLiteral("多通道视图"));
    tabs_->addTab(row_view_, QStringLiteral("逐通道视图"));
    tabs_->addTab(single_, QStringLiteral("单通道视图"));
    tabs_->addTab(raster_, QStringLiteral("点阵图"));
    tabs_->addTab(map_, QStringLiteral("电极图"));
    connect(multi_, &app::MultiChannelPanel::channelActivated, this, &SorterModuleWindow::openChannel);
    connect(raster_, &app::RasterPanel::channelActivated, this, &SorterModuleWindow::openChannel);
    connect(map_, &app::MapPanel::channelActivated, this, &SorterModuleWindow::openChannel);
    root->addWidget(tabs_, 1);

    auto* sb = new QStatusBar(this);
    setStatusBar(sb);
    coverage_label_ = new QLabel(sb);
    sb->addWidget(coverage_label_, 1);
    filter_label_ = new QLabel(sb);
    filter_label_->setToolTip(QStringLiteral("分选用的是 RHX 高频段数据，滤波在 RHX 主窗口的 BW 页设置。\n有 50 Hz 工频干扰时先在那里打开陷波"));
    fps_label_ = new QLabel(QStringLiteral("UI 刷新: 0.0 FPS"), sb);
    latency_label_ = new QLabel(QStringLiteral("分选延迟: 0.00 ms"), sb);
    dropped_label_ = new QLabel(QStringLiteral("丢块: 0"), sb);
    artifact_label_ = new QLabel(QStringLiteral("伪迹抑制: 0"), sb);
    active_ch_label_ = new QLabel(QStringLiteral("通道: 0"), sb);
    for (auto* w : {filter_label_, fps_label_, latency_label_, dropped_label_, artifact_label_, active_ch_label_})
        sb->addPermanentWidget(w);

    connect(threshold_mode_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int){ saveSettings(); });
    connect(multiplier_spin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double){ saveSettings(); });
    connect(threshold_spin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double){ saveSettings(); });
    connect(artifact_reject_check_, &QCheckBox::toggled, this, [this](bool){ saveSettings(); });
    connect(sorter_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int){ saveSettings(); });
    connect(max_clusters_spin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int){ saveSettings(); });

    updateAlgorithmControls();
}

void SorterModuleWindow::startSorting() {
    if (worker_ && worker_->running()) return;
    // 每个分选会话从空状态开始（与独立程序全新启动一致），避免重开窗时直接显示上次累积的
    // 波形/分选结果，看起来像没有预热逐渐填充的过程。
    layout_version_ = thread_->layoutVersion();
    state_->set_channels(thread_->channelNames(), thread_->sampleRate());
    worker_ = std::make_unique<app::Worker>(state_, std::make_unique<FifoBlockSource>(thread_));
    applySettings();
    worker_->start();
    timer_->start();
}

void SorterModuleWindow::stopSorting() {
    if (worker_ && worker_->log().active()) onLogToggled();  // 收尾并写单元汇总表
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
            if (waiting_) QMetaObject::invokeMethod(parentWidget(), "stopControllerSlot", Qt::QueuedConnection);
            close_confirmed_ = true;
            close();
        });
        close_box_ = box;
        show_without_blocking(box);
        return;
    }
    close_confirmed_ = false;
    for (auto* d : findChildren<QDialog*>()) d->close();  // 窗口关了，没处理完的对话框一并收掉
    stopSorting();
    QMainWindow::closeEvent(event);
}

void SorterModuleWindow::applySettings() {
    if (!worker_) return;
    worker_->set_threshold(static_cast<float>(threshold_spin_->value()));
    worker_->set_auto_threshold(threshold_mode_combo_->currentIndex() == 0);
    worker_->set_threshold_multiplier(static_cast<float>(multiplier_spin_->value()));
    worker_->set_sorter(method_, max_clusters_spin_->value());
    worker_->set_artifact_rejection(artifact_reject_check_->isChecked());
}

void SorterModuleWindow::loadSettings() {
    QSettings s(QStringLiteral("IntanRHX"), QStringLiteral("SpikeSort"));
    const QSignalBlocker b1(threshold_mode_combo_), b2(multiplier_spin_), b3(threshold_spin_),
        b4(artifact_reject_check_), b5(sorter_combo_), b6(max_clusters_spin_);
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
    method_ = sorter_combo_->currentIndex() == 1 ? sorter::ClusterMethod::Kmeans
              : (sorter_combo_->currentIndex() == 2 ? sorter::ClusterMethod::Bayes : sorter::ClusterMethod::Gmm);
    bool mad = threshold_mode_combo_->currentIndex() == 0;
    multiplier_spin_->setVisible(mad);
    threshold_spin_->setVisible(!mad);
    updateAlgorithmControls();
}

void SorterModuleWindow::saveSettings() {
    QSettings s(QStringLiteral("IntanRHX"), QStringLiteral("SpikeSort"));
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
}

void SorterModuleWindow::updateAlgorithmControls() {
    bool show = (sorter_combo_->currentData().toString() == "pca_kmeans");
    max_clusters_label_->setVisible(show);
    max_clusters_spin_->setVisible(show);
}

void SorterModuleWindow::onClear() {
    if (worker_) worker_->reset_data();
    else state_->clear();
    updateStatus();  // 底栏每秒才刷一次，这里立刻刷，免得还显示清除前的统计
}

void SorterModuleWindow::onThresholdModeChanged(int index) {
    bool mad = (index == 0);
    if (worker_) worker_->set_auto_threshold(mad);
    multiplier_spin_->setVisible(mad);
    threshold_spin_->setVisible(!mad);
}

void SorterModuleWindow::onMultiplierChanged(double v) {
    if (worker_) worker_->set_threshold_multiplier(static_cast<float>(v));
}

void SorterModuleWindow::onThresholdChanged(double v) {
    if (worker_) worker_->set_threshold(static_cast<float>(v));
    single_->set_threshold(static_cast<float>(v));
    row_view_->set_threshold(static_cast<float>(v));
}

void SorterModuleWindow::onSorterChanged(int index) {
    QString key = sorter_combo_->itemData(index).toString();
    if (key == "pca_kmeans") method_ = sorter::ClusterMethod::Kmeans;
    else if (key == "pca_bayes") method_ = sorter::ClusterMethod::Bayes;
    else method_ = sorter::ClusterMethod::Gmm;
    if (worker_) worker_->set_sorter(method_, max_clusters_spin_->value());
    updateAlgorithmControls();
    updateStatus();
}

void SorterModuleWindow::onMaxClustersChanged(int v) {
    if (worker_) worker_->set_sorter(method_, v);
    updateStatus();
}

void SorterModuleWindow::onArtifactToggled(bool on) {
    if (worker_) worker_->set_artifact_rejection(on);
}

// RHX 的采集循环跑在界面线程里：exec() 式的模态框会把它卡住，约 15 秒后缓冲区满、自动停录。
// 所以本模块的对话框都用 show_without_blocking()，不开嵌套事件循环，也不挡住 RHX 主窗口的停止按钮。
void SorterModuleWindow::notify(const QString& title, const QString& text) {
    auto* box = new QMessageBox(QMessageBox::Information, title, text, QMessageBox::Ok, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    show_without_blocking(box);
}

void SorterModuleWindow::openChannel(int ch) {
    single_->set_channel(ch);
    tabs_->setCurrentWidget(single_);
}

void SorterModuleWindow::syncLayout() {
    if (layout_version_ == thread_->layoutVersion()) return;
    layout_version_ = thread_->layoutVersion();
    const auto names = thread_->channelNames();
    if (names == state_->channel_names()) return;
    if (worker_ && worker_->log().active()) onLogToggled();  // 旧通道名的文件先收尾
    state_->set_channels(names, thread_->sampleRate());
    if (worker_) worker_->reset_data();  // 放在后面：重置后的段号要重新登记所用算法
}

// 事件导出：边分选边写 CSV。
void SorterModuleWindow::onLogToggled() {
    if (!worker_) return;
    app::SpikeLog& log = worker_->log();
    if (log.active()) {
        log.stop();
        const QFileInfo f(log_path_);
        if (!trigger_rows_.isEmpty()) {
            const QByteArray text = QStringLiteral("\uFEFF第几段,run,录音文件,零点_rhx_timestamp,零点_time_s\n%1").arg(trigger_rows_.join(QString())).toUtf8();
            std::FILE* side = open_for_write(f.absolutePath() + "/" + f.completeBaseName() + QStringLiteral("_录音对照.csv"));
            const bool ok = side && std::fwrite(text.constData(), 1, text.size(), side) == size_t(text.size());
            if (!side || std::fclose(side) != 0 || !ok)
                notify(QStringLiteral("录音对照表没有写成"), QStringLiteral("事件表已保存，但和自动录音文件的时间对照没有写下来。"));
        }
        const bool table = saveUnitTable(f.absolutePath() + "/" + f.completeBaseName() + QStringLiteral("_单元汇总.csv"));
        log_btn_->setText(QStringLiteral("导出事件…"));
        QString msg = QStringLiteral("已写 %1 个事件：%2").arg(log.written()).arg(f.fileName());
        if (log.dropped() > 0) msg += QStringLiteral("，另有 %1 个没写进去").arg(log.dropped());
        if (!table) msg += QStringLiteral("，单元汇总表没有写成");
        if (log.failed()) msg += QStringLiteral("，写盘出过错，文件可能不完整");
        record_label_->setText(msg);
        return;
    }
    const QString dir = QSettings(QStringLiteral("IntanRHX"), QStringLiteral("SpikeSort"))
                            .value("log_dir", QDir::homePath()).toString();
    if (file_dialog_) { file_dialog_->raise(); return; }
    auto* dialog = new QFileDialog(this, QStringLiteral("事件存到哪里"), dir, "CSV (*.csv)");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setDefaultSuffix("csv");
    dialog->selectFile("spikes_" + QDateTime::currentDateTime().toString("yyMMdd_HHmmss") + ".csv");
    connect(dialog, &QFileDialog::fileSelected, this, &SorterModuleWindow::startLog);
    file_dialog_ = dialog;
    show_without_blocking(dialog);
}

void SorterModuleWindow::startLog(const QString& path) {
    if (path.isEmpty() || !worker_ || worker_->log().active()) return;
    if (!worker_->log().start(open_for_write(path), state_->channel_names(), state_->sample_rate())) {
        notify(QStringLiteral("不能写文件"), QStringLiteral("打不开：%1").arg(path));
        return;
    }
    log_path_ = path;
    // 正在录的这一段早于导出开始，它的零点也要留着。
    if (!(waiting_ && rhx_->recording)) trigger_rows_.clear();
    QSettings(QStringLiteral("IntanRHX"), QStringLiteral("SpikeSort"))
        .setValue("log_dir", QFileInfo(path).absolutePath());
    log_btn_->setText(QStringLiteral("停止导出"));
}

// 触发录制的 .rhd 以触发时刻为 0 点，和事件表里的 RHX 时间戳差一个固定值，每段都不同，必须记下来才能对齐。
void SorterModuleWindow::onRecordingTriggered(qint64 rhxTimestamp, const QString& fileStamp, bool newSegment) {
    if (!waiting_) return;
    if (newSegment) {
        ++trigger_count_;
        if (!worker_ || !worker_->log().active()) trigger_rows_.clear();  // 没在导出时只需保留当前这一段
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

bool SorterModuleWindow::saveUnitTable(const QString& path) {
    return worker_->log().write_summary(open_for_write(path));
}

// 放电自动录：先设好触发前/后时长，再让 RHX 进入它自带的触发录制模式。
// 触发信号只在这一次采集期间有效（见 ControlWindow::sorterTriggeredRecordSlot），不会影响数字/模拟触发录制。
void SorterModuleWindow::onAutoRecord() {
    if (waiting_) {
        QMetaObject::invokeMethod(parentWidget(), "stopControllerSlot", Qt::QueuedConnection);
        return;  // 采集停下后由 finishAutoRecord 收尾
    }
    if (rhx_->running) {
        record_label_->setText(QStringLiteral("请先在 RHX 主窗口点停止，再点这里"));
        return;
    }
    if (!rhx_->filename->isValid()) {
        notify(QStringLiteral("还没有选文件名"),
               QStringLiteral("先在 RHX 主窗口点 Select Filename 选好存盘位置，再回来点这里。"));
        return;
    }
    if (rhx_->getFileFormatEnum() != FileFormatIntan && !rhx_->createNewDirectory->getValue()) {
        notify(QStringLiteral("后一次放电会盖掉前一次的录音"),
               QStringLiteral("现在的存盘格式每次都写同名文件，而自动录可能触发很多次。\n"
                              "请在 RHX 的 Select File Format 里改用 Intan 格式，或勾选每次新建目录，再回来点这里。"));
        return;
    }
    if (!worker_) return;
    if (trig_channels_->value() > state_->num_channels()) {
        notify(QStringLiteral("条件永远满足不了"),
               QStringLiteral("设的是至少 %1 道同时放电，但现在只有 %2 道。请把道数改小，再点这里。")
                   .arg(trig_channels_->value()).arg(state_->num_channels()));
        return;
    }
    saveSettings();
    rhx_->preTriggerBuffer->setValue(pre_spin_->value());
    rhx_->postTriggerBuffer->setValue(post_spin_->value());
    app::BurstConfig cfg;
    cfg.min_channels = trig_channels_->value();
    cfg.min_spikes = trig_spikes_->value();
    SystemState* rhx = rhx_;
    worker_->set_burst_trigger(true, cfg, [rhx](bool on) { rhx->sorterTriggerActive = on; });
    waiting_ = true;
    saw_running_ = false;
    trigger_count_ = 0;
    updateRecordState();
    // 这个调用要等采集停止才返回，所以排到事件循环里执行；返回就是这次自动录结束。
    QPointer<SorterModuleWindow> self(this);
    QWidget* control = parentWidget();
    QMetaObject::invokeMethod(control, [self, control] {
        QMetaObject::invokeMethod(control, "sorterTriggeredRecordSlot", Qt::DirectConnection);
        if (self) self->finishAutoRecord(self->saw_running_ ? QStringLiteral("采集已停止，不再等待放电")
                                                            : QStringLiteral("没有开始采集"));
    }, Qt::QueuedConnection);
}

void SorterModuleWindow::finishAutoRecord(const QString& note) {
    waiting_ = false;
    if (worker_) worker_->set_burst_trigger(false, {}, nullptr);
    updateRecordState();
    record_label_->setText(note);
}

void SorterModuleWindow::updateRecordState() {
    record_btn_->setText(waiting_ ? QStringLiteral("停止等待并停采") : QStringLiteral("开始等待放电"));
    for (QWidget* w : {static_cast<QWidget*>(trig_channels_), static_cast<QWidget*>(trig_spikes_),
                       static_cast<QWidget*>(pre_spin_), static_cast<QWidget*>(post_spin_)})
        w->setEnabled(!waiting_);
    if (!waiting_) return;
    if (rhx_->running) saw_running_ = true;
    if (rhx_->sorterTriggerArmed)
        record_label_->setText(rhx_->recording ? QStringLiteral("● 检测到放电，正在录第 %1 段").arg(trigger_count_)
                               : trigger_count_ > 0 ? QStringLiteral("○ 等待放电，已录 %1 段").arg(trigger_count_)
                                                    : QStringLiteral("○ 等待放电，还没有写盘"));
}

void SorterModuleWindow::updateStatus() {
    const app::GlobalStats g = state_->compute_stats();
    QString text = QStringLiteral("已算 %1 / %2 道（坏道 %3）· 分出 %4 个单元，合格 %5、暂定 %6 · 第 %7 段 %8 秒")
                                 .arg(g.valid_channels + g.abnormal_channels).arg(g.total_channels).arg(g.abnormal_channels)
                                 .arg(g.units_total).arg(g.units_good).arg(g.units_provisional).arg(g.segment).arg(g.seconds, 0, 'f', 0);
    if (g.seconds > 10 && g.total_spikes == 0) text += QStringLiteral(" · 没有检出放电，请检查阈值");
    coverage_label_->setText(text);
    if (worker_) {
        latency_label_->setText(QStringLiteral("分选延迟: %1 ms · 积压 %2 块")
                                    .arg(worker_->latency_ms(), 0, 'f', 2).arg(worker_->queued()));
        const qint64 lost = worker_->dropped();
        dropped_label_->setText(lost > 0 ? QStringLiteral("<b>⚠ 丢块: %1，分选没跟上</b>").arg(lost) : QStringLiteral("丢块: 0"));
        artifact_label_->setText(QStringLiteral("伪迹抑制: %1").arg(worker_->artifacts_suppressed()));
        if (worker_->log().active())
            log_btn_->setText(QStringLiteral("停止导出（%1）").arg(worker_->log().written()));
    }
    active_ch_label_->setText(QStringLiteral("通道: %1").arg(g.total_channels));
    const double notch = rhx_->notchFreq->getNumericValue();
    filter_label_->setText(QStringLiteral("高通 %1 Hz · 陷波 %2")
                               .arg(rhx_->highSWCutoffFreq->getValue(), 0, 'f', 0)
                               .arg(notch > 0 ? QStringLiteral("%1 Hz").arg(notch, 0, 'f', 0) : QStringLiteral("关")));
}

void SorterModuleWindow::onTick() {
    syncLayout();
    QWidget* cur = tabs_->currentWidget();
    if (cur == multi_) multi_->refresh();
    else if (cur == row_view_) row_view_->refresh();
    else if (cur == single_) single_->refresh();
    else if (cur == raster_) raster_->refresh();
    else if (cur == map_) map_->refresh();

    fps_frames_++;
    const qint64 elapsed = fps_timer_.elapsed();
    if (elapsed >= 1000) {
        fps_label_->setText(QStringLiteral("UI 刷新: %1 FPS").arg(fps_frames_ * 1000.0 / elapsed, 0, 'f', 1));
        updateStatus();
        updateRecordState();
        fps_frames_ = 0;
        fps_timer_.restart();
    }
}

}  // namespace spikesort
