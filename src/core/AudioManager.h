#pragma once

#include "core/Types.h"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>

class QAudioInput;
class QAudioOutput;
class QMediaCaptureSession;
class QMediaPlayer;
class QMediaRecorder;

// Self-contained audio recording & synchronized playback controller built on Qt6::Multimedia.
class AudioManager : public QObject {
    Q_OBJECT

public:
    explicit AudioManager(QObject* parent = nullptr);
    ~AudioManager() override;

    bool isRecording() const { return m_recording; }
    bool isPlaying() const;
    bool isPaused() const;
    bool isPlaybackActive() const; // Playing OR paused with an active clip loaded

    QString activeRecordingId() const { return m_recording ? m_currentRecId : QString(); }
    qint64 currentRecordingMs() const;

    QString activePlaybackClipId() const { return m_playingClipId; }
    qint64 currentPlaybackMs() const;
    qint64 currentPlaybackDurationMs() const;
    qreal playbackRate() const { return m_playbackRate; }

    // Starts recording into targetDir (auto-selects .m4a or .wav depending on platform codecs).
    bool startRecording(const QString& targetDir, const QString& title, QString* outError = nullptr);
    void stopRecording();

    // Playback controls for synchronized ink replay.
    bool playClip(const AudioClip& clip, QString* outError = nullptr);
    void togglePlayPause();
    void stopPlayback();
    void seekMs(qint64 posMs);
    void setPlaybackRate(qreal rate);

signals:
    void recordingStateChanged(bool recording);
    void recordingElapsedChanged(qint64 elapsedMs);
    void recordingCompleted(const AudioClip& clip);
    void recordingError(const QString& message);

    void playbackStateChanged(bool active, bool playing, const QString& clipId);
    void playbackPositionChanged(const QString& clipId, qint64 posMs, qint64 durationMs);

private:
    QMediaCaptureSession* m_captureSession = nullptr;
    QAudioInput* m_audioInput = nullptr;
    QMediaRecorder* m_recorder = nullptr;

    QMediaPlayer* m_player = nullptr;
    QAudioOutput* m_audioOutput = nullptr;

    bool m_recording = false;
    QString m_currentRecId;
    QString m_currentRecTitle;
    QString m_currentRecPath;
    QElapsedTimer m_recClock;
    QTimer m_recPollTimer;

    QString m_playingClipId;
    qint64 m_playingClipDurationMs = 0;
    qreal m_playbackRate = 1.0;
    QTimer m_playPollTimer;

    // Smooth 60 FPS playback clock interpolation (eliminates chunky OS audio-buffer position jumps!)
    QElapsedTimer m_playAnchorClock;
    qint64 m_playAnchorPosMs = 0;
    qint64 m_lastRawPlayerPosMs = -1;
    qint64 m_lastEmittedPosMs = 0;
};
