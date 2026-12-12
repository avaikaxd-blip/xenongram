/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_paint_box.h"

#include "boxes/abstract_box.h"
#include "core/file_utilities.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/box_content.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "xenongram/xenongram_box_chrome.h"
#include "xenongram/xenongram_color_picker.h"
#include "xenongram/xenongram_ram_optimizer.h"
#include "xenongram/xenongram_theme.h"

#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QBrush>
#include <QtGui/QColor>
#include <QtGui/QEnterEvent>
#include <QtGui/QFont>
#include <QtGui/QFontMetrics>
#include <QtGui/QIcon>
#include <QtGui/QImage>
#include <QtGui/QKeyEvent>
#include <QtGui/QKeySequence>
#include <QtGui/QLinearGradient>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QPixmap>
#include <QtGui/QRgb>
#include <QtGui/QShortcut>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QAbstractSpinBox>
#include <QtWidgets/QApplication>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QRadioButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <random>
#include <utility>
#include <vector>

namespace {

void ShowObsidianNotice(
		QWidget *parent,
		const QString &title,
		const QString &text,
		bool isError) {
	(void)parent;
	(void)isError;
	Ui::show(
		Ui::MakeInformBox(title + QStringLiteral("\n\n") + text),
		Ui::LayerOption::KeepOther);
}

enum class PaintTool {
	Pencil,
	Brush,
	Airbrush,
	Eraser,
	Fill,
	Eyedropper,
	Line,
	Rect,
	RoundedRect,
	Ellipse,
	Text,
};

enum class ShapeFillMode {
	Outline,
	Fill,
	OutlineAndFill,
};

enum class BrushShape {
	Round,
	Square,
};

struct ToolDescriptor {
	PaintTool tool;
	const char *nameUtf8;
	const char *tooltipUtf8;
};

constexpr int kMaxUndoSteps = 40;
constexpr int kCanvasPadding = 10;
constexpr int kCustomSwatchCount = 14;
constexpr std::array<double, 6> kZoomLevels = { 0.5, 1.0, 1.5, 2.0, 3.0, 4.0 };

constexpr std::array<ToolDescriptor, 11> kToolDescriptors = { {
	{ PaintTool::Pencil, "Карандаш", "Карандаш (1–8 px) — чёткая пиксельная линия" },
	{ PaintTool::Brush, "Кисть", "Кисть (2–64 px) — гладкое сглаженное рисование" },
	{ PaintTool::Airbrush, "Распылитель", "Распылитель — аэрозольное распыление при удержании" },
	{ PaintTool::Eraser, "Ластик", "Ластик — стирание до прозрачности или в Цвет 2" },
	{ PaintTool::Fill, "Заливка", "Заливка — быстрая заливка области с допуском" },
	{ PaintTool::Eyedropper, "Пипетка", "Пипетка — ЛКМ: Цвет 1, ПКМ: Цвет 2" },
	{ PaintTool::Line, "Линия", "Линия (Shift — шаг 45°)" },
	{ PaintTool::Rect, "Прямоугольник", "Прямоугольник (Shift — квадрат)" },
	{ PaintTool::RoundedRect, "Скруглённый прямоугольник", "Скруглённый прямоугольник (Shift — квадрат)" },
	{ PaintTool::Ellipse, "Овал / Эллипс", "Овал / Эллипс (Shift — круг)" },
	{ PaintTool::Text, "Текст", "Текст — клик по холсту для ввода надписи" },
} };

constexpr std::array<QRgb, 28> kClassicMsPaintColors = {
	// Top row (dark & rich classic tones)
	0xFF000000u, 0xFF808080u, 0xFF800000u, 0xFF808000u,
	0xFF008000u, 0xFF008080u, 0xFF000080u, 0xFF800080u,
	0xFF808040u, 0xFF004040u, 0xFF0080FFu, 0xFF004080u,
	0xFF4000FFu, 0xFF804000u,
	// Bottom row (bright & pastel classic tones)
	0xFFFFFFFFu, 0xFFC0C0C0u, 0xFFFF0000u, 0xFFFFFF00u,
	0xFF00FF00u, 0xFF00FFFFu, 0xFF0000FFu, 0xFFFF00FFu,
	0xFFFFFF80u, 0xFF00FF80u, 0xFF80FFFFu, 0xFF8080FFu,
	0xFFFF0080u, 0xFFFF8040u,
};

[[nodiscard]] QString ToolDisplayName(PaintTool tool) {
	for (const auto &desc : kToolDescriptors) {
		if (desc.tool == tool) {
			return QString::fromUtf8(desc.nameUtf8);
		}
	}
	return QStringLiteral("Инструмент");
}

[[nodiscard]] bool IsShapeTool(PaintTool tool) {
	return tool == PaintTool::Line
		|| tool == PaintTool::Rect
		|| tool == PaintTool::RoundedRect
		|| tool == PaintTool::Ellipse;
}

[[nodiscard]] QPixmap CreateCheckerPixmap(int cellSize = 8) {
	const int tile = cellSize * 2;
	QPixmap pix(tile, tile);
	pix.fill(QColor(19, 20, 29));
	QPainter p(&pix);
	const QColor altCell(28, 30, 42);
	p.fillRect(0, cellSize, cellSize, cellSize, altCell);
	p.fillRect(cellSize, 0, cellSize, cellSize, altCell);
	return pix;
}

void DrawCheckeredColor(
		QPainter &p,
		const QRect &rect,
		const QColor &color,
		const QPixmap &checker) {
	if (!rect.isValid()) {
		return;
	}
	p.drawTiledPixmap(rect, checker);
	if (color.isValid() && color.alpha() > 0) {
		p.fillRect(rect, color);
	}
}

void DrawGlassBevel(QPainter &p, const QRect &rect, bool sunken) {
	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);
	const QColor topCol = sunken ? QColor(0, 0, 0, 140) : QColor(255, 255, 255, 58);
	const QColor botCol = sunken ? QColor(255, 255, 255, 28) : QColor(0, 0, 0, 110);
	QLinearGradient g(rect.topLeft(), rect.bottomLeft());
	g.setColorAt(0.0, topCol);
	g.setColorAt(1.0, botCol);
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QBrush(g), 1.0));
	p.drawRoundedRect(QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);
	p.restore();
}

[[nodiscard]] QString FormatColorShort(const QColor &color) {
	if (color.alpha() < 255) {
		return QStringLiteral("%1 (%2%)")
			.arg(color.name(QColor::HexRgb).toUpper())
			.arg(qRound(color.alphaF() * 100.0));
	}
	return color.name(QColor::HexRgb).toUpper();
}

[[nodiscard]] QIcon CreateToolIcon(PaintTool tool) {
	QPixmap pix(40, 40);
	pix.fill(Qt::transparent);
	pix.setDevicePixelRatio(2.0);
	QPainter p(&pix);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QColor ink(236, 239, 248);

	switch (tool) {
	case PaintTool::Pencil: {
		QPainterPath body;
		body.moveTo(5.5, 14.5);
		body.lineTo(13.5, 6.5);
		body.lineTo(16.0, 9.0);
		body.lineTo(8.0, 17.0);
		body.lineTo(4.0, 17.5);
		body.closeSubpath();
		p.setPen(QPen(ink, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(QColor(248, 204, 62));
		p.drawPath(body);
		p.setBrush(QColor(229, 108, 120));
		p.drawPolygon(QPolygonF({ { 13.5, 6.5 }, { 15.2, 4.8 }, { 17.7, 7.3 }, { 16.0, 9.0 } }));
		p.setBrush(ink);
		p.drawPolygon(QPolygonF({ { 4.0, 17.5 }, { 5.2, 14.8 }, { 6.7, 16.3 } }));
		break;
	}
	case PaintTool::Brush: {
		p.setPen(QPen(ink, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(QColor(195, 134, 62));
		p.drawPolygon(QPolygonF({ { 15.5, 3.5 }, { 17.5, 5.5 }, { 10.5, 12.5 }, { 8.5, 10.5 } }));
		QPainterPath tip;
		tip.moveTo(8.5, 10.5);
		tip.lineTo(10.5, 12.5);
		tip.quadTo(9.0, 16.5, 4.0, 17.0);
		tip.quadTo(5.5, 12.0, 8.5, 10.5);
		p.setBrush(QColor(38, 118, 212));
		p.drawPath(tip);
		break;
	}
	case PaintTool::Airbrush: {
		p.setPen(QPen(ink, 1.25));
		p.setBrush(QColor(210, 218, 230));
		p.save();
		p.translate(12.5, 12.5);
		p.rotate(-35);
		p.drawRoundedRect(QRectF(-2.8, -3.5, 5.6, 8.5), 1.2, 1.2);
		p.setBrush(QColor(220, 62, 62));
		p.drawRect(QRectF(-1.4, -5.5, 2.8, 2.0));
		p.restore();
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(20, 85, 190));
		constexpr std::array<QPointF, 8> dots = { {
			{ 4.0, 4.5 }, { 6.5, 3.8 }, { 3.5, 7.2 }, { 6.0, 6.6 },
			{ 8.2, 5.2 }, { 4.8, 9.5 }, { 7.4, 8.8 }, { 2.8, 5.5 },
		} };
		for (const auto &pt : dots) {
			p.drawEllipse(pt, 0.9, 0.9);
		}
		break;
	}
	case PaintTool::Eraser: {
		p.setPen(QPen(ink, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(QColor(242, 162, 180));
		p.drawPolygon(QPolygonF({ { 3.5, 12.5 }, { 10.5, 5.5 }, { 16.5, 8.5 }, { 9.5, 15.5 } }));
		p.setBrush(QColor(115, 176, 235));
		p.drawPolygon(QPolygonF({ { 3.5, 12.5 }, { 9.5, 15.5 }, { 9.5, 17.5 }, { 3.5, 14.5 } }));
		p.setBrush(QColor(235, 238, 242));
		p.drawPolygon(QPolygonF({ { 9.5, 15.5 }, { 16.5, 8.5 }, { 16.5, 10.5 }, { 9.5, 17.5 } }));
		break;
	}
	case PaintTool::Fill: {
		p.setPen(QPen(ink, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(QColor(205, 212, 222));
		p.drawPolygon(QPolygonF({ { 7.5, 6.0 }, { 13.0, 3.5 }, { 16.5, 10.5 }, { 11.0, 13.0 } }));
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(35, 125, 230));
		QPainterPath drop;
		drop.moveTo(7.5, 6.2);
		drop.quadTo(3.2, 10.5, 4.2, 15.5);
		drop.quadTo(5.2, 17.8, 6.6, 15.5);
		drop.quadTo(7.4, 12.0, 8.8, 9.0);
		drop.closeSubpath();
		p.drawPath(drop);
		break;
	}
	case PaintTool::Eyedropper: {
		p.setPen(QPen(ink, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(QColor(232, 240, 248));
		p.drawPolygon(QPolygonF({ { 5.0, 15.0 }, { 12.0, 8.0 }, { 13.6, 9.6 }, { 6.6, 16.6 }, { 4.0, 17.2 } }));
		p.setBrush(ink);
		p.drawPolygon(QPolygonF({ { 11.2, 7.2 }, { 15.0, 3.4 }, { 17.6, 6.0 }, { 13.8, 9.8 } }));
		break;
	}
	case PaintTool::Line: {
		p.setPen(QPen(ink, 2.0, Qt::SolidLine, Qt::RoundCap));
		p.drawLine(QPointF(4.0, 16.0), QPointF(16.0, 4.0));
		break;
	}
	case PaintTool::Rect: {
		p.setRenderHint(QPainter::Antialiasing, false);
		p.setPen(QPen(ink, 1.5));
		p.setBrush(QColor(180, 210, 245, 120));
		p.drawRect(QRect(4, 5, 12, 10));
		break;
	}
	case PaintTool::RoundedRect: {
		p.setPen(QPen(ink, 1.5));
		p.setBrush(QColor(180, 210, 245, 120));
		p.drawRoundedRect(QRectF(3.8, 5.0, 12.4, 10.0), 3.2, 3.2);
		break;
	}
	case PaintTool::Ellipse: {
		p.setPen(QPen(ink, 1.5));
		p.setBrush(QColor(180, 210, 245, 120));
		p.drawEllipse(QRectF(3.5, 5.0, 13.0, 10.0));
		break;
	}
	case PaintTool::Text: {
		QFont font(QStringLiteral("Serif"), 13, QFont::Bold);
		p.setFont(font);
		p.setPen(ink);
		p.drawText(QRect(0, 0, 20, 20), Qt::AlignCenter, QStringLiteral("A"));
		break;
	}
	}
	return QIcon(pix);
}

[[nodiscard]] QIcon CreatePaletteWheelIcon() {
	QPixmap pix(32, 32);
	pix.fill(Qt::transparent);
	pix.setDevicePixelRatio(2.0);
	QPainter p(&pix);
	p.setRenderHint(QPainter::Antialiasing, true);
	constexpr std::array<QRgb, 6> ring = {
		0xFFFF3B30u, 0xFFFFCC00u, 0xFF34C759u,
		0xFF00C7BEu, 0xFF007AFFu, 0xFFAF52DEu,
	};
	for (int i = 0; i < 6; ++i) {
		p.setPen(Qt::NoPen);
		p.setBrush(QColor::fromRgb(ring[static_cast<size_t>(i)]));
		p.drawPie(QRectF(1.5, 1.5, 13.0, 13.0), i * 60 * 16, 60 * 16);
	}
	p.setBrush(QColor(255, 255, 255));
	p.setPen(QPen(QColor(30, 34, 42), 1.0));
	p.drawEllipse(QRectF(5.5, 5.5, 5.0, 5.0));
	return QIcon(pix);
}

[[nodiscard]] QPoint SnapLineEnd(QPoint start, QPoint end, bool shift) {
	if (!shift) {
		return end;
	}
	int dx = end.x() - start.x();
	int dy = end.y() - start.y();
	const int adx = std::abs(dx);
	const int ady = std::abs(dy);
	if (adx == 0 && ady == 0) {
		return end;
	}
	// tan(22.5 deg) ~= 0.41421356
	if (ady * 1000 < adx * 414) {
		dy = 0;
	} else if (adx * 1000 < ady * 414) {
		dx = 0;
	} else {
		const int d = std::max(adx, ady);
		dx = (dx >= 0) ? d : -d;
		dy = (dy >= 0) ? d : -d;
	}
	return QPoint(start.x() + dx, start.y() + dy);
}

[[nodiscard]] QRect BuildShapeRect(QPoint start, QPoint end, bool shift) {
	if (shift) {
		const int dx = end.x() - start.x();
		const int dy = end.y() - start.y();
		const int side = std::max(std::abs(dx), std::abs(dy));
		end = QPoint(
			start.x() + ((dx >= 0) ? side : -side),
			start.y() + ((dy >= 0) ? side : -side));
	}
	return QRect(start, end).normalized();
}

void DrawShapeOnPainter(
		QPainter &p,
		PaintTool tool,
		QPoint start,
		QPoint end,
		bool shift,
		ShapeFillMode fillMode,
		int strokeWidth,
		const QColor &primaryColor,
		const QColor &secondaryColor) {
	const int width = std::max(1, strokeWidth);
	if (tool == PaintTool::Line) {
		const QPoint snapped = SnapLineEnd(start, end, shift);
		const bool axisAligned = (snapped.x() == start.x()) || (snapped.y() == start.y());
		p.setRenderHint(QPainter::Antialiasing, !axisAligned || width > 1);
		p.setPen(QPen(primaryColor, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		if (start == snapped) {
			if (width <= 1) {
				p.drawPoint(start);
			} else {
				const qreal r = width * 0.5;
				p.setPen(Qt::NoPen);
				p.setBrush(primaryColor);
				p.drawEllipse(QPointF(start), r, r);
			}
		} else {
			p.drawLine(QPointF(start), QPointF(snapped));
		}
		return;
	}

	const QRect rect = BuildShapeRect(start, end, shift);
	const bool isRect = (tool == PaintTool::Rect);
	p.setRenderHint(QPainter::Antialiasing, !isRect);

	const auto makeOutlinePen = [&]() {
		return QPen(
			primaryColor,
			width,
			Qt::SolidLine,
			isRect ? Qt::SquareCap : Qt::RoundCap,
			isRect ? Qt::MiterJoin : Qt::RoundJoin);
	};

	switch (fillMode) {
	case ShapeFillMode::Outline:
		p.setPen(makeOutlinePen());
		p.setBrush(Qt::NoBrush);
		break;
	case ShapeFillMode::Fill:
		p.setPen(Qt::NoPen);
		p.setBrush(primaryColor);
		break;
	case ShapeFillMode::OutlineAndFill:
		p.setPen(makeOutlinePen());
		p.setBrush(secondaryColor);
		break;
	}

	if (tool == PaintTool::Rect) {
		p.drawRect(rect);
	} else if (tool == PaintTool::RoundedRect) {
		const qreal minDim = static_cast<qreal>(std::min(rect.width(), rect.height()));
		const qreal radius = std::clamp(minDim * 0.22, 2.0, 26.0);
		p.drawRoundedRect(QRectF(rect), radius, radius);
	} else if (tool == PaintTool::Ellipse) {
		p.drawEllipse(QRectF(rect));
	}
}

bool FloodFillImage(QImage &image, QPoint seed, const QColor &replacement, int tolerance) {
	if (!image.rect().contains(seed)) {
		return false;
	}
	if (image.format() != QImage::Format_ARGB32_Premultiplied) {
		image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	}
	image.detach();

	const int w = image.width();
	const int h = image.height();
	const qsizetype stride = image.bytesPerLine();
	uchar *base = image.bits();

	auto rowPtr = [base, stride](int y) -> QRgb * {
		return reinterpret_cast<QRgb *>(base + static_cast<qsizetype>(y) * stride);
	};

	const QRgb seedPremul = rowPtr(seed.y())[seed.x()];
	const QRgb replPremul = qPremultiply(replacement.rgba());
	if (seedPremul == replPremul) {
		return false;
	}

	const QRgb seedUnpremul = qUnpremultiply(seedPremul);
	const int sr = qRed(seedUnpremul);
	const int sg = qGreen(seedUnpremul);
	const int sb = qBlue(seedUnpremul);
	const int sa = qAlpha(seedUnpremul);

	const auto matches = [&](QRgb px) -> bool {
		if (px == seedPremul) {
			return true;
		}
		if (tolerance <= 0) {
			return false;
		}
		const QRgb un = qUnpremultiply(px);
		const int a = qAlpha(un);
		if (sa == 0 && a == 0) {
			return true;
		}
		if (std::abs(a - sa) > tolerance) {
			return false;
		}
		if (sa == 0 || a == 0) {
			return (sa <= 8 && a <= 8);
		}
		return std::abs(qRed(un) - sr) <= tolerance
			&& std::abs(qGreen(un) - sg) <= tolerance
			&& std::abs(qBlue(un) - sb) <= tolerance;
	};

	std::vector<uint8_t> visited(static_cast<size_t>(w) * static_cast<size_t>(h), 0);
	struct SpanSeed {
		int x;
		int y;
	};
	std::deque<SpanSeed> queue;
	queue.push_back({ seed.x(), seed.y() });

	bool changed = false;

	while (!queue.empty()) {
		const SpanSeed cur = queue.front();
		queue.pop_front();
		const int y = cur.y;
		QRgb *row = rowPtr(y);
		const size_t rowOffset = static_cast<size_t>(y) * static_cast<size_t>(w);

		if (visited[rowOffset + static_cast<size_t>(cur.x)] || !matches(row[cur.x])) {
			continue;
		}

		int lx = cur.x;
		while (lx > 0
				&& !visited[rowOffset + static_cast<size_t>(lx - 1)]
				&& matches(row[lx - 1])) {
			--lx;
		}
		int rx = cur.x;
		while (rx + 1 < w
				&& !visited[rowOffset + static_cast<size_t>(rx + 1)]
				&& matches(row[rx + 1])) {
			++rx;
		}

		for (int x = lx; x <= rx; ++x) {
			if (row[x] != replPremul) {
				changed = true;
			}
			row[x] = replPremul;
			visited[rowOffset + static_cast<size_t>(x)] = 1;
		}

		for (const int ny : { y - 1, y + 1 }) {
			if (ny < 0 || ny >= h) {
				continue;
			}
			const QRgb *nrow = rowPtr(ny);
			const size_t nrowOffset = static_cast<size_t>(ny) * static_cast<size_t>(w);
			bool inSpan = false;
			for (int x = lx; x <= rx; ++x) {
				const bool match = !visited[nrowOffset + static_cast<size_t>(x)] && matches(nrow[x]);
				if (match && !inSpan) {
					queue.push_back({ x, ny });
					inSpan = true;
				} else if (!match) {
					inSpan = false;
				}
			}
		}
	}

	return changed;
}

class ActiveColorsWidget final : public QWidget {
public:
	ActiveColorsWidget(
			std::function<void(bool secondary)> onClickedSlot,
			QWidget *parent = nullptr)
		: QWidget(parent)
		, m_checker(CreateCheckerPixmap(5))
		, m_onClickedSlot(std::move(onClickedSlot)) {
		setFixedSize(56, 48);
		setCursor(Qt::PointingHandCursor);
		setToolTip(QStringLiteral(
			"Нажмите по верхнему квадрату — изменить Цвет 1 (ЛКМ)\n"
			"Нажмите по нижнему квадрату — изменить Цвет 2 (ПКМ)"));
	}

	void setColors(const QColor &primary, const QColor &secondary) {
		m_primary = primary;
		m_secondary = secondary;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setBrush(QColor(14, 15, 22));
		p.setPen(QPen(QColor(255, 255, 255, 34), 1.0));
		p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7.0, 7.0);

		const QRect secRect = secondaryRect();
		const QRect priRect = primaryRect();

		DrawCheckeredColor(p, secRect.adjusted(2, 2, -2, -2), m_secondary, m_checker);
		DrawGlassBevel(p, secRect, false);

		DrawCheckeredColor(p, priRect.adjusted(2, 2, -2, -2), m_primary, m_checker);
		DrawGlassBevel(p, priRect, false);
	}

	void mousePressEvent(QMouseEvent *event) override {
		if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton) {
			return;
		}
		const QPoint pt = event->position().toPoint();
		const bool hitSecondary = !primaryRect().contains(pt) && secondaryRect().contains(pt);
		if (m_onClickedSlot) {
			m_onClickedSlot(hitSecondary || (event->button() == Qt::RightButton));
		}
	}

private:
	[[nodiscard]] QRect primaryRect() const {
		return QRect(7, 6, 26, 24);
	}

	[[nodiscard]] QRect secondaryRect() const {
		return QRect(22, 18, 26, 24);
	}

	QPixmap m_checker;
	QColor m_primary = Qt::black;
	QColor m_secondary = Qt::white;
	std::function<void(bool)> m_onClickedSlot;
};

class SwatchWidget final : public QWidget {
public:
	SwatchWidget(
			const QColor &color,
			std::function<void(const QColor &, bool secondary)> onPick,
			QWidget *parent = nullptr)
		: QWidget(parent)
		, m_color(color)
		, m_checker(CreateCheckerPixmap(4))
		, m_onPick(std::move(onPick)) {
		setFixedSize(20, 20);
		updateTooltip();
	}

	void setColor(const QColor &color) {
		m_color = color;
		updateTooltip();
		update();
	}

	[[nodiscard]] QColor color() const {
		return m_color;
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		if (!m_color.isValid()) {
			p.setBrush(QColor(18, 20, 28));
			p.setPen(QPen(QColor(255, 255, 255, 24), 1.0));
			p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);
			p.setPen(QPen(QColor(145, 150, 168, 120), 1.0, Qt::DotLine));
			p.drawRect(rect().adjusted(4, 4, -5, -5));
			return;
		}
		DrawCheckeredColor(p, rect().adjusted(2, 2, -2, -2), m_color, m_checker);
		DrawGlassBevel(p, rect().adjusted(0, 0, -1, -1), true);
	}

	void mousePressEvent(QMouseEvent *event) override {
		if (!m_color.isValid() || !m_onPick) {
			return;
		}
		if (event->button() == Qt::LeftButton) {
			m_onPick(m_color, false);
		} else if (event->button() == Qt::RightButton) {
			m_onPick(m_color, true);
		}
	}

private:
	void updateTooltip() {
		if (!m_color.isValid()) {
			setCursor(Qt::ArrowCursor);
			setToolTip(QStringLiteral("Пустой слот (добавится после выбора в палитре RGB/HSV)"));
		} else {
			setCursor(Qt::PointingHandCursor);
			setToolTip(QStringLiteral("%1 — ЛКМ: Цвет 1, ПКМ: Цвет 2")
				.arg(FormatColorShort(m_color)));
		}
	}

	QColor m_color;
	QPixmap m_checker;
	std::function<void(const QColor &, bool)> m_onPick;
};

class BrushSizePreview final : public QWidget {
public:
	explicit BrushSizePreview(QWidget *parent = nullptr)
		: QWidget(parent) {
		setFixedSize(30, 30);
	}

	void setState(int size, PaintTool tool, BrushShape shape, const QColor &color) {
		m_size = size;
		m_tool = tool;
		m_shape = shape;
		m_color = color;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setBrush(QColor(14, 15, 22));
		p.setPen(QPen(QColor(255, 255, 255, 32), 1.0));
		p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);

		int displaySize = m_size;
		if (m_tool == PaintTool::Pencil) {
			displaySize = std::clamp(m_size, 1, 8);
		} else if (m_tool == PaintTool::Brush || m_tool == PaintTool::Eraser) {
			displaySize = std::clamp(m_size, 2, 64);
		}
		const qreal previewD = std::clamp(static_cast<qreal>(displaySize), 2.0, 24.0);
		const QPointF center(width() * 0.5, height() * 0.5);

		if (m_tool == PaintTool::Eraser) {
			p.setPen(QPen(QColor(235, 238, 246, 200), 1.0));
			p.setBrush(QColor(40, 44, 58));
			p.drawRect(QRectF(center.x() - previewD * 0.5, center.y() - previewD * 0.5, previewD, previewD));
		} else if (m_tool == PaintTool::Brush && m_shape == BrushShape::Square) {
			p.setPen(Qt::NoPen);
			p.setBrush((m_color.alpha() > 20) ? m_color : QColor(232, 235, 245));
			p.drawRect(QRectF(center.x() - previewD * 0.5, center.y() - previewD * 0.5, previewD, previewD));
		} else {
			p.setPen(Qt::NoPen);
			p.setBrush((m_color.alpha() > 20) ? m_color : QColor(232, 235, 245));
			p.drawEllipse(center, previewD * 0.5, previewD * 0.5);
		}
	}

private:
	int m_size = 6;
	PaintTool m_tool = PaintTool::Brush;
	BrushShape m_shape = BrushShape::Round;
	QColor m_color = Qt::black;
};

class PaintCanvas final : public QWidget {
public:
	struct Callbacks {
		std::function<void()> onHistoryChanged;
		std::function<void(QPoint, bool inside)> onCursorMoved;
		std::function<void(const QColor &, bool secondary)> onEyedropColor;
		std::function<void(double)> onZoomChanged;
	};

	PaintCanvas(QSize canvasSize, const QImage &initialImage, Callbacks callbacks, QWidget *parent = nullptr)
		: QWidget(parent)
		, m_callbacks(std::move(callbacks))
		, m_checker(CreateCheckerPixmap(10))
		, m_rng(std::random_device{}()) {
		setFocusPolicy(Qt::StrongFocus);
		setMouseTracking(true);
		setContextMenuPolicy(Qt::NoContextMenu);

		const QSize safeSize(
			(canvasSize.width() > 0) ? std::min(canvasSize.width(), 4096) : 680,
			(canvasSize.height() > 0) ? std::min(canvasSize.height(), 4096) : 320);

		m_image = QImage(safeSize, QImage::Format_ARGB32_Premultiplied);
		m_image.fill(Qt::transparent);

		if (!initialImage.isNull()) {
			const QImage converted = initialImage.convertToFormat(QImage::Format_ARGB32_Premultiplied);
			if (converted.size() == safeSize) {
				m_image = converted.copy();
			} else {
				const QImage scaled = converted.scaled(
					safeSize,
					Qt::KeepAspectRatio,
					Qt::SmoothTransformation);
				QPainter p(&m_image);
				const QPoint topLeft(
					(safeSize.width() - scaled.width()) / 2,
					(safeSize.height() - scaled.height()) / 2);
				p.drawImage(topLeft, scaled);
			}
		}

		m_airbrushTimer = new QTimer(this);
		m_airbrushTimer->setInterval(25);
		connect(m_airbrushTimer, &QTimer::timeout, this, [this]() {
			if (m_drawing && m_tool == PaintTool::Airbrush) {
				sprayAt(m_lastCanvasPos);
				update();
			}
		});

		updateGeometryForZoom();
	}

	[[nodiscard]] const QImage &image() const {
		return m_image;
	}

	[[nodiscard]] QImage finalizeResultImage() {
		commitActiveText();
		return m_image;
	}

	[[nodiscard]] QSize canvasSize() const {
		return m_image.size();
	}

	[[nodiscard]] bool canUndo() const {
		return !m_undoStack.empty();
	}

	[[nodiscard]] bool canRedo() const {
		return !m_redoStack.empty();
	}

	[[nodiscard]] double zoom() const {
		return m_zoom;
	}

	[[nodiscard]] bool hasActiveTextEditor() const {
		return m_textBar && m_textBar->isVisible();
	}

	void setTool(PaintTool tool) {
		if (m_tool != tool) {
			commitActiveText();
			m_drawing = false;
			m_airbrushTimer->stop();
			m_tool = tool;
			updateCursorForTool();
			update();
		}
	}

	void setPrimaryColor(const QColor &c) {
		m_primaryColor = c;
		if (hasActiveTextEditor() && !m_textUseSecondary) {
			m_textColor = c;
			updateTextEditorAppearance();
		}
		update();
	}

	void setSecondaryColor(const QColor &c) {
		m_secondaryColor = c;
		if (hasActiveTextEditor() && m_textUseSecondary) {
			m_textColor = c;
			updateTextEditorAppearance();
		}
		update();
	}

	void setBrushSize(int size) {
		m_brushSize = std::clamp(size, 1, 64);
		update();
	}

	void setBrushShape(BrushShape shape) {
		m_brushShape = shape;
		update();
	}

	void setShapeFillMode(ShapeFillMode mode) {
		m_shapeFillMode = mode;
	}

	void setEraseToSecondary(bool enabled) {
		m_eraseToSecondary = enabled;
	}

	void setFillTolerance(int tol) {
		m_fillTolerance = std::clamp(tol, 0, 100);
	}

	void setShowQuoteFrame(bool show) {
		if (m_showQuoteFrame != show) {
			m_showQuoteFrame = show;
			update();
		}
	}

	void setTextStyle(const QString &family, int ptSize, bool bold) {
		m_textFamily = family;
		m_textSize = std::clamp(ptSize, 8, 96);
		m_textBold = bold;
		updateTextEditorAppearance();
	}

	void setZoom(double z) {
		const double clamped = std::clamp(z, kZoomLevels.front(), kZoomLevels.back());
		if (std::abs(clamped - m_zoom) > 1e-4) {
			commitActiveText();
			m_zoom = clamped;
			updateGeometryForZoom();
			update();
			if (m_callbacks.onZoomChanged) {
				m_callbacks.onZoomChanged(m_zoom);
			}
		}
	}

	void stepZoom(int delta) {
		size_t bestIdx = 1;
		double bestDiff = 1e9;
		for (size_t i = 0; i < kZoomLevels.size(); ++i) {
			const double d = std::abs(kZoomLevels[i] - m_zoom);
			if (d < bestDiff) {
				bestDiff = d;
				bestIdx = i;
			}
		}
		const int nextIdx = std::clamp(
			static_cast<int>(bestIdx) + delta,
			0,
			static_cast<int>(kZoomLevels.size()) - 1);
		setZoom(kZoomLevels[static_cast<size_t>(nextIdx)]);
	}

	void undo() {
		cancelActiveText();
		if (m_undoStack.empty()) {
			return;
		}
		m_drawing = false;
		m_airbrushTimer->stop();
		m_redoStack.push_back(Xenongram::CompressedImage::FromImage(m_image));
		const auto restored = m_undoStack.back().toImage();
		if (!restored.isNull()) {
			m_image = restored;
		}
		m_undoStack.pop_back();
		notifyHistoryChanged();
		update();
	}

	void redo() {
		cancelActiveText();
		if (m_redoStack.empty()) {
			return;
		}
		m_drawing = false;
		m_airbrushTimer->stop();
		m_undoStack.push_back(Xenongram::CompressedImage::FromImage(m_image));
		const auto restored = m_redoStack.back().toImage();
		if (!restored.isNull()) {
			m_image = restored;
		}
		m_redoStack.pop_back();
		notifyHistoryChanged();
		update();
	}

	void fillAll(const QColor &color) {
		cancelActiveText();
		pushUndo();
		m_image.fill(color);
		update();
	}

	void loadImageFitted(const QImage &loaded) {
		if (loaded.isNull()) {
			return;
		}
		cancelActiveText();
		pushUndo();
		m_image.fill(Qt::transparent);
		const QImage src = loaded.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		const QImage scaled = (src.size() == m_image.size())
			? src
			: src.scaled(m_image.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
		QPainter p(&m_image);
		const QPoint topLeft(
			(m_image.width() - scaled.width()) / 2,
			(m_image.height() - scaled.height()) / 2);
		p.drawImage(topLeft, scaled);
		update();
	}

	void cancelActiveText() {
		if (m_textBar) {
			m_textBar->hide();
			m_textInput->clear();
		}
		setFocus();
	}

	void commitActiveText() {
		if (!m_textBar || !m_textBar->isVisible()) {
			return;
		}
		const QString text = m_textInput->text();
		m_textBar->hide();
		m_textInput->clear();
		if (text.isEmpty()) {
			return;
		}
		pushUndo();
		QPainter p(&m_image);
		p.setRenderHint(QPainter::TextAntialiasing, true);
		p.setFont(currentTextFont(false));
		p.setPen(m_textColor);
		const QFontMetrics fm(p.font());
		p.drawText(
			QRectF(
				m_textAnchor.x(),
				m_textAnchor.y(),
				std::max(1000, m_image.width() - m_textAnchor.x() + 100),
				fm.height() * 2),
			Qt::AlignLeft | Qt::AlignTop | Qt::TextSingleLine,
			text);
		update();
	}

	QSize sizeHint() const override {
		return QSize(
			std::max(1, qRound(m_image.width() * m_zoom)) + 2 * kCanvasPadding,
			std::max(1, qRound(m_image.height() * m_zoom)) + 2 * kCanvasPadding);
	}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override {
		if (watched == m_textInput && event->type() == QEvent::KeyPress) {
			const auto *ke = static_cast<QKeyEvent *>(event);
			if (ke->key() == Qt::Key_Escape) {
				cancelActiveText();
				return true;
			}
		}
		return QWidget::eventFilter(watched, event);
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		const QRect sheet = canvasRect();

		// Obsidian Glass workspace background & 1px frame + accent resize handles
		p.fillRect(rect(), QColor(12, 13, 20));
		p.drawTiledPixmap(sheet, m_checker);

		if (m_drawing && IsShapeTool(m_tool)) {
			QImage preview = m_image.copy();
			QPainter pp(&preview);
			DrawShapeOnPainter(
				pp,
				m_tool,
				m_shapeStart,
				m_shapeCurrent,
				m_shiftHeld,
				m_shapeFillMode,
				effectiveStrokeWidth(),
				activeColor(),
				inactiveColor());
			pp.end();
			p.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 1.0);
			p.drawImage(sheet, preview);
		} else {
			p.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 1.0);
			p.drawImage(sheet, m_image);
		}

		// Non-destructive Quote Safe-Zone Guide Overlay
		if (m_showQuoteFrame) {
			drawQuoteOverlay(p, sheet);
		}

		// Sheet crisp border & accent corner/edge handle squares
		p.setRenderHint(QPainter::Antialiasing, false);
		p.setPen(QColor(255, 255, 255, 42));
		p.drawRect(sheet.adjusted(-1, -1, 0, 0));

		const QColor handleColor = Xenongram::Theme::CurrentAccentPalette().bright;
		const int l = sheet.left() - 3;
		const int r = sheet.right() + 1;
		const int t = sheet.top() - 3;
		const int b = sheet.bottom() + 1;
		const int cx = sheet.center().x() - 1;
		const int cy = sheet.center().y() - 1;
		for (const QPoint &pt : {
				QPoint(l, t), QPoint(cx, t), QPoint(r, t),
				QPoint(l, cy),               QPoint(r, cy),
				QPoint(l, b), QPoint(cx, b), QPoint(r, b) }) {
			p.fillRect(QRect(pt, QSize(3, 3)), handleColor);
		}

		// Brush / Eraser / Airbrush hover footprint preview
		if (m_hoverInside && !hasActiveTextEditor()) {
			drawHoverFootprint(p, sheet);
		}
	}

	void enterEvent(QEnterEvent *event) override {
		updateHover(event->position());
	}

	void leaveEvent(QEvent *) override {
		m_hoverInside = false;
		if (m_callbacks.onCursorMoved) {
			m_callbacks.onCursorMoved(QPoint(), false);
		}
		update();
	}

	void mousePressEvent(QMouseEvent *event) override {
		setFocus();
		const Qt::MouseButton btn = event->button();
		if (btn != Qt::LeftButton && btn != Qt::RightButton) {
			return;
		}
		const QPoint pt = toCanvasPoint(event->position());
		const bool inside = m_image.rect().contains(pt);
		m_shiftHeld = event->modifiers().testFlag(Qt::ShiftModifier);

		if (m_tool == PaintTool::Text) {
			if (!inside) {
				commitActiveText();
				return;
			}
			const bool useSecondary = (btn == Qt::RightButton);
			const QColor chosenColor = useSecondary ? m_secondaryColor : m_primaryColor;
			if (hasActiveTextEditor()) {
				commitActiveText();
			}
			openTextEditorAt(pt, chosenColor, useSecondary);
			return;
		}

		if (hasActiveTextEditor()) {
			commitActiveText();
		}

		if (m_tool == PaintTool::Eyedropper) {
			if (inside) {
				m_drawing = true;
				m_activeButton = btn;
				sampleColorAt(pt);
			}
			return;
		}

		if (m_tool == PaintTool::Fill) {
			if (inside) {
				m_activeButton = btn;
				pushUndo();
				if (!FloodFillImage(m_image, pt, activeColor(), m_fillTolerance)) {
					if (!m_undoStack.empty()) {
						m_undoStack.pop_back();
						notifyHistoryChanged();
					}
				} else {
					update();
				}
			}
			return;
		}

		if (IsShapeTool(m_tool)) {
			m_drawing = true;
			m_activeButton = btn;
			m_shapeStart = pt;
			m_shapeCurrent = pt;
			update();
			return;
		}

		// Freehand tools: Pencil, Brush, Airbrush, Eraser
		m_drawing = true;
		m_activeButton = btn;
		m_lastCanvasPos = pt;
		pushUndo();

		if (m_tool == PaintTool::Airbrush) {
			sprayAt(pt);
			m_airbrushTimer->start();
		} else if ((m_tool == PaintTool::Brush || m_tool == PaintTool::Pencil) && activeColor().alpha() < 255) {
			m_translucentStroke = true;
			m_strokeBase = m_image.copy();
			m_strokePath = QPainterPath(QPointF(pt));
			m_strokePath.lineTo(QPointF(pt) + QPointF(0.01, 0.0));
			renderTranslucentStroke();
		} else {
			m_translucentStroke = false;
			drawFreehandDot(pt);
		}
		update();
	}

	void mouseMoveEvent(QMouseEvent *event) override {
		updateHover(event->position());
		if (!m_drawing || !(event->buttons() & m_activeButton)) {
			return;
		}
		const QPoint pt = toCanvasPoint(event->position());
		m_shiftHeld = event->modifiers().testFlag(Qt::ShiftModifier);

		if (m_tool == PaintTool::Eyedropper) {
			if (m_image.rect().contains(pt)) {
				sampleColorAt(pt);
			}
			return;
		}

		if (IsShapeTool(m_tool)) {
			m_shapeCurrent = pt;
			update();
			return;
		}

		if (m_tool == PaintTool::Airbrush) {
			sprayAlongSegment(m_lastCanvasPos, pt);
			m_lastCanvasPos = pt;
			update();
			return;
		}

		if (m_translucentStroke) {
			m_strokePath.lineTo(QPointF(pt));
			m_lastCanvasPos = pt;
			renderTranslucentStroke();
		} else {
			drawFreehandSegment(m_lastCanvasPos, pt);
			m_lastCanvasPos = pt;
		}
		update();
	}

	void mouseReleaseEvent(QMouseEvent *event) override {
		if (!m_drawing || event->button() != m_activeButton) {
			return;
		}
		const QPoint pt = toCanvasPoint(event->position());
		m_shiftHeld = event->modifiers().testFlag(Qt::ShiftModifier);

		if (IsShapeTool(m_tool)) {
			m_shapeCurrent = pt;
			pushUndo();
			QPainter p(&m_image);
			DrawShapeOnPainter(
				p,
				m_tool,
				m_shapeStart,
				m_shapeCurrent,
				m_shiftHeld,
				m_shapeFillMode,
				effectiveStrokeWidth(),
				activeColor(),
				inactiveColor());
		}

		m_drawing = false;
		m_translucentStroke = false;
		m_strokeBase = QImage();
		m_strokePath = QPainterPath();
		m_airbrushTimer->stop();
		update();
	}

	void wheelEvent(QWheelEvent *event) override {
		if (event->modifiers().testFlag(Qt::ControlModifier)) {
			const int dy = event->angleDelta().y();
			if (dy > 0) {
				stepZoom(1);
			} else if (dy < 0) {
				stepZoom(-1);
			}
			event->accept();
			return;
		}
		QWidget::wheelEvent(event);
	}

private:
	[[nodiscard]] QRect canvasRect() const {
		return QRect(
			kCanvasPadding,
			kCanvasPadding,
			std::max(1, qRound(m_image.width() * m_zoom)),
			std::max(1, qRound(m_image.height() * m_zoom)));
	}

	[[nodiscard]] QPoint toCanvasPoint(QPointF widgetPos) const {
		return QPoint(
			static_cast<int>(std::floor((widgetPos.x() - kCanvasPadding) / m_zoom)),
			static_cast<int>(std::floor((widgetPos.y() - kCanvasPadding) / m_zoom)));
	}

	[[nodiscard]] QColor activeColor() const {
		return (m_activeButton == Qt::RightButton) ? m_secondaryColor : m_primaryColor;
	}

	[[nodiscard]] QColor inactiveColor() const {
		return (m_activeButton == Qt::RightButton) ? m_primaryColor : m_secondaryColor;
	}

	[[nodiscard]] int effectiveStrokeWidth() const {
		if (m_tool == PaintTool::Pencil) {
			return std::clamp(m_brushSize, 1, 8);
		}
		if (m_tool == PaintTool::Brush || m_tool == PaintTool::Eraser) {
			return std::clamp(m_brushSize, 2, 64);
		}
		return std::clamp(m_brushSize, 1, 64);
	}

	[[nodiscard]] QFont currentTextFont(bool scaledForZoom) const {
		QFont font(m_textFamily);
		const int pxSize = std::max(8, qRound(m_textSize * (scaledForZoom ? m_zoom : 1.0)));
		font.setPixelSize(pxSize);
		font.setBold(m_textBold);
		return font;
	}

	void updateGeometryForZoom() {
		setFixedSize(sizeHint());
		updateGeometry();
	}

	void updateCursorForTool() {
		if (m_tool == PaintTool::Text) {
			setCursor(Qt::IBeamCursor);
		} else {
			setCursor(Qt::CrossCursor);
		}
	}

	void updateHover(QPointF widgetPos) {
		const QPoint pt = toCanvasPoint(widgetPos);
		m_hoverCanvasPos = pt;
		m_hoverInside = m_image.rect().contains(pt);
		if (m_callbacks.onCursorMoved) {
			m_callbacks.onCursorMoved(pt, m_hoverInside);
		}
		update();
	}

	void pushUndo() {
		m_redoStack.clear();
		if (m_undoStack.size() >= kMaxUndoSteps) {
			m_undoStack.erase(m_undoStack.begin());
		}
		m_undoStack.push_back(Xenongram::CompressedImage::FromImage(m_image));
		notifyHistoryChanged();
	}

	void notifyHistoryChanged() {
		if (m_callbacks.onHistoryChanged) {
			m_callbacks.onHistoryChanged();
		}
	}

	void sampleColorAt(QPoint pt) {
		if (!m_image.rect().contains(pt) || !m_callbacks.onEyedropColor) {
			return;
		}
		const QColor c = m_image.pixelColor(pt);
		m_callbacks.onEyedropColor(c, m_activeButton == Qt::RightButton);
	}

	void configureFreehandPainter(QPainter &p) const {
		if (m_tool == PaintTool::Eraser) {
			p.setRenderHint(QPainter::Antialiasing, false);
			if (m_eraseToSecondary) {
				p.setCompositionMode(QPainter::CompositionMode_Source);
				p.setPen(QPen(m_secondaryColor, effectiveStrokeWidth(), Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
			} else {
				p.setCompositionMode(QPainter::CompositionMode_Clear);
				p.setPen(QPen(Qt::black, effectiveStrokeWidth(), Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
			}
			return;
		}

		if (m_tool == PaintTool::Pencil) {
			p.setRenderHint(QPainter::Antialiasing, false);
			p.setPen(QPen(activeColor(), effectiveStrokeWidth(), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			return;
		}

		p.setRenderHint(QPainter::Antialiasing, true);
		const bool square = (m_brushShape == BrushShape::Square);
		p.setPen(QPen(
			activeColor(),
			effectiveStrokeWidth(),
			Qt::SolidLine,
			square ? Qt::SquareCap : Qt::RoundCap,
			square ? Qt::MiterJoin : Qt::RoundJoin));
	}

	void drawFreehandDot(QPoint pt) {
		QPainter p(&m_image);
		configureFreehandPainter(p);
		const int w = effectiveStrokeWidth();
		if (m_tool == PaintTool::Eraser) {
			const qreal half = w * 0.5;
			p.setPen(Qt::NoPen);
			p.setBrush(m_eraseToSecondary ? QBrush(m_secondaryColor) : QBrush(Qt::black));
			p.drawRect(QRectF(pt.x() - half, pt.y() - half, w, w));
			return;
		}
		if (m_tool == PaintTool::Pencil && w <= 1) {
			p.drawPoint(pt);
			return;
		}
		const qreal half = w * 0.5;
		p.setPen(Qt::NoPen);
		p.setBrush(activeColor());
		if (m_tool == PaintTool::Brush && m_brushShape == BrushShape::Square) {
			p.drawRect(QRectF(pt.x() - half, pt.y() - half, w, w));
		} else {
			p.drawEllipse(QPointF(pt), half, half);
		}
	}

	void drawFreehandSegment(QPoint from, QPoint to) {
		if (from == to) {
			return;
		}
		QPainter p(&m_image);
		configureFreehandPainter(p);
		p.drawLine(QPointF(from), QPointF(to));
	}

	void renderTranslucentStroke() {
		m_image = m_strokeBase.copy();
		QPainter p(&m_image);
		configureFreehandPainter(p);
		p.setBrush(Qt::NoBrush);
		p.drawPath(m_strokePath);
	}

	void sprayAt(QPoint center) {
		const qreal radius = std::max(4.0, effectiveStrokeWidth() * 0.5);
		const int particles = std::clamp(qRound(radius * 1.4), 6, 48);
		constexpr double kTwoPi = 6.28318530717958647692;
		std::uniform_real_distribution<double> unit(0.0, 1.0);

		QPainter p(&m_image);
		p.setRenderHint(QPainter::Antialiasing, false);
		p.setPen(Qt::NoPen);
		p.setBrush(activeColor());
		for (int i = 0; i < particles; ++i) {
			const double r = radius * std::sqrt(unit(m_rng));
			const double theta = kTwoPi * unit(m_rng);
			const int px = qRound(center.x() + r * std::cos(theta));
			const int py = qRound(center.y() + r * std::sin(theta));
			p.drawRect(px, py, 1, 1);
		}
	}

	void sprayAlongSegment(QPoint from, QPoint to) {
		const int steps = std::max(1, std::max(std::abs(to.x() - from.x()), std::abs(to.y() - from.y())) / 4);
		for (int i = 1; i <= steps; ++i) {
			const double t = static_cast<double>(i) / static_cast<double>(steps);
			const QPoint pt(
				qRound(from.x() + (to.x() - from.x()) * t),
				qRound(from.y() + (to.y() - from.y()) * t));
			sprayAt(pt);
		}
	}

	void drawHoverFootprint(QPainter &p, const QRect &sheet) const {
		if (m_tool != PaintTool::Brush
			&& m_tool != PaintTool::Eraser
			&& m_tool != PaintTool::Airbrush
			&& m_tool != PaintTool::Pencil) {
			return;
		}
		const int w = effectiveStrokeWidth();
		if (m_tool == PaintTool::Pencil && w <= 1) {
			return;
		}
		const qreal diameter = std::max(2.0, w * m_zoom);
		const QPointF center(
			sheet.left() + (m_hoverCanvasPos.x() + 0.5) * m_zoom,
			sheet.top() + (m_hoverCanvasPos.y() + 0.5) * m_zoom);
		p.save();
		p.setClipRect(sheet);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setBrush(Qt::NoBrush);

		const bool isSquare = (m_tool == PaintTool::Eraser)
			|| (m_tool == PaintTool::Brush && m_brushShape == BrushShape::Square);
		const QRectF box(
			center.x() - diameter * 0.5,
			center.y() - diameter * 0.5,
			diameter,
			diameter);

		p.setPen(QPen(QColor(0, 0, 0, 170), 1.0));
		if (isSquare) {
			p.drawRect(box);
		} else {
			p.drawEllipse(center, diameter * 0.5, diameter * 0.5);
		}
		p.setPen(QPen(QColor(255, 255, 255, 200), 1.0, Qt::DotLine));
		if (isSquare) {
			p.drawRect(box);
		} else {
			p.drawEllipse(center, diameter * 0.5, diameter * 0.5);
		}
		p.restore();
	}

	void drawQuoteOverlay(QPainter &p, const QRect &sheet) const {
		p.save();
		p.setClipRect(sheet);
		p.setRenderHint(QPainter::Antialiasing, true);

		const bool isSquareAvatar = (m_image.width() == m_image.height());
		const QPen darkDash(QColor(15, 20, 28, 170), 2.0, Qt::DashLine);
		const QPen lightDash(QColor(95, 215, 255, 230), 1.2, Qt::DashLine);

		if (isSquareAvatar) {
			const QRectF circleRect = QRectF(sheet).adjusted(6, 6, -6, -6);
			p.setPen(darkDash);
			p.drawEllipse(circleRect);
			p.setPen(lightDash);
			p.drawEllipse(circleRect);
		} else {
			const qreal padX = std::max(10.0, 18.0 * m_zoom);
			const qreal padY = std::max(8.0, 16.0 * m_zoom);
			const QRectF safeRect = QRectF(sheet).adjusted(padX, padY, -padX, -padY);
			p.setPen(darkDash);
			p.drawRoundedRect(safeRect, 10.0 * m_zoom, 10.0 * m_zoom);
			p.setPen(lightDash);
			p.drawRoundedRect(safeRect, 10.0 * m_zoom, 10.0 * m_zoom);

			const qreal avSize = std::min(44.0 * m_zoom, safeRect.height() * 0.35);
			const QRectF avRect(safeRect.left() + 8.0, safeRect.top() + 8.0, avSize, avSize);
			p.setPen(QPen(QColor(95, 215, 255, 145), 1.0, Qt::DotLine));
			p.drawEllipse(avRect);
		}

		const QString badge = isSquareAvatar
			? QStringLiteral("Рамка аватара (круг)")
			: QStringLiteral("Безопасная зона квоты");
		QFont f(QStringLiteral("Sans"), 8, QFont::Bold);
		p.setFont(f);
		const QFontMetrics fm(f);
		const int pillW = std::min(std::max(40, sheet.width() - 12), fm.horizontalAdvance(badge) + 12);
		const QRect pillRect(
			sheet.right() - pillW - 6,
			sheet.top() + 6,
			pillW,
			fm.height() + 4);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(18, 24, 34, 185));
		p.drawRoundedRect(pillRect, 4, 4);
		p.setPen(QColor(145, 230, 255));
		p.drawText(pillRect, Qt::AlignCenter, fm.elidedText(badge, Qt::ElideRight, std::max(8, pillW - 8)));

		p.restore();
	}

	void ensureTextBar() {
		if (m_textBar) {
			return;
		}
		m_textBar = new QWidget(this);
		auto *row = new QHBoxLayout(m_textBar);
		row->setContentsMargins(0, 0, 0, 0);
		row->setSpacing(4);

		m_textInput = new QLineEdit(m_textBar);
		m_textInput->setMinimumWidth(180);
		m_textInput->setPlaceholderText(QStringLiteral("Введите текст..."));
		m_textInput->installEventFilter(this);

		const auto pal = Xenongram::Theme::CurrentAccentPalette();
		const QString accHex = pal.primary.name(QColor::HexRgb);
		const QString hovHex = pal.hover.name(QColor::HexRgb);
		const QString fgHex = pal.contrastFg.name(QColor::HexRgb);

		auto *applyBtn = new QToolButton(m_textBar);
		applyBtn->setText(QStringLiteral("✓"));
		applyBtn->setToolTip(QStringLiteral("Вставить текст (Enter)"));
		applyBtn->setFixedSize(26, 26);
		applyBtn->setStyleSheet(QStringLiteral(
			"QToolButton { background: %1; color: %3; border: 1px solid %2; "
			"border-radius: 6px; font-weight: bold; }"
			"QToolButton:hover { background: %2; }").arg(accHex, hovHex, fgHex));

		const bool isDark = Xenongram::Theme::IsDarkPalette();
		auto *cancelBtn = new QToolButton(m_textBar);
		cancelBtn->setText(QStringLiteral("✕"));
		cancelBtn->setToolTip(QStringLiteral("Отменить ввод (Esc)"));
		cancelBtn->setFixedSize(26, 26);
		cancelBtn->setStyleSheet(isDark
			? QStringLiteral(
				"QToolButton { background: #191C28; color: #EBEBF4; border: 1px solid rgba(255,255,255,0.14); border-radius: 6px; }"
				"QToolButton:hover { background: #232735; }")
			: QStringLiteral(
				"QToolButton { background: #EDF1F9; color: #141824; border: 1px solid rgba(18,28,48,0.16); border-radius: 6px; }"
				"QToolButton:hover { background: #E2E8F4; }"));

		row->addWidget(m_textInput);
		row->addWidget(applyBtn);
		row->addWidget(cancelBtn);

		connect(m_textInput, &QLineEdit::returnPressed, this, [this]() {
			commitActiveText();
		});
		connect(applyBtn, &QToolButton::clicked, this, [this]() {
			commitActiveText();
		});
		connect(cancelBtn, &QToolButton::clicked, this, [this]() {
			cancelActiveText();
		});
		m_textBar->hide();
	}

	void openTextEditorAt(QPoint canvasPos, const QColor &color, bool useSecondary) {
		ensureTextBar();
		m_textAnchor = canvasPos;
		m_textColor = color;
		m_textUseSecondary = useSecondary;
		updateTextEditorAppearance();

		const QRect sheet = canvasRect();
		const int wx = sheet.left() + qRound(canvasPos.x() * m_zoom);
		const int wy = sheet.top() + qRound(canvasPos.y() * m_zoom);
		m_textBar->adjustSize();
		const int maxX = std::max(4, width() - m_textBar->sizeHint().width() - 4);
		const int maxY = std::max(4, height() - m_textBar->sizeHint().height() - 4);
		const int clampedX = std::clamp(wx, 4, maxX);
		const int clampedY = std::clamp(wy, 4, maxY);
		m_textAnchor = QPoint(
			std::clamp(qRound((clampedX + 5 - sheet.left()) / std::max(0.05, m_zoom)), 0, std::max(0, m_image.width() - 4)),
			std::clamp(qRound((clampedY + 3 - sheet.top()) / std::max(0.05, m_zoom)), 0, std::max(0, m_image.height() - 4)));
		m_textBar->move(clampedX, clampedY);
		m_textBar->show();
		m_textInput->setFocus();
	}

	void updateTextEditorAppearance() {
		if (!m_textBar || !m_textInput) {
			return;
		}
		m_textInput->setFont(currentTextFont(true));
		const bool darkInk = (m_textColor.lightness() < 130) || (m_textColor.alpha() < 40);
		const QString bgCss = darkInk
			? QStringLiteral("rgba(250, 251, 253, 232)")
			: QStringLiteral("rgba(22, 26, 34, 224)");
		const QColor fg = (m_textColor.alpha() < 25)
			? QColor(128, 128, 128)
			: QColor(m_textColor.red(), m_textColor.green(), m_textColor.blue());
		m_textInput->setStyleSheet(QStringLiteral(
			"QLineEdit { background: %1; color: %2; border: 1px dashed #3FA9F5; "
			"border-radius: 3px; padding: 1px 4px; }")
			.arg(bgCss, fg.name()));
		m_textBar->adjustSize();
	}

	Callbacks m_callbacks;
	QImage m_image;
	QPixmap m_checker;
	std::vector<Xenongram::CompressedImage> m_undoStack;
	std::vector<Xenongram::CompressedImage> m_redoStack;

	PaintTool m_tool = PaintTool::Brush;
	ShapeFillMode m_shapeFillMode = ShapeFillMode::Outline;
	BrushShape m_brushShape = BrushShape::Round;
	QColor m_primaryColor = Qt::black;
	QColor m_secondaryColor = Qt::white;
	int m_brushSize = 6;
	int m_fillTolerance = 12;
	bool m_eraseToSecondary = false;
	bool m_showQuoteFrame = false;
	double m_zoom = 1.0;

	bool m_drawing = false;
	bool m_shiftHeld = false;
	bool m_translucentStroke = false;
	Qt::MouseButton m_activeButton = Qt::LeftButton;
	QPoint m_lastCanvasPos;
	QPoint m_shapeStart;
	QPoint m_shapeCurrent;
	QImage m_strokeBase;
	QPainterPath m_strokePath;

	QPoint m_hoverCanvasPos;
	bool m_hoverInside = false;

	QTimer *m_airbrushTimer = nullptr;
	std::mt19937 m_rng;

	QWidget *m_textBar = nullptr;
	QLineEdit *m_textInput = nullptr;
	QPoint m_textAnchor;
	QColor m_textColor = Qt::black;
	bool m_textUseSecondary = false;
	QString m_textFamily = QStringLiteral("Sans");
	int m_textSize = 24;
	bool m_textBold = false;
};

class PaintBox final : public Ui::BoxContent {
public:
	PaintBox(
			QWidget *parent,
			QSize canvasSize,
			const QImage &initialImage,
			bool allowSaveForever,
			std::function<void(QImage)> onSaveOnce,
			std::function<void(QString, QImage)> onSaveForever,
			QSize hostWindowSize)
		: Ui::BoxContent()
		, m_canvasSize(canvasSize)
		, m_initialImage(initialImage)
		, m_allowSaveForever(allowSaveForever)
		, m_onSaveOnce(std::move(onSaveOnce))
		, m_onSaveForever(std::move(onSaveForever))
		, m_hostWindowSize(hostWindowSize) {
	}

	~PaintBox() override {
		Xenongram::ScheduleMemoryTrim(true);
	}

protected:
	void prepare() override {
		const QSize safeSize(
			(m_canvasSize.width() > 0) ? std::min(m_canvasSize.width(), 4096) : 680,
			(m_canvasSize.height() > 0) ? std::min(m_canvasSize.height(), 4096) : 320);

		setStyle(m_styles.box);
		setNoContentMargin(true);
		setTitle(rpl::single(
			QStringLiteral("Xenongram · Paint (%1 × %2)")
				.arg(safeSize.width())
				.arg(safeSize.height())));

		auto closeBtn = object_ptr<Xenongram::XenonModalCloseButton>(this);
		closeBtn->setClickedCallback([=] {
			closeBox();
		});
		addTopButton(std::move(closeBtn));

		const auto pal = Xenongram::Theme::CurrentAccentPalette();
		const QString accHex = pal.primary.name(QColor::HexRgb);

		const bool isDark = Xenongram::Theme::IsDarkPalette();
		m_root = new QWidget(this);
		m_root->setObjectName(QStringLiteral("XenonStudioRoot"));
		Xenongram::ApplyObsidianDarkPalette(m_root);
		m_root->setStyleSheet(Xenongram::StudioModalStyleSheet() + QStringLiteral(
			"QLabel { color: %2; font-size: 12px; background: transparent; }"
			"QCheckBox { color: %3; font-size: 11px; spacing: 6px; }"
			"QCheckBox::indicator { width: 14px; height: 14px; border-radius: 4px; border: 1.5px solid %4; background: %5; }"
			"QCheckBox::indicator:checked { border-color: %1; background: %1; }"
			"QSlider::groove:horizontal { height: 5px; background: %6; border-radius: 2px; }"
			"QSlider::sub-page:horizontal { background: %1; border-radius: 2px; }"
			"QSlider::handle:horizontal { background: #FFFFFF; border: 2px solid %1; width: 13px; height: 13px; margin: -4px 0; border-radius: 7px; }"
			"QComboBox, QSpinBox { background: %5; color: %3; border: 1px solid %7; "
			"border-radius: 7px; padding: 3px 6px; font-size: 11px; }"
			"QComboBox:focus, QSpinBox:focus { border-color: %1; }").arg(
			accHex,
			isDark ? QStringLiteral("#C9CDE0") : QStringLiteral("#252D40"),
			isDark ? QStringLiteral("#E2E4F0") : QStringLiteral("#141824"),
			isDark ? QStringLiteral("#525870") : QStringLiteral("#9BA5BA"),
			isDark ? QStringLiteral("#0D0F17") : QStringLiteral("#F8FAFE"),
			isDark ? QStringLiteral("#232736") : QStringLiteral("#D7DFEE"),
			isDark ? QStringLiteral("rgba(255,255,255,0.14)") : QStringLiteral("rgba(18,28,48,0.16)")));

		auto *mainLayout = new QVBoxLayout(m_root);
		mainLayout->setContentsMargins(10, 4, 10, 8);
		mainLayout->setSpacing(8);

		mainLayout->addWidget(buildTopBar());

		// Middle workspace: left Obsidian Glass toolbar + center canvas scroll area
		auto *workspaceRow = new QHBoxLayout();
		workspaceRow->setSpacing(8);

		workspaceRow->addWidget(buildLeftToolbox());

		auto *scrollArea = new QScrollArea(m_root);
		scrollArea->setWidgetResizable(false);
		scrollArea->setAlignment(Qt::AlignCenter);
		Xenongram::ApplyObsidianDarkPalette(scrollArea);
		scrollArea->setStyleSheet(QStringLiteral(
			"QScrollArea { background: %1; border: 1px solid %2; border-radius: 12px; }").arg(
			isDark ? QStringLiteral("#0C0D14") : QStringLiteral("#E9EEF7"),
			isDark ? QStringLiteral("rgba(255,255,255,0.10)") : QStringLiteral("rgba(18,28,48,0.13)")));

		PaintCanvas::Callbacks callbacks;
		callbacks.onHistoryChanged = [this]() {
			updateHistoryButtons();
		};
		callbacks.onCursorMoved = [this](QPoint pt, bool inside) {
			m_cursorInside = inside;
			m_cursorPos = pt;
			updateStatusBar();
		};
		callbacks.onEyedropColor = [this](const QColor &c, bool secondary) {
			if (secondary) {
				setSecondaryColor(c);
			} else {
				setPrimaryColor(c);
			}
		};
		callbacks.onZoomChanged = [this](double z) {
			updateZoomLabel(z);
		};

		m_canvas = new PaintCanvas(safeSize, m_initialImage, std::move(callbacks), scrollArea);
		scrollArea->setWidget(m_canvas);
		workspaceRow->addWidget(scrollArea, 1);

		mainLayout->addLayout(workspaceRow, 1);
		mainLayout->addWidget(buildPaletteBar());
		mainLayout->addWidget(buildStatusBar());
		mainLayout->addWidget(buildBottomSaveBar());

		auto *wrap = new QVBoxLayout(this);
		wrap->setContentsMargins(0, 0, 0, 0);
		wrap->addWidget(m_root);

		setupShortcuts();
		selectTool(PaintTool::Brush);
		setPrimaryColor(Qt::black);
		setSecondaryColor(Qt::white);
		updateHistoryButtons();
		updateZoomLabel(m_canvas->zoom());
		updateStatusBar();

		const int winW = (m_hostWindowSize.width() > 400) ? m_hostWindowSize.width() : 1120;
		const int winH = (m_hostWindowSize.height() > 360) ? m_hostWindowSize.height() : 780;
		setDimensions(
			std::clamp(winW - 36, 820, 1180),
			std::clamp(winH - 64, 560, 780),
			true);
	}

	void keyPressEvent(QKeyEvent *event) override {
		if (event->key() == Qt::Key_Escape) {
			if (m_canvas && m_canvas->hasActiveTextEditor()) {
				m_canvas->cancelActiveText();
				event->accept();
				return;
			}
			if (m_namingBox && m_namingBox->isVisible()) {
				hideSaveForeverNaming();
				event->accept();
				return;
			}
			closeBox();
			return;
		}

		QWidget *focused = QApplication::focusWidget();
		if (qobject_cast<QLineEdit *>(focused) || qobject_cast<QAbstractSpinBox *>(focused)) {
			Ui::BoxContent::keyPressEvent(event);
			return;
		}

		switch (event->key()) {
		case Qt::Key_BracketLeft:
			m_sizeSlider->setValue(std::max(1, m_sizeSlider->value() - 2));
			event->accept();
			return;
		case Qt::Key_BracketRight:
			m_sizeSlider->setValue(std::min(64, m_sizeSlider->value() + 2));
			event->accept();
			return;
		case Qt::Key_X:
			swapColors();
			event->accept();
			return;
		case Qt::Key_P:
			selectTool(PaintTool::Pencil);
			event->accept();
			return;
		case Qt::Key_B:
			selectTool(PaintTool::Brush);
			event->accept();
			return;
		case Qt::Key_E:
			selectTool(PaintTool::Eraser);
			event->accept();
			return;
		case Qt::Key_G:
			selectTool(PaintTool::Fill);
			event->accept();
			return;
		case Qt::Key_I:
			selectTool(PaintTool::Eyedropper);
			event->accept();
			return;
		case Qt::Key_L:
			selectTool(PaintTool::Line);
			event->accept();
			return;
		case Qt::Key_R:
			selectTool(PaintTool::Rect);
			event->accept();
			return;
		case Qt::Key_O:
			selectTool(PaintTool::Ellipse);
			event->accept();
			return;
		case Qt::Key_T:
			selectTool(PaintTool::Text);
			event->accept();
			return;
		default:
			break;
		}
		Ui::BoxContent::keyPressEvent(event);
	}

	bool eventFilter(QObject *watched, QEvent *event) override {
		if (watched == m_styleNameEdit && event->type() == QEvent::KeyPress) {
			const auto *ke = static_cast<QKeyEvent *>(event);
			if (ke->key() == Qt::Key_Escape) {
				hideSaveForeverNaming();
				return true;
			}
		}
		return Ui::BoxContent::eventFilter(watched, event);
	}

private:
	QWidget *buildTopBar() {
		const auto pal = Xenongram::Theme::CurrentAccentPalette();
		const QString accHex = pal.primary.name(QColor::HexRgb);
		const QString hovHex = pal.hover.name(QColor::HexRgb);
		const QString fgHex = pal.contrastFg.name(QColor::HexRgb);

		const bool isDark = Xenongram::Theme::IsDarkPalette();
		auto *bar = new QFrame(this);
		bar->setStyleSheet(isDark
			? QStringLiteral(
				"QFrame { background: #12141D; border: 1px solid rgba(255,255,255,0.11); border-radius: 12px; }"
				"QPushButton { background: #191C28; color: #EDF0FA; border: 1px solid rgba(255,255,255,0.12); "
				"border-radius: 8px; padding: 5px 11px; font-size: 12px; font-weight: 600; }"
				"QPushButton:hover { background: #232735; border-color: rgba(255,255,255,0.22); }"
				"QPushButton:pressed { background: #151722; }"
				"QPushButton:disabled { background: #12141D; color: #5C6276; border-color: rgba(255,255,255,0.05); }")
			: QStringLiteral(
				"QFrame { background: #FFFFFF; border: 1px solid rgba(18,28,48,0.13); border-radius: 12px; }"
				"QPushButton { background: #EDF1F9; color: #141824; border: 1px solid rgba(18,28,48,0.13); "
				"border-radius: 8px; padding: 5px 11px; font-size: 12px; font-weight: 600; }"
				"QPushButton:hover { background: #E2E8F4; border-color: rgba(18,28,48,0.24); }"
				"QPushButton:pressed { background: #D7DFEE; }"
				"QPushButton:disabled { background: #F5F7FC; color: #9AA3B5; border-color: rgba(18,28,48,0.08); }"));

		auto *row = new Xenongram::XenonFlowLayout(6, 6);
		row->setContentsMargins(10, 7, 10, 7);

		auto makeActionBtn = [bar](const QString &text, const QString &tooltip) {
			auto *btn = new QPushButton(text, bar);
			btn->setToolTip(tooltip);
			btn->setAutoDefault(false);
			btn->setDefault(false);
			return btn;
		};

		m_undoBtn = makeActionBtn(QStringLiteral("↶ Отменить"), QStringLiteral("Отменить (Ctrl+Z)"));
		m_redoBtn = makeActionBtn(QStringLiteral("↷ Повторить"), QStringLiteral("Повторить (Ctrl+Y)"));
		auto *clearBtn = makeActionBtn(QStringLiteral("Очистить"), QStringLiteral("Очистить весь холст до прозрачности"));
		auto *fillPrimaryBtn = makeActionBtn(QStringLiteral("Залить Цветом 1"), QStringLiteral("Залить весь холст текущим Цветом 1"));
		auto *whiteBtn = makeActionBtn(QStringLiteral("Белый холст"), QStringLiteral("Заполнить холст непрозрачным белым цветом"));
		auto *loadImgBtn = makeActionBtn(QStringLiteral("Картинка..."), QStringLiteral("Загрузить PNG/JPG/WEBP на холст"));
		loadImgBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: %1; color: %3; border: 1px solid %2; "
			"border-radius: 7px; padding: 5px 12px; font-size: 12px; font-weight: 600; }"
			"QPushButton:hover { background: %2; }").arg(accHex, hovHex, fgHex));

		row->addWidget(m_undoBtn);
		row->addWidget(m_redoBtn);
		row->addWidget(clearBtn);
		row->addWidget(fillPrimaryBtn);
		row->addWidget(whiteBtn);
		row->addWidget(loadImgBtn);
		bar->setLayout(row);

		connect(m_undoBtn, &QPushButton::clicked, this, [this]() {
			m_canvas->undo();
		});
		connect(m_redoBtn, &QPushButton::clicked, this, [this]() {
			m_canvas->redo();
		});
		connect(clearBtn, &QPushButton::clicked, this, [this]() {
			m_canvas->fillAll(Qt::transparent);
		});
		connect(fillPrimaryBtn, &QPushButton::clicked, this, [this]() {
			m_canvas->fillAll(m_primaryColor);
		});
		connect(whiteBtn, &QPushButton::clicked, this, [this]() {
			m_canvas->fillAll(Qt::white);
		});
		connect(loadImgBtn, &QPushButton::clicked, this, [this]() {
			openImageFromDisk();
		});

		return bar;
	}

	QWidget *buildLeftToolbox() {
		const auto pal = Xenongram::Theme::CurrentAccentPalette();
		const QString accHex = pal.primary.name(QColor::HexRgb);
		const QString hovHex = pal.hover.name(QColor::HexRgb);
		const QString fgHex = pal.contrastFg.name(QColor::HexRgb);
		const QString accRgba = QStringLiteral("%1, %2, %3").arg(pal.primary.red()).arg(pal.primary.green()).arg(pal.primary.blue());

		const bool isDark = Xenongram::Theme::IsDarkPalette();
		auto *panel = new QFrame(this);
		panel->setMinimumWidth(206);
		panel->setMaximumWidth(232);
		panel->setStyleSheet(isDark
			? QStringLiteral("QFrame#paintToolbox { background: #12141D; border: 1px solid rgba(255,255,255,0.11); border-radius: 12px; }")
			: QStringLiteral("QFrame#paintToolbox { background: #FFFFFF; border: 1px solid rgba(18,28,48,0.13); border-radius: 12px; }"));
		panel->setObjectName(QStringLiteral("paintToolbox"));

		auto *col = new QVBoxLayout(panel);
		col->setContentsMargins(8, 8, 8, 8);
		col->setSpacing(6);

		auto *title = new QLabel(QStringLiteral("Инструменты"), panel);
		title->setStyleSheet(QStringLiteral("color: %1; font-weight: 700; font-size: 11px;")
			.arg(isDark ? QStringLiteral("#E8EAF4") : QStringLiteral("#141824")));
		title->setAlignment(Qt::AlignCenter);
		col->addWidget(title);

		// 2-column Liquid Glass tool grid
		auto *toolGrid = new QGridLayout();
		toolGrid->setHorizontalSpacing(4);
		toolGrid->setVerticalSpacing(4);

		m_toolGroup = new QButtonGroup(this);
		m_toolGroup->setExclusive(true);

		const QString toolBtnStyle = (isDark
			? QStringLiteral(
				"QToolButton { background: #191C28; color: #E2E5F2; border: 1px solid rgba(255,255,255,0.10); "
				"border-radius: 7px; padding: 2px; }"
				"QToolButton:hover { background: #232735; border-color: rgba(255,255,255,0.20); }"
				"QToolButton:checked { background: rgba(%1, 0.24); border: 1px solid %2; }")
			: QStringLiteral(
				"QToolButton { background: #EDF1F9; color: #141824; border: 1px solid rgba(18,28,48,0.12); "
				"border-radius: 7px; padding: 2px; }"
				"QToolButton:hover { background: #E2E8F4; border-color: rgba(18,28,48,0.24); }"
				"QToolButton:checked { background: rgba(%1, 0.18); border: 1px solid %2; }"))
			.arg(accRgba, accHex);

		for (size_t i = 0; i < kToolDescriptors.size(); ++i) {
			const auto &desc = kToolDescriptors[i];
			auto *btn = new QToolButton(panel);
			btn->setCheckable(true);
			btn->setIcon(CreateToolIcon(desc.tool));
			btn->setIconSize(QSize(18, 18));
			btn->setMinimumSize(70, 26);
			btn->setToolTip(QString::fromUtf8(desc.tooltipUtf8));
			btn->setStyleSheet(toolBtnStyle);

			const int id = static_cast<int>(desc.tool);
			m_toolGroup->addButton(btn, id);
			toolGrid->addWidget(btn, static_cast<int>(i / 2), static_cast<int>(i % 2));
		}

		connect(m_toolGroup, &QButtonGroup::idClicked, this, [this](int id) {
			selectTool(static_cast<PaintTool>(id));
		});
		col->addLayout(toolGrid);

		// Size slider + live size dot preview
		auto *sizeBox = new QFrame(panel);
		sizeBox->setStyleSheet(isDark
			? QStringLiteral("QFrame#sizeBox { background: #161925; border: 1px solid rgba(255,255,255,0.09); border-radius: 9px; }")
			: QStringLiteral("QFrame#sizeBox { background: #F5F7FC; border: 1px solid rgba(18,28,48,0.10); border-radius: 9px; }"));
		sizeBox->setObjectName(QStringLiteral("sizeBox"));
		auto *sizeLayout = new QVBoxLayout(sizeBox);
		sizeLayout->setContentsMargins(7, 7, 7, 7);
		sizeLayout->setSpacing(4);

		auto *sizeHeaderRow = new QHBoxLayout();
		m_sizeLabel = new QLabel(QStringLiteral("Толщина: 6 px"), sizeBox);
		m_sizeLabel->setStyleSheet(QStringLiteral("color: %1; font-weight: 600; font-size: 11px;")
			.arg(isDark ? QStringLiteral("#E2E5F2") : QStringLiteral("#141824")));
		m_brushPreview = new BrushSizePreview(sizeBox);
		sizeHeaderRow->addWidget(m_sizeLabel, 1);
		sizeHeaderRow->addWidget(m_brushPreview);
		sizeLayout->addLayout(sizeHeaderRow);

		m_sizeSlider = new QSlider(Qt::Horizontal, sizeBox);
		m_sizeSlider->setRange(1, 64);
		m_sizeSlider->setValue(6);
		sizeLayout->addWidget(m_sizeSlider);
		connect(m_sizeSlider, &QSlider::valueChanged, this, [this](int val) {
			m_canvas->setBrushSize(val);
			updateBrushPreview();
		});
		col->addWidget(sizeBox);

		// Options Well (Shape mode / Brush shape / Eraser / Tolerance / Text)
		auto *optBox = new QFrame(panel);
		optBox->setStyleSheet(isDark
			? QStringLiteral("QFrame#optBox { background: #161925; border: 1px solid rgba(255,255,255,0.09); border-radius: 9px; }")
			: QStringLiteral("QFrame#optBox { background: #F5F7FC; border: 1px solid rgba(18,28,48,0.10); border-radius: 9px; }"));
		optBox->setObjectName(QStringLiteral("optBox"));
		auto *optLayout = new QVBoxLayout(optBox);
		optLayout->setContentsMargins(7, 7, 7, 7);
		optLayout->setSpacing(5);

		auto *optTitle = new QLabel(QStringLiteral("Параметры"), optBox);
		optTitle->setStyleSheet(QStringLiteral("color: %1; font-weight: 700; font-size: 11px;")
			.arg(isDark ? QStringLiteral("#E8EAF4") : QStringLiteral("#141824")));
		optLayout->addWidget(optTitle);

		// Shape fill mode buttons
		m_shapeModeGroupWidget = new QWidget(optBox);
		auto *shapeModeLayout = new QVBoxLayout(m_shapeModeGroupWidget);
		shapeModeLayout->setContentsMargins(0, 0, 0, 0);
		shapeModeLayout->setSpacing(3);
		auto *shapeLbl = new QLabel(QStringLiteral("Заливка фигур:"), m_shapeModeGroupWidget);
		shapeLbl->setStyleSheet(QStringLiteral("color: #9FA5BC; font-size: 10px;"));
		shapeModeLayout->addWidget(shapeLbl);

		m_shapeFillGroup = new QButtonGroup(this);
		m_shapeFillGroup->setExclusive(true);
		const QString modeBtnStyle = QStringLiteral(
			"QToolButton { background: #1D1F2D; color: #DCDFE8; border: 1px solid rgba(255,255,255,0.10); "
			"border-radius: 6px; padding: 4px 7px; font-size: 11px; text-align: left; }"
			"QToolButton:hover { background: #26293A; }"
			"QToolButton:checked { background: %1; color: %3; border-color: %2; font-weight: 600; }").arg(accHex, hovHex, fgHex);

		struct ModeEntry {
			ShapeFillMode mode;
			const char *label;
		};
		constexpr std::array<ModeEntry, 3> modes = { {
			{ ShapeFillMode::Outline, "□ Контур" },
			{ ShapeFillMode::Fill, "■ Заливка" },
			{ ShapeFillMode::OutlineAndFill, "▣ Контур + Заливка" },
		} };
		for (const auto &m : modes) {
			auto *btn = new QToolButton(m_shapeModeGroupWidget);
			btn->setCheckable(true);
			btn->setText(QString::fromUtf8(m.label));
			btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
			btn->setStyleSheet(modeBtnStyle);
			if (m.mode == ShapeFillMode::Outline) {
				btn->setChecked(true);
			}
			m_shapeFillGroup->addButton(btn, static_cast<int>(m.mode));
			shapeModeLayout->addWidget(btn);
		}
		connect(m_shapeFillGroup, &QButtonGroup::idClicked, this, [this](int id) {
			m_canvas->setShapeFillMode(static_cast<ShapeFillMode>(id));
		});
		optLayout->addWidget(m_shapeModeGroupWidget);

		// Brush round/square toggle
		m_brushOptionsWidget = new QWidget(optBox);
		auto *brushOptLayout = new QHBoxLayout(m_brushOptionsWidget);
		brushOptLayout->setContentsMargins(0, 0, 0, 0);
		brushOptLayout->setSpacing(4);
		auto *roundBtn = new QToolButton(m_brushOptionsWidget);
		roundBtn->setCheckable(true);
		roundBtn->setChecked(true);
		roundBtn->setText(QStringLiteral("● Круг"));
		roundBtn->setStyleSheet(modeBtnStyle);
		auto *squareBtn = new QToolButton(m_brushOptionsWidget);
		squareBtn->setCheckable(true);
		squareBtn->setText(QStringLiteral("■ Квадр."));
		squareBtn->setStyleSheet(modeBtnStyle);
		auto *brushShapeGrp = new QButtonGroup(this);
		brushShapeGrp->addButton(roundBtn, static_cast<int>(BrushShape::Round));
		brushShapeGrp->addButton(squareBtn, static_cast<int>(BrushShape::Square));
		brushOptLayout->addWidget(roundBtn, 1);
		brushOptLayout->addWidget(squareBtn, 1);
		connect(brushShapeGrp, &QButtonGroup::idClicked, this, [this](int id) {
			m_currentBrushShape = static_cast<BrushShape>(id);
			m_canvas->setBrushShape(m_currentBrushShape);
			updateBrushPreview();
		});
		optLayout->addWidget(m_brushOptionsWidget);

		// Eraser to Color 2 option
		m_eraserOptionsWidget = new QWidget(optBox);
		auto *eraserOptLayout = new QVBoxLayout(m_eraserOptionsWidget);
		eraserOptLayout->setContentsMargins(0, 0, 0, 0);
		auto *eraseWrap = new Xenongram::XenonWrapCheck(QStringLiteral("Ластик в Цвет 2"), m_eraserOptionsWidget);
		eraseWrap->setToolTip(QStringLiteral("Если отмечено — стирает Цветом 2 вместо прозрачности"));
		auto *eraseToColor2 = eraseWrap->check();
		connect(eraseToColor2, &QCheckBox::toggled, this, [this](bool checked) {
			m_canvas->setEraseToSecondary(checked);
		});
		eraserOptLayout->addWidget(eraseWrap);
		optLayout->addWidget(m_eraserOptionsWidget);

		// Flood fill tolerance slider
		m_fillOptionsWidget = new QWidget(optBox);
		auto *fillOptLayout = new QVBoxLayout(m_fillOptionsWidget);
		fillOptLayout->setContentsMargins(0, 0, 0, 0);
		fillOptLayout->setSpacing(2);
		m_toleranceLabel = new QLabel(QStringLiteral("Допуск заливки: 12"), m_fillOptionsWidget);
		m_toleranceLabel->setStyleSheet(QStringLiteral("color: #D4D7E6; font-size: 11px;"));
		auto *tolSlider = new QSlider(Qt::Horizontal, m_fillOptionsWidget);
		tolSlider->setRange(0, 100);
		tolSlider->setValue(12);
		connect(tolSlider, &QSlider::valueChanged, this, [this](int v) {
			m_toleranceLabel->setText(QStringLiteral("Допуск заливки: %1").arg(v));
			m_canvas->setFillTolerance(v);
		});
		fillOptLayout->addWidget(m_toleranceLabel);
		fillOptLayout->addWidget(tolSlider);
		optLayout->addWidget(m_fillOptionsWidget);

		// Text tool options
		m_textOptionsWidget = new QWidget(optBox);
		auto *textOptLayout = new QVBoxLayout(m_textOptionsWidget);
		textOptLayout->setContentsMargins(0, 0, 0, 0);
		textOptLayout->setSpacing(4);
		m_textFontCombo = new QComboBox(m_textOptionsWidget);
		m_textFontCombo->addItem(QStringLiteral("Sans"), QStringLiteral("Sans"));
		m_textFontCombo->addItem(QStringLiteral("Serif"), QStringLiteral("Serif"));
		m_textFontCombo->addItem(QStringLiteral("Monospace"), QStringLiteral("Monospace"));
		auto *textRow = new QHBoxLayout();
		textRow->setSpacing(4);
		m_textSizeSpin = new QSpinBox(m_textOptionsWidget);
		m_textSizeSpin->setRange(8, 96);
		m_textSizeSpin->setValue(24);
		m_textSizeSpin->setSuffix(QStringLiteral(" pt"));
		m_textBoldCheck = new QCheckBox(QStringLiteral("Ж"), m_textOptionsWidget);
		m_textBoldCheck->setToolTip(QStringLiteral("Жирный шрифт"));
		textRow->addWidget(m_textSizeSpin, 1);
		textRow->addWidget(m_textBoldCheck);
		textOptLayout->addWidget(m_textFontCombo);
		textOptLayout->addLayout(textRow);

		const auto applyTextOpts = [this]() {
			m_canvas->setTextStyle(
				m_textFontCombo->currentData().toString(),
				m_textSizeSpin->value(),
				m_textBoldCheck->isChecked());
		};
		connect(m_textFontCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [applyTextOpts](int) {
			applyTextOpts();
		});
		connect(m_textSizeSpin, qOverload<int>(&QSpinBox::valueChanged), this, [applyTextOpts](int) {
			applyTextOpts();
		});
		connect(m_textBoldCheck, &QCheckBox::toggled, this, [applyTextOpts](bool) {
			applyTextOpts();
		});
		optLayout->addWidget(m_textOptionsWidget);

		m_toolHintLabel = new QLabel(optBox);
		m_toolHintLabel->setWordWrap(true);
		m_toolHintLabel->setStyleSheet(QStringLiteral("color: #8F95AD; font-size: 10px;"));
		optLayout->addWidget(m_toolHintLabel);

		col->addWidget(optBox);

		// Quote safe-zone toggle
		auto *quoteWrap = new Xenongram::XenonWrapCheck(QStringLiteral("Показать рамку квоты"), panel);
		quoteWrap->setToolTip(QStringLiteral(
			"Пунктирная направляющая поверх холста (не попадает в сохраняемую картинку)"));
		auto *quoteCheck = quoteWrap->check();
		connect(quoteCheck, &QCheckBox::toggled, this, [this](bool checked) {
			m_canvas->setShowQuoteFrame(checked);
		});
		col->addWidget(quoteWrap);

		col->addStretch();
		return panel;
	}

	QWidget *buildPaletteBar() {
		auto *bar = new QFrame(this);
		bar->setStyleSheet(QStringLiteral(
			"QFrame#paintPaletteBar { background: #11121B; border: 1px solid rgba(255,255,255,0.11); border-radius: 10px; }"));
		bar->setObjectName(QStringLiteral("paintPaletteBar"));

		auto *row = new QHBoxLayout(bar);
		row->setContentsMargins(10, 7, 10, 7);
		row->setSpacing(10);

		// Active overlapping Color 1 / Color 2 + Swap + Color readout
		auto *activeCol = new QVBoxLayout();
		activeCol->setSpacing(3);
		auto *activeTop = new QHBoxLayout();
		activeTop->setSpacing(6);

		m_activeColorsWidget = new ActiveColorsWidget([this](bool secondary) {
			openCustomColorPicker(secondary);
		}, bar);

		auto *swapBtn = new QToolButton(bar);
		swapBtn->setText(QStringLiteral("⇄"));
		swapBtn->setToolTip(QStringLiteral("Поменять местами Цвет 1 и Цвет 2 (X)"));
		swapBtn->setFixedSize(26, 26);
		swapBtn->setStyleSheet(QStringLiteral(
			"QToolButton { background: #1B1D29; color: #E4E7F4; border: 1px solid rgba(255,255,255,0.14); "
			"border-radius: 6px; font-weight: bold; font-size: 13px; }"
			"QToolButton:hover { background: #262938; }"));
		connect(swapBtn, &QToolButton::clicked, this, [this]() {
			swapColors();
		});

		activeTop->addWidget(m_activeColorsWidget);
		activeTop->addWidget(swapBtn);
		activeCol->addLayout(activeTop);

		m_colorSummaryLabel = new QLabel(bar);
		m_colorSummaryLabel->setStyleSheet(QStringLiteral("color: #9FA5BC; font-size: 10px;"));
		activeCol->addWidget(m_colorSummaryLabel);
		row->addLayout(activeCol);

		// Classic 2x14 swatches + 1x14 custom swatches
		auto *swatchGrid = new QGridLayout();
		swatchGrid->setHorizontalSpacing(3);
		swatchGrid->setVerticalSpacing(3);

		const auto onSwatchPick = [this](const QColor &c, bool secondary) {
			if (secondary) {
				setSecondaryColor(c);
			} else {
				setPrimaryColor(c);
			}
		};

		for (size_t i = 0; i < kClassicMsPaintColors.size(); ++i) {
			auto *sw = new SwatchWidget(
				QColor::fromRgb(kClassicMsPaintColors[i]),
				onSwatchPick,
				bar);
			swatchGrid->addWidget(sw, static_cast<int>(i / 14), static_cast<int>(i % 14));
		}

		for (size_t i = 0; i < kCustomSwatchCount; ++i) {
			auto *sw = new SwatchWidget(QColor(), onSwatchPick, bar);
			m_customSwatches[i] = sw;
			swatchGrid->addWidget(sw, 2, static_cast<int>(i));
		}
		row->addLayout(swatchGrid);
		row->addStretch();

		auto *editColorsBtn = new QPushButton(
			CreatePaletteWheelIcon(),
			QStringLiteral("Изменить цвета\n(RGB / HSV)..."),
			bar);
		editColorsBtn->setIconSize(QSize(18, 18));
		editColorsBtn->setAutoDefault(false);
		editColorsBtn->setDefault(false);
		editColorsBtn->setMinimumHeight(48);
		editColorsBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: #1A1C28; color: #F0F2FA; border: 1px solid rgba(255,255,255,0.14); "
			"border-radius: 9px; padding: 6px 14px; font-size: 12px; font-weight: 600; }"
			"QPushButton:hover { background: #232636; border-color: rgba(255,255,255,0.25); }"
			"QPushButton:pressed { background: #151722; }"));
		connect(editColorsBtn, &QPushButton::clicked, this, [this]() {
			openCustomColorPicker(false);
		});
		row->addWidget(editColorsBtn);

		return bar;
	}

	QWidget *buildStatusBar() {
		auto *bar = new QFrame(this);
		bar->setStyleSheet(QStringLiteral(
			"QFrame { background: #11121B; border: 1px solid rgba(255,255,255,0.09); border-radius: 8px; }"
			"QLabel { color: #9DA3BA; font-size: 11px; }"
			"QToolButton { background: #1B1D29; color: #EAEFF6; border: 1px solid rgba(255,255,255,0.12); "
			"border-radius: 5px; padding: 2px 7px; font-size: 11px; }"
			"QToolButton:hover { background: #262938; }"));
		auto *row = new QHBoxLayout(bar);
		row->setContentsMargins(8, 4, 8, 4);
		row->setSpacing(10);

		m_statusToolLabel = new QLabel(bar);
		m_statusCoordLabel = new QLabel(bar);
		m_statusSizeLabel = new QLabel(
			QStringLiteral("Холст: %1 × %2 px")
				.arg(m_canvas->canvasSize().width())
				.arg(m_canvas->canvasSize().height()),
			bar);

		auto *zoomOutBtn = new QToolButton(bar);
		zoomOutBtn->setText(QStringLiteral("−"));
		zoomOutBtn->setToolTip(QStringLiteral("Уменьшить масштаб"));
		m_zoomBtn = new QToolButton(bar);
		m_zoomBtn->setToolTip(QStringLiteral("Сбросить масштаб на 100%"));
		auto *zoomInBtn = new QToolButton(bar);
		zoomInBtn->setText(QStringLiteral("+"));
		zoomInBtn->setToolTip(QStringLiteral("Увеличить масштаб (или Ctrl+Колесо)"));

		connect(zoomOutBtn, &QToolButton::clicked, this, [this]() {
			m_canvas->stepZoom(-1);
		});
		connect(m_zoomBtn, &QToolButton::clicked, this, [this]() {
			m_canvas->setZoom(1.0);
		});
		connect(zoomInBtn, &QToolButton::clicked, this, [this]() {
			m_canvas->stepZoom(1);
		});

		row->addWidget(m_statusToolLabel);
		row->addWidget(new QLabel(QStringLiteral("|"), bar));
		row->addWidget(m_statusCoordLabel);
		row->addStretch();
		row->addWidget(m_statusSizeLabel);
		row->addWidget(new QLabel(QStringLiteral("|"), bar));
		row->addWidget(zoomOutBtn);
		row->addWidget(m_zoomBtn);
		row->addWidget(zoomInBtn);
		return bar;
	}

	QWidget *buildBottomSaveBar() {
		const auto pal = Xenongram::Theme::CurrentAccentPalette();
		const QString accHex = pal.primary.name(QColor::HexRgb);
		const QString hovHex = pal.hover.name(QColor::HexRgb);
		const QString fgHex = pal.contrastFg.name(QColor::HexRgb);

		auto *bar = new QFrame(this);
		bar->setStyleSheet(QStringLiteral(
			"QFrame { background: transparent; }"
			"QPushButton { background: #1A1C28; color: #EDF0FA; border: 1px solid rgba(255,255,255,0.14); "
			"border-radius: 8px; padding: 7px 14px; font-size: 12px; font-weight: 600; }"
			"QPushButton:hover { background: #242738; border-color: rgba(255,255,255,0.24); }"));
		auto *row = new Xenongram::XenonFlowLayout(8, 6);
		row->setContentsMargins(2, 4, 2, 2);
		bar->setLayout(row);

		auto *cancelBtn = new QPushButton(QStringLiteral("Отмена"), bar);
		cancelBtn->setAutoDefault(false);
		cancelBtn->setDefault(false);
		connect(cancelBtn, &QPushButton::clicked, this, [this]() { closeBox(); });

		auto *saveOnceBtn = new QPushButton(QStringLiteral("Сохранить на один раз"), bar);
		saveOnceBtn->setAutoDefault(false);
		saveOnceBtn->setDefault(false);
		saveOnceBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: #1B1D2B; color: #EDF0FA; border: 1px solid rgba(255,255,255,0.16); "
			"border-radius: 8px; padding: 7px 14px; font-size: 12px; font-weight: 600; }"
			"QPushButton:hover { background: #26293D; }"));
		connect(saveOnceBtn, &QPushButton::clicked, this, [this]() {
			const QImage result = m_canvas->finalizeResultImage();
			auto cb = std::move(m_onSaveOnce);
			closeBox();
			if (cb) {
				cb(result);
			}
		});

		row->addWidget(cancelBtn);
		row->addWidget(saveOnceBtn);

		if (m_allowSaveForever) {
			m_saveForeverBtn = new QPushButton(QStringLiteral("Сохранить навсегда"), bar);
			m_saveForeverBtn->setAutoDefault(false);
			m_saveForeverBtn->setDefault(false);
			m_saveForeverBtn->setStyleSheet(QStringLiteral(
				"QPushButton { background: %1; color: %3; border: 1px solid %2; "
				"border-radius: 8px; padding: 7px 16px; font-size: 12px; font-weight: 700; }"
				"QPushButton:hover { background: %2; }").arg(accHex, hovHex, fgHex));
			connect(m_saveForeverBtn, &QPushButton::clicked, this, [this]() {
				showSaveForeverNaming();
			});
			row->addWidget(m_saveForeverBtn);

			m_namingBox = new QWidget(bar);
			auto *nameRow = new Xenongram::XenonFlowLayout(6, 6);
			nameRow->setContentsMargins(0, 0, 0, 0);
			m_namingBox->setLayout(nameRow);

			m_styleNameEdit = new QLineEdit(m_namingBox);
			m_styleNameEdit->setMinimumWidth(190);
			m_styleNameEdit->setPlaceholderText(QStringLiteral("Введите название стиля..."));
			m_styleNameEdit->setStyleSheet(QStringLiteral(
				"QLineEdit { background: #0E0E14; color: #FFFFFF; border: 1px solid %1; "
				"border-radius: 7px; padding: 6px 10px; font-size: 12px; }").arg(accHex));
			m_styleNameEdit->installEventFilter(this);

			auto *confirmForeverBtn = new QPushButton(QStringLiteral("Сохранить стиль"), m_namingBox);
			confirmForeverBtn->setAutoDefault(false);
			confirmForeverBtn->setDefault(false);
			confirmForeverBtn->setStyleSheet(QStringLiteral(
				"QPushButton { background: %1; color: %3; border: 1px solid %2; "
				"border-radius: 8px; padding: 7px 14px; font-size: 12px; font-weight: 700; }"
				"QPushButton:hover { background: %2; }").arg(accHex, hovHex, fgHex));

			auto *cancelNameBtn = new QToolButton(m_namingBox);
			cancelNameBtn->setText(QStringLiteral("✕"));
			cancelNameBtn->setToolTip(QStringLiteral("Скрыть поле названия"));
			cancelNameBtn->setFixedSize(28, 30);
			cancelNameBtn->setStyleSheet(QStringLiteral(
				"QToolButton { background: #1D1F2D; color: #E2E6ED; border: 1px solid #35384B; "
				"border-radius: 7px; }"
				"QToolButton:hover { background: #2A2D40; }"));

			nameRow->addWidget(m_styleNameEdit);
			nameRow->addWidget(confirmForeverBtn);
			nameRow->addWidget(cancelNameBtn);

			connect(m_styleNameEdit, &QLineEdit::textChanged, this, [this, accHex](const QString &) {
				m_styleNameEdit->setStyleSheet(QStringLiteral(
					"QLineEdit { background: #0E0E14; color: #FFFFFF; border: 1px solid %1; "
					"border-radius: 7px; padding: 6px 10px; font-size: 12px; }").arg(accHex));
			});
			connect(m_styleNameEdit, &QLineEdit::returnPressed, this, [this]() {
				confirmSaveForever();
			});
			connect(confirmForeverBtn, &QPushButton::clicked, this, [this]() {
				confirmSaveForever();
			});
			connect(cancelNameBtn, &QToolButton::clicked, this, [this]() {
				hideSaveForeverNaming();
			});

			m_namingBox->hide();
			row->addWidget(m_namingBox);
		}

		return bar;
	}

	void setupShortcuts() {
		auto *undoSc = new QShortcut(QKeySequence::Undo, this);
		undoSc->setContext(Qt::WindowShortcut);
		connect(undoSc, &QShortcut::activated, this, [this]() {
			if (auto *edit = qobject_cast<QLineEdit *>(QApplication::focusWidget())) {
				edit->undo();
				return;
			}
			m_canvas->undo();
		});

		const auto handleRedo = [this]() {
			if (auto *edit = qobject_cast<QLineEdit *>(QApplication::focusWidget())) {
				edit->redo();
				return;
			}
			m_canvas->redo();
		};
		auto *redoSc1 = new QShortcut(QKeySequence::Redo, this);
		redoSc1->setContext(Qt::WindowShortcut);
		connect(redoSc1, &QShortcut::activated, this, handleRedo);

		auto *redoSc2 = new QShortcut(QKeySequence(Qt::ControlModifier | Qt::ShiftModifier | Qt::Key_Z), this);
		redoSc2->setContext(Qt::WindowShortcut);
		connect(redoSc2, &QShortcut::activated, this, handleRedo);
	}

	void selectTool(PaintTool tool) {
		m_currentTool = tool;
		m_canvas->setTool(tool);
		if (auto *btn = m_toolGroup->button(static_cast<int>(tool))) {
			btn->setChecked(true);
		}

		m_shapeModeGroupWidget->setVisible(
			tool == PaintTool::Rect
			|| tool == PaintTool::RoundedRect
			|| tool == PaintTool::Ellipse);
		m_brushOptionsWidget->setVisible(tool == PaintTool::Brush);
		m_eraserOptionsWidget->setVisible(tool == PaintTool::Eraser);
		m_fillOptionsWidget->setVisible(tool == PaintTool::Fill);
		m_textOptionsWidget->setVisible(tool == PaintTool::Text);

		if (m_toolHintLabel) {
			QString hint;
			switch (tool) {
			case PaintTool::Pencil:
				hint = QStringLiteral("Точность 1–8 px.\nЛКМ — Цвет 1, ПКМ — Цвет 2.");
				break;
			case PaintTool::Airbrush:
				hint = QStringLiteral("Удерживайте кнопку мыши для распыления частиц.");
				break;
			case PaintTool::Eyedropper:
				hint = QStringLiteral("ЛКМ — взять в Цвет 1.\nПКМ — взять в Цвет 2.");
				break;
			case PaintTool::Line:
				hint = QStringLiteral("Shift — привязка угла к шагу 45°.");
				break;
			default:
				break;
			}
			m_toolHintLabel->setText(hint);
			m_toolHintLabel->setVisible(!hint.isEmpty());
		}

		updateBrushPreview();
		updateStatusBar();
	}

	void setPrimaryColor(const QColor &c) {
		m_primaryColor = c;
		m_canvas->setPrimaryColor(c);
		m_activeColorsWidget->setColors(m_primaryColor, m_secondaryColor);
		updateColorSummary();
		updateBrushPreview();
	}

	void setSecondaryColor(const QColor &c) {
		m_secondaryColor = c;
		m_canvas->setSecondaryColor(c);
		m_activeColorsWidget->setColors(m_primaryColor, m_secondaryColor);
		updateColorSummary();
	}

	void swapColors() {
		const QColor tmp = m_primaryColor;
		m_primaryColor = m_secondaryColor;
		m_secondaryColor = tmp;
		m_canvas->setPrimaryColor(m_primaryColor);
		m_canvas->setSecondaryColor(m_secondaryColor);
		m_activeColorsWidget->setColors(m_primaryColor, m_secondaryColor);
		updateColorSummary();
		updateBrushPreview();
	}

	void updateColorSummary() {
		m_colorSummaryLabel->setText(
			QStringLiteral("1: %1  |  2: %2")
				.arg(FormatColorShort(m_primaryColor), FormatColorShort(m_secondaryColor)));
	}

	void updateBrushPreview() {
		const int raw = m_sizeSlider->value();
		if (m_currentTool == PaintTool::Pencil) {
			m_sizeLabel->setText(QStringLiteral("Толщина: %1 px").arg(std::clamp(raw, 1, 8)));
		} else if (m_currentTool == PaintTool::Brush || m_currentTool == PaintTool::Eraser) {
			m_sizeLabel->setText(QStringLiteral("Толщина: %1 px").arg(std::clamp(raw, 2, 64)));
		} else {
			m_sizeLabel->setText(QStringLiteral("Толщина: %1 px").arg(raw));
		}
		m_brushPreview->setState(raw, m_currentTool, m_currentBrushShape, m_primaryColor);
	}

	void updateHistoryButtons() {
		m_undoBtn->setEnabled(m_canvas->canUndo());
		m_redoBtn->setEnabled(m_canvas->canRedo());
	}

	void updateZoomLabel(double zoom) {
		m_zoomBtn->setText(QStringLiteral("%1%").arg(qRound(zoom * 100.0)));
	}

	void updateStatusBar() {
		m_statusToolLabel->setText(
			QStringLiteral("Инструмент: %1").arg(ToolDisplayName(m_currentTool)));
		if (m_cursorInside) {
			m_statusCoordLabel->setText(
				QStringLiteral("Курсор: %1, %2 px").arg(m_cursorPos.x()).arg(m_cursorPos.y()));
		} else {
			m_statusCoordLabel->setText(QStringLiteral("Курсор: —"));
		}
	}

	void openCustomColorPicker(bool startWithSecondary) {
		QPointer<PaintBox> self(this);
		Xenongram::PickObsidianDualColorsAsync(
			m_primaryColor,
			m_secondaryColor,
			startWithSecondary,
			QStringLiteral("Палитра цветов Paint"),
			[self](Xenongram::DualColorPickResult picked) {
				if (!self) {
					return;
				}
				const QColor picked1 = picked.color1;
				const QColor picked2 = picked.color2;
				const bool changed1 = (picked1 != self->m_primaryColor);
				const bool changed2 = (picked2 != self->m_secondaryColor);

				self->setPrimaryColor(picked1);
				self->setSecondaryColor(picked2);

				if (changed1) {
					self->addCustomSwatch(picked1);
				}
				if (changed2) {
					self->addCustomSwatch(picked2);
				}
				if (!changed1 && !changed2) {
					self->addCustomSwatch(picked.editedSecondary ? picked2 : picked1);
				}
			});
	}

	void addCustomSwatch(const QColor &c) {
		if (!c.isValid()) {
			return;
		}
		for (const QRgb classic : kClassicMsPaintColors) {
			if (QColor::fromRgb(classic) == c) {
				return;
			}
		}
		for (const auto *sw : m_customSwatches) {
			if (sw && sw->color() == c) {
				return;
			}
		}
		for (auto *sw : m_customSwatches) {
			if (sw && !sw->color().isValid()) {
				sw->setColor(c);
				return;
			}
		}
		m_customSwatches[m_customWriteIndex]->setColor(c);
		m_customWriteIndex = (m_customWriteIndex + 1) % kCustomSwatchCount;
	}

	void openImageFromDisk() {
		QPointer<PaintBox> self(this);
		FileDialog::GetOpenPath(
			this,
			QStringLiteral("Открыть изображение на холст"),
			FileDialog::ImagesFilter(),
			[self](FileDialog::OpenResult &&res) {
				if (!self || (res.paths.isEmpty() && res.remoteContent.isEmpty())) {
					return;
				}
				const QImage loaded = !res.paths.isEmpty()
					? QImage(res.paths.front())
					: QImage::fromData(res.remoteContent);
				if (loaded.isNull()) {
					ShowObsidianNotice(
						self,
						QStringLiteral("Ошибка загрузки"),
						QStringLiteral("Не удалось прочитать выбранное изображение."),
						true);
					return;
				}
				self->m_canvas->loadImageFitted(loaded);
			});
	}

	void showSaveForeverNaming() {
		if (!m_namingBox || !m_saveForeverBtn || !m_styleNameEdit) {
			return;
		}
		m_saveForeverBtn->hide();
		m_namingBox->show();
		m_styleNameEdit->setFocus();
		m_styleNameEdit->selectAll();
	}

	void hideSaveForeverNaming() {
		if (!m_namingBox || !m_saveForeverBtn) {
			return;
		}
		m_namingBox->hide();
		m_saveForeverBtn->show();
		m_canvas->setFocus();
	}

	void confirmSaveForever() {
		if (!m_styleNameEdit) {
			return;
		}
		const QString name = m_styleNameEdit->text().trimmed();
		if (name.isEmpty()) {
			m_styleNameEdit->setStyleSheet(QStringLiteral(
				"QLineEdit { background: #15181F; color: #FFFFFF; border: 1px solid #E55353; "
				"border-radius: 4px; padding: 6px 10px; font-size: 12px; }"));
			m_styleNameEdit->setFocus();
			ShowObsidianNotice(
				this,
				QStringLiteral("Название стиля"),
				QStringLiteral("Введите название для сохранения стиля навсегда."),
				false);
			return;
		}
		const QImage result = m_canvas->finalizeResultImage();
		auto cb = std::move(m_onSaveForever);
		closeBox();
		if (cb) {
			cb(name, result);
		}
	}

	QSize m_canvasSize;
	QImage m_initialImage;
	bool m_allowSaveForever = false;
	std::function<void(QImage)> m_onSaveOnce;
	std::function<void(QString, QImage)> m_onSaveForever;
	QSize m_hostWindowSize;
	Xenongram::XenonModalStyles m_styles;
	QWidget *m_root = nullptr;

	PaintCanvas *m_canvas = nullptr;
	QButtonGroup *m_toolGroup = nullptr;
	QButtonGroup *m_shapeFillGroup = nullptr;
	QPushButton *m_undoBtn = nullptr;
	QPushButton *m_redoBtn = nullptr;
	QSlider *m_sizeSlider = nullptr;
	QLabel *m_sizeLabel = nullptr;
	BrushSizePreview *m_brushPreview = nullptr;

	QWidget *m_shapeModeGroupWidget = nullptr;
	QWidget *m_brushOptionsWidget = nullptr;
	QWidget *m_eraserOptionsWidget = nullptr;
	QWidget *m_fillOptionsWidget = nullptr;
	QWidget *m_textOptionsWidget = nullptr;
	QLabel *m_toolHintLabel = nullptr;
	QLabel *m_toleranceLabel = nullptr;
	QComboBox *m_textFontCombo = nullptr;
	QSpinBox *m_textSizeSpin = nullptr;
	QCheckBox *m_textBoldCheck = nullptr;

	ActiveColorsWidget *m_activeColorsWidget = nullptr;
	QLabel *m_colorSummaryLabel = nullptr;
	std::array<SwatchWidget *, kCustomSwatchCount> m_customSwatches = {};
	size_t m_customWriteIndex = 0;

	QLabel *m_statusToolLabel = nullptr;
	QLabel *m_statusCoordLabel = nullptr;
	QLabel *m_statusSizeLabel = nullptr;
	QToolButton *m_zoomBtn = nullptr;

	QPushButton *m_saveForeverBtn = nullptr;
	QWidget *m_namingBox = nullptr;
	QLineEdit *m_styleNameEdit = nullptr;

	PaintTool m_currentTool = PaintTool::Brush;
	BrushShape m_currentBrushShape = BrushShape::Round;
	QColor m_primaryColor = Qt::black;
	QColor m_secondaryColor = Qt::white;
	QPoint m_cursorPos;
	bool m_cursorInside = false;
};

} // namespace

namespace Xenongram {

void ShowPaintDialog(
		QWidget *parent,
		QSize canvasSize,
		const QImage &initialImage,
		bool allowSaveForever,
		std::function<void(QImage)> onSaveOnce,
		std::function<void(QString, QImage)> onSaveForever) {
	QSize hostSize(1100, 760);
	if (QWidget *topParent = parent ? parent->window() : nullptr) {
		hostSize = topParent->size();
	}
	Ui::show(
		Box<PaintBox>(
			canvasSize,
			initialImage,
			allowSaveForever,
			std::move(onSaveOnce),
			std::move(onSaveForever),
			hostSize),
		Ui::LayerOption::KeepOther);
}

} // namespace Xenongram
