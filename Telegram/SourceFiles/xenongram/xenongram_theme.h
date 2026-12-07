/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include <QtCore/QPoint>
#include <QtCore/QRect>
#include <QtCore/QRectF>
#include <QtCore/QString>
#include <QtGui/QBrush>
#include <QtGui/QColor>
#include <QtGui/QImage>

#include <functional>
#include <memory>

class QPainter;
class QWidget;

namespace Ui {
class RpWidget;
struct BubbleRounding;
namespace Text {
class CustomEmoji;
} // namespace Text
} // namespace Ui

namespace Xenongram::Theme {

inline constexpr auto kGlassObsidianBase = QColor(11, 11, 16);
inline constexpr auto kGlassCrimsonAccent = QColor(214, 34, 64);
inline constexpr auto kGlassCrimsonBright = QColor(245, 76, 108);

struct AccentPalette {
	QColor primary;
	QColor bright;
	QColor deep;
	QColor hover;
	QColor contrastFg;
};

// Dynamic interface accent color + Ultra Liquid Glass controls (persisted in tdata/xenon_accent.json).
void LoadThemePreferences(const QString &workingDir);
void SaveThemePreferences();

[[nodiscard]] QColor DefaultAccentColor();
[[nodiscard]] QColor AccentColor();
[[nodiscard]] AccentPalette CurrentAccentPalette();
void SetAccentColor(const QColor &color, bool persist = true);
void ResetAccentColor(bool persist = true);

// Glass transparency percentage in [15, 85] (default: 66% — translucent Ultra Liquid Glass).
[[nodiscard]] int GlassTransparencyPercent();
void SetGlassTransparencyPercent(int percent, bool persist = true);

// Glass accent glow intensity percentage in [35, 160] (default: 105%).
[[nodiscard]] int GlassGlowPercent();
void SetGlassGlowPercent(int percent, bool persist = true);

// Repaint all open top-level windows immediately after live accent/glass updates.
void RepaintAllWindows();

// Re-entrancy guard: true while sampling a scroll inner widget into a backdrop buffer.
// History/List paintEvent uses this to suppress markContentsRead() and metric updates.
[[nodiscard]] bool InBackdropCapture();
[[nodiscard]] int BackdropCaptureDepth();

struct LiquidGlassStyle {
	qreal radius = 20.;
	bool activeCrimson = false;
	qreal hover = 0.;
	bool floatingShadow = true;
	bool drawCaustic = true;
	bool drawCrimsonEdge = true;
	int baseAlpha = 118;
	QColor outerFill;
};

// Paint a multi-layer Telegram-iOS Ultra Liquid Glass surface with live blurred scene capture
// (when sourceInner != nullptr), wallpaper underlay, Rust luminance-adaptive translucent obsidian/accent
// smoke veil, luminous top caustic gloss, inner accent bounce, and 1px optical Fresnel specular rim.
void PaintLiquidGlassSurface(
	QPainter &p,
	const QRectF &rect,
	const QWidget *glassWidget,
	const LiquidGlassStyle &style,
	const QWidget *sourceInner = nullptr,
	const QWidget *sourceViewport = nullptr);

inline void PaintLiquidGlassSurface(
		QPainter &p,
		const QRectF &rect,
		const QWidget *glassWidget,
		const QWidget *sourceInner = nullptr,
		const QWidget *sourceViewport = nullptr) {
	PaintLiquidGlassSurface(
		p,
		rect,
		glassWidget,
		LiquidGlassStyle{},
		sourceInner,
		sourceViewport);
}

// Paint a circular Liquid Glass orb (corner back/more buttons, send/record orb, jump-down).
// accentMix in [0..1] smoothly blends between neutral crystal glass (0) and active accent glass (1).
void PaintLiquidGlassOrb(
	QPainter &p,
	const QRectF &rect,
	const QWidget *glassWidget = nullptr,
	bool crimson = false,
	qreal hover = 0.,
	bool floatingShadow = true,
	const QWidget *sourceInner = nullptr,
	const QWidget *sourceViewport = nullptr,
	qreal accentMix = -1.);

// Built-in synthetic Custom Emoji IDs for authentic Telegram verification & animated freeze badge.
inline constexpr quint64 kVerifyIconTelegramId = 0x7E00000000000001ULL;
inline constexpr quint64 kVerifyIconOrgRosetteId = 0x7E00000000000002ULL;
inline constexpr quint64 kVerifyIconShieldId = 0x7E00000000000003ULL;
inline constexpr quint64 kVerifyIconCrownId = 0x7E00000000000004ULL;
inline constexpr quint64 kAnimatedFreezeSnowflakeId = 0x7E00000000000010ULL;

[[nodiscard]] bool IsBuiltinCustomEmojiId(quint64 documentId);

[[nodiscard]] std::unique_ptr<Ui::Text::CustomEmoji> TryCreateBuiltinCustomEmoji(
	quint64 documentId,
	std::function<void()> update,
	int logicalSize);

// Paint authentic Telegram #3390EC 12-petal scalloped verified starburst badge.
void PaintVerifiedStarburst(
	QPainter &p,
	const QRectF &targetRect,
	const QColor &bgColor = QColor(51, 144, 236),
	const QColor &checkColor = Qt::white);

// Paint built-in monochrome verification emblem (Telegram plane rosette, org rosette, shield, crown).
void PaintBuiltinVerifyEmblem(
	QPainter &p,
	quint64 iconId,
	const QRectF &targetRect,
	const QColor &color);

// Paint animated crisp crystalline Telegram frozen-account snowflake inside targetRect.
void PaintAnimatedFrozenSnowflake(
	QPainter &p,
	const QRectF &targetRect,
	const QColor &color = QColor(94, 206, 255),
	qint64 nowMs = -1);

// Back-compat alias calling PaintAnimatedFrozenSnowflake with current timestamp.
void PaintFrozenSnowflake(
	QPainter &p,
	const QRectF &targetRect,
	const QColor &color = QColor(94, 206, 255));

// Paint an atmospheric Rust-blurred ambient hero backdrop from a peer avatar (cached by key).
void PaintAvatarAmbientBackdrop(
	QPainter &p,
	const QRect &rect,
	const QRect &clip,
	const QImage &avatar,
	quint64 key,
	qreal scrollProgress = 0.,
	qreal cornerRadius = 0.,
	bool roundBottom = false);

// Paint a rounded inset obsidian Liquid Glass card surface (for grouped Profile / Settings cards).
void PaintGlassCard(
	QPainter &p,
	const QRectF &rect,
	qreal radius = 16.,
	bool crimsonTint = false,
	qreal hover = 0.);

// Paint an anti-bleed rounded corner mask around child hover rects (canvas fill outside r).
void PaintRoundedCardCornerMask(
	QPainter &p,
	const QRect &rect,
	qreal radius,
	const QColor &outerCanvasColor,
	bool paintRim = true,
	bool crimsonRim = false);

// Turn any Ui::RpWidget container into an inset rounded Liquid Glass card with
// underlying glass gradient + raised transparent corner-mask overlay (anti-bleed).
void InstallGlassCardDecoration(
	Ui::RpWidget *card,
	qreal radius = 16.,
	std::function<QColor()> outerCanvasColor = nullptr,
	bool crimsonRim = false);

// Paint an active sliding Liquid Glass pill for folder/profile segmented bars.
void PaintLiquidGlassTabPill(
	QPainter &p,
	const QRectF &rect,
	qreal active = 1.);

// Install a lightweight event filter on sourceInner so glass overlays invalidate
// their cached blurred backdrop smoothly whenever underlying content updates.
void InstallBackdropDirtyTracker(QWidget *sourceInner, QWidget *glassOverlay);

// Release hidden/cached backdrop & avatar hero buffers to shrink idle RSS.
void TrimCachedBackdrops(bool aggressive = false);

// Paint a dark obsidian frosted glass bar with optional blurred chat
// wallpaper underlay and crisp 1px specular top/bottom rim highlights.
void PaintFrostedBar(
	QPainter &p,
	const QWidget *widget,
	const QRect &rect,
	bool topSpecularRim,
	bool bottomSpecularRim,
	int baseAlpha = 168);

// Paint a rounded smoked obsidian / accent Liquid Glass surface with
// subtle optical depth gradient and a 1px specular border.
void PaintGlassPanel(
	QPainter &p,
	const QRectF &rect,
	qreal radius,
	bool crimsonAccent = false,
	int baseAlpha = 164);

// Paint a rounded frosted glass background using cached wallpaper backdrop
// underneath (for floating compose bars, pinned headers, inline cards).
void PaintFrostedRoundedSurface(
	QPainter &p,
	const QWidget *widget,
	const QRectF &rect,
	qreal radius,
	bool crimsonAccent = false,
	int baseAlpha = 148);

// Paint a sleek floating obsidian/accent glass selection card for dialog rows.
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

// Paint the obsidian-accent backdrop used in Profile TopBar when no custom
// collectible gradient is set.
void PaintProfileTopBarBackdrop(
	QPainter &p,
	const QRect &rect,
	const QRect &clip,
	qreal cornerRadius,
	bool roundBottom);

} // namespace Xenongram::Theme
