#pragma once
#include <QObject>
#include <QThread>
#include <atomic>
#include <functional>
class PocketSpeech;

class SpeechOutput:public QObject {
 Q_OBJECT
public:
 struct Backend {
  std::function<bool()> open;
  std::function<bool(const QString &)> say;
  std::function<bool()> cancel;
  std::function<void()> close;
 };
 static Backend nativeBackend();
 explicit SpeechOutput(QObject *parent=nullptr);
 explicit SpeechOutput(Backend backend,QObject *parent=nullptr);
 ~SpeechOutput()override;
 void speak(QString text);
 void stop();
 void configure(QString engine,QString runtime,QString model,QString voice);
signals:
 void status(QString message);
 void completed();
private:
 Backend backend;
 QThread thread;
 QObject *worker;
 std::atomic<quint64> generation{0};
 bool connected=false; // Worker thread only.
 PocketSpeech *pocket=nullptr;
 bool usePocket=false;
};
