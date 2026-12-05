/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include "base/basic_types.h"
#include "data/data_msg_id.h"

#include <vector>

class HistoryItem;
class PeerData;

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Xenongram {

void ShowQuoteBox(
	not_null<Window::SessionController*> controller,
	std::vector<FullMsgId> itemIds);

void ShowQuoteBoxForPeer(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	std::vector<FullMsgId> itemIds = {});

void ShowFakeMessageBox(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	FullMsgId sourceItemId = {},
	FullMsgId editingFakeId = {});

void FillChatContextMenuActions(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	PeerData *peer,
	std::vector<FullMsgId> itemIds,
	HistoryItem *targetItem);

} // namespace Xenongram
