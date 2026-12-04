/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_quote_renderer.h"

#include "ffmpeg/ffmpeg_bytes_io_wrap.h"
#include "ffmpeg/ffmpeg_utility.h"
#include "xenongram/xenongram_styles.h"

#include <QtCore/QBuffer>
#include <QtCore/QTextBoundaryFinder>
#include <QtCore/QThread>
#include <QtGui/QFont>
#include <QtGui/QFontMetricsF>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QRadialGradient>
#include <QtGui/QTextLayout>
#include <QtGui/QTextOption>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace Xenongram {
namespace {

constexpr auto kMaxCanvasSide = 512;
constexpr auto kOuterPad = 10.0;
constexpr auto kAvatarSize = 60.0;
constexpr auto kAvatarGap = 14.0;
constexpr auto kEntryGap = 10.0;
constexpr auto kBubbleRadius = 22.0;
constexpr auto kBorderWidth = 1.5;
constexpr auto kBubblePadX = 18.0;
constexpr auto kBubblePadTop = 14.0;
constexpr auto kBubblePadBottom = 15.0;
constexpr auto kMinBubbleWidth = 180.0;
constexpr auto kMaxBubbleWidth =
	double(kMaxCanvasSide) - 2.0 * kOuterPad - kAvatarSize - kAvatarGap;
constexpr auto kMaxTextWidth = kMaxBubbleWidth - 2.0 * kBubblePadX;

constexpr auto kAuthorGap = 6.0;
constexpr auto kReplyPadX = 10.0;
constexpr auto kReplyPadY = 5.0;
constexpr auto kReplyBarWidth = 3.0;
constexpr auto kReplyBarGap = 8.0;
constexpr auto kReplyGap = 7.0;
constexpr auto kBodyLineSpacing = 2.0;

constexpr auto kPrideBadgeWidth = 18.0;
constexpr auto kPrideBadgeHeight = 12.0;
constexpr auto kPrideBadgeGap = 7.0;

constexpr auto kPreviewFps = 20;
constexpr auto kWebmFrameCount = 44;
constexpr auto kWebmFps = 20.0;
constexpr auto kWebmDurationMs = 2200;
constexpr auto kMaxWebpBytes = 512 * 1024;
constexpr auto kMaxWebmBytes = 256 * 1024;
constexpr auto kTwoPi = 6.28318530717958647692;

const auto kPrideColors = std::array<QColor, 6>{
	QColor(0xE4, 0x03, 0x03),
	QColor(0xFF, 0x8C, 0x00),
	QColor(0xFF, 0xED, 0x00),
	QColor(0x00, 0x80, 0x26),
	QColor(0x24, 0x40, 0x8E),
	QColor(0x73, 0x29, 0x82),
};

[[nodiscard]] QuoteStyle ResolveStyle(const QString &styleId) {
	if (const auto found = FindStyle(styleId)) {
		return *found;
	}
	if (const auto def = FindStyle(QStringLiteral("default"))) {
		return *def;
	}
	return QuoteStyle{
		.id = QStringLiteral("default"),
		.name = QStringLiteral("Стандарт"),
	};
}

[[nodiscard]] double WrapUnit(double value) {
	auto wrapped = std::fmod(value, 1.0);
	if (wrapped < 0.0) {
		wrapped += 1.0;
	}
	return wrapped;
}

[[nodiscard]] QColor BlendRgb(const QColor &a, const QColor &b, double t) {
	const auto u = std::clamp(t, 0.0, 1.0);
	return QColor(
		int(std::lround(a.red() + (b.red() - a.red()) * u)),
		int(std::lround(a.green() + (b.green() - a.green()) * u)),
		int(std::lround(a.blue() + (b.blue() - a.blue()) * u)),
		int(std::lround(a.alpha() + (b.alpha() - a.alpha()) * u)));
}

[[nodiscard]] QColor SamplePaletteLoop(
		const std::vector<QColor> &colors,
		double u) {
	if (colors.empty()) {
		return QColor(255, 255, 255);
	}
	if (colors.size() == 1) {
		return colors.front();
	}
	const auto count = int(colors.size());
	const auto scaled = WrapUnit(u) * double(count);
	const auto idx0 = int(std::floor(scaled)) % count;
	const auto idx1 = (idx0 + 1) % count;
	const auto frac = scaled - std::floor(scaled);
	return BlendRgb(colors[size_t(idx0)], colors[size_t(idx1)], frac);
}

[[nodiscard]] QString CollapseSingleLine(QString text) {
	text.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
	text.replace(u'\r', u' ');
	text.replace(u'\n', u' ');
	text.replace(u'\t', u' ');
	return text.trimmed();
}

[[nodiscard]] QString PrepareMultilineText(QString text) {
	text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	text.replace(u'\r', u'\n');
	text.replace(u'\t', QStringLiteral("    "));
	text.replace(u'\n', QChar(QChar::LineSeparator));
	return text;
}

[[nodiscard]] QString FirstGrapheme(const QString &word) {
	if (word.isEmpty()) {
		return {};
	}
	QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, word);
	const auto next = finder.toNextBoundary();
	return (next > 0) ? word.left(next) : word.left(1);
}

[[nodiscard]] QString ExtractInitials(const QString &authorName) {
	const auto clean = CollapseSingleLine(authorName);
	if (clean.isEmpty()) {
		return QStringLiteral("Q");
	}
	const auto parts = clean.split(u' ', Qt::SkipEmptyParts);
	auto out = QString();
	for (const auto &part : parts) {
		const auto g = FirstGrapheme(part);
		if (!g.isEmpty()) {
			out += g.toUpper();
		}
		if (out.size() >= 2) {
			break;
		}
	}
	return out.isEmpty() ? QStringLiteral("Q") : out;
}

[[nodiscard]] double MeasureImageLuminance(const QImage &image) {
	if (image.isNull()) {
		return 0.0;
	}
	const auto tiny = image.scaled(
		16,
		16,
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
	if (tiny.isNull()) {
		return 0.0;
	}
	double totalLum = 0.0;
	double totalWeight = 0.0;
	for (int y = 0; y < tiny.height(); ++y) {
		const auto *row = reinterpret_cast<const QRgb*>(tiny.constScanLine(y));
		for (int x = 0; x < tiny.width(); ++x) {
			const auto alpha = qAlpha(row[x]) / 255.0;
			if (alpha <= 0.05) {
				continue;
			}
			const auto lum = 0.2126 * qRed(row[x])
				+ 0.7152 * qGreen(row[x])
				+ 0.0722 * qBlue(row[x]);
			totalLum += lum * alpha;
			totalWeight += alpha;
		}
	}
	return (totalWeight > 0.01) ? (totalLum / totalWeight) : 0.0;
}

[[nodiscard]] int ClampEvenSize(int value, int minVal = 2, int maxVal = kMaxCanvasSide) {
	const auto clamped = std::clamp(value, minVal, maxVal);
	return (clamped % 2 == 0) ? clamped : std::max(minVal, clamped - 1);
}

[[nodiscard]] int RoundUpEvenCapped(int value) {
	const auto rounded = (value + 1) & ~1;
	return ClampEvenSize(rounded, 2, kMaxCanvasSide);
}

[[nodiscard]] QImage PrepareCenteredAvatar(const QImage &avatar, int side) {
	if (avatar.isNull()) {
		return {};
	}
	const auto scaled = avatar.scaled(
		side,
		side,
		Qt::KeepAspectRatioByExpanding,
		Qt::SmoothTransformation);
	const auto cropX = std::max(0, (scaled.width() - side) / 2);
	const auto cropY = std::max(0, (scaled.height() - side) / 2);
	return scaled.copy(cropX, cropY, side, side);
}

[[nodiscard]] QImage PrepareCenteredBubbleBg(
		const QImage &bgImage,
		QSize targetSize) {
	if (bgImage.isNull() || targetSize.isEmpty()) {
		return {};
	}
	const auto scaled = bgImage.scaled(
		targetSize,
		Qt::KeepAspectRatioByExpanding,
		Qt::SmoothTransformation);
	const auto cropX = std::max(0, (scaled.width() - targetSize.width()) / 2);
	const auto cropY = std::max(0, (scaled.height() - targetSize.height()) / 2);
	return scaled.copy(
		cropX,
		cropY,
		targetSize.width(),
		targetSize.height());
}

void BoxBlurHorizontal(
		const QImage &src,
		QImage &dst,
		int radius) {
	const int w = src.width();
	const int h = src.height();
	const int diameter = 2 * radius + 1;
	for (int y = 0; y < h; ++y) {
		const auto *srcRow = reinterpret_cast<const QRgb*>(src.constScanLine(y));
		auto *dstRow = reinterpret_cast<QRgb*>(dst.scanLine(y));
		int sumA = 0;
		int sumR = 0;
		int sumG = 0;
		int sumB = 0;
		for (int k = -radius; k <= radius; ++k) {
			if (k >= 0 && k < w) {
				const auto px = srcRow[k];
				sumA += qAlpha(px);
				sumR += qRed(px);
				sumG += qGreen(px);
				sumB += qBlue(px);
			}
		}
		for (int x = 0; x < w; ++x) {
			dstRow[x] = qRgba(
				std::clamp(sumR / diameter, 0, 255),
				std::clamp(sumG / diameter, 0, 255),
				std::clamp(sumB / diameter, 0, 255),
				std::clamp(sumA / diameter, 0, 255));
			const int outIdx = x - radius;
			const int inIdx = x + radius + 1;
			if (outIdx >= 0 && outIdx < w) {
				const auto px = srcRow[outIdx];
				sumA -= qAlpha(px);
				sumR -= qRed(px);
				sumG -= qGreen(px);
				sumB -= qBlue(px);
			}
			if (inIdx >= 0 && inIdx < w) {
				const auto px = srcRow[inIdx];
				sumA += qAlpha(px);
				sumR += qRed(px);
				sumG += qGreen(px);
				sumB += qBlue(px);
			}
		}
	}
}

void BoxBlurVertical(
		const QImage &src,
		QImage &dst,
		int radius) {
	const int w = src.width();
	const int h = src.height();
	const int diameter = 2 * radius + 1;
	const int stride = src.bytesPerLine() / int(sizeof(QRgb));
	const int dstStride = dst.bytesPerLine() / int(sizeof(QRgb));
	const auto *srcBits = reinterpret_cast<const QRgb*>(src.constBits());
	auto *dstBits = reinterpret_cast<QRgb*>(dst.bits());

	for (int x = 0; x < w; ++x) {
		int sumA = 0;
		int sumR = 0;
		int sumG = 0;
		int sumB = 0;
		for (int k = -radius; k <= radius; ++k) {
			if (k >= 0 && k < h) {
				const auto px = srcBits[k * stride + x];
				sumA += qAlpha(px);
				sumR += qRed(px);
				sumG += qGreen(px);
				sumB += qBlue(px);
			}
		}
		for (int y = 0; y < h; ++y) {
			dstBits[y * dstStride + x] = qRgba(
				std::clamp(sumR / diameter, 0, 255),
				std::clamp(sumG / diameter, 0, 255),
				std::clamp(sumB / diameter, 0, 255),
				std::clamp(sumA / diameter, 0, 255));
			const int outIdx = y - radius;
			const int inIdx = y + radius + 1;
			if (outIdx >= 0 && outIdx < h) {
				const auto px = srcBits[outIdx * stride + x];
				sumA -= qAlpha(px);
				sumR -= qRed(px);
				sumG -= qGreen(px);
				sumB -= qBlue(px);
			}
			if (inIdx >= 0 && inIdx < h) {
				const auto px = srcBits[inIdx * stride + x];
				sumA += qAlpha(px);
				sumR += qRed(px);
				sumG += qGreen(px);
				sumB += qBlue(px);
			}
		}
	}
}

[[nodiscard]] QImage BuildTextGlowStrip(
		const QString &text,
		const QFont &font,
		double textWidth,
		const QColor &glowColor,
		int radius,
		int passes,
		int pad) {
	const auto fm = QFontMetricsF(font);
	const int w = std::max(1, int(std::ceil(textWidth))) + 2 * pad;
	const int h = std::max(1, int(std::ceil(fm.height()))) + 2 * pad;
	auto strip = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
	strip.fill(Qt::transparent);
	{
		auto p = QPainter(&strip);
		p.setRenderHint(QPainter::TextAntialiasing);
		p.setFont(font);
		auto opaqueGlow = glowColor;
		opaqueGlow.setAlpha(255);
		p.setPen(opaqueGlow);
		p.drawText(QPointF(pad, pad + fm.ascent()), text);
	}
	auto tmp = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
	for (int pass = 0; pass < passes; ++pass) {
		tmp.fill(Qt::transparent);
		BoxBlurHorizontal(strip, tmp, radius);
		strip.fill(Qt::transparent);
		BoxBlurVertical(tmp, strip, radius);
	}
	return strip;
}

struct PreparedEntry {
	QString authorText;
	QString initials;
	QImage avatarImage;
	QColor fallbackColor;
	double authorWidth = 0.0;
	double authorHeight = 0.0;
	bool showPrideBadge = false;

	QString replyAuthor;
	QString replyText;
	double replyHeight = 0.0;

	std::unique_ptr<QTextLayout> bodyLayout;
	double bodyHeight = 0.0;

	QRectF avatarRect;
	QRectF bubbleRect;
	QImage bubbleBgScaled;
};

struct PreparedQuote {
	QuoteStyle style;
	NickEffect nameEffect;
	bool hasBgImage = false;
	bool bgIsBright = false;
	double bgLuminance = 0.0;
	QFont authorFont;
	QFont replyAuthorFont;
	QFont replyTextFont;
	QFont bodyFont;
	QFont initialsFont;
	std::vector<PreparedEntry> entries;
	QSize logicalSize;
	QSize canvasSize;
	double scale = 1.0;
};

[[nodiscard]] PreparedQuote PrepareQuote(const QuoteSpec &spec) {
	PreparedQuote out;
	out.style = ResolveStyle(spec.styleId);
	out.nameEffect = spec.nameEffect;

	auto rawBg = QImage();
	if (!spec.oneOffBackground.isNull()) {
		rawBg = spec.oneOffBackground;
	} else if (!out.style.customPngPath.isEmpty()) {
		rawBg = LoadStyleBackground(out.style);
	}
	out.hasBgImage = !rawBg.isNull();
	if (out.hasBgImage) {
		out.bgLuminance = MeasureImageLuminance(rawBg);
		out.bgIsBright = (out.bgLuminance >= 145.0);
	} else {
		out.bgLuminance = 0.2126 * out.style.bgColor.red()
			+ 0.7152 * out.style.bgColor.green()
			+ 0.0722 * out.style.bgColor.blue();
		out.bgIsBright = (out.bgLuminance >= 150.0);
	}

	out.authorFont = QFont();
	out.authorFont.setStyleHint(QFont::SansSerif);
	out.authorFont.setPixelSize(15);
	out.authorFont.setWeight(QFont::DemiBold);

	out.replyAuthorFont = QFont();
	out.replyAuthorFont.setStyleHint(QFont::SansSerif);
	out.replyAuthorFont.setPixelSize(13);
	out.replyAuthorFont.setWeight(QFont::DemiBold);

	out.replyTextFont = QFont();
	out.replyTextFont.setStyleHint(QFont::SansSerif);
	out.replyTextFont.setPixelSize(13);
	out.replyTextFont.setWeight(QFont::Normal);

	out.bodyFont = QFont();
	out.bodyFont.setStyleHint(QFont::SansSerif);
	out.bodyFont.setPixelSize(16);
	out.bodyFont.setWeight(QFont::Normal);

	out.initialsFont = QFont();
	out.initialsFont.setStyleHint(QFont::SansSerif);
	out.initialsFont.setPixelSize(22);
	out.initialsFont.setWeight(QFont::Bold);

	const auto authorFm = QFontMetricsF(out.authorFont);
	const auto replyAuthorFm = QFontMetricsF(out.replyAuthorFont);
	const auto replyTextFm = QFontMetricsF(out.replyTextFont);

	std::vector<QuoteEntry> sourceEntries = spec.entries;
	if (sourceEntries.empty()) {
		sourceEntries.push_back(QuoteEntry{
			.authorName = QStringLiteral("Xenongram"),
			.text = QStringLiteral(" "),
			.fallbackColor = QColor(200, 30, 58),
		});
	}

	const bool isGayTheme = (out.style.id == QStringLiteral("gay"));
	double maxUsedBubbleWidth = kMinBubbleWidth;
	double cursorY = kOuterPad;

	out.entries.reserve(sourceEntries.size());
	for (const auto &src : sourceEntries) {
		PreparedEntry entry;
		entry.fallbackColor = src.fallbackColor.isValid()
			? src.fallbackColor
			: QColor(200, 30, 58);
		entry.avatarImage = PrepareCenteredAvatar(
			src.avatar,
			int(kAvatarSize));

		const auto cleanAuthor = CollapseSingleLine(src.authorName);
		entry.initials = ExtractInitials(cleanAuthor);
		entry.showPrideBadge = isGayTheme && !cleanAuthor.isEmpty();

		double contentWidth = 0.0;
		double innerHeight = kBubblePadTop + kBubblePadBottom;

		if (!cleanAuthor.isEmpty()) {
			const auto badgeReserve = entry.showPrideBadge
				? (kPrideBadgeGap + kPrideBadgeWidth)
				: 0.0;
			const auto maxAuthorW = std::max(40.0, kMaxTextWidth - badgeReserve);
			entry.authorText = authorFm.elidedText(
				cleanAuthor,
				Qt::ElideRight,
				maxAuthorW);
			entry.authorWidth = authorFm.horizontalAdvance(entry.authorText);
			entry.authorHeight = authorFm.height();
			contentWidth = std::max(
				contentWidth,
				entry.authorWidth + badgeReserve);
			innerHeight += entry.authorHeight;
		}

		const auto cleanReplyAuthor = CollapseSingleLine(src.replyAuthor);
		const auto cleanReplyText = CollapseSingleLine(src.replyText);
		if (!cleanReplyAuthor.isEmpty() || !cleanReplyText.isEmpty()) {
			const auto maxReplyTextW = std::max(
				40.0,
				kMaxTextWidth - 2.0 * kReplyPadX - kReplyBarWidth - kReplyBarGap);
			double replyContentW = 0.0;
			double replyContentH = 0.0;
			if (!cleanReplyAuthor.isEmpty()) {
				entry.replyAuthor = replyAuthorFm.elidedText(
					cleanReplyAuthor,
					Qt::ElideRight,
					maxReplyTextW);
				replyContentW = std::max(
					replyContentW,
					replyAuthorFm.horizontalAdvance(entry.replyAuthor));
				replyContentH += replyAuthorFm.height();
			}
			if (!cleanReplyText.isEmpty()) {
				entry.replyText = replyTextFm.elidedText(
					cleanReplyText,
					Qt::ElideRight,
					maxReplyTextW);
				replyContentW = std::max(
					replyContentW,
					replyTextFm.horizontalAdvance(entry.replyText));
				if (!entry.replyAuthor.isEmpty()) {
					replyContentH += 2.0;
				}
				replyContentH += replyTextFm.height();
			}
			entry.replyHeight = replyContentH + 2.0 * kReplyPadY;
			const auto fullReplyW = replyContentW
				+ 2.0 * kReplyPadX
				+ kReplyBarWidth
				+ kReplyBarGap;
			contentWidth = std::max(contentWidth, fullReplyW);
			if (!entry.authorText.isEmpty()) {
				innerHeight += kAuthorGap;
			}
			innerHeight += entry.replyHeight;
		}

		const auto bodyPrepared = PrepareMultilineText(src.text);
		if (!bodyPrepared.isEmpty()) {
			entry.bodyLayout = std::make_unique<QTextLayout>(
				bodyPrepared,
				out.bodyFont);
			QTextOption opt;
			opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
			entry.bodyLayout->setTextOption(opt);
			entry.bodyLayout->beginLayout();
			double y = 0.0;
			double bodyW = 0.0;
			while (true) {
				auto line = entry.bodyLayout->createLine();
				if (!line.isValid()) {
					break;
				}
				line.setLineWidth(kMaxTextWidth);
				line.setPosition(QPointF(0.0, y));
				y += line.height() + kBodyLineSpacing;
				bodyW = std::max(bodyW, line.naturalTextWidth());
			}
			entry.bodyLayout->endLayout();
			entry.bodyHeight = std::max(0.0, y - kBodyLineSpacing);
			contentWidth = std::max(contentWidth, bodyW);

			if (entry.replyHeight > 0.0) {
				innerHeight += kReplyGap;
			} else if (!entry.authorText.isEmpty()) {
				innerHeight += kAuthorGap;
			}
			innerHeight += entry.bodyHeight;
		}

		const auto bubbleW = std::clamp(
			std::ceil(contentWidth) + 2.0 * kBubblePadX,
			kMinBubbleWidth,
			kMaxBubbleWidth);
		const auto bubbleH = std::max(kAvatarSize, std::ceil(innerHeight));
		maxUsedBubbleWidth = std::max(maxUsedBubbleWidth, bubbleW);

		const auto avatarX = kOuterPad;
		const auto bubbleX = kOuterPad + kAvatarSize + kAvatarGap;
		entry.avatarRect = QRectF(avatarX, cursorY, kAvatarSize, kAvatarSize);
		entry.bubbleRect = QRectF(bubbleX, cursorY, bubbleW, bubbleH);

		if (out.hasBgImage) {
			entry.bubbleBgScaled = PrepareCenteredBubbleBg(
				rawBg,
				entry.bubbleRect.size().toSize());
		}

		cursorY += bubbleH + kEntryGap;
		out.entries.push_back(std::move(entry));
	}

	const auto totalLogicalW = int(std::ceil(
		2.0 * kOuterPad + kAvatarSize + kAvatarGap + maxUsedBubbleWidth));
	const auto totalLogicalH = int(std::ceil(
		cursorY - kEntryGap + kOuterPad));

	out.logicalSize = QSize(
		std::max(2, totalLogicalW),
		std::max(2, totalLogicalH));

	if (out.logicalSize.height() > kMaxCanvasSide) {
		out.scale = double(kMaxCanvasSide) / double(out.logicalSize.height());
		const auto scaledW = int(std::lround(out.logicalSize.width() * out.scale));
		out.canvasSize = QSize(
			RoundUpEvenCapped(scaledW),
			kMaxCanvasSide);
	} else {
		out.scale = 1.0;
		out.canvasSize = QSize(
			RoundUpEvenCapped(out.logicalSize.width()),
			RoundUpEvenCapped(out.logicalSize.height()));
	}
	return out;
}

void DrawPrideBadge(QPainter &p, const QRectF &rect) {
	p.save();
	QPainterPath clip;
	clip.addRoundedRect(rect, 3.0, 3.0);
	p.setClipPath(clip);
	const auto stripeH = rect.height() / double(kPrideColors.size());
	for (size_t i = 0; i < kPrideColors.size(); ++i) {
		const auto y = rect.top() + double(i) * stripeH;
		p.fillRect(
			QRectF(rect.left(), y, rect.width(), stripeH + 0.5),
			kPrideColors[i]);
	}
	p.setClipping(false);
	p.setPen(QPen(QColor(255, 255, 255, 170), 0.9));
	p.setBrush(Qt::NoBrush);
	p.drawRoundedRect(rect, 3.0, 3.0);
	p.restore();
}

void DrawSlidingMultiGradientText(
		QPainter &p,
		const QString &text,
		const QFont &font,
		const QPointF &pos,
		double textWidth,
		const std::vector<QColor> &colors,
		double phase,
		bool darkShadow) {
	if (colors.empty()) {
		return;
	}
	if (colors.size() == 1) {
		if (darkShadow) {
			p.setPen(QColor(0, 0, 0, 175));
			p.drawText(pos + QPointF(0.0, 1.2), text);
		}
		p.setPen(colors.front());
		p.drawText(pos, text);
		return;
	}

	const auto period = std::max(textWidth, 80.0);
	const auto x0 = pos.x() - period + WrapUnit(phase) * period;
	const auto x1 = x0 + 2.0 * period;
	QLinearGradient gradient(x0, pos.y(), x1, pos.y());
	const int n = int(colors.size());
	for (int i = 0; i < n; ++i) {
		gradient.setColorAt(double(i) / double(2 * n), colors[size_t(i)]);
		gradient.setColorAt(0.5 + double(i) / double(2 * n), colors[size_t(i)]);
	}
	gradient.setColorAt(0.5, colors.front());
	gradient.setColorAt(1.0, colors.front());

	p.setFont(font);
	if (darkShadow) {
		p.setPen(QColor(0, 0, 0, 175));
		p.drawText(pos + QPointF(0.0, 1.2), text);
	}
	p.setPen(QPen(QBrush(gradient), 1.0));
	p.drawText(pos, text);
}

void DrawWaveText(
		QPainter &p,
		const QString &text,
		const QFont &font,
		const QPointF &pos,
		double textWidth,
		const std::vector<QColor> &colors,
		double phase,
		bool darkShadow) {
	if (text.isEmpty() || colors.empty()) {
		return;
	}
	if (text.isRightToLeft() || colors.size() == 1) {
		DrawSlidingMultiGradientText(
			p,
			text,
			font,
			pos,
			textWidth,
			colors,
			phase,
			darkShadow);
		return;
	}

	struct GraphemeSpan {
		int start = 0;
		int len = 0;
	};
	std::vector<GraphemeSpan> spans;
	spans.reserve(size_t(text.size()));
	QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
	int prev = 0;
	while (true) {
		const int next = finder.toNextBoundary();
		if (next < 0) {
			break;
		}
		if (next > prev) {
			spans.push_back({ prev, next - prev });
		}
		prev = next;
	}
	if (spans.empty()) {
		spans.push_back({ 0, int(text.size()) });
	}

	const auto fm = QFontMetricsF(font);
	const auto denom = std::max(4.0, double(spans.size()));
	p.setFont(font);
	for (size_t i = 0; i < spans.size(); ++i) {
		const auto &span = spans[i];
		const auto ch = text.mid(span.start, span.len);
		const auto xOff = fm.horizontalAdvance(text.left(span.start));
		const auto charPos = QPointF(pos.x() + xOff, pos.y());
		const auto color = SamplePaletteLoop(
			colors,
			double(i) / denom - phase);
		if (darkShadow) {
			p.setPen(QColor(0, 0, 0, 185));
			p.drawText(charPos + QPointF(0.0, 1.2), ch);
		}
		p.setPen(color);
		p.drawText(charPos, ch);
	}
}

void DrawGlowAuthor(
		QPainter &p,
		const QString &text,
		const QFont &font,
		const QPointF &topLeft,
		double textWidth,
		const QColor &glowColor,
		const QColor &coreColor,
		double intensity,
		double opacity,
		int blurRadius,
		int blurPasses,
		bool drawShimmer,
		const QColor &shimmerHighlight,
		double phase) {
	const auto fm = QFontMetricsF(font);
	const int pad = 16;
	const auto strip = BuildTextGlowStrip(
		text,
		font,
		textWidth,
		glowColor,
		std::clamp(blurRadius, 2, 6),
		blurPasses,
		pad);
	p.save();
	p.setOpacity(std::clamp(opacity, 0.1, 1.0));
	p.drawImage(topLeft - QPointF(pad, pad), strip);
	if (intensity > 1.15) {
		p.setOpacity(std::clamp((intensity - 1.0) * 0.45, 0.0, 0.65));
		p.drawImage(topLeft - QPointF(pad, pad), strip);
	}
	p.restore();

	const auto baseline = QPointF(topLeft.x(), topLeft.y() + fm.ascent());
	p.setFont(font);
	if (drawShimmer) {
		const auto band = std::max(textWidth, 90.0);
		const auto shift = WrapUnit(phase) * (band * 1.8) - band * 0.4;
		QLinearGradient shimmer(
			topLeft.x() + shift - band * 0.35,
			baseline.y(),
			topLeft.x() + shift + band * 0.35,
			baseline.y());
		shimmer.setColorAt(0.0, coreColor);
		shimmer.setColorAt(0.5, shimmerHighlight);
		shimmer.setColorAt(1.0, coreColor);
		p.setPen(QPen(QBrush(shimmer), 1.0));
		p.drawText(baseline, text);
	} else {
		p.setPen(coreColor);
		p.drawText(baseline, text);
	}
}

void DrawAuthorName(
		QPainter &p,
		const PreparedQuote &quote,
		const PreparedEntry &entry,
		const QPointF &topLeft,
		double phase) {
	const auto fm = QFontMetricsF(quote.authorFont);
	const auto baseline = QPointF(topLeft.x(), topLeft.y() + fm.ascent());
	const auto &effect = quote.nameEffect;
	const auto &style = quote.style;
	const bool needsShadow = quote.hasBgImage
		|| (style.id == QStringLiteral("gay"));
	const bool darkBubble = !quote.bgIsBright
		|| (style.id == QStringLiteral("gay"));

	p.setFont(quote.authorFont);
	switch (effect.mode) {
	case NickEffectMode::Solid: {
		const auto c = effect.solidColor.isValid()
			? effect.solidColor
			: style.nameColor;
		if (needsShadow) {
			p.setPen(darkBubble ? QColor(0, 0, 0, 180) : QColor(255, 255, 255, 160));
			p.drawText(baseline + QPointF(0.0, 1.2), entry.authorText);
		}
		p.setPen(c);
		p.drawText(baseline, entry.authorText);
		break;
	}
	case NickEffectMode::RgbGlow: {
		const auto intensity = std::clamp(effect.glowIntensity, 0.2, 2.0);
		auto glow = QColor();
		auto effIntensity = intensity;
		if (effect.rgbCycle) {
			glow = QColor::fromHsvF(float(WrapUnit(phase)), 0.92f, 1.0f);
		} else {
			glow = effect.glowColor.isValid()
				? effect.glowColor
				: QColor(255, 36, 76);
			const auto pulse = 0.55 + 0.45 * std::sin(kTwoPi * phase);
			effIntensity = std::clamp(intensity * pulse, 0.15, 2.0);
		}
		const auto core = darkBubble
			? BlendRgb(glow, QColor(255, 255, 255), 0.55)
			: BlendRgb(glow, QColor(20, 22, 28), 0.15);
		const int radius = std::clamp(int(std::lround(2.4 * intensity)), 2, 6);
		DrawGlowAuthor(
			p,
			entry.authorText,
			quote.authorFont,
			topLeft,
			entry.authorWidth,
			glow,
			core,
			effIntensity,
			0.45 * effIntensity + 0.18,
			radius,
			2,
			false,
			core,
			phase);
		break;
	}
	case NickEffectMode::Multicolor: {
		const auto &colors = effect.multiColors;
		if (colors.empty()) {
			p.setPen(style.nameColor);
			p.drawText(baseline, entry.authorText);
			break;
		}
		switch (effect.multiPattern) {
		case MultiPattern::Wave:
			DrawWaveText(
				p,
				entry.authorText,
				quote.authorFont,
				baseline,
				entry.authorWidth,
				colors,
				phase,
				needsShadow && darkBubble);
			break;
		case MultiPattern::Gradient:
			DrawSlidingMultiGradientText(
				p,
				entry.authorText,
				quote.authorFont,
				baseline,
				entry.authorWidth,
				colors,
				phase,
				needsShadow && darkBubble);
			break;
		case MultiPattern::Pulse: {
			const auto c = SamplePaletteLoop(colors, phase);
			if (needsShadow && darkBubble) {
				p.setPen(QColor(0, 0, 0, 175));
				p.drawText(baseline + QPointF(0.0, 1.2), entry.authorText);
			}
			p.setPen(c);
			p.drawText(baseline, entry.authorText);
			break;
		}
		}
		break;
	}
	case NickEffectMode::Theme:
	default: {
		if (style.id == QStringLiteral("gay")) {
			static const auto kBrightRainbow = std::vector<QColor>{
				QColor(0xFF, 0x6B, 0x6B),
				QColor(0xFF, 0xB8, 0x4D),
				QColor(0xFF, 0xF0, 0x66),
				QColor(0x6B, 0xEB, 0x8F),
				QColor(0x6B, 0xC5, 0xFF),
				QColor(0xD4, 0x85, 0xFF),
			};
			DrawWaveText(
				p,
				entry.authorText,
				quote.authorFont,
				baseline,
				entry.authorWidth,
				kBrightRainbow,
				phase,
				true);
		} else if (style.id == QStringLiteral("neon")) {
			DrawGlowAuthor(
				p,
				entry.authorText,
				quote.authorFont,
				topLeft,
				entry.authorWidth,
				QColor(0x00, 0xEB, 0xFF),
				QColor(0x74, 0xF4, 0xFF),
				1.0,
				0.55 + 0.2 * std::sin(kTwoPi * phase),
				3,
				2,
				true,
				QColor(0xEC, 0xFF, 0xFF),
				phase);
		} else if (style.id == QStringLiteral("fire")) {
			DrawGlowAuthor(
				p,
				entry.authorText,
				quote.authorFont,
				topLeft,
				entry.authorWidth,
				QColor(0xFF, 0x54, 0x12),
				QColor(0xFF, 0x8C, 0x3B),
				1.05,
				0.55 + 0.2 * std::sin(kTwoPi * phase),
				3,
				2,
				true,
				QColor(0xFF, 0xE6, 0x99),
				phase);
		} else if (style.id == QStringLiteral("gold")) {
			DrawGlowAuthor(
				p,
				entry.authorText,
				quote.authorFont,
				topLeft,
				entry.authorWidth,
				QColor(0xD9, 0x9B, 0x1E),
				QColor(0xF5, 0xCA, 0x4E),
				0.95,
				0.5 + 0.18 * std::sin(kTwoPi * phase),
				3,
				2,
				true,
				QColor(0xFF, 0xFA, 0xDF),
				phase);
		} else if (style.id == QStringLiteral("xenon")) {
			DrawGlowAuthor(
				p,
				entry.authorText,
				quote.authorFont,
				topLeft,
				entry.authorWidth,
				QColor(0xC8, 0x1E, 0x3A),
				QColor(0xFF, 0x3B, 0x5C),
				0.85,
				0.62,
				3,
				2,
				false,
				QColor(0xFF, 0x3B, 0x5C),
				0.0);
		} else {
			if (needsShadow) {
				p.setPen(darkBubble
					? QColor(0, 0, 0, 175)
					: QColor(255, 255, 255, 160));
				p.drawText(baseline + QPointF(0.0, 1.2), entry.authorText);
			}
			p.setPen(style.nameColor);
			p.drawText(baseline, entry.authorText);
		}
		break;
	}
	}

	if (entry.showPrideBadge) {
		const auto badgeY = topLeft.y() + (entry.authorHeight - kPrideBadgeHeight) * 0.5;
		const auto badgeRect = QRectF(
			topLeft.x() + entry.authorWidth + kPrideBadgeGap,
			badgeY,
			kPrideBadgeWidth,
			kPrideBadgeHeight);
		DrawPrideBadge(p, badgeRect);
	}
}

void DrawBubbleBackground(
		QPainter &p,
		const PreparedQuote &quote,
		const PreparedEntry &entry,
		const QPainterPath &bubblePath,
		double phase) {
	const auto &style = quote.style;
	const auto &rect = entry.bubbleRect;
	const bool isGay = (style.id == QStringLiteral("gay"));

	p.save();
	p.setClipPath(bubblePath);
	if (!entry.bubbleBgScaled.isNull()) {
		p.drawImage(rect.topLeft(), entry.bubbleBgScaled);
		const auto isDarkText = (style.textColor.lightness() < 128);
		if (isDarkText) {
			const auto scrimAlpha = (quote.bgLuminance < 95.0) ? 165 : 120;
			p.fillRect(rect, QColor(248, 250, 253, scrimAlpha));
		} else {
			const auto scrimAlpha = (quote.bgLuminance > 170.0) ? 115 : 85;
			p.fillRect(rect, QColor(8, 8, 12, scrimAlpha));
		}
	} else if (isGay) {
		const auto shift = std::sin(kTwoPi * phase) * 0.14;
		QLinearGradient bg(
			rect.left(),
			rect.top() + rect.height() * shift,
			rect.right(),
			rect.bottom() - rect.height() * shift);
		for (size_t i = 0; i < kPrideColors.size(); ++i) {
			bg.setColorAt(
				double(i) / double(kPrideColors.size() - 1),
				kPrideColors[i]);
		}
		p.fillRect(rect, bg);
		p.fillRect(rect, QColor(10, 8, 16, 92));
	} else if (style.bgColor == style.bgColorEnd) {
		p.fillRect(rect, style.bgColor);
	} else {
		QLinearGradient bg(rect.topLeft(), rect.bottomRight());
		bg.setColorAt(0.0, style.bgColor);
		bg.setColorAt(1.0, style.bgColorEnd);
		p.fillRect(rect, bg);
	}

	if (entry.bubbleBgScaled.isNull()) {
		if (style.id == QStringLiteral("xenon")) {
			QRadialGradient edge(
				QPointF(rect.left() + rect.width() * 0.18, rect.top()),
				rect.width() * 0.75);
			edge.setColorAt(0.0, QColor(0xC8, 0x1E, 0x3A, 38));
			edge.setColorAt(1.0, QColor(0xC8, 0x1E, 0x3A, 0));
			p.fillRect(rect, edge);
		} else if (style.animatedTheme && !isGay) {
			const auto angle = kTwoPi * phase;
			const auto pulse = 0.5 + 0.5 * std::sin(angle);
			const auto sweepCenter = QPointF(
				rect.center().x() + rect.width() * 0.32 * std::cos(angle),
				rect.center().y() + rect.height() * 0.25 * std::sin(angle));
			QRadialGradient glow(
				sweepCenter,
				std::max(rect.width(), rect.height()) * 0.65);
			auto c = style.borderColor;
			c.setAlpha(int(std::lround(18 + 20 * pulse)));
			glow.setColorAt(0.0, c);
			c.setAlpha(0);
			glow.setColorAt(1.0, c);
			p.fillRect(rect, glow);
		}
	}
	p.restore();

	// Outer border glow + crisp 1.5px border
	if (style.id == QStringLiteral("xenon")) {
		p.save();
		p.setPen(QPen(QColor(0xC8, 0x1E, 0x3A, 55), 4.5));
		p.setBrush(Qt::NoBrush);
		p.drawPath(bubblePath);
		p.restore();
	} else if (style.animatedTheme && !isGay) {
		const auto pulse = 0.5 + 0.5 * std::sin(kTwoPi * phase);
		auto glowPenColor = style.borderColor;
		glowPenColor.setAlpha(int(std::lround(45 + 55 * pulse)));
		p.save();
		p.setPen(QPen(glowPenColor, 4.5));
		p.setBrush(Qt::NoBrush);
		p.drawPath(bubblePath);
		p.restore();
	}

	p.save();
	if (isGay) {
		QLinearGradient borderGrad(rect.topLeft(), rect.bottomRight());
		borderGrad.setColorAt(0.0, QColor(255, 255, 255, 210));
		borderGrad.setColorAt(0.5, QColor(255, 235, 160, 215));
		borderGrad.setColorAt(1.0, QColor(255, 255, 255, 210));
		p.setPen(QPen(QBrush(borderGrad), kBorderWidth));
	} else if (style.animatedTheme) {
		const auto pulse = 0.5 + 0.5 * std::sin(kTwoPi * phase);
		const auto borderC = BlendRgb(
			style.borderColor,
			QColor(255, 255, 255),
			0.22 * pulse);
		p.setPen(QPen(borderC, kBorderWidth));
	} else {
		p.setPen(QPen(style.borderColor, kBorderWidth));
	}
	p.setBrush(Qt::NoBrush);
	p.drawPath(bubblePath);
	p.restore();
}

void DrawAvatar(
		QPainter &p,
		const PreparedQuote &quote,
		const PreparedEntry &entry) {
	const auto &rect = entry.avatarRect;
	p.save();
	QPainterPath clip;
	clip.addEllipse(rect);
	p.setClipPath(clip);
	if (!entry.avatarImage.isNull()) {
		p.drawImage(rect.topLeft(), entry.avatarImage);
	} else {
		QLinearGradient grad(rect.topLeft(), rect.bottomRight());
		grad.setColorAt(0.0, entry.fallbackColor.lighter(132));
		grad.setColorAt(1.0, entry.fallbackColor.darker(128));
		p.fillRect(rect, grad);

		p.setFont(quote.initialsFont);
		p.setPen(QColor(0, 0, 0, 75));
		p.drawText(
			rect.translated(0.0, 1.2),
			Qt::AlignCenter,
			entry.initials);
		p.setPen(QColor(255, 255, 255));
		p.drawText(rect, Qt::AlignCenter, entry.initials);
	}
	p.setClipping(false);
	auto rim = quote.style.borderColor;
	rim.setAlpha(110);
	p.setPen(QPen(rim, 1.0));
	p.setBrush(Qt::NoBrush);
	p.drawEllipse(rect);
	p.restore();
}

void RenderFrameTo(
		const PreparedQuote &quote,
		double phase,
		QImage &canvas) {
	if (canvas.size() != quote.canvasSize
		|| canvas.format() != QImage::Format_ARGB32_Premultiplied) {
		canvas = QImage(
			quote.canvasSize,
			QImage::Format_ARGB32_Premultiplied);
	}
	canvas.fill(Qt::transparent);

	auto p = QPainter(&canvas);
	p.setRenderHints(
		QPainter::Antialiasing
			| QPainter::TextAntialiasing
			| QPainter::SmoothPixmapTransform);

	if (quote.scale != 1.0) {
		p.scale(
			double(quote.canvasSize.width()) / double(quote.logicalSize.width()),
			double(quote.canvasSize.height()) / double(quote.logicalSize.height()));
	}

	const auto &style = quote.style;
	const bool isGay = (style.id == QStringLiteral("gay"));
	const bool needsBodyShadow = quote.hasBgImage || isGay;
	const bool darkBodyShadow = !quote.bgIsBright || isGay;

	for (const auto &entry : quote.entries) {
		DrawAvatar(p, quote, entry);

		QPainterPath bubblePath;
		bubblePath.addRoundedRect(entry.bubbleRect, kBubbleRadius, kBubbleRadius);
		DrawBubbleBackground(p, quote, entry, bubblePath, phase);

		const auto textX = entry.bubbleRect.left() + kBubblePadX;
		const auto contentMaxW = entry.bubbleRect.width() - 2.0 * kBubblePadX;
		double y = entry.bubbleRect.top() + kBubblePadTop;

		if (!entry.authorText.isEmpty()) {
			DrawAuthorName(p, quote, entry, QPointF(textX, y), phase);
			y += entry.authorHeight;
		}

		if (entry.replyHeight > 0.0) {
			if (!entry.authorText.isEmpty()) {
				y += kAuthorGap;
			}
			const auto replyRect = QRectF(
				textX,
				y,
				contentMaxW,
				entry.replyHeight);
			const auto replyBg = (quote.hasBgImage || isGay)
				? (darkBodyShadow
					? QColor(0, 0, 0, 95)
					: QColor(255, 255, 255, 145))
				: style.replyBg;
			p.save();
			p.setPen(Qt::NoPen);
			p.setBrush(replyBg);
			p.drawRoundedRect(replyRect, 7.0, 7.0);

			const auto accentRect = QRectF(
				replyRect.left() + 5.0,
				replyRect.top() + 5.0,
				kReplyBarWidth,
				std::max(4.0, replyRect.height() - 10.0));
			p.setBrush(style.replyAccent);
			p.drawRoundedRect(accentRect, 1.5, 1.5);

			const auto rx = accentRect.right() + kReplyBarGap;
			double ry = replyRect.top() + kReplyPadY;
			if (!entry.replyAuthor.isEmpty()) {
				const auto rFm = QFontMetricsF(quote.replyAuthorFont);
				p.setFont(quote.replyAuthorFont);
				if (needsBodyShadow && darkBodyShadow) {
					p.setPen(QColor(0, 0, 0, 150));
					p.drawText(
						QPointF(rx, ry + rFm.ascent() + 1.0),
						entry.replyAuthor);
				}
				p.setPen(style.replyAccent);
				p.drawText(QPointF(rx, ry + rFm.ascent()), entry.replyAuthor);
				ry += rFm.height() + 2.0;
			}
			if (!entry.replyText.isEmpty()) {
				const auto tFm = QFontMetricsF(quote.replyTextFont);
				p.setFont(quote.replyTextFont);
				auto replyBodyColor = style.textColor;
				replyBodyColor.setAlpha(215);
				if (needsBodyShadow && darkBodyShadow) {
					p.setPen(QColor(0, 0, 0, 150));
					p.drawText(
						QPointF(rx, ry + tFm.ascent() + 1.0),
						entry.replyText);
				}
				p.setPen(replyBodyColor);
				p.drawText(QPointF(rx, ry + tFm.ascent()), entry.replyText);
			}
			p.restore();
			y += entry.replyHeight;
		}

		if (entry.bodyLayout) {
			if (entry.replyHeight > 0.0) {
				y += kReplyGap;
			} else if (!entry.authorText.isEmpty()) {
				y += kAuthorGap;
			}
			const auto bodyPos = QPointF(textX, y);
			if (needsBodyShadow) {
				p.setPen(darkBodyShadow
					? QColor(0, 0, 0, 180)
					: QColor(255, 255, 255, 165));
				entry.bodyLayout->draw(&p, bodyPos + QPointF(0.0, 1.2));
			}
			p.setPen(style.textColor);
			entry.bodyLayout->draw(&p, bodyPos);
		}
	}
}

[[nodiscard]] bool DrainEncoderPackets(
		AVCodecContext *encoder,
		AVStream *stream,
		AVFormatContext *format,
		AVFrame *frame,
		FFmpeg::Packet &packet) {
	const auto sent = FFmpeg::AvErrorWrap(avcodec_send_frame(encoder, frame));
	if (sent) {
		FFmpeg::LogError(QStringLiteral("avcodec_send_frame"), sent);
		return false;
	}
	auto &pkt = packet.fields();
	while (true) {
		const auto received = FFmpeg::AvErrorWrap(
			avcodec_receive_packet(encoder, &pkt));
		if (received.code() == AVERROR(EAGAIN)
			|| received.code() == AVERROR_EOF) {
			return true;
		} else if (received) {
			FFmpeg::LogError(QStringLiteral("avcodec_receive_packet"), received);
			return false;
		}
		pkt.stream_index = stream->index;
		av_packet_rescale_ts(&pkt, encoder->time_base, stream->time_base);
		const auto written = FFmpeg::AvErrorWrap(
			av_interleaved_write_frame(format, &pkt));
		av_packet_unref(&pkt);
		if (written) {
			FFmpeg::LogError(
				QStringLiteral("av_interleaved_write_frame"),
				written);
			return false;
		}
	}
}

[[nodiscard]] QByteArray EncodeVp9WebmPass(
		const PreparedQuote &quote,
		int framesCount,
		double fps,
		int crf) {
	const auto target = quote.canvasSize;
	if (target.isEmpty() || (target.width() % 2) || (target.height() % 2)) {
		return {};
	}

	auto writeWrap = FFmpeg::WriteBytesWrap();
	{
		auto output = FFmpeg::MakeWriteFormatPointer(
			static_cast<void*>(&writeWrap),
			nullptr,
			&FFmpeg::WriteBytesWrap::Write,
			&FFmpeg::WriteBytesWrap::Seek,
			QByteArrayLiteral("webm"));
		if (!output) {
			return {};
		}

		const auto encoderCodec = avcodec_find_encoder_by_name("libvpx-vp9");
		if (!encoderCodec) {
			FFmpeg::LogError(
				QStringLiteral("avcodec_find_encoder_by_name"),
				QStringLiteral("libvpx-vp9"));
			return {};
		}

		const auto stream = avformat_new_stream(output.get(), encoderCodec);
		if (!stream) {
			FFmpeg::LogError(
				QStringLiteral("avformat_new_stream"),
				QStringLiteral("libvpx-vp9"));
			return {};
		}

		auto encoder = FFmpeg::CodecPointer(avcodec_alloc_context3(encoderCodec));
		if (!encoder) {
			FFmpeg::LogError(
				QStringLiteral("avcodec_alloc_context3"),
				QStringLiteral("libvpx-vp9"));
			return {};
		}

		encoder->codec_id = encoderCodec->id;
		encoder->codec_type = AVMEDIA_TYPE_VIDEO;
		encoder->width = target.width();
		encoder->height = target.height();
		encoder->time_base = AVRational{ 1, 1'000'000 };
		encoder->framerate = av_d2q(fps, 1'000'000);
		encoder->pix_fmt = AV_PIX_FMT_YUVA420P;
		encoder->bit_rate = 0;
		encoder->gop_size = std::max(1, int(std::lround(fps)));
		encoder->color_range = AVCOL_RANGE_MPEG;
		encoder->thread_count = std::clamp(QThread::idealThreadCount(), 1, 4);

		if (const auto err = FFmpeg::AvErrorWrap(av_opt_set_int(
				encoder->priv_data,
				"crf",
				crf,
				0))) {
			FFmpeg::LogError(
				QStringLiteral("av_opt_set_int"),
				err,
				QStringLiteral("crf"));
			return {};
		}
		if (const auto err = FFmpeg::AvErrorWrap(av_opt_set_int(
				encoder->priv_data,
				"auto-alt-ref",
				0,
				0))) {
			FFmpeg::LogError(
				QStringLiteral("av_opt_set_int"),
				err,
				QStringLiteral("auto-alt-ref"));
			return {};
		}
		av_opt_set(encoder->priv_data, "deadline", "good", 0);
		av_opt_set_int(encoder->priv_data, "cpu-used", 5, 0);
		av_opt_set_int(encoder->priv_data, "row-mt", 1, 0);

		if (output->oformat->flags & AVFMT_GLOBALHEADER) {
			encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
		}

		auto error = FFmpeg::AvErrorWrap(
			avcodec_open2(encoder.get(), encoderCodec, nullptr));
		if (error) {
			FFmpeg::LogError(QStringLiteral("avcodec_open2"), error);
			return {};
		}

		error = FFmpeg::AvErrorWrap(avcodec_parameters_from_context(
			stream->codecpar,
			encoder.get()));
		if (error) {
			FFmpeg::LogError(
				QStringLiteral("avcodec_parameters_from_context"),
				error);
			return {};
		}
		stream->time_base = encoder->time_base;
		stream->avg_frame_rate = av_d2q(fps, 100'000);

		error = FFmpeg::AvErrorWrap(avformat_write_header(output.get(), nullptr));
		if (error) {
			FFmpeg::LogError(QStringLiteral("avformat_write_header"), error);
			return {};
		}

		auto encodeFrame = FFmpeg::MakeFramePointer();
		if (!encodeFrame) {
			return {};
		}
		encodeFrame->format = AV_PIX_FMT_YUVA420P;
		encodeFrame->width = target.width();
		encodeFrame->height = target.height();
		error = FFmpeg::AvErrorWrap(av_frame_get_buffer(encodeFrame.get(), 0));
		if (error) {
			FFmpeg::LogError(QStringLiteral("av_frame_get_buffer"), error);
			return {};
		}

		auto swscale = FFmpeg::MakeSwscalePointer(
			target,
			AV_PIX_FMT_RGBA,
			target,
			AV_PIX_FMT_YUVA420P,
			nullptr);
		if (!swscale) {
			return {};
		}

		auto packet = FFmpeg::Packet();
		auto canvas = QImage(target, QImage::Format_ARGB32_Premultiplied);
		const auto frameDurationUs = int64_t(std::llround(1'000'000.0 / fps));

		for (int i = 0; i < framesCount; ++i) {
			const auto phase = double(i) / double(framesCount);
			RenderFrameTo(quote, phase, canvas);
			const auto rgba = canvas.convertToFormat(QImage::Format_RGBA8888);
			if (rgba.isNull()) {
				return {};
			}

			error = FFmpeg::AvErrorWrap(av_frame_make_writable(encodeFrame.get()));
			if (error) {
				FFmpeg::LogError(QStringLiteral("av_frame_make_writable"), error);
				return {};
			}

			const uint8_t *srcData[AV_NUM_DATA_POINTERS] = {
				rgba.constBits(),
				nullptr,
			};
			int srcLinesize[AV_NUM_DATA_POINTERS] = {
				int(rgba.bytesPerLine()),
				0,
			};
			sws_scale(
				swscale.get(),
				srcData,
				srcLinesize,
				0,
				target.height(),
				encodeFrame->data,
				encodeFrame->linesize);

			encodeFrame->pts = int64_t(i) * frameDurationUs;
			encodeFrame->duration = frameDurationUs;
			if (!DrainEncoderPackets(
					encoder.get(),
					stream,
					output.get(),
					encodeFrame.get(),
					packet)) {
				return {};
			}
		}

		if (!DrainEncoderPackets(
				encoder.get(),
				stream,
				output.get(),
				nullptr,
				packet)) {
			return {};
		}

		error = FFmpeg::AvErrorWrap(av_write_trailer(output.get()));
		if (error) {
			FFmpeg::LogError(QStringLiteral("av_write_trailer"), error);
			return {};
		}
		if (output->pb) {
			avio_flush(output->pb);
		}
	}
	return std::move(writeWrap.content);
}

[[nodiscard]] QByteArray EncodeWebpBytes(const QImage &frame) {
	if (frame.isNull()) {
		return {};
	}
	const auto unpremul = (frame.format() == QImage::Format_ARGB32)
		? frame
		: frame.convertToFormat(QImage::Format_ARGB32);
	static constexpr auto kQualities = std::array{ 95, 85, 75 };
	auto best = QByteArray();
	for (const int quality : kQualities) {
		auto bytes = QByteArray();
		auto buffer = QBuffer(&bytes);
		if (!buffer.open(QIODevice::WriteOnly)) {
			continue;
		}
		if (!unpremul.save(&buffer, "WEBP", quality) || bytes.isEmpty()) {
			continue;
		}
		best = std::move(bytes);
		if (best.size() <= kMaxWebpBytes) {
			break;
		}
	}
	return best;
}

} // namespace

bool IsQuoteAnimated(const QuoteSpec &spec) {
	const auto style = ResolveStyle(spec.styleId);
	if (style.animatedTheme) {
		return true;
	}
	if (spec.nameEffect.mode == NickEffectMode::RgbGlow) {
		return true;
	}
	if (spec.nameEffect.mode == NickEffectMode::Multicolor
		&& spec.nameEffect.multiColors.size() >= 2) {
		return true;
	}
	return false;
}

RenderedQuote BuildPreviewFrames(const QuoteSpec &spec, int maxFrames) {
	const auto animated = IsQuoteAnimated(spec);
	const auto quote = PrepareQuote(spec);
	const int count = animated ? std::clamp(maxFrames, 1, 120) : 1;

	RenderedQuote result;
	result.size = quote.canvasSize;
	result.animated = animated;
	result.previewFps = kPreviewFps;
	result.durationMs = animated
		? int(std::lround(double(count) * 1000.0 / double(kPreviewFps)))
		: 0;
	result.previewFrames.reserve(size_t(count));

	for (int i = 0; i < count; ++i) {
		const auto phase = animated ? (double(i) / double(count)) : 0.0;
		QImage frame;
		RenderFrameTo(quote, phase, frame);
		result.previewFrames.push_back(std::move(frame));
	}
	return result;
}

RenderedQuote EncodeQuoteSticker(const QuoteSpec &spec) {
	const auto animated = IsQuoteAnimated(spec);
	const auto quote = PrepareQuote(spec);

	if (!animated) {
		QImage frame;
		RenderFrameTo(quote, 0.0, frame);
		auto bytes = EncodeWebpBytes(frame);
		if (bytes.isEmpty()) {
			return {};
		}
		return RenderedQuote{
			.bytes = std::move(bytes),
			.size = quote.canvasSize,
			.animated = false,
			.durationMs = 0,
			.previewFrames = {},
			.previewFps = kPreviewFps,
		};
	}

	static constexpr auto kCrfLadder = std::array{ 32, 42, 52 };
	auto best = QByteArray();
	for (const int crf : kCrfLadder) {
		auto encoded = EncodeVp9WebmPass(
			quote,
			kWebmFrameCount,
			kWebmFps,
			crf);
		if (encoded.isEmpty()) {
			continue;
		}
		if (best.isEmpty() || encoded.size() < best.size()) {
			best = std::move(encoded);
		}
		if (best.size() <= kMaxWebmBytes) {
			break;
		}
	}
	if (best.isEmpty()) {
		return {};
	}

	return RenderedQuote{
		.bytes = std::move(best),
		.size = quote.canvasSize,
		.animated = true,
		.durationMs = kWebmDurationMs,
		.previewFrames = {},
		.previewFps = kPreviewFps,
	};
}

} // namespace Xenongram
