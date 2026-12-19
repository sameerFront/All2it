#include "application/bulk_rename.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#include "application/file_operations.h"

namespace a2 {

static QString expand(const QString& pattern, const QString& name, const QFileInfo& f, int number, const QString& ext) {
    static const QRegularExpression token("\\{(name|n|date|parent|ext)(?::(\\d{1,2}))?\\}");
    QString out;
    qsizetype at = 0;
    for (auto it = token.globalMatch(pattern); it.hasNext();) {
        const auto m = it.next();
        out += QStringView(pattern).mid(at, m.capturedStart() - at);
        const QString k = m.captured(1);
        if (k == "name") out += name;
        else if (k == "n") out += QString::number(number).rightJustified(qMin(m.captured(2).toInt(), 12), '0');
        else if (k == "date") out += f.lastModified().toString("yyyy-MM-dd");
        else if (k == "parent") out += QFileInfo(f.path()).fileName();
        else out += ext;
        at = m.capturedEnd();
    }
    out += QStringView(pattern).mid(at);
    return out;
}

QVector<RenameItem> planRename(const QStringList& paths, const RenameRule& rule, QString* ruleError) {
    QVector<RenameItem> plan;
    QRegularExpression re;
    if (rule.useRegex && !rule.find.isEmpty()) {
        re.setPattern(rule.find);
        re.setPatternOptions(rule.matchCase ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
        if (!re.isValid()) { if (ruleError) *ruleError = re.errorString(); return plan; }
    }
    int number = rule.start;
    for (const auto& p : paths) {
        const QFileInfo f(p);
        RenameItem item{p, f.fileName(), {}, {}};
        const bool dir = f.isDir();
        const qsizetype dot = item.oldName.lastIndexOf('.');
        const bool split = !dir && dot > 0;
        QString name = split ? item.oldName.left(dot) : item.oldName, ext = split ? item.oldName.mid(dot + 1) : QString();
        if (rule.useRegex && !rule.find.isEmpty()) name.replace(re, rule.replace);
        else if (!rule.find.isEmpty()) name.replace(rule.find, rule.replace, rule.matchCase ? Qt::CaseSensitive : Qt::CaseInsensitive);
        name = expand(rule.pattern, name, f, number, ext);
        number += rule.step;
        switch (rule.letters) {
            case RenameRule::Case::Lower: name = name.toLower(); break;
            case RenameRule::Case::Upper: name = name.toUpper(); break;
            case RenameRule::Case::Title: {
                bool start = true;
                for (QChar& c : name) { c = start ? c.toUpper() : c.toLower(); start = !c.isLetterOrNumber() && c != '\''; }
                break;
            }
            case RenameRule::Case::Keep: break;
        }
        if (!dir && !rule.extension.isEmpty()) ext = rule.extension.startsWith('.') ? rule.extension.mid(1) : rule.extension;
        item.newName = ext.isEmpty() ? name : name + '.' + ext;
        if (item.changed()) item.problem = fileNameProblem(item.newName);
        if (!f.exists() && !f.isSymLink()) item.problem = QObject::tr("The item no longer exists");
        plan.append(item);
    }
    const auto key = [](const RenameItem& i, const QString& name) { return (QFileInfo(i.path).path() + '/' + name).toLower(); };
    QHash<QString, int> targets;
    QSet<QString> leaving;
    for (const auto& i : plan) { ++targets[key(i, i.newName)]; leaving.insert(key(i, i.oldName)); }
    for (auto& i : plan) {
        if (!i.problem.isEmpty()) continue;
        if (targets[key(i, i.newName)] > 1) i.problem = QObject::tr("Several items would get this name");
        else if (i.changed() && !leaving.contains(key(i, i.newName)) && QFileInfo::exists(QFileInfo(i.path).path() + '/' + i.newName)) i.problem = QObject::tr("An item with this name already exists");
    }
    return plan;
}

RenameOutcome applyRename(const QVector<RenameItem>& plan, const std::atomic<bool>* cancel, const std::function<void(int)>& progress) {
    RenameOutcome out;
    QVector<RenameItem> todo;
    for (const auto& i : plan) {
        if (!i.problem.isEmpty()) { out.error = i.oldName + ": " + i.problem; return out; }
        if (i.changed()) todo.append(i);
    }
    // Deepest first, so renaming a folder does not invalidate the paths of selected items inside it.
    std::stable_sort(todo.begin(), todo.end(), [](const RenameItem& a, const RenameItem& b) { return a.path.count('/') + a.path.count('\\') > b.path.count('/') + b.path.count('\\'); });

    // Two steps through temporary names make swaps and chains (a->b, b->a) safe.
    const QString tag = ".a2tmp-" + QUuid::createUuid().toString(QUuid::Id128).left(12) + "-";
    struct Step { QString dir, from, to; };
    QVector<Step> done;
    const auto rename = [&](const QString& dir, const QString& from, const QString& to) {
        const QString e = renameItem(dir + '/' + from, to);
        if (e.isEmpty()) { done.append({dir, from, to}); return true; }
        out.error = from + ": " + e;
        return false;
    };
    bool ok = true;
    // An item whose present name is wanted by another one steps aside first.
    const auto key = [](const RenameItem& i, const QString& name) { return (QFileInfo(i.path).path() + '/' + name).toLower(); };
    QSet<QString> wanted;
    for (const auto& i : todo) if (key(i, i.newName) != key(i, i.oldName)) wanted.insert(key(i, i.newName));
    QVector<bool> viaTemp(todo.size());
    for (qsizetype i = 0; i < todo.size(); ++i) viaTemp[i] = wanted.contains(key(todo[i], todo[i].oldName));
    for (qsizetype depthStart = 0; depthStart < todo.size() && ok;) {
        // Items of one folder level are handled together.
        const auto depth = [&](qsizetype i) { return todo[i].path.count('/') + todo[i].path.count('\\'); };
        qsizetype depthEnd = depthStart;
        while (depthEnd < todo.size() && depth(depthEnd) == depth(depthStart)) ++depthEnd;
        for (int phase = 0; phase < 2 && ok; ++phase)
            for (qsizetype i = depthStart; i < depthEnd && ok; ++i) {
                if (cancel && *cancel) { out.cancelled = true; ok = false; break; }
                const QString dir = QFileInfo(todo[i].path).path(), temp = tag + QString::number(i);
                if (phase == 0 && viaTemp[i]) ok = rename(dir, todo[i].oldName, temp);
                if (phase == 1) {
                    ok = rename(dir, viaTemp[i] ? temp : todo[i].oldName, todo[i].newName);
                    if (ok) { ++out.renamed; if (progress) progress(out.renamed); }
                }
            }
        depthStart = depthEnd;
    }
    if (ok) { out.done = todo; return out; }
    out.rolledBack = true;
    for (auto it = done.crbegin(); it != done.crend(); ++it)
        if (!renameItem(it->dir + '/' + it->to, it->from).isEmpty()) out.rolledBack = false;
    out.renamed = 0;
    return out;
}

}  // namespace a2
