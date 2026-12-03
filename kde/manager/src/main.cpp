// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "managerwindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QIcon>

#include <KLocalizedString>
#include <KIconTheme>

int main(int argc, char **argv)
{
    KIconTheme::initTheme();
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("dwarfsctl-manager"));
    KLocalizedString::setApplicationDomain("dwarfsctl");
    app.setApplicationDisplayName(i18n("DwarFS Utility"));
    app.setDesktopFileName(QStringLiteral("org.quest.entropy.dwarfsctl.Manager"));
    app.setOrganizationDomain(QStringLiteral("entropy.quest"));

    QCommandLineParser parser;
    parser.setApplicationDescription(i18n("Manage DwarFS filesystem images"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption standalone(QStringLiteral("standalone"), i18n("Run without Dolphin or tray integration."));
    parser.addOption(standalone);
    parser.addPositionalArgument(QStringLiteral("images"), i18n("DwarFS images to add"), QStringLiteral("[images…]"));
    app.setApplicationVersion(QStringLiteral(DWARFSCTL_MANAGER_VERSION));
    parser.process(app);

    const bool portable = parser.isSet(standalone);
    if (portable) {
        app.setDesktopFileName(qEnvironmentVariableIsSet("APPIMAGE")
            ? QStringLiteral("org.quest.entropy.dwarfsctl.Utility.AppImage")
            : QStringLiteral("org.quest.entropy.dwarfsctl.Utility"));
    }
    const QIcon bundledIcon(QStringLiteral(":/dwarfsctl/branding/dwarfsctl-app.svg"));
    app.setWindowIcon(portable ? bundledIcon : QIcon::fromTheme(QStringLiteral("dwarfsctl"), bundledIcon));
    DwarfsManagerWindow window(nullptr, portable ? DwarfsManagerWindow::Mode::Standalone
                                                  : DwarfsManagerWindow::Mode::Integrated);
    window.openImages(parser.positionalArguments());
    window.show();
    return app.exec();
}
