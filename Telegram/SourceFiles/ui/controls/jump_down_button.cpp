/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "ui/controls/jump_down_button.h"

#include "ui/effects/ripple_animation.h"
#include "ui/unread_badge_paint.h"
#include "xenongram/xenongram_theme.h"

#include <QtGui/QPainterPath>

#include "styles/style_chat_helpers.h"

namespace Ui {

JumpDownButton::JumpDownButton(
	QWidget *parent,
	const style::TwoIconButton &st)
: RippleButton(parent, st.ripple)
, _st(st) {
	resize(_st.width, _st.height);
	setCursor(style::cur_pointer);

	hide();
}

QImage JumpDownButton::prepareRippleMask() const {
	return Ui::RippleAnimation::EllipseMask(
		QSize(_st.rippleAreaSize, _st.rippleAreaSize));
}

QPoint JumpDownButton::prepareRippleStartPosition() const {
	return mapFromGlobal(QCursor::pos()) - _st.rippleAreaPosition;
}

void JumpDownButton::paintEvent(QPaintEvent *e) {
	Q_UNUSED(e);
	auto p = QPainter(this);

	const auto over = isOver();
	const auto down = isDown();
	const auto orbRect = QRectF(
		_st.rippleAreaPosition,
		QSizeF(_st.rippleAreaSize, _st.rippleAreaSize));
	QWidget *backdropHost = parentWidget();
	if (backdropHost && !backdropHost->property("xgBackdropInner").isValid()) {
		backdropHost = backdropHost->parentWidget();
	}
	auto *srcInner = backdropHost
		? qobject_cast<QWidget*>(
			backdropHost->property("xgBackdropInner").value<QObject*>())
		: nullptr;
	auto *srcViewport = backdropHost
		? qobject_cast<QWidget*>(
			backdropHost->property("xgBackdropViewport").value<QObject*>())
		: nullptr;
	if (srcInner) {
		Xenongram::Theme::InstallBackdropDirtyTracker(srcInner, this);
	}
	Xenongram::Theme::PaintLiquidGlassOrb(
		p,
		orbRect,
		this,
		false,
		(over || down) ? 1.0 : 0.38,
		true,
		srcInner,
		srcViewport);
	p.save();
	auto clip = QPainterPath();
	clip.addEllipse(orbRect);
	p.setClipPath(clip, Qt::IntersectClip);
	paintRipple(p, _st.rippleAreaPosition.x(), _st.rippleAreaPosition.y());
	p.restore();
	const auto &icon = (over || down) ? _st.iconAboveOver : _st.iconAbove;
	if (_st.iconPosition.x() < 0 || _st.iconPosition.y() < 0) {
		icon.paintInCenter(p, orbRect.toRect());
	} else {
		icon.paint(p, _st.iconPosition, width());
	}
	if (_unreadCount > 0) {
		auto unreadString = QString::number(_unreadCount);

		Ui::UnreadBadgeStyle st;
		st.align = style::al_center;
		st.font = st::historyToDownBadgeFont;
		st.size = st::historyToDownBadgeSize;
		st.sizeId = Ui::UnreadBadgeSize::HistoryToDown;
		Ui::PaintUnreadBadge(p, unreadString, width(), 0, st, 4);
	}
}

void JumpDownButton::setUnreadCount(int unreadCount) {
	if (_unreadCount != unreadCount) {
		_unreadCount = unreadCount;
		update();
	}
}

} // namespace Ui
