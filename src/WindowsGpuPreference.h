#pragma once
#include <QString>

namespace WindowsGpuPreference {
// Windows stores all graphics options for an executable in one registry value.
int read(QString &error);
bool write(int preference,QString &error);
}
