/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include <QtGui/QColor>
#include <QtCore/QString>

#include <optional>
#include <utility>

class QWidget;

namespace Xenongram {

struct DualColorPickResult {
	QColor color1;
	QColor color2;
	bool editedSecondary = false;
};

[[nodiscard]] QColor PickObsidianColor(
	const QColor &initial,
	QWidget *parent = nullptr,
	const QString &title = QString(),
	bool withAlpha = false);

[[nodiscard]] std::optional<DualColorPickResult> PickObsidianDualColors(
	const QColor &color1,
	const QColor &color2,
	bool editSecondaryInitially,
	QWidget *parent = nullptr,
	const QString &title = QString());

} // namespace Xenongram
