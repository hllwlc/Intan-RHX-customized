//------------------------------------------------------------------------------
//
//  Intan Technologies RHX Data Acquisition Software
//  Version 3.5.2
//
//  Copyright (c) 2020-2026 Intan Technologies
//
//  This file is part of the Intan Technologies RHX Data Acquisition Software.
//
//  This program is free software: you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published
//  by the Free Software Foundation, either version 3 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program.  If not, see <https://www.gnu.org/licenses/>.
//
//  This software is provided 'as-is', without any express or implied warranty.
//  In no event will the authors be held liable for any damages arising from
//  the use of this software.
//
//  See <https://www.intantech.com> for documentation and product information.
//
//------------------------------------------------------------------------------
#include <QElapsedTimer>
#include <QFileInfo>
#include <QStorageInfo>
#include "abstractrhxcontroller.h"
#include "intanfilesavemanager.h"
#include "filepersignaltypesavemanager.h"
#include "fileperchannelsavemanager.h"
#include "savefile.h"
#include "savetodiskthread.h"

SaveToDiskThread::SaveToDiskThread(WaveformFifo* waveformFifo_, SystemState* state_, QObject *parent) :
    QThread(parent),
    waveformFifo(waveformFifo_),
    state(state_),
    saveManager(nullptr)
{
    keepGoing = false;
    stopThread = false;

    connect(parent, SIGNAL(rescanFinished()), this, SLOT(updateTriggerWaveformPointers()));
}

SaveToDiskThread::~SaveToDiskThread()
{
    deleteSaveManager();
}

void SaveToDiskThread::deleteSaveManager()
{
    std::lock_guard<std::mutex> lock(saveManagerMutex);
    if (!saveManager) return;
    saveManager->closeAllSaveFiles();
    delete saveManager;
    saveManager = nullptr;
}

void SaveToDiskThread::updateTriggerWaveformPointers()
{
    boardDigitalInWaveform = waveformFifo->getDigitalWaveformPointer("DIGITAL-IN-WORD");
    boardAdcWaveform.resize(AbstractRHXController::numAnalogIO(state->getControllerTypeEnum(), state->expanderConnected->getValue()));
    for (int i = 0; i < (int) boardAdcWaveform.size(); ++i) {
        boardAdcWaveform[i] = waveformFifo->getAnalogWaveformPointer("ANALOG-IN-" +
                                                                     AbstractRHXController::getAnalogIOChannelNumber(state->getControllerTypeEnum(), i));
    }
}

void SaveToDiskThread::run()
{
    const int NumSamples = RHXDataBlock::samplesPerDataBlock(state->getControllerTypeEnum());
    double bytesPerMinute = 0.0;    // exceeds the range of int at 1024 channels, 30 kS/s
    const QString writeErrorMessage = tr("<b>Recording stopped: cannot write to disk / 写盘失败，已停止录音</b>"
                                         "<p>The disk may be full or disconnected. Data recorded earlier is on disk, but the last moments (or the last minute, if the drive was unplugged) may be missing.</p>"
                                         "<p>录音盘可能满了或者断开了。前面录的数据在盘上，但最后一小段可能没写进去；拔掉过硬盘的话请检查文件能否打开。请换一个盘或腾出空间后再录。</p>");
    bool writeErrorReported = false;    // Report once per recording.
    auto reportWriteFailure = [&](bool stopRun) {
        if (!SaveFile::takeWriteFailure() || writeErrorReported) return;
        writeErrorReported = true;
        emit error(writeErrorMessage);
        if (stopRun) emit sendSetCommand("RunMode", "Stop");
    };
    const QString saveFileErrorMessage = "Could not open save file(s). Please check that the provided filename is valid, the provided path location exists, and that the location doesn't require elevated permissions to write to.";
    // Live notes are written on the GUI thread, so files are opened and closed under the lock.
    auto openFiles = [&] { std::lock_guard<std::mutex> lock(saveManagerMutex); return saveManager->openAllSaveFiles(); };
    auto closeFiles = [&] { std::lock_guard<std::mutex> lock(saveManagerMutex); saveManager->closeAllSaveFiles(); };
    updateTriggerWaveformPointers();

    while (!stopThread) {
        bool isRecording = false;

        totalRecordedSamples = 0;
        int64_t totalSamplesInFile = 0;
        //int64_t totalBytesWritten = 0;

        int64_t blocksWritten = 0;
        qint64 sorterTimeStampOffset = 0;

        double glitchIgnoreInSeconds = 0.2;     // time period following trigger in which glitches in trigger are ignored
        int glitchThreshold = ceil(glitchIgnoreInSeconds * state->sampleRate->getNumericValue());

//        QElapsedTimer loopTimer, workTimer, reportTimer;
        QElapsedTimer statusBarUpdateTimer;

        if (keepGoing || (phase == Phase::Requested && needsData)) {    // Even if stopped again in the meantime
            phase = Phase::Running;
            // Read once keepGoing is set, i.e. when everything about this run has been decided.
            digitalTrigger = state->triggerSource->getValue().left(3).toUpper() == "DIG";
            triggerChannel = (int) state->triggerSource->getNumericValue();
            triggerOnHigh = state->triggerPolarity->getValue() == "High";
            analogTriggerThreshold = state->triggerAnalogVoltageThreshold->getValue();
            sorterRun = state->sorterTriggerArmed;
            bool triggered = false;     // In a trigger, or in the pause after one.  The stop command clears state->triggered.
            writeErrorReported = false;
            int triggerBeginCounter = 0;    // used to ignore glitches shortly after trigger is activated
            int triggerEndCounter = 0;      // used to time postTriggerBuffer
            int triggerEndSamples = ceil(state->postTriggerBuffer->getValue() * state->sampleRate->getNumericValue());

//            loopTimer.start();
//            workTimer.start();
//            reportTimer.start();
            statusBarUpdateTimer.start();
            // After a stop request, keep going until everything already in the FIFO is on disk; otherwise a slow drive would
            // cost the last part of the recording, or a burst that the sorter has already reported.
            while (!stopThread) {
                const bool draining = !keepGoing;   // Set after all other threads have finished: no more data will come.
                if (draining && (writeErrorReported || !(isRecording || sorterRun || manualRecording))) break;
//                workTimer.restart();
                int64_t playbackBlocks = state->getPlaybackBlocks();
                bool lastRead = draining || (playbackBlocks - blocksWritten) == 1;
                //bool lastRead = true;

                if (!isRecording && manualRecording) {     // Manual start recording.
                    manualRecording = false;
//                    cout << "MANUAL START RECORD" << EndOfLine;
                    SaveFile::takeWriteFailure();   // Forget any failure left over from the previous recording.
                    writeErrorReported = false;
                    if (!openFiles()) {
                        emit error(saveFileErrorMessage);
                        emit sendSetCommand("RunMode", "Stop");
                        keepGoing = false;  // Go idle; ending the thread would leave ControllerInterface with a deleted object and crash the next run.
                        break;
                    } else {
                        isRecording = true;
                        totalRecordedSamples = 0;
                        totalSamplesInFile = 0;
                        // totalBytesWritten = 0;
                        bytesPerMinute = saveManager->bytesPerMinute();
                    }
                }

                //qDebug() << "Here. playbackBlocks: " << playbackBlocks << " total data blocks written: " << blocksWritten << " lastRead: " << lastRead;
                if (waveformFifo->requestReadNewData(WaveformFifo::ReaderDisk, NumSamples, lastRead)) {
                    blocksWritten++;
                    // The stop command clears triggerSet, but bursts reported before it still have to be recorded.
                    if (!isRecording && !triggered && (sorterRun || state->triggerSet)) {

                        // Watch for trigger begin event.
                        setStatusBarWaitForTrigger();
                        int triggerTimeIndex = findTrigger(NumSamples, FindTriggerBegin);
                        bool triggerBeginFound = triggerTimeIndex != NoTrigger;

                        if (triggerBeginFound) {    // Triggered start recording.
//                            cout << "TRIGGER BEGIN FOUND" << endl;
                            if (state->playTriggerSound->getValue()) {
                                emit triggerStart();
                            }
                            triggered = needsData = true;
                            state->triggered = state->running.load();
                            state->triggerSet = false;
                            state->recording = state->running.load();
                            SaveFile::takeWriteFailure();
                            writeErrorReported = false;
                            if (!openFiles()) {
                                emit error(saveFileErrorMessage);
                                emit sendSetCommand("RunMode", "Stop");
                                keepGoing = false;  // Go idle; ending the thread would leave ControllerInterface with a deleted object and crash the next run.
                                waveformFifo->freeOldData(WaveformFifo::ReaderDisk);
                                break;
                            } else {
                                isRecording = true;
                                triggerBeginCounter = (std::max)(0, -triggerTimeIndex);
                                triggerEndCounter = 0;
                                totalRecordedSamples = 0;
                                totalSamplesInFile = 0;
                                // totalBytesWritten = 0;
                                bytesPerMinute = saveManager->bytesPerMinute();

                                // A late sorter trigger may be older than the memory of the FIFO, so do not look it up there.
                                const uint32_t triggerTimeStamp = waveformFifo->getTimeStamp(WaveformFifo::ReaderDisk, (std::max)(0, triggerTimeIndex)) +
                                        (uint32_t) (std::min)(0, triggerTimeIndex);
                                saveManager->setTimeStampOffset(triggerTimeStamp);
                                if (sorterRun) {
                                    sorterTimeStampOffset = (qint32) triggerTimeStamp;
                                    emit sorterTriggerRecorded(sorterTimeStampOffset, saveManager->saveFileDateTimeStamp(), true);
                                }
                                int preTriggerBufferSamples =
                                        ceil(((double) state->preTriggerBuffer->getValue()) *
                                             state->sampleRate->getNumericValue());
                                int preTriggerIndex = triggerTimeIndex - preTriggerBufferSamples;

                                if (saveManager->mustSaveCompleteDataBlocks()) {
                                    // Round down to nearest data block boundary.
                                    int numWholeDataBlocks = floor((double)preTriggerIndex /
                                                                   (double)RHXDataBlock::samplesPerDataBlock(state->getControllerTypeEnum()));
                                    preTriggerIndex = numWholeDataBlocks * RHXDataBlock::samplesPerDataBlock(state->getControllerTypeEnum());
                                }

                                // If we don't have all the requested pre-trigger data in memory, just save what we have.
                                if (-preTriggerIndex > waveformFifo->numWordsInMemory(WaveformFifo::ReaderDisk)) {
                                    preTriggerIndex = -waveformFifo->numWordsInMemory(WaveformFifo::ReaderDisk);
                                    if (saveManager->mustSaveCompleteDataBlocks()) {
                                        // Round up to nearest data block boundary
                                        int numWholeDataBlocks = ceil((double)preTriggerIndex /
                                                                      (double)RHXDataBlock::samplesPerDataBlock(state->getControllerTypeEnum()));
                                        preTriggerIndex = numWholeDataBlocks * RHXDataBlock::samplesPerDataBlock(state->getControllerTypeEnum());
                                    }
                                }

                                // Save pre-trigger data.
                                saveManager->writeToSaveFiles(-preTriggerIndex, preTriggerIndex);
                            }
                        }
                    }

                    if (isRecording) {
                        // Save new data to disk.
                        int64_t totalBytesWritten = saveManager->writeToSaveFiles(NumSamples);
                        reportWriteFailure(true);   // Without this, RHX keeps showing "recording" while every new sample is lost.
                        if (statusBarUpdateTimer.elapsed() >= 250) {  // Update status bar every 250 msec.
                            setStatusBarRecording(bytesPerMinute, saveManager->saveFileDateTimeStamp(), totalBytesWritten);
                            statusBarUpdateTimer.restart();
                        }

                        if (triggered) {     // A trigger has been found and we are recording
                            if (triggerEndCounter == 0) {   // No end trigger has yet been found
                                triggerBeginCounter += NumSamples;
                                if (triggerBeginCounter > glitchThreshold) {
                                    // Watch for trigger end event.
                                    int triggerTimeIndex = findTrigger(NumSamples, FindTriggerEnd);
                                    bool triggerEndFound = triggerTimeIndex != NoTrigger;
                                    if (triggerEndFound) {
//                                        cout << "TRIGGER END FOUND" << endl;
                                        triggerEndCounter += NumSamples - triggerTimeIndex; // Trigger end found; start counting.
                                    }
                                }
                            } else {    // Trigger end has previously been found; keep counting.
                                if (findTrigger(NumSamples, FindTriggerBegin) != NoTrigger) {
                                    triggerEndCounter = 0;  // Ignore brief trigger-off events
//                                    cout << "TRIGGER REASSERTED" << endl;
                                } else {
                                    triggerEndCounter += NumSamples;
                                }
                            }
                            if (triggerEndCounter > triggerEndSamples) {    // We have recorded sufficient post-trigger samples.
//                                cout << "CLOSING TRIGGERED FILE" << endl;
                                state->triggerSet = false;
                                state->recording = false;
                                closeFiles();
                                isRecording = false;
                                needsData = sorterRun;
                                reportWriteFailure(true);   // The last buffer is only written when files are closed.

                                if (state->playTriggerSound->getValue()) {
                                    emit triggerEnd();
                                }
                            }
                        }

                        if (isRecording) {
                            totalRecordedSamples += NumSamples;
                            totalSamplesInFile += NumSamples;
                            if (saveManager->maxSamplesInFile() > 0) {
                                if (totalSamplesInFile >= saveManager->maxSamplesInFile()) {  // Time limit reached.  Start new file.
//                                    cout << "TIME LIMIT REACHED; STARTING NEW FILE" << endl;
                                    closeFiles();
                                    reportWriteFailure(true);
                                    if (!openFiles()) {
                                        emit error(saveFileErrorMessage);
                                        emit sendSetCommand("RunMode", "Stop");
                                        keepGoing = false;  // Go idle; ending the thread would leave ControllerInterface with a deleted object and crash the next run.
                                        isRecording = false;
                                        waveformFifo->freeOldData(WaveformFifo::ReaderDisk);
                                        break;
                                    } else {
                                        totalSamplesInFile = 0;
                                        bytesPerMinute = saveManager->bytesPerMinute();
                                        if (sorterRun && triggered) {
                                            emit sorterTriggerRecorded(sorterTimeStampOffset, saveManager->saveFileDateTimeStamp(), false);
                                        }
                                    }
                                }
                            }
                        }

                    } else if (triggered) {   // Ignore glitches immediately after trigger end.
                        triggerEndCounter += NumSamples;
                        if (triggerEndCounter > triggerEndSamples + glitchThreshold) {  // Retriggered
//                            cout << "RETRIGGERED" << endl;
                            triggered = state->triggered = false;
                            state->triggerSet = state->running.load();
                            triggerEndCounter = 0;
                        }
                    }

                    waveformFifo->freeOldData(WaveformFifo::ReaderDisk);

//                    double workTime = (double) workTimer.nsecsElapsed();
//                    double loopTime = (double) loopTimer.nsecsElapsed();
//                    workTimer.restart();
//                    loopTimer.restart();
//                    if (reportTimer.elapsed() >= 2000) {
//                        double cpuUsage = 100.0 * workTime / loopTime;
//                        cout << "                          SaveToDiskThread CPU usage: " << (int) cpuUsage << "%" << EndOfLine;
//                        reportTimer.restart();
//                    }
                } else {
                    if (draining) break;  // Acquisition has stopped and all data have been written.
                    usleep(1000);    // If new data is not ready, wait 1000 microseconds and try again.
                }
            }

            if (isRecording) {
//                cout << "MANUAL STOP RECORD; CLOSING SAVE FILE" << EndOfLine;
                closeFiles();
                reportWriteFailure(false);
                // isRecording = false;
            }
            keepGoing = false;
            needsData = false;
            deleteSaveManager();
            state->recording = false;
            state->triggered = false;
            state->triggerSet = false;
            phase = Phase::Idle;    // Last: from here on startRunning() may create the next SaveManager.
        } else {
            // startRunning() sets keepGoing first, so this combination means: stopped again before we noticed the request.
            if (phase == Phase::Requested && !keepGoing) {
                deleteSaveManager();
                phase = Phase::Idle;
            }
            usleep(1000);
        }
    }
    deleteSaveManager();
}

void SaveToDiskThread::saveLiveNote(const QString& note)
{
    std::lock_guard<std::mutex> lock(saveManagerMutex);
    if (saveManager) saveManager->writeLiveNote(note, totalRecordedSamples);
}

void SaveToDiskThread::setPosStimAmplitude(int stream, int channel, int amplitude)
{
    std::lock_guard<std::mutex> lock(saveManagerMutex);
    if (saveManager) saveManager->setPosStimAmplitude(stream, channel, amplitude);
}

void SaveToDiskThread::setNegStimAmplitude(int stream, int channel, int amplitude)
{
    std::lock_guard<std::mutex> lock(saveManagerMutex);
    if (saveManager) saveManager->setNegStimAmplitude(stream, channel, amplitude);
}

void SaveToDiskThread::startRunning()
{
    if (phase != Phase::Idle) return;   // The previous run is still being written.
    deleteSaveManager();
    std::lock_guard<std::mutex> lock(saveManagerMutex);
    switch (state->getFileFormatEnum()) {
    case FileFormatIntan:
        saveManager = new IntanFileSaveManager(waveformFifo, state);
        break;
    case FileFormatFilePerSignalType:
        saveManager = new FilePerSignalTypeSaveManager(waveformFifo, state);
        break;
    case FileFormatFilePerChannel:
        saveManager = new FilePerChannelSaveManager(waveformFifo, state);
        break;
    default:
        std::cerr << "SaveToDiskThread::startRunning: invalid file format enum: " << state->getFileFormatEnum() << '\n';
        break;
    }

    manualRecording = state->recording;
    needsData = manualRecording || state->sorterTriggerArmed;
    keepGoing = true;
    phase = Phase::Requested;   // After keepGoing: Requested without keepGoing means "stopped again".
}

void SaveToDiskThread::stopRunning()
{
    keepGoing = false;
}

void SaveToDiskThread::close()
{
    keepGoing = false;
    stopThread = true;
}

bool SaveToDiskThread::isActive() const
{
    return phase != Phase::Idle;
}

// Returns NoTrigger if no trigger is found in numSamples; negative if the SpikeSort module reports a burst that began earlier.
int SaveToDiskThread::findTrigger(int numSamples, FindTriggerMode mode)
{
    if (sorterRun) {    // Trigger supplied by the SpikeSort module
        const uint32_t blockStart = waveformFifo->getTimeStamp(WaveformFifo::ReaderDisk, 0);
        return mode == FindTriggerBegin ? state->sorterTriggers.findBegin(blockStart, numSamples)
                                        : state->sorterTriggers.findEnd(blockStart, numSamples);
    }

    int triggerTimeIndex = NoTrigger;
    bool triggerPolarityHigh = (mode == FindTriggerBegin) ? triggerOnHigh : !triggerOnHigh;

    if (digitalTrigger) {    // Search for digital input trigger
        uint16_t triggerMask = 0x0001u << triggerChannel;
        for (int t = 0; t < numSamples; ++t) {
            uint16_t digIn = waveformFifo->getDigitalData(WaveformFifo::ReaderDisk, boardDigitalInWaveform, t);
            if (triggerPolarityHigh) {  // Trigger on logic high
                if (digIn & triggerMask) {
                    triggerTimeIndex = t;
                    break;
                }
            } else {                    // Trigger on logic low
                if (!(digIn & triggerMask)) {
                    triggerTimeIndex = t;
                    break;
                }
            }
        }
    } else {    // Search for analog input trigger
        for (int t = 0; t < numSamples; ++t) {
            float anaIn = waveformFifo->getAnalogData(WaveformFifo::ReaderDisk, boardAdcWaveform[triggerChannel], t);
            if (triggerPolarityHigh) {  // Trigger on logic high
                if (anaIn >= analogTriggerThreshold) {
                    triggerTimeIndex = t;
                    break;
                }
            } else {                    // Trigger on logic low
                if (anaIn < analogTriggerThreshold) {
                    triggerTimeIndex = t;
                    break;
                }
            }
        }
    }
    return triggerTimeIndex;
}

void SaveToDiskThread::setStatusBarRecording(double bytesPerMinute, const QString& dateTimeStamp, int64_t totalBytesSaved)
{
    QTime recordTime(0, 0);
    int totalRecordTimeSeconds = round((double)totalRecordedSamples / state->sampleRate->getNumericValue());
    QString timeString = recordTime.addSecs(totalRecordTimeSeconds).toString("HH:mm:ss");

    QString statusFilename = state->filename->getFullFilename();
    QString suffix = state->getControllerTypeEnum() == ControllerStimRecord ? ".rhs" : ".rhd";

    switch (state->getFileFormatEnum()) {
    case FileFormatIntan:
        statusFilename += dateTimeStamp;
        if (!state->createNewDirectory->getValue()) {
            statusFilename += suffix;
        }
        break;
    case FileFormatFilePerSignalType:
    case FileFormatFilePerChannel:
        if (state->createNewDirectory->getValue()) {
            statusFilename += dateTimeStamp;
        }
        break;
    }

    // Look up free space only every 5 seconds; it can be slow on network drives.
    if (!freeSpaceTimer.isValid() || freeSpaceTimer.elapsed() > 5000) {
        const QStorageInfo disk(QFileInfo(state->filename->getFullFilename()).absolutePath());
        freeDiskBytes = disk.isValid() ? disk.bytesAvailable() : -1;
        freeSpaceTimer.start();
    }
    QString space;
    const bool spaceKnown = freeDiskBytes >= 0 && bytesPerMinute > 0.0;
    emit diskSpace(spaceKnown ? freeDiskBytes / (1024.0 * 1024.0 * 1024.0) : -1.0, spaceKnown ? freeDiskBytes / bytesPerMinute : -1.0);
    if (spaceKnown) {
        space = tr("Disk free / 磁盘剩余 ") + QString::number(freeDiskBytes / (1024.0 * 1024.0 * 1024.0), 'f', 1) +
                tr(" GB, about ") + QString::number(freeDiskBytes / bytesPerMinute, 'f', 0) + tr(" min left.  ");
    }

    // Free space comes first: the file path is long and the end of this line is cut off in narrow windows.
    emit setStatusBar(space + tr("Saving data to ") + statusFilename +
                      ".  (" + QString::number(bytesPerMinute / (1024.0 * 1024.0), 'f', 1) +
                      tr(" MB/minute.  File size may be reduced by disabling unused inputs.)  "
                         "Total data saved: ") + QString::number(totalBytesSaved / (1024.0 * 1024.0), 'f', 1) +
                      tr(" MB."));
    emit setTimeLabel(timeString);
}

void SaveToDiskThread::setStatusBarWaitForTrigger()
{
    if (sorterRun) {
        emit setStatusBar(tr("Waiting for Spike Sort to detect activity..."));
        emit setTimeLabel("00:00:00");
        return;
    }
    QString polarity = state->triggerPolarity->getValue().toLower();
    emit setStatusBar(tr("Waiting for logic ") + polarity + tr(" trigger on ") +
                      state->triggerSource->getValue().toUpper() + "...");
    emit setTimeLabel("00:00:00");
}
