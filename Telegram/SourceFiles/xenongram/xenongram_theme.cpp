/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_theme.h"

#include "base/timer.h"
#include "crl/crl_time.h"
#include "ui/chat/message_bubble.h"
#include "ui/image/image_prepare.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/text/text_custom_emoji.h"
#include "window/themes/window_theme.h"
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
#include <QtGui/QLinearGradient>
#include <QtGui/QPainterPath>
#include <QtGui/QRadialGradient>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <cmath>
#include <deque>
#include <unordered_map>

namespace Xenongram::Theme {
namespace {

constexpr auto kBlurSampleSize = 192;
constexpr auto kBlurRadius = 26;
constexpr auto kLiveCaptureScale = 0.26;
constexpr auto kLiveCaptureIntervalMs = crl::time(24);
constexpr auto kMaxBackdropCacheEntries = 14;
constexpr auto kMaxAvatarHeroCacheEntries = 4;

constexpr auto kDefaultTransparencyPct = 66;
constexpr auto kDefaultGlowPct = 105;

struct ThemePrefsState {
	QString prefsPath;
	QColor accent = kGlassCrimsonAccent;
	bool hasExplicitAccent = false;
	int transparencyPct = kDefaultTransparencyPct;
	int glowPct = kDefaultGlowPct;
};

[[nodiscard]] ThemePrefsState &PrefsStorage() {
	static ThemePrefsState state;
	return state;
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
	int h = 0;
	int s = 0;
	int l = 0;
	c.getHsl(&h, &s, &l);
	const bool achromatic = (h < 0) || (s < 10);
	const int safeH = achromatic ? 0 : h;
	const int safeS = achromatic ? 0 : s;

	const auto primary = c;
	const auto bright = QColor::fromHsl(
		safeH,
		achromatic ? 0 : std::min(255, safeS + 26),
		std::min(216, l + 44)).toRgb();
	const auto hover = QColor::fromHsl(
		safeH,
		achromatic ? 0 : std::min(255, safeS + 16),
		std::min(196, l + 20)).toRgb();
	const auto deep = QColor::fromHsl(
		safeH,
		achromatic ? 0 : std::min(255, safeS + 12),
		std::max(36, l - 56)).toRgb();

	const auto luma = (0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue()) / 255.0;
	const auto contrastFg = (luma > 0.67) ? QColor(12, 12, 18) : QColor(255, 255, 255);

	return {
		.primary = primary,
		.bright = bright,
		.deep = deep,
		.hover = hover,
		.contrastFg = contrastFg,
	};
}

[[nodiscard]] qreal TransparencyAlphaScale() {
	// 15% transparent -> 1.12x (more frosted)
	// 66% transparent (default) -> 0.61x (crystalline Ultra Liquid Glass)
	// 85% transparent -> 0.42x (maximum transparency)
	const auto pct = std::clamp(PrefsStorage().transparencyPct, 15, 85);
	return std::clamp(1.27 - (pct / 100.0), 0.40, 1.15);
}

[[nodiscard]] qreal GlowScale() {
	return std::clamp(PrefsStorage().glowPct, 35, 160) / 100.0;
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
	QRgb accentRgb = 0;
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
	const auto accentRgb = AccentColor().rgb();
	if (!cache.blurred.isNull()
		&& cache.paperId == paperId
		&& cache.sourceSize == source.size()
		&& cache.samplePixel == sample
		&& cache.accentRgb == accentRgb) {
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
	cache.accentRgb = accentRgb;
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

	BoxBlurRgbaInPlace(sampled, 9, 3);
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
	BoxBlurRgbaInPlace(scaled, 15, 3);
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
		qreal hover = 0.) {
	const auto pal = CurrentAccentPalette();
	const auto mix = std::clamp(accentMix, 0., 1.);

	// Pass 1: Diagonal Hyper-Crystal optical Fresnel border (ice-white upper-left → prism accent lower-right).
	auto penGrad = QLinearGradient(rect.topLeft(), rect.bottomRight());

	const auto topNeutral = QColor(255, 255, 255, int(156 + hover * 44));
	const auto topAccent = MixColors(
		QColor(255, 255, 255, int(206 + hover * 34)),
		WithAlpha(pal.bright, int(218 + hover * 28)),
		0.32);

	const auto midNeutral = QColor(255, 255, 255, int(44 + hover * 18));
	const auto midAccent = WithAlpha(pal.bright, ScaleGlowAlpha(int(128 + hover * 36)));

	const auto botNeutral = WithAlpha(pal.bright, ScaleGlowAlpha(int(96 + hover * 38)));
	const auto botAccent = WithAlpha(pal.bright, ScaleGlowAlpha(int(138 + hover * 32)));

	penGrad.setColorAt(0.0, MixColors(topNeutral, topAccent, mix));
	penGrad.setColorAt(0.32, MixColors(midNeutral, midAccent, mix));
	penGrad.setColorAt(0.72, QColor(255, 255, 255, 22));
	penGrad.setColorAt(1.0, MixColors(botNeutral, botAccent, mix));

	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QBrush(penGrad), 1.0));
	p.drawPath(path);

	// Pass 2: Micro top-edge optical specular catchlight (signature VisionOS / Hyper-Crystal ridge).
	if (rect.width() >= 24. && rect.height() >= 18.) {
		p.save();
		p.setClipPath(path);
		auto topRidge = QLinearGradient(
			QPointF(rect.left() + rect.width() * 0.10, rect.top() + 1.0),
			QPointF(rect.right() - rect.width() * 0.10, rect.top() + 1.0));
		const int ridgeAlpha = int(74 + mix * 46 + hover * 28);
		topRidge.setColorAt(0.0, QColor(255, 255, 255, 0));
		topRidge.setColorAt(0.28, QColor(255, 255, 255, ridgeAlpha));
		topRidge.setColorAt(0.50, QColor(255, 255, 255, std::min(220, ridgeAlpha + 26)));
		topRidge.setColorAt(0.72, QColor(255, 255, 255, ridgeAlpha));
		topRidge.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.setPen(QPen(QBrush(topRidge), 1.0));
		p.drawLine(
			QPointF(rect.left() + 6., rect.top() + 1.0),
			QPointF(rect.right() - 6., rect.top() + 1.0));
		p.restore();
	}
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

void LoadThemePreferences(const QString &workingDir) {
	auto &prefs = PrefsStorage();
	if (!workingDir.isEmpty()) {
		prefs.prefsPath = workingDir + QStringLiteral("tdata/xenon_accent.json");
	}
	if (prefs.prefsPath.isEmpty()) {
		return;
	}
	QFile file(prefs.prefsPath);
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(file.readAll());
	if (!doc.isObject()) {
		return;
	}
	const auto obj = doc.object();
	if (const auto hex = obj.value(QStringLiteral("accent")).toString();
			!hex.isEmpty()) {
		const QColor parsed(hex);
		if (parsed.isValid()) {
			prefs.accent = parsed.toRgb();
			prefs.hasExplicitAccent = true;
		}
	}
	if (obj.contains(QStringLiteral("transparency"))) {
		prefs.transparencyPct = std::clamp(
			obj.value(QStringLiteral("transparency")).toInt(kDefaultTransparencyPct),
			15,
			85);
	}
	if (obj.contains(QStringLiteral("glow"))) {
		prefs.glowPct = std::clamp(
			obj.value(QStringLiteral("glow")).toInt(kDefaultGlowPct),
			35,
			160);
	}
}

void SaveThemePreferences() {
	const auto &prefs = PrefsStorage();
	if (prefs.prefsPath.isEmpty()) {
		return;
	}
	QDir().mkpath(QFileInfo(prefs.prefsPath).absolutePath());
	QJsonObject obj;
	obj.insert(QStringLiteral("accent"), prefs.accent.name(QColor::HexRgb));
	obj.insert(QStringLiteral("transparency"), prefs.transparencyPct);
	obj.insert(QStringLiteral("glow"), prefs.glowPct);
	QFile file(prefs.prefsPath);
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
	}
}

QColor DefaultAccentColor() {
	return kGlassCrimsonAccent;
}

QColor AccentColor() {
	const auto &prefs = PrefsStorage();
	if (prefs.hasExplicitAccent && prefs.accent.isValid()) {
		return prefs.accent;
	}
	const auto paletteAccent = st::windowBgActive->c;
	if (paletteAccent.isValid() && paletteAccent.alpha() > 0) {
		return paletteAccent;
	}
	return kGlassCrimsonAccent;
}

AccentPalette CurrentAccentPalette() {
	return BuildAccentPalette(AccentColor());
}

void SetAccentColor(const QColor &color, bool persist) {
	if (!color.isValid()) {
		return;
	}
	auto &prefs = PrefsStorage();
	prefs.accent = color.toRgb();
	prefs.hasExplicitAccent = true;
	if (persist) {
		SaveThemePreferences();
	}
	TrimCachedBackdrops(true);
	RepaintAllWindows();
}

void ResetAccentColor(bool persist) {
	auto &prefs = PrefsStorage();
	prefs.accent = kGlassCrimsonAccent;
	prefs.hasExplicitAccent = true;
	prefs.transparencyPct = kDefaultTransparencyPct;
	prefs.glowPct = kDefaultGlowPct;
	if (persist) {
		SaveThemePreferences();
	}
	TrimCachedBackdrops(true);
	RepaintAllWindows();
}

int GlassTransparencyPercent() {
	return PrefsStorage().transparencyPct;
}

void SetGlassTransparencyPercent(int percent, bool persist) {
	auto &prefs = PrefsStorage();
	const auto clamped = std::clamp(percent, 15, 85);
	if (prefs.transparencyPct == clamped) {
		return;
	}
	prefs.transparencyPct = clamped;
	if (persist) {
		SaveThemePreferences();
	}
	RepaintAllWindows();
}

int GlassGlowPercent() {
	return PrefsStorage().glowPct;
}

void SetGlassGlowPercent(int percent, bool persist) {
	auto &prefs = PrefsStorage();
	const auto clamped = std::clamp(percent, 35, 160);
	if (prefs.glowPct == clamped) {
		return;
	}
	prefs.glowPct = clamped;
	if (persist) {
		SaveThemePreferences();
	}
	RepaintAllWindows();
}

void RepaintAllWindows() {
	TrimCachedBackdrops(false);
	for (auto *w : QApplication::topLevelWidgets()) {
		if (!w || !w->isVisible()) {
			continue;
		}
		w->update();
		for (auto *child : w->findChildren<QWidget*>()) {
			if (child && child->isVisible()) {
				child->update();
			}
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

	// Layer 1: Subtle clipped contact shadow without bleeding outside widget bounds.
	if (style.floatingShadow) {
		p.setPen(QPen(QColor(0, 0, 0, 86), 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(inner, r, r);
	}

	// Layer 2: Clipped live scene backdrop + velvety Rust box blur + optical lens magnification.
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
				entry->blurred.width() * 0.036,
				entry->blurred.height() * 0.036,
				-entry->blurred.width() * 0.036,
				-entry->blurred.height() * 0.036)
			: QRectF(entry->blurred.rect());
		p.drawImage(inner, entry->blurred, zoomSrc);
	} else {
		p.fillPath(path, QColor(10, 10, 18, ScaleGlassAlpha(68, 28, 128)));
		p.setOpacity(0.94);
		DrawBlurredWallpaperMapped(p, glassWidget, rect);
		p.setOpacity(1.0);
	}

	// Layer 3: Luminance-adaptive translucent Hyper-Crystal Prism veil.
	const auto adapt = std::clamp(luma / 0.65, 0., 1.);
	const auto alpha = ScaleGlassAlpha(
		int(style.baseAlpha - 16 + adapt * 38 + style.hover * 16),
		38,
		182);
	auto veil = QLinearGradient(inner.topLeft(), inner.bottomRight());
	if (style.activeCrimson) {
		const auto topA = std::clamp(std::max(alpha + 66, 172), 148, 224);
		const auto botA = std::clamp(std::max(alpha + 84, 194), 168, 238);
		veil.setColorAt(0.0, WithAlpha(MixColors(pal.primary, pal.bright, 0.22), topA));
		veil.setColorAt(0.52, WithAlpha(pal.primary, std::min(234, topA + 12)));
		veil.setColorAt(1.0, WithAlpha(pal.deep, botA));
	} else {
		const auto crystalTop = MixColors(QColor(30, 32, 48), pal.deep, 0.14);
		const auto crystalBot = MixColors(QColor(10, 10, 18), pal.deep, 0.08);
		veil.setColorAt(0.0, WithAlpha(crystalTop, alpha));
		veil.setColorAt(1.0, WithAlpha(crystalBot, std::min(196, alpha + 20)));
	}
	p.fillRect(inner, veil);

	// Layer 4: Curved optical lens caustic dome + delicate diagonal crystal sheen.
	if (style.drawCaustic) {
		auto caustic = QLinearGradient(
			inner.topLeft(),
			QPointF(inner.left(), inner.top() + inner.height() * 0.50));
		caustic.setColorAt(0.0, QColor(255, 255, 255, style.activeCrimson ? 92 : int(66 + style.hover * 28)));
		caustic.setColorAt(0.38, QColor(255, 255, 255, style.activeCrimson ? 28 : 18));
		caustic.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.fillRect(inner, caustic);

		auto dome = QRadialGradient(
			QPointF(inner.left() + inner.width() * 0.34, inner.top() - inner.height() * 0.15),
			std::max(inner.width() * 0.58, inner.height() * 1.15));
		dome.setColorAt(0.0, QColor(255, 255, 255, style.activeCrimson ? 54 : int(38 + style.hover * 18)));
		dome.setColorAt(0.55, QColor(255, 255, 255, 10));
		dome.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.fillRect(inner, dome);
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
		p.fillRect(inner, bounce);
	}

	p.restore();

	// Layer 6: 1px asymmetric optical Fresnel specular border.
	DrawSpecularBorder(p, path, inner, style.activeCrimson ? 1.0 : 0.0, style.hover);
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

	if (floatingShadow) {
		p.setPen(QPen(QColor(0, 0, 0, 88), 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(inner);
	}

	p.save();
	p.setClipPath(path);

	double luma = 0.14;
	if (const auto *entry = AcquireLiveBackdrop(
			glassWidget,
			rect,
			sourceInner,
			sourceViewport)) {
		luma = entry->luma;
		p.drawImage(inner, entry->blurred, QRectF(entry->blurred.rect()));
	} else {
		p.fillPath(path, QColor(12, 12, 20, ScaleGlassAlpha(64, 24, 120)));
		p.setOpacity(0.92);
		DrawBlurredWallpaperMapped(p, glassWidget, rect);
		p.setOpacity(1.0);
	}

	const auto adapt = std::clamp(luma / 0.65, 0., 1.);
	const auto neutralAlpha = ScaleGlassAlpha(
		int(114 + adapt * 34 + hover * 22),
		46,
		176);
	const auto accentTopAlpha = std::clamp(int(206 + hover * 28), 186, 242);
	const auto accentBotAlpha = std::clamp(int(222 + hover * 24), 204, 248);

	const auto topCol = MixColors(
		QColor(42, 42, 62, neutralAlpha),
		WithAlpha(pal.bright, accentTopAlpha),
		mix);
	const auto midCol = MixColors(
		QColor(22, 22, 34, std::min(194, neutralAlpha + 14)),
		WithAlpha(pal.primary, std::min(244, accentTopAlpha + 8)),
		mix);
	const auto botCol = MixColors(
		QColor(12, 12, 20, std::min(208, neutralAlpha + 26)),
		WithAlpha(pal.deep, accentBotAlpha),
		mix);

	auto fill = QLinearGradient(inner.topLeft(), inner.bottomLeft());
	fill.setColorAt(0.0, topCol);
	fill.setColorAt(0.48, midCol);
	fill.setColorAt(1.0, botCol);
	p.fillRect(inner, fill);

	// Top curved crystal caustic dome reflection.
	auto dome = QRadialGradient(
		QPointF(inner.center().x(), inner.top() + inner.height() * 0.14),
		inner.width() * 0.68);
	dome.setColorAt(0.0, QColor(255, 255, 255, int(68 + mix * 40 + hover * 20)));
	dome.setColorAt(0.52, QColor(255, 255, 255, int(16 + mix * 12)));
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

	DrawSpecularBorder(p, path, inner, mix, hover);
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
		p.setOpacity(std::clamp(0.92 - scrollProgress * 0.45, 0.25, 0.92));
		p.drawImage(QRectF(rect), blurred, QRectF(srcX, srcY, srcW, srcH));
		p.setOpacity(1.0);
	}

	auto veil = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	veil.setColorAt(0.0, QColor(9, 8, 14, int(92 + scrollProgress * 46)));
	veil.setColorAt(0.55, QColor(8, 8, 13, int(152 + scrollProgress * 36)));
	veil.setColorAt(1.0, QColor(baseBg.red(), baseBg.green(), baseBg.blue(), 252));
	p.fillRect(rect, veil);

	const auto auraAlphaScale = std::max(0.2, 1.0 - scrollProgress * 0.65);
	const auto center = QPointF(rect.center().x(), rect.top() + rect.height() * 0.38);
	auto aura = QRadialGradient(center, std::max(rect.width(), rect.height()) * 0.68);
	aura.setColorAt(0.0, WithAlpha(pal.primary, ScaleGlowAlpha(int(64 * auraAlphaScale))));
	aura.setColorAt(0.58, WithAlpha(pal.deep, ScaleGlowAlpha(int(26 * auraAlphaScale))));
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

	const auto cardTopA = ScaleGlassAlpha(int(204 + hover * 16), 118, 232);
	const auto cardBotA = ScaleGlassAlpha(224, 142, 244);

	auto fill = QLinearGradient(inner.topLeft(), inner.bottomLeft());
	if (crimsonTint) {
		const auto tintTop = MixColors(QColor(20, 20, 32), pal.deep, 0.42);
		const auto tintBot = MixColors(QColor(11, 11, 18), pal.deep, 0.22);
		fill.setColorAt(0.0, WithAlpha(tintTop, cardTopA));
		fill.setColorAt(1.0, WithAlpha(tintBot, cardBotA));
	} else {
		fill.setColorAt(0.0, QColor(24, 24, 38, cardTopA));
		fill.setColorAt(1.0, QColor(12, 12, 20, cardBotA));
	}
	p.setPen(Qt::NoPen);
	p.setBrush(fill);
	p.drawPath(path);

	auto caustic = QLinearGradient(
		inner.topLeft(),
		QPointF(inner.left(), inner.top() + std::min(40., inner.height() * 0.38)));
	caustic.setColorAt(0.0, QColor(255, 255, 255, 24));
	caustic.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.setBrush(caustic);
	p.drawPath(path);

	DrawSpecularBorder(p, path, inner, crimsonTint ? 0.65 : 0.0, hover);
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
		DrawSpecularBorder(p, rimPath, inner, crimsonRim ? 0.65 : 0.0, 0.);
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
					if (_overlay->geometry() != _card->rect()) {
						_overlay->setGeometry(_card->rect());
					}
					_overlay->raise();
					break;
				case QEvent::ChildAdded:
					// Defer raise/geometry to the next event loop tick so we never mutate
					// widget z-order synchronously mid-constructor of newly added children.
					if (!_queuedRaise) {
						_queuedRaise = true;
						const QPointer<QWidget> cardPtr = _card;
						const QPointer<QWidget> overlayPtr = _overlay;
						const QPointer<CardRaiseFilter> selfPtr(this);
						QMetaObject::invokeMethod(
							_overlay.data(),
							[cardPtr, overlayPtr, selfPtr] {
								if (selfPtr) {
									selfPtr->_queuedRaise = false;
								}
								if (cardPtr && overlayPtr) {
									if (overlayPtr->geometry() != cardPtr->rect()) {
										overlayPtr->setGeometry(cardPtr->rect());
									}
									overlayPtr->raise();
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
		QPointer<QWidget> _card;
		QPointer<QWidget> _overlay;
		bool _queuedRaise = false;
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

	DrawSpecularBorder(p, path, inner, 1.0, active * 0.5);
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

	p.setOpacity(0.72);
	DrawBlurredWallpaperMapped(p, widget, QRectF(rect));
	p.setOpacity(1.0);

	auto veil = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	veil.setColorAt(0.0, QColor(18, 18, 28, alpha));
	veil.setColorAt(1.0, QColor(9, 9, 15, std::min(238, alpha + 18)));
	p.fillRect(rect, veil);

	if (topSpecularRim) {
		p.fillRect(
			rect.left(),
			rect.top(),
			rect.width(),
			1,
			QColor(255, 255, 255, 36));
	}
	if (bottomSpecularRim) {
		auto lineGrad = QLinearGradient(rect.bottomLeft(), rect.bottomRight());
		lineGrad.setColorAt(0.0, QColor(255, 255, 255, 20));
		lineGrad.setColorAt(0.5, WithAlpha(pal.bright, ScaleGlowAlpha(68)));
		lineGrad.setColorAt(1.0, QColor(255, 255, 255, 20));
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

	const auto alpha = ScaleGlassAlpha(std::clamp(baseAlpha, 80, 240), 58, 224);
	auto fill = QLinearGradient(inner.topLeft(), inner.bottomLeft());
	if (crimsonAccent) {
		const auto topCol = MixColors(QColor(20, 20, 32), pal.primary, 0.55);
		const auto botCol = MixColors(QColor(10, 10, 18), pal.deep, 0.45);
		fill.setColorAt(0.0, WithAlpha(topCol, std::min(236, alpha + 30)));
		fill.setColorAt(1.0, WithAlpha(botCol, std::min(242, alpha + 40)));
	} else {
		fill.setColorAt(0.0, QColor(26, 26, 40, alpha));
		fill.setColorAt(1.0, QColor(12, 12, 20, std::min(238, alpha + 18)));
	}

	p.save();
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(fill);
	p.drawPath(path);

	auto sheen = QLinearGradient(
		inner.topLeft(),
		QPointF(inner.left(), inner.top() + inner.height() * 0.44));
	sheen.setColorAt(0.0, QColor(255, 255, 255, crimsonAccent ? 44 : 26));
	sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.setBrush(sheen);
	p.drawPath(path);

	DrawSpecularBorder(p, path, inner, crimsonAccent ? 1.0 : 0.0);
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
	const auto inset = (geometry.width() > 96) ? 6.0 : 4.0;
	const auto card = QRectF(geometry).adjusted(inset, 2.0, -inset, -2.0);
	const auto radius = (card.height() < 44.0) ? 12.0 : 16.0;

	PaintGlassPanel(p, card, radius, active, active ? 198 : 146);

	if (active && card.height() >= 20.0) {
		p.save();
		auto hq = PainterHighQualityEnabler(p);
		QPainterPath clipPath;
		clipPath.addRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
		p.setClipPath(clipPath);

		// Soft luminous prism aura radiating from the active left crystal indicator.
		auto leftAura = QRadialGradient(
			QPointF(card.left() + 8.0, card.center().y()),
			std::max(card.height() * 1.45, 76.0));
		leftAura.setColorAt(0.0, WithAlpha(pal.bright, ScaleGlowAlpha(78)));
		leftAura.setColorAt(0.55, WithAlpha(pal.primary, ScaleGlowAlpha(28)));
		leftAura.setColorAt(1.0, WithAlpha(pal.primary, 0));
		p.fillRect(card, leftAura);

		const auto pillW = 3.2;
		const auto pillH = std::min(card.height() * 0.52, 28.0);
		const auto pill = QRectF(
			card.left() + 4.0,
			card.center().y() - pillH * 0.5,
			pillW,
			pillH);
		auto pillGrad = QLinearGradient(pill.topLeft(), pill.bottomLeft());
		pillGrad.setColorAt(0.0, QColor(255, 255, 255, 236));
		pillGrad.setColorAt(0.35, WithAlpha(pal.bright, 255));
		pillGrad.setColorAt(1.0, WithAlpha(pal.primary, 240));
		p.setPen(Qt::NoPen);
		p.setBrush(pillGrad);
		p.drawRoundedRect(pill, 1.6, 1.6);
		p.restore();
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
	const auto pal = CurrentAccentPalette();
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

	// Hyper-Crystal internal optical caustic sheen + lower jewel refraction inside bubbles.
	p.save();
	p.setClipPath(path);
	auto sheen = QLinearGradient(
		r.topLeft(),
		QPointF(r.left(), r.top() + std::min(38., r.height() * 0.36)));
	sheen.setColorAt(0.0, QColor(255, 255, 255, outbg ? 38 : 22));
	sheen.setColorAt(0.5, QColor(255, 255, 255, outbg ? 12 : 6));
	sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.fillRect(r, sheen);

	if (outbg) {
		auto jewelBounce = QLinearGradient(
			QPointF(r.left(), r.bottom() - std::min(28., r.height() * 0.32)),
			r.bottomRight());
		jewelBounce.setColorAt(0.0, WithAlpha(pal.primary, 0));
		jewelBounce.setColorAt(1.0, WithAlpha(pal.bright, ScaleGlowAlpha(34)));
		p.fillRect(r, jewelBounce);
	}
	p.restore();

	auto penGrad = QLinearGradient(r.topLeft(), r.bottomRight());
	if (selected) {
		penGrad.setColorAt(0.0, WithAlpha(pal.bright, 206));
		penGrad.setColorAt(1.0, WithAlpha(pal.primary, ScaleGlowAlpha(142)));
	} else if (outbg) {
		penGrad.setColorAt(0.0, QColor(255, 255, 255, 146));
		penGrad.setColorAt(0.42, WithAlpha(pal.bright, ScaleGlowAlpha(92)));
		penGrad.setColorAt(1.0, WithAlpha(pal.primary, ScaleGlowAlpha(64)));
	} else {
		penGrad.setColorAt(0.0, QColor(255, 255, 255, 82));
		penGrad.setColorAt(0.48, QColor(255, 255, 255, 24));
		penGrad.setColorAt(1.0, WithAlpha(pal.bright, ScaleGlowAlpha(58)));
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
	const auto pal = CurrentAccentPalette();
	const auto r = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);
	auto hq = PainterHighQualityEnabler(p);
	auto penGrad = QLinearGradient(r.topLeft(), r.bottomLeft());
	penGrad.setColorAt(0.0, QColor(255, 255, 255, 86));
	penGrad.setColorAt(0.5, QColor(255, 255, 255, 24));
	penGrad.setColorAt(1.0, WithAlpha(pal.primary, ScaleGlowAlpha(64)));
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
	const auto pal = CurrentAccentPalette();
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
	baseGrad.setColorAt(0.0, MixColors(QColor(13, 12, 18), pal.deep, 0.22));
	baseGrad.setColorAt(0.55, QColor(11, 10, 16));
	baseGrad.setColorAt(1.0, QColor(7, 7, 11));
	p.fillRect(rect, baseGrad);

	const auto center = QPointF(rect.center().x(), rect.top() + rect.height() * 0.36);
	const auto glowRadius = std::max(rect.width(), rect.height()) * 0.75;
	auto accentGlow = QRadialGradient(center, glowRadius);
	accentGlow.setColorAt(0.0, WithAlpha(pal.primary, ScaleGlowAlpha(84)));
	accentGlow.setColorAt(0.55, WithAlpha(pal.deep, ScaleGlowAlpha(32)));
	accentGlow.setColorAt(1.0, QColor(7, 7, 11, 0));
	p.fillRect(rect, accentGlow);

	p.fillRect(
		rect.left(),
		rect.bottom(),
		rect.width(),
		1,
		QColor(255, 255, 255, 22));
	p.restore();
}

namespace {

[[nodiscard]] QPainterPath BuildScallopedRosettePath(
		const QPointF &center,
		qreal rOuter,
		qreal rInner,
		int petals,
		qreal phaseOffsetRad = 0.) {
	constexpr double kPi = 3.14159265358979323846;
	const int steps = std::max(48, petals * 14);
	const qreal rMid = (rOuter + rInner) * 0.5;
	const qreal rAmp = (rOuter - rInner) * 0.5;
	QPainterPath path;
	for (int i = 0; i <= steps; ++i) {
		const double theta = (2.0 * kPi * i) / steps;
		const double r = rMid + rAmp * std::cos(petals * theta + phaseOffsetRad);
		const QPointF pt(
			center.x() + r * std::cos(theta),
			center.y() + r * std::sin(theta));
		if (i == 0) {
			path.moveTo(pt);
		} else {
			path.lineTo(pt);
		}
	}
	path.closeSubpath();
	return path;
}

class BuiltinVerifyCustomEmoji final : public Ui::Text::CustomEmoji {
public:
	BuiltinVerifyCustomEmoji(quint64 id, int logicalSize)
	: _id(id)
	, _size(std::max(12, logicalSize)) {
	}

	int width() override {
		return _size;
	}
	QString entityData() override {
		return QString::number(_id);
	}
	void paint(QPainter &p, const Context &context) override {
		const QRectF target(
			context.position.x(),
			context.position.y(),
			_size,
			_size);
		const QColor tc = context.textColor;
		QColor col = tc.isValid()
			? tc
			: QColor(51, 144, 236);
		// Official Telegram emblem stays authentic Telegram Sky-Azure on dark surfaces
		// (only switching to crisp white when placed on bright/colored profile covers).
		if (_id == kVerifyIconTelegramId && col.lightness() <= 215) {
			col = QColor(51, 144, 236);
		}
		PaintBuiltinVerifyEmblem(p, _id, target, col);
	}
	void unload() override {
	}
	bool ready() override {
		return true;
	}
	bool readyInDefaultState() override {
		return true;
	}

private:
	const quint64 _id = 0;
	const int _size = 20;
};

class AnimatedSnowflakeCustomEmoji final : public Ui::Text::CustomEmoji {
public:
	AnimatedSnowflakeCustomEmoji(
		quint64 id,
		std::function<void()> update,
		int logicalSize)
	: _id(id)
	, _update(std::move(update))
	, _size(std::max(12, logicalSize))
	, _timer([this] { tick(); }) {
	}

	int width() override {
		return _size;
	}
	QString entityData() override {
		return QString::number(_id);
	}
	void paint(QPainter &p, const Context &context) override {
		const auto now = (context.now > 0) ? context.now : crl::now();
		_lastPaintMs = crl::now();
		if (!context.paused && !context.internal.forceFirstFrame && _update) {
			if (!_timer.isActive()) {
				_timer.callEach(33);
			}
		}
		const QRectF target(
			context.position.x(),
			context.position.y(),
			_size,
			_size);
		const QColor tc = context.textColor;
		const QColor base = (tc.isValid() && tc.lightness() > 220)
			? QColor(186, 236, 255)
			: QColor(92, 198, 255);
		PaintAnimatedFrozenSnowflake(
			p,
			target,
			base,
			context.internal.forceFirstFrame ? 0 : qint64(now));
	}
	void unload() override {
		_timer.cancel();
	}
	bool ready() override {
		return true;
	}
	bool readyInDefaultState() override {
		return true;
	}

private:
	void tick() {
		if ((crl::now() - _lastPaintMs) > 350) {
			_timer.cancel();
			return;
		}
		if (_update) {
			_update();
		}
	}

	const quint64 _id = 0;
	std::function<void()> _update;
	const int _size = 20;
	base::Timer _timer;
	crl::time _lastPaintMs = 0;
};

} // namespace

bool IsBuiltinCustomEmojiId(quint64 documentId) {
	return documentId == kVerifyIconTelegramId
		|| documentId == kVerifyIconOrgRosetteId
		|| documentId == kVerifyIconShieldId
		|| documentId == kVerifyIconCrownId
		|| documentId == kAnimatedFreezeSnowflakeId;
}

std::unique_ptr<Ui::Text::CustomEmoji> TryCreateBuiltinCustomEmoji(
		quint64 documentId,
		std::function<void()> update,
		int logicalSize) {
	if (documentId == kAnimatedFreezeSnowflakeId) {
		return std::make_unique<AnimatedSnowflakeCustomEmoji>(
			documentId,
			std::move(update),
			logicalSize);
	}
	if (IsBuiltinCustomEmojiId(documentId)) {
		return std::make_unique<BuiltinVerifyCustomEmoji>(
			documentId,
			logicalSize);
	}
	return nullptr;
}

void PaintVerifiedStarburst(
		QPainter &p,
		const QRectF &targetRect,
		const QColor &bgColor,
		const QColor &checkColor) {
	if (targetRect.isEmpty()) {
		return;
	}
	const auto side = std::min(targetRect.width(), targetRect.height());
	if (side < 6.) {
		return;
	}
	const auto c = targetRect.center();
	const auto star = BuildScallopedRosettePath(
		c,
		side * 0.48,
		side * 0.40,
		10,
		0.);

	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setPen(Qt::NoPen);
	p.setBrush(bgColor);
	p.drawPath(star);

	QPainterPath check;
	check.moveTo(c.x() - side * 0.20, c.y() + side * 0.02);
	check.lineTo(c.x() - side * 0.04, c.y() + side * 0.17);
	check.lineTo(c.x() + side * 0.22, c.y() - side * 0.15);
	QPen pen(checkColor, std::clamp(side * 0.125, 1.4, 2.4), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
	p.setPen(pen);
	p.setBrush(Qt::NoBrush);
	p.drawPath(check);
	p.restore();
}

void PaintBuiltinVerifyEmblem(
		QPainter &p,
		quint64 iconId,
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
	const QColor useColor = color.isValid() ? color : QColor(51, 144, 236);

	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setPen(Qt::NoPen);
	p.setBrush(useColor);

	if (iconId == kVerifyIconTelegramId) {
		// Official Telegram Paper-Plane inside 10-wave scalloped badge (matches Pavel Durov).
		QPainterPath path = BuildScallopedRosettePath(c, side * 0.46, side * 0.39, 10, 0.);
		path.setFillRule(Qt::OddEvenFill);

		QPainterPath plane;
		const qreal s = side;
		plane.moveTo(c.x() + s * 0.24, c.y() - s * 0.20);
		plane.lineTo(c.x() - s * 0.26, c.y() - s * 0.01);
		plane.lineTo(c.x() - s * 0.08, c.y() + s * 0.06);
		plane.lineTo(c.x() + s * 0.14, c.y() - s * 0.11);
		plane.lineTo(c.x() - s * 0.02, c.y() + s * 0.10);
		plane.lineTo(c.x() + s * 0.13, c.y() + s * 0.22);
		plane.closeSubpath();

		path.addPath(plane);
		p.drawPath(path);
	} else if (iconId == kVerifyIconOrgRosetteId) {
		// Organization 8-petal scalloped flower rosette with center circle cutout (matches Cold MM / Hold).
		QPainterPath path = BuildScallopedRosettePath(c, side * 0.46, side * 0.35, 8, 0.3927);
		path.setFillRule(Qt::OddEvenFill);
		path.addEllipse(c, side * 0.145, side * 0.145);
		p.drawPath(path);
	} else if (iconId == kVerifyIconShieldId) {
		// Official Shield with checkmark cutout.
		const qreal s = side;
		QPainterPath path;
		path.setFillRule(Qt::OddEvenFill);
		path.moveTo(c.x(), c.y() - s * 0.44);
		path.lineTo(c.x() + s * 0.36, c.y() - s * 0.29);
		path.lineTo(c.x() + s * 0.36, c.y() - s * 0.02);
		path.quadTo(c.x() + s * 0.34, c.y() + s * 0.30, c.x(), c.y() + s * 0.45);
		path.quadTo(c.x() - s * 0.34, c.y() + s * 0.30, c.x() - s * 0.36, c.y() - s * 0.02);
		path.lineTo(c.x() - s * 0.36, c.y() - s * 0.29);
		path.closeSubpath();

		QPainterPath check;
		check.moveTo(c.x() - s * 0.18, c.y() + s * 0.01);
		check.lineTo(c.x() - s * 0.04, c.y() + s * 0.15);
		check.lineTo(c.x() + s * 0.20, c.y() - s * 0.13);
		QPainterPathStroker stroker;
		stroker.setWidth(std::clamp(s * 0.11, 1.3, 2.3));
		stroker.setCapStyle(Qt::RoundCap);
		stroker.setJoinStyle(Qt::RoundJoin);
		path.addPath(stroker.createStroke(check));
		p.drawPath(path);
	} else if (iconId == kVerifyIconCrownId) {
		// Authority Crown inside circular badge.
		const qreal s = side;
		QPainterPath path = BuildScallopedRosettePath(c, side * 0.46, side * 0.40, 12, 0.);
		path.setFillRule(Qt::OddEvenFill);
		QPainterPath crown;
		crown.moveTo(c.x() - s * 0.21, c.y() + s * 0.15);
		crown.lineTo(c.x() - s * 0.23, c.y() - s * 0.11);
		crown.lineTo(c.x() - s * 0.09, c.y() + s * 0.01);
		crown.lineTo(c.x(), c.y() - s * 0.17);
		crown.lineTo(c.x() + s * 0.09, c.y() + s * 0.01);
		crown.lineTo(c.x() + s * 0.23, c.y() - s * 0.11);
		crown.lineTo(c.x() + s * 0.21, c.y() + s * 0.15);
		crown.closeSubpath();
		path.addPath(crown);
		p.drawPath(path);
	} else {
		PaintAnimatedFrozenSnowflake(p, targetRect, useColor);
	}
	p.restore();
}

void PaintAnimatedFrozenSnowflake(
		QPainter &p,
		const QRectF &targetRect,
		const QColor &color,
		qint64 nowMs) {
	if (targetRect.isEmpty()) {
		return;
	}
	const auto side = std::min(targetRect.width(), targetRect.height());
	if (side < 6.) {
		return;
	}
	constexpr double kPi = 3.14159265358979323846;
	const auto c = targetRect.center();
	const double tSec = ((nowMs >= 0) ? double(nowMs) : double(crl::now())) * 0.001;

	// Majestic slow crystalline rotation + subtle breathing pulse + shimmering ice gradient.
	const double rotRad = std::fmod(tSec * 0.34, 2.0 * kPi);
	const double pulse = 0.94 + 0.06 * std::sin(tSec * 2.6);
	const double radius = side * 0.44 * pulse;
	const double stroke = std::clamp(side * 0.105, 1.15, 2.4);

	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);

	const auto primary = color.isValid() ? color : QColor(88, 196, 255);
	const auto shimmerPhase = 0.5 + 0.5 * std::sin(tSec * 3.1);
	const auto iceBright = QColor(
		std::min(255, int(196 + shimmerPhase * 54)),
		std::min(255, int(238 + shimmerPhase * 17)),
		255,
		std::min(255, primary.alpha()));
	const auto iceDeep = QColor(
		std::max(32, primary.red() - 28),
		std::max(120, primary.green() - 26),
		255,
		std::min(255, primary.alpha()));

	// Sweeping crystalline shimmer gradient across the 6 crystal arms.
	const double gAng = tSec * 1.4;
	QLinearGradient crystalGrad(
		c.x() - std::cos(gAng) * radius,
		c.y() - std::sin(gAng) * radius,
		c.x() + std::cos(gAng) * radius,
		c.y() + std::sin(gAng) * radius);
	crystalGrad.setColorAt(0.0, iceDeep);
	crystalGrad.setColorAt(0.45, iceBright);
	crystalGrad.setColorAt(0.75, primary);
	crystalGrad.setColorAt(1.0, iceBright);

	QPen pen(QBrush(crystalGrad), stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
	p.setPen(pen);
	p.setBrush(Qt::NoBrush);

	const double branchAt = radius * 0.57;
	const double branchLen = radius * 0.31;
	const double branchSpread = 44.0 * (kPi / 180.0);
	const double hexR = radius * 0.27;

	// Inner geometric frost hexagon (authentic Telegram crystal detail).
	QPainterPath hex;
	for (int i = 0; i < 6; ++i) {
		const double a = rotRad + (i * 60.0 - 90.0) * (kPi / 180.0);
		const QPointF hp(c.x() + std::cos(a) * hexR, c.y() + std::sin(a) * hexR);
		if (i == 0) {
			hex.moveTo(hp);
		} else {
			hex.lineTo(hp);
		}
	}
	hex.closeSubpath();
	QPen hexPen(WithAlpha(iceBright, 210), std::max(0.85, stroke * 0.62));
	p.setPen(hexPen);
	p.drawPath(hex);

	p.setPen(pen);
	for (int i = 0; i < 6; ++i) {
		const double angle = rotRad + (i * 60.0 - 90.0) * (kPi / 180.0);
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

	// Twinkling micro-sparkles on crystal tips (subtle, crisp, never muddy).
	p.setPen(Qt::NoPen);
	for (int i = 0; i < 6; ++i) {
		const double tw = 0.5 + 0.5 * std::sin(tSec * 4.6 + i * 1.0472);
		if (tw < 0.62) {
			continue;
		}
		const double angle = rotRad + (i * 60.0 - 90.0) * (kPi / 180.0);
		const QPointF tip(
			c.x() + std::cos(angle) * (radius * 1.02),
			c.y() + std::sin(angle) * (radius * 1.02));
		const double sparkR = std::clamp(side * 0.065 * tw, 0.9, 2.2);
		p.setBrush(QColor(235, 250, 255, int(220 * tw)));
		p.drawEllipse(tip, sparkR, sparkR);
	}

	// Bright icy center crystal node.
	p.setBrush(iceBright);
	p.drawEllipse(c, std::max(1.1, stroke * 0.72), std::max(1.1, stroke * 0.72));
	p.restore();
}

void PaintFrozenSnowflake(
		QPainter &p,
		const QRectF &targetRect,
		const QColor &color) {
	PaintAnimatedFrozenSnowflake(p, targetRect, color, -1);
}

} // namespace Xenongram::Theme
