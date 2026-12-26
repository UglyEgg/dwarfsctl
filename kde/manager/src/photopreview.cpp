// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "photopreview.h"
#include "identityprobe.h"
#include "readersession.h"
#include <QBuffer>
#include <QElapsedTimer>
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
#include <QPlainTextEdit>
#include <QFontDatabase>
#include <QStringDecoder>
#include <QSet>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <memory>

bool isPreviewText(const QString &path)
{
    static const QSet<QString> extensions{
        QStringLiteral("txt"), QStringLiteral("md"), QStringLiteral("log"), QStringLiteral("csv"),
        QStringLiteral("ini"), QStringLiteral("json"), QStringLiteral("xml"), QStringLiteral("toml"),
        QStringLiteral("yaml"), QStringLiteral("yml"), QStringLiteral("conf"), QStringLiteral("rst")};
    const QFileInfo info(path);
    const auto name = info.fileName().toLower();
    return extensions.contains(info.suffix().toLower()) || name == QLatin1String("readme")
        || name == QLatin1String("license") || name == QLatin1String("changelog");
}

bool isPreviewPhoto(const QString &path)
{
    const auto suffix = QFileInfo(path).suffix().toLower();
    static const auto formats = QImageReader::supportedImageFormats();
    if (suffix == QLatin1String("webp") || suffix == QLatin1String("gif") || suffix == QLatin1String("bmp"))
        return formats.contains(suffix.toLatin1());
    return suffix == QLatin1String("jpeg") || suffix == QLatin1String("jpg") || suffix == QLatin1String("png");
}

namespace {
constexpr auto maxTextBytes = 256 * 1024;
constexpr auto maxFileBytes = 32 * 1024 * 1024;
constexpr auto maxPixels = 40'000'000;
constexpr auto previewEdge = 1600;

struct DecodedPhoto {
    QImage image;
    QSize dimensions;
    QString error;
    QString text = {};
};

DecodedPhoto decodePhoto(QIODevice &input)
{
    if (!input.open(QIODevice::ReadOnly))
        return {{}, {}, i18n("This photo could not be read.")};
    const auto header = input.peek(12);
    QByteArray format;
    if (header.startsWith(QByteArray::fromHex("ffd8ff"))) format = "jpeg";
    else if (header.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))) format = "png";
    else if (header.startsWith("RIFF") && header.mid(8) == "WEBP") format = "webp";
    else if (header.startsWith("GIF87a") || header.startsWith("GIF89a")) format = "gif";
    else if (header.startsWith("BM")) format = "bmp";
    else return {{}, {}, i18n("This file is not a supported image.")};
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

DecodedPhoto decodeText(QIODevice &input)
{
    if (!input.open(QIODevice::ReadOnly)) return {{}, {}, i18n("Could not read this text file.")};
    const auto bytes = input.read(maxTextBytes + 1);
    if (bytes.size() > maxTextBytes || !input.atEnd())
        return {{}, {}, i18n("Text preview supports files up to 256 KiB.")};
    QStringDecoder utf8(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString text = utf8(bytes);
    if (utf8.hasError() || text.contains(QChar::Null))
        return {{}, {}, i18n("This file is not UTF-8 plain text.")};
    return {{}, {}, {}, text};
}

class PhotoPreview final : public QDialog {
public:
    PhotoPreview(QWidget *parent, QString image, QStringList photos, int index,
                 dwarfsctl_kde::FileIdentity identity, std::function<void(const QString &)> extract)
        : QDialog(parent), m_image(std::move(image)), m_photos(std::move(photos)), m_identity(identity)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        m_isText = isPreviewText(m_photos.at(index));
        setWindowTitle(m_isText ? i18n("Text Preview") : i18n("Photo Preview"));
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
        if (m_isText) {
            m_text = new QPlainTextEdit(this);
            m_text->setReadOnly(true);
            m_text->setLineWrapMode(QPlainTextEdit::NoWrap);
            m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
            m_text->setAccessibleName(i18n("File contents"));
            m_text->hide();
            layout->addWidget(m_text, 1);
        }
        m_details = new QLabel(this);
        layout->addWidget(m_details);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
        m_previous = buttons->addButton(i18n("Previous"), QDialogButtonBox::ActionRole);
        m_next = buttons->addButton(i18n("Next"), QDialogButtonBox::ActionRole);
        auto *extractButton = buttons->addButton(m_isText ? i18n("Extract File…") : i18n("Extract Photo…"), QDialogButtonBox::ActionRole);
        connect(extractButton, &QPushButton::clicked, this, [this, parent, extract = std::move(extract)] {
            const auto index = m_requested;
            const auto path = m_photos.at(index);
            checkImage(index, [this, parent, extract, path] {
                QMetaObject::invokeMethod(parent, [extract, path] { extract(path); }, Qt::QueuedConnection);
                accept();
            }, false);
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
        m_reader.close();
        if (m_job) m_job->kill(KJob::Quietly);
        if (m_decode) m_decode->cancel();
    }

    void select(int index)
    {
        if (index < 0 || index >= m_photos.size() || index == m_requested) return;
        ++m_generation;
        m_latency.start();
        m_requested = index;
        m_name->setText(QFileInfo(m_photos.at(index)).fileName());
        m_previous->setEnabled(index > 0);
        m_next->setEnabled(index + 1 < m_photos.size());
        m_details->clear();
        m_photo = {};
        if (m_text) { m_text->clear(); m_text->hide(); }
        m_view->show();
        m_view->setText(m_isText ? i18n("Loading text…") : i18n("Loading photo…"));
        m_reader.supersede();
        if (m_job) m_job->kill(KJob::EmitResult);
        if (!m_job && !m_decode && !m_reader.busy()) load();
    }

    void checkImage(int index, std::function<void()> ready, bool reload = true)
    {
        if (reload) m_checking = true;
        dwarfsctl_kde::probeImages(this, {m_image, {}}, [this, index, ready, reload](const auto &checked) {
            if (m_closed) return;
            if (reload) m_checking = false;
            if (index != m_requested) {
                if (reload) load();
                return;
            }
            if (checked[0] != m_identity) {
                if (m_text) m_text->hide();
                m_view->show();
                m_photo = {};
                m_details->clear();
                m_view->setText(i18n("Could not confirm the image is unchanged. Close the preview and try again."));
                return;
            }
            ready();
        });
    }

    ReaderSession m_reader;
    bool m_direct = ReaderSession::enabled();
    quint64 m_generation = 0;
    QElapsedTimer m_latency;

    void trace(const char *phase)
    {
        if (qEnvironmentVariableIntValue("DWARFSCTL_PREVIEW_TIMING") == 1)
            qInfo() << "preview-us" << m_generation << phase << m_latency.nsecsElapsed() / 1000;
    }

    bool m_checking = false;
    void load()
    {
        if (!m_checking) checkImage(m_requested, [this] { readFile(); });
    }

    void readFile()
    {
        trace("identity");
        const int remaining = 15000 - int(m_latency.elapsed());
        if (remaining <= 0) return showReadError();
        if (m_direct) {
            const int index = m_requested;
            m_reader.request({QStringLiteral("preview-session-v1"), m_image}, {m_photos.at(index)},
                             m_isText ? maxTextBytes : maxFileBytes, remaining,
                          [this, index, generation = m_generation](ReaderSession::Status status, QByteArray data) {
                if (m_closed) return;
                if (status == ReaderSession::Status::Failed) {
                    trace("fallback");
                    m_direct = false;
                }
                if (!m_direct || generation != m_generation) {
                    load();
                    return;
                }
                trace("session-read");
                if (status != ReaderSession::Status::Ready) {
                    showReadError();
                    return;
                }
                checkImage(index, [this, index, data = std::move(data)] {
                    decode(index, {}, {}, data);
                });
            });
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
            {i18n("Read Preview"), {QStringLiteral("cat"), m_image, path, file,
                                 QStringLiteral("--max-bytes"), QString::number(m_isText ? maxTextBytes : maxFileBytes)},
             remaining, false, dwarfsplugin::DwarfsctlJob::OutputFormat::Json, 65536},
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
                showReadError();
                return;
            }
            trace("read");
            checkImage(index, [this, index, file, temp] { decode(index, file, temp); });
        });
        job->start();
    }

    void showReadError()
    {
        m_view->setText(m_isText ? i18n("Could not read this file. Text preview supports up to 256 KiB.")
                                 : i18n("This photo could not be read. Preview supports files up to 32 MiB."));
    }

    void decode(int index, const QString &file, const std::shared_ptr<QTemporaryDir> &temp, QByteArray data = {})
    {
        trace("decode-start");
        static QThreadPool pool;
        pool.setMaxThreadCount(1);
        m_decode = new QFutureWatcher<DecodedPhoto>(this);
        connect(m_decode, &QFutureWatcher<DecodedPhoto>::finished, this, [this, index] {
            auto *watcher = m_decode;
            m_decode = nullptr;
            watcher->deleteLater();
            if (m_closed) return;
            if (index != m_requested) {
                load();
                return;
            }
            trace("decoded");
            checkImage(index, [this, photo = watcher->result()] {
                trace("validated");
                display(photo);
                trace("display");
            });
        });
        m_decode->setFuture(QtConcurrent::run(&pool, [file, temp, data = std::move(data), text = m_isText]() mutable {
            if (temp) {
                QFile input(file);
                auto result = text ? decodeText(input) : decodePhoto(input);
                if (text && input.error() != QFile::NoError)
                    return DecodedPhoto{{}, {}, i18n("Could not read this text file.")};
                return result;
            }
            QBuffer input(&data);
            return text ? decodeText(input) : decodePhoto(input);
        }));
    }

    void display(DecodedPhoto photo)
    {
        if (m_text && photo.error.isEmpty()) {
            m_view->hide();
            m_text->setPlainText(photo.text);
            m_text->show();
            m_text->setFocus();
            m_details->setText(photo.text.isEmpty() ? i18n("Empty file") : i18n("UTF-8 plain text"));
            return;
        }
        if (photo.image.isNull()) {
            m_view->setText(photo.error);
            return;
        }
        m_photo = std::move(photo.image);
        m_details->setText(i18n("%1 × %2 pixels", photo.dimensions.width(), photo.dimensions.height()));
        render();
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
    bool m_isText = false;
    QPlainTextEdit *m_text = nullptr;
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
