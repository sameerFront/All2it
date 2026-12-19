#include "ui/format.h"

#include <QDateTime>
#include <QLocale>

#include <algorithm>

#include "common/unicode.h"
#include "core/regex.h"

namespace a2::ui {

QString formatSize(quint64 b) {
    if (b < 1024) return b == 1 ? QObject::tr("1 byte") : QObject::tr("%1 bytes").arg(b);
    double v = static_cast<double>(b);
    int unit = -1;
    do { v /= 1024; ++unit; } while (v >= 1023.5 && unit < 4);
    const QString n = QLocale().toString(v, 'f', v < 9.95 ? 1 : v < 100 && unit > 0 ? 1 : 0);
    static const char* const units[] = {"KB", "MB", "GB", "TB", "PB"};
    return n + ' ' + QLatin1String(units[unit]);
}
QString formatCount(quint64 n) { return QLocale().toString(n); }

QString formatDate(Seconds32 s) {
    if (s == 0) return {};
    const QDateTime d = QDateTime::fromSecsSinceEpoch(s);
    const QDate today = QDate::currentDate();
    const QString time = QLocale().toString(d.time(), QLocale::ShortFormat);
    if (d.date() == today) return QObject::tr("Today %1").arg(time);
    if (d.date() == today.addDays(-1)) return QObject::tr("Yesterday %1").arg(time);
    return QLocale().toString(d.date(), QLocale::ShortFormat) + ' ' + time;
}
QString formatDuration(double ms) { return ms < 1 ? QObject::tr("under 1 ms") : ms < 1000 ? QObject::tr("%1 ms").arg(qRound(ms)) : QObject::tr("%1 s").arg(ms / 1000, 0, 'f', 1); }

QVector<Span> matchSpans(const QString& text, const std::vector<std::string>& needles, const std::vector<std::string>& regexes, bool caseSensitive) {
    QVector<Span> out;
    if (text.isEmpty()) return out;
    // Fold character by character and remember where each folded unit came from.
    QString folded;
    std::vector<int> origin;
    bool ascii = true;
    for (QChar c : text) if (c.unicode() >= 0x80) { ascii = false; break; }
    if (ascii) {
        folded = text.toLower();
    } else {
        for (int i = 0; i < text.size(); ++i) {
            const int n = text[i].isHighSurrogate() && i + 1 < text.size() ? 2 : 1;
            const QString one = text.mid(i, n);
            const QString f = one[0].unicode() < 0x80 ? one.toLower() : QString::fromStdString(foldText(one.toStdString()));
            // foldText keeps a lone mark so that a name is never empty; inside a word marks are dropped by the index.
            const ushort u = one[0].unicode();
            if (!(u == 0x640 || (u >= 0x64B && u <= 0x652))) { folded += f; origin.insert(origin.end(), static_cast<std::size_t>(f.size()), i); }
            i += n - 1;
        }
        origin.push_back(static_cast<int>(text.size()));
    }
    for (const auto& n : needles) {
        const QString q = QString::fromStdString(n);
        if (q.isEmpty()) continue;
        for (qsizetype at = 0; (at = folded.indexOf(q, at)) >= 0; at += q.size()) {
            const int a = ascii ? static_cast<int>(at) : origin[static_cast<std::size_t>(at)];
            const int b = ascii ? static_cast<int>(at + q.size()) : origin[static_cast<std::size_t>(at + q.size())];
            out.append({a, b - a});
        }
    }
    for (const auto& r : regexes) {
        const auto re = Regex::compile(r, caseSensitive, nullptr);
        if (!re) continue;
        const std::string utf8 = text.toStdString();
        Regex::Matcher m(*re);
        for (std::size_t at = 0; const auto f = m.find(utf8, at);) {
            const int a = static_cast<int>(QString::fromUtf8(utf8.data(), static_cast<qsizetype>(f->first)).size());
            out.append({a, static_cast<int>(QString::fromUtf8(utf8.data() + f->first, static_cast<qsizetype>(f->second)).size())});
            at = f->first + f->second;
            if (out.size() > 100) break;
        }
    }
    std::sort(out.begin(), out.end(), [](const Span& a, const Span& b) { return a.start < b.start; });
    QVector<Span> merged;
    for (const Span& s : out) {
        if (!merged.isEmpty() && s.start <= merged.last().start + merged.last().length) merged.last().length = std::max(merged.last().length, s.start + s.length - merged.last().start);
        else merged.append(s);
    }
    return merged;
}

}  // namespace a2::ui
