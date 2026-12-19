#pragma once
#include <QDateTime>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>

namespace a2 {

struct RenameRule {
    QString find, replace;       // applied to the name without extension
    bool useRegex = false, matchCase = false;
    QString pattern = "{name}";  // {name} {n} {n:3} {date} {parent} {ext}
    int start = 1, step = 1;
    enum class Case { Keep, Lower, Upper, Title } letters = Case::Keep;
    QString extension;           // replaces the extension when not empty
};
struct RenameItem {
    QString path, oldName, newName;
    QString problem;             // not empty: this item blocks the whole operation
    bool changed() const { return oldName != newName; }
};

// Computes every new name and detects invalid names, duplicates inside the batch and existing files that would be hit.
// Renaming a to b while b is renamed too is fine and not reported.
QVector<RenameItem> planRename(const QStringList& paths, const RenameRule& rule, QString* ruleError = nullptr);

struct RenameOutcome { int renamed = 0; QString error; bool cancelled = false, rolledBack = false; QVector<RenameItem> done; };
// All or nothing: on an error or cancellation, items already renamed get their old names back.
RenameOutcome applyRename(const QVector<RenameItem>& plan, const std::atomic<bool>* cancel = nullptr, const std::function<void(int)>& progress = {});

}  // namespace a2
