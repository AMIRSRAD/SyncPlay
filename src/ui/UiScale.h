#pragma once
#include <QtGlobal>

// The interface size from the settings, on top of the one Windows asks for. This is Qt's own scale
// factor, so windows, popups, text and pictures all follow, as on a screen with another density.
namespace UiScale {
void apply(qreal factor); // before the first window: silent. Later: the open windows follow at once.
void follow();            // apply the setting now and whenever it changes
}
