namespace Xenongram {
namespace {

constexpr auto kTonApiBase = "https://tonapi.io/v2";
constexpr auto kNumberCollection =
	"0:0e41dc1dc3c9067ed24248580e12b3359818d83dee0304fabcf80845eafafdb2";
constexpr auto kUsernameCollection =
	"0:80d78a35f955a14b679faa887ff4cd5bfc0f43b4a4eea2a7e6927f3701b273c2";
constexpr auto kMarketappFeeAddress =
	"0:740a95ba1cd4ca6d1a0ce2ef00b22a55f15ab66176b6e4ef00eae7fc99d15678";
constexpr qint64 kRentCacheTtlSecs = 300;
constexpr qint64 kMaxPayloadBytes = 2 * 1024 * 1024;

[[nodiscard]] const std::set<QString> &MarketappCodeHashes() {
	static const auto kHashes = std::set<QString>{
		QStringLiteral("f7bc366e0fa8d92dce6b3b1d180531df0c06ee15a9606d51a16af4f1273b3540"),
		QStringLiteral("702cbc3cf73ecf602818743a4bdf4dbf657e7b06fd3e0a5844f0564c8d024ecc"),
		QStringLiteral("090aeb5cc76bdd66f4d7500ffe2792d3c5bebb33e844794d2880b95f13295e80"),
	};
	return kHashes;
}

[[nodiscard]] QNetworkAccessManager &RentNetworkManager() {
	static auto manager = std::make_unique<QNetworkAccessManager>();
	return *manager;
}

struct RentCacheEntry {
	RentCheckResult result;
	qint64 savedAt = 0;
};

[[nodiscard]] std::map<QString, RentCacheEntry> &RentResultCache() {
	static std::map<QString, RentCacheEntry> cache;
	return cache;
}

[[nodiscard]] bool IsTonAddress(const QString &value) {
	static const auto kRe = QRegularExpression(
		QStringLiteral("^(?:(?:-1|0):[0-9a-fA-F]{64}|(?:EQ|UQ|Ef|Uf)[A-Za-z0-9_-]{46})$"));
	return kRe.match(value.trimmed()).hasMatch();
}

[[nodiscard]] bool IsTonDnsName(const QString &value) {
	static const auto kRe = QRegularExpression(
		QStringLiteral("^(?:[A-Za-z0-9-]{1,63}\\.ton|[A-Za-z0-9_]{2,32}\\.t\\.me)$"),
		QRegularExpression::CaseInsensitiveOption);
	return kRe.match(value.trimmed()).hasMatch();
}

[[nodiscard]] QString NormalizeGiftSlugKey(const QString &value) {
	auto out = QString();
	out.reserve(value.size());
	for (const auto ch : value) {
		if (ch.isLetterOrNumber()) {
			out.append(ch.toLower());
		}
	}
	return out;
}

[[nodiscard]] QString NormalizeRentPhoneDigits(QString value) {
	static const auto kNonDigits = QRegularExpression(QStringLiteral("[^\\d]"));
	value.replace(kNonDigits, QString());
	return value;
}

[[nodiscard]] QString NormalizeUsernameKey(QString value) {
	value = value.trimmed();
	if (value.startsWith('@')) {
		value.remove(0, 1);
	}
	if (value.endsWith(QStringLiteral(".t.me"), Qt::CaseInsensitive)) {
		value.chop(5);
	}
	return value.toLower();
}

[[nodiscard]] QString EncodeTonPathSegment(const QString &value) {
	return QString::fromLatin1(
		QUrl::toPercentEncoding(value.trimmed(), QByteArray(":")));
}

[[nodiscard]] QString MakeRentCacheKey(const RentCheckQuery &q) {
	auto k = QString();
	switch (q.kind) {
	case RentAssetKind::Gift:
		k = QStringLiteral("g:") + q.key.trimmed().toLower()
			+ u':' + q.nftAddress.trimmed().toLower();
		break;
	case RentAssetKind::Username:
		k = QStringLiteral("u:") + NormalizeUsernameKey(q.key);
		break;
	case RentAssetKind::Phone:
		k = QStringLiteral("p:") + NormalizeRentPhoneDigits(q.key);
		break;
	}
	return k;
}

// Parse unsigned big-endian integer from a QByteArray slice.
[[nodiscard]] quint64 ReadBigEndianUint(
		const QByteArray &blob,
		int &cursor,
		int byteCount,
		bool &ok) {
	if (byteCount <= 0 || byteCount > 8 || cursor + byteCount > blob.size()) {
		ok = false;
		return 0;
	}
	quint64 val = 0;
	for (auto i = 0; i < byteCount; ++i) {
		val = (val << 8) | quint8(blob.at(cursor++));
	}
	return val;
}

// Parse binary bitstring slice [start, start+len) into quint64 (len <= 64).
[[nodiscard]] quint64 BitsToUint64(
		const QByteArray &bits,
		int start,
		int len,
		bool &ok) {
	if (len <= 0 || len > 64 || start < 0 || start + len > bits.size()) {
		ok = false;
		return 0;
	}
	quint64 val = 0;
	for (auto i = 0; i < len; ++i) {
		val = (val << 1) | quint64(bits.at(start + i) == '1' ? 1 : 0);
	}
	return val;
}

[[nodiscard]] QString BitsToHex64(const QByteArray &bits, int start, bool &ok) {
	if (start < 0 || start + 256 > bits.size()) {
		ok = false;
		return QString();
	}
	static constexpr char kHex[] = "0123456789abcdef";
	QString out;
	out.reserve(64);
	for (auto nibble = 0; nibble < 64; ++nibble) {
		int v = 0;
		for (auto b = 0; b < 4; ++b) {
			v = (v << 1) | (bits.at(start + nibble * 4 + b) == '1' ? 1 : 0);
		}
		out.append(QLatin1Char(kHex[v]));
	}
	return out;
}

struct ParsedRentDates {
	bool valid = false;
	qint64 startUnix = 0;
	qint64 endUnix = 0;
};

// Native TON BOC cell parser for Marketapp rental smart contracts.
// Supports both unindexed and indexed/CRC32C BOC layouts.
[[nodiscard]] ParsedRentDates ParseMarketappRentDates(
		const QString &encodedHex,
		const QString &nftAddress) {
	ParsedRentDates none;
	const auto blob = QByteArray::fromHex(encodedHex.trimmed().toLatin1());
	if (blob.size() < 8
		|| quint8(blob[0]) != 0xb5
		|| quint8(blob[1]) != 0xee
		|| quint8(blob[2]) != 0x9c
		|| quint8(blob[3]) != 0x72) {
		return none;
	}
	const auto flagsByte = quint8(blob[4]);
	const auto hasIdx = (flagsByte & 0x80) != 0;
	const auto hasCrc32c = (flagsByte & 0x40) != 0;
	const auto width = int(flagsByte & 0x07);
	const auto offsetWidth = int(quint8(blob[5]));
	if (width < 1 || width > 4 || offsetWidth < 1 || offsetWidth > 8) {
		return none;
	}
	auto cursor = 6;
	auto ok = true;
	const auto count = int(ReadBigEndianUint(blob, cursor, width, ok));
	const auto roots = int(ReadBigEndianUint(blob, cursor, width, ok));
	const auto absent = int(ReadBigEndianUint(blob, cursor, width, ok));
	const auto payloadSize = int(ReadBigEndianUint(blob, cursor, offsetWidth, ok));
	const auto root = int(ReadBigEndianUint(blob, cursor, width, ok));
	if (!ok
		|| count < 1
		|| count > 64
		|| roots != 1
		|| absent != 0
		|| root < 0
		|| root >= count) {
		return none;
	}
	if (hasIdx) {
		const auto idxBytes = count * offsetWidth;
		if (cursor + idxBytes > blob.size()) {
			return none;
		}
		cursor += idxBytes;
	}
	const auto expectedEnd = cursor + payloadSize + (hasCrc32c ? 4 : 0);
	if (expectedEnd != blob.size()) {
		return none;
	}
	const auto payloadEnd = cursor + payloadSize;

	struct Cell {
		QByteArray bits;
		std::vector<int> refs;
	};
	std::vector<Cell> cells;
	cells.reserve(count);

	for (auto index = 0; index < count; ++index) {
		if (cursor + 2 > payloadEnd) {
			return none;
		}
		const auto d1 = quint8(blob.at(cursor++));
		const auto d2 = quint8(blob.at(cursor++));
		const auto refsCount = int(d1 & 0x07);
		const auto hasHashes = (d1 & 0x10) != 0;
		if (refsCount > 4) {
			return none;
		}
		if (hasHashes) {
			// Skip hashes & depths for higher-level cells if present.
			const auto levelMask = int((d1 >> 5) & 0x07);
			auto hashesCount = 1;
			for (auto m = levelMask; m > 0; m >>= 1) {
				if (m & 1) {
					++hashesCount;
				}
			}
			const auto skip = hashesCount * (32 + 2);
			if (cursor + skip > payloadEnd) {
				return none;
			}
			cursor += skip;
		}
		const auto dataBytes = (int(d2) + 1) / 2;
		if (cursor + dataBytes > payloadEnd) {
			return none;
		}
		QByteArray bits;
		bits.reserve(dataBytes * 8);
		for (auto i = 0; i < dataBytes; ++i) {
			const auto byte = quint8(blob.at(cursor++));
			for (auto b = 7; b >= 0; --b) {
				bits.append(((byte >> b) & 1) ? '1' : '0');
			}
		}
		if ((d2 & 1) != 0) {
			const auto lastOne = bits.lastIndexOf('1');
			if (lastOne < 0) {
				return none;
			}
			bits.truncate(lastOne);
		}
		std::vector<int> refs;
		refs.reserve(refsCount);
		for (auto r = 0; r < refsCount; ++r) {
			const auto ref = int(ReadBigEndianUint(blob, cursor, width, ok));
			if (!ok || ref <= index || ref >= count) {
				return none;
			}
			refs.push_back(ref);
		}
		cells.push_back({ std::move(bits), std::move(refs) });
	}
	if (cursor != payloadEnd || cells[root].refs.size() != 4) {
		return none;
	}

	const auto &identity = cells[cells[root].refs[0]].bits;
	const auto &rental = cells[cells[root].refs[1]].bits;
	if (identity.size() < 534) {
		return none;
	}
	if (identity.mid(0, 3) != "100" || identity.mid(267, 3) != "100") {
		return none;
	}
	auto wc = int(BitsToUint64(identity, 270, 8, ok));
	if (!ok) {
		return none;
	}
	if (wc >= 128) {
		wc -= 256;
	}
	const auto hashHex = BitsToHex64(identity, 278, ok);
	if (!ok) {
		return none;
	}
	const auto parsedNft = QString::number(wc) + u':' + hashHex;
	if (parsedNft.compare(nftAddress.trimmed(), Qt::CaseInsensitive) != 0) {
		return none;
	}
	if (rental.size() < 99) {
		return none;
	}
	const auto stateFlag = BitsToUint64(rental, 0, 3, ok);
	const auto duration = qint64(BitsToUint64(rental, 3, 32, ok));
	const auto endUnix = qint64(BitsToUint64(rental, 35, 64, ok));
	if (!ok || stateFlag != 1) {
		return none;
	}
	const auto startUnix = endUnix - duration;
	if (duration < 86400
		|| duration > 31536000
		|| startUnix < 1577836800
		|| startUnix >= endUnix
		|| endUnix > 4102444800) {
		return none;
	}
	return { true, startUnix, endUnix };
}

struct TraceDeal {
	bool found = false;
	qint64 deployedAt = 0;
	bool hasPayer = false;
};

[[nodiscard]] TraceDeal FindMarketappRentalInTrace(
		const QJsonObject &trace,
		const QString &nftAddress,
		const QString &contractAddress) {
	const auto rootTx = trace.value(QStringLiteral("transaction")).toObject();
	const auto rootAcc = rootTx.value(QStringLiteral("account")).toObject();
	const auto rootPayer = rootAcc.value(QStringLiteral("is_wallet")).toBool()
		? rootAcc.value(QStringLiteral("address")).toString()
		: QString();

	std::vector<QJsonObject> pending;
	pending.push_back(trace);

	while (!pending.empty()) {
		const auto node = pending.back();
		pending.pop_back();
		const auto children = node.value(QStringLiteral("children")).toArray();
		for (const auto &chVal : children) {
			if (chVal.isObject()) {
				pending.push_back(chVal.toObject());
			}
		}
		const auto parentTx = node.value(QStringLiteral("transaction")).toObject();
		const auto parentIn = parentTx.value(QStringLiteral("in_msg")).toObject();
		if (parentIn.value(QStringLiteral("op_code")).toString() != QStringLiteral("0xedcdab69")
			|| !parentTx.value(QStringLiteral("success")).toBool()) {
			continue;
		}
		const auto parentSource = parentIn.value(QStringLiteral("source")).toObject()
			.value(QStringLiteral("address")).toString();
		const auto payerMatches = !rootPayer.isEmpty() && (parentSource == rootPayer);

		std::vector<QJsonObject> outputs;
		for (const auto &chVal : children) {
			const auto tx = chVal.toObject().value(QStringLiteral("transaction")).toObject();
			const auto inMsg = tx.value(QStringLiteral("in_msg")).toObject();
			if (tx.value(QStringLiteral("success")).toBool()
				&& !inMsg.value(QStringLiteral("bounced")).toBool()) {
				outputs.push_back(tx);
			}
		}

		auto feeCount = 0;
		auto payoutCount = 0;
		for (const auto &tx : outputs) {
			const auto dest = tx.value(QStringLiteral("account")).toObject()
				.value(QStringLiteral("address")).toString();
			const auto text = tx.value(QStringLiteral("in_msg")).toObject()
				.value(QStringLiteral("decoded_body")).toObject()
				.value(QStringLiteral("text")).toString();
			if (dest.compare(QString::fromLatin1(kMarketappFeeAddress), Qt::CaseInsensitive) == 0
				&& text == QStringLiteral("Market fee")) {
				++feeCount;
			}
			if (text == QStringLiteral("Rented out on marketapp.org")) {
				++payoutCount;
			}
		}
		if (feeCount != 1 || payoutCount != 1) {
			continue;
		}

		for (const auto &dep : outputs) {
			const auto depIn = dep.value(QStringLiteral("in_msg")).toObject();
			if (depIn.value(QStringLiteral("op_code")).toString() != QStringLiteral("0x12d10a32")) {
				continue;
			}
			const auto depContract = dep.value(QStringLiteral("account")).toObject()
				.value(QStringLiteral("address")).toString();
			if (depContract.compare(contractAddress, Qt::CaseInsensitive) != 0) {
				continue;
			}
			for (const auto &xfer : outputs) {
				const auto xIn = xfer.value(QStringLiteral("in_msg")).toObject();
				if (xIn.value(QStringLiteral("op_code")).toString() != QStringLiteral("0x5fcc3d14")) {
					continue;
				}
				const auto newOwner = xIn.value(QStringLiteral("decoded_body")).toObject()
					.value(QStringLiteral("new_owner")).toString();
				const auto destNft = xfer.value(QStringLiteral("account")).toObject()
					.value(QStringLiteral("address")).toString();
				if (newOwner.compare(contractAddress, Qt::CaseInsensitive) == 0
					&& destNft.compare(nftAddress, Qt::CaseInsensitive) == 0) {
					return {
						true,
						qint64(dep.value(QStringLiteral("utime")).toInteger()),
						payerMatches,
					};
				}
			}
		}
	}
	return {};
}

class RentCheckJob final : public std::enable_shared_from_this<RentCheckJob> {
public:
	RentCheckJob(
		RentCheckQuery query,
		QPointer<QObject> guard,
		Fn<void(RentCheckResult)> done)
	: _query(std::move(query))
	, _guard(std::move(guard))
	, _done(std::move(done))
	, _cacheKey(MakeRentCacheKey(_query)) {
	}

	void start() {
		const auto now = QDateTime::currentSecsSinceEpoch();
		const auto &cache = RentResultCache();
		if (const auto it = cache.find(_cacheKey); it != cache.end()) {
			if ((now - it->second.savedAt) < kRentCacheTtlSecs
				&& it->second.result.status != RentStatus::NotFound) {
				auto cached = it->second.result;
				QTimer::singleShot(0, [self = shared_from_this(), cached]() mutable {
					self->deliver(std::move(cached), false);
				});
				return;
			}
		}

		switch (_query.kind) {
		case RentAssetKind::Phone:
			startPhoneResolve();
			break;
		case RentAssetKind::Username:
			startUsernameResolve();
			break;
		case RentAssetKind::Gift:
			startGiftResolve();
			break;
		}
	}

private:
	void finish(RentCheckResult result) {
		if (result.status != RentStatus::NotFound) {
			auto &cache = RentResultCache();
			if (cache.size() > 256) {
				cache.clear();
			}
			cache[_cacheKey] = RentCacheEntry{
				result,
				QDateTime::currentSecsSinceEpoch(),
			};
		}
		deliver(std::move(result), true);
	}

	void deliver(RentCheckResult result, bool /*fresh*/) {
		if (_finished) {
			return;
		}
		_finished = true;
		if (_guard && _done) {
			_done(std::move(result));
		}
	}

	void fetchUrl(
			const QString &url,
			bool allowRedirects,
			Fn<void(int status, const QByteArray &body)> cb,
			int attempt = 0) {
		if (_finished || !_guard) {
			return;
		}
		auto sharedCb = std::make_shared<
			Fn<void(int, const QByteArray&)>>(std::move(cb));
		QNetworkRequest req{ QUrl(url) };
		req.setTransferTimeout(9000);
		req.setRawHeader("User-Agent", "Xenongram/6.2");
		req.setRawHeader("Accept", "application/json, text/html;q=0.9, */*;q=0.8");
		req.setAttribute(
			QNetworkRequest::RedirectPolicyAttribute,
			allowRedirects
				? QNetworkRequest::NoLessSafeRedirectPolicy
				: QNetworkRequest::ManualRedirectPolicy);

		const auto reply = RentNetworkManager().get(req);
		QObject::connect(
			reply,
			&QNetworkReply::finished,
			[self = shared_from_this(),
				reply,
				url,
				allowRedirects,
				sharedCb,
				attempt]() {
				const auto status = reply->attribute(
					QNetworkRequest::HttpStatusCodeAttribute).toInt();
				const auto retryHdr = reply->rawHeader("Retry-After");
				const auto err = reply->error();
				const auto data = (reply->bytesAvailable() <= kMaxPayloadBytes)
					? reply->readAll()
					: QByteArray();
				reply->deleteLater();

				if (self->_finished || !self->_guard) {
					return;
				}
				if (status == 429 && attempt == 0) {
					auto secs = retryHdr.trimmed().toInt();
					if (secs <= 0 || secs > 3) {
						secs = 2;
					}
					QTimer::singleShot(
						secs * 1000,
						[self, url, allowRedirects, sharedCb]() {
							self->fetchUrl(
								url,
								allowRedirects,
								[sharedCb](int st, const QByteArray &b) {
									if (*sharedCb) {
										(*sharedCb)(st, b);
									}
								},
								1);
						});
					return;
				}
				if (err != QNetworkReply::NoError && status != 404) {
					if (*sharedCb) {
						(*sharedCb)(status, QByteArray());
					}
					return;
				}
				if (*sharedCb) {
					(*sharedCb)(status, data);
				}
			});
	}

	void fetchJson(
			const QString &url,
			Fn<void(int status, const QJsonObject &obj)> cb) {
		auto sharedCb = std::make_shared<
			Fn<void(int, const QJsonObject&)>>(std::move(cb));
		fetchUrl(url, false, [sharedCb](int status, const QByteArray &body) {
			if (!*sharedCb) {
				return;
			}
			if (status != 200 || body.isEmpty()) {
				(*sharedCb)(status, QJsonObject());
				return;
			}
			const auto doc = QJsonDocument::fromJson(body);
			(*sharedCb)(status, doc.isObject() ? doc.object() : QJsonObject());
		});
	}

	// ---- +888 ANONYMOUS NUMBER RESOLUTION ----
	void startPhoneResolve() {
		const auto digits = NormalizeRentPhoneDigits(_query.key);
		static const auto kNumRe = QRegularExpression(QStringLiteral("^888[0-9]{8}$"));
		if (!kNumRe.match(digits).hasMatch()) {
			finish({ RentStatus::NotRented });
			return;
		}
		// Fast path (1 call!): on-chain get_nft_address_by_index on the official +888 collection.
		const auto methodUrl = QString::fromLatin1(kTonApiBase)
			+ QStringLiteral("/blockchain/accounts/")
			+ QString::fromLatin1(kNumberCollection)
			+ QStringLiteral("/methods/get_nft_address_by_index?args=")
			+ digits;
		fetchJson(methodUrl, [self = shared_from_this(), digits](
				int status,
				const QJsonObject &obj) {
			const auto addr = obj.value(QStringLiteral("decoded")).toObject()
				.value(QStringLiteral("address")).toString();
			if (status == 200 && IsTonAddress(addr)) {
				self->fetchNftByAddress(addr);
			} else {
				self->fallbackPhoneViaFragment(digits);
			}
		});
	}

	void fallbackPhoneViaFragment(const QString &digits) {
		fetchUrl(
			QStringLiteral("https://fragment.com/number/") + digits,
			true,
			[self = shared_from_this(), digits](int status, const QByteArray &body) {
				if (status != 200 || body.isEmpty()) {
					self->finish({ RentStatus::NotFound });
					return;
				}
				const auto owner = ExtractFragmentOwner(QString::fromUtf8(body));
				if (!IsTonAddress(owner)) {
					self->finish({ RentStatus::NotFound });
					return;
				}
				self->scanOwnerNftsForPhone(owner, digits, 0);
			});
	}

	void scanOwnerNftsForPhone(
			const QString &owner,
			const QString &digits,
			int offset) {
		const auto url = QString::fromLatin1(kTonApiBase)
			+ QStringLiteral("/accounts/")
			+ EncodeTonPathSegment(owner)
			+ QStringLiteral("/nfts?limit=100&offset=")
			+ QString::number(offset);
		fetchJson(url, [self = shared_from_this(), owner, digits, offset](
				int status,
				const QJsonObject &obj) {
			if (status != 200) {
				self->finish({ RentStatus::NotFound });
				return;
			}
			const auto items = obj.value(QStringLiteral("nft_items")).toArray();
			const auto expectedImg = QStringLiteral("https://nft.fragment.com/number/")
				+ digits + QStringLiteral(".webp");
			for (const auto &v : items) {
				const auto item = v.toObject();
				const auto col = item.value(QStringLiteral("collection")).toObject()
					.value(QStringLiteral("address")).toString();
				const auto img = item.value(QStringLiteral("metadata")).toObject()
					.value(QStringLiteral("image")).toString();
				const auto addr = item.value(QStringLiteral("address")).toString();
				if (col.compare(QString::fromLatin1(kNumberCollection), Qt::CaseInsensitive) == 0
					&& img == expectedImg
					&& IsTonAddress(addr)) {
					self->fetchNftByAddress(addr);
					return;
				}
			}
			if (items.size() == 100 && offset + 100 < 1000) {
				self->scanOwnerNftsForPhone(owner, digits, offset + 100);
			} else {
				self->finish({ RentStatus::NotFound });
			}
		});
	}

	// ---- @USERNAME RESOLUTION ----
	void startUsernameResolve() {
		const auto uname = NormalizeUsernameKey(_query.key);
		if (uname.size() < 2) {
			finish({ RentStatus::NotRented });
			return;
		}
		const auto url = QString::fromLatin1(kTonApiBase)
			+ QStringLiteral("/dns/")
			+ EncodeTonPathSegment(uname + QStringLiteral(".t.me"));
		fetchJson(url, [self = shared_from_this(), uname](
				int status,
				const QJsonObject &obj) {
			const auto item = obj.value(QStringLiteral("item")).toObject();
			const auto dns = item.value(QStringLiteral("dns")).toString().toLower();
			if (status == 200
				&& !item.isEmpty()
				&& dns == (uname + QStringLiteral(".t.me"))) {
				self->inspectNftItem(item);
			} else {
				self->fallbackUsernameViaFragment(uname);
			}
		});
	}

	void fallbackUsernameViaFragment(const QString &uname) {
		fetchUrl(
			QStringLiteral("https://fragment.com/username/") + uname,
			true,
			[self = shared_from_this(), uname](int status, const QByteArray &body) {
				if (status != 200 || body.isEmpty()) {
					self->finish({ RentStatus::NotFound });
					return;
				}
				const auto owner = ExtractFragmentOwner(QString::fromUtf8(body));
				if (!IsTonAddress(owner)) {
					self->finish({ RentStatus::NotFound });
					return;
				}
				self->scanOwnerNftsForUsername(owner, uname, 0);
			});
	}

	void scanOwnerNftsForUsername(
			const QString &owner,
			const QString &uname,
			int offset) {
		const auto url = QString::fromLatin1(kTonApiBase)
			+ QStringLiteral("/accounts/")
			+ EncodeTonPathSegment(owner)
			+ QStringLiteral("/nfts?collection=")
			+ QString::fromLatin1(kUsernameCollection)
			+ QStringLiteral("&limit=100&offset=")
			+ QString::number(offset);
		fetchJson(url, [self = shared_from_this(), owner, uname, offset](
				int status,
				const QJsonObject &obj) {
			if (status != 200) {
				self->finish({ RentStatus::NotFound });
				return;
			}
			const auto items = obj.value(QStringLiteral("nft_items")).toArray();
			const auto wantDns = uname + QStringLiteral(".t.me");
			const auto wantAt = u'@' + uname;
			for (const auto &v : items) {
				const auto item = v.toObject();
				const auto dns = item.value(QStringLiteral("dns")).toString().toLower();
				const auto name = item.value(QStringLiteral("metadata")).toObject()
					.value(QStringLiteral("name")).toString().toLower();
				if (dns == wantDns || name == wantAt || name == uname) {
					self->inspectNftItem(item);
					return;
				}
			}
			if (items.size() == 100 && offset + 100 < 1000) {
				self->scanOwnerNftsForUsername(owner, uname, offset + 100);
			} else {
				self->finish({ RentStatus::NotFound });
			}
		});
	}

	// ---- NFT STAR GIFT RESOLUTION ----
	void startGiftResolve() {
		if (IsTonAddress(_query.nftAddress)) {
			// Fastest path (1 call!): MTProto already gave us the exact TON NFT address!
			fetchNftByAddress(_query.nftAddress.trimmed());
			return;
		}
		if (!_query.ownerAddress.trimmed().isEmpty()) {
			resolveGiftOwnerThenScan(_query.ownerAddress.trimmed(), _query.key.trimmed());
			return;
		}
		if (_query.key.trimmed().isEmpty()) {
			finish({ RentStatus::NotRented });
			return;
		}
		// Fallback: inspect https://t.me/nft/<slug>
		const auto slug = _query.key.trimmed();
		fetchUrl(
			QStringLiteral("https://t.me/nft/") + slug,
			true,
			[self = shared_from_this(), slug](int status, const QByteArray &body) {
				if (status != 200 || body.isEmpty()) {
					self->finish({ RentStatus::NotFound });
					return;
				}
				const auto html = QString::fromUtf8(body);
				static const auto kOwnerAddrRe = QRegularExpression(
					QStringLiteral("class=\"tgme_gift_owner_address\">\\s*([^<\\s]+)\\s*<"));
				const auto m = kOwnerAddrRe.match(html);
				if (m.hasMatch()) {
					self->resolveGiftOwnerThenScan(m.captured(1).trimmed(), slug);
					return;
				}
				static const auto kOwnerTonviewerRe = QRegularExpression(
					QStringLiteral("<th>Owner</th>.*?href=\"https://(?:tonviewer\\.com|tonscan\\.org/address)/([^\"/]+)\""),
					QRegularExpression::CaseInsensitiveOption
						| QRegularExpression::DotMatchesEverythingOption);
				const auto m2 = kOwnerTonviewerRe.match(html);
				if (m2.hasMatch() && IsTonAddress(m2.captured(1))) {
					self->resolveGiftOwnerThenScan(m2.captured(1).trimmed(), slug);
					return;
				}
				static const auto kTelegramOwnerRe = QRegularExpression(
					QStringLiteral("<th>Owner</th>\\s*<td>"),
					QRegularExpression::CaseInsensitiveOption);
				if (kTelegramOwnerRe.match(html).hasMatch()) {
					RentCheckResult res;
					res.status = RentStatus::NotRented;
					res.detailNote = QStringLiteral("tg");
					self->finish(std::move(res));
					return;
				}
				self->finish({ RentStatus::NotFound });
			});
	}

	void resolveGiftOwnerThenScan(const QString &owner, const QString &slug) {
		if (IsTonDnsName(owner)) {
			const auto url = QString::fromLatin1(kTonApiBase)
				+ QStringLiteral("/accounts/")
				+ EncodeTonPathSegment(owner.toLower());
			fetchJson(url, [self = shared_from_this(), slug](
					int status,
					const QJsonObject &obj) {
				const auto addr = obj.value(QStringLiteral("address")).toString();
				if (status == 200 && IsTonAddress(addr)) {
					self->scanOwnerNftsForGift(addr, slug, 0, false);
				} else {
					self->finish({ RentStatus::NotFound });
				}
			});
			return;
		}
		if (IsTonAddress(owner)) {
			scanOwnerNftsForGift(owner, slug, 0, false);
			return;
		}
		finish({ RentStatus::NotFound });
	}

	void scanOwnerNftsForGift(
			const QString &owner,
			const QString &slug,
			int offset,
			bool indirect) {
		const auto url = QString::fromLatin1(kTonApiBase)
			+ QStringLiteral("/accounts/")
			+ EncodeTonPathSegment(owner)
			+ QStringLiteral("/nfts?limit=100&offset=")
			+ QString::number(offset)
			+ QStringLiteral("&indirect_ownership=")
			+ (indirect ? QStringLiteral("true") : QStringLiteral("false"));
		fetchJson(url, [self = shared_from_this(), owner, slug, offset, indirect](
				int status,
				const QJsonObject &obj) {
			if (status != 200) {
				self->finish({ RentStatus::NotFound });
				return;
			}
			const auto items = obj.value(QStringLiteral("nft_items")).toArray();
			const auto slugLower = slug.toLower();
			const auto slugNorm = NormalizeGiftSlugKey(slug);
			const auto wantWebp = QStringLiteral("/gift/") + slugLower + QStringLiteral(".webp");
			const auto wantLottie = QStringLiteral("/gift/") + slugLower + QStringLiteral(".lottie.json");
			const auto wantNftPath = QStringLiteral("/nft/") + slugLower;

			for (const auto &v : items) {
				const auto item = v.toObject();
				const auto addr = item.value(QStringLiteral("address")).toString();
				if (!IsTonAddress(addr)) {
					continue;
				}
				const auto meta = item.value(QStringLiteral("metadata")).toObject();
				const auto imgUrl = QUrl(meta.value(QStringLiteral("image")).toString());
				const auto lottieUrl = QUrl(meta.value(QStringLiteral("lottie")).toString());
				const auto extUrl = meta.value(QStringLiteral("external_url")).toString().toLower();
				const auto metaNameNorm = NormalizeGiftSlugKey(
					meta.value(QStringLiteral("name")).toString());

				const auto matchImg = (imgUrl.host().compare(
						QStringLiteral("nft.fragment.com"), Qt::CaseInsensitive) == 0
					&& imgUrl.path().compare(wantWebp, Qt::CaseInsensitive) == 0);
				const auto matchLottie = (lottieUrl.host().compare(
						QStringLiteral("nft.fragment.com"), Qt::CaseInsensitive) == 0
					&& lottieUrl.path().compare(wantLottie, Qt::CaseInsensitive) == 0);
				const auto matchExt = !extUrl.isEmpty() && extUrl.contains(wantNftPath);
				const auto matchName = !slugNorm.isEmpty() && (metaNameNorm == slugNorm);

				if (matchImg || matchLottie || matchExt || matchName) {
					self->inspectNftItem(item);
					return;
				}
			}
			if (items.size() == 100 && offset + 100 < 600) {
				self->scanOwnerNftsForGift(owner, slug, offset + 100, indirect);
			} else if (!indirect) {
				self->scanOwnerNftsForGift(owner, slug, 0, true);
			} else {
				self->finish({ RentStatus::NotFound });
			}
		});
	}

	static QString ExtractFragmentOwner(const QString &html) {
		static const auto kRe = QRegularExpression(
			QStringLiteral("<th\\b[^>]*>\\s*Owner\\s*</th>.*?<tbody\\b[^>]*>.*?"
				"href=\"https://(?:gram\\.org/address|tonviewer\\.com|tonscan\\.org/address)/([^\"/]+)\""),
			QRegularExpression::CaseInsensitiveOption
				| QRegularExpression::DotMatchesEverythingOption);
		const auto m = kRe.match(html);
		return m.hasMatch() ? m.captured(1).trimmed() : QString();
	}

	void fetchNftByAddress(const QString &address) {
		const auto url = QString::fromLatin1(kTonApiBase)
			+ QStringLiteral("/nfts/")
			+ EncodeTonPathSegment(address);
		fetchJson(url, [self = shared_from_this()](int status, const QJsonObject &obj) {
			if (status != 200 || obj.isEmpty()) {
				self->finish({ RentStatus::NotFound });
				return;
			}
			self->inspectNftItem(obj);
		});
	}

	// ---- ON-CHAIN RENT CONTRACT INSPECTION ----
	void inspectNftItem(const QJsonObject &nft) {
		const auto nftAddress = nft.value(QStringLiteral("address")).toString();
		const auto owner = nft.value(QStringLiteral("owner")).toObject();
		const auto ownerAddress = owner.value(QStringLiteral("address")).toString();
		const auto isWallet = owner.value(QStringLiteral("is_wallet")).toBool();
		const auto hasSale = nft.contains(QStringLiteral("sale"))
			&& nft.value(QStringLiteral("sale")).isObject()
			&& !nft.value(QStringLiteral("sale")).toObject().isEmpty();

		if (isWallet && !hasSale) {
			RentCheckResult res;
			res.status = RentStatus::NotRented;
			res.nftAddress = nftAddress;
			finish(std::move(res));
			return;
		}
		if (!IsTonAddress(ownerAddress)) {
			RentCheckResult res;
			res.status = RentStatus::NotRented;
			res.nftAddress = nftAddress;
			finish(std::move(res));
			return;
		}

		const auto accUrl = QString::fromLatin1(kTonApiBase)
			+ QStringLiteral("/blockchain/accounts/")
			+ EncodeTonPathSegment(ownerAddress);
		fetchJson(accUrl, [self = shared_from_this(), nftAddress, ownerAddress, hasSale](
				int status,
				const QJsonObject &contract) {
			if (status != 200 || contract.isEmpty()) {
				self->finish({ RentStatus::NotFound, 0, 0, QString(), nftAddress });
				return;
			}
			const auto codeHex = contract.value(QStringLiteral("code")).toString();
			const auto dataHex = contract.value(QStringLiteral("data")).toString();
			const auto codeHash = codeHex.isEmpty()
				? QString()
				: QString::fromLatin1(
					QCryptographicHash::hash(
						QByteArray::fromHex(codeHex.toLatin1()),
						QCryptographicHash::Sha256).toHex()).toLower();
			const auto codeKnown = !codeHash.isEmpty()
				&& MarketappCodeHashes().contains(codeHash);

			const auto parsed = !dataHex.isEmpty()
				? ParseMarketappRentDates(dataHex, nftAddress)
				: ParsedRentDates{};

			if (codeKnown && parsed.valid) {
				self->finishWithDates(
					nftAddress,
					parsed.startUnix,
					parsed.endUnix,
					QStringLiteral("Marketapp"));
				return;
			}
			// Check transactions + traces (catches new Marketapp contract versions too!).
			self->inspectOwnerTransactions(
				nftAddress,
				ownerAddress,
				dataHex,
				parsed,
				hasSale);
		});
	}

	void inspectOwnerTransactions(
			const QString &nftAddress,
			const QString &ownerAddress,
			const QString &dataHex,
			ParsedRentDates parsedFromBoc,
			bool hasSale) {
		const auto txUrl = QString::fromLatin1(kTonApiBase)
			+ QStringLiteral("/blockchain/accounts/")
			+ EncodeTonPathSegment(ownerAddress)
			+ QStringLiteral("/transactions?limit=20");
		fetchJson(txUrl, [self = shared_from_this(),
				nftAddress,
				ownerAddress,
				dataHex,
				parsedFromBoc,
				hasSale](int status, const QJsonObject &obj) {
			std::vector<QString> traceHashes;
			if (status == 200) {
				const auto txs = obj.value(QStringLiteral("transactions")).toArray();
				for (const auto &v : txs) {
					const auto tx = v.toObject();
					const auto inMsg = tx.value(QStringLiteral("in_msg")).toObject();
					if (tx.value(QStringLiteral("success")).toBool()
						&& inMsg.value(QStringLiteral("op_code")).toString()
							== QStringLiteral("0x12d10a32")) {
						const auto h = tx.value(QStringLiteral("hash")).toString();
						if (!h.isEmpty()) {
							traceHashes.push_back(h);
							if (traceHashes.size() >= 3) {
								break;
							}
						}
					}
				}
			}
			self->checkNextTrace(
				nftAddress,
				ownerAddress,
				parsedFromBoc,
				hasSale,
				std::move(traceHashes),
				0);
		});
	}

	void checkNextTrace(
			const QString &nftAddress,
			const QString &ownerAddress,
			ParsedRentDates parsedFromBoc,
			bool hasSale,
			std::vector<QString> traceHashes,
			size_t idx) {
		if (idx >= traceHashes.size()) {
			RentCheckResult res;
			res.status = RentStatus::NotRented;
			res.nftAddress = nftAddress;
			if (hasSale) {
				res.detailNote = QStringLiteral("sale");
			}
			finish(std::move(res));
			return;
		}
		const auto traceUrl = QString::fromLatin1(kTonApiBase)
			+ QStringLiteral("/traces/")
			+ EncodeTonPathSegment(traceHashes[idx]);
		fetchJson(traceUrl, [self = shared_from_this(),
				nftAddress,
				ownerAddress,
				parsedFromBoc,
				hasSale,
				traceHashes = std::move(traceHashes),
				idx](int status, const QJsonObject &trace) mutable {
			if (status == 200 && !trace.isEmpty()) {
				const auto deal = FindMarketappRentalInTrace(
					trace,
					nftAddress,
					ownerAddress);
				if (deal.found) {
					if (parsedFromBoc.valid
						&& (deal.deployedAt <= 0
							|| std::abs(parsedFromBoc.startUnix - deal.deployedAt) <= 120)) {
						self->finishWithDates(
							nftAddress,
							parsedFromBoc.startUnix,
							parsedFromBoc.endUnix,
							QStringLiteral("Marketapp"));
						return;
					}
					RentCheckResult res;
					res.status = RentStatus::RentedUnknownDates;
					res.startUnix = deal.deployedAt;
					res.provider = QStringLiteral("Marketapp");
					res.nftAddress = nftAddress;
					self->finish(std::move(res));
					return;
				}
			}
			self->checkNextTrace(
				nftAddress,
				ownerAddress,
				parsedFromBoc,
				hasSale,
				std::move(traceHashes),
				idx + 1);
		});
	}

	void finishWithDates(
			const QString &nftAddress,
			qint64 startUnix,
			qint64 endUnix,
			const QString &provider) {
		const auto now = QDateTime::currentSecsSinceEpoch();
		RentCheckResult res;
		res.startUnix = startUnix;
		res.endUnix = endUnix;
		res.provider = provider;
		res.nftAddress = nftAddress;
		if (now < startUnix) {
			res.status = RentStatus::RentedPending;
		} else if (now < endUnix) {
			res.status = RentStatus::RentedActive;
		} else {
			res.status = RentStatus::RentedExpired;
		}
		finish(std::move(res));
	}

	RentCheckQuery _query;
	QPointer<QObject> _guard;
	Fn<void(RentCheckResult)> _done;
	QString _cacheKey;
	bool _finished = false;
};

} // namespace

void CheckNftRentAsync(
		const RentCheckQuery &query,
		QPointer<QObject> guard,
		Fn<void(RentCheckResult)> done) {
	if (!guard || !done) {
		return;
	}
	auto job = std::make_shared<RentCheckJob>(
		query,
		std::move(guard),
		std::move(done));
	job->start();
}

QString FormatRentDateTime(qint64 unixSeconds) {
	if (unixSeconds <= 0) {
		return QString();
	}
	const auto dt = QDateTime::fromSecsSinceEpoch(unixSeconds).toLocalTime();
	return dt.toString(QStringLiteral("dd.MM.yyyy HH:mm"));
}

QString FormatRentRemaining(qint64 endUnix) {
	const auto diff = endUnix - QDateTime::currentSecsSinceEpoch();
	if (diff <= 0) {
		return QString();
	}
	const auto days = diff / 86400;
	const auto hours = (diff % 86400) / 3600;
	const auto mins = (diff % 3600) / 60;
	if (IsCyrillicInterface()) {
		if (days > 0) {
			return QStringLiteral("%1 дн. %2 ч.").arg(days).arg(hours);
		}
		if (hours > 0) {
			return QStringLiteral("%1 ч. %2 мин.").arg(hours).arg(mins);
		}
		return QStringLiteral("%1 мин.").arg(std::max<qint64>(1, mins));
	}
	if (days > 0) {
		return QStringLiteral("%1d %2h").arg(days).arg(hours);
	}
	if (hours > 0) {
		return QStringLiteral("%1h %2m").arg(hours).arg(mins);
	}
	return QStringLiteral("%1m").arg(std::max<qint64>(1, mins));
}

QString RentFieldLabel() {
	return IsCyrillicInterface()
		? QStringLiteral("Аренда NFT")
		: QStringLiteral("NFT Rent");
}

QString RentLoadingText() {
	return IsCyrillicInterface()
		? QStringLiteral("Проверка аренды в TON...")
		: QStringLiteral("Checking TON rental...");
}

TextWithEntities FormatRentTableValue(const RentCheckResult &result) {
	const auto ru = IsCyrillicInterface();
	const auto startStr = FormatRentDateTime(result.startUnix);
	const auto endStr = FormatRentDateTime(result.endUnix);
	const auto prov = result.provider.isEmpty()
		? QString()
		: (QStringLiteral(" · ") + result.provider);

	switch (result.status) {
	case RentStatus::RentedActive: {
		auto text = Ui::Text::Bold(ru
			? QStringLiteral("NFT арендован")
			: QStringLiteral("NFT is rented"));
		if (!prov.isEmpty()) {
			text.append(prov);
		}
		if (const auto rem = FormatRentRemaining(result.endUnix); !rem.isEmpty()) {
			text.append(ru
				? (QStringLiteral(" (осталось ") + rem + ')')
				: (QStringLiteral(" (") + rem + QStringLiteral(" left)")));
		}
		if (!startStr.isEmpty()) {
			text.append(u'\n').append(ru
				? (QStringLiteral("Начало: ") + startStr)
				: (QStringLiteral("Start: ") + startStr));
		}
		if (!endStr.isEmpty()) {
			text.append(u'\n').append(ru
				? (QStringLiteral("Закончится: ") + endStr)
				: (QStringLiteral("Ends: ") + endStr));
		}
		return text;
	}
	case RentStatus::RentedPending: {
		auto text = Ui::Text::Bold(ru
			? QStringLiteral("NFT арендован (ожидает старта)")
			: QStringLiteral("NFT rented (pending start)"));
		if (!prov.isEmpty()) {
			text.append(prov);
		}
		if (!startStr.isEmpty()) {
			text.append(u'\n').append(ru
				? (QStringLiteral("Начало: ") + startStr)
				: (QStringLiteral("Start: ") + startStr));
		}
		if (!endStr.isEmpty()) {
			text.append(u'\n').append(ru
				? (QStringLiteral("Закончится: ") + endStr)
				: (QStringLiteral("Ends: ") + endStr));
		}
		return text;
	}
	case RentStatus::RentedExpired: {
		auto text = Ui::Text::Bold(ru
			? QStringLiteral("Аренда истекла (ожидает возврата)")
			: QStringLiteral("Rental expired (awaiting return)"));
		if (!startStr.isEmpty()) {
			text.append(u'\n').append(ru
				? (QStringLiteral("Начало: ") + startStr)
				: (QStringLiteral("Start: ") + startStr));
		}
		if (!endStr.isEmpty()) {
			text.append(u'\n').append(ru
				? (QStringLiteral("Закончилась: ") + endStr)
				: (QStringLiteral("Ended: ") + endStr));
		}
		return text;
	}
	case RentStatus::RentedUnknownDates: {
		auto text = Ui::Text::Bold(ru
			? QStringLiteral("NFT арендован")
			: QStringLiteral("NFT is rented"));
		if (!prov.isEmpty()) {
			text.append(prov);
		}
		if (!startStr.isEmpty()) {
			text.append(u'\n').append(ru
				? (QStringLiteral("Начало: ") + startStr)
				: (QStringLiteral("Start: ") + startStr));
		}
		return text;
	}
	case RentStatus::NotRented: {
		auto text = Ui::Text::WithEntities(ru
			? QStringLiteral("NFT не в аренде")
			: QStringLiteral("NFT is not rented"));
		if (result.detailNote == QStringLiteral("sale")) {
			text.append(ru
				? QStringLiteral(" (выставлен на продажу)")
				: QStringLiteral(" (listed for sale)"));
		}
		return text;
	}
	case RentStatus::NotFound:
		return Ui::Text::WithEntities(ru
			? QStringLiteral("NFT не в аренде")
			: QStringLiteral("NFT is not rented"));
	}
	return Ui::Text::WithEntities(ru
		? QStringLiteral("NFT не в аренде")
		: QStringLiteral("NFT is not rented"));
}

} // namespace Xenongram
