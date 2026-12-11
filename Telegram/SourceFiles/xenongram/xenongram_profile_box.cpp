/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_profile_box.h"

#include "base/random.h"
#include "base/weak_ptr.h"
#include "chat_helpers/message_field.h"
#include "core/file_utilities.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_emoji_statuses.h"
#include "data/data_peer_values.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "data/stickers/data_custom_emoji.h"
#include "data/stickers/data_stickers.h"
#include "data/stickers/data_stickers_set.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "styles/style_boxes.h"
#include "styles/style_dialogs.h"
#include "styles/style_layers.h"
#include "styles/style_widgets.h"
#include "ui/abstract_button.h"
#include "ui/emoji_config.h"
#include "ui/empty_userpic.h"
#include "ui/image/image.h"
#include "ui/layers/box_content.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/text/text_custom_emoji.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "xenongram/xenongram_box_chrome.h"
#include "xenongram/xenongram_paint_box.h"
#include "xenongram/xenongram_profile_store.h"
#include "xenongram/xenongram_theme.h"

#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSignalBlocker>
#include <QtGui/QIcon>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPixmap>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <functional>

namespace Xenongram {
namespace {

const auto kXenonBg = QColor(0x09, 0x09, 0x0B);
const auto kXenonSurface = QColor(0x12, 0x12, 0x17);
const auto kXenonElevated = QColor(0x18, 0x18, 0x1F);
const auto kXenonHover = QColor(0x22, 0x22, 0x2C);
const auto kXenonRipple = QColor(0x2E, 0x2E, 0x3A);
const auto kXenonBorder = QColor(0x26, 0x26, 0x30);
const auto kXenonText = QColor(0xF4, 0xF4, 0xF6);
const auto kXenonSubText = QColor(0x94, 0x94, 0xA3);

class XenonCloseButton final : public Ui::AbstractButton {
public:
	explicit XenonCloseButton(QWidget *parent)
	: Ui::AbstractButton(parent) {
		resize(48, 48);
		setCursor(style::cur_pointer);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		if (isOver() || isDown()) {
			p.setPen(Qt::NoPen);
			p.setBrush(isDown() ? kXenonHover : kXenonElevated);
			p.drawEllipse(QRectF(8, 8, 32, 32));
		}
		QPen pen(isOver() ? kXenonText : kXenonSubText, 1.75);
		pen.setCapStyle(Qt::RoundCap);
		p.setPen(pen);
		const auto c = rect().center();
		const auto d = 5;
		p.drawLine(c.x() - d, c.y() - d, c.x() + d, c.y() + d);
		p.drawLine(c.x() + d, c.y() - d, c.x() - d, c.y() + d);
	}
};

struct XenonProfileBoxStyles {
	XenonProfileBoxStyles()
	: bg(kXenonBg)
	, surfaceDark(kXenonSurface)
	, elevated(kXenonElevated)
	, hover(kXenonHover)
	, ripple(kXenonRipple)
	, textPrimary(kXenonText)
	, textSecondary(kXenonSubText)
	, accent(Theme::CurrentAccentPalette().primary)
	, accentHover(Theme::CurrentAccentPalette().hover)
	, accentRipple(Theme::CurrentAccentPalette().deep)
	, accentFg(Theme::CurrentAccentPalette().contrastFg)
	, box(st::defaultBox)
	, cancelButton(st::defaultBoxButton)
	, doneButton(st::defaultBoxButton) {
		cancelButton.textFg = textPrimary.color();
		cancelButton.textFgOver = textPrimary.color();
		cancelButton.textBg = elevated.color();
		cancelButton.textBgOver = hover.color();
		cancelButton.ripple.color = ripple.color();
		cancelButton.height = 36;
		cancelButton.textTop = 8;

		doneButton.textFg = accentFg.color();
		doneButton.textFgOver = accentFg.color();
		doneButton.textBg = accent.color();
		doneButton.textBgOver = accentHover.color();
		doneButton.ripple.color = accentRipple.color();
		doneButton.height = 36;
		doneButton.textTop = 8;

		box.bg = bg.color();
		box.title.textFg = textPrimary.color();
		box.titleAdditionalFg = textSecondary.color();
		box.button = cancelButton;
		box.buttonHeight = 36;
		box.buttonPadding = QMargins(10, 10, 16, 12);
	}

	style::owned_color bg;
	style::owned_color surfaceDark;
	style::owned_color elevated;
	style::owned_color hover;
	style::owned_color ripple;
	style::owned_color textPrimary;
	style::owned_color textSecondary;
	style::owned_color accent;
	style::owned_color accentHover;
	style::owned_color accentRipple;
	style::owned_color accentFg;

	style::Box box;
	style::RoundButton cancelButton;
	style::RoundButton doneButton;
};

struct GiftPalettePreset {
	QString label;
	QColor center;
	QColor edge;
	QColor pattern;
};

[[nodiscard]] const std::vector<GiftPalettePreset> &GiftPresets() {
	static const std::vector<GiftPalettePreset> kPresets = {
		{ QStringLiteral("Crimson Obsidian"), QColor(158, 22, 46), QColor(36, 10, 18), QColor(255, 92, 122) },
		{ QStringLiteral("Midnight Gold"), QColor(186, 126, 34), QColor(42, 26, 8), QColor(255, 214, 104) },
		{ QStringLiteral("Velvet Ruby"), QColor(214, 34, 64), QColor(62, 12, 24), QColor(255, 160, 178) },
		{ QStringLiteral("Deep Onyx"), QColor(48, 48, 62), QColor(12, 12, 18), QColor(196, 198, 214) },
	};
	return kPresets;
}

[[nodiscard]] QString StudioStyleSheet() {
	const auto pal = Theme::CurrentAccentPalette();
	const auto accHex = pal.primary.name(QColor::HexRgb);
	const auto hoverHex = pal.hover.name(QColor::HexRgb);
	const auto brightHex = pal.bright.name(QColor::HexRgb);
	const auto fgHex = pal.contrastFg.name(QColor::HexRgb);
	const auto rgba = [](const QColor &c, double a) {
		return QStringLiteral("rgba(%1, %2, %3, %4)")
			.arg(c.red())
			.arg(c.green())
			.arg(c.blue())
			.arg(a, 0, 'f', 2);
	};
	QString qss = QStringLiteral(R"(
QWidget#XenonStudioRoot {
	background-color: #09090B;
	color: #F4F4F6;
	font-size: 13px;
}
QFrame#XenonCard {
	background-color: #121217;
	border: 1px solid #262630;
	border-radius: 10px;
}
QLabel#XenonSectionTitle {
	color: #F4F4F6;
	font-size: 12px;
	font-weight: 600;
	letter-spacing: 0.4px;
}
QLabel#XenonMuted {
	color: #9494A3;
	font-size: 11px;
}
QLabel#XenonBadge {
	background-color: #18181F;
	border: 1px solid #262630;
	border-radius: 6px;
	color: #9494A3;
	padding: 3px 8px;
	font-size: 11px;
	font-weight: 600;
}
QLabel#XenonStatusBanner {
	background-color: @ACC_14@;
	border: 1px solid @ACC_55@;
	border-radius: 7px;
	color: #F4F4F6;
	padding: 5px 9px;
	font-size: 11px;
	font-weight: 500;
}
QScrollArea#XenonScrollArea {
	background-color: transparent;
	border: none;
}
QWidget#XenonScrollContent {
	background-color: transparent;
}
QScrollBar:vertical {
	background: #09090B;
	width: 7px;
	margin: 2px 0 2px 0;
	border-radius: 3px;
}
QScrollBar::handle:vertical {
	background: #2C2C38;
	min-height: 28px;
	border-radius: 3px;
}
QScrollBar::handle:vertical:hover {
	background: @ACC@;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical,
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
	background: none;
	height: 0px;
}
QPushButton#XenonBtn {
	background-color: #18181F;
	color: #E8E8EE;
	border: 1px solid #262630;
	border-radius: 7px;
	padding: 6px 11px;
	font-size: 12px;
	font-weight: 500;
}
QPushButton#XenonBtn:hover {
	background-color: #22222C;
	border-color: #3A3A4A;
}
QPushButton#XenonBtn:pressed {
	background-color: #14141A;
}
QPushButton#XenonBtn:disabled {
	color: #5C5C6C;
	background-color: #121217;
	border-color: #1E1E26;
}
QPushButton#XenonAccentBtn {
	background-color: @ACC_18@;
	color: #F4F4F6;
	border: 1px solid @ACC_60@;
	border-radius: 7px;
	padding: 6px 11px;
	font-size: 12px;
	font-weight: 600;
}
QPushButton#XenonAccentBtn:hover {
	background-color: @ACC_30@;
	border-color: @HOVER@;
}
QPushButton#XenonChipBtn {
	background-color: @ACC_18@;
	color: #F4F4F6;
	border: 1px solid @ACC_55@;
	border-radius: 7px;
	padding: 4px 8px;
	font-size: 11px;
	font-weight: 600;
}
QPushButton#XenonChipBtn:hover {
	background-color: @ACC_30@;
	border-color: @HOVER@;
	color: #FFFFFF;
}
QPushButton#XenonIconDangerBtn {
	background-color: transparent;
	color: #9494A3;
	border: none;
	border-radius: 5px;
	font-size: 12px;
	font-weight: 600;
	padding: 3px 7px;
}
QPushButton#XenonIconDangerBtn:hover {
	background-color: @ACC_24@;
	color: @BRIGHT@;
}
QPushButton#XenonEmojiTile {
	background-color: #18181F;
	border: 1px solid #262630;
	border-radius: 7px;
	padding: 2px;
	min-width: 34px;
	max-width: 34px;
	min-height: 34px;
	max-height: 34px;
	font-size: 16px;
}
QPushButton#XenonEmojiTile:hover {
	background-color: @ACC_24@;
	border-color: @ACC@;
}
QPushButton#XenonTabBtn {
	background-color: #121217;
	color: #9494A3;
	border: 1px solid #262630;
	border-radius: 8px;
	padding: 7px 10px;
	font-size: 12px;
	font-weight: 600;
}
QPushButton#XenonTabBtn:hover {
	background-color: #1A1A22;
	color: #E8E8EE;
}
QPushButton#XenonTabBtn:checked {
	background-color: @ACC@;
	border-color: @HOVER@;
	color: @FG@;
}
QLineEdit#XenonInput, QPlainTextEdit#XenonTextEdit {
	background-color: #0E0E13;
	color: #F4F4F6;
	border: 1px solid #262630;
	border-radius: 7px;
	padding: 6px 9px;
	font-size: 12px;
	selection-background-color: @ACC@;
}
QLineEdit#XenonInput:focus, QPlainTextEdit#XenonTextEdit:focus {
	border-color: @ACC@;
}
QCheckBox#XenonCheck {
	color: #D4D4DF;
	spacing: 7px;
	font-size: 12px;
}
QCheckBox#XenonCheck::indicator {
	width: 14px;
	height: 14px;
	border: 1.5px solid #525262;
	border-radius: 4px;
	background-color: #0E0E13;
}
QCheckBox#XenonCheck::indicator:hover {
	border-color: @ACC@;
}
QCheckBox#XenonCheck::indicator:checked {
	border-color: @ACC@;
	background-color: @ACC@;
}
QCheckBox#XenonCheck:disabled {
	color: #5C5C6C;
}
QSpinBox#XenonSpin {
	background-color: #0E0E13;
	color: #F4F4F6;
	border: 1px solid #262630;
	border-radius: 7px;
	padding: 4px 8px;
	font-size: 12px;
	min-height: 22px;
}
QSpinBox#XenonSpin:focus {
	border-color: @ACC@;
}
)");
	qss.replace(QStringLiteral("@ACC@"), accHex);
	qss.replace(QStringLiteral("@HOVER@"), hoverHex);
	qss.replace(QStringLiteral("@BRIGHT@"), brightHex);
	qss.replace(QStringLiteral("@FG@"), fgHex);
	qss.replace(QStringLiteral("@ACC_14@"), rgba(pal.primary, 0.14));
	qss.replace(QStringLiteral("@ACC_18@"), rgba(pal.primary, 0.18));
	qss.replace(QStringLiteral("@ACC_24@"), rgba(pal.primary, 0.24));
	qss.replace(QStringLiteral("@ACC_30@"), rgba(pal.primary, 0.30));
	qss.replace(QStringLiteral("@ACC_55@"), rgba(pal.primary, 0.55));
	qss.replace(QStringLiteral("@ACC_60@"), rgba(pal.primary, 0.60));
	return qss;
}

[[nodiscard]] QFrame *CreateStudioCard(
		QWidget *parent,
		const QString &title,
		const QString &hint = QString()) {
	auto *card = new QFrame(parent);
	card->setObjectName(QStringLiteral("XenonCard"));
	auto *layout = new QVBoxLayout(card);
	layout->setContentsMargins(12, 10, 12, 10);
	layout->setSpacing(7);

	auto *titleLabel = new QLabel(title, card);
	titleLabel->setObjectName(QStringLiteral("XenonSectionTitle"));
	layout->addWidget(titleLabel);

	if (!hint.isEmpty()) {
		auto *hintLabel = new QLabel(hint, card);
		hintLabel->setObjectName(QStringLiteral("XenonMuted"));
		hintLabel->setWordWrap(true);
		layout->addWidget(hintLabel);
	}
	return card;
}

[[nodiscard]] QPixmap MakeCircleAvatarPixmap(const QImage &src, int size) {
	const auto pal = Theme::CurrentAccentPalette();
	auto ringCol = pal.primary;
	QPixmap out(size, size);
	out.fill(Qt::transparent);
	if (src.isNull()) {
		QPainter p(&out);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setBrush(QColor(22, 22, 30));
		ringCol.setAlpha(130);
		p.setPen(QPen(ringCol, 1.4));
		p.drawEllipse(1, 1, size - 2, size - 2);
		p.setPen(kXenonSubText);
		p.drawText(out.rect(), Qt::AlignCenter, QStringLiteral("NO"));
		return out;
	}
	const auto scaled = src.scaled(
		size,
		size,
		Qt::KeepAspectRatioByExpanding,
		Qt::SmoothTransformation);
	const auto cropX = std::max(0, (scaled.width() - size) / 2);
	const auto cropY = std::max(0, (scaled.height() - size) / 2);
	QPainter p(&out);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	QPainterPath clip;
	clip.addEllipse(0, 0, size, size);
	p.setClipPath(clip);
	p.drawImage(0, 0, scaled, cropX, cropY, size, size);
	p.setClipping(false);
	ringCol.setAlpha(165);
	p.setPen(QPen(ringCol, 1.4));
	p.drawEllipse(1, 1, size - 2, size - 2);
	return out;
}

[[nodiscard]] QString GenerateRandom888Digits() {
	auto s = QStringLiteral("8880");
	for (int i = 0; i < 7; ++i) {
		s.append(QString::number(base::RandomIndex(10)));
	}
	return s;
}

[[nodiscard]] std::vector<not_null<DocumentData*>> CollectAvailableStatusDocs(
		not_null<Main::Session*> session,
		int maxCount = 10) {
	auto docs = std::vector<not_null<DocumentData*>>();
	auto seen = std::vector<DocumentId>();
	const auto tryAdd = [&](DocumentData *doc) {
		if (!doc || !doc->sticker() || int(docs.size()) >= maxCount) {
			return;
		}
		if (std::find(seen.begin(), seen.end(), doc->id) != seen.end()) {
			return;
		}
		seen.push_back(doc->id);
		docs.push_back(doc);
	};

	const auto &statuses = session->data().emojiStatuses();
	for (const auto type : {
			Data::EmojiStatuses::Type::Recent,
			Data::EmojiStatuses::Type::Default,
			Data::EmojiStatuses::Type::Colored }) {
		for (const auto &id : statuses.list(type)) {
			if (id.documentId) {
				tryAdd(session->data().document(id.documentId));
			}
		}
	}
	if (int(docs.size()) < maxCount) {
		for (const auto &[doc, usedCount] : session->data().stickers().getRecentPack()) {
			(void)usedCount;
			tryAdd(doc);
		}
	}
	if (int(docs.size()) < maxCount) {
		for (const auto &[setId, set] : session->data().stickers().sets()) {
			(void)setId;
			if (!set) {
				continue;
			}
			for (const auto doc : set->stickers) {
				tryAdd(doc);
				if (int(docs.size()) >= maxCount) {
					break;
				}
			}
			if (int(docs.size()) >= maxCount) {
				break;
			}
		}
	}
	return docs;
}

void ClearLayoutItems(QLayout *layout) {
	while (auto *item = layout->takeAt(0)) {
		if (auto *widget = item->widget()) {
			widget->deleteLater();
		} else if (auto *childLayout = item->layout()) {
			ClearLayoutItems(childLayout);
		}
		delete item;
	}
}

// Live profile preview canvas matching Quote Studio's left column aesthetics.
class ProfilePreviewWidget final : public QWidget {
public:
	explicit ProfilePreviewWidget(QWidget *parent = nullptr)
	: QWidget(parent) {
		setMinimumHeight(256);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	}

	void setUser(UserData *user) {
		if (user) {
			_session = &user->session();
			_peerId = user->id;
		} else {
			_session = nullptr;
			_peerId = PeerId();
			_leftEmoji = nullptr;
			_leftEmojiKey.clear();
			_rightEmoji = nullptr;
			_rightEmojiKey.clear();
		}
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const QRectF outer = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
		QPainterPath clip;
		clip.addRoundedRect(outer, 10.0, 10.0);
		p.save();
		p.setClipPath(clip);

		p.fillRect(outer, QColor(0x0D, 0x0D, 0x12));

		const auto session = _session.get();
		const auto peer = (session && _peerId) ? session->data().peerLoaded(_peerId) : nullptr;
		const auto user = peer ? peer->asUser() : nullptr;
		const auto frozen = user && IsPeerLocallyFrozen(user);
		const auto inaccessible = user && (IsPeerLocallyInaccessible(user) || user->isInaccessible());
		const auto deletedOnly = inaccessible && !frozen;
		const auto bv = (user && !inaccessible) ? user->botVerifyDetails() : nullptr;

		// Subtle hero banner gradient matching original Telegram / dynamic accent.
		const auto pal = Theme::CurrentAccentPalette();
		QLinearGradient banner(outer.left(), outer.top(), outer.left(), outer.top() + 104);
		if (frozen) {
			banner.setColorAt(0.0, QColor(24, 52, 72, 200));
			banner.setColorAt(1.0, QColor(13, 13, 18, 0));
		} else if (deletedOnly) {
			banner.setColorAt(0.0, QColor(32, 34, 44, 180));
			banner.setColorAt(1.0, QColor(13, 13, 18, 0));
		} else {
			auto heroAccent = pal.primary;
			heroAccent.setAlpha(158);
			banner.setColorAt(0.0, heroAccent);
			banner.setColorAt(1.0, QColor(13, 13, 18, 0));
		}
		p.fillRect(QRectF(outer.left(), outer.top(), outer.width(), 108), banner);

		if (!user) {
			p.setPen(kXenonSubText);
			p.drawText(outer, Qt::AlignCenter, QStringLiteral("Пользователь не найден"));
			p.restore();
			return;
		}

		// Avatar centered.
		constexpr int kAvatarSize = 72;
		const int ax = int(std::lround((outer.width() - kAvatarSize) / 2.0));
		const int ay = 18;
		user->loadUserpic();
		auto view = user->createUserpicView();
		user->paintUserpic(p, view, ax, ay, kAvatarSize, true);

		// Subtle ring around avatar.
		auto accentRing = pal.hover;
		accentRing.setAlpha(155);
		p.setPen(QPen(frozen
			? QColor(94, 206, 255, 160)
			: (deletedOnly ? QColor(148, 148, 163, 95) : accentRing), 1.5));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(QRectF(ax - 1.5, ay - 1.5, kAvatarSize + 3.0, kAvatarSize + 3.0));

		// Name + native Telegram left badge (❄️ when frozen or BotVerify icon) + native right badges.
		const QString displayName = user->name();
		QFont nameFont = font();
		nameFont.setPixelSize(15);
		nameFont.setWeight(QFont::DemiBold);
		p.setFont(nameFont);
		const QFontMetrics fm(nameFont);

		const DocumentId leftDocId = frozen
			? ResolveTelegramSnowflakeDocumentId(session)
			: ((bv && bv->iconId) ? bv->iconId : DocumentId(0));
		const bool hasLeftBadge = frozen || (leftDocId != 0);
		if (leftDocId) {
			const auto key = Data::SerializeCustomEmojiId(leftDocId);
			if (!_leftEmoji || _leftEmojiKey != key) {
				_leftEmojiKey = key;
				const QPointer<ProfilePreviewWidget> guard(this);
				_leftEmoji = session->data().customEmojiManager().create(
					leftDocId,
					[guard] {
						if (guard) {
							guard->update();
						}
					},
					Data::CustomEmojiSizeTag::Normal);
			}
		} else {
			_leftEmoji = nullptr;
			_leftEmojiKey.clear();
		}
		const int leftBadgeW = hasLeftBadge
			? ((_leftEmoji ? _leftEmoji->width() : (Ui::Emoji::GetSizeNormal() / style::DevicePixelRatio())) + 4)
			: 0;

		const bool hasScamFake = !inaccessible && (user->isScam() || user->isFake());
		const bool hasVerified = !inaccessible && !hasScamFake && user->isVerified();
		const auto statusId = (!inaccessible && !hasScamFake && user->isPremium())
			? user->emojiStatusId()
			: EmojiStatusId();
		if (statusId) {
			const auto key = Data::EmojiStatusCustomId(statusId);
			if (!_rightEmoji || _rightEmojiKey != key) {
				_rightEmojiKey = key;
				const QPointer<ProfilePreviewWidget> guard(this);
				_rightEmoji = session->data().customEmojiManager().create(
					key,
					[guard] {
						if (guard) {
							guard->update();
						}
					},
					Data::CustomEmojiSizeTag::Normal);
			}
		} else {
			_rightEmoji = nullptr;
			_rightEmojiKey.clear();
		}
		const bool hasStatusEmoji = bool(_rightEmoji);
		const bool hasPremiumStar = !inaccessible && !hasScamFake && !hasVerified && !hasStatusEmoji && user->isPremium();

		int rightBadgeW = 0;
		if (hasScamFake) {
			rightBadgeW = 42;
		} else {
			if (hasVerified) {
				rightBadgeW += st::dialogsVerifiedIcon.width() + 4;
			}
			if (hasStatusEmoji) {
				rightBadgeW += _rightEmoji->width() + 4;
			} else if (hasPremiumStar) {
				rightBadgeW += st::dialogsPremiumIcon.icon.width() + 4;
			}
		}

		const int maxNameWidth = std::max(40, int(outer.width()) - 28 - leftBadgeW - rightBadgeW);
		const QString elidedName = fm.elidedText(displayName, Qt::ElideRight, maxNameWidth);
		const int textW = fm.horizontalAdvance(elidedName);
		const int totalRowW = leftBadgeW + textW + rightBadgeW;
		const int nameY = ay + kAvatarSize + 12;
		int curX = int(std::lround((outer.width() - totalRowW) / 2.0));
		const int by = nameY + (fm.height() - st::dialogsVerifiedIcon.height()) / 2;

		if (hasLeftBadge) {
			if (_leftEmoji) {
				const int ey = nameY + (fm.height() - _leftEmoji->width()) / 2;
				_leftEmoji->paint(p, {
					.textColor = st::dialogsVerifiedIconBg->c,
					.now = crl::now(),
					.position = QPoint(curX, ey),
				});
			} else if (const auto em = Ui::Emoji::Find(QStringLiteral("\u2744\uFE0F"))) {
				const auto size = Ui::Emoji::GetSizeNormal();
				const auto logical = size / style::DevicePixelRatio();
				Ui::Emoji::Draw(p, em, size, curX, nameY + (fm.height() - logical) / 2);
			}
			curX += leftBadgeW;
		}

		p.setPen(kXenonText);
		p.drawText(
			QRect(curX, nameY, textW + 2, fm.height()),
			Qt::AlignLeft | Qt::AlignVCenter,
			elidedName);
		curX += textW;

		if (hasScamFake) {
			const QRect pill(curX + 5, nameY + (fm.height() - 14) / 2, 36, 14);
			p.setPen(QPen(QColor(225, 45, 75, 200), 1.0));
			p.setBrush(QColor(200, 30, 58, 55));
			p.drawRoundedRect(pill, 4, 4);
			QFont bf = font();
			bf.setPixelSize(9);
			bf.setWeight(QFont::Bold);
			p.setFont(bf);
			p.setPen(QColor(255, 130, 150));
			p.drawText(pill, Qt::AlignCenter, user->isScam() ? QStringLiteral("SCAM") : QStringLiteral("FAKE"));
		} else {
			if (hasVerified) {
				st::dialogsVerifiedIcon.paint(p, curX + 4, by, width());
				curX += st::dialogsVerifiedIcon.width() + 4;
			}
			if (hasStatusEmoji) {
				const int ey = nameY + (fm.height() - _rightEmoji->width()) / 2;
				_rightEmoji->paint(p, {
					.textColor = pal.bright,
					.now = crl::now(),
					.position = QPoint(curX + 4, ey),
				});
			} else if (hasPremiumStar) {
				const int py = nameY + (fm.height() - st::dialogsPremiumIcon.icon.height()) / 2;
				st::dialogsPremiumIcon.icon.paint(p, curX + 4, py, width(), pal.bright);
			}
		}

		// Subtitle status line (authentic Telegram status).
		QFont subFont = font();
		subFont.setPixelSize(11);
		p.setFont(subFont);
		p.setPen(inaccessible ? kXenonSubText : pal.bright);
		const QString subText = inaccessible
			? tr::lng_status_offline(tr::now)
			: (user->isSelf()
				? tr::lng_status_online(tr::now)
				: tr::lng_status_recently(tr::now));
		const int subY = nameY + fm.height() + 2;
		p.drawText(QRect(12, subY, int(outer.width()) - 24, 16), Qt::AlignCenter, subText);

		// Authentic Telegram profile fields: completely omitted when inaccessible (Deleted / Frozen).
		if (!inaccessible) {
			const QRectF infoBox(12, subY + 24, outer.width() - 24, outer.height() - (subY + 36));
			p.setPen(QPen(kXenonBorder, 1.0));
			p.setBrush(QColor(0x12, 0x12, 0x17, 220));
			p.drawRoundedRect(infoBox, 8.0, 8.0);

			int ry = int(infoBox.top()) + 8;

			const auto drawNoteStrip = [&](const QString &noteText, bool warning) {
				if (noteText.isEmpty()) {
					return;
				}
				QFont nf = font();
				nf.setPixelSize(10);
				p.setFont(nf);
				const QFontMetrics nfm(nf);
				const int textWAvail = std::max(40, int(infoBox.width()) - 28);
				const QRect textBounds = nfm.boundingRect(
					QRect(0, 0, textWAvail, 70),
					Qt::AlignLeft | Qt::TextWordWrap,
					noteText);
				const int stripH = std::min(54, textBounds.height() + 10);
				if (ry + stripH < infoBox.bottom() - 4) {
					const QRectF stripRect(
						infoBox.left() + 6,
						ry,
						infoBox.width() - 12,
						stripH);
					p.setPen(Qt::NoPen);
					p.setBrush(warning
						? QColor(225, 45, 75, 28)
						: QColor(255, 255, 255, 16));
					p.drawRoundedRect(stripRect, 5.0, 5.0);
					p.setPen(warning
						? QColor(255, 152, 168)
						: QColor(0xA4, 0xAE, 0xBC));
					p.drawText(
						stripRect.adjusted(7, 4, -7, -4),
						Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap,
						noteText);
					ry += stripH + 6;
				}
			};

			if (user->isScam()) {
				drawNoteStrip(FormatScamWarningText(false), true);
			} else if (user->isFake()) {
				drawNoteStrip(FormatFakeWarningText(false), true);
			}
			if (bv && !bv->description.text.isEmpty()) {
				drawNoteStrip(bv->description.text, false);
			}

			const auto drawRow = [&](int &y, const QString &k, const QString &v, const QColor &vc = kXenonText) {
				if (y + 20 > infoBox.bottom() - 6) {
					return;
				}
				QFont vf = font();
				vf.setPixelSize(11);
				p.setFont(vf);
				p.setPen(vc);
				const QFontMetrics vfm(vf);
				const QString el = vfm.elidedText(v, Qt::ElideRight, int(infoBox.width()) - 20);
				p.drawText(QRect(int(infoBox.left()) + 10, y, int(infoBox.width()) - 20, 15), Qt::AlignLeft, el);
				y += 14;

				QFont kf = font();
				kf.setPixelSize(10);
				p.setFont(kf);
				p.setPen(kXenonSubText);
				p.drawText(QRect(int(infoBox.left()) + 10, y, int(infoBox.width()) - 20, 13), Qt::AlignLeft, k);
				y += 17;
			};

			const auto phone = user->phone();
			if (!phone.isEmpty()) {
				drawRow(ry, QStringLiteral("Телефон"), u'+' + phone);
			}
			const auto &handles = user->usernames();
			if (!handles.empty()) {
				QStringList parts;
				for (const auto &h : handles) {
					parts.push_back(u'@' + h);
				}
				drawRow(ry, QStringLiteral("Имя пользователя"), parts.join(QStringLiteral(" · ")), pal.bright);
			}
			const auto bio = user->about().trimmed();
			if (!bio.isEmpty()) {
				drawRow(ry, QStringLiteral("О себе"), bio);
			}
			const int localGifts = CustomGiftsCount(user);
			const int totalGifts = std::max(localGifts, user->peerGiftsCount());
			if (totalGifts > 0 || user->personalChannelId()) {
				QString extra;
				if (user->personalChannelId()) {
					extra = QStringLiteral("Канал #%1").arg(user->personalChannelId().bare);
				}
				if (totalGifts > 0) {
					if (!extra.isEmpty()) {
						extra += QStringLiteral(" · ");
					}
					extra += QStringLiteral("Подарки: %1").arg(totalGifts);
				}
				drawRow(ry, QStringLiteral("Профиль"), extra, pal.bright);
			}
		}

		p.restore();
		p.setPen(QPen(kXenonBorder, 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(outer, 10.0, 10.0);
	}

private:
	base::weak_ptr<Main::Session> _session;
	PeerId _peerId;
	std::unique_ptr<Ui::Text::CustomEmoji> _leftEmoji;
	QString _leftEmojiKey;
	std::unique_ptr<Ui::Text::CustomEmoji> _rightEmoji;
	QString _rightEmojiKey;
};

class LocalProfileBox final : public Ui::BoxContent {
public:
	LocalProfileBox(
		QWidget *,
		not_null<Window::SessionController*> controller,
		not_null<UserData*> user);

	void setInnerFocus() override;

protected:
	void prepare() override;
	void paintEvent(QPaintEvent *e) override;

private:
	[[nodiscard]] UserData *resolveUser() const;
	void showStatus(const QString &text);
	void refreshSummary();
	void setActiveTab(int index);
	void rebuildChips();
	void rebuildGiftsList();
	void buildUi();

	const not_null<Window::SessionController*> _controller;
	const base::weak_ptr<Main::Session> _sessionWeak;
	const PeerId _peerId;
	const bool _isSelf = false;
	const QString _initialName;

	XenonProfileBoxStyles _styles;
	ProfilePreviewWidget *_previewWidget = nullptr;
	QLabel *_overrideBadge = nullptr;
	QLabel *_statusBanner = nullptr;

	QPointer<QCheckBox> _premiumCheck;
	QPointer<QWidget> _chipsHost;
	QPointer<Xenongram::XenonFlowLayout> _chipsGrid;
	QPointer<QWidget> _giftsListHost;
	QPointer<QVBoxLayout> _giftsListLayout;

	std::array<QPushButton*, 3> _tabButtons{};
	QStackedWidget *_tabStack = nullptr;
	QLineEdit *_focusTarget = nullptr;

	// Sync helpers when Reset is clicked in-place.
	std::function<void()> _syncUiFromStore;
};

LocalProfileBox::LocalProfileBox(
	QWidget *,
	not_null<Window::SessionController*> controller,
	not_null<UserData*> user)
: _controller(controller)
, _sessionWeak(&user->session())
, _peerId(user->id)
, _isSelf(user->isSelf())
, _initialName(user->name()) {
}

UserData *LocalProfileBox::resolveUser() const {
	const auto session = _sessionWeak.get();
	if (!session) {
		return nullptr;
	}
	const auto peer = session->data().peerLoaded(_peerId);
	return peer ? peer->asUser() : nullptr;
}

void LocalProfileBox::showStatus(const QString &text) {
	if (_statusBanner) {
		_statusBanner->setText(text);
		_statusBanner->setVisible(!text.isEmpty());
	}
	refreshSummary();
}

void LocalProfileBox::refreshSummary() {
	if (_previewWidget) {
		_previewWidget->setUser(resolveUser());
		_previewWidget->update();
	}
	if (!_overrideBadge) {
		return;
	}
	const auto u = resolveUser();
	if (!u) {
		return;
	}
	const auto ov = GetProfileOverride(u);
	if (!ov || !ov->hasAnyOverride()) {
		_overrideBadge->hide();
		return;
	}
	_overrideBadge->show();
	if (ov->frozen.value_or(false)) {
		_overrideBadge->setText(QStringLiteral("Заморожен"));
	} else if (ov->deleted.value_or(false)) {
		_overrideBadge->setText(QStringLiteral("Удалён"));
	} else {
		int changedCount = 0;
		changedCount += (ov->firstName.has_value() || ov->lastName.has_value()) ? 1 : 0;
		changedCount += ov->about.has_value() ? 1 : 0;
		changedCount += ov->anonymousPhone.has_value() ? 1 : 0;
		changedCount += ov->nftUsernames.has_value() ? 1 : 0;
		changedCount += ov->premium.has_value() ? 1 : 0;
		changedCount += ov->verified.has_value() ? 1 : 0;
		changedCount += ov->botVerifyDetails.has_value() ? 1 : 0;
		changedCount += ov->freezeAppealDays.has_value() ? 1 : 0;
		changedCount += ov->scam.has_value() ? 1 : 0;
		changedCount += ov->fake.has_value() ? 1 : 0;
		changedCount += ov->personalChannelId.has_value() ? 1 : 0;
		changedCount += ov->emojiStatusId.has_value() ? 1 : 0;
		changedCount += (ov->customAvatar && !ov->customAvatar->isNull()) ? 1 : 0;
		changedCount += !ov->customGifts.empty() ? 1 : 0;
		_overrideBadge->setText(QStringLiteral("Правок: %1").arg(changedCount));
	}
}

void LocalProfileBox::rebuildChips() {
	if (!_chipsHost || !_chipsGrid) {
		return;
	}
	ClearLayoutItems(_chipsGrid);
	const auto u = resolveUser();
	if (!u) {
		return;
	}
	const auto ov = GetProfileOverride(u);
	if (!ov || !ov->nftUsernames.has_value()) {
		auto *hint = new QLabel(
			QStringLiteral("Используются стандартные юзернеймы."),
			_chipsHost);
		hint->setObjectName(QStringLiteral("XenonMuted"));
		_chipsGrid->addWidget(hint);
		return;
	}
	if (ov->nftUsernames->empty()) {
		auto *hint = new QLabel(QStringLiteral("Юзернеймы скрыты."), _chipsHost);
		hint->setObjectName(QStringLiteral("XenonMuted"));
		_chipsGrid->addWidget(hint);
		return;
	}
	for (const auto &handle : *ov->nftUsernames) {
		auto *chip = new QPushButton(QStringLiteral("@%1  ×").arg(handle), _chipsHost);
		chip->setObjectName(QStringLiteral("XenonChipBtn"));
		chip->setCursor(Qt::PointingHandCursor);
		QObject::connect(chip, &QPushButton::clicked, this, crl::guard(this, [this, handle] {
			if (const auto target = resolveUser()) {
				const auto latest = GetProfileOverride(target);
				if (!latest || !latest->nftUsernames) {
					return;
				}
				auto next = *latest->nftUsernames;
				next.erase(
					std::remove(next.begin(), next.end(), handle),
					next.end());
				SetNftUsernamesOverride(target, std::move(next));
				rebuildChips();
				refreshSummary();
			}
		}));
		_chipsGrid->addWidget(chip);
	}
}

void LocalProfileBox::rebuildGiftsList() {
	if (!_giftsListHost || !_giftsListLayout) {
		return;
	}
	ClearLayoutItems(_giftsListLayout);
	const auto u = resolveUser();
	if (!u) {
		return;
	}
	const auto custom = CustomGifts(u);
	if (custom.empty()) {
		auto *emptyLbl = new QLabel(
			QStringLiteral("Подарки ещё не добавлены."),
			_giftsListHost);
		emptyLbl->setObjectName(QStringLiteral("XenonMuted"));
		_giftsListLayout->addWidget(emptyLbl);
		return;
	}
	for (const auto &g : custom) {
		auto *rowCard = new QFrame(_giftsListHost);
		rowCard->setObjectName(QStringLiteral("XenonCard"));
		auto *rowL = new QHBoxLayout(rowCard);
		rowL->setContentsMargins(8, 5, 8, 5);
		rowL->setSpacing(6);
		const auto titleText = g.info.unique
			? Data::UniqueGiftName(*g.info.unique)
			: QStringLiteral("Gift #%1").arg(g.giftNum);
		auto *nameLbl = new QLabel(titleText, rowCard);
		auto *wearBtn = new QPushButton(QStringLiteral("★ Статус"), rowCard);
		wearBtn->setObjectName(QStringLiteral("XenonBtn"));
		auto *delBtn = new QPushButton(QStringLiteral("×"), rowCard);
		delBtn->setObjectName(QStringLiteral("XenonIconDangerBtn"));
		rowL->addWidget(nameLbl, 1);
		rowL->addWidget(wearBtn);
		rowL->addWidget(delBtn);

		const auto giftCopy = g;
		QObject::connect(wearBtn, &QPushButton::clicked, this, crl::guard(this, [this, giftCopy, titleText] {
			if (const auto target = resolveUser(); target && giftCopy.info.unique) {
				if (!target->isPremium()) {
					SetPremiumOverride(target, true);
					if (_premiumCheck) {
						const QSignalBlocker blockPremium(_premiumCheck);
						_premiumCheck->setChecked(true);
					}
				}
				const auto statusId = target->owner().emojiStatuses().fromUniqueGift(
					*giftCopy.info.unique);
				SetEmojiStatusOverride(target, statusId);
				showStatus(QStringLiteral("NFT \"%1\" установлен в статус.").arg(titleText));
			}
		}));
		const auto giftId = g.info.id;
		QObject::connect(delBtn, &QPushButton::clicked, this, crl::guard(this, [this, giftId, titleText] {
			if (const auto target = resolveUser()) {
				RemoveCustomGift(target, giftId);
				rebuildGiftsList();
				showStatus(QStringLiteral("Подарок \"%1\" удалён.").arg(titleText));
			}
		}));
		_giftsListLayout->addWidget(rowCard);
	}
}

void LocalProfileBox::setInnerFocus() {
	if (_focusTarget && _focusTarget->isVisible()) {
		_focusTarget->setFocus();
	} else {
		setFocus();
	}
}

void LocalProfileBox::setActiveTab(int index) {
	const int clamped = std::clamp(index, 0, int(_tabButtons.size()) - 1);
	if (_tabStack) {
		_tabStack->setCurrentIndex(clamped);
	}
	for (int i = 0; i < int(_tabButtons.size()); ++i) {
		if (_tabButtons[i]) {
			_tabButtons[i]->setChecked(i == clamped);
		}
	}
}

void LocalProfileBox::prepare() {
	setStyle(_styles.box);
	setNoContentMargin(true);
	setTitle(rpl::single(QStringLiteral("Xenongram · Локальный профиль")));

	auto closeBtn = object_ptr<XenonCloseButton>(this);
	closeBtn->setClickedCallback([=] {
		closeBox();
	});
	addTopButton(std::move(closeBtn));

	buildUi();

	addLeftButton(
		rpl::single(QStringLiteral("Сбросить всё")),
		crl::guard(this, [=] {
			if (const auto u = resolveUser()) {
				ResetProfileOverride(u);
			}
			if (_syncUiFromStore) {
				_syncUiFromStore();
			}
			showStatus(QStringLiteral("Изменения сброшены."));
		}),
		_styles.cancelButton);

	addButton(
		rpl::single(QStringLiteral("Готово")),
		[=] { closeBox(); },
		_styles.doneButton);

	const auto winSize = _controller->widget()->size();
	const auto boxWidth = std::clamp(winSize.width() - 48, 660, 880);
	const auto boxHeight = std::clamp(winSize.height() - 140, 460, 580);
	setDimensions(boxWidth, boxHeight, true);

	refreshSummary();
}

void LocalProfileBox::paintEvent(QPaintEvent *e) {
	Ui::BoxContent::paintEvent(e);
	QPainter p(this);
	p.setPen(QPen(kXenonBorder, 1.0));
	p.drawLine(0, 0, width(), 0);
	p.drawLine(0, height() - 1, width(), height() - 1);
}

void LocalProfileBox::buildUi() {
	const auto session = _sessionWeak.get();
	const auto user = resolveUser();
	if (!session || !user) {
		closeBox();
		return;
	}

	setObjectName(QStringLiteral("XenonStudioRoot"));
	setStyleSheet(StudioStyleSheet());

	auto *outerLayout = new QVBoxLayout(this);
	outerLayout->setContentsMargins(14, 8, 14, 10);
	outerLayout->setSpacing(10);

	// Top Quote-Studio-style segmented tab strip.
	auto *tabCard = new QFrame(this);
	tabCard->setObjectName(QStringLiteral("XenonCard"));
	auto *tabLayout = new QHBoxLayout(tabCard);
	tabLayout->setContentsMargins(8, 6, 8, 6);
	tabLayout->setSpacing(8);

	auto *tabGroup = new QButtonGroup(tabCard);
	tabGroup->setExclusive(true);
	const QStringList tabTitles = {
		QStringLiteral("Аккаунт и вид"),
		QStringLiteral("Fragment и ссылки"),
		QStringLiteral("Статус и NFT-гифты"),
	};
	for (int i = 0; i < 3; ++i) {
		auto *btn = new QPushButton(tabTitles[i], tabCard);
		btn->setObjectName(QStringLiteral("XenonTabBtn"));
		btn->setCheckable(true);
		btn->setChecked(i == 0);
		btn->setCursor(Qt::PointingHandCursor);
		tabGroup->addButton(btn, i);
		tabLayout->addWidget(btn, 1);
		_tabButtons[i] = btn;
		QObject::connect(btn, &QPushButton::clicked, this, [=] {
			setActiveTab(i);
		});
	}
	outerLayout->addWidget(tabCard);

	// 40 / 60 Studio split matching QuoteBox.
	auto *columns = new QHBoxLayout();
	columns->setContentsMargins(0, 0, 0, 0);
	columns->setSpacing(12);

	// --- Left Column (40%): Live Profile Preview + Status ---
	auto *leftCard = new QFrame(this);
	leftCard->setObjectName(QStringLiteral("XenonCard"));
	leftCard->setMinimumWidth(258);
	leftCard->setMaximumWidth(320);
	auto *leftLayout = new QVBoxLayout(leftCard);
	leftLayout->setContentsMargins(10, 10, 10, 10);
	leftLayout->setSpacing(8);

	auto *prevHeader = new QHBoxLayout();
	prevHeader->setSpacing(6);
	auto *prevTitle = new QLabel(QStringLiteral("Предпросмотр"), leftCard);
	prevTitle->setObjectName(QStringLiteral("XenonSectionTitle"));
	_overrideBadge = new QLabel(leftCard);
	_overrideBadge->setObjectName(QStringLiteral("XenonBadge"));
	prevHeader->addWidget(prevTitle);
	prevHeader->addStretch(1);
	prevHeader->addWidget(_overrideBadge);
	leftLayout->addLayout(prevHeader);

	_previewWidget = new ProfilePreviewWidget(leftCard);
	_previewWidget->setUser(user);
	leftLayout->addWidget(_previewWidget, 1);

	_statusBanner = new QLabel(leftCard);
	_statusBanner->setObjectName(QStringLiteral("XenonStatusBanner"));
	_statusBanner->setWordWrap(true);
	_statusBanner->hide();
	leftLayout->addWidget(_statusBanner);

	columns->addWidget(leftCard, 40);

	// --- Right Column (60%): Tabbed Scrollable Controls ---
	_tabStack = new QStackedWidget(this);

	const auto makeScrollPage = [&]() -> std::pair<QScrollArea*, QVBoxLayout*> {
		auto *scroll = new QScrollArea(_tabStack);
		scroll->setObjectName(QStringLiteral("XenonScrollArea"));
		scroll->setWidgetResizable(true);
		scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		scroll->setFrameShape(QFrame::NoFrame);
		auto *host = new QWidget(scroll);
		host->setObjectName(QStringLiteral("XenonScrollContent"));
		auto *layout = new QVBoxLayout(host);
		layout->setContentsMargins(0, 0, 5, 0);
		layout->setSpacing(10);
		scroll->setWidget(host);
		return { scroll, layout };
	};

	const auto currentOverride = GetProfileOverride(user).value_or(LocalProfileOverride{});

	// ===================== TAB 0: Account & Identity =====================
	const auto [page0, page0Layout] = makeScrollPage();

	auto *stateCard = CreateStudioCard(
		page0->widget(),
		QStringLiteral("Состояние аккаунта и метки"),
		_isSelf
			? QStringLiteral("Заморозка включает системный баннер в чатах, блок отправки и вид Deleted со статусом.")
			: QStringLiteral("Заморозка или удаление делают профиль идентичным реальному Telegram."));
	auto *stateLayout = qobject_cast<QVBoxLayout*>(stateCard->layout());

	auto *frozenWrap = new Xenongram::XenonWrapCheck(
		QStringLiteral("Заморозить аккаунт (Deleted Account + снежинка)"),
		stateCard);
	auto *frozenCheck = frozenWrap->check();
	frozenCheck->setChecked(currentOverride.frozen.value_or(false));

	Xenongram::XenonWrapCheck *keepSelfWrap = nullptr;
	QCheckBox *keepSelfCheck = nullptr;
	QSpinBox *appealDaysSpin = nullptr;
	QPushButton *previewFreezeBoxBtn = nullptr;
	if (_isSelf) {
		keepSelfWrap = new Xenongram::XenonWrapCheck(
			QStringLiteral("Оставить моё имя/фото (показывать только баннеры заморозки)"),
			stateCard);
		keepSelfCheck = keepSelfWrap->check();
		keepSelfCheck->setChecked(currentOverride.selfKeepIdentity.value_or(false));
		keepSelfWrap->setEnabled(frozenCheck->isChecked());
		keepSelfCheck->setEnabled(frozenCheck->isChecked());
	}

	auto *deletedWrap = new Xenongram::XenonWrapCheck(
		QStringLiteral("Удалить аккаунт (Deleted Account + пустая аватарка)"),
		stateCard);
	auto *deletedCheck = deletedWrap->check();
	deletedCheck->setChecked(currentOverride.deleted.value_or(false));

	auto *badgesGrid = new QGridLayout();
	badgesGrid->setContentsMargins(0, 4, 0, 0);
	badgesGrid->setSpacing(6);

	auto *premiumCheck = new QCheckBox(QStringLiteral("Telegram Premium ★"), stateCard);
	premiumCheck->setObjectName(QStringLiteral("XenonCheck"));
	premiumCheck->setChecked(currentOverride.premium.value_or(user->isPremium()));
	_premiumCheck = premiumCheck;

	auto *verifiedCheck = new QCheckBox(QStringLiteral("Синяя галочка Telegram ✓"), stateCard);
	verifiedCheck->setObjectName(QStringLiteral("XenonCheck"));
	verifiedCheck->setChecked(currentOverride.verified.value_or(user->isVerified()));

	auto *scamCheck = new QCheckBox(QStringLiteral("Метка SCAM"), stateCard);
	scamCheck->setObjectName(QStringLiteral("XenonCheck"));
	scamCheck->setChecked(currentOverride.scam.value_or(user->isScam()));

	auto *fakeCheck = new QCheckBox(QStringLiteral("Метка FAKE"), stateCard);
	fakeCheck->setObjectName(QStringLiteral("XenonCheck"));
	fakeCheck->setChecked(currentOverride.fake.value_or(user->isFake()));

	badgesGrid->addWidget(premiumCheck, 0, 0);
	badgesGrid->addWidget(verifiedCheck, 0, 1);
	badgesGrid->addWidget(scamCheck, 1, 0);
	badgesGrid->addWidget(fakeCheck, 1, 1);

	stateLayout->addWidget(frozenWrap);
	if (keepSelfWrap) {
		stateLayout->addWidget(keepSelfWrap);
		auto *freezeOptsRow = new Xenongram::XenonFlowLayout(6, 6);
		auto *appealLbl = new QLabel(QStringLiteral("Апелляция:"), stateCard);
		appealLbl->setObjectName(QStringLiteral("XenonMuted"));
		appealDaysSpin = new QSpinBox(stateCard);
		appealDaysSpin->setObjectName(QStringLiteral("XenonSpin"));
		appealDaysSpin->setRange(1, 90);
		appealDaysSpin->setSuffix(QStringLiteral(" дн."));
		appealDaysSpin->setValue(currentOverride.freezeAppealDays.value_or(30));
		previewFreezeBoxBtn = new QPushButton(QStringLiteral("Окно заморозки"), stateCard);
		previewFreezeBoxBtn->setObjectName(QStringLiteral("XenonBtn"));
		previewFreezeBoxBtn->setCursor(Qt::PointingHandCursor);
		freezeOptsRow->addWidget(appealLbl);
		freezeOptsRow->addWidget(appealDaysSpin);
		freezeOptsRow->addWidget(previewFreezeBoxBtn);
		stateLayout->addLayout(freezeOptsRow);
	}
	stateLayout->addWidget(deletedWrap);
	stateLayout->addLayout(badgesGrid);
	page0Layout->addWidget(stateCard);

	PrewarmOfficialVerifyIcons(session);

	// Authentic Telegram & Organization Verification Card using real server icons from Telegram.
	auto *verifyCard = CreateStudioCard(
		page0->widget(),
		QStringLiteral("Верификация аккаунта (оригинальные иконки Telegram)"),
		QStringLiteral("Берёт настоящие иконки верификации с серверов Telegram (@monk, @cold или любой @username / ID). Вместо «Hold» можно вписать любое название."));
	auto *verifyLayout = qobject_cast<QVBoxLayout*>(verifyCard->layout());

	auto *verifyPresetsRow = new Xenongram::XenonFlowLayout(6, 6);
	auto *tgOfficialBtn = new QPushButton(QStringLiteral("Telegram Official (@monk)"), verifyCard);
	tgOfficialBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	tgOfficialBtn->setCursor(Qt::PointingHandCursor);
	auto *orgPresetBtn = new QPushButton(QStringLiteral("Организация (@cold)"), verifyCard);
	orgPresetBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	orgPresetBtn->setCursor(Qt::PointingHandCursor);
	auto *clearVerifyBtn = new QPushButton(QStringLiteral("✕ Снять"), verifyCard);
	clearVerifyBtn->setObjectName(QStringLiteral("XenonBtn"));
	clearVerifyBtn->setCursor(Qt::PointingHandCursor);
	verifyPresetsRow->addWidget(tgOfficialBtn);
	verifyPresetsRow->addWidget(orgPresetBtn);
	verifyPresetsRow->addWidget(clearVerifyBtn);
	verifyLayout->addLayout(verifyPresetsRow);

	const auto initialBv = currentOverride.botVerifyDetails.has_value()
		? std::optional<Ui::BotVerifyDetails>(*currentOverride.botVerifyDetails)
		: (user->botVerifyDetails()
			? std::optional<Ui::BotVerifyDetails>(*user->botVerifyDetails())
			: std::nullopt);

	const auto extractInitialOrg = [](const std::optional<Ui::BotVerifyDetails> &bv) -> QString {
		if (!bv || bv->description.text.isEmpty()) {
			return QString();
		}
		static const QRegularExpression kQuotedRe(QStringLiteral("[\"«]([^\"»]+)[\"»]"));
		const auto m = kQuotedRe.match(bv->description.text);
		return m.hasMatch() ? m.captured(1).trimmed() : QString();
	};

	auto *orgRow = new QHBoxLayout();
	orgRow->setSpacing(6);
	auto *orgEdit = new QLineEdit(extractInitialOrg(initialBv), verifyCard);
	orgEdit->setObjectName(QStringLiteral("XenonInput"));
	orgEdit->setPlaceholderText(QStringLiteral("Название организации вместо Hold (любое...)"));
	auto *applyOrgBtn = new QPushButton(QStringLiteral("Применить"), verifyCard);
	applyOrgBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	applyOrgBtn->setCursor(Qt::PointingHandCursor);
	orgRow->addWidget(orgEdit, 1);
	orgRow->addWidget(applyOrgBtn);
	verifyLayout->addLayout(orgRow);

	auto *sourceRow = new QHBoxLayout();
	sourceRow->setSpacing(6);
	auto *verifySourceEdit = new QLineEdit(
		(initialBv && initialBv->iconId)
			? QString::number(initialBv->iconId)
			: QString(),
		verifyCard);
	verifySourceEdit->setObjectName(QStringLiteral("XenonInput"));
	verifySourceEdit->setPlaceholderText(QStringLiteral("Иконка с любого @username (напр. @monk, @cold) или Emoji ID"));
	auto *fetchIconBtn = new QPushButton(QStringLiteral("Взять иконку"), verifyCard);
	fetchIconBtn->setObjectName(QStringLiteral("XenonBtn"));
	fetchIconBtn->setCursor(Qt::PointingHandCursor);
	sourceRow->addWidget(verifySourceEdit, 1);
	sourceRow->addWidget(fetchIconBtn);
	verifyLayout->addLayout(sourceRow);

	auto *customVerifyRow = new QHBoxLayout();
	customVerifyRow->setSpacing(6);
	auto *customVerifyEdit = new QLineEdit(
		initialBv ? initialBv->description.text : QString(),
		verifyCard);
	customVerifyEdit->setObjectName(QStringLiteral("XenonInput"));
	customVerifyEdit->setPlaceholderText(QStringLiteral("Или свой произвольный текст верификации..."));
	auto *applyCustomVerifyBtn = new QPushButton(QStringLiteral("Задать текст"), verifyCard);
	applyCustomVerifyBtn->setObjectName(QStringLiteral("XenonBtn"));
	applyCustomVerifyBtn->setCursor(Qt::PointingHandCursor);
	customVerifyRow->addWidget(customVerifyEdit, 1);
	customVerifyRow->addWidget(applyCustomVerifyBtn);
	verifyLayout->addLayout(customVerifyRow);

	page0Layout->addWidget(verifyCard);

	const auto activeIconId = std::make_shared<DocumentId>(
		(initialBv && initialBv->iconId) ? initialBv->iconId : DocumentId(0));

	const auto updateBadgeChecksEnabled = crl::guard(this, [=] {
		const bool hidden = deletedCheck->isChecked()
			|| (frozenCheck->isChecked() && (!keepSelfCheck || !keepSelfCheck->isChecked()));
		if (keepSelfWrap) {
			keepSelfWrap->setEnabled(frozenCheck->isChecked());
		}
		if (keepSelfCheck) {
			keepSelfCheck->setEnabled(frozenCheck->isChecked());
		}
		if (appealDaysSpin) {
			appealDaysSpin->setEnabled(frozenCheck->isChecked());
		}
		premiumCheck->setEnabled(!hidden);
		verifiedCheck->setEnabled(!hidden);
		scamCheck->setEnabled(!hidden);
		fakeCheck->setEnabled(!hidden);
		verifyCard->setEnabled(!hidden);
	});
	updateBadgeChecksEnabled();

	const auto applyResolvedIconAndText = crl::guard(this, [=](
			const QString &sourceHandle,
			const QString &desc,
			bool alsoOfficialCheck,
			const QString &statusOk) {
		const auto u = resolveUser();
		if (!u) {
			return;
		}
		showStatus(QStringLiteral("Загружаем оригинальную иконку Telegram (%1)...").arg(sourceHandle));
		ResolveBotVerifyIconFromUsername(
			&u->session(),
			sourceHandle,
			crl::guard(this, [=](DocumentId iconId, QString error) {
				const auto target = resolveUser();
				if (!target) {
					return;
				}
				if (!iconId) {
					showStatus(error.isEmpty()
						? QStringLiteral("Не удалось получить иконку верификации.")
						: error);
					return;
				}
				*activeIconId = iconId;
				verifySourceEdit->setText(QString::number(iconId));
				customVerifyEdit->setText(desc);
				if (alsoOfficialCheck) {
					const QSignalBlocker b(verifiedCheck);
					verifiedCheck->setChecked(true);
					SetVerifiedOverride(target, true);
				}
				SetBotVerifyOverride(target, Ui::BotVerifyDetails{
					.iconId = iconId,
					.description = { desc },
				});
				showStatus(statusOk);
			}));
	});

	const auto applyOrgVerification = crl::guard(this, [=] {
		const auto rawOrg = orgEdit->text().trimmed();
		const auto orgName = rawOrg.isEmpty() ? QStringLiteral("Hold") : rawOrg;
		if (rawOrg.isEmpty()) {
			orgEdit->setText(orgName);
		}
		const auto desc = FormatOrganizationVerifyText(orgName);
		const auto src = verifySourceEdit->text().trimmed().isEmpty()
			? QStringLiteral("cold")
			: verifySourceEdit->text().trimmed();
		applyResolvedIconAndText(
			src,
			desc,
			false,
			QStringLiteral("Верификация организации «%1» установлена.").arg(orgName));
	});

	QObject::connect(tgOfficialBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		applyResolvedIconAndText(
			QStringLiteral("monk"),
			FormatTelegramOfficialVerifyText(),
			true,
			QStringLiteral("Установлена оригинальная верификация Telegram."));
	}));
	QObject::connect(orgPresetBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		const auto rawOrg = orgEdit->text().trimmed();
		const auto orgName = rawOrg.isEmpty() ? QStringLiteral("Hold") : rawOrg;
		if (rawOrg.isEmpty()) {
			orgEdit->setText(orgName);
		}
		applyResolvedIconAndText(
			QStringLiteral("cold"),
			FormatOrganizationVerifyText(orgName),
			false,
			QStringLiteral("Верификация организации «%1» установлена.").arg(orgName));
	}));
	QObject::connect(applyOrgBtn, &QPushButton::clicked, this, applyOrgVerification);
	QObject::connect(orgEdit, &QLineEdit::returnPressed, this, applyOrgVerification);

	const auto fetchCustomSourceIcon = crl::guard(this, [=] {
		const auto src = verifySourceEdit->text().trimmed();
		if (src.isEmpty()) {
			showStatus(QStringLiteral("Введите @username (напр. @monk, @cold) или Custom Emoji ID."));
			return;
		}
		const auto descNow = customVerifyEdit->text().trimmed().isEmpty()
			? FormatOrganizationVerifyText(orgEdit->text())
			: customVerifyEdit->text().trimmed();
		applyResolvedIconAndText(
			src,
			descNow,
			false,
			QStringLiteral("Оригинальная иконка из %1 применена.").arg(src));
	});
	QObject::connect(fetchIconBtn, &QPushButton::clicked, this, fetchCustomSourceIcon);
	QObject::connect(verifySourceEdit, &QLineEdit::returnPressed, this, fetchCustomSourceIcon);

	QObject::connect(clearVerifyBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			*activeIconId = 0;
			SetBotVerifyOverride(u, std::nullopt);
			customVerifyEdit->clear();
			verifySourceEdit->clear();
			showStatus(QStringLiteral("Верификация снята."));
		}
	}));
	QObject::connect(applyCustomVerifyBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			const auto text = customVerifyEdit->text().trimmed();
			if (text.isEmpty()) {
				SetBotVerifyOverride(u, std::nullopt);
				showStatus(QStringLiteral("Текст верификации снят."));
				return;
			}
			if (*activeIconId != 0) {
				SetBotVerifyOverride(u, Ui::BotVerifyDetails{
					.iconId = *activeIconId,
					.description = { text },
				});
				showStatus(QStringLiteral("Свой текст верификации применён."));
			} else {
				const auto src = verifySourceEdit->text().trimmed().isEmpty()
					? QStringLiteral("cold")
					: verifySourceEdit->text().trimmed();
				applyResolvedIconAndText(
					src,
					text,
					false,
					QStringLiteral("Свой текст верификации применён."));
			}
		}
	}));
	if (appealDaysSpin) {
		QObject::connect(
			appealDaysSpin,
			QOverload<int>::of(&QSpinBox::valueChanged),
			this,
			crl::guard(this, [=](int days) {
				if (const auto u = resolveUser()) {
					SetFreezeAppealDaysOverride(u, days);
					showStatus(QStringLiteral("Срок апелляции: %1 дн.").arg(days));
				}
			}));
	}
	if (previewFreezeBoxBtn) {
		QObject::connect(previewFreezeBoxBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
			if (const auto u = resolveUser()) {
				if (!IsPeerLocallyFrozen(u)) {
					const QSignalBlocker bf(frozenCheck);
					frozenCheck->setChecked(true);
					if (deletedCheck->isChecked()) {
						const QSignalBlocker bd(deletedCheck);
						deletedCheck->setChecked(false);
					}
					SetAccountStateOverride(u, true, std::nullopt);
					updateBadgeChecksEnabled();
				}
				_controller->show(Box(FrozenInfoBox, session, FreezeInfoStyleOverride()));
			}
		}));
	}

	QObject::connect(frozenCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			auto nextDeleted = GetProfileOverride(u).value_or(LocalProfileOverride{}).deleted;
			if (checked && deletedCheck->isChecked()) {
				const QSignalBlocker blockDel(deletedCheck);
				deletedCheck->setChecked(false);
				nextDeleted = std::nullopt;
			}
			SetAccountStateOverride(
				u,
				checked ? std::optional<bool>(true) : std::nullopt,
				nextDeleted);
			updateBadgeChecksEnabled();
			showStatus(checked
				? QStringLiteral("Заморозка включена.")
				: QStringLiteral("Заморозка снята."));
		}
	}));
	if (keepSelfCheck) {
		QObject::connect(keepSelfCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
			if (const auto u = resolveUser()) {
				SetSelfKeepIdentityOverride(
					u,
					checked ? std::optional<bool>(true) : std::nullopt);
				updateBadgeChecksEnabled();
				showStatus(checked
					? QStringLiteral("Имя и фото сохранены (только баннеры заморозки).")
					: QStringLiteral("Обычный вид замороженного аккаунта."));
			}
		}));
	}
	QObject::connect(deletedCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			auto nextFrozen = GetProfileOverride(u).value_or(LocalProfileOverride{}).frozen;
			if (checked && frozenCheck->isChecked()) {
				const QSignalBlocker blockFrozen(frozenCheck);
				frozenCheck->setChecked(false);
				nextFrozen = std::nullopt;
			}
			SetAccountStateOverride(
				u,
				nextFrozen,
				checked ? std::optional<bool>(true) : std::nullopt);
			updateBadgeChecksEnabled();
			showStatus(checked
				? QStringLiteral("Удалённый аккаунт включён.")
				: QStringLiteral("Удалённый аккаунт снят."));
		}
	}));
	QObject::connect(premiumCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			SetPremiumOverride(u, checked);
			showStatus(checked
				? QStringLiteral("Telegram Premium включён.")
				: QStringLiteral("Telegram Premium отключён."));
		}
	}));
	QObject::connect(verifiedCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			SetVerifiedOverride(u, checked);
			showStatus(checked
				? QStringLiteral("Галочка верификации включена.")
				: QStringLiteral("Галочка верификации снята."));
		}
	}));
	QObject::connect(scamCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			auto nextFake = GetProfileOverride(u).value_or(LocalProfileOverride{}).fake;
			if (checked && fakeCheck->isChecked()) {
				const QSignalBlocker b(fakeCheck);
				fakeCheck->setChecked(false);
				nextFake = false;
			}
			SetScamFakeOverride(u, checked, nextFake);
			showStatus(checked
				? QStringLiteral("Метка SCAM установлена.")
				: QStringLiteral("Метка SCAM снята."));
		}
	}));
	QObject::connect(fakeCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			auto nextScam = GetProfileOverride(u).value_or(LocalProfileOverride{}).scam;
			if (checked && scamCheck->isChecked()) {
				const QSignalBlocker b(scamCheck);
				scamCheck->setChecked(false);
				nextScam = false;
			}
			SetScamFakeOverride(u, nextScam, checked);
			showStatus(checked
				? QStringLiteral("Метка FAKE установлена.")
				: QStringLiteral("Метка FAKE снята."));
		}
	}));

	// Identity Card (Name, Bio, Avatar)
	auto *idCard = CreateStudioCard(
		page0->widget(),
		QStringLiteral("Имя, описание (Bio) и аватарка"));
	auto *idLayout = qobject_cast<QVBoxLayout*>(idCard->layout());

	auto *nameRow = new QHBoxLayout();
	nameRow->setSpacing(6);
	auto *firstEdit = new QLineEdit(
		currentOverride.firstName.value_or(user->firstName),
		idCard);
	firstEdit->setObjectName(QStringLiteral("XenonInput"));
	firstEdit->setPlaceholderText(QStringLiteral("Имя"));
	_focusTarget = firstEdit;
	auto *lastEdit = new QLineEdit(
		currentOverride.lastName.value_or(user->lastName),
		idCard);
	lastEdit->setObjectName(QStringLiteral("XenonInput"));
	lastEdit->setPlaceholderText(QStringLiteral("Фамилия"));
	auto *applyNameBtn = new QPushButton(QStringLiteral("Задать"), idCard);
	applyNameBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	auto *clearNameBtn = new QPushButton(QStringLiteral("Сброс"), idCard);
	clearNameBtn->setObjectName(QStringLiteral("XenonBtn"));
	nameRow->addWidget(firstEdit, 1);
	nameRow->addWidget(lastEdit, 1);
	nameRow->addWidget(applyNameBtn);
	nameRow->addWidget(clearNameBtn);
	idLayout->addLayout(nameRow);

	auto *bioEdit = new QPlainTextEdit(idCard);
	bioEdit->setObjectName(QStringLiteral("XenonTextEdit"));
	bioEdit->setPlaceholderText(QStringLiteral("Описание профиля (Bio)..."));
	bioEdit->setFixedHeight(58);
	bioEdit->setPlainText(currentOverride.about.value_or(user->about()));
	idLayout->addWidget(bioEdit);

	auto *bioBtnRow = new QHBoxLayout();
	bioBtnRow->setSpacing(6);
	bioBtnRow->addStretch(1);
	auto *clearBioBtn = new QPushButton(QStringLiteral("Сбросить Bio"), idCard);
	clearBioBtn->setObjectName(QStringLiteral("XenonBtn"));
	auto *applyBioBtn = new QPushButton(QStringLiteral("Сохранить Bio"), idCard);
	applyBioBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	bioBtnRow->addWidget(clearBioBtn);
	bioBtnRow->addWidget(applyBioBtn);
	idLayout->addLayout(bioBtnRow);

	auto *avatarRow = new QHBoxLayout();
	avatarRow->setSpacing(8);
	auto *avatarThumb = new QLabel(idCard);
	avatarThumb->setFixedSize(42, 42);
	const auto refreshAvatarThumb = crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			if (const auto custom = CustomAvatarImage(u)) {
				avatarThumb->setPixmap(MakeCircleAvatarPixmap(*custom, 42));
				return;
			}
		}
		avatarThumb->setPixmap(MakeCircleAvatarPixmap(QImage(), 42));
	});
	refreshAvatarThumb();

	auto *pickAvatarBtn = new QPushButton(QStringLiteral("Файл"), idCard);
	pickAvatarBtn->setObjectName(QStringLiteral("XenonBtn"));
	auto *paintAvatarBtn = new QPushButton(QStringLiteral("Paint"), idCard);
	paintAvatarBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	auto *clearAvatarBtn = new QPushButton(QStringLiteral("Сброс"), idCard);
	clearAvatarBtn->setObjectName(QStringLiteral("XenonIconDangerBtn"));
	avatarRow->addWidget(avatarThumb);
	avatarRow->addWidget(pickAvatarBtn);
	avatarRow->addWidget(paintAvatarBtn);
	avatarRow->addWidget(clearAvatarBtn);
	avatarRow->addStretch(1);
	idLayout->addLayout(avatarRow);
	page0Layout->addWidget(idCard);
	page0Layout->addStretch(1);

	QObject::connect(applyNameBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			const auto first = firstEdit->text().trimmed();
			const auto last = lastEdit->text().trimmed();
			SetNameOverride(
				u,
				first.isEmpty() ? std::optional<QString>() : first,
				last.isEmpty() ? std::optional<QString>() : last);
			showStatus(QStringLiteral("Имя обновлено."));
		}
	}));
	QObject::connect(clearNameBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetNameOverride(u, std::nullopt, std::nullopt);
			firstEdit->setText(u->firstName);
			lastEdit->setText(u->lastName);
			showStatus(QStringLiteral("Имя сброшено."));
		}
	}));
	QObject::connect(applyBioBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetAboutOverride(u, bioEdit->toPlainText().trimmed());
			showStatus(QStringLiteral("Описание (Bio) сохранено."));
		}
	}));
	QObject::connect(clearBioBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetAboutOverride(u, std::nullopt);
			bioEdit->setPlainText(u->about());
			showStatus(QStringLiteral("Описание сброшено."));
		}
	}));
	QObject::connect(pickAvatarBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		FileDialog::GetOpenPath(
			window(),
			QStringLiteral("Выберите аватарку"),
			FileDialog::ImagesFilter(),
			crl::guard(this, [=](FileDialog::OpenResult &&res) {
				if (res.paths.isEmpty() && res.remoteContent.isEmpty()) {
					return;
				}
				const QImage img = !res.paths.isEmpty()
					? QImage(res.paths.front())
					: QImage::fromData(res.remoteContent);
				if (img.isNull()) {
					showStatus(QStringLiteral("Не удалось открыть изображение."));
					return;
				}
				if (const auto u = resolveUser()) {
					SetCustomAvatar(u, std::move(img));
					refreshAvatarThumb();
					showStatus(QStringLiteral("Аватарка установлена."));
				}
			}));
	}));
	QObject::connect(paintAvatarBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		QImage initial;
		if (const auto u = resolveUser()) {
			if (const auto custom = CustomAvatarImage(u)) {
				initial = *custom;
			}
		}
		ShowPaintDialog(
			window(),
			QSize(512, 512),
			initial,
			false,
			crl::guard(this, [=](QImage painted) {
				if (const auto u = resolveUser()) {
					SetCustomAvatar(u, std::move(painted));
					refreshAvatarThumb();
					showStatus(QStringLiteral("Аватарка применена."));
				}
			}));
	}));
	QObject::connect(clearAvatarBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			ClearCustomAvatar(u);
			refreshAvatarThumb();
			showStatus(QStringLiteral("Аватарка сброшена."));
		}
	}));

	// ===================== TAB 1: Fragment, Channel & Handles =====================
	const auto [page1, page1Layout] = makeScrollPage();

	auto *channelCard = CreateStudioCard(
		page1->widget(),
		QStringLiteral("Личный канал в профиле"));
	auto *channelLayout = qobject_cast<QVBoxLayout*>(channelCard->layout());
	QString initialChannel;
	if (const auto cid = user->personalChannelId()) {
		if (const auto p = session->data().peerLoaded(peerFromChannel(cid))) {
			initialChannel = !p->username().isEmpty()
				? (u'@' + p->username())
				: p->name();
		}
	}
	auto *channelRow = new QHBoxLayout();
	channelRow->setSpacing(6);
	auto *channelEdit = new QLineEdit(initialChannel, channelCard);
	channelEdit->setObjectName(QStringLiteral("XenonInput"));
	channelEdit->setPlaceholderText(QStringLiteral("@channel или t.me/channel"));
	auto *setChannelBtn = new QPushButton(QStringLiteral("Привязать"), channelCard);
	setChannelBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	auto *clearChannelBtn = new QPushButton(QStringLiteral("Убрать"), channelCard);
	clearChannelBtn->setObjectName(QStringLiteral("XenonBtn"));
	channelRow->addWidget(channelEdit, 1);
	channelRow->addWidget(setChannelBtn);
	channelRow->addWidget(clearChannelBtn);
	channelLayout->addLayout(channelRow);
	page1Layout->addWidget(channelCard);

	auto *phoneCard = CreateStudioCard(
		page1->widget(),
		QStringLiteral("Анонимный номер (+888) и телефон"));
	auto *phoneLayout = qobject_cast<QVBoxLayout*>(phoneCard->layout());
	auto *phoneRow = new QHBoxLayout();
	phoneRow->setSpacing(6);
	auto *phoneEdit = new QLineEdit(
		currentOverride.anonymousPhone.has_value()
			? (u'+' + *currentOverride.anonymousPhone)
			: QString(),
		phoneCard);
	phoneEdit->setObjectName(QStringLiteral("XenonInput"));
	phoneEdit->setPlaceholderText(QStringLiteral("+888 0123 4567"));
	auto *random888Btn = new QPushButton(QStringLiteral("+888"), phoneCard);
	random888Btn->setObjectName(QStringLiteral("XenonBtn"));
	auto *applyPhoneBtn = new QPushButton(QStringLiteral("Задать"), phoneCard);
	applyPhoneBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	auto *clearPhoneBtn = new QPushButton(QStringLiteral("Сброс"), phoneCard);
	clearPhoneBtn->setObjectName(QStringLiteral("XenonBtn"));
	phoneRow->addWidget(phoneEdit, 1);
	phoneRow->addWidget(random888Btn);
	phoneRow->addWidget(applyPhoneBtn);
	phoneRow->addWidget(clearPhoneBtn);
	phoneLayout->addLayout(phoneRow);
	page1Layout->addWidget(phoneCard);

	auto *unameCard = CreateStudioCard(
		page1->widget(),
		QStringLiteral("Коллекционные NFT-юзернеймы (@handles)"));
	auto *unameLayout = qobject_cast<QVBoxLayout*>(unameCard->layout());
	auto *unameRow = new QHBoxLayout();
	unameRow->setSpacing(6);
	auto *unameEdit = new QLineEdit(unameCard);
	unameEdit->setObjectName(QStringLiteral("XenonInput"));
	unameEdit->setPlaceholderText(QStringLiteral("@xenon или xenon"));
	auto *addUnameBtn = new QPushButton(QStringLiteral("+ Добавить"), unameCard);
	addUnameBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	auto *clearUnamesBtn = new QPushButton(QStringLiteral("Сброс"), unameCard);
	clearUnamesBtn->setObjectName(QStringLiteral("XenonBtn"));
	unameRow->addWidget(unameEdit, 1);
	unameRow->addWidget(addUnameBtn);
	unameRow->addWidget(clearUnamesBtn);
	unameLayout->addLayout(unameRow);

	_chipsHost = new QWidget(unameCard);
	_chipsGrid = new Xenongram::XenonFlowLayout(_chipsHost, 6, 6);
	_chipsGrid->setContentsMargins(0, 2, 0, 0);
	unameLayout->addWidget(_chipsHost);
	page1Layout->addWidget(unameCard);
	page1Layout->addStretch(1);

	rebuildChips();

	QObject::connect(setChannelBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			showStatus(QStringLiteral("Ищем канал..."));
			ResolvePersonalChannel(u, channelEdit->text(), crl::guard(this, [=](bool ok, QString msg) {
				(void)ok;
				showStatus(msg);
			}));
		}
	}));
	QObject::connect(clearChannelBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetPersonalChannelOverride(u, std::nullopt, 0);
			channelEdit->clear();
			showStatus(QStringLiteral("Личный канал сброшен."));
		}
	}));
	QObject::connect(random888Btn, &QPushButton::clicked, this, crl::guard(this, [=] {
		const auto digits = GenerateRandom888Digits();
		phoneEdit->setText(u'+' + digits);
		if (const auto u = resolveUser()) {
			SetAnonymousPhoneOverride(u, digits);
			showStatus(QStringLiteral("Номер +%1 установлен.").arg(digits));
		}
	}));
	QObject::connect(applyPhoneBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			const auto raw = phoneEdit->text().trimmed();
			SetAnonymousPhoneOverride(u, raw.isEmpty() ? std::optional<QString>() : raw);
			showStatus(raw.isEmpty()
				? QStringLiteral("Номер сброшен.")
				: QStringLiteral("Номер обновлён."));
		}
	}));
	QObject::connect(clearPhoneBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetAnonymousPhoneOverride(u, std::nullopt);
			phoneEdit->clear();
			showStatus(QStringLiteral("Номер сброшен."));
		}
	}));
	QObject::connect(addUnameBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			const auto text = unameEdit->text().trimmed();
			if (text.isEmpty()) {
				return;
			}
			const auto latest = GetProfileOverride(u);
			auto list = (latest && latest->nftUsernames.has_value())
				? *latest->nftUsernames
				: u->usernames();
			for (auto part : text.split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts)) {
				if (part.startsWith(u'@')) {
					part = part.mid(1);
				}
				if (!part.isEmpty()
					&& std::find(list.begin(), list.end(), part) == list.end()) {
					list.insert(list.begin(), part);
				}
			}
			SetNftUsernamesOverride(u, std::move(list));
			unameEdit->clear();
			rebuildChips();
			showStatus(QStringLiteral("Юзернеймы обновлены."));
		}
	}));
	QObject::connect(clearUnamesBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetNftUsernamesOverride(u, std::nullopt);
			rebuildChips();
			showStatus(QStringLiteral("Юзернеймы сброшены."));
		}
	}));

	// ===================== TAB 2: Emoji Status & NFT Gifts =====================
	const auto [page2, page2Layout] = makeScrollPage();

	auto *emojiCard = CreateStudioCard(
		page2->widget(),
		QStringLiteral("Эмодзи-статус возле имени"));
	auto *emojiLayout = qobject_cast<QVBoxLayout*>(emojiCard->layout());

	auto *emojiRow = new Xenongram::XenonFlowLayout(6, 6);
	struct PendingEmojiThumb {
		QPointer<QPushButton> btn;
		std::shared_ptr<Data::DocumentMedia> media;
	};
	auto pendingThumbs = std::make_shared<std::vector<PendingEmojiThumb>>();
	{
		QPixmap snowIconPix(32, 32);
		snowIconPix.fill(Qt::transparent);
		snowIconPix.setDevicePixelRatio(2.0);
		{
			QPainter sp(&snowIconPix);
			sp.setRenderHint(QPainter::Antialiasing, true);
			sp.setPen(QPen(QColor(135, 215, 255), 1.35, Qt::SolidLine, Qt::RoundCap));
			sp.translate(8.0, 8.0);
			for (int k = 0; k < 3; ++k) {
				sp.save();
				sp.rotate(k * 60.0);
				sp.drawLine(QPointF(0, -5.5), QPointF(0, 5.5));
				sp.drawLine(QPointF(-2.0, -3.5), QPointF(0, -1.8));
				sp.drawLine(QPointF(2.0, -3.5), QPointF(0, -1.8));
				sp.drawLine(QPointF(-2.0, 3.5), QPointF(0, 1.8));
				sp.drawLine(QPointF(2.0, 3.5), QPointF(0, 1.8));
				sp.restore();
			}
		}
		auto *snowBtn = new QPushButton(emojiCard);
		snowBtn->setIcon(QIcon(snowIconPix));
		snowBtn->setIconSize(QSize(18, 18));
		snowBtn->setObjectName(QStringLiteral("XenonEmojiTile"));
		snowBtn->setCursor(Qt::PointingHandCursor);
		snowBtn->setToolTip(QStringLiteral("Оригинальная анимированная снежинка Telegram"));
		QObject::connect(snowBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
			const auto u = resolveUser();
			if (!u) {
				return;
			}
			showStatus(QStringLiteral("Загружаем оригинальную снежинку Telegram..."));
			FetchTelegramSnowflakeDocumentId(
				&u->session(),
				crl::guard(this, [=](DocumentId snowId) {
					const auto target = resolveUser();
					if (!target) {
						return;
					}
					if (!snowId) {
						showStatus(QStringLiteral("Пак эмодзи Telegram ещё загружается — нажмите ещё раз через пару секунд."));
						return;
					}
					if (!target->isPremium()) {
						SetPremiumOverride(target, true);
						const QSignalBlocker blockPremium(premiumCheck);
						premiumCheck->setChecked(true);
					}
					SetEmojiStatusOverride(target, EmojiStatusId{
						.documentId = snowId,
					});
					showStatus(QStringLiteral("Оригинальная снежинка Telegram установлена в статус."));
				}));
		}));
		emojiRow->addWidget(snowBtn);
	}
	const auto docs = CollectAvailableStatusDocs(session, 8);
	for (const auto &doc : docs) {
		auto *btn = new QPushButton(emojiCard);
		btn->setObjectName(QStringLiteral("XenonEmojiTile"));
		const auto media = doc->createMediaView();
		media->checkStickerSmall();
		if (const auto img = media->getStickerSmallNow();
				img && !img->isNull() && !img->original().isNull()) {
			btn->setIcon(QIcon(QPixmap::fromImage(img->original())));
			btn->setIconSize(QSize(22, 22));
		} else {
			btn->setText(doc->sticker() && !doc->sticker()->alt.isEmpty()
				? doc->sticker()->alt
				: QStringLiteral("★"));
			pendingThumbs->push_back({ QPointer<QPushButton>(btn), media });
		}
		btn->setToolTip(QStringLiteral("Установить статус ID %1").arg(doc->id));
		QObject::connect(btn, &QPushButton::clicked, this, crl::guard(this, [=] {
			if (const auto u = resolveUser()) {
				if (!u->isPremium()) {
					SetPremiumOverride(u, true);
					const QSignalBlocker blockPremium(premiumCheck);
					premiumCheck->setChecked(true);
				}
				SetEmojiStatusOverride(u, EmojiStatusId{ .documentId = doc->id });
				showStatus(QStringLiteral("Эмодзи-статус установлен (ID %1).").arg(doc->id));
			}
		}));
		emojiRow->addWidget(btn);
	}
	if (!pendingThumbs->empty()) {
		session->downloaderTaskFinished(
		) | rpl::on_next(crl::guard(this, [pendingThumbs] {
			for (auto it = pendingThumbs->begin(); it != pendingThumbs->end();) {
				if (!it->btn) {
					it = pendingThumbs->erase(it);
					continue;
				}
				if (const auto img = it->media->getStickerSmallNow();
						img && !img->isNull() && !img->original().isNull()) {
					it->btn->setText(QString());
					it->btn->setIcon(QIcon(QPixmap::fromImage(img->original())));
					it->btn->setIconSize(QSize(22, 22));
					it = pendingThumbs->erase(it);
				} else {
					++it;
				}
			}
		}), lifetime());
	}
	auto *clearEmojiBtn = new QPushButton(QStringLiteral("Сброс"), emojiCard);
	clearEmojiBtn->setObjectName(QStringLiteral("XenonBtn"));
	emojiRow->addWidget(clearEmojiBtn);
	emojiLayout->addLayout(emojiRow);

	auto *docIdRow = new QHBoxLayout();
	docIdRow->setSpacing(6);
	auto *docIdEdit = new QLineEdit(emojiCard);
	docIdEdit->setObjectName(QStringLiteral("XenonInput"));
	docIdEdit->setPlaceholderText(QStringLiteral("Custom Emoji Document ID"));
	auto *setDocIdBtn = new QPushButton(QStringLiteral("Поставить по ID"), emojiCard);
	setDocIdBtn->setObjectName(QStringLiteral("XenonBtn"));
	docIdRow->addWidget(docIdEdit, 1);
	docIdRow->addWidget(setDocIdBtn);
	emojiLayout->addLayout(docIdRow);
	page2Layout->addWidget(emojiCard);

	auto *nftCard = CreateStudioCard(
		page2->widget(),
		QStringLiteral("Коллекционные NFT-подарки"));
	auto *nftLayout = qobject_cast<QVBoxLayout*>(nftCard->layout());

	auto *nftLinkRow = new QHBoxLayout();
	nftLinkRow->setSpacing(6);
	auto *nftLinkEdit = new QLineEdit(nftCard);
	nftLinkEdit->setObjectName(QStringLiteral("XenonInput"));
	nftLinkEdit->setPlaceholderText(QStringLiteral("t.me/nft/PlushPepe-1 или PlushPepe-1"));
	auto *addNftBtn = new QPushButton(QStringLiteral("+ В профиль"), nftCard);
	addNftBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	auto *wearNftBtn = new QPushButton(QStringLiteral("★ В статус"), nftCard);
	wearNftBtn->setObjectName(QStringLiteral("XenonBtn"));
	nftLinkRow->addWidget(nftLinkEdit, 1);
	nftLinkRow->addWidget(addNftBtn);
	nftLinkRow->addWidget(wearNftBtn);
	nftLayout->addLayout(nftLinkRow);

	auto *synthRow = new QHBoxLayout();
	synthRow->setSpacing(6);
	auto *synthTitleEdit = new QLineEdit(nftCard);
	synthTitleEdit->setObjectName(QStringLiteral("XenonInput"));
	synthTitleEdit->setPlaceholderText(QStringLiteral("Свой NFT (напр. Xenon Crown)"));
	auto *synthNumSpin = new QSpinBox(nftCard);
	synthNumSpin->setObjectName(QStringLiteral("XenonSpin"));
	synthNumSpin->setRange(1, 999999);
	synthNumSpin->setPrefix(QStringLiteral("#"));
	synthNumSpin->setValue(1);
	auto *createSynthBtn = new QPushButton(QStringLiteral("+ Создать"), nftCard);
	createSynthBtn->setObjectName(QStringLiteral("XenonBtn"));
	auto *wearSynthBtn = new QPushButton(QStringLiteral("★ И в статус"), nftCard);
	wearSynthBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	synthRow->addWidget(synthTitleEdit, 1);
	synthRow->addWidget(synthNumSpin);
	synthRow->addWidget(createSynthBtn);
	synthRow->addWidget(wearSynthBtn);
	nftLayout->addLayout(synthRow);

	_giftsListHost = new QWidget(nftCard);
	_giftsListLayout = new QVBoxLayout(_giftsListHost);
	_giftsListLayout->setContentsMargins(0, 4, 0, 0);
	_giftsListLayout->setSpacing(6);
	nftLayout->addWidget(_giftsListHost);
	page2Layout->addWidget(nftCard);
	page2Layout->addStretch(1);

	const auto presetIdx = std::make_shared<int>(0);
	rebuildGiftsList();

	QObject::connect(clearEmojiBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetEmojiStatusOverride(u, std::nullopt);
			showStatus(QStringLiteral("Эмодзи-статус сброшен."));
		}
	}));
	QObject::connect(setDocIdBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		bool ok = false;
		const auto idVal = docIdEdit->text().trimmed().toULongLong(&ok);
		if (!ok || !idVal) {
			showStatus(QStringLiteral("Введите корректный числовой Document ID."));
			return;
		}
		if (const auto u = resolveUser()) {
			if (!u->isPremium()) {
				SetPremiumOverride(u, true);
				const QSignalBlocker blockPremium(premiumCheck);
				premiumCheck->setChecked(true);
			}
			SetEmojiStatusOverride(u, EmojiStatusId{ .documentId = DocumentId(idVal) });
			showStatus(QStringLiteral("Эмодзи-статус ID %1 установлен.").arg(idVal));
		}
	}));

	const auto triggerNftFetch = crl::guard(this, [=](bool asStatus) {
		const auto u = resolveUser();
		if (!u) {
			return;
		}
		const auto link = nftLinkEdit->text().trimmed();
		if (link.isEmpty()) {
			showStatus(QStringLiteral("Введите ссылку t.me/nft/... или slug подарка."));
			return;
		}
		showStatus(QStringLiteral("Загружаем NFT из Telegram..."));
		AddNftGiftFromLinkOrSlug(u, link, asStatus, crl::guard(this, [=](bool ok, QString msg) {
			if (ok) {
				if (asStatus) {
					if (const auto target = resolveUser(); target && !target->isPremium()) {
						SetPremiumOverride(target, true);
						const QSignalBlocker blockPremium(premiumCheck);
						premiumCheck->setChecked(true);
					}
				}
				nftLinkEdit->clear();
				rebuildGiftsList();
			}
			showStatus(msg);
		}));
	});
	QObject::connect(addNftBtn, &QPushButton::clicked, this, [=] {
		triggerNftFetch(false);
	});
	QObject::connect(wearNftBtn, &QPushButton::clicked, this, [=] {
		triggerNftFetch(true);
	});

	const auto triggerSynthGift = crl::guard(this, [=](bool asStatus) {
		const auto u = resolveUser();
		if (!u) {
			return;
		}
		const auto &presets = GiftPresets();
		const auto &preset = presets[*presetIdx % presets.size()];
		*presetIdx = (*presetIdx + 1) % int(presets.size());
		const auto fallbackDocId = !docs.empty() ? docs.front()->id : DocumentId(0);
		const auto created = CreateSyntheticCustomGift(
			u,
			synthTitleEdit->text(),
			synthNumSpin->value(),
			fallbackDocId,
			preset.center,
			preset.edge,
			preset.pattern,
			asStatus);
		if (!created) {
			showStatus(QStringLiteral(
				"Нет загруженных стикеров/эмодзи в кэше для модели. Откройте любой чат или стикеры и попробуйте снова."));
			return;
		}
		if (asStatus && !u->isPremium()) {
			SetPremiumOverride(u, true);
			const QSignalBlocker blockPremium(premiumCheck);
			premiumCheck->setChecked(true);
		}
		synthTitleEdit->clear();
		synthNumSpin->setValue(synthNumSpin->value() + 1);
		rebuildGiftsList();
		showStatus(asStatus
			? QStringLiteral("NFT добавлен и надет как статус.")
			: QStringLiteral("NFT добавлен в профиль."));
	});
	QObject::connect(createSynthBtn, &QPushButton::clicked, this, [=] {
		triggerSynthGift(false);
	});
	QObject::connect(wearSynthBtn, &QPushButton::clicked, this, [=] {
		triggerSynthGift(true);
	});

	_tabStack->addWidget(page0);
	_tabStack->addWidget(page1);
	_tabStack->addWidget(page2);
	columns->addWidget(_tabStack, 60);
	outerLayout->addLayout(columns, 1);

	_syncUiFromStore = crl::guard(this, [=] {
		const auto u = resolveUser();
		if (!u) {
			return;
		}
		const auto ov = GetProfileOverride(u).value_or(LocalProfileOverride{});
		{
			const QSignalBlocker b1(frozenCheck);
			const QSignalBlocker b2(deletedCheck);
			const QSignalBlocker b3(premiumCheck);
			const QSignalBlocker b4(verifiedCheck);
			const QSignalBlocker b5(scamCheck);
			const QSignalBlocker b6(fakeCheck);
			frozenCheck->setChecked(ov.frozen.value_or(false));
			deletedCheck->setChecked(ov.deleted.value_or(false));
			premiumCheck->setChecked(ov.premium.value_or(u->isPremium()));
			verifiedCheck->setChecked(ov.verified.value_or(u->isVerified()));
			scamCheck->setChecked(ov.scam.value_or(u->isScam()));
			fakeCheck->setChecked(ov.fake.value_or(u->isFake()));
			if (keepSelfCheck) {
				const QSignalBlocker b7(keepSelfCheck);
				keepSelfCheck->setChecked(ov.selfKeepIdentity.value_or(false));
			}
			if (appealDaysSpin) {
				const QSignalBlocker b8(appealDaysSpin);
				appealDaysSpin->setValue(ov.freezeAppealDays.value_or(30));
			}
		}
		updateBadgeChecksEnabled();
		{
			const auto bvNow = ov.botVerifyDetails.has_value()
				? std::optional<Ui::BotVerifyDetails>(*ov.botVerifyDetails)
				: (u->botVerifyDetails()
					? std::optional<Ui::BotVerifyDetails>(*u->botVerifyDetails())
					: std::nullopt);
			orgEdit->setText(extractInitialOrg(bvNow));
			customVerifyEdit->setText(bvNow ? bvNow->description.text : QString());
			*activeIconId = (bvNow && bvNow->iconId) ? bvNow->iconId : DocumentId(0);
			verifySourceEdit->setText(*activeIconId
				? QString::number(*activeIconId)
				: QString());
		}
		firstEdit->setText(ov.firstName.value_or(u->firstName));
		lastEdit->setText(ov.lastName.value_or(u->lastName));
		bioEdit->setPlainText(ov.about.value_or(u->about()));
		phoneEdit->setText(ov.anonymousPhone.has_value()
			? (u'+' + *ov.anonymousPhone)
			: QString());
		QString ch;
		if (const auto cid = u->personalChannelId()) {
			if (const auto p = session->data().peerLoaded(peerFromChannel(cid))) {
				ch = !p->username().isEmpty() ? (u'@' + p->username()) : p->name();
			}
		}
		channelEdit->setText(ch);
		refreshAvatarThumb();
		rebuildChips();
		rebuildGiftsList();
		refreshSummary();
	});

	session->changes().peerUpdates(
		Data::PeerUpdate::Flag::Name
			| Data::PeerUpdate::Flag::Photo
			| Data::PeerUpdate::Flag::FullInfo
			| Data::PeerUpdate::Flag::EmojiStatus
			| Data::PeerUpdate::Flag::PeerGifts
			| Data::PeerUpdate::Flag::VerifyInfo
	) | rpl::filter([=](const Data::PeerUpdate &upd) {
		return upd.peer && upd.peer->id == _peerId;
	}) | rpl::on_next([=] {
		refreshSummary();
	}, lifetime());
}

} // namespace

void ShowLocalProfileBox(
		not_null<Window::SessionController*> controller,
		not_null<UserData*> user) {
	controller->show(Box<LocalProfileBox>(controller, user));
}

} // namespace Xenongram
