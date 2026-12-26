// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "fileidentity.h"
#include "readersession.h"
#include <QPointer>
#include <QDeadlineTimer>
#include <memory>
#include <QStringList>
#include <QWidget>

class QAction;
class QLabel;
class QComboBox;
class QLineEdit;
class ImageEntryModel;
class QSortFilterProxyModel;
class QToolButton;
class QTreeView;
namespace dwarfsplugin { class DwarfsctlJob; class BackendReadRetry; }

class ImageBrowserWidget final : public QWidget {
    Q_OBJECT
public:
    explicit ImageBrowserWidget(QWidget *parent = nullptr);
    ~ImageBrowserWidget() override;
    void setImage(const QString &path);
    QString imagePath() const { return m_image; }
    QString currentDirectory() const { return m_directory; }
    QStringList selectedPaths() const;
    // False while loading, after a failure, or if the image changed on disk.
    bool isReady() const;
    void setExtractAction(QAction *action);
    void showFind();
    QStringList previewPhotos() const { return previewFiles(false); }
    QStringList previewTexts() const { return previewFiles(true); }
    auto listedImageIdentity() const { return m_identity; }
    void setDefaultOpenAvailable(bool available);
Q_SIGNALS:
    void selectionChanged();
    void fileActivated(const QString &innerPath);
    void defaultOpenRequested(const QString &innerPath);
private:
    void navigate(const QString &path, bool remember = true, const QString &reveal = {});
    QStringList previewFiles(bool text) const;
    void startSearch();
    void closeFind();
    void revealSelection();
    void load();
    void request();
    void readEntries();
    void acceptEntries(const QJsonObject &details, bool searching);
    void cancel();
    ReaderSession m_reader;
    bool m_direct = false;
    void fail(const QString &message);
    void updateNavigation();
    struct ChangeWatch;
    std::shared_ptr<ChangeWatch> m_watch;
    QDeadlineTimer m_deadline{QDeadlineTimer::Forever};
    void checkImage(std::function<void()> next);
    QString m_image;
    std::optional<dwarfsctl_kde::FileIdentity> m_identity;
    QString m_directory = QStringLiteral("/");
    QStringList m_history;
    QString m_query;
    QString m_filter;
    QList<qint64> m_offsets;
    QComboBox *m_type;
    QToolButton *m_previousPage;
    QToolButton *m_nextPage;
    QString m_revealPath;
    dwarfsplugin::BackendReadRetry *m_readRetry = nullptr;
    quint64 m_generation = 0;
    bool m_ready = false;
    bool m_defaultOpenAvailable = false;
    QPointer<dwarfsplugin::DwarfsctlJob> m_job;
    QTreeView *m_view;
    ImageEntryModel *m_model;
    QSortFilterProxyModel *m_proxy;
    QLineEdit *m_path;
    QLabel *m_state;
    QToolButton *m_back;
    QToolButton *m_up;
    QToolButton *m_retry;
    QToolButton *m_extract;
    QToolButton *m_find;
    QWidget *m_findBar;
    QLineEdit *m_findText;
    QLabel *m_findError;
    QToolButton *m_reveal;
};
