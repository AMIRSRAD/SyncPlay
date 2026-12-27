// STUB: replaced by the owner of this file.
#include "calls.h"
#include "SubtitleSearch.h"

struct SubtitleSearch::Private {
};
SubtitleSearch::SubtitleSearch(QObject* parent) : QObject(parent), d(new Private) {}
SubtitleSearch::~SubtitleSearch() = default;
SubtitleSearch* SubtitleSearch::instance() { static auto* s = new SubtitleSearch; return s; }
SubtitleSearch* SubtitleSearch::create(QQmlEngine*, QJSEngine*) { auto* s = instance(); QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership); return s; }
QString SubtitleSearch::state() const { return {}; }
QString SubtitleSearch::message() const { return {}; }
QVariantList SubtitleSearch::results() const { return {}; }
void SubtitleSearch::search(const QString& words)  { called(__func__); }
void SubtitleSearch::download(const QString& id)  { called(__func__); }
void SubtitleSearch::reset()  { called(__func__); }
