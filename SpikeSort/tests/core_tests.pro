# Windows：qmake core_tests.pro && nmake && release\\core_tests.exe（可带组名，--list 列出全部组）
TEMPLATE = app
CONFIG += console c++17
CONFIG -= qt app_bundle
INCLUDEPATH += ../core/include ../core/third_party/eigen ../app $$PWD/../../Engine/Processing
SOURCES += core_tests.cpp analysis_tests.cpp $$files(../core/src/*.cpp) \
    ../app/state_store.cpp ../app/worker.cpp ../app/spike_log.cpp ../app/channel_map.cpp ../app/analysis.cpp
win32-msvc*: QMAKE_CXXFLAGS += /utf-8
