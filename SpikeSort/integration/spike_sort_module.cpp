#include "spike_sort_module.h"

#include <QAction>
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
    // Worker 析构时仍会通过 FifoBlockSource 访问读线程，先销毁窗口及其 Worker。
    delete window_.data();
    // 随后 thread_ 自动析构，由 ~SorterDataThread() 执行 stopThread() 和 wait()。
}

void SpikeSortModule::shutdown(ControllerInterface* ci) {
    if (!inst_ || inst_->ci_ != ci) return;
    delete std::exchange(inst_, nullptr);
}

SpikeSortModule* SpikeSortModule::instance() {
    if (!inst_) inst_ = new SpikeSortModule();
    return inst_;
}

QAction* SpikeSortModule::menuAction(ControllerInterface* ci, SystemState* state, QWidget* parent) {
    SpikeSortModule* m = instance();
    m->ci_ = ci;
    m->sysState_ = state;
    m->parentWidget_ = parent;
    m->ensureThread();
    QAction* act = new QAction(tr("Spike Sort"), parent);
    connect(act, &QAction::triggered, m, &SpikeSortModule::showWindow);
    return act;
}

void SpikeSortModule::ensureThread() {
    if (thread_) return;
    thread_ = std::make_unique<SorterDataThread>(ci_->getWaveformFifo(), sysState_, nullptr);
    state_ = std::make_shared<app::StateStore>(thread_->numChannels());
    thread_->start();  // 常驻：未开窗时 dummy-drain
}

void SpikeSortModule::showWindow() {
    if (!window_) {
        window_ = new SorterModuleWindow(state_, thread_.get(), parentWidget_);
    }
    window_->show();
    window_->raise();
    window_->activateWindow();
    window_->startSorting();
}

}  // namespace spikesort
