#pragma once
#include <QString>
#include <QVector>

#include <string>
#include <vector>

#include "common/types.h"

namespace a2::ui {

QString formatSize(quint64 bytes);          // "2.4 MB"
QString formatCount(quint64 n);             // digit grouping of the user's locale
QString formatDate(Seconds32 s);            // "Today 14:05", "Yesterday 09:12", otherwise the locale's short date and time
QString formatDuration(double milliseconds);

struct Span { int start, length; };
// Where the query words occur in `text`, using the same folding as the search itself (case, Arabic letter forms).
QVector<Span> matchSpans(const QString& text, const std::vector<std::string>& foldedNeedles, const std::vector<std::string>& regexes = {}, bool caseSensitive = false);

}  // namespace a2::ui
