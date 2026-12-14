/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_deleted_store.h"

#include "base/flat_map.h"
#include "base/flat_set.h"
#include "base/unixtime.h"
#include "core/application.h"
#include "data/data_changes.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/history_item_helpers.h"
#include "main/main_session.h"
#include "mainwindow.h"
#include "ui/layers/box_content.h"
#include "ui/painter.h"
#include "ui/style/style_core_scale.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "window/notifications_manager.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "xenongram/rust_core/xenongram_rust.h"
#include "xenongram/xenongram_box_chrome.h"
#include "xenongram/xenongram_theme.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtGui/QLinearGradient>
#include <QtGui/QPaintEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <vector>

namespace Xenongram {
namespace {

constexpr auto kDefaultDeletedTransparencyPct = 75;

struct AntiDeletePrefs {
	bool loaded = false;
	bool enabled = true;
	bool selfEnabled = false;
	int transparencyPct = kDefaultDeletedTransparencyPct;
};

struct DeletedSnapshot {
	quint64 ownerUserId = 0;
	quint64 peerId = 0;
	qint64 sourceMsgId = 0;
	quint64 fromId = 0;
	QString authorName;
	bool outgoing = false;
	qint64 date = 0;
	qint64 editedDate = 0;
	QString text;
	qint64 replyToMsgId = 0;
	QString replyAuthor;
	QString replyText;
};

struct SessionDeletedState {
	base::flat_map<PeerId, base::flat_set<MsgId>> livePreservedByPeer;
	base::flat_map<FullMsgId, MsgId> materializedLocalIds;
	base::flat_set<FullMsgId> permanentlyErased;
};

[[nodiscard]] QString StorageDir() {
	auto base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
	if (base.isEmpty()) {
		base = QDir::homePath() + QStringLiteral("/.local/share/Xenongram");
	}
	return base + QStringLiteral("/xenongram");
}

[[nodiscard]] QString PrefsPath() {
	return StorageDir() + QStringLiteral("/antidelete_prefs.json");
}

[[nodiscard]] QString LegacyArchiveJsonPath() {
	return StorageDir() + QStringLiteral("/antidelete_archive.json");
}

[[nodiscard]] QString ArchiveBinPath() {
	return StorageDir() + QStringLiteral("/antidelete_archive.bin");
}

AntiDeletePrefs &Prefs() {
	static AntiDeletePrefs prefs;
	if (!prefs.loaded) {
		prefs.loaded = true;
		QFile f(PrefsPath());
		if (f.open(QIODevice::ReadOnly)) {
			const auto doc = QJsonDocument::fromJson(f.readAll());
			if (doc.isObject()) {
				const auto obj = doc.object();
				prefs.enabled = obj.value(QStringLiteral("enabled")).toBool(true);
				prefs.selfEnabled = obj.value(QStringLiteral("self_enabled")).toBool(false);
				prefs.transparencyPct = std::clamp(
					obj.value(QStringLiteral("transparency_pct")).toInt(kDefaultDeletedTransparencyPct),
					15,
					90);
			}
		}
	}
	return prefs;
}

void SavePrefs() {
	const auto &p = Prefs();
	QDir().mkpath(StorageDir());
	QJsonObject obj;
	obj.insert(QStringLiteral("enabled"), p.enabled);
	obj.insert(QStringLiteral("self_enabled"), p.selfEnabled);
	obj.insert(QStringLiteral("transparency_pct"), p.transparencyPct);
	QSaveFile sf(PrefsPath());
	if (sf.open(QIODevice::WriteOnly)) {
		sf.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
		sf.commit();
	}
}

void UpsertIntoRustStore(const DeletedSnapshot &snap) {
	const QByteArray authorUtf8 = snap.authorName.toUtf8();
	const QByteArray textUtf8 = snap.text.toUtf8();
	const QByteArray replyAuthorUtf8 = snap.replyAuthor.toUtf8();
	const QByteArray replyTextUtf8 = snap.replyText.toUtf8();
	XgDeletedSnapshotFFI ffi{};
	ffi.owner_user_id = snap.ownerUserId;
	ffi.peer_id = snap.peerId;
	ffi.source_msg_id = snap.sourceMsgId;
	ffi.from_id = snap.fromId;
	ffi.outgoing = snap.outgoing;
	ffi.date = snap.date;
	ffi.edited_date = snap.editedDate;
	ffi.reply_to_msg_id = snap.replyToMsgId;
	ffi.author_ptr = reinterpret_cast<const uint8_t*>(authorUtf8.constData());
	ffi.author_len = size_t(authorUtf8.size());
	ffi.text_ptr = reinterpret_cast<const uint8_t*>(textUtf8.constData());
	ffi.text_len = size_t(textUtf8.size());
	ffi.reply_author_ptr = reinterpret_cast<const uint8_t*>(replyAuthorUtf8.constData());
	ffi.reply_author_len = size_t(replyAuthorUtf8.size());
	ffi.reply_text_ptr = reinterpret_cast<const uint8_t*>(replyTextUtf8.constData());
	ffi.reply_text_len = size_t(replyTextUtf8.size());
	xg_deleted_archive_upsert(&ffi);
}

void EnsureArchiveLoaded() {
	static bool gLoaded = false;
	if (gLoaded) {
		return;
	}
	gLoaded = true;
	const QByteArray binPath = ArchiveBinPath().toUtf8();
	xg_deleted_archive_load(binPath.constData());
	if (xg_deleted_archive_count() == 0) {
		// One-time seamless migration from legacy JSON archive to Rust XGD1 binary archive.
		QFile f(LegacyArchiveJsonPath());
		if (f.open(QIODevice::ReadOnly)) {
			const auto doc = QJsonDocument::fromJson(f.readAll());
			if (doc.isArray()) {
				bool migrated = false;
				for (const auto &v : doc.array()) {
					if (!v.isObject()) {
						continue;
					}
					const auto o = v.toObject();
					DeletedSnapshot s;
					s.ownerUserId = o.value(QStringLiteral("owner")).toString().toULongLong();
					s.peerId = o.value(QStringLiteral("peer")).toString().toULongLong();
					s.sourceMsgId = qint64(o.value(QStringLiteral("msg")).toDouble(0));
					s.fromId = o.value(QStringLiteral("from")).toString().toULongLong();
					s.authorName = o.value(QStringLiteral("author")).toString();
					s.outgoing = o.value(QStringLiteral("out")).toBool(false);
					s.date = qint64(o.value(QStringLiteral("date")).toDouble(0));
					s.editedDate = qint64(o.value(QStringLiteral("edited")).toDouble(0));
					s.text = o.value(QStringLiteral("text")).toString();
					s.replyToMsgId = qint64(o.value(QStringLiteral("reply_id")).toDouble(0));
					s.replyAuthor = o.value(QStringLiteral("reply_author")).toString();
					s.replyText = o.value(QStringLiteral("reply_text")).toString();
					if (s.peerId != 0 && s.sourceMsgId != 0) {
						UpsertIntoRustStore(s);
						migrated = true;
					}
				}
				if (migrated) {
					QDir().mkpath(StorageDir());
					xg_deleted_archive_save(binPath.constData(), true);
				}
			}
		}
	}
}

void SaveArchive(bool force = false) {
	EnsureArchiveLoaded();
	QDir().mkpath(StorageDir());
	const QByteArray binPath = ArchiveBinPath().toUtf8();
	xg_deleted_archive_save(binPath.constData(), force);
}

void ScheduleArchiveSave() {
	static bool gScheduled = false;
	if (gScheduled) {
		return;
	}
	gScheduled = true;
	QTimer::singleShot(900, [] {
		gScheduled = false;
		SaveArchive(false);
	});
}

void UpsertSnapshot(const DeletedSnapshot &snap) {
	if (snap.peerId == 0 || snap.sourceMsgId == 0) {
		return;
	}
	EnsureArchiveLoaded();
	UpsertIntoRustStore(snap);
	ScheduleArchiveSave();
}

void RemoveSnapshot(quint64 ownerUserId, quint64 peerId, qint64 sourceMsgId) {
	EnsureArchiveLoaded();
	if (xg_deleted_archive_remove(ownerUserId, peerId, sourceMsgId)) {
		SaveArchive(true);
	}
}

void RemoveSnapshotsForPeer(quint64 ownerUserId, quint64 peerId) {
	EnsureArchiveLoaded();
	if (xg_deleted_archive_remove_peer(ownerUserId, peerId)) {
		SaveArchive(true);
	}
}

base::flat_map<Main::Session*, std::unique_ptr<SessionDeletedState>> &SessionStates() {
	static base::flat_map<Main::Session*, std::unique_ptr<SessionDeletedState>> map;
	return map;
}

[[nodiscard]] SessionDeletedState &StateFor(not_null<Main::Session*> session) {
	auto &map = SessionStates();
	if (const auto it = map.find(session.get()); it != map.end()) {
		return *it->second;
	}
	auto created = std::make_unique<SessionDeletedState>();
	auto *raw = created.get();
	map.emplace(session.get(), std::move(created));
	session->lifetime().add([ptr = session.get()] {
		SessionStates().erase(ptr);
	});
	return *raw;
}

[[nodiscard]] QString DescribeItemFallbackText(not_null<const HistoryItem*> item) {
	const auto plain = item->originalText().text.trimmed();
	if (!plain.isEmpty()) {
		return plain;
	}
	if (item->media()) {
		return QStringLiteral("[Удалённое медиасообщение]");
	}
	return QStringLiteral("[Удалённое сообщение]");
}

void RepaintAllLiveDeletedItems() {
	for (const auto &[session, state] : SessionStates()) {
		if (!session) {
			continue;
		}
		for (const auto &[peerId, msgIds] : state->livePreservedByPeer) {
			for (const auto msgId : msgIds) {
				if (const auto item = session->data().message(peerId, msgId)) {
					item->history()->owner().notifyItemDataChange(item);
					item->history()->owner().requestItemResize(item);
					item->history()->owner().requestItemRepaint(item);
				}
			}
		}
	}
}

} // namespace

bool AntiDeleteEnabled() {
	return Prefs().enabled;
}

void SetAntiDeleteEnabled(bool enabled) {
	auto &p = Prefs();
	if (p.enabled == enabled) {
		return;
	}
	p.enabled = enabled;
	SavePrefs();
}

bool AntiDeleteSelfEnabled() {
	return Prefs().selfEnabled;
}

void SetAntiDeleteSelfEnabled(bool enabled) {
	auto &p = Prefs();
	if (p.selfEnabled == enabled) {
		return;
	}
	p.selfEnabled = enabled;
	SavePrefs();
}

int DeletedTransparencyPercent() {
	return Prefs().transparencyPct;
}

void SetDeletedTransparencyPercent(int percent) {
	const int clamped = std::clamp(percent, 15, 90);
	auto &p = Prefs();
	if (p.transparencyPct == clamped) {
		return;
	}
	p.transparencyPct = clamped;
	SavePrefs();
	RepaintAllLiveDeletedItems();
}

qreal DeletedOpacityForPercent(int transparencyPercent) {
	const int clamped = std::clamp(transparencyPercent, 15, 90);
	return std::clamp((100 - clamped) / 100.0, 0.10, 0.85);
}

qreal DeletedRenderOpacityForItem(not_null<const HistoryItem*> item) {
	if (!item->isXenongramDeleted()) {
		return 1.0;
	}
	return DeletedOpacityForPercent(DeletedTransparencyPercent());
}

bool ShouldPreserveDeletedItem(not_null<const HistoryItem*> item) {
	if (item->isXenongramDeleted()) {
		return true;
	}
	if (!AntiDeleteEnabled()) {
		return false;
	}
	if (!item->isRegular()
		|| item->isService()
		|| item->isEphemeral()
		|| item->isSponsored()
		|| item->isSending()
		|| item->hasFailed()) {
		return false;
	}
	return true;
}

bool MarkItemDeletedByServer(not_null<HistoryItem*> item, bool force) {
	if (item->isXenongramDeleted()) {
		return true;
	}
	if (!force && !ShouldPreserveDeletedItem(item)) {
		return false;
	}
	const auto history = item->history();
	auto &session = history->session();
	auto &state = StateFor(&session);
	if (state.permanentlyErased.contains(item->fullId())) {
		return false;
	}

	if (const auto thread = item->maybeNotificationThread()) {
		thread->removeNotification(item);
	}
	if ((!item->out() || item->isPost())
		&& item->unread(history)
		&& history->unreadCount() > 0) {
		history->setUnreadCount(history->unreadCount() - 1);
	}
	if (CanHoldItemNotification(item)) {
		Core::App().notifications().clearFromItem(item);
	}

	item->setXenongramDeleted(true);
	if (item->isPinned()) {
		item->setIsPinned(false);
	}
	state.livePreservedByPeer[history->peer->id].emplace(item->id);

	// Persist compact snapshot so text deleted messages survive app restarts.
	DeletedSnapshot snap;
	snap.ownerUserId = session.userId().bare;
	snap.peerId = history->peer->id.value;
	snap.sourceMsgId = item->id.bare;
	snap.fromId = item->from() ? item->from()->id.value : 0;
	snap.authorName = item->from() ? item->from()->name() : QString();
	snap.outgoing = item->out();
	snap.date = qint64(item->date());
	if (const auto edited = item->Get<HistoryMessageEdited>()) {
		snap.editedDate = qint64(edited->date);
	}
	snap.text = DescribeItemFallbackText(item);
	if (const auto reply = item->Get<HistoryMessageReply>()) {
		const auto &fields = reply->fields();
		snap.replyToMsgId = fields.messageId.bare;
		snap.replyAuthor = fields.externalSenderName;
		snap.replyText = fields.quote.text;
	}
	UpsertSnapshot(snap);

	history->owner().notifyItemDataChange(item);
	history->owner().requestItemTextRefresh(item);
	history->owner().requestItemResize(item);
	history->owner().requestItemRepaint(item);
	history->owner().notifyHistoryChangeDelayed(history);
	history->owner().sendHistoryChangeNotifications();
	return true;
}

void PermanentlyEraseDeletedItem(not_null<HistoryItem*> item) {
	const auto history = item->history();
	auto &session = history->session();
	auto &state = StateFor(&session);
	const auto fullId = item->fullId();

	state.permanentlyErased.emplace(fullId);
	if (const auto it = state.livePreservedByPeer.find(history->peer->id);
			it != state.livePreservedByPeer.end()) {
		it->second.remove(item->id);
	}

	// If this is a materialized local copy from disk snapshot, locate source ID too.
	qint64 snapshotId = IsServerMsgId(item->id) ? item->id.bare : 0;
	for (auto it = state.materializedLocalIds.begin(); it != state.materializedLocalIds.end();) {
		if (it->first.peer == history->peer->id && it->second == item->id) {
			snapshotId = it->first.msg.bare;
			state.permanentlyErased.emplace(it->first);
			it = state.materializedLocalIds.erase(it);
		} else {
			++it;
		}
	}
	if (snapshotId != 0) {
		RemoveSnapshot(session.userId().bare, history->peer->id.value, snapshotId);
	}

	item->setXenongramDeleted(false);
	const auto wasLast = (history->lastMessage() == item);
	const auto wasInChats = (history->chatListMessage() == item);
	history->owner().notifyItemsAboutToBeDestroyed({ item });
	item->destroy();
	if (wasLast || wasInChats) {
		history->requestChatListMessage();
	}
	history->owner().sendHistoryChangeNotifications();
}

void EnsureDeletedMessagesLoaded(
		not_null<History*> history,
		TimeId firstDate,
		TimeId lastDate,
		const std::function<void(not_null<HistoryItem*>)> &insertToBlocks) {
	if (!insertToBlocks) {
		return;
	}
	auto &session = history->session();
	auto &state = StateFor(&session);
	const auto goodDate = [&](TimeId date) {
		return (date >= firstDate && date < lastDate);
	};

	// 1. Re-insert preserved in-memory HistoryItems after History::clear(Unload).
	if (const auto it = state.livePreservedByPeer.find(history->peer->id);
			it != state.livePreservedByPeer.end()) {
		const auto idsCopy = it->second;
		for (const auto msgId : idsCopy) {
			if (const auto item = history->owner().message(history->peer->id, msgId)) {
				if (!item->mainView() && item->isXenongramDeleted() && goodDate(item->date())) {
					insertToBlocks(item);
				}
			}
		}
	}

	// 2. Restore text snapshots saved from earlier app runs if enabled and not loaded from server.
	if (!AntiDeleteEnabled()) {
		return;
	}
	const quint64 ownerId = session.userId().bare;
	const quint64 peerId = history->peer->id.value;
	EnsureArchiveLoaded();
	std::vector<DeletedSnapshot> archive;
	xg_deleted_archive_for_each(
		ownerId,
		peerId,
		[](const XgDeletedSnapshotFFI *ffi, void *ud) {
			if (!ffi || !ud) {
				return;
			}
			auto *out = static_cast<std::vector<DeletedSnapshot>*>(ud);
			DeletedSnapshot s;
			s.ownerUserId = ffi->owner_user_id;
			s.peerId = ffi->peer_id;
			s.sourceMsgId = ffi->source_msg_id;
			s.fromId = ffi->from_id;
			s.outgoing = ffi->outgoing;
			s.date = ffi->date;
			s.editedDate = ffi->edited_date;
			s.replyToMsgId = ffi->reply_to_msg_id;
			if (ffi->author_ptr && ffi->author_len > 0) {
				s.authorName = QString::fromUtf8(
					reinterpret_cast<const char*>(ffi->author_ptr),
					int(ffi->author_len));
			}
			if (ffi->text_ptr && ffi->text_len > 0) {
				s.text = QString::fromUtf8(
					reinterpret_cast<const char*>(ffi->text_ptr),
					int(ffi->text_len));
			}
			if (ffi->reply_author_ptr && ffi->reply_author_len > 0) {
				s.replyAuthor = QString::fromUtf8(
					reinterpret_cast<const char*>(ffi->reply_author_ptr),
					int(ffi->reply_author_len));
			}
			if (ffi->reply_text_ptr && ffi->reply_text_len > 0) {
				s.replyText = QString::fromUtf8(
					reinterpret_cast<const char*>(ffi->reply_text_ptr),
					int(ffi->reply_text_len));
			}
			out->push_back(std::move(s));
		},
		&archive);
	for (const auto &snap : archive) {
		if (snap.ownerUserId != ownerId || snap.peerId != peerId) {
			continue;
		}
		const FullMsgId sourceId(history->peer->id, MsgId(snap.sourceMsgId));
		if (state.permanentlyErased.contains(sourceId)) {
			continue;
		}
		if (history->owner().message(sourceId) != nullptr) {
			continue;
		}
		if (const auto liveLocal = state.materializedLocalIds.find(sourceId);
				liveLocal != state.materializedLocalIds.end()) {
			if (const auto item = history->owner().message(history->peer->id, liveLocal->second)) {
				if (!item->mainView() && goodDate(item->date())) {
					insertToBlocks(item);
				}
				continue;
			}
		}
		const auto itemDate = TimeId(snap.date);
		if (!goodDate(itemDate)) {
			continue;
		}

		PeerId fromId = snap.outgoing ? session.userPeerId() : PeerId(snap.fromId);
		if (!fromId || !session.data().peerLoaded(fromId)) {
			fromId = snap.outgoing ? session.userPeerId() : history->peer->id;
		}
		const auto localId = session.data().nextLocalMessageId();
		HistoryItemCommonFields fields;
		fields.id = localId;
		fields.flags = MessageFlag::Local
			| MessageFlag::HistoryEntry
			| MessageFlag::HasFromId
			| (snap.outgoing ? MessageFlag::Outgoing : MessageFlags())
			| ((snap.replyToMsgId != 0) ? MessageFlag::HasReplyInfo : MessageFlags());
		fields.from = fromId;
		fields.date = itemDate;
		if (snap.replyToMsgId != 0) {
			fields.replyTo.messageId = FullMsgId(history->peer->id, MsgId(snap.replyToMsgId));
		}
		const auto created = history->makeMessage(
			std::move(fields),
			TextWithEntities{ .text = snap.text },
			MTP_messageMediaEmpty());
		created->setXenongramDeleted(true);
		if (snap.editedDate != 0 || !snap.replyAuthor.isEmpty() || !snap.replyText.isEmpty()) {
			created->applyXenongramFakeExtras(
				TimeId(snap.editedDate),
				snap.replyAuthor,
				snap.replyText);
		}
		state.materializedLocalIds[sourceId] = localId;
		state.livePreservedByPeer[history->peer->id].emplace(localId);
		insertToBlocks(created);
	}
}

void ForgetDeletedItem(not_null<const HistoryItem*> item) {
	if (!item->isXenongramDeleted()) {
		return;
	}
	const auto history = item->history();
	const auto session = &history->session();
	auto &map = SessionStates();
	const auto sIt = map.find(session);
	if (sIt == map.end()) {
		return;
	}
	auto &state = *sIt->second;
	if (const auto it = state.livePreservedByPeer.find(history->peer->id);
			it != state.livePreservedByPeer.end()) {
		it->second.remove(item->id);
	}
}

void EraseDeletedForHistory(not_null<History*> history) {
	auto &session = history->session();
	if (const auto sIt = SessionStates().find(&session); sIt != SessionStates().end()) {
		auto &state = *sIt->second;
		state.livePreservedByPeer.remove(history->peer->id);
		for (auto it = state.materializedLocalIds.begin(); it != state.materializedLocalIds.end();) {
			if (it->first.peer == history->peer->id) {
				it = state.materializedLocalIds.erase(it);
			} else {
				++it;
			}
		}
	}
	RemoveSnapshotsForPeer(session.userId().bare, history->peer->id.value);
}

void UnregisterDeletedSession(not_null<Main::Session*> session) {
	SessionStates().erase(session.get());
}

int PreservedDeletedCount() {
	EnsureArchiveLoaded();
	return int(xg_deleted_archive_count());
}

void ClearAllPreservedDeleted() {
	for (const auto &[session, state] : SessionStates()) {
		if (!session) {
			continue;
		}
		std::vector<not_null<HistoryItem*>> toDestroy;
		for (const auto &[peerId, ids] : state->livePreservedByPeer) {
			for (const auto msgId : ids) {
				if (const auto item = session->data().message(peerId, msgId)) {
					item->setXenongramDeleted(false);
					toDestroy.push_back(item);
				}
			}
		}
		state->livePreservedByPeer.clear();
		state->materializedLocalIds.clear();
		if (!toDestroy.empty()) {
			session->data().destroyMessagesWithCacheCleanup(toDestroy);
		}
	}
	EnsureArchiveLoaded();
	xg_deleted_archive_clear();
	SaveArchive(true);
}

void PaintDeletedTrashIcon(
		QPainter &p,
		const QRectF &rect,
		const QColor &tint) {
	if (rect.width() < 4. || rect.height() < 4.) {
		return;
	}
	p.save();
	p.setRenderHint(QPainter::Antialiasing, true);

	QColor col = tint.isValid() ? tint : QColor(240, 108, 124);
	// Mix subtly with soft crimson whenever tint is neutral/slate so it stays legible on both dark & light themes.
	const int maxCh = std::max({ col.red(), col.green(), col.blue() });
	const int minCh = std::min({ col.red(), col.green(), col.blue() });
	if (maxCh - minCh <= 42) {
		col = QColor(
			std::clamp(int(std::lround(col.red() * 0.58 + 238 * 0.42)), 0, 255),
			std::clamp(int(std::lround(col.green() * 0.58 + 86 * 0.42)), 0, 255),
			std::clamp(int(std::lround(col.blue() * 0.58 + 106 * 0.42)), 0, 255),
			std::max(200, col.alpha()));
	}

	const qreal side = std::min(rect.width(), rect.height());
	const qreal ox = rect.x() + (rect.width() - side) * 0.5;
	const qreal oy = rect.y() + (rect.height() - side) * 0.5;
	const qreal u = side / 12.0;

	QPen pen(col, std::max(1.25, 1.32 * u), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
	p.setPen(pen);
	p.setBrush(Qt::NoBrush);

	// Top handle + lid bar (expanded silhouette for high legibility)
	p.drawLine(QPointF(ox + 4.1 * u, oy + 1.5 * u), QPointF(ox + 7.9 * u, oy + 1.5 * u));
	p.drawLine(QPointF(ox + 1.8 * u, oy + 3.0 * u), QPointF(ox + 10.2 * u, oy + 3.0 * u));

	// Tapered bin body
	QPainterPath bin;
	bin.moveTo(ox + 2.7 * u, oy + 3.2 * u);
	bin.lineTo(ox + 3.4 * u, oy + 10.1 * u);
	bin.quadTo(ox + 3.5 * u, oy + 11.0 * u, ox + 4.5 * u, oy + 11.0 * u);
	bin.lineTo(ox + 7.5 * u, oy + 11.0 * u);
	bin.quadTo(ox + 8.5 * u, oy + 11.0 * u, ox + 8.6 * u, oy + 10.1 * u);
	bin.lineTo(ox + 9.3 * u, oy + 3.2 * u);
	p.drawPath(bin);

	// Vertical inner ribs
	p.drawLine(QPointF(ox + 4.9 * u, oy + 5.0 * u), QPointF(ox + 5.1 * u, oy + 9.2 * u));
	p.drawLine(QPointF(ox + 7.1 * u, oy + 5.0 * u), QPointF(ox + 6.9 * u, oy + 9.2 * u));

	p.restore();
}

namespace {

thread_local int CompositeDepth = 0;
thread_local QImage CompositeScratch;

} // namespace

void TrimDeletedCompositeScratch() {
	CompositeScratch = QImage();
}

void PaintDeletedComposite(
		Painter &p,
		const QRect &localBounds,
		qreal opacity,
		Fn<void(Painter&, const QRect&)> drawContent) {
	if (!drawContent) {
		return;
	}
	const qreal safeOpacity = std::clamp(opacity, 0.08, 1.0);
	if (safeOpacity >= 0.999 || localBounds.isEmpty()) {
		drawContent(p, localBounds);
		return;
	}

	const qreal dpr = p.device()
		? std::max(1.0, p.device()->devicePixelRatioF())
		: qreal(style::DevicePixelRatio());
	const int reqW = std::clamp(int(std::ceil(localBounds.width() * dpr)), 1, 4096);
	const int maxBandLogicalH = std::max(64, int(std::floor(4096.0 / dpr)));

	for (int bandOffset = 0; bandOffset < localBounds.height(); bandOffset += maxBandLogicalH) {
		const int bandH = std::min(maxBandLogicalH, localBounds.height() - bandOffset);
		const QRect bandBounds(
			localBounds.x(),
			localBounds.y() + bandOffset,
			localBounds.width(),
			bandH);
		const int reqH = std::clamp(int(std::ceil(bandH * dpr)), 1, 4096);

		QImage localScratch;
		QImage *buf = nullptr;
		if (CompositeDepth == 0) {
			if (CompositeScratch.isNull()
				|| CompositeScratch.format() != QImage::Format_ARGB32_Premultiplied
				|| CompositeScratch.width() < reqW
				|| CompositeScratch.height() < reqH
				|| (CompositeScratch.width() * CompositeScratch.height() > reqW * reqH * 4 && CompositeScratch.width() > 1024)) {
				CompositeScratch = QImage(reqW, reqH, QImage::Format_ARGB32_Premultiplied);
			}
			buf = &CompositeScratch;
		} else {
			localScratch = QImage(reqW, reqH, QImage::Format_ARGB32_Premultiplied);
			buf = &localScratch;
		}

		buf->setDevicePixelRatio(dpr);
		{
			QPainter clearPainter(buf);
			clearPainter.setCompositionMode(QPainter::CompositionMode_Source);
			clearPainter.fillRect(
				QRectF(0.0, 0.0, qreal(bandBounds.width()) + 2.0, qreal(bandBounds.height()) + 2.0),
				Qt::transparent);
		}

		++CompositeDepth;
		{
			Painter gp(buf);
			gp.setRenderHints(p.renderHints());
			gp.setFont(p.font());
			gp.setPen(p.pen());
			gp.setBrush(p.brush());
			gp.setInactive(p.inactive());
			gp.setTextPalette(p.textPalette());
			if (auto *spoiler = p.textSpoilerMess()) {
				gp.setTextSpoilerMess(spoiler);
			}
			gp.setClipRect(QRect(0, 0, bandBounds.width(), bandBounds.height()));
			gp.translate(-bandBounds.topLeft());
			drawContent(gp, localBounds);
		}
		--CompositeDepth;

		p.save();
		p.setOpacity(p.opacity() * safeOpacity);
		p.drawImage(
			QRectF(bandBounds),
			*buf,
			QRectF(0.0, 0.0, qreal(reqW), qreal(reqH)));
		p.restore();
	}
}

namespace {

class AntiDeletePreviewWidget final : public QWidget {
public:
	explicit AntiDeletePreviewWidget(QWidget *parent = nullptr)
	: QWidget(parent)
	, _transparencyPct(DeletedTransparencyPercent()) {
		setFixedHeight(148);
		setMinimumWidth(280);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	}

	void setTransparencyPercent(int pct) {
		const int clamped = std::clamp(pct, 15, 90);
		if (_transparencyPct == clamped) {
			return;
		}
		_transparencyPct = clamped;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const bool isDark = Xenongram::Theme::IsDarkPalette();
		const auto pal = Xenongram::Theme::CurrentAccentPalette();
		const QRectF frameRect = rect().adjusted(1, 1, -1, -1);

		QLinearGradient bg(frameRect.topLeft(), frameRect.bottomRight());
		if (isDark) {
			bg.setColorAt(0.0, QColor(9, 10, 16, 245));
			bg.setColorAt(0.6, QColor(14, 15, 24, 245));
			bg.setColorAt(1.0, QColor(
				std::min(255, pal.deep.red() / 3 + 12),
				std::min(255, pal.deep.green() / 3 + 12),
				std::min(255, pal.deep.blue() / 3 + 18),
				245));
			p.setPen(QPen(QColor(255, 255, 255, 36), 1.0));
		} else {
			bg.setColorAt(0.0, QColor(238, 242, 250, 248));
			bg.setColorAt(0.6, QColor(230, 236, 247, 248));
			bg.setColorAt(1.0, QColor(
				std::max(190, 232 + pal.bright.red() / 16),
				std::max(190, 236 + pal.bright.green() / 16),
				std::max(190, 244 + pal.bright.blue() / 16),
				248));
			p.setPen(QPen(QColor(18, 28, 48, 34), 1.0));
		}
		p.setBrush(bg);
		p.drawRoundedRect(frameRect, 12.0, 12.0);

		const qreal refW = std::clamp(frameRect.width() * 0.56, 190.0, 238.0);
		const QRectF refBubble(16.0, 14.0, refW, 42.0);
		p.setPen(QPen(isDark ? QColor(255, 255, 255, 28) : QColor(18, 28, 48, 22), 1.0));
		p.setBrush(isDark ? QColor(26, 28, 39, 232) : QColor(255, 255, 255, 242));
		p.drawRoundedRect(refBubble, 12.0, 12.0);
		p.setPen(isDark ? QColor(228, 232, 244, 235) : QColor(20, 24, 36, 235));
		QFont refFont = font();
		refFont.setPixelSize(12);
		p.setFont(refFont);
		p.drawText(
			refBubble.adjusted(12.0, 6.0, -54.0, -6.0),
			Qt::AlignVCenter | Qt::AlignLeft,
			QStringLiteral("Обычное сообщение"));
		QFont timeFont = font();
		timeFont.setPixelSize(10);
		p.setFont(timeFont);
		p.setPen(isDark ? QColor(170, 178, 198, 200) : QColor(94, 103, 126, 210));
		p.drawText(
			refBubble.adjusted(0.0, 0.0, -10.0, -7.0),
			Qt::AlignBottom | Qt::AlignRight,
			QStringLiteral("19:41"));

		const qreal dpr = std::clamp(devicePixelRatioF(), 1.0, 3.0);
		const qreal ghostW = std::clamp(frameRect.width() - 32.0, 240.0, 316.0);
		const QRectF ghostRect(
			std::max(16.0, frameRect.right() - ghostW - 14.0),
			68.0,
			ghostW,
			64.0);
		const int bufW = std::max(1, int(std::ceil(ghostRect.width() * dpr)));
		const int bufH = std::max(1, int(std::ceil(ghostRect.height() * dpr)));
		QImage ghostBuf(bufW, bufH, QImage::Format_ARGB32_Premultiplied);
		ghostBuf.setDevicePixelRatio(dpr);
		ghostBuf.fill(Qt::transparent);

		{
			QPainter gp(&ghostBuf);
			gp.setRenderHint(QPainter::Antialiasing, true);

			const QRectF localBubble(1.0, 1.0, ghostRect.width() - 2.0, ghostRect.height() - 2.0);
			QLinearGradient bGrad(localBubble.topLeft(), localBubble.bottomRight());
			bGrad.setColorAt(0.0, QColor(
				std::min(255, pal.deep.red() + 26),
				std::min(255, pal.deep.green() + 22),
				std::min(255, pal.deep.blue() + 34),
				235));
			bGrad.setColorAt(1.0, QColor(24, 24, 38, 240));
			gp.setPen(QPen(QColor(pal.bright.red(), pal.bright.green(), pal.bright.blue(), 110), 1.0));
			gp.setBrush(bGrad);
			gp.drawRoundedRect(localBubble, 12.0, 12.0);

			QFont titleFont = font();
			titleFont.setPixelSize(12);
			titleFont.setWeight(QFont::DemiBold);
			gp.setFont(titleFont);
			gp.setPen(QColor(244, 246, 252));
			gp.drawText(
				localBubble.adjusted(13.0, 8.0, -14.0, -24.0),
				Qt::AlignTop | Qt::AlignLeft,
				QStringLiteral("Удалённое сообщение сохранено"));

			gp.setFont(refFont);
			gp.setPen(QColor(206, 212, 232));
			gp.drawText(
				localBubble.adjusted(13.0, 26.0, -82.0, -8.0),
				Qt::AlignVCenter | Qt::AlignLeft,
				QStringLiteral("Видимо с прозрачностью %1%").arg(_transparencyPct));

			const QRectF trashRect(
				localBubble.right() - 62.0,
				localBubble.bottom() - 22.0,
				15.0,
				15.0);
			PaintDeletedTrashIcon(gp, trashRect, QColor(242, 108, 126));

			gp.setFont(timeFont);
			gp.setPen(QColor(210, 216, 232));
			gp.drawText(
				QRectF(localBubble.right() - 41.0, localBubble.bottom() - 21.0, 32.0, 13.0),
				Qt::AlignVCenter | Qt::AlignLeft,
				QStringLiteral("19:42"));
		}

		p.save();
		p.setOpacity(DeletedOpacityForPercent(_transparencyPct));
		p.drawImage(
			ghostRect,
			ghostBuf,
			QRectF(0.0, 0.0, qreal(bufW), qreal(bufH)));
		p.restore();
	}

private:
	int _transparencyPct = kDefaultDeletedTransparencyPct;
};

class AntiDeleteSettingsBox final : public Ui::BoxContent {
public:
	AntiDeleteSettingsBox(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Ui::BoxContent()
	, _controller(controller) {
	}

protected:
	void prepare() override {
		setStyle(_styles.box);
		setNoContentMargin(true);
		setTitle(rpl::single(QStringLiteral("Xenongram · Удалённые сообщения")));

		auto closeBtn = object_ptr<XenonModalCloseButton>(this);
		closeBtn->setClickedCallback([=] {
			closeBox();
		});
		addTopButton(std::move(closeBtn));

		auto *content = new QWidget(this);
		content->setObjectName(QStringLiteral("XenonStudioRoot"));
		content->setStyleSheet(StudioModalStyleSheet());

		auto *outerLayout = new QVBoxLayout(content);
		outerLayout->setContentsMargins(14, 6, 14, 8);
		outerLayout->setSpacing(0);

		auto *scroll = new QScrollArea(content);
		scroll->setObjectName(QStringLiteral("XenonScrollArea"));
		scroll->setWidgetResizable(true);
		scroll->setFrameShape(QFrame::NoFrame);
		outerLayout->addWidget(scroll, 1);

		auto *scrollInner = new QWidget(scroll);
		scrollInner->setObjectName(QStringLiteral("XenonScrollContent"));
		auto *body = new QVBoxLayout(scrollInner);
		body->setContentsMargins(2, 2, 6, 4);
		body->setSpacing(10);

		auto *subtitle = new QLabel(
			QStringLiteral("Перехваченные удаления остаются в чате с заданной прозрачностью и иконкой корзины рядом с временем."),
			scrollInner);
		subtitle->setObjectName(QStringLiteral("XenonMuted"));
		subtitle->setWordWrap(true);
		body->addWidget(subtitle);

		auto *previewCard = new QFrame(scrollInner);
		previewCard->setObjectName(QStringLiteral("XenonCard"));
		auto *previewLayout = new QVBoxLayout(previewCard);
		previewLayout->setContentsMargins(12, 10, 12, 12);
		previewLayout->setSpacing(8);

		auto *previewHdr = new QHBoxLayout();
		auto *previewTitle = new QLabel(QStringLiteral("ПРЕВЬЮ В ЧАТЕ"), previewCard);
		previewTitle->setObjectName(QStringLiteral("XenonSectionTitle"));
		previewHdr->addWidget(previewTitle);
		previewHdr->addStretch(1);

		auto *pctBadge = new QLabel(previewCard);
		pctBadge->setObjectName(QStringLiteral("XenonAccentBadge"));
		previewHdr->addWidget(pctBadge);
		previewLayout->addLayout(previewHdr);

		auto *previewCanvas = new AntiDeletePreviewWidget(previewCard);
		previewLayout->addWidget(previewCanvas);
		body->addWidget(previewCard);

		auto *controlsCard = new QFrame(scrollInner);
		controlsCard->setObjectName(QStringLiteral("XenonCard"));
		auto *controlsLayout = new QVBoxLayout(controlsCard);
		controlsLayout->setContentsMargins(12, 10, 12, 12);
		controlsLayout->setSpacing(9);

		auto *controlsTitle = new QLabel(QStringLiteral("ПЕРЕХВАТ И ВИД"), controlsCard);
		controlsTitle->setObjectName(QStringLiteral("XenonSectionTitle"));
		controlsLayout->addWidget(controlsTitle);

		auto *enableWrap = new XenonWrapCheck(
			QStringLiteral("Сохранять сообщения, удалённые собеседником или сервером"),
			controlsCard);
		auto *enableCheck = enableWrap->check();
		enableCheck->setChecked(AntiDeleteEnabled());
		controlsLayout->addWidget(enableWrap);

		auto *selfWrap = new XenonWrapCheck(
			QStringLiteral("Сохранять также мои собственные удаления («Удалить у всех»)"),
			controlsCard);
		auto *selfCheck = selfWrap->check();
		selfCheck->setChecked(AntiDeleteSelfEnabled());
		selfWrap->setEnabled(AntiDeleteEnabled());
		controlsLayout->addWidget(selfWrap);

		auto *sliderTitle = new QLabel(QStringLiteral("ПРОЗРАЧНОСТЬ УДАЛЁННЫХ"), controlsCard);
		sliderTitle->setObjectName(QStringLiteral("XenonMuted"));
		controlsLayout->addWidget(sliderTitle);

		auto *slider = new QSlider(Qt::Horizontal, controlsCard);
		slider->setObjectName(QStringLiteral("XenonSlider"));
		slider->setRange(15, 90);
		slider->setValue(DeletedTransparencyPercent());
		controlsLayout->addWidget(slider);

		const auto weakCtrl = base::make_weak(_controller);
		auto updatePctBadge = [pctBadge, previewCanvas](int pct) {
			const int alphaPct = std::clamp(100 - pct, 10, 85);
			pctBadge->setText(
				QStringLiteral("Прозрачность %1% · видимость %2%").arg(pct).arg(alphaPct));
			previewCanvas->setTransparencyPercent(pct);
		};
		updatePctBadge(DeletedTransparencyPercent());

		QObject::connect(enableCheck, &QCheckBox::toggled, this, [selfWrap, selfCheck](bool checked) {
			SetAntiDeleteEnabled(checked);
			selfWrap->setEnabled(checked);
			selfCheck->setEnabled(checked);
		});
		QObject::connect(selfCheck, &QCheckBox::toggled, this, [](bool checked) {
			SetAntiDeleteSelfEnabled(checked);
		});
		QObject::connect(slider, &QSlider::valueChanged, this, [updatePctBadge, weakCtrl](int val) {
			SetDeletedTransparencyPercent(val);
			updatePctBadge(val);
			if (const auto ctrl = weakCtrl.get()) {
				if (const auto w = ctrl->widget().get()) {
					w->update();
				}
			}
		});
		body->addWidget(controlsCard);

		auto *archiveCard = new QFrame(scrollInner);
		archiveCard->setObjectName(QStringLiteral("XenonCard"));
		auto *archiveRow = new QHBoxLayout(archiveCard);
		archiveRow->setContentsMargins(12, 10, 12, 10);
		archiveRow->setSpacing(10);

		auto *countLabel = new QLabel(archiveCard);
		countLabel->setObjectName(QStringLiteral("XenonMuted"));
		auto *clearBtn = new QPushButton(QStringLiteral("Очистить архив"), archiveCard);
		clearBtn->setObjectName(QStringLiteral("XenonDangerBtn"));
		clearBtn->setCursor(Qt::PointingHandCursor);

		auto refreshArchiveUi = [countLabel, clearBtn] {
			const int cnt = PreservedDeletedCount();
			countLabel->setText(QStringLiteral("Сохранённых снимков на диске: %1").arg(cnt));
			clearBtn->setEnabled(cnt > 0);
		};
		refreshArchiveUi();

		QObject::connect(clearBtn, &QPushButton::clicked, this, [refreshArchiveUi, weakCtrl] {
			ClearAllPreservedDeleted();
			refreshArchiveUi();
			if (const auto ctrl = weakCtrl.get()) {
				ctrl->showToast(QStringLiteral("Архив удалённых сообщений очищен"));
			}
		});

		archiveRow->addWidget(countLabel, 1);
		archiveRow->addWidget(clearBtn);
		body->addWidget(archiveCard);
		body->addStretch(1);

		scroll->setWidget(scrollInner);
		content->resize(560, 490);

		auto *layoutWrap = new QVBoxLayout(this);
		layoutWrap->setContentsMargins(0, 0, 0, 0);
		layoutWrap->addWidget(content);

		addLeftButton(
			rpl::single(QStringLiteral("По умолчанию (75%)")),
			[slider] {
				slider->setValue(kDefaultDeletedTransparencyPct);
			},
			_styles.cancelButton);
		addButton(
			rpl::single(QStringLiteral("Готово")),
			[=] {
				closeBox();
			},
			_styles.primaryButton);

		int winW = 1040;
		int winH = 740;
		if (const auto w = _controller->widget().get()) {
			const auto sz = w->size();
			if (sz.width() > 320 && sz.height() > 240) {
				winW = sz.width();
				winH = sz.height();
			}
		}
		const int targetW = std::clamp(winW - 48, 520, 620);
		const int targetH = std::clamp(winH - 110, 460, 560);
		setDimensions(targetW, targetH, true);
	}

private:
	const not_null<Window::SessionController*> _controller;
	XenonModalStyles _styles;
};

} // namespace

void ShowAntiDeleteSettingsBox(not_null<Window::SessionController*> controller) {
	controller->show(Box<AntiDeleteSettingsBox>(controller));
}

} // namespace Xenongram
