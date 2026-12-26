// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "managerwindow.h"
#include "identityprobe.h"
#include "readersession.h"
#include <QDeadlineTimer>
#include "photopreview.h"
#include "visualizationwidgets.h"

#include <KLocalizedString>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QSignalBlocker>
#include <algorithm>
#include <QDir>
#include <QFileInfo>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <array>

namespace {
using Identity = dwarfsctl_kde::FileIdentity;
using Extract = std::function<void(const QString &, const QStringList &, const Identity &)>;

QString describe(const QJsonArray &changes)
{
    static const QHash<QString, QString> names{
        {QStringLiteral("type"), i18n("Type")}, {QStringLiteral("size"), i18n("Size")},
        {QStringLiteral("content"), i18n("Contents")}, {QStringLiteral("target"), i18n("Link target")},
        {QStringLiteral("permissions"), i18n("Permissions")}, {QStringLiteral("ownership"), i18n("Owner or group")},
        {QStringLiteral("mtime"), i18n("Modified time")}, {QStringLiteral("device"), i18n("Device")}
    };
    QStringList result;
    for (const auto &reason : changes) result << names.value(reason.toString(), i18n("Other"));
    return result.join(i18nc("separator between reasons for a file change", ", "));
}

class Comparison final : public QDialog
{
public:
    Comparison(QWidget *parent, const QString &left, const QString &right, Extract extract)
        : QDialog(parent), images{left, right}, extractFiles(std::move(extract))
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(i18n("Compare DwarFS Images"));
        resize(800, 520);
        auto *layout = new QVBoxLayout(this);
        auto *heading = new QHBoxLayout;
        layout->addLayout(heading);
        const bool sameName = QFileInfo(left).fileName() == QFileInfo(right).fileName();
        for (int i = 0; i < 2; ++i) {
            const auto name = sameName ? images[i] : QFileInfo(images[i]).fileName();
            auto *label = new ElidingLabel(this);
            label->setFullText(i == 0 ? i18n("From: %1", name) : i18n("To: %1", name));
            label->setToolTip(QStringLiteral("<qt>%1</qt>").arg(images[i].toHtmlEscaped()));
            label->setAccessibleDescription(images[i]);
            QFont font = label->font();
            font.setBold(true);
            label->setFont(font);
            heading->addWidget(label, 1);
            side->addItem(label->fullText());
            side->setItemData(i, label->toolTip(), Qt::ToolTipRole);
        }
        side->setCurrentIndex(1);
        side->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        side->setMinimumContentsLength(14);
        side->setAccessibleName(i18n("Source for preview and extraction"));
        auto *tools = new QHBoxLayout;
        layout->addLayout(tools);
        tools->addWidget(filter);
        filter->setAccessibleName(i18n("Show differences"));
        filter->addItem(i18n("All changes"), QStringLiteral("all"));
        filter->addItem(i18n("Added"), QStringLiteral("added"));
        filter->addItem(i18n("Removed"), QStringLiteral("removed"));
        filter->addItem(i18n("Changed"), QStringLiteral("changed"));
        tools->addWidget(summary, 1);
        tools->addWidget(verify);
        for (auto *label : {summary, note}) {
            label->setTextFormat(Qt::PlainText);
            label->setWordWrap(true);
            if (label == note) layout->addWidget(label);
        }
        progress->setRange(0, 0);
        layout->addWidget(progress);
        tree->setObjectName(QStringLiteral("comparisonEntries"));
        tree->setHeaderLabels({i18n("Change"), i18n("Path"), i18n("Details")});
        tree->setRootIsDecorated(false);
        tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
        tree->setUniformRowHeights(true);
        tree->setTextElideMode(Qt::ElideMiddle);
        tree->header()->setStretchLastSection(false);
        tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
        tree->setColumnWidth(2, 195);
        layout->addWidget(tree, 1);
        auto *pages = new QHBoxLayout;
        layout->addLayout(pages);
        pages->addWidget(range);
        pages->addStretch();
        pages->addWidget(previous);
        pages->addWidget(next);
        auto *actions = new QHBoxLayout;
        layout->addLayout(actions);
        actions->addWidget(side, 1);
        actions->addWidget(preview);
        actions->addWidget(extractButton);
        actions->addWidget(closeButton);
        for (auto *button : findChildren<QPushButton *>()) button->setAutoDefault(false);
        connect(filter, &QComboBox::currentIndexChanged, this, [this] {
            offsets = {0};
            if (completeResult.isEmpty()) return run();
            tree->clear();
            selectionChanged(false);
            withImages([this] {
                auto result = completeResult;
                if (filter->currentIndex() != 0) {
                    QJsonArray matches;
                    for (const auto &row : completeResult.value(QStringLiteral("entries")).toArray()) {
                        if (row.toObject().value(QStringLiteral("change")).toString() == filter->currentData().toString())
                            matches.append(row);
                    }
                    result.insert(QStringLiteral("entries"), matches);
                }
                present(result);
            });
        });
        connect(verify, &QPushButton::clicked, this, [this] {
            content = true;
            const QSignalBlocker block(filter);
            filter->setCurrentIndex(0);
            offsets = {0};
            run();
        });
        connect(previous, &QPushButton::clicked, this, [this] { offsets.removeLast(); run(); });
        connect(next, &QPushButton::clicked, this, [this] {
            offsets.append(offsets.last() + tree->topLevelItemCount());
            run();
        });
        connect(closeButton, &QPushButton::clicked, this, &QDialog::reject);
        connect(tree, &QTreeWidget::itemSelectionChanged, this, [this] { selectionChanged(true); });
        connect(side, &QComboBox::currentIndexChanged, this, [this] { selectionChanged(false); });
        connect(extractButton, &QPushButton::clicked, this, [this] {
            QStringList paths;
            for (auto *item : tree->selectedItems()) paths << item->text(1);
            take(paths);
        });
        connect(preview, &QPushButton::clicked, this, [this] { showPreview(); });
        connect(tree, &QTreeWidget::itemActivated, this, [this] { if (preview->isEnabled()) showPreview(); });
        auto *space = new QShortcut(QKeySequence(Qt::Key_Space), tree);
        space->setContext(Qt::WidgetShortcut);
        connect(space, &QShortcut::activated, preview, &QPushButton::click);
        run();
    }

    void done(int result) override
    {
        closed = true;
        session.close();
        if (worker) {
            worker->disconnect(this);
            worker->kill();
        }
        QDialog::done(result);
    }

private:
    std::array<QString, 2> images;
    std::array<std::optional<Identity>, 2> identities;
    Extract extractFiles;
    QPointer<QProcess> worker;
    QDeadlineTimer deadline;
    ReaderSession session;
    bool direct = ReaderSession::enabled();
    QList<int> offsets{0};
    // Retain at most one complete reader page so changing filters never
    // rereads the payload when the entire report fits in memory.
    QJsonObject completeResult;
    bool content = false;
    QLabel *summary = new QLabel(this);
    QLabel *note = new QLabel(this);
    QLabel *range = new QLabel(this);
    QProgressBar *progress = new QProgressBar(this);
    QTreeWidget *tree = new QTreeWidget(this);
    QComboBox *filter = new QComboBox(this);
    QComboBox *side = new QComboBox(this);
    QPushButton *verify = new QPushButton(i18n("Verify Contents"), this);
    QPushButton *preview = new QPushButton(i18n("Preview"), this);
    QPushButton *extractButton = new QPushButton(i18n("Extract Selected…"), this);
    QPushButton *previous = new QPushButton(i18n("Previous"), this);
    QPushButton *next = new QPushButton(i18n("Next"), this);
    QPushButton *closeButton = new QPushButton(this);

    bool closed = false;
    bool probing = false;
    void withImages(std::function<void()> nextStep)
    {
        if (closed || probing || worker || session.busy()) return;
        probing = true;
        const auto widgets = controls();
        std::array<bool, 8> enabled{};
        for (size_t i = 0; i < widgets.size(); ++i) {
            enabled[i] = widgets[i]->isEnabled();
            widgets[i]->setEnabled(false);
        }
        dwarfsctl_kde::probeImages(this, images, [this, nextStep, widgets, enabled](const auto &current) {
            if (closed) return;
            probing = false;
            for (size_t i = 0; i < widgets.size(); ++i) widgets[i]->setEnabled(enabled[i]);
            if (!current[0] || !current[1])
                return fail(i18n("Could not confirm both images are available. Try again."));
            if (current[0] == current[1])
                return fail(i18n("Choose two different images to compare."));
            if (identities[0] && current != identities)
                return fail(i18n("An image changed. Compare the images again."));
            identities = current;
            selectionChanged(false);
            nextStep();
        });
    }

    std::array<QWidget *, 8> controls() const
    {
        return {tree, filter, side, previous, next, verify, preview, extractButton};
    }

    void fail(const QString &message)
    {
        session.close();
        tree->clear();
        summary->setText(message);
        note->clear();
        progress->hide();
        for (auto *button : {verify, previous, next, preview, extractButton}) button->hide();
        filter->hide();
        side->hide();
        range->hide();
        closeButton->setText(i18n("Close"));
    }

    void run()
    {
        completeResult = {};
        tree->clear();
        filter->hide();
        selectionChanged(false);
        verify->hide();
        previous->hide();
        next->hide();
        range->clear();
        closeButton->setText(i18n("Cancel"));
        summary->setText(content ? i18n("Verifying file contents…") : i18n("Comparing file information…"));
        note->clear();
        progress->show();
        deadline.setRemainingTime(300000, Qt::PreciseTimer);
        withImages([this] { launchReader(); });
    }

    void launchReader()
    {
        const int remaining = int(deadline.remainingTime());
        if (!remaining) return fail(i18n("Comparison timed out."));
        if (direct) {
            const QStringList args{QStringLiteral("compare-session-v1"), images[0], images[1],
                                   content ? QStringLiteral("content") : QStringLiteral("quick")};
            session.request(args, {QStringLiteral("page"), QStringLiteral(""), offsets.last(), filter->currentData().toString()},
                            3 * 1024 * 1024, remaining,
                            [this](ReaderSession::Status status, QByteArray data) {
                if (closed) return;
                if (status == ReaderSession::Status::TimedOut) return fail(i18n("Comparison timed out."));
                if (status != ReaderSession::Status::Ready) {
                    direct = false;
                    withImages([this] { launchReader(); });
                    return;
                }
                const auto result = QJsonDocument::fromJson(data).object();
                withImages([this, result] { present(result); });
            });
            return;
        }
        const auto engine = qEnvironmentVariable("DWARFSCTL_ENGINE",
            QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(QStringLiteral("../libexec/dwarfsctl-engine")));
        auto *job = new QProcess(qApp);
        worker = job;
        QTimer::singleShot(remaining, Qt::PreciseTimer, job, [job] {
            if (job->state() != QProcess::NotRunning) job->kill();
        });
        job->setStandardErrorFile(QProcess::nullDevice());
        connect(job, &QProcess::finished, job, &QObject::deleteLater);
        connect(job, &QProcess::errorOccurred, job, [job](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) job->deleteLater();
        });
        connect(job, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) fail(i18n("Could not start the DwarFS reader."));
        });
        connect(job, &QProcess::finished, this, [this, job](int code, QProcess::ExitStatus status) {
            worker = nullptr;
            if (deadline.hasExpired()) return fail(i18n("Comparison timed out."));
            if (code || status != QProcess::NormalExit)
                return fail(i18n("Comparison failed. Check that both images are readable and intact."));
            const auto result = QJsonDocument::fromJson(job->readAllStandardOutput()).object();
            withImages([this, result] { present(result); });
        });
        job->start(engine, {QStringLiteral("compare"), images[0], images[1],
                            content ? QStringLiteral("content") : QStringLiteral("quick"), QString::number(offsets.last()),
                            filter->currentData().toString()});
    }

    void present(const QJsonObject &result)
    {
        const auto entries = result.value(QStringLiteral("entries"));
        int added = result.value(QStringLiteral("added")).toInt(-1);
        int removed = result.value(QStringLiteral("removed")).toInt(-1);
        int changed = result.value(QStringLiteral("changed")).toInt(-1);
        const auto more = result.value(QStringLiteral("truncated"));
        if (result.value(QStringLiteral("mode")).toString() != (content ? QLatin1String("content") : QLatin1String("quick"))
            || !entries.isArray() || !more.isBool() || added < 0 || removed < 0 || changed < 0
            || (more.toBool() && entries.toArray().isEmpty()))
            return fail(i18n("The reader returned an incomplete comparison."));
        const auto total = qint64(added) + removed + changed;
        const std::array<qint64, 4> counts{total, added, removed, changed};
        const auto visible = counts.at(filter->currentIndex());
        const auto end = offsets.last() + entries.toArray().size();
        if (entries.toArray().size() > 500 || end > visible || more.toBool() != (end < visible))
            return fail(i18n("The reader returned an incomplete comparison."));
        if (!more.toBool() && offsets.last() == 0 && filter->currentIndex() == 0)
            completeResult = result;
        if (!completeResult.isEmpty()) session.close();
        filter->setVisible(total > 0);
        closeButton->setText(i18n("Close"));
        progress->hide();
        summary->setText(total ? i18n("%1 added   ·   %2 removed   ·   %3 changed", added, removed, changed)
                               : content ? i18n("No differences found in the compared entries.")
                                         : i18n("No metadata differences found."));
        note->setText(content ? i18n("Compared file information and the contents of matching regular files.")
                              : i18n("File contents have not been verified. Files of the same size can still differ."));
        verify->setVisible(!content);
        for (const auto &value : entries.toArray()) {
            auto row = value.toObject();
            auto path = row.value(QStringLiteral("path")).toString();
            auto change = row.value(QStringLiteral("change")).toString();
            const bool add = change == QLatin1String("added"), remove = change == QLatin1String("removed");
            if (!path.startsWith(QLatin1Char('/')) || path == QLatin1String("/") ||
                (!add && !remove && change != QLatin1String("changed")))
                return fail(i18n("The reader returned an invalid file entry."));
            auto *item = new QTreeWidgetItem(tree, {add ? i18n("Added") : remove ? i18n("Removed") : i18n("Changed"),
                                                   path, describe(row.value(QStringLiteral("reasons")).toArray())});
            item->setToolTip(1, path.toHtmlEscaped());
            item->setToolTip(2, item->text(2));
            item->setData(0, Qt::UserRole, row.value(QStringLiteral("left")).toString());
            item->setData(1, Qt::UserRole, row.value(QStringLiteral("right")).toString());
        }
        if (!visible && total) note->setText(i18n("No differences match this filter."));
        tree->setVisible(visible > 0);
        side->setVisible(visible > 0);
        preview->setVisible(visible > 0);
        extractButton->setVisible(visible > 0);
        if (more.toBool() || offsets.size() > 1) {
            previous->show();
            previous->setEnabled(offsets.size() > 1);
            next->show();
            next->setEnabled(more.toBool());
            range->setText(i18n("%1–%2 of %3 differences", offsets.last() + 1, end, visible));
        }
    }

    void selectionChanged(bool chooseSource)
    {
        const auto items = tree->selectedItems();
        auto available = [&items](int index) {
            return !items.isEmpty() && std::all_of(items.begin(), items.end(), [index](auto *item) {
                const auto type = item->data(index, Qt::UserRole).toString();
                return type == QLatin1String("directory") || type == QLatin1String("file") || type == QLatin1String("link");
            });
        };
        int index = side->currentIndex();
        if (chooseSource && !available(index) && available(1-index)) {
            side->setCurrentIndex(1-index);
            return;
        }
        const bool valid = available(index);
        extractButton->setEnabled(valid);
        const bool canPreview = valid && items.size() == 1 && items.first()->data(index, Qt::UserRole) == QLatin1String("file")
            && (isPreviewPhoto(items.first()->text(1)) || isPreviewText(items.first()->text(1)));
        preview->setEnabled(canPreview);
        if (!items.isEmpty() && !valid)
            note->setText(i18n("Select items available in the same source image."));
        else if (std::any_of(items.begin(), items.end(), [index](auto *item) {
            return item->data(index, Qt::UserRole) == QLatin1String("directory");
        }))
            note->setText(i18n("Extracting a folder includes all its contents, even unchanged files."));
        else if (!progress->isVisible())
            note->setText(content ? i18n("Compared file information and the contents of matching regular files.")
                                  : i18n("File contents have not been verified. Files of the same size can still differ."));
    }

    void take(const QStringList &paths)
    {
        if (paths.isEmpty()) return;
        const int index = side->currentIndex();
        withImages([this, index, paths] {
            const auto send = extractFiles;
            const auto image = images[index];
            const auto identity = *identities[index];
            accept();
            send(image, paths, identity);
        });
    }

    void showPreview()
    {
        if (!preview->isEnabled() || tree->selectedItems().size() != 1) return;
        const int index = side->currentIndex();
        const auto path = tree->selectedItems().first()->text(1);
        withImages([this, index, path] {
            showPhotoPreview(this, images[index], {path}, path, *identities[index],
                             [this](const QString &member) { take({member}); });
        });
    }
};
} // namespace

void DwarfsManagerWindow::compareImages(const QString &left, const QString &right)
{
    auto *dialog = new Comparison(this, left, right, [this](const QString &image, const QStringList &paths, const Identity &identity) {
        startExtraction(paths, image, identity);
    });
    dialog->open();
}
