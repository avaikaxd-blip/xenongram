/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_paint_box.h"
#include "xenongram/xenongram_ram_optimizer.h"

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
#include <QtWidgets/QColorDialog>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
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
	pix.fill(QColor(255, 255, 255));
	QPainter p(&pix);
	const QColor darkCell(214, 218, 224);
	p.fillRect(0, cellSize, cellSize, cellSize, darkCell);
	p.fillRect(cellSize, 0, cellSize, cellSize, darkCell);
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

void DrawWinBevel(QPainter &p, const QRect &rect, bool sunken) {
	const QColor light(255, 255, 255);
	const QColor midLight(223, 223, 223);
	const QColor midDark(128, 128, 128);
	const QColor dark(64, 64, 64);

	const QColor &tlOuter = sunken ? dark : light;
	const QColor &brOuter = sunken ? light : dark;
	const QColor &tlInner = sunken ? midDark : midLight;
	const QColor &brInner = sunken ? midLight : midDark;

	const int l = rect.left();
	const int t = rect.top();
	const int r = rect.right();
	const int b = rect.bottom();

	p.setPen(tlOuter);
	p.drawLine(l, t, r, t);
	p.drawLine(l, t, l, b);
	p.setPen(brOuter);
	p.drawLine(l, b, r, b);
	p.drawLine(r, t, r, b);

	if (rect.width() > 3 && rect.height() > 3) {
		p.setPen(tlInner);
		p.drawLine(l + 1, t + 1, r - 1, t + 1);
		p.drawLine(l + 1, t + 1, l + 1, b - 1);
		p.setPen(brInner);
		p.drawLine(l + 1, b - 1, r - 1, b - 1);
		p.drawLine(r - 1, t + 1, r - 1, b - 1);
	}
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

	const QColor ink(22, 24, 28);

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
	if (tolerance <= 0 && seedPremul == replPremul) {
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
			return true;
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

class SvSquareWidget final : public QWidget {
public:
	explicit SvSquareWidget(
			std::function<void(int, int)> onChanged,
			QWidget *parent = nullptr)
		: QWidget(parent)
		, m_onChanged(std::move(onChanged)) {
		setFixedSize(220, 220);
		setCursor(Qt::CrossCursor);
		rebuildImage();
	}

	void setHsv(int h, int s, int v) {
		const int clampedH = std::clamp(h, 0, 359);
		const int clampedS = std::clamp(s, 0, 255);
		const int clampedV = std::clamp(v, 0, 255);
		const bool hueChanged = (clampedH != m_hue);
		m_hue = clampedH;
		m_sat = clampedS;
		m_val = clampedV;
		if (hueChanged) {
			rebuildImage();
		}
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.drawImage(rect(), m_cache);
		p.setPen(QColor(50, 54, 62));
		p.drawRect(rect().adjusted(0, 0, -1, -1));

		const qreal px = (m_sat / 255.0) * (width() - 1);
		const qreal py = ((255 - m_val) / 255.0) * (height() - 1);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setPen(QPen(Qt::black, 2.0));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(QPointF(px, py), 6.0, 6.0);
		p.setPen(QPen(Qt::white, 1.5));
		p.drawEllipse(QPointF(px, py), 5.0, 5.0);
	}

	void mousePressEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton) {
			m_dragging = true;
			pickAt(event->position());
		}
	}

	void mouseMoveEvent(QMouseEvent *event) override {
		if (m_dragging && (event->buttons() & Qt::LeftButton)) {
			pickAt(event->position());
		}
	}

	void mouseReleaseEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton) {
			m_dragging = false;
		}
	}

private:
	void rebuildImage() {
		m_cache = QImage(width(), height(), QImage::Format_RGB32);
		const int w = m_cache.width();
		const int h = m_cache.height();
		for (int y = 0; y < h; ++y) {
			const int val = std::clamp(qRound(((h - 1 - y) * 255.0) / std::max(1, h - 1)), 0, 255);
			QRgb *line = reinterpret_cast<QRgb *>(m_cache.scanLine(y));
			for (int x = 0; x < w; ++x) {
				const int sat = std::clamp(qRound((x * 255.0) / std::max(1, w - 1)), 0, 255);
				line[x] = QColor::fromHsv(m_hue, sat, val).rgb();
			}
		}
	}

	void pickAt(QPointF pos) {
		const int x = std::clamp(qRound(pos.x()), 0, width() - 1);
		const int y = std::clamp(qRound(pos.y()), 0, height() - 1);
		m_sat = std::clamp(qRound((x * 255.0) / std::max(1, width() - 1)), 0, 255);
		m_val = std::clamp(qRound(((height() - 1 - y) * 255.0) / std::max(1, height() - 1)), 0, 255);
		update();
		if (m_onChanged) {
			m_onChanged(m_sat, m_val);
		}
	}

	int m_hue = 0;
	int m_sat = 255;
	int m_val = 255;
	bool m_dragging = false;
	QImage m_cache;
	std::function<void(int, int)> m_onChanged;
};

class HueBarWidget final : public QWidget {
public:
	explicit HueBarWidget(
			std::function<void(int)> onChanged,
			QWidget *parent = nullptr)
		: QWidget(parent)
		, m_onChanged(std::move(onChanged)) {
		setFixedSize(26, 220);
		setCursor(Qt::SizeVerCursor);
		m_cache = QImage(width(), height(), QImage::Format_RGB32);
		const int h = m_cache.height();
		for (int y = 0; y < h; ++y) {
			const int hue = std::clamp(qRound((y * 359.0) / std::max(1, h - 1)), 0, 359);
			const QRgb rgb = QColor::fromHsv(hue, 255, 255).rgb();
			QRgb *line = reinterpret_cast<QRgb *>(m_cache.scanLine(y));
			std::fill(line, line + m_cache.width(), rgb);
		}
	}

	void setHue(int hue) {
		const int clamped = std::clamp(hue, 0, 359);
		if (clamped != m_hue) {
			m_hue = clamped;
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.drawImage(rect(), m_cache);
		p.setPen(QColor(50, 54, 62));
		p.drawRect(rect().adjusted(0, 0, -1, -1));

		const int y = std::clamp(qRound((m_hue / 359.0) * (height() - 1)), 1, height() - 2);
		p.setPen(QPen(Qt::black, 2.0));
		p.drawLine(0, y, width() - 1, y);
		p.setPen(QPen(Qt::white, 1.0));
		p.drawLine(1, y, width() - 2, y);
	}

	void mousePressEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton) {
			m_dragging = true;
			pickAt(event->position());
		}
	}

	void mouseMoveEvent(QMouseEvent *event) override {
		if (m_dragging && (event->buttons() & Qt::LeftButton)) {
			pickAt(event->position());
		}
	}

	void mouseReleaseEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton) {
			m_dragging = false;
		}
	}

private:
	void pickAt(QPointF pos) {
		const int y = std::clamp(qRound(pos.y()), 0, height() - 1);
		m_hue = std::clamp(qRound((y * 359.0) / std::max(1, height() - 1)), 0, 359);
		update();
		if (m_onChanged) {
			m_onChanged(m_hue);
		}
	}

	int m_hue = 0;
	bool m_dragging = false;
	QImage m_cache;
	std::function<void(int)> m_onChanged;
};

class AlphaBarWidget final : public QWidget {
public:
	explicit AlphaBarWidget(
			std::function<void(int)> onChanged,
			QWidget *parent = nullptr)
		: QWidget(parent)
		, m_checker(CreateCheckerPixmap(6))
		, m_onChanged(std::move(onChanged)) {
		setFixedSize(26, 220);
		setCursor(Qt::SizeVerCursor);
	}

	void setColorAndAlpha(const QColor &baseColor, int alpha) {
		m_baseColor = QColor(baseColor.red(), baseColor.green(), baseColor.blue(), 255);
		m_alpha = std::clamp(alpha, 0, 255);
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		const QRect inner = rect().adjusted(1, 1, -1, -1);
		p.drawTiledPixmap(inner, m_checker);

		QLinearGradient grad(inner.topLeft(), inner.bottomLeft());
		QColor topColor = m_baseColor;
		topColor.setAlpha(255);
		QColor bottomColor = m_baseColor;
		bottomColor.setAlpha(0);
		grad.setColorAt(0.0, topColor);
		grad.setColorAt(1.0, bottomColor);
		p.fillRect(inner, grad);

		p.setPen(QColor(50, 54, 62));
		p.drawRect(rect().adjusted(0, 0, -1, -1));

		const int y = std::clamp(
			qRound(((255 - m_alpha) / 255.0) * (height() - 1)),
			1,
			height() - 2);
		p.setPen(QPen(Qt::black, 2.0));
		p.drawLine(0, y, width() - 1, y);
		p.setPen(QPen(Qt::white, 1.0));
		p.drawLine(1, y, width() - 2, y);
	}

	void mousePressEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton) {
			m_dragging = true;
			pickAt(event->position());
		}
	}

	void mouseMoveEvent(QMouseEvent *event) override {
		if (m_dragging && (event->buttons() & Qt::LeftButton)) {
			pickAt(event->position());
		}
	}

	void mouseReleaseEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton) {
			m_dragging = false;
		}
	}

private:
	void pickAt(QPointF pos) {
		const int y = std::clamp(qRound(pos.y()), 0, height() - 1);
		m_alpha = std::clamp(
			qRound(((height() - 1 - y) * 255.0) / std::max(1, height() - 1)),
			0,
			255);
		update();
		if (m_onChanged) {
			m_onChanged(m_alpha);
		}
	}

	QPixmap m_checker;
	QColor m_baseColor = Qt::black;
	int m_alpha = 255;
	bool m_dragging = false;
	std::function<void(int)> m_onChanged;
};

class ColorCompareWidget final : public QWidget {
public:
	explicit ColorCompareWidget(QWidget *parent = nullptr)
		: QWidget(parent)
		, m_checker(CreateCheckerPixmap(6)) {
		setFixedSize(96, 44);
	}

	void setColors(const QColor &oldColor, const QColor &newColor) {
		m_oldColor = oldColor;
		m_newColor = newColor;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		const int half = width() / 2;
		const QRect leftRect(1, 1, half - 1, height() - 2);
		const QRect rightRect(half, 1, width() - half - 1, height() - 2);
		DrawCheckeredColor(p, leftRect, m_oldColor, m_checker);
		DrawCheckeredColor(p, rightRect, m_newColor, m_checker);
		DrawWinBevel(p, rect().adjusted(0, 0, -1, -1), true);
	}

private:
	QPixmap m_checker;
	QColor m_oldColor = Qt::black;
	QColor m_newColor = Qt::black;
};

class ColorPickerDialog final : public QDialog {
public:
	ColorPickerDialog(
			const QColor &color1,
			const QColor &color2,
			bool startWithSecondary,
			QWidget *parent = nullptr)
		: QDialog(parent)
		, m_color1(color1)
		, m_color2(color2)
		, m_origColor1(color1)
		, m_origColor2(color2)
		, m_editingSecondary(startWithSecondary) {
		setWindowTitle(QStringLiteral("Изменение цвета — RGB / HSV / Альфа"));
		setModal(true);
		setStyleSheet(QStringLiteral(
			"QDialog { background: #22262E; color: #F0F2F5; }"
			"QLabel { color: #E2E6ED; font-size: 12px; }"
			"QRadioButton { color: #F0F2F5; font-size: 12px; spacing: 6px; }"
			"QSpinBox, QLineEdit { background: #161920; color: #F5F7FA; border: 1px solid #3D4554; "
			"border-radius: 3px; padding: 3px 6px; font-size: 12px; }"
			"QPushButton { background: #333A46; color: #F0F2F5; border: 1px solid #4A5364; "
			"border-radius: 4px; padding: 6px 12px; font-size: 12px; }"
			"QPushButton:hover { background: #3F4756; }"
			"QPushButton:pressed { background: #282E38; }"));

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(14, 14, 14, 14);
		root->setSpacing(12);

		// Target slot switcher
		auto *slotRow = new QHBoxLayout();
		slotRow->setSpacing(12);
		auto *slotLabel = new QLabel(QStringLiteral("Редактировать:"), this);
		m_radioColor1 = new QRadioButton(QStringLiteral("Цвет 1 (ЛКМ)"), this);
		m_radioColor2 = new QRadioButton(QStringLiteral("Цвет 2 (ПКМ)"), this);
		m_radioColor1->setChecked(!m_editingSecondary);
		m_radioColor2->setChecked(m_editingSecondary);
		slotRow->addWidget(slotLabel);
		slotRow->addWidget(m_radioColor1);
		slotRow->addWidget(m_radioColor2);
		slotRow->addStretch();
		root->addLayout(slotRow);

		// Spectrum + Hue + Alpha + Numeric controls
		auto *centerRow = new QHBoxLayout();
		centerRow->setSpacing(12);

		m_svSquare = new SvSquareWidget([this](int s, int v) {
			if (m_updating) {
				return;
			}
			m_sat = s;
			m_val = v;
			syncFromHsv();
		}, this);
		centerRow->addWidget(m_svSquare);

		auto *hueCol = new QVBoxLayout();
		hueCol->setSpacing(4);
		m_hueBar = new HueBarWidget([this](int h) {
			if (m_updating) {
				return;
			}
			m_hue = h;
			syncFromHsv();
		}, this);
		auto *hueLbl = new QLabel(QStringLiteral("H"), this);
		hueLbl->setAlignment(Qt::AlignCenter);
		hueCol->addWidget(m_hueBar);
		hueCol->addWidget(hueLbl);
		centerRow->addLayout(hueCol);

		auto *alphaCol = new QVBoxLayout();
		alphaCol->setSpacing(4);
		m_alphaBar = new AlphaBarWidget([this](int a) {
			if (m_updating) {
				return;
			}
			m_alpha = a;
			syncFromHsv();
		}, this);
		auto *alphaLbl = new QLabel(QStringLiteral("A"), this);
		alphaLbl->setAlignment(Qt::AlignCenter);
		alphaCol->addWidget(m_alphaBar);
		alphaCol->addWidget(alphaLbl);
		centerRow->addLayout(alphaCol);

		// Right side: preview + RGB + HSV + HEX
		auto *controlsCol = new QVBoxLayout();
		controlsCol->setSpacing(8);

		auto *previewRow = new QHBoxLayout();
		previewRow->setSpacing(10);
		m_compareWidget = new ColorCompareWidget(this);
		auto *previewTextCol = new QVBoxLayout();
		previewTextCol->setSpacing(2);
		previewTextCol->addWidget(new QLabel(QStringLiteral("Было  |  Стало"), this));
		m_alphaPctLabel = new QLabel(this);
		previewTextCol->addWidget(m_alphaPctLabel);
		previewRow->addWidget(m_compareWidget);
		previewRow->addLayout(previewTextCol);
		previewRow->addStretch();
		controlsCol->addLayout(previewRow);

		auto *grid = new QGridLayout();
		grid->setHorizontalSpacing(8);
		grid->setVerticalSpacing(6);

		auto makeSpin = [this](int minVal, int maxVal) {
			auto *sp = new QSpinBox(this);
			sp->setRange(minVal, maxVal);
			sp->setFixedWidth(72);
			return sp;
		};

		m_spinR = makeSpin(0, 255);
		m_spinG = makeSpin(0, 255);
		m_spinB = makeSpin(0, 255);
		m_spinA = makeSpin(0, 255);

		m_spinH = makeSpin(0, 359);
		m_spinS = makeSpin(0, 255);
		m_spinV = makeSpin(0, 255);

		grid->addWidget(new QLabel(QStringLiteral("R (Красный):"), this), 0, 0);
		grid->addWidget(m_spinR, 0, 1);
		grid->addWidget(new QLabel(QStringLiteral("H (Оттенок):"), this), 0, 2);
		grid->addWidget(m_spinH, 0, 3);

		grid->addWidget(new QLabel(QStringLiteral("G (Зелёный):"), this), 1, 0);
		grid->addWidget(m_spinG, 1, 1);
		grid->addWidget(new QLabel(QStringLiteral("S (Насыщ.):"), this), 1, 2);
		grid->addWidget(m_spinS, 1, 3);

		grid->addWidget(new QLabel(QStringLiteral("B (Синий):"), this), 2, 0);
		grid->addWidget(m_spinB, 2, 1);
		grid->addWidget(new QLabel(QStringLiteral("V (Яркость):"), this), 2, 2);
		grid->addWidget(m_spinV, 2, 3);

		grid->addWidget(new QLabel(QStringLiteral("A (Прозрач.):"), this), 3, 0);
		grid->addWidget(m_spinA, 3, 1);
		grid->addWidget(new QLabel(QStringLiteral("#HEX:"), this), 3, 2);
		m_hexEdit = new QLineEdit(this);
		m_hexEdit->setFixedWidth(92);
		m_hexEdit->setPlaceholderText(QStringLiteral("#RRGGBB"));
		grid->addWidget(m_hexEdit, 3, 3);

		controlsCol->addLayout(grid);

		m_systemPickerBtn = new QPushButton(QStringLiteral("Системная палитра (QColorDialog)..."), this);
		m_systemPickerBtn->setAutoDefault(false);
		m_systemPickerBtn->setDefault(false);
		controlsCol->addWidget(m_systemPickerBtn);
		controlsCol->addStretch();

		centerRow->addLayout(controlsCol);
		root->addLayout(centerRow);

		// Bottom buttons
		auto *bottomRow = new QHBoxLayout();
		bottomRow->setSpacing(8);
		bottomRow->addStretch();

		auto *cancelBtn = new QPushButton(QStringLiteral("Отмена"), this);
		cancelBtn->setAutoDefault(false);
		cancelBtn->setDefault(false);

		auto *okBtn = new QPushButton(QStringLiteral("Применить цвет"), this);
		okBtn->setAutoDefault(false);
		okBtn->setDefault(false);
		okBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: #2D6CDF; color: #FFFFFF; border: 1px solid #4A87F5; "
			"border-radius: 4px; padding: 6px 16px; font-weight: bold; }"
			"QPushButton:hover { background: #3A79EC; }"
			"QPushButton:pressed { background: #2359BE; }"));

		bottomRow->addWidget(cancelBtn);
		bottomRow->addWidget(okBtn);
		root->addLayout(bottomRow);

		connect(m_radioColor1, &QRadioButton::toggled, this, [this](bool checked) {
			if (checked && m_editingSecondary) {
				m_editingSecondary = false;
				loadActiveSlot();
			}
		});
		connect(m_radioColor2, &QRadioButton::toggled, this, [this](bool checked) {
			if (checked && !m_editingSecondary) {
				m_editingSecondary = true;
				loadActiveSlot();
			}
		});

		const auto onRgbSpin = [this](int) {
			if (m_updating) {
				return;
			}
			const QColor c(m_spinR->value(), m_spinG->value(), m_spinB->value(), m_spinA->value());
			applyExternalColor(c);
		};
		connect(m_spinR, qOverload<int>(&QSpinBox::valueChanged), this, onRgbSpin);
		connect(m_spinG, qOverload<int>(&QSpinBox::valueChanged), this, onRgbSpin);
		connect(m_spinB, qOverload<int>(&QSpinBox::valueChanged), this, onRgbSpin);
		connect(m_spinA, qOverload<int>(&QSpinBox::valueChanged), this, [this](int a) {
			if (m_updating) {
				return;
			}
			m_alpha = a;
			syncFromHsv();
		});

		const auto onHsvSpin = [this](int) {
			if (m_updating) {
				return;
			}
			m_hue = m_spinH->value();
			m_sat = m_spinS->value();
			m_val = m_spinV->value();
			syncFromHsv();
		};
		connect(m_spinH, qOverload<int>(&QSpinBox::valueChanged), this, onHsvSpin);
		connect(m_spinS, qOverload<int>(&QSpinBox::valueChanged), this, onHsvSpin);
		connect(m_spinV, qOverload<int>(&QSpinBox::valueChanged), this, onHsvSpin);

		connect(m_hexEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
			if (m_updating) {
				return;
			}
			QString clean = text.trimmed();
			if (!clean.startsWith(QLatin1Char('#'))) {
				clean.prepend(QLatin1Char('#'));
			}
			if (clean.size() != 7 && clean.size() != 9) {
				return;
			}
			const QColor parsed(clean);
			if (parsed.isValid()) {
				QColor c = parsed;
				if (clean.size() == 7) {
					c.setAlpha(m_alpha);
				}
				applyExternalColor(c, false);
			}
		});
		connect(m_hexEdit, &QLineEdit::editingFinished, this, [this]() {
			if (!m_updating) {
				syncWidgetsFromState();
			}
		});

		connect(m_systemPickerBtn, &QPushButton::clicked, this, [this]() {
			const QColor current = activeColor();
			QPointer<ColorPickerDialog> self(this);
			const QColor chosen = QColorDialog::getColor(
				current,
				this,
				QStringLiteral("Системная палитра"),
				QColorDialog::ShowAlphaChannel);
			if (!self || !chosen.isValid()) {
				return;
			}
			applyExternalColor(chosen);
		});

		connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
		connect(okBtn, &QPushButton::clicked, this, &QDialog::accept);

		loadActiveSlot();
		adjustSize();
		setFixedSize(sizeHint());
	}

	[[nodiscard]] QColor color1() const {
		return m_color1;
	}

	[[nodiscard]] QColor color2() const {
		return m_color2;
	}

	[[nodiscard]] bool editedSecondary() const {
		return m_editingSecondary;
	}

private:
	[[nodiscard]] QColor activeColor() const {
		return m_editingSecondary ? m_color2 : m_color1;
	}

	[[nodiscard]] QColor originalSlotColor() const {
		return m_editingSecondary ? m_origColor2 : m_origColor1;
	}

	void setActiveColor(const QColor &c) {
		if (m_editingSecondary) {
			m_color2 = c;
		} else {
			m_color1 = c;
		}
	}

	void loadActiveSlot() {
		applyExternalColor(activeColor(), true);
	}

	void applyExternalColor(const QColor &c, bool updateHexField = true) {
		int h = 0;
		int s = 0;
		int v = 0;
		int a = 255;
		c.getHsv(&h, &s, &v, &a);
		if (h >= 0) {
			m_hue = h;
		}
		m_sat = std::clamp(s, 0, 255);
		m_val = std::clamp(v, 0, 255);
		m_alpha = std::clamp(a, 0, 255);
		setActiveColor(c);
		syncWidgetsFromState(updateHexField);
	}

	void syncFromHsv() {
		const QColor c = QColor::fromHsv(m_hue, m_sat, m_val, m_alpha);
		setActiveColor(c);
		syncWidgetsFromState(true);
	}

	void syncWidgetsFromState(bool updateHexField = true) {
		m_updating = true;
		const QColor c = activeColor();
		m_svSquare->setHsv(m_hue, m_sat, m_val);
		m_hueBar->setHue(m_hue);
		m_alphaBar->setColorAndAlpha(c, m_alpha);
		m_compareWidget->setColors(originalSlotColor(), c);

		m_spinR->setValue(c.red());
		m_spinG->setValue(c.green());
		m_spinB->setValue(c.blue());
		m_spinA->setValue(c.alpha());

		m_spinH->setValue(m_hue);
		m_spinS->setValue(m_sat);
		m_spinV->setValue(m_val);

		m_alphaPctLabel->setText(
			QStringLiteral("Непрозр.: %1%").arg(qRound(c.alphaF() * 100.0)));

		if (updateHexField) {
			m_hexEdit->setText(
				(c.alpha() < 255)
					? c.name(QColor::HexArgb).toUpper()
					: c.name(QColor::HexRgb).toUpper());
		}
		m_updating = false;
	}

	QColor m_color1;
	QColor m_color2;
	QColor m_origColor1;
	QColor m_origColor2;
	bool m_editingSecondary = false;
	int m_hue = 0;
	int m_sat = 255;
	int m_val = 255;
	int m_alpha = 255;
	bool m_updating = false;

	QRadioButton *m_radioColor1 = nullptr;
	QRadioButton *m_radioColor2 = nullptr;
	SvSquareWidget *m_svSquare = nullptr;
	HueBarWidget *m_hueBar = nullptr;
	AlphaBarWidget *m_alphaBar = nullptr;
	ColorCompareWidget *m_compareWidget = nullptr;
	QLabel *m_alphaPctLabel = nullptr;
	QSpinBox *m_spinR = nullptr;
	QSpinBox *m_spinG = nullptr;
	QSpinBox *m_spinB = nullptr;
	QSpinBox *m_spinA = nullptr;
	QSpinBox *m_spinH = nullptr;
	QSpinBox *m_spinS = nullptr;
	QSpinBox *m_spinV = nullptr;
	QLineEdit *m_hexEdit = nullptr;
	QPushButton *m_systemPickerBtn = nullptr;
};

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
		p.fillRect(rect(), QColor(192, 192, 192));
		DrawWinBevel(p, rect().adjusted(0, 0, -1, -1), true);

		const QRect secRect = secondaryRect();
		const QRect priRect = primaryRect();

		DrawCheckeredColor(p, secRect.adjusted(2, 2, -2, -2), m_secondary, m_checker);
		DrawWinBevel(p, secRect, false);

		DrawCheckeredColor(p, priRect.adjusted(2, 2, -2, -2), m_primary, m_checker);
		DrawWinBevel(p, priRect, false);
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
		if (!m_color.isValid()) {
			p.fillRect(rect(), QColor(208, 210, 214));
			DrawWinBevel(p, rect().adjusted(0, 0, -1, -1), true);
			p.setPen(QPen(QColor(145, 150, 158), 1.0, Qt::DotLine));
			p.drawRect(rect().adjusted(4, 4, -5, -5));
			return;
		}
		DrawCheckeredColor(p, rect().adjusted(2, 2, -2, -2), m_color, m_checker);
		DrawWinBevel(p, rect().adjusted(0, 0, -1, -1), true);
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
		p.fillRect(rect(), QColor(238, 240, 244));
		DrawWinBevel(p, rect().adjusted(0, 0, -1, -1), true);

		int displaySize = m_size;
		if (m_tool == PaintTool::Pencil) {
			displaySize = std::clamp(m_size, 1, 8);
		} else if (m_tool == PaintTool::Brush || m_tool == PaintTool::Eraser) {
			displaySize = std::clamp(m_size, 2, 64);
		}
		const qreal previewD = std::clamp(static_cast<qreal>(displaySize), 2.0, 24.0);
		const QPointF center(width() * 0.5, height() * 0.5);

		p.setRenderHint(QPainter::Antialiasing, true);
		if (m_tool == PaintTool::Eraser) {
			p.setPen(QPen(QColor(60, 64, 72), 1.0));
			p.setBrush(Qt::white);
			p.drawRect(QRectF(center.x() - previewD * 0.5, center.y() - previewD * 0.5, previewD, previewD));
		} else if (m_tool == PaintTool::Brush && m_shape == BrushShape::Square) {
			p.setPen(Qt::NoPen);
			p.setBrush((m_color.alpha() > 20) ? m_color : QColor(40, 44, 52));
			p.drawRect(QRectF(center.x() - previewD * 0.5, center.y() - previewD * 0.5, previewD, previewD));
		} else {
			p.setPen(Qt::NoPen);
			p.setBrush((m_color.alpha() > 20) ? m_color : QColor(40, 44, 52));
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

		// Classic MS Paint workspace background & 1px frame + 8 resize handles
		p.fillRect(rect(), QColor(112, 118, 128));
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

		// Classic Paint sheet border & 8 corner/edge handle squares
		p.setRenderHint(QPainter::Antialiasing, false);
		p.setPen(QColor(24, 28, 34));
		p.drawRect(sheet.adjusted(-1, -1, 0, 0));

		const QColor handleColor(0, 102, 204);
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
		const QRect pillRect(
			sheet.right() - fm.horizontalAdvance(badge) - 18,
			sheet.top() + 6,
			fm.horizontalAdvance(badge) + 12,
			fm.height() + 4);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(18, 24, 34, 185));
		p.drawRoundedRect(pillRect, 4, 4);
		p.setPen(QColor(145, 230, 255));
		p.drawText(pillRect, Qt::AlignCenter, badge);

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

		auto *applyBtn = new QToolButton(m_textBar);
		applyBtn->setText(QStringLiteral("✓"));
		applyBtn->setToolTip(QStringLiteral("Вставить текст (Enter)"));
		applyBtn->setFixedSize(26, 26);
		applyBtn->setStyleSheet(QStringLiteral(
			"QToolButton { background: #2D6CDF; color: #FFFFFF; border: 1px solid #4A87F5; "
			"border-radius: 3px; font-weight: bold; }"
			"QToolButton:hover { background: #3A79EC; }"));

		auto *cancelBtn = new QToolButton(m_textBar);
		cancelBtn->setText(QStringLiteral("✕"));
		cancelBtn->setToolTip(QStringLiteral("Отменить ввод (Esc)"));
		cancelBtn->setFixedSize(26, 26);
		cancelBtn->setStyleSheet(QStringLiteral(
			"QToolButton { background: #3B404C; color: #FFFFFF; border: 1px solid #555C6B; "
			"border-radius: 3px; }"
			"QToolButton:hover { background: #4C5261; }"));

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
		m_textBar->move(std::clamp(wx, 4, maxX), std::clamp(wy, 4, maxY));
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
			"border-radius: 3px; padding: 2px 6px; }")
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

class PaintDialog final : public QDialog {
public:
	PaintDialog(
			QSize canvasSize,
			const QImage &initialImage,
			bool allowSaveForever,
			std::function<void(QImage)> onSaveOnce,
			std::function<void(QString, QImage)> onSaveForever,
			QWidget *parent = nullptr)
		: QDialog(parent)
		, m_allowSaveForever(allowSaveForever)
		, m_onSaveOnce(std::move(onSaveOnce))
		, m_onSaveForever(std::move(onSaveForever)) {
		const QSize safeSize(
			(canvasSize.width() > 0) ? std::min(canvasSize.width(), 4096) : 680,
			(canvasSize.height() > 0) ? std::min(canvasSize.height(), 4096) : 320);

		setWindowTitle(
			QStringLiteral("Paint — Редактор (%1 × %2)")
				.arg(safeSize.width())
				.arg(safeSize.height()));
		setModal(true);
		setWindowModality(Qt::ApplicationModal);
		resize(960, 640);
		setMinimumSize(780, 560);

		setStyleSheet(QStringLiteral(
			"QDialog { background: #1D2129; color: #EEF1F6; }"
			"QLabel { color: #D8DEE8; font-size: 12px; }"
			"QCheckBox { color: #20242C; font-size: 11px; spacing: 5px; }"
			"QComboBox, QSpinBox { background: #FFFFFF; color: #1E222A; border: 1px solid #8A919E; "
			"border-radius: 2px; padding: 2px 4px; font-size: 11px; }"));

		auto *mainLayout = new QVBoxLayout(this);
		mainLayout->setContentsMargins(8, 8, 8, 8);
		mainLayout->setSpacing(6);

		mainLayout->addWidget(buildTopBar());

		// Middle workspace: left classic MS Paint toolbar + center canvas scroll area
		auto *workspaceRow = new QHBoxLayout();
		workspaceRow->setSpacing(8);

		workspaceRow->addWidget(buildLeftToolbox());

		auto *scrollArea = new QScrollArea(this);
		scrollArea->setWidgetResizable(false);
		scrollArea->setAlignment(Qt::AlignCenter);
		scrollArea->setStyleSheet(QStringLiteral(
			"QScrollArea { background: #6B7280; border: 2px inset #4E545F; }"));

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

		m_canvas = new PaintCanvas(safeSize, initialImage, std::move(callbacks), scrollArea);
		scrollArea->setWidget(m_canvas);
		workspaceRow->addWidget(scrollArea, 1);

		mainLayout->addLayout(workspaceRow, 1);
		mainLayout->addWidget(buildPaletteBar());
		mainLayout->addWidget(buildStatusBar());
		mainLayout->addWidget(buildBottomSaveBar());

		setupShortcuts();
		selectTool(PaintTool::Brush);
		setPrimaryColor(Qt::black);
		setSecondaryColor(Qt::white);
		updateHistoryButtons();
		updateZoomLabel(m_canvas->zoom());
		updateStatusBar();
	}

protected:
	void keyPressEvent(QKeyEvent *event) override {
		if (event->key() == Qt::Key_Escape) {
			if (m_canvas->hasActiveTextEditor()) {
				m_canvas->cancelActiveText();
				event->accept();
				return;
			}
			if (m_namingBox && m_namingBox->isVisible()) {
				hideSaveForeverNaming();
				event->accept();
				return;
			}
			reject();
			return;
		}

		QWidget *focused = QApplication::focusWidget();
		if (qobject_cast<QLineEdit *>(focused) || qobject_cast<QAbstractSpinBox *>(focused)) {
			QDialog::keyPressEvent(event);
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
		QDialog::keyPressEvent(event);
	}

	bool eventFilter(QObject *watched, QEvent *event) override {
		if (watched == m_styleNameEdit && event->type() == QEvent::KeyPress) {
			const auto *ke = static_cast<QKeyEvent *>(event);
			if (ke->key() == Qt::Key_Escape) {
				hideSaveForeverNaming();
				return true;
			}
		}
		return QDialog::eventFilter(watched, event);
	}

private:
	QWidget *buildTopBar() {
		auto *bar = new QFrame(this);
		bar->setStyleSheet(QStringLiteral(
			"QFrame { background: #262B35; border: 1px solid #384050; border-radius: 4px; }"
			"QPushButton { background: #333A46; color: #F0F2F5; border: 1px solid #4A5364; "
			"border-radius: 3px; padding: 5px 10px; font-size: 12px; }"
			"QPushButton:hover { background: #414959; }"
			"QPushButton:pressed { background: #292F3A; }"
			"QPushButton:disabled { background: #232730; color: #6E7788; border-color: #323844; }"));

		auto *row = new QHBoxLayout(bar);
		row->setContentsMargins(8, 6, 8, 6);
		row->setSpacing(6);

		auto makeActionBtn = [bar](const QString &text, const QString &tooltip) {
			auto *btn = new QPushButton(text, bar);
			btn->setToolTip(tooltip);
			btn->setAutoDefault(false);
			btn->setDefault(false);
			return btn;
		};

		m_undoBtn = makeActionBtn(QStringLiteral("↶ Отменить"), QStringLiteral("Отменить (Ctrl+Z)"));
		m_redoBtn = makeActionBtn(QStringLiteral("↷ Повторить"), QStringLiteral("Повторить (Ctrl+Y)"));
		auto *clearBtn = makeActionBtn(QStringLiteral("Очистить (прозрачно)"), QStringLiteral("Очистить весь холст до прозрачности"));
		auto *fillPrimaryBtn = makeActionBtn(QStringLiteral("Залить Цветом 1"), QStringLiteral("Залить весь холст текущим Цветом 1"));
		auto *whiteBtn = makeActionBtn(QStringLiteral("Белый холст"), QStringLiteral("Заполнить холст непрозрачным белым цветом"));
		auto *loadImgBtn = makeActionBtn(QStringLiteral("Картинка с диска..."), QStringLiteral("Загрузить PNG/JPG/WEBP на холст"));
		loadImgBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: #2D5A9E; color: #FFFFFF; border: 1px solid #4577C2; "
			"border-radius: 3px; padding: 5px 10px; font-size: 12px; }"
			"QPushButton:hover { background: #376AB8; }"));

		auto *sep1 = new QFrame(bar);
		sep1->setFrameShape(QFrame::VLine);
		sep1->setStyleSheet(QStringLiteral("color: #444C5C;"));
		auto *sep2 = new QFrame(bar);
		sep2->setFrameShape(QFrame::VLine);
		sep2->setStyleSheet(QStringLiteral("color: #444C5C;"));

		row->addWidget(m_undoBtn);
		row->addWidget(m_redoBtn);
		row->addWidget(sep1);
		row->addWidget(clearBtn);
		row->addWidget(fillPrimaryBtn);
		row->addWidget(whiteBtn);
		row->addWidget(sep2);
		row->addWidget(loadImgBtn);
		row->addStretch();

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
		auto *panel = new QFrame(this);
		panel->setFixedWidth(164);
		panel->setStyleSheet(QStringLiteral(
			"QFrame#paintToolbox { background: #C8CCD2; border-top: 2px solid #FFFFFF; "
			"border-left: 2px solid #FFFFFF; border-right: 2px solid #727780; "
			"border-bottom: 2px solid #727780; }"));
		panel->setObjectName(QStringLiteral("paintToolbox"));

		auto *col = new QVBoxLayout(panel);
		col->setContentsMargins(6, 6, 6, 6);
		col->setSpacing(5);

		auto *title = new QLabel(QStringLiteral("Инструменты"), panel);
		title->setStyleSheet(QStringLiteral("color: #1D2129; font-weight: bold; font-size: 11px;"));
		title->setAlignment(Qt::AlignCenter);
		col->addWidget(title);

		// 2-column classic beveled tool grid
		auto *toolGrid = new QGridLayout();
		toolGrid->setHorizontalSpacing(4);
		toolGrid->setVerticalSpacing(3);

		m_toolGroup = new QButtonGroup(this);
		m_toolGroup->setExclusive(true);

		const QString toolBtnStyle = QStringLiteral(
			"QToolButton { background: #D8DCE2; color: #181B20; "
			"border-top: 2px solid #FFFFFF; border-left: 2px solid #FFFFFF; "
			"border-right: 2px solid #747A84; border-bottom: 2px solid #747A84; "
			"border-radius: 1px; padding: 2px; }"
			"QToolButton:hover { background: #E4E8EE; }"
			"QToolButton:checked { background: #F5F7FA; "
			"border-top: 2px solid #68707B; border-left: 2px solid #68707B; "
			"border-right: 2px solid #FFFFFF; border-bottom: 2px solid #FFFFFF; "
			"outline: 1px solid #2D6CDF; }");

		for (size_t i = 0; i < kToolDescriptors.size(); ++i) {
			const auto &desc = kToolDescriptors[i];
			auto *btn = new QToolButton(panel);
			btn->setCheckable(true);
			btn->setIcon(CreateToolIcon(desc.tool));
			btn->setIconSize(QSize(18, 18));
			btn->setFixedSize(68, 25);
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
		sizeBox->setStyleSheet(QStringLiteral(
			"QFrame#sizeBox { background: #D2D6DC; border-top: 1px solid #787E88; "
			"border-left: 1px solid #787E88; border-right: 1px solid #FFFFFF; "
			"border-bottom: 1px solid #FFFFFF; }"));
		sizeBox->setObjectName(QStringLiteral("sizeBox"));
		auto *sizeLayout = new QVBoxLayout(sizeBox);
		sizeLayout->setContentsMargins(6, 6, 6, 6);
		sizeLayout->setSpacing(4);

		auto *sizeHeaderRow = new QHBoxLayout();
		m_sizeLabel = new QLabel(QStringLiteral("Толщина: 6 px"), sizeBox);
		m_sizeLabel->setStyleSheet(QStringLiteral("color: #1D2129; font-weight: bold; font-size: 11px;"));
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

		// Classic MS Paint Options Well (Shape mode / Brush shape / Eraser / Tolerance / Text)
		auto *optBox = new QFrame(panel);
		optBox->setStyleSheet(QStringLiteral(
			"QFrame#optBox { background: #D2D6DC; border-top: 1px solid #787E88; "
			"border-left: 1px solid #787E88; border-right: 1px solid #FFFFFF; "
			"border-bottom: 1px solid #FFFFFF; }"));
		optBox->setObjectName(QStringLiteral("optBox"));
		auto *optLayout = new QVBoxLayout(optBox);
		optLayout->setContentsMargins(6, 6, 6, 6);
		optLayout->setSpacing(5);

		auto *optTitle = new QLabel(QStringLiteral("Параметры"), optBox);
		optTitle->setStyleSheet(QStringLiteral("color: #1D2129; font-weight: bold; font-size: 11px;"));
		optLayout->addWidget(optTitle);

		// Shape fill mode buttons (always visible for quick choice, highlighted when shapes selected)
		m_shapeModeGroupWidget = new QWidget(optBox);
		auto *shapeModeLayout = new QVBoxLayout(m_shapeModeGroupWidget);
		shapeModeLayout->setContentsMargins(0, 0, 0, 0);
		shapeModeLayout->setSpacing(3);
		auto *shapeLbl = new QLabel(QStringLiteral("Заливка фигур:"), m_shapeModeGroupWidget);
		shapeLbl->setStyleSheet(QStringLiteral("color: #2B303A; font-size: 10px;"));
		shapeModeLayout->addWidget(shapeLbl);

		m_shapeFillGroup = new QButtonGroup(this);
		m_shapeFillGroup->setExclusive(true);
		const QString modeBtnStyle = QStringLiteral(
			"QToolButton { background: #DCE0E6; color: #1B1E24; border: 1px solid #868D99; "
			"border-radius: 2px; padding: 3px 6px; font-size: 11px; text-align: left; }"
			"QToolButton:checked { background: #2D6CDF; color: #FFFFFF; border-color: #1C4FA8; font-weight: bold; }");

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
		auto *eraseToColor2 = new QCheckBox(QStringLiteral("Ластик в Цвет 2"), m_eraserOptionsWidget);
		eraseToColor2->setToolTip(QStringLiteral("Если отмечено — стирает Цветом 2 вместо прозрачности"));
		connect(eraseToColor2, &QCheckBox::toggled, this, [this](bool checked) {
			m_canvas->setEraseToSecondary(checked);
		});
		eraserOptLayout->addWidget(eraseToColor2);
		optLayout->addWidget(m_eraserOptionsWidget);

		// Flood fill tolerance slider
		m_fillOptionsWidget = new QWidget(optBox);
		auto *fillOptLayout = new QVBoxLayout(m_fillOptionsWidget);
		fillOptLayout->setContentsMargins(0, 0, 0, 0);
		fillOptLayout->setSpacing(2);
		m_toleranceLabel = new QLabel(QStringLiteral("Допуск заливки: 12"), m_fillOptionsWidget);
		m_toleranceLabel->setStyleSheet(QStringLiteral("color: #20242C; font-size: 11px;"));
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
		m_toolHintLabel->setStyleSheet(QStringLiteral("color: #2B303A; font-size: 10px;"));
		optLayout->addWidget(m_toolHintLabel);

		col->addWidget(optBox);

		// Quote safe-zone toggle
		auto *quoteCheck = new QCheckBox(QStringLiteral("Показать рамку квоты"), panel);
		quoteCheck->setToolTip(QStringLiteral(
			"Пунктирная направляющая поверх холста (не попадает в сохраняемую картинку)"));
		connect(quoteCheck, &QCheckBox::toggled, this, [this](bool checked) {
			m_canvas->setShowQuoteFrame(checked);
		});
		col->addWidget(quoteCheck);

		col->addStretch();
		return panel;
	}

	QWidget *buildPaletteBar() {
		auto *bar = new QFrame(this);
		bar->setStyleSheet(QStringLiteral(
			"QFrame#paintPaletteBar { background: #C8CCD2; border-top: 2px solid #FFFFFF; "
			"border-left: 2px solid #FFFFFF; border-right: 2px solid #727780; "
			"border-bottom: 2px solid #727780; }"));
		bar->setObjectName(QStringLiteral("paintPaletteBar"));

		auto *row = new QHBoxLayout(bar);
		row->setContentsMargins(8, 6, 8, 6);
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
			"QToolButton { background: #DCE0E6; color: #181B20; border: 1px solid #747A84; "
			"border-radius: 2px; font-weight: bold; font-size: 13px; }"
			"QToolButton:hover { background: #EAECEF; }"));
		connect(swapBtn, &QToolButton::clicked, this, [this]() {
			swapColors();
		});

		activeTop->addWidget(m_activeColorsWidget);
		activeTop->addWidget(swapBtn);
		activeCol->addLayout(activeTop);

		m_colorSummaryLabel = new QLabel(bar);
		m_colorSummaryLabel->setStyleSheet(QStringLiteral("color: #20242C; font-size: 10px;"));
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
			QStringLiteral("Изменить цвета\n(любой RGB/HSV)..."),
			bar);
		editColorsBtn->setIconSize(QSize(18, 18));
		editColorsBtn->setAutoDefault(false);
		editColorsBtn->setDefault(false);
		editColorsBtn->setMinimumHeight(48);
		editColorsBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: #E4E8EE; color: #161920; border-top: 2px solid #FFFFFF; "
			"border-left: 2px solid #FFFFFF; border-right: 2px solid #6E747E; "
			"border-bottom: 2px solid #6E747E; padding: 6px 12px; font-size: 12px; font-weight: bold; }"
			"QPushButton:hover { background: #F2F5FA; }"
			"QPushButton:pressed { background: #CFD4DC; }"));
		connect(editColorsBtn, &QPushButton::clicked, this, [this]() {
			openCustomColorPicker(false);
		});
		row->addWidget(editColorsBtn);

		return bar;
	}

	QWidget *buildStatusBar() {
		auto *bar = new QFrame(this);
		bar->setStyleSheet(QStringLiteral(
			"QFrame { background: #262B35; border: 1px solid #353D4C; border-radius: 3px; }"
			"QLabel { color: #B8C1D1; font-size: 11px; }"
			"QToolButton { background: #333A46; color: #EAEFF6; border: 1px solid #4A5364; "
			"border-radius: 2px; padding: 1px 6px; font-size: 11px; }"
			"QToolButton:hover { background: #414959; }"));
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
		auto *bar = new QFrame(this);
		bar->setStyleSheet(QStringLiteral(
			"QFrame { background: #22262E; }"
			"QPushButton { background: #333A46; color: #F0F2F5; border: 1px solid #4B5568; "
			"border-radius: 4px; padding: 7px 14px; font-size: 12px; }"
			"QPushButton:hover { background: #414959; }"));
		auto *row = new QHBoxLayout(bar);
		row->setContentsMargins(4, 4, 4, 2);
		row->setSpacing(8);

		auto *cancelBtn = new QPushButton(QStringLiteral("Отмена"), bar);
		cancelBtn->setAutoDefault(false);
		cancelBtn->setDefault(false);
		connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);

		auto *saveOnceBtn = new QPushButton(QStringLiteral("Сохранить на один раз"), bar);
		saveOnceBtn->setAutoDefault(false);
		saveOnceBtn->setDefault(false);
		saveOnceBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: #2D6CDF; color: #FFFFFF; border: 1px solid #4A87F5; "
			"border-radius: 4px; padding: 7px 16px; font-size: 12px; font-weight: bold; }"
			"QPushButton:hover { background: #3A79EC; }"
			"QPushButton:pressed { background: #2359BE; }"));
		connect(saveOnceBtn, &QPushButton::clicked, this, [this]() {
			const QImage result = m_canvas->finalizeResultImage();
			auto cb = m_onSaveOnce;
			accept();
			if (cb) {
				cb(result);
			}
		});

		row->addWidget(cancelBtn);
		row->addStretch();
		row->addWidget(saveOnceBtn);

		if (m_allowSaveForever) {
			m_saveForeverBtn = new QPushButton(QStringLiteral("Сохранить навсегда"), bar);
			m_saveForeverBtn->setAutoDefault(false);
			m_saveForeverBtn->setDefault(false);
			m_saveForeverBtn->setStyleSheet(QStringLiteral(
				"QPushButton { background: #1F8A5B; color: #FFFFFF; border: 1px solid #2FB076; "
				"border-radius: 4px; padding: 7px 16px; font-size: 12px; font-weight: bold; }"
				"QPushButton:hover { background: #27A16B; }"
				"QPushButton:pressed { background: #19714A; }"));
			connect(m_saveForeverBtn, &QPushButton::clicked, this, [this]() {
				showSaveForeverNaming();
			});
			row->addWidget(m_saveForeverBtn);

			m_namingBox = new QWidget(bar);
			auto *nameRow = new QHBoxLayout(m_namingBox);
			nameRow->setContentsMargins(0, 0, 0, 0);
			nameRow->setSpacing(6);

			m_styleNameEdit = new QLineEdit(m_namingBox);
			m_styleNameEdit->setMinimumWidth(210);
			m_styleNameEdit->setPlaceholderText(QStringLiteral("Введите название стиля..."));
			m_styleNameEdit->setStyleSheet(QStringLiteral(
				"QLineEdit { background: #15181F; color: #FFFFFF; border: 1px solid #35B67E; "
				"border-radius: 4px; padding: 6px 10px; font-size: 12px; }"));
			m_styleNameEdit->installEventFilter(this);

			auto *confirmForeverBtn = new QPushButton(QStringLiteral("Сохранить стиль"), m_namingBox);
			confirmForeverBtn->setAutoDefault(false);
			confirmForeverBtn->setDefault(false);
			confirmForeverBtn->setStyleSheet(QStringLiteral(
				"QPushButton { background: #1F8A5B; color: #FFFFFF; border: 1px solid #2FB076; "
				"border-radius: 4px; padding: 7px 14px; font-size: 12px; font-weight: bold; }"
				"QPushButton:hover { background: #27A16B; }"));

			auto *cancelNameBtn = new QToolButton(m_namingBox);
			cancelNameBtn->setText(QStringLiteral("✕"));
			cancelNameBtn->setToolTip(QStringLiteral("Скрыть поле названия"));
			cancelNameBtn->setFixedSize(28, 30);
			cancelNameBtn->setStyleSheet(QStringLiteral(
				"QToolButton { background: #333A46; color: #E2E6ED; border: 1px solid #4B5568; "
				"border-radius: 4px; }"
				"QToolButton:hover { background: #414959; }"));

			nameRow->addWidget(m_styleNameEdit);
			nameRow->addWidget(confirmForeverBtn);
			nameRow->addWidget(cancelNameBtn);

			connect(m_styleNameEdit, &QLineEdit::textChanged, this, [this](const QString &) {
				m_styleNameEdit->setStyleSheet(QStringLiteral(
					"QLineEdit { background: #15181F; color: #FFFFFF; border: 1px solid #35B67E; "
					"border-radius: 4px; padding: 6px 10px; font-size: 12px; }"));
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
		ColorPickerDialog picker(m_primaryColor, m_secondaryColor, startWithSecondary, this);
		QPointer<PaintDialog> self(this);
		if (picker.exec() != QDialog::Accepted || !self) {
			return;
		}
		const QColor picked1 = picker.color1();
		const QColor picked2 = picker.color2();
		const bool changed1 = (picked1 != m_primaryColor);
		const bool changed2 = (picked2 != m_secondaryColor);

		setPrimaryColor(picked1);
		setSecondaryColor(picked2);

		if (changed1) {
			addCustomSwatch(picked1);
		}
		if (changed2) {
			addCustomSwatch(picked2);
		}
		if (!changed1 && !changed2) {
			addCustomSwatch(picker.editedSecondary() ? picked2 : picked1);
		}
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
		QPointer<PaintDialog> self(this);
		const QString path = QFileDialog::getOpenFileName(
			this,
			QStringLiteral("Открыть изображение на холст"),
			QString(),
			QStringLiteral("Изображения (*.png *.jpg *.jpeg *.webp *.bmp *.gif);;Все файлы (*)"));
		if (!self || path.isEmpty()) {
			return;
		}
		const QImage loaded(path);
		if (loaded.isNull()) {
			QMessageBox::warning(
				this,
				QStringLiteral("Ошибка загрузки"),
				QStringLiteral("Не удалось прочитать выбранное изображение."));
			return;
		}
		m_canvas->loadImageFitted(loaded);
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
			QMessageBox::information(
				this,
				QStringLiteral("Название стиля"),
				QStringLiteral("Введите название для сохранения стиля навсегда."));
			return;
		}
		const QImage result = m_canvas->finalizeResultImage();
		auto cb = m_onSaveForever;
		accept();
		if (cb) {
			cb(name, result);
		}
	}

	bool m_allowSaveForever = false;
	std::function<void(QImage)> m_onSaveOnce;
	std::function<void(QString, QImage)> m_onSaveForever;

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
	QWidget *topParent = parent ? parent->window() : nullptr;
	auto *dialog = new PaintDialog(
		canvasSize,
		initialImage,
		allowSaveForever,
		std::move(onSaveOnce),
		std::move(onSaveForever),
		topParent);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	QObject::connect(dialog, &QObject::destroyed, [] {
		Xenongram::ScheduleMemoryTrim(true);
	});
	dialog->open();
	dialog->raise();
	dialog->activateWindow();
}

} // namespace Xenongram
