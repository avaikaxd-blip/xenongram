/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "ui/boxes/collectible_info_box.h"

#include "base/unixtime.h"
#include "core/file_utilities.h"
#include "info/channel_statistics/earn/earn_format.h"
#include "lang/lang_keys.h"
#include "lottie/lottie_icon.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/text/format_values.h"
#include "ui/text/text_utilities.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/dynamic_image.h"
#include "ui/painter.h"
#include "xenongram/xenongram_rent_checker.h"
#include "xenongram/xenongram_theme.h"

#include "styles/style_boxes.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_collectible_info_box.h"
#include "styles/style_credits.h"
#include "styles/style_layers.h"

#include <QtCore/QRegularExpression>
#include <QtGui/QGuiApplication>
#include <QtGui/QPen>

namespace Ui {
namespace {

[[nodiscard]] QString FormatEntity(CollectibleType type, QString entity) {
	switch (type) {
	case CollectibleType::Phone: {
		static const auto kNonDigits = QRegularExpression(u"[^\\d]"_q);
		entity.replace(kNonDigits, QString());
	} return Ui::FormatPhone(entity);
	case CollectibleType::Username:
		return entity.startsWith('@') ? entity : ('@' + entity);
	}
	Unexpected("CollectibleType in FormatEntity.");
}

[[nodiscard]] QString FormatDate(TimeId date) {
	return langDateTime(base::unixtime::parse(date));
}

[[nodiscard]] TextWithEntities FormatPrice(const CollectibleInfo &info) {
	auto minor = Info::ChannelEarn::MinorPart(info.cryptoAmount);
	if (minor.size() == 1 && minor.at(0) == '.') {
		minor += '0';
	}
	auto price = (info.cryptoCurrency == u"TON"_q)
		? Ui::Text::IconEmoji(
			&st::tonIconEmoji
		).append(
			Info::ChannelEarn::MajorPart(info.cryptoAmount)
		).append(minor)
		: TextWithEntities{ ('{'
			+ info.cryptoCurrency + ':' + QString::number(info.cryptoAmount)
			+ '}') };
	const auto fiat = Ui::FillAmountAndCurrency(info.amount, info.currency);
	return Ui::Text::Wrapped(
		price,
		EntityType::Bold
	).append(u" ("_q + fiat + ')');
}

[[nodiscard]] object_ptr<Ui::RpWidget> MakeOwnerCell(
		not_null<QWidget*> parent,
		const CollectibleInfo &info) {
	const auto st = &st::defaultMultiSelectItem;
	const auto size = st->height;
	auto result = object_ptr<Ui::FixedHeightWidget>(parent.get(), size);
	const auto raw = result.data();

	const auto name = info.ownerName;
	const auto userpic = info.ownerUserpic;
	const auto nameWidth = st->style.font->width(name);
	const auto added = size + st->padding.left() + st->padding.right();
	const auto subscribed = std::make_shared<bool>(false);
	raw->paintRequest() | rpl::on_next([=] {
		const auto use = std::min(nameWidth + added, raw->width());
		const auto x = (raw->width() - use) / 2;
		if (const auto available = use - added; available > 0) {
			auto p = QPainter(raw);
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(st->textBg);
			p.drawRoundedRect(x, 0, use, size, size / 2., size / 2.);

			if (!*subscribed) {
				*subscribed = true;
				userpic->subscribeToUpdates([=] { raw->update(); });
			}
			p.drawImage(QRect(x, 0, size, size), userpic->image(size));

			const auto textx = x + size + st->padding.left();
			const auto texty = st->padding.top() + st->style.font->ascent;
			const auto text = (use == nameWidth + added)
				? name
				: st->style.font->elided(name, available);
			p.setPen(st->textFg);
			p.setFont(st->style.font);
			p.drawText(textx, texty, text);
		}
	}, raw->lifetime());

	return result;
}

} // namespace

CollectibleType DetectCollectibleType(const QString &entity) {
	return entity.startsWith('+')
		? CollectibleType::Phone
		: CollectibleType::Username;
}

void CollectibleInfoBox(
		not_null<Ui::GenericBox*> box,
		CollectibleInfo info) {
	box->setWidth(st::boxWideWidth);
	box->setStyle(st::collectibleBox);

	const auto type = DetectCollectibleType(info.entity);

	const auto icon = box->addRow(
		object_ptr<Ui::FixedHeightWidget>(box, st::collectibleIconDiameter),
		st::collectibleIconPadding);
	icon->paintRequest(
	) | rpl::on_next([=](QRect clip) {
		const auto size = icon->height();
		const auto inner = QRect(
			(icon->width() - size) / 2,
			0,
			size,
			size);
		if (!inner.intersects(clip)) {
			return;
		}
		auto p = QPainter(icon);
		auto hq = PainterHighQualityEnabler(p);
		p.setBrush(st::defaultActiveButton.textBg);
		p.setPen(Qt::NoPen);
		p.drawEllipse(inner);
	}, icon->lifetime());
	const auto lottieSize = st::collectibleIcon;
	auto lottie = Settings::CreateLottieIcon(
		icon,
		{
			.name = (type == CollectibleType::Phone
				? u"collectible_phone"_q
				: u"collectible_username"_q),
			.color = &st::defaultActiveButton.textFg,
			.sizeOverride = { lottieSize, lottieSize },
		},
		QMargins());
	box->showFinishes(
	) | rpl::on_next([animate = std::move(lottie.animate)] {
		animate(anim::repeat::once);
	}, box->lifetime());
	const auto animation = lottie.widget.release();
	icon->sizeValue() | rpl::on_next([=](QSize size) {
		const auto skip = (type == CollectibleType::Phone)
			? style::ConvertScale(2)
			: 0;
		animation->move(
			(size.width() - animation->width()) / 2,
			skip + (size.height() - animation->height()) / 2);
	}, animation->lifetime());

	const auto formatted = FormatEntity(type, info.entity);
	const auto header = (type == CollectibleType::Phone)
		? tr::lng_collectible_phone_title(
			tr::now,
			lt_phone,
			tr::link(formatted),
			tr::marked)
		: tr::lng_collectible_username_title(
			tr::now,
			lt_username,
			tr::link(formatted),
			tr::marked);
	const auto copyCallback = [box, type, formatted, text = info.copyText](
			bool copyLink) {
		QGuiApplication::clipboard()->setText((text.isEmpty() || !copyLink)
			? formatted
			: text);
		const auto link = (type != CollectibleType::Phone) && copyLink;
		box->uiShow()->showToast({
			.text = { (type == CollectibleType::Phone)
				? tr::lng_collectible_phone_copied(tr::now)
				: copyLink
				? tr::lng_username_copied(tr::now)
				: tr::lng_username_text_copied(tr::now) },
			.iconLottie = link
				? u"toast/voip_invite"_q
				: u"toast/copy"_q,
			.iconLottieSize = st::toastLottieIconSize,
		});
	};
	box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(header),
			st::collectibleHeader),
		st::collectibleHeaderPadding,
		style::al_top
	)->setClickHandlerFilter([copyCallback](const auto &...) {
		copyCallback(false);
		return false;
	});

	box->addRow(MakeOwnerCell(box, info), st::collectibleOwnerPadding);

	const auto text = ((type == CollectibleType::Phone)
		? tr::lng_collectible_phone_info
		: tr::lng_collectible_username_info)(
			tr::now,
			lt_date,
			TextWithEntities{ FormatDate(info.date) },
			lt_price,
			FormatPrice(info),
			tr::rich);
	const auto label = box->addRow(
		object_ptr<Ui::FlatLabel>(box, st::collectibleInfo),
		st::collectibleInfoPadding,
		style::al_top);
	label->setAttribute(Qt::WA_TransparentForMouseEvents);
	label->setMarkedText(text);

	// Xenongram: Native TON NFT Rent Status card for @username & +888 numbers.
	{
		struct RentCardState {
			rpl::variable<TextWithEntities> text;
			Xenongram::RentStatus status = Xenongram::RentStatus::NotFound;
			bool loading = true;
		};
		const auto rentCard = box->addRow(
			object_ptr<Ui::RpWidget>(box),
			style::margins(
				st::collectibleMorePadding.left(),
				0,
				st::collectibleMorePadding.right(),
				st::collectibleMorePadding.bottom()));
		const auto assetKind = (type == CollectibleType::Phone)
			? Xenongram::RentAssetKind::Phone
			: Xenongram::RentAssetKind::Username;
		const auto state = rentCard->lifetime().make_state<RentCardState>();
		state->text = tr::marked(Xenongram::RentLoadingText(assetKind));

		const auto rentLabel = Ui::CreateChild<Ui::FlatLabel>(
			rentCard,
			state->text.value(),
			st::collectibleInfo);
		rentLabel->setSelectable(true);
		const auto syncSize = [=](int width) {
			if (width <= 0) {
				return;
			}
			const auto innerW = std::max(40, width - 28);
			rentLabel->resizeToWidth(innerW);
			rentLabel->moveToLeft(14, 11, width);
			rentCard->resize(width, rentLabel->height() + 22);
		};
		rentCard->widthValue() | rpl::on_next(syncSize, rentCard->lifetime());
		rentLabel->heightValue() | rpl::on_next([=] {
			syncSize(rentCard->width());
		}, rentCard->lifetime());
		syncSize(st::boxWideWidth
			- st::collectibleMorePadding.left()
			- st::collectibleMorePadding.right());
		rentCard->paintRequest() | rpl::on_next([=] {
			QPainter p(rentCard);
			p.setRenderHint(QPainter::Antialiasing, true);
			const auto r = QRectF(rentCard->rect());
			Xenongram::Theme::LiquidGlassStyle gs;
			gs.radius = 12.;
			gs.baseAlpha = 128;
			gs.floatingShadow = false;
			gs.drawCaustic = true;
			gs.drawCrimsonEdge = false;
			Xenongram::Theme::PaintLiquidGlassSurface(p, r, rentCard, gs);

			QColor accent(106, 178, 255, 220);
			if (!state->loading) {
				switch (state->status) {
				case Xenongram::RentStatus::RentedActive:
				case Xenongram::RentStatus::RentedPending:
				case Xenongram::RentStatus::RentedUnknownDates:
					accent = QColor(255, 184, 56, 232);
					break;
				case Xenongram::RentStatus::RentedExpired:
					accent = QColor(248, 108, 112, 232);
					break;
				case Xenongram::RentStatus::NotRented:
				case Xenongram::RentStatus::NotFound:
					accent = QColor(68, 214, 148, 220);
					break;
				}
			}
			// Clean inner status tint + crisp left vertical status indicator (no double border collision).
			auto glow = QLinearGradient(r.topLeft(), QPointF(r.left() + 96., r.top()));
			auto soft = accent;
			soft.setAlpha(38);
			glow.setColorAt(0.0, soft);
			glow.setColorAt(1.0, QColor(accent.red(), accent.green(), accent.blue(), 0));
			p.setPen(Qt::NoPen);
			p.setBrush(glow);
			p.drawRoundedRect(r.adjusted(1., 1., -1., -1.), 11., 11.);

			const auto barH = std::max(10., r.height() - 14.);
			p.setBrush(accent);
			p.drawRoundedRect(QRectF(r.left() + 4., r.center().y() - barH * 0.5, 3., barH), 1.5, 1.5);
		}, rentCard->lifetime());

		Xenongram::RentCheckQuery query;
		query.kind = (type == CollectibleType::Phone)
			? Xenongram::RentAssetKind::Phone
			: Xenongram::RentAssetKind::Username;
		query.key = info.entity;
		query.fragmentUrl = info.url;
		Xenongram::CheckNftRentAsync(
			query,
			QPointer<QObject>(rentCard),
			[=](Xenongram::RentCheckResult result) {
				state->loading = false;
				state->status = result.status;
				state->text = Xenongram::FormatRentTableValue(result);
				rentCard->update();
			});
	}

	const auto more = box->addRow(
		object_ptr<Ui::RoundButton>(
			box,
			tr::lng_collectible_learn_more(),
			st::collectibleMore),
		st::collectibleMorePadding);
	more->setClickedCallback([url = info.url] {
		File::OpenUrl(url);
	});

	const auto phrase = (type == CollectibleType::Phone)
		? tr::lng_collectible_phone_copy
		: tr::lng_collectible_username_copy;
	auto owned = object_ptr<Ui::RoundButton>(
		box,
		phrase(),
		st::collectibleCopy);
	const auto copy = owned.data();
	copy->setClickedCallback([copyCallback] {
		copyCallback(true);
	});
	box->addButton(std::move(owned));

	box->setNoContentMargin(true);
	const auto buttonsParent = box->verticalLayout().get();
	const auto close = Ui::CreateChild<Ui::IconButton>(
		buttonsParent,
		st::boxTitleClose);
	close->setClickedCallback([=] {
		box->closeBox();
	});
	box->widthValue(
	) | rpl::on_next([=](int width) {
		close->moveToRight(0, 0);
	}, box->lifetime());

	box->widthValue() | rpl::on_next([=](int width) {
		more->setFullWidth(width
			- st::collectibleMorePadding.left()
			- st::collectibleMorePadding.right());
		copy->setFullWidth(width
			- st::collectibleBox.buttonPadding.left()
			- st::collectibleBox.buttonPadding.right());
	}, box->lifetime());
}

} // namespace Ui
