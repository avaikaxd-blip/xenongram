/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include "xenongram/xenongram_types.h"

#include <QtGui/QImage>
#include <vector>

class History;
class HistoryItem;

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class ChatStyle;
} // namespace Ui

namespace Xenongram {

struct FakeEntry {
	FakeMessageMeta meta;
	QuoteStyle resolvedStyle;
	QImage bgImage;
	double bgLuminance = 0.0;
	bool bgIsBright = false;
	bool animated = false;
	mutable crl::time lastPaintedMs = 0;
	QImage circularAvatar;
};

// Local fake messages (current session only; restored across memory unload).
HistoryItem *CreateLocalFakeMessage(
	not_null<History*> history,
	FakeMessageMeta meta);

void CreateLocalFakeBatch(
	not_null<History*> history,
	const std::vector<FakeTemplateMessage> &messages,
	FullMsgId chatReplyTarget = {});

[[nodiscard]] bool LooksLikeExplicitUsername(const QString &input);
[[nodiscard]] QString ExtractLookupUsername(const QString &input);
void ResolvePeerByUsername(
	not_null<Main::Session*> session,
	const QString &rawUsername,
	Fn<void(PeerData*, QString)> done);
void SearchPeersAsync(
	not_null<Main::Session*> session,
	PeerData *chatPeer,
	const QString &rawQuery,
	Fn<void(std::vector<not_null<PeerData*>>)> done);
void CreateLocalFakeBatchAsync(
	not_null<History*> history,
	std::vector<FakeTemplateMessage> messages,
	FullMsgId chatReplyTarget,
	Fn<void(int createdCount)> done);

HistoryItem *UpdateLocalFakeMessage(
	not_null<HistoryItem*> item,
	FakeMessageMeta updated);

void RemoveLocalFakeMessage(not_null<HistoryItem*> item);

[[nodiscard]] const FakeEntry *FindFakeEntry(not_null<const HistoryItem*> item);
[[nodiscard]] inline bool IsLocalFakeMessage(not_null<const HistoryItem*> item) {
	return FindFakeEntry(item) != nullptr;
}

void DetachLiveFakeItem(not_null<const HistoryItem*> item);
void EraseFakeSessionItem(not_null<const HistoryItem*> item);
void EraseFakeSessionForHistory(not_null<History*> history);
void EnsureFakeMessagesLoaded(not_null<History*> history);

void TouchFakeAnimation(not_null<const HistoryItem*> item);
void NoteFakeItemPainted(not_null<const HistoryItem*> item);
[[nodiscard]] not_null<const Ui::ChatStyle*> ContrastChatStyle(bool lightBubble);

// Persistent batch templates for Panel 2 (saved permanently on disk).
[[nodiscard]] QString FakeTemplatesDir();
[[nodiscard]] std::vector<FakeTemplate> LoadFakeTemplates();
[[nodiscard]] FakeTemplate SaveFakeTemplate(
	const QString &name,
	std::vector<FakeTemplateMessage> messages);
bool DeleteFakeTemplate(const QString &id);

} // namespace Xenongram
