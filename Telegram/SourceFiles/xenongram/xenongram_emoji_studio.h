/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

class DocumentData;

namespace Window {
class SessionController;
} // namespace Window

namespace Xenongram {

void ShowEmojiCreatorBox(
	not_null<Window::SessionController*> controller,
	DocumentData *initialEmoji = nullptr);

} // namespace Xenongram
