// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "integrityhistory.h"
#include <KLocalizedString>
#include <QAction>
#include <QEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>

namespace dwarfsctl_kde {
class IntegritySummary final : public QWidget {
public:
    explicit IntegritySummary(QWidget *parent, QAction *verify = nullptr)
        : QWidget(parent), m_verify(verify)
    {
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        m_label->setObjectName(QStringLiteral("integritySummary"));
        m_label->setWordWrap(true);
        m_label->setTextFormat(Qt::PlainText);
        layout->addWidget(m_label, 1);
        m_view->hide();
        if (verify) {
            layout->addWidget(m_view);
            connect(m_view, &QPushButton::clicked, this, [this] { showHistory(); });
        }
    }

    void setImage(const QString &path)
    {
        if (m_path != path) {
            m_path = path;
            m_label->clear();
            m_view->hide();
        }
        if (path.isEmpty()) return;
        if (m_busy) { m_pending = true; return; }
        m_busy = true;
        historyTask(this, [path] { return readIntegrityHistory(path); }, [this, path](const IntegrityHistory &h) {
            m_busy = false;
            if (std::exchange(m_pending, false)) { setImage(m_path); return; }
            if (path != m_path) return;
            m_history = h;
            m_view->setVisible(m_verify && !h.records.isEmpty());
            if (!h.enabled) m_label->setText(i18n("History unavailable or turned off"));
            else if (h.records.isEmpty()) m_label->setText(i18n("No recorded checks"));
            else m_label->setText(describe(h.records.first().toObject(), true));
        });
    }

private:
    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::WindowActivate && !m_path.isEmpty()) setImage(m_path);
        return QWidget::event(event);
    }

    QString describe(const QJsonObject &row, bool summary) const
    {
        const auto time = QDateTime::fromString(row.value(QStringLiteral("time")).toString(), Qt::ISODateWithMs);
        const auto result = row.value(QStringLiteral("result")).toString();
        const bool current = !m_history.identity.isEmpty() && row.value(QStringLiteral("identity")).toString() == m_history.identity;
        if (summary && !current)
            return m_history.identity.isEmpty() ? i18n("Image unavailable") : i18n("Image changed since last check");
        const auto status = result == QLatin1String("passed") ? i18n("Passed")
            : result == QLatin1String("failed") ? i18n("Check failed")
            : result == QLatin1String("cancelled") ? i18n("Cancelled") : i18n("Incomplete");
        const auto text = i18nc("Integrity check result and local time", "%1 · %2", status,
                               QLocale().toString(time.toLocalTime(), QLocale::ShortFormat));
        return current ? text : i18n("%1 (previous image)", text);
    }

    void showHistory()
    {
        QDialog dialog(this);
        dialog.setWindowTitle(i18n("Integrity Check History"));
        auto *layout = new QVBoxLayout(&dialog);
        auto *name = new QLabel(&dialog);
        name->setTextFormat(Qt::PlainText);
        name->setText(QFileInfo(m_path).fileName());
        name->setWordWrap(true);
        layout->addWidget(name);
        for (const auto &row : std::as_const(m_history.records))
            layout->addWidget(new QLabel(describe(row.toObject(), false), &dialog));
        auto *note = new QLabel(i18n("Checks test for damage. They do not verify who created the image."), &dialog);
        note->setWordWrap(true);
        layout->addWidget(note);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
        auto *check = buttons->addButton(i18n("Check Again…"), QDialogButtonBox::ActionRole);
        check->setEnabled(m_verify->isEnabled());
        connect(check, &QPushButton::clicked, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        const auto path = m_path;
        if (dialog.exec() == QDialog::Accepted && path == m_path && m_verify->isEnabled()) m_verify->trigger();
    }

    QAction *m_verify;
    QLabel *m_label = new QLabel(this);
    QPushButton *m_view = new QPushButton(i18n("View History…"), this);
    QString m_path;
    IntegrityHistory m_history;
    bool m_busy = false, m_pending = false;
};
}
