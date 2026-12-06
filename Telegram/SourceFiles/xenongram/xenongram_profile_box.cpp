/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_profile_box.h"

#include "base/random.h"
#include "base/weak_ptr.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_emoji_statuses.h"
#include "data/data_peer_values.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "data/stickers/data_stickers.h"
#include "data/stickers/data_stickers_set.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_widgets.h"
#include "ui/abstract_button.h"
#include "ui/empty_userpic.h"
#include "ui/image/image.h"
#include "ui/layers/box_content.h"
#include "ui/painter.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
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
#include <QtWidgets/QFileDialog>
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
const auto kXenonCrimson = QColor(0xC8, 0x1E, 0x3A);
const auto kXenonCrimsonHover = QColor(0xE1, 0x27, 0x48);
const auto kXenonCrimsonRipple = QColor(0x9E, 0x14, 0x2C);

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
	, crimson(kXenonCrimson)
	, crimsonHover(kXenonCrimsonHover)
	, crimsonRipple(kXenonCrimsonRipple)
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

		doneButton.textFg = textPrimary.color();
		doneButton.textFgOver = textPrimary.color();
		doneButton.textBg = crimson.color();
		doneButton.textBgOver = crimsonHover.color();
		doneButton.ripple.color = crimsonRipple.color();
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
	style::owned_color crimson;
	style::owned_color crimsonHover;
	style::owned_color crimsonRipple;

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
	return QStringLiteral(R"(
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
	background-color: rgba(200, 30, 58, 0.14);
	border: 1px solid rgba(200, 30, 58, 0.55);
	border-radius: 7px;
	color: #FFD6DF;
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
	background: #C81E3A;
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
	background-color: rgba(200, 30, 58, 0.16);
	color: #F4F4F6;
	border: 1px solid rgba(200, 30, 58, 0.6);
	border-radius: 7px;
	padding: 6px 11px;
	font-size: 12px;
	font-weight: 600;
}
QPushButton#XenonAccentBtn:hover {
	background-color: rgba(200, 30, 58, 0.28);
	border-color: #E12748;
}
QPushButton#XenonChipBtn {
	background-color: rgba(200, 30, 58, 0.16);
	color: #FFE4EA;
	border: 1px solid rgba(200, 30, 58, 0.52);
	border-radius: 7px;
	padding: 4px 8px;
	font-size: 11px;
	font-weight: 600;
}
QPushButton#XenonChipBtn:hover {
	background-color: rgba(200, 30, 58, 0.30);
	border-color: #E12748;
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
	background-color: rgba(200, 30, 58, 0.24);
	color: #FF6B84;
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
	background-color: rgba(200, 30, 58, 0.22);
	border-color: #C81E3A;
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
	background-color: #C81E3A;
	border-color: #E12748;
	color: #FFFFFF;
}
QLineEdit#XenonInput, QPlainTextEdit#XenonTextEdit {
	background-color: #0E0E13;
	color: #F4F4F6;
	border: 1px solid #262630;
	border-radius: 7px;
	padding: 6px 9px;
	font-size: 12px;
	selection-background-color: #C81E3A;
}
QLineEdit#XenonInput:focus, QPlainTextEdit#XenonTextEdit:focus {
	border-color: #C81E3A;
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
	border-color: #C81E3A;
}
QCheckBox#XenonCheck::indicator:checked {
	border-color: #C81E3A;
	background-color: #C81E3A;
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
	border-color: #C81E3A;
}
)");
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
	QPixmap out(size, size);
	out.fill(Qt::transparent);
	if (src.isNull()) {
		QPainter p(&out);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setBrush(QColor(22, 22, 30));
		p.setPen(QPen(QColor(200, 30, 58, 130), 1.4));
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
	p.setPen(QPen(QColor(200, 30, 58, 165), 1.4));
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

		// Subtle hero banner gradient (icy blue/slate when frozen, slate when deleted, crimson otherwise).
		QLinearGradient banner(outer.left(), outer.top(), outer.left(), outer.top() + 104);
		if (frozen) {
			banner.setColorAt(0.0, QColor(24, 52, 72, 200));
			banner.setColorAt(1.0, QColor(13, 13, 18, 0));
		} else if (deletedOnly) {
			banner.setColorAt(0.0, QColor(32, 34, 44, 180));
			banner.setColorAt(1.0, QColor(13, 13, 18, 0));
		} else {
			banner.setColorAt(0.0, QColor(124, 18, 42, 168));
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
		p.setPen(QPen(frozen
			? QColor(94, 206, 255, 160)
			: (deletedOnly ? QColor(148, 148, 163, 95) : QColor(225, 39, 72, 150)), 1.5));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(QRectF(ax - 1.5, ay - 1.5, kAvatarSize + 3.0, kAvatarSize + 3.0));

		// Name + status badge centered.
		const QString displayName = user->name();
		QFont nameFont = font();
		nameFont.setPixelSize(15);
		nameFont.setWeight(QFont::DemiBold);
		p.setFont(nameFont);
		const QFontMetrics fm(nameFont);
		const bool hasSnowflake = frozen;
		const bool hasBadge = hasSnowflake
			|| (!inaccessible && (user->isScam() || user->isFake() || user->isVerified() || user->isPremium()));
		const int badgeGap = hasBadge ? 5 : 0;
		const int badgeWidth = hasSnowflake
			? 17
			: (user->isScam() || user->isFake())
			? 38
			: hasBadge
			? 15
			: 0;
		const int maxNameWidth = std::max(40, int(outer.width()) - 28 - badgeGap - badgeWidth);
		const QString elidedName = fm.elidedText(displayName, Qt::ElideRight, maxNameWidth);
		const int textW = fm.horizontalAdvance(elidedName);
		const int totalRowW = textW + badgeGap + badgeWidth;
		const int nameY = ay + kAvatarSize + 12;
		const int nameX = int(std::lround((outer.width() - totalRowW) / 2.0));

		p.setPen(kXenonText);
		p.drawText(
			QRect(nameX, nameY, textW + 2, fm.height()),
			Qt::AlignLeft | Qt::AlignVCenter,
			elidedName);

		if (hasBadge) {
			const int bx = nameX + textW + badgeGap;
			const int by = nameY + (fm.height() - 16) / 2;
			if (hasSnowflake) {
				Theme::PaintFrozenSnowflake(p, QRectF(bx, by, 16, 16), QColor(94, 206, 255));
			} else if (user->isScam() || user->isFake()) {
				const QRect pill(bx, by + 1, 36, 14);
				p.setPen(QPen(QColor(225, 45, 75, 200), 1.0));
				p.setBrush(QColor(200, 30, 58, 55));
				p.drawRoundedRect(pill, 4, 4);
				QFont bf = font();
				bf.setPixelSize(9);
				bf.setWeight(QFont::Bold);
				p.setFont(bf);
				p.setPen(QColor(255, 130, 150));
				p.drawText(pill, Qt::AlignCenter, user->isScam() ? QStringLiteral("SCAM") : QStringLiteral("FAKE"));
			} else if (user->isVerified()) {
				p.setPen(Qt::NoPen);
				p.setBrush(QColor(68, 174, 255));
				p.drawEllipse(QRectF(bx, by + 1, 14, 14));
				p.setPen(QPen(Qt::white, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
				p.drawLine(QPointF(bx + 3.8, by + 8.0), QPointF(bx + 6.2, by + 10.4));
				p.drawLine(QPointF(bx + 6.2, by + 10.4), QPointF(bx + 10.5, by + 5.6));
			} else if (user->isPremium()) {
				QFont sf = font();
				sf.setPixelSize(14);
				p.setFont(sf);
				p.setPen(kXenonCrimsonHover);
				p.drawText(QRect(bx, by - 1, 16, 17), Qt::AlignCenter, QStringLiteral("★"));
			}
		}

		// Subtitle status line.
		QFont subFont = font();
		subFont.setPixelSize(11);
		p.setFont(subFont);
		p.setPen(frozen ? QColor(140, 218, 255) : kXenonSubText);
		const QString subText = inaccessible
			? tr::lng_status_offline(tr::now)
			: (user->isSelf()
				? tr::lng_status_online(tr::now)
				: tr::lng_status_recently(tr::now));
		const int subY = nameY + fm.height() + 2;
		p.drawText(QRect(12, subY, int(outer.width()) - 24, 16), Qt::AlignCenter, subText);

		// Info card inside preview.
		const QRectF infoBox(12, subY + 24, outer.width() - 24, outer.height() - (subY + 36));
		p.setPen(QPen(kXenonBorder, 1.0));
		p.setBrush(QColor(0x12, 0x12, 0x17, 220));
		p.drawRoundedRect(infoBox, 8.0, 8.0);

		const auto drawRow = [&](int &y, const QString &k, const QString &v, const QColor &vc = kXenonText) {
			if (y + 20 > infoBox.bottom() - 6) {
				return;
			}
			QFont kf = font();
			kf.setPixelSize(10);
			p.setFont(kf);
			p.setPen(kXenonSubText);
			p.drawText(QRect(int(infoBox.left()) + 10, y, int(infoBox.width()) - 20, 14), Qt::AlignLeft, k);
			y += 13;

			QFont vf = font();
			vf.setPixelSize(11);
			p.setFont(vf);
			p.setPen(vc);
			const QFontMetrics vfm(vf);
			const QString el = vfm.elidedText(v, Qt::ElideRight, int(infoBox.width()) - 20);
			p.drawText(QRect(int(infoBox.left()) + 10, y, int(infoBox.width()) - 20, 15), Qt::AlignLeft, el);
			y += 18;
		};

		int ry = int(infoBox.top()) + 9;
		if (inaccessible) {
			drawRow(
				ry,
				QStringLiteral("Статус"),
				frozen
					? QStringLiteral("Аккаунт заморожен (вид Deleted + ❄️)")
					: QStringLiteral("Удалённый аккаунт"),
				frozen ? QColor(142, 224, 255) : QColor(200, 200, 212));
			drawRow(
				ry,
				QStringLiteral("Видимые данные"),
				QStringLiteral("Юзернейм, телефон, bio и гифты скрыты"),
				kXenonSubText);
			if (user->isSelf() && frozen) {
				drawRow(
					ry,
					QStringLiteral("Системные ограничения"),
					QStringLiteral("Баннеры заморозки активны во всех чатах"),
					QColor(255, 148, 168));
			}
		} else {
			const auto phone = user->phone();
			drawRow(
				ry,
				QStringLiteral("Телефон"),
				phone.isEmpty() ? QStringLiteral("Скрыт") : (u'+' + phone));
			const auto &handles = user->usernames();
			QString unameStr = QStringLiteral("Нет");
			if (!handles.empty()) {
				QStringList parts;
				for (const auto &h : handles) {
					parts.push_back(u'@' + h);
				}
				unameStr = parts.join(QStringLiteral(" · "));
			}
			drawRow(ry, QStringLiteral("Юзернеймы"), unameStr);
			const auto bio = user->about().trimmed();
			drawRow(ry, QStringLiteral("О себе (Bio)"), bio.isEmpty() ? QStringLiteral("Пусто") : bio);
			const int localGifts = CustomGiftsCount(user);
			const int totalGifts = std::max(localGifts, user->peerGiftsCount());
			if (totalGifts > 0 || user->personalChannelId()) {
				QString extra;
				if (user->personalChannelId()) {
					extra = QStringLiteral("Личный канал #%1").arg(user->personalChannelId().bare);
				}
				if (totalGifts > 0) {
					if (!extra.isEmpty()) {
						extra += QStringLiteral(" · ");
					}
					extra += QStringLiteral("NFT-гифты: %1").arg(totalGifts);
				}
				drawRow(ry, QStringLiteral("Профиль"), extra, QColor(255, 168, 184));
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
		_overrideBadge->setText(QStringLiteral("Без изменений · Сервер"));
		return;
	}
	if (ov->frozen.value_or(false)) {
		_overrideBadge->setText(QStringLiteral("Локально: Заморожен ❄️"));
	} else if (ov->deleted.value_or(false)) {
		_overrideBadge->setText(QStringLiteral("Локально: Удалён"));
	} else {
		int changedCount = 0;
		changedCount += (ov->firstName.has_value() || ov->lastName.has_value()) ? 1 : 0;
		changedCount += ov->about.has_value() ? 1 : 0;
		changedCount += ov->anonymousPhone.has_value() ? 1 : 0;
		changedCount += ov->nftUsernames.has_value() ? 1 : 0;
		changedCount += ov->premium.has_value() ? 1 : 0;
		changedCount += ov->verified.has_value() ? 1 : 0;
		changedCount += ov->scam.has_value() ? 1 : 0;
		changedCount += ov->fake.has_value() ? 1 : 0;
		changedCount += ov->personalChannelId.has_value() ? 1 : 0;
		changedCount += ov->emojiStatusId.has_value() ? 1 : 0;
		changedCount += (ov->customAvatar && !ov->customAvatar->isNull()) ? 1 : 0;
		changedCount += !ov->customGifts.empty() ? 1 : 0;
		_overrideBadge->setText(QStringLiteral("Локальных правок: %1").arg(changedCount));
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
			showStatus(QStringLiteral("Все локальные изменения сброшены к серверу."));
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

	auto *sandboxNote = new QLabel(
		_isSelf
			? QStringLiteral("Локальный sandbox вашего профиля (%1) — без запросов на сервер.")
				.arg(_initialName)
			: QStringLiteral("Локальный sandbox (%1) — видно только в этом клиенте.")
				.arg(_initialName),
		leftCard);
	sandboxNote->setObjectName(QStringLiteral("XenonMuted"));
	sandboxNote->setWordWrap(true);
	leftLayout->addWidget(sandboxNote);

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
			? QStringLiteral("Заморозка включает системный баннер в чатах, блок отправки и вид Deleted + ❄️.")
			: QStringLiteral("Заморозка или удаление делают профиль идентичным реальному Telegram."));
	auto *stateLayout = qobject_cast<QVBoxLayout*>(stateCard->layout());

	auto *frozenCheck = new QCheckBox(
		QStringLiteral("Заморозить аккаунт (Deleted Account + ❄️ снежинка)"),
		stateCard);
	frozenCheck->setObjectName(QStringLiteral("XenonCheck"));
	frozenCheck->setChecked(currentOverride.frozen.value_or(false));

	QCheckBox *keepSelfCheck = nullptr;
	if (_isSelf) {
		keepSelfCheck = new QCheckBox(
			QStringLiteral("Оставить моё имя/фото (показывать только баннеры заморозки)"),
			stateCard);
		keepSelfCheck->setObjectName(QStringLiteral("XenonCheck"));
		keepSelfCheck->setChecked(currentOverride.selfKeepIdentity.value_or(false));
		keepSelfCheck->setEnabled(frozenCheck->isChecked());
	}

	auto *deletedCheck = new QCheckBox(
		QStringLiteral("Удалить аккаунт (Deleted Account + пустая аватарка)"),
		stateCard);
	deletedCheck->setObjectName(QStringLiteral("XenonCheck"));
	deletedCheck->setChecked(currentOverride.deleted.value_or(false));

	auto *badgesGrid = new QGridLayout();
	badgesGrid->setContentsMargins(0, 4, 0, 0);
	badgesGrid->setSpacing(6);

	auto *premiumCheck = new QCheckBox(QStringLiteral("Telegram Premium ★"), stateCard);
	premiumCheck->setObjectName(QStringLiteral("XenonCheck"));
	premiumCheck->setChecked(currentOverride.premium.value_or(user->isPremium()));

	auto *verifiedCheck = new QCheckBox(QStringLiteral("Верифицирован ✓"), stateCard);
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

	stateLayout->addWidget(frozenCheck);
	if (keepSelfCheck) {
		stateLayout->addWidget(keepSelfCheck);
	}
	stateLayout->addWidget(deletedCheck);
	stateLayout->addLayout(badgesGrid);
	page0Layout->addWidget(stateCard);

	const auto updateBadgeChecksEnabled = crl::guard(this, [=] {
		const bool hidden = deletedCheck->isChecked()
			|| (frozenCheck->isChecked() && (!keepSelfCheck || !keepSelfCheck->isChecked()));
		if (keepSelfCheck) {
			keepSelfCheck->setEnabled(frozenCheck->isChecked());
		}
		premiumCheck->setEnabled(!hidden);
		verifiedCheck->setEnabled(!hidden);
		scamCheck->setEnabled(!hidden);
		fakeCheck->setEnabled(!hidden);
	});
	updateBadgeChecksEnabled();

	QObject::connect(frozenCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			if (checked && deletedCheck->isChecked()) {
				const QSignalBlocker blockDel(deletedCheck);
				deletedCheck->setChecked(false);
				SetDeletedOverride(u, std::nullopt);
			}
			SetFrozenOverride(u, checked ? std::optional<bool>(true) : std::nullopt);
			updateBadgeChecksEnabled();
			showStatus(checked
				? QStringLiteral("Аккаунт локально заморожен (❄️).")
				: QStringLiteral("Локальная заморозка снята."));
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
					? QStringLiteral("Режим баннеров: ваше имя и фото сохранены.")
					: QStringLiteral("Заморозка в режиме Deleted Account + ❄️."));
			}
		}));
	}
	QObject::connect(deletedCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			if (checked && frozenCheck->isChecked()) {
				const QSignalBlocker blockFrozen(frozenCheck);
				frozenCheck->setChecked(false);
				SetFrozenOverride(u, std::nullopt);
			}
			SetDeletedOverride(u, checked ? std::optional<bool>(true) : std::nullopt);
			updateBadgeChecksEnabled();
			showStatus(checked
				? QStringLiteral("Аккаунт помечен как Удалённый аккаунт.")
				: QStringLiteral("Удаление аккаунта снято."));
		}
	}));
	QObject::connect(premiumCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			SetPremiumOverride(u, checked);
			showStatus(checked
				? QStringLiteral("Локальный Telegram Premium включён.")
				: QStringLiteral("Локальный Telegram Premium отключён."));
		}
	}));
	QObject::connect(verifiedCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			SetVerifiedOverride(u, checked);
			showStatus(checked
				? QStringLiteral("Локальная галочка верификации включена.")
				: QStringLiteral("Локальная галочка верификации снята."));
		}
	}));
	QObject::connect(scamCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			if (checked && fakeCheck->isChecked()) {
				const QSignalBlocker b(fakeCheck);
				fakeCheck->setChecked(false);
				SetFakeOverride(u, false);
			}
			SetScamOverride(u, checked);
			showStatus(checked
				? QStringLiteral("Локальная метка SCAM установлена.")
				: QStringLiteral("Локальная метка SCAM снята."));
		}
	}));
	QObject::connect(fakeCheck, &QCheckBox::toggled, this, crl::guard(this, [=](bool checked) {
		if (const auto u = resolveUser()) {
			if (checked && scamCheck->isChecked()) {
				const QSignalBlocker b(scamCheck);
				scamCheck->setChecked(false);
				SetScamOverride(u, false);
			}
			SetFakeOverride(u, checked);
			showStatus(checked
				? QStringLiteral("Локальная метка FAKE установлена.")
				: QStringLiteral("Локальная метка FAKE снята."));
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
			showStatus(QStringLiteral("Локальный никнейм обновлён."));
		}
	}));
	QObject::connect(clearNameBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetNameOverride(u, std::nullopt, std::nullopt);
			firstEdit->setText(u->firstName);
			lastEdit->setText(u->lastName);
			showStatus(QStringLiteral("Никнейм сброшен к серверному."));
		}
	}));
	QObject::connect(applyBioBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetAboutOverride(u, bioEdit->toPlainText().trimmed());
			showStatus(QStringLiteral("Локальное описание (Bio) сохранено."));
		}
	}));
	QObject::connect(clearBioBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetAboutOverride(u, std::nullopt);
			bioEdit->setPlainText(u->about());
			showStatus(QStringLiteral("Описание сброшено к серверному."));
		}
	}));
	QObject::connect(pickAvatarBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		const auto path = QFileDialog::getOpenFileName(
			window(),
			QStringLiteral("Выберите аватарку"),
			QString(),
			QStringLiteral("Images (*.png *.jpg *.jpeg *.webp *.bmp)"));
		if (path.isEmpty()) {
			return;
		}
		QImage img(path);
		if (img.isNull()) {
			showStatus(QStringLiteral("Не удалось открыть изображение."));
			return;
		}
		if (const auto u = resolveUser()) {
			SetCustomAvatar(u, std::move(img));
			refreshAvatarThumb();
			showStatus(QStringLiteral("Локальная аватарка установлена."));
		}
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
					showStatus(QStringLiteral("Нарисованная аватарка применена."));
				}
			}));
	}));
	QObject::connect(clearAvatarBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			ClearCustomAvatar(u);
			refreshAvatarThumb();
			showStatus(QStringLiteral("Аватарка сброшена к серверной."));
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
		if (const auto p = session->data().peer(peerFromChannel(cid))) {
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

	auto *chipsHost = new QWidget(unameCard);
	auto *chipsGrid = new QGridLayout(chipsHost);
	chipsGrid->setContentsMargins(0, 2, 0, 0);
	chipsGrid->setSpacing(6);
	unameLayout->addWidget(chipsHost);
	page1Layout->addWidget(unameCard);
	page1Layout->addStretch(1);

	auto rebuildChips = std::make_shared<std::function<void()>>();
	*rebuildChips = crl::guard(this, [=] {
		ClearLayoutItems(chipsGrid);
		const auto u = resolveUser();
		if (!u) {
			return;
		}
		const auto ov = GetProfileOverride(u);
		if (!ov || !ov->nftUsernames.has_value()) {
			auto *hint = new QLabel(
				QStringLiteral("Используются серверные юзернеймы."),
				chipsHost);
			hint->setObjectName(QStringLiteral("XenonMuted"));
			chipsGrid->addWidget(hint, 0, 0);
			return;
		}
		if (ov->nftUsernames->empty()) {
			auto *hint = new QLabel(QStringLiteral("Юзернеймы скрыты."), chipsHost);
			hint->setObjectName(QStringLiteral("XenonMuted"));
			chipsGrid->addWidget(hint, 0, 0);
			return;
		}
		int idx = 0;
		for (const auto &handle : *ov->nftUsernames) {
			auto *chip = new QPushButton(QStringLiteral("@%1  ×").arg(handle), chipsHost);
			chip->setObjectName(QStringLiteral("XenonChipBtn"));
			chip->setCursor(Qt::PointingHandCursor);
			QObject::connect(chip, &QPushButton::clicked, this, crl::guard(this, [=] {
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
					if (*rebuildChips) {
						(*rebuildChips)();
					}
					refreshSummary();
				}
			}));
			chipsGrid->addWidget(chip, idx / 3, idx % 3);
			++idx;
		}
	});
	(*rebuildChips)();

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
			showStatus(QStringLiteral("Выдан номер +%1.").arg(digits));
		}
	}));
	QObject::connect(applyPhoneBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			const auto raw = phoneEdit->text().trimmed();
			SetAnonymousPhoneOverride(u, raw.isEmpty() ? std::optional<QString>() : raw);
			showStatus(raw.isEmpty()
				? QStringLiteral("Номер возвращён к оригиналу.")
				: QStringLiteral("Локальный номер обновлён."));
		}
	}));
	QObject::connect(clearPhoneBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetAnonymousPhoneOverride(u, std::nullopt);
			phoneEdit->clear();
			showStatus(QStringLiteral("Номер возвращён к серверному."));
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
			(*rebuildChips)();
			showStatus(QStringLiteral("NFT-юзернеймы обновлены."));
		}
	}));
	QObject::connect(clearUnamesBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetNftUsernamesOverride(u, std::nullopt);
			(*rebuildChips)();
			showStatus(QStringLiteral("Юзернеймы возвращены к серверным."));
		}
	}));

	// ===================== TAB 2: Emoji Status & NFT Gifts =====================
	const auto [page2, page2Layout] = makeScrollPage();

	auto *emojiCard = CreateStudioCard(
		page2->widget(),
		QStringLiteral("Эмодзи-статус возле имени"));
	auto *emojiLayout = qobject_cast<QVBoxLayout*>(emojiCard->layout());

	auto *emojiRow = new QHBoxLayout();
	emojiRow->setSpacing(6);
	struct PendingEmojiThumb {
		QPointer<QPushButton> btn;
		std::shared_ptr<Data::DocumentMedia> media;
	};
	auto pendingThumbs = std::make_shared<std::vector<PendingEmojiThumb>>();
	const auto docs = CollectAvailableStatusDocs(session, 9);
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
	emojiRow->addStretch(1);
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

	auto *giftsListHost = new QWidget(nftCard);
	auto *giftsListLayout = new QVBoxLayout(giftsListHost);
	giftsListLayout->setContentsMargins(0, 4, 0, 0);
	giftsListLayout->setSpacing(6);
	nftLayout->addWidget(giftsListHost);
	page2Layout->addWidget(nftCard);
	page2Layout->addStretch(1);

	const auto presetIdx = std::make_shared<int>(0);
	auto rebuildGiftsList = std::make_shared<std::function<void()>>();
	*rebuildGiftsList = crl::guard(this, [=] {
		ClearLayoutItems(giftsListLayout);
		const auto u = resolveUser();
		if (!u) {
			return;
		}
		const auto custom = CustomGifts(u);
		if (custom.empty()) {
			auto *emptyLbl = new QLabel(
				QStringLiteral("Локальные NFT-подарки ещё не добавлены."),
				giftsListHost);
			emptyLbl->setObjectName(QStringLiteral("XenonMuted"));
			giftsListLayout->addWidget(emptyLbl);
			return;
		}
		for (const auto &g : custom) {
			auto *rowCard = new QFrame(giftsListHost);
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

			QObject::connect(wearBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
				if (const auto target = resolveUser(); target && g.info.unique) {
					if (!target->isPremium()) {
						SetPremiumOverride(target, true);
						const QSignalBlocker blockPremium(premiumCheck);
						premiumCheck->setChecked(true);
					}
					const auto statusId = target->owner().emojiStatuses().fromUniqueGift(
						*g.info.unique);
					SetEmojiStatusOverride(target, statusId);
					showStatus(QStringLiteral("NFT \"%1\" установлен как статус.").arg(titleText));
				}
			}));
			QObject::connect(delBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
				if (const auto target = resolveUser()) {
					RemoveCustomGift(target, g.info.id);
					if (*rebuildGiftsList) {
						(*rebuildGiftsList)();
					}
					showStatus(QStringLiteral("Подарок \"%1\" удалён.").arg(titleText));
				}
			}));
			giftsListLayout->addWidget(rowCard);
		}
	});
	(*rebuildGiftsList)();

	QObject::connect(clearEmojiBtn, &QPushButton::clicked, this, crl::guard(this, [=] {
		if (const auto u = resolveUser()) {
			SetEmojiStatusOverride(u, std::nullopt);
			showStatus(QStringLiteral("Эмодзи-статус сброшен к серверному."));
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
				if (*rebuildGiftsList) {
					(*rebuildGiftsList)();
				}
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
		if (*rebuildGiftsList) {
			(*rebuildGiftsList)();
		}
		showStatus(asStatus
			? QStringLiteral("Локальный NFT добавлен и надет как статус!")
			: QStringLiteral("Локальный NFT добавлен в профиль!"));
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
		}
		updateBadgeChecksEnabled();
		firstEdit->setText(ov.firstName.value_or(u->firstName));
		lastEdit->setText(ov.lastName.value_or(u->lastName));
		bioEdit->setPlainText(ov.about.value_or(u->about()));
		phoneEdit->setText(ov.anonymousPhone.has_value()
			? (u'+' + *ov.anonymousPhone)
			: QString());
		QString ch;
		if (const auto cid = u->personalChannelId()) {
			if (const auto p = session->data().peer(peerFromChannel(cid))) {
				ch = !p->username().isEmpty() ? (u'@' + p->username()) : p->name();
			}
		}
		channelEdit->setText(ch);
		refreshAvatarThumb();
		if (*rebuildChips) {
			(*rebuildChips)();
		}
		if (*rebuildGiftsList) {
			(*rebuildGiftsList)();
		}
		refreshSummary();
	});

	session->changes().peerUpdates(
		Data::PeerUpdate::Flag::Name
			| Data::PeerUpdate::Flag::Photo
			| Data::PeerUpdate::Flag::FullInfo
			| Data::PeerUpdate::Flag::EmojiStatus
			| Data::PeerUpdate::Flag::PeerGifts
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
