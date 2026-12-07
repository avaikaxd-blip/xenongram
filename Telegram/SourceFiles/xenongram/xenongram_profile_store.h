/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include "data/data_peer_id.h"
#include "data/data_star_gift.h"
#include "data/data_user.h"
#include "data/data_user_names.h"
#include "ui/unread_badge.h"

#include <QtCore/QString>
#include <QtGui/QColor>
#include <QtGui/QImage>

#include <memory>
#include <optional>
#include <vector>

class DocumentData;
class PeerData;
class UserData;

namespace Main {
class Session;
} // namespace Main

namespace Xenongram {

struct OriginalProfileSnapshot {
	bool captured = false;
	QString firstName;
	QString lastName;
	QString nameOrPhone;
	QString username;
	Data::Usernames usernames;
	QString phone;
	QString about;
	UserDataFlags flags;
	EmojiStatusId emojiStatusId;
	ChannelId personalChannelId = 0;
	MsgId personalChannelMessageId = 0;
	std::optional<Ui::BotVerifyDetails> botVerifyDetails;
};

struct LocalProfileOverride {
	std::optional<bool> frozen;
	std::optional<bool> deleted;
	std::optional<bool> selfKeepIdentity;
	std::optional<int> freezeAppealDays;
	std::optional<bool> verified;
	std::optional<Ui::BotVerifyDetails> botVerifyDetails;
	std::optional<bool> scam;
	std::optional<bool> fake;
	std::optional<QString> firstName;
	std::optional<QString> lastName;
	std::optional<QString> about;
	std::optional<QString> anonymousPhone;
	std::optional<std::vector<QString>> nftUsernames;
	std::optional<bool> premium;
	std::optional<ChannelId> personalChannelId;
	MsgId personalChannelMessageId = 0;
	std::optional<EmojiStatusId> emojiStatusId;
	std::shared_ptr<QImage> customAvatar;
	uint64 customAvatarRevision = 0;
	std::vector<Data::SavedStarGift> customGifts;
	OriginalProfileSnapshot original;

	[[nodiscard]] bool hasAnyOverride() const;
};

[[nodiscard]] bool HasProfileOverride(not_null<const PeerData*> peer);
[[nodiscard]] std::optional<LocalProfileOverride> GetProfileOverride(
	not_null<const PeerData*> peer);

[[nodiscard]] bool IsPeerLocallyFrozen(not_null<const PeerData*> peer);
[[nodiscard]] bool IsSelfLocallyFrozen(not_null<const Main::Session*> session);
[[nodiscard]] int SelfFreezeAppealDays(not_null<const Main::Session*> session);
[[nodiscard]] bool IsPeerLocallyDeleted(not_null<const PeerData*> peer);
[[nodiscard]] bool IsPeerLocallyInaccessible(not_null<const PeerData*> peer);

[[nodiscard]] std::shared_ptr<QImage> CustomAvatarImage(
	not_null<const PeerData*> peer,
	uint64 *revisionOut = nullptr);

[[nodiscard]] std::vector<Data::SavedStarGift> CustomGifts(
	not_null<const PeerData*> peer);
[[nodiscard]] int CustomGiftsCount(not_null<const PeerData*> peer);

void SetFrozenOverride(not_null<UserData*> user, std::optional<bool> frozen);
void SetSelfKeepIdentityOverride(
	not_null<UserData*> user,
	std::optional<bool> keepIdentity);
void SetDeletedOverride(
	not_null<UserData*> user,
	std::optional<bool> deleted);
void SetAccountStateOverride(
	not_null<UserData*> user,
	std::optional<bool> frozen,
	std::optional<bool> deleted);
void SetFreezeAppealDaysOverride(
	not_null<UserData*> user,
	std::optional<int> days);
void SetVerifiedOverride(
	not_null<UserData*> user,
	std::optional<bool> verified);
void SetBotVerifyOverride(
	not_null<UserData*> user,
	std::optional<Ui::BotVerifyDetails> details);

[[nodiscard]] QString FormatTelegramOfficialVerifyText();
[[nodiscard]] QString FormatOrganizationVerifyText(const QString &organization);
[[nodiscard]] QString FormatScamWarningText(bool isChannel = false);
[[nodiscard]] QString FormatFakeWarningText(bool isChannel = false);

// Resolve Telegram's own official animated ❄️ emoji DocumentId (from EmojiPack / @cold).
[[nodiscard]] DocumentId ResolveTelegramSnowflakeDocumentId(
	not_null<Main::Session*> session);
void FetchTelegramSnowflakeDocumentId(
	not_null<Main::Session*> session,
	Fn<void(DocumentId)> done);

// Resolve a real Telegram server-side bot_verification_icon DocumentId from any @username
// (e.g. @monk for Telegram Official, @cold for Hold organization, @fragment, etc.) or numeric ID.
void ResolveBotVerifyIconFromUsername(
	not_null<Main::Session*> session,
	const QString &usernameOrId,
	Fn<void(DocumentId iconId, QString error)> done);
void PrewarmOfficialVerifyIcons(not_null<Main::Session*> session);
void SetScamOverride(not_null<UserData*> user, std::optional<bool> scam);
void SetFakeOverride(not_null<UserData*> user, std::optional<bool> fake);
void SetScamFakeOverride(
	not_null<UserData*> user,
	std::optional<bool> scam,
	std::optional<bool> fake);
void SetNameOverride(
	not_null<UserData*> user,
	std::optional<QString> firstName,
	std::optional<QString> lastName);
void SetAboutOverride(
	not_null<UserData*> user,
	std::optional<QString> about);
void SetAnonymousPhoneOverride(
	not_null<UserData*> user,
	std::optional<QString> phone);
void SetNftUsernamesOverride(
	not_null<UserData*> user,
	std::optional<std::vector<QString>> handles);
void SetPremiumOverride(
	not_null<UserData*> user,
	std::optional<bool> premium);
void SetPersonalChannelOverride(
	not_null<UserData*> user,
	std::optional<ChannelId> channelId,
	MsgId messageId = 0);
void SetEmojiStatusOverride(
	not_null<UserData*> user,
	std::optional<EmojiStatusId> statusId);

void SetCustomAvatar(not_null<UserData*> user, QImage avatar);
void ClearCustomAvatar(not_null<UserData*> user);

void AddCustomGift(
	not_null<UserData*> user,
	Data::SavedStarGift gift,
	bool wearAsStatus = false);
void RemoveCustomGift(not_null<UserData*> user, uint64 giftId);
void ClearAllCustomGifts(not_null<UserData*> user);

void ResetProfileOverride(not_null<UserData*> user);

void ResolvePersonalChannel(
	not_null<UserData*> user,
	const QString &usernameOrLink,
	Fn<void(bool ok, QString message)> done);

void AddNftGiftFromLinkOrSlug(
	not_null<UserData*> user,
	const QString &linkOrSlug,
	bool setAsStatus,
	Fn<void(bool ok, QString message)> done);

[[nodiscard]] DocumentData *FindFallbackGiftDocument(
	not_null<Main::Session*> session);

[[nodiscard]] std::optional<Data::SavedStarGift> CreateSyntheticCustomGift(
	not_null<UserData*> user,
	const QString &title,
	int number,
	DocumentId modelDocId,
	const QColor &centerColor,
	const QColor &edgeColor,
	const QColor &patternColor,
	bool wearAsStatus);

[[nodiscard]] bool IsApplyingOverride();

bool InterceptServerName(
	not_null<UserData*> user,
	const QString &newFirstName,
	const QString &newLastName,
	const QString &newPhoneName,
	const QString &newUsername);
bool InterceptServerPhone(
	not_null<UserData*> user,
	const QString &newPhone);
bool InterceptServerUsernames(
	not_null<UserData*> user,
	const Data::Usernames &newUsernames);
UserDataFlags FilterServerFlags(
	not_null<UserData*> user,
	UserDataFlags which);
bool InterceptServerPersonalChannel(
	not_null<UserData*> user,
	ChannelId channelId,
	MsgId messageId);
bool InterceptServerAbout(
	not_null<PeerData*> peer,
	const QString &newAbout);
bool InterceptServerEmojiStatus(
	not_null<PeerData*> peer,
	EmojiStatusId emojiStatusId);
bool InterceptServerBotVerifyDetails(
	not_null<UserData*> user,
	const Ui::BotVerifyDetails &details);
bool InterceptServerBotVerifyIcon(
	not_null<UserData*> user,
	DocumentId iconId);

void UnregisterSession(not_null<Main::Session*> session);

} // namespace Xenongram
