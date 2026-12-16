// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "fileidentity.h"
#include <QPointer>
#include <QStringList>
#include <QWidget>

class QAction;
class QLabel;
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
    QStringList previewPhotos() const;
    auto listedImageIdentity() const { return m_identity; }
    void setDefaultOpenAvailable(bool available) { m_defaultOpenAvailable = available; }
Q_SIGNALS:
    void selectionChanged();
    void fileActivated(const QString &innerPath);
    void defaultOpenRequested(const QString &innerPath);
private:
    void navigate(const QString &path, bool remember = true, const QString &reveal = {});
    void startSearch();
    void closeFind();
    void revealSelection();
    void load();
    void request();
    void cancel();
    void fail(const QString &message);
    void updateNavigation();
    std::optional<dwarfsctl_kde::FileIdentity> identity() const;
    QString m_image;
    std::optional<dwarfsctl_kde::FileIdentity> m_identity;
    QString m_directory = QStringLiteral("/");
    QStringList m_history;
    QString m_query;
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
