/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_settings.h"

#include "rpl/event_stream.h"
#include "xenongram/rust_core/xenongram_rust.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>

#include <algorithm>
#include <atomic>

namespace Xenongram::Settings {
namespace {

QMutex gPathMutex;
QString gWorkingDir;
QString gSettingsBinPath;
QString gLegacySettingsJsonPath;
QString gMsStorePath;
QString gSavedTtlDir;
QSet<QString> gSavedTtlKeys;
std::atomic<uint32_t> gMsUnsavedWrites{ 0 };

rpl::event_stream<> &SettingsStream() {
	static rpl::event_stream<> s;
	return s;
}

rpl::event_stream<> &TimeFormatStream() {
	static rpl::event_stream<> s;
	return s;
}

rpl::event_stream<> &GhostStream() {
	static rpl::event_stream<> s;
	return s;
}

void EnsurePathsLocked() {
	if (!gSettingsBinPath.isEmpty()) {
		return;
	}
	const auto base = gWorkingDir.isEmpty() ? QDir::currentPath() : gWorkingDir;
	const auto tdata = QDir(base).filePath(QStringLiteral("tdata"));
	QDir().mkpath(tdata);
	gSettingsBinPath = QDir(tdata).filePath(QStringLiteral("xenongram_settings.bin"));
	gLegacySettingsJsonPath = QDir(tdata).filePath(QStringLiteral("xenongram_settings.json"));
	gMsStorePath = QDir(tdata).filePath(QStringLiteral("xenongram_ms.bin"));
	gSavedTtlDir = QDir(tdata).filePath(QStringLiteral("xenongram_saved_ttl"));
}

} // namespace

void Load(const QString &workingDir) {
	QString binPath;
	QString legacyJsonPath;
	QString msPath;
	{
		QMutexLocker lock(&gPathMutex);
		gWorkingDir = workingDir;
		gSettingsBinPath.clear();
		EnsurePathsLocked();
		binPath = gSettingsBinPath;
		legacyJsonPath = gLegacySettingsJsonPath;
		msPath = gMsStorePath;
	}

	if (!msPath.isEmpty()) {
		const auto utf8 = msPath.toUtf8();
		xg_ms_store_load(utf8.constData());
	}

	const QByteArray binUtf8 = binPath.toUtf8();
	const bool loadedBin = !binUtf8.isEmpty() && xg_settings_load(binUtf8.constData());

	// Seamless one-time migration from legacy JSON settings into Rust XGS1 binary store.
	if (!loadedBin && !legacyJsonPath.isEmpty()) {
		QFile file(legacyJsonPath);
		if (file.open(QIODevice::ReadOnly)) {
			const auto doc = QJsonDocument::fromJson(file.readAll());
			if (doc.isObject()) {
				const auto obj = doc.object();
				if (obj.contains(QStringLiteral("ghostDontReadMessages"))) {
					xg_cfg_set_ghost_dont_read(
						obj.value(QStringLiteral("ghostDontReadMessages")).toBool(false));
				}
				if (obj.contains(QStringLiteral("ghostAlwaysOffline"))) {
					xg_cfg_set_ghost_always_offline(
						obj.value(QStringLiteral("ghostAlwaysOffline")).toBool(false));
				}
				if (obj.contains(QStringLiteral("ghostHideTyping"))) {
					xg_cfg_set_ghost_hide_typing(
						obj.value(QStringLiteral("ghostHideTyping")).toBool(false));
				}
				if (obj.contains(QStringLiteral("saveSelfDestructMedia"))) {
					xg_cfg_set_save_self_destruct(
						obj.value(QStringLiteral("saveSelfDestructMedia")).toBool(true));
				}
				if (obj.contains(QStringLiteral("bypassNoForwards"))) {
					xg_cfg_set_bypass_no_forwards(
						obj.value(QStringLiteral("bypassNoForwards")).toBool(true));
				}
				if (obj.contains(QStringLiteral("timeDisplayMode"))) {
					xg_cfg_set_time_mode(
						int32_t(obj.value(QStringLiteral("timeDisplayMode")).toInt(1)));
				}
				Save();
			}
		}
	}
}

void Save() {
	QString binPath;
	{
		QMutexLocker lock(&gPathMutex);
		EnsurePathsLocked();
		binPath = gSettingsBinPath;
	}
	if (!binPath.isEmpty()) {
		const auto utf8 = binPath.toUtf8();
		xg_settings_save(utf8.constData());
	}
}

void FlushOnExit() {
	Save();
	QString msPath;
	{
		QMutexLocker lock(&gPathMutex);
		EnsurePathsLocked();
		msPath = gMsStorePath;
	}
	if (!msPath.isEmpty()) {
		const auto utf8 = msPath.toUtf8();
		xg_ms_store_save(utf8.constData());
	}
}

QString WorkingDir() {
	QMutexLocker lock(&gPathMutex);
	return gWorkingDir;
}

QString SavedTtlMediaDir() {
	QMutexLocker lock(&gPathMutex);
	EnsurePathsLocked();
	QDir().mkpath(gSavedTtlDir);
	return gSavedTtlDir;
}

bool GhostDontReadMessages() noexcept {
	return xg_cfg_ghost_dont_read();
}

void SetGhostDontReadMessages(bool enabled, bool persist) {
	if (!xg_cfg_set_ghost_dont_read(enabled)) {
		return;
	}
	if (persist) {
		Save();
	}
	GhostStream().fire({});
	SettingsStream().fire({});
}

bool GhostAlwaysOffline() noexcept {
	return xg_cfg_ghost_always_offline();
}

void SetGhostAlwaysOffline(bool enabled, bool persist) {
	if (!xg_cfg_set_ghost_always_offline(enabled)) {
		return;
	}
	if (persist) {
		Save();
	}
	GhostStream().fire({});
	SettingsStream().fire({});
}

bool GhostHideTyping() noexcept {
	return xg_cfg_ghost_hide_typing();
}

void SetGhostHideTyping(bool enabled, bool persist) {
	if (!xg_cfg_set_ghost_hide_typing(enabled)) {
		return;
	}
	if (persist) {
		Save();
	}
	GhostStream().fire({});
	SettingsStream().fire({});
}

bool GhostAnyEnabled() noexcept {
	return GhostDontReadMessages() || GhostAlwaysOffline() || GhostHideTyping();
}

bool GhostAllEnabled() noexcept {
	return GhostDontReadMessages() && GhostAlwaysOffline() && GhostHideTyping();
}

void SetGhostAllEnabled(bool enabled, bool persist) {
	const bool c1 = xg_cfg_set_ghost_dont_read(enabled);
	const bool c2 = xg_cfg_set_ghost_always_offline(enabled);
	const bool c3 = xg_cfg_set_ghost_hide_typing(enabled);
	if (!(c1 || c2 || c3)) {
		return;
	}
	if (persist) {
		Save();
	}
	GhostStream().fire({});
	SettingsStream().fire({});
}

bool SaveSelfDestructMedia() noexcept {
	return xg_cfg_save_self_destruct();
}

void SetSaveSelfDestructMedia(bool enabled, bool persist) {
	if (!xg_cfg_set_save_self_destruct(enabled)) {
		return;
	}
	if (persist) {
		Save();
	}
	SettingsStream().fire({});
}

bool BypassNoForwards() noexcept {
	return xg_cfg_bypass_no_forwards();
}

void SetBypassNoForwards(bool enabled, bool persist) {
	if (!xg_cfg_set_bypass_no_forwards(enabled)) {
		return;
	}
	if (persist) {
		Save();
	}
	SettingsStream().fire({});
}

TimeFormatMode TimeDisplayMode() noexcept {
	return static_cast<TimeFormatMode>(
		std::clamp(int(xg_cfg_time_mode()), 0, 2));
}

void SetTimeDisplayMode(TimeFormatMode mode, bool persist) {
	const auto val = int32_t(std::clamp(int(mode), 0, 2));
	if (!xg_cfg_set_time_mode(val)) {
		return;
	}
	if (persist) {
		Save();
	}
	TimeFormatStream().fire({});
	SettingsStream().fire({});
}

rpl::producer<> SettingsChanges() {
	return SettingsStream().events();
}

rpl::producer<> TimeFormatChanges() {
	return TimeFormatStream().events();
}

rpl::producer<> GhostModeChanges() {
	return GhostStream().events();
}

int16_t CaptureLiveMessageMs(uint64_t peerId, int64_t msgId) {
	if (peerId == 0 || msgId == 0) {
		return -1;
	}
	const auto ms = uint16_t(QDateTime::currentMSecsSinceEpoch() % 1000);
	xg_ms_store_put(peerId, msgId, ms);
	if ((gMsUnsavedWrites.fetch_add(1, std::memory_order_relaxed) & 31u) == 31u) {
		QString msPath;
		{
			QMutexLocker lock(&gPathMutex);
			EnsurePathsLocked();
			msPath = gMsStorePath;
		}
		if (!msPath.isEmpty()) {
			const auto utf8 = msPath.toUtf8();
			xg_ms_store_save(utf8.constData());
		}
	}
	return int16_t(ms);
}

int16_t LookupMessageMs(uint64_t peerId, int64_t msgId) {
	if (peerId == 0 || msgId == 0) {
		return -1;
	}
	const auto found = xg_ms_store_get(peerId, msgId);
	return (found >= 0 && found < 1000) ? int16_t(found) : int16_t(-1);
}

void RekeyMessageMs(uint64_t peerId, int64_t oldMsgId, int64_t newMsgId) {
	if (peerId == 0 || oldMsgId == 0 || newMsgId == 0 || oldMsgId == newMsgId) {
		return;
	}
	xg_ms_store_rekey(peerId, oldMsgId, newMsgId);
}

bool SaveTtlMediaBytes(
		uint64_t peerId,
		int64_t msgId,
		const QString &extension,
		const QByteArray &bytes) {
	if (!SaveSelfDestructMedia() || bytes.isEmpty() || peerId == 0 || msgId == 0) {
		return false;
	}
	const auto ext = extension.isEmpty() ? QStringLiteral("bin") : extension.toLower();
	const auto key = QStringLiteral("%1_%2.%3").arg(peerId).arg(msgId).arg(ext);
	QString outPath;
	{
		QMutexLocker lock(&gPathMutex);
		if (gSavedTtlKeys.contains(key)) {
			return true;
		}
		EnsurePathsLocked();
		QDir().mkpath(gSavedTtlDir);
		outPath = QDir(gSavedTtlDir).filePath(QStringLiteral("ttl_%1").arg(key));
		if (QFileInfo::exists(outPath)) {
			gSavedTtlKeys.insert(key);
			return true;
		}
		gSavedTtlKeys.insert(key);
	}
	QSaveFile file(outPath);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		return false;
	}
	file.write(bytes);
	return file.commit();
}

bool SaveTtlMediaImage(
		uint64_t peerId,
		int64_t msgId,
		const QImage &image) {
	if (!SaveSelfDestructMedia() || image.isNull() || peerId == 0 || msgId == 0) {
		return false;
	}
	const auto key = QStringLiteral("%1_%2.png").arg(peerId).arg(msgId);
	QString outPath;
	{
		QMutexLocker lock(&gPathMutex);
		if (gSavedTtlKeys.contains(key)) {
			return true;
		}
		EnsurePathsLocked();
		QDir().mkpath(gSavedTtlDir);
		outPath = QDir(gSavedTtlDir).filePath(QStringLiteral("ttl_%1").arg(key));
		if (QFileInfo::exists(outPath)) {
			gSavedTtlKeys.insert(key);
			return true;
		}
		gSavedTtlKeys.insert(key);
	}
	return image.save(outPath, "PNG");
}

int CountSavedTtlFiles() {
	const auto dir = SavedTtlMediaDir();
	return int(QDir(dir).entryList(QDir::Files | QDir::NoDotAndDotDot).size());
}

} // namespace Xenongram::Settings
