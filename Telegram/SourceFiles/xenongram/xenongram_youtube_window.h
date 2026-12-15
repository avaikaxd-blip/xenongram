/*
This file is part of Xenongram (based on Telegram Desktop).
Standalone optimized YouTube desktop window with persistent Google Sign-In.
*/
#pragma once

#include "base/basic_types.h"

namespace style {
struct SettingsButton;
} // namespace style

namespace Ui {
class AbstractButton;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Xenongram {

void ShowYouTubeWindow(Window::SessionController *controller);
void CloseYouTubeWindow();

// Paints the vibrant red YouTube logo + white play triangle aligned to st.iconLeft.
void AttachYouTubeLogoIcon(
	not_null<Ui::AbstractButton*> button,
	const style::SettingsButton &st);

} // namespace Xenongram
