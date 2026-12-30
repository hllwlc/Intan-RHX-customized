# SpikeSort 自包含子工程：由 IntanRHX.pro 通过 include() 挂载。
# 所有路径相对本文件（$$PWD），文件夹可整体移动；日常分选迭代只改本文件夹。
# RHX 核心头（waveformfifo.h/systemstate.h/controllerinterface.h 等）的 INCLUDEPATH
# 由主工程 IntanRHX.pro 提供，本文件被 include 后自动继承。

INCLUDEPATH += $$PWD/core/include \
               $$PWD/core/third_party/eigen \
               $$PWD/app \
               $$PWD/integration

SOURCES += \
    $$PWD/core/src/detector.cpp \
    $$PWD/core/src/rolling_model.cpp \
    $$PWD/core/src/model_fit.cpp \
    $$PWD/core/src/online_sorter.cpp \
    $$PWD/app/state_store.cpp \
    $$PWD/app/spike_log.cpp \
    $$PWD/app/channel_map.cpp \
    $$PWD/app/raster_panel.cpp \
    $$PWD/app/map_panel.cpp \
    $$PWD/app/worker.cpp \
    $$PWD/app/analysis.cpp \
    $$PWD/app/hud.cpp \
    $$PWD/app/plots.cpp \
    $$PWD/app/array_scene.cpp \
    $$PWD/app/live_raster.cpp \
    $$PWD/app/overview_panel.cpp \
    $$PWD/app/unit_panel.cpp \
    $$PWD/app/response_panel.cpp \
    $$PWD/app/spectrum_panel.cpp \
    $$PWD/app/report.cpp \
    $$PWD/app/multi_channel_panel.cpp \
    $$PWD/app/single_channel_panel.cpp \
    $$PWD/app/row_view_panel.cpp \
    $$PWD/integration/sorterdatathread.cpp \
    $$PWD/integration/spike_sort_module.cpp \
    $$PWD/integration/sortermodulewindow.cpp

HEADERS += \
    $$PWD/core/include/sorter/types.h \
    $$PWD/core/include/sorter/detector.h \
    $$PWD/core/include/sorter/rolling_model.h \
    $$PWD/core/include/sorter/model_fit.h \
    $$PWD/core/include/sorter/online_sorter.h \
    $$PWD/core/include/sorter/thread_pool.h \
    $$PWD/app/block_source.h \
    $$PWD/app/state_store.h \
    $$PWD/app/analysis.h \
    $$PWD/app/hud.h \
    $$PWD/app/settings.h \
    $$PWD/app/plots.h \
    $$PWD/app/array_scene.h \
    $$PWD/app/live_raster.h \
    $$PWD/app/overview_panel.h \
    $$PWD/app/unit_panel.h \
    $$PWD/app/response_panel.h \
    $$PWD/app/spectrum_panel.h \
    $$PWD/app/report.h \
    $$PWD/app/spike_log.h \
    $$PWD/app/burst_trigger.h \
    $$PWD/app/clock_unwrap.h \
    $$PWD/app/channel_map.h \
    $$PWD/app/raster_panel.h \
    $$PWD/app/map_panel.h \
    $$PWD/app/worker.h \
    $$PWD/app/theme.h \
    $$PWD/app/multi_channel_panel.h \
    $$PWD/app/single_channel_panel.h \
    $$PWD/app/row_view_panel.h \
    $$PWD/integration/fifo_block_source.h \
    $$PWD/integration/sorterdatathread.h \
    $$PWD/integration/spike_sort_module.h \
    $$PWD/integration/sortermodulewindow.h

# 源码含中文注释，MSVC 需 /utf-8。
win32-msvc*: QMAKE_CXXFLAGS += /utf-8
