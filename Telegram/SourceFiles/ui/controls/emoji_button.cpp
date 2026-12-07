/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "ui/controls/emoji_button.h"

#include "ui/effects/radial_animation.h"
#include "ui/effects/ripple_animation.h"
#include "ui/painter.h"
#include "xenongram/xenongram_theme.h"

#include <QtGui/QPainterPath>

#include "styles/style_chat_helpers.h"

namespace Ui {

EmojiButton::EmojiButton(QWidget *parent, const style::EmojiButton &st)
: RippleButton(parent, st.inner.ripple)
, _st(st) {
	resize(_st.inner.width, _st.inner.height);
	setCursor(style::cur_pointer);
}

void EmojiButton::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto &st = _st.inner;
	const auto over = isOver() || isDown();
	const auto loadingState = _loading
		? _loading->computeState()
		: RadialState{ 0., 0, RadialState::kFull };
	const auto isLoading = _loading && _loading->animating();

	const auto hasOrb = (width() >= 34 && height() >= 34 && st.rippleAreaSize > 0);
	const auto orbSide = hasOrb
		? std::min({ qreal(width() - 4), qreal(height() - 4), 34. })
		: 0.;
	const auto orbRect = QRectF(
		(width() - orbSide) * 0.5,
		(height() - orbSide) * 0.5,
		orbSide,
		orbSide);

	if (hasOrb) {
		const auto orbAccentMix = (_colorOverride != nullptr)
			? 0.28
			: (isDown() ? 0.34 : 0.0);
		Xenongram::Theme::PaintLiquidGlassOrb(
			p,
			orbRect,
			this,
			false,
			over ? 1.0 : (isLoading ? 0.65 : 0.28),
			false,
			nullptr,
			nullptr,
			orbAccentMix);
		p.save();
		auto clipPath = QPainterPath();
		clipPath.addEllipse(orbRect);
		p.setClipPath(clipPath, Qt::IntersectClip);
		paintRipple(
			p,
			st.rippleAreaPosition.x(),
			st.rippleAreaPosition.y(),
			_rippleOverride ? &(*_rippleOverride)->c : nullptr);
		p.restore();
	} else {
		paintRipple(
			p,
			st.rippleAreaPosition.x(),
			st.rippleAreaPosition.y(),
			_rippleOverride ? &(*_rippleOverride)->c : nullptr);
	}

	const auto icon = _iconOverride ? _iconOverride : &(over ? st.iconOver : st.icon);
	auto position = st.iconPosition;
	if (position.x() < 0) {
		position.setX((width() - icon->width()) / 2);
	}
	if (position.y() < 0) {
		position.setY((height() - icon->height()) / 2);
	}
	const auto skipx = icon->width() / 4;
	const auto skipy = icon->height() / 4;
	const auto inner = QRect(
		position + QPoint(skipx, skipy),
		QSize(icon->width() - 2 * skipx, icon->height() - 2 * skipy));

	if (loadingState.shown < 1.) {
		p.setOpacity(1. - loadingState.shown);
		icon->paint(p, position, width());
		p.setOpacity(1.);
	}

	const auto color = (_colorOverride
		? *_colorOverride
		: (over ? _st.lineFgOver : _st.lineFg));
	const auto line = style::ConvertScaleExact(st::historyEmojiCircleLine);
	if (anim::Disabled() && _loading && _loading->animating()) {
		anim::DrawStaticLoading(p, inner, line, color);
	} else {
		auto pen = color->p;
		pen.setWidthF(line);
		pen.setCapStyle(Qt::RoundCap);
		p.setPen(pen);
		p.setBrush(Qt::NoBrush);

		auto hq = PainterHighQualityEnabler(p);
		if (loadingState.arcLength < RadialState::kFull) {
			p.drawArc(inner, loadingState.arcFrom, loadingState.arcLength);
		} else {
			p.drawEllipse(inner);
		}
	}
}

void EmojiButton::loadingAnimationCallback() {
	if (!anim::Disabled()) {
		update();
	}
}

void EmojiButton::setLoading(bool loading) {
	if (loading && !_loading) {
		_loading = std::make_unique<InfiniteRadialAnimation>(
			[=] { loadingAnimationCallback(); },
			st::defaultInfiniteRadialAnimation);
	}
	if (loading) {
		_loading->start();
		update();
	} else if (_loading) {
		_loading->stop();
		update();
	}
}

void EmojiButton::setColorOverrides(const style::icon *iconOverride, const style::color *colorOverride, const style::color *rippleOverride) {
	_iconOverride = iconOverride;
	_colorOverride = colorOverride;
	_rippleOverride = rippleOverride;
	update();
}

void EmojiButton::onStateChanged(State was, StateChangeSource source) {
	RippleButton::onStateChanged(was, source);
	auto wasOver = static_cast<bool>(was & StateFlag::Over);
	if (isOver() != wasOver) {
		update();
	}
}

QPoint EmojiButton::prepareRippleStartPosition() const {
	if (!_st.inner.rippleAreaSize) {
		return DisabledRippleStartPosition();
	}
	return mapFromGlobal(QCursor::pos()) - _st.inner.rippleAreaPosition;
}

QImage EmojiButton::prepareRippleMask() const {
	const auto size = _st.inner.rippleAreaSize;
	return RippleAnimation::EllipseMask(QSize(size, size));
}

} // namespace Ui
