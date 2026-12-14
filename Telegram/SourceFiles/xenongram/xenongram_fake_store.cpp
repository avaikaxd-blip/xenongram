/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_fake_store.h"

#include "apiwrap.h"
#include "base/flat_map.h"
#include "base/flat_set.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "crl/crl_time.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/view/history_view_element.h"
#include "history/view/history_view_fake_items.h"
#include "main/main_session.h"
#include "ui/chat/chat_style.h"
#include "ui/style/style_core_palette.h"
#include "xenongram/rust_core/xenongram_rust.h"
#include "xenongram/xenongram_quote_renderer.h"
#include "xenongram/xenongram_ram_optimizer.h"
#include "xenongram/xenongram_styles.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtWidgets/QApplication>

#include <algorithm>
#include <memory>

namespace Xenongram {
namespace {

constexpr auto kFakeAnimTickMs = 48; // ~20 FPS smooth cap for animated fake messages.

struct SessionBucket {
	base::flat_map<not_null<const HistoryItem*>, FakeEntry> activeByItem;
	base::flat_map<PeerId, std::vector<FakeEntry>> sessionArchive;
	base::flat_set<not_null<const HistoryItem*>> animatedItems;
	QPointer<QTimer> animTimer;
};

base::flat_map<Main::Session*, std::unique_ptr<SessionBucket>> &Buckets() {
	static base::flat_map<Main::Session*, std::unique_ptr<SessionBucket>> map;
	return map;
}

[[nodiscard]] SessionBucket &BucketFor(not_null<Main::Session*> session) {
	auto &map = Buckets();
	if (const auto it = map.find(session.get()); it != map.end()) {
		return *it->second;
	}
	auto bucket = std::make_unique<SessionBucket>();
	auto *raw = bucket.get();
	map.emplace(session.get(), std::move(bucket));
	session->lifetime().add([ptr = session.get()] {
		auto &buckets = Buckets();
		if (const auto it = buckets.find(ptr); it != buckets.end()) {
			if (it->second && it->second->animTimer) {
				it->second->animTimer->stop();
				it->second->animTimer->deleteLater();
			}
			buckets.erase(it);
		}
	});
	return *raw;
}

[[nodiscard]] QImage MakeRoundedAvatar(const QImage &src, int size = 128) {
	if (src.isNull() || size <= 0) {
		return {};
	}
	const auto scaled = src.scaled(
		size,
		size,
		Qt::KeepAspectRatioByExpanding,
		Qt::SmoothTransformation);
	const int cx = std::max(0, (scaled.width() - size) / 2);
	const int cy = std::max(0, (scaled.height() - size) / 2);
	const auto cropped = scaled.copy(cx, cy, size, size);

	QImage out(size, size, QImage::Format_ARGB32_Premultiplied);
	out.fill(Qt::transparent);
	QPainter p(&out);
	p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
	QPainterPath clip;
	clip.addEllipse(0, 0, size, size);
	p.setClipPath(clip);
	p.drawImage(0, 0, cropped);
	return out;
}

void PrepareEntryCache(FakeEntry &entry) {
	const auto &m = entry.meta;
	if (m.useCustomBubble) {
		entry.resolvedStyle = ResolveQuoteStyle(m.styleId);
		if (!m.oneOffBackground.isNull()) {
			entry.bgImage = m.oneOffBackground;
		} else if (!entry.resolvedStyle.customPngPath.isEmpty()) {
			entry.bgImage = LoadStyleBackground(entry.resolvedStyle);
		} else {
			entry.bgImage = QImage();
		}
		entry.bgLuminance = MeasureStyleLuminance(
			entry.resolvedStyle,
			entry.bgImage);
		entry.bgIsBright = !entry.bgImage.isNull()
			? (entry.bgLuminance >= 145.0)
			: (entry.bgLuminance >= 150.0);
		entry.animated = IsStyleOrEffectAnimated(m.styleId, m.nameEffect);
	} else {
		entry.resolvedStyle = QuoteStyle();
		entry.bgImage = QImage();
		entry.bgLuminance = 0.0;
		entry.bgIsBright = false;
		entry.animated = (m.nameEffect.mode == NickEffectMode::RgbGlow)
			|| (m.nameEffect.mode == NickEffectMode::Multicolor
				&& m.nameEffect.multiColors.size() >= 2);
	}
	if (m.hasCustomAvatar && !m.customAvatar.isNull()) {
		entry.circularAvatar = MakeRoundedAvatar(m.customAvatar, 128);
	} else {
		entry.circularAvatar = QImage();
	}
}

[[nodiscard]] PeerId ResolveSenderPeerId(
		not_null<History*> history,
		const FakeMessageMeta &meta) {
	auto &session = history->session();
	if (meta.outgoing) {
		return session.userPeerId();
	}
	if (meta.authorPeerId != 0) {
		const auto targetId = PeerId(meta.authorPeerId);
		if (session.data().peerLoaded(targetId)) {
			return targetId;
		}
	}
	const auto cleanAuthor = meta.authorName.trimmed();
	if (!cleanAuthor.isEmpty() && LooksLikeExplicitUsername(cleanAuthor)) {
		const auto uname = ExtractLookupUsername(cleanAuthor);
		if (!uname.isEmpty()) {
			if (const auto resolved = session.data().peerByUsername(uname)) {
				resolved->loadUserpic();
				return resolved->id;
			}
		}
	}
	if (!cleanAuthor.isEmpty()
		&& (!history->peer->isUser() || cleanAuthor != history->peer->name())) {
		const auto fakeId = Data::FakePeerIdForJustName(cleanAuthor);
		history->owner().processUser(MTP_user(
			MTP_flags(MTPDuser::Flag::f_first_name | MTPDuser::Flag::f_min),
			peerToBareMTPInt(fakeId),
			MTP_long(0),
			MTP_string(cleanAuthor),
			MTP_string(),
			MTP_string(),
			MTP_string(),
			MTPUserProfilePhoto(),
			MTPUserStatus(),
			MTP_int(0),
			MTPVector<MTPRestrictionReason>(),
			MTPstring(),
			MTPstring(),
			MTPEmojiStatus(),
			MTPVector<MTPUsername>(),
			MTPRecentStory(),
			MTPPeerColor(),
			MTPPeerColor(),
			MTPint(),
			MTPlong(),
			MTPlong(),
			MTPlong()));
		return fakeId;
	}
	return history->peer->id;
}

HistoryItem *InstantiateLocalItem(
		not_null<History*> history,
		FakeEntry entry,
		bool appendToSessionArchive,
		MsgId overrideMsgId = MsgId(0)) {
	auto &session = history->session();
	auto &bucket = BucketFor(&session);
	auto &meta = entry.meta;
	if (meta.uid.isEmpty()) {
		meta.uid = QUuid::createUuid().toString(QUuid::WithoutBraces);
	}
	meta.peerId = history->peer->id.value;
	if (meta.date <= 0) {
		meta.date = base::unixtime::now();
	}
	if (meta.text.trimmed().isEmpty()) {
		meta.text = QStringLiteral("…");
	}
	PrepareEntryCache(entry);

	const auto fromId = ResolveSenderPeerId(history, meta);
	if (!meta.outgoing && fromId) {
		meta.authorPeerId = fromId.value;
		if (LooksLikeExplicitUsername(meta.authorName)) {
			if (const auto resolved = session.data().peerLoaded(fromId)) {
				const auto realName = resolved->name().trimmed();
				if (!realName.isEmpty()) {
					meta.authorName = realName;
				}
			}
		}
	}
	const auto msgId = overrideMsgId ? overrideMsgId : session.data().nextLocalMessageId();
	HistoryItemCommonFields fields;
	fields.id = msgId;
	fields.flags = MessageFlag::Local
		| MessageFlag::HistoryEntry
		| MessageFlag::HasFromId
		| (meta.outgoing ? MessageFlag::Outgoing : MessageFlags())
		| ((meta.replyToMsgId != 0) ? MessageFlag::HasReplyInfo : MessageFlags());
	fields.from = fromId;
	fields.date = TimeId(meta.date);
	if (meta.replyToMsgId != 0) {
		fields.replyTo.messageId = FullMsgId(
			history->peer->id,
			MsgId(meta.replyToMsgId));
	}

	const auto rawCreated = history->makeMessage(
		std::move(fields),
		TextWithEntities{ .text = meta.text },
		MTP_messageMediaEmpty());
	rawCreated->setXenongramDeleted(meta.deleted);

	const TimeId fakeEditDate = meta.edited ? TimeId(meta.date) : TimeId(0);
	const QString extReplyAuthor = (meta.replyToMsgId == 0)
		? meta.replyAuthor.trimmed()
		: QString();
	const QString extReplyText = (meta.replyToMsgId == 0)
		? meta.replyText.trimmed()
		: QString();
	if (fakeEditDate != 0 || !extReplyAuthor.isEmpty() || !extReplyText.isEmpty()) {
		rawCreated->applyXenongramFakeExtras(
			fakeEditDate,
			extReplyAuthor,
			extReplyText);
	}

	entry.lastPaintedMs = crl::now();
	bucket.activeByItem.emplace(rawCreated, entry);
	if (appendToSessionArchive) {
		auto &arch = bucket.sessionArchive[history->peer->id];
		const auto it = std::find_if(arch.begin(), arch.end(), [&](const FakeEntry &e) {
			return e.meta.uid == entry.meta.uid;
		});
		if (it != arch.end()) {
			*it = entry;
		} else {
			arch.push_back(entry);
		}
	}

	history->addNewLocalMessage(rawCreated);
	history->owner().requestItemResize(rawCreated);
	history->owner().sendHistoryChangeNotifications();

	if (entry.animated) {
		TouchFakeAnimation(rawCreated);
	}
	return rawCreated;
}

void RemoveFromSessionArchive(
		SessionBucket &bucket,
		PeerId peerId,
		const QString &uid) {
	if (uid.isEmpty()) {
		return;
	}
	const auto it = bucket.sessionArchive.find(peerId);
	if (it == bucket.sessionArchive.end()) {
		return;
	}
	auto &vec = it->second;
	vec.erase(
		std::remove_if(vec.begin(), vec.end(), [&](const FakeEntry &e) {
			return e.meta.uid == uid;
		}),
		vec.end());
	if (vec.empty()) {
		bucket.sessionArchive.erase(it);
	}
}

[[nodiscard]] QString SanitizeFileId(const QString &input) {
	const QByteArray in = input.toUtf8();
	std::vector<uint8_t> buf(size_t(in.size()) + 16);
	const size_t n = xg_sanitize_file_id(
		reinterpret_cast<const uint8_t*>(in.constData()),
		size_t(in.size()),
		buf.data(),
		buf.size());
	return QString::fromUtf8(reinterpret_cast<const char*>(buf.data()), int(n));
}

[[nodiscard]] QString SenderKindToString(FakeSenderKind kind) {
	switch (kind) {
	case FakeSenderKind::Me: return QStringLiteral("me");
	case FakeSenderKind::Partner: return QStringLiteral("partner");
	case FakeSenderKind::ChatPeer: return QStringLiteral("chat_peer");
	case FakeSenderKind::CustomName: return QStringLiteral("custom");
	case FakeSenderKind::AutoOrCustom:
	default: return QStringLiteral("auto");
	}
}

[[nodiscard]] FakeSenderKind SenderKindFromString(const QString &str) {
	if (str == QStringLiteral("me")) return FakeSenderKind::Me;
	if (str == QStringLiteral("partner")) return FakeSenderKind::Partner;
	if (str == QStringLiteral("chat_peer")) return FakeSenderKind::ChatPeer;
	if (str == QStringLiteral("custom")) return FakeSenderKind::CustomName;
	return FakeSenderKind::Partner;
}

void ApplyContrastPalette(style::palette &pal, bool lightBubble) {
	const auto textFg = lightBubble
		? QColor(0x16, 0x18, 0x1F)
		: QColor(0xF5, 0xF7, 0xFB);
	const auto dateFg = lightBubble
		? QColor(0x5B, 0x63, 0x70)
		: QColor(0xC2, 0xC8, 0xD6);
	const auto linkFg = lightBubble
		? QColor(0x14, 0x6C, 0xC4)
		: QColor(0x6D, 0xBA, 0xFF);
	const auto accentFg = lightBubble
		? QColor(0x1E, 0x78, 0xD6)
		: QColor(0xFF, 0x5E, 0x7E);
	const auto monoFg = lightBubble
		? QColor(0x2F, 0x4E, 0x6F)
		: QColor(0xB8, 0xD8, 0xFF);
	const auto bgColor = lightBubble
		? QColor(0xFF, 0xFF, 0xFF)
		: QColor(0x16, 0x18, 0x20);
	const auto bgSelColor = lightBubble
		? QColor(0xD8, 0xEA, 0xFC)
		: QColor(0x2E, 0x35, 0x48);

	pal.setColor(QLatin1String("windowBg"), bgColor);
	pal.setColor(QLatin1String("windowFg"), textFg);
	pal.setColor(QLatin1String("msgInBg"), bgColor);
	pal.setColor(QLatin1String("msgInBgSelected"), bgSelColor);
	pal.setColor(QLatin1String("msgOutBg"), bgColor);
	pal.setColor(QLatin1String("msgOutBgSelected"), bgSelColor);
	pal.setColor(QLatin1String("historyTextInFg"), textFg);
	pal.setColor(QLatin1String("historyTextInFgSelected"), textFg);
	pal.setColor(QLatin1String("historyTextOutFg"), textFg);
	pal.setColor(QLatin1String("historyTextOutFgSelected"), textFg);
	pal.setColor(QLatin1String("historyFileNameInFg"), textFg);
	pal.setColor(QLatin1String("historyFileNameInFgSelected"), textFg);
	pal.setColor(QLatin1String("historyFileNameOutFg"), textFg);
	pal.setColor(QLatin1String("historyFileNameOutFgSelected"), textFg);
	pal.setColor(QLatin1String("historyLinkInFg"), linkFg);
	pal.setColor(QLatin1String("historyLinkInFgSelected"), linkFg);
	pal.setColor(QLatin1String("historyLinkOutFg"), linkFg);
	pal.setColor(QLatin1String("historyLinkOutFgSelected"), linkFg);
	pal.setColor(QLatin1String("msgInDateFg"), dateFg);
	pal.setColor(QLatin1String("msgInDateFgSelected"), dateFg);
	pal.setColor(QLatin1String("msgOutDateFg"), dateFg);
	pal.setColor(QLatin1String("msgOutDateFgSelected"), dateFg);
	pal.setColor(QLatin1String("msgInServiceFg"), accentFg);
	pal.setColor(QLatin1String("msgInServiceFgSelected"), accentFg);
	pal.setColor(QLatin1String("msgOutServiceFg"), accentFg);
	pal.setColor(QLatin1String("msgOutServiceFgSelected"), accentFg);
	pal.setColor(QLatin1String("msgInReplyBarColor"), accentFg);
	pal.setColor(QLatin1String("msgInReplyBarSelColor"), accentFg);
	pal.setColor(QLatin1String("msgOutReplyBarColor"), accentFg);
	pal.setColor(QLatin1String("msgOutReplyBarSelColor"), accentFg);
	pal.setColor(QLatin1String("historyOutIconFg"), accentFg);
	pal.setColor(QLatin1String("historyOutIconFgSelected"), accentFg);
	pal.setColor(QLatin1String("msgInMonoFg"), monoFg);
	pal.setColor(QLatin1String("msgInMonoFgSelected"), monoFg);
	pal.setColor(QLatin1String("msgOutMonoFg"), monoFg);
	pal.setColor(QLatin1String("msgOutMonoFgSelected"), monoFg);
}

} // namespace

HistoryItem *CreateLocalFakeMessage(
		not_null<History*> history,
		FakeMessageMeta meta) {
	FakeEntry entry;
	entry.meta = std::move(meta);
	return InstantiateLocalItem(history, std::move(entry), true);
}

void CreateLocalFakeBatch(
		not_null<History*> history,
		const std::vector<FakeTemplateMessage> &messages,
		FullMsgId chatReplyTarget) {
	if (messages.empty()) {
		return;
	}
	const auto now = base::unixtime::now();
	auto &session = history->session();
	std::vector<MsgId> createdIds;
	createdIds.reserve(messages.size());

	for (size_t i = 0; i < messages.size(); ++i) {
		const auto &src = messages[i];
		FakeMessageMeta meta;
		meta.peerId = history->peer->id.value;
		meta.text = src.text;
		meta.markRead = src.markRead;
		meta.edited = src.edited;
		meta.deleted = src.deleted;
		meta.useCustomBubble = src.useCustomBubble && !src.styleId.isEmpty();
		meta.styleId = src.styleId.isEmpty()
			? QStringLiteral("xenon")
			: src.styleId;
		meta.showSenderNameInPm = src.showSenderNameInPm;

		const auto stepOffset = (src.offsetSeconds != 0)
			? src.offsetSeconds
			: int(i);
		meta.date = qint64(now) + qint64(stepOffset);

		switch (src.senderKind) {
		case FakeSenderKind::Me:
			meta.outgoing = true;
			meta.authorPeerId = session.userPeerId().value;
			meta.authorName = session.user()->name();
			break;
		case FakeSenderKind::ChatPeer:
			meta.outgoing = false;
			if (src.senderPeerId != 0) {
				meta.authorPeerId = src.senderPeerId;
				if (const auto p = session.data().peerLoaded(PeerId(src.senderPeerId))) {
					meta.authorName = p->name();
				}
			} else {
				meta.authorPeerId = history->peer->id.value;
				meta.authorName = history->peer->name();
			}
			break;
		case FakeSenderKind::CustomName:
			meta.outgoing = false;
			meta.authorPeerId = 0;
			meta.authorName = src.customAuthorName.trimmed().isEmpty()
				? QStringLiteral("Аноним")
				: src.customAuthorName.trimmed();
			meta.showSenderNameInPm = history->peer->isUser() ? true : meta.showSenderNameInPm;
			break;
		case FakeSenderKind::Partner:
		case FakeSenderKind::AutoOrCustom:
		default:
			meta.outgoing = false;
			meta.authorPeerId = history->peer->id.value;
			meta.authorName = history->peer->name();
			break;
		}

		if (src.replyToTemplateIndex >= 0
			&& src.replyToTemplateIndex < int(createdIds.size())) {
			meta.replyToMsgId = createdIds[size_t(src.replyToTemplateIndex)].bare;
		} else if (i == 0 && chatReplyTarget.peer == history->peer->id && chatReplyTarget.msg) {
			meta.replyToMsgId = chatReplyTarget.msg.bare;
		}

		const auto created = CreateLocalFakeMessage(history, std::move(meta));
		createdIds.push_back(created ? created->id : MsgId(0));
	}
}

bool LooksLikeExplicitUsername(const QString &input) {
	const QString t = input.trimmed();
	if (t.startsWith(QLatin1Char('@'))) {
		return !ExtractLookupUsername(t).isEmpty();
	}
	return (t.contains(QStringLiteral("t.me/"), Qt::CaseInsensitive)
		|| t.contains(QStringLiteral("telegram.me/"), Qt::CaseInsensitive))
		&& !ExtractLookupUsername(t).isEmpty();
}

QString ExtractLookupUsername(const QString &input) {
	QString s = input.trimmed();
	if (s.isEmpty()) {
		return {};
	}
	const auto tmeIdx = s.indexOf(QStringLiteral("t.me/"), 0, Qt::CaseInsensitive);
	const auto tgmeIdx = s.indexOf(QStringLiteral("telegram.me/"), 0, Qt::CaseInsensitive);
	if (tmeIdx >= 0) {
		s = s.mid(tmeIdx + 5);
	} else if (tgmeIdx >= 0) {
		s = s.mid(tgmeIdx + 12);
	}
	while (s.startsWith(QLatin1Char('@')) || s.startsWith(QLatin1Char('/'))) {
		s.remove(0, 1);
	}
	const int qIdx = s.indexOf(QLatin1Char('?'));
	if (qIdx >= 0) {
		s = s.left(qIdx);
	}
	const int slashIdx = s.indexOf(QLatin1Char('/'));
	if (slashIdx >= 0) {
		s = s.left(slashIdx);
	}
	s = s.trimmed();
	if (s.size() < 4 || s.size() > 32) {
		return {};
	}
	for (const QChar ch : s) {
		if (!(ch.isLetterOrNumber() || ch == QLatin1Char('_'))) {
			return {};
		}
	}
	return s;
}

void ResolvePeerByUsername(
		not_null<Main::Session*> session,
		const QString &rawUsername,
		Fn<void(PeerData*, QString)> done) {
	const QString clean = ExtractLookupUsername(rawUsername);
	if (clean.isEmpty()) {
		if (done) {
			done(nullptr, QStringLiteral("Укажите корректный @username (минимум 4 символа латиницы/цифр)."));
		}
		return;
	}
	if (const auto cached = session->data().peerByUsername(clean)) {
		cached->loadUserpic();
		if (done) {
			done(cached, QString());
		}
		return;
	}
	const auto weak = base::make_weak(session.get());
	session->api().request(MTPcontacts_ResolveUsername(
		MTP_flags(0),
		MTP_string(clean),
		MTP_string(QString())
	)).done([weak, clean, done](const MTPcontacts_ResolvedPeer &result) {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		const auto &data = result.data();
		strong->data().processUsers(data.vusers());
		strong->data().processChats(data.vchats());
		const auto peer = strong->data().peerLoaded(peerFromMTP(data.vpeer()));
		if (!peer) {
			if (done) {
				done(nullptr, QStringLiteral("Пользователь @%1 не найден.").arg(clean));
			}
			return;
		}
		peer->loadUserpic();
		if (done) {
			done(peer, QString());
		}
	}).fail([clean, done](const MTP::Error &err) {
		if (done) {
			done(nullptr, QStringLiteral("Не удалось найти @%1: %2").arg(clean, err.type()));
		}
	}).send();
}

void SearchPeersAsync(
		not_null<Main::Session*> session,
		PeerData *chatPeer,
		const QString &rawQuery,
		Fn<void(std::vector<not_null<PeerData*>>)> done) {
	QString clean = rawQuery.trimmed();
	const auto tmeIdx = clean.indexOf(QStringLiteral("t.me/"), 0, Qt::CaseInsensitive);
	const auto tgmeIdx = clean.indexOf(QStringLiteral("telegram.me/"), 0, Qt::CaseInsensitive);
	if (tmeIdx >= 0) {
		clean = clean.mid(tmeIdx + 5);
	} else if (tgmeIdx >= 0) {
		clean = clean.mid(tgmeIdx + 12);
	}
	while (clean.startsWith(QLatin1Char('@')) || clean.startsWith(QLatin1Char('/'))) {
		clean.remove(0, 1);
	}
	clean = clean.trimmed();
	if (clean.size() < 2) {
		if (done) {
			done({});
		}
		return;
	}

	struct SearchState {
		base::weak_ptr<Main::Session> sessionWeak;
		base::flat_set<PeerId> seen;
		std::vector<not_null<PeerData*>> found;
		Fn<void(std::vector<not_null<PeerData*>>)> done;
		int pending = 0;
	};
	const auto state = std::make_shared<SearchState>();
	state->sessionWeak = base::make_weak(session.get());
	state->done = std::move(done);

	const auto appendPeer = [state](PeerData *peer) {
		if (!peer || peer->isServiceUser() || peer->isSavedHiddenAuthor()) {
			return;
		}
		if (state->seen.emplace(peer->id).second) {
			peer->loadUserpic();
			state->found.push_back(peer);
		}
	};
	const auto emitProgress = [state](bool decremented) {
		if (decremented) {
			--state->pending;
		}
		if (state->sessionWeak.get() && state->done) {
			state->done(state->found);
		}
	};

	// 1. Search inside current megagroup chat if applicable (for members not yet in local cache)
	if (const auto channel = chatPeer ? chatPeer->asChannel() : nullptr) {
		if (channel->isMegagroup()) {
			++state->pending;
			session->api().request(MTPchannels_GetParticipants(
				channel->inputChannel(),
				MTP_channelParticipantsSearch(MTP_string(clean)),
				MTP_int(0),
				MTP_int(25),
				MTP_long(0)
			)).done([state, appendPeer, emitProgress](const MTPchannels_ChannelParticipants &result) {
				if (const auto s = state->sessionWeak.get()) {
					result.match([&](const MTPDchannels_channelParticipants &data) {
						for (const auto &u : data.vusers().v) {
							appendPeer(s->data().processUser(u));
						}
					}, [](const auto &) {});
				}
				emitProgress(true);
			}).fail([emitProgress](const MTP::Error &) {
				emitProgress(true);
			}).send();
		}
	}

	// 2. Global Telegram prefix search (finds @avaikalol123 when searching "avaika")
	++state->pending;
	session->api().request(MTPcontacts_Search(
		MTP_flags(0),
		MTP_string(clean),
		MTP_int(20)
	)).done([state, appendPeer, emitProgress](const MTPcontacts_Found &result) {
		if (const auto s = state->sessionWeak.get()) {
			const auto &data = result.data();
			s->data().processUsers(data.vusers());
			s->data().processChats(data.vchats());
			for (const auto &id : data.vmy_results().v) {
				appendPeer(s->data().peerLoaded(peerFromMTP(id)));
			}
			for (const auto &id : data.vresults().v) {
				appendPeer(s->data().peerLoaded(peerFromMTP(id)));
			}
		}
		emitProgress(true);
	}).fail([emitProgress](const MTP::Error &) {
		emitProgress(true);
	}).send();

	// 3. Exact username lookup fallback when clean looks like a valid handle (>= 4 chars)
	const QString exactHandle = ExtractLookupUsername(clean);
	if (!exactHandle.isEmpty()) {
		if (const auto cached = session->data().peerByUsername(exactHandle)) {
			appendPeer(cached);
			emitProgress(false);
		} else {
			++state->pending;
			session->api().request(MTPcontacts_ResolveUsername(
				MTP_flags(0),
				MTP_string(exactHandle),
				MTP_string(QString())
			)).done([state, appendPeer, emitProgress](const MTPcontacts_ResolvedPeer &result) {
				if (const auto s = state->sessionWeak.get()) {
					const auto &data = result.data();
					s->data().processUsers(data.vusers());
					s->data().processChats(data.vchats());
					appendPeer(s->data().peerLoaded(peerFromMTP(data.vpeer())));
				}
				emitProgress(true);
			}).fail([emitProgress](const MTP::Error &) {
				emitProgress(true);
			}).send();
		}
	}
}

void CreateLocalFakeBatchAsync(
		not_null<History*> history,
		std::vector<FakeTemplateMessage> messages,
		FullMsgId chatReplyTarget,
		Fn<void(int createdCount)> done) {
	auto &session = history->session();
	std::vector<QString> toResolve;
	for (auto &msg : messages) {
		if (msg.senderKind == FakeSenderKind::CustomName
			&& LooksLikeExplicitUsername(msg.customAuthorName)) {
			const QString uname = ExtractLookupUsername(msg.customAuthorName);
			if (!uname.isEmpty()) {
				if (const auto cached = session.data().peerByUsername(uname)) {
					cached->loadUserpic();
					msg.senderKind = FakeSenderKind::ChatPeer;
					msg.senderPeerId = cached->id.value;
					msg.customAuthorName = cached->name();
					if (history->peer->isUser() && cached->id != history->peer->id) {
						msg.showSenderNameInPm = true;
					}
				} else if (std::find_if(
						toResolve.begin(),
						toResolve.end(),
						[&](const QString &u) { return u.compare(uname, Qt::CaseInsensitive) == 0; })
						== toResolve.end()) {
					toResolve.push_back(uname);
				}
			}
		}
	}

	if (toResolve.empty()) {
		CreateLocalFakeBatch(history, messages, chatReplyTarget);
		if (done) {
			done(int(messages.size()));
		}
		return;
	}

	struct BatchResolveState {
		std::vector<FakeTemplateMessage> messages;
		FullMsgId replyTarget;
		base::weak_ptr<Main::Session> sessionWeak;
		PeerId historyPeerId;
		Fn<void(int)> done;
		int pending = 0;
	};
	auto state = std::make_shared<BatchResolveState>();
	state->messages = std::move(messages);
	state->replyTarget = chatReplyTarget;
	state->sessionWeak = base::make_weak(&session);
	state->historyPeerId = history->peer->id;
	state->done = std::move(done);
	state->pending = int(toResolve.size());

	for (const auto &uname : toResolve) {
		ResolvePeerByUsername(&session, uname, [state, uname](PeerData *peer, QString) {
			const auto strong = state->sessionWeak.get();
			if (strong && peer) {
				for (auto &msg : state->messages) {
					if (msg.senderKind == FakeSenderKind::CustomName
						&& ExtractLookupUsername(msg.customAuthorName).compare(
							uname,
							Qt::CaseInsensitive) == 0) {
						msg.senderKind = FakeSenderKind::ChatPeer;
						msg.senderPeerId = peer->id.value;
						msg.customAuthorName = peer->name();
						if (const auto hp = strong->data().peerLoaded(state->historyPeerId)) {
							if (hp->isUser() && peer->id != hp->id) {
								msg.showSenderNameInPm = true;
							}
						}
					}
				}
			}
			if (--state->pending == 0) {
				if (strong) {
					if (const auto h = strong->data().historyLoaded(state->historyPeerId)) {
						CreateLocalFakeBatch(h, state->messages, state->replyTarget);
						if (state->done) {
							state->done(int(state->messages.size()));
						}
					}
				}
			}
		});
	}
}

HistoryItem *UpdateLocalFakeMessage(
		not_null<HistoryItem*> item,
		FakeMessageMeta updated) {
	const auto history = item->history();
	auto &session = history->session();
	auto &bucket = BucketFor(&session);
	const auto it = bucket.activeByItem.find(item);
	if (it == bucket.activeByItem.end()) {
		return CreateLocalFakeMessage(history, std::move(updated));
	}
	const auto oldMeta = it->second.meta;
	if (updated.uid.isEmpty()) {
		updated.uid = oldMeta.uid;
	}
	updated.peerId = history->peer->id.value;
	if (updated.date <= 0) {
		updated.date = oldMeta.date;
	}

	const bool needsRecreate = (oldMeta.outgoing != updated.outgoing)
		|| (oldMeta.authorPeerId != updated.authorPeerId)
		|| (oldMeta.authorName != updated.authorName)
		|| (oldMeta.date != updated.date)
		|| (oldMeta.edited != updated.edited)
		|| (oldMeta.replyToMsgId != updated.replyToMsgId)
		|| (oldMeta.replyAuthor != updated.replyAuthor)
		|| (oldMeta.replyText != updated.replyText);

	if (needsRecreate) {
		const auto preservedMsgId = item->id;
		RemoveLocalFakeMessage(item);
		FakeEntry rebuiltEntry;
		rebuiltEntry.meta = std::move(updated);
		const auto created = InstantiateLocalItem(
			history,
			std::move(rebuiltEntry),
			true,
			preservedMsgId);
		if (created) {
			for (const auto &block : history->blocks) {
				for (const auto &view : block->messages) {
					const auto other = view->data();
					if (const auto rep = other->Get<HistoryMessageReply>()) {
						if (rep->fields().messageId == preservedMsgId) {
							rep->updateData(other, true);
							history->owner().requestItemResize(other);
						}
					}
				}
			}
			history->owner().sendHistoryChangeNotifications();
		}
		return created;
	}

	it->second.meta = std::move(updated);
	PrepareEntryCache(it->second);
	auto &arch = bucket.sessionArchive[history->peer->id];
	for (auto &ae : arch) {
		if (ae.meta.uid == it->second.meta.uid) {
			ae = it->second;
			break;
		}
	}

	item->setXenongramDeleted(it->second.meta.deleted);
	history->owner().notifyItemDataChange(item);
	if (oldMeta.text != it->second.meta.text) {
		item->setText(TextWithEntities{ .text = it->second.meta.text });
		history->owner().requestItemTextRefresh(item);
	}
	for (const auto &block : history->blocks) {
		for (const auto &view : block->messages) {
			const auto other = view->data();
			if (const auto rep = other->Get<HistoryMessageReply>()) {
				if (rep->fields().messageId == item->id) {
					rep->updateData(other, true);
					history->owner().requestItemResize(other);
				}
			}
		}
	}
	if (it->second.animated) {
		TouchFakeAnimation(item);
	} else {
		bucket.animatedItems.remove(item);
	}
	history->owner().requestItemResize(item);
	history->owner().requestItemRepaint(item);
	return item;
}

void RemoveLocalFakeMessage(not_null<HistoryItem*> item) {
	EraseFakeSessionItem(item);
	const auto history = item->history();
	item->destroy();
	history->owner().sendHistoryChangeNotifications();
	ScheduleMemoryTrim(false);
}

const FakeEntry *FindFakeEntry(not_null<const HistoryItem*> item) {
	if (!item->isLocal()) {
		return nullptr;
	}
	const auto session = &item->history()->session();
	auto &map = Buckets();
	const auto bIt = map.find(session);
	if (bIt == map.end()) {
		return nullptr;
	}
	const auto it = bIt->second->activeByItem.find(item);
	return (it != bIt->second->activeByItem.end()) ? &it->second : nullptr;
}

void DetachLiveFakeItem(not_null<const HistoryItem*> item) {
	const auto session = &item->history()->session();
	auto &map = Buckets();
	const auto bIt = map.find(session);
	if (bIt == map.end()) {
		return;
	}
	auto &bucket = *bIt->second;
	bucket.activeByItem.remove(item);
	bucket.animatedItems.remove(item);
}

void EraseFakeSessionItem(not_null<const HistoryItem*> item) {
	const auto session = &item->history()->session();
	auto &map = Buckets();
	const auto bIt = map.find(session);
	if (bIt == map.end()) {
		return;
	}
	auto &bucket = *bIt->second;
	const auto it = bucket.activeByItem.find(item);
	if (it != bucket.activeByItem.end()) {
		const auto uid = it->second.meta.uid;
		const auto peerId = item->history()->peer->id;
		bucket.activeByItem.erase(it);
		RemoveFromSessionArchive(bucket, peerId, uid);
	}
	bucket.animatedItems.remove(item);
}

void EraseFakeSessionForHistory(not_null<History*> history) {
	const auto session = &history->session();
	auto &map = Buckets();
	const auto bIt = map.find(session);
	if (bIt == map.end()) {
		return;
	}
	auto &bucket = *bIt->second;
	bucket.sessionArchive.remove(history->peer->id);
}

void EnsureFakeMessagesLoaded(not_null<History*> history) {
	const auto session = &history->session();
	auto &map = Buckets();
	const auto bIt = map.find(session);
	if (bIt == map.end()) {
		return;
	}
	auto &bucket = *bIt->second;
	const auto aIt = bucket.sessionArchive.find(history->peer->id);
	if (aIt == bucket.sessionArchive.end() || aIt->second.empty()) {
		return;
	}
	const auto archiveCopy = aIt->second;
	for (const auto &entry : archiveCopy) {
		bool alreadyLive = false;
		for (const auto &[liveItem, liveEntry] : bucket.activeByItem) {
			if (liveItem->history() == history
				&& liveEntry.meta.uid == entry.meta.uid) {
				alreadyLive = true;
				break;
			}
		}
		if (!alreadyLive) {
			InstantiateLocalItem(history, entry, false);
		}
	}
}

void TouchFakeAnimation(not_null<const HistoryItem*> item) {
	const auto session = &item->history()->session();
	auto &bucket = BucketFor(session);
	bucket.animatedItems.emplace(item);
	if (!bucket.animTimer && QCoreApplication::instance()) {
		bucket.animTimer = new QTimer(QCoreApplication::instance());
		bucket.animTimer->setInterval(kFakeAnimTickMs);
		const base::weak_ptr<Main::Session> weakSession(session);
		QObject::connect(
			bucket.animTimer,
			&QTimer::timeout,
			bucket.animTimer,
			[weakSession, sessionPtr = session] {
				if (!weakSession.get()) {
					return;
				}
				auto &map = Buckets();
				const auto bIt = map.find(sessionPtr);
				if (bIt == map.end()) {
					return;
				}
				auto &bucket = *bIt->second;
				if (xg_anim_is_window_minimized()) {
					if (bucket.animTimer) {
						bucket.animTimer->stop();
					}
					return;
				}
				const auto now = crl::now();
				bool anyPainted = false;
				std::vector<not_null<const HistoryItem*>> items;
				items.reserve(bucket.animatedItems.size());
				for (const auto &it : bucket.animatedItems) {
					items.push_back(it);
				}
				for (const auto &itemPtr : items) {
					const auto nonConst = const_cast<HistoryItem*>(itemPtr.get());
					const auto eIt = bucket.activeByItem.find(itemPtr);
					const bool recentlyVisible = (eIt != bucket.activeByItem.end())
						&& (eIt->second.lastPaintedMs == 0
							|| (now - eIt->second.lastPaintedMs) <= 350);
					if (nonConst->mainView() && recentlyVisible) {
						nonConst->history()->owner().requestItemRepaint(nonConst);
						anyPainted = true;
					}
				}
				if (!anyPainted && bucket.animTimer) {
					bucket.animTimer->stop();
				}
			});
	}
	if (bucket.animTimer && !bucket.animTimer->isActive()) {
		bucket.animTimer->start();
	}
}

void NoteFakeItemPainted(not_null<const HistoryItem*> item) {
	if (!item->isLocal()) {
		return;
	}
	const auto session = &item->history()->session();
	auto &map = Buckets();
	const auto bIt = map.find(session);
	if (bIt == map.end()) {
		return;
	}
	auto &bucket = *bIt->second;
	const auto it = bucket.activeByItem.find(item);
	if (it == bucket.activeByItem.end()) {
		return;
	}
	it->second.lastPaintedMs = crl::now();
	if (it->second.animated
		&& !xg_anim_is_window_minimized()
		&& bucket.animTimer
		&& !bucket.animTimer->isActive()) {
		bucket.animTimer->start();
	}
}

not_null<const Ui::ChatStyle*> ContrastChatStyle(bool lightBubble) {
	struct Pair {
		std::unique_ptr<style::palette> darkPal;
		std::unique_ptr<Ui::ChatStyle> darkStyle;
		std::unique_ptr<style::palette> lightPal;
		std::unique_ptr<Ui::ChatStyle> lightStyle;
	};
	static Pair cache;
	if (lightBubble) {
		if (!cache.lightStyle) {
			cache.lightPal = std::make_unique<style::palette>();
			ApplyContrastPalette(*cache.lightPal, true);
			cache.lightPal->finalize();
			cache.lightStyle = std::make_unique<Ui::ChatStyle>(cache.lightPal.get());
		}
		return cache.lightStyle.get();
	}
	if (!cache.darkStyle) {
		cache.darkPal = std::make_unique<style::palette>();
		ApplyContrastPalette(*cache.darkPal, false);
		cache.darkPal->finalize();
		cache.darkStyle = std::make_unique<Ui::ChatStyle>(cache.darkPal.get());
	}
	return cache.darkStyle.get();
}

QString FakeTemplatesDir() {
	auto base = QStandardPaths::writableLocation(
		QStandardPaths::AppLocalDataLocation);
	if (base.isEmpty()) {
		base = QDir::homePath() + QStringLiteral("/.local/share/Xenongram");
	}
	return base + QStringLiteral("/xenongram_fake_templates/");
}

std::vector<FakeTemplate> LoadFakeTemplates() {
	std::vector<FakeTemplate> result;
	QDir dir(FakeTemplatesDir());
	if (!dir.exists()) {
		return result;
	}
	const auto files = dir.entryInfoList(
		QStringList() << QStringLiteral("*.json"),
		QDir::Files | QDir::Readable,
		QDir::Time);
	for (const auto &fi : files) {
		QFile f(fi.absoluteFilePath());
		if (!f.open(QIODevice::ReadOnly)) {
			continue;
		}
		const auto doc = QJsonDocument::fromJson(f.readAll());
		if (!doc.isObject()) {
			continue;
		}
		const auto obj = doc.object();
		FakeTemplate tmpl;
		tmpl.id = obj.value(QStringLiteral("id")).toString(fi.completeBaseName());
		tmpl.name = obj.value(QStringLiteral("name")).toString(tmpl.id);
		tmpl.createdAt = qint64(obj.value(QStringLiteral("created_at")).toDouble(0));
		const auto arr = obj.value(QStringLiteral("messages")).toArray();
		for (const auto &v : arr) {
			if (!v.isObject()) {
				continue;
			}
			const auto mo = v.toObject();
			FakeTemplateMessage msg;
			msg.senderKind = SenderKindFromString(
				mo.value(QStringLiteral("sender_kind")).toString());
			msg.senderPeerId = quint64(
				mo.value(QStringLiteral("sender_peer_id")).toString().toULongLong());
			msg.customAuthorName = mo.value(QStringLiteral("custom_author")).toString();
			msg.text = mo.value(QStringLiteral("text")).toString();
			msg.offsetSeconds = mo.value(QStringLiteral("offset_sec")).toInt(0);
			msg.replyToTemplateIndex = mo.value(QStringLiteral("reply_idx")).toInt(-1);
			msg.markRead = mo.value(QStringLiteral("mark_read")).toBool(true);
			msg.edited = mo.value(QStringLiteral("edited")).toBool(false);
			msg.deleted = mo.value(QStringLiteral("deleted")).toBool(false);
			msg.useCustomBubble = mo.value(QStringLiteral("custom_bubble")).toBool(false);
			msg.styleId = mo.value(QStringLiteral("style_id")).toString();
			msg.showSenderNameInPm = mo.value(QStringLiteral("show_name_pm")).toBool(false);
			tmpl.messages.push_back(std::move(msg));
		}
		if (!tmpl.messages.empty()) {
			result.push_back(std::move(tmpl));
		}
	}
	return result;
}

FakeTemplate SaveFakeTemplate(
		const QString &name,
		std::vector<FakeTemplateMessage> messages) {
	QDir().mkpath(FakeTemplatesDir());
	FakeTemplate tmpl;
	tmpl.name = name.trimmed().isEmpty()
		? QStringLiteral("Шаблон")
		: name.trimmed();
	tmpl.createdAt = qint64(base::unixtime::now());
	tmpl.id = SanitizeFileId(tmpl.name)
		+ u'_'
		+ QString::number(tmpl.createdAt);
	tmpl.messages = std::move(messages);

	QJsonArray arr;
	for (const auto &msg : tmpl.messages) {
		QJsonObject mo;
		mo.insert(QStringLiteral("sender_kind"), SenderKindToString(msg.senderKind));
		mo.insert(QStringLiteral("sender_peer_id"), QString::number(msg.senderPeerId));
		mo.insert(QStringLiteral("custom_author"), msg.customAuthorName);
		mo.insert(QStringLiteral("text"), msg.text);
		mo.insert(QStringLiteral("offset_sec"), msg.offsetSeconds);
		mo.insert(QStringLiteral("reply_idx"), msg.replyToTemplateIndex);
		mo.insert(QStringLiteral("mark_read"), msg.markRead);
		mo.insert(QStringLiteral("edited"), msg.edited);
		mo.insert(QStringLiteral("deleted"), msg.deleted);
		mo.insert(QStringLiteral("custom_bubble"), msg.useCustomBubble);
		mo.insert(QStringLiteral("style_id"), msg.styleId);
		mo.insert(QStringLiteral("show_name_pm"), msg.showSenderNameInPm);
		arr.append(mo);
	}
	QJsonObject root;
	root.insert(QStringLiteral("id"), tmpl.id);
	root.insert(QStringLiteral("name"), tmpl.name);
	root.insert(QStringLiteral("created_at"), double(tmpl.createdAt));
	root.insert(QStringLiteral("messages"), arr);

	const auto path = FakeTemplatesDir() + tmpl.id + QStringLiteral(".json");
	QSaveFile sf(path);
	if (sf.open(QIODevice::WriteOnly)) {
		sf.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		sf.commit();
	}
	return tmpl;
}

bool DeleteFakeTemplate(const QString &id) {
	if (id.isEmpty()) {
		return false;
	}
	const auto path = FakeTemplatesDir() + SanitizeFileId(id) + QStringLiteral(".json");
	if (QFile::exists(path)) {
		return QFile::remove(path);
	}
	QDir dir(FakeTemplatesDir());
	const auto exact = dir.filePath(id + QStringLiteral(".json"));
	return QFile::exists(exact) && QFile::remove(exact);
}

} // namespace Xenongram
