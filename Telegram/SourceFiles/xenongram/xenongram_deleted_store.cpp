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
#include "ui/painter.h"
#include "ui/style/style_core_scale.h"
#include "window/notifications_manager.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "xenongram/xenongram_theme.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtGui/QImage>
#include <QtGui/QLinearGradient>
#include <QtGui/QPaintEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSlider>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <vector>

namespace Xenongram {
namespace {

constexpr auto kDefaultDeletedTransparencyPct = 75;
constexpr auto kMaxArchiveSnapshots = 400;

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

[[nodiscard]] QString ArchivePath() {
	return StorageDir() + QStringLiteral("/antidelete_archive.json");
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

struct ArchiveStorage {
	bool loaded = false;
	std::vector<DeletedSnapshot> items;
};

ArchiveStorage &Archive() {
	static ArchiveStorage storage;
	if (!storage.loaded) {
		storage.loaded = true;
		QFile f(ArchivePath());
		if (f.open(QIODevice::ReadOnly)) {
			const auto doc = QJsonDocument::fromJson(f.readAll());
			if (doc.isArray()) {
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
						storage.items.push_back(std::move(s));
					}
				}
			}
		}
	}
	return storage;
}

void SaveArchive() {
	auto &storage = Archive();
	QDir().mkpath(StorageDir());
	QJsonArray arr;
	for (const auto &s : storage.items) {
		QJsonObject o;
		o.insert(QStringLiteral("owner"), QString::number(s.ownerUserId));
		o.insert(QStringLiteral("peer"), QString::number(s.peerId));
		o.insert(QStringLiteral("msg"), double(s.sourceMsgId));
		o.insert(QStringLiteral("from"), QString::number(s.fromId));
		o.insert(QStringLiteral("author"), s.authorName);
		o.insert(QStringLiteral("out"), s.outgoing);
		o.insert(QStringLiteral("date"), double(s.date));
		o.insert(QStringLiteral("edited"), double(s.editedDate));
		o.insert(QStringLiteral("text"), s.text);
		o.insert(QStringLiteral("reply_id"), double(s.replyToMsgId));
		o.insert(QStringLiteral("reply_author"), s.replyAuthor);
		o.insert(QStringLiteral("reply_text"), s.replyText);
		arr.append(o);
	}
	QSaveFile sf(ArchivePath());
	if (sf.open(QIODevice::WriteOnly)) {
		sf.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
		sf.commit();
	}
}

void UpsertSnapshot(const DeletedSnapshot &snap) {
	if (snap.peerId == 0 || snap.sourceMsgId == 0) {
		return;
	}
	auto &storage = Archive();
	for (auto &existing : storage.items) {
		if (existing.ownerUserId == snap.ownerUserId
			&& existing.peerId == snap.peerId
			&& existing.sourceMsgId == snap.sourceMsgId) {
			existing = snap;
			SaveArchive();
			return;
		}
	}
	storage.items.push_back(snap);
	if (int(storage.items.size()) > kMaxArchiveSnapshots) {
		storage.items.erase(
			storage.items.begin(),
			storage.items.begin() + (storage.items.size() - kMaxArchiveSnapshots));
	}
	SaveArchive();
}

void RemoveSnapshot(quint64 ownerUserId, quint64 peerId, qint64 sourceMsgId) {
	auto &storage = Archive();
	const auto oldSize = storage.items.size();
	storage.items.erase(
		std::remove_if(storage.items.begin(), storage.items.end(), [&](const DeletedSnapshot &s) {
			return s.ownerUserId == ownerUserId
				&& s.peerId == peerId
				&& s.sourceMsgId == sourceMsgId;
		}),
		storage.items.end());
	if (storage.items.size() != oldSize) {
		SaveArchive();
	}
}

void RemoveSnapshotsForPeer(quint64 ownerUserId, quint64 peerId) {
	auto &storage = Archive();
	const auto oldSize = storage.items.size();
	storage.items.erase(
		std::remove_if(storage.items.begin(), storage.items.end(), [&](const DeletedSnapshot &s) {
			return s.ownerUserId == ownerUserId && s.peerId == peerId;
		}),
		storage.items.end());
	if (storage.items.size() != oldSize) {
		SaveArchive();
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
	const auto &archive = Archive().items;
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
	return int(Archive().items.size());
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
	Archive().items.clear();
	SaveArchive();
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
	// Mix subtly with soft crimson if tint is neutral gray/white so it stays legible everywhere.
	if (col.red() == col.green() && col.green() == col.blue()) {
		col = QColor(
			std::clamp(int(std::lround(col.red() * 0.65 + 240 * 0.35)), 0, 255),
			std::clamp(int(std::lround(col.green() * 0.65 + 90 * 0.35)), 0, 255),
			std::clamp(int(std::lround(col.blue() * 0.65 + 108 * 0.35)), 0, 255),
			std::max(185, col.alpha()));
	}

	const qreal side = std::min(rect.width(), rect.height());
	const qreal ox = rect.x() + (rect.width() - side) * 0.5;
	const qreal oy = rect.y() + (rect.height() - side) * 0.5;
	const qreal u = side / 12.0;

	QPen pen(col, std::max(1.0, 1.1 * u), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
	p.setPen(pen);
	p.setBrush(Qt::NoBrush);

	// Top handle + lid bar
	p.drawLine(QPointF(ox + 4.3 * u, oy + 2.0 * u), QPointF(ox + 7.7 * u, oy + 2.0 * u));
	p.drawLine(QPointF(ox + 2.2 * u, oy + 3.4 * u), QPointF(ox + 9.8 * u, oy + 3.4 * u));

	// Tapered bin body
	QPainterPath bin;
	bin.moveTo(ox + 3.1 * u, oy + 3.6 * u);
	bin.lineTo(ox + 3.7 * u, oy + 9.8 * u);
	bin.quadTo(ox + 3.8 * u, oy + 10.6 * u, ox + 4.6 * u, oy + 10.6 * u);
	bin.lineTo(ox + 7.4 * u, oy + 10.6 * u);
	bin.quadTo(ox + 8.2 * u, oy + 10.6 * u, ox + 8.3 * u, oy + 9.8 * u);
	bin.lineTo(ox + 8.9 * u, oy + 3.6 * u);
	p.drawPath(bin);

	// Vertical inner ribs
	p.drawLine(QPointF(ox + 5.1 * u, oy + 5.4 * u), QPointF(ox + 5.3 * u, oy + 8.9 * u));
	p.drawLine(QPointF(ox + 6.9 * u, oy + 5.4 * u), QPointF(ox + 6.7 * u, oy + 8.9 * u));

	p.restore();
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
	const int reqH = std::clamp(int(std::ceil(localBounds.height() * dpr)), 1, 4096);

	thread_local int compositeDepth = 0;
	thread_local QImage sharedScratch;

	QImage localScratch;
	QImage *buf = nullptr;
	if (compositeDepth == 0) {
		if (sharedScratch.isNull()
			|| sharedScratch.format() != QImage::Format_ARGB32_Premultiplied
			|| sharedScratch.width() < reqW
			|| sharedScratch.height() < reqH
			|| (sharedScratch.width() * sharedScratch.height() > reqW * reqH * 4 && sharedScratch.width() > 1024)) {
			sharedScratch = QImage(reqW, reqH, QImage::Format_ARGB32_Premultiplied);
		}
		buf = &sharedScratch;
	} else {
		localScratch = QImage(reqW, reqH, QImage::Format_ARGB32_Premultiplied);
		buf = &localScratch;
	}

	buf->setDevicePixelRatio(dpr);
	{
		// Clear only used pixel region without reallocating.
		QPainter clearPainter(buf);
		clearPainter.setCompositionMode(QPainter::CompositionMode_Source);
		clearPainter.fillRect(
			QRectF(0.0, 0.0, qreal(localBounds.width()) + 2.0, qreal(localBounds.height()) + 2.0),
			Qt::transparent);
	}

	++compositeDepth;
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
		gp.setClipRect(QRect(0, 0, localBounds.width(), localBounds.height()));
		gp.translate(-localBounds.topLeft());
		drawContent(gp, localBounds);
	}
	--compositeDepth;

	p.save();
	p.setOpacity(p.opacity() * safeOpacity);
	p.drawImage(
		QRectF(localBounds),
		*buf,
		QRectF(0.0, 0.0, qreal(reqW), qreal(reqH)));
	p.restore();
}

namespace {

class AntiDeletePreviewWidget final : public QWidget {
public:
	explicit AntiDeletePreviewWidget(QWidget *parent = nullptr)
	: QWidget(parent)
	, _transparencyPct(DeletedTransparencyPercent()) {
		setFixedHeight(148);
		setMinimumWidth(420);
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

		const auto pal = Xenongram::Theme::CurrentAccentPalette();
		const QRectF frameRect = rect().adjusted(1, 1, -1, -1);

		// Obsidian backdrop matching chat area
		QLinearGradient bg(frameRect.topLeft(), frameRect.bottomRight());
		bg.setColorAt(0.0, QColor(9, 10, 16, 245));
		bg.setColorAt(0.6, QColor(14, 15, 24, 245));
		bg.setColorAt(1.0, QColor(
			std::min(255, pal.deep.red() / 3 + 12),
			std::min(255, pal.deep.green() / 3 + 12),
			std::min(255, pal.deep.blue() / 3 + 18),
			245));
		p.setPen(QPen(QColor(255, 255, 255, 24), 1.0));
		p.setBrush(bg);
		p.drawRoundedRect(frameRect, 14.0, 14.0);

		// Normal reference message bubble (100% opaque)
		const QRectF refBubble(16.0, 14.0, 224.0, 42.0);
		p.setPen(QPen(QColor(255, 255, 255, 22), 1.0));
		p.setBrush(QColor(26, 28, 39, 232));
		p.drawRoundedRect(refBubble, 12.0, 12.0);
		p.setPen(QColor(228, 232, 244, 235));
		QFont refFont = font();
		refFont.setPointSize(9);
		p.setFont(refFont);
		p.drawText(
			refBubble.adjusted(12.0, 7.0, -56.0, -7.0),
			Qt::AlignVCenter | Qt::AlignLeft,
			QStringLiteral("Обычное сообщение"));
		QFont timeFont = font();
		timeFont.setPointSize(8);
		p.setFont(timeFont);
		p.setPen(QColor(170, 178, 198, 200));
		p.drawText(
			refBubble.adjusted(0.0, 0.0, -10.0, -7.0),
			Qt::AlignBottom | Qt::AlignRight,
			QStringLiteral("19:41"));

		// Single-pass ghost composite for deleted message preview
		const qreal dpr = std::clamp(devicePixelRatioF(), 1.0, 3.0);
		const QRectF ghostRect(
			std::max(16.0, width() - 322.0),
			68.0,
			304.0,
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
			gp.drawRoundedRect(localBubble, 13.0, 13.0);

			QFont titleFont = font();
			titleFont.setPointSize(9);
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
				localBubble.right() - 56.0,
				localBubble.bottom() - 20.0,
				11.0,
				11.0);
			PaintDeletedTrashIcon(gp, trashRect, QColor(242, 108, 126));

			gp.setFont(timeFont);
			gp.setPen(QColor(210, 216, 232));
			gp.drawText(
				QRectF(localBubble.right() - 42.0, localBubble.bottom() - 21.0, 32.0, 13.0),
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

} // namespace

void ShowAntiDeleteSettingsBox(not_null<Window::SessionController*> controller) {
	static QPointer<QDialog> activeDialog;
	if (activeDialog) {
		activeDialog->raise();
		activeDialog->activateWindow();
		return;
	}

	QWidget *parent = controller->widget().get();
	auto *dialog = new QDialog(parent);
	activeDialog = dialog;
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	dialog->setWindowTitle(QStringLiteral("Анти-удаление сообщений — Xenongram"));
	dialog->setMinimumSize(500, 460);

	const auto pal = Xenongram::Theme::CurrentAccentPalette();
	const QString accentHex = pal.primary.name(QColor::HexRgb);
	const QString brightHex = pal.bright.name(QColor::HexRgb);
	const QString deepHex = pal.deep.name(QColor::HexRgb);

	dialog->setStyleSheet(QStringLiteral(
		"QDialog { background: #09090D; color: #F2F4F8; }"
		"QFrame#XenonGlassCard {"
		"  background: qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 rgba(22,23,33,238), stop:1 rgba(13,14,21,242));"
		"  border: 1px solid rgba(255,255,255,24);"
		"  border-radius: 14px;"
		"}"
		"QLabel#XenonTitle { color: #FFFFFF; font-size: 16px; font-weight: 700; }"
		"QLabel#XenonSubtitle { color: #9EA6BA; font-size: 12px; }"
		"QLabel#XenonSection { color: #B4BCCE; font-size: 11px; font-weight: 700; letter-spacing: 0.6px; }"
		"QLabel#XenonAccentBadge {"
		"  background: rgba(%1,%2,%3,44); color: %4;"
		"  border: 1px solid rgba(%1,%2,%3,115); border-radius: 9px;"
		"  padding: 3px 9px; font-size: 11px; font-weight: 600;"
		"}"
		"QCheckBox { color: #ECEFF6; font-size: 13px; spacing: 8px; }"
		"QCheckBox::indicator { width: 17px; height: 17px; border-radius: 5px; border: 1px solid rgba(255,255,255,55); background: #141620; }"
		"QCheckBox::indicator:checked { background: %5; border-color: %4; }"
		"QSlider::groove:horizontal { height: 6px; border-radius: 3px; background: rgba(255,255,255,26); }"
		"QSlider::sub-page:horizontal { border-radius: 3px; background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 %6, stop:1 %4); }"
		"QSlider::handle:horizontal { width: 16px; height: 16px; margin: -5px 0; border-radius: 8px; background: #FFFFFF; border: 2px solid %4; }"
		"QPushButton {"
		"  background: rgba(255,255,255,14); color: #F0F3F8;"
		"  border: 1px solid rgba(255,255,255,28); border-radius: 10px;"
		"  padding: 8px 14px; font-size: 12px; font-weight: 600;"
		"}"
		"QPushButton:hover { background: rgba(255,255,255,24); border-color: rgba(255,255,255,48); }"
		"QPushButton#XenonPrimary { background: %5; border-color: %4; color: #FFFFFF; }"
		"QPushButton#XenonPrimary:hover { background: %4; }"
		"QPushButton#XenonDanger { background: rgba(220,45,75,38); border-color: rgba(240,80,108,115); color: #FFBAC4; }"
		"QPushButton#XenonDanger:hover { background: rgba(220,45,75,65); }"
		"QPushButton:disabled { opacity: 0.45; }")
		.arg(pal.primary.red())
		.arg(pal.primary.green())
		.arg(pal.primary.blue())
		.arg(brightHex)
		.arg(accentHex)
		.arg(deepHex));

	auto *root = new QVBoxLayout(dialog);
	root->setContentsMargins(18, 18, 18, 18);
	root->setSpacing(12);

	auto *title = new QLabel(QStringLiteral("Анти-удаление сообщений"), dialog);
	title->setObjectName(QStringLiteral("XenonTitle"));
	root->addWidget(title);

	auto *subtitle = new QLabel(
		QStringLiteral("Перехваченные удаления остаются в чате с полупрозрачностью и иконкой корзины рядом с часами."),
		dialog);
	subtitle->setObjectName(QStringLiteral("XenonSubtitle"));
	subtitle->setWordWrap(true);
	root->addWidget(subtitle);

	auto *previewCard = new QFrame(dialog);
	previewCard->setObjectName(QStringLiteral("XenonGlassCard"));
	auto *previewLayout = new QVBoxLayout(previewCard);
	previewLayout->setContentsMargins(12, 10, 12, 12);
	previewLayout->setSpacing(8);

	auto *previewHdr = new QHBoxLayout();
	auto *previewTitle = new QLabel(QStringLiteral("ПРЕВЬЮ В ЧАТЕ"), previewCard);
	previewTitle->setObjectName(QStringLiteral("XenonSection"));
	previewHdr->addWidget(previewTitle);
	previewHdr->addStretch(1);

	auto *pctBadge = new QLabel(previewCard);
	pctBadge->setObjectName(QStringLiteral("XenonAccentBadge"));
	previewHdr->addWidget(pctBadge);
	previewLayout->addLayout(previewHdr);

	auto *previewCanvas = new AntiDeletePreviewWidget(previewCard);
	previewLayout->addWidget(previewCanvas);
	root->addWidget(previewCard);

	auto *controlsCard = new QFrame(dialog);
	controlsCard->setObjectName(QStringLiteral("XenonGlassCard"));
	auto *controlsLayout = new QVBoxLayout(controlsCard);
	controlsLayout->setContentsMargins(14, 12, 14, 12);
	controlsLayout->setSpacing(10);

	auto *enableCheck = new QCheckBox(
		QStringLiteral("Сохранять сообщения, удалённые собеседником / сервером"),
		controlsCard);
	enableCheck->setChecked(AntiDeleteEnabled());
	controlsLayout->addWidget(enableCheck);

	auto *selfCheck = new QCheckBox(
		QStringLiteral("Сохранять также мои собственные удаления («Удалить у всех»)"),
		controlsCard);
	selfCheck->setChecked(AntiDeleteSelfEnabled());
	selfCheck->setEnabled(AntiDeleteEnabled());
	controlsLayout->addWidget(selfCheck);

	auto *sliderLabelRow = new QHBoxLayout();
	auto *sliderTitle = new QLabel(QStringLiteral("ПРОЗРАЧНОСТЬ УДАЛЁННЫХ"), controlsCard);
	sliderTitle->setObjectName(QStringLiteral("XenonSection"));
	sliderLabelRow->addWidget(sliderTitle);
	sliderLabelRow->addStretch(1);
	controlsLayout->addLayout(sliderLabelRow);

	auto *slider = new QSlider(Qt::Horizontal, controlsCard);
	slider->setRange(15, 90);
	slider->setValue(DeletedTransparencyPercent());
	controlsLayout->addWidget(slider);

	auto updatePctBadge = [pctBadge, previewCanvas](int pct) {
		const int alphaPct = std::clamp(100 - pct, 10, 85);
		pctBadge->setText(QStringLiteral("Прозрачность %1% · видимость %2%").arg(pct).arg(alphaPct));
		previewCanvas->setTransparencyPercent(pct);
	};
	updatePctBadge(DeletedTransparencyPercent());

	QObject::connect(enableCheck, &QCheckBox::toggled, dialog, [selfCheck](bool checked) {
		SetAntiDeleteEnabled(checked);
		selfCheck->setEnabled(checked);
	});
	QObject::connect(selfCheck, &QCheckBox::toggled, dialog, [](bool checked) {
		SetAntiDeleteSelfEnabled(checked);
	});
	QObject::connect(slider, &QSlider::valueChanged, dialog, [updatePctBadge](int val) {
		SetDeletedTransparencyPercent(val);
		updatePctBadge(val);
	});

	root->addWidget(controlsCard);

	auto *archiveCard = new QFrame(dialog);
	archiveCard->setObjectName(QStringLiteral("XenonGlassCard"));
	auto *archiveRow = new QHBoxLayout(archiveCard);
	archiveRow->setContentsMargins(14, 10, 14, 10);
	archiveRow->setSpacing(10);

	auto *countLabel = new QLabel(archiveCard);
	countLabel->setObjectName(QStringLiteral("XenonSubtitle"));
	auto *clearBtn = new QPushButton(QStringLiteral("Очистить архив"), archiveCard);
	clearBtn->setObjectName(QStringLiteral("XenonDanger"));
	clearBtn->setCursor(Qt::PointingHandCursor);

	auto refreshArchiveUi = [countLabel, clearBtn] {
		const int cnt = PreservedDeletedCount();
		countLabel->setText(QStringLiteral("Сохранённых снимков на диске: %1").arg(cnt));
		clearBtn->setEnabled(cnt > 0);
	};
	refreshArchiveUi();

	QObject::connect(clearBtn, &QPushButton::clicked, dialog, [refreshArchiveUi] {
		ClearAllPreservedDeleted();
		refreshArchiveUi();
	});

	archiveRow->addWidget(countLabel, 1);
	archiveRow->addWidget(clearBtn);
	root->addWidget(archiveCard);

	auto *btnRow = new QHBoxLayout();
	btnRow->setSpacing(8);
	auto *resetBtn = new QPushButton(QStringLiteral("По умолчанию (75%)"), dialog);
	resetBtn->setCursor(Qt::PointingHandCursor);
	QObject::connect(resetBtn, &QPushButton::clicked, dialog, [slider] {
		slider->setValue(kDefaultDeletedTransparencyPct);
	});
	btnRow->addWidget(resetBtn);
	btnRow->addStretch(1);

	auto *closeBtn = new QPushButton(QStringLiteral("Готово"), dialog);
	closeBtn->setObjectName(QStringLiteral("XenonPrimary"));
	closeBtn->setCursor(Qt::PointingHandCursor);
	QObject::connect(closeBtn, &QPushButton::clicked, dialog, &QDialog::accept);
	btnRow->addWidget(closeBtn);
	root->addLayout(btnRow);

	dialog->open();
	dialog->raise();
	dialog->activateWindow();
}

} // namespace Xenongram
