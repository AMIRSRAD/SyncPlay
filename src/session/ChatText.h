#pragma once

#include <QString>

// Text from other people, made safe and readable. The only place that turns chat text into markup.
namespace ChatText {

constexpr int kMaxMessage = 4000; // characters; longer messages are cut with "…"
constexpr int kMaxName = 40;

// Removes what could hide or fake something: control characters, text-direction overrides,
// invisible tags, stacks of combining marks ("zalgo"). Keeps line breaks, joiners that Persian
// and emoji need, and everything else.
QString clean(const QString& raw, int maxChars = kMaxMessage);
// One line, for names and file names. Never empty when `fallback` is given.
QString cleanLine(const QString& raw, int maxChars, const QString& fallback = QString());

// Escaped HTML for a Text item: http/https links as <a href="https…">, film times such as 58:12
// as <a href="t:3492"> when they are inside the film (filmLength > 0), line breaks as <br>.
// No other markup can come out, whatever goes in.
QString rich(const QString& text, double filmLength);
// The text has something that looks like a film time, so rich() depends on the film's length.
bool hasTimes(const QString& text);

// Something pasted, without the spaces and quotes that came along: "C:\a.mkv", <syncplay://...>.
QString unwrapped(const QString& pasted);
// The syncplay: link in a pasted text, or empty.
QString inviteIn(const QString& pasted);

bool rightToLeft(const QString& text); // the first letter with a direction decides
bool bigEmoji(const QString& text);    // 1-3 emoji and nothing else
bool isEmoji(const QString& text);     // exactly one

} // namespace ChatText
