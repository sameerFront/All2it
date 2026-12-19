#include "platform/posix/properties_dialog.h"

#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLocale>

#include "platform/shell.h"

namespace a2::posix {

void showProperties(const QStringList& paths, QWidget* owner) {
    auto* d = new QDialog(owner);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(QObject::tr("Properties"));
    auto* form = new QFormLayout(d);
    const QLocale locale;
    const auto line = [&](const QString& name, const QString& value) {
        auto* l = new QLabel(value, d);
        l->setTextFormat(Qt::PlainText);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        l->setWordWrap(true);
        form->addRow(name, l);
    };
    if (paths.size() == 1) {
        const QFileInfo i(paths[0]);
        line(QObject::tr("Name"), i.fileName());
        line(QObject::tr("Folder"), i.path());
        line(QObject::tr("Type"), shell::typeName(i.suffix(), i.isDir()));
        if (i.isSymLink()) line(QObject::tr("Link to"), i.symLinkTarget());
        if (!i.isDir()) line(QObject::tr("Size"), QObject::tr("%1 (%2 bytes)").arg(locale.formattedDataSize(i.size()), locale.toString(i.size())));
        if (i.birthTime().isValid()) line(QObject::tr("Created"), locale.toString(i.birthTime(), QLocale::ShortFormat));
        line(QObject::tr("Modified"), locale.toString(i.lastModified(), QLocale::ShortFormat));
        line(QObject::tr("Owner"), i.owner() + " / " + i.group());
        QString mode;
        const char* letters = "rwxrwxrwx";
        static constexpr QFile::Permission bits[] = {QFile::ReadOwner, QFile::WriteOwner, QFile::ExeOwner, QFile::ReadGroup, QFile::WriteGroup, QFile::ExeGroup, QFile::ReadOther, QFile::WriteOther, QFile::ExeOther};
        for (int b = 0; b < 9; ++b) mode += i.permissions() & bits[b] ? QLatin1Char(letters[b]) : QLatin1Char('-');
        line(QObject::tr("Permissions"), mode);
    } else {
        qint64 bytes = 0;
        int folders = 0;
        for (const auto& p : paths) { const QFileInfo i(p); if (i.isDir()) ++folders; else bytes += i.size(); }
        line(QObject::tr("Items"), QObject::tr("%1 files, %2 folders").arg(paths.size() - folders).arg(folders));
        line(QObject::tr("Size of the files"), locale.formattedDataSize(bytes));
    }
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close, d);
    QObject::connect(close, &QDialogButtonBox::rejected, d, &QDialog::close);
    form->addRow(close);
    d->setMinimumWidth(420);
    d->show();
}

}  // namespace a2::posix
