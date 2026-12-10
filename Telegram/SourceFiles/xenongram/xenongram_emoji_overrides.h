/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <vector>

namespace Main {
class Session;
} // namespace Main

namespace Xenongram {

struct EmojiOverrideRecord {
	DocumentId documentId = 0;
	QString label;
	qint64 updatedAt = 0;
	int byteSize = 0;
};

[[nodiscard]] bool HasEmojiOverride(DocumentId documentId);
[[nodiscard]] QByteArray GetEmojiOverrideTgs(DocumentId documentId);
[[nodiscard]] QByteArray ResolveEmojiLottieBytes(
	DocumentId documentId,
	const QByteArray &originalData,
	const QString &filepath);

bool SetEmojiOverrideTgs(
	Main::Session *session,
	DocumentId documentId,
	const QByteArray &tgsBytes,
	const QString &label = QString());

bool ClearEmojiOverride(
	Main::Session *session,
	DocumentId documentId);

[[nodiscard]] std::vector<EmojiOverrideRecord> ListEmojiOverrides();

} // namespace Xenongram
