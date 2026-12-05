/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_theme.h"

#include "ui/chat/message_bubble.h"
#include "ui/image/image_prepare.h"
#include "ui/painter.h"
#include "window/themes/window_theme.h"

#include <QtGui/QLinearGradient>
#include <QtGui/QPainterPath>
#include <QtGui/QRadialGradient>
#include <QtWidgets/QWidget>

namespace Xenongram::Theme {
namespace {

constexpr auto kBlurSampleSize = 224;
constexpr auto kBlurRadius = 26;

struct BlurredWallpaperCache {
	uint64 paperId = 0;
	QSize sourceSize;
	QRgb samplePixel = 0;
	QImage blurred;
};

[[nodiscard]] const QImage &ResolveBlurredWallpaper() {
	static BlurredWallpaperCache cache;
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
	const auto origin = (widget && topLevel && widget != topLevel)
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

void DrawSpecularBorder(
		QPainter &p,
		const QPainterPath &path,
		const QRectF &rect,
		bool crimsonAccent) {
	auto penGrad = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	if (crimsonAccent) {
		penGrad.setColorAt(0.0, QColor(255, 130, 152, 82));
		penGrad.setColorAt(0.45, QColor(214, 34, 64, 64));
		penGrad.setColorAt(1.0, QColor(255, 255, 255, 18));
	} else {
		penGrad.setColorAt(0.0, QColor(255, 255, 255, 34));
		penGrad.setColorAt(0.4, QColor(255, 255, 255, 14));
		penGrad.setColorAt(1.0, QColor(200, 30, 58, 22));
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
		fill.setColorAt(0.0, QColor(68, 16, 29, alpha));
		fill.setColorAt(1.0, QColor(28, 8, 14, std::min(252, alpha + 16)));
	} else {
		fill.setColorAt(0.0, QColor(22, 22, 32, alpha));
		fill.setColorAt(1.0, QColor(11, 11, 17, std::min(252, alpha + 14)));
	}

	p.save();
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(fill);
	p.drawPath(path);

	auto sheen = QLinearGradient(
		inner.topLeft(),
		QPointF(inner.left(), inner.top() + inner.height() * 0.42));
	sheen.setColorAt(0.0, QColor(255, 255, 255, crimsonAccent ? 22 : 14));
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
	if (rect.isEmpty() || rect.width() < 2. || rect.height() < 2.) {
		return;
	}
	const auto r = std::min({ radius, rect.width() * 0.5, rect.height() * 0.5 });
	const auto inner = rect.adjusted(0.5, 0.5, -0.5, -0.5);
	auto path = QPainterPath();
	path.addRoundedRect(inner, r, r);

	p.save();
	auto hq = PainterHighQualityEnabler(p);
	p.setClipPath(path);
	p.setOpacity(0.45);
	DrawBlurredWallpaperMapped(p, widget, rect);
	p.setOpacity(1.0);
	p.restore();

	PaintGlassPanel(p, rect, radius, crimsonAccent, baseAlpha);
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
	p.fillRect(geometry, outerBg);
	if (!active && !selected) {
		return;
	}
	const auto inset = (geometry.width() > 96) ? 6.0 : 4.0;
	const auto card = QRectF(geometry).adjusted(inset, 2.0, -inset, -2.0);
	const auto radius = (card.height() < 44.0) ? 8.0 : 11.0;

	PaintGlassPanel(p, card, radius, active, active ? 236 : 196);

	if (active && card.height() >= 20.0) {
		const auto pillW = 3.0;
		const auto pillH = std::min(card.height() * 0.44, 22.0);
		const auto pill = QRectF(
			card.left() + 3.0,
			card.center().y() - pillH * 0.5,
			pillW,
			pillH);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(255, 64, 96, 235));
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
	auto penGrad = QLinearGradient(r.topLeft(), r.bottomLeft());
	if (selected) {
		penGrad.setColorAt(0.0, QColor(255, 128, 150, 120));
		penGrad.setColorAt(1.0, QColor(214, 34, 64, 72));
	} else if (outbg) {
		penGrad.setColorAt(0.0, QColor(255, 108, 134, 72));
		penGrad.setColorAt(0.45, QColor(200, 30, 58, 36));
		penGrad.setColorAt(1.0, QColor(255, 255, 255, 14));
	} else {
		penGrad.setColorAt(0.0, QColor(255, 255, 255, 32));
		penGrad.setColorAt(0.5, QColor(255, 255, 255, 12));
		penGrad.setColorAt(1.0, QColor(200, 30, 58, 20));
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
	penGrad.setColorAt(0.0, QColor(255, 255, 255, 42));
	penGrad.setColorAt(1.0, QColor(200, 30, 58, 36));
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
	baseGrad.setColorAt(0.0, QColor(14, 9, 13));
	baseGrad.setColorAt(0.55, QColor(11, 10, 16));
	baseGrad.setColorAt(1.0, QColor(9, 9, 14));
	p.fillRect(rect, baseGrad);

	const auto center = QPointF(rect.center().x(), rect.top() + rect.height() * 0.36);
	const auto glowRadius = std::max(rect.width(), rect.height()) * 0.72;
	auto crimsonGlow = QRadialGradient(center, glowRadius);
	crimsonGlow.setColorAt(0.0, QColor(168, 24, 52, 54));
	crimsonGlow.setColorAt(0.55, QColor(96, 14, 30, 20));
	crimsonGlow.setColorAt(1.0, QColor(10, 10, 15, 0));
	p.fillRect(rect, crimsonGlow);

	p.fillRect(
		rect.left(),
		rect.bottom(),
		rect.width(),
		1,
		QColor(255, 255, 255, 16));
	p.restore();
}

} // namespace Xenongram::Theme
