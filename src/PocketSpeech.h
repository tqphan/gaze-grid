#pragma once
#include <QObject>
#include <QAudioFormat>
#include <QByteArray>
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QProcess>
#include <QTimer>

class QAudioSink;
class QNetworkReply;
class QIODevice;

// The standalone Pocket service streams a 44-byte PCM WAV header, followed by
// mono signed 16-bit audio. Its declared data size is a streaming placeholder.
class PocketWavHeader {
public:
 bool append(QByteArray &bytes,QString &error);
 bool ready()const{return header.size()==44;}
 int sampleRate()const{return rate;}
private:
 QByteArray header;
 int rate=0;
};

class PocketSpeech:public QObject {
 Q_OBJECT
public:
 explicit PocketSpeech(QObject *parent=nullptr);
 ~PocketSpeech()override;
 void configure(QString executable,QString model,QString voice);
 void speak(const QString &text);
 void stop();
signals:
 void status(QString message);
 void completed();
private:
 void launch();
 void probe();
 void submit();
 void pump();
 void fail(const QString &message);
 void clearPlayback();
 QProcess process;
 QNetworkAccessManager network;
 QPointer<QNetworkReply> health,reply;
 QTimer timer;
 QElapsedTimer startup;
 QString executable,model,voice,pending;
 quint16 port=0;
 quint64 generation=0;
 bool ready=false,stopping=false,received=false;
 QByteArray pcm,diagnostic;
 PocketWavHeader wav;
 QAudioSink *sink=nullptr;
 QIODevice *output=nullptr;
};
