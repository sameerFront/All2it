#include "application/export.h"

#include <QDateTime>
#include <QSaveFile>

namespace a2 {

static void csvField(std::string& out, std::string_view v) {
    // A name such as "=1+1.txt" would be run as a formula by spreadsheet programs; a leading quote mark keeps it text.
    const bool formula = !v.empty() && (v[0] == '=' || v[0] == '+' || v[0] == '-' || v[0] == '@');
    out += '"';
    if (formula) out += '\'';
    for (char c : v) { if (c == '"') out += '"'; out += c; }
    out += '"';
}

QString exportResults(const FileIndex& ix, const std::vector<EntryRef>& refs, std::uint64_t epoch, const QString& file, ExportOptions o, const std::atomic<bool>* cancel, const std::function<void(int)>& progress) {
    QSaveFile f(file);
    if (!f.open(QIODevice::WriteOnly)) return f.errorString();
    f.write("\xEF\xBB\xBF");  // lets Excel and Notepad recognise UTF-8
    if (o.format == ExportOptions::Format::Csv) f.write("Name,Path,Size,Date modified,Date created,Type\r\n");
    std::string block;
    const auto date = [](Seconds32 s) { return s ? QDateTime::fromSecsSinceEpoch(s).toString("yyyy-MM-dd HH:mm:ss").toStdString() : std::string(); };
    for (std::size_t at = 0; at < refs.size();) {
        block.clear();
        {
            const auto l = ix.read();
            if (ix.epoch() != epoch) return QObject::tr("The index was reorganised during the export. Please try again.");
            for (const std::size_t end = std::min(refs.size(), at + 2000); at < end; ++at) {
                const EntryRef e = refs[at];
                if (!ix.alive(e)) continue;
                if (o.format == ExportOptions::Format::Txt) { block += ix.path(e); block += "\r\n"; continue; }
                csvField(block, ix.name(e)); block += ',';
                csvField(block, ix.path(e)); block += ',';
                if (!ix.isDirectory(e)) block += std::to_string(ix.size(e));
                block += ','; block += date(ix.modified(e)); block += ','; block += date(ix.created(e)); block += ',';
                block += ix.isDirectory(e) ? std::string("folder") : std::string(ix.extensionText(ix.extension(e)));
                block += "\r\n";
            }
        }
        if (f.write(block.data(), static_cast<qint64>(block.size())) != static_cast<qint64>(block.size())) return f.errorString();
        if (cancel && *cancel) { f.cancelWriting(); return QObject::tr("Export cancelled"); }
        if (progress) progress(static_cast<int>(at * 100 / refs.size()));
    }
    return f.commit() ? QString() : f.errorString();
}

}  // namespace a2
