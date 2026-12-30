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
#include <QStyleFactory>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QCloseEvent>

#include "fifo_block_source.h"
#include "multi_channel_panel.h"
#include "row_view_panel.h"
#include "single_channel_panel.h"
#include "sorterdatathread.h"
#include "theme.h"

namespace spikesort {

static QFrame* vsep() {
    auto* s = new QFrame();
    s->setFrameShape(QFrame::VLine);
    s->setStyleSheet(QString("color:%1;").arg(app::theme::BORDER_COLOR));
    return s;
}

SorterModuleWindow::SorterModuleWindow(std::shared_ptr<app::StateStore> state,
                                     SorterDataThread* thread, QWidget* parent)
    : QMainWindow(parent), state_(std::move(state)), thread_(thread) {
    setupUi();
    loadSettings();
    setStyleSheet(app::theme::light_stylesheet());
    setWindowTitle(QStringLiteral("Spike Sort — 实时分选"));
    resize(1280, 800);
    // 用原生 Windows 风格（与独立程序一致），覆盖 RHX 全局的 Fusion。
    setStyle(QStyleFactory::create("windowsvista"));

    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &SorterModuleWindow::onTick);
    timer_->start(40);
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
    threshold_mode_combo_->setStyle(QStyleFactory::create("windowsvista"));
    threshold_mode_combo_->addItem(QStringLiteral("NSD倍数"), 0);
    threshold_mode_combo_->addItem(QStringLiteral("固定值"), 1);
    connect(threshold_mode_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SorterModuleWindow::onThresholdModeChanged);
    ctrl->addWidget(threshold_mode_combo_);

    multiplier_spin_ = new QDoubleSpinBox(control_bar);
    multiplier_spin_->setRange(0.5, 10.0);
    multiplier_spin_->setSingleStep(0.5);
    multiplier_spin_->setDecimals(1);
    multiplier_spin_->setValue(3.5);
    multiplier_spin_->setSuffix(QStringLiteral(" ×NSD"));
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
    connect(artifact_reject_check_, &QCheckBox::toggled, this, &SorterModuleWindow::onArtifactToggled);
    ctrl->addWidget(artifact_reject_check_);

    ctrl->addWidget(vsep());

    ctrl->addWidget(new QLabel(QStringLiteral("分选算法："), control_bar));
    sorter_combo_ = new QComboBox(control_bar);
    sorter_combo_->setStyle(QStyleFactory::create("windowsvista"));
    sorter_combo_->addItem(QStringLiteral("PCA + GMM"), QStringLiteral("pca_gmm"));
    sorter_combo_->addItem(QStringLiteral("PCA + K-means"), QStringLiteral("pca_kmeans"));
    sorter_combo_->addItem(QStringLiteral("PCA + Bayesian EM"), QStringLiteral("pca_bayes"));
    connect(sorter_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SorterModuleWindow::onSorterChanged);
    ctrl->addWidget(sorter_combo_);

    ctrl->addWidget(new QLabel(QStringLiteral("分选模式："), control_bar));
    mode_combo_ = new QComboBox(control_bar);
    mode_combo_->setStyle(QStyleFactory::create("windowsvista"));
    mode_combo_->addItem(QStringLiteral("单通道"));
    mode_combo_->addItem(QStringLiteral("四通道联合"));
    mode_combo_->setMinimumWidth(80);
    connect(mode_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (worker_) worker_->set_spatial_mode(idx == 1);
    });
    ctrl->addWidget(mode_combo_);

    max_clusters_label_ = new QLabel(QStringLiteral("最大聚类数："), control_bar);
    ctrl->addWidget(max_clusters_label_);
    max_clusters_spin_ = new QSpinBox(control_bar);
    max_clusters_spin_->setRange(1, 8);
    max_clusters_spin_->setValue(4);
    connect(max_clusters_spin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SorterModuleWindow::onMaxClustersChanged);
    ctrl->addWidget(max_clusters_spin_);
    ctrl->addStretch(1);
    ctrl->addWidget(clear_btn_);  // 清除数据置于顶部最右
    root->addWidget(control_bar);

    tabs_ = new QTabWidget(central);
    tabs_->setObjectName("RightTabs");
    multi_ = new app::MultiChannelPanel(state_, tabs_);
    row_view_ = new app::RowViewPanel(state_, tabs_);
    single_ = new app::SingleChannelPanel(state_, tabs_);
    tabs_->addTab(multi_, QStringLiteral("多通道视图"));
    tabs_->addTab(row_view_, QStringLiteral("逐通道视图"));
    tabs_->addTab(single_, QStringLiteral("单通道视图"));
    root->addWidget(tabs_, 1);

    auto* sb = new QStatusBar(this);
    setStatusBar(sb);
    fps_label_ = new QLabel(QStringLiteral("UI 刷新: 0.0 FPS"), sb);
    latency_label_ = new QLabel(QStringLiteral("分选延迟: 0.00 ms"), sb);
    dropped_label_ = new QLabel(QStringLiteral("丢帧数: 0"), sb);
    artifact_label_ = new QLabel(QStringLiteral("伪迹抑制: 0"), sb);
    active_ch_label_ = new QLabel(QStringLiteral("通道: 0"), sb);
    for (auto* w : {fps_label_, latency_label_, dropped_label_, artifact_label_, active_ch_label_})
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
    state_->clear();
    worker_ = std::make_unique<app::Worker>(state_, std::make_unique<FifoBlockSource>(thread_));
    applySettings();
    worker_->start();
}

void SorterModuleWindow::stopSorting() {
    if (worker_) worker_->stop();
}

void SorterModuleWindow::closeEvent(QCloseEvent* event) {
    stopSorting();
    QMainWindow::closeEvent(event);
}

void SorterModuleWindow::applySettings() {
    if (!worker_) return;
    worker_->set_threshold(static_cast<float>(threshold_spin_->value()));
    worker_->set_auto_threshold(threshold_mode_combo_->currentIndex() == 0);
    worker_->set_threshold_multiplier(static_cast<float>(multiplier_spin_->value()));
    worker_->set_spatial_mode(mode_combo_->currentIndex() == 1);
    worker_->set_sorter(method_, max_clusters_spin_->value());
    worker_->set_artifact_rejection(artifact_reject_check_->isChecked());
}

void SorterModuleWindow::loadSettings() {
    QSettings s(QStringLiteral("IntanRHX"), QStringLiteral("SpikeSort"));
    const QSignalBlocker b1(threshold_mode_combo_), b2(multiplier_spin_), b3(threshold_spin_),
        b4(artifact_reject_check_), b5(sorter_combo_), b6(max_clusters_spin_);
    threshold_mode_combo_->setCurrentIndex(s.value("threshold_mode", 0).toInt());
    multiplier_spin_->setValue(s.value("multiplier", 3.5).toDouble());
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
}

void SorterModuleWindow::updateAlgorithmControls() {
    bool show = (sorter_combo_->currentData().toString() == "pca_kmeans");
    max_clusters_label_->setVisible(show);
    max_clusters_spin_->setVisible(show);
}

void SorterModuleWindow::onClear() {
    state_->clear();
    if (worker_) worker_->reset_data();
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
}

void SorterModuleWindow::onMaxClustersChanged(int v) {
    if (worker_) worker_->set_sorter(method_, v);
}

void SorterModuleWindow::onArtifactToggled(bool on) {
    if (worker_) worker_->set_artifact_rejection(on);
}

void SorterModuleWindow::onTick() {
    QWidget* cur = tabs_->currentWidget();
    if (cur == multi_) multi_->refresh();
    else if (cur == row_view_) row_view_->refresh();
    else if (cur == single_) single_->refresh();

    fps_frames_++;
    qint64 elapsed = fps_timer_.elapsed();
    if (elapsed >= 1000) {
        double fps = fps_frames_ * 1000.0 / static_cast<double>(elapsed);
        fps_label_->setText(QStringLiteral("UI 刷新: %1 FPS").arg(fps, 0, 'f', 1));
        if (worker_) {
            latency_label_->setText(QStringLiteral("分选延迟: %1 ms").arg(worker_->latency_ms(), 0, 'f', 2));
            dropped_label_->setText(QStringLiteral("丢帧数: %1").arg(worker_->dropped()));
            artifact_label_->setText(QStringLiteral("伪迹抑制: %1").arg(worker_->artifacts_suppressed()));
        }
        active_ch_label_->setText(QStringLiteral("通道: %1").arg(state_->num_channels()));
        fps_frames_ = 0;
        fps_timer_.restart();
    }
}

}  // namespace spikesort
