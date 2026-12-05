/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include "xenongram/xenongram_types.h"

class QFont;
class QPainter;
class QPainterPath;
class QPointF;
class QRectF;

namespace Xenongram {

[[nodiscard]] QuoteStyle ResolveQuoteStyle(const QString &styleId);
[[nodiscard]] double MeasureStyleLuminance(
	const QuoteStyle &style,
	const QImage &bgImage = QImage());
[[nodiscard]] bool IsStyleOrEffectAnimated(
	const QString &styleId,
	const NickEffect &nameEffect);
void PaintStyledBubbleBox(
	QPainter &p,
	const QRectF &rect,
	const QPainterPath &bubblePath,
	const QuoteStyle &style,
	const QImage &bgImage,
	double bgLuminance,
	double phase);
void PaintStyledNickText(
	QPainter &p,
	const QString &text,
	const QFont &font,
	const QPointF &topLeft,
	double maxWidth,
	const QuoteStyle &style,
	const NickEffect &effect,
	bool hasBgImage,
	bool bgIsBright,
	double phase,
	bool drawPrideBadge = false);

[[nodiscard]] bool IsQuoteAnimated(const QuoteSpec &spec);
[[nodiscard]] RenderedQuote BuildPreviewFrames(
	const QuoteSpec &spec,
	int maxFrames = 30);
[[nodiscard]] RenderedQuote EncodeQuoteSticker(const QuoteSpec &spec);

} // namespace Xenongram
