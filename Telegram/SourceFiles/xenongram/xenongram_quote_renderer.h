/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include "xenongram/xenongram_types.h"

namespace Xenongram {

[[nodiscard]] bool IsQuoteAnimated(const QuoteSpec &spec);
[[nodiscard]] RenderedQuote BuildPreviewFrames(
	const QuoteSpec &spec,
	int maxFrames = 30);
[[nodiscard]] RenderedQuote EncodeQuoteSticker(const QuoteSpec &spec);

} // namespace Xenongram
