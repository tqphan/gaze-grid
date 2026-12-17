#include "WordPrediction.h"
#include "PredictionLanguage.h"
#include <QtTest>
#include <QTemporaryDir>
#include "Controller.h"
#include "AppPaths.h"
#include "ProfileStore.h"
#include "PocketVoiceFixture.h"
#include "GazeClock.h"
#include "MagnifierGeometry.h"
#include "KeyboardPack.h"
#include "KeyboardLayout.h"
#include <QDir>
#include <QStandardPaths>
#include <QFile>
#include <QJsonDocument>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>
#include <QSemaphore>
#include <QStringListModel>
#include <atomic>
#ifdef _WIN32
#include "WindowsSignIn.h"
#include <qt_windows.h>
#include <QOperatingSystemVersion>
#include <QSettings>
#endif
namespace {
class LocalImeEditor:public QObject {
 Q_OBJECT
 Q_PROPERTY(QString committedText MEMBER text)
 Q_PROPERTY(QString text MEMBER text)
 Q_PROPERTY(bool readOnly MEMBER readOnly)
 Q_PROPERTY(int cursorPosition READ cursorPosition)
 Q_PROPERTY(int selectionStart READ cursorPosition)
 Q_PROPERTY(int selectionEnd READ cursorPosition)
public:
 QString text;bool readOnly=false;
 int cursorPosition()const{return text.size();}
 Q_INVOKABLE void prepareInput(){}
};
class LocalImeEngine:public QObject {
 Q_OBJECT
 Q_PROPERTY(QObject* candidateModel READ candidateModel CONSTANT)
 Q_PROPERTY(QStringList availableLocales READ availableLocales CONSTANT)
 Q_PROPERTY(QString locale MEMBER locale NOTIFY candidatesChanged)
public:
 QStringListModel model;
 QString locale="en_US";int selected=-1;
 QObject *candidateModel(){return &model;}
 QStringList availableLocales()const{return {"en_US","ja_JP"};}
 Q_INVOKABLE QVariant setLocale(QVariant value){if(!availableLocales().contains(value.toString()))return false;locale=value.toString();model.setStringList({});emit candidatesChanged();return true;}
 Q_INVOKABLE QVariant selectCandidate(QVariant value){selected=value.toInt();model.setStringList({});emit candidatesChanged();return true;}
 void replace(const QStringList &values){model.setStringList(values);emit candidatesChanged();}
signals:
 void candidatesChanged();
};
class RetryTracker:public TobiiInput {
public:
 explicit RetryTracker(int failures=0):failures(failures){}
 std::atomic<int> starts{0};
 std::atomic<bool> disconnectRequested{false};
 QSemaphore started;
protected:
 void run()override{
  const int attempt=++starts;
  if(attempt<=failures){emit status("Tracker service is not ready");started.release();return;}
  emit status("Test tracker connected");emit connectionChanged(true);
  emit gaze(.25,.75,true,GazeClock::now());started.release();
  while(!isInterruptionRequested()&&!disconnectRequested.exchange(false))msleep(5);
  emit connectionChanged(false);
 }
private:
 int failures;
};
}
class ControllerTests:public QObject {
 Q_OBJECT
 static QVariantMap overlapKey(QString tag,QString text,int duration=10){
  return {{"kind","DynamicKey"},{"dwell",duration},{"commands",QVariantList{QVariantMap{{"tag",tag},{"text",text}}}}};
 }
 static void addScratchpad(Controller &c){
  auto layout=c.property("layout").toMap();auto keys=layout["keys"].toList();
  keys<<QVariantMap{{"kind","Scratchpad"}};layout["keys"]=keys;c.setProperty("layout",layout);
 }
 static void overlapLayout(Controller &c,const QVariantList &keys){
  c.openLayout("keyboard-conversation-bottom",false);c.setProperty("paused",false);
  auto content=keys;content<<QVariantMap{{"kind","Scratchpad"}};
  c.setProperty("layout",QVariantMap{{"layoutMode","canvas"},{"activateoverlappingkeys",true},{"keys",content}});
 }
private slots:
#ifdef GAZE_GRID_WINDOWS
 void signInSyncUsesLiveSettings(){
  Controller desktop;desktop.resetPreferences();
  desktop.openLayout("main-14x1-top",false);
  desktop.setKeyboardScale(115);
  desktop.setKeyCycleModes({"Repeat","Hold"});
  const QVariantMap changedSettings{
   {"restoreControl","button"},{"stripThickness",7},{"restoreDwellArea",84},{"restoreDwellMs",950},
   {"restoreCorner",1},{"restoreWidth",96},{"restoreHeight",80},{"restoreOpacity",65},
   {"dwellGraceMs",350},{"showPausedDwellProgress",false},{"repeatIntervalMs",400},
   {"keyboardTransition","fade"},{"transitionDurationMs",250},{"gazeIndicatorColor","#123456"},
   {"gazeIndicatorSize",38},{"gazeIndicatorOpacity",80},{"gazeIndicatorMorph",true},
   {"clickDurationMs",150},{"hideKeyboardDuringMouseActions",true},{"hideKeyboardWhenTakingScreenshots",true},
   {"magneticMouseRelative",true},{"magneticTargetAssist",true},{"targetAssistMode",1},{"targetAssistRange",90},
   {"targetProgressColor","#ff00ff"},{"targetProgressStyle","pie"},{"targetProgressThickness",3},
   {"scrollDeadzone",100},{"showScrollZones",true},{"scrollZoneOpacity",70},{"predictionTextScale",130},
   {"cacheKeyboards",true},{"powerThrottling",1}
  };
  for(auto it=changedSettings.cbegin();it!=changedSettings.cend();++it)
   QVERIFY2(desktop.setProperty(it.key().toLatin1(),it.value()),qPrintable(it.key()));
  desktop.setLearning(true);
  desktop.setPocketRuntime("private-runtime.exe");
  const auto data=desktop.signInProfileData();
  QVERIFY(!data.isEmpty());QVERIFY(!data.contains("private-runtime"));
  const auto saved=WindowsSignIn::profileFromData(data);
  QCOMPARE(WindowsSignIn::profileData(saved),data);
  {
   Controller login(true,saved);
   QCOMPARE(login.property("layoutName").toString(),QString("main-14x1-top"));
   QCOMPARE(login.keyboardScale(),115);
   QCOMPARE(login.keyMode(),QString("Repeat"));QCOMPARE(login.keyCycleModes(),desktop.keyCycleModes());
   for(auto it=changedSettings.cbegin();it!=changedSettings.cend();++it)
    QVERIFY2(login.property(it.key().toLatin1())==it.value(),qPrintable(it.key()));
   QCOMPARE(login.predictionMode(),QString("off"));QVERIFY(!login.learningEnabled());
   QVERIFY(login.pocketRuntime().isEmpty());
  }
  desktop.openLayout("minimized-off-screen-top",true);
  const auto minimized=WindowsSignIn::profileFromData(desktop.signInProfileData());
  QCOMPARE(minimized["startLayout"].toString(),QString("main-14x1-top"));
  desktop.resetPreferences();
 }
 void gameModeFollowsWindowsAccount(){
  QSettings gameBar(appConfigDirectory()+"/gamebar.ini",QSettings::IniFormat);
  gameBar.remove("AutoGameModeEnabled");gameBar.sync();
  Controller c;
  QVERIFY(c.gameMode());
  QVERIFY(!gameBar.contains("AutoGameModeEnabled"));
  c.setGameMode(false);
  QCOMPARE(gameBar.value("AutoGameModeEnabled").toInt(),0);
  QVERIFY(c.savePreferences());c.resetPreferences();
  QVERIFY(!c.gameMode());
  Controller signIn(true);
  signIn.setGameMode(true);
  QVERIFY(!c.gameMode());
  c.setDesktopActive(false);c.setGameMode(true);
  QVERIFY(!c.gameMode());
  c.setDesktopActive(true);c.setGameMode(true);
  QCOMPARE(gameBar.value("AutoGameModeEnabled").toInt(),1);
 }
 void windowsPerformanceSettings(){
  QSettings graphics(appConfigDirectory()+"/graphics.ini",QSettings::IniFormat);
  graphics.setValue("flags","AutoHDREnable=1;GpuPreference=1;");graphics.sync();
  {
   Controller c;
   QCOMPARE(c.powerThrottling(),0);QCOMPARE(c.gpuPreference(),1);
   c.setPowerThrottling(-1);c.setGpuPreference(3);
   QCOMPARE(c.powerThrottling(),0);QCOMPARE(c.gpuPreference(),1);
   for(int mode:{2,1}){
    c.setPowerThrottling(mode);QCOMPARE(c.powerThrottling(),mode);
    PROCESS_POWER_THROTTLING_STATE state{PROCESS_POWER_THROTTLING_CURRENT_VERSION};
    if(!GetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&state,sizeof(state))){
     const auto error=GetLastError();
     // Server 2022 supports setting the policy but rejects this query before Windows build 22621.
     QVERIFY2(error==ERROR_INVALID_PARAMETER&&QOperatingSystemVersion::current().microVersion()<22621,
              qPrintable(QString("Power throttling query failed (Windows error %1)").arg(error)));
     continue;
    }
    QVERIFY(state.ControlMask&PROCESS_POWER_THROTTLING_EXECUTION_SPEED);
    QCOMPARE(bool(state.StateMask&PROCESS_POWER_THROTTLING_EXECUTION_SPEED),mode==2);
   }
   c.setGpuPreference(2);
   QCOMPARE(graphics.value("flags").toString(),QString("AutoHDREnable=1;GpuPreference=1;"));
   graphics.setValue("flags","AutoHDREnable=0;GpuPreference=1;");graphics.sync();
   QVERIFY(c.savePreferences());
   QCOMPARE(graphics.value("flags").toString(),QString("GpuPreference=2;AutoHDREnable=0;"));
  }
  {
   Controller c;QCOMPARE(c.powerThrottling(),1);QCOMPARE(c.gpuPreference(),2);
   c.resetPreferences();QCOMPARE(c.powerThrottling(),0);QCOMPARE(c.gpuPreference(),0);
   QCOMPARE(graphics.value("flags").toString(),QString("AutoHDREnable=0;"));
  }
  Controller restored;QCOMPARE(restored.powerThrottling(),0);QCOMPARE(restored.gpuPreference(),0);
 }
#endif
 void keyboardCachePreferencePersists(){
  {Controller c;c.resetPreferences();QVERIFY(!c.cacheKeyboards());c.setCacheKeyboards(true);QVERIFY(c.cacheKeyboards());QVERIFY(c.savePreferences());}
  {Controller c;QVERIFY(c.cacheKeyboards());c.resetPreferences();QVERIFY(!c.cacheKeyboards());QVERIFY(c.savePreferences());}
  auto values=ProfileStore::defaults();QVERIFY(!values["cacheKeyboards"].toBool());
  values["cacheKeyboards"]="invalid";QVERIFY(!ProfileStore::valid(values));
 }
 void localImeCandidatesPageAndRejectStaleDwell(){
  Controller c;c.resetPreferences();c.setProperty("paused",false);c.openLayout("keyboard-conversation-bottom",false);
  LocalImeEditor editor;editor.text="thank ";QVERIFY(c.setScratchpadText(editor.text));
  LocalImeEngine engine;c.attachScratchpad(&editor);c.attachScratchpadInputEngine(&engine);QVERIFY(c.localImeActive());
  engine.replace({"one","two","three","four","five","six","seven","eight"});
  QCOMPARE(c.displaySuggestions().size(),6);const auto stale=c.suggestionPrefix()+"0";
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","NextSuggestions"}}}));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.displaySuggestions(),QStringList({"seven","eight"}));c.clickCommand(stale);QCOMPARE(engine.selected,-1);
  const auto current=c.suggestionPrefix()+"1";engine.replace({"replacement"});c.clickCommand(current);QCOMPARE(engine.selected,-1);
  c.clickCommand(c.suggestionPrefix()+"0");QCOMPARE(engine.selected,0);QVERIFY(c.suggestionPrefix().startsWith("suggest:"));QVERIFY(!c.displaySuggestions().isEmpty());
  engine.replace({"paused"});const auto beforePause=c.suggestionPrefix()+"0";c.togglePause();c.clickCommand(beforePause);QCOMPARE(engine.selected,0);
  c.togglePause();c.attachScratchpadInputEngine(nullptr);QVERIFY(!c.localImeActive());QVERIFY(c.suggestionPrefix().startsWith("suggest:"));
  c.resetPreferences();QVERIFY(c.savePreferences());
 }
 void localImeLanguagePersistsAndValidates(){
  Controller c;c.resetPreferences();LocalImeEngine engine;c.attachScratchpadInputEngine(&engine);
  c.setLocalImeLocale("ja_JP");QCOMPARE(c.localImeLocale(),QString("ja_JP"));QCOMPARE(engine.locale,QString("ja_JP"));
  c.setLocalImeLocale("invalid");QCOMPARE(c.localImeLocale(),QString("ja_JP"));QVERIFY(c.savePreferences());
  {Controller restored;QCOMPARE(restored.localImeLocale(),QString("ja_JP"));}
  auto profile=ProfileStore::defaults();profile["localImeLocale"]="ja_JP";QVERIFY(ProfileStore::valid(profile));
  profile["localImeLocale"]="../invalid";QVERIFY(!ProfileStore::valid(profile));
  profile["localImeLocale"]=false;QVERIFY(!ProfileStore::valid(profile));
  c.resetPreferences();QVERIFY(c.savePreferences());
 }
 void qtScratchpadAcceptsOnlyLocalCommittedText(){
  Controller c;c.resetPreferences();c.setProperty("paused",false);
  QVERIFY(!c.scratchpadEditable());QVERIFY(!c.setScratchpadText("desktop text"));
  c.openLayout("keyboard-conversation-bottom",false);QVERIFY(c.scratchpadEditable());
  const auto value=QString::fromUtf8("日本語 😀 é");QVERIFY(c.setScratchpadText(value));
  QCOMPARE(c.property("scratchpad").toString(),value);
  QVERIFY(!c.setScratchpadText(QString(QChar(0xd800))));QCOMPARE(c.property("scratchpad").toString(),value);
  c.togglePause();QVERIFY(!c.setScratchpadText("paused"));c.togglePause();
  c.openLayout("keyboard-alphabet-14x4-bottom",false);QVERIFY(!c.scratchpadEditable());
  QVERIFY(!c.setScratchpadText("external"));QCOMPARE(c.property("scratchpad").toString(),value);
  c.resetPreferences();QVERIFY(c.savePreferences());
 }
 void systemKeyboardIsAlwaysEnabled(){
  Controller c;c.resetPreferences();QVERIFY(c.systemKeyboard());QVERIFY(c.localImeEnabled());
  QVERIFY(c.savePreferences());
  auto values=ProfileStore::defaults();values["systemKeyboard"]=false;QString error;
  QVERIFY(ProfileStore(QDir(appConfigDirectory()).filePath("profile.json")).save(values,error));
  {Controller restored;QVERIFY(restored.systemKeyboard());QVERIFY(restored.localImeEnabled());}
  c.resetPreferences();QVERIFY(c.systemKeyboard());QVERIFY(c.savePreferences());
 }
 void systemConversationAllowsPredictions(){
  Controller c;c.resetPreferences();c.setProperty("paused",false);
  c.openLayout("keyboard-conversation-bottom",false);
  QVERIFY(c.scratchpadEditable());QVERIFY(!c.localImeActive());
  QVERIFY(c.setScratchpadText("thank "));QVERIFY(c.displaySuggestions().contains("you"));
  c.setPredictionMode("off");QVERIFY(c.displaySuggestions().isEmpty());
  c.resetPreferences();QVERIFY(c.savePreferences());
 }
 void conversationPredictionsReturnWhenEngineHasNoCandidates(){
  Controller c;c.resetPreferences();c.setProperty("paused",false);c.openLayout("keyboard-conversation-bottom",false);
  LocalImeEditor editor;editor.text="thank ";LocalImeEngine engine;c.attachScratchpad(&editor);c.attachScratchpadInputEngine(&engine);
  QVERIFY(c.localImeActive());QVERIFY(c.setScratchpadText("thank "));
  QVERIFY(c.displaySuggestions().contains("you"));QVERIFY(c.suggestionPrefix().startsWith("suggest:"));
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","NextSuggestions"}}}));QTRY_VERIFY(!c.executingCommands());
  const auto nextPage=c.displaySuggestions();QVERIFY(!nextPage.isEmpty());QVERIFY(!nextPage.contains("you"));
  engine.replace({"candidate"});QCOMPARE(c.displaySuggestions(),QStringList{"candidate"});QVERIFY(c.suggestionPrefix().startsWith("ime:"));
  c.clickCommand("suggest:0");QVERIFY(!c.executingCommands());QCOMPARE(engine.selected,-1);
  engine.replace({});QCOMPARE(c.displaySuggestions(),nextPage);QVERIFY(c.suggestionPrefix().startsWith("suggest:"));
  c.setPredictionMode("off");QVERIFY(c.displaySuggestions().isEmpty());
  engine.replace({"candidate"});QCOMPARE(c.displaySuggestions(),QStringList{"candidate"});
  c.resetPreferences();QVERIFY(c.savePreferences());
 }
 void conversationCapsLockShowsToggleState(){
  Controller c;c.resetPreferences();c.setProperty("paused",false);c.openLayout("keyboard-conversation-bottom",false);
  const QVariantList caps{QVariantMap{{"tag","KeyDown"},{"text","CAPITAL"}},QVariantMap{{"tag","KeyUp"},{"text","CAPITAL"}}};
  QVERIFY(!c.keyToggled(caps));QVERIFY(c.executeCommands(caps));QTRY_VERIFY(!c.executingCommands());QVERIFY(c.keyToggled(caps));
  QVERIFY(c.executeCommands(caps));QTRY_VERIFY(!c.executingCommands());QVERIFY(!c.keyToggled(caps));
  c.resetPreferences();QVERIFY(c.savePreferences());
 }
 void bestEffortPredictionOnly(){
  Controller c;c.resetPreferences();QVERIFY(c.bestEffortPredictionOnly());
  c.setBestEffortPredictionOnly(false);QVERIFY(c.savePreferences());
  {Controller restored;QVERIFY(!restored.bestEffortPredictionOnly());}
  c.setBestEffortPredictionOnly(true);
  c.setProperty("paused",false);
  QString output;int replacements=0;
  c.configureInputMethod([&](QString text){output+=text;return true;},[](QString,bool){return true;});
  c.inputContextChanged(true,false);
  auto context=DesktopTextContext::fromUtf8("different",9,9);context.identity="field";
  c.setDesktopContextProvider([&]{return context;});
  c.setDesktopCompletionProvider([&](const DesktopTextContext &,const QString &,const QString &,bool){++replacements;return false;});
  c.updateDesktopTextContext(context);
  for(auto ch:QString("thank y")){
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text",QString(ch)}}}));
   QTRY_VERIFY(!c.executingCommands());
   context.before+="external";c.updateDesktopTextContext(context);
  }
  const int index=c.displaySuggestions().indexOf("you");QVERIFY(index>=0);
  QCOMPARE(c.formattedSuggestions().at(index),QString("you"));
  c.setProperty("underlineTypedText",true);
  QCOMPARE(c.formattedSuggestions().at(index),QString("<u>y</u>ou"));
  QVERIFY(c.savePreferences());
  {Controller restored;QVERIFY(restored.property("underlineTypedText").toBool());}

  c.clickCommand(c.suggestionPrefix()+QString::number(index));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(output,QString("thank you "));QCOMPARE(replacements,0);
  context.available=false;context.supported=true;c.updateDesktopTextContext(context);
  QVERIFY(!c.displaySuggestions().isEmpty());
  context.privateField=true;c.updateDesktopTextContext(context);QVERIFY(c.displaySuggestions().isEmpty());
  c.resetPreferences();QVERIFY(c.bestEffortPredictionOnly());QVERIFY(c.savePreferences());
  auto values=ProfileStore::defaults();values.remove("bestEffortPredictionOnly");QVERIFY(ProfileStore::valid(values));
  values["bestEffortPredictionOnly"]="true";QVERIFY(!ProfileStore::valid(values));
 }
 void bestEffortDwellSurvivesAutomationFailuresAndIdentityChurn(){
  Controller c;c.resetPreferences();c.setProperty("paused",false);c.setProperty("dwellMs",250);
  QString output;
  c.configureInputMethod([&](QString text){output+=text;return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  auto context=DesktopTextContext::fromUtf8("unrelated",9,9);context.identity="uia:steam-search";context.focusIdentity="win:steam:search";
  c.setDesktopContextProvider([&]{return context;});c.updateDesktopTextContext(context);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","thank y"}}}));QTRY_VERIFY(!c.executingCommands());
  const auto words=c.displaySuggestions();const auto prefix=c.suggestionPrefix();const int index=words.indexOf("you");QVERIFY(index>=0);
  const auto target=prefix+QString::number(index);c.hover(target);QTest::qWait(40);const auto progress=c.hover(target);QVERIFY(progress>0);
  context.identity.clear();context.readFailed=true;context.available=false;context.supported=false;context.before.clear();
  c.updateDesktopTextContext(context);QCOMPARE(c.displaySuggestions(),words);QCOMPARE(c.suggestionPrefix(),prefix);QVERIFY(c.hover(target)>=progress);
  context.readFailed=false;context.identity="uia:recreated-search";context.available=true;context.supported=true;context.before="changed externally";
  c.updateDesktopTextContext(context);QCOMPARE(c.displaySuggestions(),words);QCOMPARE(c.suggestionPrefix(),prefix);
  // A timeout at the instant dwell completes must not make best-effort acceptance fail.
  context.identity.clear();context.readFailed=true;c.updateDesktopTextContext(context);
  QTRY_VERIFY((c.hover(target),output=="thank you "));QTRY_VERIFY(!c.executingCommands());
  context.readFailed=false;context.identity="uia:search";context.privateField=true;c.updateDesktopTextContext(context);QVERIFY(c.displaySuggestions().isEmpty());
  context.readFailed=true;context.identity.clear();context.privateField=false;c.updateDesktopTextContext(context);QVERIFY(c.displaySuggestions().isEmpty());
  context.readFailed=false;context.privateField=false;c.updateDesktopTextContext(context);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","thank y"}}}));QTRY_VERIFY(!c.executingCommands());
  QVERIFY(c.displaySuggestions().contains("you"));const auto stale=c.suggestionPrefix()+"0";
  context.focusIdentity="win:other:field";context.readFailed=true;c.updateDesktopTextContext(context);
  QVERIFY(c.displaySuggestions().isEmpty());const auto before=output;c.clickCommand(stale);QCOMPARE(output,before);
 }
 void caretAwareDwellSurvivesTransientReadButAcceptanceRequiresFreshContext(){
  Controller c;c.resetPreferences();c.setBestEffortPredictionOnly(false);c.setProperty("paused",false);
  c.configureInputMethod([](QString){return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  auto good=DesktopTextContext::fromUtf8("thank y",7,7);good.identity="uia:search";good.focusIdentity="win:steam:search";
  auto context=good;int replacements=0;
  c.setDesktopContextProvider([&]{return context;});
  c.setDesktopCompletionProvider([&](const DesktopTextContext &,const QString &,const QString &,bool){++replacements;return true;});
  c.updateDesktopTextContext(context);const auto words=c.displaySuggestions();const auto prefix=c.suggestionPrefix();
  const int index=words.indexOf("you");QVERIFY(index>=0);const auto target=prefix+QString::number(index);
  context={};context.focusIdentity=good.focusIdentity;context.readFailed=true;
  for(int i=0;i<3;++i){c.updateDesktopTextContext(context);QCOMPARE(c.displaySuggestions(),words);QCOMPARE(c.suggestionPrefix(),prefix);}
  c.clickCommand(target);QCOMPARE(replacements,0);QCOMPARE(c.suggestionPrefix(),prefix);
  context=good;c.updateDesktopTextContext(context);QCOMPARE(c.suggestionPrefix(),prefix);
  c.clickCommand(target);QCOMPARE(replacements,1);
  context={};context.focusIdentity="win:other:field";context.readFailed=true;c.updateDesktopTextContext(context);
  QVERIFY(c.suggestionPrefix()!=prefix);c.clickCommand(target);QCOMPARE(replacements,1);
 }
 void nativeFocusReadFailurePreservesDwellButBlocksUnverifiedAcceptance(){
  for(bool bestEffort:{false,true}){
   Controller c;c.resetPreferences();c.setBestEffortPredictionOnly(bestEffort);c.setProperty("paused",false);c.setProperty("dwellMs",250);
   QString output;int replacements=0;
   c.configureInputMethod([&](QString text){output+=text;return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
   auto good=DesktopTextContext::fromUtf8("thank y",7,7);good.identity="uia:search";good.focusIdentity="win:steam:search";good.windowIdentity="win:steam";
   auto context=good;c.setDesktopContextProvider([&]{return context;});
   c.setDesktopCompletionProvider([&](const DesktopTextContext &,const QString &,const QString &,bool){++replacements;return true;});
   c.updateDesktopTextContext(context);
   if(bestEffort){QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","thank y"}}}));QTRY_VERIFY(!c.executingCommands());}
   const auto words=c.displaySuggestions();const auto prefix=c.suggestionPrefix();const int index=words.indexOf("you");QVERIFY(index>=0);
   const auto target=prefix+QString::number(index);c.hover(target);QTest::qWait(40);const auto progress=c.hover(target);QVERIFY(progress>0);
   for(bool knownWindow:{true,false}){
    context={};context.readFailed=true;if(knownWindow)context.windowIdentity=good.windowIdentity;
    c.updateDesktopTextContext(context);QCOMPARE(c.displaySuggestions(),words);QCOMPARE(c.suggestionPrefix(),prefix);QVERIFY(c.hover(target)>=progress);
   }
   const auto beforeFailure=output;c.clickCommand(target);QCOMPARE(output,beforeFailure);QCOMPARE(replacements,0);QCOMPARE(c.suggestionPrefix(),prefix);
   context=good;c.updateDesktopTextContext(context);QCOMPARE(c.suggestionPrefix(),prefix);
   c.clickCommand(target);QTRY_VERIFY(!c.executingCommands());
   if(bestEffort)QCOMPARE(output,QString("thank you "));else QCOMPARE(replacements,1);
   const auto previous=c.suggestionPrefix();context={};context.readFailed=true;context.windowIdentity="win:other";c.updateDesktopTextContext(context);
   QVERIFY(c.suggestionPrefix()!=previous);
   const auto before=output;const auto committed=replacements;c.clickCommand(c.suggestionPrefix()+"0");QCOMPARE(output,before);QCOMPARE(replacements,committed);
   context={};c.updateDesktopTextContext(context); // Confirmed absence still invalidates.
   const auto emptyPrefix=c.suggestionPrefix();context=good;c.updateDesktopTextContext(context);QVERIFY(c.suggestionPrefix()!=emptyPrefix);
   context.privateField=true;c.updateDesktopTextContext(context);QVERIFY(c.displaySuggestions().isEmpty());
   context={};context.readFailed=true;context.windowIdentity=good.windowIdentity;c.updateDesktopTextContext(context);QVERIFY(c.displaySuggestions().isEmpty());
  }
 }
 void redundantPredictionRefreshPreservesDwell(){
  Controller c;c.resetPreferences();c.setProperty("paused",false);c.setProperty("dwellMs",250);
  QString output;c.configureInputMethod([&](QString text){output+=text;return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  DesktopTextContext context;context.identity="field";c.setDesktopContextProvider([&]{return context;});c.updateDesktopTextContext(context);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","thank y"}}}));QTRY_VERIFY(!c.executingCommands());
  const auto words=c.displaySuggestions();const auto prefix=c.suggestionPrefix();const int index=words.indexOf("you");QVERIFY(index>=0);
  const auto target=prefix+QString::number(index);c.hover(target);QTest::qWait(40);const auto progress=c.hover(target);QVERIFY(progress>0);
  for(int i=0;i<3;++i){c.inputContextChanged(true,false);QCOMPARE(c.displaySuggestions(),words);QCOMPARE(c.suggestionPrefix(),prefix);QVERIFY(c.hover(target)>=progress);}
  QTRY_VERIFY((c.hover(target),output=="thank you "));QTRY_VERIFY(!c.executingCommands());
 }
 void unchangedPredictionWordsStillInvalidateChangedAcceptanceContext(){
  Controller c;c.resetPreferences();c.setBestEffortPredictionOnly(false);c.setProperty("paused",false);
  c.configureInputMethod([](QString){return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  auto context=DesktopTextContext::fromUtf8("thank y",7,7);context.identity="field";
  c.setDesktopContextProvider([&]{return context;});int replacements=0;
  c.setDesktopCompletionProvider([&](const DesktopTextContext &,const QString &,const QString &,bool){++replacements;return true;});
  c.updateDesktopTextContext(context);const auto words=c.displaySuggestions();QVERIFY(words.contains("you"));
  for(bool changeField:{false,true}){
   const auto prefix=c.suggestionPrefix(),target=prefix+QString::number(words.indexOf("you"));
   if(changeField)context.identity="other-field";else context.after="remaining text";
   c.updateDesktopTextContext(context);QCOMPARE(c.displaySuggestions(),words);QVERIFY(c.suggestionPrefix()!=prefix);
   c.clickCommand(target);QCOMPARE(replacements,0);
  }
 }
 void predictionUnderlineRequiresBestEffort(){
  Controller c;c.resetPreferences();c.setProperty("underlineTypedText",true);
  c.setBestEffortPredictionOnly(false);
  c.updateDesktopTextContext(DesktopTextContext::fromUtf8("hel",3,3));
  c.setProperty("suggestions",QStringList{"hello","<hello>&"});
  QCOMPARE(c.formattedSuggestions(),(QStringList{"hello","&lt;hello&gt;&amp;"}));
  c.resetPreferences();QVERIFY(!c.property("underlineTypedText").toBool());QVERIFY(c.savePreferences());
  auto values=ProfileStore::defaults();values.remove("underlineTypedText");QVERIFY(ProfileStore::valid(values));
  values["underlineTypedText"]="true";QVERIFY(!ProfileStore::valid(values));
 }
 void releaseHeldKeysForPredictionsPersists(){
  Controller c;c.resetPreferences();QVERIFY(!c.property("releaseHeldKeysForPredictions").toBool());
  c.setProperty("releaseHeldKeysForPredictions",true);QVERIFY(c.savePreferences());
  {Controller restored;QVERIFY(restored.property("releaseHeldKeysForPredictions").toBool());}
  c.resetPreferences();QVERIFY(!c.property("releaseHeldKeysForPredictions").toBool());QVERIFY(c.savePreferences());
  auto values=ProfileStore::defaults();values.remove("releaseHeldKeysForPredictions");QVERIFY(ProfileStore::valid(values));
  values["releaseHeldKeysForPredictions"]="true";QVERIFY(!ProfileStore::valid(values));
 }
 void predictionsWithHeldKeysRespectSetting(){
  for(bool enabled:{false,true})for(const QString name:{"LSHIFT","LCONTROL","A","LEFT","BACK"}){
   Controller c;c.resetPreferences();c.openLayout("keyboard-conversation-bottom",false);c.setProperty("paused",false);
   c.setProperty("releaseHeldKeysForPredictions",enabled);
   QVERIFY(c.setScratchpadText("thank y"));
   QVERIFY(c.executeCommands({QVariantMap{{"tag","KeyToggle"},{"text",name}}}));QTRY_VERIFY(!c.executingCommands());
   c.clickCommand(c.suggestionPrefix()+"0");QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(c.property("scratchpad").toString(),enabled?QString("thank you "):QString("thank y"));
   if(name=="LSHIFT"||name=="LCONTROL")QCOMPARE(c.modifierStates()[name].toString(),QString("locked"));
   c.togglePause();
  }
 }
 void nativePredictionsReleaseKeysAndRejectStaleTargets(){
  for(bool stale:{false,true}){
   Controller c;c.resetPreferences();c.setBestEffortPredictionOnly(false);c.setProperty("paused",false);
   c.setProperty("releaseHeldKeysForPredictions",true);
   int replacements=0;
   c.configureInputMethod([](QString){return true;},[](QString,bool){return true;});
   c.inputContextChanged(true,false);
   // Use local key ownership without requiring desktop authorization in tests.
   c.openLayout("keyboard-conversation-bottom",false);
   QVERIFY(c.executeCommands({QVariantMap{{"tag","KeyToggle"},{"text","LCONTROL"}}}));QTRY_VERIFY(!c.executingCommands());
   auto layout=c.property("layout").toMap();QVariantList keys;
   for(const auto &key:layout["keys"].toList())if(key.toMap()["kind"]!="Scratchpad")keys<<key;
   layout["keys"]=keys;c.setProperty("layout",layout);
   DesktopTextContext context;context.supported=true;context.available=true;context.identity="field";context.before="thank y";
   c.setDesktopContextProvider([&]{return context;});c.updateDesktopTextContext(context);
   c.setDesktopCompletionProvider([&](const DesktopTextContext &,const QString &,const QString &,bool){
    if(!c.heldKeys().isEmpty())return false;
    ++replacements;return true;
   });
   const auto command=c.suggestionPrefix()+"0";
   if(stale)context.identity="other-field";
   c.clickCommand(command);QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(replacements,stale?0:1);QVERIFY(c.heldKeys().contains("LCONTROL"));
   QCOMPARE(c.modifierStates()["LCONTROL"].toString(),QString("locked"));
   c.togglePause();
  }
 }
 void predictionConsumesLatchedModifierWhenEnabled(){
  Controller c;c.resetPreferences();c.openLayout("keyboard-conversation-bottom",false);c.setProperty("paused",false);
  c.setProperty("releaseHeldKeysForPredictions",true);QVERIFY(c.setScratchpadText("thank y"));
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","LShift"}}}));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.modifierStates()["LSHIFT"].toString(),QString("latched"));
  c.clickCommand(c.suggestionPrefix()+"0");QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.property("scratchpad").toString(),QString("thank you "));QVERIFY(c.modifierStates().isEmpty());
 }
 void predictionUnicodeModePersists(){
  Controller c;c.resetPreferences();QCOMPARE(c.predictionUnicodeMode(),QString("nonAscii"));
  c.setPredictionUnicodeMode("always");QVERIFY(c.savePreferences());
  {Controller restored;QCOMPARE(restored.predictionUnicodeMode(),QString("always"));}
  c.setPredictionUnicodeMode("invalid");QCOMPARE(c.predictionUnicodeMode(),QString("always"));
  c.resetPreferences();QCOMPARE(c.predictionUnicodeMode(),QString("nonAscii"));QVERIFY(c.savePreferences());
  auto values=ProfileStore::defaults();values.remove("predictionUnicodeMode");QVERIFY(ProfileStore::valid(values));
  for(const QJsonValue invalid:{QJsonValue("invalid"),QJsonValue(1),QJsonValue(false)}){values["predictionUnicodeMode"]=invalid;QVERIFY(!ProfileStore::valid(values));}
 }
 void predictionLanguagePersists(){
  Controller c;c.resetPreferences();QCOMPARE(c.predictionLanguage(),QString("eng"));
  c.setPredictionLanguage("spa");QCOMPARE(c.predictionLanguage(),QString("spa"));QVERIFY(c.savePreferences());
  {Controller restored;QCOMPARE(restored.predictionLanguage(),QString("spa"));}
  c.setPredictionLanguage("invalid");QCOMPARE(c.predictionLanguage(),QString("spa"));
  c.setPredictionLanguage("jpn");QCOMPARE(c.predictionLanguage(),QString("jpn"));
  c.resetPreferences();QCOMPARE(c.predictionLanguage(),QString("eng"));QVERIFY(c.savePreferences());
 }
 void transitionPreferences(){
  Controller c;c.resetPreferences();QCOMPARE(c.property("keyboardTransition").toString(),QString("instant"));
  QCOMPARE(c.property("transitionDurationMs").toInt(),180);
  QVERIFY(c.setProperty("keyboardTransition","rows"));QVERIFY(c.setProperty("transitionDurationMs",320));QVERIFY(c.savePreferences());
  Controller restored;QCOMPARE(restored.property("keyboardTransition").toString(),QString("rows"));
  QCOMPARE(restored.property("transitionDurationMs").toInt(),320);
  restored.resetPreferences();QCOMPARE(restored.property("keyboardTransition").toString(),QString("instant"));
  QCOMPARE(restored.property("transitionDurationMs").toInt(),180);
 }
 void clickDurationPreferences(){
  Controller c;c.resetPreferences();QCOMPARE(c.property("clickDurationMs").toInt(),0);
  QVERIFY(c.setProperty("clickDurationMs",175));QVERIFY(c.savePreferences());
  Controller restored;QCOMPARE(restored.property("clickDurationMs").toInt(),175);
  restored.resetPreferences();QCOMPARE(restored.property("clickDurationMs").toInt(),0);
 }
 void allGroupDwellTimes(){
  Controller c;c.resetPreferences();c.setGroupDwellTime("Alphabet",950);
  c.setAllGroupDwellTimes(1500);
  QCOMPARE(c.property("dwellMs").toInt(),1500);
  const auto groups=c.groupDwellTimes();QCOMPARE(groups.size(),12);
  for(const auto &value:groups)QCOMPARE(value.toInt(),1500);
  c.setGroupDwellTime("Alphabet",1000);
  QCOMPARE(c.groupDwellTimes().value("Alphabet").toInt(),1000);
  QCOMPARE(c.groupDwellTimes().value("Numbers").toInt(),1500);
  c.setAllGroupDwellTimes(2500);
  for(const auto &value:c.groupDwellTimes())QCOMPARE(value.toInt(),2500);
  c.setAllGroupDwellTimes(2550);c.setGroupDwellTime("Alphabet",2550);
  QCOMPARE(c.property("dwellMs").toInt(),2500);
  QCOMPARE(c.groupDwellTimes().value("Alphabet").toInt(),2500);
  QVERIFY(c.savePreferences());
  Controller restored;QCOMPARE(restored.groupDwellTimes(),c.groupDwellTimes());
  QCOMPARE(restored.property("dwellMs").toInt(),2500);restored.resetPreferences();
 }
 void legacyDwellSliderLimits(){
  auto values=ProfileStore::defaults();values["dwellMs"]=3000;
  values["groupDwellTimes"]=QJsonObject{{"Alphabet",3000},{"Numbers",1200}};
  values["targetStartDwellMs"]=3000;values["targetConfirmDwellMs"]=2800;
  QString error;QVERIFY(ProfileStore(appConfigDirectory()+"/profile.json").save(values,error,true));
  Controller c;QCOMPARE(c.property("dwellMs").toInt(),2500);
  QCOMPARE(c.groupDwellTimes().value("Alphabet").toInt(),2500);
  QCOMPARE(c.groupDwellTimes().value("Numbers").toInt(),1200);
  QCOMPARE(c.property("targetStartDwellMs").toInt(),2500);
  QCOMPARE(c.property("targetConfirmDwellMs").toInt(),2500);
  c.resetPreferences();
 }
 void groupDwellTimingAndPersistence(){
  {
   Controller c;c.resetPreferences();c.setProperty("dwellMs",850);
   QCOMPARE(c.dwellDuration("suggest:0"),850);
   c.setGroupDwellTime("Predictions",1200);QCOMPARE(c.dwellDuration("suggest:0"),1200);
   c.setGroupDwellTime("Alphabet",950);c.setGroupDwellTime("Numbers",1300);
   c.setProperty("layout",QVariantMap{{"keys",QVariantList{
    QVariantMap{{"dwellGroup","Alphabet"},{"dwell",1100}},
    QVariantMap{{"dwellGroup","Numbers"}},
    QVariantMap{{"dwellGroup","Alphabet"},{"dwell",600},{"individualDwell",true}},
    QVariantMap{{"dwellGroup","Alphabet"},{"dwell",0},{"individualDwell",true}},
    QVariantMap{{"dwell",1150}}
   }}});
   QCOMPARE(c.dwellDuration("key:0"),950);QCOMPARE(c.dwellDuration("key:1"),1300);
   QCOMPARE(c.dwellDuration("key:2"),600);QCOMPARE(c.dwellDuration("key:3"),850);
   QCOMPARE(c.dwellDuration("key:4"),1150);QCOMPARE(c.dwellDuration("key:99"),850);
   c.setGroupDwellTime("Alphabet",20);QCOMPARE(c.dwellDuration("key:0"),950);
   c.setGroupDwellTime("Unknown",750);QVERIFY(!c.groupDwellTimes().contains("Unknown"));
   QVERIFY(c.savePreferences());
  }
  {
   Controller c;QCOMPARE(c.groupDwellTimes().value("Alphabet").toInt(),950);
   QCOMPARE(c.dwellDuration("suggest:0"),1200);
   c.resetPreferences();QVERIFY(c.groupDwellTimes().isEmpty());QCOMPARE(c.dwellDuration("suggest:0"),750);
  }
 }
 void pocketSpeechPreferencesAndVoiceManagement(){
  ProfileStore store(appConfigDirectory()+"/profile.json");QString error;QVERIFY(store.save(ProfileStore::defaults(),error,true));
  QTemporaryDir dir;QVERIFY(dir.isValid());const auto source=dir.filePath("Test voice.safetensors");QVERIFY(writePocketVoiceFixture(source));QString id;
  {
   Controller c;QCOMPARE(c.speechEngine(),QString("system"));c.setSpeechEngine("invalid");QCOMPARE(c.speechEngine(),QString("system"));
   c.setSpeechEngine("pocket");c.setPocketRuntime("runtime path");c.setPocketModel("model path");
   QVERIFY(c.importSpeechVoice(QUrl::fromLocalFile(source)));id=c.speechVoice();QVERIFY(!id.isEmpty());
   QVERIFY(c.renameSpeechVoice("Alice"));QVERIFY(!c.importSpeechVoice(QUrl("https://example.com/voice.safetensors")));QVERIFY(c.savePreferences());
  }
  {
   Controller c;QCOMPARE(c.speechEngine(),QString("pocket"));QCOMPARE(c.pocketRuntime(),QString("runtime path"));QCOMPARE(c.pocketModel(),QString("model path"));QCOMPARE(c.speechVoice(),id);
   c.setSpeechVoice("../../outside");QCOMPARE(c.speechVoice(),id);QVERIFY(c.removeSpeechVoice());QVERIFY(c.speechVoice().isEmpty());c.resetPreferences();QCOMPARE(c.speechEngine(),QString("system"));QVERIFY(c.pocketRuntime().isEmpty());
  }
  auto values=ProfileStore::defaults();values["speechEngine"]="invalid";QVERIFY(!ProfileStore::valid(values));values["speechEngine"]="pocket";QVERIFY(ProfileStore::valid(values));values["speechVoice"]=42;QVERIFY(!ProfileStore::valid(values));
  Controller restricted(true);restricted.setSpeechEngine("pocket");QCOMPARE(restricted.speechEngine(),QString("system"));QVERIFY(!restricted.importSpeechVoice(QUrl::fromLocalFile(source)));
 }
 void speechProfilesConfigureConversationAndPersist(){
  ProfileStore store(appConfigDirectory()+"/profile.json");QString error;
  QVERIFY(store.save(ProfileStore::defaults(),error,true));
  {
   Controller c;c.openLayout("keyboard-conversation-bottom",false);
   QCOMPARE(c.getSpeechProfiles().size(),1);
   QVERIFY(!c.createSpeechProfile("  "));
   QVERIFY(c.createSpeechProfile("Care"));
   QVERIFY(!c.addSpeechItem("", "Please help"));
   QVERIFY(c.addSpeechItem("Help","Please help me adjust my headrest."));
   auto speechKeys=[&]{QVariantList result;for(const auto &entry:c.property("layout").toMap()["keys"].toList()){
    const auto key=entry.toMap();for(const auto &command:key["commands"].toList())if(command.toMap()["text"]=="SpeakLabel")result<<key;
   }return result;};
   auto keys=speechKeys();QCOMPARE(keys.size(),12);
   QCOMPARE(keys[0].toMap()["label"].toString(),QString("Help"));
   QCOMPARE(keys[0].toMap()["commands"].toList()[0].toMap()["label"].toString(),QString("Please help me adjust my headrest."));
   QVERIFY(!keys[1].toMap()["unavailableReason"].toString().isEmpty());
   for(int i=1;i<12;++i)QVERIFY(c.addSpeechItem(QString::number(i),"A phrase"));
   QVERIFY(!c.addSpeechItem("Overflow","No"));
   QVERIFY(!c.updateSpeechItem(12,"Invalid","No"));
   QVERIFY(c.updateSpeechItem(0,"Water","Please bring water."));
   c.setActiveSpeechProfile(0);QCOMPARE(speechKeys()[0].toMap()["label"].toString(),QString("suction"));
   c.setActiveSpeechProfile(1);QCOMPARE(speechKeys()[0].toMap()["label"].toString(),QString("Water"));
   c.openLayout("keyboard-conversation-top",false);
   QCOMPARE(speechKeys().size(),12);
   QCOMPARE(speechKeys()[0].toMap()["label"].toString(),QString("Water"));
   QCOMPARE(speechKeys()[0].toMap()["commands"].toList()[0].toMap()["label"].toString(),QString("Please bring water."));
   c.setActiveSpeechProfile(999);QCOMPARE(c.activeSpeechProfile(),1);
   c.removeSpeechItem(1);QCOMPARE(c.getSpeechProfiles()[1].toMap()["items"].toList().size(),11);
   QVERIFY(c.renameSpeechProfile("Daily care"));QVERIFY(c.savePreferences());
  }
  {
   Controller c;QCOMPARE(c.activeSpeechProfile(),1);QCOMPARE(c.getSpeechProfiles()[1].toMap()["name"].toString(),QString("Daily care"));
   c.deleteSpeechProfile();QCOMPARE(c.activeSpeechProfile(),0);QCOMPARE(c.getSpeechProfiles().size(),1);
   c.deleteSpeechProfile();QCOMPARE(c.getSpeechProfiles().size(),1);c.resetPreferences();
  }
 }
 void speechProfileActionsCycle(){
  ProfileStore store(appConfigDirectory()+"/profile.json");QString error;
  QVERIFY(store.save(ProfileStore::defaults(),error,true));
  Controller c;c.openLayout("keyboard-conversation-bottom",false);
  auto activate=[&](QString action){
   QString key;const auto keys=c.property("layout").toMap()["keys"].toList();
   for(int i=0;i<keys.size();++i)
    for(const auto &command:keys[i].toMap()["commands"].toList())
     if(command.toMap()["text"]==action)key=QString("key:%1").arg(i);
   QVERIFY(!key.isEmpty());c.clickCommand(key);
   QTRY_VERIFY(!c.executingCommands());
  };
  activate("NextSpeechProfile");QCOMPARE(c.activeSpeechProfile(),0);
  activate("PreviousSpeechProfile");QCOMPARE(c.activeSpeechProfile(),0);
  QVERIFY(c.createSpeechProfile("Care"));
  QVERIFY(c.createSpeechProfile("Daily"));
  activate("NextSpeechProfile");QCOMPARE(c.activeSpeechProfile(),0);
  activate("PreviousSpeechProfile");QCOMPARE(c.activeSpeechProfile(),2);
  activate("PreviousSpeechProfile");QCOMPARE(c.activeSpeechProfile(),1);
  activate("NextSpeechProfile");QCOMPARE(c.activeSpeechProfile(),2);
  c.resetPreferences();
 }
 void hiddenLayoutsDoNotReplaceStartupKeyboard(){
  ProfileStore store(appConfigDirectory()+"/profile.json");QString error;
  QVERIFY(store.save(ProfileStore::defaults(),error));
  {
   Controller c;
   c.openLayout("main-14x1-top",false);
   for(const auto &hidden:{"mouse-14x1-bottom","minimized-off-screen-bottom"}){
    c.openLayout(hidden,false);
    QCOMPARE(c.property("layoutName").toString(),QString(hidden));
    c.setProperty("dwellMs",1250);QVERIFY(c.savePreferences());
    const auto saved=store.load().values;
    QCOMPARE(saved["startLayout"].toString(),QString("main-14x1-top"));
    QCOMPARE(saved["dwellMs"].toInt(),1250);
   }
  }
  {Controller c;QCOMPARE(c.property("layoutName").toString(),QString("main-14x1-top"));c.resetPreferences();}
 }
 void hiddenSavedStartupFallsBackToDefault(){
  ProfileStore store(appConfigDirectory()+"/profile.json");QString error;
  auto values=ProfileStore::defaults();values["startLayout"]="mouse-14x1-bottom";
  QVERIFY(store.save(values,error));
  {
   Controller c;
   QCOMPARE(c.property("layoutName").toString(),ProfileStore::defaults()["startLayout"].toString());
   c.openLayout("mouse-14x1-bottom",false);QVERIFY(c.savePreferences());
   QCOMPARE(store.load().values["startLayout"].toString(),ProfileStore::defaults()["startLayout"].toString());
  }
  {Controller c;QCOMPARE(c.property("layoutName").toString(),ProfileStore::defaults()["startLayout"].toString());c.resetPreferences();}
 }
 void signInConversationScratchpadIsEditableWithoutSavingText(){
  QTemporaryDir directory;const auto previous=qgetenv("GAZE_GRID_CONFIG_DIR");
  qputenv("GAZE_GRID_CONFIG_DIR",directory.path().toUtf8());
  auto values=ProfileStore::defaults();values["startLayout"]="keyboard-conversation-bottom";
  values["predictionMode"]="context";values["learning"]=true;
  {
   Controller controller(true,values);
   QVERIFY(controller.isSignInMode());
   QCOMPARE(controller.property("layoutName").toString(),QString("keyboard-conversation-bottom"));
   QCOMPARE(controller.predictionMode(),QString("off"));
   controller.setPredictionMode("context");controller.setLearning(true);
   controller.inputContextChanged(true,false);
   QVERIFY(controller.scratchpadEditable());
   QVERIFY(controller.setScratchpadText("draft"));
   QCOMPARE(controller.property("scratchpad").toString(),QString("draft"));
   QVERIFY(controller.setScratchpadText(""));
   QVERIFY(controller.executeCommands({QVariantMap{{"tag","Text"},{"text","private42 "}}}));
   QTest::qWait(50);
   QCOMPARE(controller.property("scratchpad").toString(),QString("private42 "));
   QVERIFY(controller.property("suggestions").toStringList().isEmpty());
   QCOMPARE(controller.predictionMode(),QString("off"));
   controller.openLayout("keyboard-alphabet-14x4-bottom",false);
   QVERIFY(!controller.scratchpadEditable());
   QVERIFY(!controller.setScratchpadText("desktop"));
   QVERIFY(!controller.savePreferences());controller.resetPreferences();controller.resetLearning();
   controller.setGazeEnabled(false);controller.setMagnifierEnabled(true);
   QVERIFY(controller.isMagnifierEnabled());
   controller.setMagnifierEnabled(false);QVERIFY(!controller.isMagnifierEnabled());
  }
  const bool noFiles=QDir(directory.path()).entryList(QDir::Files).isEmpty();
  if(previous.isNull())qunsetenv("GAZE_GRID_CONFIG_DIR");else qputenv("GAZE_GRID_CONFIG_DIR",previous);
  QVERIFY(noFiles);
 }
 void overlapDwellOrdersModifiersAndDoesNotRetrigger(){
  Controller c;overlapLayout(c,{overlapKey("Text","a"),overlapKey("Text","b"),overlapKey("Action","LeftShift")});
  const QStringList targets{"key:1","key:0","key:2","key:0"};
  c.hoverKeys(targets);QTest::qWait(20);c.hoverKeys(targets);
  QTRY_COMPARE(c.property("scratchpad").toString(),QString("Ab"));
  for(int i=0;i<6;++i){c.hoverKeys(targets);QTest::qWait(20);}
  QCOMPARE(c.property("scratchpad").toString(),QString("Ab"));
  c.hoverKeys({});c.hoverKeys(targets);QTest::qWait(20);c.hoverKeys(targets);
  QTRY_COMPARE(c.property("scratchpad").toString(),QString("AbAb"));
 }
 void overlapDwellGraceResumesOnlySelectedKeys(){
  RetryTracker tracker;Controller c(false,{},&tracker);
  c.setGazeEnabled(true);QTRY_VERIFY(c.isTrackerConnected());
  overlapLayout(c,{overlapKey("Text","a",500),overlapKey("Text","b",500)});
  c.setDwellGraceMs(150);
  c.hoverKeys({"key:0"});QTest::qWait(60);
  const double before=c.hoverKeys({"key:0"})["key:0"].toDouble();QVERIFY(before>0);
  c.hoverKeys({"key:1"});QTest::qWait(50);
  QVERIFY(c.hoverKeys({"key:1"})["key:1"].toDouble()>0);
  const double resumed=c.hoverKeys({"key:0"})["key:0"].toDouble();
  QVERIFY(qAbs(resumed-before)<.03);QVERIFY(c.property("scratchpad").toString().isEmpty());
  c.hoverKeys({});QTest::qWait(170);
  QCOMPARE(c.hoverKeys({"key:0"})["key:0"].toDouble(),0.0);
 }
 void overlapDwellKeepsIndependentTimers(){
  Controller c;overlapLayout(c,{overlapKey("Text","a",10),overlapKey("Text","b",100)});
  c.hoverKeys({"key:0","key:1"});QTest::qWait(20);c.hoverKeys({"key:0","key:1"});
  QTRY_COMPARE(c.property("scratchpad").toString(),QString("a"));
  // Leaving A does not restart B's dwell timer.
  c.hoverKeys({"key:1"});
  for(int i=0;i<8;++i){QTest::qWait(20);c.hoverKeys({"key:1"});}
  QTRY_COMPARE(c.property("scratchpad").toString(),QString("ab"));
 }
 void overlapPendingCancelsOnLeavePauseAndNavigation(){
  for(const QString event:{"leave","pause","navigate","failure"}){
   Controller c;auto slow=overlapKey("Wait","80");
   if(event=="navigate")slow=overlapKey("ChangeKeyboard","keyboard-alphabet-14x4-bottom");
   if(event=="failure")slow=overlapKey("Action","UnsupportedAction");
   overlapLayout(c,{slow,overlapKey("Text","b")});
   c.hoverKeys({"key:0","key:1"});QTest::qWait(20);c.hoverKeys({"key:0","key:1"});
   if(event=="leave")c.hoverKeys({"key:0"});
   if(event=="pause")c.togglePause();
   QTest::qWait(120);QVERIFY(c.property("scratchpad").toString().isEmpty());
   if(event=="navigate")QCOMPARE(c.property("layoutName").toString(),QString("keyboard-alphabet-14x4-bottom"));
  }
 }
 void overlapOptOutAndGridUseOneTarget(){
  for(const QString mode:{"canvas","grid"}){
   Controller c;overlapLayout(c,{overlapKey("Text","a"),overlapKey("Text","b")});
   auto layout=c.property("layout").toMap();layout["layoutMode"]=mode;layout["activateoverlappingkeys"]=mode=="grid";
   c.setProperty("layout",layout);
   c.hoverKeys({"key:1","key:0"});QTest::qWait(20);c.hoverKeys({"key:1","key:0"});
   QTRY_COMPARE(c.property("scratchpad").toString(),QString("b"));
  }
 }
 void overlapRepeatAndClickConsumption(){
  Controller c;c.configureInputMethod([](QString){return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  auto a=overlapKey("Text","a"),b=overlapKey("Text","b");a["mode"]="Repeat";b["mode"]="Repeat";
  overlapLayout(c,{a,b});c.setProperty("repeatIntervalMs",40);
  for(int i=0;i<12;++i){c.hoverKeys({"key:0","key:1"});QTest::qWait(20);}
  c.hoverKeys({});QTRY_VERIFY(!c.executingCommands());
  const auto text=c.property("scratchpad").toString();QVERIFY(text.size()>=4);
  QCOMPARE(text,QString("ab").repeated(text.size()/2));
  overlapLayout(c,{overlapKey("Text","a"),overlapKey("Text","b")});c.setProperty("scratchpad",QString());
  c.clickCommand("key:1");QTRY_COMPARE(c.property("scratchpad").toString(),QString("b"));
  for(int i=0;i<6;++i){c.hoverKeys({"key:0","key:1"});QTest::qWait(20);}
  QCOMPARE(c.property("scratchpad").toString(),QString("ba"));
 }
 void overlapPauseAndEditControlsAreExclusive(){
  Controller c;overlapLayout(c,{overlapKey("Text","a"),overlapKey("Action","Sleep"),overlapKey("Action","Sleep")});
  const QStringList targets{"key:0","key:1","key:2"};
  for(int i=0;i<6;++i){c.hoverKeys(targets);QTest::qWait(20);}
  QVERIFY(c.property("paused").toBool());QVERIFY(c.property("scratchpad").toString().isEmpty());
  c.hoverKeys({});for(int i=0;i<6;++i){c.hoverKeys(targets);QTest::qWait(20);}
  QVERIFY(!c.property("paused").toBool());QVERIFY(c.property("scratchpad").toString().isEmpty());
  overlapLayout(c,{overlapKey("Action","MoveModeToggle"),overlapKey("Text","a")});
  for(int i=0;i<6;++i){c.hoverKeys({"key:0","key:1"});QTest::qWait(20);}
  QVERIFY(c.property("sizeMoveMode").toBool());QVERIFY(c.property("scratchpad").toString().isEmpty());
 }
 void keyboardBackgroundIsPerLayout(){
  Controller c;c.openLayout("size-move-demo",false);c.setProperty("saveCanvasChanges",false);
  auto layout=c.property("layout").toMap();
  QCOMPARE(layout.value("transparentbackground").toString(),QString("true"));
  QCOMPARE(layout.value("backgroundclickthrough").toString(),QString("true"));
  c.openLayout("main-14x1-bottom",false);layout=c.property("layout").toMap();
  QVERIFY(!layout.contains("transparentbackground"));
  QVERIFY(!layout.contains("backgroundclickthrough"));
  QVERIFY(c.metaObject()->indexOfProperty("transparentKeyboardBackground")<0);
  QVERIFY(c.metaObject()->indexOfProperty("keyboardBackgroundClickThrough")<0);
 }
 void keyboardInputMask(){
  Controller c;QWindow window;
  c.updateKeyboardMask(&window,{QRectF(0,0,40,40),QRectF(60,0,40,40)},true);
  QVERIFY(window.mask().contains(QPoint(20,20)));
  QVERIFY(!window.mask().contains(QPoint(50,20)));
  QVERIFY(window.mask().contains(QPoint(80,20)));
  c.updateKeyboardMask(&window,{QRectF(10,50,20,20)},true);
  QVERIFY(!window.mask().contains(QPoint(20,20)));
  QVERIFY(window.mask().contains(QPoint(20,60)));
  c.updateKeyboardMask(&window,{},true);
  QVERIFY(!window.mask().isEmpty());QVERIFY(!window.mask().contains(QPoint(0,0)));
  c.updateKeyboardMask(&window,{},false);QVERIFY(window.mask().isEmpty());
 }

 void canvasModeDwellDoesNotRetrigger(){
  Controller c;c.openLayout("size-move-demo",false);c.setProperty("saveCanvasChanges",false);c.setProperty("dwellMs",20);
  c.hover("key:0");QTest::qWait(30);c.hover("key:0");
  QTRY_VERIFY(!c.executingCommands());QVERIFY(c.property("sizeMoveMode").toBool());
  for(int i=0;i<8;++i){
   c.canvasEditAt(.15,.10,true);QTest::qWait(25);
   QCOMPARE(c.property("canvasEditMode").toString(),QString("move"));
  }
  c.canvasEditAt(.50,.10,true);QTest::qWait(30);c.canvasEditAt(.50,.10,true);
  QTRY_VERIFY(!c.executingCommands());QCOMPARE(c.property("canvasEditMode").toString(),QString("size"));
  for(int i=0;i<8;++i){c.canvasEditAt(.50,.10,true);QTest::qWait(25);QCOMPARE(c.property("canvasEditMode").toString(),QString("size"));}
  c.canvasEditAt(.99,.99,true);c.canvasEditAt(.50,.10,true);QTest::qWait(30);c.canvasEditAt(.50,.10,true);
  QTRY_VERIFY(!c.executingCommands());QVERIFY(!c.property("sizeMoveMode").toBool());
  for(int i=0;i<8;++i){c.hover("key:8");QTest::qWait(25);QVERIFY(!c.property("sizeMoveMode").toBool());}
 }
 void canvasPlacementDwell(){
  Controller c;c.openLayout("size-move-demo",false);c.setProperty("saveCanvasChanges",false);c.setProperty("dwellMs",10);
  auto dwellAt=[&](double x,double y){c.canvasEditAt(x,y,true);QTest::qWait(20);c.canvasEditAt(x,y,true);};
  c.activate("MoveModeToggle");QCOMPARE(c.property("canvasEditMode").toString(),QString("move"));
  dwellAt(.15,.60);QCOMPARE(c.property("sizeMoveSelection").toInt(),3);
  dwellAt(.15,.60);QCOMPARE(c.property("sizeMoveSelection").toInt(),3);
  const auto scratch=c.property("scratchpad");
  dwellAt(.40,.60);QCOMPARE(c.property("sizeMoveSelection").toInt(),-1);
  auto rect=[&]{return c.property("layout").toMap()["keys"].toList()[3].toMap();};
  QCOMPARE(rect()["col"].toDouble(),30.0);QCOMPARE(rect()["row"].toDouble(),46.0);
  dwellAt(.40,.60);QCOMPARE(c.property("sizeMoveSelection").toInt(),-1);
  c.activate("SizeModeToggle");QCOMPARE(c.property("canvasEditMode").toString(),QString("size"));
  c.clickCommand("key:3");c.canvasEditAt(.40,.60,true);
  dwellAt(.65,.90);QCOMPARE(rect()["width"].toDouble(),35.0);QCOMPARE(rect()["height"].toDouble(),44.0);
  c.activate("MoveModeToggle");c.clickCommand("key:3");c.canvasEditAt(.4,.6,true);
  c.canvasEditAt(.9,.9,true);QTest::qWait(20);c.canvasEditAt(.9,.9,false);
  QCOMPARE(c.property("sizeMoveSelection").toInt(),3);
  c.canvasEditAt(.9,.9,true);dwellAt(1,1);
  QCOMPARE(rect()["col"].toDouble(),65.0);QCOMPARE(rect()["row"].toDouble(),56.0);
  QCOMPARE(c.property("scratchpad"),scratch);
  c.activate("MoveModeToggle");QVERIFY(!c.property("sizeMoveMode").toBool());
  QCOMPARE(c.property("sizeMoveSelection").toInt(),-1);
 }
 void sizeMoveMode(){
  Controller c;c.openLayout("size-move-demo",false);c.setProperty("saveCanvasChanges",false);
  QVERIFY(!c.property("layout").toMap().contains("error"));
  QVERIFY(!c.setCanvasKeyRect(3,1,2,20,20));
  c.clickCommand("key:0");QTRY_VERIFY(!c.executingCommands());
  QVERIFY(c.property("sizeMoveMode").toBool());
  const auto original=c.property("layout").toMap();
  QVERIFY(!c.setCanvasKeyRect(-1,1,2,20,20));
  QVERIFY(!c.setCanvasKeyRect(3,-1,2,20,20));
  QVERIFY(!c.setCanvasKeyRect(3,90,2,20,20));
  QVERIFY(!c.setCanvasKeyRect(3,1,2,0,20));
  QCOMPARE(c.property("layout").toMap(),original);
  const auto scratch=c.property("scratchpad");c.clickCommand("key:3");
  QCOMPARE(c.property("scratchpad"),scratch);
  QVERIFY(c.setCanvasKeyRect(3,10.5,40.5,25.5,30.5));
  auto key=c.property("layout").toMap()["keys"].toList()[3].toMap();
  QCOMPARE(key["col"].toDouble(),10.5);QCOMPARE(key["height"].toDouble(),30.5);
  c.clickCommand("key:0");QTRY_VERIFY(!c.executingCommands());
  QVERIFY(!c.property("sizeMoveMode").toBool());
  QCOMPARE(c.property("layout").toMap()["keys"].toList()[3].toMap(),key);
  c.activate("MoveModeToggle");QVERIFY(c.property("sizeMoveMode").toBool());
  c.openLayout("size-move-demo",false);c.setProperty("saveCanvasChanges",false);QVERIFY(!c.property("sizeMoveMode").toBool());
  QCOMPARE(c.property("layout").toMap(),original);
  c.openLayout("game-controller",false);c.activate("MoveModeToggle");
  QVERIFY(!c.property("sizeMoveMode").toBool());
 }

 void preserveTogglePreference(){
  auto values=ProfileStore::defaults();
  QCOMPARE(values["preserveTogglesBetweenLayouts"].toBool(),false);
  values["preserveTogglesBetweenLayouts"]=1;QVERIFY(!ProfileStore::valid(values));
  {Controller c;c.resetPreferences();QVERIFY(!c.property("preserveTogglesBetweenLayouts").toBool());
   c.setProperty("preserveTogglesBetweenLayouts",true);QVERIFY(c.savePreferences());}
  {Controller c;QVERIFY(c.property("preserveTogglesBetweenLayouts").toBool());
   c.resetPreferences();QVERIFY(!c.property("preserveTogglesBetweenLayouts").toBool());}
 }

 void cycleButtonModeAction(){
  Controller c;c.openLayout("game-controller",false);
  QString modeKey;
  const auto keys=c.property("layout").toMap()["keys"].toList();
  for(int i=0;i<keys.size();++i){
   const auto commands=keys[i].toMap()["commands"].toList();
   if(commands.size()==1&&commands.front().toMap()["text"]=="CycleButtonMode")modeKey=QString("key:%1").arg(i);
  }
  QVERIFY(!modeKey.isEmpty());
  for(const QString expected:{"Repeat","Hold","Toggle","Tap"}){
   c.clickCommand(modeKey);QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(c.buttonMode(),expected);QCOMPARE(c.keyMode(),QString("Tap"));
  }
  c.setProperty("dwellMs",10);
  c.hover("");c.hover(modeKey);QTest::qWait(20);c.hover(modeKey);
  QTRY_VERIFY(!c.executingCommands());QCOMPARE(c.buttonMode(),QString("Repeat"));
  for(int i=0;i<4;++i){QTest::qWait(20);c.hover(modeKey);}
  QCOMPARE(c.buttonMode(),QString("Repeat"));
  c.clickCommand("CycleButtonMode");QCOMPARE(c.buttonMode(),QString("Hold"));
 }
 void currentCycleModesPersist(){
  for(int steps=0;steps<4;++steps){
   QString expectedKey,expectedButton;
   {
    Controller c;c.resetPreferences();
    for(int i=0;i<steps;++i)c.clickCommand("CycleKeyMode");
    for(int i=0;i<3-steps;++i)c.clickCommand("CycleButtonMode");
    expectedKey=c.keyMode();expectedButton=c.buttonMode();
    QVERIFY(c.savePreferences());
   }
   {
    Controller c;QCOMPARE(c.keyMode(),expectedKey);QCOMPARE(c.buttonMode(),expectedButton);
    c.resetPreferences();QCOMPARE(c.keyMode(),QString("Tap"));QCOMPARE(c.buttonMode(),QString("Tap"));
   }
  }
 }
 void savedCycleModesValidation(){
  for(const auto &name:QStringList{"keyMode","buttonMode"}){
   auto values=ProfileStore::defaults();values.remove(name);QVERIFY(ProfileStore::valid(values));
   values[name]="invalid";QVERIFY(!ProfileStore::valid(values));
   values[name]=1;QVERIFY(!ProfileStore::valid(values));
  }
  auto values=ProfileStore::defaults();values["keyMode"]="Toggle";values["keyCycleModes"]=QJsonArray{"Repeat","Hold"};
  QString error;QVERIFY(ProfileStore(QDir(appConfigDirectory()).filePath("profile.json")).save(values,error));
  Controller c;QCOMPARE(c.keyMode(),QString("Repeat"));c.resetPreferences();
 }
 void selectedKeyCycleModesPersist(){
  {
   Controller c;c.resetPreferences();
   c.setKeyCycleModes({"Toggle","Tap","Tap","invalid"});
   QCOMPARE(c.keyCycleModes(),(QStringList{"Tap","Toggle"}));
   c.clickCommand("CycleKeyMode");QCOMPARE(c.keyMode(),QString("Toggle"));
   c.clickCommand("CycleKeyMode");QCOMPARE(c.keyMode(),QString("Tap"));
   c.setKeyCycleModes({});QCOMPARE(c.keyCycleModes(),(QStringList{"Tap","Toggle"}));
   c.setKeyCycleModes({"Hold"});QCOMPARE(c.keyMode(),QString("Hold"));
   c.clickCommand("CycleKeyMode");QCOMPARE(c.keyMode(),QString("Hold"));
   QVERIFY(c.savePreferences());
  }
  {
   Controller c;QCOMPARE(c.keyCycleModes(),QStringList{"Hold"});QCOMPARE(c.keyMode(),QString("Hold"));
   c.resetPreferences();QCOMPARE(c.keyCycleModes(),(QStringList{"Tap","Repeat","Hold","Toggle"}));
  }
 }

 void cycleKeyModeAction(){
  Controller c;
  QCOMPARE(c.keyMode(),QString("Tap"));
  c.clickCommand("CycleKeyMode");QCOMPARE(c.keyMode(),QString("Repeat"));
  c.clickCommand("CycleKeyMode");QCOMPARE(c.keyMode(),QString("Hold"));
  c.clickCommand("CycleKeyMode");QCOMPARE(c.keyMode(),QString("Toggle"));
  c.clickCommand("CycleKeyMode");QCOMPARE(c.keyMode(),QString("Tap"));
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","CycleKeyMode"}}}));
  QTRY_VERIFY(!c.executingCommands());QCOMPARE(c.keyMode(),QString("Repeat"));
 }

 void controllerLayoutAndConversationSafety(){
  Controller c;c.openLayout("game-controller",false);
  QCOMPARE(c.property("layoutName").toString(),QString("game-controller"));
  const auto keys=c.property("layout").toMap()["keys"].toList();
  QCOMPARE(keys.first().toMap()["kind"].toString(),QString("Joystick"));
  c.joystick(-1,0,0,false);c.togglePause();c.joystick(0,1,1,true);
  c.togglePause();c.openLayout("keyboard-conversation-bottom",false);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","GamepadAPress"}}}));
  QTRY_VERIFY(!c.executingCommands());QVERIFY(!c.gamepadHeld("GamepadAPress"));
 }
 void typedWordSuggestionModesApplyAndPersist(){
  {
   Controller c;c.openLayout("keyboard-conversation-bottom",false);
   QCOMPARE(c.typedWordSuggestionMode(),QString("fallback"));
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","thank y"}}}));QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(c.property("suggestions").toStringList().first(),QString("you"));
   c.setTypedWordSuggestionMode("always");QCOMPARE(c.property("suggestions").toStringList().first(),QString("y"));
   c.setTypedWordSuggestionMode("never");QCOMPARE(c.property("suggestions").toStringList().first(),QString("you"));
   c.setTypedWordSuggestionMode("invalid");QCOMPARE(c.typedWordSuggestionMode(),QString("never"));
   c.setPredictionMode("off");QVERIFY(c.property("suggestions").toStringList().isEmpty());
   QVERIFY(c.savePreferences());
  }
  {Controller c;QCOMPARE(c.typedWordSuggestionMode(),QString("never"));c.resetPreferences();QCOMPARE(c.typedWordSuggestionMode(),QString("fallback"));}
 }
 void literalSuggestionAcceptsUnknownWord(){
  for(bool addSpace:{false,true}){
   Controller c;c.openLayout("keyboard-conversation-bottom",false);c.setTypedWordSuggestionMode("always");c.setAddSpaceAfterCompletion(addSpace);
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","say Zorblax"}}}));QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(c.property("suggestions").toStringList().first(),QString("Zorblax"));
   c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(c.property("scratchpad").toString(),QString("say Zorblax")+(addSpace?" ":""));
  }
 }
 void experimentalConversationEditing(){
  Controller c;c.openLayout("keyboard-conversation-bottom",false);
  QCOMPARE(c.property("layoutName").toString(),QString("keyboard-conversation-bottom"));
  auto keys=c.property("layout").toMap()["keys"].toList();
  auto findKey=[&](QString tag,QString text){for(int i=0;i<keys.size();++i)for(const auto &v:keys[i].toMap()["commands"].toList()){
   auto cmd=v.toMap();if(cmd["tag"]==tag&&cmd["text"].toString()==text)return QString("key:%1").arg(i);
  }return QString();};
  const auto letter=findKey("Text","a"),back=findKey("Action","BackMany");QVERIFY(!letter.isEmpty());QVERIFY(!back.isEmpty());
  c.clickCommand(letter);QTRY_VERIFY(!c.executingCommands());QCOMPARE(c.property("scratchpad").toString(),QString("a"));
  c.setProperty("scratchpad",QString("hello world "));
  c.clickCommand(back);QTRY_VERIFY(!c.executingCommands());QCOMPARE(c.property("scratchpad").toString(),QString("hello "));
  c.clickCommand(findKey("Action","ClearScratchpad"));QTRY_VERIFY(!c.executingCommands());QVERIFY(c.property("scratchpad").toString().isEmpty());
  c.clickCommand(letter);QTRY_VERIFY(!c.executingCommands());
  const auto first=c.property("suggestions").toStringList();QVERIFY(!first.isEmpty());
  c.clickCommand(findKey("Action","NextSuggestions"));QTRY_VERIFY(!c.executingCommands());
  QVERIFY(c.property("suggestions").toStringList()!=first);
  c.clickCommand(findKey("Action","PreviousSuggestions"));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.property("suggestions").toStringList(),first.mid(0,6));
 }
 void ordinaryKeyboardDoesNotCaptureOrEditScratchpad(){
  Controller c;QString output;QStringList keys;
  c.configureInputMethod([&](QString text){output+=text;return true;},[&](QString key,bool down){if(down)keys<<key;return true;});
  c.inputContextChanged(true,false);c.setProperty("paused",false);
  c.setProperty("scratchpad",QString("saved conversation"));
  auto type=[&](QString text){QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text",text}}}));QTRY_VERIFY(!c.executingCommands());};
  type("thank y");
  QCOMPARE(output,QString("thank y"));
  QCOMPARE(c.property("scratchpad").toString(),QString("saved conversation"));
  QCOMPARE(c.property("suggestions").toStringList().first(),QString("you"));
  c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(output,QString("thank you "));
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","Backspace"}}}));QTRY_VERIFY(!c.executingCommands());
  QVERIFY(!keys.isEmpty());
  QCOMPARE(c.property("scratchpad").toString(),QString("saved conversation"));
  c.openLayout("keyboard-conversation-bottom",false);
  QCOMPARE(c.property("scratchpad").toString(),QString("saved conversation"));
  type("!");QCOMPARE(c.property("scratchpad").toString(),QString("saved conversation!"));
  c.openLayout("keyboard-alphabet-14x4-bottom",false);type("other");
  c.openLayout("keyboard-conversation-bottom",false);
  QCOMPARE(c.property("scratchpad").toString(),QString("saved conversation!"));
 }
 void predictionsInsertCompletionsAndNextWordsWithoutLearning(){
  Controller c;c.openLayout("keyboard-conversation-bottom",false);
  c.setProperty("learning",false);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","thank "}}}));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.property("suggestions").toStringList().first(),QString("you"));
  c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.property("scratchpad").toString(),QString("thank you "));
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","ClearScratchpad"}}}));QTRY_VERIFY(!c.executingCommands());
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","thank y"}}}));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.property("suggestions").toStringList().first(),QString("you"));
  c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.property("scratchpad").toString(),QString("thank you "));
  c.inputContextChanged(true,true);
  c.openLayout("keyboard-conversation-bottom",false);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","NextSuggestions"}}}));QTRY_VERIFY(!c.executingCommands());
  QVERIFY(c.property("suggestions").toStringList().isEmpty());
 }


 void desktopContextFollowsCaretAndReplacesSuffix(){
  Controller c;c.resetPreferences();c.setBestEffortPredictionOnly(false);c.setProperty("paused",false);
  QString document="thank yuo today";int cursor=7;int outputCount=0;
  c.configureInputMethod([&](QString text){document.insert(cursor,text);cursor+=text.size();++outputCount;return true;},[&](QString key,bool down){
   if(down&&key=="DELETE")document.remove(cursor,1);
   if(down&&key=="BACK"&&cursor>0)document.remove(--cursor,1);
   return true;
  });c.inputContextChanged(true,false);
  auto snapshot=[&]{DesktopTextContext result;result.supported=true;result.available=true;result.identity="field";result.before=document.left(cursor);result.after=document.mid(cursor);return result;};
  c.setDesktopContextProvider(snapshot);c.updateDesktopTextContext(snapshot());
  QVERIFY(c.displaySuggestions().contains("you"));
  const auto target=c.suggestionPrefix()+QString::number(c.displaySuggestions().indexOf("you"));
  c.clickCommand(target);QTRY_VERIFY(!c.executingCommands());QCOMPARE(document,QString("thank you today"));
  c.updateDesktopTextContext(snapshot());const auto stale=c.suggestionPrefix()+"0";cursor=0;
  const int before=outputCount;c.clickCommand(stale);QCOMPARE(outputCount,before);
  auto privateContext=snapshot();privateContext.available=false;privateContext.privateField=true;privateContext.before.clear();privateContext.after.clear();
  c.updateDesktopTextContext(privateContext);QVERIFY(c.displaySuggestions().isEmpty());
  c.resetPreferences();QVERIFY(c.savePreferences());
 }
 void nativeEditorWithoutAccessibleTextPredictsFromTypedKeys(){
  Controller c;c.resetPreferences();c.setBestEffortPredictionOnly(false);c.setProperty("paused",false);
  QString output;int nativeReplacements=0,contextReads=0;bool transientRead=true;
  c.configureInputMethod([&](QString text){output+=text;return true;},[](QString,bool){return true;});
  c.inputContextChanged(true,false);
  DesktopTextContext unavailable;unavailable.identity="uia:native-edit-context";
  c.setDesktopContextProvider([&]{++contextReads;auto context=unavailable;if(transientRead)context.supported=true;return context;});
  c.setDesktopCompletionProvider([&](const DesktopTextContext &,const QString &,const QString &,bool){++nativeReplacements;return false;});
  c.updateDesktopTextContext(unavailable);
  for(auto ch:QString("thank y")){
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text",QString(ch)}}}));
   c.updateDesktopTextContext(unavailable);
   QTRY_VERIFY(!c.executingCommands());
  }
  QCOMPARE(contextReads,0);transientRead=false;
  const auto index=c.displaySuggestions().indexOf("you");QVERIFY(index>=0);
  c.clickCommand(c.suggestionPrefix()+QString::number(index));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(output,QString("thank you "));QCOMPARE(nativeReplacements,0);
  auto transient=unavailable;transient.supported=true;c.updateDesktopTextContext(transient);
  QVERIFY(c.displaySuggestions().isEmpty());
  c.updateDesktopTextContext(unavailable);QVERIFY(!c.displaySuggestions().isEmpty());
  unavailable.identity="uia:other-editor";c.updateDesktopTextContext(unavailable);
  QCOMPARE(c.displaySuggestions(),WordPrediction::suggest("",WordPrediction::dictionary("eng"),{},8,true,true,"fallback","eng"));
 }
 void emptyDesktopMessageBoxOffersSuggestions(){
  Controller c;c.resetPreferences();c.setBestEffortPredictionOnly(false);c.setProperty("paused",false);
  c.configureInputMethod([](QString){return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  auto context=DesktopTextContext::fromUtf8({},0,0);context.identity="uia:message-box";
  c.updateDesktopTextContext(context);QVERIFY(!c.displaySuggestions().isEmpty());
 }
 void nonemptyDesktopMessageBoxRecoversAfterCaretFailure(){
  Controller c;c.resetPreferences();c.setBestEffortPredictionOnly(false);c.setProperty("paused",false);
  c.configureInputMethod([](QString){return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  QString document="thank y";
  auto snapshot=[&]{auto bytes=document.toUtf8();auto context=DesktopTextContext::fromUtf8(bytes,bytes.size(),bytes.size());context.identity="uia:message-box";return context;};
  c.setDesktopContextProvider(snapshot);
  c.setDesktopCompletionProvider([&](const DesktopTextContext &expected,const QString &word,const QString &language,bool space){
   if(snapshot()!=expected)return false;
   const auto edit=PredictionLanguage::edit(expected.before,expected.after,word,language,space);if(!edit.valid)return false;
   document.chop(edit.removeBefore);document+=edit.text;return true;
  });
  c.updateDesktopTextContext(snapshot());QVERIFY(c.displaySuggestions().contains("you"));
  auto failed=snapshot();failed.available=false;failed.before.clear();c.updateDesktopTextContext(failed);
  QVERIFY(c.displaySuggestions().isEmpty());
  c.updateDesktopTextContext(snapshot());const int index=c.displaySuggestions().indexOf("you");QVERIFY(index>=0);
  c.clickCommand(c.suggestionPrefix()+QString::number(index));QCOMPARE(document,QString("thank you "));
 }
 void latestDesktopContextWinsAfterQueuedEdits(){
  Controller c;c.resetPreferences();c.setBestEffortPredictionOnly(false);c.setProperty("paused",false);
  c.configureInputMethod([](QString){return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  DesktopTextContext original;original.supported=true;original.available=true;original.identity="field";original.before="thank ";
  c.updateDesktopTextContext(original);const auto suggestions=c.displaySuggestions();QVERIFY(suggestions.contains("you"));
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Wait"},{"text","20"}}}));
  auto moved=original;moved.before="hello ";c.updateDesktopTextContext(moved);c.updateDesktopTextContext(original);
  QTRY_VERIFY(!c.executingCommands());QCoreApplication::processEvents();
  QCOMPARE(c.displaySuggestions(),suggestions);
 }
 void desktopCompletionSpacingAtLineEnd(){
  for(bool nativeReplacement:{false,true})for(bool enabled:{false,true})for(const auto after:QStringList{"\n","\r\nnext"}){
   Controller c;c.resetPreferences();c.setBestEffortPredictionOnly(false);c.setProperty("paused",false);c.setAddSpaceAfterCompletion(enabled);
   QString document="thank y"+after;int cursor=7,backspaces=0;
   c.configureInputMethod([&](QString text){document.insert(cursor,text);cursor+=text.size();return true;},
    [&](QString key,bool down){if(down&&key=="BACK"&&cursor>0){document.remove(--cursor,1);++backspaces;}return true;});
   c.inputContextChanged(true,false);
   auto snapshot=[&]{DesktopTextContext context;context.supported=true;context.available=true;context.identity="field";
    context.before=document.left(cursor);context.after=document.mid(cursor);context.cursor=cursor;return context;};
   c.setDesktopContextProvider(snapshot);
   if(nativeReplacement)c.setDesktopCompletionProvider([&](const DesktopTextContext &expected,const QString &word,const QString &language,bool space){
    if(snapshot()!=expected)return false;
    const auto edit=PredictionLanguage::edit(expected.before,expected.after,word,language,space);
    if(!edit.valid)return false;
    document.replace(cursor-edit.removeBefore,edit.removeBefore+edit.removeAfter,edit.text);cursor+=edit.text.size()-edit.removeBefore;return true;
   });
   c.updateDesktopTextContext(snapshot());
   const auto index=c.displaySuggestions().indexOf("you");QVERIFY(index>=0);
   c.clickCommand(c.suggestionPrefix()+QString::number(index));QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(document,QString("thank you")+(enabled?" ":"")+after);
   c.updateDesktopTextContext(snapshot());
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","."}}}));QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(document,QString("thank you.")+(enabled?" ":"")+after);QCOMPARE(backspaces,enabled?1:0);
  }
 }
 void vietnamesePhraseAcceptance(){
  Controller c;c.openLayout("keyboard-conversation-bottom",false);
  c.setPredictionLanguage("vie");c.setAddSpaceAfterCompletion(true);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","xin"}}}));QTRY_VERIFY(!c.executingCommands());
  const auto phrase=QString::fromUtf8("xin l\xe1\xbb\x97i");
  const auto suggestions=c.property("suggestions").toStringList();
  const int index=suggestions.indexOf(phrase);QVERIFY(index>=0);
  c.clickCommand(QString("suggest:%1").arg(index));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.property("scratchpad").toString(),phrase+" ");
 }
 void multilingualCompletionPreservesTypedPrefix(){
  for(const QString language:QStringList{"fra","tur","cmn"}){
   Controller c;c.openLayout("keyboard-conversation-bottom",false);
   c.setPredictionLanguage(language);c.setAddSpaceAfterCompletion(true);
   const QString prefix=language=="fra"?QString::fromUtf8("cafe\xcc\x81"):language=="tur"?QString("IS"):QString();
   if(!prefix.isEmpty()){
    QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text",prefix}}}));QTRY_VERIFY(!c.executingCommands());
   }
   const auto suggestions=c.property("suggestions").toStringList();
   QVERIFY2(!suggestions.isEmpty(),qPrintable(language));
   const auto candidate=suggestions.first();
   const auto normalizedPrefix=WordPrediction::prefix(prefix,language);
   const auto expected=prefix+candidate.mid(normalizedPrefix.size())+(language=="cmn"?QString():QString(" "));
   c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(c.property("scratchpad").toString(),expected);
  }
 }
 void completionSpaceCanBeDisabled(){
  for(bool addSpace:{false,true}){
   for(const QString prefix:{QString("thank "),QString("thank y")}){
    Controller c;c.openLayout("keyboard-conversation-bottom",false);
    c.setAddSpaceAfterCompletion(addSpace);
    QString output;
    c.configureInputMethod([&](QString text){output+=text;return true;},[](QString,bool){return true;});
    c.inputContextChanged(true,false);addScratchpad(c);
    QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text",prefix}}}));QTRY_VERIFY(!c.executingCommands());
    const int index=0;
    QCOMPARE(c.property("suggestions").toStringList().at(index),QString("you"));
    c.clickCommand(QString("suggest:%1").arg(index));QTRY_VERIFY(!c.executingCommands());
    const QString expected=addSpace?"thank you ":"thank you";
    QCOMPARE(c.property("scratchpad").toString(),expected);
    QCOMPARE(output,expected);
   }
  }
 }
 void punctuationReplacesOnlyTheSpaceInsertedByCompletion(){
  for(bool desktop:{false,true})for(bool enabled:{false,true}){
   Controller c;c.openLayout("keyboard-conversation-bottom",false);
   QString output;int backspaces=0;
   if(desktop){
    c.configureInputMethod([&](QString text){output+=text;return true;},[&](QString key,bool down){if(key=="BACK"&&down){output.chop(1);++backspaces;}return true;});
    c.inputContextChanged(true,false);addScratchpad(c);
   }
   c.setAddSpaceAfterCompletion(true);c.setRemoveCompletionSpaceBeforePunctuation(enabled);
   auto type=[&](QString text){QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text",text}}}));QTRY_VERIFY(!c.executingCommands());};
   type("thank y");QCOMPARE(c.property("suggestions").toStringList().first(),QString("you"));
   c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());QCOMPARE(c.property("scratchpad").toString(),QString("thank you "));
   type(".");const QString expected=enabled?"thank you. ":"thank you .";
   QCOMPARE(c.property("scratchpad").toString(),expected);
   if(desktop){QCOMPARE(output,expected);QCOMPARE(backspaces,enabled?1:0);}
   type("!");QCOMPARE(c.property("scratchpad").toString(),enabled?QString("thank you.! "):expected+"!");
   type(" hello ");type(",");QVERIFY(c.property("scratchpad").toString().endsWith(" hello ,"));
  }
 }
 void desktopPunctuationRemovesCompletionSpaceWithoutScratchpad(){
  Controller c;QString output;int caret=0,backspaces=0;
  c.configureInputMethod([&](QString text){output.insert(caret,text);caret+=text.size();return true;},
   [&](QString key,bool down){if(key=="BACK"&&down){++backspaces;if(caret>0)output.remove(--caret,1);}return true;});
  c.inputContextChanged(true,false);
  c.setAddSpaceAfterCompletion(true);c.setRemoveCompletionSpaceBeforePunctuation(true);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","thank y"}}}));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.property("suggestions").toStringList().first(),QString("you"));
  c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());QCOMPARE(output,QString("thank you "));
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","."}}}));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(output,QString("thank you. "));QCOMPARE(backspaces,1);
  QVERIFY(c.property("scratchpad").toString().isEmpty());
 }
 void caretAwarePunctuationChecksTheCurrentTarget(){
  for(bool moved:{false,true}){
   Controller c;c.setBestEffortPredictionOnly(false);QString document="thank y";int cursor=document.size(),backspaces=0;
   c.configureInputMethod([&](QString text){document.insert(cursor,text);cursor+=text.size();return true;},
    [&](QString key,bool down){if(down&&key=="BACK"&&cursor>0){document.remove(--cursor,1);++backspaces;}return true;});
   c.inputContextChanged(true,false);c.setAddSpaceAfterCompletion(true);c.setRemoveCompletionSpaceBeforePunctuation(true);
   auto snapshot=[&]{DesktopTextContext context;context.supported=true;context.available=true;context.identity="field";
    context.before=document.left(cursor);context.after=document.mid(cursor);return context;};
   c.setDesktopContextProvider(snapshot);
   c.setDesktopCompletionProvider([&](const DesktopTextContext &expected,const QString &,const QString &,bool){
    if(snapshot()!=expected)return false;document="thank you ";cursor=document.size();return true;
   });
   c.updateDesktopTextContext(snapshot());
   const auto index=c.displaySuggestions().indexOf("you");QVERIFY(index>=0);
   c.clickCommand(c.suggestionPrefix()+QString::number(index));
   QCOMPARE(document,QString("thank you "));
   if(moved)cursor=0;
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","."}}}));QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(document,moved?QString(".thank you "):QString("thank you. "));
   QCOMPARE(backspaces,moved?0:1);
  }
 }
 void completionSpaceIsPreservedAfterLettersSpacesAndCursorMovement(){
  for(const QString next:QStringList{"a"," ","Left","&","-","/","+","=","*","<",">","|"}){
   Controller c;c.openLayout("keyboard-conversation-bottom",false);c.setAddSpaceAfterCompletion(true);c.setRemoveCompletionSpaceBeforePunctuation(true);
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","thank y"}}}));QTRY_VERIFY(!c.executingCommands());
   c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());
   QVERIFY(c.executeCommands({QVariantMap{{"tag",next=="Left"?"Action":"Text"},{"text",next}}}));QTRY_VERIFY(!c.executingCommands());
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","."}}}));QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(c.property("scratchpad").toString(),QString("thank you ")+(next=="Left"?QString():next)+".");
  }
 }
 void shiftedPunctuationRemovesCompletionSpace(){
  Controller c;c.openLayout("keyboard-conversation-bottom",false);c.setAddSpaceAfterCompletion(true);c.setRemoveCompletionSpaceBeforePunctuation(true);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","thank y"}}}));QTRY_VERIFY(!c.executingCommands());
  c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","LeftShift"}}}));QTRY_VERIFY(!c.executingCommands());
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","1"}}}));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.property("scratchpad").toString(),QString("thank you! "));
 }
 void punctuationDoesNotAddSpaceWhenCompletionSpacingIsOff(){
  Controller c;c.resetPreferences();c.setProperty("paused",false);c.openLayout("keyboard-conversation-bottom",false);
  auto type=[&](QString text){QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text",text}}}));QTRY_VERIFY(!c.executingCommands());};
  type("thank y");c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.property("scratchpad").toString(),QString("thank you "));
  c.setAddSpaceAfterCompletion(false);type(".");
  QCOMPARE(c.property("scratchpad").toString(),QString("thank you."));
  c.resetPreferences();QVERIFY(c.savePreferences());
 }
 void multilingualPunctuationPreservesNaturalSpacing(){
  for(const auto punctuation:QStringList{":","'","-","("}){
   Controller c;c.resetPreferences();c.setProperty("paused",false);c.openLayout("keyboard-conversation-bottom",false);
   c.setPredictionLanguage("fra");c.setTypedWordSuggestionMode("always");
   auto type=[&](QString text){QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text",text}}}));QTRY_VERIFY(!c.executingCommands());};
   type("bonjour");c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());
   QCOMPARE(c.property("scratchpad").toString(),QString("bonjour "));type(punctuation);
   const auto expected=punctuation==":"?QString("bonjour : "):(punctuation=="("||punctuation=="-")?"bonjour "+punctuation:"bonjour"+punctuation;
   QCOMPARE(c.property("scratchpad").toString(),expected);
  }
 }
 void punctuationSpacePreferencePersistsAndResets(){
  {Controller c;c.setRemoveCompletionSpaceBeforePunctuation(false);QVERIFY(c.savePreferences());}
  {Controller c;QVERIFY(!c.removeCompletionSpaceBeforePunctuation());c.resetPreferences();QVERIFY(c.removeCompletionSpaceBeforePunctuation());}
  auto values=ProfileStore::defaults();QVERIFY(values["removeCompletionSpaceBeforePunctuation"].toBool());
  values.remove("removeCompletionSpaceBeforePunctuation");QVERIFY(ProfileStore::valid(values));
  values["removeCompletionSpaceBeforePunctuation"]="true";QVERIFY(!ProfileStore::valid(values));
 }
 void sentenceStartersAppearAndInsertWhenEnabled(){
  Controller c;c.openLayout("keyboard-conversation-bottom",false);
  QVERIFY(!c.property("suggestions").toStringList().isEmpty());
  c.setSuggestSentenceStarters(false);
  QVERIFY(c.property("suggestions").toStringList().isEmpty());
  c.setPredictNextWord(false);c.setSuggestSentenceStarters(true);
  const auto starters=c.property("suggestions").toStringList();QVERIFY(!starters.isEmpty());
  c.setSuggestSentenceStarters(false);QVERIFY(c.property("suggestions").toStringList().isEmpty());
  c.setSuggestSentenceStarters(true);
  c.setPredictionMode("off");QVERIFY(c.property("suggestions").toStringList().isEmpty());
  c.setPredictionMode("context");
  QString output;
  c.configureInputMethod([&](QString text){output+=text;return true;},[](QString,bool){return true;});
  c.inputContextChanged(true,false);addScratchpad(c);
  c.clickCommand("suggest:0");QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(output,starters.first()+" ");
  QCOMPARE(c.property("scratchpad").toString(),output);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","ClearScratchpad"}}}));QTRY_VERIFY(!c.executingCommands());
  QCOMPARE(c.property("suggestions").toStringList(),starters);
  c.inputContextChanged(true,true);
  QVERIFY(c.property("suggestions").toStringList().isEmpty());
 }
 void predictionOptionsApplyImmediatelyAndPersist(){
  ProfileStore store(QDir(appConfigDirectory()).filePath("profile.json"));QString error;
  auto legacy=ProfileStore::defaults();legacy.remove("predictionMode");legacy.remove("predictNextWord");legacy.remove("addSpaceAfterCompletion");legacy.remove("suggestSentenceStarters");QVERIFY(store.save(legacy,error));
  {
   Controller c;c.openLayout("keyboard-conversation-bottom",false);
   QCOMPARE(c.predictionMode(),QString("context"));QVERIFY(c.predictNextWord());QVERIFY(c.addSpaceAfterCompletion());QVERIFY(c.suggestSentenceStarters());
   auto type=[&](QString text){QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text",text}}}));QTRY_VERIFY(!c.executingCommands());};
   type("thank ");QCOMPARE(c.property("suggestions").toStringList().first(),QString("you"));
   c.setPredictNextWord(false);QVERIFY(c.property("suggestions").toStringList().isEmpty());
   type("y");QVERIFY(!c.property("suggestions").toStringList().isEmpty());
   c.setPredictionMode("off");QVERIFY(c.property("suggestions").toStringList().isEmpty());
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","NextSuggestions"}}}));QTRY_VERIFY(!c.executingCommands());
   QVERIFY(c.property("suggestions").toStringList().isEmpty());
   c.setPredictionMode("invalid");QCOMPARE(c.predictionMode(),QString("off"));
   c.setPredictionMode("frequency");QVERIFY(!c.property("suggestions").toStringList().isEmpty());
   c.setAddSpaceAfterCompletion(false);c.setSuggestSentenceStarters(false);
   c.setLearning(true);QVERIFY(c.savePreferences());
  }
  {
   Controller c;QCOMPARE(c.predictionMode(),QString("frequency"));QVERIFY(!c.predictNextWord());QVERIFY(!c.addSpaceAfterCompletion());QVERIFY(!c.suggestSentenceStarters());QVERIFY(c.learningEnabled());
   c.openLayout("keyboard-conversation-bottom",false);
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Text"},{"text","zorbella "}}}));QTRY_VERIFY(!c.executingCommands());
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","ClearScratchpad"}},QVariantMap{{"tag","Text"},{"text","zorb"}}}));QTRY_VERIFY(!c.executingCommands());
   QVERIFY(c.property("suggestions").toStringList().contains("zorbella"));
   c.setLearning(false);QVERIFY(!c.property("suggestions").toStringList().contains("zorbella"));
   c.setLearning(true);QVERIFY(c.property("suggestions").toStringList().contains("zorbella"));
   c.resetLearning();QVERIFY(!c.property("suggestions").toStringList().contains("zorbella"));
   c.resetPreferences();QCOMPARE(c.predictionMode(),QString("context"));QVERIFY(c.predictNextWord());QVERIFY(c.addSpaceAfterCompletion());QVERIFY(c.suggestSentenceStarters());QVERIFY(!c.learningEnabled());
  }
 }
 void gazePreferenceLoadsSavesAndResets(){
  ProfileStore store(QDir(appConfigDirectory()).filePath("profile.json"));QString error;
  auto values=ProfileStore::defaults();QVERIFY(values["gazeEnabled"].toBool());
  values.remove("gazeEnabled");QVERIFY(ProfileStore::valid(values));
  QVERIFY(store.save(values,error));
  {Controller c;QVERIFY(c.isGazeEnabled());}
  values["gazeEnabled"]="true";QVERIFY(!ProfileStore::valid(values));
  values["gazeEnabled"]=true;QVERIFY(store.save(values,error));
  {Controller c;QVERIFY(c.isGazeEnabled());QVERIFY(c.property("gazeEnabled").toBool());QVERIFY(c.savePreferences());}
  {Controller c;QVERIFY(c.isGazeEnabled());c.setProperty("dwellMs",1250);c.setGazeEnabled(false);}
  {Controller c;QVERIFY(!c.isGazeEnabled());QCOMPARE(c.property("dwellMs").toInt(),750);}
  values["gazeEnabled"]=true;QVERIFY(store.save(values,error));
  {Controller c;QVERIFY(c.isGazeEnabled());c.resetPreferences();QVERIFY(c.isGazeEnabled());}
  {Controller c;QVERIFY(c.isGazeEnabled());}
 }
 void scrollGazePolicyPersistsAndResets(){
  {Controller c;c.setProperty("clampScrollGaze",false);c.setProperty("cancelScrollOffscreen",true);QVERIFY(c.savePreferences());}
  {Controller c;QVERIFY(!c.property("clampScrollGaze").toBool());QVERIFY(c.property("cancelScrollOffscreen").toBool());c.resetPreferences();}
  {Controller c;QVERIFY(c.property("clampScrollGaze").toBool());QVERIFY(!c.property("cancelScrollOffscreen").toBool());}
  for(const auto key:{"clampScrollGaze","cancelScrollOffscreen"}){
   auto values=ProfileStore::defaults();values.remove(key);QVERIFY(ProfileStore::valid(values));
   values[key]="true";QVERIFY(!ProfileStore::valid(values));
  }
 }
 void targetAssistSettingsPersistAndReset(){
  {Controller c;
   QVERIFY(!c.property("magneticTargetAssist").toBool());
   c.setProperty("magneticTargetAssist",true);c.setProperty("targetAssistStrength",90);
   c.setProperty("targetAssistRange",80);c.setProperty("targetAssistRetention",12);
   QVERIFY(c.savePreferences());
  }
  {Controller c;
   QVERIFY(c.property("magneticTargetAssist").toBool());
   QCOMPARE(c.property("targetAssistStrength").toInt(),90);
   QCOMPARE(c.property("targetAssistRange").toInt(),80);
   QCOMPARE(c.property("targetAssistRetention").toInt(),12);
   c.resetPreferences();
   QVERIFY(!c.property("magneticTargetAssist").toBool());
   QCOMPARE(c.property("targetAssistStrength").toInt(),65);
   QCOMPARE(c.property("targetAssistRange").toInt(),40);
   QCOMPARE(c.property("targetAssistRetention").toInt(),8);
  }
  {Controller c;
   QCOMPARE(c.property("targetAssistStrength").toInt(),65);
   QCOMPARE(c.property("targetAssistRange").toInt(),40);
   QCOMPARE(c.property("targetAssistRetention").toInt(),8);
  }
 }
 void scrollSettingsPersistAndReset(){
  {Controller c;c.setProperty("scrollSpeed",170);c.setProperty("scrollDeadzone",90);c.setProperty("scrollAxis",1);QVERIFY(c.savePreferences());}
  {Controller c;QCOMPARE(c.property("scrollSpeed").toInt(),170);QCOMPARE(c.property("scrollDeadzone").toInt(),90);QCOMPARE(c.property("scrollAxis").toInt(),1);c.resetPreferences();}
  {Controller c;QCOMPARE(c.property("scrollSpeed").toInt(),100);QCOMPARE(c.property("scrollDeadzone").toInt(),50);QCOMPARE(c.property("scrollAxis").toInt(),0);}
  for(const auto key:{"scrollSpeed","scrollDeadzone","scrollAxis"}){
   auto values=ProfileStore::defaults();values.remove(key);QVERIFY(ProfileStore::valid(values));
   values[key]=-1;QVERIFY(!ProfileStore::valid(values));values[key]=1000;QVERIFY(!ProfileStore::valid(values));
   values[key]=1.5;QVERIFY(!ProfileStore::valid(values));values[key]="50";QVERIFY(!ProfileStore::valid(values));
  }
 }
 void scrollZonePreferencesPersistAndReset(){
  {Controller c;c.setProperty("showScrollZones",true);c.setProperty("scrollZoneOpacity",65);c.setProperty("scrollZoneColor","#aa55cc");QVERIFY(c.savePreferences());}
  {Controller c;QVERIFY(c.property("showScrollZones").toBool());QCOMPARE(c.property("scrollZoneOpacity").toInt(),65);QCOMPARE(c.property("scrollZoneColor").toString(),QString("#aa55cc"));c.resetPreferences();}
  {Controller c;QVERIFY(!c.property("showScrollZones").toBool());QCOMPARE(c.property("scrollZoneOpacity").toInt(),30);QCOMPARE(c.property("scrollZoneColor").toString(),QString("#00bfff"));}
  auto values=ProfileStore::defaults();
  for(const auto key:{"showScrollZones","scrollZoneOpacity","scrollZoneColor"})values.remove(key);
  QVERIFY(ProfileStore::valid(values));
  values["showScrollZones"]="true";QVERIFY(!ProfileStore::valid(values));values.remove("showScrollZones");
  for(const auto value:{QJsonValue(0),QJsonValue(101),QJsonValue(30.5),QJsonValue("30")}){values["scrollZoneOpacity"]=value;QVERIFY(!ProfileStore::valid(values));}
  values.remove("scrollZoneOpacity");
  for(const auto value:{QJsonValue("red"),QJsonValue("#12345g"),QJsonValue(123)}){values["scrollZoneColor"]=value;QVERIFY(!ProfileStore::valid(values));}
 }
 void repeatRatePersistsAndResets(){
  {Controller c;c.setProperty("repeatIntervalMs",150);QVERIFY(c.savePreferences());}
  {Controller c;QCOMPARE(c.property("repeatIntervalMs").toInt(),150);c.resetPreferences();QCOMPARE(c.property("repeatIntervalMs").toInt(),750);}
 }

 void repeatRequiresModeOrXmlOverride(){
  Controller c;c.configureInputMethod([](QString){return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  c.setProperty("repeatIntervalMs",100);
  for(const QString global:{"Tap","Repeat"}){
   if(global=="Repeat")c.clickCommand("CycleKeyMode");
   for(const QString fixed:{"","Tap","Repeat"}){
    for(const QString value:{"a","1"," ",".","BackOne","Left","Return","F1"}){
     const bool text=value.size()==1;
     const QVariantList commands{QVariantMap{{"tag",text?"Text":"Action"},{"text",value}}};
     c.setProperty("layout",QVariantMap{{"keys",QVariantList{QVariantMap{{"mode",fixed},{"commands",commands}}}}});
     c.clickCommand("key:0");QTRY_VERIFY(!c.executingCommands());
     // Start the repeat interval; progress may already be nonzero if the
     // monotonic clock advances while hover computes its return value.
     c.hover("key:0");QTest::qWait(20);
     QCOMPARE(c.hover("key:0")>0,(fixed.isEmpty()?global:fixed)=="Repeat");
    }
   }
  }
 }
 void obsoleteRepeatPreferencesIgnored(){
  const QStringList obsolete{"repeatLettersOnHover","repeatPunctuationOnHover","repeatBackspaceOnHover","repeatArrowsOnHover"};
  auto values=ProfileStore::defaults();
  for(const auto &name:obsolete){QVERIFY(!values.contains(name));values[name]=true;}
  QString error;ProfileStore store(QDir(appConfigDirectory()).filePath("profile.json"));QVERIFY(store.save(values,error));
  Controller c;QCOMPARE(c.keyMode(),QString("Tap"));
  for(const auto &name:obsolete)QVERIFY(c.metaObject()->indexOfProperty(name.toUtf8().constData())<0);
  QVERIFY(c.savePreferences());
  const auto saved=store.load().values;
  for(const auto &name:obsolete)QVERIFY(!saved.contains(name));
 }

 void modifierCyclingPreference(){
  {Controller c;QVERIFY(!c.property("cycleModifiersOnHover").toBool());c.setProperty("cycleModifiersOnHover",true);QVERIFY(c.savePreferences());}
  {Controller c;QVERIFY(c.property("cycleModifiersOnHover").toBool());c.resetPreferences();QVERIFY(!c.property("cycleModifiersOnHover").toBool());}
 }

 void busyActionDoesNotRearmHoveredKey(){
  Controller c;c.configureInputMethod([](QString){return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  c.setProperty("dwellMs",250);c.setProperty("cycleModifiersOnHover",true);
  // Keep the runner busy across multiple hover ticks without external input.
  const QVariantList commands{QVariantMap{{"tag","Wait"},{"text","150"}}};
  c.setProperty("layout",QVariantMap{{"keys",QVariantList{QVariantMap{{"commands",commands}}}}});
  c.clickCommand("key:0");QVERIFY(c.executingCommands());
  for(int i=0;i<24;++i){QCOMPARE(c.hover("key:0"),0.0);QTest::qWait(25);}
  QVERIFY(!c.executingCommands());
  c.hover("");QCOMPARE(c.hover("key:0"),0.0);QTest::qWait(50);QVERIFY(c.hover("key:0")>0);
 }

 void emptyPredictionsDoNotDwell(){
  Controller c;c.setProperty("suggestions",QStringList{"word",""," "});
  QCOMPARE(c.hover("suggest:0"),0.0);QTest::qWait(50);QVERIFY(c.hover("suggest:0")>0);
  for(const auto &key:{"suggest:1","suggest:2","suggest:3","suggest:-1"}){
   QCOMPARE(c.hover(key),0.0);QTest::qWait(50);QCOMPARE(c.hover(key),0.0);
  }
  c.setProperty("suggestions",QStringList{});QCOMPARE(c.hover("suggest:0"),0.0);
 }

 void hideKeyboardScreenshotLifecycle(){
  Controller c;c.resetPreferences();
  QVERIFY(!c.property("hideKeyboardWhenTakingScreenshots").toBool());
  c.setProperty("hideKeyboardWhenTakingScreenshots",true);QVERIFY(c.savePreferences());
  {Controller restored;QVERIFY(restored.property("hideKeyboardWhenTakingScreenshots").toBool());}
  auto values=ProfileStore::defaults();values["hideKeyboardWhenTakingScreenshots"]="invalid";QVERIFY(!ProfileStore::valid(values));
  int presses=0;bool hiddenAtPress=false;
  c.configureInputMethod([](QString){return true;},[&](QString name,bool down){
   if(name=="SYSRQ"&&down){++presses;hiddenAtPress=c.keyboardTemporarilyHidden();}return true;
  });c.inputContextChanged(true,false);
  const QVariantList action{QVariantMap{{"tag","Action"},{"text","PrintScreen"}}};
  QVERIFY(c.executeCommands(action));QTRY_VERIFY(c.keyboardTemporarilyHidden());QCOMPARE(presses,0);
  c.clickCommand("CancelTarget");QVERIFY(!c.keyboardTemporarilyHidden());
  QTest::qWait(200);QCOMPARE(presses,0);
  QVERIFY(c.executeCommands(action));QTRY_COMPARE(presses,1);QVERIFY(hiddenAtPress);
  QTRY_VERIFY(!c.keyboardTemporarilyHidden());
  c.setProperty("hideKeyboardWhenTakingScreenshots",false);
  QVERIFY(c.executeCommands(action));QTRY_COMPARE(presses,2);QVERIFY(!hiddenAtPress);
  c.setProperty("hideKeyboardWhenTakingScreenshots",true);
  c.configureInputMethod([](QString){return true;},[](QString,bool){return false;});
  QVERIFY(c.executeCommands(action));QTRY_VERIFY(c.keyboardTemporarilyHidden());
  QTRY_VERIFY(!c.executingCommands());QVERIFY(!c.keyboardTemporarilyHidden());
  c.resetPreferences();QVERIFY(c.savePreferences());
 }
 void hideKeyboardMouseActionLifecycle(){
  Controller c;c.configureInputMethod([](QString){return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  c.setProperty("hideKeyboardDuringMouseActions",true);QVERIFY(c.savePreferences());
  {Controller restored;QVERIFY(restored.property("hideKeyboardDuringMouseActions").toBool());}
  const QVariantList action{QVariantMap{{"tag","Action"},{"text","MouseMoveToLeft"}}};
  QVERIFY(c.executeCommands(action));QTRY_VERIFY(c.keyboardTemporarilyHidden());
  c.clickCommand("CancelTarget");QVERIFY(!c.keyboardTemporarilyHidden());
  QVERIFY(c.executeCommands(action));QTRY_VERIFY(c.keyboardTemporarilyHidden());
  bool restoredWhileExecuting=false;
  const auto visibilityConnection=connect(&c,&Controller::changed,&c,[&]{
   if(c.executingCommands()&&!c.keyboardTemporarilyHidden())restoredWhileExecuting=true;
  });
  QTRY_VERIFY(!c.keyboardTemporarilyHidden()); // Unavailable portal fails safely and restores the keyboard.
  QVERIFY(!c.executingCommands());QVERIFY(!restoredWhileExecuting);
  disconnect(visibilityConnection);
  c.resetPreferences();QVERIFY(!c.property("hideKeyboardDuringMouseActions").toBool());
 }

 void latchLockStylePreferences(){
  for(const auto &style:QStringList{"outline","fill","underline","pulse","ripple","sweep","animated-outline"}){
   {Controller c;c.setProperty("latchStyle",style);c.setProperty("lockStyle",style);QVERIFY(c.savePreferences());}
   {Controller c;QCOMPARE(c.property("latchStyle").toString(),style);QCOMPARE(c.property("lockStyle").toString(),style);}
  }
  {Controller c;c.resetPreferences();QCOMPARE(c.property("latchStyle").toString(),QString("outline"));QCOMPARE(c.property("lockStyle").toString(),QString("fill"));}
  auto values=ProfileStore::defaults();values.remove("latchStyle");values.remove("lockStyle");
  QString error;ProfileStore store(QDir(appConfigDirectory()).filePath("profile.json"));QVERIFY(store.save(values,error));
  {Controller c;QCOMPARE(c.property("latchStyle").toString(),QString("outline"));QCOMPARE(c.property("lockStyle").toString(),QString("fill"));}
  values["latchStyle"]="unknown";QVERIFY(!store.save(values,error));values.remove("latchStyle");
  values["lockStyle"]="unknown";QVERIFY(!store.save(values,error));
 }

 void dwellIndicatorPreferences(){
  const QStringList styles{"bar","top-bar","dual-bar","center-bars","opposing-bars","fill","fill-down","fill-left","fill-right","outline","ring","pie","collapse","expand"};
  for(const auto &style:styles){
   {Controller c;c.setProperty("dwellIndicatorStyle",style);QVERIFY(c.savePreferences());}
   {Controller c;QCOMPARE(c.property("dwellIndicatorStyle").toString(),style);}
  }
  {Controller c;c.resetPreferences();QCOMPARE(c.property("dwellIndicatorStyle").toString(),QString("bar"));}
  auto values=ProfileStore::defaults();values.remove("dwellIndicatorStyle");
  QString error;ProfileStore store(QDir(appConfigDirectory()).filePath("profile.json"));
  QVERIFY(store.save(values,error));
  {Controller c;QCOMPARE(c.property("dwellIndicatorStyle").toString(),QString("bar"));}
  values["dwellIndicatorStyle"]="unknown";QVERIFY(!store.save(values,error));
 }

 void gazeIndicatorPreferences(){
  {Controller c;c.setProperty("gazeIndicatorSize",42);c.setProperty("gazeIndicatorOpacity",65);c.setProperty("gazeIndicatorColor","#ff1234");c.setProperty("gazeIndicatorMorph",true);QVERIFY(c.savePreferences());}
  {Controller c;QCOMPARE(c.property("gazeIndicatorSize").toInt(),42);QCOMPARE(c.property("gazeIndicatorOpacity").toInt(),65);QCOMPARE(c.property("gazeIndicatorColor").toString(),QString("#ff1234"));QVERIFY(c.property("gazeIndicatorMorph").toBool());c.resetPreferences();QCOMPARE(c.property("gazeIndicatorSize").toInt(),18);QCOMPARE(c.property("gazeIndicatorOpacity").toInt(),100);QCOMPARE(c.property("gazeIndicatorColor").toString(),QString("#00bfff"));QVERIFY(!c.property("gazeIndicatorMorph").toBool());}
 }

 void minimizedStateRestoresLayoutAndGeometry(){
  Controller c;c.openLayout("main-14x1-top",false);c.setKeyboardScale(120);c.setKeyboardHorizontalOffset(15);
  c.openLayout("minimized-off-screen-top",false);QVERIFY(c.minimized());
  QCOMPARE(c.property("layout").toMap()["verticaloffset"].toString(),QString("0"));
  c.openLayout("minimized-off-screen-top",true); // Repeated minimize must not overwrite the return layout.
  c.clickCommand("key:0");QTRY_VERIFY(!c.minimized());
  QCOMPARE(c.property("layoutName").toString(),QString("main-14x1-top"));
  QCOMPARE(c.keyboardScale(),120);QCOMPARE(c.keyboardHorizontalOffset(),15);
 }
 void stripPreferencesPersistAndValidate(){
  auto values=ProfileStore::defaults();
  QCOMPARE(values["restoreControl"].toString(),QString("strip"));
  QCOMPARE(values["stripThickness"].toInt(),4);
  QCOMPARE(values["restoreDwellArea"].toInt(),128);
  QCOMPARE(values["restoreDwellMs"].toInt(),750);
  QCOMPARE(values["restoreOpacity"].toInt(),100);
  const QVariantMap custom{{"restoreControl","button"},{"stripThickness",3},{"restoreDwellArea",40},
                           {"restoreDwellMs",1000},{"restoreOpacity",50}};
  {
   Controller c;
   for(auto it=custom.cbegin();it!=custom.cend();++it)QVERIFY(c.setProperty(it.key().toLatin1(),it.value()));
   QVERIFY(c.savePreferences());
  }
  {
   Controller c;
   for(auto it=custom.cbegin();it!=custom.cend();++it)QCOMPARE(c.property(it.key().toLatin1()),it.value());
   c.resetPreferences();
   for(const auto &key:custom.keys())QCOMPARE(c.property(key.toLatin1()),values[key].toVariant());
  }
  for(const auto &key:{"restoreControl","stripThickness","restoreDwellArea","restoreDwellMs"}){
   auto invalid=values;invalid[key]="invalid";QVERIFY(!ProfileStore::valid(invalid));
   values.remove(key);QVERIFY(ProfileStore::valid(values));
  }
  for(const auto &entry:QList<QPair<QString,int>>{{"stripThickness",0},{"stripThickness",17},{"restoreDwellArea",-1},{"restoreDwellArea",129},{"restoreDwellMs",249},{"restoreDwellMs",2501}}){
   auto invalid=values;invalid[entry.first]=entry.second;QVERIFY(!ProfileStore::valid(invalid));
  }
  // Older profiles may have no strip settings.
  QString error;QVERIFY(ProfileStore(QDir(appConfigDirectory()).filePath("profile.json")).save(values,error));
  Controller legacy;
  QCOMPARE(legacy.property("restoreControl").toString(),QString("strip"));
  QCOMPARE(legacy.property("stripThickness").toInt(),4);
  QCOMPARE(legacy.property("restoreDwellArea").toInt(),128);
  QCOMPARE(legacy.property("restoreDwellMs").toInt(),750);
 }
 void restoreDimensionsPersistAndMigrate(){
  {Controller c;c.setRestoreCorner(1);c.setRestoreWidth(96);c.setRestoreHeight(48);QVERIFY(c.savePreferences());}
  {Controller c;QCOMPARE(c.restoreCorner(),1);QCOMPARE(c.restoreWidth(),96);QCOMPARE(c.restoreHeight(),48);
   c.setRestoreWidth(1);QCOMPARE(c.restoreWidth(),40);QCOMPARE(c.restoreHeight(),48);
   c.setRestoreHeight(999);QCOMPARE(c.restoreHeight(),128);QCOMPARE(c.restoreWidth(),40);
   c.resetPreferences();QCOMPARE(c.restoreWidth(),64);QCOMPARE(c.restoreHeight(),64);}
  auto legacy=ProfileStore::defaults();legacy.remove("restoreWidth");legacy.remove("restoreHeight");legacy["restoreSize"]=96;
  QString error;QVERIFY(ProfileStore(QDir(appConfigDirectory()).filePath("profile.json")).save(legacy,error));
  {Controller c;QCOMPARE(c.restoreWidth(),96);QCOMPARE(c.restoreHeight(),96);c.resetPreferences();}
 }

 void restoreOpacityPersistsAndResets(){
  {Controller controller;controller.setProperty("restoreOpacity",35);QVERIFY(controller.savePreferences());}
  {Controller controller;QCOMPARE(controller.property("restoreOpacity").toInt(),35);controller.resetPreferences();QCOMPARE(controller.property("restoreOpacity").toInt(),100);}
 }
 void invalidGazeDoesNotChangeTrackerConnection(){
  Controller c;QSignalSpy connections(&c,&Controller::trackerConnectionChanged);
  QVERIFY(!c.isTrackerConnected());
  QVERIFY(QMetaObject::invokeMethod(&c,"setTrackerConnected",Qt::DirectConnection,Q_ARG(bool,true)));
  QVERIFY(c.isTrackerConnected());QCOMPARE(connections.size(),1);
  for(int i=0;i<6;++i){
   QVERIFY(QMetaObject::invokeMethod(&c,"receiveGaze",Qt::DirectConnection,Q_ARG(double,0.),Q_ARG(double,0.),Q_ARG(bool,false),Q_ARG(qint64,0)));
   QVERIFY(c.isTrackerConnected());
  }
  QSignalSpy points(&c,&Controller::gazePoint);
  QVERIFY(QMetaObject::invokeMethod(&c,"receiveGaze",Qt::DirectConnection,Q_ARG(double,.5),Q_ARG(double,.5),Q_ARG(bool,true),Q_ARG(qint64,GazeClock::now())));
  QTest::qWait(350);QVERIFY(points.last()[2].toBool());
  QVERIFY(c.isTrackerConnected());QCOMPARE(connections.size(),1);
  QVERIFY(QMetaObject::invokeMethod(&c,"setTrackerConnected",Qt::DirectConnection,Q_ARG(bool,false)));
  QVERIFY(!c.isTrackerConnected());QCOMPARE(connections.size(),2);
 }
 void unavailableGazeDoesNotInterruptMouseFallback(){
  Controller c;QString output;
  c.configureInputMethod([&](QString text){output+=text;return true;},[](QString,bool){return true;});c.inputContextChanged(true,false);
  c.setProperty("dwellMs",100);
  c.setProperty("layout",QVariantMap{{"keys",QVariantList{QVariantMap{{"commands",QVariantList{QVariantMap{{"tag","Text"},{"text","a"}}}}}}}});
  auto sample=[&](bool valid){QVERIFY(QMetaObject::invokeMethod(&c,"receiveGaze",Qt::DirectConnection,Q_ARG(double,.5),Q_ARG(double,.5),Q_ARG(bool,valid),Q_ARG(qint64,valid?GazeClock::now():0)));};
  sample(true);sample(false);
  c.hover("key:0");
  for(int i=0;i<6;++i){QTest::qWait(25);sample(false);c.hover("key:0");}
  QTRY_COMPARE(output,QString("a"));
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Wait"},{"text","50"}},QVariantMap{{"tag","Text"},{"text","b"}}}));
  sample(false);QTRY_COMPARE(output,QString("ab"));
 }
 void gazeAcceptsOldRepeatedReorderedAndFutureTimestamps(){
  Controller controller;QSignalSpy points(&controller,&Controller::gazePoint);
  const auto now=GazeClock::now();
  for(const qint64 timestamp:{now,now,now-1000,now+1000000,now-10000000,qint64(0)}){
   QVERIFY(QMetaObject::invokeMethod(&controller,"receiveGaze",Qt::DirectConnection,Q_ARG(double,.5),Q_ARG(double,.5),Q_ARG(bool,true),Q_ARG(qint64,timestamp)));
   QVERIFY(points.last()[2].toBool());
  }
 }
 void millMousePipelineAndPreferences(){
  {
   Controller controller;controller.resetPreferences();controller.setDisplaySize(1000,1000);controller.setGazeFilterType(2);
   controller.setProperty("millMouseSnap",false);controller.setProperty("millMouseSpeed",5);controller.setProperty("millMouseAdaptive",false);
   QSignalSpy points(&controller,&Controller::gazePoint);
   const auto sample=[&](double x,double y,bool valid=true){QVERIFY(QMetaObject::invokeMethod(&controller,"receiveGaze",Qt::DirectConnection,Q_ARG(double,x),Q_ARG(double,y),Q_ARG(bool,valid),Q_ARG(qint64,GazeClock::now())));};
   sample(.1,.1);QCOMPARE(points.last()[0].toDouble(),.1);
   sample(.103,.106);QCOMPARE(points.last()[0].toDouble(),.101);QCOMPARE(points.last()[1].toDouble(),.102);
   sample(0,0,false);sample(.7,.7);QCOMPARE(points.last()[0].toDouble(),.7);
   controller.setProperty("millMouseResponse",1);controller.setProperty("millMouseJitterRadius",4.5);
   controller.setProperty("millMouseSnapDistance",35.);controller.setProperty("millMouseCursorFeedback",false);
   controller.setProperty("targetAssistMode",2);controller.setProperty("targetAssistEdgeRange",3.5);controller.setProperty("targetAssistEdgeInset",2.);
   QVERIFY(controller.savePreferences());
  }
  {
   Controller controller;QCOMPARE(controller.gazeFilterType(),2);
   QCOMPARE(controller.property("millMouseSpeed").toInt(),5);QCOMPARE(controller.property("millMouseResponse").toInt(),1);
   QVERIFY(!controller.property("millMouseAdaptive").toBool());QVERIFY(!controller.property("millMouseSnap").toBool());
   QCOMPARE(controller.property("millMouseJitterRadius").toDouble(),4.5);QCOMPARE(controller.property("millMouseSnapDistance").toDouble(),35.);
   QVERIFY(!controller.property("millMouseCursorFeedback").toBool());QCOMPARE(controller.property("targetAssistMode").toInt(),2);
   QCOMPARE(controller.property("targetAssistEdgeRange").toDouble(),3.5);QCOMPARE(controller.property("targetAssistEdgeInset").toDouble(),2.);
   controller.resetPreferences();QCOMPARE(controller.gazeFilterType(),0);QCOMPARE(controller.property("millMouseSpeed").toInt(),0);
   QCOMPARE(controller.property("targetAssistMode").toInt(),0);QCOMPARE(controller.property("targetAssistEdgeRange").toDouble(),2.);
  }
 }
 void gazeSmoothingPipelineAndRecovery(){
  Controller controller;controller.setDisplaySize(1000,1000);controller.setGazeSmoothingLevel(2);controller.setSmoothWhenChangingGazeTarget(false);
  QSignalSpy points(&controller,&Controller::gazePoint);
  auto sample=[&](double x,double y,bool valid=true,qint64 timestamp=0){
   QTest::qWait(1);if(!timestamp)timestamp=GazeClock::now();
   QVERIFY(QMetaObject::invokeMethod(&controller,"receiveGaze",Qt::DirectConnection,Q_ARG(double,x),Q_ARG(double,y),Q_ARG(bool,valid),Q_ARG(qint64,timestamp)));
  };
  sample(.1,.1);QCOMPARE(points.last()[0].toDouble(),.1);
  sample(.11,.105);QVERIFY(qAbs(points.last()[0].toDouble()-.10000074915421219)<1e-12);
  sample(.8,.8,false);QVERIFY(!points.last()[2].toBool());
  sample(.8,.8);QCOMPARE(points.last()[0].toDouble(),.8);
  sample(.9,.9,true,GazeClock::now()-300000);QVERIFY(points.last()[2].toBool());
  sample(.9,.9,false);
  sample(.2,.2);QCOMPARE(points.last()[0].toDouble(),.2);
  sample(qQNaN(),.4);QVERIFY(!points.last()[2].toBool());
  sample(.3,.3);QCOMPARE(points.last()[0].toDouble(),.3);
  // Silence no longer invalidates the last tracker-valid point.
  const auto count=points.size();QTest::qWait(350);
  QCOMPARE(points.size(),count);QVERIFY(points.last()[2].toBool());
  sample(.3,.3,false);
  sample(.7,.7);QCOMPARE(points.last()[0].toDouble(),.7);
  controller.setDisplaySize(2000,1000);sample(.4,.4);QCOMPARE(points.last()[0].toDouble(),.4);
  controller.setGazeSmoothingLevel(0);sample(.41,.42);QCOMPARE(points.last()[0].toDouble(),.41);
  controller.setGazeSmoothingLevel(2);sample(.6,.6);QCOMPARE(points.last()[0].toDouble(),.6);
  controller.setSmoothWhenChangingGazeTarget(true);sample(.2,.2);QCOMPARE(points.last()[0].toDouble(),.2);
 }
 void dwellGraceExclusiveSwitchAndMouseInput(){
  RetryTracker tracker;Controller c(false,{},&tracker);
  c.setGazeEnabled(true);QTRY_VERIFY(c.isTrackerConnected());
  overlapLayout(c,{overlapKey("Text","a",500),overlapKey("Text","b",500)});
  auto layout=c.property("layout").toMap();layout["activateoverlappingkeys"]=false;c.setProperty("layout",layout);
  c.setDwellGraceMs(150);
  c.hover("key:0");QTest::qWait(60);const double before=c.hover("key:0");QVERIFY(before>0);
  QCOMPARE(c.hover("key:1"),0.0);QTest::qWait(50);QVERIFY(c.hover("key:1")>0);
  QVERIFY(qAbs(c.hover("key:0")-before)<.03);
  c.setGazeEnabled(false);c.hover("key:0");QTest::qWait(60);QVERIFY(c.hover("key:0")>0);
  c.hover("");QCOMPARE(c.hover("key:0"),0.0);
 }
 void dwellGracePreferences(){
  {Controller c;c.resetPreferences();QCOMPARE(c.dwellGraceMs(),0);
   QVERIFY(c.property("showPausedDwellProgress").toBool());c.setProperty("showPausedDwellProgress",false);
   c.setDwellGraceMs(150);QVERIFY(c.savePreferences());}
  {Controller c;QCOMPARE(c.dwellGraceMs(),150);QVERIFY(!c.property("showPausedDwellProgress").toBool());c.resetPreferences();QCOMPARE(c.dwellGraceMs(),0);QVERIFY(c.property("showPausedDwellProgress").toBool());}
 }
 void pausedDwellProgressFreezesAndExpires(){
  RetryTracker tracker;Controller c(false,{},&tracker);
  c.setGazeEnabled(true);QTRY_VERIFY(c.isTrackerConnected());
  overlapLayout(c,{overlapKey("Text","a",500),overlapKey("Text","b",500)});
  auto layout=c.property("layout").toMap();layout["activateoverlappingkeys"]=false;c.setProperty("layout",layout);
  c.setDwellGraceMs(150);
  c.hover("key:0");QTest::qWait(50);const double before=c.hover("key:0");QVERIFY(before>0);
  c.hover("key:1");QCOMPARE(c.pausedDwellProgress().value("key:0").toDouble(),before);
  QTest::qWait(30);QCOMPARE(c.pausedDwellProgress().value("key:0").toDouble(),before);
  c.setProperty("showPausedDwellProgress",false);QVERIFY(c.pausedDwellProgress().isEmpty());
  c.setProperty("showPausedDwellProgress",true);QCOMPARE(c.pausedDwellProgress().value("key:0").toDouble(),before);
  QTest::qWait(130);QVERIFY(c.pausedDwellProgress().isEmpty());
  layout["activateoverlappingkeys"]=true;c.setProperty("layout",layout);
  c.hoverKeys({"key:0"});QTest::qWait(50);const auto progress=c.hoverKeys({"key:0"});
  c.hoverKeys({});QCOMPARE(c.pausedDwellProgress().value("key:0"),progress.value("key:0"));
  QVERIFY(c.hoverKeys({"key:0"}).value("key:0").toDouble()>0);QVERIFY(c.pausedDwellProgress().isEmpty());
 }
 void invalidGazeTolerancePausesBothDwellsAndExpires(){
  auto values=ProfileStore::defaults();values["gazeEnabled"]=true;values["invalidGazeToleranceMs"]=300;
  Controller c(true,values);c.inputContextChanged(true,false);c.setProperty("targeting",true);
  c.setProperty("dwellMs",1000);c.setProperty("targetStartDwellMs",1000);
  QVERIFY(QMetaObject::invokeMethod(&c,"setTrackerConnected",Qt::DirectConnection,Q_ARG(bool,true)));
  QSignalSpy points(&c,&Controller::gazePoint);
  auto sample=[&](bool valid){
   QVERIFY(QMetaObject::invokeMethod(&c,"receiveGaze",Qt::DirectConnection,Q_ARG(double,.5),Q_ARG(double,.5),Q_ARG(bool,valid),Q_ARG(qint64,valid?GazeClock::now():0)));
  };
  sample(true);c.hover("test-target");c.dwellAt(.5,.5,true);QTest::qSleep(50);
  const auto keyProgress=c.hover("test-target"),pointProgress=c.dwellAt(.5,.5,true);
  QVERIFY(keyProgress>0);QVERIFY(pointProgress>0);
  sample(false);QVERIFY(c.isGazeDwellPaused());QVERIFY(points.last()[2].toBool());
  QTest::qSleep(100);
  QVERIFY(qAbs(c.hover("test-target")-keyProgress)<.01);
  QVERIFY(qAbs(c.dwellAt(.5,.5,false)-pointProgress)<.01);
  sample(true);QVERIFY(!c.isGazeDwellPaused());
  QVERIFY(qAbs(c.hover("test-target")-keyProgress)<.01);
  QVERIFY(qAbs(c.dwellAt(.5,.5,true)-pointProgress)<.01);
  QTest::qSleep(50);QVERIFY(c.hover("test-target")>keyProgress+.03);
  sample(false);QVERIFY(c.isGazeDwellPaused());
  // Invalid samples must not extend the deadline.
  QTest::qWait(150);sample(false);
  QTRY_VERIFY_WITH_TIMEOUT(!c.isGazeDwellPaused(),1000);
  QVERIFY(!points.last()[2].toBool());QCOMPARE(c.hover("test-target"),0.);
 }
 void trackingLossPreservesLatchedModifiers(){
  for(int tolerance:{0,50}){
   auto values=ProfileStore::defaults();values["gazeEnabled"]=true;values["invalidGazeToleranceMs"]=tolerance;
   Controller c(true,values);
   c.configureInputMethod([](QString){return true;},[](QString,bool){return true;});
   c.inputContextChanged(true,false);
   // Conversation mode exercises modifier state without desktop authorization.
   c.openLayout("keyboard-conversation-bottom",false);
   QVERIFY(QMetaObject::invokeMethod(&c,"setTrackerConnected",Qt::DirectConnection,Q_ARG(bool,true)));
   auto sample=[&](bool valid){QVERIFY(QMetaObject::invokeMethod(&c,"receiveGaze",Qt::DirectConnection,Q_ARG(double,.5),Q_ARG(double,.5),Q_ARG(bool,valid),Q_ARG(qint64,0)));};
   sample(true);
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","LCONTROL"}}}));
   QTRY_COMPARE(c.modifierStates().value("LCONTROL").toString(),QString("latched"));
   sample(false);QTest::qWait(100);sample(false);
   QCOMPARE(c.modifierStates().value("LCONTROL").toString(),QString("latched"));
   QVERIFY(c.heldKeys().contains("LCONTROL"));
   sample(true);
   QVERIFY(c.executeCommands({QVariantMap{{"tag","Action"},{"text","A"}}}));
   QTRY_VERIFY(c.modifierStates().isEmpty());
  }
 }
 void invalidGazeTolerancePersistsAndResets(){
  {Controller c;c.setInvalidGazeToleranceMs(400);QVERIFY(c.savePreferences());}
  {Controller c;QCOMPARE(c.invalidGazeToleranceMs(),400);c.resetPreferences();QCOMPARE(c.invalidGazeToleranceMs(),500);}
  {Controller c;QCOMPARE(c.invalidGazeToleranceMs(),500);}
 }
 void offscreenGazeClampsWithoutCanceling(){
  Controller c;c.setProperty("clampGazeForKeyboard",true);c.setGazeSmoothingLevel(0);
  QSignalSpy points(&c,&Controller::gazePoint);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Wait"},{"text","10000"}}}));
  const QList<QPointF> samples{{0,.5},{1,.5},{.5,0},{.5,1},{-.01,.5},{1.01,.5},{.5,-.1},{.5,1.1},{-.5,-.5},{1.5,1.5}};
  for(const auto &p:samples){
   QTest::qWait(1);
   QVERIFY(QMetaObject::invokeMethod(&c,"receiveGaze",Qt::DirectConnection,Q_ARG(double,p.x()),Q_ARG(double,p.y()),Q_ARG(bool,true),Q_ARG(qint64,GazeClock::now())));
   QVERIFY(points.last()[2].toBool());
   QCOMPARE(points.last()[0].toDouble(),qBound(0.,p.x(),1.));
   QCOMPARE(points.last()[1].toDouble(),qBound(0.,p.y(),1.));
   QVERIFY(c.executingCommands());
  }
  QVERIFY(QMetaObject::invokeMethod(&c,"receiveGaze",Qt::DirectConnection,Q_ARG(double,0.),Q_ARG(double,0.),Q_ARG(bool,false),Q_ARG(qint64,0)));
  QVERIFY(!points.last()[2].toBool());QVERIFY(!c.executingCommands());
 }
 void offscreenGazeClampingIsIndependentAndNeverInvalidatesSamples(){
  Controller c(true,ProfileStore::defaults());c.setGazeSmoothingLevel(0);
  QSignalSpy points(&c,&Controller::gazePoint);
  QVERIFY(c.executeCommands({QVariantMap{{"tag","Wait"},{"text","10000"}}}));
  const QList<QPointF> samples{{-.01,.5},{1.01,.5},{.5,-.01},{.5,1.01},{-.01,1.01}};
  for(bool keyboardClamp:{false,true})for(bool pointClamp:{false,true}){
   c.setProperty("clampGazeForKeyboard",keyboardClamp);c.setProperty("clampGazeForPointSelection",pointClamp);
   for(bool selecting:{false,true})for(const auto &p:samples){
    c.setProperty("targeting",selecting);QTest::qWait(1);
    QVERIFY(QMetaObject::invokeMethod(&c,"receiveGaze",Qt::DirectConnection,Q_ARG(double,p.x()),Q_ARG(double,p.y()),Q_ARG(bool,true),Q_ARG(qint64,GazeClock::now())));
    QVERIFY(points.last()[2].toBool());QVERIFY(!c.isGazeDwellPaused());QVERIFY(c.executingCommands());
    const bool clamp=selecting?pointClamp:keyboardClamp;
    QCOMPARE(points.last()[0].toDouble(),clamp?qBound(0.,p.x(),1.):p.x());
    QCOMPARE(points.last()[1].toDouble(),clamp?qBound(0.,p.y(),1.):p.y());
   }
  }
 }
 void gazeClampingPreferencesPersistAndReset(){
  {Controller c;c.setProperty("clampGazeForKeyboard",false);c.setProperty("clampGazeForPointSelection",false);QVERIFY(c.savePreferences());}
  {Controller c;QVERIFY(!c.property("clampGazeForKeyboard").toBool());QVERIFY(!c.property("clampGazeForPointSelection").toBool());c.resetPreferences();}
  {Controller c;QVERIFY(!c.property("clampGazeForKeyboard").toBool());QVERIFY(c.property("clampGazeForPointSelection").toBool());}
 }
 void gazeClampingChangesResetOffscreenSmoothingHistory(){
  Controller c(true,ProfileStore::defaults());c.setGazeSmoothingLevel(2);
  c.setProperty("clampGazeForKeyboard",false);c.setProperty("clampGazeForPointSelection",true);
  QSignalSpy points(&c,&Controller::gazePoint);
  for(bool selecting:{false,true,false}){
   c.setProperty("targeting",selecting);QTest::qWait(1);
   QVERIFY(QMetaObject::invokeMethod(&c,"receiveGaze",Qt::DirectConnection,Q_ARG(double,1.01),Q_ARG(double,.5),Q_ARG(bool,true),Q_ARG(qint64,GazeClock::now())));
   QVERIFY(points.last()[2].toBool());QCOMPARE(points.last()[0].toDouble(),selecting?1.:1.01);
  }
 }
 void exponentialPreferencesPersistAndReset(){
  {Controller c;c.setGazeFilterType(1);c.setGazeFilterGain(0.35);c.setGazeSaccadeDistance(0.15);QVERIFY(c.savePreferences());}
  {Controller c;QCOMPARE(c.gazeFilterType(),1);QCOMPARE(c.gazeFilterGain(),0.35);QCOMPARE(c.gazeSaccadeDistance(),0.15);
   c.resetPreferences();QCOMPARE(c.gazeFilterType(),0);QCOMPARE(c.gazeFilterGain(),0.2);QCOMPARE(c.gazeSaccadeDistance(),0.1);}
 }
 void smoothingPreferencesPersistAndReset(){
  {Controller controller;controller.setGazeSmoothingLevel(4);controller.setSmoothWhenChangingGazeTarget(true);QVERIFY(controller.savePreferences());}
  {Controller controller;QCOMPARE(controller.gazeSmoothingLevel(),4);QVERIFY(controller.smoothWhenChangingGazeTarget());
   controller.resetPreferences();QCOMPARE(controller.gazeSmoothingLevel(),1);QVERIFY(!controller.smoothWhenChangingGazeTarget());}
  {Controller controller;QCOMPARE(controller.gazeSmoothingLevel(),1);QVERIFY(!controller.smoothWhenChangingGazeTarget());}
 }

 void unicodeScratchpadBackspaceRemovesWholeGrapheme(){
  Controller controller;controller.configureInputMethod([](QString){return true;},[](QString,bool){return true;});controller.inputContextChanged(true,false);addScratchpad(controller);
  QVERIFY(controller.executeCommands({QVariantMap{{"tag","Text"},{"text",QString::fromUtf8("a😀é")}}}));QTRY_VERIFY(!controller.executingCommands());
  const QVariantMap back{{"tag","Action"},{"text","Backspace"}};
  QVERIFY(controller.executeCommands({back}));QTRY_VERIFY(!controller.executingCommands());QCOMPARE(controller.property("scratchpad").toString(),QString::fromUtf8("a😀"));
  QVERIFY(controller.executeCommands({back}));QTRY_VERIFY(!controller.executingCommands());QCOMPARE(controller.property("scratchpad").toString(),QString("a"));
 }
 void nativeContextCancellationAndSensitiveText(){
  Controller controller;QString output;
  controller.configureInputMethod([&](QString text){output+=text;return true;},[](QString,bool){return true;});
  controller.inputContextChanged(true,false);addScratchpad(controller);QVERIFY(controller.ready());
  QVERIFY(controller.executeCommands({QVariantMap{{"tag","Text"},{"text","public"}}}));QTRY_VERIFY(!controller.executingCommands());
  QCOMPARE(controller.property("scratchpad").toString(),QString("public"));
  QVERIFY(controller.executeCommands({QVariantMap{{"tag","Wait"},{"text","50"}},QVariantMap{{"tag","Text"},{"text","stale"}}}));
  controller.invalidateInputContext();controller.inputContextChanged(true,true);QTest::qWait(80);QCOMPARE(output,QString("public"));
  QVERIFY(controller.executeCommands({QVariantMap{{"tag","Text"},{"text","private"}}}));QTRY_VERIFY(!controller.executingCommands());
  QCOMPARE(output,QString("publicprivate"));QVERIFY(controller.property("scratchpad").toString().isEmpty());QVERIFY(controller.property("suggestions").toStringList().isEmpty());
  controller.inputContextChanged(false,true);QVERIFY(!controller.ready());
 }
 void nativePanelSwitchesTopBottomAndMinimizes(){
  Controller controller;controller.configureInputMethod([](QString){return true;},[](QString,bool){return true;});
  controller.openLayout("main-14x1-bottom",false);
  QVERIFY(controller.property("layout").toMap()["keys"].toList().front().toMap()["unavailableReason"].toString().isEmpty());
  controller.clickCommand("key:0");
  QTRY_COMPARE(controller.property("layoutName").toString(),QString("main-14x1-top"));
  controller.clickCommand("key:0");
  QTRY_COMPARE(controller.property("layoutName").toString(),QString("main-14x1-bottom"));
  controller.openLayout("keyboard-alphabet-14x4-top",false);
  QCOMPARE(controller.property("layoutName").toString(),QString("keyboard-alphabet-14x4-top"));
  controller.openLayout("minimized-off-screen-top",false);
  QVERIFY(controller.minimized());
  controller.clickCommand("key:0");QTRY_VERIFY(!controller.minimized());
  QCOMPARE(controller.property("layoutName").toString(),QString("keyboard-alphabet-14x4-top"));
 }
 void corruptMappingsUseDefaultsAndPreserveSavedFile(){
  const auto path=appConfigDirectory();QVERIFY(QDir().mkpath(path));
  QFile file(QDir(path).filePath("linux-mappings.json"));QVERIFY(file.open(QIODevice::WriteOnly));file.write("{broken");file.close();
#ifndef _WIN32
  {Controller controller;QVERIFY(controller.property("profileStatus").toString().contains("Using default mappings"));
   QVERIFY(!QJsonDocument::fromJson(controller.mappingJson().toUtf8()).object().isEmpty());}
#else
  {Controller controller;QVERIFY(!controller.property("profileStatus").toString().contains("Using default mappings"));}
#endif
  QVERIFY(file.open(QIODevice::ReadOnly));QCOMPARE(file.readAll(),QByteArray("{broken"));file.close();QVERIFY(file.remove());
 }
 void keyboardGeometryPersistsPerKeyboard(){
  const QString first="keyboard-alphabet-14x4-bottom",second="main-14x1-bottom";
  {Controller controller;controller.resetPreferences();controller.openLayout(first,false);
   controller.setKeyboardScale(125);controller.setKeyboardWidthScale(75);controller.setKeyboardHorizontalOffset(-10);controller.setKeyboardVerticalOffset(-15);
   controller.openLayout(second,false);
   QCOMPARE(controller.keyboardScale(),100);QCOMPARE(controller.keyboardWidthScale(),100);QCOMPARE(controller.keyboardHorizontalOffset(),0);QCOMPARE(controller.keyboardVerticalOffset(),0);
   controller.setKeyboardScale(80);controller.setKeyboardWidthScale(60);controller.setKeyboardHorizontalOffset(5);controller.setKeyboardVerticalOffset(-20);
   controller.openLayout(first,false);
   QCOMPARE(controller.keyboardScale(),125);QCOMPARE(controller.keyboardWidthScale(),75);QCOMPARE(controller.keyboardHorizontalOffset(),-10);QCOMPARE(controller.keyboardVerticalOffset(),-15);
   QVERIFY(controller.savePreferences());}
  {Controller controller;controller.openLayout(second,false);
   QCOMPARE(controller.keyboardScale(),80);QCOMPARE(controller.keyboardWidthScale(),60);QCOMPARE(controller.keyboardHorizontalOffset(),5);QCOMPARE(controller.keyboardVerticalOffset(),-20);
   controller.openLayout(first,false);QCOMPARE(controller.keyboardScale(),125);QCOMPARE(controller.keyboardWidthScale(),75);
   controller.resetPreferences();controller.openLayout(second,false);
   QCOMPARE(controller.keyboardScale(),100);QCOMPARE(controller.keyboardWidthScale(),100);QCOMPARE(controller.keyboardHorizontalOffset(),0);QCOMPARE(controller.keyboardVerticalOffset(),0);}
 }
 void legacyKeyboardGeometryMigratesToStartupKeyboard(){
  auto values=ProfileStore::defaults();values["keyboardScale"]=125;values["keyboardWidthScale"]=75;values["keyboardHorizontalOffset"]=-10;values["keyboardVerticalOffset"]=-15;
  ProfileStore store(QDir(appConfigDirectory()).filePath("profile.json"));QString error;QVERIFY(store.save(values,error));
  Controller controller;QCOMPARE(controller.keyboardScale(),125);QCOMPARE(controller.keyboardWidthScale(),75);QCOMPARE(controller.keyboardHorizontalOffset(),-10);QCOMPARE(controller.keyboardVerticalOffset(),-15);
  controller.openLayout("main-14x1-bottom",false);QCOMPARE(controller.keyboardScale(),100);QCOMPARE(controller.keyboardWidthScale(),100);
  QVERIFY(controller.savePreferences());controller.resetPreferences();
 }
 void keyboardGeometryPreferencesClamp(){
  Controller controller;
  QSignalSpy changed(&controller,&Controller::geometryPreferencesChanged);
  controller.setKeyboardWidthScale(0);QCOMPARE(controller.keyboardWidthScale(),50);
  controller.setKeyboardWidthScale(200);QCOMPARE(controller.keyboardWidthScale(),150);
  controller.setKeyboardHorizontalOffset(-200);QCOMPARE(controller.keyboardHorizontalOffset(),-100);
  controller.setKeyboardHorizontalOffset(200);QCOMPARE(controller.keyboardHorizontalOffset(),100);
  controller.setKeyboardVerticalOffset(-200);QCOMPARE(controller.keyboardVerticalOffset(),-100);
  controller.setKeyboardVerticalOffset(200);QCOMPARE(controller.keyboardVerticalOffset(),100);
  QCOMPARE(changed.count(),6);
  controller.setKeyboardVerticalOffset(200);QCOMPARE(changed.count(),6);
 }
 void visualPreferencesPersistAndReset(){
  ProfileStore store(QDir(appConfigDirectory()).filePath("profile.json"));QString error;
  auto legacy=ProfileStore::defaults();legacy.remove("scratchpadTextScale");legacy.remove("predictionTextScale");QVERIFY(store.save(legacy,error));
  {Controller controller;QCOMPARE(controller.property("scratchpadTextScale").toInt(),100);QCOMPARE(controller.property("predictionTextScale").toInt(),100);}
  {Controller controller;controller.setProperty("keyboardTheme","ocean");controller.setProperty("keyboardScale",125);controller.setKeyboardWidthScale(75);controller.setKeyboardHorizontalOffset(-10);controller.setKeyboardVerticalOffset(15);controller.setProperty("shortLabelScale",125);controller.setProperty("longLabelScale",150);controller.setProperty("scratchpadTextScale",175);controller.setProperty("predictionTextScale",200);QVERIFY(controller.savePreferences());}
  {Controller controller;QCOMPARE(controller.property("keyboardTheme").toString(),QString("ocean"));QCOMPARE(controller.keyboardScale(),125);QCOMPARE(controller.keyboardWidthScale(),75);QCOMPARE(controller.keyboardHorizontalOffset(),-10);QCOMPARE(controller.keyboardVerticalOffset(),15);QCOMPARE(controller.property("shortLabelScale").toInt(),125);QCOMPARE(controller.property("longLabelScale").toInt(),150);QCOMPARE(controller.property("scratchpadTextScale").toInt(),175);QCOMPARE(controller.property("predictionTextScale").toInt(),200);
   controller.resetPreferences();QCOMPARE(controller.property("keyboardTheme").toString(),QString("system"));QCOMPARE(controller.keyboardScale(),100);QCOMPARE(controller.keyboardWidthScale(),100);QCOMPARE(controller.keyboardHorizontalOffset(),0);QCOMPARE(controller.keyboardVerticalOffset(),0);QCOMPARE(controller.property("shortLabelScale").toInt(),150);QCOMPARE(controller.property("longLabelScale").toInt(),100);QCOMPARE(controller.property("scratchpadTextScale").toInt(),100);QCOMPARE(controller.property("predictionTextScale").toInt(),100);}
 }
 void legacyHighContrastMigratesToTheme(){
  const auto path=QDir(appConfigDirectory()).filePath("profile.json");
  QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
  QFile file(path);auto values=ProfileStore::defaults();
  values["highContrast"]=true;values["keyboardTheme"]="ocean";
  QVERIFY(file.open(QIODevice::WriteOnly));file.write(QJsonDocument(values).toJson());file.close();
  {Controller controller;QCOMPARE(controller.property("keyboardTheme").toString(),QString("high-contrast"));QVERIFY(controller.savePreferences());}
  QVERIFY(file.open(QIODevice::ReadOnly));values=QJsonDocument::fromJson(file.readAll()).object();file.close();
  QVERIFY(!values.contains("highContrast"));QCOMPARE(values["keyboardTheme"].toString(),QString("high-contrast"));
  {Controller controller;QCOMPARE(controller.property("keyboardTheme").toString(),QString("high-contrast"));
   controller.setProperty("keyboardTheme","paper");QVERIFY(controller.savePreferences());}
  {Controller controller;QCOMPARE(controller.property("keyboardTheme").toString(),QString("paper"));controller.resetPreferences();}
 }
 void magnifierToggleAndZoomPreferences(){
  {Controller controller;QVERIFY(!controller.property("magnifierEnabled").toBool());
   QVERIFY(controller.executeCommands({QVariantMap{{"tag","Action"},{"text","MouseMagnifier"}}}));
   QTRY_VERIFY(!controller.executingCommands());QVERIFY(controller.property("magnifierEnabled").toBool());
   QVERIFY(controller.executeCommands({QVariantMap{{"tag","Action"},{"text","MouseMagnifier"}}}));
   QTRY_VERIFY(!controller.executingCommands());QVERIFY(!controller.property("magnifierEnabled").toBool());
   controller.setProperty("zoomDurationMs",2500);controller.setProperty("magnifierZoom",6);controller.setProperty("progressiveZoom",true);QVERIFY(controller.savePreferences());}
  {Controller controller;QCOMPARE(controller.property("zoomDurationMs").toInt(),2500);QCOMPARE(controller.property("magnifierZoom").toInt(),6);QVERIFY(controller.property("progressiveZoom").toBool());
   controller.resetPreferences();QCOMPARE(controller.property("zoomDurationMs").toInt(),1500);QCOMPARE(controller.property("magnifierZoom").toInt(),4);QVERIFY(!controller.property("progressiveZoom").toBool());}
 }
 void magnifierStateAutomaticallyPersists(){
  {Controller controller;controller.resetPreferences();controller.setProperty("magnifierZoom",7);controller.setMagnifierEnabled(true);}
  {Controller controller;QVERIFY(controller.isMagnifierEnabled());QCOMPARE(controller.property("magnifierZoom").toInt(),4);controller.setMagnifierEnabled(false);}
  {Controller controller;QVERIFY(!controller.isMagnifierEnabled());controller.setMagnifierEnabled(true);controller.resetPreferences();QVERIFY(!controller.isMagnifierEnabled());}
  {Controller controller;QVERIFY(!controller.isMagnifierEnabled());}
 }
 void magnifierRefreshPreferences(){
  Controller controller;controller.resetPreferences();
  QCOMPARE(controller.property("magnifierRefreshHz").toInt(),30);
  for(int hz:{0,15,30,45,60}){
   controller.setProperty("magnifierRefreshHz",hz);QVERIFY(controller.savePreferences());
   Controller restored;QCOMPARE(restored.property("magnifierRefreshHz").toInt(),hz);
  }
  controller.setProperty("magnifierRefreshHz",25);
  QCOMPARE(controller.property("magnifierRefreshHz").toInt(),60);
  auto profile=ProfileStore::defaults();profile["magnifierRefreshHz"]=30.5;
  QVERIFY(!ProfileStore::valid(profile));
  controller.resetPreferences();
 }
 void magnifierRefreshOffUsesOneScreenshot(){
  for(bool progressive:{false,true}){
   Controller controller;controller.setMagnifierRefreshHz(0);controller.setProperty("progressiveZoom",progressive);
   controller.setProperty("zoomDurationMs",500);controller.setProperty("targeting",true);controller.setProperty("capturePending",true);
   QImage frame(QGuiApplication::primaryScreen()->size(),QImage::Format_RGB32);frame.fill(Qt::red);
   QVERIFY(QMetaObject::invokeMethod(&controller,"receiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
   QCOMPARE(controller.property("zoomAnimating").toBool(),progressive);
   frame.fill(Qt::blue);
   QVERIFY(QMetaObject::invokeMethod(&controller,"receiveLiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
   QCOMPARE(controller.magnifierImage().pixelColor(0,0),QColor(Qt::red));
   QTRY_VERIFY(!controller.property("zoomAnimating").toBool());
   QCOMPARE(controller.magnifierImage().size(),QSize(frame.width()/4,frame.height()/4));
   const auto image=controller.magnifierImage();const int revision=controller.property("magnifierRevision").toInt();
   QTest::qWait(100);
   QVERIFY(QMetaObject::invokeMethod(&controller,"receiveLiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
   QCOMPARE(controller.magnifierImage(),image);QCOMPARE(controller.property("magnifierRevision").toInt(),revision);
  }
 }
 void liveMagnifierCanFreezeAndResume(){
  Controller controller;controller.setMagnifierRefreshHz(30);controller.setProperty("progressiveZoom",false);
  controller.setProperty("targeting",true);controller.setProperty("capturePending",true);
  QImage frame(QGuiApplication::primaryScreen()->size(),QImage::Format_RGB32);frame.fill(Qt::red);
  QVERIFY(QMetaObject::invokeMethod(&controller,"receiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
  frame.fill(Qt::blue);
  QVERIFY(QMetaObject::invokeMethod(&controller,"receiveLiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
  QCOMPARE(controller.magnifierImage().pixelColor(0,0),QColor(Qt::blue));
  controller.setMagnifierRefreshHz(0);const int revision=controller.property("magnifierRevision").toInt();
  frame.fill(Qt::green);
  QVERIFY(QMetaObject::invokeMethod(&controller,"receiveLiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
  QCOMPARE(controller.magnifierImage().pixelColor(0,0),QColor(Qt::blue));QCOMPARE(controller.property("magnifierRevision").toInt(),revision);
  controller.setMagnifierRefreshHz(45);
  QVERIFY(QMetaObject::invokeMethod(&controller,"receiveLiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
  QCOMPARE(controller.magnifierImage().pixelColor(0,0),QColor(Qt::green));QVERIFY(controller.property("magnifierReady").toBool());
 }
 void liveMagnifierReplacesPixelsAndIgnoresCancelledFrames(){
  Controller controller;controller.setProperty("targeting",true);controller.setProperty("capturePending",true);
  controller.setProperty("progressiveZoom",false);
  QImage frame(QGuiApplication::primaryScreen()->size(),QImage::Format_RGB32);frame.fill(Qt::red);
  QVERIFY(QMetaObject::invokeMethod(&controller,"receiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
  const auto size=controller.magnifierImage().size();
  frame.fill(Qt::blue);
  QVERIFY(QMetaObject::invokeMethod(&controller,"receiveLiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
  QCOMPARE(controller.magnifierImage().size(),size);
  QCOMPARE(controller.magnifierImage().pixelColor(0,0),QColor(Qt::blue));
  QVERIFY(!controller.property("capturePending").toBool());
  controller.clickCommand("CancelTarget");
  QVERIFY(QMetaObject::invokeMethod(&controller,"receiveLiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
  QVERIFY(controller.magnifierImage().isNull());
 }
 void progressiveZoomGrowsAndStopsAtChosenMagnification(){
  Controller controller;controller.inputContextChanged(true,false);
  controller.setProperty("targeting",true);controller.setProperty("capturePending",true);
  controller.setProperty("progressiveZoom",true);controller.setProperty("zoomDurationMs",500);controller.setProperty("magnifierZoom",4);
  QImage frame(QGuiApplication::primaryScreen()->size(),QImage::Format_RGB32);frame.fill(Qt::red);
  QVERIFY(QMetaObject::invokeMethod(&controller,"receiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
  QVERIFY(controller.property("zoomAnimating").toBool());
  const auto initial=controller.magnifierImage().size();QVERIFY(initial.width()>frame.width()*.9);
  controller.targetAt(.5,.5);QVERIFY(controller.property("magnifierReady").toBool()); // No click while the image moves.
  QSignalSpy generalChanges(&controller,&Controller::changed);
  QSignalSpy frames(&controller,&Controller::magnifierFrameChanged);
  QTest::qWait(200);const auto middle=controller.magnifierImage().size();
  QVERIFY(frames.count()>0);QCOMPARE(generalChanges.count(),0);
  QVERIFY(middle.width()<initial.width());QVERIFY(middle.width()>frame.width()/4);
  QTRY_VERIFY(!controller.property("zoomAnimating").toBool());
  QCOMPARE(controller.magnifierImage().size(),QSize(frame.width()/4,frame.height()/4));
  const int revision=controller.property("magnifierRevision").toInt();QTest::qWait(100);
  QCOMPARE(controller.property("magnifierRevision").toInt(),revision);
 }
 void progressiveZoomIgnoresPointerMotion_data(){
  QTest::addColumn<bool>("dwellEnabled");
  QTest::newRow("dwell enabled")<<true;
  QTest::newRow("dwell disabled")<<false;
 }
 void progressiveZoomIgnoresPointerMotion(){
  QFETCH(bool,dwellEnabled);
  Controller controller;controller.inputContextChanged(true,false);
  controller.setProperty("targeting",true);controller.setProperty("magnifierEnabled",true);
  controller.setProperty("progressiveZoom",true);controller.setProperty("zoomDurationMs",500);
  controller.setProperty("magnifierZoom",4);controller.setProperty("targetDwellEnabled",dwellEnabled);
  controller.targetAt(.65,.6);QVERIFY(controller.property("capturePending").toBool());
  QImage frame(QGuiApplication::primaryScreen()->size(),QImage::Format_RGB32);
  for(int y=0;y<frame.height();++y)for(int x=0;x<frame.width();++x)frame.setPixelColor(x,y,QColor(x*255/frame.width(),y*255/frame.height(),0));
  QVERIFY(QMetaObject::invokeMethod(&controller,"receiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
  QCOMPARE(controller.dwellAt(1,1,true),0.);
  QTRY_VERIFY(!controller.property("zoomAnimating").toBool());
  auto result=controller.magnifierImage();
  QCOMPARE(result,frame.copy(MagnifierGeometry::crop(frame.size(),{.65,.6},4)));
  const int revision=controller.property("magnifierRevision").toInt();
  controller.dwellAt(0,0,true);QTest::qWait(60);
  QCOMPARE(controller.property("magnifierRevision").toInt(),revision);
  controller.resetPreferences();
 }
 void progressiveZoomCancellationStopsAnimation(){
  Controller controller;controller.setProperty("targeting",true);controller.setProperty("capturePending",true);
  controller.setProperty("progressiveZoom",true);
  QImage frame(QGuiApplication::primaryScreen()->size(),QImage::Format_RGB32);frame.fill(Qt::blue);
  QVERIFY(QMetaObject::invokeMethod(&controller,"receiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
  QVERIFY(controller.property("zoomAnimating").toBool());
  controller.clickCommand("CancelTarget");QVERIFY(!controller.property("zoomAnimating").toBool());
  const int revision=controller.property("magnifierRevision").toInt();QTest::qWait(100);
  QVERIFY(controller.magnifierImage().isNull());QCOMPARE(controller.property("magnifierRevision").toInt(),revision);
 }
 void immediateZoomStillWorks(){
  Controller controller;controller.setProperty("targeting",true);controller.setProperty("capturePending",true);controller.setProperty("progressiveZoom",false);
  QImage frame(QGuiApplication::primaryScreen()->size(),QImage::Format_RGB32);frame.fill(Qt::blue);
  QVERIFY(QMetaObject::invokeMethod(&controller,"receiveMagnifierFrame",Qt::DirectConnection,Q_ARG(QImage,frame)));
  QVERIFY(!controller.property("zoomAnimating").toBool());QCOMPARE(controller.magnifierImage().size(),QSize(frame.width()/4,frame.height()/4));
 }
 void oldLiveZoomChoiceMigratesToProgressiveZoom(){
  ProfileStore store(QDir(appConfigDirectory()).filePath("profile.json"));QString error;
  auto values=ProfileStore::defaults();values.remove("progressiveZoom");values.remove("zoomDurationMs");values["liveZoom"]=true;
  QVERIFY(store.save(values,error,true));
  {Controller controller;QVERIFY(controller.property("progressiveZoom").toBool());
   QCOMPARE(controller.property("zoomDurationMs").toInt(),1500);QVERIFY(controller.savePreferences());}
  QVERIFY(!store.load().values.contains("liveZoom"));
  QVERIFY(store.load().values.value("progressiveZoom").toBool());
  QVERIFY(store.save(ProfileStore::defaults(),error,true));
 }
 void targetProgressPreferences(){
  const QVariantMap custom{{"targetProgressStyle","expand"},{"targetProgressSize",90},{"targetProgressThickness",8},{"targetProgressOpacity",65},{"targetProgressColor","#ff1234"}};
  const auto defaults=ProfileStore::defaults();
  {Controller c;for(auto i=custom.begin();i!=custom.end();++i)c.setProperty(i.key().toUtf8().constData(),i.value());QVERIFY(c.savePreferences());}
  {Controller c;for(auto i=custom.begin();i!=custom.end();++i)QCOMPARE(c.property(i.key().toUtf8().constData()),i.value());
   c.resetPreferences();for(auto i=custom.begin();i!=custom.end();++i)QCOMPARE(c.property(i.key().toUtf8().constData()),defaults[i.key()].toVariant());}
  ProfileStore store(QDir(appConfigDirectory()).filePath("profile.json"));QString error;
  auto legacy=defaults;for(auto i=custom.begin();i!=custom.end();++i)legacy.remove(i.key());
  QVERIFY(store.save(legacy,error));
  {Controller c;for(auto i=custom.begin();i!=custom.end();++i)QCOMPARE(c.property(i.key().toUtf8().constData()),defaults[i.key()].toVariant());}
  const QList<QPair<QString,QJsonValue>> invalid{{"targetProgressStyle","bad"},{"targetProgressColor","red"},{"targetProgressSize",23},{"targetProgressSize",161},{"targetProgressSize",50.5},{"targetProgressThickness",0},{"targetProgressThickness",13},{"targetProgressOpacity",4},{"targetProgressOpacity",101}};
  for(const auto &entry:invalid){auto values=defaults;values[entry.first]=entry.second;QVERIFY(!store.save(values,error));}
  QVERIFY(store.save(defaults,error));
 }
 void targetDwellSettingsPersistAndReset(){
  {Controller controller;controller.setProperty("targetDwellEnabled",false);controller.setProperty("targetStartDwellMs",500);
   controller.setProperty("targetConfirmDwellMs",1500);controller.setProperty("targetDwellRadius",65);QVERIFY(controller.savePreferences());}
  {Controller controller;QVERIFY(!controller.property("targetDwellEnabled").toBool());QCOMPARE(controller.property("targetStartDwellMs").toInt(),500);
   QCOMPARE(controller.property("targetConfirmDwellMs").toInt(),1500);QCOMPARE(controller.property("targetDwellRadius").toInt(),65);
   controller.resetPreferences();QVERIFY(controller.property("targetDwellEnabled").toBool());QCOMPARE(controller.property("targetStartDwellMs").toInt(),750);
   QCOMPARE(controller.property("targetConfirmDwellMs").toInt(),1000);QCOMPARE(controller.property("targetDwellRadius").toInt(),40);}
 }
 void shortLabelCheckboxPreferencesMigrate(){
  ProfileStore store(QDir(appConfigDirectory()).filePath("profile.json"));QString error;
  for(bool enlarged:{false,true}){
   auto values=ProfileStore::defaults();values.remove("shortLabelScale");values["enlargeShortLabels"]=enlarged;
   QVERIFY(store.save(values,error,true));
   {Controller controller;QCOMPARE(controller.property("shortLabelScale").toInt(),enlarged?150:100);
    QVERIFY(controller.savePreferences());}
   QCOMPARE(store.load().values["shortLabelScale"].toInt(),enlarged?150:100);
   QVERIFY(!store.load().values.contains("enlargeShortLabels"));
  }
  QVERIFY(store.save(ProfileStore::defaults(),error,true));
 }
 void settingsByDwellPreserveActiveInputAndBusyOutput(){
  Controller controller;controller.setProperty("dwellMs",250);QSignalSpy requested(&controller,&Controller::settingsRequested);
  QVERIFY(controller.executeCommands({QVariantMap{{"tag","Wait"},{"text","10000"}}}));
  for(int i=0;i<8&&requested.isEmpty();++i){controller.hover("Settings");QTest::qWait(50);}
  QCOMPARE(requested.count(),1);QVERIFY(!controller.property("paused").toBool());QVERIFY(controller.executingCommands());
  controller.togglePause();controller.clickCommand("Settings");
  QCOMPARE(requested.count(),2);QVERIFY(controller.property("paused").toBool());
 }
 void everyPackNavigationLinkAndBackFlagExecutes(){
  Controller controller;int links=0;
  const auto names=controller.property("layoutNames").toStringList();
  for(const auto &source:names){
   const auto layout=KeyboardLayout::fromXml(KeyboardPack::load(QDir(DEFAULT_PACK_PATH).filePath(source+".xml")));
   for(const auto &key:layout["keys"].toList())for(const auto &entry:key.toMap()["commands"].toList()){
    auto command=entry.toMap();if(command["tag"]!="ChangeKeyboard")continue;
    controller.recover();controller.openLayout(source,false);
    QVERIFY(controller.executeCommands({command}));auto target=command["text"].toString().trimmed();if(target.endsWith(".xml"))target.chop(4);
    QTRY_VERIFY(!controller.executingCommands());
    QTRY_COMPARE(controller.property("layoutName").toString(),target);
    const bool returns=command["attributes"].toMap().value("backreturnshere","true").toString().compare("false",Qt::CaseInsensitive)!=0;
    QVERIFY(controller.executeCommands({QVariantMap{{"tag","Action"},{"text","BackFromKeyboard"}}}));
    QTRY_VERIFY(!controller.executingCommands());
    const auto expected=returns&&source!=target?source:QString("main-14x1-bottom");
    QTRY_COMPARE(controller.property("layoutName").toString(),expected);++links;
   }
  }
  QVERIFY(links>0);
 }
 void keyboardMenuHonorsXmlVisibility(){
  Controller controller;
  QCOMPARE(controller.property("menuLayoutNames").toStringList(),QStringList({"game-controller","main-14x1-top","size-move-demo"}));
  QCOMPARE(controller.property("layoutNames").toStringList().size(),32);
  controller.openLayout("minimized-off-screen-bottom");
  QCOMPARE(controller.property("layoutName").toString(),QString("minimized-off-screen-bottom"));
  controller.recover();QCOMPARE(controller.property("layoutName").toString(),QString("main-14x1-bottom"));
 }
 void pauseByDwellCancelsBusyMacro(){
  Controller controller;controller.setProperty("dwellMs",250);
  QVERIFY(controller.executeCommands({QVariantMap{{"tag","Wait"},{"text","10000"}}}));
  for(int i=0;i<8&&!controller.property("paused").toBool();++i){controller.hover("Pause");QTest::qWait(50);}
  QVERIFY(controller.property("paused").toBool());
  QVERIFY(controller.executeCommands({})); // Previous macro no longer owns the runner.
 }
 void sleepKeyTogglesByClick(){
  Controller controller;
  for(const auto &name:{"keyboard-conversation-bottom"}){
   controller.recover();controller.openLayout(name,false);
   const auto keys=controller.property("layout").toMap()["keys"].toList();
   QString sleep;
   for(int i=0;i<keys.size();++i){
    const auto commands=keys[i].toMap()["commands"].toList();
    if(commands.size()==1&&commands.front().toMap()["text"]=="Sleep")sleep="key:"+QString::number(i);
   }
   QVERIFY(!sleep.isEmpty());
   controller.clickCommand(sleep);QVERIFY(controller.property("paused").toBool());
   controller.clickCommand("key:1");QCOMPARE(controller.property("layoutName").toString(),QString(name));
   controller.clickCommand(sleep);QVERIFY(!controller.property("paused").toBool());
  }
 }
 void sleepKeyDwellResumesOnlyAfterLookingAway(){
  Controller controller;controller.recover();controller.openLayout("keyboard-conversation-bottom",false);controller.setProperty("dwellMs",250);
  const auto keys=controller.property("layout").toMap()["keys"].toList();
  QString sleep;
  for(int i=0;i<keys.size();++i){
   const auto commands=keys[i].toMap()["commands"].toList();
   if(commands.size()==1&&commands.front().toMap()["text"]=="Sleep")sleep="key:"+QString::number(i);
  }
  QVERIFY(!sleep.isEmpty());
  QVERIFY(controller.executeCommands({QVariantMap{{"tag","Wait"},{"text","10000"}}}));
  for(int i=0;i<9;++i){controller.hover(sleep);QTest::qWait(50);}
  QVERIFY(controller.property("paused").toBool());QVERIFY(!controller.executingCommands());
  for(int i=0;i<9;++i){controller.hover(sleep);QTest::qWait(50);}
  QVERIFY(controller.property("paused").toBool());
  controller.hover("");
  for(int i=0;i<9;++i){controller.hover(sleep);QTest::qWait(50);}
  QVERIFY(!controller.property("paused").toBool());
 }
 void cancelTargetByDwellCancelsBusyMacro(){
  Controller controller;controller.setProperty("dwellMs",250);
  QVERIFY(controller.executeCommands({QVariantMap{{"tag","Wait"},{"text","10000"}}}));
  for(int i=0;i<8;++i){controller.hover("CancelTarget");QTest::qWait(50);}
  QVERIFY(controller.executeCommands({}));
 }
 void displayChangePreservesPauseStateAndCancelsOutput(){
  Controller controller;
  QVERIFY(controller.executeCommands({QVariantMap{{"tag","Wait"},{"text","10000"}}}));
  controller.displayChanged();QVERIFY(!controller.property("paused").toBool());
  QVERIFY(!controller.executingCommands());
  QVERIFY(controller.property("actionStatus").toString().contains("Display configuration changed"));
  QVERIFY(controller.executeCommands({}));
  controller.togglePause();
  controller.displayChanged();QVERIFY(controller.property("paused").toBool());
 }
 void inactiveDesktopCancelsCommandsAndRejectsInput(){
  Controller controller;controller.openLayout("keyboard-conversation-bottom",false);
  const auto name=controller.property("layoutName").toString();
  QVERIFY(controller.executeCommands({QVariantMap{{"tag","KeyDown"},{"text","LeftShift"}},
      QVariantMap{{"tag","Wait"},{"text","500"}},QVariantMap{{"tag","Text"},{"text","pending"}}}));
  QTRY_VERIFY(!controller.heldKeys().isEmpty());
  controller.setDesktopActive(false);
  QVERIFY(!controller.isDesktopActive());QVERIFY(!controller.ready());QVERIFY(!controller.executingCommands());
  QVERIFY(controller.heldKeys().isEmpty());QVERIFY(controller.heldPointerButtons().isEmpty());
  QVERIFY(!controller.executeCommands({QVariantMap{{"tag","Text"},{"text","blocked"}}}));
  controller.activate("Recover");controller.clickCommand("CycleKeyMode");controller.togglePause();
  QCOMPARE(controller.hover("Pause"),0.0);QVERIFY(controller.hoverKeys({"key:0"}).isEmpty());
  QCOMPARE(controller.dwellAt(.5,.5,true),0.0);QCOMPARE(controller.canvasEditAt(.5,.5,true),0.0);
  QCOMPARE(controller.property("layoutName").toString(),name);QCOMPARE(controller.keyMode(),QString("Tap"));
  QVERIFY(!controller.property("paused").toBool());
  controller.setDesktopActive(true);QTest::qWait(550);
  QVERIFY(controller.property("scratchpad").toString().isEmpty());
  QVERIFY(controller.executeCommands({QVariantMap{{"tag","Text"},{"text","resumed"}}}));
  QTRY_COMPARE(controller.property("scratchpad").toString(),QString("resumed"));
 }
 void desktopSuspensionPreservesDesiredGazeAndPause(){
  RetryTracker tracker;Controller controller(false,{},&tracker);
  controller.configureInputMethod([](QString){return true;},[](QString,bool){return true;});controller.inputContextChanged(true,false);
  controller.setGazeEnabled(true);controller.setProperty("paused",true);QVERIFY(controller.savePreferences());
  QTRY_VERIFY(controller.isTrackerConnected());QCOMPARE(tracker.starts.load(),1);
  const auto path=QDir(appConfigDirectory()).filePath("profile.json");QFile before(path);QVERIFY(before.open(QIODevice::ReadOnly));const auto saved=before.readAll();before.close();
  QSignalSpy preferenceChanged(&controller,&Controller::gazeEnabledChanged);
  controller.setDesktopActive(false);controller.setDesktopActive(false);
  QVERIFY(!tracker.isRunning());QVERIFY(!controller.isTrackerConnected());QVERIFY(controller.isGazeEnabled());
  QVERIFY(!controller.ready());QVERIFY(controller.property("paused").toBool());QCOMPARE(preferenceChanged.size(),0);
  controller.setDesktopActive(true);QTRY_VERIFY(controller.isTrackerConnected());
  QCOMPARE(tracker.starts.load(),2);QVERIFY(controller.ready());QVERIFY(controller.property("paused").toBool());
  QFile after(path);QVERIFY(after.open(QIODevice::ReadOnly));QCOMPARE(after.readAll(),saved);after.close();
  QCOMPARE(preferenceChanged.size(),0);
  controller.setGazeEnabled(false);QVERIFY(!tracker.isRunning());QVERIFY(!controller.isTrackerConnected());
 }
 void trackerRetriesServiceStartupAndCancelsRetryWhenDisabled(){
  RetryTracker tracker(1);Controller controller(false,{},&tracker);controller.setGazeEnabled(true);
  QTRY_VERIFY(controller.property("tobiiStatus").toString().startsWith("Retrying eye tracker in 1 s."));
  QCOMPARE(tracker.starts.load(),1);QTest::qWait(100);QCOMPARE(tracker.starts.load(),1);
  QTRY_VERIFY_WITH_TIMEOUT(controller.isTrackerConnected(),2500);QCOMPARE(tracker.starts.load(),2);
  tracker.disconnectRequested=true;
  // A real connection resets the retry delay instead of retaining prior failures.
  QTRY_VERIFY(controller.property("tobiiStatus").toString().startsWith("Retrying eye tracker in 1 s."));
  controller.setGazeEnabled(false);const auto attempts=tracker.starts.load();QTest::qWait(1150);
  QCOMPARE(tracker.starts.load(),attempts);QVERIFY(!tracker.isRunning());QVERIFY(!controller.isTrackerConnected());
 }
 void suspendedTrackerDiscardsAlreadyQueuedSignals(){
  RetryTracker tracker;Controller controller(false,{},&tracker);QSignalSpy samples(&controller,&Controller::gazePoint);
  controller.setGazeEnabled(true);
  // Wait without servicing GUI events so the worker's connected/sample signals
  // are definitely queued when the desktop is suspended.
  QVERIFY(tracker.started.tryAcquire(1,1000));controller.setDesktopActive(false);QCoreApplication::processEvents();
  QVERIFY(!controller.isTrackerConnected());QVERIFY(!tracker.isRunning());
  QCOMPARE(controller.property("tobiiStatus").toString(),QString("Desktop inactive; eye tracking suspended"));
  for(const auto &sample:samples)QVERIFY(!sample[2].toBool());
  controller.setDesktopActive(true);QTRY_VERIFY(controller.isTrackerConnected());QCOMPARE(tracker.starts.load(),2);
  controller.setGazeEnabled(false);
 }
#ifdef GAZE_GRID_WINDOWS
 void desktopConnectionRequestedWhileInactiveStartsOnResume(){
  Controller controller;controller.setDesktopActive(false);controller.connectDesktop();
  QVERIFY(!controller.ready());QVERIFY(!controller.output()->ready());
  controller.setDesktopActive(true);QVERIFY(controller.ready());QVERIFY(controller.output()->ready());
  controller.setDesktopActive(false);QVERIFY(!controller.ready());QVERIFY(!controller.output()->ready());
  controller.setDesktopActive(true);QVERIFY(controller.ready());
 }
#endif
 void resetStaysPausedAndPersists(){
  {Controller controller;controller.setProperty("dwellMs",1250);controller.setProperty("literal",true);
   QVERIFY(controller.savePreferences());}
  {Controller controller;QCOMPARE(controller.property("dwellMs").toInt(),1250);QVERIFY(controller.property("literal").toBool());
   controller.resetPreferences();QVERIFY(controller.property("paused").toBool());QCOMPARE(controller.property("dwellMs").toInt(),750);}
  {Controller controller;QCOMPARE(controller.property("dwellMs").toInt(),750);QVERIFY(!controller.property("literal").toBool());}
 }
};
int main(int argc,char **argv){
 QTemporaryDir dir;if(!dir.isValid())return 1;
 qputenv("XDG_CONFIG_HOME",dir.path().toUtf8());
 qputenv("GAZE_GRID_CONFIG_DIR",dir.path().toUtf8());
 qputenv("QT_QPA_PLATFORM","offscreen");
 QGuiApplication app(argc,argv);app.setOrganizationName("gaze-gridTests");app.setApplicationName("Controller");
 ControllerTests tests;return QTest::qExec(&tests,argc,argv);
}
#include "ControllerTests.moc"
