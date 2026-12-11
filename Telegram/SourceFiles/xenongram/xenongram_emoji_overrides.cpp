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

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>

#include <atomic>
#include <map>

namespace Xenongram {
namespace {

struct StoredOverride {
	EmojiOverrideRecord meta;
	QByteArray tgsBytes;
};

QMutex &OverrideMutex() {
	static QMutex mutex;
	return mutex;
}

std::atomic<uint64_t> gOverrideBloom{0};
std::atomic<bool> gLoadedAtomic{false};
bool gLoadedFromDisk = false;

[[nodiscard]] constexpr uint64_t BloomMask(uint64_t id) noexcept {
	const uint64_t h1 = (id * 11400714819323198485ULL) >> 58;
	const uint64_t h2 = ((id ^ (id >> 17)) * 14029467366897019727ULL) >> 58;
	return (uint64_t(1) << h1) | (uint64_t(1) << h2);
}

[[nodiscard]] QString OverridesDir() {
	auto base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
	if (base.isEmpty()) {
		base = QDir::homePath() + QStringLiteral("/.local/share/Xenongram");
	}
	return base + QStringLiteral("/xenongram/emoji_overrides");
}

[[nodiscard]] QString IndexPath() {
	return OverridesDir() + QStringLiteral("/index.json");
}

[[nodiscard]] QString TgsFilePath(DocumentId id) {
	return OverridesDir() + QStringLiteral("/%1.tgs").arg(qulonglong(id));
}

std::map<DocumentId, StoredOverride> &OverrideMap() {
	static std::map<DocumentId, StoredOverride> map;
	return map;
}

void RebuildBloomLocked() {
	uint64_t bloom = 0;
	for (const auto &[id, rec] : OverrideMap()) {
		(void)rec;
		bloom |= BloomMask(uint64_t(id));
	}
	gOverrideBloom.store(bloom, std::memory_order_release);
}

void EnsureLoadedLocked() {
	if (gLoadedFromDisk) {
		return;
	}
	gLoadedFromDisk = true;
	QFile f(IndexPath());
	if (!f.open(QIODevice::ReadOnly)) {
		gLoadedAtomic.store(true, std::memory_order_release);
		return;
	}
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isArray()) {
		gLoadedAtomic.store(true, std::memory_order_release);
		return;
	}
	auto &map = OverrideMap();
	for (const auto &v : doc.array()) {
		if (!v.isObject()) {
			continue;
		}
		const auto o = v.toObject();
		const auto id = DocumentId(o.value(QStringLiteral("id")).toString().toULongLong());
		if (!id) {
			continue;
		}
		QFile tf(TgsFilePath(id));
		if (!tf.open(QIODevice::ReadOnly)) {
			continue;
		}
		const QByteArray bytes = tf.readAll();
		if (bytes.isEmpty()) {
			continue;
		}
		StoredOverride st;
		st.meta.documentId = id;
		st.meta.label = o.value(QStringLiteral("label")).toString();
		st.meta.updatedAt = qint64(o.value(QStringLiteral("updated_at")).toDouble(0));
		st.meta.byteSize = bytes.size();
		st.tgsBytes = bytes;
		map.emplace(id, std::move(st));
	}
	RebuildBloomLocked();
	gLoadedAtomic.store(true, std::memory_order_release);
}

void SaveIndexLocked() {
	QDir().mkpath(OverridesDir());
	QJsonArray arr;
	for (const auto &[id, st] : OverrideMap()) {
		QJsonObject o;
		o.insert(QStringLiteral("id"), QString::number(qulonglong(id)));
		o.insert(QStringLiteral("label"), st.meta.label);
		o.insert(QStringLiteral("updated_at"), double(st.meta.updatedAt));
		o.insert(QStringLiteral("byte_size"), st.meta.byteSize);
		arr.append(o);
	}
	QSaveFile sf(IndexPath());
	if (sf.open(QIODevice::WriteOnly)) {
		sf.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
		sf.commit();
	}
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
	if (!gLoadedAtomic.load(std::memory_order_acquire)) {
		QMutexLocker lock(&OverrideMutex());
		EnsureLoadedLocked();
	}
	const uint64_t bloom = gOverrideBloom.load(std::memory_order_acquire);
	if (bloom == 0) {
		return false;
	}
	const uint64_t mask = BloomMask(uint64_t(documentId));
	if ((bloom & mask) != mask) {
		return false;
	}
	QMutexLocker lock(&OverrideMutex());
	return OverrideMap().contains(documentId);
}

QByteArray GetEmojiOverrideTgs(DocumentId documentId) {
	if (!HasEmojiOverride(documentId)) {
		return {};
	}
	QMutexLocker lock(&OverrideMutex());
	const auto it = OverrideMap().find(documentId);
	return (it != OverrideMap().end()) ? it->second.tgsBytes : QByteArray();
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
	{
		QMutexLocker lock(&OverrideMutex());
		EnsureLoadedLocked();
		QDir().mkpath(OverridesDir());
		QSaveFile tf(TgsFilePath(documentId));
		if (!tf.open(QIODevice::WriteOnly)) {
			return false;
		}
		tf.write(tgsBytes);
		if (!tf.commit()) {
			return false;
		}
		StoredOverride st;
		st.meta.documentId = documentId;
		st.meta.label = label;
		st.meta.updatedAt = qint64(base::unixtime::now());
		st.meta.byteSize = tgsBytes.size();
		st.tgsBytes = tgsBytes;
		OverrideMap()[documentId] = std::move(st);
		SaveIndexLocked();
		RebuildBloomLocked();
	}
	NotifySessionEmojiChanged(session, documentId);
	return true;
}

bool ClearEmojiOverride(
		Main::Session *session,
		DocumentId documentId) {
	if (!documentId) {
		return false;
	}
	bool removed = false;
	{
		QMutexLocker lock(&OverrideMutex());
		EnsureLoadedLocked();
		if (OverrideMap().erase(documentId) > 0) {
			removed = true;
			QFile::remove(TgsFilePath(documentId));
			SaveIndexLocked();
			RebuildBloomLocked();
		}
	}
	if (removed) {
		NotifySessionEmojiChanged(session, documentId);
	}
	return removed;
}

std::vector<EmojiOverrideRecord> ListEmojiOverrides() {
	QMutexLocker lock(&OverrideMutex());
	EnsureLoadedLocked();
	std::vector<EmojiOverrideRecord> out;
	out.reserve(OverrideMap().size());
	for (const auto &[id, st] : OverrideMap()) {
		(void)id;
		out.push_back(st.meta);
	}
	return out;
}

} // namespace Xenongram
