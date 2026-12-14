/*
This file is part of Xenongram (based on Telegram Desktop).
Centralized persistent settings for Ghost Mode, Privacy, TTL Saver,
NoForwards Bypass, and Exact Time Display (Seconds / Milliseconds).
*/
#pragma once

#include "rpl/producer.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtGui/QImage>

#include <cstdint>

namespace Xenongram::Settings {

enum class TimeFormatMode : int {
	Normal = 0,       // HH:mm
	Seconds = 1,      // HH:mm:ss
	Milliseconds = 2, // HH:mm:ss.zzz
};

void Load(const QString &workingDir);
void Save();
void FlushOnExit();

[[nodiscard]] QString WorkingDir();
[[nodiscard]] QString SavedTtlMediaDir();

// --- Ghost Mode (atomic lock-free fast-path reads for MTP/UI hot paths) ---
[[nodiscard]] bool GhostDontReadMessages() noexcept;
void SetGhostDontReadMessages(bool enabled, bool persist = true);

[[nodiscard]] bool GhostAlwaysOffline() noexcept;
void SetGhostAlwaysOffline(bool enabled, bool persist = true);

[[nodiscard]] bool GhostHideTyping() noexcept;
void SetGhostHideTyping(bool enabled, bool persist = true);

[[nodiscard]] bool GhostAnyEnabled() noexcept;
[[nodiscard]] bool GhostAllEnabled() noexcept;
void SetGhostAllEnabled(bool enabled, bool persist = true);

// --- Privacy & Restrictions ---
[[nodiscard]] bool SaveSelfDestructMedia() noexcept;
void SetSaveSelfDestructMedia(bool enabled, bool persist = true);

[[nodiscard]] bool BypassNoForwards() noexcept;
void SetBypassNoForwards(bool enabled, bool persist = true);

// --- Exact Message Time ---
[[nodiscard]] TimeFormatMode TimeDisplayMode() noexcept;
void SetTimeDisplayMode(TimeFormatMode mode, bool persist = true);

// --- Change streams ---
[[nodiscard]] rpl::producer<> SettingsChanges();
[[nodiscard]] rpl::producer<> TimeFormatChanges();
[[nodiscard]] rpl::producer<> GhostModeChanges();

// --- Live Message Millisecond Capture (backed by Rust O(1) bounded store) ---
[[nodiscard]] int16_t CaptureLiveMessageMs(uint64_t peerId, int64_t msgId);
[[nodiscard]] int16_t LookupMessageMs(uint64_t peerId, int64_t msgId);
void RekeyMessageMs(uint64_t peerId, int64_t oldMsgId, int64_t newMsgId);

// --- Self-Destruct (TTL / 1-View) Local Media Archiver ---
bool SaveTtlMediaBytes(
	uint64_t peerId,
	int64_t msgId,
	const QString &extension,
	const QByteArray &bytes);
bool SaveTtlMediaImage(
	uint64_t peerId,
	int64_t msgId,
	const QImage &image);
[[nodiscard]] int CountSavedTtlFiles();

} // namespace Xenongram::Settings
