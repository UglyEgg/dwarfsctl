// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "managerwindow.h"
#include "operation.h"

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
    const QCommandLineOption compare(QStringLiteral("compare"), i18n("Compare exactly two local DwarFS images."));
    parser.addOption(compare);
    parser.addPositionalArgument(QStringLiteral("images"), i18n("DwarFS images to add"), QStringLiteral("[images…]"));
    app.setApplicationVersion(QStringLiteral(DWARFSCTL_MANAGER_VERSION));
    QCommandLineOption operation(QStringLiteral("image-operation"), QString(), QStringLiteral("timeout"));
    operation.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(operation);
    parser.process(app);

    if (parser.isSet(compare) && (parser.isSet(operation) || parser.positionalArguments().size() != 2)) return 2;
    const bool portable = parser.isSet(standalone);
    if (portable) {
        app.setDesktopFileName(qEnvironmentVariableIsSet("APPIMAGE")
            ? QStringLiteral("org.quest.entropy.dwarfsctl.Utility.AppImage")
            : QStringLiteral("org.quest.entropy.dwarfsctl.Utility"));
    }
    const QIcon bundledIcon(QStringLiteral(":/dwarfsctl/branding/dwarfsctl-app.svg"));
    app.setWindowIcon(portable ? bundledIcon : QIcon::fromTheme(QStringLiteral("dwarfsctl"), bundledIcon));
    if (parser.isSet(operation)) {
        const auto args = parser.positionalArguments();
        bool ok = false;
        const int timeout = parser.value(operation).toInt(&ok);
        const bool build = args.size() >= 4 && args.first() == QLatin1String("build")
            && args.at(1) == QLatin1String("--output");
        const bool extract = args.size() == 3 && args.first() == QLatin1String("extract");
        if (portable || !ok || timeout < -1 || (!build && !extract)
            || !QFileInfo(args.at(2)).isAbsolute() || !QFileInfo(build ? args.last() : args.at(1)).isAbsolute()) return 2;
        for (int i = 3; build && i < args.size() - 1; ++i) {
            if (args.at(i) == QLatin1String("--force")) continue;
            if (args.at(i) != QLatin1String("--mkdwarfs-arg") || ++i >= args.size() - 1) return 2;
        }
        ImageOperation::start(args, timeout, true);
        return app.exec();
    }
    DwarfsManagerWindow window(nullptr, portable ? DwarfsManagerWindow::Mode::Standalone
                                                  : DwarfsManagerWindow::Mode::Integrated);
    const auto paths = parser.positionalArguments();
    window.openImages(paths);
    window.show();
    if (parser.isSet(compare)) {
        window.compareImages(QFileInfo(paths.first()).absoluteFilePath(), QFileInfo(paths.last()).absoluteFilePath());
    }
    return app.exec();
}
