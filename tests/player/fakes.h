#pragma once
#include <QHash>
#include <QStringList>
#include <functional>
#include <memory>
#include <string>
#include "RemoteFile.h"
namespace fakes {
extern QStringList toasts;                 // what App::toast was asked to show
extern QHash<QString, double> resume;      // Library::resumePosition
extern std::function<std::shared_ptr<RemoteFile>(const std::string&)> remote;
}
