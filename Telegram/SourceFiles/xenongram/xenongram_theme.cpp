/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_theme.h"

#include "crl/crl_time.h"
#include "ui/chat/message_bubble.h"
#include "ui/image/image_prepare.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/style/style_core_scale.h"
#include "ui/ui_utility.h"
#include "window/themes/window_theme.h"
#include "xenongram/rust_core/xenongram_rust.h"
#include "xenongram/xenongram_ram_optimizer.h"
#include "styles/palette.h"

#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QHideEvent>
#include <QtGui/QLinearGradient>
#include <QtGui/QPaintEvent>
#include <QtGui/QPainterPath>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <limits>
#include <list>
#include <unordered_map>
#include <vector>

namespace Xenongram::Theme {
namespace {

constexpr auto kBlurSampleSize = 192;
constexpr auto kBlurRadius = 12;
constexpr auto kLiveCaptureScale = 0.25;
constexpr auto kMaxBubbleRimCache = 96;
constexpr auto kMaxDialogRowCache = 20;

std::atomic<uint64_t> gThemeEpoch{1};

struct BubbleRimCacheKey {
	QSize size;
	int dprScaled = 100;
	int tl = 0;
	int tr = 0;
	int br = 0;
	int bl = 0;
	bool leftTail = false;
	bool rightTail = false;
	bool outbg = false;
	bool selected = false;
	bool dark = true;
	QRgb accentRgb = 0;
	uint64_t epoch = 0;

	bool operator==(const BubbleRimCacheKey &other) const = default;
};

struct BubbleRimCacheKeyHash {
	size_t operator()(const BubbleRimCacheKey &k) const noexcept {
		uint64_t h = uint64_t(uint32_t(k.size.width())) | (uint64_t(uint32_t(k.size.height())) << 32);
		h = xg_fast_hash64(h ^ (uint64_t(uint32_t(k.dprScaled)) << 16) ^ uint64_t(uint32_t(k.tl)));
		h ^= xg_fast_hash64(
			uint64_t(uint32_t(k.tr))
			| (uint64_t(uint32_t(k.br)) << 16)
			| (uint64_t(uint32_t(k.bl)) << 32)
			| (uint64_t(k.leftTail ? 1u : 0u) << 48)
			| (uint64_t(k.rightTail ? 2u : 0u) << 48)
			| (uint64_t(k.outbg ? 4u : 0u) << 48)
			| (uint64_t(k.selected ? 8u : 0u) << 48)
			| (uint64_t(k.dark ? 16u : 0u) << 48));
		h ^= xg_fast_hash64(uint64_t(k.accentRgb) ^ (k.epoch * 0x9E3779B97F4A7C15ULL));
		return size_t(h);
	}
};

struct BubbleRimCacheEntry {
	BubbleRimCacheKey key;
	QPoint localOrigin;
	QImage image;
};

struct BubbleRimLruCache {
	using List = std::list<BubbleRimCacheEntry>;
	List lru;
	std::unordered_map<BubbleRimCacheKey, List::iterator, BubbleRimCacheKeyHash> index;

	void clear() {
		index.clear();
		lru.clear();
	}
};

[[nodiscard]] BubbleRimLruCache &BubbleRimCacheStorage() {
	static BubbleRimLruCache cache;
	return cache;
}

struct DialogRowCacheKey {
	QSize size;
	int dprScaled = 100;
	bool active = false;
	bool dark = true;
	QRgb accentRgb = 0;
	uint64_t epoch = 0;

	bool operator==(const DialogRowCacheKey &other) const = default;
};

struct DialogRowCacheKeyHash {
	size_t operator()(const DialogRowCacheKey &k) const noexcept {
		uint64_t h = uint64_t(uint32_t(k.size.width()))
			| (uint64_t(uint32_t(k.size.height())) << 32);
		h = xg_fast_hash64(
			h ^ (uint64_t(uint32_t(k.dprScaled)) << 16)
			^ (k.active ? 1ULL : 0ULL)
			^ (k.dark ? 2ULL : 0ULL));
		h ^= xg_fast_hash64(uint64_t(k.accentRgb) ^ (k.epoch * 0x9E3779B97F4A7C15ULL));
		return size_t(h);
	}
};

struct DialogRowCacheEntry {
	DialogRowCacheKey key;
	QImage image;
};

struct DialogRowLruCache {
	using List = std::list<DialogRowCacheEntry>;
	List lru;
	std::unordered_map<DialogRowCacheKey, List::iterator, DialogRowCacheKeyHash> index;

	void clear() {
		index.clear();
		lru.clear();
	}
};

[[nodiscard]] DialogRowLruCache &DialogRowCacheStorage() {
	static DialogRowLruCache cache;
	return cache;
}

constexpr auto kMaxBackdropCacheEntries = 24;
constexpr auto kMaxBackdropSlotsPerWidget = 4;
constexpr auto kMaxAvatarHeroCacheEntries = 3;

struct ThemePrefsPaths {
	QString binPath;
	QString legacyJsonPath;
	uint64_t lastOpticsSig = 0;
};

[[nodiscard]] ThemePrefsPaths &PrefsPathsStorage() {
	static ThemePrefsPaths state;
	return state;
}

[[nodiscard]] uint64_t CurrentOpticsSignature() {
	const uint64_t a = uint64_t(xg_cfg_accent_argb())
		| (uint64_t(xg_cfg_has_explicit_accent() ? 1u : 0u) << 32)
		| (uint64_t(xg_cfg_adaptive_chat_tint() ? 1u : 0u) << 33);
	const uint64_t b = uint64_t(uint32_t(xg_cfg_glass_transparency()))
		| (uint64_t(uint32_t(xg_cfg_glass_glow())) << 10)
		| (uint64_t(uint32_t(xg_cfg_glass_blur())) << 20)
		| (uint64_t(uint32_t(xg_cfg_glass_vibrancy())) << 30)
		| (uint64_t(uint32_t(xg_cfg_glass_refract())) << 40);
	return xg_fast_hash64(a ^ (b * 0x9E3779B97F4A7C15ULL));
}

[[nodiscard]] QColor WithAlpha(QColor c, int alpha) {
	c.setAlpha(std::clamp(alpha, 0, 255));
	return c;
}

[[nodiscard]] QColor MixColors(const QColor &a, const QColor &b, qreal t) {
	const auto k = std::clamp(t, 0., 1.);
	return QColor(
		int(std::lround(a.red() + (b.red() - a.red()) * k)),
		int(std::lround(a.green() + (b.green() - a.green()) * k)),
		int(std::lround(a.blue() + (b.blue() - a.blue()) * k)),
		int(std::lround(a.alpha() + (b.alpha() - a.alpha()) * k)));
}

[[nodiscard]] AccentPalette BuildAccentPalette(const QColor &baseColor) {
	const auto c = (baseColor.isValid() && baseColor.alpha() > 0)
		? baseColor.toRgb()
		: kGlassCrimsonAccent;
	uint32_t out[5] = {};
	xg_build_accent_palette(uint32_t(c.rgba()), out);
	return {
		.primary = QColor::fromRgba(out[0]),
		.bright = QColor::fromRgba(out[1]),
		.deep = QColor::fromRgba(out[2]),
		.hover = QColor::fromRgba(out[3]),
		.contrastFg = QColor::fromRgba(out[4]),
	};
}

[[nodiscard]] qreal TransparencyAlphaScale() {
	// 15% transparent -> 1.12x (more frosted)
	// 66% transparent (default) -> 0.61x (crystalline Liquid Glass 2.0)
	// 85% transparent -> 0.42x (maximum transparency)
	const auto pct = std::clamp(int(xg_cfg_glass_transparency()), 15, 85);
	return std::clamp(1.27 - (pct / 100.0), 0.40, 1.15);
}

[[nodiscard]] qreal GlowScale() {
	return std::clamp(int(xg_cfg_glass_glow()), 35, 160) / 100.0;
}

[[nodiscard]] int ScaleGlassAlpha(int nominal, int minA = 38, int maxA = 232) {
	return std::clamp(int(std::lround(nominal * TransparencyAlphaScale())), minA, maxA);
}

[[nodiscard]] int ScaleGlowAlpha(int nominal) {
	return std::clamp(int(std::lround(nominal * GlowScale())), 0, 255);
}

thread_local int gBackdropCaptureDepth = 0;

struct CaptureGuard final {
	CaptureGuard() {
		++gBackdropCaptureDepth;
	}
	~CaptureGuard() {
		--gBackdropCaptureDepth;
	}
	CaptureGuard(const CaptureGuard &) = delete;
	CaptureGuard &operator=(const CaptureGuard &) = delete;
};

struct BlurredWallpaperCache {
	uint64 paperId = 0;
	QSize sourceSize;
	QRgb samplePixel = 0;
	int blurPct = 100;
	int vibPct = 125;
	QRgb dominantAccent = 0;
	QImage blurred;
};

[[nodiscard]] BlurredWallpaperCache &WallpaperCacheStorage() {
	static BlurredWallpaperCache cache;
	return cache;
}

[[nodiscard]] const QImage &ResolveBlurredWallpaper() {
	auto &cache = WallpaperCacheStorage();
	const auto bg = Window::Theme::Background();
	if (!bg) {
		static const QImage kEmpty;
		return kEmpty;
	}
	const auto &prepared = bg->prepared();
	const auto gradient = prepared.isNull() ? bg->gradientForFill() : QImage();
	const auto &source = !prepared.isNull() ? prepared : gradient;
	if (source.isNull()) {
		cache = {};
		return cache.blurred;
	}
	const auto sample = (source.width() > 3 && source.height() > 3)
		? (source.pixel(source.width() / 2, source.height() / 2)
			^ source.pixel(source.width() / 5, source.height() / 5)
			^ source.pixel((source.width() * 4) / 5, (source.height() * 3) / 10))
		: QRgb(0);
	const auto paperId = bg->id();
	const int blurPct = std::clamp(int(xg_cfg_glass_blur()), 25, 150);
	const int vibPct = std::clamp(int(xg_cfg_glass_vibrancy()), 80, 165);
	if (!cache.blurred.isNull()
		&& cache.paperId == paperId
		&& cache.sourceSize == source.size()
		&& cache.samplePixel == sample
		&& cache.blurPct == blurPct
		&& cache.vibPct == vibPct) {
		return cache.blurred;
	}
	auto small = source.scaled(
		QSize(kBlurSampleSize, kBlurSampleSize),
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation);
	if (small.width() < 24 || small.height() < 24) {
		small = source.scaled(
			QSize(std::max(24, small.width()), std::max(24, small.height())),
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
	}
	if (small.format() != QImage::Format_ARGB32_Premultiplied) {
		small = std::move(small).convertToFormat(
			QImage::Format_ARGB32_Premultiplied);
	}
	// Extract dominant wallpaper accent BEFORE blurring so chroma stays vivid for Adaptive Tint.
	const uint32_t dominant = xg_extract_dominant_accent_argb32(
		small.constBits(),
		small.width(),
		small.height(),
		int(small.bytesPerLine()));
	const int blurR = std::clamp(
		int(std::lround(kBlurRadius * (blurPct / 100.0))),
		3,
		22);
	const int satQ8 = std::clamp((vibPct * 256) / 100, 192, 448);
	const int contrastQ8 = std::clamp(256 + ((vibPct - 100) * 18) / 100, 244, 280);
	xg_liquid_glass_process_rgba(
		small.bits(),
		small.width(),
		small.height(),
		int(small.bytesPerLine()),
		blurR,
		2,
		satQ8,
		contrastQ8,
		0u,
		0);
	cache.paperId = paperId;
	cache.sourceSize = source.size();
	cache.samplePixel = sample;
	cache.blurPct = blurPct;
	cache.vibPct = vibPct;
	cache.dominantAccent = QRgb(dominant);
	cache.blurred = std::move(small);
	return cache.blurred;
}

[[nodiscard]] QRgb AdaptiveWallpaperAccent() {
	if (!xg_cfg_adaptive_chat_tint()) {
		return 0;
	}
	auto &cache = WallpaperCacheStorage();
	const auto bg = Window::Theme::Background();
	if (!bg) {
		return 0;
	}
	if (cache.blurred.isNull() || cache.paperId != bg->id()) {
		(void)ResolveBlurredWallpaper();
	}
	return cache.dominantAccent;
}

void DrawBlurredWallpaperMapped(
		QPainter &p,
		const QWidget *widget,
		const QRectF &localRect) {
	const auto &blurred = ResolveBlurredWallpaper();
	if (blurred.isNull()) {
		return;
	}
	const auto topLevel = widget ? widget->window() : nullptr;
	const auto winSize = (topLevel && !topLevel->size().isEmpty())
		? topLevel->size()
		: QSize(960, 720);
	const auto origin = (widget
		&& topLevel
		&& widget != topLevel
		&& topLevel->isAncestorOf(widget))
		? widget->mapTo(topLevel, localRect.topLeft().toPoint())
		: localRect.topLeft().toPoint();
	// Aspect-preserving cover mapping matching Window::Theme::Background.
	const auto bw = qreal(blurred.width());
	const auto bh = qreal(blurred.height());
	const auto ww = qreal(std::max(1, winSize.width()));
	const auto wh = qreal(std::max(1, winSize.height()));
	const auto scale = std::max(ww / std::max(1., bw), wh / std::max(1., bh));
	const auto visW = ww / scale;
	const auto visH = wh / scale;
	const auto offX = (bw - visW) * 0.5;
	const auto offY = (bh - visH) * 0.5;
	const auto sx = visW / ww;
	const auto sy = visH / wh;
	const auto rx = std::clamp(offX + origin.x() * sx, 0., std::max(0., bw - 2.));
	const auto ry = std::clamp(offY + origin.y() * sy, 0., std::max(0., bh - 2.));
	const auto rw = std::clamp(localRect.width() * sx, 1., std::max(1., bw - rx));
	const auto rh = std::clamp(localRect.height() * sy, 1., std::max(1., bh - ry));
	p.drawImage(localRect, blurred, QRectF(rx, ry, rw, rh));
}

struct BackdropCacheEntry {
	QPointer<QObject> guard;
	QImage blurred;
	double luma = 0.08;
	QRect glassLocalRect;
	QRect srcRect;
	QSize targetSize;
	uint64 dirtySeq = 0;
	crl::time lastCaptureMs = 0;
	uint64 lastUsedTick = 0;
};

[[nodiscard]] uint64 NextBackdropTick() {
	static uint64 tick = 0;
	return ++tick;
}

struct BackdropDirtyState {
	uint64 seq = 1;
	QPointer<QWidget> overlay;
	QPointer<QTimer> trailingTimer;
	crl::time lastTriggerMs = 0;
	bool awaitingEchoPaint = false;
};

class BackdropDirtyFilter final : public QObject {
public:
	explicit BackdropDirtyFilter(
		QWidget *sourceInner,
		QWidget *glassOverlay)
	: QObject(sourceInner) {
		_state.overlay = glassOverlay;
		_state.trailingTimer = new QTimer(this);
		_state.trailingTimer->setSingleShot(true);
		QObject::connect(_state.trailingTimer, &QTimer::timeout, this, [this] {
			if (_state.overlay && _state.overlay->isVisible()) {
				_state.lastTriggerMs = crl::now();
				_state.awaitingEchoPaint = true;
				_state.overlay->update();
			}
		});
		if (glassOverlay) {
			QObject::connect(glassOverlay, &QObject::destroyed, this, [this] {
				if (_state.trailingTimer) {
					_state.trailingTimer->stop();
				}
				deleteLater();
			});
		}
	}

	[[nodiscard]] uint64 sequence() const {
		return _state.seq;
	}

	void notifyOverlayPainted() {
		_state.awaitingEchoPaint = false;
	}

	void ensureTrailingCapture() {
		scheduleTrailingCapture(145);
	}

protected:
	void scheduleTrailingCapture(crl::time waitMs) {
		if (!_state.trailingTimer) {
			return;
		}
		const int ms = std::clamp(int(waitMs), 18, 220);
		if (!_state.trailingTimer->isActive() || _state.trailingTimer->remainingTime() > ms) {
			_state.trailingTimer->start(ms);
		}
	}

	bool eventFilter(QObject *watched, QEvent *event) override {
		if (!InBackdropCapture()) {
			const auto type = event->type();
			if (type == QEvent::Move || type == QEvent::Resize) {
				const auto now = crl::now();
				xg_anim_notify_scroll(uint64_t(std::max<crl::time>(0, now)));
				++_state.seq;
				_state.awaitingEchoPaint = false;
				if (_state.overlay && _state.overlay->isVisible()) {
					const auto interval = crl::time(xg_anim_backdrop_interval_ms(true));
					const auto elapsed = now - _state.lastTriggerMs;
					if (elapsed >= interval) {
						if (_state.trailingTimer) {
							_state.trailingTimer->stop();
						}
						_state.lastTriggerMs = now;
						_state.awaitingEchoPaint = true;
						_state.overlay->update();
					} else {
						// Guarantee one trailing capture right after scrolling/moving stops (> 130ms window).
						scheduleTrailingCapture(std::max<crl::time>(145, interval - elapsed + 16));
					}
				}
			} else if (type == QEvent::Paint) {
				const auto now = crl::now();
				if (_state.awaitingEchoPaint
					&& (now - _state.lastTriggerMs) <= 45) {
					_state.awaitingEchoPaint = false;
				} else if (_state.overlay && _state.overlay->isVisible()) {
					// Zero-cost spatial culling: ignore animations painting outside the glass overlay!
					bool overlapsOverlay = true;
					if (const auto *src = qobject_cast<const QWidget*>(watched)) {
						if (const auto *pe = static_cast<const QPaintEvent*>(event)) {
							const auto *win = _state.overlay->window();
							if (win
								&& win == src->window()
								&& win->isAncestorOf(_state.overlay)
								&& win->isAncestorOf(src)) {
								const auto ovOrigin = _state.overlay->mapTo(win, QPoint(0, 0))
									- src->mapTo(win, QPoint(0, 0));
								const auto ovInSrc = QRect(ovOrigin, _state.overlay->size());
								overlapsOverlay = pe->rect().intersects(ovInSrc);
							}
						}
					}
					if (overlapsOverlay) {
						_state.awaitingEchoPaint = false;
						++_state.seq;
						const auto interval = crl::time(xg_anim_backdrop_interval_ms(false));
						const auto elapsed = now - _state.lastTriggerMs;
						if (elapsed >= interval) {
							if (_state.trailingTimer) {
								_state.trailingTimer->stop();
							}
							_state.lastTriggerMs = now;
							_state.awaitingEchoPaint = true;
							_state.overlay->update();
						} else {
							scheduleTrailingCapture(interval - elapsed + 18);
						}
					}
				}
			}
		}
		return QObject::eventFilter(watched, event);
	}

private:
	BackdropDirtyState _state;
};

std::unordered_map<const QWidget*, std::vector<BackdropCacheEntry>> &BackdropCache() {
	static std::unordered_map<const QWidget*, std::vector<BackdropCacheEntry>> cache;
	return cache;
}

std::unordered_map<const QWidget*, BackdropDirtyFilter*> &DirtyFilters() {
	static std::unordered_map<const QWidget*, BackdropDirtyFilter*> map;
	return map;
}

[[nodiscard]] BackdropCacheEntry *AcquireLiveBackdrop(
		const QWidget *glassWidget,
		const QRectF &glassRect,
		const QWidget *sourceInner,
		const QWidget *sourceViewport) {
	if (!glassWidget
		|| !sourceInner
		|| !sourceInner->isVisible()
		|| glassRect.width() < 8.
		|| glassRect.height() < 8.
		|| InBackdropCapture()) {
		return nullptr;
	}
	const auto win = glassWidget->window();
	if (!win
		|| win != sourceInner->window()
		|| !win->isAncestorOf(glassWidget)
		|| !win->isAncestorOf(sourceInner)) {
		return nullptr;
	}

	auto &cache = BackdropCache();
	auto totalCachedSlots = size_t(0);
	for (auto it = cache.begin(); it != cache.end();) {
		auto &slots = it->second;
		slots.erase(
			std::remove_if(slots.begin(), slots.end(), [](const BackdropCacheEntry &e) {
				return !e.guard;
			}),
			slots.end());
		if (slots.empty()) {
			it = cache.erase(it);
		} else {
			totalCachedSlots += slots.size();
			++it;
		}
	}
	while (totalCachedSlots >= kMaxBackdropCacheEntries && !cache.empty()) {
		auto victimMapIt = cache.begin();
		size_t victimIdx = 0;
		uint64 oldestTick = std::numeric_limits<uint64>::max();
		for (auto it = cache.begin(); it != cache.end(); ++it) {
			for (size_t i = 0; i < it->second.size(); ++i) {
				if (it->second[i].lastUsedTick < oldestTick) {
					oldestTick = it->second[i].lastUsedTick;
					victimMapIt = it;
					victimIdx = i;
				}
			}
		}
		victimMapIt->second.erase(victimMapIt->second.begin() + victimIdx);
		--totalCachedSlots;
		if (victimMapIt->second.empty()) {
			cache.erase(victimMapIt);
		}
	}

	const auto localAligned = glassRect.toAlignedRect();
	const auto isOrbLike = (std::abs(localAligned.width() - localAligned.height()) <= 8)
		&& (localAligned.width() <= 68);
	auto &slots = cache[glassWidget];
	const bool firstForWidget = slots.empty();
	BackdropCacheEntry *entryPtr = nullptr;
	for (auto &slot : slots) {
		if (slot.glassLocalRect == localAligned) {
			entryPtr = &slot;
			break;
		}
	}
	if (!entryPtr) {
		for (auto &slot : slots) {
			const auto sOrb = (std::abs(slot.glassLocalRect.width() - slot.glassLocalRect.height()) <= 8)
				&& (slot.glassLocalRect.width() <= 68);
			if (sOrb == isOrbLike
				&& std::abs(slot.glassLocalRect.x() - localAligned.x()) <= 24
				&& std::abs(slot.glassLocalRect.width() - localAligned.width()) <= 36
				&& std::abs(slot.glassLocalRect.y() - localAligned.y()) <= 6
				&& std::abs(slot.glassLocalRect.height() - localAligned.height()) <= 10) {
				entryPtr = &slot;
				break;
			}
		}
	}
	if (!entryPtr) {
		if (slots.size() < kMaxBackdropSlotsPerWidget) {
			slots.emplace_back();
			entryPtr = &slots.back();
		} else {
			auto oldest = std::min_element(
				slots.begin(),
				slots.end(),
				[](const BackdropCacheEntry &a, const BackdropCacheEntry &b) {
					return a.lastUsedTick < b.lastUsedTick;
				});
			entryPtr = &(*oldest);
		}
	}

	auto &entry = *entryPtr;
	entry.glassLocalRect = localAligned;
	entry.lastUsedTick = NextBackdropTick();
	if (!entry.guard) {
		auto *nonConst = const_cast<QWidget*>(glassWidget);
		entry.guard = nonConst;
		if (firstForWidget) {
			QObject::connect(nonConst, &QObject::destroyed, [glassWidget] {
				BackdropCache().erase(glassWidget);
			});
		}
	}

	const auto glassInWin = glassWidget->mapTo(
		win,
		glassRect.topLeft().toPoint());
	const auto innerInWin = sourceInner->mapTo(win, QPoint(0, 0));
	const auto innerOrigin = glassInWin - innerInWin;
	const auto targetInInner = QRect(innerOrigin, glassRect.size().toSize());
	auto clipInInner = sourceInner->rect();
	if (sourceViewport
		&& sourceViewport->window() == win
		&& win->isAncestorOf(sourceViewport)) {
		const auto vpInWin = sourceViewport->mapTo(win, QPoint(0, 0));
		const auto vpOrigin = vpInWin - innerInWin;
		clipInInner = clipInInner.intersected(
			QRect(vpOrigin, sourceViewport->size()));
	}
	const auto validSrc = targetInInner.intersected(clipInInner);
	const auto targetSize = targetInInner.size();
	uint64 seq = 1;
	BackdropDirtyFilter *dirtyFilter = nullptr;
	if (const auto fit = DirtyFilters().find(glassWidget);
			fit != DirtyFilters().end() && fit->second) {
		dirtyFilter = fit->second;
		dirtyFilter->notifyOverlayPainted();
		seq = dirtyFilter->sequence();
	}

	if (xg_anim_is_window_minimized()) {
		return entry.blurred.isNull() ? nullptr : &entry;
	}

	const auto now = crl::now();
	const auto moved = (entry.srcRect != targetInInner)
		|| (entry.targetSize != targetSize);
	const auto unchanged = !entry.blurred.isNull()
		&& !moved
		&& entry.dirtySeq == seq;
	const auto minInterval = crl::time(xg_anim_backdrop_interval_ms(moved));
	const bool scrolling = xg_anim_is_scrolling(uint64_t(std::max<crl::time>(0, now)));
	// Zero-lag scroll governor:
	// - Small floating orbs never re-render widget trees mid-scroll (1 crisp trailing capture on settle).
	// - Bars throttle to ~8 Hz max during scroll AND share a 28ms global per-frame render budget
	//   so TopBar + ComposeBar + PinnedBar + SearchBar never stack software renders in one frame.
	static crl::time gLastLiveRenderMs = 0;
	if (scrolling && !entry.blurred.isNull()) {
		if (dirtyFilter) {
			dirtyFilter->ensureTrailingCapture();
		}
		if (isOrbLike || (now - gLastLiveRenderMs) < 28) {
			return &entry;
		}
	}
	const auto effectiveInterval = scrolling
		? std::max<crl::time>(minInterval, 120)
		: std::max<crl::time>(minInterval, moved ? 115 : 220);
	if (unchanged
		|| (!entry.blurred.isNull() && (now - entry.lastCaptureMs) < effectiveInterval)) {
		return &entry;
	}

	const auto imgW = std::clamp(int(std::lround(glassRect.width() * kLiveCaptureScale)), 24, 224);
	const auto imgH = std::clamp(int(std::lround(glassRect.height() * kLiveCaptureScale)), 24, 96);
	if (entry.blurred.isNull()
		|| entry.blurred.width() != imgW
		|| entry.blurred.height() != imgH
		|| entry.blurred.format() != QImage::Format_ARGB32_Premultiplied) {
		entry.blurred = QImage(imgW, imgH, QImage::Format_ARGB32_Premultiplied);
	}
	const bool isDark = IsDarkPalette();
	const bool noWallpaper = sourceInner->property("xgNoWallpaper").toBool();
	entry.blurred.fill(noWallpaper
		? st::dialogsBg->c
		: (isDark ? QColor(10, 10, 16, 255) : QColor(240, 245, 252, 255)));

	{
		CaptureGuard guard;
		QPainter cp(&entry.blurred);
		cp.setRenderHint(QPainter::SmoothPixmapTransform, true);
		const auto sx = qreal(imgW) / std::max(1., glassRect.width());
		const auto sy = qreal(imgH) / std::max(1., glassRect.height());
		cp.scale(sx, sy);

		if (!noWallpaper) {
			DrawBlurredWallpaperMapped(
				cp,
				glassWidget,
				QRectF(0., 0., glassRect.width(), glassRect.height()));
		}

		if (!validSrc.isEmpty()) {
			const auto dstOffset = validSrc.topLeft() - targetInInner.topLeft();
			const_cast<QWidget*>(sourceInner)->render(
				&cp,
				dstOffset,
				QRegion(validSrc),
				QWidget::DrawChildren);
		}
	}
	gLastLiveRenderMs = now;

	// Fast Rust v0.5 AVX2 Liquid Glass 2.0 optics pipeline (2-pass blur + O(perimeter) refraction + SIMD vibrancy).
	const int blurPct = std::clamp(int(xg_cfg_glass_blur()), 25, 150);
	const int vibPct = std::clamp(int(xg_cfg_glass_vibrancy()), 80, 165);
	const int cfgRefract = std::clamp(int(xg_cfg_glass_refract()), 0, 4);
	const int blurR = std::clamp(
		int(std::lround(std::min(imgW, imgH) * 0.22 * (blurPct / 100.0))),
		2,
		15);
	const int satQ8 = std::clamp(
		int(std::lround((vibPct * 256.0) / 100.0)) + (isDark ? 16 : 0),
		192,
		448);
	const int contrastQ8 = std::clamp(
		256 + ((vibPct - 100) * 18) / 100 + (isDark ? 8 : 4),
		244,
		284);
	const int refractPx = (cfgRefract > 0 && std::min(imgW, imgH) >= 24)
		? std::min(cfgRefract, std::max(1, std::min(imgW, imgH) / 12))
		: 0;
	xg_liquid_glass_process_rgba(
		entry.blurred.bits(),
		entry.blurred.width(),
		entry.blurred.height(),
		int(entry.blurred.bytesPerLine()),
		blurR,
		2,
		satQ8,
		contrastQ8,
		0u,
		refractPx);
	entry.luma = MeasureImageLuminanceRust(entry.blurred);
	entry.srcRect = targetInInner;
	entry.targetSize = targetSize;
	entry.dirtySeq = seq;
	entry.lastCaptureMs = now;
	return &entry;
}

struct AvatarHeroEntry {
	quint64 key = 0;
	QSize targetSize;
	qint64 cacheKey = 0;
	QImage image;
};

[[nodiscard]] std::deque<AvatarHeroEntry> &AvatarHeroCacheStorage() {
	static std::deque<AvatarHeroEntry> cache;
	return cache;
}

[[nodiscard]] QImage ResolveBlurredAvatarHero(
		const QImage &avatar,
		quint64 key) {
	if (avatar.isNull()) {
		return {};
	}
	auto &cache = AvatarHeroCacheStorage();
	const auto avKey = avatar.cacheKey();
	constexpr auto sampleSize = QSize(240, 180);
	for (const auto &it : cache) {
		if (it.key == key && it.cacheKey == avKey) {
			return it.image;
		}
	}
	auto scaled = avatar.scaled(
		sampleSize,
		Qt::KeepAspectRatioByExpanding,
		Qt::SmoothTransformation);
	if (scaled.width() > sampleSize.width() || scaled.height() > sampleSize.height()) {
		const auto x = std::max(0, (scaled.width() - sampleSize.width()) / 2);
		const auto y = std::max(0, (scaled.height() - sampleSize.height()) / 3);
		scaled = scaled.copy(x, y, sampleSize.width(), sampleSize.height());
	}
	if (scaled.format() != QImage::Format_ARGB32_Premultiplied) {
		scaled = std::move(scaled).convertToFormat(
			QImage::Format_ARGB32_Premultiplied);
	}
	xg_liquid_glass_process_rgba(
		scaled.bits(),
		scaled.width(),
		scaled.height(),
		int(scaled.bytesPerLine()),
		13,
		2,
		336,
		260,
		0u,
		0);
	if (cache.size() >= kMaxAvatarHeroCacheEntries) {
		cache.pop_back();
	}
	cache.push_front({ key, sampleSize, avKey, scaled });
	return scaled;
}

void DrawSpecularBorder(
		QPainter &p,
		const QPainterPath &path,
		const QRectF &rect,
		qreal accentMix,
		qreal hover = 0.,
		qreal radius = -1.,
		bool isEllipse = false) {
	const auto pal = CurrentAccentPalette();
	const auto mix = std::clamp(accentMix, 0., 1.);
	const bool isDark = IsDarkPalette();

	// Pass 1: Diagonal optical Fresnel border (bright crystal catchlight upper-left -> accent prism lower-right).
	auto penGrad = QLinearGradient(rect.topLeft(), rect.bottomRight());

	const auto topNeutral = isDark
		? QColor(255, 255, 255, int(176 + hover * 48))
		: QColor(255, 255, 255, int(222 + hover * 28));
	const auto topAccent = isDark
		? MixColors(
			QColor(255, 255, 255, int(218 + hover * 34)),
			WithAlpha(pal.bright, int(226 + hover * 26)),
			0.30)
		: MixColors(
			QColor(255, 255, 255, int(230 + hover * 22)),
			WithAlpha(pal.bright, int(166 + hover * 32)),
			0.30);

	const auto midNeutral = isDark
		? QColor(255, 255, 255, int(52 + hover * 20))
		: QColor(24, 38, 66, int(30 + hover * 16));
	const auto midAccent = WithAlpha(
		isDark ? pal.bright : pal.primary,
		ScaleGlowAlpha(int((isDark ? 132 : 96) + hover * 36)));

	const auto botNeutral = WithAlpha(
		isDark ? pal.bright : pal.primary,
		ScaleGlowAlpha(int((isDark ? 104 : 74) + hover * 34)));
	const auto botAccent = WithAlpha(
		isDark ? pal.bright : pal.primary,
		ScaleGlowAlpha(int((isDark ? 148 : 114) + hover * 32)));

	penGrad.setColorAt(0.0, MixColors(topNeutral, topAccent, mix));
	penGrad.setColorAt(0.32, MixColors(midNeutral, midAccent, mix));
	penGrad.setColorAt(0.72, isDark ? QColor(255, 255, 255, 26) : QColor(20, 32, 58, 22));
	penGrad.setColorAt(1.0, MixColors(botNeutral, botAccent, mix));

	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QBrush(penGrad), 1.0));
	p.drawPath(path);

	// Pass 2: Fast unclipped 1px inner refractive bevel (zero software setClipPath allocation!).
	if (rect.width() >= 28. && rect.height() >= 22.) {
		const auto insetRect = rect.adjusted(1.0, 1.0, -1.0, -1.0);
		auto innerGrad = QLinearGradient(insetRect.topLeft(), insetRect.bottomRight());
		innerGrad.setColorAt(0.0, QColor(255, 255, 255, isDark ? int(48 + hover * 22) : int(112 + hover * 28)));
		innerGrad.setColorAt(0.36, QColor(255, 255, 255, 0));
		innerGrad.setColorAt(1.0, WithAlpha(pal.bright, ScaleGlowAlpha(isDark ? 24 : 18)));
		p.setPen(QPen(QBrush(innerGrad), 1.0));
		if (isEllipse) {
			p.drawEllipse(insetRect);
		} else {
			const auto innerR = (radius >= 0.)
				? std::max(0., std::min({ radius - 1.0, insetRect.width() * 0.5, insetRect.height() * 0.5 }))
				: std::min({ 14.0, insetRect.width() * 0.45, insetRect.height() * 0.45 });
			p.drawRoundedRect(insetRect, innerR, innerR);
		}
	}

	// Pass 3: Fast unclipped top-edge optical catchlight safely inset past the corner arcs.
	if (!isEllipse) {
		const auto rSafe = (radius >= 0.) ? (radius + 2.0) : 16.0;
		const auto cornerSafeInset = std::max({ 14., rSafe, std::min(24., rect.width() * 0.16) });
		if (rect.width() > cornerSafeInset * 2. + 12. && rect.height() >= 20.) {
			const auto x0 = rect.left() + cornerSafeInset;
			const auto x1 = rect.right() - cornerSafeInset;
			auto topRidge = QLinearGradient(
				QPointF(x0, rect.top() + 1.0),
				QPointF(x1, rect.top() + 1.0));
			const int ridgeAlpha = int((isDark ? 74 : 150) + mix * 38 + hover * 24);
			topRidge.setColorAt(0.0, QColor(255, 255, 255, 0));
			topRidge.setColorAt(0.24, QColor(255, 255, 255, std::min(235, ridgeAlpha)));
			topRidge.setColorAt(0.50, QColor(255, 255, 255, std::min(250, ridgeAlpha + 26)));
			topRidge.setColorAt(0.76, QColor(255, 255, 255, std::min(235, ridgeAlpha)));
			topRidge.setColorAt(1.0, QColor(255, 255, 255, 0));
			p.setPen(QPen(QBrush(topRidge), 1.0));
			p.drawLine(
				QPointF(x0, rect.top() + 1.0),
				QPointF(x1, rect.top() + 1.0));
		}
	}
}

[[nodiscard]] qreal BubbleCornerRadius(
		Ui::BubbleCornerRounding corner,
		int radiusSmall,
		int radiusLarge) {
	switch (corner) {
	case Ui::BubbleCornerRounding::Large: return radiusLarge;
	case Ui::BubbleCornerRounding::Small: return radiusSmall;
	case Ui::BubbleCornerRounding::Tail:
	case Ui::BubbleCornerRounding::None: return 0.;
	}
	return 0.;
}

[[nodiscard]] QPainterPath BuildBubbleOutlinePath(
		const QRectF &r,
		qreal tl,
		qreal tr,
		qreal br,
		qreal bl,
		bool hasLeftTail,
		bool hasRightTail,
		qreal tailW,
		qreal tailH) {
	auto path = QPainterPath();
	const auto maxR = std::min(r.width(), r.height()) * 0.5;
	tl = std::min(tl, maxR);
	tr = std::min(tr, maxR);
	br = hasRightTail ? 0. : std::min(br, maxR);
	bl = hasLeftTail ? 0. : std::min(bl, maxR);

	path.moveTo(r.left() + tl, r.top());
	path.lineTo(r.right() - tr, r.top());
	if (tr > 0.) {
		path.arcTo(
			QRectF(r.right() - 2 * tr, r.top(), 2 * tr, 2 * tr),
			90,
			-90);
	}
	if (hasRightTail) {
		const auto tH = std::min(tailH, std::max(4., r.height() - tr));
		path.lineTo(r.right(), r.bottom() - tH);
		path.cubicTo(
			QPointF(r.right(), r.bottom() - tH * 0.70),
			QPointF(r.right() + tailW * 0.38, r.bottom() - tH * 0.28),
			QPointF(r.right() + tailW - 0.3, r.bottom() - 0.5));
		path.quadTo(
			QPointF(r.right() + tailW, r.bottom()),
			QPointF(r.right() + tailW - 1.1, r.bottom()));
	} else {
		path.lineTo(r.right(), r.bottom() - br);
		if (br > 0.) {
			path.arcTo(
				QRectF(r.right() - 2 * br, r.bottom() - 2 * br, 2 * br, 2 * br),
				0,
				-90);
		}
	}
	if (hasLeftTail) {
		const auto tH = std::min(tailH, std::max(4., r.height() - tl));
		path.lineTo(r.left() - tailW + 1.1, r.bottom());
		path.quadTo(
			QPointF(r.left() - tailW, r.bottom()),
			QPointF(r.left() - tailW + 0.3, r.bottom() - 0.5));
		path.cubicTo(
			QPointF(r.left() - tailW * 0.38, r.bottom() - tH * 0.28),
			QPointF(r.left(), r.bottom() - tH * 0.70),
			QPointF(r.left(), r.bottom() - tH));
	} else {
		path.lineTo(r.left() + bl, r.bottom());
		if (bl > 0.) {
			path.arcTo(
				QRectF(r.left(), r.bottom() - 2 * bl, 2 * bl, 2 * bl),
				270,
				-90);
		}
	}
	path.lineTo(r.left(), r.top() + tl);
	if (tl > 0.) {
		path.arcTo(
			QRectF(r.left(), r.top(), 2 * tl, 2 * tl),
			180,
			-90);
	}
	path.closeSubpath();
	return path;
}

} // namespace

void LoadThemePreferences(const QString &workingDir) {
	auto &paths = PrefsPathsStorage();
	if (!workingDir.isEmpty()) {
		paths.binPath = workingDir + QStringLiteral("tdata/xenongram_settings.bin");
		paths.legacyJsonPath = workingDir + QStringLiteral("tdata/xenon_accent.json");
	}
	if (paths.binPath.isEmpty()) {
		return;
	}
	const QByteArray binUtf8 = paths.binPath.toUtf8();
	const bool loadedBin = xg_settings_load(binUtf8.constData());
	// Seamless one-time migration from legacy v10 tdata/xenon_accent.json if binary store didn't exist yet.
	if (!loadedBin && !paths.legacyJsonPath.isEmpty()) {
		QFile file(paths.legacyJsonPath);
		if (file.open(QIODevice::ReadOnly)) {
			const auto doc = QJsonDocument::fromJson(file.readAll());
			if (doc.isObject()) {
				const auto obj = doc.object();
				if (const auto hex = obj.value(QStringLiteral("accent")).toString();
						!hex.isEmpty()) {
					const QColor parsed(hex);
					if (parsed.isValid()) {
						xg_cfg_set_accent_argb(uint32_t(parsed.toRgb().rgba()), true);
					}
				}
				if (obj.contains(QStringLiteral("transparency"))) {
					xg_cfg_set_glass_transparency(
						int32_t(obj.value(QStringLiteral("transparency")).toInt(66)));
				}
				if (obj.contains(QStringLiteral("glow"))) {
					xg_cfg_set_glass_glow(
						int32_t(obj.value(QStringLiteral("glow")).toInt(105)));
				}
				SaveThemePreferences();
			}
		}
	}
	paths.lastOpticsSig = CurrentOpticsSignature();
	Ui::SetLiquidGlassParams(
		AccentColor().rgba(),
		int(xg_cfg_glass_transparency()),
		int(xg_cfg_glass_glow()));
}

void SaveThemePreferences() {
	const auto &paths = PrefsPathsStorage();
	if (paths.binPath.isEmpty()) {
		return;
	}
	QDir().mkpath(QFileInfo(paths.binPath).absolutePath());
	const QByteArray binUtf8 = paths.binPath.toUtf8();
	xg_settings_save(binUtf8.constData());
}

bool IsDarkPalette() {
	return st::windowBg->c.lightness() < 128;
}

QColor DefaultAccentColor() {
	return kGlassCrimsonAccent;
}

QColor AccentColor() {
	QColor base = kGlassCrimsonAccent;
	if (xg_cfg_has_explicit_accent()) {
		const QColor parsed = QColor::fromRgba(QRgb(xg_cfg_accent_argb()));
		if (parsed.isValid() && parsed.alpha() > 0) {
			base = parsed;
		}
	} else {
		const auto paletteAccent = st::windowBgActive->c;
		if (paletteAccent.isValid() && paletteAccent.alpha() > 0) {
			base = paletteAccent;
		}
	}
	if (const QRgb adaptive = AdaptiveWallpaperAccent(); adaptive != 0) {
		return MixColors(base, QColor::fromRgba(adaptive), 0.36);
	}
	return base;
}

AccentPalette CurrentAccentPalette() {
	return BuildAccentPalette(AccentColor());
}

void SetAccentColor(const QColor &color, bool persist) {
	if (!color.isValid()) {
		return;
	}
	xg_cfg_set_accent_argb(uint32_t(color.toRgb().rgba()), true);
	Ui::SetLiquidGlassParams(
		AccentColor().rgba(),
		int(xg_cfg_glass_transparency()),
		int(xg_cfg_glass_glow()));
	if (persist) {
		SaveThemePreferences();
	}
	TrimCachedBackdrops(true);
	RepaintAllWindows();
}

void ResetAccentColor(bool persist) {
	xg_cfg_reset_design_defaults();
	Ui::SetLiquidGlassParams(
		AccentColor().rgba(),
		int(xg_cfg_glass_transparency()),
		int(xg_cfg_glass_glow()));
	if (persist) {
		SaveThemePreferences();
	}
	TrimCachedBackdrops(true);
	RepaintAllWindows();
}

int GlassTransparencyPercent() {
	return int(xg_cfg_glass_transparency());
}

void SetGlassTransparencyPercent(int percent, bool persist) {
	const auto clamped = int32_t(std::clamp(percent, 15, 85));
	if (xg_cfg_glass_transparency() == clamped) {
		return;
	}
	xg_cfg_set_glass_transparency(clamped);
	Ui::SetLiquidGlassParams(
		AccentColor().rgba(),
		int(xg_cfg_glass_transparency()),
		int(xg_cfg_glass_glow()));
	if (persist) {
		SaveThemePreferences();
	}
	gThemeEpoch.fetch_add(1, std::memory_order_relaxed);
	DialogRowCacheStorage().clear();
	RepaintAllWindows();
}

int GlassGlowPercent() {
	return int(xg_cfg_glass_glow());
}

void SetGlassGlowPercent(int percent, bool persist) {
	const auto clamped = int32_t(std::clamp(percent, 35, 160));
	if (xg_cfg_glass_glow() == clamped) {
		return;
	}
	xg_cfg_set_glass_glow(clamped);
	Ui::SetLiquidGlassParams(
		AccentColor().rgba(),
		int(xg_cfg_glass_transparency()),
		int(xg_cfg_glass_glow()));
	if (persist) {
		SaveThemePreferences();
	}
	gThemeEpoch.fetch_add(1, std::memory_order_relaxed);
	BubbleRimCacheStorage().clear();
	DialogRowCacheStorage().clear();
	RepaintAllWindows();
}

void RepaintAllWindows() {
	auto &paths = PrefsPathsStorage();
	const auto sig = CurrentOpticsSignature();
	const bool opticsChanged = (paths.lastOpticsSig != sig);
	paths.lastOpticsSig = sig;
	if (opticsChanged) {
		Ui::SetLiquidGlassParams(
			AccentColor().rgba(),
			int(xg_cfg_glass_transparency()),
			int(xg_cfg_glass_glow()));
		TrimCachedBackdrops(true);
	} else {
		TrimCachedBackdrops(false);
	}
	for (auto *w : QApplication::topLevelWidgets()) {
		if (w && w->isVisible()) {
			w->update();
		}
	}
}

bool InBackdropCapture() {
	return gBackdropCaptureDepth > 0;
}

int BackdropCaptureDepth() {
	return gBackdropCaptureDepth;
}

void InstallBackdropDirtyTracker(QWidget *sourceInner, QWidget *glassOverlay) {
	if (!sourceInner || !glassOverlay) {
		return;
	}
	if (const auto existing = DirtyFilters().find(glassOverlay);
			existing != DirtyFilters().end() && existing->second) {
		if (existing->second->parent() == sourceInner) {
			return;
		}
		existing->second->deleteLater();
	}
	auto *filter = new BackdropDirtyFilter(sourceInner, glassOverlay);
	sourceInner->installEventFilter(filter);
	DirtyFilters()[glassOverlay] = filter;
	QObject::connect(glassOverlay, &QObject::destroyed, [glassOverlay] {
		DirtyFilters().erase(glassOverlay);
	});
}

void TrimCachedBackdrops(bool aggressive) {
	auto &cache = BackdropCache();
	for (auto it = cache.begin(); it != cache.end();) {
		auto &slots = it->second;
		slots.erase(
			std::remove_if(slots.begin(), slots.end(), [&](const BackdropCacheEntry &e) {
				auto *w = qobject_cast<QWidget*>(e.guard.data());
				return aggressive || !w || !w->isVisible();
			}),
			slots.end());
		if (slots.empty()) {
			it = cache.erase(it);
		} else {
			++it;
		}
	}
	if (aggressive) {
		gThemeEpoch.fetch_add(1, std::memory_order_relaxed);
		AvatarHeroCacheStorage().clear();
		BubbleRimCacheStorage().clear();
		DialogRowCacheStorage().clear();
		WallpaperCacheStorage() = {};
	} else {
		auto &heroes = AvatarHeroCacheStorage();
		while (heroes.size() > 1) {
			heroes.pop_back();
		}
	}
}

void PaintLiquidGlassSurface(
		QPainter &p,
		const QRectF &rect,
		const QWidget *glassWidget,
		const LiquidGlassStyle &style,
		const QWidget *sourceInner,
		const QWidget *sourceViewport) {
	if (rect.isEmpty() || rect.width() < 4. || rect.height() < 4.) {
		return;
	}
	const auto pal = CurrentAccentPalette();
	const auto r = std::min({ style.radius, rect.width() * 0.5, rect.height() * 0.5 });
	const auto inner = rect.adjusted(0.5, 0.5, -0.5, -0.5);
	auto path = QPainterPath();
	path.addRoundedRect(inner, r, r);

	p.save();
	auto hq = PainterHighQualityEnabler(p);

	if (style.outerFill.isValid() && style.outerFill.alpha() > 0) {
		QPainterPath outerPath;
		outerPath.addRect(rect);
		outerPath.addPath(path);
		p.setPen(Qt::NoPen);
		p.setBrush(style.outerFill);
		p.drawPath(outerPath);
	}

	// Layer 1: Soft offset contact drop shadow tucked cleanly beneath the glass pill (never muddy under the top rim).
	const bool isDark = IsDarkPalette();
	if (style.floatingShadow) {
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(QColor(0, 0, 0, isDark ? 48 : 24), 1.8));
		p.drawRoundedRect(inner.translated(0., 1.0), r, r);
	}

	// Layer 2: Clipped live scene backdrop + Rust optical Gaussian blur + curved-lens refraction + vibrancy.
	double luma = isDark ? 0.14 : 0.84;
	const bool allowWallpaperFallback = glassWidget
		&& glassWidget->property("xgAllowWallpaperFallback").toBool();
	const auto *entry = AcquireLiveBackdrop(
		glassWidget,
		rect,
		sourceInner,
		sourceViewport);
	const bool needsClip = (entry != nullptr) || allowWallpaperFallback;
	if (needsClip) {
		p.save();
		p.setClipPath(path);
		if (entry) {
			luma = entry->luma;
			const auto zoomSrc = (rect.height() <= 160.)
				? QRectF(entry->blurred.rect()).adjusted(
					entry->blurred.width() * 0.025,
					entry->blurred.height() * 0.025,
					-entry->blurred.width() * 0.025,
					-entry->blurred.height() * 0.025)
				: QRectF(entry->blurred.rect());
			p.drawImage(inner, entry->blurred, zoomSrc);
		} else {
			p.fillPath(
				path,
				isDark
					? QColor(10, 10, 18, ScaleGlassAlpha(64, 26, 120))
					: QColor(246, 248, 253, ScaleGlassAlpha(124, 58, 178)));
			const qreal prevOp = p.opacity();
			p.setOpacity(prevOp * (isDark ? 0.90 : 0.62));
			DrawBlurredWallpaperMapped(p, glassWidget, rect);
			p.setOpacity(prevOp);
		}
	}

	// Layer 3: Luminance-adaptive translucent Liquid Glass 2.0 crystal veil.
	const auto adapt = isDark ? std::clamp(luma / 0.65, 0., 1.) : std::clamp((1. - luma) * 0.6, 0., 0.55);
	const auto alpha = ScaleGlassAlpha(
		int(style.baseAlpha - 18 + adapt * 34 + style.hover * 16),
		isDark ? 34 : 58,
		isDark ? 168 : 182);
	auto veil = QLinearGradient(inner.topLeft(), inner.bottomRight());
	if (style.activeCrimson) {
		const auto topA = std::clamp(std::max(alpha + 66, 174), 152, 224);
		const auto botA = std::clamp(std::max(alpha + 84, 196), 172, 238);
		veil.setColorAt(0.0, WithAlpha(MixColors(pal.primary, pal.bright, 0.22), topA));
		veil.setColorAt(0.52, WithAlpha(pal.primary, std::min(234, topA + 12)));
		veil.setColorAt(1.0, WithAlpha(pal.deep, botA));
	} else if (isDark) {
		const auto crystalTop = MixColors(QColor(28, 30, 46), pal.deep, 0.14);
		const auto crystalBot = MixColors(QColor(10, 11, 20), pal.deep, 0.08);
		veil.setColorAt(0.0, WithAlpha(crystalTop, alpha));
		veil.setColorAt(1.0, WithAlpha(crystalBot, std::min(184, alpha + 18)));
	} else {
		const auto pearlTop = MixColors(QColor(254, 255, 255), pal.bright, 0.07);
		const auto pearlBot = MixColors(QColor(238, 244, 254), pal.primary, 0.06);
		veil.setColorAt(0.0, WithAlpha(pearlTop, std::min(188, alpha + 18)));
		veil.setColorAt(1.0, WithAlpha(pearlBot, std::min(202, alpha + 30)));
	}
	const auto fillSurface = [&](const QBrush &brush) {
		if (needsClip) {
			p.fillRect(inner, brush);
		} else {
			p.setPen(Qt::NoPen);
			p.setBrush(brush);
			p.drawPath(path);
		}
	};
	fillSurface(veil);

	// Layer 4: Fast zero-sqrt diagonal crystal specular sheen (replaces CPU-heavy QRadialGradient).
	if (style.drawCaustic) {
		auto caustic = QLinearGradient(
			inner.topLeft(),
			QPointF(inner.left() + inner.width() * 0.22, inner.top() + inner.height() * 0.56));
		caustic.setColorAt(0.0, QColor(255, 255, 255, (style.activeCrimson || !isDark) ? 116 : int(76 + style.hover * 28)));
		caustic.setColorAt(0.36, QColor(255, 255, 255, (style.activeCrimson || !isDark) ? 38 : 22));
		caustic.setColorAt(1.0, QColor(255, 255, 255, 0));
		fillSurface(caustic);
	}

	// Layer 5: Dynamic lower optical accent prism refraction bounce inside crystal glass.
	if (style.drawCrimsonEdge) {
		auto bounce = QLinearGradient(
			QPointF(inner.left(), inner.bottom() - inner.height() * 0.34),
			inner.bottomLeft());
		bounce.setColorAt(0.0, WithAlpha(pal.primary, 0));
		bounce.setColorAt(1.0, WithAlpha(
			pal.bright,
			ScaleGlowAlpha(style.activeCrimson ? 78 : int(48 + style.hover * 28))));
		fillSurface(bounce);
	}

	if (needsClip) {
		p.restore();
	}

	// Layer 6: 1px asymmetric optical Fresnel specular border (zero setClipPath!).
	DrawSpecularBorder(p, path, inner, style.activeCrimson ? 1.0 : 0.0, style.hover, r, false);
	p.restore();
}

void PaintLiquidGlassOrb(
		QPainter &p,
		const QRectF &rect,
		const QWidget *glassWidget,
		bool crimson,
		qreal hover,
		bool floatingShadow,
		const QWidget *sourceInner,
		const QWidget *sourceViewport,
		qreal accentMix) {
	if (rect.isEmpty() || rect.width() < 4. || rect.height() < 4.) {
		return;
	}
	const auto mix = (accentMix >= 0.)
		? std::clamp(accentMix, 0., 1.)
		: (crimson ? 1.0 : 0.0);
	const auto pal = CurrentAccentPalette();
	const auto inner = rect.adjusted(0.5, 0.5, -0.5, -0.5);
	QPainterPath path;
	path.addEllipse(inner);

	p.save();
	PainterHighQualityEnabler hq(p);

	const bool isDark = IsDarkPalette();
	if (floatingShadow) {
		p.setPen(QPen(QColor(0, 0, 0, isDark ? 50 : 24), 1.8));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(inner.translated(0., 1.0));
	}

	p.save();
	p.setClipPath(path);

	double luma = isDark ? 0.14 : 0.84;
	if (const auto *entry = AcquireLiveBackdrop(
			glassWidget,
			rect,
			sourceInner,
			sourceViewport)) {
		luma = entry->luma;
		p.drawImage(inner, entry->blurred, QRectF(entry->blurred.rect()));
	}

	const auto adapt = isDark ? std::clamp(luma / 0.65, 0., 1.) : 0.28;
	const auto neutralAlpha = ScaleGlassAlpha(
		int((sourceInner ? 96 : 82) + adapt * 28 + hover * 24),
		isDark ? 36 : 84,
		isDark ? 162 : 186);
	const auto accentTopAlpha = std::clamp(int(206 + hover * 28), 186, 242);
	const auto accentBotAlpha = std::clamp(int(222 + hover * 24), 204, 248);

	const auto baseNeutralTop = isDark ? QColor(42, 42, 62, neutralAlpha) : QColor(252, 253, 255, neutralAlpha);
	const auto baseNeutralMid = isDark ? QColor(22, 22, 34, std::min(194, neutralAlpha + 14)) : QColor(245, 248, 254, std::min(234, neutralAlpha + 14));
	const auto baseNeutralBot = isDark ? QColor(12, 12, 20, std::min(208, neutralAlpha + 26)) : QColor(235, 240, 250, std::min(242, neutralAlpha + 22));

	const auto topCol = MixColors(
		MixColors(baseNeutralTop, WithAlpha(pal.primary, neutralAlpha), 0.16),
		WithAlpha(pal.bright, accentTopAlpha),
		mix);
	const auto midCol = MixColors(
		MixColors(baseNeutralMid, WithAlpha(pal.deep, baseNeutralMid.alpha()), isDark ? 0.22 : 0.12),
		WithAlpha(pal.primary, std::min(244, accentTopAlpha + 8)),
		mix);
	const auto botCol = MixColors(
		MixColors(baseNeutralBot, WithAlpha(pal.deep, baseNeutralBot.alpha()), isDark ? 0.24 : 0.14),
		WithAlpha(pal.deep, accentBotAlpha),
		mix);

	auto fill = QLinearGradient(inner.topLeft(), inner.bottomLeft());
	fill.setColorAt(0.0, topCol);
	fill.setColorAt(0.48, midCol);
	fill.setColorAt(1.0, botCol);
	p.fillRect(inner, fill);

	// Top curved crystal caustic reflection (zero-sqrt linear sweep).
	auto dome = QLinearGradient(
		QPointF(inner.left() + inner.width() * 0.25, inner.top()),
		QPointF(inner.center().x(), inner.top() + inner.height() * 0.56));
	dome.setColorAt(0.0, QColor(255, 255, 255, int(74 + mix * 40 + hover * 22)));
	dome.setColorAt(0.48, QColor(255, 255, 255, int(18 + mix * 12)));
	dome.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.fillRect(inner, dome);

	// Lower inner optical accent bounce.
	auto bounce = QLinearGradient(
		QPointF(inner.left(), inner.bottom() - inner.height() * 0.30),
		inner.bottomLeft());
	bounce.setColorAt(0.0, WithAlpha(pal.primary, 0));
	bounce.setColorAt(1.0, WithAlpha(
		pal.bright,
		ScaleGlowAlpha(int(36 + mix * 38 + hover * 24))));
	p.fillRect(inner, bounce);

	p.restore();

	DrawSpecularBorder(p, path, inner, mix, hover, inner.width() * 0.5, true);
	p.restore();
}

void PaintAvatarAmbientBackdrop(
		QPainter &p,
		const QRect &rect,
		const QRect &clip,
		const QImage &avatar,
		quint64 key,
		qreal scrollProgress,
		qreal cornerRadius,
		bool roundBottom) {
	if (rect.isEmpty()) {
		return;
	}
	if (avatar.isNull()) {
		PaintProfileTopBarBackdrop(p, rect, clip, cornerRadius, roundBottom);
		return;
	}
	const auto pal = CurrentAccentPalette();
	p.save();
	if (roundBottom && cornerRadius > 0.) {
		auto path = QPainterPath();
		path.addRoundedRect(
			QRectF(rect).adjusted(0., 0., 0., cornerRadius + 1.),
			cornerRadius,
			cornerRadius);
		PainterHighQualityEnabler hq(p);
		p.setClipPath(path);
	} else {
		p.setClipRect(rect.intersected(clip));
	}

	const auto blurred = ResolveBlurredAvatarHero(avatar, key);
	const auto baseBg = st::boxDividerBg->c;
	p.fillRect(rect, QColor(baseBg.red(), baseBg.green(), baseBg.blue()));
	if (!blurred.isNull()) {
		const auto scale = std::max(
			qreal(rect.width()) / std::max(1, blurred.width()),
			qreal(rect.height()) / std::max(1, blurred.height()));
		const auto srcW = rect.width() / scale;
		const auto srcH = rect.height() / scale;
		const auto srcX = std::max(0., (blurred.width() - srcW) * 0.5);
		const auto srcY = std::max(0., (blurred.height() - srcH) * 0.35);
		const qreal prevOp = p.opacity();
		p.setOpacity(prevOp * std::clamp(0.92 - scrollProgress * 0.45, 0.25, 0.92));
		p.drawImage(QRectF(rect), blurred, QRectF(srcX, srcY, srcW, srcH));
		p.setOpacity(prevOp);
	}

	const bool isDark = IsDarkPalette();
	auto veil = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	if (isDark) {
		veil.setColorAt(0.0, QColor(9, 8, 14, int(92 + scrollProgress * 46)));
		veil.setColorAt(0.55, QColor(8, 8, 13, int(152 + scrollProgress * 36)));
	} else {
		veil.setColorAt(0.0, WithAlpha(baseBg, int(96 + scrollProgress * 46)));
		veil.setColorAt(0.55, WithAlpha(baseBg, int(158 + scrollProgress * 36)));
	}
	veil.setColorAt(1.0, QColor(baseBg.red(), baseBg.green(), baseBg.blue(), 252));
	p.fillRect(rect, veil);

	const auto auraAlphaScale = std::max(0.2, 1.0 - scrollProgress * 0.65);
	auto aura = QLinearGradient(
		QPointF(rect.left(), rect.top()),
		QPointF(rect.right(), rect.bottom()));
	aura.setColorAt(0.0, WithAlpha(pal.primary, ScaleGlowAlpha(int(58 * auraAlphaScale))));
	aura.setColorAt(0.55, WithAlpha(pal.deep, ScaleGlowAlpha(int(24 * auraAlphaScale))));
	aura.setColorAt(1.0, QColor(7, 7, 11, 0));
	p.fillRect(rect, aura);

	p.fillRect(
		rect.left(),
		rect.bottom(),
		rect.width(),
		1,
		QColor(255, 255, 255, 24));
	p.restore();
}

void PaintGlassCard(
		QPainter &p,
		const QRectF &rect,
		qreal radius,
		bool crimsonTint,
		qreal hover) {
	if (rect.width() < 6. || rect.height() < 6.) {
		return;
	}
	const auto pal = CurrentAccentPalette();
	const auto r = std::min({ radius, rect.width() * 0.5, rect.height() * 0.5 });
	const auto inner = rect.adjusted(0.5, 0.5, -0.5, -0.5);
	QPainterPath path;
	path.addRoundedRect(inner, r, r);

	p.save();
	PainterHighQualityEnabler hq(p);

	const auto cardTopA = ScaleGlassAlpha(int(204 + hover * 16), 118, 236);
	const auto cardBotA = ScaleGlassAlpha(224, 142, 246);
	const bool isDark = IsDarkPalette();

	auto fill = QLinearGradient(inner.topLeft(), inner.bottomLeft());
	if (crimsonTint) {
		const auto baseT = isDark ? QColor(20, 20, 32) : QColor(250, 252, 255);
		const auto baseB = isDark ? QColor(11, 11, 18) : QColor(238, 243, 252);
		const auto tintTop = MixColors(baseT, isDark ? pal.deep : pal.bright, isDark ? 0.42 : 0.16);
		const auto tintBot = MixColors(baseB, isDark ? pal.deep : pal.primary, isDark ? 0.22 : 0.12);
		fill.setColorAt(0.0, WithAlpha(tintTop, cardTopA));
		fill.setColorAt(1.0, WithAlpha(tintBot, cardBotA));
	} else if (isDark) {
		fill.setColorAt(0.0, QColor(24, 24, 38, cardTopA));
		fill.setColorAt(1.0, QColor(12, 12, 20, cardBotA));
	} else {
		fill.setColorAt(0.0, QColor(255, 255, 255, std::max(216, cardTopA)));
		fill.setColorAt(1.0, QColor(244, 247, 253, std::max(228, cardBotA)));
	}
	p.setPen(Qt::NoPen);
	p.setBrush(fill);
	p.drawPath(path);

	auto caustic = QLinearGradient(
		inner.topLeft(),
		QPointF(inner.left(), inner.top() + std::min(40., inner.height() * 0.38)));
	caustic.setColorAt(0.0, QColor(255, 255, 255, isDark ? 24 : 78));
	caustic.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.setBrush(caustic);
	p.drawPath(path);

	DrawSpecularBorder(p, path, inner, crimsonTint ? 0.65 : 0.0, hover, r, false);
	p.restore();
}

void PaintRoundedCardCornerMask(
		QPainter &p,
		const QRect &rect,
		qreal radius,
		const QColor &outerCanvasColor,
		bool paintRim,
		bool crimsonRim) {
	if (rect.width() < 6 || rect.height() < 6 || radius <= 0.) {
		return;
	}
	const auto r = std::min({ radius, rect.width() * 0.5, rect.height() * 0.5 });
	const auto rf = QRectF(rect);
	const auto inner = rf.adjusted(0.5, 0.5, -0.5, -0.5);

	QPainterPath mask;
	mask.setFillRule(Qt::OddEvenFill);
	mask.addRect(rf);
	mask.addRoundedRect(inner, r, r);

	p.save();
	PainterHighQualityEnabler hq(p);
	p.setPen(Qt::NoPen);
	p.setBrush(outerCanvasColor);
	p.drawPath(mask);

	if (paintRim) {
		QPainterPath rimPath;
		rimPath.addRoundedRect(inner, r, r);
		DrawSpecularBorder(p, rimPath, inner, crimsonRim ? 0.65 : 0.0, 0., r, false);
	}
	p.restore();
}

void InstallGlassCardDecoration(
		Ui::RpWidget *card,
		qreal radius,
		std::function<QColor()> outerCanvasColor,
		bool crimsonRim) {
	if (!card) {
		return;
	}
	if (card->property("xgGlassCardInstalled").toBool()) {
		return;
	}
	card->setProperty("xgGlassCardInstalled", true);

	class GlassCardOverlay final : public QWidget {
	public:
		GlassCardOverlay(
			QWidget *parent,
			qreal r,
			std::function<QColor()> canvasColor,
			bool crimson)
		: QWidget(parent)
		, _radius(r)
		, _canvasColor(std::move(canvasColor))
		, _crimsonRim(crimson) {
			setAttribute(Qt::WA_TransparentForMouseEvents);
			setAttribute(Qt::WA_NoSystemBackground);
			setFocusPolicy(Qt::NoFocus);
		}

	protected:
		void hideEvent(QHideEvent *e) override {
			_cache = QImage();
			QWidget::hideEvent(e);
		}

		void paintEvent(QPaintEvent *e) override {
			Q_UNUSED(e);
			const int w = width();
			const int h = height();
			if (w < 6 || h < 6) {
				return;
			}
			QPainter p(this);
			const auto outer = _canvasColor
				? _canvasColor()
				: (IsDarkPalette() ? QColor(6, 6, 9) : QColor(238, 242, 249));
			const int c = std::max(16, int(std::ceil(_radius)) + 4);
			if (w < c * 2 + 4 || h < c * 2 + 4) {
				PaintRoundedCardCornerMask(
					p,
					rect(),
					_radius,
					outer,
					true,
					_crimsonRim);
				return;
			}
			const qreal dpr = std::clamp(devicePixelRatioF(), 1.0, 3.0);
			const auto epoch = gThemeEpoch.load(std::memory_order_relaxed);
			const bool isDark = IsDarkPalette();
			const QSize spriteSize(c * 2, c * 2);
			if (_cache.isNull()
				|| _cacheSize != spriteSize
				|| _cacheOuter != outer.rgba()
				|| _cacheEpoch != epoch
				|| _cacheDark != isDark
				|| std::abs(_cacheDpr - dpr) > 0.01) {
				const int pw = std::max(1, int(std::ceil(spriteSize.width() * dpr)));
				const int ph = std::max(1, int(std::ceil(spriteSize.height() * dpr)));
				_cache = QImage(pw, ph, QImage::Format_ARGB32_Premultiplied);
				_cache.setDevicePixelRatio(dpr);
				_cache.fill(Qt::transparent);
				QPainter cp(&_cache);
				PaintRoundedCardCornerMask(
					cp,
					QRect(QPoint(0, 0), spriteSize),
					_radius,
					outer,
					false,
					_crimsonRim);
				_cacheSize = spriteSize;
				_cacheOuter = outer.rgba();
				_cacheEpoch = epoch;
				_cacheDark = isDark;
				_cacheDpr = dpr;
			}
			const qreal sd = c * dpr;
			// Blit the 4 cached rounded corner masks (only ~6 KB RAM at any card size!).
			p.drawImage(QRectF(0, 0, c, c), _cache, QRectF(0, 0, sd, sd));
			p.drawImage(QRectF(w - c, 0, c, c), _cache, QRectF(sd, 0, sd, sd));
			p.drawImage(QRectF(0, h - c, c, c), _cache, QRectF(0, sd, sd, sd));
			p.drawImage(QRectF(w - c, h - c, c, c), _cache, QRectF(sd, sd, sd, sd));

			// Paint one continuous seamless Fresnel specular rim around the full rounded card.
			const auto rf = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
			const auto rad = std::min({ _radius, rf.width() * 0.5, rf.height() * 0.5 });
			QPainterPath rimPath;
			rimPath.addRoundedRect(rf, rad, rad);
			p.save();
			PainterHighQualityEnabler hq(p);
			DrawSpecularBorder(p, rimPath, rf, _crimsonRim ? 0.65 : 0.0, 0., rad, false);
			p.restore();
		}

	private:
		qreal _radius = 16.;
		std::function<QColor()> _canvasColor;
		bool _crimsonRim = false;
		QImage _cache;
		QSize _cacheSize;
		QRgb _cacheOuter = 0;
		uint64_t _cacheEpoch = 0;
		bool _cacheDark = true;
		qreal _cacheDpr = 1.0;
	};

	class CardRaiseFilter final : public QObject {
	public:
		CardRaiseFilter(Ui::RpWidget *parent, QWidget *overlay)
		: QObject(parent)
		, _card(parent)
		, _overlay(overlay) {
		}

		void syncOverlayGeometry() const {
			if (!_card || !_overlay) {
				return;
			}
			const auto visible = _card->rect().marginsRemoved(_card->getMargins());
			const auto target = (visible.width() >= 6 && visible.height() >= 6)
				? visible
				: _card->rect();
			if (_overlay->geometry() != target) {
				_overlay->setGeometry(target);
			}
			_overlay->raise();
		}

	protected:
		bool eventFilter(QObject *watched, QEvent *event) override {
			if (watched == _card && _overlay) {
				switch (event->type()) {
				case QEvent::Resize:
				case QEvent::Move:
				case QEvent::Show:
				case QEvent::LayoutRequest:
					syncOverlayGeometry();
					break;
				case QEvent::ChildAdded:
					// Defer raise/geometry to the next event loop tick so we never mutate
					// widget z-order synchronously mid-constructor of newly added children.
					if (!_queuedRaise) {
						_queuedRaise = true;
						const QPointer<CardRaiseFilter> selfPtr(this);
						QMetaObject::invokeMethod(
							_overlay.data(),
							[selfPtr] {
								if (selfPtr) {
									selfPtr->_queuedRaise = false;
									selfPtr->syncOverlayGeometry();
								}
							},
							Qt::QueuedConnection);
					}
					break;
				default:
					break;
				}
			}
			return QObject::eventFilter(watched, event);
		}

	private:
		QPointer<Ui::RpWidget> _card;
		QPointer<QWidget> _overlay;
		bool _queuedRaise = false;
	};

	card->paintRequest(
	) | rpl::on_next([=](QRect clip) {
		Q_UNUSED(clip);
		const auto visible = card->rect().marginsRemoved(card->getMargins());
		const auto target = (visible.width() >= 6 && visible.height() >= 6)
			? visible
			: card->rect();
		if (target.width() < 6 || target.height() < 6) {
			return;
		}
		QPainter p(card);
		PaintGlassCard(
			p,
			QRectF(target),
			radius,
			crimsonRim,
			0.);
	}, card->lifetime());

	auto *overlay = new GlassCardOverlay(
		card,
		radius,
		std::move(outerCanvasColor),
		crimsonRim);
	auto *filter = new CardRaiseFilter(card, overlay);
	filter->syncOverlayGeometry();
	overlay->show();
	overlay->raise();
	card->installEventFilter(filter);
	card->sizeValue(
	) | rpl::on_next([=](QSize) {
		filter->syncOverlayGeometry();
	}, card->lifetime());
}

void PaintLiquidGlassTabPill(
		QPainter &p,
		const QRectF &rect,
		qreal active) {
	if (rect.width() < 8. || rect.height() < 8.) {
		return;
	}
	const auto pal = CurrentAccentPalette();
	const auto r = std::min(rect.height() * 0.5, rect.width() * 0.5);
	const auto inner = rect.adjusted(0.5, 0.5, -0.5, -0.5);
	QPainterPath path;
	path.addRoundedRect(inner, r, r);

	p.save();
	PainterHighQualityEnabler hq(p);
	auto fill = QLinearGradient(inner.topLeft(), inner.bottomLeft());
	fill.setColorAt(0.0, WithAlpha(pal.primary, int(176 + active * 48)));
	fill.setColorAt(1.0, WithAlpha(pal.deep, int(202 + active * 34)));
	p.setPen(Qt::NoPen);
	p.setBrush(fill);
	p.drawPath(path);

	auto gloss = QLinearGradient(
		inner.topLeft(),
		QPointF(inner.left(), inner.center().y()));
	gloss.setColorAt(0.0, QColor(255, 255, 255, 52));
	gloss.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.setBrush(gloss);
	p.drawPath(path);

	DrawSpecularBorder(p, path, inner, 1.0, active * 0.5, r, false);
	p.restore();
}

void PaintFrostedBar(
		QPainter &p,
		const QWidget *widget,
		const QRect &rect,
		bool topSpecularRim,
		bool bottomSpecularRim,
		int baseAlpha) {
	if (rect.isEmpty()) {
		return;
	}
	const auto pal = CurrentAccentPalette();
	const auto alpha = ScaleGlassAlpha(std::clamp(baseAlpha, 96, 236), 68, 224);
	p.save();
	p.setClipRect(rect);

	const qreal prevOp = p.opacity();
	p.setOpacity(prevOp * 0.72);
	DrawBlurredWallpaperMapped(p, widget, QRectF(rect));
	p.setOpacity(prevOp);

	const bool isDark = IsDarkPalette();
	auto veil = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	if (isDark) {
		veil.setColorAt(0.0, QColor(18, 18, 28, alpha));
		veil.setColorAt(1.0, QColor(9, 9, 15, std::min(232, alpha + 18)));
	} else {
		veil.setColorAt(0.0, QColor(250, 252, 255, std::clamp(alpha, 132, 198)));
		veil.setColorAt(1.0, QColor(238, 243, 252, std::clamp(alpha + 14, 146, 212)));
	}
	p.fillRect(rect, veil);

	if (topSpecularRim) {
		p.fillRect(
			rect.left(),
			rect.top(),
			rect.width(),
			1,
			isDark ? QColor(255, 255, 255, 36) : QColor(18, 28, 48, 26));
	}
	if (bottomSpecularRim) {
		auto lineGrad = QLinearGradient(rect.bottomLeft(), rect.bottomRight());
		const auto edgeCol = isDark ? QColor(255, 255, 255, 20) : QColor(18, 28, 48, 22);
		lineGrad.setColorAt(0.0, edgeCol);
		lineGrad.setColorAt(0.5, WithAlpha(isDark ? pal.bright : pal.primary, ScaleGlowAlpha(68)));
		lineGrad.setColorAt(1.0, edgeCol);
		p.fillRect(
			rect.left(),
			rect.bottom(),
			rect.width(),
			1,
			lineGrad);
	}
	p.restore();
}

void PaintGlassPanel(
		QPainter &p,
		const QRectF &rect,
		qreal radius,
		bool crimsonAccent,
		int baseAlpha) {
	if (rect.isEmpty() || rect.width() < 2. || rect.height() < 2.) {
		return;
	}
	const auto pal = CurrentAccentPalette();
	const auto r = std::min({ radius, rect.width() * 0.5, rect.height() * 0.5 });
	const auto inner = rect.adjusted(0.5, 0.5, -0.5, -0.5);
	auto path = QPainterPath();
	path.addRoundedRect(inner, r, r);

	const bool isDark = IsDarkPalette();
	const auto alpha = ScaleGlassAlpha(std::clamp(baseAlpha, 80, 240), isDark ? 58 : 148, isDark ? 224 : 242);
	auto fill = QLinearGradient(inner.topLeft(), inner.bottomLeft());
	if (crimsonAccent) {
		const auto baseT = isDark ? QColor(20, 20, 32) : QColor(248, 251, 255);
		const auto baseB = isDark ? QColor(10, 10, 18) : QColor(232, 239, 250);
		const auto topCol = MixColors(baseT, pal.primary, isDark ? 0.55 : 0.24);
		const auto botCol = MixColors(baseB, isDark ? pal.deep : pal.primary, isDark ? 0.45 : 0.18);
		fill.setColorAt(0.0, WithAlpha(topCol, std::min(238, alpha + 28)));
		fill.setColorAt(1.0, WithAlpha(botCol, std::min(244, alpha + 36)));
	} else if (isDark) {
		fill.setColorAt(0.0, QColor(26, 26, 40, alpha));
		fill.setColorAt(1.0, QColor(12, 12, 20, std::min(238, alpha + 18)));
	} else {
		fill.setColorAt(0.0, QColor(254, 255, 255, std::max(210, alpha)));
		fill.setColorAt(1.0, QColor(241, 245, 252, std::max(224, alpha + 14)));
	}

	p.save();
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(fill);
	p.drawPath(path);

	auto sheen = QLinearGradient(
		inner.topLeft(),
		QPointF(inner.left(), inner.top() + inner.height() * 0.44));
	sheen.setColorAt(0.0, QColor(255, 255, 255, (crimsonAccent || !isDark) ? 62 : 26));
	sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.setBrush(sheen);
	p.drawPath(path);

	DrawSpecularBorder(p, path, inner, crimsonAccent ? 1.0 : 0.0, 0., r, false);
	p.restore();
}

void PaintFrostedRoundedSurface(
		QPainter &p,
		const QWidget *widget,
		const QRectF &rect,
		qreal radius,
		bool crimsonAccent,
		int baseAlpha) {
	LiquidGlassStyle style;
	style.radius = radius;
	style.activeCrimson = crimsonAccent;
	style.floatingShadow = false;
	style.baseAlpha = std::clamp(baseAlpha, 84, 212);
	PaintLiquidGlassSurface(p, rect, widget, style, nullptr, nullptr);
}

void PaintGlassDialogRow(
		QPainter &p,
		const QRect &geometry,
		bool active,
		bool selected,
		const QBrush &outerBg) {
	if (geometry.isEmpty()) {
		return;
	}
	if (outerBg.style() != Qt::NoBrush && outerBg.color().alpha() > 0) {
		p.fillRect(geometry, outerBg);
	}
	if (!active && !selected) {
		return;
	}
	const auto pal = CurrentAccentPalette();
	const bool isDark = IsDarkPalette();
	const qreal dpr = p.device()
		? std::clamp(p.device()->devicePixelRatioF(), 1.0, 3.0)
		: 1.0;
	const auto epoch = gThemeEpoch.load(std::memory_order_relaxed);
	const DialogRowCacheKey key{
		.size = geometry.size(),
		.dprScaled = int(std::lround(dpr * 100.0)),
		.active = active,
		.dark = isDark,
		.accentRgb = pal.primary.rgba(),
		.epoch = epoch,
	};

	auto &cache = DialogRowCacheStorage();
	if (const auto mapIt = cache.index.find(key); mapIt != cache.index.end()) [[likely]] {
		const auto listIt = mapIt->second;
		p.drawImage(geometry.topLeft(), listIt->image);
		if (listIt != cache.lru.begin()) {
			cache.lru.splice(cache.lru.begin(), cache.lru, listIt);
		}
		return;
	}

	const int pw = std::max(1, int(std::ceil(geometry.width() * dpr)));
	const int ph = std::max(1, int(std::ceil(geometry.height() * dpr)));
	QImage cachedImg(pw, ph, QImage::Format_ARGB32_Premultiplied);
	cachedImg.setDevicePixelRatio(dpr);
	cachedImg.fill(Qt::transparent);

	{
		QPainter cp(&cachedImg);
		auto hq = PainterHighQualityEnabler(cp);
		const auto localGeo = QRect(QPoint(0, 0), geometry.size());
		const auto inset = (localGeo.width() > 96) ? 6.0 : 4.0;
		const auto card = QRectF(localGeo).adjusted(inset, 2.0, -inset, -2.0);
		const auto radius = (card.height() < 44.0) ? 12.0 : 16.0;
		const auto inner = card.adjusted(0.5, 0.5, -0.5, -0.5);
		const auto r = std::min({ radius, inner.width() * 0.5, inner.height() * 0.5 });
		QPainterPath path;
		path.addRoundedRect(inner, r, r);

		if (active) {
			auto fill = QLinearGradient(inner.topLeft(), inner.bottomRight());
			if (isDark) {
				const auto topCol = MixColors(pal.primary, pal.bright, 0.16);
				const auto botCol = MixColors(pal.deep, QColor(12, 12, 20), 0.24);
				fill.setColorAt(0.0, WithAlpha(topCol, 198));
				fill.setColorAt(1.0, WithAlpha(botCol, 224));
			} else {
				const auto topCol = MixColors(pal.primary, pal.bright, 0.10);
				const auto botCol = pal.deep;
				fill.setColorAt(0.0, WithAlpha(topCol, 226));
				fill.setColorAt(1.0, WithAlpha(botCol, 240));
			}
			cp.setPen(Qt::NoPen);
			cp.setBrush(fill);
			cp.drawPath(path);

			auto sheen = QLinearGradient(
				inner.topLeft(),
				QPointF(inner.left(), inner.top() + inner.height() * 0.45));
			sheen.setColorAt(0.0, QColor(255, 255, 255, isDark ? 54 : 68));
			sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
			cp.setBrush(sheen);
			cp.drawPath(path);

			auto leftGlow = QLinearGradient(
				QPointF(inner.left(), inner.center().y()),
				QPointF(inner.left() + std::min(inner.width() * 0.42, 92.0), inner.center().y()));
			leftGlow.setColorAt(0.0, WithAlpha(QColor(255, 255, 255), ScaleGlowAlpha(46)));
			leftGlow.setColorAt(0.45, WithAlpha(pal.bright, ScaleGlowAlpha(22)));
			leftGlow.setColorAt(1.0, WithAlpha(pal.primary, 0));
			cp.setBrush(leftGlow);
			cp.drawPath(path);

			if (card.height() >= 20.0) {
				const auto pillW = 3.2;
				const auto pillH = std::min(card.height() * 0.52, 28.0);
				const auto pill = QRectF(
					card.left() + 4.0,
					card.center().y() - pillH * 0.5,
					pillW,
					pillH);
				auto pillGrad = QLinearGradient(pill.topLeft(), pill.bottomLeft());
				pillGrad.setColorAt(0.0, QColor(255, 255, 255, 244));
				pillGrad.setColorAt(0.45, WithAlpha(pal.bright, 255));
				pillGrad.setColorAt(1.0, QColor(255, 255, 255, 210));
				cp.setPen(Qt::NoPen);
				cp.setBrush(pillGrad);
				cp.drawRoundedRect(pill, 1.6, 1.6);
			}

			DrawSpecularBorder(cp, path, inner, 1.0, 0.35, r, false);
		} else {
			auto fill = QLinearGradient(inner.topLeft(), inner.bottomLeft());
			if (isDark) {
				fill.setColorAt(0.0, QColor(255, 255, 255, 20));
				fill.setColorAt(1.0, QColor(255, 255, 255, 8));
			} else {
				fill.setColorAt(0.0, WithAlpha(pal.primary, 22));
				fill.setColorAt(1.0, WithAlpha(pal.primary, 10));
			}
			cp.setPen(Qt::NoPen);
			cp.setBrush(fill);
			cp.drawPath(path);
			DrawSpecularBorder(cp, path, inner, 0.15, 0.25, r, false);
		}
	}

	p.drawImage(geometry.topLeft(), cachedImg);

	cache.lru.push_front(DialogRowCacheEntry{
		.key = key,
		.image = std::move(cachedImg),
	});
	cache.index[key] = cache.lru.begin();
	while (cache.lru.size() > kMaxDialogRowCache) {
		cache.index.erase(cache.lru.back().key);
		cache.lru.pop_back();
	}
}

void PaintGlassBubbleRim(
		QPainter &p,
		const QRect &rect,
		const Ui::BubbleRounding &rounding,
		int radiusSmall,
		int radiusLarge,
		bool outbg,
		bool selected) {
	if (rect.width() < 12 || rect.height() < 12 || InBackdropCapture()) {
		return;
	}
	const auto pal = CurrentAccentPalette();
	const auto hasLeftTail = (rounding.bottomLeft == Ui::BubbleCornerRounding::Tail);
	const auto hasRightTail = (rounding.bottomRight == Ui::BubbleCornerRounding::Tail);
	const auto tl = BubbleCornerRadius(
		rounding.topLeft,
		radiusSmall,
		radiusLarge);
	const auto tr = BubbleCornerRadius(
		rounding.topRight,
		radiusSmall,
		radiusLarge);
	const auto br = BubbleCornerRadius(
		rounding.bottomRight,
		radiusSmall,
		radiusLarge);
	const auto bl = BubbleCornerRadius(
		rounding.bottomLeft,
		radiusSmall,
		radiusLarge);
	const auto tailW = qreal(style::ConvertScale(6));
	const auto tailH = qreal(style::ConvertScale(10));

	const bool isDark = IsDarkPalette();
	const auto paintRim = [&](QPainter &target, const QRect &targetRect) {
		const auto r = QRectF(targetRect).adjusted(0.5, 0.5, -0.5, -0.5);
		const auto path = BuildBubbleOutlinePath(
			r,
			tl,
			tr,
			br,
			bl,
			hasLeftTail,
			hasRightTail,
			tailW,
			tailH);
		const auto bounds = (hasLeftTail || hasRightTail)
			? path.boundingRect()
			: r;

		target.save();
		auto hq = PainterHighQualityEnabler(target);

		const auto hasTopRounded = (tl > 0. || tr > 0.);
		target.save();
		target.setClipPath(path);
		if (hasTopRounded) {
			auto sheen = QLinearGradient(
				bounds.topLeft(),
				QPointF(bounds.left(), bounds.top() + std::min(34., bounds.height() * 0.28)));
			sheen.setColorAt(0.0, QColor(255, 255, 255, isDark ? (outbg ? 30 : 18) : (outbg ? 64 : 84)));
			sheen.setColorAt(0.5, QColor(255, 255, 255, isDark ? (outbg ? 10 : 5) : 22));
			sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
			target.fillRect(bounds, sheen);
		}

		if (outbg) {
			auto jewelBounce = QLinearGradient(
				QPointF(bounds.left(), bounds.bottom() - std::min(28., bounds.height() * 0.34)),
				bounds.bottomRight());
			jewelBounce.setColorAt(0.0, WithAlpha(pal.primary, 0));
			jewelBounce.setColorAt(1.0, WithAlpha(isDark ? pal.bright : pal.primary, ScaleGlowAlpha(34)));
			target.fillRect(bounds, jewelBounce);
		} else {
			auto softBounce = QLinearGradient(
				QPointF(bounds.left(), bounds.bottom() - std::min(22., bounds.height() * 0.28)),
				bounds.bottomLeft());
			softBounce.setColorAt(0.0, WithAlpha(pal.bright, 0));
			softBounce.setColorAt(1.0, WithAlpha(isDark ? pal.bright : pal.primary, ScaleGlowAlpha(16)));
			target.fillRect(bounds, softBounce);
		}
		target.restore();

		const auto tallFactor = (bounds.height() > 260.) ? 0.72 : 1.0;
		auto penGrad = QLinearGradient(bounds.topLeft(), bounds.bottomRight());
		if (selected) {
			penGrad.setColorAt(0.0, WithAlpha(isDark ? pal.bright : pal.primary, 206));
			penGrad.setColorAt(1.0, WithAlpha(pal.primary, ScaleGlowAlpha(142)));
		} else if (outbg) {
			penGrad.setColorAt(0.0, isDark ? QColor(255, 255, 255, int(124 * tallFactor)) : QColor(255, 255, 255, int(144 * tallFactor)));
			penGrad.setColorAt(0.38, WithAlpha(isDark ? pal.bright : pal.primary, ScaleGlowAlpha(86)));
			penGrad.setColorAt(1.0, WithAlpha(pal.primary, ScaleGlowAlpha(66)));
		} else if (isDark) {
			penGrad.setColorAt(0.0, QColor(255, 255, 255, int(74 * tallFactor)));
			penGrad.setColorAt(0.42, QColor(255, 255, 255, 24));
			penGrad.setColorAt(1.0, WithAlpha(pal.bright, ScaleGlowAlpha(58)));
		} else {
			penGrad.setColorAt(0.0, QColor(20, 32, 56, int(36 * tallFactor)));
			penGrad.setColorAt(0.45, QColor(20, 32, 56, 16));
			penGrad.setColorAt(1.0, WithAlpha(pal.primary, ScaleGlowAlpha(48)));
		}
		target.setBrush(Qt::NoBrush);
		target.setPen(QPen(QBrush(penGrad), 1.0));
		target.drawPath(path);
		target.restore();
	};

	if (rect.width() > 720 || rect.height() > 720) {
		paintRim(p, rect);
		return;
	}

	const qreal dpr = p.device()
		? std::clamp(p.device()->devicePixelRatioF(), 1.0, 3.0)
		: 1.0;
	const auto epoch = gThemeEpoch.load(std::memory_order_relaxed);
	const BubbleRimCacheKey key{
		.size = rect.size(),
		.dprScaled = int(std::lround(dpr * 100.0)),
		.tl = int(std::lround(tl * 10.0)),
		.tr = int(std::lround(tr * 10.0)),
		.br = int(std::lround(br * 10.0)),
		.bl = int(std::lround(bl * 10.0)),
		.leftTail = hasLeftTail,
		.rightTail = hasRightTail,
		.outbg = outbg,
		.selected = selected,
		.dark = isDark,
		.accentRgb = pal.primary.rgba(),
		.epoch = epoch,
	};

	auto &cache = BubbleRimCacheStorage();
	if (const auto mapIt = cache.index.find(key); mapIt != cache.index.end()) [[likely]] {
		const auto listIt = mapIt->second;
		p.drawImage(rect.topLeft() + listIt->localOrigin, listIt->image);
		if (listIt != cache.lru.begin()) {
			cache.lru.splice(cache.lru.begin(), cache.lru, listIt);
		}
		return;
	}

	const auto localRect = QRect(QPoint(0, 0), rect.size());
	const auto localR = QRectF(localRect).adjusted(0.5, 0.5, -0.5, -0.5);
	const auto localBounds = (hasLeftTail || hasRightTail)
		? BuildBubbleOutlinePath(localR, tl, tr, br, bl, hasLeftTail, hasRightTail, tailW, tailH).boundingRect()
		: localR;
	const QPoint localOrigin(
		int(std::floor(localBounds.left())) - 1,
		int(std::floor(localBounds.top())) - 1);
	const int cw = std::max(1, int(std::ceil(localBounds.right())) - localOrigin.x() + 2);
	const int ch = std::max(1, int(std::ceil(localBounds.bottom())) - localOrigin.y() + 2);
	const int pw = std::max(1, int(std::ceil(cw * dpr)));
	const int ph = std::max(1, int(std::ceil(ch * dpr)));

	QImage cachedImg(pw, ph, QImage::Format_ARGB32_Premultiplied);
	cachedImg.setDevicePixelRatio(dpr);
	cachedImg.fill(Qt::transparent);
	{
		QPainter cp(&cachedImg);
		cp.translate(-QPointF(localOrigin));
		paintRim(cp, localRect);
	}
	p.drawImage(rect.topLeft() + localOrigin, cachedImg);

	cache.lru.push_front(BubbleRimCacheEntry{
		.key = key,
		.localOrigin = localOrigin,
		.image = std::move(cachedImg),
	});
	cache.index[key] = cache.lru.begin();
	while (cache.lru.size() > kMaxBubbleRimCache) {
		cache.index.erase(cache.lru.back().key);
		cache.lru.pop_back();
	}
}

void PaintGlassServicePillRim(
		QPainter &p,
		const QRect &rect,
		int radius) {
	if (rect.width() < 8 || rect.height() < 8 || InBackdropCapture()) {
		return;
	}
	const auto pal = CurrentAccentPalette();
	const auto r = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);
	const auto clampedRadius = std::min({
		qreal(radius),
		r.width() * 0.5,
		r.height() * 0.5,
	});
	const bool isDark = IsDarkPalette();
	auto hq = PainterHighQualityEnabler(p);
	auto penGrad = QLinearGradient(r.topLeft(), r.bottomLeft());
	penGrad.setColorAt(0.0, isDark ? QColor(255, 255, 255, 76) : QColor(18, 28, 48, 36));
	penGrad.setColorAt(0.5, isDark ? QColor(255, 255, 255, 22) : QColor(18, 28, 48, 16));
	penGrad.setColorAt(1.0, WithAlpha(pal.primary, ScaleGlowAlpha(60)));
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QBrush(penGrad), 1.0));
	p.drawRoundedRect(r, clampedRadius, clampedRadius);
}

void PaintProfileTopBarBackdrop(
		QPainter &p,
		const QRect &rect,
		const QRect &clip,
		qreal cornerRadius,
		bool roundBottom) {
	if (rect.isEmpty()) {
		return;
	}
	const auto pal = CurrentAccentPalette();
	const bool isDark = IsDarkPalette();
	const auto baseBg = st::boxDividerBg->c;
	p.save();
	if (roundBottom && cornerRadius > 0.) {
		auto path = QPainterPath();
		path.addRoundedRect(
			QRectF(rect).adjusted(0., 0., 0., cornerRadius + 1.),
			cornerRadius,
			cornerRadius);
		auto hq = PainterHighQualityEnabler(p);
		p.setClipPath(path);
	} else {
		p.setClipRect(rect.intersected(clip));
	}

	auto baseGrad = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	if (isDark) {
		baseGrad.setColorAt(0.0, MixColors(QColor(13, 12, 18), pal.deep, 0.22));
		baseGrad.setColorAt(0.55, QColor(11, 10, 16));
		baseGrad.setColorAt(1.0, QColor(7, 7, 11));
	} else {
		baseGrad.setColorAt(0.0, MixColors(baseBg, pal.bright, 0.14));
		baseGrad.setColorAt(0.55, MixColors(baseBg, QColor(246, 249, 254), 0.55));
		baseGrad.setColorAt(1.0, baseBg);
	}
	p.fillRect(rect, baseGrad);

	auto accentGlow = QLinearGradient(
		QPointF(rect.left(), rect.top()),
		QPointF(rect.right(), rect.bottom()));
	accentGlow.setColorAt(0.0, WithAlpha(isDark ? pal.primary : pal.bright, ScaleGlowAlpha(isDark ? 72 : 54)));
	accentGlow.setColorAt(0.52, WithAlpha(isDark ? pal.deep : pal.primary, ScaleGlowAlpha(24)));
	accentGlow.setColorAt(1.0, WithAlpha(baseBg, 0));
	p.fillRect(rect, accentGlow);

	p.fillRect(
		rect.left(),
		rect.bottom(),
		rect.width(),
		1,
		isDark ? QColor(255, 255, 255, 22) : QColor(18, 28, 48, 20));
	p.restore();
}

} // namespace Xenongram::Theme
