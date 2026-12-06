/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_theme.h"

#include "crl/crl_time.h"
#include "ui/chat/message_bubble.h"
#include "ui/image/image_prepare.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "window/themes/window_theme.h"
#include "xenongram/xenongram_ram_optimizer.h"
#include "styles/palette.h"

#include <QtCore/QEvent>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainterPath>
#include <QtGui/QRadialGradient>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <deque>
#include <unordered_map>

namespace Xenongram::Theme {
namespace {

constexpr auto kBlurSampleSize = 192;
constexpr auto kBlurRadius = 22;
constexpr auto kLiveCaptureScale = 0.24;
constexpr auto kLiveCaptureIntervalMs = crl::time(24);
constexpr auto kMaxBackdropCacheEntries = 14;
constexpr auto kMaxAvatarHeroCacheEntries = 4;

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
	const auto sample = (source.width() > 0 && source.height() > 0)
		? source.pixel(source.width() / 2, source.height() / 2)
		: QRgb(0);
	const auto paperId = bg->id();
	if (!cache.blurred.isNull()
		&& cache.paperId == paperId
		&& cache.sourceSize == source.size()
		&& cache.samplePixel == sample) {
		return cache.blurred;
	}
	auto small = source.scaled(
		QSize(kBlurSampleSize, kBlurSampleSize),
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation);
	if (small.format() != QImage::Format_ARGB32_Premultiplied) {
		small = std::move(small).convertToFormat(
			QImage::Format_ARGB32_Premultiplied);
	}
	cache.paperId = paperId;
	cache.sourceSize = source.size();
	cache.samplePixel = sample;
	cache.blurred = Images::BlurLargeImage(std::move(small), kBlurRadius);
	return cache.blurred;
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
	const auto sx = qreal(blurred.width()) / std::max(1, winSize.width());
	const auto sy = qreal(blurred.height()) / std::max(1, winSize.height());
	const auto srcRect = QRectF(
		std::clamp(origin.x() * sx, 0., qreal(blurred.width() - 2)),
		std::clamp(origin.y() * sy, 0., qreal(blurred.height() - 2)),
		std::clamp(localRect.width() * sx, 1., qreal(blurred.width())),
		std::clamp(localRect.height() * sy, 1., qreal(blurred.height())));
	p.drawImage(localRect, blurred, srcRect);
}

struct BackdropCacheEntry {
	QPointer<QObject> guard;
	QImage blurred;
	double luma = 0.08;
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
		if (glassOverlay) {
			QObject::connect(glassOverlay, &QObject::destroyed, this, [this] {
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

protected:
	bool eventFilter(QObject *watched, QEvent *event) override {
		if (!InBackdropCapture()) {
			const auto type = event->type();
			if (type == QEvent::Move || type == QEvent::Resize) {
				++_state.seq;
				_state.awaitingEchoPaint = false;
				if (_state.overlay && _state.overlay->isVisible()) {
					const auto now = crl::now();
					if (now - _state.lastTriggerMs >= 32) {
						_state.lastTriggerMs = now;
						_state.awaitingEchoPaint = true;
						_state.overlay->update();
					}
				}
			} else if (type == QEvent::Paint) {
				const auto now = crl::now();
				if (_state.awaitingEchoPaint
					&& (now - _state.lastTriggerMs) <= 45) {
					_state.awaitingEchoPaint = false;
				} else {
					_state.awaitingEchoPaint = false;
					++_state.seq;
					if (_state.overlay
						&& _state.overlay->isVisible()
						&& (now - _state.lastTriggerMs) >= 64) {
						_state.lastTriggerMs = now;
						_state.awaitingEchoPaint = true;
						_state.overlay->update();
					}
				}
			}
		}
		return QObject::eventFilter(watched, event);
	}

private:
	BackdropDirtyState _state;
};

std::unordered_map<const QWidget*, BackdropCacheEntry> &BackdropCache() {
	static std::unordered_map<const QWidget*, BackdropCacheEntry> cache;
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
	if (cache.size() >= kMaxBackdropCacheEntries) {
		for (auto it = cache.begin(); it != cache.end();) {
			if (!it->second.guard) {
				it = cache.erase(it);
			} else {
				++it;
			}
		}
		while (cache.size() >= kMaxBackdropCacheEntries) {
			auto victim = cache.begin();
			for (auto it = std::next(cache.begin()); it != cache.end(); ++it) {
				if (it->second.lastUsedTick < victim->second.lastUsedTick) {
					victim = it;
				}
			}
			cache.erase(victim);
		}
	}

	auto &entry = cache[glassWidget];
	entry.lastUsedTick = NextBackdropTick();
	if (!entry.guard) {
		auto *nonConst = const_cast<QWidget*>(glassWidget);
		entry.guard = nonConst;
		QObject::connect(nonConst, &QObject::destroyed, [glassWidget] {
			BackdropCache().erase(glassWidget);
		});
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
	if (const auto fit = DirtyFilters().find(glassWidget);
			fit != DirtyFilters().end() && fit->second) {
		fit->second->notifyOverlayPainted();
		seq = fit->second->sequence();
	}

	const auto now = crl::now();
	const auto unchanged = !entry.blurred.isNull()
		&& entry.srcRect == targetInInner
		&& entry.targetSize == targetSize
		&& entry.dirtySeq == seq;
	if (unchanged || (!entry.blurred.isNull() && (now - entry.lastCaptureMs) < kLiveCaptureIntervalMs && entry.srcRect == targetInInner)) {
		return &entry;
	}

	const auto imgW = std::clamp(int(std::lround(glassRect.width() * kLiveCaptureScale)), 16, 640);
	const auto imgH = std::clamp(int(std::lround(glassRect.height() * kLiveCaptureScale)), 16, 480);
	QImage sampled(imgW, imgH, QImage::Format_ARGB32_Premultiplied);
	sampled.fill(QColor(8, 8, 13, 255));

	{
		CaptureGuard guard;
		QPainter cp(&sampled);
		const auto sx = qreal(imgW) / std::max(1., glassRect.width());
		const auto sy = qreal(imgH) / std::max(1., glassRect.height());
		cp.scale(sx, sy);

		DrawBlurredWallpaperMapped(
			cp,
			glassWidget,
			QRectF(0., 0., glassRect.width(), glassRect.height()));

		if (!validSrc.isEmpty()) {
			const auto dstOffset = validSrc.topLeft() - targetInInner.topLeft();
			const_cast<QWidget*>(sourceInner)->render(
				&cp,
				dstOffset,
				QRegion(validSrc),
				QWidget::DrawChildren);
		}
	}

	BoxBlurRgbaInPlace(sampled, 5, 3);
	entry.luma = MeasureImageLuminanceRust(sampled);
	entry.blurred = std::move(sampled);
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
	BoxBlurRgbaInPlace(scaled, 14, 3);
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
		bool crimsonAccent,
		qreal hover = 0.) {
	auto penGrad = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	if (crimsonAccent) {
		penGrad.setColorAt(0.0, QColor(255, 194, 208, int(138 + hover * 34)));
		penGrad.setColorAt(0.40, QColor(235, 50, 82, int(92 + hover * 32)));
		penGrad.setColorAt(1.0, QColor(255, 255, 255, 38));
	} else {
		penGrad.setColorAt(0.0, QColor(255, 255, 255, int(94 + hover * 34)));
		penGrad.setColorAt(0.34, QColor(255, 255, 255, int(28 + hover * 14)));
		penGrad.setColorAt(0.76, QColor(255, 255, 255, 14));
		penGrad.setColorAt(1.0, QColor(214, 34, 64, int(54 + hover * 28)));
	}
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QBrush(penGrad), 1.0));
	p.drawPath(path);
}

[[nodiscard]] qreal BubbleCornerRadius(
		Ui::BubbleCornerRounding corner,
		int radiusSmall,
		int radiusLarge) {
	switch (corner) {
	case Ui::BubbleCornerRounding::Large: return radiusLarge;
	case Ui::BubbleCornerRounding::Small:
	case Ui::BubbleCornerRounding::Tail: return radiusSmall;
	case Ui::BubbleCornerRounding::None: return 0.;
	}
	return 0.;
}

[[nodiscard]] QPainterPath BuildBubbleOutlinePath(
		const QRectF &r,
		qreal tl,
		qreal tr,
		qreal br,
		qreal bl) {
	auto path = QPainterPath();
	const auto maxR = std::min(r.width(), r.height()) * 0.5;
	tl = std::min(tl, maxR);
	tr = std::min(tr, maxR);
	br = std::min(br, maxR);
	bl = std::min(bl, maxR);

	path.moveTo(r.left() + tl, r.top());
	path.lineTo(r.right() - tr, r.top());
	if (tr > 0.) {
		path.arcTo(
			QRectF(r.right() - 2 * tr, r.top(), 2 * tr, 2 * tr),
			90,
			-90);
	}
	path.lineTo(r.right(), r.bottom() - br);
	if (br > 0.) {
		path.arcTo(
			QRectF(r.right() - 2 * br, r.bottom() - 2 * br, 2 * br, 2 * br),
			0,
			-90);
	}
	path.lineTo(r.left() + bl, r.bottom());
	if (bl > 0.) {
		path.arcTo(
			QRectF(r.left(), r.bottom() - 2 * bl, 2 * bl, 2 * bl),
			270,
			-90);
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
		auto *w = qobject_cast<QWidget*>(it->second.guard.data());
		if (aggressive || !w || !w->isVisible()) {
			it = cache.erase(it);
		} else {
			++it;
		}
	}
	if (aggressive) {
		AvatarHeroCacheStorage().clear();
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

	// Layer 1: Clipped contact border without bleeding outside widget bounds.
	if (style.floatingShadow) {
		p.setPen(QPen(QColor(0, 0, 0, 96), 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(inner, r, r);
	}

	// Layer 2: Clipped live scene backdrop + Rust box blur + lens refraction.
	p.save();
	p.setClipPath(path);

	double luma = 0.14;
	if (const auto *entry = AcquireLiveBackdrop(
			glassWidget,
			rect,
			sourceInner,
			sourceViewport)) {
		luma = entry->luma;
		const auto zoomSrc = (rect.height() <= 140.)
			? QRectF(entry->blurred.rect()).adjusted(
				entry->blurred.width() * 0.032,
				entry->blurred.height() * 0.032,
				-entry->blurred.width() * 0.032,
				-entry->blurred.height() * 0.032)
			: QRectF(entry->blurred.rect());
		p.drawImage(inner, entry->blurred, zoomSrc);
	} else {
		p.fillPath(path, QColor(11, 11, 18, 72));
		p.setOpacity(0.86);
		DrawBlurredWallpaperMapped(p, glassWidget, rect);
		p.setOpacity(1.0);
	}

	// Layer 3: Rust-luminance-adaptive translucent Obsidian / Razor-Crimson glass veil.
	const auto adapt = std::clamp(luma / 0.65, 0., 1.);
	const auto alpha = std::clamp(
		int(style.baseAlpha - 44 + adapt * 42 + style.hover * 18),
		72,
		166);
	auto veil = QLinearGradient(inner.topLeft(), inner.bottomLeft());
	if (style.activeCrimson) {
		veil.setColorAt(0.0, QColor(178, 22, 50, std::max(alpha, 178)));
		veil.setColorAt(1.0, QColor(92, 11, 25, std::min(212, std::max(alpha + 28, 198))));
	} else {
		veil.setColorAt(0.0, QColor(28, 28, 42, alpha));
		veil.setColorAt(1.0, QColor(10, 10, 16, std::min(184, alpha + 18)));
	}
	p.fillRect(inner, veil);

	// Layer 4: Upper curved internal caustic sheen + crisp top refraction band.
	if (style.drawCaustic) {
		auto caustic = QLinearGradient(
			inner.topLeft(),
			QPointF(inner.left(), inner.top() + inner.height() * 0.44));
		caustic.setColorAt(0.0, QColor(255, 255, 255, style.activeCrimson ? 54 : int(38 + style.hover * 18)));
		caustic.setColorAt(0.45, QColor(255, 255, 255, style.activeCrimson ? 16 : 11));
		caustic.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.fillRect(inner, caustic);
	}

	// Layer 5: Subtle lower optical crimson bounce inside dark obsidian glass.
	if (style.drawCrimsonEdge) {
		auto bounce = QLinearGradient(
			QPointF(inner.left(), inner.bottom() - inner.height() * 0.24),
			inner.bottomLeft());
		bounce.setColorAt(0.0, QColor(214, 34, 64, 0));
		bounce.setColorAt(1.0, QColor(214, 34, 64, style.activeCrimson ? 52 : int(24 + style.hover * 18)));
		p.fillRect(inner, bounce);
	}

	p.restore();

	// Layer 6: 1px asymmetric optical Fresnel specular border.
	DrawSpecularBorder(p, path, inner, style.activeCrimson, style.hover);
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
		const QWidget *sourceViewport) {
	if (rect.isEmpty()) {
		return;
	}
	LiquidGlassStyle style;
	style.radius = std::min(rect.width(), rect.height()) * 0.5;
	style.activeCrimson = crimson;
	style.hover = hover;
	style.floatingShadow = floatingShadow;
	style.baseAlpha = crimson ? 188 : 132;
	PaintLiquidGlassSurface(
		p,
		rect,
		glassWidget,
		style,
		sourceInner,
		sourceViewport);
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
		// Preserve aspect ratio without vertical squishing while collapsing.
		const auto scale = std::max(
			qreal(rect.width()) / std::max(1, blurred.width()),
			qreal(rect.height()) / std::max(1, blurred.height()));
		const auto srcW = rect.width() / scale;
		const auto srcH = rect.height() / scale;
		const auto srcX = std::max(0., (blurred.width() - srcW) * 0.5);
		const auto srcY = std::max(0., (blurred.height() - srcH) * 0.35);
		p.setOpacity(std::clamp(0.88 - scrollProgress * 0.45, 0.25, 0.88));
		p.drawImage(QRectF(rect), blurred, QRectF(srcX, srcY, srcW, srcH));
		p.setOpacity(1.0);
	}

	// Obsidian depth veil fading cleanly into grouped card canvas.
	auto veil = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	veil.setColorAt(0.0, QColor(9, 8, 14, int(112 + scrollProgress * 46)));
	veil.setColorAt(0.55, QColor(8, 8, 12, int(168 + scrollProgress * 36)));
	veil.setColorAt(1.0, QColor(baseBg.red(), baseBg.green(), baseBg.blue(), 252));
	p.fillRect(rect, veil);

	// Subtle centered crimson optical halo.
	const auto auraAlphaScale = std::max(0.2, 1.0 - scrollProgress * 0.65);
	const auto center = QPointF(rect.center().x(), rect.top() + rect.height() * 0.38);
	auto aura = QRadialGradient(center, std::max(rect.width(), rect.height()) * 0.65);
	aura.setColorAt(0.0, QColor(186, 26, 56, int(52 * auraAlphaScale)));
	aura.setColorAt(0.6, QColor(92, 12, 28, int(20 * auraAlphaScale)));
	aura.setColorAt(1.0, QColor(7, 7, 11, 0));
	p.fillRect(rect, aura);

	p.fillRect(
		rect.left(),
		rect.bottom(),
		rect.width(),
		1,
		QColor(255, 255, 255, 16));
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
	const auto r = std::min({ radius, rect.width() * 0.5, rect.height() * 0.5 });
	const auto inner = rect.adjusted(0.5, 0.5, -0.5, -0.5);
	QPainterPath path;
	path.addRoundedRect(inner, r, r);

	p.save();
	PainterHighQualityEnabler hq(p);

	auto fill = QLinearGradient(inner.topLeft(), inner.bottomLeft());
	if (crimsonTint) {
		fill.setColorAt(0.0, QColor(44, 13, 21, int(224 + hover * 16)));
		fill.setColorAt(1.0, QColor(18, 9, 14, 240));
	} else {
		fill.setColorAt(0.0, QColor(20, 20, 30, int(220 + hover * 16)));
		fill.setColorAt(1.0, QColor(12, 12, 19, 238));
	}
	p.setPen(Qt::NoPen);
	p.setBrush(fill);
	p.drawPath(path);

	auto caustic = QLinearGradient(
		inner.topLeft(),
		QPointF(inner.left(), inner.top() + std::min(36., inner.height() * 0.35)));
	caustic.setColorAt(0.0, QColor(255, 255, 255, 14));
	caustic.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.setBrush(caustic);
	p.drawPath(path);

	DrawSpecularBorder(p, path, inner, crimsonTint, hover);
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
		DrawSpecularBorder(p, rimPath, inner, crimsonRim, 0.);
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
		void paintEvent(QPaintEvent *e) override {
			Q_UNUSED(e);
			if (width() < 6 || height() < 6) {
				return;
			}
			QPainter p(this);
			const auto outer = _canvasColor
				? _canvasColor()
				: QColor(6, 6, 9);
			PaintRoundedCardCornerMask(
				p,
				rect(),
				_radius,
				outer,
				true,
				_crimsonRim);
		}

	private:
		qreal _radius = 16.;
		std::function<QColor()> _canvasColor;
		bool _crimsonRim = false;
	};

	class CardRaiseFilter final : public QObject {
	public:
		CardRaiseFilter(QWidget *parent, QWidget *overlay)
		: QObject(parent)
		, _card(parent)
		, _overlay(overlay) {
		}

	protected:
		bool eventFilter(QObject *watched, QEvent *event) override {
			if (watched == _card && _overlay) {
				switch (event->type()) {
				case QEvent::Resize:
				case QEvent::Show:
				case QEvent::LayoutRequest:
				case QEvent::ChildAdded:
					if (_overlay->geometry() != _card->rect()) {
						_overlay->setGeometry(_card->rect());
					}
					_overlay->raise();
					break;
				default:
					break;
				}
			}
			return QObject::eventFilter(watched, event);
		}

	private:
		QPointer<QWidget> _card;
		QPointer<QWidget> _overlay;
	};

	card->paintRequest(
	) | rpl::on_next([=](QRect clip) {
		Q_UNUSED(clip);
		if (card->width() < 6 || card->height() < 6) {
			return;
		}
		QPainter p(card);
		PaintGlassCard(
			p,
			QRectF(card->rect()),
			radius,
			crimsonRim,
			0.);
	}, card->lifetime());

	auto *overlay = new GlassCardOverlay(
		card,
		radius,
		std::move(outerCanvasColor),
		crimsonRim);
	overlay->setGeometry(card->rect());
	overlay->show();
	overlay->raise();
	card->installEventFilter(new CardRaiseFilter(card, overlay));
}

void PaintLiquidGlassTabPill(
		QPainter &p,
		const QRectF &rect,
		qreal active) {
	if (rect.width() < 8. || rect.height() < 8.) {
		return;
	}
	const auto r = std::min(rect.height() * 0.5, rect.width() * 0.5);
	const auto inner = rect.adjusted(0.5, 0.5, -0.5, -0.5);
	QPainterPath path;
	path.addRoundedRect(inner, r, r);

	p.save();
	PainterHighQualityEnabler hq(p);
	auto fill = QLinearGradient(inner.topLeft(), inner.bottomLeft());
	fill.setColorAt(0.0, QColor(148, 22, 46, int(172 + active * 48)));
	fill.setColorAt(1.0, QColor(72, 11, 24, int(196 + active * 38)));
	p.setPen(Qt::NoPen);
	p.setBrush(fill);
	p.drawPath(path);

	auto gloss = QLinearGradient(
		inner.topLeft(),
		QPointF(inner.left(), inner.center().y()));
	gloss.setColorAt(0.0, QColor(255, 255, 255, 32));
	gloss.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.setBrush(gloss);
	p.drawPath(path);

	DrawSpecularBorder(p, path, inner, true, active * 0.5);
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
	const auto alpha = std::clamp(baseAlpha, 120, 248);
	p.save();
	p.setClipRect(rect);

	p.setOpacity(0.45);
	DrawBlurredWallpaperMapped(p, widget, QRectF(rect));
	p.setOpacity(1.0);

	auto veil = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	veil.setColorAt(0.0, QColor(17, 17, 25, alpha));
	veil.setColorAt(1.0, QColor(9, 9, 14, std::min(250, alpha + 14)));
	p.fillRect(rect, veil);

	if (topSpecularRim) {
		p.fillRect(
			rect.left(),
			rect.top(),
			rect.width(),
			1,
			QColor(255, 255, 255, 24));
	}
	if (bottomSpecularRim) {
		auto lineGrad = QLinearGradient(rect.bottomLeft(), rect.bottomRight());
		lineGrad.setColorAt(0.0, QColor(255, 255, 255, 14));
		lineGrad.setColorAt(0.5, QColor(224, 42, 74, 46));
		lineGrad.setColorAt(1.0, QColor(255, 255, 255, 14));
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
	const auto r = std::min({ radius, rect.width() * 0.5, rect.height() * 0.5 });
	const auto inner = rect.adjusted(0.5, 0.5, -0.5, -0.5);
	auto path = QPainterPath();
	path.addRoundedRect(inner, r, r);

	const auto alpha = std::clamp(baseAlpha, 90, 252);
	auto fill = QLinearGradient(inner.topLeft(), inner.bottomLeft());
	if (crimsonAccent) {
		fill.setColorAt(0.0, QColor(112, 18, 38, alpha));
		fill.setColorAt(1.0, QColor(42, 8, 17, std::min(252, alpha + 16)));
	} else {
		fill.setColorAt(0.0, QColor(24, 24, 35, alpha));
		fill.setColorAt(1.0, QColor(12, 12, 19, std::min(252, alpha + 14)));
	}

	p.save();
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(fill);
	p.drawPath(path);

	auto sheen = QLinearGradient(
		inner.topLeft(),
		QPointF(inner.left(), inner.top() + inner.height() * 0.42));
	sheen.setColorAt(0.0, QColor(255, 255, 255, crimsonAccent ? 28 : 16));
	sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.setBrush(sheen);
	p.drawPath(path);

	DrawSpecularBorder(p, path, inner, crimsonAccent);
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
	style.baseAlpha = std::clamp(baseAlpha, 120, 236);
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
	const auto inset = (geometry.width() > 96) ? 6.0 : 4.0;
	const auto card = QRectF(geometry).adjusted(inset, 2.0, -inset, -2.0);
	const auto radius = (card.height() < 44.0) ? 10.0 : 14.0;

	PaintGlassPanel(p, card, radius, active, active ? 228 : 186);

	if (active && card.height() >= 20.0) {
		const auto pillW = 3.0;
		const auto pillH = std::min(card.height() * 0.46, 22.0);
		const auto pill = QRectF(
			card.left() + 4.0,
			card.center().y() - pillH * 0.5,
			pillW,
			pillH);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(255, 76, 108, 240));
		p.drawRoundedRect(pill, 1.5, 1.5);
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
	if (rect.width() < 12 || rect.height() < 12) {
		return;
	}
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
	const auto r = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);
	const auto path = BuildBubbleOutlinePath(r, tl, tr, br, bl);

	p.save();
	auto hq = PainterHighQualityEnabler(p);

	// Delicate top internal caustic sheen inside chat bubbles.
	p.save();
	p.setClipPath(path);
	auto sheen = QLinearGradient(
		r.topLeft(),
		QPointF(r.left(), r.top() + std::min(28., r.height() * 0.25)));
	sheen.setColorAt(0.0, QColor(255, 255, 255, outbg ? 14 : 9));
	sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.fillRect(r, sheen);
	p.restore();

	auto penGrad = QLinearGradient(r.topLeft(), r.bottomLeft());
	if (selected) {
		penGrad.setColorAt(0.0, QColor(255, 152, 170, 148));
		penGrad.setColorAt(1.0, QColor(224, 36, 68, 92));
	} else if (outbg) {
		penGrad.setColorAt(0.0, QColor(255, 138, 158, 92));
		penGrad.setColorAt(0.45, QColor(214, 34, 64, 48));
		penGrad.setColorAt(1.0, QColor(255, 255, 255, 20));
	} else {
		penGrad.setColorAt(0.0, QColor(255, 255, 255, 44));
		penGrad.setColorAt(0.5, QColor(255, 255, 255, 14));
		penGrad.setColorAt(1.0, QColor(200, 30, 58, 28));
	}
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QBrush(penGrad), 1.0));
	p.drawPath(path);
	p.restore();
}

void PaintGlassServicePillRim(
		QPainter &p,
		const QRect &rect,
		int radius) {
	if (rect.width() < 8 || rect.height() < 8) {
		return;
	}
	const auto r = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);
	auto hq = PainterHighQualityEnabler(p);
	auto penGrad = QLinearGradient(r.topLeft(), r.bottomLeft());
	penGrad.setColorAt(0.0, QColor(255, 255, 255, 58));
	penGrad.setColorAt(0.5, QColor(255, 255, 255, 16));
	penGrad.setColorAt(1.0, QColor(214, 34, 64, 48));
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QBrush(penGrad), 1.0));
	p.drawRoundedRect(r, radius, radius);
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
	baseGrad.setColorAt(0.0, QColor(16, 10, 15));
	baseGrad.setColorAt(0.55, QColor(11, 10, 16));
	baseGrad.setColorAt(1.0, QColor(7, 7, 11));
	p.fillRect(rect, baseGrad);

	const auto center = QPointF(rect.center().x(), rect.top() + rect.height() * 0.36);
	const auto glowRadius = std::max(rect.width(), rect.height()) * 0.72;
	auto crimsonGlow = QRadialGradient(center, glowRadius);
	crimsonGlow.setColorAt(0.0, QColor(178, 24, 54, 64));
	crimsonGlow.setColorAt(0.55, QColor(96, 14, 30, 22));
	crimsonGlow.setColorAt(1.0, QColor(7, 7, 11, 0));
	p.fillRect(rect, crimsonGlow);

	p.fillRect(
		rect.left(),
		rect.bottom(),
		rect.width(),
		1,
		QColor(255, 255, 255, 16));
	p.restore();
}

void PaintFrozenSnowflake(
		QPainter &p,
		const QRectF &targetRect,
		const QColor &color) {
	if (targetRect.isEmpty()) {
		return;
	}
	const auto side = std::min(targetRect.width(), targetRect.height());
	if (side < 6.) {
		return;
	}
	const auto c = targetRect.center();
	const auto radius = side * 0.44;
	const auto stroke = std::clamp(side * 0.11, 1.2, 2.2);

	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);

	const auto primary = color.isValid() ? color : QColor(94, 206, 255);
	const auto highlight = QColor(
		std::min(255, primary.red() + 110),
		std::min(255, primary.green() + 45),
		255,
		std::min(235, primary.alpha()));

	// Subtle icy frost halo matching Telegram frozen badge depth.
	auto halo = QRadialGradient(c, radius * 1.08);
	halo.setColorAt(0.0, QColor(125, 222, 255, 58));
	halo.setColorAt(0.65, QColor(94, 206, 255, 22));
	halo.setColorAt(1.0, Qt::transparent);
	p.setPen(Qt::NoPen);
	p.setBrush(halo);
	p.drawEllipse(c, radius * 1.08, radius * 1.08);

	auto pen = QPen(primary, stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
	p.setPen(pen);
	p.setBrush(Qt::NoBrush);

	constexpr double kPi = 3.14159265358979323846;
	const double branchAt = radius * 0.56;
	const double branchLen = radius * 0.31;
	const double branchSpread = 42.0 * (kPi / 180.0);

	for (int i = 0; i < 6; ++i) {
		const double angle = (i * 60.0 - 90.0) * (kPi / 180.0);
		const double cosA = std::cos(angle);
		const double sinA = std::sin(angle);
		const QPointF tip(c.x() + cosA * radius, c.y() + sinA * radius);
		p.drawLine(c, tip);

		const QPointF joint(c.x() + cosA * branchAt, c.y() + sinA * branchAt);
		for (int s : { -1, 1 }) {
			const double ba = angle + s * branchSpread;
			const QPointF bTip(
				joint.x() + std::cos(ba) * branchLen,
				joint.y() + std::sin(ba) * branchLen);
			p.drawLine(joint, bTip);
		}
	}

	p.setPen(Qt::NoPen);
	p.setBrush(highlight);
	p.drawEllipse(c, std::max(1.15, stroke * 0.72), std::max(1.15, stroke * 0.72));
	p.restore();
}

} // namespace Xenongram::Theme
