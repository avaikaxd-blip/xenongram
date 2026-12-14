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
#include "data/stickers/data_custom_emoji.h"
#include "dialogs/dialogs_key.h"
#include "lottie/details/lottie_frame_renderer.h"
#include "main/main_session.h"
#include "media/clip/media_clip_reader.h"
#include "rpl/event_stream.h"
#include "ui/chat/chat_theme.h"
#include "ui/emoji_config.h"
#include "ui/ui_utility.h"
#include "window/main_window.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "xenongram/rust_core/xenongram_rust.h"
#include "xenongram/xenongram_deleted_store.h"
#include "xenongram/xenongram_theme.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QImageReader>
#include <QtGui/QPixmapCache>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>

#include <cstring>

#ifdef __GLIBC__
#include <malloc.h>
#endif // __GLIBC__
#ifdef __linux__
#include <sys/prctl.h>
#endif // __linux__

namespace Xenongram {
namespace {

constexpr auto kDefaultPixmapCacheLimitKb = 24576; // 24 MB active cap avoids thumbnail/userpic thrashing.
constexpr auto kMinimizedPixmapCacheLimitKb = 2048; // 2 MB minimized cap.
constexpr auto kGovernorPollIntervalMs = 12000;
constexpr auto kChatSwitchTrimDelayMs = 15000;

base::weak_ptr<Main::Session> GlobalSession;
base::weak_ptr<Window::SessionController> GlobalController;
base::weak_ptr<Window::SessionController> GlobalSubscribedController;
QPointer<QTimer> GlobalGovernorTimer;
QPointer<QTimer> GlobalChatSwitchTimer;
bool GlobalWindowMinimized = false;

rpl::event_stream<> &DeepTrimStream() {
	static rpl::event_stream<> stream;
	return stream;
}

[[nodiscard]] bool IsWindowMinimizedOrInactive() {
	if (GlobalWindowMinimized) {
		return true;
	}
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

void ExecuteMemoryActions(uint32_t actions) {
	const auto minimized = IsWindowMinimizedOrInactive();
	xg_anim_set_window_inactive(minimized);
	if (actions & 1u) {
		if (minimized) {
			QPixmapCache::clear();
		}
		QPixmapCache::setCacheLimit(
			minimized ? kMinimizedPixmapCacheLimitKb : kDefaultPixmapCacheLimitKb);
		xg_release_thread_scratch();
	}
	if (actions & 2u) {
		if (const auto session = GlobalSession.get()) {
			if (minimized) {
				session->data().histories().unloadAll();
			} else {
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
		if (const auto controller = GlobalController.get()) {
			controller->clearCachedChatThemes();
			if (minimized) {
				if (const auto &defTheme = controller->defaultChatTheme()) {
					defTheme->clearBackgroundState();
				}
				controller->currentChatTheme()->clearBackgroundState();
			}
		}
		Xenongram::Theme::TrimCachedBackdrops(minimized || ((actions & 4u) != 0));
	}
	if (actions & 4u) {
		QPixmapCache::clear();
		Xenongram::Theme::TrimCachedBackdrops(true);
		Xenongram::TrimDeletedCompositeScratch();
		if (minimized) {
			Ui::Emoji::ClearSourceImages(Ui::Emoji::SourceImages());
		}
		DeepTrimStream().fire({});
		xg_release_thread_scratch();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	}
	if (actions & 8u) {
		if (const auto session = GlobalSession.get()) {
			if (minimized) {
				session->data().histories().unloadAll();
				session->data().unloadAllHeavyViewParts();
			} else {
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
		DeepTrimStream().fire({});
		Xenongram::Theme::TrimCachedBackdrops(true);
		Xenongram::TrimDeletedCompositeScratch();
	}
#ifdef __GLIBC__
	if (actions != 0) {
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		malloc_trim(0);
	}
#endif // __GLIBC__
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
	// Allow 2 arenas (fits dual-core CPU without cross-thread contention) while capping heap bloat.
	mallopt(M_ARENA_MAX, 2);
	// Only mmap >=256 KiB buffers directly so normal QImages/QStrings reuse glibc arena bins
	// without triggering Linux kernel mmap/munmap page-fault storms during scrolling.
	mallopt(M_MMAP_THRESHOLD, 256 * 1024);
	mallopt(M_MMAP_MAX, 65536);
	mallopt(M_TRIM_THRESHOLD, 256 * 1024);
	mallopt(M_TOP_PAD, 64 * 1024);
#endif // __GLIBC__
#ifdef __linux__
	// Snappy 50us timer slack when active for crisp 60/120Hz frame delivery.
	prctl(PR_SET_TIMERSLACK, 50000UL, 0, 0, 0);
#endif // __linux__
}

void ConfigureQtCaches() {
	QPixmapCache::setCacheLimit(kDefaultPixmapCacheLimitKb);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	QImageReader::setAllocationLimit(128);
#endif // Qt >= 6.0
}

void InitRamGovernor(
		Main::Session *session,
		Window::SessionController *controller) {
	if (session) {
		GlobalSession = session;
	}
	if (controller) {
		GlobalController = controller;
		if (!GlobalChatSwitchTimer && QCoreApplication::instance()) {
			GlobalChatSwitchTimer = new QTimer(QCoreApplication::instance());
			GlobalChatSwitchTimer->setSingleShot(true);
			GlobalChatSwitchTimer->setInterval(kChatSwitchTrimDelayMs);
			QObject::connect(GlobalChatSwitchTimer, &QTimer::timeout, [] {
				// Re-evaluate pressure rather than blindly wiping caches after every chat switch.
				ScheduleMemoryTrim(false);
			});
		}
		if (GlobalSubscribedController.get() != controller) {
			GlobalSubscribedController = controller;
			controller->activeChatChanges(
			) | rpl::on_next([](const Dialogs::Key &) {
				if (GlobalChatSwitchTimer && !GlobalWindowMinimized) {
					GlobalChatSwitchTimer->start(kChatSwitchTrimDelayMs);
				}
			}, controller->lifetime());
		}
	}
	xg_anim_set_window_minimized(GlobalWindowMinimized);
	xg_anim_set_window_inactive(IsWindowMinimizedOrInactive());
	if (!GlobalGovernorTimer && QCoreApplication::instance()) {
		GlobalGovernorTimer = new QTimer(QCoreApplication::instance());
		GlobalGovernorTimer->setInterval(kGovernorPollIntervalMs);
		QObject::connect(GlobalGovernorTimer, &QTimer::timeout, [] {
			if (GlobalWindowMinimized) {
				if (GlobalGovernorTimer) {
					GlobalGovernorTimer->stop();
				}
				return;
			}
			const auto inactive = IsWindowMinimizedOrInactive();
			xg_anim_set_window_inactive(inactive);
			const auto actions = xg_ram_governor_tick(
				uint64_t(std::max<crl::time>(0, crl::now())),
				inactive,
				false);
			ExecuteMemoryActions(actions);
		});
		if (!GlobalWindowMinimized) {
			GlobalGovernorTimer->start();
		}

		if (const auto app = qobject_cast<QApplication*>(QCoreApplication::instance())) {
			QObject::connect(
				app,
				&QApplication::applicationStateChanged,
				[](Qt::ApplicationState state) {
					const auto inactive = (state != Qt::ApplicationActive);
					xg_anim_set_window_inactive(GlobalWindowMinimized || inactive);
					if (inactive && !GlobalWindowMinimized) {
						ScheduleMemoryTrim(false);
					}
				});
		}
	}
}

void ForceDeepMinimizeFlush() {
	QPixmapCache::clear();
	QPixmapCache::setCacheLimit(kMinimizedPixmapCacheLimitKb);
	Xenongram::Theme::TrimCachedBackdrops(true);
	Xenongram::TrimDeletedCompositeScratch();
	Ui::Emoji::ClearSourceImages(Ui::Emoji::SourceImages());
	DeepTrimStream().fire({});
	if (const auto session = GlobalSession.get()) {
		session->data().histories().unloadAll();
		session->data().unloadAllHeavyViewParts();
		session->data().customEmojiManager().pauseRepaints();
	}
	if (const auto controller = GlobalController.get()) {
		controller->clearCachedChatThemes();
		if (const auto &defTheme = controller->defaultChatTheme()) {
			defTheme->clearBackgroundState();
		}
		controller->currentChatTheme()->clearBackgroundState();
	}
	xg_release_thread_scratch();
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
#ifdef __GLIBC__
	malloc_trim(0);
#endif // __GLIBC__
}

void SetWindowMinimizedState(bool minimized) {
	if (GlobalWindowMinimized == minimized && xg_anim_is_window_minimized() == minimized) {
		return;
	}
	GlobalWindowMinimized = minimized;
	xg_anim_set_window_minimized(minimized);
	xg_anim_set_window_inactive(minimized || IsWindowMinimizedOrInactive());
	Ui::SetAnimationsMinimized(minimized);
	Media::Clip::SetMinimizedPaused(minimized);
	if (minimized) {
#ifdef __linux__
		// Coalesce kernel timer interrupts to 50ms when minimized -> ~0% idle CPU wakeups.
		prctl(PR_SET_TIMERSLACK, 50000000UL, 0, 0, 0);
#endif // __linux__
		if (GlobalGovernorTimer) {
			GlobalGovernorTimer->stop();
		}
		if (GlobalChatSwitchTimer) {
			GlobalChatSwitchTimer->stop();
		}
		ForceDeepMinimizeFlush();
	} else {
#ifdef __linux__
		prctl(PR_SET_TIMERSLACK, 50000UL, 0, 0, 0);
#endif // __linux__
		QPixmapCache::setCacheLimit(kDefaultPixmapCacheLimitKb);
		if (GlobalGovernorTimer && !GlobalGovernorTimer->isActive()) {
			GlobalGovernorTimer->start();
		}
		if (const auto session = GlobalSession.get()) {
			session->data().customEmojiManager().resumeRepaints();
		}
		Lottie::FrameRenderer::Instance()->frameShown();
	}
}

void ScheduleMemoryTrim(bool urgent) {
	const auto actions = xg_ram_governor_tick(
		uint64_t(std::max<crl::time>(0, crl::now())),
		IsWindowMinimizedOrInactive(),
		urgent);
	ExecuteMemoryActions(actions);
}

rpl::producer<> DeepMemoryTrimRequests() {
	return DeepTrimStream().events();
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
