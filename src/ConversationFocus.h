#pragma once
#include <QtGlobal>
#include <functional>

// Remember an external window across scratchpad/layout recreation.
class ConversationFocus {
public:
 struct Window {
  quintptr handle=0;
  quint32 process=0,thread=0;
  bool operator==(const Window &)const=default;
 };
 struct Functions {
  std::function<Window()> foreground;
  std::function<bool(Window)> available;
  std::function<bool(Window)> external;
  std::function<void(Window)> activate;
 };
 static Functions nativeFunctions();
 explicit ConversationFocus(Functions functions=nativeFunctions()):api(std::move(functions)){}
 void capture(){
  if(previous.handle)return;
  const auto window=api.foreground();
  if(window.handle&&api.external(window)&&api.available(window))previous=window;
 }
 void restore(quintptr keyboard){
  const auto target=previous;previous={};
  const auto current=api.foreground();
  // Respect an application the user has switched to, including Settings.
  if(target.handle&&(!current.handle||current.handle==keyboard)&&api.available(target))api.activate(target);
 }
private:
 Functions api;
 Window previous;
};
