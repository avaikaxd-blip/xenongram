/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include <QtGui/QColor>
#include <QtCore/QString>

#include <functional>

namespace Xenongram {

struct DualColorPickResult {
	QColor color1;
	QColor color2;
	bool editedSecondary = false;
};

void PickObsidianColorAsync(
	const QColor &initial,
	const QString &title,
	bool withAlpha,
	std::function<void(QColor)> done);

void PickObsidianDualColorsAsync(
	const QColor &color1,
	const QColor &color2,
	bool editSecondaryInitially,
	const QString &title,
	std::function<void(DualColorPickResult)> done);

} // namespace Xenongram
