/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_ram_optimizer.h"

#include "base/timer.h"
#include "base/weak_ptr.h"
#include "crl/crl_time.h"
#include "data/data_histories.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "main/main_session.h"
#include "window/main_window.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "xenongram/rust_core/xenongram_rust.h"

#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QPixmapCache>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>

#include <cstring>

#ifdef __GLIBC__
#include <malloc.h>
#endif // __GLIBC__

namespace Xenongram {
namespace {

constexpr auto kDefaultPixmapCacheLimitKb = 16384; // 16 MB compact limit.
constexpr auto kGovernorPollIntervalMs = 15000;

base::weak_ptr<Main::Session> GlobalSession;
base::weak_ptr<Window::SessionController> GlobalController;
QPointer<QTimer> GlobalGovernorTimer;

void ExecuteMemoryActions(uint32_t actions) {
	if (actions & 1u) {
		QPixmapCache::clear();
	}
	if (actions & 2u) {
		if (const auto session = GlobalSession.get()) {
			PeerId keepPeerId = 0;
			if (const auto controller = GlobalController.get()) {
				const auto current = controller->activeChatCurrent();
				if (const auto peer = current.peer()) {
					keepPeerId = peer->id;
				}
			}
			session->data().histories().unloadInactiveExcept(keepPeerId);
		}
	}
#ifdef __GLIBC__
	if (actions != 0) {
		malloc_trim(0);
	}
#endif // __GLIBC__
}

[[nodiscard]] bool IsWindowMinimizedOrInactive() {
	if (const auto controller = GlobalController.get()) {
		if (const auto w = controller->widget()) {
			if (w->isMinimized() || !w->isVisible()) {
				return true;
			}
		}
	}
	const auto state = QApplication::applicationState();
	return (state != Qt::ApplicationActive);
}

} // namespace

CompressedImage CompressedImage::FromImage(const QImage &image) {
	if (image.isNull()) {
		return {};
	}
	const auto normalized = (image.format() == QImage::Format_ARGB32_Premultiplied
		|| image.format() == QImage::Format_ARGB32)
		? image
		: image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const auto rawBytes = size_t(normalized.sizeInBytes());
	if (rawBytes == 0) {
		return {};
	}
	const auto buf = xg_blob_compress_rgba(
		normalized.constBits(),
		rawBytes);
	if (!buf.ptr || buf.len == 0) {
		xg_buffer_free(buf);
		return {};
	}
	CompressedImage out;
	out.size = normalized.size();
	out.format = normalized.format();
	out.bytesPerLine = normalized.bytesPerLine();
	out.data = QByteArray(reinterpret_cast<const char*>(buf.ptr), int(buf.len));
	xg_buffer_free(buf);
	return out;
}

QImage CompressedImage::toImage() const {
	if (isNull()) {
		return {};
	}
	const auto rowBytes = (bytesPerLine > 0)
		? bytesPerLine
		: (size.width() * 4);
	const auto expectedLen = size_t(rowBytes) * size_t(size.height());
	const auto buf = xg_blob_decompress_rgba(
		reinterpret_cast<const uint8_t*>(data.constData()),
		size_t(data.size()),
		expectedLen);
	if (!buf.ptr || buf.len != expectedLen) {
		xg_buffer_free(buf);
		return {};
	}
	QImage image(size, format);
	if (!image.isNull() && size_t(image.sizeInBytes()) == expectedLen) {
		std::memcpy(image.bits(), buf.ptr, expectedLen);
	} else {
		image = QImage();
	}
	xg_buffer_free(buf);
	return image;
}

void ConfigureLowRamStartup() {
#ifdef __GLIBC__
	// Keep glibc arena count small to avoid RSS bloat from background threads.
	mallopt(M_ARENA_MAX, 2);
	// Direct large allocations (>=128 KiB) via mmap so freed frames return to OS immediately.
	mallopt(M_MMAP_THRESHOLD, 128 * 1024);
#endif // __GLIBC__
}

void ConfigureQtCaches() {
	QPixmapCache::setCacheLimit(kDefaultPixmapCacheLimitKb);
}

void InitRamGovernor(
		Main::Session *session,
		Window::SessionController *controller) {
	if (session) {
		GlobalSession = session;
	}
	if (controller) {
		GlobalController = controller;
	}
	if (!GlobalGovernorTimer && QCoreApplication::instance()) {
		GlobalGovernorTimer = new QTimer(QCoreApplication::instance());
		GlobalGovernorTimer->setInterval(kGovernorPollIntervalMs);
		QObject::connect(GlobalGovernorTimer, &QTimer::timeout, [] {
			const auto actions = xg_ram_governor_tick(
				uint64_t(std::max<crl::time>(0, crl::now())),
				IsWindowMinimizedOrInactive(),
				false);
			ExecuteMemoryActions(actions);
		});
		GlobalGovernorTimer->start();

		if (const auto app = qobject_cast<QApplication*>(QCoreApplication::instance())) {
			QObject::connect(
				app,
				&QApplication::applicationStateChanged,
				[](Qt::ApplicationState state) {
					if (state != Qt::ApplicationActive) {
						ScheduleMemoryTrim(false);
					}
				});
		}
	}
}

void ScheduleMemoryTrim(bool urgent) {
	const auto actions = xg_ram_governor_tick(
		uint64_t(std::max<crl::time>(0, crl::now())),
		IsWindowMinimizedOrInactive(),
		urgent);
	ExecuteMemoryActions(actions);
}

quint64 CurrentProcessRssKb() {
	return quint64(xg_process_rss_kb());
}

bool BoxBlurRgbaInPlace(QImage &image, int radius, int passes) {
	if (image.isNull()) {
		return false;
	}
	if (image.format() != QImage::Format_ARGB32_Premultiplied
		&& image.format() != QImage::Format_ARGB32) {
		image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	}
	return xg_box_blur_rgba(
		image.bits(),
		int32_t(image.width()),
		int32_t(image.height()),
		int32_t(image.bytesPerLine()),
		int32_t(radius),
		int32_t(passes));
}

double MeasureImageLuminanceRust(const QImage &image) {
	if (image.isNull()) {
		return 0.0;
	}
	const auto converted = (image.format() == QImage::Format_ARGB32_Premultiplied
		|| image.format() == QImage::Format_ARGB32)
		? image
		: image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	return xg_measure_luminance_rgba(
		converted.constBits(),
		int32_t(converted.width()),
		int32_t(converted.height()),
		int32_t(converted.bytesPerLine()));
}

bool IsBannedNickRgbRust(const QColor &color) {
	if (!color.isValid()) {
		return false;
	}
	return xg_is_banned_nick_rgb(
		uint8_t(std::clamp(color.red(), 0, 255)),
		uint8_t(std::clamp(color.green(), 0, 255)),
		uint8_t(std::clamp(color.blue(), 0, 255)));
}

} // namespace Xenongram
