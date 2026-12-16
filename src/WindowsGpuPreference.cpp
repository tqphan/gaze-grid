#include "WindowsGpuPreference.h"
#include "AppPaths.h"
#include <QSettings>
#include <QStringList>
#include <qt_windows.h>

namespace {
#if defined(GAZE_GRID_LOCAL_TEST) || defined(GAZE_GRID_ISOLATED_TEST)
// Keep Windows graphics settings out of the isolated preview and test suites.
LSTATUS accessFlags(QString &flags,bool write){
 QSettings settings(appConfigDirectory()+"/graphics.ini",QSettings::IniFormat);
 if(write){settings.setValue("flags",flags);settings.sync();}
 else flags=settings.value("flags").toString();
 return settings.status()==QSettings::NoError?ERROR_SUCCESS:ERROR_ACCESS_DENIED;
}
#else
LSTATUS accessFlags(QString &flags,bool write){
 constexpr auto key=L"Software\\Microsoft\\DirectX\\UserGpuPreferences";
 // The path is a single value name, including its backslashes.
 const auto path=QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
 if(path.empty())return ERROR_INVALID_NAME;
 if(write){
  if(flags.isEmpty())return RegDeleteKeyValueW(HKEY_CURRENT_USER,key,path.c_str());
  return RegSetKeyValueW(HKEY_CURRENT_USER,key,path.c_str(),REG_SZ,flags.utf16(),
                         DWORD((flags.size()+1)*sizeof(wchar_t)));
 }
 DWORD bytes=0;
 auto status=RegGetValueW(HKEY_CURRENT_USER,key,path.c_str(),RRF_RT_REG_SZ,nullptr,nullptr,&bytes);
 if(status==ERROR_FILE_NOT_FOUND)return ERROR_SUCCESS;
 if(status!=ERROR_SUCCESS)return status;
 std::wstring buffer(bytes/sizeof(wchar_t)+1,L'\0');
 status=RegGetValueW(HKEY_CURRENT_USER,key,path.c_str(),RRF_RT_REG_SZ,nullptr,buffer.data(),&bytes);
 if(status==ERROR_SUCCESS)flags=QString::fromWCharArray(buffer.c_str());
 return status;
}
#endif

bool loadFlags(QStringList &parts,QString &error){
 QString flags;
 const auto status=accessFlags(flags,false);
 if(status!=ERROR_SUCCESS){
  error=QString("Could not read GPU preference (Windows error %1).").arg(status);
  return false;
 }
 parts=flags.split(';',Qt::SkipEmptyParts);
 return true;
}
bool isPreference(const QString &part){
 return part.startsWith("GpuPreference=",Qt::CaseInsensitive);
}
}

int WindowsGpuPreference::read(QString &error){
 QStringList parts;
 if(!loadFlags(parts,error))return 0;
 for(const auto &part:parts)if(isPreference(part)){
  const int preference=part.section('=',1).toInt();
  return preference==1||preference==2?preference:0;
 }
 return 0;
}

bool WindowsGpuPreference::write(int preference,QString &error){
 QStringList parts;
 if(!loadFlags(parts,error))return false;
 parts.removeIf(isPreference);
 if(preference)parts.prepend(QString("GpuPreference=%1").arg(preference));
 QString flags=parts.isEmpty()?QString():parts.join(';')+';';
 const auto status=accessFlags(flags,true);
 if(status==ERROR_SUCCESS||(flags.isEmpty()&&status==ERROR_FILE_NOT_FOUND))return true;
 error=QString("Could not save GPU preference (Windows error %1).").arg(status);
 return false;
}
