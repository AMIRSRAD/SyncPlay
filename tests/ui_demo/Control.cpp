// STUB: replaced by the owner of this file.
#include "calls.h"
#include "Control.h"

Control::Control(QObject* parent) : QObject(parent) {}
Control* Control::instance() { static auto* s = new Control; return s; }
Control* Control::create(QQmlEngine*, QJSEngine*) { auto* s = instance(); QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership); return s; }
void Control::toggle()  { called(__func__); }
void Control::play()  { called(__func__); }
void Control::pause()  { called(__func__); }
void Control::seek(double seconds)  { called(__func__); }
void Control::scrub(double seconds)  { called(__func__); }
void Control::seekBy(double seconds)  { called(__func__); }
void Control::setSpeed(double speed)  { called(__func__); }
void Control::open(const QString& pathOrUrl)  { called(__func__); }
