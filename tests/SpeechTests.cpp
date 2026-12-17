#include <QtTest>
#include <QSemaphore>
#include <atomic>
#include "SpeechOutput.h"
// Status can arrive from both threads. Collect messages on the test thread
// so the worker never appends while an assertion is reading the list.
class StatusSpy : public QObject {
public:
 QStringList messages;
 explicit StatusSpy(SpeechOutput &speech){
  connect(&speech,&SpeechOutput::status,this,[this](const QString &message){messages.append(message);});
 }
};
class SpeechTests:public QObject {
 Q_OBJECT
private slots:
 void pocketFailureDoesNotFallBackToNative(){
  std::atomic<int> says=0;SpeechOutput speech({[]{return true;},[&](const QString &){++says;return true;},[]{return true;},[]{}});
  StatusSpy status(speech);speech.configure("pocket",{}, {}, {});speech.speak("hello");
  QVERIFY(!status.messages.filter("Choose Pocket").isEmpty());QCOMPARE(says.load(),0);
  speech.configure("system",{}, {}, {});speech.speak("hello");QTRY_COMPARE(says.load(),1);
 }
 void ownsConnectionAndStopsOnlyThroughThatBackend(){
  std::atomic<int> opens=0,says=0,cancels=0,closes=0;std::atomic<bool> offMain=false;
  {SpeechOutput speech({[&]{++opens;offMain=QThread::currentThread()!=QCoreApplication::instance()->thread();return true;},
    [&](const QString &text){if(text=="hello")++says;return true;},[&]{++cancels;return true;},[&]{++closes;}});
   StatusSpy status(speech);speech.speak("hello");QTRY_COMPARE(says.load(),1);QVERIFY(offMain);
   speech.stop();QTRY_COMPARE(cancels.load(),1);QCOMPARE(opens.load(),1);QTRY_VERIFY(status.messages.count()>=1);
  }
  QCOMPARE(closes.load(),1);QCOMPARE(cancels.load(),2);
 }
 void unavailableSpeechReportsFailureWithoutSending(){
  int says=0;SpeechOutput speech({[]{return false;},[&](const QString &){++says;return true;},[]{return true;},[]{}});
  StatusSpy status(speech);speech.speak("hello");QTRY_COMPARE(status.messages.count(),1);
  QVERIFY(status.messages[0].contains("unavailable"));QCOMPARE(says,0);
 }
 void cancelledPendingConnectionDoesNotSpeakLater(){
  QSemaphore entered,release;std::atomic<int> says=0,cancels=0;
  SpeechOutput speech({[&]{entered.release();release.acquire();return true;},[&](const QString &){++says;return true;},[&]{++cancels;return true;},[]{}});
  speech.speak("stale");const bool started=entered.tryAcquire(1,1000);speech.stop();release.release();QVERIFY(started);
  QTRY_COMPARE(cancels.load(),1);QCOMPARE(says.load(),0);
 }
 void failedSubmissionReconnectsOnNextRequest(){
  std::atomic<int> opens=0,says=0,closes=0;
  SpeechOutput speech({[&]{++opens;return true;},[&](const QString &){return ++says>1;},[]{return true;},[&]{++closes;}});
  StatusSpy status(speech);speech.speak("first");QTRY_COMPARE(status.messages.count(),1);QCOMPARE(closes.load(),1);
  speech.speak("second");QTRY_COMPARE(status.messages.count(),2);QCOMPARE(opens.load(),2);QCOMPARE(status.messages[1],QString("Speech queued"));
 }
};
QTEST_GUILESS_MAIN(SpeechTests)
#include "SpeechTests.moc"
