/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include <QtCore/QPoint>
#include <QtCore/QRect>
#include <QtCore/QRectF>
#include <QtGui/QBrush>
#include <QtGui/QColor>

class QPainter;
class QWidget;

namespace Ui {
struct BubbleRounding;
} // namespace Ui

namespace Xenongram::Theme {

inline constexpr auto kGlassObsidianBase = QColor(11, 11, 16);
inline constexpr auto kGlassCrimsonAccent = QColor(200, 30, 58);
inline constexpr auto kGlassCrimsonBright = QColor(240, 68, 97);

// Paint a dark obsidian frosted glass bar with optional blurred chat
// wallpaper underlay and crisp 1px specular top/bottom rim highlights.
void PaintFrostedBar(
	QPainter &p,
	const QWidget *widget,
	const QRect &rect,
	bool topSpecularRim,
	bool bottomSpecularRim,
	int baseAlpha = 208);

// Paint a rounded smoked obsidian / crimson Liquid Glass surface with
// subtle optical depth gradient and a 1px specular border.
void PaintGlassPanel(
	QPainter &p,
	const QRectF &rect,
	qreal radius,
	bool crimsonAccent = false,
	int baseAlpha = 212);

// Paint a rounded frosted glass background using cached wallpaper backdrop
// underneath (for floating compose bars, pinned headers, inline cards).
void PaintFrostedRoundedSurface(
	QPainter &p,
	const QWidget *widget,
	const QRectF &rect,
	qreal radius,
	bool crimsonAccent = false,
	int baseAlpha = 208);

// Paint a sleek floating obsidian/crimson glass selection card for dialog rows.
void PaintGlassDialogRow(
	QPainter &p,
	const QRect &geometry,
	bool active,
	bool selected,
	const QBrush &outerBg);

// Paint a subtle 1px optical specular rim along rounded chat message bubbles.
void PaintGlassBubbleRim(
	QPainter &p,
	const QRect &rect,
	const Ui::BubbleRounding &rounding,
	int radiusSmall,
	int radiusLarge,
	bool outbg,
	bool selected);

// Paint a 1px frosted glass highlight rim around service date/info pills.
void PaintGlassServicePillRim(
	QPainter &p,
	const QRect &rect,
	int radius);

// Paint the obsidian-crimson backdrop used in Profile TopBar when no custom
// collectible gradient is set.
void PaintProfileTopBarBackdrop(
	QPainter &p,
	const QRect &rect,
	const QRect &clip,
	qreal cornerRadius,
	bool roundBottom);

} // namespace Xenongram::Theme
