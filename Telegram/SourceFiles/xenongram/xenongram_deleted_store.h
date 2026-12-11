/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include <QtCore/QRect>
#include <QtCore/QRectF>
#include <QtGui/QColor>

#include <functional>

class History;
class HistoryItem;
class Painter;
class QPainter;

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace Xenongram {

// Persistent Anti-Delete settings.
[[nodiscard]] bool AntiDeleteEnabled();
void SetAntiDeleteEnabled(bool enabled);

[[nodiscard]] bool AntiDeleteSelfEnabled();
void SetAntiDeleteSelfEnabled(bool enabled);

// 75% transparency by default => 0.25 render opacity.
[[nodiscard]] int DeletedTransparencyPercent();
void SetDeletedTransparencyPercent(int percent);

[[nodiscard]] qreal DeletedOpacityForPercent(int transparencyPercent);
[[nodiscard]] qreal DeletedRenderOpacityForItem(not_null<const HistoryItem*> item);

// Interception and lifecycle management.
[[nodiscard]] bool ShouldPreserveDeletedItem(not_null<const HistoryItem*> item);
bool MarkItemDeletedByServer(not_null<HistoryItem*> item, bool force = false);
void PermanentlyEraseDeletedItem(not_null<HistoryItem*> item);

void EnsureDeletedMessagesLoaded(
	not_null<History*> history,
	TimeId firstDate,
	TimeId lastDate,
	const std::function<void(not_null<HistoryItem*>)> &insertToBlocks);
void ForgetDeletedItem(not_null<const HistoryItem*> item);
void EraseDeletedForHistory(not_null<History*> history);
void UnregisterDeletedSession(not_null<Main::Session*> session);

[[nodiscard]] int PreservedDeletedCount();
void ClearAllPreservedDeleted();

void ShowAntiDeleteSettingsBox(not_null<Window::SessionController*> controller);

// Rendering helpers: crisp vector trash icon + single-pass ghost compositing.
void PaintDeletedTrashIcon(
	QPainter &p,
	const QRectF &rect,
	const QColor &tint);

void PaintDeletedComposite(
	Painter &p,
	const QRect &localBounds,
	qreal opacity,
	Fn<void(Painter&, const QRect&)> drawContent);

void TrimDeletedCompositeScratch();

} // namespace Xenongram
