// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QStringList>

class QDialog;
namespace dwarfsplugin { class DwarfsctlJob; }

// The progress window is an independent top-level window. Neither the
// originating file manager nor the tray owns the running process.
class ImageOperation final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.quest.entropy.dwarfsctl.Operation1")
public:
    static ImageOperation *start(const QStringList &args, int timeout, bool integrated);
    Q_SCRIPTABLE void Show();
    Q_SCRIPTABLE void Cancel();
Q_SIGNALS:
    void created(const QString &file);
private:
    explicit ImageOperation(QDialog *dialog);
    void announce(bool active);
    QDialog *m_dialog;
    dwarfsplugin::DwarfsctlJob *m_job = nullptr;
    QString m_path;
    QString m_label;
};
