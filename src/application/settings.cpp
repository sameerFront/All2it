#include "application/settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryFile>

namespace a2 {
namespace {
QString quoted(QString v) {
    v.remove('"');
    return v.contains(' ') || v.contains('(') || v.contains(')') || v.contains('|') ? '"' + v + '"' : v;
}
QJsonArray array(const QStringList& l) { return QJsonArray::fromStringList(l); }
QJsonArray array(const std::vector<std::string>& l) { QJsonArray a; for (const auto& s : l) a.append(QString::fromStdString(s)); return a; }
QStringList strings(const QJsonValue& v, int max = 1000) {
    QStringList r;
    for (const auto& x : v.toArray()) if (x.isString() && r.size() < max) r.append(x.toString());
    return r;
}
std::vector<std::string> stdStrings(const QJsonValue& v) { std::vector<std::string> r; for (const auto& s : strings(v)) r.push_back(s.toStdString()); return r; }
QString b64(const QByteArray& b) { return QString::fromLatin1(b.toBase64()); }
QByteArray unb64(const QJsonValue& v) { return QByteArray::fromBase64(v.toString().toLatin1()); }

QJsonObject filtersToJson(const FilterState& f) {
    return {{"kind", f.kind}, {"extensions", f.extensions}, {"size", f.size}, {"modified", f.modified}, {"created", f.created}, {"location", f.location}, {"attributes", f.attributes}};
}
FilterState filtersFromJson(const QJsonObject& o) {
    return {o["kind"].toString(), o["extensions"].toString(), o["size"].toString(), o["modified"].toString(), o["created"].toString(), o["location"].toString(), o["attributes"].toString()};
}
}  // namespace

QString FilterState::toQuery() const {
    QStringList q;
    if (!kind.isEmpty()) q << "kind:" + quoted(kind);
    if (!extensions.isEmpty()) q << "ext:" + quoted(QString(extensions).remove(' '));
    if (!size.isEmpty()) q << "size:" + quoted(size);
    if (!modified.isEmpty()) q << "modified:" + quoted(modified);
    if (!created.isEmpty()) q << "created:" + quoted(created);
    if (!location.isEmpty()) q << "in:" + quoted(location);
    for (const auto& a : attributes.split(' ', Qt::SkipEmptyParts)) q << (a.startsWith('!') ? "!is:" + a.mid(1) : "is:" + a);
    return q.join(' ');
}

QStringList defaultContentExtensions() {
    return {"txt", "log", "csv", "json", "xml", "md", "pdf", "docx", "xlsx", "pptx", "c", "cc", "cpp", "h", "hpp", "cs", "java", "kt", "py", "js", "jsx", "ts", "tsx", "go", "rs", "rb", "php", "swift",
            "sql", "sh", "ps1", "bat", "cmd", "html", "htm", "css", "scss", "yaml", "yml", "toml", "ini", "cfg", "conf", "lua", "r", "dart", "vue", "xaml", "cmake", "tex", "rst"};
}

QByteArray Settings::toJson() const {
    QJsonArray savedArray;
    for (const auto& s : saved)
        savedArray.append(QJsonObject{{"name", s.name}, {"text", s.text}, {"filters", filtersToJson(s.filters)}, {"content", s.content}, {"regex", s.regex}, {"case", s.caseSensitive}, {"path", s.matchPath}});
    QJsonObject keys;
    for (auto it = shortcuts.begin(); it != shortcuts.end(); ++it) keys[it.key()] = it.value();
    const QJsonObject root{
        {"version", 1},
        {"theme", theme == Theme::Light ? "light" : theme == Theme::Dark ? "dark" : "system"},
        {"rowHeight", rowHeight}, {"showPreview", showPreview}, {"showSidebar", showSidebar},
        {"closeToTray", closeToTray}, {"startWithWindows", startWithWindows}, {"startMinimized", startMinimized},
        {"hotkey", hotkey}, {"hotkeyEnabled", hotkeyEnabled}, {"debounceMs", debounceMs},
        {"hideHidden", hideHidden}, {"hideSystem", hideSystem},
        {"historyEnabled", historyEnabled}, {"historyLimit", historyLimit},
        {"confirmRecycle", confirmRecycle}, {"allowPermanentDelete", allowPermanentDelete}, {"welcomeShown", welcomeShown},
        {"indexing", QJsonObject{{"fixedDrives", indexing.indexFixedDrives}, {"removableDrives", indexing.indexRemovableDrives}, {"disabledVolumes", array(indexing.disabledVolumes)},
                                 {"extraFolders", array(indexing.extraFolders)}, {"excludedFolders", array(indexing.exclusions.folders)}, {"excludedExtensions", array(indexing.exclusions.extensions)},
                                 {"excludedNames", array(indexing.exclusions.namePatterns)}, {"skipHidden", indexing.exclusions.skipHidden}, {"skipSystem", indexing.exclusions.skipSystem}}},
        {"content", QJsonObject{{"enabled", content.enabled}, {"folders", array(content.folders)}, {"extensions", array(content.extensions)}, {"maxFileMB", content.maxFileMB}, {"maxPages", content.maxPages},
                                {"timeoutSeconds", content.timeoutSeconds}, {"workers", content.workers}, {"cpuPercent", content.cpuPercent}, {"memoryMB", content.memoryMB}, {"ocrImages", content.ocrImages}, {"meaning", content.meaning}}},
        {"savedSearches", savedArray}, {"favorites", array(favorites)}, {"shortcuts", keys},
        {"layout", QJsonObject{{"geometry", b64(windowGeometry)}, {"state", b64(windowState)}, {"header", b64(headerState)}, {"splitter", b64(splitterState)}, {"quick", b64(quickGeometry)}}}};
    return QJsonDocument(root).toJson();
}

Settings Settings::fromJson(const QByteArray& json, bool* ok) {
    Settings s;
    s.content.extensions = defaultContentExtensions();
    QJsonParseError e;
    const QJsonDocument d = QJsonDocument::fromJson(json, &e);
    if (ok) *ok = e.error == QJsonParseError::NoError && d.isObject();
    if (!d.isObject()) return s;
    const QJsonObject o = d.object();
    const auto flag = [](const QJsonObject& x, const char* k, bool& v) { if (x[QLatin1String(k)].isBool()) v = x[QLatin1String(k)].toBool(); };
    const auto number = [](const QJsonObject& x, const char* k, int& v, int lo, int hi) { if (x[QLatin1String(k)].isDouble()) v = qBound(lo, x[QLatin1String(k)].toInt(v), hi); };
    s.theme = o["theme"] == "light" ? Theme::Light : o["theme"] == "dark" ? Theme::Dark : Theme::System;
    number(o, "rowHeight", s.rowHeight, 22, 48);
    flag(o, "showPreview", s.showPreview); flag(o, "showSidebar", s.showSidebar); flag(o, "closeToTray", s.closeToTray);
    flag(o, "startWithWindows", s.startWithWindows); flag(o, "startMinimized", s.startMinimized); flag(o, "hotkeyEnabled", s.hotkeyEnabled);
    if (o["hotkey"].isString()) s.hotkey = o["hotkey"].toString();
    number(o, "debounceMs", s.debounceMs, 0, 1000);
    flag(o, "hideHidden", s.hideHidden); flag(o, "hideSystem", s.hideSystem); flag(o, "historyEnabled", s.historyEnabled);
    number(o, "historyLimit", s.historyLimit, 10, 1000);
    flag(o, "confirmRecycle", s.confirmRecycle); flag(o, "allowPermanentDelete", s.allowPermanentDelete); flag(o, "welcomeShown", s.welcomeShown);

    const QJsonObject ix = o["indexing"].toObject();
    flag(ix, "fixedDrives", s.indexing.indexFixedDrives); flag(ix, "removableDrives", s.indexing.indexRemovableDrives);
    s.indexing.disabledVolumes = stdStrings(ix["disabledVolumes"]);
    s.indexing.extraFolders = stdStrings(ix["extraFolders"]);
    s.indexing.exclusions.folders = stdStrings(ix["excludedFolders"]);
    s.indexing.exclusions.extensions = stdStrings(ix["excludedExtensions"]);
    s.indexing.exclusions.namePatterns = stdStrings(ix["excludedNames"]);
    flag(ix, "skipHidden", s.indexing.exclusions.skipHidden); flag(ix, "skipSystem", s.indexing.exclusions.skipSystem);

    const QJsonObject c = o["content"].toObject();
    flag(c, "enabled", s.content.enabled); flag(c, "ocrImages", s.content.ocrImages); flag(c, "meaning", s.content.meaning);
    s.content.folders = strings(c["folders"]);
    if (c["extensions"].isArray()) s.content.extensions = strings(c["extensions"]);
    number(c, "maxFileMB", s.content.maxFileMB, 1, 1024); number(c, "maxPages", s.content.maxPages, 1, 10000); number(c, "timeoutSeconds", s.content.timeoutSeconds, 5, 600);
    number(c, "workers", s.content.workers, 1, 8); number(c, "cpuPercent", s.content.cpuPercent, 5, 100); number(c, "memoryMB", s.content.memoryMB, 128, 4096);

    for (const auto& v : o["savedSearches"].toArray()) {
        const QJsonObject x = v.toObject();
        if (x["name"].toString().isEmpty() || s.saved.size() >= 500) continue;
        s.saved.append({x["name"].toString(), x["text"].toString(), filtersFromJson(x["filters"].toObject()), x["content"].toBool(), x["regex"].toBool(), x["case"].toBool(), x["path"].toBool()});
    }
    s.favorites = strings(o["favorites"]);
    const QJsonObject keys = o["shortcuts"].toObject();
    for (auto it = keys.begin(); it != keys.end(); ++it) s.shortcuts[it.key()] = it.value().toString();
    const QJsonObject l = o["layout"].toObject();
    s.windowGeometry = unb64(l["geometry"]); s.windowState = unb64(l["state"]); s.headerState = unb64(l["header"]); s.splitterState = unb64(l["splitter"]); s.quickGeometry = unb64(l["quick"]);
    return s;
}

std::filesystem::path DataLocation::path(const QString& name) const {
#ifdef _WIN32
    return file(name).toStdWString();
#else
    return QFile::encodeName(file(name)).toStdString();  // the wide form depends on the locale in some C++ libraries
#endif
}

DataLocation DataLocation::detect(const QString& overrideDir) {
    DataLocation l;
    const auto writable = [](const QString& dir) {
        QDir().mkpath(dir);
        QTemporaryFile probe(dir + "/probeXXXXXX");
        return probe.open();
    };
#ifdef _WIN32
    const QString normal = QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) + "/All2it";
#else
    const QString normal = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/all2it";  // ~/.local/share or ~/Library/Application Support
#endif
    if (!overrideDir.isEmpty()) {
        l.dir = QDir(overrideDir).absolutePath();
        QDir().mkpath(l.dir);
        return l;
    }
    const QString app = QCoreApplication::applicationDirPath();
    if (QFile::exists(app + "/portable.txt")) {
        if (writable(app + "/data")) { l.dir = app + "/data"; l.portable = true; return l; }
        l.message = QCoreApplication::translate("a2", "Portable mode needs a writable program folder. Settings are kept in your user profile instead.");
    }
    l.dir = normal;
    QDir().mkpath(l.dir);
    return l;
}

Settings SettingsStore::load() {
    for (const QString& p : {path_, path_ + ".bak"}) {
        QFile f(p);
        if (!f.open(QIODevice::ReadOnly)) continue;
        bool ok = false;
        const Settings s = Settings::fromJson(f.read(16 << 20), &ok);
        if (ok) return s;
        damaged_ = true;
    }
    return Settings::fromJson("{}");
}

bool SettingsStore::save(const Settings& s) {
    const QByteArray json = s.toJson();
    QFile old(path_);
    if (old.open(QIODevice::ReadOnly)) {
        const QByteArray before = old.readAll();
        if (before == json) return true;
        bool ok = false;
        Settings::fromJson(before, &ok);
        if (ok) { QSaveFile b(path_ + ".bak"); if (b.open(QIODevice::WriteOnly)) { b.write(before); b.commit(); } }
    }
    old.close();
    QSaveFile f(path_);
    return f.open(QIODevice::WriteOnly) && f.write(json) == json.size() && f.commit();
}

void SearchHistory::load() {
    QFile f(path_);
    if (f.open(QIODevice::ReadOnly)) items_ = strings(QJsonDocument::fromJson(f.read(4 << 20)).object()["searches"]);
}
void SearchHistory::save() {
    QSaveFile f(path_);
    if (!f.open(QIODevice::WriteOnly)) return;
    f.write(QJsonDocument(QJsonObject{{"searches", array(items_)}}).toJson());
    f.commit();
}
void SearchHistory::add(const QString& text, int limit) {
    const QString t = text.trimmed();
    if (t.size() < 2 || t.size() > 1000 || (!items_.isEmpty() && items_.first() == t)) return;
    items_.removeAll(t);
    items_.prepend(t);
    while (items_.size() > limit) items_.removeLast();
    save();
}
void SearchHistory::remove(const QString& text) { if (items_.removeAll(text)) save(); }
void SearchHistory::clear() { items_.clear(); QFile::remove(path_); }
QStringList SearchHistory::suggestions(const QString& prefix, int max) const {
    QStringList r;
    for (const auto& i : items_) if (r.size() < max && i != prefix && i.startsWith(prefix, Qt::CaseInsensitive)) r << i;
    return r;
}

}  // namespace a2
