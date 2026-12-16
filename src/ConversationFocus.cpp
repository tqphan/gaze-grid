#include "ConversationFocus.h"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
ConversationFocus::Window identity(HWND window){
 DWORD process=0;const auto thread=GetWindowThreadProcessId(window,&process);
 return {reinterpret_cast<quintptr>(window),process,thread};
}
}
#endif

ConversationFocus::Functions ConversationFocus::nativeFunctions(){
#ifdef _WIN32
 return {
  []{return identity(GetForegroundWindow());},
  [](Window window){
   const auto handle=reinterpret_cast<HWND>(window.handle);
   return IsWindow(handle)&&IsWindowVisible(handle)&&!IsIconic(handle)&&identity(handle)==window;
  },
  [](Window window){return window.process!=GetCurrentProcessId();},
  [](Window window){SetForegroundWindow(reinterpret_cast<HWND>(window.handle));}
 };
#else
 // Wayland foreground activation is controlled by the compositor.
 return {[]{return Window{};},[](Window){return false;},[](Window){return false;},[](Window){}};
#endif
}
