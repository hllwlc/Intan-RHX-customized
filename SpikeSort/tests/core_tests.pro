# Windows：qmake core_tests.pro && nmake && release\core_tests.exe
TEMPLATE = app
CONFIG += console c++17
CONFIG -= qt app_bundle
INCLUDEPATH += ../core/include ../core/third_party/eigen ../app
SOURCES += core_tests.cpp $$files(../core/src/*.cpp) \
    ../app/state_store.cpp ../app/worker.cpp ../app/spike_log.cpp ../app/channel_map.cpp
win32-msvc*: QMAKE_CXXFLAGS += /utf-8
