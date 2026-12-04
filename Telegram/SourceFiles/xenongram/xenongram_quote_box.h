/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include "base/basic_types.h"
#include "data/data_msg_id.h"

#include <vector>

namespace Window {
class SessionController;
} // namespace Window

namespace Xenongram {

void ShowQuoteBox(
	not_null<Window::SessionController*> controller,
	std::vector<FullMsgId> itemIds);

} // namespace Xenongram
