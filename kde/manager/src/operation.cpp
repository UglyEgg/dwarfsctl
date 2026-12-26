// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "operation.h"
#include "buildfeedback.h"
#include "extractionfeedback.h"
#include "dwarfsctljob.h"
#include <KLocalizedString>
#include <KUiServerV2JobTracker>
#include <QApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusServiceWatcher>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QPushButton>
#include <QUrl>
#include <QUuid>

using namespace dwarfsplugin;

static const QString tray = QStringLiteral("org.quest.entropy.dwarfsctl.Tray");

ImageOperation::ImageOperation(QDialog *dialog)
    : QObject(dialog), m_dialog(dialog)
{
}

void ImageOperation::announce(bool active)
{
    if (m_path.isEmpty()) return;
    auto request = QDBusMessage::createMethodCall(tray, QStringLiteral("/org/quest/entropy/dwarfsctl/Tray"),
                                                  tray, QStringLiteral("UpdateOperation"));
    request.setAutoStartService(false);
    request << m_path << (active ? m_label : QString{});
    QDBusConnection::sessionBus().call(request, QDBus::NoBlock);
}

void ImageOperation::Show()
{
    m_dialog->showNormal();
    m_dialog->raise();
    m_dialog->activateWindow();
}

void ImageOperation::Cancel()
{
    if (m_job) m_job->kill(KJob::EmitResult);
}

ImageOperation *ImageOperation::start(const QStringList &args, int timeout, bool integrated)
{
    const bool build = args.value(0) == QLatin1String("build");
    const auto output = args.value(2);
    const auto name = QFileInfo(output).fileName();
    auto *creation = build ? new BuildFeedback(output) : nullptr;
    auto *extraction = build ? nullptr : new ExtractionFeedback(output, args.size() > 3);
    QDialog *dialog = build ? static_cast<QDialog *>(creation) : extraction;
    dialog->hide();
    dialog->setWindowModality(Qt::NonModal);
    dialog->setWindowFlags(Qt::Window | Qt::WindowMinimizeButtonHint | Qt::WindowCloseButtonHint | Qt::WindowTitleHint);
    auto *op = new ImageOperation(dialog);
    op->m_label = build ? i18n("Creating %1", name) : i18n("Extracting %1", name);
    dialog->setWindowTitle(op->m_label);
    auto *job = new DwarfsctlJob({op->m_label, args, timeout, false}, op);
    op->m_job = job;

    auto *background = dialog->findChild<QDialogButtonBox *>()->addButton(
        i18n("Run in Background"), QDialogButtonBox::ActionRole);
    connect(background, &QPushButton::clicked, dialog, &QWidget::showMinimized);
    connect(job, &DwarfsctlJob::cancellationPending, dialog, [=] {
        background->setEnabled(false);
        if (creation) creation->cancelling();
        else extraction->cancelling();
    });
    if (creation) {
        connect(job, &DwarfsctlJob::buildMetrics, creation, &BuildFeedback::progressSample);
        connect(job, &DwarfsctlJob::buildPhase, creation, &BuildFeedback::phase);
        connect(creation, &BuildFeedback::cancelRequested, op, &ImageOperation::Cancel);
    } else {
        connect(extraction, &ExtractionFeedback::cancelRequested, op, &ImageOperation::Cancel);
    }
    if (integrated) {
        auto bus = QDBusConnection::sessionBus();
        const QString path = QStringLiteral("/Operations/j") + QUuid::createUuid().toString(QUuid::Id128);
        if (bus.registerObject(path, op, QDBusConnection::ExportScriptableInvokables)) {
            op->m_path = path;
            auto *watch = new QDBusServiceWatcher(tray, bus, QDBusServiceWatcher::WatchForRegistration, op);
            connect(watch, &QDBusServiceWatcher::serviceRegistered, op, [op] { op->announce(true); });
            op->announce(true);
        }
        static auto *tracker = new KUiServerV2JobTracker(qApp);
        job->setProperty("destUrl", QUrl::fromLocalFile(output));
        tracker->registerJob(job);
        job->trackOperation();
    }
    connect(job, &KJob::result, op, [=] {
        op->m_job = nullptr;
        op->announce(false);
        if (!op->m_path.isEmpty()) {
            QDBusConnection::sessionBus().unregisterObject(op->m_path);
            op->m_path.clear();
        }
        background->hide();
        const auto env = job->envelope();
        if (job->error() == KJob::KilledJobError) {
            if (creation) creation->cancelled();
            else extraction->cancelled();
        } else if (job->error()) {
            const auto message = env.error.message.isEmpty() ? job->errorText() : env.error.message;
            if (creation) creation->failed(message, env);
            else extraction->failed(message, env);
        } else if (creation) {
            creation->complete(env);
            if (!dialog->isMinimized()) Q_EMIT op->created(output);
        } else {
            extraction->complete(env);
        }
        if (dialog->isMinimized()) QApplication::alert(dialog);
    });
    dialog->show();
    job->start();
    return op;
}
