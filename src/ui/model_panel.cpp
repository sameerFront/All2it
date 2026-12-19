#include "ui/model_panel.h"

#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkReply>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

#include "ui/app_context.h"
#include "ui/format.h"
#include "ui/theme.h"

namespace a2::ui {
using semantic::kModelFiles;

static qint64 totalBytes() { qint64 n = 0; for (const auto& f : kModelFiles) n += static_cast<qint64>(f.bytes); return n; }

ModelPanel::ModelPanel(AppContext& ctx, QWidget* parent) : QWidget(parent), ctx_(ctx) {
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(space::s);
    text_ = new QLabel(this);
    text_->setObjectName("muted");
    text_->setWordWrap(true);
    l->addWidget(text_);
    bar_ = new QProgressBar(this);
    bar_->setRange(0, 1000);
    bar_->setTextVisible(false);
    bar_->setFixedHeight(6);
    l->addWidget(bar_);
    auto* row = new QHBoxLayout;
    row->setSpacing(space::s);
    get_ = new QPushButton(this);
    import_ = new QPushButton(tr("Use files I already have…"), this);
    remove_ = new QPushButton(tr("Remove the model"), this);
    for (auto* b : {get_, import_, remove_}) row->addWidget(b);
    row->addStretch(1);
    l->addLayout(row);
    connect(get_, &QPushButton::clicked, this, [this] { if (reply_) { problem_.clear(); reply_->abort(); } else download(); });
    connect(import_, &QPushButton::clicked, this, &ModelPanel::importFolder);
    connect(remove_, &QPushButton::clicked, this, [this] {
        if (ctx_.meaning()) ctx_.meaning()->setConfig({});  // releases the files
        for (const auto& f : kModelFiles) QFile::remove(folder() + '/' + f.name);
        refresh();
    });
    connect(&poll_, &QTimer::timeout, this, &ModelPanel::refresh);
    poll_.start(1000);
    refresh();
}
ModelPanel::~ModelPanel() {
    if (reply_) { reply_->disconnect(this); reply_->abort(); }
    if (part_) part_->remove();
}

QString ModelPanel::folder() const { return ctx_.data.file("model"); }

void ModelPanel::refresh() {
    const bool present = ctx_.meaning() && ctx_.meaning()->modelPresent();
    const auto& s = ctx_.meaningStatus();
    bar_->setVisible(reply_ != nullptr);
    get_->setVisible(!present);
    import_->setVisible(!present && !reply_);
    remove_->setVisible(present);
    get_->setText(reply_ ? tr("Stop") : tr("Download (%1)").arg(formatSize(static_cast<quint64>(totalBytes()))));
    if (reply_) text_->setText(tr("Downloading the language model: %1 of %2").arg(formatSize(static_cast<quint64>(done_)), formatSize(static_cast<quint64>(totalBytes()))));
    else if (!problem_.isEmpty()) text_->setText(problem_);
    else if (!present)
        text_->setText(tr("This needs a language model (multilingual-e5-small, MIT License), which comes from huggingface.co. The download sends nothing about you or your files beyond the request itself. Afterwards everything is computed on this computer."));
    else if (!s.error.empty()) text_->setText(QString::fromStdString(s.error));
    else text_->setText(tr("The model is installed. %1 documents are ready, %2 waiting. The vectors use %3 on disk.").arg(formatCount(s.documents), formatCount(s.pending), formatSize(s.databaseBytes)));
}

void ModelPanel::download() {
    problem_.clear();
    QDir().mkpath(folder());
    file_ = 0;
    done_ = 0;
    next();
}

void ModelPanel::next() {
    while (file_ < std::size(kModelFiles) && QFileInfo(folder() + '/' + kModelFiles[file_].name).size() == static_cast<qint64>(kModelFiles[file_].bytes)) done_ += static_cast<qint64>(kModelFiles[file_++].bytes);
    if (file_ == std::size(kModelFiles)) {
        reply_ = nullptr;
        ctx_.applySettings();  // starts the feature if it is switched on
        refresh();
        return;
    }
    const auto& f = kModelFiles[file_];
    part_ = std::make_unique<QFile>(folder() + '/' + f.name + ".part");
    if (!part_->open(QIODevice::WriteOnly)) { fail(tr("The model folder cannot be written: %1").arg(part_->errorString())); return; }
    hash_.reset();
    QNetworkRequest r{QUrl(f.url)};
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    r.setHeader(QNetworkRequest::UserAgentHeader, "All2it");
    r.setTransferTimeout(30000);
    reply_ = net_.get(r);
    connect(reply_, &QNetworkReply::readyRead, this, &ModelPanel::received);
    connect(reply_, &QNetworkReply::finished, this, &ModelPanel::finished);
    refresh();
}

void ModelPanel::received() {
    const QByteArray b = reply_->readAll();
    hash_.addData(b);
    if (part_->write(b) != b.size() || part_->size() > static_cast<qint64>(kModelFiles[file_].bytes)) { problem_ = tr("The model could not be stored: %1").arg(part_->errorString()); reply_->abort(); return; }
    done_ += b.size();
    bar_->setValue(static_cast<int>(done_ * 1000 / totalBytes()));
}

void ModelPanel::finished() {
    auto* r = reply_;
    if (r->error() == QNetworkReply::NoError && r->bytesAvailable()) received();
    reply_ = nullptr;
    r->deleteLater();
    if (r->error() != QNetworkReply::NoError) {
        fail(problem_.isEmpty() && r->error() != QNetworkReply::OperationCanceledError ? tr("The download failed: %1").arg(r->errorString()) : problem_);
        return;
    }
    const auto& f = kModelFiles[file_];
    if (part_->size() != static_cast<qint64>(f.bytes) || hash_.result().toHex() != f.sha256) { fail(tr("The downloaded file is not the expected one, so it was deleted.")); return; }
    part_->close();
    const QString target = folder() + '/' + f.name;
    QFile::remove(target);
    if (!part_->rename(target)) { fail(tr("The model could not be stored: %1").arg(part_->errorString())); return; }
    part_.reset();
    ++file_;
    next();
}

void ModelPanel::fail(const QString& why) {
    problem_ = why;
    if (part_) part_->remove();
    part_.reset();
    refresh();
}

void ModelPanel::importFolder() {
    const QString from = QFileDialog::getExistingDirectory(this, tr("Folder with model.onnx and tokenizer.json"));
    if (from.isEmpty()) return;
    QDir().mkpath(folder());
    for (const auto& f : kModelFiles) {
        QFile source(from + '/' + f.name);
        QCryptographicHash h(QCryptographicHash::Sha256);
        if (!source.open(QIODevice::ReadOnly) || !h.addData(&source) || h.result().toHex() != f.sha256) {
            problem_ = tr("%1 is missing there or is another version.").arg(f.name);
            refresh();
            return;
        }
        QFile::remove(folder() + '/' + f.name);
        if (!source.copy(folder() + '/' + f.name)) { problem_ = tr("The model could not be stored: %1").arg(source.errorString()); refresh(); return; }
    }
    problem_.clear();
    ctx_.applySettings();
    refresh();
}

}  // namespace a2::ui
