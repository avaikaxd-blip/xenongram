/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_styles.h"

#include "xenongram/rust_core/xenongram_rust.h"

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
#include <cmath>
#include <iterator>
#include <vector>

namespace Xenongram {
namespace {

constexpr auto kIndexFileName = "index.json";
constexpr auto kBinIndexFileName = "index.bin";
constexpr auto kMaxSavedImageSide = 1024;
constexpr auto kMaxIndexFileBytes = 8 * 1024 * 1024;

QMutex &StylesMutex() {
	static QMutex mutex;
	return mutex;
}

[[nodiscard]] bool IsSafeCustomStyleId(const QString &id) {
	const QByteArray utf8 = id.toUtf8();
	return !utf8.isEmpty()
		&& xg_style_is_safe_custom_id(
			reinterpret_cast<const uint8_t*>(utf8.constData()),
			size_t(utf8.size()));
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
	const QByteArray utf8 = candidate.toUtf8();
	if (utf8.isEmpty()
		|| !xg_style_is_safe_png_name(
			reinterpret_cast<const uint8_t*>(utf8.constData()),
			size_t(utf8.size()))) {
		return {};
	}
	return candidate;
}

[[nodiscard]] QuoteStyle StyleFromFFI(const XgQuoteStyleFFI &ffi, const QString &dir) {
	QuoteStyle s;
	if (ffi.id_ptr && ffi.id_len > 0) {
		s.id = QString::fromUtf8(reinterpret_cast<const char*>(ffi.id_ptr), int(ffi.id_len));
	}
	if (ffi.name_ptr && ffi.name_len > 0) {
		s.name = QString::fromUtf8(reinterpret_cast<const char*>(ffi.name_ptr), int(ffi.name_len));
	}
	s.isBuiltin = ffi.is_builtin;
	s.animatedTheme = ffi.animated_theme;
	s.bgColor = QColor::fromRgba(QRgb(ffi.bg_color));
	s.bgColorEnd = QColor::fromRgba(QRgb(ffi.bg_color_end));
	s.borderColor = QColor::fromRgba(QRgb(ffi.border_color));
	s.textColor = QColor::fromRgba(QRgb(ffi.text_color));
	s.nameColor = QColor::fromRgba(QRgb(ffi.name_color));
	s.glowColor = (ffi.glow_color != 0) ? QColor::fromRgba(QRgb(ffi.glow_color)) : QColor();
	s.replyAccent = QColor::fromRgba(QRgb(ffi.reply_accent));
	s.replyBg = QColor::fromRgba(QRgb(ffi.reply_bg));
	if (!s.isBuiltin && !dir.isEmpty() && ffi.png_ptr && ffi.png_len > 0) {
		const auto rawPng = QString::fromUtf8(
			reinterpret_cast<const char*>(ffi.png_ptr),
			int(ffi.png_len));
		const auto pngName = SafePngFileName(rawPng, s.id);
		if (!pngName.isEmpty()) {
			const auto fullPath = dir + pngName;
			if (IsPathInsideDir(dir, fullPath) && QFileInfo::exists(fullPath)) {
				s.customPngPath = fullPath;
			}
		}
	}
	return s;
}

[[nodiscard]] std::vector<QuoteStyle> BuiltinStyles() {
	std::vector<QuoteStyle> out;
	out.reserve(8);
	xg_styles_for_each_builtin(
		[](const XgQuoteStyleFFI *ffi, void *ud) {
			if (!ffi || !ud) {
				return;
			}
			auto *vec = static_cast<std::vector<QuoteStyle>*>(ud);
			vec->push_back(StyleFromFFI(*ffi, QString()));
		},
		&out);
	return out;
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
	const uint32_t avg = xg_sample_average_argb32(
		tiny.constBits(),
		tiny.width(),
		tiny.height(),
		int(tiny.bytesPerLine()));
	return QColor::fromRgba(QRgb(avg));
}

bool WriteCustomStylesLocked(
		const QString &dir,
		const std::vector<QuoteStyle> &styles);

[[nodiscard]] std::vector<QuoteStyle> ReadLegacyJsonStylesLocked(const QString &dir) {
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
		style.bgColor = ParseColor(obj, QStringLiteral("bgColor"), QColor(24, 24, 30));
		style.bgColorEnd = ParseColor(obj, QStringLiteral("bgColorEnd"), style.bgColor);
		style.borderColor = ParseColor(obj, QStringLiteral("borderColor"), QColor(56, 56, 66));
		style.textColor = ParseColor(obj, QStringLiteral("textColor"), QColor(245, 245, 245));
		const auto isDarkText = (style.textColor.lightness() < 128);
		style.nameColor = ParseColor(
			obj,
			QStringLiteral("nameColor"),
			isDarkText ? QColor(0x1E, 0x6F, 0xEB) : QColor(0x64, 0xB5, 0xF6));
		style.glowColor = ParseColor(obj, QStringLiteral("glowColor"), QColor());
		style.replyAccent = ParseColor(obj, QStringLiteral("replyAccent"), style.nameColor);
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

[[nodiscard]] std::vector<QuoteStyle> ReadCustomStylesLocked(const QString &dir) {
	struct ReadCtx {
		QString dir;
		std::vector<QuoteStyle> out;
	};
	ReadCtx ctx{ dir, {} };
	const QString binPath = dir + QString::fromLatin1(kBinIndexFileName);
	if (QFileInfo::exists(binPath)) {
		const QByteArray binUtf8 = binPath.toUtf8();
		xg_styles_read_custom_bin(
			binUtf8.constData(),
			[](const XgQuoteStyleFFI *ffi, void *ud) {
				if (!ffi || !ud) {
					return;
				}
				auto *c = static_cast<ReadCtx*>(ud);
				c->out.push_back(StyleFromFFI(*ffi, c->dir));
			},
			&ctx);
		return ctx.out;
	}
	// Seamless one-time migration from legacy JSON index into Rust XGY1 binary index.
	auto legacy = ReadLegacyJsonStylesLocked(dir);
	if (!legacy.empty()) {
		WriteCustomStylesLocked(dir, legacy);
	}
	return legacy;
}

bool WriteCustomStylesLocked(
		const QString &dir,
		const std::vector<QuoteStyle> &styles) {
	if (!QDir().mkpath(dir)) {
		return false;
	}
	struct Backing {
		QByteArray id;
		QByteArray name;
		QByteArray png;
	};
	std::vector<Backing> storage;
	storage.reserve(styles.size());
	std::vector<XgQuoteStyleFFI> items;
	items.reserve(styles.size());

	for (const auto &style : styles) {
		if (!IsSafeCustomStyleId(style.id)) {
			continue;
		}
		const auto pngName = style.customPngPath.isEmpty()
			? QString()
			: SafePngFileName(QFileInfo(style.customPngPath).fileName(), style.id);
		storage.push_back(Backing{
			style.id.toUtf8(),
			style.name.toUtf8(),
			pngName.toUtf8(),
		});
		const auto &b = storage.back();
		XgQuoteStyleFFI ffi{};
		ffi.id_ptr = reinterpret_cast<const uint8_t*>(b.id.constData());
		ffi.id_len = size_t(b.id.size());
		ffi.name_ptr = reinterpret_cast<const uint8_t*>(b.name.constData());
		ffi.name_len = size_t(b.name.size());
		ffi.png_ptr = b.png.isEmpty() ? nullptr : reinterpret_cast<const uint8_t*>(b.png.constData());
		ffi.png_len = size_t(b.png.size());
		ffi.is_builtin = false;
		ffi.animated_theme = style.animatedTheme;
		ffi.bg_color = uint32_t(style.bgColor.rgba());
		ffi.bg_color_end = uint32_t(style.bgColorEnd.rgba());
		ffi.border_color = uint32_t(style.borderColor.rgba());
		ffi.text_color = uint32_t(style.textColor.rgba());
		ffi.name_color = uint32_t(style.nameColor.rgba());
		ffi.glow_color = style.glowColor.isValid() ? uint32_t(style.glowColor.rgba()) : 0u;
		ffi.reply_accent = uint32_t(style.replyAccent.rgba());
		ffi.reply_bg = uint32_t(style.replyBg.rgba());
		items.push_back(ffi);
	}
	const QByteArray binUtf8 = (dir + QString::fromLatin1(kBinIndexFileName)).toUtf8();
	return xg_styles_write_custom_bin(
		binUtf8.constData(),
		items.empty() ? nullptr : items.data(),
		items.size());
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
