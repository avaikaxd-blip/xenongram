/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include <QImage>
#include <QSize>
#include <QString>

#include <functional>

class QWidget;

namespace Xenongram {

void ShowPaintDialog(
	QWidget *parent,
	QSize canvasSize,
	const QImage &initialImage,
	bool allowSaveForever,
	std::function<void(QImage)> onSaveOnce,
	std::function<void(QString, QImage)> onSaveForever = nullptr);

} // namespace Xenongram
