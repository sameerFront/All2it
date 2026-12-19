#include "ui/preview_panel.h"

#include <QHBoxLayout>
#include <QSet>
#include <QTextBlock>
#include <QVBoxLayout>

#include "platform/system.h"
#include "common/path.h"
#include "common/unicode.h"
#include "content/worker_process.h"
#include "core/kinds.h"
#include "ui/format.h"
#include "ui/theme.h"

namespace a2::ui {

PreviewLoader::Kind PreviewLoader::kindFor(const QString& ext) {
    static const QSet<QString> pictures{"jpg", "jpeg", "jfif", "png", "gif", "bmp", "tif", "tiff", "ico", "webp", "heic", "heif", "avif", "jxr", "wdp", "dds", "pdf"};
    static const QSet<QString> text{"txt", "log", "csv", "md", "tex", "docx", "xlsx", "pptx", "json", "xml", "yaml", "yml", "toml", "ini", "cfg", "conf", "reg", "env", "rst", "srt", "vtt", "gitignore", "editorconfig", "props", "targets", "csproj", "vcxproj", "sln", "svg"};
    if (pictures.contains(ext)) return Kind::Picture;
    if (text.contains(ext) || kindOfExtension(ext.toStdString()) == a2::Kind::Code) return Kind::Text;
    return Kind::None;
}

PreviewLoader::PreviewLoader(QObject* parent) : QObject(parent), thread_([this] { loop(); }) {}
PreviewLoader::~PreviewLoader() {
    { std::lock_guard l(m_); stop_ = true; abort_ = true; }
    cv_.notify_all();
    thread_.join();
}
quint64 PreviewLoader::load(Request r) {
    quint64 t;
    { std::lock_guard l(m_); t = r.ticket = ++ticket_; next_ = std::make_unique<Request>(std::move(r)); abort_ = true; }
    cv_.notify_all();
    return t;
}
void PreviewLoader::cancel() { std::lock_guard l(m_); next_.reset(); abort_ = true; }

void PreviewLoader::loop() {
    sys::setThreadName("a2 preview");
    std::unique_ptr<WorkerProcess> worker;
    for (;;) {
        std::unique_ptr<Request> r;
        {
            std::unique_lock l(m_);
            if (!cv_.wait_for(l, std::chrono::seconds(30), [&] { return stop_ || next_; })) { l.unlock(); worker.reset(); continue; }  // idle: release the worker's memory
            if (stop_) return;
            r = std::move(next_);
            abort_ = false;
        }
        if (!worker) worker = std::make_unique<WorkerProcess>(WorkerProcess::Limits{100, 1024, false});
        worker::Request q;
        q.task = r->kind == Kind::Picture ? worker::Task::RenderImage : worker::Task::ExtractText;
        q.maxTextBytes = 512 << 10;
        q.maxPages = 20;
        q.width = static_cast<std::uint32_t>(r->box.width());
        q.height = static_cast<std::uint32_t>(r->box.height());
        q.page = static_cast<std::uint32_t>(r->page);
        auto a = worker->call(q, r->path.toStdString(), std::chrono::seconds(15), &abort_);
        if (abort_) continue;
        Preview p;
        p.ticket = r->ticket;
        p.kind = r->kind;
        p.pages = static_cast<int>(a.head.pages);
        p.truncated = a.head.truncated != 0;
        using S = worker::Status;
        switch (a.head.status) {
            case S::Ok:
                if (r->kind == Kind::Text) p.text = QString::fromStdString(a.payload);
                else if (a.payload.size() == std::size_t{a.head.width} * a.head.height * 4)
                    p.image = QImage(reinterpret_cast<const uchar*>(a.payload.data()), static_cast<int>(a.head.width), static_cast<int>(a.head.height), static_cast<int>(a.head.width) * 4, QImage::Format_ARGB32_Premultiplied).copy();
                break;
            case S::Unsupported: p.message = tr("No preview for this file"); break;
            case S::Protected: p.message = tr("This file is password-protected"); break;
            case S::Locked: p.message = tr("The file is in use by another program"); break;
            case S::TooLarge: p.message = tr("This file is too large to preview"); break;
            case S::TimedOut: p.message = tr("The preview took too long and was stopped"); break;
            case S::Unreadable: case S::Crashed: p.message = tr("This file could not be read. It may be damaged, or you may not have permission."); break;
        }
        QMetaObject::invokeMethod(this, [this, p] { Q_EMIT ready(p); }, Qt::QueuedConnection);
    }
}

PreviewPanel::PreviewPanel(AppContext& ctx, QWidget* parent) : QWidget(parent), ctx_(ctx) {
    setMinimumWidth(240);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(space::l, space::m, space::l, space::m);
    l->setSpacing(space::s);
    title_ = new QLabel(this);
    title_->setFont(Theme::instance().font(15, 600));
    title_->setWordWrap(true);
    title_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    subtitle_ = new QLabel(this);
    subtitle_->setObjectName("muted");
    l->addWidget(title_);
    l->addWidget(subtitle_);

    stack_ = new QStackedWidget(this);
    message_ = new QLabel(this);
    message_->setObjectName("muted");
    message_->setAlignment(Qt::AlignCenter);
    message_->setWordWrap(true);
    image_ = new QLabel(this);
    image_->setAlignment(Qt::AlignCenter);
    image_->setMinimumSize(1, 1);
    text_ = new QPlainTextEdit(this);
    text_->setReadOnly(true);
    text_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    text_->setAccessibleName(tr("Text preview"));
    text_->setFont(QFont("Cascadia Mono, Consolas", 9));
    stack_->addWidget(message_);
    stack_->addWidget(image_);
    stack_->addWidget(text_);
    l->addWidget(stack_, 1);

    pager_ = new QWidget(this);
    auto* pl = new QHBoxLayout(pager_);
    pl->setContentsMargins(0, 0, 0, 0);
    auto* back = new QPushButton(tr("Previous"), pager_);
    auto* next = new QPushButton(tr("Next"), pager_);
    pageLabel_ = new QLabel(pager_);
    pageLabel_->setAlignment(Qt::AlignCenter);
    pl->addWidget(back);
    pl->addWidget(pageLabel_, 1);
    pl->addWidget(next);
    connect(back, &QPushButton::clicked, this, [this] { if (page_ > 0) { --page_; start(); } });
    connect(next, &QPushButton::clicked, this, [this] { if (page_ + 1 < pages_) { ++page_; start(); } });
    pager_->hide();
    l->addWidget(pager_);
    note_ = new QLabel(this);
    note_->setObjectName("muted");
    note_->setWordWrap(true);
    l->addWidget(note_);
    facts_ = new QLabel(this);
    facts_->setTextFormat(Qt::RichText);
    facts_->setWordWrap(true);
    facts_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->addWidget(facts_);
    actions_ = new QWidget(this);
    auto* al = new QHBoxLayout(actions_);
    al->setContentsMargins(0, 0, 0, 0);
    auto* open = new QPushButton(tr("Open"), actions_);
    Theme::mark(open, "primary");
    auto* folder = new QPushButton(tr("Show in folder"), actions_);
    auto* copy = new QPushButton(tr("Copy path"), actions_);
    al->addWidget(open);
    al->addWidget(folder);
    al->addWidget(copy);
    al->addStretch(1);
    connect(open, &QPushButton::clicked, this, &PreviewPanel::openRequested);
    connect(folder, &QPushButton::clicked, this, &PreviewPanel::openFolderRequested);
    connect(copy, &QPushButton::clicked, this, &PreviewPanel::copyPathRequested);
    l->addWidget(actions_);

    delay_.setSingleShot(true);
    connect(&delay_, &QTimer::timeout, this, &PreviewPanel::start);
    connect(&loader_, &PreviewLoader::ready, this, &PreviewPanel::display);
    show(nullptr, {});
}

void PreviewPanel::show(const Row* r, const ResponsePtr& response) {
    const bool same = r && has_ && r->path() == row_.path() && r->modified == row_.modified && r->size == row_.size && response_ && response && response_->request.text == response->request.text;
    response_ = response;
    if (same) return;
    loader_.cancel();
    waiting_ = 0;
    page_ = pages_ = 0;
    picture_ = {};
    pager_->hide();
    note_->hide();
    has_ = r != nullptr;
    actions_->setVisible(has_);
    facts_->setVisible(has_);
    stack_->setCurrentWidget(message_);
    if (!r) {
        title_->setText(tr("Nothing selected"));
        subtitle_->clear();
        message_->setText(tr("Select a result to see a preview."));
        return;
    }
    row_ = *r;
    title_->setText(row_.name);
    subtitle_->setText(row_.isFolder() ? row_.typeName : row_.typeName + "  ·  " + formatSize(row_.size));
    const auto line = [](const QString& k, const QString& v) { return v.isEmpty() ? QString() : QStringLiteral("<tr><td style='padding:2px 12px 2px 0; color:%1'>%2</td><td style='padding:2px 0'>%3</td></tr>").arg(Theme::t().muted.name(), k, v.toHtmlEscaped()); };
    facts_->setText("<table>" + line(tr("Folder"), QString(row_.folder).replace(QLatin1Char(kSep), QString(QLatin1Char(kSep)) + QChar(0x200B))) + line(tr("Modified"), formatDate(row_.modified)) + line(tr("Created"), formatDate(row_.created)) + "</table>");
    message_->setText(row_.isFolder() ? tr("Folder") : row_.offline ? tr("This drive is not connected, so the file cannot be shown.") : QString());
    if (!row_.isFolder() && !row_.offline) delay_.start(120);  // moving quickly through results starts nothing
}

void PreviewPanel::showSelection(int count, quint64 bytes) {
    show(nullptr, {});
    title_->setText(tr("%1 items selected").arg(formatCount(static_cast<quint64>(count))));
    message_->setText(bytes ? tr("%1 in total").arg(formatSize(bytes)) : QString());
}

void PreviewPanel::start() {
    if (!has_ || !isVisible()) return;
    // Files that live only in the cloud would be downloaded by reading them.
    if (row_.attributes & attr::Offline) { message_->setText(tr("This file is stored online only. Open it to download it.")); return; }
    PreviewLoader::Request r;
    r.kind = PreviewLoader::kindFor(row_.extension);
    if (r.kind == PreviewLoader::Kind::None) { message_->setText(tr("No preview for this type of file")); return; }
    r.path = row_.path();
    r.page = page_;
    r.box = (QSizeF(qMax(200, stack_->width()), qMax(200, stack_->height())) * devicePixelRatioF()).toSize();
    if (pages_ == 0) message_->setText(tr("Loading preview…"));
    waiting_ = loader_.load(std::move(r));
}

void PreviewPanel::display(const PreviewLoader::Preview& p) {
    if (p.ticket != waiting_) return;
    note_->setVisible(p.truncated);
    if (p.truncated) note_->setText(tr("Only the beginning of this file is shown."));
    if (!p.message.isEmpty()) { message_->setText(p.message); stack_->setCurrentWidget(message_); pager_->hide(); return; }
    if (p.kind == PreviewLoader::Kind::Picture) {
        picture_ = p.image;
        pages_ = p.pages;
        pager_->setVisible(pages_ > 1);
        pageLabel_->setText(tr("Page %1 of %2").arg(page_ + 1).arg(pages_));
        showPicture();
        stack_->setCurrentWidget(image_);
        return;
    }
    QString t = p.text;
    for (int n = 2; t.contains('\f') && n < 1000; ++n) t.replace(t.indexOf('\f'), 1, tr("\n\n· Page %1 ·\n\n").arg(n));
    text_->setPlainText(t);
    QList<QTextEdit::ExtraSelection> marks;
    if (response_ && response_->query->usesContent()) {
        std::vector<std::string> needles;
        for (const auto& term : response_->query->contentTerms)
            for (const auto& w : QString::fromStdString(foldText(term)).split(' ', Qt::SkipEmptyParts)) needles.push_back(w.toStdString());
        for (QTextBlock b = text_->document()->begin(); b.isValid() && marks.size() < 2000; b = b.next())
            for (const Span& s : matchSpans(b.text(), needles)) {
                QTextEdit::ExtraSelection x;
                x.format.setBackground(Theme::t().match);
                x.cursor = QTextCursor(b);
                x.cursor.setPosition(b.position() + s.start);
                x.cursor.setPosition(b.position() + s.start + s.length, QTextCursor::KeepAnchor);
                marks << x;
            }
    }
    text_->setExtraSelections(marks);
    if (!marks.isEmpty()) {
        QTextCursor c = marks.first().cursor;
        c.setPosition(c.selectionStart());
        text_->setTextCursor(c);
        text_->centerCursor();
    }
    if (t.trimmed().isEmpty()) { message_->setText(tr("This file contains no text")); stack_->setCurrentWidget(message_); return; }
    stack_->setCurrentWidget(text_);
}

void PreviewPanel::showPicture() {
    if (picture_.isNull()) return;
    const qreal dpr = devicePixelRatioF();
    QPixmap pm = QPixmap::fromImage(picture_);
    const QSize box = (QSizeF(stack_->size()) * dpr).toSize();
    if (pm.width() > box.width() || pm.height() > box.height()) pm = pm.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    pm.setDevicePixelRatio(dpr);
    image_->setPixmap(pm);
}
void PreviewPanel::resizeEvent(QResizeEvent* e) { QWidget::resizeEvent(e); showPicture(); }

}  // namespace a2::ui
