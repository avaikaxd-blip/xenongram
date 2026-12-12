/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_widgets.h"
#include "ui/abstract_button.h"
#include "ui/painter.h"
#include "ui/style/style_core_scale.h"
#include "xenongram/xenongram_theme.h"

#include <QtCore/QString>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPalette>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLayout>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QStyle>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <vector>

namespace Xenongram {

// Wrapping horizontal layout that eliminates clipped buttons, checkboxes, and chips on narrow boxes.
class XenonFlowLayout final : public QLayout {
public:
	explicit XenonFlowLayout(QWidget *parent = nullptr, int hSpacing = 6, int vSpacing = 6)
	: QLayout(parent)
	, _hSpace(hSpacing)
	, _vSpace(vSpacing) {
	}
	XenonFlowLayout(int hSpacing, int vSpacing)
	: _hSpace(hSpacing)
	, _vSpace(vSpacing) {
	}
	~XenonFlowLayout() override {
		while (QLayoutItem *item = takeAt(0)) {
			delete item;
		}
	}

	void addItem(QLayoutItem *item) override {
		_items.push_back(item);
	}
	int count() const override {
		return int(_items.size());
	}
	QLayoutItem *itemAt(int index) const override {
		return (index >= 0 && index < int(_items.size())) ? _items[index] : nullptr;
	}
	QLayoutItem *takeAt(int index) override {
		if (index < 0 || index >= int(_items.size())) {
			return nullptr;
		}
		QLayoutItem *it = _items[index];
		_items.erase(_items.begin() + index);
		return it;
	}
	Qt::Orientations expandingDirections() const override {
		return {};
	}
	bool hasHeightForWidth() const override {
		return true;
	}
	int heightForWidth(int width) const override {
		return doLayout(QRect(0, 0, width, 0), true);
	}
	void setGeometry(const QRect &rect) override {
		QLayout::setGeometry(rect);
		doLayout(rect, false);
	}
	QSize sizeHint() const override {
		return minimumSize();
	}
	QSize minimumSize() const override {
		QSize size;
		for (const auto *item : _items) {
			if (const auto *w = item->widget(); w && w->isHidden()) {
				continue;
			}
			size = size.expandedTo(item->minimumSize());
		}
		const auto m = contentsMargins();
		return size + QSize(m.left() + m.right(), m.top() + m.bottom());
	}

private:
	int doLayout(const QRect &rect, bool testOnly) const {
		int left = 0, top = 0, right = 0, bottom = 0;
		getContentsMargins(&left, &top, &right, &bottom);
		const QRect eff = rect.adjusted(left, top, -right, -bottom);
		int x = eff.x();
		int y = eff.y();
		int lineHeight = 0;
		const int effRight = std::max(eff.x(), eff.right());

		for (auto *item : _items) {
			if (const auto *w = item->widget(); w && w->isHidden()) {
				continue;
			}
			const QSize sz = item->sizeHint().expandedTo(item->minimumSize());
			int nextX = x + sz.width() + _hSpace;
			if (nextX - _hSpace > effRight && lineHeight > 0) {
				x = eff.x();
				y = y + lineHeight + _vSpace;
				nextX = x + sz.width() + _hSpace;
				lineHeight = 0;
			}
			if (!testOnly) {
				item->setGeometry(QRect(QPoint(x, y), sz));
			}
			x = nextX;
			lineHeight = std::max(lineHeight, sz.height());
		}
		return (y + lineHeight - rect.y()) + bottom;
	}

	std::vector<QLayoutItem*> _items;
	int _hSpace = 6;
	int _vSpace = 6;
};

// Clickable multi-line checkbox wrapper so long labels never clip horizontally.
class XenonWrapCheck final : public QFrame {
public:
	XenonWrapCheck(const QString &text, QWidget *parent = nullptr)
	: QFrame(parent) {
		setCursor(Qt::PointingHandCursor);
		setAutoFillBackground(false);
		auto *row = new QHBoxLayout(this);
		row->setContentsMargins(0, 1, 0, 1);
		row->setSpacing(8);
		_check = new QCheckBox(this);
		_check->setObjectName(QStringLiteral("XenonCheck"));
		row->addWidget(_check, 0, Qt::AlignTop);
		_label = new QLabel(text, this);
		_label->setWordWrap(true);
		_label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
		_label->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
			.arg(Theme::IsDarkPalette() ? QStringLiteral("#E2E5F2") : QStringLiteral("#182032")));
		row->addWidget(_label, 1);
	}

	[[nodiscard]] QCheckBox *check() const { return _check; }
	[[nodiscard]] bool isChecked() const { return _check && _check->isChecked(); }
	void setChecked(bool v) {
		if (_check) {
			_check->setChecked(v);
		}
	}
	void setText(const QString &t) {
		if (_label) {
			_label->setText(t);
		}
	}

protected:
	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _check && _check->isEnabled()) {
			_check->toggle();
			e->accept();
			return;
		}
		QFrame::mousePressEvent(e);
	}

private:
	QCheckBox *_check = nullptr;
	QLabel *_label = nullptr;
};

inline void ApplyObsidianDarkPalette(QWidget *w) {
	if (!w) {
		return;
	}
	const bool isDark = Theme::IsDarkPalette();
	const auto palTheme = Theme::CurrentAccentPalette();
	QPalette p = w->palette();
	const QColor winBg = isDark ? QColor(0x11, 0x13, 0x1C) : QColor(0xF5, 0xF7, 0xFC);
	const QColor baseBg = isDark ? QColor(0x0D, 0x0F, 0x17) : QColor(0xFF, 0xFF, 0xFF);
	const QColor altBg = isDark ? QColor(0x18, 0x1B, 0x26) : QColor(0xEA, 0xEE, 0xF7);
	const QColor fg = isDark ? QColor(0xF4, 0xF5, 0xFA) : QColor(0x14, 0x18, 0x24);
	const QColor dimFg = isDark ? QColor(0x7E, 0x84, 0x99) : QColor(0x64, 0x70, 0x87);

	for (const auto group : { QPalette::Active, QPalette::Inactive, QPalette::Disabled }) {
		const bool disabled = (group == QPalette::Disabled);
		p.setColor(group, QPalette::Window, winBg);
		p.setColor(group, QPalette::WindowText, disabled ? dimFg : fg);
		p.setColor(group, QPalette::Base, baseBg);
		p.setColor(group, QPalette::AlternateBase, altBg);
		p.setColor(group, QPalette::Text, disabled ? dimFg : fg);
		p.setColor(group, QPalette::Button, altBg);
		p.setColor(group, QPalette::ButtonText, disabled ? dimFg : fg);
		p.setColor(group, QPalette::BrightText, isDark ? Qt::white : fg);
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
			vp->setStyleSheet(QStringLiteral("background-color: %1; color: %2;")
				.arg(winBg.name(QColor::HexRgb), fg.name(QColor::HexRgb)));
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
		const bool isDark = Theme::IsDarkPalette();
		const auto elev = isDark ? QColor(0x18, 0x1B, 0x26) : QColor(0xE8, 0xED, 0xF7);
		const auto hov = isDark ? QColor(0x23, 0x27, 0x35) : QColor(0xDA, 0xE2, 0xF2);
		const auto fg = isDark ? QColor(0xF4, 0xF5, 0xFA) : QColor(0x14, 0x18, 0x24);
		const auto sub = isDark ? QColor(0x94, 0x99, 0xAC) : QColor(0x5E, 0x67, 0x7E);
		if (isOver() || isDown()) {
			p.setPen(Qt::NoPen);
			p.setBrush(isDown() ? hov : elev);
			p.drawEllipse(QRectF(8, 8, 32, 32));
			p.setBrush(Qt::NoBrush);
			p.setPen(QPen(QColor(255, 255, 255, isDark ? 64 : 150), 1.0));
			p.drawEllipse(QRectF(8.5, 8.5, 31, 31));
		}
		QPen pen(isOver() ? fg : sub, 1.75);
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
	: bg(Theme::IsDarkPalette() ? QColor(0x09, 0x0A, 0x10) : QColor(0xF3, 0xF6, 0xFB))
	, surfaceDark(Theme::IsDarkPalette() ? QColor(0x12, 0x14, 0x1D) : QColor(0xFF, 0xFF, 0xFF))
	, elevated(Theme::IsDarkPalette() ? QColor(0x19, 0x1C, 0x28) : QColor(0xEA, 0xEE, 0xF7))
	, hover(Theme::IsDarkPalette() ? QColor(0x23, 0x27, 0x35) : QColor(0xDF, 0xE6, 0xF3))
	, ripple(Theme::IsDarkPalette() ? QColor(0x2E, 0x32, 0x42) : QColor(0xCD, 0xD6, 0xEA))
	, textPrimary(Theme::IsDarkPalette() ? QColor(0xF4, 0xF5, 0xFA) : QColor(0x14, 0x18, 0x24))
	, textSecondary(Theme::IsDarkPalette() ? QColor(0x94, 0x99, 0xAC) : QColor(0x5E, 0x67, 0x7E))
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
	const bool isDark = Theme::IsDarkPalette();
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
	background-color: @BG@;
	color: @TEXT@;
	font-size: 13px;
}
QWidget#XenonStudioRoot QLabel {
	color: @LABEL@;
	background-color: transparent;
}
QFrame#XenonCard {
	background-color: @CARD@;
	border: 1px solid @BORDER@;
	border-radius: 12px;
}
QLabel#XenonSectionTitle {
	color: @TEXT@;
	font-size: 12px;
	font-weight: 700;
	letter-spacing: 0.4px;
}
QLabel#XenonMuted {
	color: @MUTED@;
	font-size: 11px;
}
QLabel#XenonBadge {
	background-color: @ELEV@;
	border: 1px solid @BORDER@;
	border-radius: 7px;
	color: @MUTED@;
	padding: 3px 8px;
	font-size: 11px;
	font-weight: 600;
}
QLabel#XenonAccentBadge {
	background-color: @ACC_18@;
	border: 1px solid @ACC_55@;
	border-radius: 7px;
	color: @ACC_BADGE_FG@;
	padding: 3px 8px;
	font-size: 11px;
	font-weight: 600;
}
QScrollArea#XenonScrollArea {
	background-color: @CARD@;
	border: none;
}
QWidget#qt_scrollarea_viewport,
QWidget#XenonScrollContent,
QStackedWidget {
	background-color: @CARD@;
	color: @TEXT@;
}
QScrollBar:vertical {
	background: @BG@;
	width: 7px;
	margin: 2px 0 2px 0;
	border-radius: 3px;
}
QScrollBar::handle:vertical {
	background: @SCROLL@;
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
	background: @BG@;
	height: 6px;
	margin: 0 2px 0 2px;
	border-radius: 3px;
}
QScrollBar::handle:horizontal {
	background: @SCROLL@;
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
	background-color: @ELEV@;
	color: @TEXT@;
	border: 1px solid @BORDER@;
	border-radius: 8px;
	padding: 6px 11px;
	font-size: 12px;
	font-weight: 500;
}
QPushButton#XenonBtn:hover {
	background-color: @HOV_BG@;
	border-color: @BORDER_STRONG@;
}
QPushButton#XenonBtn:pressed {
	background-color: @CARD@;
}
QPushButton#XenonBtn:disabled {
	color: @DIS_FG@;
	background-color: @CARD@;
	border-color: @BORDER@;
}
QPushButton#XenonBtn:checked {
	background-color: @ACC@;
	border-color: @HOVER@;
	color: @FG@;
}
QPushButton#XenonAccentBtn {
	background-color: @ACC_18@;
	color: @TEXT@;
	border: 1px solid @ACC_60@;
	border-radius: 8px;
	padding: 6px 11px;
	font-size: 12px;
	font-weight: 600;
}
QPushButton#XenonAccentBtn:hover {
	background-color: @ACC_30@;
	border-color: @HOVER@;
}
QPushButton#XenonAccentBtn:disabled {
	color: @DIS_FG@;
	background-color: @CARD@;
	border-color: @BORDER@;
}
QPushButton#XenonDangerBtn {
	background-color: rgba(220, 45, 75, 0.16);
	color: @DANGER_FG@;
	border: 1px solid rgba(240, 80, 108, 0.48);
	border-radius: 8px;
	padding: 6px 11px;
	font-size: 12px;
	font-weight: 600;
}
QPushButton#XenonDangerBtn:hover {
	background-color: rgba(220, 45, 75, 0.28);
	border-color: rgba(255, 110, 136, 0.72);
}
QPushButton#XenonDangerBtn:disabled {
	color: @DIS_FG@;
	background-color: @CARD@;
	border-color: @BORDER@;
}
QPushButton#XenonIconDangerBtn {
	background-color: rgba(220, 45, 75, 0.14);
	color: @DANGER_FG@;
	border: 1px solid rgba(240, 80, 108, 0.42);
	border-radius: 6px;
	padding: 3px 7px;
	font-size: 11px;
	font-weight: 700;
}
QPushButton#XenonIconDangerBtn:hover {
	background-color: rgba(220, 45, 75, 0.30);
	border-color: rgba(255, 110, 136, 0.78);
}
QLineEdit#XenonInput, QPlainTextEdit#XenonTextEdit {
	background-color: @INPUT@;
	color: @TEXT@;
	border: 1px solid @BORDER@;
	border-radius: 8px;
	padding: 6px 9px;
	font-size: 12px;
	selection-background-color: @ACC@;
	selection-color: @FG@;
}
QLineEdit#XenonInput:focus, QPlainTextEdit#XenonTextEdit:focus {
	border-color: @ACC@;
}
QComboBox#XenonCombo {
	background-color: @INPUT@;
	color: @TEXT@;
	border: 1px solid @BORDER@;
	border-radius: 8px;
	padding: 5px 28px 5px 10px;
	font-size: 12px;
	min-height: 22px;
}
QComboBox#XenonCombo:hover, QComboBox#XenonCombo:focus {
	border-color: @ACC@;
}
QComboBox#XenonCombo::drop-down {
	border: none;
	width: 22px;
}
QComboBox#XenonCombo QAbstractItemView {
	background-color: @CARD@;
	color: @TEXT@;
	border: 1px solid @BORDER_STRONG@;
	selection-background-color: @ACC@;
	selection-color: @FG@;
}
QSpinBox#XenonSpin, QDoubleSpinBox#XenonSpin {
	background-color: @INPUT@;
	color: @TEXT@;
	border: 1px solid @BORDER@;
	border-radius: 8px;
	padding: 4px 8px;
	font-size: 12px;
	min-height: 22px;
}
QSpinBox#XenonSpin:focus, QDoubleSpinBox#XenonSpin:focus {
	border-color: @ACC@;
}
QCheckBox#XenonCheck {
	color: @LABEL@;
	spacing: 8px;
	font-size: 12px;
}
QCheckBox#XenonCheck::indicator {
	width: 15px;
	height: 15px;
	border: 1.5px solid @CHECK_BD@;
	border-radius: 4px;
	background-color: @INPUT@;
}
QCheckBox#XenonCheck::indicator:hover {
	border-color: @ACC@;
}
QCheckBox#XenonCheck::indicator:checked {
	border-color: @ACC@;
	background-color: @ACC@;
}
QCheckBox#XenonCheck:disabled {
	color: @DIS_FG@;
}
QSlider#XenonSlider::groove:horizontal {
	height: 5px;
	border-radius: 2.5px;
	background: @GROOVE@;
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
	background: #FFFFFF;
	border: 2px solid @ACC@;
}
QListWidget#XenonList {
	background-color: @INPUT@;
	border: 1px solid @BORDER@;
	border-radius: 9px;
	color: @TEXT@;
	font-size: 12px;
	padding: 4px;
	outline: none;
}
QListWidget#XenonList::item {
	padding: 6px 8px;
	border-radius: 6px;
}
QListWidget#XenonList::item:hover {
	background-color: @HOV_BG@;
}
QListWidget#XenonList::item:selected {
	background-color: @ACC_24@;
	border: 1px solid @ACC@;
	color: @TEXT@;
}
QTabWidget#XenonTabs::pane {
	border: 1px solid @BORDER@;
	border-radius: 10px;
	background-color: @CARD@;
	top: -1px;
}
QTabBar::tab {
	background-color: @INPUT@;
	color: @MUTED@;
	border: 1px solid @BORDER@;
	border-bottom: none;
	border-top-left-radius: 8px;
	border-top-right-radius: 8px;
	padding: 6px 11px;
	margin-right: 3px;
	font-size: 11.5px;
	font-weight: 600;
}
QTabBar::tab:hover {
	color: @TEXT@;
	background-color: @ELEV@;
}
QTabBar::tab:selected {
	color: @FG@;
	background-color: @ACC@;
	border-color: @HOVER@;
}
)");
	qss.replace(QStringLiteral("@BG@"), isDark ? QStringLiteral("#090A10") : QStringLiteral("#F3F6FB"));
	qss.replace(QStringLiteral("@CARD@"), isDark ? QStringLiteral("#12141D") : QStringLiteral("#FFFFFF"));
	qss.replace(QStringLiteral("@ELEV@"), isDark ? QStringLiteral("#191C28") : QStringLiteral("#EDF1F9"));
	qss.replace(QStringLiteral("@HOV_BG@"), isDark ? QStringLiteral("#232735") : QStringLiteral("#E2E8F4"));
	qss.replace(QStringLiteral("@INPUT@"), isDark ? QStringLiteral("#0D0F17") : QStringLiteral("#F8FAFE"));
	qss.replace(QStringLiteral("@BORDER@"), isDark ? QStringLiteral("rgba(255, 255, 255, 0.11)") : QStringLiteral("rgba(18, 28, 48, 0.13)"));
	qss.replace(QStringLiteral("@BORDER_STRONG@"), isDark ? QStringLiteral("rgba(255, 255, 255, 0.22)") : QStringLiteral("rgba(18, 28, 48, 0.24)"));
	qss.replace(QStringLiteral("@TEXT@"), isDark ? QStringLiteral("#F4F5FA") : QStringLiteral("#141824"));
	qss.replace(QStringLiteral("@LABEL@"), isDark ? QStringLiteral("#E2E5F2") : QStringLiteral("#1E2436"));
	qss.replace(QStringLiteral("@MUTED@"), isDark ? QStringLiteral("#9499AC") : QStringLiteral("#5E677E"));
	qss.replace(QStringLiteral("@DIS_FG@"), isDark ? QStringLiteral("#5C6074") : QStringLiteral("#9AA3B5"));
	qss.replace(QStringLiteral("@SCROLL@"), isDark ? QStringLiteral("#2D3244") : QStringLiteral("#C4CDDF"));
	qss.replace(QStringLiteral("@CHECK_BD@"), isDark ? QStringLiteral("#525870") : QStringLiteral("#9BA5BA"));
	qss.replace(QStringLiteral("@GROOVE@"), isDark ? QStringLiteral("#232736") : QStringLiteral("#D7DFEE"));
	qss.replace(QStringLiteral("@ACC_BADGE_FG@"), isDark ? brightHex : accHex);
	qss.replace(QStringLiteral("@DANGER_FG@"), isDark ? QStringLiteral("#FFBAC4") : QStringLiteral("#B91C3C"));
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
