#pragma once
#include <QByteArray>
#include <QHash>
#include <QString>
#include <filesystem>
#include <QStringList>
#include <QVector>

#include "indexing/index_coordinator.h"

namespace a2 {

// Filter choices made with the filter bar. They are turned into query terms and combined with the typed text by AND.
struct FilterState {
    QString kind, extensions, size, modified, created, location, attributes;
    bool isEmpty() const { return kind.isEmpty() && extensions.isEmpty() && size.isEmpty() && modified.isEmpty() && created.isEmpty() && location.isEmpty() && attributes.isEmpty(); }
    QString toQuery() const;
    bool operator==(const FilterState&) const = default;
};

struct SavedSearch {
    QString name, text;
    FilterState filters;
    bool content = false, regex = false, caseSensitive = false, matchPath = false;
    bool operator==(const SavedSearch&) const = default;
};

struct ContentSettings {
    bool enabled = false;  // reading file contents needs an explicit opt-in
    QStringList folders;   // empty: the user's profile folders are suggested, nothing is indexed until one is chosen
    QStringList extensions;
    int maxFileMB = 20;
    int maxPages = 300;
    int timeoutSeconds = 30;
    int workers = 1;       // separate processes
    int cpuPercent = 20;
    int memoryMB = 512;
    bool ocrImages = false;
    bool meaning = false;  // search by meaning; needs the language model
};

struct Settings {
    enum class Theme { System, Light, Dark };
    Theme theme = Theme::System;
    int rowHeight = 30;
    bool showPreview = false, showSidebar = true;
    bool closeToTray = true, startWithWindows = false, startMinimized = false;
    QString hotkey = "Ctrl+Shift+Space";
    bool hotkeyEnabled = true;
    int debounceMs = 20;
    bool hideHidden = false, hideSystem = false;
    bool historyEnabled = true;
    int historyLimit = 100;
    bool confirmRecycle = true;
    bool allowPermanentDelete = false;
    bool welcomeShown = false;
    IndexingConfig indexing;
    ContentSettings content;
    QVector<SavedSearch> saved;
    QStringList favorites;
    QHash<QString, QString> shortcuts;  // action id -> key sequence, only where changed
    QByteArray windowGeometry, windowState, headerState, splitterState, quickGeometry;

    QByteArray toJson() const;
    // Unknown keys are ignored and out-of-range values replaced by defaults, so an edited or older file is always usable.
    static Settings fromJson(const QByteArray& json, bool* ok = nullptr);
};
QStringList defaultContentExtensions();

// Where the program keeps its files: "data" beside the executable when a file named "portable.txt" is there, otherwise
// %LOCALAPPDATA%\All2it, whose inherited ACL gives access to the current user only.
class DataLocation {
public:
    static DataLocation detect(const QString& overrideDir = {});
    QString dir, message;
    bool portable = false;
    QString file(const QString& name) const { return dir + '/' + name; }
    std::filesystem::path path(const QString& name) const;  // the same for the parts without Qt
};

class SettingsStore {
public:
    explicit SettingsStore(QString path) : path_(std::move(path)) {}
    Settings load();                       // falls back to the backup, then to defaults
    bool save(const Settings& s);          // atomic replace; the previous version stays as ".bak"
    bool damaged() const { return damaged_; }

private:
    QString path_;
    bool damaged_ = false;
};

// Recent searches. Local, optional, size-limited, newest first.
class SearchHistory {
public:
    explicit SearchHistory(QString path) : path_(std::move(path)) { load(); }
    void add(const QString& text, int limit);
    void remove(const QString& text);
    void clear();  // also deletes the file
    const QStringList& items() const { return items_; }
    QStringList suggestions(const QString& prefix, int max) const;

private:
    void load();
    void save();
    QString path_;
    QStringList items_;
};

}  // namespace a2
