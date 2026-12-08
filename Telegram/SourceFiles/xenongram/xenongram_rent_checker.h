#pragma once

#include "base/basic_types.h"

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>

struct TextWithEntities;

namespace Xenongram {

enum class RentAssetKind {
	Gift,
	Username,
	Phone,
};

struct RentCheckQuery {
	RentAssetKind kind = RentAssetKind::Gift;
	QString key;          // gift slug ("LootBag-5053"), username ("cold"), or "+888..." digits
	QString nftAddress;   // optional direct on-chain TON NFT address
	QString ownerAddress; // optional TON owner address or .ton / .t.me DNS
	QString fragmentUrl;  // optional fragment.com URL
};

enum class RentStatus {
	RentedActive,
	RentedPending,
	RentedExpired,
	RentedUnknownDates,
	NotRented,
	NotFound,
};

struct RentCheckResult {
	RentStatus status = RentStatus::NotFound;
	RentAssetKind kind = RentAssetKind::Gift;
	qint64 startUnix = 0;
	qint64 endUnix = 0;
	QString provider;
	QString nftAddress;
	QString detailNote;
};

void CheckNftRentAsync(
	const RentCheckQuery &query,
	QPointer<QObject> guard,
	Fn<void(RentCheckResult)> done);

[[nodiscard]] QString FormatRentDateTime(qint64 unixSeconds);
[[nodiscard]] QString FormatRentRemaining(qint64 endUnix);
[[nodiscard]] QString RentFieldLabel(RentAssetKind kind = RentAssetKind::Gift);
[[nodiscard]] QString RentLoadingText(RentAssetKind kind = RentAssetKind::Gift);
[[nodiscard]] TextWithEntities FormatRentTableValue(
	const RentCheckResult &result);

} // namespace Xenongram
