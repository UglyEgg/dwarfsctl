// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "imagebrowserwidget.h"
#include "identityprobe.h"
#include <sys/inotify.h>
#include <poll.h>
#include <unistd.h>
#include "dwarfsctljob.h"
#include "backendquery.h"
#include "photopreview.h"
#include <QMenu>
#include <QApplication>
#include <QComboBox>
#include <QMimeData>
#include <QUrl>
#include <limits>
#include <KLocalizedString>
#include <QAction>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QSet>
#include <QShortcut>
#include <utility>
#include <QSortFilterProxyModel>
#include <QAbstractTableModel>
#include <QIcon>
#include <QVector>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>
#include <cmath>
#include <sys/stat.h>

namespace {
constexpr int PathRole = Qt::UserRole + 1;
constexpr int TypeRole = Qt::UserRole + 2;
constexpr int SizeRole = Qt::UserRole + 3;
// A remote filesystem may change without delivering a local watch event.
// Validate the exact selection asynchronously before exporting any URLs.
class EntryView final : public QTreeView {
public:
    explicit EntryView(ImageBrowserWidget *browser) : QTreeView(browser), browser(browser) {}
protected:
    void startDrag(Qt::DropActions actions) override
    {
        if (checking || !browser->isReady()) return;
        const auto image = browser->imagePath();
        const auto identity = browser->listedImageIdentity();
        const auto selection = browser->selectedPaths();
        checking = true;
        dwarfsctl_kde::probeImages(this, {image, {}}, [this, image, identity, selection, actions](const auto &result) {
            checking = false;
            if (!browser->isReady() || browser->imagePath() != image || browser->listedImageIdentity() != identity) return;
            if (result[0] != identity) {
                browser->setImage(image);
                return;
            }
            if (QApplication::mouseButtons().testFlag(Qt::LeftButton) && browser->selectedPaths() == selection)
                QTreeView::startDrag(actions);
        });
    }
private:
    ImageBrowserWidget *browser;
    bool checking = false;
};

class EntrySort final : public QSortFilterProxyModel {
public:
    explicit EntrySort(ImageBrowserWidget *browser) : QSortFilterProxyModel(browser), m_browser(browser) {}
    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        auto result = QSortFilterProxyModel::flags(index);
        const auto type = index.siblingAtColumn(0).data(TypeRole).toUInt();
        if (allowCopy && (type == S_IFREG || type == S_IFDIR)) result |= Qt::ItemIsDragEnabled;
        return result;
    }
    Qt::DropActions supportedDragActions() const override { return Qt::CopyAction; }
    QStringList mimeTypes() const override { return {QStringLiteral("text/uri-list")}; }
    QMimeData *mimeData(const QModelIndexList &indexes) const override
    {
        if (!allowCopy || !m_browser->isReady()) return nullptr;
        QList<QUrl> urls;
        QSet<QString> seen;
        for (const auto &index : indexes) {
            if (!index.isValid() || index.model() != this) return nullptr;
            const auto first = index.siblingAtColumn(0);
            if (!(flags(first) & Qt::ItemIsDragEnabled)) return nullptr;
            const auto path = first.data(PathRole).toString();
            if (seen.contains(path)) continue;
            seen.insert(path);
            QUrl url;
            url.setScheme(QStringLiteral("dwarfs"));
            url.setPath(m_browser->imagePath() + path, QUrl::DecodedMode);
            urls.append(url);
        }
        // Qt can filter non-draggable rows before asking for MIME data.
        // Never silently export only part of the user's selection.
        const auto selected = m_browser->selectedPaths();
        if (urls.isEmpty() || selected.size() != seen.size()) return nullptr;
        for (const auto &path : selected)
            if (!seen.contains(path)) return nullptr;
        auto *data = new QMimeData;
        data->setUrls(urls);
        return data;
    }
    bool allowCopy = false;
    ImageBrowserWidget *const m_browser;
    bool lessThan(const QModelIndex &a, const QModelIndex &b) const override
    {
        const bool ad = a.siblingAtColumn(0).data(TypeRole).toUInt() == S_IFDIR;
        const bool bd = b.siblingAtColumn(0).data(TypeRole).toUInt() == S_IFDIR;
        if (ad != bd) return sortOrder() == Qt::AscendingOrder ? ad : bd;
        if (a.column() == 1) {
            const auto as = a.data(SizeRole), bs = b.data(SizeRole);
            if (as != bs) return as.toULongLong() < bs.toULongLong();
        }
        return QString::localeAwareCompare(a.data().toString(), b.data().toString()) < 0;
    }
};
bool integer(const QJsonValue &value, double limit)
{
    const double number = value.toDouble(-1);
    return value.isDouble() && std::isfinite(number) && number >= 0 && number <= limit && std::floor(number) == number;
}
bool validPath(const QString &path)
{
    if (!path.startsWith(QLatin1Char('/')) || path.contains(QChar::Null)) return false;
    if (path == QLatin1String("/")) return true;
    const auto parts = path.mid(1).split(QLatin1Char('/'));
    for (const auto &part : parts)
        if (part.isEmpty() || part == QLatin1String(".") || part == QLatin1String("..")) return false;
    return true;
}
QString parentPath(const QString &path)
{
    const auto slash = path.lastIndexOf(QLatin1Char('/'));
    return slash <= 0 ? QStringLiteral("/") : path.left(slash);
}
}

// One compact record per entry; a reset publishes the validated directory in
// one notification rather than allocating and inserting three items per row.
class ImageEntryModel final : public QAbstractTableModel {
public:
    struct Entry { QString name, path, sizeText; quint32 type; qint64 size; };
    explicit ImageEntryModel(QObject *parent) : QAbstractTableModel(parent),
        m_folder(QIcon::fromTheme(QStringLiteral("folder"))),
        m_link(QIcon::fromTheme(QStringLiteral("emblem-symbolic-link"))),
        m_file(QIcon::fromTheme(QStringLiteral("text-x-generic"))) {}
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : m_entries.size(); }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : 4; }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (orientation == Qt::Horizontal && role == Qt::DisplayRole) {
            if (section == 0) return i18n("Name");
            if (section == 1) return i18n("Size");
            if (section == 2) return i18n("Type");
            if (section == 3) return i18n("Folder in image");
        }
        return {};
    }
    QVariant data(const QModelIndex &index, int role) const override {
        if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size()) return {};
        const auto &entry = m_entries.at(index.row());
        if (role == PathRole && index.column() == 0) return entry.path;
        if (role == TypeRole && index.column() == 0) return entry.type;
        if (role == SizeRole && index.column() == 1 && entry.size >= 0) return entry.size;
        if (role == Qt::TextAlignmentRole && index.column() == 1) return int(Qt::AlignRight | Qt::AlignVCenter);
        if (role == Qt::ToolTipRole && index.column() == 3)
            return QStringLiteral("<qt>%1</qt>").arg(parentPath(entry.path).toHtmlEscaped());
        if (role == Qt::DecorationRole && index.column() == 0)
            return entry.type == S_IFDIR ? m_folder : entry.type == S_IFLNK ? m_link : m_file;
        if (role == Qt::DisplayRole) {
            if (index.column() == 0) return entry.name;
            if (index.column() == 1) return entry.sizeText;
            if (index.column() == 3) return parentPath(entry.path);
            if (index.column() == 2) return entry.type == S_IFDIR ? i18n("Folder") : entry.type == S_IFREG ? i18n("File") : entry.type == S_IFLNK ? i18n("Symbolic link") : i18n("Special file");
        }
        return {};
    }
    void replace(QVector<Entry> entries = {}) {
        beginResetModel(); m_entries = std::move(entries); endResetModel();
    }
private:
    QVector<Entry> m_entries;
    QIcon m_folder, m_link, m_file;
};

ImageBrowserWidget::ImageBrowserWidget(QWidget *parent) : QWidget(parent)
{
    m_readRetry = new dwarfsplugin::BackendReadRetry(this);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *bar = new QHBoxLayout;
    m_back = new QToolButton(this);
    m_back->setObjectName(QStringLiteral("imageBrowserBack"));
    m_back->setIcon(QIcon::fromTheme(QStringLiteral("go-previous")));
    m_back->setToolTip(i18n("Back"));
    m_up = new QToolButton(this);
    m_up->setObjectName(QStringLiteral("imageBrowserUp"));
    m_up->setIcon(QIcon::fromTheme(QStringLiteral("go-up")));
    m_up->setToolTip(i18n("Up"));
    m_path = new QLineEdit(this);
    m_path->setObjectName(QStringLiteral("imageBrowserPath"));
    m_path->setReadOnly(true);
    m_path->setAccessibleName(i18n("Directory in image"));
    m_path->setText(m_directory);
    m_extract = new QToolButton(this);
    m_extract->setObjectName(QStringLiteral("extractSelectedButton"));
    m_extract->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_extract->setText(i18n("Extract Selected…"));
    m_extract->setEnabled(false);
    bar->addWidget(m_back);
    bar->addWidget(m_up);
    bar->addWidget(m_path, 1);
    m_find = new QToolButton(this);
    m_find->setIcon(QIcon::fromTheme(QStringLiteral("edit-find")));
    m_find->setToolTip(i18n("Find in Image"));
    m_find->setAccessibleName(i18n("Find in Image"));
    bar->addWidget(m_find);
    auto *preview = new QToolButton(this);
    preview->setObjectName(QStringLiteral("previewPhotoButton"));
    preview->setIcon(QIcon::fromTheme(QStringLiteral("image-x-generic")));
    preview->setToolTip(i18n("Preview file (Space)"));
    preview->setAccessibleName(i18n("Preview file"));
    preview->setEnabled(false);
    bar->addWidget(preview);
    bar->addWidget(m_extract);
    layout->addLayout(bar);

    m_findBar = new QWidget(this);
    auto *findPanel = new QVBoxLayout(m_findBar);
    findPanel->setContentsMargins(0, 0, 0, 0);
    auto *findLayout = new QHBoxLayout;
    findPanel->addLayout(findLayout);
    m_findText = new QLineEdit(m_findBar);
    m_findText->setObjectName(QStringLiteral("imageFindText"));
    m_findText->setPlaceholderText(i18n("Find a file or folder by name"));
    m_findText->setAccessibleName(i18n("Filename to find in image"));
    m_findText->setClearButtonEnabled(true);
    m_findText->setMaxLength(1024);
    auto *search = new QToolButton(m_findBar);
    search->setText(i18n("Find"));
    search->setEnabled(false);
    auto *close = new QToolButton(m_findBar);
    close->setObjectName(QStringLiteral("imageFindClose"));
    close->setIcon(QIcon::fromTheme(QStringLiteral("dialog-close")));
    close->setToolTip(i18n("Close Find"));
    close->setAccessibleName(i18n("Close Find"));
    m_reveal = new QToolButton(m_findBar);
    m_reveal->setObjectName(QStringLiteral("imageFindReveal"));
    m_reveal->setText(i18n("Show in Folder"));
    m_reveal->setEnabled(false);
    m_reveal->hide();
    findLayout->addWidget(m_findText, 1);
    m_type = new QComboBox(m_findBar);
    m_type->setAccessibleName(i18n("Search type"));
    m_type->addItem(i18n("All items"), QStringLiteral("all"));
    m_type->addItem(i18n("Files"), QStringLiteral("file"));
    m_type->addItem(i18n("Folders"), QStringLiteral("folder"));
    findLayout->addWidget(m_type);
    findLayout->addWidget(search);
    connect(m_type, &QComboBox::activated, this, [this] {
        if (!m_findText->text().trimmed().isEmpty()) startSearch();
    });
    findLayout->addWidget(m_reveal);
    findLayout->addWidget(close);
    m_findError = new QLabel(m_findBar);
    m_findError->setObjectName(QStringLiteral("imageFindError"));
    m_findError->setTextFormat(Qt::PlainText);
    m_findError->setWordWrap(true);
    m_findError->hide();
    findPanel->addWidget(m_findError);
    m_findBar->hide();
    layout->addWidget(m_findBar);
    connect(m_find, &QToolButton::clicked, this, &ImageBrowserWidget::showFind);
    connect(search, &QToolButton::clicked, this, &ImageBrowserWidget::startSearch);
    connect(m_findText, &QLineEdit::returnPressed, this, &ImageBrowserWidget::startSearch);
    connect(m_findText, &QLineEdit::textChanged, this, [this, search](const QString &text) {
        m_findError->hide();
        search->setEnabled(!text.trimmed().isEmpty());
    });
    connect(m_reveal, &QToolButton::clicked, this, &ImageBrowserWidget::revealSelection);
    connect(close, &QToolButton::clicked, this, &ImageBrowserWidget::closeFind);
    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), m_findBar);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &ImageBrowserWidget::closeFind);
    m_state = new QLabel(i18n("Select an image to browse its files."), this);
    m_state->setObjectName(QStringLiteral("imageBrowserState"));
    m_state->setTextFormat(Qt::PlainText);
    m_state->setWordWrap(true);
    m_state->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_retry = new QToolButton(this);
    m_retry->setObjectName(QStringLiteral("imageBrowserRetry"));
    m_retry->setText(i18n("Retry"));
    m_retry->hide();
    auto *stateBar = new QHBoxLayout;
    stateBar->addWidget(m_state, 1);
    auto *selection = new QLabel(this);
    selection->setObjectName(QStringLiteral("selectionSummary"));
    selection->setTextFormat(Qt::PlainText);
    stateBar->addWidget(selection);
    m_previousPage = new QToolButton(this);
    m_previousPage->setObjectName(QStringLiteral("imageFindPrevious"));
    m_nextPage = new QToolButton(this);
    m_nextPage->setObjectName(QStringLiteral("imageFindNext"));
    m_previousPage->setText(i18n("Previous"));
    m_nextPage->setText(i18n("Next"));
    m_previousPage->setAccessibleName(i18n("Previous search results"));
    m_nextPage->setAccessibleName(i18n("Next search results"));
    connect(m_findText, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_previousPage->setEnabled(text == m_query);
        m_nextPage->setEnabled(text == m_query);
    });
    for (auto *button : {m_previousPage, m_nextPage}) {
        button->hide();
        stateBar->addWidget(button);
    }
    connect(m_previousPage, &QToolButton::clicked, this, [this] {
        if (!isReady() || m_offsets.size() < 2) return;
        m_offsets.removeLast();
        load();
    });
    connect(m_nextPage, &QToolButton::clicked, this, [this] {
        if (!isReady() || m_offsets.isEmpty() || !m_model->rowCount()) return;
        m_offsets.append(m_offsets.last() + m_model->rowCount());
        load();
    });
    stateBar->addWidget(m_retry);
    layout->addLayout(stateBar);
    m_model = new ImageEntryModel(this);
    m_proxy = new EntrySort(this);
    m_proxy->setSourceModel(m_model);
    m_view = new EntryView(this);
    m_view->setObjectName(QStringLiteral("imageBrowserView"));
    m_view->setModel(m_proxy);
    m_view->setRootIsDecorated(false);
    m_view->setItemsExpandable(false);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setSortingEnabled(true);
    m_view->sortByColumn(0, Qt::AscendingOrder);
    m_view->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_view->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_view->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_view->header()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_view->setColumnHidden(3, true);
    layout->addWidget(m_view, 1);
    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this, &ImageBrowserWidget::selectionChanged);
    connect(this, &ImageBrowserWidget::selectionChanged, this, [this, selection] {
        const auto rows = m_view->selectionModel()->selectedRows();
        qint64 total = 0;
        bool known = true;
        for (const auto &row : rows) {
            const auto size = row.siblingAtColumn(1).data(SizeRole);
            if (row.data(TypeRole).toUInt() != S_IFREG || !size.isValid()
                || size.toLongLong() > std::numeric_limits<qint64>::max() - total) {
                known = false;
                break;
            }
            total += size.toLongLong();
        }
        QString summary;
        if (!rows.isEmpty()) {
            summary = i18np("1 selected", "%1 selected", rows.size());
            if (known) summary = i18n("%1 · %2", summary, QLocale().formattedDataSize(total));
        }
        selection->setText(summary);
        selection->setVisible(!summary.isEmpty());
        m_reveal->setEnabled(!m_query.isEmpty() && isReady()
                            && m_view->selectionModel()->selectedRows().size() == 1);
    });
    const auto activate = [this](const QModelIndex &index) {
        if (!isReady()) return;
        const auto name = index.siblingAtColumn(0);
        const auto path = name.data(PathRole).toString();
        const auto type = name.data(TypeRole).toUInt();
        if (type == S_IFDIR) navigate(path);
        else if (type == S_IFREG) Q_EMIT fileActivated(path);
    };
    const auto previewSelection = [this] {
        if (!isReady()) return QString{};
        const auto rows = m_view->selectionModel()->selectedRows();
        if (rows.size() != 1 || rows.first().data(TypeRole).toUInt() != S_IFREG) return QString{};
        const auto path = rows.first().data(PathRole).toString();
        return (isPreviewPhoto(path) || isPreviewText(path)) ? path : QString{};
    };
    connect(this, &ImageBrowserWidget::selectionChanged, preview, [preview, previewSelection] {
        preview->setEnabled(!previewSelection().isEmpty());
    });
    connect(preview, &QToolButton::clicked, this, [this, previewSelection] {
        const auto path = previewSelection();
        if (!path.isEmpty()) Q_EMIT fileActivated(path);
    });
    auto *space = new QShortcut(QKeySequence(Qt::Key_Space), m_view);
    space->setContext(Qt::WidgetShortcut);
    connect(space, &QShortcut::activated, preview, &QToolButton::click);
    connect(m_view, &QTreeView::doubleClicked, this, activate);
    for (const auto key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto *shortcut = new QShortcut(QKeySequence(key), m_view);
        shortcut->setContext(Qt::WidgetShortcut);
        connect(shortcut, &QShortcut::activated, this, [this, activate] { activate(m_view->currentIndex()); });
    }
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_view, &QTreeView::customContextMenuRequested, this, [this](const QPoint &point) {
        if (!isReady()) return;
        const auto index = m_view->indexAt(point).siblingAtColumn(0);
        if (index.data(TypeRole).toUInt() != S_IFREG) return;
        const auto path = index.data(PathRole).toString();
        const bool preview = isPreviewPhoto(path) || isPreviewText(path);
        if (!preview && !m_defaultOpenAvailable) return;
        auto *menu = new QMenu(this);
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        const QPersistentModelIndex entry(index);
        const auto activateEntry = [this, entry](bool defaultOpen) {
            if (!entry.isValid() || !isReady()) return;
            const auto path = entry.data(PathRole).toString();
            if (defaultOpen) Q_EMIT defaultOpenRequested(path);
            else Q_EMIT fileActivated(path);
        };
        if (preview)
            menu->addAction(i18n("Preview"), this, [activateEntry] { activateEntry(false); });
        if (m_defaultOpenAvailable)
            menu->addAction(i18n("Open in Default App"), this, [activateEntry] { activateEntry(true); });
        menu->popup(m_view->viewport()->mapToGlobal(point));
    });
    connect(m_up, &QToolButton::clicked, this, [this] { navigate(parentPath(m_directory)); });
    connect(m_back, &QToolButton::clicked, this, [this] {
        if (!m_query.isEmpty()) navigate(m_directory, false);
        else if (!m_history.isEmpty()) navigate(m_history.takeLast(), false);
    });
    connect(m_retry, &QToolButton::clicked, this, [this] {
        m_reader.close();
        m_identity.reset();
        m_watch.reset();
        load();
    });
    auto *upAction = new QAction(this);
    upAction->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Up));
    upAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(upAction);
    connect(upAction, &QAction::triggered, m_up, &QToolButton::click);
    updateNavigation();
}

ImageBrowserWidget::~ImageBrowserWidget() { cancel(); }
void ImageBrowserWidget::setExtractAction(QAction *action) { m_extract->setDefaultAction(action); }
// Watch registration resolves the path on the probe worker. The GUI only
// polls a local descriptor, even for an image on a stalled filesystem.
struct ImageBrowserWidget::ChangeWatch {
    int fd = -1;
    ~ChangeWatch() { if (fd >= 0) ::close(fd); }
    void start(const QString &path)
    {
        fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (fd >= 0 && inotify_add_watch(fd, QFile::encodeName(path).constData(),
                IN_ATTRIB | IN_MODIFY | IN_MOVE_SELF | IN_DELETE_SELF) < 0) {
            ::close(fd);
            fd = -1;
        }
    }
    bool changed() const
    {
        pollfd event{fd, POLLIN, 0};
        return fd >= 0 && ::poll(&event, 1, 0) != 0;
    }
};

bool ImageBrowserWidget::isReady() const
{
    return m_ready && m_identity && m_watch && !m_watch->changed();
}

void ImageBrowserWidget::checkImage(std::function<void()> next)
{
    const auto watch = m_watch ? m_watch : std::make_shared<ChangeWatch>();
    dwarfsctl_kde::probeImages(this, {m_image, {}},
        [this, generation = m_generation, watch, next = std::move(next)](const auto &checked) {
            if (generation != m_generation) return;
            if (!checked[0] || (m_identity && checked[0] != m_identity) || watch->changed()) {
                m_reader.close();
                fail(i18n("Could not confirm the image is unchanged. Retry to refresh its files."));
                return;
            }
            m_watch = watch;
            m_identity = checked[0];
            next();
        }, [watch, path = m_image, start = !m_watch] {
            if (start) watch->start(path);
        });
}

void ImageBrowserWidget::setDefaultOpenAvailable(bool available)
{
    m_defaultOpenAvailable = available;
    static_cast<EntrySort *>(m_proxy)->allowCopy = available;
    m_view->setDragDropMode(available ? QAbstractItemView::DragOnly : QAbstractItemView::NoDragDrop);
    m_view->setDefaultDropAction(Qt::CopyAction);
    if (available) m_view->setToolTip(i18n("Drag files or folders to Dolphin to extract a copy."));
}

QStringList ImageBrowserWidget::selectedPaths() const
{
    QStringList result;
    if (isReady()) {
        for (const auto &index : m_view->selectionModel()->selectedRows()) result.append(index.data(PathRole).toString());
    }
    return result;
}
QStringList ImageBrowserWidget::previewFiles(bool text) const
{
    QStringList paths;
    if (!isReady()) return paths;
    for (int row = 0; row < m_proxy->rowCount(); ++row) {
        const auto index = m_proxy->index(row, 0);
        const auto path = index.data(PathRole).toString();
        if (index.data(TypeRole).toUInt() == S_IFREG && (text ? isPreviewText(path) : isPreviewPhoto(path))) paths.append(path);
    }
    return paths;
}

void ImageBrowserWidget::cancel()
{
    m_readRetry->cancel();
    ++m_generation;
    if (m_reader.busy()) m_reader.close();
    if (m_job) {
        auto job = m_job;
        m_job = nullptr;
        job->kill(KJob::Quietly);
    }
}
void ImageBrowserWidget::setImage(const QString &path)
{
    const bool changed = path != m_image;
    if (!changed && (path.isEmpty() || isReady())) {
        if (!path.isEmpty()) checkImage([] {});
        return;
    }
    cancel();
    m_ready = false;
    m_reader.close();
    m_direct = ReaderSession::enabled();
    m_image = path;
    m_identity.reset();
    m_watch.reset();
    m_findError->hide();
    if (changed) {
        m_directory = QStringLiteral("/");
        m_history.clear();
        m_findText->clear();
        m_type->setCurrentIndex(0);
        m_findBar->hide();
    }
    if (path.isEmpty()) {
        m_query.clear();
        m_revealPath.clear();
        m_view->setColumnHidden(3, true);
        m_model->replace();
        m_path->setText(m_directory);
        m_state->setText(i18n("Select an image to browse its files."));
        m_retry->hide();
        updateNavigation();
        Q_EMIT selectionChanged();
        return;
    }
    m_revealPath.clear();
    navigate(m_directory, false);
}
void ImageBrowserWidget::showFind()
{
    if (m_image.isEmpty()) return;
    m_findBar->show();
    m_findText->setFocus();
    m_findText->selectAll();
}

void ImageBrowserWidget::startSearch()
{
    const auto query = m_findText->text();
    if (m_image.isEmpty()) return;
    if (query.trimmed().isEmpty() || query.contains(QLatin1Char('/')) || query.toUtf8().size() > 4096) {
        m_findError->setText(i18n("Enter a filename search term without slashes (up to 4096 UTF-8 bytes)."));
        m_findError->show();
        return;
    }
    m_findError->hide();
    m_query = query;
    m_filter = m_type->currentData().toString();
    m_offsets = {0};
    m_revealPath.clear();
    load();
}

void ImageBrowserWidget::closeFind()
{
    m_findError->hide();
    m_findBar->hide();
    m_findText->clear();
    if (!m_query.isEmpty()) navigate(m_directory, false);
    m_view->setFocus();
}

void ImageBrowserWidget::revealSelection()
{
    const auto paths = selectedPaths();
    if (m_query.isEmpty() || paths.size() != 1) return;
    navigate(parentPath(paths.constFirst()), true, paths.constFirst());
}

void ImageBrowserWidget::updateNavigation()
{
    m_back->setEnabled(!m_image.isEmpty() && (!m_query.isEmpty() || !m_history.isEmpty()));
    m_up->setEnabled(!m_image.isEmpty() && m_query.isEmpty() && m_directory != QLatin1String("/"));
    m_find->setEnabled(!m_image.isEmpty());
    m_reveal->setVisible(!m_query.isEmpty());
    m_previousPage->hide();
    m_nextPage->hide();
}

void ImageBrowserWidget::navigate(const QString &path, bool remember, const QString &reveal)
{
    if (m_image.isEmpty()) return;
    m_query.clear();
    m_revealPath = reveal;
    if (remember && path != m_directory) m_history.append(m_directory);
    m_directory = path;
    load();
}

void ImageBrowserWidget::load()
{
    cancel();
    m_ready = false;
    m_path->setText(m_query.isEmpty() ? m_directory : i18n("Find in Image"));
    m_model->replace();
    m_view->setColumnHidden(3, m_query.isEmpty());
    if (m_query.isEmpty() && m_view->header()->sortIndicatorSection() == 3)
        m_view->sortByColumn(0, Qt::AscendingOrder);
    m_state->setText(m_query.isEmpty() ? i18n("Loading files…") : i18n("Finding items…"));
    m_retry->hide();
    updateNavigation();
    Q_EMIT selectionChanged();
    m_deadline = QDeadlineTimer(QDeadlineTimer::Forever);
    checkImage([this] { request(); });
}

void ImageBrowserWidget::fail(const QString &message)
{
    m_ready = false;
    m_model->replace();
    m_state->setText(message);
    m_retry->show();
    Q_EMIT selectionChanged();
}
void ImageBrowserWidget::request()
{
    const auto generation = m_generation;
    m_job = dwarfsplugin::BackendQuery::ui(this,
        [this, generation](bool ok, const dwarfsctl_kde::UiConfig &config, const QString &error) {
        if (generation != m_generation) return;
        if (!ok) { m_job = nullptr; fail(error); return; }
        if (m_deadline.isForever() && config.command_timeout_ms > 0)
            m_deadline.setRemainingTime(config.command_timeout_ms, Qt::PreciseTimer);
        m_job = nullptr;
        readEntries();
    });
}

void ImageBrowserWidget::readEntries()
{
    const auto generation = m_generation;
    const int remaining = m_deadline.isForever() ? 0 : int(m_deadline.remainingTime());
    if (!m_deadline.isForever() && remaining == 0) {
        return fail(i18n("Reading the image timed out."));
    }
    const bool searching = !m_query.isEmpty();
    if (m_direct && m_identity) {
        const QJsonArray fields = searching
            ? QJsonArray{QStringLiteral("find"), m_query, m_offsets.last(), m_filter}
            : QJsonArray{QStringLiteral("ls"), m_directory, 0, QStringLiteral("all")};
        m_reader.request({QStringLiteral("browse-session-v1"), m_image}, fields,
                         (searching ? 3 : 8) * 1024 * 1024, remaining,
                         [this, generation, searching](ReaderSession::Status status, QByteArray data) {
            if (generation != m_generation) return;
            if (status == ReaderSession::Status::TimedOut || m_deadline.hasExpired())
                return fail(i18n("Reading the image timed out."));
            checkImage([this, status, searching, data = std::move(data)] {
                if (status != ReaderSession::Status::Ready) {
                    m_direct = false;
                    readEntries();
                    return;
                }
                acceptEntries(QJsonDocument::fromJson(data).object(), searching);
            });
        });
        return;
    }
    auto args = searching
        ? QStringList{QStringLiteral("find"), QStringLiteral("--name=") + m_query,
                      QStringLiteral("--"), m_image}
        : QStringList{QStringLiteral("ls"), m_image, QStringLiteral("--path"), m_directory,
                      QStringLiteral("--children-only")};
    if (searching) {
        if (m_filter != QLatin1String("all")) args.insert(2, QStringLiteral("--type=") + m_filter);
        if (m_offsets.last()) args.insert(2, QStringLiteral("--offset=") + QString::number(m_offsets.last()));
    }
    auto *job = new dwarfsplugin::DwarfsctlJob(
        {searching ? i18n("Find in Image") : i18n("Read image files"), args, remaining, false,
         dwarfsplugin::DwarfsctlJob::OutputFormat::Json, searching ? 3 * 1024 * 1024 : 0}, this);
    m_job = job;
    connect(job, &KJob::result, this, [this, job, generation, searching] {
        if (generation != m_generation || m_job != job) return;
        m_job = nullptr;
        const auto envelope = job->envelope();
        if (job->error() || !envelope.ok) {
            if (m_readRetry->schedule(envelope, [this, generation] { if (generation == m_generation) readEntries(); })) return;
            fail(envelope.error.message.isEmpty() ? job->errorString() : envelope.error.message);
            return;
        }
        checkImage([this, details = envelope.details, searching] { acceptEntries(details, searching); });
    });
    job->start();
}

void ImageBrowserWidget::acceptEntries(const QJsonObject &details, bool searching)
{
    m_readRetry->cancel();
    const auto value = details.value(QStringLiteral("entries"));
    const auto invalid = searching ? i18n("The image search results are invalid.") : i18n("The image listing is invalid.");
    const auto truncated = details.value(QStringLiteral("truncated"));
    if (!value.isArray() || (searching && !truncated.isBool())) { fail(invalid); return; }
    const auto entries = value.toArray();
    QSet<QString> paths;
    paths.reserve(entries.size());
    QVector<ImageEntryModel::Entry> rows;
    rows.reserve(entries.size());
    for (const auto &value : entries) {
        const auto entry = value.toObject();
        const auto path = entry.value(QStringLiteral("path")).toString();
        const auto mode = entry.value(QStringLiteral("mode"));
        const auto size = entry.value(QStringLiteral("size"));
        const auto name = entry.value(QStringLiteral("name"));
        if (!value.isObject() || !validPath(path) || paths.contains(path)
            || !name.isString() || !integer(mode, 4294967295.0)
            || !(size.isNull() || integer(size, 9007199254740991.0))
            || path == QLatin1String("/") || (!searching && parentPath(path) != m_directory)
            || name.toString() != path.mid(path.lastIndexOf(QLatin1Char('/')) + 1)) {
            fail(invalid); return;
        }
        paths.insert(path);
        rows.push_back({name.toString(), path,
            size.isNull() ? QStringLiteral("—") : QLocale().formattedDataSize(size.toInteger()),
            mode.toVariant().toUInt() & S_IFMT,
            size.isNull() ? -1 : size.toInteger()});
    }
    m_model->replace(std::move(rows));
    m_ready = true;
    if (searching) {
        m_previousPage->setEnabled(m_findText->text() == m_query);
        m_nextPage->setEnabled(m_findText->text() == m_query);
        m_previousPage->setVisible(m_offsets.size() > 1);
        m_nextPage->setVisible(truncated.toBool() && !entries.isEmpty());
        if (!entries.isEmpty() && (truncated.toBool() || m_offsets.size() > 1))
            m_state->setText(i18n("Matches %1–%2", m_offsets.last() + 1, m_offsets.last() + entries.size()));
        else
            m_state->setText(entries.isEmpty() ? i18n("No matching files or folders.")
                : i18np("1 match in image", "%1 matches in image", entries.size()));
    } else {
        m_state->setText(entries.isEmpty() ? i18n("This directory is empty.") : i18np("1 entry", "%1 entries", entries.size()));
        const auto reveal = std::exchange(m_revealPath, {});
        if (!reveal.isEmpty()) {
            const auto matches = m_proxy->match(m_proxy->index(0, 0), PathRole, reveal, 1, Qt::MatchExactly);
            if (!matches.isEmpty()) {
                m_view->selectionModel()->setCurrentIndex(matches.constFirst(), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
                m_view->scrollTo(matches.constFirst());
                m_view->setFocus();
            }
        }
    }
    Q_EMIT selectionChanged();
}
