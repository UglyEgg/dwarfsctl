// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringList>
#include <functional>
#include "fileidentity.h"

class QWidget;
bool isPreviewText(const QString &path);
bool isPreviewPhoto(const QString &path);
void showPhotoPreview(QWidget *parent, const QString &image, const QStringList &photos, const QString &path,
                      dwarfsctl_kde::FileIdentity identity, std::function<void(const QString &)> extract);
