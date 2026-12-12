/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QSize>
#include <QtGui/QColor>
#include <QtGui/QImage>

#include <rpl/producer.h>

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace Xenongram {

struct CompressedImage {
	QByteArray data;
	QSize size;
	QImage::Format format = QImage::Format_ARGB32_Premultiplied;
	int bytesPerLine = 0;

	[[nodiscard]] bool isNull() const {
		return size.isEmpty() || data.isEmpty();
	}
	[[nodiscard]] static CompressedImage FromImage(const QImage &image);
	[[nodiscard]] QImage toImage() const;
};

void ConfigureLowRamStartup();
void ConfigureQtCaches();
void InitRamGovernor(Main::Session *session, Window::SessionController *controller);
void SetWindowMinimizedState(bool minimized);
void ForceDeepMinimizeFlush();
void ScheduleMemoryTrim(bool urgent = false);
[[nodiscard]] rpl::producer<> DeepMemoryTrimRequests();
[[nodiscard]] quint64 CurrentProcessRssKb();

[[nodiscard]] bool BoxBlurRgbaInPlace(QImage &image, int radius, int passes);
[[nodiscard]] double MeasureImageLuminanceRust(const QImage &image);
[[nodiscard]] bool IsBannedNickRgbRust(const QColor &color);

} // namespace Xenongram
