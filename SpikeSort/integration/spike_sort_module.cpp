#include "spike_sort_module.h"

#include <QAction>
#include <QCoreApplication>
#include <QWidget>
#include <utility>

#include "controllerinterface.h"
#include "state_store.h"
#include "sorterdatathread.h"
#include "sortermodulewindow.h"

namespace spikesort {

SpikeSortModule* SpikeSortModule::inst_ = nullptr;

SpikeSortModule::SpikeSortModule(QObject* parent) : QObject(parent) {}

SpikeSortModule::~SpikeSortModule() {
    // Worker 析构时仍会通过 FifoBlockSource 访问读线程，先销毁窗口及其 Worker，再停读线程。
    delete window_.data();
    stopThreads();
}

void SpikeSortModule::shutdown(ControllerInterface* ci) {
    if (!inst_ || inst_->ci_ != ci) return;
    delete std::exchange(inst_, nullptr);
}

void SpikeSortModule::shutdown(ControllerInterface* ci) {
    if (!inst_ || inst_->ci_ != ci) return;
    inst_->stopThreads();
    delete inst_->window_.data();
    delete std::exchange(inst_, nullptr);
}

SpikeSortModule* SpikeSortModule::instance() {
    if (!inst_) inst_ = new SpikeSortModule();
    return inst_;
}

void SpikeSortModule::attach(ControllerInterface* ci, SystemState* state, QWidget* parent) {
    SpikeSortModule* m = instance();
    m->ci_ = ci;
    m->sysState_ = state;
    m->parentWidget_ = parent;
    m->ensureThread();
}

QAction* SpikeSortModule::menuAction() {
    SpikeSortModule* m = instance();
    QAction* act = new QAction(tr("Spike Sort"), m->parentWidget_);
    connect(act, &QAction::triggered, m, &SpikeSortModule::showWindow);
    return act;
}

void SpikeSortModule::ensureThread() {
    if (thread_) return;
    thread_ = std::make_unique<SorterDataThread>(ci_->getWaveformFifo(), sysState_, nullptr);
    state_ = std::make_shared<app::StateStore>(thread_->numChannels());
    state_->set_channels(thread_->channelNames(), thread_->sampleRate());
    // 重新扫描头台后刷新通道名和缓冲地址（同样道数换端口也会触发）。
    connect(ci_, &ControllerInterface::rescanFinished, this, [this] { if (thread_) thread_->refreshLayout(); });
    // aboutToQuit 在事件循环结束时发出，早于 BoardSelectDialog 释放 ControllerInterface。
    connect(qApp, &QCoreApplication::aboutToQuit, this, &SpikeSortModule::stopThreads);
    thread_->start();  // 常驻：未开窗时 dummy-drain
}

void SpikeSortModule::stopThreads() {
    if (window_) window_->stopSorting();
    if (thread_) {
        thread_->stopThread();
        thread_->wait();
    }
}

void SpikeSortModule::showWindow() {
    if (!window_) {
        window_ = new SorterModuleWindow(state_, thread_.get(), sysState_, parentWidget_);
        connect(ci_->saveThread(), &SaveToDiskThread::sorterTriggerRecorded, window_, &SorterModuleWindow::onRecordingTriggered,
                Qt::QueuedConnection);
        connect(ci_, &ControllerInterface::haveStopped, window_, &SorterModuleWindow::onControllerStopped);
        connect(ci_->saveThread(), &SaveToDiskThread::diskSpace, window_, &SorterModuleWindow::onDiskSpace, Qt::QueuedConnection);
        connect(ci_->saveThread(), &SaveToDiskThread::error, window_, &SorterModuleWindow::onSaveError, Qt::QueuedConnection);
    }
    window_->show();
    window_->raise();
    window_->activateWindow();
    window_->startSorting();
}

}  // namespace spikesort
