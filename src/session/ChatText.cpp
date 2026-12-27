#include "ChatText.h"

#include <QRegularExpression>
#include <QTextBoundaryFinder>
#include <QUrl>

namespace {

bool isMark(char32_t c) {
    const auto k = QChar::category(c);
    return k == QChar::Mark_NonSpacing || k == QChar::Mark_Enclosing;
}

// Characters that draw nothing but change how the rest is shown.
bool isTrick(char32_t c) {
    return (c >= 0x202A && c <= 0x202E)      // direction embeddings and overrides
           || (c >= 0x2066 && c <= 0x2069)   // direction isolates
           || (c >= 0x206A && c <= 0x206F)   // old formatting switches
           || c == 0x00AD || c == 0x034F || c == 0x115F || c == 0x1160 || c == 0x3164 || c == 0xFFA0
           || c == 0x180E || c == 0x200B || (c >= 0x2060 && c <= 0x2064) || c == 0xFEFF
           || (c >= 0xFFF9 && c <= 0xFFFC)   // annotations, object placeholder
           || (QChar::isNonCharacter(c));
}

bool isDigit(QChar c) { return c >= u'0' && c <= u'9'; }

// A film time at `from`: m:ss, mm:ss, h:mm:ss. Returns its length, 0 if there is none.
int timeAt(QStringView s, int from, double* seconds) {
    if (from > 0) {
        const QChar before = s[from - 1];
        if (before.isLetterOrNumber() || before == u':' || before == u'.' || before == u'/' || before == u'-')
            return 0;
    }
    int part[3] = {0, 0, 0}, digits[3] = {0, 0, 0}, parts = 0, i = from;
    while (parts < 3) {
        const int start = i;
        while (i < s.size() && isDigit(s[i]) && i - start < 3)
            part[parts] = part[parts] * 10 + (s[i++].unicode() - u'0');
        digits[parts] = i - start;
        if (!digits[parts])
            return 0;
        ++parts;
        if (parts < 3 && i + 1 < s.size() && s[i] == u':' && isDigit(s[i + 1]))
            ++i;
        else
            break;
    }
    if (parts < 2 || digits[parts - 1] != 2 || part[parts - 1] > 59)
        return 0;
    if (parts == 3 && (digits[1] != 2 || part[1] > 59 || digits[0] > 2))
        return 0;
    if (i < s.size() && (s[i].isLetterOrNumber() || s[i] == u':' || s[i] == u'/'))
        return 0;
    // "9:30 pm" is a time of day.
    int j = i;
    while (j < s.size() && s[j] == u' ')
        ++j;
    if (j + 1 < s.size() && s[j + 1].toLower() == u'm' && (s[j].toLower() == u'a' || s[j].toLower() == u'p') &&
        (j + 2 == s.size() || !s[j + 2].isLetterOrNumber()))
        return 0;
    *seconds = parts == 3 ? part[0] * 3600.0 + part[1] * 60.0 + part[2] : part[0] * 60.0 + part[1];
    return i - from;
}

// A web address at `from`. Returns its length in the text and the address to open.
int linkAt(QStringView s, int from, QString* href) {
    const QStringView rest = s.mid(from);
    if (!rest.startsWith(u"http", Qt::CaseInsensitive))
        return 0;
    if (from > 0 && s[from - 1].isLetterOrNumber())
        return 0;
    const int head = rest.startsWith(u"https://", Qt::CaseInsensitive) ? 8
                     : rest.startsWith(u"http://", Qt::CaseInsensitive) ? 7 : 0;
    if (!head)
        return 0;
    int end = head;
    while (end < rest.size() && end < 2048) {
        const QChar c = rest[end];
        if (c.isSpace() || c == u'<' || c == u'>' || c == u'"' || c == u'`' || c == u'\\' ||
            c.category() == QChar::Other_Control || c.category() == QChar::Other_Format)
            break;
        ++end;
    }
    // Punctuation after an address belongs to the sentence; a closing bracket only if it was opened outside.
    while (end > head) {
        const QChar c = rest[end - 1];
        if (QStringView(u".,;:!?'*_…،؛؟»”’").contains(c)) {
            --end;
        } else if (c == u')' || c == u']' || c == u'}') {
            const QChar open = c == u')' ? u'(' : c == u']' ? u'[' : u'{';
            const QStringView inside = rest.first(end);
            if (inside.count(c) <= inside.count(open))
                break;
            --end;
        } else {
            break;
        }
    }
    const QUrl url(rest.first(end).toString(), QUrl::StrictMode);
    const QUrl loose = url.isValid() ? url : QUrl(rest.first(end).toString(), QUrl::TolerantMode);
    const QString scheme = loose.scheme();
    if (!loose.isValid() || loose.host().isEmpty() || (scheme != u"http" && scheme != u"https"))
        return 0;
    // https://bank.com@evil.example shows one place and opens another.
    if (!loose.userInfo().isEmpty())
        return 0;
    *href = QString::fromLatin1(loose.toEncoded());
    return end;
}

bool emojiBase(char32_t c) {
    return (c >= 0x1F300 && c <= 0x1FAFF) || (c >= 0x2600 && c <= 0x27BF && c != 0x2713 && c != 0x2717) ||
           (c >= 0x1F1E6 && c <= 0x1F1FF) || c == 0x1F004 || c == 0x1F0CF || (c >= 0x1F170 && c <= 0x1F251) ||
           (c >= 0x23E9 && c <= 0x23FA) || c == 0x231A || c == 0x231B || c == 0x2328 || c == 0x23CF ||
           (c >= 0x2194 && c <= 0x21AA) || (c >= 0x25AA && c <= 0x25FE) || c == 0x2934 || c == 0x2935 ||
           (c >= 0x2B05 && c <= 0x2B55) || c == 0x203C || c == 0x2049 || c == 0x2122 || c == 0x2139 ||
           c == 0x3030 || c == 0x303D || c == 0x3297 || c == 0x3299 || c == 0x00A9 || c == 0x00AE;
}

bool emojiCluster(QStringView cluster) {
    const auto cps = cluster.toUcs4();
    if (cps.isEmpty())
        return false;
    if (cps.size() >= 2 && cps.last() == 0x20E3) // keycap: 1️⃣
        return (cps[0] >= U'0' && cps[0] <= U'9') || cps[0] == U'#' || cps[0] == U'*';
    if (!emojiBase(cps[0]))
        return false;
    for (qsizetype i = 1; i < cps.size(); ++i) {
        const char32_t c = cps[i];
        if (!(emojiBase(c) || c == 0xFE0F || c == 0x200D || (c >= 0xE0020 && c <= 0xE007F)))
            return false;
    }
    return true;
}

// How many emoji the text consists of; 0 when there is anything else.
int emojiCount(const QString& text, int most) {
    if (text.isEmpty() || text.size() > most * 40)
        return 0;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    int count = 0;
    qsizetype start = 0;
    for (qsizetype next = finder.toNextBoundary(); next > start; next = finder.toNextBoundary()) {
        const QStringView cluster = QStringView(text).mid(start, next - start);
        start = next;
        if (cluster.trimmed().isEmpty())
            continue;
        if (!emojiCluster(cluster) || ++count > most)
            return 0;
    }
    return count;
}

} // namespace

QString ChatText::clean(const QString& raw, int maxChars) {
    // Look at a bounded part only: a peer may send megabytes.
    const QStringView in = QStringView(raw).left(qsizetype(maxChars) * 4 + 64);
    QString out;
    out.reserve(qMin<qsizetype>(in.size(), maxChars) + 1);
    int marks = 0, breaks = 0;
    char32_t previous = 0;
    bool flag = false; // inside a flag made of tag characters (England, Scotland, Wales)
    for (qsizetype i = 0; i < in.size(); ++i) {
        char32_t c = in[i].unicode();
        if (in[i].isHighSurrogate() && i + 1 < in.size() && in[i + 1].isLowSurrogate())
            c = QChar::surrogateToUcs4(in[i], in[i + 1]);
        else if (in[i].isSurrogate())
            c = 0xFFFD;
        if (QChar::requiresSurrogates(c))
            ++i;
        if (c == U'\r') {
            if (i + 1 < in.size() && in[i + 1] == u'\n')
                continue;
            c = U'\n';
        }
        if (c == 0x2028 || c == 0x2029 || c == 0x0B || c == 0x0C || c == 0x85)
            c = U'\n';
        if (c == U'\t')
            c = U' ';
        if (c == U'\n') {
            if (++breaks > 2) // at most one empty line in a row
                continue;
        } else if (c != U' ') {
            breaks = 0;
        }
        if (c != U'\n' && QChar::category(c) == QChar::Other_Control)
            continue;
        if (c >= 0xE0000 && c <= 0xE0FFF) {
            if (!flag || c < 0xE0020 || c > 0xE007F)
                continue;
        } else {
            flag = c == 0x1F3F4;
            if (isTrick(c))
                continue;
        }
        // Real writing needs a few marks on one letter, never dozens.
        if (isMark(c) && c != 0xFE0F) {
            if (++marks > 4)
                continue;
        } else if (c != 0x200D && c != 0x200C) {
            marks = 0;
        }
        if ((c == 0x200C || c == 0x200D || c == 0xFE0F) && c == previous)
            continue;
        previous = c;
        const int units = QChar::requiresSurrogates(c) ? 2 : 1;
        if (out.size() + units > maxChars) {
            out.append(u'…');
            return out;
        }
        out.append(QChar::fromUcs4(c));
    }
    if (in.size() < raw.size())
        out.append(u'…');
    // Trim; joiners and marks alone are nothing to show.
    out = out.trimmed();
    for (const QChar c : std::as_const(out))
        if (c != u'\u200C' && c != u'\u200D' && c != u'\u200E' && c != u'\u200F' && c != u'\uFE0F' && !c.isSpace())
            return out;
    return {};
}

QString ChatText::cleanLine(const QString& raw, int maxChars, const QString& fallback) {
    QString s = clean(raw, maxChars);
    s.replace(u'\n', u' ');
    s = s.simplified();
    return s.isEmpty() ? fallback : s;
}

QString ChatText::rich(const QString& text, double filmLength) {
    QString out;
    out.reserve(text.size() + 32);
    const QStringView s(text);
    bool space = false;
    for (int i = 0; i < s.size();) {
        const QChar c = s[i];
        if ((c == u'h' || c == u'H') && i + 7 < s.size()) {
            QString href;
            if (const int n = linkAt(s, i, &href)) {
                out += u"<a href=\"" + href.toHtmlEscaped() + u"\">" + s.mid(i, n).toString().toHtmlEscaped() + u"</a>";
                i += n;
                space = false;
                continue;
            }
        }
        if (isDigit(c)) {
            double seconds = 0;
            const int n = filmLength > 0 ? timeAt(s, i, &seconds) : 0;
            if (n && seconds <= filmLength) {
                out += u"<a href=\"t:" + QString::number(qint64(seconds)) + u"\">" + s.mid(i, n) + u"</a>";
                i += n;
                space = false;
                continue;
            }
            // Skip the whole number, so "1234:56" is not read from its middle.
            while (i < s.size() && isDigit(s[i]))
                out += s[i++];
            space = false;
            continue;
        }
        if (c == u' ') {
            out += space ? QStringView(u"&nbsp;") : QStringView(u" "); // HTML would fold them into one
            space = true;
        } else {
            space = false;
            if (c == u'\n') out += u"<br>";
            else if (c == u'<') out += u"&lt;";
            else if (c == u'>') out += u"&gt;";
            else if (c == u'&') out += u"&amp;";
            else if (c == u'"') out += u"&quot;";
            else out += c;
        }
        ++i;
    }
    return out;
}

bool ChatText::hasTimes(const QString& text) {
    if (!text.contains(u':'))
        return false;
    double seconds;
    for (int i = 0; i < text.size(); ++i)
        if (isDigit(text[i]) && timeAt(text, i, &seconds))
            return true;
    return false;
}

QString ChatText::unwrapped(const QString& pasted) {
    // Only pairs: a file name may begin with a quote of its own.
    static const QString open = QStringLiteral("\"'`<\u201C\u2018\u201E\u00AB\u201D\u00BB");
    static const QString close = QStringLiteral("\"'`>\u201D\u2019\u201C\u00BB\u201D\u00AB");
    QString t = pasted.trimmed();
    while (t.size() > 1) {
        const auto pair = open.indexOf(t.front());
        const bool lowQuotes = t.front() == u'\u201E' && t.back() == u'\u201D';
        if (!lowQuotes && (pair < 0 || close[pair] != t.back()))
            break;
        t = t.mid(1, t.size() - 2).trimmed();
    }
    return t;
}

QString ChatText::inviteIn(const QString& pasted) {
    if (pasted.size() > 64 * 1024)
        return {};
    static const QRegularExpression link(QStringLiteral("syncplay:[^\\s\"'`<>\u201C\u201D\u2018\u2019\u00AB\u00BB]+"),
                                         QRegularExpression::CaseInsensitiveOption);
    return link.match(pasted).captured();
}

bool ChatText::rightToLeft(const QString& text) {
    const QStringView s(text);
    for (qsizetype i = 0; i < s.size(); ++i) {
        char32_t c = s[i].unicode();
        if (s[i].isHighSurrogate() && i + 1 < s.size()) {
            c = QChar::surrogateToUcs4(s[i], s[i + 1]);
            ++i;
        }
        const auto d = QChar::direction(c);
        if (d == QChar::DirL) return false;
        if (d == QChar::DirR || d == QChar::DirAL) return true;
    }
    return false;
}

bool ChatText::bigEmoji(const QString& text) { return emojiCount(text, 3) > 0; }

bool ChatText::isEmoji(const QString& text) {
    return !text.isEmpty() && !text.front().isSpace() && !text.back().isSpace() && emojiCount(text, 1) == 1;
}
