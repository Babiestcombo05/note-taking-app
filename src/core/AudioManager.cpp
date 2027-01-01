#include "core/AudioManager.h"

#include <QAudioDevice>
#include <QAudioInput>
#include <QAudioOutput>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QMediaFormat>
#include <QMediaPlayer>
#include <QMediaRecorder>
#include <QUrl>
#include <QUuid>

#include <algorithm>

AudioManager::AudioManager(QObject* parent)
    : QObject(parent) {
    m_captureSession = new QMediaCaptureSession(this);
    m_audioInput = new QAudioInput(QMediaDevices::defaultAudioInput(), this);
    m_recorder = new QMediaRecorder(this);
    m_captureSession->setAudioInput(m_audioInput);
    m_captureSession->setRecorder(m_recorder);

    m_player = new QMediaPlayer(this);
    m_audioOutput = new QAudioOutput(this);
    m_audioOutput->setVolume(1.0f);
    m_player->setAudioOutput(m_audioOutput);

    m_recPollTimer.setInterval(80);
    connect(&m_recPollTimer, &QTimer::timeout, this, [this]() {
        if (m_recording) {
            emit recordingElapsedChanged(currentRecordingMs());
        }
    });

    connect(m_recorder, &QMediaRecorder::errorOccurred, this,
            [this](QMediaRecorder::Error, const QString& errStr) {
                if (m_recording) {
                    m_recording = false;
                    m_recPollTimer.stop();
                    emit recordingStateChanged(false);
                }
                emit recordingError(errStr.isEmpty() ? "Audio recording failed." : errStr);
            });

    connect(m_recorder, &QMediaRecorder::recorderStateChanged, this,
            [this](QMediaRecorder::RecorderState state) {
                if (state == QMediaRecorder::StoppedState && !m_currentRecPath.isEmpty() && !m_recording) {
                    // Finalize clip metadata once QMediaRecorder finishes flushing the file.
                    QString actualPath = m_recorder->actualLocation().toLocalFile();
                    if (actualPath.isEmpty() || !QFileInfo::exists(actualPath)) {
                        actualPath = m_currentRecPath;
                    }
                    if (QFileInfo::exists(actualPath) && QFileInfo(actualPath).size() > 0) {
                        AudioClip clip;
                        clip.id = m_currentRecId;
                        clip.title = m_currentRecTitle;
                        clip.filePath = QDir::cleanPath(actualPath);
                        clip.durationMs = std::max<qint64>(m_recorder->duration(), m_recClock.elapsed());
                        clip.createdAt = QDateTime::currentDateTime();
                        m_currentRecPath.clear();
                        m_currentRecId.clear();
                        emit recordingCompleted(clip);
                    } else {
                        m_currentRecPath.clear();
                        m_currentRecId.clear();
                    }
                }
            });

    // Precise 16 ms (~60 FPS) timer with monotonic clock interpolation so ink reveal flows like silk!
    m_playPollTimer.setTimerType(Qt::PreciseTimer);
    m_playPollTimer.setInterval(16);
    connect(&m_playPollTimer, &QTimer::timeout, this, [this]() {
        if (!isPlaybackActive()) {
            return;
        }
        const qint64 dur = currentPlaybackDurationMs();
        const qint64 rawPos = m_player ? m_player->position() : 0;
        if (isPlaying()) {
            if (rawPos != m_lastRawPlayerPosMs) {
                // Re-anchor smoothly whenever the audio backend advances its hardware position.
                const qint64 predicted =
                    m_playAnchorPosMs + static_cast<qint64>(m_playAnchorClock.elapsed() * m_playbackRate);
                const qint64 diff = rawPos - predicted;
                // Snap immediately on large jumps (> 110 ms), gently blend small jitter.
                m_playAnchorPosMs = (std::abs(diff) > 110) ? rawPos : (predicted + diff / 2);
                m_playAnchorClock.restart();
                m_lastRawPlayerPosMs = rawPos;
            }
            qint64 smoothPos =
                m_playAnchorPosMs + static_cast<qint64>(m_playAnchorClock.elapsed() * m_playbackRate);
            // Never step backward during continuous forward playback.
            smoothPos = std::clamp<qint64>(std::max(smoothPos, m_lastEmittedPosMs), 0, std::max<qint64>(0, dur));
            m_lastEmittedPosMs = smoothPos;
            emit playbackPositionChanged(m_playingClipId, smoothPos, dur);
        } else {
            emit playbackPositionChanged(m_playingClipId, rawPos, dur);
        }
    });

    connect(m_player, &QMediaPlayer::playbackStateChanged, this,
            [this](QMediaPlayer::PlaybackState state) {
                const bool playing = (state == QMediaPlayer::PlayingState);
                const bool active = !m_playingClipId.isEmpty() &&
                                    (state == QMediaPlayer::PlayingState || state == QMediaPlayer::PausedState);
                if (playing) {
                    const qint64 rawPos = m_player->position();
                    m_playAnchorPosMs = rawPos;
                    m_lastRawPlayerPosMs = rawPos;
                    m_lastEmittedPosMs = rawPos;
                    m_playAnchorClock.restart();
                    if (!m_playPollTimer.isActive()) m_playPollTimer.start();
                } else {
                    m_playPollTimer.stop();
                }
                emit playbackStateChanged(active, playing, m_playingClipId);
                if (active) {
                    emit playbackPositionChanged(m_playingClipId, currentPlaybackMs(), currentPlaybackDurationMs());
                }
            });

    connect(m_player, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus status) {
                if (status == QMediaPlayer::EndOfMedia && !m_playingClipId.isEmpty()) {
                    m_playPollTimer.stop();
                    const qint64 dur = currentPlaybackDurationMs();
                    emit playbackPositionChanged(m_playingClipId, dur, dur);
                    emit playbackStateChanged(true, false, m_playingClipId);
                }
            });

    connect(m_player, &QMediaPlayer::durationChanged, this, [this](qint64 dur) {
        if (dur > 0) {
            m_playingClipDurationMs = dur;
        }
        if (isPlaybackActive()) {
            emit playbackPositionChanged(m_playingClipId, currentPlaybackMs(), currentPlaybackDurationMs());
        }
    });
}

AudioManager::~AudioManager() {
    if (m_recording) {
        m_recording = false;
        m_recorder->stop();
    }
    m_player->stop();
}

bool AudioManager::isPlaying() const {
    return m_player && m_player->playbackState() == QMediaPlayer::PlayingState;
}

bool AudioManager::isPaused() const {
    return m_player && m_player->playbackState() == QMediaPlayer::PausedState;
}

bool AudioManager::isPlaybackActive() const {
    return !m_playingClipId.isEmpty() && (isPlaying() || isPaused());
}

qint64 AudioManager::currentRecordingMs() const {
    if (!m_recording) {
        return -1;
    }
    const qint64 recDur = m_recorder ? m_recorder->duration() : 0;
    const qint64 wall = m_recClock.isValid() ? m_recClock.elapsed() : 0;
    return std::max(recDur, wall);
}

qint64 AudioManager::currentPlaybackMs() const {
    return m_player ? m_player->position() : 0;
}

qint64 AudioManager::currentPlaybackDurationMs() const {
    const qint64 d = m_player ? m_player->duration() : 0;
    return (d > 0) ? d : m_playingClipDurationMs;
}

bool AudioManager::startRecording(const QString& targetDir, const QString& title, QString* outError) {
    if (m_recording) {
        return true;
    }
    if (isPlaybackActive()) {
        stopPlayback();
    }

    const QAudioDevice dev = QMediaDevices::defaultAudioInput();
    if (dev.isNull()) {
        if (outError) *outError = "No microphone was found on this device.";
        return false;
    }
    m_audioInput->setDevice(dev);

    QDir dir(targetDir);
    if (!dir.mkpath(".")) {
        if (outError) *outError = "Could not create folder for audio recording.";
        return false;
    }

    // Choose best supported container/codec cleanly (M4A/AAC preferred for compact sync; WAV fallback).
    QMediaFormat fmt;
    QString ext = "m4a";
    QMediaFormat aacFmt(QMediaFormat::Mpeg4Audio);
    aacFmt.setAudioCodec(QMediaFormat::AudioCodec::AAC);
    if (aacFmt.isSupported(QMediaFormat::Encode)) {
        fmt = aacFmt;
        ext = "m4a";
    } else {
        QMediaFormat wavFmt(QMediaFormat::Wave);
        wavFmt.setAudioCodec(QMediaFormat::AudioCodec::Wave);
        fmt = wavFmt;
        ext = "wav";
    }
    m_recorder->setMediaFormat(fmt);
    m_recorder->setQuality(QMediaRecorder::NormalQuality);

    m_currentRecId = QString("rec_%1_%2")
                         .arg(QDateTime::currentMSecsSinceEpoch())
                         .arg(QUuid::createUuid().toString(QUuid::Id128).left(6));
    m_currentRecTitle = title.trimmed().isEmpty() ? QString("Recording") : title.trimmed();
    m_currentRecPath = QDir::cleanPath(dir.filePath(QString("audio_%1.%2").arg(m_currentRecId, ext)));

    m_recorder->setOutputLocation(QUrl::fromLocalFile(m_currentRecPath));
    m_recording = true;
    m_recClock.restart();
    m_recorder->record();
    m_recPollTimer.start();

    emit recordingStateChanged(true);
    emit recordingElapsedChanged(0);
    return true;
}

void AudioManager::stopRecording() {
    if (!m_recording) {
        return;
    }
    m_recording = false;
    m_recPollTimer.stop();
    emit recordingStateChanged(false);
    m_recorder->stop();
}

bool AudioManager::playClip(const AudioClip& clip, QString* outError) {
    if (m_recording) {
        stopRecording();
    }
    if (clip.filePath.isEmpty() || !QFileInfo::exists(clip.filePath)) {
        if (outError) *outError = "Audio recording file could not be found on disk.";
        return false;
    }

    m_playingClipId = clip.id;
    m_playingClipDurationMs = std::max<qint64>(1, clip.durationMs);
    m_playAnchorPosMs = 0;
    m_lastRawPlayerPosMs = 0;
    m_lastEmittedPosMs = 0;
    m_playAnchorClock.restart();
    m_player->stop();
    m_player->setSource(QUrl::fromLocalFile(clip.filePath));
    m_player->setPlaybackRate(m_playbackRate);
    m_player->setPosition(0);
    m_player->play();

    emit playbackStateChanged(true, true, m_playingClipId);
    emit playbackPositionChanged(m_playingClipId, 0, m_playingClipDurationMs);
    return true;
}

void AudioManager::togglePlayPause() {
    if (m_playingClipId.isEmpty()) {
        return;
    }
    if (isPlaying()) {
        m_player->pause();
    } else {
        if (m_player->mediaStatus() == QMediaPlayer::EndOfMedia ||
            currentPlaybackMs() >= currentPlaybackDurationMs() - 60) {
            m_player->setPosition(0);
            m_playAnchorPosMs = 0;
            m_lastRawPlayerPosMs = 0;
            m_lastEmittedPosMs = 0;
        } else {
            const qint64 cur = m_player->position();
            m_playAnchorPosMs = cur;
            m_lastRawPlayerPosMs = cur;
            m_lastEmittedPosMs = cur;
        }
        m_playAnchorClock.restart();
        m_player->setPlaybackRate(m_playbackRate);
        m_player->play();
    }
}

void AudioManager::stopPlayback() {
    m_playPollTimer.stop();
    m_player->stop();
    const QString prevId = m_playingClipId;
    m_playingClipId.clear();
    m_playingClipDurationMs = 0;
    m_playAnchorPosMs = 0;
    m_lastRawPlayerPosMs = -1;
    m_lastEmittedPosMs = 0;
    emit playbackStateChanged(false, false, prevId);
}

void AudioManager::seekMs(qint64 posMs) {
    if (m_playingClipId.isEmpty()) {
        return;
    }
    const qint64 dur = currentPlaybackDurationMs();
    const qint64 clamped = std::clamp<qint64>(posMs, 0, std::max<qint64>(0, dur));
    m_playAnchorPosMs = clamped;
    m_lastRawPlayerPosMs = clamped;
    m_lastEmittedPosMs = clamped;
    m_playAnchorClock.restart();
    m_player->setPosition(clamped);
    emit playbackPositionChanged(m_playingClipId, clamped, dur);
}

void AudioManager::setPlaybackRate(qreal rate) {
    if (isPlaying()) {
        m_playAnchorPosMs = m_lastEmittedPosMs;
        m_playAnchorClock.restart();
    }
    m_playbackRate = std::clamp(rate, 0.5, 2.5);
    if (m_player) {
        m_player->setPlaybackRate(m_playbackRate);
    }
}
