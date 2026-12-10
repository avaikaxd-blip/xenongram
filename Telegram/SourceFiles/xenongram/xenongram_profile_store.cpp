/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_profile_store.h"

#include "api/api_premium.h"
#include "apiwrap.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "chat_helpers/stickers_emoji_pack.h"
#include "data/components/recent_shared_media_gifts.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_emoji_statuses.h"
#include "data/data_histories.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/stickers/data_stickers.h"
#include "data/stickers/data_stickers_set.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/emoji_config.h"
#include "ui/text/text_utilities.h"
#include "xenongram/xenongram_rent_checker.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QRecursiveMutex>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace Xenongram {
namespace {

struct PeerOverrideKey {
	const Main::Session *session = nullptr;
	PeerId peerId;

	friend bool operator<(
			const PeerOverrideKey &a,
			const PeerOverrideKey &b) {
		if (a.session != b.session) {
			return a.session < b.session;
		}
		return a.peerId.value < b.peerId.value;
	}
};

QRecursiveMutex &ProfileMutex() {
	static QRecursiveMutex mutex;
	return mutex;
}

std::map<PeerOverrideKey, LocalProfileOverride> &ProfileMap() {
	static std::map<PeerOverrideKey, LocalProfileOverride> entries;
	return entries;
}

std::atomic<uint64_t> gOverridePeerBloom{0};

[[nodiscard]] constexpr uint64_t BloomMaskForPeer(uint64_t rawId) noexcept {
	const uint64_t h1 = (rawId * 11400714819323198485ULL) >> 58;
	const uint64_t h2 = ((rawId ^ (rawId >> 17)) * 14029467366897019727ULL) >> 58;
	return (uint64_t(1) << h1) | (uint64_t(1) << h2);
}

[[nodiscard]] inline bool PeerMaybeOverridden(PeerId peerId) noexcept {
	const uint64_t bloom = gOverridePeerBloom.load(std::memory_order_acquire);
	if (bloom == 0) {
		return false;
	}
	const uint64_t mask = BloomMaskForPeer(peerId.value);
	return (bloom & mask) == mask;
}

void RebuildOverrideBloomLocked() {
	uint64_t bloom = 0;
	for (const auto &[k, v] : ProfileMap()) {
		(void)v;
		bloom |= BloomMaskForPeer(k.peerId.value);
	}
	gOverridePeerBloom.store(bloom, std::memory_order_release);
}

thread_local int gApplyingDepth = 0;
thread_local int gCapturingSnapshotDepth = 0;

struct ApplyingGuard final {
	ApplyingGuard() {
		++gApplyingDepth;
	}
	~ApplyingGuard() {
		--gApplyingDepth;
	}
};

struct SnapshotCaptureGuard final {
	SnapshotCaptureGuard() {
		++gCapturingSnapshotDepth;
	}
	~SnapshotCaptureGuard() {
		--gCapturingSnapshotDepth;
	}
};

enum ChangeKind : uint32 {
	ChangeNone = 0,
	ChangeState = 1u << 0,
	ChangeBadges = 1u << 1,
	ChangeName = 1u << 2,
	ChangeAbout = 1u << 3,
	ChangePhone = 1u << 4,
	ChangeUsernames = 1u << 5,
	ChangeChannel = 1u << 6,
	ChangeEmojiStatus = 1u << 7,
	ChangeAvatar = 1u << 8,
	ChangeGifts = 1u << 9,
	ChangeVerifyInfo = 1u << 10,
	ChangeAll = 0xFFFFFFFFu,
};

std::map<PeerOverrideKey, mtpRequestId> &ChannelResolveRequests() {
	static std::map<PeerOverrideKey, mtpRequestId> map;
	return map;
}

std::map<PeerOverrideKey, mtpRequestId> &GiftResolveRequests() {
	static std::map<PeerOverrideKey, mtpRequestId> map;
	return map;
}

std::atomic<uint64> gAvatarRevision{ 1 };
std::atomic<int32> gSyntheticGiftCounter{ 1 };
std::atomic<uint64> gSyntheticCollectibleId{ 90000000000000ULL };

[[nodiscard]] Data::Usernames SnapshotUsernames(not_null<UserData*> user) {
	auto list = Data::Usernames();
	const auto editable = user->editableUsername();
	for (const auto &handle : user->usernames()) {
		if (!handle.isEmpty()) {
			list.push_back({
				.username = handle,
				.active = true,
				.editable = (handle == editable),
			});
		}
	}
	if (list.empty() && !user->username().isEmpty()) {
		list.push_back({
			.username = user->username(),
			.active = true,
			.editable = (user->username() == editable),
		});
	}
	return list;
}

[[nodiscard]] OriginalProfileSnapshot CaptureUserSnapshotUnlocked(
		not_null<UserData*> user) {
	const SnapshotCaptureGuard snapGuard;
	OriginalProfileSnapshot orig;
	orig.captured = true;
	orig.firstName = user->firstName;
	orig.lastName = user->lastName;
	orig.nameOrPhone = user->nameOrPhone;
	orig.username = user->username();
	orig.usernames = SnapshotUsernames(user);
	orig.phone = user->phone();
	orig.about = user->about();
	orig.flags = user->flags();
	orig.emojiStatusId = user->emojiStatusId();
	orig.personalChannelId = user->personalChannelId();
	orig.personalChannelMessageId = user->personalChannelMessageId();
	if (const auto *bv = user->botVerifyDetails()) {
		orig.botVerifyDetails = *bv;
	}
	return orig;
}

void EnsureSnapshotCapturedLocked(
		LocalProfileOverride &entry,
		not_null<UserData*> user) {
	if (entry.original.captured) {
		return;
	}
	entry.original = CaptureUserSnapshotUnlocked(user);
}

[[nodiscard]] QString NormalizeHandle(QString raw) {
	auto s = raw.trimmed();
	for (const auto &prefix : {
			u"https://t.me/"_q,
			u"http://t.me/"_q,
			u"t.me/"_q,
			u"https://telegram.me/"_q,
			u"http://telegram.me/"_q,
			u"telegram.me/"_q }) {
		if (s.startsWith(prefix, Qt::CaseInsensitive)) {
			s = s.mid(prefix.size());
			break;
		}
	}
	if (s.startsWith(u'@')) {
		s = s.mid(1);
	}
	if (const auto slash = s.indexOf(u'/'); slash > 0) {
		s = s.left(slash);
	}
	if (const auto qm = s.indexOf(u'?'); qm >= 0) {
		s = s.left(qm);
	}
	return s.trimmed();
}

[[nodiscard]] QString NormalizeGiftSlug(QString raw) {
	auto s = raw.trimmed();
	for (const auto &prefix : {
			u"https://t.me/nft/"_q,
			u"http://t.me/nft/"_q,
			u"t.me/nft/"_q,
			u"https://telegram.me/nft/"_q,
			u"t.me/gift/"_q }) {
		if (s.startsWith(prefix, Qt::CaseInsensitive)) {
			s = s.mid(prefix.size());
			break;
		}
	}
	if (const auto qm = s.indexOf(u'?'); qm >= 0) {
		s = s.left(qm);
	}
	if (const auto slash = s.indexOf(u'/'); slash >= 0) {
		s = s.left(slash);
	}
	return s.trimmed();
}

[[nodiscard]] QString NormalizePhoneDigits(const QString &raw) {
	auto digits = QString();
	digits.reserve(raw.size());
	for (const auto ch : raw) {
		if (ch.isDigit()) {
			digits.append(ch);
		}
	}
	return digits;
}

void ApplyEffectiveState(
		not_null<UserData*> user,
		const LocalProfileOverride &entry,
		uint32 changes = ChangeAll) {
	const ApplyingGuard guard;
	const auto &orig = entry.original;
	const auto isDeleted = entry.deleted.value_or(
		(orig.flags & UserDataFlag::Deleted) != 0);
	const auto isFrozen = entry.frozen.value_or(false);
	const auto hideFrozenIdentity = isFrozen
		&& (!user->isSelf() || !entry.selfKeepIdentity.value_or(false));
	const auto isInaccessible = isDeleted || hideFrozenIdentity;

	// 1. Flags (Deleted + badges/premium, keeping Self flag).
	auto targetFlags = orig.flags;
	if (entry.deleted.has_value() || hideFrozenIdentity) {
		if (isInaccessible) {
			targetFlags |= UserDataFlag::Deleted;
		} else {
			targetFlags &= ~UserDataFlag::Deleted;
		}
	}
	const auto applyFlag = [&](std::optional<bool> opt, UserDataFlag flag) {
		if (opt.has_value()) {
			if (*opt) {
				targetFlags |= flag;
			} else {
				targetFlags &= ~flag;
			}
		}
	};
	if (isInaccessible) {
		targetFlags &= ~(UserDataFlag::Verified
			| UserDataFlag::Scam
			| UserDataFlag::Fake
			| UserDataFlag::Premium
			| UserDataFlag::Support
			| UserDataFlag::BotInlineGeo
			| UserDataFlag::RequiresPremiumToWrite
			| UserDataFlag::HasRequirePremiumToWrite
			| UserDataFlag::HasStarsPerMessage
			| UserDataFlag::StoriesHidden
			| UserDataFlag::PersonalPhoto);
	} else {
		applyFlag(entry.premium, UserDataFlag::Premium);
		applyFlag(entry.verified, UserDataFlag::Verified);
		applyFlag(entry.scam, UserDataFlag::Scam);
		applyFlag(entry.fake, UserDataFlag::Fake);
	}
	const auto desiredFlags = (user->flags() & UserDataFlag::Self)
		| (targetFlags & ~UserDataFlag::Self);
	if (user->flags() != desiredFlags) {
		user->setFlags(desiredFlags);
	}

	// 2. Effective Usernames (only touch when state/usernames/name changed).
	if (changes & (ChangeState | ChangeUsernames | ChangeName)) {
		auto effectiveUsernames = Data::Usernames();
		if (!isInaccessible && entry.nftUsernames.has_value()) {
			for (const auto &h : *entry.nftUsernames) {
				const auto clean = NormalizeHandle(h);
				if (!clean.isEmpty()) {
					effectiveUsernames.push_back({
						.username = clean,
						.active = true,
						.editable = false,
					});
				}
			}
		} else if (!isInaccessible) {
			effectiveUsernames = orig.usernames;
		}
		user->setUsernames(effectiveUsernames);

		QString editableUsername;
		for (const auto &u : effectiveUsernames) {
			if (u.editable) {
				editableUsername = u.username;
				break;
			}
		}

		// 3. Visible Name.
		const auto effectiveFirst = isInaccessible
			? tr::lng_deleted(tr::now)
			: entry.firstName.value_or(orig.firstName);
		const auto effectiveLast = isInaccessible
			? QString()
			: entry.lastName.value_or(orig.lastName);
		const auto clearNameOrPhone = isInaccessible
			|| entry.firstName.has_value()
			|| entry.lastName.has_value()
			|| entry.anonymousPhone.has_value();
		user->setName(
			effectiveFirst,
			effectiveLast,
			clearNameOrPhone ? QString() : orig.nameOrPhone,
			editableUsername);
	}

	// 4. Phone number.
	if (changes & (ChangeState | ChangePhone)) {
		const auto effectivePhone = isInaccessible
			? QString()
			: (entry.anonymousPhone.has_value()
				? *entry.anonymousPhone
				: orig.phone);
		user->setPhone(effectivePhone);
		if (!isInaccessible && entry.anonymousPhone.has_value()) {
			user->setNameOrPhone(QString());
		}
	}

	// 5. Bio / About.
	if (changes & (ChangeState | ChangeAbout)) {
		const auto effectiveAbout = isInaccessible
			? QString()
			: (entry.about.has_value()
				? *entry.about
				: orig.about);
		user->setAbout(effectiveAbout);
	}

	// 6. Personal channel.
	if (changes & (ChangeState | ChangeChannel)) {
		const auto channelId = isInaccessible
			? ChannelId(0)
			: (entry.personalChannelId.has_value()
				? *entry.personalChannelId
				: orig.personalChannelId);
		const auto channelMsgId = isInaccessible
			? MsgId(0)
			: (entry.personalChannelId.has_value()
				? entry.personalChannelMessageId
				: orig.personalChannelMessageId);
		user->setPersonalChannel(channelId, channelMsgId);
	}

	// 7. Emoji Status.
	if (changes & (ChangeState | ChangeEmojiStatus | ChangeGifts)) {
		const auto effectiveStatus = isInaccessible
			? EmojiStatusId()
			: (entry.emojiStatusId.has_value()
				? *entry.emojiStatusId
				: orig.emojiStatusId);
		user->setEmojiStatus(effectiveStatus, 0);
	}

	// 7b. Official / Organization Verification (BotVerifyDetails).
	if (changes & (ChangeState | ChangeVerifyInfo)) {
		const auto effectiveVerify = isInaccessible
			? Ui::BotVerifyDetails()
			: entry.botVerifyDetails.value_or(
				orig.botVerifyDetails.value_or(Ui::BotVerifyDetails()));
		user->setBotVerifyDetails(effectiveVerify);
	}

	// 8. Targeted notifications without 23-flag storms.
	if (changes & (ChangeState | ChangeAvatar | ChangeName)) {
		user->invalidateEmptyUserpic();
	}
	if (changes & (ChangeState | ChangeGifts)) {
		user->session().recentSharedGifts().clearLastRequestTime(user);
	}
	if (user->isSelf() && (changes & ChangeState)) {
		user->session().refreshXenonFreezeState();
	}

	using UpdateFlag = Data::PeerUpdate::Flag;
	auto notifyFlags = UpdateFlag::None | UpdateFlag::None;
	if (changes & ChangeState) {
		notifyFlags |= UpdateFlag::Name
			| UpdateFlag::Photo
			| UpdateFlag::About
			| UpdateFlag::Username
			| UpdateFlag::Usernames
			| UpdateFlag::PhoneNumber
			| UpdateFlag::OnlineStatus
			| UpdateFlag::EmojiStatus
			| UpdateFlag::PersonalChannel
			| UpdateFlag::PeerGifts
			| UpdateFlag::VerifyInfo
			| UpdateFlag::Color
			| UpdateFlag::ColorProfile
			| UpdateFlag::BackgroundEmoji
			| UpdateFlag::CanShareContact
			| UpdateFlag::HasCalls
			| UpdateFlag::IsContact
			| UpdateFlag::FullInfo;
	}
	if (changes & ChangeBadges) {
		notifyFlags |= UpdateFlag::Name | UpdateFlag::FullInfo;
	}
	if (changes & ChangeVerifyInfo) {
		notifyFlags |= UpdateFlag::VerifyInfo | UpdateFlag::Name | UpdateFlag::FullInfo;
	}
	if (changes & ChangeName) {
		notifyFlags |= UpdateFlag::Name;
	}
	if (changes & ChangeAbout) {
		notifyFlags |= UpdateFlag::About;
	}
	if (changes & ChangePhone) {
		notifyFlags |= UpdateFlag::PhoneNumber | UpdateFlag::CanShareContact;
	}
	if (changes & ChangeUsernames) {
		notifyFlags |= UpdateFlag::Username | UpdateFlag::Usernames;
	}
	if (changes & ChangeChannel) {
		notifyFlags |= UpdateFlag::PersonalChannel;
	}
	if (changes & ChangeEmojiStatus) {
		notifyFlags |= UpdateFlag::EmojiStatus;
	}
	if (changes & ChangeAvatar) {
		notifyFlags |= UpdateFlag::Photo;
	}
	if (changes & ChangeGifts) {
		notifyFlags |= UpdateFlag::PeerGifts | UpdateFlag::EmojiStatus;
	}
	if (notifyFlags) {
		user->session().changes().peerUpdated(user, notifyFlags);
	}
}

template <typename Mutator>
void UpdateOverrideAndApply(
		not_null<UserData*> user,
		uint32 changes,
		Mutator &&mutator) {
	// Capture baseline snapshot OUTSIDE ProfileMutex() when no snapshot exists yet.
	bool needSnapshot = false;
	{
		QMutexLocker lock(&ProfileMutex());
		const PeerOverrideKey key{ &user->session(), user->id };
		const auto it = ProfileMap().find(key);
		needSnapshot = (it == ProfileMap().end()) || !it->second.original.captured;
	}
	std::optional<OriginalProfileSnapshot> captured;
	if (needSnapshot) {
		captured = CaptureUserSnapshotUnlocked(user);
	}

	auto copy = LocalProfileOverride();
	{
		QMutexLocker lock(&ProfileMutex());
		const PeerOverrideKey key{ &user->session(), user->id };
		auto &entry = ProfileMap()[key];
		if (!entry.original.captured) {
			entry.original = captured.has_value()
				? std::move(*captured)
				: CaptureUserSnapshotUnlocked(user);
		}
		mutator(entry);
		copy = entry;
		if (!entry.hasAnyOverride()) {
			ProfileMap().erase(key);
		}
		RebuildOverrideBloomLocked();
	}
	ApplyEffectiveState(user, copy, changes);
}

[[nodiscard]] MsgId LatestChannelPostId(not_null<ChannelData*> channel) {
	if (const auto history = channel->owner().historyLoaded(channel)) {
		if (const auto last = history->lastServerMessage()) {
			return last->id;
		}
	}
	return MsgId(0);
}

} // namespace

bool LocalProfileOverride::hasAnyOverride() const {
	return frozen.has_value()
		|| deleted.has_value()
		|| selfKeepIdentity.has_value()
		|| freezeAppealDays.has_value()
		|| verified.has_value()
		|| botVerifyDetails.has_value()
		|| scam.has_value()
		|| fake.has_value()
		|| firstName.has_value()
		|| lastName.has_value()
		|| about.has_value()
		|| anonymousPhone.has_value()
		|| nftUsernames.has_value()
		|| premium.has_value()
		|| personalChannelId.has_value()
		|| emojiStatusId.has_value()
		|| (customAvatar && !customAvatar->isNull())
		|| !customGifts.empty();
}

bool HasProfileOverride(not_null<const PeerData*> peer) {
	if (!PeerMaybeOverridden(peer->id)) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	return ProfileMap().contains({ &peer->session(), peer->id });
}

std::optional<LocalProfileOverride> GetProfileOverride(
		not_null<const PeerData*> peer) {
	if (!PeerMaybeOverridden(peer->id)) {
		return std::nullopt;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &peer->session(), peer->id });
	if (it == ProfileMap().end()) {
		return std::nullopt;
	}
	return it->second;
}

bool IsPeerLocallyFrozen(not_null<const PeerData*> peer) {
	if (gCapturingSnapshotDepth > 0 || !PeerMaybeOverridden(peer->id)) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &peer->session(), peer->id });
	return (it != ProfileMap().end()) && it->second.frozen.value_or(false);
}

bool IsSelfLocallyFrozen(not_null<const Main::Session*> session) {
	return IsPeerLocallyFrozen(session->user());
}

int SelfFreezeAppealDays(not_null<const Main::Session*> session) {
	if (!PeerMaybeOverridden(session->user()->id)) {
		return 30;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ session.get(), session->user()->id });
	if (it != ProfileMap().end() && it->second.freezeAppealDays.has_value()) {
		return std::clamp(*it->second.freezeAppealDays, 1, 90);
	}
	return 30;
}

bool IsPeerLocallyDeleted(not_null<const PeerData*> peer) {
	if (gCapturingSnapshotDepth > 0 || !PeerMaybeOverridden(peer->id)) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &peer->session(), peer->id });
	return (it != ProfileMap().end()) && it->second.deleted.value_or(false);
}

[[nodiscard]] bool EntryMakesPeerInaccessible(
		not_null<const PeerData*> peer,
		const LocalProfileOverride &entry) {
	if (entry.deleted.value_or(false)) {
		return true;
	}
	if (entry.frozen.value_or(false)) {
		return !peer->isSelf() || !entry.selfKeepIdentity.value_or(false);
	}
	return false;
}

bool IsPeerLocallyInaccessible(not_null<const PeerData*> peer) {
	if (gCapturingSnapshotDepth > 0 || !PeerMaybeOverridden(peer->id)) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &peer->session(), peer->id });
	if (it == ProfileMap().end()) {
		return false;
	}
	return EntryMakesPeerInaccessible(peer, it->second);
}

std::shared_ptr<QImage> CustomAvatarImage(
		not_null<const PeerData*> peer,
		uint64 *revisionOut) {
	if (!PeerMaybeOverridden(peer->id)) {
		return nullptr;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &peer->session(), peer->id });
	if (it == ProfileMap().end()
		|| EntryMakesPeerInaccessible(peer, it->second)) {
		return nullptr;
	}
	if (revisionOut) {
		*revisionOut = it->second.customAvatarRevision;
	}
	return it->second.customAvatar;
}

std::vector<Data::SavedStarGift> CustomGifts(not_null<const PeerData*> peer) {
	if (!PeerMaybeOverridden(peer->id)) {
		return {};
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &peer->session(), peer->id });
	if (it == ProfileMap().end()
		|| EntryMakesPeerInaccessible(peer, it->second)) {
		return {};
	}
	return it->second.customGifts;
}

int CustomGiftsCount(not_null<const PeerData*> peer) {
	if (!PeerMaybeOverridden(peer->id)) {
		return 0;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &peer->session(), peer->id });
	if (it == ProfileMap().end()
		|| EntryMakesPeerInaccessible(peer, it->second)) {
		return 0;
	}
	return int(it->second.customGifts.size());
}

void SetFrozenOverride(not_null<UserData*> user, std::optional<bool> frozen) {
	UpdateOverrideAndApply(user, ChangeState, [&](LocalProfileOverride &entry) {
		entry.frozen = frozen;
	});
}

void SetSelfKeepIdentityOverride(
		not_null<UserData*> user,
		std::optional<bool> keepIdentity) {
	UpdateOverrideAndApply(user, ChangeState, [&](LocalProfileOverride &entry) {
		entry.selfKeepIdentity = keepIdentity;
	});
}

void SetDeletedOverride(
		not_null<UserData*> user,
		std::optional<bool> deleted) {
	UpdateOverrideAndApply(user, ChangeState, [&](LocalProfileOverride &entry) {
		entry.deleted = deleted;
	});
}

void SetAccountStateOverride(
		not_null<UserData*> user,
		std::optional<bool> frozen,
		std::optional<bool> deleted) {
	UpdateOverrideAndApply(user, ChangeState, [&](LocalProfileOverride &entry) {
		entry.frozen = frozen;
		entry.deleted = deleted;
	});
}

void SetFreezeAppealDaysOverride(
		not_null<UserData*> user,
		std::optional<int> days) {
	UpdateOverrideAndApply(user, ChangeState, [&](LocalProfileOverride &entry) {
		if (days.has_value()) {
			entry.freezeAppealDays = std::clamp(*days, 1, 90);
		} else {
			entry.freezeAppealDays.reset();
		}
	});
}

void SetVerifiedOverride(
		not_null<UserData*> user,
		std::optional<bool> verified) {
	UpdateOverrideAndApply(user, ChangeBadges, [&](LocalProfileOverride &entry) {
		entry.verified = verified;
	});
}

void SetBotVerifyOverride(
		not_null<UserData*> user,
		std::optional<Ui::BotVerifyDetails> details) {
	UpdateOverrideAndApply(user, ChangeVerifyInfo, [&](LocalProfileOverride &entry) {
		if (details.has_value() && *details) {
			entry.botVerifyDetails = std::move(*details);
		} else {
			entry.botVerifyDetails.reset();
		}
	});
}

namespace {

[[nodiscard]] bool IsCyrillicInterface() {
	const auto sample = tr::lng_deleted(tr::now);
	for (const auto ch : sample) {
		if (ch.unicode() >= 0x0400 && ch.unicode() <= 0x04FF) {
			return true;
		}
	}
	return false;
}

} // namespace

QString FormatTelegramOfficialVerifyText() {
	return IsCyrillicInterface()
		? QStringLiteral("Этот аккаунт подтверждён как официальный представителями Telegram.")
		: QStringLiteral("This account is verified as official by the representatives of Telegram.");
}

QString FormatOrganizationVerifyText(const QString &organization) {
	const auto clean = organization.trimmed().isEmpty()
		? QStringLiteral("Hold")
		: organization.trimmed();
	return IsCyrillicInterface()
		? QStringLiteral("Этот пользователь верифицирован организацией «%1».").arg(clean)
		: QStringLiteral("This user was verified by the organization \"%1\".").arg(clean);
}

QString FormatScamWarningText(bool isChannel) {
	if (IsCyrillicInterface()) {
		return isChannel
			? QStringLiteral("Внимание: многие пользователи пожаловались на этот канал как на мошеннический. Будьте осторожны, особенно если у вас попросят деньги.")
			: QStringLiteral("Внимание: многие пользователи пожаловались на этот аккаунт как на мошеннический. Будьте осторожны, особенно если у вас попросят деньги.");
	}
	return isChannel
		? QStringLiteral("Warning: Many users reported this channel as a scam or a fake account. Please be careful, especially if it asks you for money.")
		: QStringLiteral("Warning: Many users reported this account as a scam or a fake account. Please be careful, especially if it asks you for money.");
}

QString FormatFakeWarningText(bool isChannel) {
	if (IsCyrillicInterface()) {
		return isChannel
			? QStringLiteral("Внимание: многие пользователи пожаловались на этот канал как на фейковый. Будьте осторожны, особенно если у вас попросят деньги.")
			: QStringLiteral("Внимание: многие пользователи пожаловались на этот аккаунт как на фейковый. Будьте осторожны, особенно если у вас попросят деньги.");
	}
	return isChannel
		? QStringLiteral("Warning: Many users reported this channel as a fake account. Please be careful, especially if it asks you for money.")
		: QStringLiteral("Warning: Many users reported this account as a fake account. Please be careful, especially if it asks you for money.");
}

namespace {

std::map<std::pair<const Main::Session*, QString>, DocumentId> &VerifyIconCache() {
	static std::map<std::pair<const Main::Session*, QString>, DocumentId> cache;
	return cache;
}

std::map<const Main::Session*, DocumentId> &SnowflakeStatusCache() {
	static std::map<const Main::Session*, DocumentId> cache;
	return cache;
}

std::map<const Main::Session*, bool> &PrewarmedSessions() {
	static std::map<const Main::Session*, bool> map;
	return map;
}

[[nodiscard]] QString NormalizeVerifySourceUsername(const QString &raw) {
	auto s = raw.trimmed();
	if (s.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
		s = s.mid(8);
	} else if (s.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)) {
		s = s.mid(7);
	}
	for (const auto &prefix : {
			QStringLiteral("t.me/"),
			QStringLiteral("telegram.me/"),
			QStringLiteral("telegram.dog/") }) {
		if (s.startsWith(prefix, Qt::CaseInsensitive)) {
			s = s.mid(prefix.size());
			break;
		}
	}
	if (const auto slash = s.indexOf(u'/'); slash >= 0) {
		s = s.left(slash);
	}
	if (const auto q = s.indexOf(u'?'); q >= 0) {
		s = s.left(q);
	}
	while (s.startsWith(u'@')) {
		s = s.mid(1);
	}
	return s.trimmed();
}

} // namespace

DocumentId ResolveTelegramSnowflakeDocumentId(not_null<Main::Session*> session) {
	// 1. Official Telegram RestrictedEmoji / AnimatedEmoji pack ❄️.
	const auto emoji = Ui::Emoji::Find(QStringLiteral("\u2744\uFE0F"));
	const auto emojiPlain = emoji ? emoji : Ui::Emoji::Find(QStringLiteral("\u2744"));
	if (emojiPlain) {
		if (const auto id = session->emojiStickersPack().standardEmojiDocument(emojiPlain)) {
			return id;
		}
		if (const auto sticker = session->emojiStickersPack().stickerForEmoji(emojiPlain)) {
			if (sticker.document) {
				return sticker.document->id;
			}
		}
	}
	// 2. Cached real Telegram animated ❄️ status document (e.g. from @cold).
	if (const auto it = SnowflakeStatusCache().find(session.get());
			it != SnowflakeStatusCache().end() && it->second != 0) {
		return it->second;
	}
	// 3. Installed custom emoji sets containing ❄️.
	for (const auto &[setId, set] : session->data().stickers().sets()) {
		(void)setId;
		if (!set) {
			continue;
		}
		for (const auto doc : set->stickers) {
			if (doc && doc->sticker()) {
				const auto &alt = doc->sticker()->alt;
				if (alt == QStringLiteral("\u2744\uFE0F")
					|| alt == QStringLiteral("\u2744")) {
					return doc->id;
				}
			}
		}
	}
	return 0;
}

void FetchTelegramSnowflakeDocumentId(
		not_null<Main::Session*> session,
		Fn<void(DocumentId)> done) {
	if (const auto existing = ResolveTelegramSnowflakeDocumentId(session)) {
		if (done) {
			done(existing);
		}
		return;
	}
	const auto weak = base::make_weak(session);
	session->api().request(MTPcontacts_ResolveUsername(
		MTP_flags(0),
		MTP_string(QStringLiteral("cold")),
		MTP_string(QString())
	)).done([weak, done](const MTPcontacts_ResolvedPeer &result) {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		const auto &data = result.data();
		strong->data().processUsers(data.vusers());
		strong->data().processChats(data.vchats());
		const auto peer = strong->data().peerLoaded(peerFromMTP(data.vpeer()));
		DocumentId resolved = 0;
		if (peer) {
			if (const auto bv = peer->botVerifyDetails(); bv && bv->iconId) {
				VerifyIconCache()[{ strong, QStringLiteral("cold") }] = bv->iconId;
			}
			if (const auto sid = peer->emojiStatusId().documentId) {
				SnowflakeStatusCache()[strong] = sid;
				resolved = sid;
			}
		}
		if (!resolved) {
			resolved = ResolveTelegramSnowflakeDocumentId(strong);
		}
		if (done) {
			done(resolved);
		}
	}).fail([weak, done](const MTP::Error &) {
		const auto strong = weak.get();
		if (done) {
			done(strong ? ResolveTelegramSnowflakeDocumentId(strong) : 0);
		}
	}).send();
}

void ResolveBotVerifyIconFromUsername(
		not_null<Main::Session*> session,
		const QString &usernameOrId,
		Fn<void(DocumentId iconId, QString error)> done) {
	const auto raw = usernameOrId.trimmed();
	if (raw.isEmpty()) {
		if (done) {
			done(0, QStringLiteral("Укажите @username или Document ID."));
		}
		return;
	}
	bool okNum = false;
	const auto numId = raw.toULongLong(&okNum);
	if (okNum && numId != 0) {
		if (done) {
			done(DocumentId(numId), QString());
		}
		return;
	}
	const auto clean = NormalizeVerifySourceUsername(raw);
	const auto key = clean.toLower();
	if (key.isEmpty()) {
		if (done) {
			done(0, QStringLiteral("Некорректный @username."));
		}
		return;
	}
	if (const auto it = VerifyIconCache().find({ session.get(), key });
			it != VerifyIconCache().end() && it->second != 0) {
		if (done) {
			done(it->second, QString());
		}
		return;
	}
	if (const auto existing = session->data().peerByUsername(clean)) {
		if (const auto bv = existing->botVerifyDetails(); bv && bv->iconId) {
			VerifyIconCache()[{ session.get(), key }] = bv->iconId;
			if (key == QStringLiteral("cold") && existing->emojiStatusId().documentId) {
				SnowflakeStatusCache()[session.get()] = existing->emojiStatusId().documentId;
			}
			if (done) {
				done(bv->iconId, QString());
			}
			return;
		}
	}
	const auto weak = base::make_weak(session);
	session->api().request(MTPcontacts_ResolveUsername(
		MTP_flags(0),
		MTP_string(clean),
		MTP_string(QString())
	)).done([weak, clean, key, done](const MTPcontacts_ResolvedPeer &result) {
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
				done(0, QStringLiteral("Аккаунт @%1 не найден.").arg(clean));
			}
			return;
		}
		if (key == QStringLiteral("cold") && peer->emojiStatusId().documentId) {
			SnowflakeStatusCache()[strong] = peer->emojiStatusId().documentId;
		}
		if (const auto bv = peer->botVerifyDetails(); bv && bv->iconId) {
			VerifyIconCache()[{ strong, key }] = bv->iconId;
			if (done) {
				done(bv->iconId, QString());
			}
			return;
		}
		if (const auto u = peer->asUser()) {
			strong->api().request(MTPusers_GetFullUser(
				u->inputUser()
			)).done([weak, clean, key, peerId = u->id, done](
					const MTPusers_UserFull &fullRes) {
				const auto strongInner = weak.get();
				if (!strongInner) {
					return;
				}
				const auto &fullData = fullRes.data();
				strongInner->data().processUsers(fullData.vusers());
				strongInner->data().processChats(fullData.vchats());
				DocumentId iconId = 0;
				if (const auto bv = fullData.vfull_user().data().vbot_verification()) {
					iconId = bv->data().vicon().v;
				}
				if (!iconId) {
					if (const auto p = strongInner->data().peerLoaded(peerId)) {
						if (const auto d = p->botVerifyDetails()) {
							iconId = d->iconId;
						}
					}
				}
				if (iconId) {
					VerifyIconCache()[{ strongInner, key }] = iconId;
					if (done) {
						done(iconId, QString());
					}
				} else if (done) {
					done(0, QStringLiteral("У @%1 нет иконки верификации организации.").arg(clean));
				}
			}).fail([clean, done](const MTP::Error &err) {
				if (done) {
					done(0, QStringLiteral("Ошибка загрузки @%1 (%2).").arg(clean, err.type()));
				}
			}).send();
			return;
		}
		if (done) {
			done(0, QStringLiteral("У @%1 нет иконки верификации организации.").arg(clean));
		}
	}).fail([clean, done](const MTP::Error &err) {
		if (done) {
			done(0, QStringLiteral("Не удалось найти @%1 (%2).").arg(clean, err.type()));
		}
	}).send();
}

void PrewarmOfficialVerifyIcons(not_null<Main::Session*> session) {
	// Trigger loading of Telegram's official RestrictedEmoji animated ❄️ pack too.
	(void)ResolveTelegramSnowflakeDocumentId(session);
	auto &prewarmed = PrewarmedSessions();
	if (prewarmed[session.get()]) {
		return;
	}
	prewarmed[session.get()] = true;
	ResolveBotVerifyIconFromUsername(session, QStringLiteral("monk"), nullptr);
	ResolveBotVerifyIconFromUsername(session, QStringLiteral("cold"), nullptr);
}

void SetScamOverride(not_null<UserData*> user, std::optional<bool> scam) {
	UpdateOverrideAndApply(user, ChangeBadges, [&](LocalProfileOverride &entry) {
		entry.scam = scam;
	});
}

void SetFakeOverride(not_null<UserData*> user, std::optional<bool> fake) {
	UpdateOverrideAndApply(user, ChangeBadges, [&](LocalProfileOverride &entry) {
		entry.fake = fake;
	});
}

void SetScamFakeOverride(
		not_null<UserData*> user,
		std::optional<bool> scam,
		std::optional<bool> fake) {
	UpdateOverrideAndApply(user, ChangeBadges, [&](LocalProfileOverride &entry) {
		entry.scam = scam;
		entry.fake = fake;
	});
}

void SetNameOverride(
		not_null<UserData*> user,
		std::optional<QString> firstName,
		std::optional<QString> lastName) {
	UpdateOverrideAndApply(user, ChangeName, [&](LocalProfileOverride &entry) {
		entry.firstName = firstName;
		entry.lastName = lastName;
	});
}

void SetAboutOverride(
		not_null<UserData*> user,
		std::optional<QString> about) {
	UpdateOverrideAndApply(user, ChangeAbout, [&](LocalProfileOverride &entry) {
		entry.about = about;
	});
}

void SetAnonymousPhoneOverride(
		not_null<UserData*> user,
		std::optional<QString> phone) {
	auto normalized = std::optional<QString>();
	if (phone.has_value()) {
		const auto digits = NormalizePhoneDigits(*phone);
		if (!digits.isEmpty()) {
			normalized = digits;
		} else {
			normalized = QString();
		}
	}
	UpdateOverrideAndApply(user, ChangePhone, [&](LocalProfileOverride &entry) {
		entry.anonymousPhone = normalized;
	});
}

void SetNftUsernamesOverride(
		not_null<UserData*> user,
		std::optional<std::vector<QString>> handles) {
	UpdateOverrideAndApply(user, ChangeUsernames, [&](LocalProfileOverride &entry) {
		entry.nftUsernames = handles;
	});
}

void SetPremiumOverride(
		not_null<UserData*> user,
		std::optional<bool> premium) {
	UpdateOverrideAndApply(user, ChangeBadges, [&](LocalProfileOverride &entry) {
		entry.premium = premium;
	});
}

void SetPersonalChannelOverride(
		not_null<UserData*> user,
		std::optional<ChannelId> channelId,
		MsgId messageId) {
	UpdateOverrideAndApply(user, ChangeChannel, [&](LocalProfileOverride &entry) {
		entry.personalChannelId = channelId;
		entry.personalChannelMessageId = channelId ? messageId : MsgId(0);
	});
}

void SetEmojiStatusOverride(
		not_null<UserData*> user,
		std::optional<EmojiStatusId> statusId) {
	UpdateOverrideAndApply(user, ChangeEmojiStatus, [&](LocalProfileOverride &entry) {
		entry.emojiStatusId = statusId;
	});
}

void SetCustomAvatar(not_null<UserData*> user, QImage avatar) {
	if (avatar.isNull()) {
		ClearCustomAvatar(user);
		return;
	}
	auto prepared = (avatar.format() == QImage::Format_ARGB32_Premultiplied)
		? std::move(avatar)
		: std::move(avatar).convertToFormat(
			QImage::Format_ARGB32_Premultiplied);
	if (prepared.width() > 640 || prepared.height() > 640) {
		prepared = prepared.scaled(
			QSize(640, 640),
			Qt::KeepAspectRatioByExpanding,
			Qt::SmoothTransformation);
	}
	auto shared = std::make_shared<QImage>(std::move(prepared));
	const auto rev = gAvatarRevision.fetch_add(1, std::memory_order_relaxed);
	UpdateOverrideAndApply(user, ChangeAvatar, [&](LocalProfileOverride &entry) {
		entry.customAvatar = std::move(shared);
		entry.customAvatarRevision = rev;
	});
}

void ClearCustomAvatar(not_null<UserData*> user) {
	UpdateOverrideAndApply(user, ChangeAvatar, [&](LocalProfileOverride &entry) {
		entry.customAvatar.reset();
		entry.customAvatarRevision = 0;
	});
}

void AddCustomGift(
		not_null<UserData*> user,
		Data::SavedStarGift gift,
		bool wearAsStatus) {
	if (!gift.manageId) {
		const auto idVal = gSyntheticGiftCounter.fetch_add(
			1,
			std::memory_order_relaxed);
		gift.manageId = Data::SavedStarGiftId::User(MsgId(0x60000000 + idVal));
	}
	gift.pinned = true;
	gift.hidden = false;
	gift.mine = user->isSelf();
	if (!gift.date) {
		gift.date = base::unixtime::now();
	}
	const auto statusId = (wearAsStatus && gift.info.unique)
		? std::make_optional(
			user->owner().emojiStatuses().fromUniqueGift(*gift.info.unique))
		: std::nullopt;

	const auto manageId = gift.manageId;
	const auto slug = gift.info.unique ? gift.info.unique->slug : QString();
	UpdateOverrideAndApply(
		user,
		ChangeGifts | (statusId.has_value() ? ChangeEmojiStatus : ChangeNone),
		[&](LocalProfileOverride &entry) {
			entry.customGifts.insert(entry.customGifts.begin(), std::move(gift));
			if (statusId.has_value()) {
				entry.emojiStatusId = *statusId;
			}
		});
	user->session().data().notifyGiftUpdate({
		.id = manageId,
		.slug = slug,
		.action = Data::GiftUpdate::Action::Pin,
	});
}

void RemoveCustomGift(not_null<UserData*> user, uint64 giftId) {
	auto removedId = Data::SavedStarGiftId();
	QString slug;
	UpdateOverrideAndApply(user, ChangeGifts, [&](LocalProfileOverride &entry) {
		const auto it = ranges::find_if(
			entry.customGifts,
			[&](const Data::SavedStarGift &g) {
				return g.info.id == giftId
					|| (g.info.unique && g.info.unique->id == giftId)
					|| uint64(g.manageId.userMessageId().bare) == giftId;
			});
		if (it != end(entry.customGifts)) {
			removedId = it->manageId;
			slug = it->info.unique ? it->info.unique->slug : QString();
			entry.customGifts.erase(it);
		}
	});
	if (removedId) {
		user->session().data().notifyGiftUpdate({
			.id = removedId,
			.slug = slug,
			.action = Data::GiftUpdate::Action::Unpin,
		});
	}
}

void ClearAllCustomGifts(not_null<UserData*> user) {
	auto removed = std::vector<std::pair<Data::SavedStarGiftId, QString>>();
	UpdateOverrideAndApply(user, ChangeGifts, [&](LocalProfileOverride &entry) {
		for (const auto &g : entry.customGifts) {
			removed.emplace_back(
				g.manageId,
				g.info.unique ? g.info.unique->slug : QString());
		}
		entry.customGifts.clear();
	});
	for (const auto &[id, slug] : removed) {
		if (id || !slug.isEmpty()) {
			user->session().data().notifyGiftUpdate({
				.id = id,
				.slug = slug,
				.action = Data::GiftUpdate::Action::Unpin,
			});
		}
	}
}

void ResetProfileOverride(not_null<UserData*> user) {
	auto copy = LocalProfileOverride();
	auto removed = std::vector<std::pair<Data::SavedStarGiftId, QString>>();
	{
		QMutexLocker lock(&ProfileMutex());
		const PeerOverrideKey key{ &user->session(), user->id };
		const auto it = ProfileMap().find(key);
		if (it == ProfileMap().end()) {
			return;
		}
		for (const auto &g : it->second.customGifts) {
			removed.emplace_back(
				g.manageId,
				g.info.unique ? g.info.unique->slug : QString());
		}
		copy.original = it->second.original;
		ProfileMap().erase(it);
		RebuildOverrideBloomLocked();
	}
	if (copy.original.captured) {
		ApplyEffectiveState(user, copy);
	}
	for (const auto &[id, slug] : removed) {
		if (id || !slug.isEmpty()) {
			user->session().data().notifyGiftUpdate({
				.id = id,
				.slug = slug,
				.action = Data::GiftUpdate::Action::Unpin,
			});
		}
	}
}

void ResolvePersonalChannel(
		not_null<UserData*> user,
		const QString &usernameOrLink,
		Fn<void(bool ok, QString message)> done) {
	const auto clean = NormalizeHandle(usernameOrLink);
	const PeerOverrideKey reqKey{ &user->session(), user->id };
	if (const auto prev = ChannelResolveRequests().find(reqKey);
			prev != ChannelResolveRequests().end()) {
		user->session().api().request(prev->second).cancel();
		ChannelResolveRequests().erase(prev);
	}
	if (clean.isEmpty()) {
		SetPersonalChannelOverride(user, std::nullopt, 0);
		if (done) {
			done(true, QStringLiteral("Личный канал сброшен."));
		}
		return;
	}

	const auto weakSession = base::make_weak(&user->session());
	const auto bareUserId = peerToUser(user->id);
	const auto resolveUser = [weakSession, bareUserId]() -> UserData* {
		if (const auto session = weakSession.get()) {
			return session->data().userLoaded(bareUserId);
		}
		return nullptr;
	};
	const auto attachChannel = [resolveUser, weakSession, clean, done](
			not_null<ChannelData*> channel) {
		const auto targetUser = resolveUser();
		if (!targetUser) {
			return;
		}
		channel->updateFull();
		const auto channelId = peerToChannel(channel->id);
		const auto msgId = LatestChannelPostId(channel);
		SetPersonalChannelOverride(targetUser, channelId, msgId);
		if (!msgId) {
			targetUser->session().api().request(MTPmessages_GetHistory(
				channel->input(),
				MTP_int(0),
				MTP_int(0),
				MTP_int(0),
				MTP_int(1),
				MTP_int(0),
				MTP_int(0),
				MTP_long(0)
			)).done([resolveUser, weakSession, channelId](
					const MTPmessages_Messages &res) {
				const auto u = resolveUser();
				const auto session = weakSession.get();
				const auto c = session
					? session->data().channelLoaded(channelId)
					: nullptr;
				if (!u || !c) {
					return;
				}
				res.match([&](const MTPDmessages_messagesNotModified &) {
				}, [&](const auto &d) {
					c->owner().processUsers(d.vusers());
					c->owner().processChats(d.vchats());
					c->owner().processMessages(
						d.vmessages(),
						NewMessageType::Existing);
				});
				if (const auto loaded = LatestChannelPostId(c)) {
					SetPersonalChannelOverride(u, channelId, loaded);
				}
			}).send();
		}
		if (done) {
			done(true, QStringLiteral("Канал @%1 привязан.").arg(clean));
		}
	};

	if (const auto existing = user->owner().peerByUsername(clean)) {
		if (const auto channel = existing->asChannel()) {
			attachChannel(channel);
			return;
		}
	}

	const auto reqId = user->session().api().request(MTPcontacts_ResolveUsername(
		MTP_flags(0),
		MTP_string(clean),
		MTP_string(QString())
	)).done([resolveUser, reqKey, clean, done, attachChannel](
			const MTPcontacts_ResolvedPeer &result) {
		ChannelResolveRequests().erase(reqKey);
		const auto targetUser = resolveUser();
		if (!targetUser) {
			return;
		}
		const auto &data = result.data();
		targetUser->owner().processUsers(data.vusers());
		targetUser->owner().processChats(data.vchats());
		const auto peer = targetUser->owner().peerLoaded(peerFromMTP(data.vpeer()));
		if (const auto channel = peer ? peer->asChannel() : nullptr) {
			attachChannel(channel);
		} else if (done) {
			done(false, QStringLiteral("@%1 не является каналом.").arg(clean));
		}
	}).fail([reqKey, clean, done](const MTP::Error &error) {
		ChannelResolveRequests().erase(reqKey);
		if (done) {
			done(false, QStringLiteral("Не удалось найти @%1 (%2)")
				.arg(clean, error.type()));
		}
	}).send();
	ChannelResolveRequests().emplace(reqKey, reqId);
}

void AddNftGiftFromLinkOrSlug(
		not_null<UserData*> user,
		const QString &linkOrSlug,
		bool setAsStatus,
		Fn<void(bool ok, QString message)> done) {
	const auto slug = NormalizeGiftSlug(linkOrSlug);
	if (slug.isEmpty()) {
		if (done) {
			done(false, QStringLiteral("Укажите ссылку t.me/nft/... или slug."));
		}
		return;
	}
	const PeerOverrideKey reqKey{ &user->session(), user->id };
	if (const auto prev = GiftResolveRequests().find(reqKey);
			prev != GiftResolveRequests().end()) {
		user->session().api().request(prev->second).cancel();
		GiftResolveRequests().erase(prev);
	}
	const auto weakSession = base::make_weak(&user->session());
	const auto bareUserId = peerToUser(user->id);
	const auto reqId = user->session().api().request(
		MTPpayments_GetUniqueStarGift(MTP_string(slug))
	).done([weakSession, bareUserId, reqKey, slug, setAsStatus, done](
			const MTPpayments_UniqueStarGift &result) {
		GiftResolveRequests().erase(reqKey);
		const auto session = weakSession.get();
		const auto targetUser = session
			? session->data().userLoaded(bareUserId)
			: nullptr;
		if (!targetUser) {
			return;
		}
		const auto &data = result.data();
		targetUser->owner().processUsers(data.vusers());
		targetUser->owner().processChats(data.vchats());
		const auto parsed = Api::FromTL(&targetUser->session(), data.vgift());
		if (!parsed || !parsed->unique) {
			if (done) {
				done(false, QStringLiteral("Не удалось разобрать NFT %1.").arg(slug));
			}
			return;
		}
		auto saved = Data::SavedStarGift{
			.info = *parsed,
		};
		saved.fromId = targetUser->id;
		saved.date = base::unixtime::now();
		saved.giftNum = parsed->unique->number;
		saved.pinned = true;
		saved.mine = targetUser->isSelf();
		const auto displayName = Data::UniqueGiftName(*parsed->unique);
		AddCustomGift(targetUser, std::move(saved), setAsStatus);
		if (done) {
			done(true, setAsStatus
				? QStringLiteral("NFT %1 добавлен и установлен как статус.")
					.arg(displayName)
				: QStringLiteral("NFT %1 добавлен в профиль.").arg(displayName));
		}
	}).fail([reqKey, slug, done](const MTP::Error &error) {
		GiftResolveRequests().erase(reqKey);
		if (done) {
			done(false, QStringLiteral("NFT \"%1\" не найден (%2).")
				.arg(slug, error.type()));
		}
	}).send();
	GiftResolveRequests().emplace(reqKey, reqId);
}

DocumentData *FindFallbackGiftDocument(not_null<Main::Session*> session) {
	DocumentData *nonLottieFallback = nullptr;
	const auto pick = [&](DocumentData *doc) -> DocumentData* {
		if (!doc || !doc->sticker()) {
			return nullptr;
		}
		if (doc->sticker()->isLottie()) {
			return doc;
		}
		if (!nonLottieFallback) {
			nonLottieFallback = doc;
		}
		return nullptr;
	};
	auto &statuses = session->data().emojiStatuses();
	for (const auto type : {
			Data::EmojiStatuses::Type::Recent,
			Data::EmojiStatuses::Type::Default,
			Data::EmojiStatuses::Type::Colored }) {
		for (const auto &entry : statuses.list(type)) {
			if (entry.documentId) {
				if (const auto doc = pick(session->data().document(entry.documentId))) {
					return doc;
				}
			}
		}
	}
	for (const auto &setEntry : session->data().stickers().sets()) {
		if (!setEntry.second) {
			continue;
		}
		for (const auto doc : setEntry.second->stickers) {
			if (const auto found = pick(doc)) {
				return found;
			}
		}
	}
	for (const auto &[doc, usedCount] : session->data().stickers().getRecentPack()) {
		(void)usedCount;
		if (const auto found = pick(doc)) {
			return found;
		}
	}
	return nonLottieFallback;
}

std::optional<Data::SavedStarGift> CreateSyntheticCustomGift(
		not_null<UserData*> user,
		const QString &title,
		int number,
		DocumentId modelDocId,
		const QColor &centerColor,
		const QColor &edgeColor,
		const QColor &patternColor,
		bool wearAsStatus) {
	auto *doc = modelDocId
		? user->owner().document(modelDocId).get()
		: nullptr;
	if (!doc || !doc->sticker()) {
		doc = FindFallbackGiftDocument(&user->session());
	}
	if (!doc) {
		return std::nullopt;
	}
	const auto collectibleId = gSyntheticCollectibleId.fetch_add(
		1,
		std::memory_order_relaxed);
	const auto cleanTitle = title.trimmed().isEmpty()
		? QStringLiteral("Xenon Collector")
		: title.trimmed();
	const auto giftNumber = std::max(1, number);

	auto unique = std::make_shared<Data::UniqueGift>(Data::UniqueGift{
		.id = collectibleId,
		.initialGiftId = collectibleId,
		.slug = QStringLiteral("xenon-local-%1").arg(collectibleId),
		.title = cleanTitle,
		.ownerName = user->name(),
		.ownerId = user->id,
		.number = giftNumber,
		.model = Data::UniqueGiftModel{ { cleanTitle, 1 }, doc },
		.pattern = Data::UniqueGiftPattern{ { QStringLiteral("Xenon"), 1 }, doc },
		.backdrop = Data::UniqueGiftBackdrop{
			{ QStringLiteral("Obsidian Crimson"), 1 },
			centerColor,
			edgeColor,
			patternColor,
			QColor(255, 240, 244),
		},
	});

	auto saved = Data::SavedStarGift{
		.info = Data::StarGift{
			.id = collectibleId,
			.unique = unique,
			.document = doc,
		},
	};
	saved.fromId = user->id;
	saved.date = base::unixtime::now();
	saved.giftNum = giftNumber;
	saved.pinned = true;
	saved.mine = user->isSelf();
	AddCustomGift(user, saved, wearAsStatus);
	return saved;
}

bool IsApplyingOverride() {
	return gApplyingDepth > 0;
}

bool InterceptServerName(
		not_null<UserData*> user,
		const QString &newFirstName,
		const QString &newLastName,
		const QString &newPhoneName,
		const QString &newUsername) {
	if (IsApplyingOverride() || !PeerMaybeOverridden(user->id)) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &user->session(), user->id });
	if (it == ProfileMap().end()) {
		return false;
	}
	auto &entry = it->second;
	EnsureSnapshotCapturedLocked(entry, user);
	const bool changeName = !newFirstName.isEmpty() || !newLastName.isEmpty();
	if (changeName) {
		if (newFirstName.trimmed().isEmpty()) {
			entry.original.firstName = newLastName;
			entry.original.lastName = QString();
		} else {
			entry.original.firstName = newFirstName;
			entry.original.lastName = newLastName;
		}
	}
	entry.original.nameOrPhone = newPhoneName;
	entry.original.username = newUsername;
	return EntryMakesPeerInaccessible(user, entry)
		|| entry.firstName.has_value()
		|| entry.lastName.has_value();
}

bool InterceptServerPhone(
		not_null<UserData*> user,
		const QString &newPhone) {
	if (IsApplyingOverride() || !PeerMaybeOverridden(user->id)) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &user->session(), user->id });
	if (it == ProfileMap().end()) {
		return false;
	}
	auto &entry = it->second;
	EnsureSnapshotCapturedLocked(entry, user);
	entry.original.phone = newPhone;
	return EntryMakesPeerInaccessible(user, entry) || entry.anonymousPhone.has_value();
}

bool InterceptServerUsernames(
		not_null<UserData*> user,
		const Data::Usernames &newUsernames) {
	if (IsApplyingOverride() || !PeerMaybeOverridden(user->id)) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &user->session(), user->id });
	if (it == ProfileMap().end()) {
		return false;
	}
	auto &entry = it->second;
	EnsureSnapshotCapturedLocked(entry, user);
	entry.original.usernames = newUsernames;
	return EntryMakesPeerInaccessible(user, entry) || entry.nftUsernames.has_value();
}

UserDataFlags FilterServerFlags(
		not_null<UserData*> user,
		UserDataFlags which) {
	if (IsApplyingOverride() || !PeerMaybeOverridden(user->id)) {
		return which;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &user->session(), user->id });
	if (it == ProfileMap().end()) {
		return which;
	}
	auto &entry = it->second;
	EnsureSnapshotCapturedLocked(entry, user);
	const auto prevOrig = entry.original.flags;
	auto nextOrig = which;
	const auto preserveFlag = [&](std::optional<bool> opt, UserDataFlag flag) {
		if (opt.has_value()) {
			nextOrig = (nextOrig & ~flag) | (prevOrig & flag);
		}
	};
	preserveFlag(entry.deleted, UserDataFlag::Deleted);
	preserveFlag(entry.premium, UserDataFlag::Premium);
	preserveFlag(entry.verified, UserDataFlag::Verified);
	preserveFlag(entry.scam, UserDataFlag::Scam);
	preserveFlag(entry.fake, UserDataFlag::Fake);
	entry.original.flags = nextOrig;
	const auto hideFrozenIdentity = entry.frozen.value_or(false)
		&& (!user->isSelf() || !entry.selfKeepIdentity.value_or(false));
	const auto isInaccessible = entry.deleted.value_or(false) || hideFrozenIdentity;
	if (entry.deleted.has_value() || hideFrozenIdentity) {
		if (isInaccessible) {
			which |= UserDataFlag::Deleted;
		} else {
			which &= ~UserDataFlag::Deleted;
		}
	}
	const auto applyFlag = [&](std::optional<bool> opt, UserDataFlag flag) {
		if (opt.has_value()) {
			if (*opt) {
				which |= flag;
			} else {
				which &= ~flag;
			}
		}
	};
	if (isInaccessible) {
		which &= ~(UserDataFlag::Verified
			| UserDataFlag::Scam
			| UserDataFlag::Fake
			| UserDataFlag::Premium
			| UserDataFlag::Support
			| UserDataFlag::BotInlineGeo
			| UserDataFlag::RequiresPremiumToWrite
			| UserDataFlag::HasRequirePremiumToWrite
			| UserDataFlag::HasStarsPerMessage
			| UserDataFlag::StoriesHidden
			| UserDataFlag::PersonalPhoto);
	} else {
		applyFlag(entry.premium, UserDataFlag::Premium);
		applyFlag(entry.verified, UserDataFlag::Verified);
		applyFlag(entry.scam, UserDataFlag::Scam);
		applyFlag(entry.fake, UserDataFlag::Fake);
	}
	return which;
}

bool InterceptServerPersonalChannel(
		not_null<UserData*> user,
		ChannelId channelId,
		MsgId messageId) {
	if (IsApplyingOverride() || !PeerMaybeOverridden(user->id)) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &user->session(), user->id });
	if (it == ProfileMap().end()) {
		return false;
	}
	auto &entry = it->second;
	EnsureSnapshotCapturedLocked(entry, user);
	entry.original.personalChannelId = channelId;
	entry.original.personalChannelMessageId = messageId;
	return EntryMakesPeerInaccessible(user, entry) || entry.personalChannelId.has_value();
}

bool InterceptServerAbout(
		not_null<PeerData*> peer,
		const QString &newAbout) {
	if (IsApplyingOverride() || !PeerMaybeOverridden(peer->id)) {
		return false;
	}
	const auto user = peer->asUser();
	if (!user) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &peer->session(), peer->id });
	if (it == ProfileMap().end()) {
		return false;
	}
	auto &entry = it->second;
	EnsureSnapshotCapturedLocked(entry, user);
	entry.original.about = newAbout;
	return EntryMakesPeerInaccessible(user, entry) || entry.about.has_value();
}

bool InterceptServerEmojiStatus(
		not_null<PeerData*> peer,
		EmojiStatusId emojiStatusId) {
	if (IsApplyingOverride() || !PeerMaybeOverridden(peer->id)) {
		return false;
	}
	const auto user = peer->asUser();
	if (!user) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &peer->session(), peer->id });
	if (it == ProfileMap().end()) {
		return false;
	}
	auto &entry = it->second;
	EnsureSnapshotCapturedLocked(entry, user);
	entry.original.emojiStatusId = emojiStatusId;
	return EntryMakesPeerInaccessible(user, entry) || entry.emojiStatusId.has_value();
}

bool InterceptServerBotVerifyDetails(
		not_null<UserData*> user,
		const Ui::BotVerifyDetails &details) {
	if (IsApplyingOverride() || !PeerMaybeOverridden(user->id)) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &user->session(), user->id });
	if (it == ProfileMap().end()) {
		return false;
	}
	auto &entry = it->second;
	EnsureSnapshotCapturedLocked(entry, user);
	if (details) {
		entry.original.botVerifyDetails = details;
	} else {
		entry.original.botVerifyDetails.reset();
	}
	return EntryMakesPeerInaccessible(user, entry) || entry.botVerifyDetails.has_value();
}

bool InterceptServerBotVerifyIcon(
		not_null<UserData*> user,
		DocumentId iconId) {
	if (IsApplyingOverride() || !PeerMaybeOverridden(user->id)) {
		return false;
	}
	QMutexLocker lock(&ProfileMutex());
	const auto it = ProfileMap().find({ &user->session(), user->id });
	if (it == ProfileMap().end()) {
		return false;
	}
	auto &entry = it->second;
	EnsureSnapshotCapturedLocked(entry, user);
	if (!iconId) {
		entry.original.botVerifyDetails.reset();
	} else {
		auto info = entry.original.botVerifyDetails.value_or(Ui::BotVerifyDetails());
		info.iconId = iconId;
		entry.original.botVerifyDetails = std::move(info);
	}
	return EntryMakesPeerInaccessible(user, entry) || entry.botVerifyDetails.has_value();
}

void UnregisterSession(not_null<Main::Session*> session) {
	QMutexLocker lock(&ProfileMutex());
	auto &entries = ProfileMap();
	for (auto it = entries.begin(); it != entries.end();) {
		if (it->first.session == session) {
			it = entries.erase(it);
		} else {
			++it;
		}
	}
	RebuildOverrideBloomLocked();
	auto &vcache = VerifyIconCache();
	for (auto it = vcache.begin(); it != vcache.end();) {
		if (it->first.first == session) {
			it = vcache.erase(it);
		} else {
			++it;
		}
	}
	SnowflakeStatusCache().erase(session.get());
	PrewarmedSessions().erase(session.get());
}

} // namespace Xenongram

#include "xenongram/xenongram_rent_checker_impl.inc"
