// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "photopreview.h"
#include "dwarfsctljob.h"

#include <KLocalizedString>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImageIOHandler>
#include <QImageReader>
#include <QLabel>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <memory>

bool isPreviewPhoto(const QString &path)
{
    const auto suffix = QFileInfo(path).suffix().toLower();
    return suffix == QLatin1String("jpeg") || suffix == QLatin1String("jpg") || suffix == QLatin1String("png");
}

namespace {
constexpr auto maxFileBytes = 32 * 1024 * 1024;
constexpr auto maxPixels = 40'000'000;
constexpr auto previewEdge = 1600;

struct DecodedPhoto {
    QImage image;
    QSize dimensions;
    QString error;
};

DecodedPhoto decodePhoto(const QString &file)
{
    QFile input(file);
    if (!input.open(QIODevice::ReadOnly))
        return {{}, {}, i18n("This photo could not be read.")};
    const auto header = input.peek(8);
    QByteArray format;
    if (header.startsWith(QByteArray::fromHex("ffd8ff"))) format = "jpeg";
    else if (header == QByteArray::fromHex("89504e470d0a1a0a")) format = "png";
    else return {{}, {}, i18n("This file is not a readable JPEG or PNG photo.")};
    QImageReader reader(&input, format);
    reader.setAutoDetectImageFormat(false);
    reader.setAutoTransform(true);
    const auto size = reader.size();
    if (!size.isValid() || size.isEmpty() || qint64(size.width()) * size.height() > maxPixels)
        return {{}, {}, i18n("The photo is damaged or exceeds the preview size limit.")};
    if (size.width() > previewEdge || size.height() > previewEdge)
        reader.setScaledSize(size.scaled(previewEdge, previewEdge, Qt::KeepAspectRatio));
    const auto transform = reader.transformation();
    auto image = reader.read();
    if (image.isNull()) return {{}, {}, i18n("This photo could not be decoded.")};
    return {std::move(image), (transform & QImageIOHandler::TransformationRotate90) ? size.transposed() : size, {}};
}

class PhotoPreview final : public QDialog {
public:
    PhotoPreview(QWidget *parent, QString image, QStringList photos, int index,
                 dwarfsctl_kde::FileIdentity identity, std::function<void(const QString &)> extract)
        : QDialog(parent), m_image(std::move(image)), m_photos(std::move(photos)), m_identity(identity)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(i18n("Photo Preview"));
        resize(760, 560);
        auto *layout = new QVBoxLayout(this);
        m_name = new QLabel(this);
        m_name->setTextFormat(Qt::PlainText);
        m_name->setWordWrap(true);
        layout->addWidget(m_name);
        m_view = new QLabel(this);
        m_view->setTextFormat(Qt::PlainText);
        m_view->setWordWrap(true);
        m_view->setAlignment(Qt::AlignCenter);
        m_view->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        m_view->setMinimumSize(240, 160);
        layout->addWidget(m_view, 1);
        m_details = new QLabel(this);
        layout->addWidget(m_details);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
        m_previous = buttons->addButton(i18n("Previous"), QDialogButtonBox::ActionRole);
        m_next = buttons->addButton(i18n("Next"), QDialogButtonBox::ActionRole);
        auto *extractButton = buttons->addButton(i18n("Extract Photo…"), QDialogButtonBox::ActionRole);
        connect(extractButton, &QPushButton::clicked, this, [this, parent, extract = std::move(extract)] {
            if (!imageUnchanged()) {
                m_photo = {};
                m_details->clear();
                m_view->setText(i18n("The DwarFS image changed. Close the preview and browse it again."));
                return;
            }
            const auto path = m_photos.at(m_requested);
            // The destination picker belongs to Utility, after the preview has closed.
            QMetaObject::invokeMethod(parent, [extract, path] { extract(path); }, Qt::QueuedConnection);
            accept();
        });
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(m_previous, &QPushButton::clicked, this, [this] { select(m_requested - 1); });
        connect(m_next, &QPushButton::clicked, this, [this] { select(m_requested + 1); });
        auto *left = new QShortcut(QKeySequence(Qt::Key_Left), this);
        auto *right = new QShortcut(QKeySequence(Qt::Key_Right), this);
        connect(left, &QShortcut::activated, m_previous, &QPushButton::click);
        connect(right, &QShortcut::activated, m_next, &QPushButton::click);
        connect(this, &QDialog::finished, this, [this] { stop(); });
        select(index);
    }

    ~PhotoPreview() override { stop(); }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QDialog::resizeEvent(event);
        render();
    }

private:
    void stop()
    {
        if (m_closed) return;
        m_closed = true;
        if (m_job) m_job->kill(KJob::Quietly);
        if (m_decode) m_decode->cancel();
    }

    void select(int index)
    {
        if (index < 0 || index >= m_photos.size() || index == m_requested) return;
        m_requested = index;
        m_name->setText(QFileInfo(m_photos.at(index)).fileName());
        m_previous->setEnabled(index > 0);
        m_next->setEnabled(index + 1 < m_photos.size());
        m_details->clear();
        m_photo = {};
        m_view->setText(i18n("Loading photo…"));
        if (m_job) m_job->kill(KJob::EmitResult);
        if (!m_job && !m_decode) load();
    }

    bool imageUnchanged() const
    {
        return m_identity == dwarfsctl_kde::fileIdentity(m_image);
    }

    void load()
    {
        if (!imageUnchanged()) {
            m_view->setText(i18n("The DwarFS image changed. Close the preview and browse it again."));
            return;
        }
        auto temp = std::make_shared<QTemporaryDir>();
        if (!temp->isValid()) {
            m_view->setText(i18n("Could not create temporary storage for the preview."));
            return;
        }
        const auto file = temp->filePath(QStringLiteral("photo"));
        const int index = m_requested;
        const auto path = m_photos.at(index);
        auto *job = new dwarfsplugin::DwarfsctlJob(
            {i18n("Read Photo"), {QStringLiteral("cat"), m_image, path, file,
                                 QStringLiteral("--max-bytes"), QString::number(maxFileBytes)},
             15000, false, dwarfsplugin::DwarfsctlJob::OutputFormat::Json, 65536},
            QCoreApplication::instance());
        m_job = job;
        // Keep the private output directory alive until subprocess cleanup completes,
        // even if the preview window closes.
        connect(job, &KJob::result, job, [temp] {});
        connect(job, &KJob::result, this, [this, job, index, file, temp] {
            m_job = nullptr;
            if (m_closed) return;
            if (index != m_requested || job->error() == KJob::KilledJobError) {
                load();
                return;
            }
            if (job->error()) {
                m_view->setText(i18n("This photo could not be read. Preview supports files up to 32 MiB."));
                return;
            }
            if (!imageUnchanged()) {
                load();
                return;
            }
            decode(index, file, temp);
        });
        job->start();
    }

    void decode(int index, const QString &file, const std::shared_ptr<QTemporaryDir> &temp)
    {
        static QThreadPool pool;
        pool.setMaxThreadCount(1);
        m_decode = new QFutureWatcher<DecodedPhoto>(this);
        connect(m_decode, &QFutureWatcher<DecodedPhoto>::finished, this, [this, index] {
            auto *watcher = m_decode;
            m_decode = nullptr;
            watcher->deleteLater();
            if (m_closed) return;
            if (index != m_requested || !imageUnchanged()) {
                load();
                return;
            }
            auto photo = watcher->result();
            if (photo.image.isNull()) {
                m_view->setText(photo.error);
                return;
            }
            m_photo = std::move(photo.image);
            m_details->setText(i18n("%1 × %2 pixels", photo.dimensions.width(), photo.dimensions.height()));
            render();
        });
        m_decode->setFuture(QtConcurrent::run(&pool, [file, temp] { return decodePhoto(file); }));
    }

    void render()
    {
        if (!m_photo.isNull()) {
            const auto target = m_photo.size().boundedTo(m_view->contentsRect().size());
            m_view->setPixmap(QPixmap::fromImage(m_photo.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
        }
    }

    QString m_image;
    QStringList m_photos;
    dwarfsctl_kde::FileIdentity m_identity;
    int m_requested = -1;
    bool m_closed = false;
    QLabel *m_name = nullptr;
    QLabel *m_view = nullptr;
    QLabel *m_details = nullptr;
    QPushButton *m_previous = nullptr;
    QPushButton *m_next = nullptr;
    QImage m_photo;
    QPointer<dwarfsplugin::DwarfsctlJob> m_job;
    QFutureWatcher<DecodedPhoto> *m_decode = nullptr;
};
}

void showPhotoPreview(QWidget *parent, const QString &image, const QStringList &photos, const QString &path,
                      dwarfsctl_kde::FileIdentity identity, std::function<void(const QString &)> extract)
{
    const auto index = photos.indexOf(path);
    if (index >= 0) (new PhotoPreview(parent, image, photos, index, identity, std::move(extract)))->open();
}
