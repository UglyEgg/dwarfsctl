// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "thumbnailrender.h"
#include <QGuiApplication>

int main(int argc, char **argv) {
    // QImage/QPainter platform setup still requires a GUI application.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);

    const QStringList a = app.arguments();
    if (a.size() < 4) {
        return 2;
    }
    const QString outPath = a.at(2);
    bool ok = false;
    const int sizePx = a.at(3).toInt(&ok);
    if (!ok || sizePx <= 0 || sizePx > 4096) {
        return 2;
    }

    const QImage img = renderDwarfsThumbnail(sizePx);
    if (!img.save(outPath, "PNG")) {
        return 1;
    }
    return 0;
}
