#include "WindowsSignIn.h"
#include "SignInRegistry.h"
#include "ProfileStore.h"
#include "AppPaths.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QSettings>
#include <QFileInfo>
#include <QEventLoop>
#include <QThread>
#include <shellapi.h>
#include <objbase.h>
namespace {
const QString settingsPath="HKEY_LOCAL_MACHINE\\SOFTWARE\\gaze-grid\\SignIn";
constexpr int maxProfileBytes=16384;

// Only validated controls used by the sign-in keyboard may leave the user profile.
QJsonObject sharedSettings(const QJsonObject &source){
 QJsonObject result;
 for(const auto &key:{
     "startLayout","keyboardGeometry","keyboardScale","keyboardWidthScale","keyboardHorizontalOffset","keyboardVerticalOffset",
     "keyboardTheme","keyboardTransition","transitionDurationMs","shortLabelScale","longLabelScale","scratchpadTextScale","predictionTextScale",
     "latchStyle","lockStyle","dwellIndicatorStyle","cacheKeyboards","processPriority","powerThrottling",
     "restoreControl","stripThickness","restoreDwellArea","restoreDwellMs","restoreCorner","restoreWidth","restoreHeight","restoreOpacity",
     "keyMode","buttonMode","keyCycleModes","repeatIntervalMs","preserveTogglesBetweenLayouts","cycleModifiersOnHover",
     "clickDurationMs","hideKeyboardDuringMouseActions","hideKeyboardWhenTakingScreenshots",
     "dwellMs","groupDwellTimes","dwellGraceMs","showPausedDwellProgress","invalidGazeToleranceMs",
     "gazeEnabled","clampGazeForKeyboard","clampGazeForPointSelection","gazeFilterType","gazeFilterGain",
     "gazeSaccadeDistance","gazeSmoothingLevel","smoothWhenChangingGazeTarget",
     "gazeIndicatorSize","gazeIndicatorOpacity","gazeIndicatorColor","gazeIndicatorMorph",
     "millMouseSpeed","millMouseResponse","millMouseAdaptive","millMouseJitterRadius","millMouseSnap","millMouseSnapDistance","millMouseCursorFeedback",
     "magneticMouseRelative","magneticTargetAssist","targetAssistStrength","targetAssistRange","targetAssistRetention",
     "targetAssistMode","targetAssistEdgeRange","targetAssistEdgeInset",
     "scrollSpeed","scrollDeadzone","scrollAxis","clampScrollGaze","cancelScrollOffscreen","showScrollZones","scrollZoneOpacity","scrollZoneColor",
     "magnifierRefreshHz","magnifierEnabled","magnifierZoom","progressiveZoom","zoomDurationMs",
     "targetDwellEnabled","targetStartDwellMs","targetConfirmDwellMs","targetDwellRadius",
     "targetProgressStyle","targetProgressSize","targetProgressThickness","targetProgressOpacity","targetProgressColor"}){
  if(source.contains(key))result[key]=source[key];
 }
 result["predictionMode"]="off";result["learning"]=false;
 return result;
}
}
QJsonObject WindowsSignIn::validatedProfile(const QJsonObject &source){
 auto result=ProfileStore::defaults();
 const auto shared=sharedSettings(source);
 for(auto it=shared.begin();it!=shared.end();++it)result[it.key()]=it.value();
 if(!ProfileStore::valid(result))return {};
 const auto layout=result["startLayout"].toString();
 if(layout.isEmpty()||layout.contains('/')||layout.contains('\\')||layout.contains("..")||layout.startsWith("minimized-off-screen-")
    ||!QFileInfo::exists(keyboardPackDirectory()+"/"+layout+".xml"))return {};
 return result;
}
QByteArray WindowsSignIn::profileData(const QJsonObject &source){
 const auto values=validatedProfile(source);
 if(values.isEmpty())return {};
 const auto data=QJsonDocument(sharedSettings(values)).toJson(QJsonDocument::Compact);
 return data.size()<=maxProfileBytes?data:QByteArray{};
}
bool WindowsSignIn::secureDesktop(){
 wchar_t name[256]{};DWORD length=0;
 return GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,name,sizeof(name),&length)
     &&_wcsicmp(name,L"Winlogon")==0;
}
bool WindowsSignIn::registered(){
 QSettings registration("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Accessibility\\ATs\\gaze-grid_gaze-grid_v1",QSettings::Registry64Format);
 const auto installed=QFileInfo(registration.value("StartExe").toString()).canonicalFilePath();
 return !installed.isEmpty()&&installed.compare(QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath(),Qt::CaseInsensitive)==0;
}
bool WindowsSignIn::notify(bool running){
 // Portable/development copies must not announce the installed application's ID.
 // Windows already owns secure-desktop launches; Win+U there can start another AT.
 if(secureDesktop()||!registered())return false;
 return SignInRegistry::notify(HKEY_CURRENT_USER,SignInRegistry::temporaryKey,running,
     [](INPUT *inputs,UINT count){return SendInput(count,inputs,sizeof(INPUT));});
}
bool WindowsSignIn::enabled(){
 std::wstring configuration;
 return SignInRegistry::read(HKEY_LOCAL_MACHINE,SignInRegistry::key,configuration)==ERROR_SUCCESS
     &&SignInRegistry::contains(configuration);
}
QJsonObject WindowsSignIn::profile(){
 QSettings settings(settingsPath,QSettings::Registry64Format);
 return profileFromData(settings.value("Profile").toByteArray());
}
QJsonObject WindowsSignIn::profileFromData(const QByteArray &data){
 // Installer startup must be usable before the user can copy personal settings.
 // An explicitly saved gaze opt-out still wins over this login-only default.
 auto defaults=ProfileStore::defaults();defaults["gazeEnabled"]=true;
 QJsonObject result;
 if(data.size()<=maxProfileBytes){
  const auto document=QJsonDocument::fromJson(data);
  if(document.isObject()){
   auto source=document.object();
   if(!source.contains("gazeEnabled"))source["gazeEnabled"]=true;
   result=validatedProfile(source);
  }
 }
 if(result.isEmpty())result=validatedProfile(defaults);
 return result;
}
int WindowsSignIn::setup(const QStringList &arguments){
 if(!arguments.contains("--configure-sign-in"))return -1;
 if(secureDesktop())return 2;
 auto index=arguments.indexOf("--configure-sign-in");
 if(arguments.size()!=index+3||index!=1)return 2;
 auto mode=arguments[index+1];auto data=arguments[index+2].toLatin1();
 if((mode!="enable"&&mode!="disable"&&mode!="sync")||data.size()>24000)return 2;
 if(!registered())return 2;
 const auto decoded=QByteArray::fromBase64(data,QByteArray::AbortOnBase64DecodingErrors);
 if(decoded.size()>maxProfileBytes)return 2;
 const auto document=QJsonDocument::fromJson(decoded);
 if(!document.isObject())return 2;
 if(mode!="disable"){
  // Revalidate at the elevated boundary, including the size the reader accepts.
  const auto safe=profileData(document.object());
  if(safe.isEmpty())return 2;
  QSettings settings(settingsPath,QSettings::Registry64Format);
  settings.setValue("Profile",QString::fromUtf8(safe));
  settings.sync();if(settings.status()!=QSettings::NoError)return 2;
 }
 if(mode=="sync")return 0;
 if(SignInRegistry::set(HKEY_LOCAL_MACHINE,SignInRegistry::key,mode=="enable")!=ERROR_SUCCESS)return 2;
 QSettings installer("HKEY_LOCAL_MACHINE\\SOFTWARE\\gaze-grid\\Installer",QSettings::NativeFormat);
 installer.setValue("SignIn",mode=="enable"?"1":"0");installer.sync();
 return installer.status()==QSettings::NoError?0:2;
}
bool WindowsSignIn::configure(bool enabled,const QByteArray &data,bool profileOnly){
 if(data.isEmpty()||data.size()>maxProfileBytes)return false;
 auto parameters=QString("--configure-sign-in %1 %2").arg(profileOnly?"sync":enabled?"enable":"disable",QString::fromLatin1(data.toBase64()));
 const auto executable=QCoreApplication::applicationFilePath().toStdWString();const auto args=parameters.toStdWString();
 bool success=false;
 // ShellExecuteEx can itself wait for UAC. Keep the UI event loop running so
 // the desktop monitor can release tracking hardware for the secure instance.
 auto worker=QThread::create([&]{
  const auto initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
  SHELLEXECUTEINFOW info{};info.cbSize=sizeof(info);info.fMask=SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC;info.lpVerb=L"runas";info.lpFile=executable.c_str();info.lpParameters=args.c_str();info.nShow=SW_HIDE;
  if(ShellExecuteExW(&info)){
   DWORD exitCode=2;
   if(info.hProcess){
    if(WaitForSingleObject(info.hProcess,120000)==WAIT_OBJECT_0)GetExitCodeProcess(info.hProcess,&exitCode);
    CloseHandle(info.hProcess);
   }
   success=exitCode==0;
  }
  if(SUCCEEDED(initialized))CoUninitialize();
 });
 QEventLoop loop;
 QObject::connect(worker,&QThread::finished,&loop,&QEventLoop::quit);
 worker->start();loop.exec(QEventLoop::ExcludeUserInputEvents);
 worker->wait();delete worker;
 return success;
}
