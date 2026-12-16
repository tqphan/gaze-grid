#include <QtTest>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QMediaDevices>
#include <QAudioDevice>
#include "PocketSpeech.h"
#include "PocketVoiceStore.h"
#include "PocketVoiceFixture.h"

class PocketSpeechTests:public QObject {
 Q_OBJECT
 static QString helper(){
  return QCoreApplication::applicationDirPath()+"/fake-pocket-service"
#ifdef Q_OS_WIN
   ".exe"
#endif
   ;
 }
 static void write(const QString &path,const QByteArray &bytes){QFile file(path);QVERIFY(file.open(QIODevice::WriteOnly));QCOMPARE(file.write(bytes),bytes.size());}
 static bool hasStatus(const QSignalSpy &spy,const QString &text){for(const auto &row:spy)if(row[0].toString().contains(text))return true;return false;}
private slots:
 void importsIndependentCopiesAndManagesNames(){
  QTemporaryDir dir;QVERIFY(dir.isValid());const auto source=dir.filePath("My voice.safetensors");QVERIFY(writePocketVoiceFixture(source));
  PocketVoiceStore store(dir.filePath("voices"));QString error;
  const auto first=store.importVoice(source,error),second=store.importVoice(source,error);QVERIFY(!first.isEmpty());QVERIFY(!second.isEmpty());QVERIFY(first!=second);
  QVERIFY(QFile::remove(source));QVERIFY(QFile::exists(store.path(first)));QCOMPARE(store.voices().size(),2);
  QVERIFY(store.rename(first,"  Alice  ",error));bool found=false;for(const auto &row:store.voices())if(row.toMap()["id"]==first){QCOMPARE(row.toMap()["name"].toString(),QString("Alice"));found=true;}QVERIFY(found);
  QVERIFY(!store.rename(first," ",error));QVERIFY(!store.remove("../outside",error));QVERIFY(store.path("../outside").isEmpty());
  QVERIFY(store.remove(first,error));QVERIFY(store.path(first).isEmpty());QVERIFY(QFile::exists(store.path(second)));QCOMPARE(store.voices().size(),1);
 }
 void rejectsBrokenAndUnrelatedTensorFiles(){
  QTemporaryDir dir;QString error;const auto source=dir.filePath("broken.safetensors");
  write(source,QByteArray(8,char(0xff)));QVERIFY(!PocketVoiceStore::validate(source,error));
  QVERIFY(writePocketVoiceFixture(source));QFile file(source);QVERIFY(file.open(QIODevice::ReadWrite));QVERIFY(file.resize(file.size()-1));file.close();QVERIFY(!PocketVoiceStore::validate(source,error));
  QVERIFY(writePocketVoiceFixture(source));QVERIFY(file.open(QIODevice::ReadWrite));auto bytes=file.readAll();bytes.replace("self_attn/cache","self_attn/other");file.resize(0);file.write(bytes);file.close();QVERIFY(!PocketVoiceStore::validate(source,error));
 }
 void wavHeaderSurvivesEveryNetworkBoundary(){
  const auto header=QByteArray::fromHex("5249464624a8b27557415645666d74201000000001000100c05d000080bb0000020010006461746100a8b275");QCOMPARE(header.size(),44);
  for(int split=0;split<=44;++split){PocketWavHeader parser;QString error;auto first=header.first(split);QVERIFY(parser.append(first,error));QVERIFY(first.isEmpty());auto rest=header.mid(split)+"\x01\x02";QVERIFY(parser.append(rest,error));QVERIFY(parser.ready());QCOMPARE(parser.sampleRate(),24000);QCOMPARE(rest,QByteArray("\x01\x02",2));}
  PocketWavHeader parser;QString error;auto bad=QByteArray(44,'x');QVERIFY(!parser.append(bad,error));
 }
 void rejectsMissingSetupWithoutStarting(){
  PocketSpeech speech;QSignalSpy status(&speech,&PocketSpeech::status);speech.speak("hello");QVERIFY(hasStatus(status,"Choose Pocket"));
 }
 void playsSilenceAndReusesWarmHelperWhenAudioIsAvailable(){
  QAudioFormat format;format.setSampleRate(24000);format.setChannelCount(1);format.setSampleFormat(QAudioFormat::Int16);
  const auto device=QMediaDevices::defaultAudioOutput();if(device.isNull()||!device.isFormatSupported(format))QSKIP("No compatible audio output on this host");
  QTemporaryDir dir;const auto config=dir.filePath("model.yaml"),voice=dir.filePath("voice.safetensors");write(config,"silence");QVERIFY(writePocketVoiceFixture(voice));
  PocketSpeech speech;QSignalSpy status(&speech,&PocketSpeech::status),completed(&speech,&PocketSpeech::completed);speech.configure(helper(),config,voice);
  speech.speak("first");QTRY_COMPARE_WITH_TIMEOUT(completed.size(),1,10000);
  speech.speak("second");QTRY_COMPARE_WITH_TIMEOUT(completed.size(),2,10000);
  int loads=0;for(const auto &row:status)if(row[0].toString()=="Loading Pocket TTS")++loads;QCOMPARE(loads,1);
 }
 void cancelsInflightAndRestartsWithoutLateErrors(){
  QTemporaryDir dir;const auto config=dir.filePath("model.yaml"),voice=dir.filePath("voice.safetensors");write(config,"stall");QVERIFY(writePocketVoiceFixture(voice));
  PocketSpeech speech;QSignalSpy status(&speech,&PocketSpeech::status);speech.configure(helper(),config,voice);
  speech.speak("A+B & café");QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(config+".request"),10000);
  QFile request(config+".request");QVERIFY(request.open(QIODevice::ReadOnly));const auto body=request.readAll();QVERIFY(body.contains("%2B"));QVERIFY(body.contains("%26"));request.close();
  speech.stop();const auto count=status.size();QTest::qWait(150);QCOMPARE(status.size(),count);
  QFile::remove(config+".request");write(config,"malformed");speech.speak("next");QTRY_VERIFY_WITH_TIMEOUT(hasStatus(status,"Unsupported Pocket audio"),10000);
 }
 void reportsHttpErrorsAndCanRetryAfterCrash(){
  QTemporaryDir dir;const auto config=dir.filePath("model.yaml"),voice=dir.filePath("voice.safetensors");write(config,"crash");QVERIFY(writePocketVoiceFixture(voice));
  PocketSpeech speech;QSignalSpy status(&speech,&PocketSpeech::status);speech.configure(helper(),config,voice);speech.speak("first");QTRY_VERIFY_WITH_TIMEOUT(hasStatus(status,"exited"),10000);
  write(config,"http-error");speech.speak("retry");QTRY_VERIFY_WITH_TIMEOUT(hasStatus(status,"failed"),10000);
 }
};
QTEST_GUILESS_MAIN(PocketSpeechTests)
#include "PocketSpeechTests.moc"
