/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include "xenongram/xenongram_types.h"

#include <optional>

namespace Xenongram {

[[nodiscard]] QString StylesStorageDir();
[[nodiscard]] std::vector<QuoteStyle> LoadStyles();
[[nodiscard]] std::optional<QuoteStyle> FindStyle(const QString &id);
[[nodiscard]] QuoteStyle SaveCustomStyle(
	const QString &name,
	const QImage &bg,
	const QColor &borderColor = QColor(56, 56, 66),
	const QColor &textColor = QColor(245, 245, 245));
bool DeleteCustomStyle(const QString &id);
[[nodiscard]] QImage LoadStyleBackground(const QuoteStyle &style);

} // namespace Xenongram
