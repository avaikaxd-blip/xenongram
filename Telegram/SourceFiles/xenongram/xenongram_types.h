/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QSize>
#include <QString>

#include <vector>

namespace Xenongram {

struct QuoteStyle {
	QString id;
	QString name;
	bool isBuiltin = true;
	QColor bgColor = QColor(24, 37, 51);
	QColor bgColorEnd = QColor(24, 37, 51);
	QColor borderColor = QColor(39, 57, 77);
	QColor textColor = QColor(245, 245, 245);
	QColor nameColor = QColor(100, 181, 246);
	QColor glowColor;
	QColor replyAccent = QColor(100, 181, 246);
	QColor replyBg = QColor(31, 48, 66);
	bool animatedTheme = false;
	QString customPngPath;
};

enum class NickEffectMode {
	Theme,
	Solid,
	RgbGlow,
	Multicolor,
};

enum class MultiPattern {
	Wave,
	Gradient,
	Pulse,
};

struct NickEffect {
	NickEffectMode mode = NickEffectMode::Theme;
	QColor solidColor = QColor(255, 36, 76);
	bool rgbCycle = true;
	QColor glowColor = QColor(255, 36, 76);
	double glowIntensity = 0.9;
	std::vector<QColor> multiColors = {
		QColor(255, 36, 76),
		QColor(255, 255, 255),
		QColor(142, 16, 40),
	};
	MultiPattern multiPattern = MultiPattern::Wave;
};

struct QuoteEntry {
	QString authorName;
	QString text;
	QImage avatar;
	QColor fallbackColor = QColor(200, 30, 58);
	QString replyAuthor;
	QString replyText;
};

struct QuoteSpec {
	QString styleId = QStringLiteral("xenon");
	QImage oneOffBackground;
	NickEffect nameEffect;
	std::vector<QuoteEntry> entries;
};

struct RenderedQuote {
	QByteArray bytes;
	QSize size;
	bool animated = false;
	int durationMs = 0;
	std::vector<QImage> previewFrames;
	int previewFps = 20;
};

} // namespace Xenongram
