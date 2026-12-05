/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

class UserData;

namespace Window {
class SessionController;
} // namespace Window

namespace Xenongram {

void ShowLocalProfileBox(
	not_null<Window::SessionController*> controller,
	not_null<UserData*> user);

} // namespace Xenongram
