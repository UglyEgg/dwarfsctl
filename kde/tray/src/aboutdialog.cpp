// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "aboutdialog.h"
#include "backendquery.h"
#include "uipresentation.h"

#include <KLocalizedString>
#include <KPageWidgetItem>

#include <QDialogButtonBox>
#include <QDesktopServices>
#include <QFile>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPixmap>
#include <QScrollArea>
#include <QTextBrowser>
#include <QTextDocument>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#ifndef DWARFSCTL_PLUGIN_VERSION
#define DWARFSCTL_PLUGIN_VERSION "(unknown)"
#endif

namespace {

QString resourceText(const QString &path, const QString &fallback)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : fallback;
}

QLabel *wrappedLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextBrowserInteraction);
    label->setOpenExternalLinks(true);
    return label;
}

QFrame *separator(QWidget *parent)
{
    auto *line = new QFrame(parent);
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    return line;
}

QScrollArea *scrollPage(QWidget *content, QWidget *parent)
{
    auto *scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content);
    return scroll;
}

void showAsciiEasterEgg(QWidget *parent)
{
    static const QString art = QStringLiteral(
        "     ___                  ___ ___\n"
        "    |   \\__ __ ____ _ _ _| __/ __|\n"
        "    | |) \\ V  V / _` | '_| _|\\__ \\ \n"
        "    |___/ \\_/\\_/\\__,_|_| |_| |___/\n"
        "\n"
        "         Deduplicating Warp-speed\n"
        "      Advanced Read-only File System\n"
        "         by Marcus Holland-Moritz\n");

    auto *window = new QWidget(parent, Qt::Tool);
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->setWindowTitle(i18n("DwarFS"));

    auto *layout = new QVBoxLayout(window);
    auto *label = new QLabel(window);
    label->setTextFormat(Qt::RichText);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    label->setAlignment(Qt::AlignHCenter);
    label->setText(QStringLiteral("<pre>%1</pre>").arg(art.toHtmlEscaped()));
    layout->addWidget(label);

    auto *close = new QDialogButtonBox(QDialogButtonBox::Close, window);
    QObject::connect(close, &QDialogButtonBox::rejected, window, &QWidget::close);
    layout->addWidget(close);
    window->show();
}

QWidget *creditRow(const QString &iconName,
                   const QString &title,
                   const QString &description,
                   QWidget *parent)
{
    auto *row = new QWidget(parent);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 4, 0, 4);
    layout->setSpacing(12);

    auto *icon = new QLabel(row);
    icon->setPixmap(QIcon::fromTheme(iconName).pixmap(32, 32));
    icon->setFixedSize(36, 36);
    icon->setAlignment(Qt::AlignCenter);
    layout->addWidget(icon, 0, Qt::AlignTop);

    auto *copy = new QVBoxLayout();
    copy->setContentsMargins(0, 0, 0, 0);
    copy->setSpacing(2);
    copy->addWidget(wrappedLabel(QStringLiteral("<b>%1</b>").arg(title), row));
    copy->addWidget(wrappedLabel(description, row));
    layout->addLayout(copy, 1);
    return row;
}

QTextBrowser *documentPage(const QString &markdown, QWidget *parent)
{
    auto *browser = new QTextBrowser(parent);
    browser->setReadOnly(true);
    browser->setOpenExternalLinks(true);
    browser->setMarkdown(markdown);
    return browser;
}

QToolButton *artworkLinkButton(const QString &resourcePath,
                              const QString &toolTip,
                              const QString &accessibleName,
                              QWidget *parent)
{
    auto *button = new QToolButton(parent);
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(toolTip);
    button->setAccessibleName(accessibleName);
    const QPixmap artwork(resourcePath);
    if (artwork.isNull()) {
        button->setText(accessibleName);
    } else {
        button->setFixedSize(52, 52);
        button->setIcon(QIcon(artwork));
        button->setIconSize(QSize(32, 32));
    }
    return button;
}

} // namespace

AboutDialog::AboutDialog(QWidget *parent)
    : KPageDialog(parent)
{
    setWindowTitle(i18n("About DwarFSctl"));
    setFaceType(KPageDialog::Tabbed);
    setStandardButtons(QDialogButtonBox::Close);
    resize(720, 580);
    setMinimumSize(620, 480);

    auto *aboutContent = new QWidget(this);
    auto *root = new QVBoxLayout(aboutContent);
    root->setContentsMargins(dwarfsctl_kde::contentMargins(aboutContent));
    root->setSpacing(2 * dwarfsctl_kde::layoutSpacing(aboutContent));

    auto *hero = new QGridLayout();
    hero->setContentsMargins(0, 0, 0, 0);
    hero->setHorizontalSpacing(24);
    hero->setVerticalSpacing(0);

    auto *artButton = new QToolButton(aboutContent);
    artButton->setAutoRaise(true);
    artButton->setAccessibleName(i18n("DwarFSctl artwork"));
    artButton->setToolTip(i18n("Show the DwarFS banner"));
    artButton->setCursor(Qt::PointingHandCursor);
    artButton->setFixedSize(184, 184);
    const QPixmap artwork(QStringLiteral(":/dwarfsctl/dwarfsctl_about.png"));
    if (!artwork.isNull()) {
        artButton->setIcon(QIcon(artwork));
        artButton->setIconSize(QSize(176, 176));
    }
    QObject::connect(artButton, &QToolButton::clicked, this, [this] {
        showAsciiEasterEgg(this);
    });
    hero->addWidget(artButton, 0, 0, 1, 1, Qt::AlignTop | Qt::AlignHCenter);

    auto *identity = new QVBoxLayout();
    identity->setContentsMargins(0, 2, 0, 0);
    identity->setSpacing(8);

    auto *title = new QLabel(i18n("DwarFSctl"), aboutContent);
    QFont brandFont = title->font();
    brandFont.setPointSizeF(brandFont.pointSizeF() * 1.7);
    brandFont.setBold(true);
    title->setFont(brandFont);
    identity->addWidget(title);

    identity->addWidget(wrappedLabel(i18n("<b>DwarFS images, at home in KDE Plasma.</b>"), aboutContent));
    identity->addWidget(wrappedLabel(
        i18n("Create, browse, mount, and extract compressed filesystem images with DwarFS Utility and Dolphin."),
        aboutContent));
    auto *linkRow = new QHBoxLayout();
    linkRow->setContentsMargins(0, 4, 0, 0);
    linkRow->setSpacing(6);
    const auto addLink = [this, linkRow, aboutContent](const QString &artwork, const QString &tooltip,
                                                       const QString &accessibleName, const QUrl &url) {
        auto *button = artworkLinkButton(artwork, tooltip, accessibleName, aboutContent);
        linkRow->addWidget(button);
        connect(button, &QToolButton::clicked, this, [url] { QDesktopServices::openUrl(url); });
    };
    addLink(QStringLiteral(":/dwarfsctl/homepage-icon.png"),
            i18n("Visit the DwarFSctl homepage"),
            i18n("Project homepage"),
            QUrl(QStringLiteral("https://dwfs.entropy.quest/")));
    addLink(QStringLiteral(":/dwarfsctl/repository-icon.png"),
            i18n("Open the DwarFSctl project on GitHub"),
            i18n("GitHub project"),
            QUrl(QStringLiteral("https://github.com/UglyEgg/dwarfsctl")));
    addLink(QStringLiteral(":/dwarfsctl/opendesktop-icon.png"),
            i18n("Open the DwarFSctl listing on OpenDesktop"),
            i18n("OpenDesktop listing"),
            QUrl(QStringLiteral("https://www.opendesktop.org/p/2381869/")));
    auto *licenseButton = artworkLinkButton(
        QStringLiteral(":/dwarfsctl/gplv3plus-icon.png"),
        i18n("View the GPLv3+ license"),
        i18n("GPLv3+ license"),
        aboutContent);
    linkRow->addWidget(licenseButton);
    linkRow->addStretch(1);
    identity->addLayout(linkRow);
    identity->addStretch(1);
    hero->addLayout(identity, 0, 1);
    hero->setColumnStretch(1, 1);
    root->addLayout(hero);

    auto *versionsBox = new QGroupBox(i18n("Version information"), aboutContent);
    auto *versions = new QFormLayout(versionsBox);
    versions->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    versions->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    auto *versionRow = new QWidget(versionsBox);
    auto *versionLayout = new QHBoxLayout(versionRow);
    versionLayout->setContentsMargins(0, 0, 0, 0);
    auto *backendVersion = new QLabel(i18n("Checking…"), versionRow);
    backendVersion->setObjectName(QStringLiteral("backendVersion"));
    backendVersion->setTextFormat(Qt::PlainText);
    backendVersion->setWordWrap(true);
    auto *versionRetry = new QToolButton(versionRow);
    versionRetry->setObjectName(QStringLiteral("backendVersionRetry"));
    versionRetry->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh")));
    versionRetry->setToolTip(i18n("Check the command-line version again"));
    versionLayout->addWidget(backendVersion, 1);
    versionLayout->addWidget(versionRetry);
    auto loadVersion = [versionsBox, backendVersion, versionRetry] {
        versionRetry->setEnabled(false);
        backendVersion->setText(i18n("Checking…"));
        dwarfsplugin::BackendQuery::text(versionsBox, {QStringLiteral("--version")},
            [backendVersion, versionRetry](const dwarfsplugin::BackendReply &reply) {
            const auto version = reply.text.trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
            backendVersion->setText(reply.ok && !version.isEmpty() ? version : i18n("Unavailable"));
            backendVersion->setToolTip(reply.ok ? QString() : reply.error);
            versionRetry->setEnabled(true);
        });
    };
    connect(versionRetry, &QToolButton::clicked, versionsBox, loadVersion);
    versions->addRow(i18n("Command-line tool:"), versionRow);
    loadVersion();
    versions->addRow(i18n("Tray integration:"), new QLabel(QString::fromLatin1(DWARFSCTL_TRAY_VERSION), versionsBox));
    versions->addRow(i18n("Dolphin integration:"), new QLabel(QString::fromLatin1(DWARFSCTL_PLUGIN_VERSION), versionsBox));
    versions->addRow(i18n("D-Bus interface:"), new QLabel(QString::number(DWARFSCTL_DBUS_API_MAJOR), versionsBox));
    root->addWidget(versionsBox);

    root->addWidget(separator(aboutContent));
    root->addWidget(wrappedLabel(
        i18n("DwarFSctl is an independent project and is not affiliated with or endorsed by the DwarFS project. "
             "DwarFS was created by Marcus Holland-Moritz."),
        aboutContent));
    auto *copyright = new QLabel(QStringLiteral("© 2026 Richard Majewski"), aboutContent);
    copyright->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(copyright);
    root->addStretch(1);

    auto *aboutItem = addPage(scrollPage(aboutContent, this), i18n("About"));
    aboutItem->setIcon(QIcon(QStringLiteral(":/dwarfsctl-tray/resources/dwarfsctl-app.svg")));

    auto *creditsContent = new QWidget(this);
    auto *creditsLayout = new QVBoxLayout(creditsContent);
    creditsLayout->setContentsMargins(dwarfsctl_kde::contentMargins(creditsContent));
    creditsLayout->setSpacing(2 * dwarfsctl_kde::layoutSpacing(creditsContent));

    auto *creditsTitle = new QLabel(i18n("People and projects"), creditsContent);
    creditsTitle->setFont(dwarfsctl_kde::headingFont(creditsTitle->font()));
    creditsLayout->addWidget(creditsTitle);
    creditsLayout->addWidget(wrappedLabel(
        i18n("DwarFSctl stands on the work of the following people and open-source communities."),
        creditsContent));

    auto *projectBox = new QGroupBox(i18n("DwarFSctl"), creditsContent);
    auto *projectLayout = new QVBoxLayout(projectBox);
    projectLayout->addWidget(creditRow(
        QStringLiteral("user-identity"),
        i18n("Richard Majewski"),
        i18n("Application design and development, KDE integration, packaging, and visual identity."),
        projectBox));
    projectLayout->addWidget(wrappedLabel(
        i18n("Richard Majewski created the main About illustration with GPT‑5.5 Pro and ChatGPT Images 2.0. "
             "The four About shortcut icons were created with image generation in OpenAI Codex."),
        projectBox));
    creditsLayout->addWidget(projectBox);

    auto *foundationBox = new QGroupBox(i18n("Foundation"), creditsContent);
    auto *foundationLayout = new QVBoxLayout(foundationBox);
    foundationLayout->addWidget(creditRow(
        QStringLiteral("folder-compress"),
        i18n("DwarFS"),
        i18n("Created by <a href=\"%1\">Marcus Holland-Moritz and contributors</a>. "
             "DwarFSctl builds and ships checksum-pinned DwarFS 0.15.10 libraries.",
             QStringLiteral("https://github.com/mhx/dwarfs")),
        foundationBox));
    foundationLayout->addWidget(separator(foundationBox));
    foundationLayout->addWidget(creditRow(
        QStringLiteral("applications-system"),
        i18n("KDE and Qt"),
        i18n("Thanks to the <a href=\"%1\">KDE community</a> for KDE Frameworks, Plasma, and Dolphin, "
             "and to the <a href=\"%2\">Qt Project</a> for Qt.",
             QStringLiteral("https://kde.org/"),
             QStringLiteral("https://wiki.qt.io/Main")),
        foundationBox));
    creditsLayout->addWidget(foundationBox);

    auto *librariesBox = new QGroupBox(i18n("Libraries and build tools"), creditsContent);
    auto *librariesLayout = new QVBoxLayout(librariesBox);
    librariesLayout->addWidget(creditRow(
        QStringLiteral("applications-engineering"),
        i18n("Open-source dependencies"),
        i18n("Boost, nlohmann JSON, toml++, range-v3, parallel-hashmap, utf8cpp, libarchive, "
             "OpenSSL, libfuse, compression libraries, CMake, and Ninja."),
        librariesBox));
    creditsLayout->addWidget(librariesBox);
    creditsLayout->addWidget(wrappedLabel(
        i18n("Complete license and source notices are included with each package."),
        creditsContent));
    creditsLayout->addStretch(1);

    auto *creditsItem = addPage(scrollPage(creditsContent, this), i18n("Credits"));
    creditsItem->setIcon(QIcon::fromTheme(QStringLiteral("help-about")));

    auto *license = documentPage(
        resourceText(QStringLiteral(":/dwarfsctl/LICENSE.txt"), i18n("License text is unavailable.")),
        this);
    auto *licenseItem = addPage(license, i18n("License"));
    licenseItem->setIcon(QIcon::fromTheme(QStringLiteral("text-x-copying")));
    QObject::connect(licenseButton, &QToolButton::clicked, this, [this, licenseItem] {
        setCurrentPage(licenseItem);
    });

    auto *changeLog = documentPage(
        resourceText(QStringLiteral(":/dwarfsctl/CHANGELOG.md"), i18n("Change log is unavailable.")),
        this);
    changeLog->setObjectName(QStringLiteral("changeLogBrowser"));
    changeLog->setAccessibleName(i18n("Release history"));
    changeLog->setFrameShape(QFrame::NoFrame);
    changeLog->document()->setDocumentMargin(20);
    auto *changeLogItem = addPage(changeLog, i18n("Change Log"));
    changeLogItem->setIcon(QIcon::fromTheme(QStringLiteral("view-history")));
}
