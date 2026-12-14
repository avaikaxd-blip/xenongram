/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_color_picker.h"

#include "boxes/abstract_box.h"
#include "ui/layers/box_content.h"
#include "ui/widgets/buttons.h"
#include "xenongram/rust_core/xenongram_rust.h"
#include "xenongram/xenongram_box_chrome.h"
#include "xenongram/xenongram_theme.h"

#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtGui/QColor>
#include <QtGui/QImage>
#include <QtGui/QLinearGradient>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPixmap>
#include <QtGui/QRegularExpressionValidator>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QRadioButton>
#include <QtWidgets/QSlider>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>

namespace Xenongram {
namespace {

void DrawDarkCheckerboard(QPainter &p, const QRect &rect, int cell = 6) {
	p.save();
	p.setClipRect(rect);
	const QColor c1(22, 23, 33);
	const QColor c2(32, 34, 48);
	for (int y = rect.top(); y <= rect.bottom(); y += cell) {
		const int row = (y - rect.top()) / cell;
		for (int x = rect.left(); x <= rect.right(); x += cell) {
			const int col = (x - rect.left()) / cell;
			p.fillRect(x, y, cell, cell, ((row + col) & 1) ? c2 : c1);
		}
	}
	p.restore();
}

[[nodiscard]] QString ColorToHex(const QColor &c, bool includeAlpha) {
	if (includeAlpha && c.alpha() < 255) {
		return QStringLiteral("#%1%2%3%4")
			.arg(c.alpha(), 2, 16, QLatin1Char('0'))
			.arg(c.red(), 2, 16, QLatin1Char('0'))
			.arg(c.green(), 2, 16, QLatin1Char('0'))
			.arg(c.blue(), 2, 16, QLatin1Char('0'))
			.toUpper();
	}
	return QStringLiteral("#%1%2%3")
		.arg(c.red(), 2, 16, QLatin1Char('0'))
		.arg(c.green(), 2, 16, QLatin1Char('0'))
		.arg(c.blue(), 2, 16, QLatin1Char('0'))
		.toUpper();
}

class SvPlaneWidget final : public QWidget {
public:
	explicit SvPlaneWidget(QWidget *parent = nullptr) : QWidget(parent) {
		setFixedSize(224, 200);
		setCursor(Qt::CrossCursor);
	}

	void setHsv(int hue, int sat, int val) {
		const int h = std::clamp(hue, 0, 359);
		const int s = std::clamp(sat, 0, 255);
		const int v = std::clamp(val, 0, 255);
		if (h != _hue) {
			_hue = h;
			rebuildCache();
		}
		if (s != _sat || v != _val) {
			_sat = s;
			_val = v;
			update();
		}
	}

	void setChangedCallback(std::function<void(int, int)> cb) {
		_onChanged = std::move(cb);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		if (_cache.isNull()) {
			rebuildCache();
		}
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRect r = rect().adjusted(1, 1, -1, -1);
		QPainterPath clip;
		clip.addRoundedRect(QRectF(r), 8, 8);
		p.save();
		p.setClipPath(clip);
		p.drawImage(r, _cache);
		p.restore();

		const double sx = r.left() + (_sat / 255.0) * std::max(1, r.width() - 1);
		const double sy = r.top() + (1.0 - (_val / 255.0)) * std::max(1, r.height() - 1);
		p.setPen(QPen(QColor(0, 0, 0, 200), 2.5));
		p.drawEllipse(QPointF(sx, sy), 6.5, 6.5);
		p.setPen(QPen(QColor(255, 255, 255, 240), 1.6));
		p.drawEllipse(QPointF(sx, sy), 5.5, 5.5);

		p.setPen(QPen(QColor(255, 255, 255, 42), 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			_dragging = true;
			pickAt(e->position());
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_dragging && (e->buttons() & Qt::LeftButton)) {
			pickAt(e->position());
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			_dragging = false;
		}
	}

private:
	void rebuildCache() {
		const int w = std::max(16, width() - 2);
		const int h = std::max(16, height() - 2);
		QImage img(w, h, QImage::Format_RGB32);
		if (!xg_render_hsv_square_argb32(
				img.bits(),
				int32_t(w),
				int32_t(h),
				int32_t(img.bytesPerLine()),
				int32_t(_hue))) {
			for (int y = 0; y < h; ++y) {
				const int val = std::clamp(qRound((1.0 - double(y) / std::max(1, h - 1)) * 255.0), 0, 255);
				QRgb *line = reinterpret_cast<QRgb*>(img.scanLine(y));
				for (int x = 0; x < w; ++x) {
					const int sat = std::clamp(qRound((double(x) / std::max(1, w - 1)) * 255.0), 0, 255);
					line[x] = QColor::fromHsv(_hue, sat, val).rgb();
				}
			}
		}
		_cache = std::move(img);
	}

	void pickAt(const QPointF &pos) {
		const QRect r = rect().adjusted(1, 1, -1, -1);
		const double nx = std::clamp((pos.x() - r.left()) / std::max(1, r.width() - 1), 0.0, 1.0);
		const double ny = std::clamp((pos.y() - r.top()) / std::max(1, r.height() - 1), 0.0, 1.0);
		_sat = std::clamp(qRound(nx * 255.0), 0, 255);
		_val = std::clamp(qRound((1.0 - ny) * 255.0), 0, 255);
		update();
		if (_onChanged) {
			_onChanged(_sat, _val);
		}
	}

	int _hue = 0;
	int _sat = 255;
	int _val = 255;
	bool _dragging = false;
	QImage _cache;
	std::function<void(int, int)> _onChanged;
};

class HueStripWidget final : public QWidget {
public:
	explicit HueStripWidget(QWidget *parent = nullptr) : QWidget(parent) {
		setFixedSize(26, 200);
		setCursor(Qt::PointingHandCursor);
	}

	void setHue(int hue) {
		const int clamped = std::clamp(hue, 0, 359);
		if (clamped != _hue) {
			_hue = clamped;
			update();
		}
	}

	void setChangedCallback(std::function<void(int)> cb) {
		_onChanged = std::move(cb);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		if (_cache.isNull()) {
			const int w = std::max(8, width() - 4);
			const int h = std::max(16, height() - 2);
			QImage img(w, h, QImage::Format_RGB32);
			for (int y = 0; y < h; ++y) {
				const int hue = std::clamp(qRound((double(y) / std::max(1, h - 1)) * 359.0), 0, 359);
				const QRgb rgb = QColor::fromHsv(hue, 255, 255).rgb();
				QRgb *line = reinterpret_cast<QRgb*>(img.scanLine(y));
				std::fill_n(line, w, rgb);
			}
			_cache = std::move(img);
		}
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRect r = rect().adjusted(2, 1, -2, -1);
		QPainterPath clip;
		clip.addRoundedRect(QRectF(r), 6, 6);
		p.save();
		p.setClipPath(clip);
		p.drawImage(r, _cache);
		p.restore();

		const double py = r.top() + (_hue / 359.0) * std::max(1, r.height() - 1);
		p.setPen(QPen(QColor(255, 255, 255, 235), 2.0));
		p.setBrush(QColor::fromHsv(_hue, 255, 255));
		p.drawRoundedRect(QRectF(1.0, py - 3.5, width() - 2.0, 7.0), 3.5, 3.5);
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			_dragging = true;
			pickAt(e->position().y());
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		if (_dragging && (e->buttons() & Qt::LeftButton)) {
			pickAt(e->position().y());
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			_dragging = false;
		}
	}

private:
	void pickAt(double y) {
		const QRect r = rect().adjusted(2, 1, -2, -1);
		const double ny = std::clamp((y - r.top()) / std::max(1, r.height() - 1), 0.0, 1.0);
		_hue = std::clamp(qRound(ny * 359.0), 0, 359);
		update();
		if (_onChanged) {
			_onChanged(_hue);
		}
	}

	int _hue = 0;
	bool _dragging = false;
	QImage _cache;
	std::function<void(int)> _onChanged;
};

class ColorPreviewSwatch final : public QWidget {
public:
	explicit ColorPreviewSwatch(QWidget *parent = nullptr) : QWidget(parent) {
		setFixedSize(72, 42);
	}

	void setColor(const QColor &c) {
		_color = c;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRect r = rect().adjusted(1, 1, -1, -1);
		QPainterPath path;
		path.addRoundedRect(QRectF(r), 8, 8);
		p.save();
		p.setClipPath(path);
		DrawDarkCheckerboard(p, r, 6);
		p.fillRect(r, _color);
		p.restore();
		p.setPen(QPen(QColor(255, 255, 255, 64), 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
	}

private:
	QColor _color = QColor(200, 30, 58, 255);
};

class ObsidianColorBox final : public Ui::BoxContent {
public:
	ObsidianColorBox(
		QWidget *parent,
		const QColor &color1,
		const QColor &color2,
		bool dualMode,
		bool editSecondary,
		bool withAlpha,
		const QString &title,
		std::function<void(DualColorPickResult)> onAccepted)
	: Ui::BoxContent()
	, _c1(color1.isValid() ? color1 : Xenongram::Theme::CurrentAccentPalette().primary)
	, _c2(color2.isValid() ? color2 : Qt::white)
	, _dualMode(dualMode)
	, _editingSecondary(dualMode && editSecondary)
	, _withAlpha(dualMode || withAlpha)
	, _title(title.isEmpty() ? QStringLiteral("Палитра Xenongram") : title)
	, _onAccepted(std::move(onAccepted)) {
	}

protected:
	void prepare() override {
		setStyle(_styles.box);
		setNoContentMargin(true);
		setTitle(rpl::single(_title));

		auto closeBtn = object_ptr<XenonModalCloseButton>(this);
		closeBtn->setClickedCallback([=] {
			closeBox();
		});
		addTopButton(std::move(closeBtn));

		const auto pal = Xenongram::Theme::CurrentAccentPalette();
		const QString accHex = pal.primary.name(QColor::HexRgb);
		const QString hovHex = pal.hover.name(QColor::HexRgb);
		const QString fgHex = pal.contrastFg.name(QColor::HexRgb);

		auto *content = new QWidget(this);
		content->setObjectName(QStringLiteral("XenonStudioRoot"));
		ApplyObsidianDarkPalette(content);
		const bool isDark = Xenongram::Theme::IsDarkPalette();
		content->setStyleSheet(StudioModalStyleSheet() + QStringLiteral(
			"QFrame#XgPickerCard { background-color: %2; border: 1px solid %3; border-radius: 12px; }"
			"QLabel { color: %4; font-size: 12px; background: transparent; }"
			"QRadioButton { color: %5; font-size: 12px; spacing: 6px; }"
			"QRadioButton::indicator { width: 14px; height: 14px; border-radius: 7px; border: 1.5px solid %6; background: %7; }"
			"QRadioButton::indicator:checked { border-color: %1; background: %1; }"
		).arg(
			accHex,
			isDark ? QStringLiteral("#12141D") : QStringLiteral("#FFFFFF"),
			isDark ? QStringLiteral("rgba(255,255,255,0.11)") : QStringLiteral("rgba(18,28,48,0.13)"),
			isDark ? QStringLiteral("#D4D6E4") : QStringLiteral("#252D40"),
			isDark ? QStringLiteral("#E8EAF4") : QStringLiteral("#141824"),
			isDark ? QStringLiteral("#525870") : QStringLiteral("#9BA5BA"),
			isDark ? QStringLiteral("#0D0F17") : QStringLiteral("#F8FAFE")));

		auto *outer = new QVBoxLayout(content);
		outer->setContentsMargins(12, 4, 12, 8);

		auto *card = new QFrame(content);
		card->setObjectName(QStringLiteral("XgPickerCard"));
		auto *root = new QVBoxLayout(card);
		root->setContentsMargins(14, 12, 14, 12);
		root->setSpacing(10);

		if (_dualMode) {
			auto *slotRow = new QHBoxLayout();
			slotRow->setSpacing(10);
			_radio1 = new QRadioButton(QStringLiteral("Цвет 1 (основной)"), card);
			_radio2 = new QRadioButton(QStringLiteral("Цвет 2 (фон / ПКМ)"), card);
			auto *grp = new QButtonGroup(card);
			grp->addButton(_radio1);
			grp->addButton(_radio2);
			_radio1->setChecked(!_editingSecondary);
			_radio2->setChecked(_editingSecondary);
			slotRow->addWidget(_radio1);
			slotRow->addWidget(_radio2);
			slotRow->addStretch();
			root->addLayout(slotRow);
		}

		auto *mainRow = new QHBoxLayout();
		mainRow->setSpacing(10);

		_svPlane = new SvPlaneWidget(card);
		_hueStrip = new HueStripWidget(card);
		mainRow->addWidget(_svPlane);
		mainRow->addWidget(_hueStrip);

		auto *sideCol = new QVBoxLayout();
		sideCol->setSpacing(8);

		auto *topPreview = new QHBoxLayout();
		_swatch = new ColorPreviewSwatch(card);
		topPreview->addWidget(_swatch);

		auto *hexCol = new QVBoxLayout();
		hexCol->setSpacing(4);
		auto *hexLbl = new QLabel(QStringLiteral("HEX"), card);
		_hexEdit = new QLineEdit(card);
		_hexEdit->setObjectName(QStringLiteral("XenonInput"));
		_hexEdit->setFixedWidth(108);
		_hexEdit->setMaxLength(9);
		_hexEdit->setValidator(new QRegularExpressionValidator(
			QRegularExpression(QStringLiteral("^#?[0-9A-Fa-f]{0,8}$")),
			_hexEdit));
		hexCol->addWidget(hexLbl);
		hexCol->addWidget(_hexEdit);
		topPreview->addLayout(hexCol);
		topPreview->addStretch();
		sideCol->addLayout(topPreview);

		auto *grid = new QGridLayout();
		grid->setHorizontalSpacing(6);
		grid->setVerticalSpacing(5);

		const auto makeSpin = [&](int minV, int maxV) {
			auto *s = new QSpinBox(card);
			s->setObjectName(QStringLiteral("XenonSpin"));
			s->setRange(minV, maxV);
			s->setButtonSymbols(QAbstractSpinBox::NoButtons);
			s->setFixedWidth(56);
			return s;
		};
		_spinR = makeSpin(0, 255);
		_spinG = makeSpin(0, 255);
		_spinB = makeSpin(0, 255);
		_spinH = makeSpin(0, 359);
		_spinS = makeSpin(0, 255);
		_spinV = makeSpin(0, 255);

		grid->addWidget(new QLabel(QStringLiteral("R"), card), 0, 0);
		grid->addWidget(_spinR, 0, 1);
		grid->addWidget(new QLabel(QStringLiteral("H"), card), 0, 2);
		grid->addWidget(_spinH, 0, 3);
		grid->addWidget(new QLabel(QStringLiteral("G"), card), 1, 0);
		grid->addWidget(_spinG, 1, 1);
		grid->addWidget(new QLabel(QStringLiteral("S"), card), 1, 2);
		grid->addWidget(_spinS, 1, 3);
		grid->addWidget(new QLabel(QStringLiteral("B"), card), 2, 0);
		grid->addWidget(_spinB, 2, 1);
		grid->addWidget(new QLabel(QStringLiteral("V"), card), 2, 2);
		grid->addWidget(_spinV, 2, 3);
		sideCol->addLayout(grid);

		if (_withAlpha) {
			auto *alphaRow = new QHBoxLayout();
			alphaRow->setSpacing(6);
			alphaRow->addWidget(new QLabel(QStringLiteral("A"), card));
			_alphaSlider = new QSlider(Qt::Horizontal, card);
			_alphaSlider->setObjectName(QStringLiteral("XenonSlider"));
			_alphaSlider->setRange(0, 255);
			_spinA = makeSpin(0, 255);
			alphaRow->addWidget(_alphaSlider, 1);
			alphaRow->addWidget(_spinA);
			sideCol->addLayout(alphaRow);
		}

		// Curated quick swatches row (wraps cleanly)
		auto *quickRow = new XenonFlowLayout(5, 5);
		const std::array<QColor, 8> quickColors = {
			pal.primary,
			pal.bright,
			QColor(0xF5, 0xF5, 0xFA),
			QColor(0x0E, 0x10, 0x18),
			QColor(0x38, 0xBD, 0xF8),
			QColor(0x22, 0xC5, 0x5E),
			QColor(0xF5, 0x9E, 0x0B),
			QColor(0xA8, 0x55, 0xF7),
		};
		for (const auto &qc : quickColors) {
			auto *qb = new QPushButton(card);
			qb->setFixedSize(20, 20);
			qb->setCursor(Qt::PointingHandCursor);
			qb->setStyleSheet(QStringLiteral(
				"QPushButton { background: %1; border-radius: 5px; padding: 0; border: 1px solid rgba(255,255,255,0.24); }"
				"QPushButton:hover { border-color: #FFFFFF; }")
				.arg(qc.name(QColor::HexRgb)));
			QObject::connect(qb, &QPushButton::clicked, this, [this, qc] {
				QColor c = qc;
				c.setAlpha(_alpha);
				applyExternalColor(c, true);
			});
			quickRow->addWidget(qb);
		}
		sideCol->addLayout(quickRow);
		sideCol->addStretch();

		mainRow->addLayout(sideCol);
		root->addLayout(mainRow);

		outer->addWidget(card);

		auto *wrap = new QVBoxLayout(this);
		wrap->setContentsMargins(0, 0, 0, 0);
		wrap->addWidget(content);

		// Wiring
		_svPlane->setChangedCallback([this](int s, int v) {
			_sat = s;
			_val = v;
			syncFromHsv();
		});
		_hueStrip->setChangedCallback([this](int h) {
			_hue = h;
			syncFromHsv();
		});
		if (_radio1 && _radio2) {
			QObject::connect(_radio1, &QRadioButton::toggled, this, [this](bool on) {
				if (on && _editingSecondary) {
					_editingSecondary = false;
					loadActiveSlot();
				}
			});
			QObject::connect(_radio2, &QRadioButton::toggled, this, [this](bool on) {
				if (on && !_editingSecondary) {
					_editingSecondary = true;
					loadActiveSlot();
				}
			});
		}
		const auto onRgb = [this](int) {
			if (!_updating) {
				applyExternalColor(QColor(_spinR->value(), _spinG->value(), _spinB->value(), _alpha), true);
			}
		};
		QObject::connect(_spinR, qOverload<int>(&QSpinBox::valueChanged), this, onRgb);
		QObject::connect(_spinG, qOverload<int>(&QSpinBox::valueChanged), this, onRgb);
		QObject::connect(_spinB, qOverload<int>(&QSpinBox::valueChanged), this, onRgb);

		const auto onHsv = [this](int) {
			if (!_updating) {
				_hue = _spinH->value();
				_sat = _spinS->value();
				_val = _spinV->value();
				syncFromHsv();
			}
		};
		QObject::connect(_spinH, qOverload<int>(&QSpinBox::valueChanged), this, onHsv);
		QObject::connect(_spinS, qOverload<int>(&QSpinBox::valueChanged), this, onHsv);
		QObject::connect(_spinV, qOverload<int>(&QSpinBox::valueChanged), this, onHsv);

		if (_alphaSlider && _spinA) {
			QObject::connect(_alphaSlider, &QSlider::valueChanged, this, [this](int a) {
				if (!_updating) {
					_alpha = a;
					syncFromHsv();
				}
			});
			QObject::connect(_spinA, qOverload<int>(&QSpinBox::valueChanged), this, [this](int a) {
				if (!_updating) {
					_alpha = a;
					syncFromHsv();
				}
			});
		}

		QObject::connect(_hexEdit, &QLineEdit::textEdited, this, [this](const QString &t) {
			if (_updating) {
				return;
			}
			QString clean = t.trimmed();
			if (!clean.startsWith(QLatin1Char('#'))) {
				clean.prepend(QLatin1Char('#'));
			}
			if (clean.size() != 7 && clean.size() != 9) {
				return;
			}
			QColor c(clean);
			if (c.isValid()) {
				if (clean.size() == 7) {
					c.setAlpha(_alpha);
				}
				applyExternalColor(c, false);
			}
		});
		QObject::connect(_hexEdit, &QLineEdit::editingFinished, this, [this] {
			if (!_updating) {
				syncWidgetsFromState(true);
			}
		});

		addButton(
			rpl::single(QStringLiteral("Отмена")),
			[=] { closeBox(); },
			_styles.cancelButton);
		addButton(
			rpl::single(QStringLiteral("Применить")),
			[=] {
				auto cb = std::move(_onAccepted);
				const DualColorPickResult res{
					.color1 = _c1,
					.color2 = _c2,
					.editedSecondary = _editingSecondary,
				};
				closeBox();
				if (cb) {
					cb(res);
				}
			},
			_styles.primaryButton);

		loadActiveSlot();
		const int h = 264 + (_withAlpha ? 28 : 0) + (_dualMode ? 32 : 0);
		setDimensions(556, h, true);
	}

private:
	void loadActiveSlot() {
		applyExternalColor(_editingSecondary ? _c2 : _c1, true);
	}

	void applyExternalColor(const QColor &c, bool updateHex) {
		QColor valid = c.isValid() ? c.toRgb() : QColor(200, 30, 58, 255);
		if (!_withAlpha) {
			valid.setAlpha(255);
		}
		int h = 0, s = 0, v = 0;
		valid.getHsv(&h, &s, &v);
		if (h >= 0) {
			_hue = h;
		}
		_sat = std::clamp(s, 0, 255);
		_val = std::clamp(v, 0, 255);
		_alpha = _withAlpha ? std::clamp(valid.alpha(), 0, 255) : 255;
		if (_editingSecondary) {
			_c2 = valid;
		} else {
			_c1 = valid;
		}
		syncWidgetsFromState(updateHex);
	}

	void syncFromHsv() {
		QColor c = QColor::fromHsv(_hue, _sat, _val, _withAlpha ? _alpha : 255).toRgb();
		if (_editingSecondary) {
			_c2 = c;
		} else {
			_c1 = c;
		}
		syncWidgetsFromState(true);
	}

	void syncWidgetsFromState(bool updateHex) {
		_updating = true;
		const QColor active = _editingSecondary ? _c2 : _c1;
		_svPlane->setHsv(_hue, _sat, _val);
		_hueStrip->setHue(_hue);
		_swatch->setColor(active);
		_spinR->setValue(active.red());
		_spinG->setValue(active.green());
		_spinB->setValue(active.blue());
		_spinH->setValue(_hue);
		_spinS->setValue(_sat);
		_spinV->setValue(_val);
		if (_alphaSlider && _spinA) {
			_alphaSlider->setValue(_alpha);
			_spinA->setValue(_alpha);
		}
		if (updateHex) {
			_hexEdit->setText(ColorToHex(active, _withAlpha));
		}
		_updating = false;
	}

	QColor _c1;
	QColor _c2;
	bool _dualMode = false;
	bool _editingSecondary = false;
	bool _withAlpha = false;
	QString _title;
	std::function<void(DualColorPickResult)> _onAccepted;
	XenonModalStyles _styles;
	int _hue = 0;
	int _sat = 255;
	int _val = 255;
	int _alpha = 255;
	bool _updating = false;

	QRadioButton *_radio1 = nullptr;
	QRadioButton *_radio2 = nullptr;
	SvPlaneWidget *_svPlane = nullptr;
	HueStripWidget *_hueStrip = nullptr;
	ColorPreviewSwatch *_swatch = nullptr;
	QLineEdit *_hexEdit = nullptr;
	QSpinBox *_spinR = nullptr;
	QSpinBox *_spinG = nullptr;
	QSpinBox *_spinB = nullptr;
	QSpinBox *_spinH = nullptr;
	QSpinBox *_spinS = nullptr;
	QSpinBox *_spinV = nullptr;
	QSlider *_alphaSlider = nullptr;
	QSpinBox *_spinA = nullptr;
};

} // namespace

void PickObsidianColorAsync(
		const QColor &initial,
		const QString &title,
		bool withAlpha,
		std::function<void(QColor)> done) {
	Ui::show(
		Box<ObsidianColorBox>(
			initial,
			initial,
			false,
			false,
			withAlpha,
			title,
			[done = std::move(done)](DualColorPickResult res) {
				if (done && res.color1.isValid()) {
					done(res.color1);
				}
			}),
		Ui::LayerOption::KeepOther);
}

void PickObsidianDualColorsAsync(
		const QColor &color1,
		const QColor &color2,
		bool editSecondaryInitially,
		const QString &title,
		std::function<void(DualColorPickResult)> done) {
	Ui::show(
		Box<ObsidianColorBox>(
			color1,
			color2,
			true,
			editSecondaryInitially,
			true,
			title,
			std::move(done)),
		Ui::LayerOption::KeepOther);
}

} // namespace Xenongram
