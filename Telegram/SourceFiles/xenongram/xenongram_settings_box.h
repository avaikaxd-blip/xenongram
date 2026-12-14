/*
This file is part of Xenongram (based on Telegram Desktop).
Unified "Настройки Xenongram" hub + Telegram DC1..DC5 Rust Ping Tester modal.
*/
#pragma once

#include "base/basic_types.h"

namespace Window {
class SessionController;
} // namespace Window

namespace Xenongram {

void ShowXenongramSettingsBox(
	not_null<Window::SessionController*> controller,
	int initialTab = 0);

void ShowDcPingBox(not_null<Window::SessionController*> controller);

} // namespace Xenongram
