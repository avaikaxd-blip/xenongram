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

std::atomic<bool> gGhostDontRead{ false };
std::atomic<bool> gGhostAlwaysOffline{ false };
std::atomic<bool> gGhostHideTyping{ false };
std::atomic<bool> gSaveSelfDestruct{ true };
std::atomic<bool> gBypassNoForwards{ true };
std::atomic<int> gTimeMode{ int(TimeFormatMode::Seconds) };

QMutex gPathMutex;
QString gWorkingDir;
QString gSettingsPath;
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
	if (!gSettingsPath.isEmpty()) {
		return;
	}
	const auto base = gWorkingDir.isEmpty() ? QDir::currentPath() : gWorkingDir;
	const auto tdata = QDir(base).filePath(QStringLiteral("tdata"));
	QDir().mkpath(tdata);
	gSettingsPath = QDir(tdata).filePath(QStringLiteral("xenongram_settings.json"));
	gMsStorePath = QDir(tdata).filePath(QStringLiteral("xenongram_ms.bin"));
	gSavedTtlDir = QDir(tdata).filePath(QStringLiteral("xenongram_saved_ttl"));
}

} // namespace

void Load(const QString &workingDir) {
	QString settingsPath;
	QString msPath;
	{
		QMutexLocker lock(&gPathMutex);
		gWorkingDir = workingDir;
		gSettingsPath.clear();
		EnsurePathsLocked();
		settingsPath = gSettingsPath;
		msPath = gMsStorePath;
	}

	if (!msPath.isEmpty()) {
		const auto utf8 = msPath.toUtf8();
		xg_ms_store_load(utf8.constData());
	}

	QFile file(settingsPath);
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(file.readAll());
	if (!doc.isObject()) {
		return;
	}
	const auto obj = doc.object();
	if (obj.contains(QStringLiteral("ghostDontReadMessages"))) {
		gGhostDontRead.store(
			obj.value(QStringLiteral("ghostDontReadMessages")).toBool(false),
			std::memory_order_release);
	}
	if (obj.contains(QStringLiteral("ghostAlwaysOffline"))) {
		gGhostAlwaysOffline.store(
			obj.value(QStringLiteral("ghostAlwaysOffline")).toBool(false),
			std::memory_order_release);
	}
	if (obj.contains(QStringLiteral("ghostHideTyping"))) {
		gGhostHideTyping.store(
			obj.value(QStringLiteral("ghostHideTyping")).toBool(false),
			std::memory_order_release);
	}
	if (obj.contains(QStringLiteral("saveSelfDestructMedia"))) {
		gSaveSelfDestruct.store(
			obj.value(QStringLiteral("saveSelfDestructMedia")).toBool(true),
			std::memory_order_release);
	}
	if (obj.contains(QStringLiteral("bypassNoForwards"))) {
		gBypassNoForwards.store(
			obj.value(QStringLiteral("bypassNoForwards")).toBool(true),
			std::memory_order_release);
	}
	if (obj.contains(QStringLiteral("timeDisplayMode"))) {
		const auto raw = std::clamp(
			obj.value(QStringLiteral("timeDisplayMode")).toInt(1),
			0,
			2);
		gTimeMode.store(raw, std::memory_order_release);
	}
}

void Save() {
	QString settingsPath;
	{
		QMutexLocker lock(&gPathMutex);
		EnsurePathsLocked();
		settingsPath = gSettingsPath;
	}
	QJsonObject obj;
	obj.insert(QStringLiteral("ghostDontReadMessages"), GhostDontReadMessages());
	obj.insert(QStringLiteral("ghostAlwaysOffline"), GhostAlwaysOffline());
	obj.insert(QStringLiteral("ghostHideTyping"), GhostHideTyping());
	obj.insert(QStringLiteral("saveSelfDestructMedia"), SaveSelfDestructMedia());
	obj.insert(QStringLiteral("bypassNoForwards"), BypassNoForwards());
	obj.insert(QStringLiteral("timeDisplayMode"), int(TimeDisplayMode()));

	QSaveFile file(settingsPath);
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
		file.commit();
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
	return gGhostDontRead.load(std::memory_order_relaxed);
}

void SetGhostDontReadMessages(bool enabled, bool persist) {
	if (gGhostDontRead.exchange(enabled, std::memory_order_acq_rel) == enabled) {
		return;
	}
	if (persist) {
		Save();
	}
	GhostStream().fire({});
	SettingsStream().fire({});
}

bool GhostAlwaysOffline() noexcept {
	return gGhostAlwaysOffline.load(std::memory_order_relaxed);
}

void SetGhostAlwaysOffline(bool enabled, bool persist) {
	if (gGhostAlwaysOffline.exchange(enabled, std::memory_order_acq_rel) == enabled) {
		return;
	}
	if (persist) {
		Save();
	}
	GhostStream().fire({});
	SettingsStream().fire({});
}

bool GhostHideTyping() noexcept {
	return gGhostHideTyping.load(std::memory_order_relaxed);
}

void SetGhostHideTyping(bool enabled, bool persist) {
	if (gGhostHideTyping.exchange(enabled, std::memory_order_acq_rel) == enabled) {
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
	const auto changed =
		(gGhostDontRead.exchange(enabled, std::memory_order_acq_rel) != enabled)
		| (gGhostAlwaysOffline.exchange(enabled, std::memory_order_acq_rel) != enabled)
		| (gGhostHideTyping.exchange(enabled, std::memory_order_acq_rel) != enabled);
	if (!changed) {
		return;
	}
	if (persist) {
		Save();
	}
	GhostStream().fire({});
	SettingsStream().fire({});
}

bool SaveSelfDestructMedia() noexcept {
	return gSaveSelfDestruct.load(std::memory_order_relaxed);
}

void SetSaveSelfDestructMedia(bool enabled, bool persist) {
	if (gSaveSelfDestruct.exchange(enabled, std::memory_order_acq_rel) == enabled) {
		return;
	}
	if (persist) {
		Save();
	}
	SettingsStream().fire({});
}

bool BypassNoForwards() noexcept {
	return gBypassNoForwards.load(std::memory_order_relaxed);
}

void SetBypassNoForwards(bool enabled, bool persist) {
	if (gBypassNoForwards.exchange(enabled, std::memory_order_acq_rel) == enabled) {
		return;
	}
	if (persist) {
		Save();
	}
	SettingsStream().fire({});
}

TimeFormatMode TimeDisplayMode() noexcept {
	return static_cast<TimeFormatMode>(
		std::clamp(gTimeMode.load(std::memory_order_relaxed), 0, 2));
}

void SetTimeDisplayMode(TimeFormatMode mode, bool persist) {
	const auto val = std::clamp(int(mode), 0, 2);
	if (gTimeMode.exchange(val, std::memory_order_acq_rel) == val) {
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
