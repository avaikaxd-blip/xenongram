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

enum class FakeSenderKind {
	AutoOrCustom,
	Me,
	Partner,
	ChatPeer,
	CustomName,
};

struct FakeMessageMeta {
	QString uid;
	quint64 peerId = 0;
	bool useCustomBubble = false;
	QString styleId = QStringLiteral("xenon");
	QImage oneOffBackground;
	QString oneOffBgPngPath;
	NickEffect nameEffect;
	bool hasCustomAvatar = false;
	QImage customAvatar;
	QString customAvatarPngPath;
	bool hideAvatar = false;
	bool outgoing = false;
	bool showSenderNameInPm = false;
	bool markRead = true;
	bool edited = false;
	bool deleted = false;
	quint64 authorPeerId = 0;
	QString authorName;
	QColor fallbackColor = QColor(200, 30, 58);
	QString text;
	qint64 replyToMsgId = 0;
	QString replyAuthor;
	QString replyText;
	qint64 date = 0;
};

struct FakeTemplateMessage {
	FakeSenderKind senderKind = FakeSenderKind::Partner;
	quint64 senderPeerId = 0;
	QString customAuthorName;
	QString text;
	int offsetSeconds = 0;
	int replyToTemplateIndex = -1;
	bool markRead = true;
	bool edited = false;
	bool deleted = false;
	bool useCustomBubble = false;
	QString styleId;
	bool showSenderNameInPm = false;
};

struct FakeTemplate {
	QString id;
	QString name;
	qint64 createdAt = 0;
	std::vector<FakeTemplateMessage> messages;
};

} // namespace Xenongram
