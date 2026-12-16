#include <QtTest>
#include "ConversationFocus.h"

class ConversationFocusTests:public QObject {
 Q_OBJECT
 using Window=ConversationFocus::Window;
 const Window application{1,10,100},keyboard{2,20,200},other{3,30,300};
 Window foreground,available,activated;
 ConversationFocus::Functions functions(){return {
  [this]{return foreground;},[this](Window value){return value==available;},
  [](Window value){return value.process!=20;},[this](Window value){activated=value;}
 };}
private slots:
 void init(){foreground=application;available=application;activated={};}
 void restoresPreviousApplication(){
  ConversationFocus focus(functions());focus.capture();foreground=keyboard;
  focus.restore(keyboard.handle);QVERIFY(activated==application);
  activated={};focus.restore(keyboard.handle);QVERIFY(!activated.handle);
 }
 void retainsTargetAcrossLayoutChangesAndRepeatedKeys(){
  ConversationFocus focus(functions());focus.capture();foreground=keyboard;
  focus.capture();focus.capture();focus.restore(keyboard.handle);QVERIFY(activated==application);
 }
 void respectsApplicationSwitch(){
  ConversationFocus focus(functions());focus.capture();foreground=other;
  focus.restore(keyboard.handle);QVERIFY(!activated.handle);
  foreground=keyboard;focus.restore(keyboard.handle);QVERIFY(!activated.handle);
 }
 void ignoresClosedOrReusedWindow(){
  ConversationFocus focus(functions());focus.capture();foreground=keyboard;
  available={application.handle,99,999};focus.restore(keyboard.handle);QVERIFY(!activated.handle);
 }
 void doesNotCaptureSettingsOrKeyboard(){
  ConversationFocus focus(functions());foreground=keyboard;available=keyboard;focus.capture();
  focus.restore(keyboard.handle);QVERIFY(!activated.handle);
 }
 void restoresWhenKeyboardHasReleasedForeground(){
  ConversationFocus focus(functions());focus.capture();foreground={};
  focus.restore(keyboard.handle);QVERIFY(activated==application);
 }
 void capturesFreshTargetOnNextOpen(){
  ConversationFocus focus(functions());focus.capture();foreground=keyboard;focus.restore(keyboard.handle);
  foreground=other;available=other;focus.capture();foreground=keyboard;
  focus.restore(keyboard.handle);QVERIFY(activated==other);
 }
};
QTEST_GUILESS_MAIN(ConversationFocusTests)
#include "ConversationFocusTests.moc"
