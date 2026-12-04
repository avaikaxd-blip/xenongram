/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_styles.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QUuid>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>

namespace Xenongram {
namespace {

constexpr auto kIndexFileName = "index.json";
constexpr auto kMaxStyleIdLength = 128;
constexpr auto kMaxSavedImageSide = 1024;
constexpr auto kMaxIndexFileBytes = 8 * 1024 * 1024;

QMutex &StylesMutex() {
	static QMutex mutex;
	return mutex;
}

[[nodiscard]] std::vector<QuoteStyle> BuiltinStyles() {
	return {
		QuoteStyle{
			.id = QStringLiteral("default"),
			.name = QStringLiteral("Стандарт"),
			.isBuiltin = true,
			.bgColor = QColor(0x18, 0x25, 0x33),
			.bgColorEnd = QColor(0x18, 0x25, 0x33),
			.borderColor = QColor(0x27, 0x39, 0x4D),
			.textColor = QColor(0xF5, 0xF5, 0xF5),
			.nameColor = QColor(0x64, 0xB5, 0xF6),
			.glowColor = QColor(),
			.replyAccent = QColor(0x64, 0xB5, 0xF6),
			.replyBg = QColor(0x1F, 0x30, 0x42),
			.animatedTheme = false,
		},
		QuoteStyle{
			.id = QStringLiteral("xenon"),
			.name = QStringLiteral("Xenon"),
			.isBuiltin = true,
			.bgColor = QColor(0x12, 0x0D, 0x11),
			.bgColorEnd = QColor(0x17, 0x0D, 0x13),
			.borderColor = QColor(0xC8, 0x1E, 0x3A),
			.textColor = QColor(0xF5, 0xF5, 0xF5),
			.nameColor = QColor(0xFF, 0x3B, 0x5C),
			.glowColor = QColor(0xC8, 0x1E, 0x3A),
			.replyAccent = QColor(0xFF, 0x3B, 0x5C),
			.replyBg = QColor(0x2A, 0x12, 0x1B),
			.animatedTheme = false,
		},
		QuoteStyle{
			.id = QStringLiteral("gay"),
			.name = QStringLiteral("Гейский"),
			.isBuiltin = true,
			.bgColor = QColor(0xE4, 0x03, 0x03),
			.bgColorEnd = QColor(0x73, 0x29, 0x82),
			.borderColor = QColor(255, 255, 255, 200),
			.textColor = QColor(255, 255, 255),
			.nameColor = QColor(255, 255, 255),
			.glowColor = QColor(255, 96, 176),
			.replyAccent = QColor(0xFF, 0xD5, 0x4F),
			.replyBg = QColor(12, 10, 18, 130),
			.animatedTheme = true,
		},
		QuoteStyle{
			.id = QStringLiteral("neon"),
			.name = QStringLiteral("Неон"),
			.isBuiltin = true,
			.bgColor = QColor(0x0A, 0x1A, 0x28),
			.bgColorEnd = QColor(0x06, 0x11, 0x1B),
			.borderColor = QColor(0x00, 0xEB, 0xFF),
			.textColor = QColor(0xEB, 0xFB, 0xFF),
			.nameColor = QColor(0x00, 0xEB, 0xFF),
			.glowColor = QColor(0x00, 0xEB, 0xFF),
			.replyAccent = QColor(0x00, 0xEB, 0xFF),
			.replyBg = QColor(0x0D, 0x29, 0x3D),
			.animatedTheme = true,
		},
		QuoteStyle{
			.id = QStringLiteral("fire"),
			.name = QStringLiteral("Огонь"),
			.isBuiltin = true,
			.bgColor = QColor(0x30, 0x10, 0x0A),
			.bgColorEnd = QColor(0x18, 0x09, 0x08),
			.borderColor = QColor(0xFF, 0x6E, 0x1E),
			.textColor = QColor(0xFF, 0xF3, 0xEC),
			.nameColor = QColor(0xFF, 0x85, 0x33),
			.glowColor = QColor(0xFF, 0x6E, 0x1E),
			.replyAccent = QColor(0xFF, 0x85, 0x33),
			.replyBg = QColor(0x3D, 0x17, 0x0F),
			.animatedTheme = true,
		},
		QuoteStyle{
			.id = QStringLiteral("gold"),
			.name = QStringLiteral("Золото"),
			.isBuiltin = true,
			.bgColor = QColor(0x2C, 0x22, 0x0C),
			.bgColorEnd = QColor(0x16, 0x11, 0x07),
			.borderColor = QColor(0xEB, 0xB9, 0x37),
			.textColor = QColor(0xFF, 0xF9, 0xE6),
			.nameColor = QColor(0xF5, 0xCA, 0x4E),
			.glowColor = QColor(0xEB, 0xB9, 0x37),
			.replyAccent = QColor(0xF5, 0xCA, 0x4E),
			.replyBg = QColor(0x38, 0x2B, 0x10),
			.animatedTheme = true,
		},
		QuoteStyle{
			.id = QStringLiteral("light"),
			.name = QStringLiteral("Светлый"),
			.isBuiltin = true,
			.bgColor = QColor(0xFF, 0xFF, 0xFF),
			.bgColorEnd = QColor(0xFF, 0xFF, 0xFF),
			.borderColor = QColor(0xD7, 0xDC, 0xE3),
			.textColor = QColor(0x14, 0x18, 0x1F),
			.nameColor = QColor(0x1E, 0x6F, 0xEB),
			.glowColor = QColor(),
			.replyAccent = QColor(0x1E, 0x6F, 0xEB),
			.replyBg = QColor(0xEE, 0xF2, 0xF7),
			.animatedTheme = false,
		},
	};
}

[[nodiscard]] bool IsBuiltinId(const QString &id) {
	static const auto kIds = std::array{
		QStringLiteral("default"),
		QStringLiteral("xenon"),
		QStringLiteral("gay"),
		QStringLiteral("neon"),
		QStringLiteral("fire"),
		QStringLiteral("gold"),
		QStringLiteral("light"),
	};
	return std::ranges::find(kIds, id) != kIds.end();
}

[[nodiscard]] bool IsAsciiIdToken(const QString &value) {
	if (value.isEmpty() || value.size() > kMaxStyleIdLength) {
		return false;
	}
	for (const auto ch : value) {
		const auto u = ch.unicode();
		const auto ok = (u >= u'a' && u <= u'z')
			|| (u >= u'A' && u <= u'Z')
			|| (u >= u'0' && u <= u'9')
			|| (u == u'_')
			|| (u == u'-');
		if (!ok) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool IsSafeCustomStyleId(const QString &id) {
	return IsAsciiIdToken(id) && !IsBuiltinId(id);
}

[[nodiscard]] bool IsPathInsideDir(
		const QString &dirPath,
		const QString &candidatePath) {
	const auto cleanDir = QDir::cleanPath(QFileInfo(dirPath).absoluteFilePath());
	const auto cleanFile = QDir::cleanPath(QFileInfo(candidatePath).absoluteFilePath());
	if (cleanDir.isEmpty() || cleanFile.isEmpty()) {
		return false;
	}
	const auto prefix = cleanDir.endsWith(u'/') ? cleanDir : (cleanDir + u'/');
	return cleanFile.startsWith(prefix);
}

[[nodiscard]] QString SafePngFileName(
		const QString &rawName,
		const QString &id) {
	const auto candidate = rawName.isEmpty()
		? (id + QStringLiteral(".png"))
		: rawName;
	if (candidate.contains(u'/')
		|| candidate.contains(u'\\')
		|| candidate.contains(QStringLiteral(".."))
		|| candidate.contains(QChar(0))) {
		return {};
	}
	if (QFileInfo(candidate).fileName() != candidate) {
		return {};
	}
	if (!candidate.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive)) {
		return {};
	}
	const auto stem = candidate.chopped(4);
	if (!IsAsciiIdToken(stem)) {
		return {};
	}
	return candidate;
}

[[nodiscard]] QString SerializeColor(const QColor &color) {
	return color.isValid() ? color.name(QColor::HexArgb) : QString();
}

[[nodiscard]] QColor ParseColor(
		const QJsonObject &obj,
		const QString &key,
		const QColor &fallback) {
	const auto raw = obj.value(key).toString();
	if (raw.isEmpty()) {
		return fallback;
	}
	const auto parsed = QColor(raw);
	return parsed.isValid() ? parsed : fallback;
}

[[nodiscard]] QColor SampleAverageColor(const QImage &image) {
	if (image.isNull()) {
		return QColor(24, 24, 30);
	}
	const auto tiny = image.scaled(
		16,
		16,
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
	if (tiny.isNull()) {
		return QColor(24, 24, 30);
	}
	double sumR = 0.0;
	double sumG = 0.0;
	double sumB = 0.0;
	double weight = 0.0;
	for (int y = 0; y < tiny.height(); ++y) {
		const auto *row = reinterpret_cast<const QRgb*>(tiny.constScanLine(y));
		for (int x = 0; x < tiny.width(); ++x) {
			const auto alpha = qAlpha(row[x]) / 255.0;
			if (alpha <= 0.05) {
				continue;
			}
			sumR += qRed(row[x]) * alpha;
			sumG += qGreen(row[x]) * alpha;
			sumB += qBlue(row[x]) * alpha;
			weight += alpha;
		}
	}
	if (weight <= 0.01) {
		return QColor(24, 24, 30);
	}
	return QColor(
		std::clamp(int(std::lround(sumR / weight)), 0, 255),
		std::clamp(int(std::lround(sumG / weight)), 0, 255),
		std::clamp(int(std::lround(sumB / weight)), 0, 255));
}

[[nodiscard]] std::vector<QuoteStyle> ReadCustomStylesLocked(const QString &dir) {
	auto result = std::vector<QuoteStyle>();
	auto file = QFile(dir + QString::fromLatin1(kIndexFileName));
	if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
		return result;
	}
	if (file.size() > kMaxIndexFileBytes) {
		return result;
	}
	const auto doc = QJsonDocument::fromJson(file.readAll());
	if (doc.isNull()) {
		return result;
	}
	const auto items = doc.isObject()
		? doc.object().value(QStringLiteral("styles")).toArray()
		: (doc.isArray() ? doc.array() : QJsonArray());

	auto seenIds = std::vector<QString>();
	result.reserve(size_t(items.size()));
	for (const auto &value : items) {
		if (!value.isObject()) {
			continue;
		}
		const auto obj = value.toObject();
		const auto id = obj.value(QStringLiteral("id")).toString();
		if (!IsSafeCustomStyleId(id)) {
			continue;
		}
		if (std::ranges::find(seenIds, id) != seenIds.end()) {
			continue;
		}

		const auto pngName = SafePngFileName(
			obj.value(QStringLiteral("png")).toString(),
			id);
		auto pngPath = QString();
		if (!pngName.isEmpty()) {
			const auto fullPath = dir + pngName;
			if (IsPathInsideDir(dir, fullPath) && QFileInfo::exists(fullPath)) {
				pngPath = fullPath;
			}
		}

		auto style = QuoteStyle();
		style.id = id;
		style.name = obj.value(QStringLiteral("name")).toString().trimmed();
		if (style.name.isEmpty()) {
			style.name = QStringLiteral("Custom");
		}
		style.isBuiltin = false;
		style.bgColor = ParseColor(
			obj,
			QStringLiteral("bgColor"),
			QColor(24, 24, 30));
		style.bgColorEnd = ParseColor(
			obj,
			QStringLiteral("bgColorEnd"),
			style.bgColor);
		style.borderColor = ParseColor(
			obj,
			QStringLiteral("borderColor"),
			QColor(56, 56, 66));
		style.textColor = ParseColor(
			obj,
			QStringLiteral("textColor"),
			QColor(245, 245, 245));
		const auto isDarkText = (style.textColor.lightness() < 128);
		style.nameColor = ParseColor(
			obj,
			QStringLiteral("nameColor"),
			isDarkText ? QColor(0x1E, 0x6F, 0xEB) : QColor(0x64, 0xB5, 0xF6));
		style.glowColor = ParseColor(obj, QStringLiteral("glowColor"), QColor());
		style.replyAccent = ParseColor(
			obj,
			QStringLiteral("replyAccent"),
			style.nameColor);
		style.replyBg = ParseColor(
			obj,
			QStringLiteral("replyBg"),
			isDarkText ? QColor(0, 0, 0, 22) : QColor(255, 255, 255, 26));
		style.animatedTheme = false;
		style.customPngPath = pngPath;

		seenIds.push_back(id);
		result.push_back(std::move(style));
	}
	return result;
}

bool WriteCustomStylesLocked(
		const QString &dir,
		const std::vector<QuoteStyle> &styles) {
	if (!QDir().mkpath(dir)) {
		return false;
	}
	auto array = QJsonArray();
	for (const auto &style : styles) {
		if (!IsSafeCustomStyleId(style.id)) {
			continue;
		}
		const auto pngName = style.customPngPath.isEmpty()
			? QString()
			: SafePngFileName(QFileInfo(style.customPngPath).fileName(), style.id);
		auto obj = QJsonObject{
			{ QStringLiteral("id"), style.id },
			{ QStringLiteral("name"), style.name },
			{ QStringLiteral("png"), pngName },
			{ QStringLiteral("bgColor"), SerializeColor(style.bgColor) },
			{ QStringLiteral("bgColorEnd"), SerializeColor(style.bgColorEnd) },
			{ QStringLiteral("borderColor"), SerializeColor(style.borderColor) },
			{ QStringLiteral("textColor"), SerializeColor(style.textColor) },
			{ QStringLiteral("nameColor"), SerializeColor(style.nameColor) },
			{ QStringLiteral("glowColor"), SerializeColor(style.glowColor) },
			{ QStringLiteral("replyAccent"), SerializeColor(style.replyAccent) },
			{ QStringLiteral("replyBg"), SerializeColor(style.replyBg) },
		};
		array.append(obj);
	}
	const auto root = QJsonObject{
		{ QStringLiteral("version"), 1 },
		{ QStringLiteral("styles"), array },
	};
	auto file = QSaveFile(dir + QString::fromLatin1(kIndexFileName));
	if (!file.open(QIODevice::WriteOnly)) {
		return false;
	}
	const auto json = QJsonDocument(root).toJson(QJsonDocument::Indented);
	if (file.write(json) != json.size()) {
		file.cancelWriting();
		return false;
	}
	return file.commit();
}

} // namespace

QString StylesStorageDir() {
	auto base = QStandardPaths::writableLocation(
		QStandardPaths::AppLocalDataLocation);
	if (base.isEmpty()) {
		base = QStandardPaths::writableLocation(
			QStandardPaths::GenericDataLocation);
	}
	if (base.isEmpty()) {
		base = QDir::tempPath();
	}
	while (base.endsWith(u'/') && base.size() > 1) {
		base.chop(1);
	}
	return base + QStringLiteral("/xenongram_styles/");
}

std::vector<QuoteStyle> LoadStyles() {
	auto styles = BuiltinStyles();
	const auto dir = StylesStorageDir();
	QMutexLocker lock(&StylesMutex());
	auto customs = ReadCustomStylesLocked(dir);
	styles.insert(
		styles.end(),
		std::make_move_iterator(customs.begin()),
		std::make_move_iterator(customs.end()));
	return styles;
}

std::optional<QuoteStyle> FindStyle(const QString &id) {
	if (id.isEmpty()) {
		return std::nullopt;
	}
	const auto builtins = BuiltinStyles();
	for (const auto &style : builtins) {
		if (style.id == id) {
			return style;
		}
	}
	if (!IsSafeCustomStyleId(id)) {
		return std::nullopt;
	}
	const auto dir = StylesStorageDir();
	QMutexLocker lock(&StylesMutex());
	const auto customs = ReadCustomStylesLocked(dir);
	for (const auto &style : customs) {
		if (style.id == id) {
			return style;
		}
	}
	return std::nullopt;
}

QuoteStyle SaveCustomStyle(
		const QString &name,
		const QImage &bg,
		const QColor &borderColor,
		const QColor &textColor) {
	const auto dir = StylesStorageDir();
	QMutexLocker lock(&StylesMutex());
	QDir().mkpath(dir);

	const auto id = QStringLiteral("custom_")
		+ QUuid::createUuid().toString(QUuid::Id128).left(16);
	auto displayName = name.trimmed();
	if (displayName.isEmpty()) {
		displayName = QStringLiteral("Custom");
	}

	const auto effectiveBorder = borderColor.isValid()
		? borderColor
		: QColor(56, 56, 66);
	const auto effectiveText = textColor.isValid()
		? textColor
		: QColor(245, 245, 245);
	const auto isDarkText = (effectiveText.lightness() < 128);
	const auto bgAvg = SampleAverageColor(bg);

	auto nameColor = isDarkText
		? QColor(0x1E, 0x6F, 0xEB)
		: QColor(0x64, 0xB5, 0xF6);
	if (effectiveBorder.hslSaturation() >= 40) {
		nameColor = isDarkText
			? effectiveBorder.darker(120)
			: effectiveBorder.lighter(125);
	}

	auto pngPath = QString();
	if (!bg.isNull()) {
		auto toSave = bg;
		if (std::max(toSave.width(), toSave.height()) > kMaxSavedImageSide) {
			toSave = toSave.scaled(
				kMaxSavedImageSide,
				kMaxSavedImageSide,
				Qt::KeepAspectRatio,
				Qt::SmoothTransformation);
		}
		const auto candidate = dir + id + QStringLiteral(".png");
		if (IsPathInsideDir(dir, candidate)) {
			auto pngFile = QSaveFile(candidate);
			if (pngFile.open(QIODevice::WriteOnly)) {
				if (toSave.save(&pngFile, "PNG") && pngFile.commit()) {
					pngPath = candidate;
				} else {
					pngFile.cancelWriting();
				}
			}
		}
	}

	auto style = QuoteStyle{
		.id = id,
		.name = displayName,
		.isBuiltin = false,
		.bgColor = bgAvg,
		.bgColorEnd = bgAvg,
		.borderColor = effectiveBorder,
		.textColor = effectiveText,
		.nameColor = nameColor,
		.glowColor = QColor(),
		.replyAccent = nameColor,
		.replyBg = isDarkText ? QColor(0, 0, 0, 22) : QColor(255, 255, 255, 26),
		.animatedTheme = false,
		.customPngPath = pngPath,
	};

	auto customs = ReadCustomStylesLocked(dir);
	customs.push_back(style);
	if (!WriteCustomStylesLocked(dir, customs) && !pngPath.isEmpty()) {
		QFile::remove(pngPath);
		style.customPngPath.clear();
	}
	return style;
}

bool DeleteCustomStyle(const QString &id) {
	if (!IsSafeCustomStyleId(id)) {
		return false;
	}
	const auto dir = StylesStorageDir();
	QMutexLocker lock(&StylesMutex());
	auto customs = ReadCustomStylesLocked(dir);
	const auto it = std::ranges::find_if(customs, [&](const QuoteStyle &s) {
		return s.id == id;
	});
	if (it == customs.end()) {
		return false;
	}
	const auto pngPath = it->customPngPath;
	customs.erase(it);
	if (!WriteCustomStylesLocked(dir, customs)) {
		return false;
	}
	if (!pngPath.isEmpty() && IsPathInsideDir(dir, pngPath)) {
		QFile::remove(pngPath);
	}
	const auto defaultPng = dir + id + QStringLiteral(".png");
	if (IsPathInsideDir(dir, defaultPng) && QFileInfo::exists(defaultPng)) {
		QFile::remove(defaultPng);
	}
	return true;
}

QImage LoadStyleBackground(const QuoteStyle &style) {
	if (style.customPngPath.isEmpty()) {
		return {};
	}
	if (style.customPngPath.contains(QStringLiteral(".."))
		|| style.customPngPath.contains(QChar(0))) {
		return {};
	}
	const auto clean = QDir::cleanPath(style.customPngPath);
	const auto info = QFileInfo(clean);
	if (!info.exists() || !info.isFile()) {
		return {};
	}
	return QImage(clean);
}

} // namespace Xenongram
