/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_widgets.h"
#include "ui/abstract_button.h"
#include "ui/painter.h"
#include "xenongram/xenongram_theme.h"

#include <QtCore/QString>
#include <QtGui/QPainter>
#include <QtGui/QPalette>
#include <QtWidgets/QFrame>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QWidget>

namespace Xenongram {

inline void ApplyObsidianDarkPalette(QWidget *w) {
	if (!w) {
		return;
	}
	const auto palTheme = Theme::CurrentAccentPalette();
	QPalette p = w->palette();
	const QColor winBg(0x12, 0x12, 0x17);
	const QColor baseBg(0x0E, 0x0E, 0x13);
	const QColor altBg(0x18, 0x18, 0x1F);
	const QColor fg(0xF4, 0xF4, 0xF6);
	const QColor dimFg(0x78, 0x7A, 0x8C);

	for (const auto group : { QPalette::Active, QPalette::Inactive, QPalette::Disabled }) {
		const bool disabled = (group == QPalette::Disabled);
		p.setColor(group, QPalette::Window, winBg);
		p.setColor(group, QPalette::WindowText, disabled ? dimFg : fg);
		p.setColor(group, QPalette::Base, baseBg);
		p.setColor(group, QPalette::AlternateBase, altBg);
		p.setColor(group, QPalette::Text, disabled ? dimFg : fg);
		p.setColor(group, QPalette::Button, altBg);
		p.setColor(group, QPalette::ButtonText, disabled ? dimFg : QColor(0xE8, 0xE8, 0xEE));
		p.setColor(group, QPalette::BrightText, Qt::white);
		p.setColor(group, QPalette::Highlight, palTheme.primary);
		p.setColor(group, QPalette::HighlightedText, palTheme.contrastFg);
		p.setColor(group, QPalette::ToolTipBase, altBg);
		p.setColor(group, QPalette::ToolTipText, fg);
		p.setColor(group, QPalette::PlaceholderText, dimFg);
	}
	w->setPalette(p);
	if (auto *sa = qobject_cast<QScrollArea*>(w)) {
		if (auto *vp = sa->viewport()) {
			vp->setPalette(p);
			vp->setAutoFillBackground(true);
			vp->setStyleSheet(QStringLiteral("background-color: #121217; color: #F4F4F6;"));
		}
		if (auto *inner = sa->widget()) {
			ApplyObsidianDarkPalette(inner);
		}
	}
}

[[nodiscard]] inline QScrollArea *CreateDarkScrollArea(
		QWidget *parent,
		QWidget **outBody = nullptr) {
	auto *scroll = new QScrollArea(parent);
	scroll->setObjectName(QStringLiteral("XenonScrollArea"));
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setAutoFillBackground(false);

	auto *box = new QWidget(scroll);
	box->setObjectName(QStringLiteral("XenonScrollContent"));
	box->setAutoFillBackground(true);
	box->setAttribute(Qt::WA_StyledBackground, true);
	scroll->setWidget(box);

	ApplyObsidianDarkPalette(scroll);
	if (outBody) {
		*outBody = box;
	}
	return scroll;
}

inline const QColor kModalBg(0x09, 0x09, 0x0B);
inline const QColor kModalSurface(0x12, 0x12, 0x17);
inline const QColor kModalElevated(0x18, 0x18, 0x1F);
inline const QColor kModalHover(0x22, 0x22, 0x2C);
inline const QColor kModalRipple(0x2E, 0x2E, 0x3A);
inline const QColor kModalBorder(0x26, 0x26, 0x30);
inline const QColor kModalText(0xF4, 0xF4, 0xF6);
inline const QColor kModalSubText(0x94, 0x94, 0xA3);

class XenonModalCloseButton final : public Ui::AbstractButton {
public:
	explicit XenonModalCloseButton(QWidget *parent)
	: Ui::AbstractButton(parent) {
		resize(48, 48);
		setCursor(style::cur_pointer);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		if (isOver() || isDown()) {
			p.setPen(Qt::NoPen);
			p.setBrush(isDown() ? kModalHover : kModalElevated);
			p.drawEllipse(QRectF(8, 8, 32, 32));
		}
		QPen pen(isOver() ? kModalText : kModalSubText, 1.75);
		pen.setCapStyle(Qt::RoundCap);
		p.setPen(pen);
		const auto c = rect().center();
		constexpr auto d = 5;
		p.drawLine(c.x() - d, c.y() - d, c.x() + d, c.y() + d);
		p.drawLine(c.x() + d, c.y() - d, c.x() - d, c.y() + d);
	}
};

struct XenonModalStyles {
	XenonModalStyles()
	: bg(kModalBg)
	, surfaceDark(kModalSurface)
	, elevated(kModalElevated)
	, hover(kModalHover)
	, ripple(kModalRipple)
	, textPrimary(kModalText)
	, textSecondary(kModalSubText)
	, accent(Theme::CurrentAccentPalette().primary)
	, accentHover(Theme::CurrentAccentPalette().hover)
	, accentRipple(Theme::CurrentAccentPalette().deep)
	, accentFg(Theme::CurrentAccentPalette().contrastFg)
	, box(st::defaultBox)
	, cancelButton(st::defaultBoxButton)
	, primaryButton(st::defaultBoxButton) {
		cancelButton.textFg = textPrimary.color();
		cancelButton.textFgOver = textPrimary.color();
		cancelButton.textBg = elevated.color();
		cancelButton.textBgOver = hover.color();
		cancelButton.ripple.color = ripple.color();
		cancelButton.height = 36;
		cancelButton.textTop = 8;

		primaryButton.textFg = accentFg.color();
		primaryButton.textFgOver = accentFg.color();
		primaryButton.textBg = accent.color();
		primaryButton.textBgOver = accentHover.color();
		primaryButton.ripple.color = accentRipple.color();
		primaryButton.height = 36;
		primaryButton.textTop = 8;

		box.bg = bg.color();
		box.title.textFg = textPrimary.color();
		box.titleAdditionalFg = textSecondary.color();
		box.button = cancelButton;
		box.buttonHeight = 36;
		box.buttonPadding = QMargins(10, 10, 16, 12);
	}

	style::owned_color bg;
	style::owned_color surfaceDark;
	style::owned_color elevated;
	style::owned_color hover;
	style::owned_color ripple;
	style::owned_color textPrimary;
	style::owned_color textSecondary;
	style::owned_color accent;
	style::owned_color accentHover;
	style::owned_color accentRipple;
	style::owned_color accentFg;

	style::Box box;
	style::RoundButton cancelButton;
	style::RoundButton primaryButton;
};

[[nodiscard]] inline QString StudioModalStyleSheet() {
	const auto pal = Theme::CurrentAccentPalette();
	const auto accHex = pal.primary.name(QColor::HexRgb);
	const auto hoverHex = pal.hover.name(QColor::HexRgb);
	const auto brightHex = pal.bright.name(QColor::HexRgb);
	const auto deepHex = pal.deep.name(QColor::HexRgb);
	const auto fgHex = pal.contrastFg.name(QColor::HexRgb);
	const auto rgba = [](const QColor &c, double a) {
		return QStringLiteral("rgba(%1, %2, %3, %4)")
			.arg(c.red())
			.arg(c.green())
			.arg(c.blue())
			.arg(a, 0, 'f', 2);
	};
	QString qss = QStringLiteral(R"(
QWidget#XenonStudioRoot {
	background-color: #09090B;
	color: #F4F4F6;
	font-size: 13px;
}
QWidget#XenonStudioRoot QLabel {
	color: #E2E4EE;
	background-color: transparent;
}
QFrame#XenonCard {
	background-color: #121217;
	border: 1px solid #262630;
	border-radius: 10px;
}
QLabel#XenonSectionTitle {
	color: #F4F4F6;
	font-size: 12px;
	font-weight: 600;
	letter-spacing: 0.4px;
}
QLabel#XenonMuted {
	color: #9494A3;
	font-size: 11px;
}
QLabel#XenonBadge {
	background-color: #18181F;
	border: 1px solid #262630;
	border-radius: 6px;
	color: #9494A3;
	padding: 3px 8px;
	font-size: 11px;
	font-weight: 600;
}
QLabel#XenonAccentBadge {
	background-color: @ACC_18@;
	border: 1px solid @ACC_55@;
	border-radius: 6px;
	color: @BRIGHT@;
	padding: 3px 8px;
	font-size: 11px;
	font-weight: 600;
}
QScrollArea#XenonScrollArea {
	background-color: #121217;
	border: none;
}
QWidget#qt_scrollarea_viewport,
QWidget#XenonScrollContent,
QStackedWidget {
	background-color: #121217;
	color: #F4F4F6;
}
QScrollBar:vertical {
	background: #09090B;
	width: 7px;
	margin: 2px 0 2px 0;
	border-radius: 3px;
}
QScrollBar::handle:vertical {
	background: #2C2C38;
	min-height: 28px;
	border-radius: 3px;
}
QScrollBar::handle:vertical:hover {
	background: @ACC@;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical,
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
	background: none;
	height: 0px;
}
QScrollBar:horizontal {
	background: #09090B;
	height: 6px;
	margin: 0 2px 0 2px;
	border-radius: 3px;
}
QScrollBar::handle:horizontal {
	background: #2C2C38;
	min-width: 28px;
	border-radius: 3px;
}
QScrollBar::handle:horizontal:hover {
	background: @ACC@;
}
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal,
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
	background: none;
	width: 0px;
}
QPushButton#XenonBtn {
	background-color: #18181F;
	color: #E8E8EE;
	border: 1px solid #262630;
	border-radius: 7px;
	padding: 6px 11px;
	font-size: 12px;
	font-weight: 500;
}
QPushButton#XenonBtn:hover {
	background-color: #22222C;
	border-color: #3A3A4A;
}
QPushButton#XenonBtn:pressed {
	background-color: #14141A;
}
QPushButton#XenonBtn:disabled {
	color: #5C5C6C;
	background-color: #121217;
	border-color: #1E1E26;
}
QPushButton#XenonBtn:checked {
	background-color: @ACC@;
	border-color: @HOVER@;
	color: @FG@;
}
QPushButton#XenonAccentBtn {
	background-color: @ACC_18@;
	color: #F4F4F6;
	border: 1px solid @ACC_60@;
	border-radius: 7px;
	padding: 6px 11px;
	font-size: 12px;
	font-weight: 600;
}
QPushButton#XenonAccentBtn:hover {
	background-color: @ACC_30@;
	border-color: @HOVER@;
}
QPushButton#XenonAccentBtn:disabled {
	color: #5C5C6C;
	background-color: #121217;
	border-color: #1E1E26;
}
QPushButton#XenonDangerBtn {
	background-color: rgba(220, 45, 75, 0.16);
	color: #FFBAC4;
	border: 1px solid rgba(240, 80, 108, 0.48);
	border-radius: 7px;
	padding: 6px 11px;
	font-size: 12px;
	font-weight: 600;
}
QPushButton#XenonDangerBtn:hover {
	background-color: rgba(220, 45, 75, 0.28);
	border-color: rgba(255, 110, 136, 0.72);
}
QPushButton#XenonDangerBtn:disabled {
	color: #5C5C6C;
	background-color: #121217;
	border-color: #1E1E26;
}
QLineEdit#XenonInput, QPlainTextEdit#XenonTextEdit {
	background-color: #0E0E13;
	color: #F4F4F6;
	border: 1px solid #262630;
	border-radius: 7px;
	padding: 6px 9px;
	font-size: 12px;
	selection-background-color: @ACC@;
}
QLineEdit#XenonInput:focus, QPlainTextEdit#XenonTextEdit:focus {
	border-color: @ACC@;
}
QComboBox#XenonCombo {
	background-color: #0E0E13;
	color: #F4F4F6;
	border: 1px solid #262630;
	border-radius: 7px;
	padding: 5px 9px;
	font-size: 12px;
	min-height: 22px;
}
QComboBox#XenonCombo:hover, QComboBox#XenonCombo:focus {
	border-color: @ACC@;
}
QComboBox#XenonCombo::drop-down {
	border: none;
	width: 20px;
}
QComboBox#XenonCombo QAbstractItemView {
	background-color: #121217;
	color: #F4F4F6;
	border: 1px solid #2C2C38;
	selection-background-color: @ACC@;
}
QSpinBox#XenonSpin, QDoubleSpinBox#XenonSpin {
	background-color: #0E0E13;
	color: #F4F4F6;
	border: 1px solid #262630;
	border-radius: 7px;
	padding: 4px 8px;
	font-size: 12px;
	min-height: 22px;
}
QSpinBox#XenonSpin:focus, QDoubleSpinBox#XenonSpin:focus {
	border-color: @ACC@;
}
QCheckBox#XenonCheck {
	color: #D4D4DF;
	spacing: 8px;
	font-size: 12px;
}
QCheckBox#XenonCheck::indicator {
	width: 15px;
	height: 15px;
	border: 1.5px solid #525262;
	border-radius: 4px;
	background-color: #0E0E13;
}
QCheckBox#XenonCheck::indicator:hover {
	border-color: @ACC@;
}
QCheckBox#XenonCheck::indicator:checked {
	border-color: @ACC@;
	background-color: @ACC@;
}
QCheckBox#XenonCheck:disabled {
	color: #5C5C6C;
}
QSlider#XenonSlider::groove:horizontal {
	height: 5px;
	border-radius: 2.5px;
	background: #23232E;
}
QSlider#XenonSlider::sub-page:horizontal {
	height: 5px;
	border-radius: 2.5px;
	background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 @DEEP@, stop:1 @BRIGHT@);
}
QSlider#XenonSlider::handle:horizontal {
	width: 14px;
	height: 14px;
	margin: -5px 0;
	border-radius: 7px;
	background: #F4F4F6;
	border: 2px solid @ACC@;
}
QListWidget#XenonList {
	background-color: #0E0E13;
	border: 1px solid #262630;
	border-radius: 8px;
	color: #E8E8EE;
	font-size: 12px;
	padding: 4px;
	outline: none;
}
QListWidget#XenonList::item {
	padding: 6px 8px;
	border-radius: 6px;
}
QListWidget#XenonList::item:hover {
	background-color: #1A1A23;
}
QListWidget#XenonList::item:selected {
	background-color: @ACC_24@;
	border: 1px solid @ACC@;
	color: #FFFFFF;
}
QTabWidget#XenonTabs::pane {
	border: 1px solid #262630;
	border-radius: 9px;
	background-color: #121217;
	top: -1px;
}
QTabBar::tab {
	background-color: #0E0E13;
	color: #9494A3;
	border: 1px solid #262630;
	border-bottom: none;
	border-top-left-radius: 7px;
	border-top-right-radius: 7px;
	padding: 6px 11px;
	margin-right: 3px;
	font-size: 11.5px;
	font-weight: 600;
}
QTabBar::tab:hover {
	color: #F4F4F6;
	background-color: #18181F;
}
QTabBar::tab:selected {
	color: @FG@;
	background-color: @ACC@;
	border-color: @HOVER@;
}
)");
	qss.replace(QStringLiteral("@ACC@"), accHex);
	qss.replace(QStringLiteral("@HOVER@"), hoverHex);
	qss.replace(QStringLiteral("@BRIGHT@"), brightHex);
	qss.replace(QStringLiteral("@DEEP@"), deepHex);
	qss.replace(QStringLiteral("@FG@"), fgHex);
	qss.replace(QStringLiteral("@ACC_18@"), rgba(pal.primary, 0.18));
	qss.replace(QStringLiteral("@ACC_24@"), rgba(pal.primary, 0.24));
	qss.replace(QStringLiteral("@ACC_30@"), rgba(pal.primary, 0.30));
	qss.replace(QStringLiteral("@ACC_55@"), rgba(pal.primary, 0.55));
	qss.replace(QStringLiteral("@ACC_60@"), rgba(pal.primary, 0.60));
	return qss;
}

} // namespace Xenongram
