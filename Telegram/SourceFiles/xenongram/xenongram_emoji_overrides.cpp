/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_emoji_overrides.h"

#include "base/unixtime.h"
#include "data/stickers/data_custom_emoji.h"
#include "data/stickers/data_stickers.h"
#include "data/data_document.h"
#include "data/data_session.h"
#include "lottie/lottie_common.h"
#include "main/main_session.h"
#include "xenongram/rust_core/xenongram_rust.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QStandardPaths>

#include <atomic>

namespace Xenongram {
namespace {

QMutex &InitMutex() {
	static QMutex mutex;
	return mutex;
}

std::atomic<bool> gInitialized{false};

[[nodiscard]] QString OverridesDir() {
	auto base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
	if (base.isEmpty()) {
		base = QDir::homePath() + QStringLiteral("/.local/share/Xenongram");
	}
	return base + QStringLiteral("/xenongram/emoji_overrides");
}

void EnsureRustInitialized() {
	if (gInitialized.load(std::memory_order_acquire)) {
		return;
	}
	QMutexLocker lock(&InitMutex());
	if (gInitialized.load(std::memory_order_relaxed)) {
		return;
	}
	const QString dir = OverridesDir();
	const QByteArray dirUtf8 = dir.toUtf8();
	xg_emoji_ov_init_dir(dirUtf8.constData());

	// One-time seamless migration from legacy index.json into Rust XGE1 index.bin.
	if (xg_emoji_ov_count() == 0) {
		const QString legacyJson = dir + QStringLiteral("/index.json");
		QFile f(legacyJson);
		if (f.open(QIODevice::ReadOnly)) {
			const auto doc = QJsonDocument::fromJson(f.readAll());
			if (doc.isArray()) {
				for (const auto &v : doc.array()) {
					if (!v.isObject()) {
						continue;
					}
					const auto o = v.toObject();
					const uint64_t id = o.value(QStringLiteral("id")).toString().toULongLong();
					if (!id) {
						continue;
					}
					QFile tf(dir + QStringLiteral("/%1.tgs").arg(qulonglong(id)));
					if (!tf.open(QIODevice::ReadOnly)) {
						continue;
					}
					const QByteArray bytes = tf.readAll();
					if (bytes.isEmpty()) {
						continue;
					}
					const QByteArray labelUtf8 = o.value(QStringLiteral("label")).toString().toUtf8();
					const int64_t updatedAt = int64_t(o.value(QStringLiteral("updated_at")).toDouble(0));
					xg_emoji_ov_set(
						id,
						reinterpret_cast<const uint8_t*>(bytes.constData()),
						size_t(bytes.size()),
						reinterpret_cast<const uint8_t*>(labelUtf8.constData()),
						size_t(labelUtf8.size()),
						updatedAt,
						true);
				}
			}
		}
	}
	gInitialized.store(true, std::memory_order_release);
}

void NotifySessionEmojiChanged(Main::Session *session, DocumentId documentId) {
	if (!session || !documentId) {
		return;
	}
	session->data().customEmojiManager().reloadOverriddenEmoji(documentId);
	if (const auto doc = session->data().document(documentId)) {
		session->data().reloadViewsForOverriddenEmoji(doc);
		session->data().requestDocumentViewRepaint(doc);
	}
	session->data().stickers().notifyUpdated(Data::StickersType::Emoji);
	session->data().stickers().notifyUpdated(Data::StickersType::Stickers);
}

} // namespace

bool HasEmojiOverride(DocumentId documentId) {
	if (!documentId) {
		return false;
	}
	EnsureRustInitialized();
	return xg_emoji_ov_has(uint64_t(documentId));
}

QByteArray GetEmojiOverrideTgs(DocumentId documentId) {
	if (!documentId) {
		return {};
	}
	EnsureRustInitialized();
	XgByteBuffer buf = xg_emoji_ov_get(uint64_t(documentId));
	if (!buf.ptr || buf.len == 0) {
		xg_buffer_free(buf);
		return {};
	}
	QByteArray out(reinterpret_cast<const char*>(buf.ptr), int(buf.len));
	xg_buffer_free(buf);
	return out;
}

QByteArray ResolveEmojiLottieBytes(
		DocumentId documentId,
		const QByteArray &originalData,
		const QString &filepath) {
	if (const QByteArray ov = GetEmojiOverrideTgs(documentId); !ov.isEmpty()) {
		if (const QByteArray decoded = Lottie::ReadContent(ov, QString()); !decoded.isEmpty()) {
			return decoded;
		}
		return ov;
	}
	return Lottie::ReadContent(originalData, filepath);
}

bool SetEmojiOverrideTgs(
		Main::Session *session,
		DocumentId documentId,
		const QByteArray &tgsBytes,
		const QString &label) {
	if (!documentId || tgsBytes.isEmpty()) {
		return false;
	}
	EnsureRustInitialized();
	const QByteArray labelUtf8 = label.toUtf8();
	const bool ok = xg_emoji_ov_set(
		uint64_t(documentId),
		reinterpret_cast<const uint8_t*>(tgsBytes.constData()),
		size_t(tgsBytes.size()),
		reinterpret_cast<const uint8_t*>(labelUtf8.constData()),
		size_t(labelUtf8.size()),
		int64_t(base::unixtime::now()),
		true);
	if (ok) {
		NotifySessionEmojiChanged(session, documentId);
	}
	return ok;
}

bool ClearEmojiOverride(
		Main::Session *session,
		DocumentId documentId) {
	if (!documentId) {
		return false;
	}
	EnsureRustInitialized();
	const bool removed = xg_emoji_ov_remove(uint64_t(documentId));
	if (removed) {
		NotifySessionEmojiChanged(session, documentId);
	}
	return removed;
}

std::vector<EmojiOverrideRecord> ListEmojiOverrides() {
	EnsureRustInitialized();
	std::vector<EmojiOverrideRecord> out;
	out.reserve(size_t(std::max(0, int(xg_emoji_ov_count()))));
	xg_emoji_ov_for_each(
		[](uint64_t id, const uint8_t *labelPtr, size_t labelLen, int64_t updatedAt, int32_t byteSize, void *ud) {
			auto *vec = static_cast<std::vector<EmojiOverrideRecord>*>(ud);
			EmojiOverrideRecord rec;
			rec.documentId = DocumentId(id);
			if (labelPtr && labelLen > 0) {
				rec.label = QString::fromUtf8(reinterpret_cast<const char*>(labelPtr), int(labelLen));
			}
			rec.updatedAt = qint64(updatedAt);
			rec.byteSize = int(byteSize);
			vec->push_back(std::move(rec));
		},
		&out);
	return out;
}

} // namespace Xenongram
