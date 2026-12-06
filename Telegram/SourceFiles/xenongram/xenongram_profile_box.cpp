/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_profile_box.h"

#include "base/random.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_emoji_statuses.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "data/stickers/data_stickers.h"
#include "data/stickers/data_stickers_set.h"
#include "main/main_session.h"
#include "ui/image/image.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "xenongram/xenongram_paint_box.h"
#include "xenongram/xenongram_profile_store.h"

#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSignalBlocker>
#include <QtGui/QIcon>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPixmap>

#include <algorithm>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QVBoxLayout>

namespace Xenongram {
namespace {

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
QDialog {
	background-color: #08080c;
	color: #f2f2f6;
}
QScrollArea {
	background: transparent;
	border: none;
}
QWidget#ScrollContainer {
	background: transparent;
}
QFrame#GlassCard {
	background-color: rgba(16, 16, 24, 224);
	border: 1px solid rgba(255, 255, 255, 26);
	border-radius: 12px;
}
QLabel#SectionTitle {
	color: #f5f5f8;
	font-size: 13px;
	font-weight: 700;
}
QLabel#MutedLabel {
	color: #8b8c9a;
	font-size: 11px;
}
QLabel#StatusBanner {
	background-color: rgba(200, 30, 58, 36);
	border: 1px solid rgba(232, 48, 78, 92);
	border-radius: 8px;
	color: #ffd6de;
	padding: 6px 10px;
	font-size: 12px;
}
QLineEdit, QTextEdit, QSpinBox {
	background-color: #0d0d14;
	color: #f4f4f8;
	border: 1px solid rgba(255, 255, 255, 28);
	border-radius: 8px;
	padding: 6px 10px;
	font-size: 12px;
	selection-background-color: #c81e3a;
}
QLineEdit:focus, QTextEdit:focus, QSpinBox:focus {
	border: 1px solid #e02b4a;
}
QPushButton {
	background-color: #161621;
	color: #f2f2f6;
	border: 1px solid rgba(255, 255, 255, 28);
	border-radius: 8px;
	padding: 6px 12px;
	font-size: 12px;
	font-weight: 600;
}
QPushButton:hover {
	background-color: #22141c;
	border-color: rgba(240, 75, 102, 120);
}
QPushButton#CrimsonBtn {
	background-color: #c81e3a;
	color: #ffffff;
	border: 1px solid rgba(255, 140, 160, 96);
}
QPushButton#CrimsonBtn:hover {
	background-color: #dc2645;
}
QPushButton#DangerOutlineBtn {
	background-color: rgba(200, 30, 58, 28);
	color: #ff8ea2;
	border: 1px solid rgba(224, 48, 78, 110);
}
QPushButton#DangerOutlineBtn:hover {
	background-color: rgba(200, 30, 58, 64);
	color: #ffffff;
}
QPushButton#ChipBtn {
	background-color: rgba(214, 34, 64, 34);
	color: #ffdce3;
	border: 1px solid rgba(214, 34, 64, 115);
	border-radius: 11px;
	padding: 4px 10px;
	font-size: 11px;
}
QPushButton#ChipBtn:hover {
	background-color: rgba(214, 34, 64, 68);
}
QPushButton#EmojiTile {
	background-color: #111119;
	border: 1px solid rgba(255, 255, 255, 22);
	border-radius: 9px;
	padding: 2px;
	min-width: 36px;
	max-width: 36px;
	min-height: 36px;
	max-height: 36px;
	font-size: 18px;
}
QPushButton#EmojiTile:hover {
	background-color: #2a131c;
	border-color: #f04b66;
}
QCheckBox {
	color: #eeeef4;
	font-size: 12px;
	spacing: 8px;
	padding: 3px 0px;
}
QCheckBox::indicator {
	width: 17px;
	height: 17px;
	border-radius: 5px;
	border: 1px solid rgba(255, 255, 255, 58);
	background-color: #0d0d14;
}
QCheckBox::indicator:checked {
	background-color: #d62240;
	border-color: #ff7a91;
}
	)");
}

[[nodiscard]] QFrame *CreateGlassCard(
		QWidget *parent,
		const QString &title,
		const QString &subtitle = QString()) {
	auto *card = new QFrame(parent);
	card->setObjectName(QStringLiteral("GlassCard"));
	auto *layout = new QVBoxLayout(card);
	layout->setContentsMargins(14, 12, 14, 12);
	layout->setSpacing(8);

	auto *titleLbl = new QLabel(title, card);
	titleLbl->setObjectName(QStringLiteral("SectionTitle"));
	layout->addWidget(titleLbl);

	if (!subtitle.isEmpty()) {
		auto *subLbl = new QLabel(subtitle, card);
		subLbl->setObjectName(QStringLiteral("MutedLabel"));
		subLbl->setWordWrap(true);
		layout->addWidget(subLbl);
	}
	return card;
}

[[nodiscard]] QPixmap MakeCircleAvatarPixmap(const QImage &src, int size) {
	QPixmap out(size, size);
	out.fill(Qt::transparent);
	if (src.isNull()) {
		QPainter p(&out);
		p.setRenderHint(QPainter::Antialiasing);
		p.setBrush(QColor(22, 22, 32));
		p.setPen(QPen(QColor(214, 34, 64, 120), 1.5));
		p.drawEllipse(1, 1, size - 2, size - 2);
		p.setPen(QColor(170, 172, 185));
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
	p.setRenderHint(QPainter::Antialiasing);
	QPainterPath clip;
	clip.addEllipse(0, 0, size, size);
	p.setClipPath(clip);
	p.drawImage(0, 0, scaled, cropX, cropY, size, size);
	p.setClipping(false);
	p.setPen(QPen(QColor(214, 34, 64, 150), 1.5));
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
		int maxCount = 24) {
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

} // namespace

void ShowLocalProfileBox(
		not_null<Window::SessionController*> controller,
		not_null<UserData*> user) {
	const auto session = &user->session();
	const auto peerId = user->id;
	const auto alive = std::make_shared<bool>(true);

	QWidget *parentWidget = controller->widget().get();
	if (!parentWidget) {
		parentWidget = QApplication::activeWindow();
	}
	auto *dialog = new QDialog(parentWidget);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	dialog->setWindowTitle(
		QStringLiteral("Xenongram — Локальный профиль (%1)").arg(user->name()));
	dialog->setMinimumSize(540, 660);
	dialog->resize(560, 740);
	dialog->setStyleSheet(StudioStyleSheet());

	const auto dlgPtr = QPointer<QDialog>(dialog);
	session->lifetime().add([alive, dlgPtr] {
		*alive = false;
		if (dlgPtr) {
			dlgPtr->close();
		}
	});

	const auto resolveUser = [=]() -> UserData* {
		if (!*alive || !dlgPtr) {
			return nullptr;
		}
		const auto peer = session->data().peerLoaded(peerId);
		return peer ? peer->asUser() : nullptr;
	};

	auto *rootLayout = new QVBoxLayout(dialog);
	rootLayout->setContentsMargins(14, 14, 14, 12);
	rootLayout->setSpacing(10);

	// Header bar
	auto *headerRow = new QHBoxLayout();
	auto *headerTextCol = new QVBoxLayout();
	headerTextCol->setSpacing(2);
	auto *titleLabel = new QLabel(
		QStringLiteral("Локальный профиль — %1").arg(user->name()),
		dialog);
	titleLabel->setStyleSheet(
		QStringLiteral("font-size: 16px; font-weight: 700; color: #ffffff;"));
	auto *subtitleLabel = new QLabel(
		QStringLiteral(
			"Изменения видны только вам локально и не отправляются на сервер Telegram."),
		dialog);
	subtitleLabel->setObjectName(QStringLiteral("MutedLabel"));
	headerTextCol->addWidget(titleLabel);
	headerTextCol->addWidget(subtitleLabel);
	headerRow->addLayout(headerTextCol, 1);

	auto *resetAllBtn = new QPushButton(QStringLiteral("↺ Сбросить всё"), dialog);
	resetAllBtn->setObjectName(QStringLiteral("DangerOutlineBtn"));
	headerRow->addWidget(resetAllBtn);
	rootLayout->addLayout(headerRow);

	auto *statusBanner = new QLabel(dialog);
	statusBanner->setObjectName(QStringLiteral("StatusBanner"));
	statusBanner->setWordWrap(true);
	statusBanner->hide();
	rootLayout->addWidget(statusBanner);

	const auto showStatus = [dlgPtr, statusBanner](const QString &text) {
		if (!dlgPtr) {
			return;
		}
		statusBanner->setText(text);
		statusBanner->setVisible(!text.trimmed().isEmpty());
	};

	// Scroll container
	auto *scroll = new QScrollArea(dialog);
	scroll->setWidgetResizable(true);
	auto *container = new QWidget(scroll);
	container->setObjectName(QStringLiteral("ScrollContainer"));
	auto *cardsLayout = new QVBoxLayout(container);
	cardsLayout->setContentsMargins(2, 2, 6, 8);
	cardsLayout->setSpacing(10);
	scroll->setWidget(container);
	rootLayout->addWidget(scroll, 1);

	const auto currentOverride = GetProfileOverride(user).value_or(
		LocalProfileOverride{});

	// --- Card 1: Status & Telegram Premium ---
	auto *statusCard = CreateGlassCard(
		container,
		QStringLiteral("Статусы аккаунта (локально)"),
		user->isSelf()
			? QStringLiteral(
				"Заморозка включает системную плашку Telegram; разморозить можно всегда здесь же через ⋯.")
			: QStringLiteral(
				"Включает визуальный статус замороженного или удалённого аккаунта и локальный Premium."));
	auto *statusCardLayout = qobject_cast<QVBoxLayout*>(statusCard->layout());

	auto *frozenCheck = new QCheckBox(
		QStringLiteral("Заморозить аккаунт (локально)"),
		statusCard);
	frozenCheck->setChecked(currentOverride.frozen.value_or(false));
	auto *deletedCheck = new QCheckBox(
		QStringLiteral("Удалить аккаунт (локально — Deleted Account + пустая аватарка)"),
		statusCard);
	deletedCheck->setChecked(currentOverride.deleted.value_or(false));
	auto *premiumCheck = new QCheckBox(
		QStringLiteral("Локальный Telegram Premium (значок + статус-эмодзи)"),
		statusCard);
	premiumCheck->setChecked(
		currentOverride.premium.value_or(user->isPremium()));

	statusCardLayout->addWidget(frozenCheck);
	statusCardLayout->addWidget(deletedCheck);
	statusCardLayout->addWidget(premiumCheck);
	cardsLayout->addWidget(statusCard);

	QObject::connect(frozenCheck, &QCheckBox::toggled, dialog, [=](bool checked) {
		if (const auto u = resolveUser()) {
			SetFrozenOverride(u, checked ? std::optional<bool>(true) : std::nullopt);
			showStatus(checked
				? QStringLiteral("Аккаунт локально заморожен.")
				: QStringLiteral("Локальная заморозка снята."));
		}
	});
	QObject::connect(deletedCheck, &QCheckBox::toggled, dialog, [=](bool checked) {
		if (const auto u = resolveUser()) {
			SetDeletedOverride(u, checked ? std::optional<bool>(true) : std::nullopt);
			showStatus(checked
				? QStringLiteral("Аккаунт локально помечен как Удалённый.")
				: QStringLiteral("Локальное удаление снято."));
		}
	});
	QObject::connect(premiumCheck, &QCheckBox::toggled, dialog, [=](bool checked) {
		if (const auto u = resolveUser()) {
			SetPremiumOverride(u, checked);
			showStatus(checked
				? QStringLiteral("Локальный Telegram Premium включён.")
				: QStringLiteral("Локальный Telegram Premium отключён."));
		}
	});

	// --- Card 2: Identity (Nickname, Bio, Avatar) ---
	auto *identityCard = CreateGlassCard(
		container,
		QStringLiteral("Имя, описание и аватарка"));
	auto *identityLayout = qobject_cast<QVBoxLayout*>(identityCard->layout());

	auto *nameRow = new QHBoxLayout();
	auto *firstEdit = new QLineEdit(
		currentOverride.firstName.value_or(user->firstName),
		identityCard);
	firstEdit->setPlaceholderText(QStringLiteral("Имя / Никнейм"));
	auto *lastEdit = new QLineEdit(
		currentOverride.lastName.value_or(user->lastName),
		identityCard);
	lastEdit->setPlaceholderText(QStringLiteral("Фамилия (необязательно)"));
	auto *applyNameBtn = new QPushButton(QStringLiteral("Применить"), identityCard);
	applyNameBtn->setObjectName(QStringLiteral("CrimsonBtn"));
	auto *clearNameBtn = new QPushButton(QStringLiteral("Сброс"), identityCard);
	nameRow->addWidget(firstEdit, 1);
	nameRow->addWidget(lastEdit, 1);
	nameRow->addWidget(applyNameBtn);
	nameRow->addWidget(clearNameBtn);
	identityLayout->addLayout(nameRow);

	auto *bioEdit = new QTextEdit(identityCard);
	bioEdit->setFixedHeight(62);
	bioEdit->setPlaceholderText(QStringLiteral("О себе (Bio)..."));
	bioEdit->setPlainText(currentOverride.about.value_or(user->about()));
	identityLayout->addWidget(bioEdit);

	auto *bioBtnRow = new QHBoxLayout();
	bioBtnRow->addStretch(1);
	auto *clearBioBtn = new QPushButton(QStringLiteral("Сбросить Bio"), identityCard);
	auto *applyBioBtn = new QPushButton(QStringLiteral("Сохранить Bio"), identityCard);
	applyBioBtn->setObjectName(QStringLiteral("CrimsonBtn"));
	bioBtnRow->addWidget(clearBioBtn);
	bioBtnRow->addWidget(applyBioBtn);
	identityLayout->addLayout(bioBtnRow);

	auto *avatarRow = new QHBoxLayout();
	auto *avatarPreview = new QLabel(identityCard);
	avatarPreview->setFixedSize(48, 48);
	const auto refreshAvatarPreview = [=] {
		if (!dlgPtr) {
			return;
		}
		if (const auto u = resolveUser()) {
			if (const auto custom = CustomAvatarImage(u)) {
				avatarPreview->setPixmap(MakeCircleAvatarPixmap(*custom, 48));
				return;
			}
		}
		avatarPreview->setPixmap(MakeCircleAvatarPixmap(QImage(), 48));
	};
	refreshAvatarPreview();

	auto *pickAvatarBtn = new QPushButton(QStringLiteral("Выбрать файл"), identityCard);
	auto *paintAvatarBtn = new QPushButton(QStringLiteral("Paint"), identityCard);
	auto *clearAvatarBtn = new QPushButton(QStringLiteral("Сброс"), identityCard);
	avatarRow->addWidget(avatarPreview);
	avatarRow->addWidget(pickAvatarBtn);
	avatarRow->addWidget(paintAvatarBtn);
	avatarRow->addWidget(clearAvatarBtn);
	avatarRow->addStretch(1);
	identityLayout->addLayout(avatarRow);
	cardsLayout->addWidget(identityCard);

	QObject::connect(applyNameBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			const auto first = firstEdit->text().trimmed();
			const auto last = lastEdit->text().trimmed();
			SetNameOverride(
				u,
				first.isEmpty() ? std::optional<QString>() : first,
				last.isEmpty() ? std::optional<QString>() : last);
			showStatus(QStringLiteral("Локальный никнейм обновлён."));
		}
	});
	QObject::connect(clearNameBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			SetNameOverride(u, std::nullopt, std::nullopt);
			firstEdit->setText(u->firstName);
			lastEdit->setText(u->lastName);
			showStatus(QStringLiteral("Никнейм сброшен к оригиналу."));
		}
	});
	QObject::connect(applyBioBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			SetAboutOverride(u, bioEdit->toPlainText().trimmed());
			showStatus(QStringLiteral("Локальное описание (Bio) сохранено."));
		}
	});
	QObject::connect(clearBioBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			SetAboutOverride(u, std::nullopt);
			bioEdit->setPlainText(u->about());
			showStatus(QStringLiteral("Описание сброшено к оригиналу."));
		}
	});
	QObject::connect(pickAvatarBtn, &QPushButton::clicked, dialog, [=] {
		const auto path = QFileDialog::getOpenFileName(
			dialog,
			QStringLiteral("Выберите аватарку"),
			QString(),
			QStringLiteral("Images (*.png *.jpg *.jpeg *.webp *.bmp)"));
		if (!dlgPtr || path.isEmpty()) {
			return;
		}
		QImage img(path);
		if (img.isNull()) {
			showStatus(QStringLiteral("Не удалось открыть выбранное изображение."));
			return;
		}
		if (const auto u = resolveUser()) {
			SetCustomAvatar(u, std::move(img));
			refreshAvatarPreview();
			showStatus(QStringLiteral("Локальная аватарка установлена."));
		}
	});
	QObject::connect(paintAvatarBtn, &QPushButton::clicked, dialog, [=] {
		QImage initial;
		if (const auto u = resolveUser()) {
			if (const auto custom = CustomAvatarImage(u)) {
				initial = *custom;
			}
		}
		ShowPaintDialog(
			dialog,
			QSize(512, 512),
			initial,
			false,
			[=](QImage painted) {
				if (!dlgPtr) {
					return;
				}
				if (const auto u = resolveUser()) {
					SetCustomAvatar(u, std::move(painted));
					refreshAvatarPreview();
					showStatus(QStringLiteral("Нарисованная аватарка применена."));
				}
			});
	});
	QObject::connect(clearAvatarBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			ClearCustomAvatar(u);
			refreshAvatarPreview();
			showStatus(QStringLiteral("Аватарка сброшена к серверной."));
		}
	});

	// --- Card 3: Personal Channel, +888 Anonymous Number, NFT Usernames ---
	auto *fragmentCard = CreateGlassCard(
		container,
		QStringLiteral("Личный канал, +888 номер и NFT-юзернеймы"));
	auto *fragmentLayout = qobject_cast<QVBoxLayout*>(fragmentCard->layout());

	// Personal channel
	auto *channelRow = new QHBoxLayout();
	QString initialChannel;
	if (const auto cid = user->personalChannelId()) {
		if (const auto peer = session->data().peer(peerFromChannel(cid))) {
			if (!peer->username().isEmpty()) {
				initialChannel = QStringLiteral("@") + peer->username();
			} else if (!peer->name().isEmpty()) {
				initialChannel = peer->name();
			}
		}
	}
	auto *channelEdit = new QLineEdit(initialChannel, fragmentCard);
	channelEdit->setPlaceholderText(QStringLiteral("@channel или t.me/channel"));
	auto *setChannelBtn = new QPushButton(QStringLiteral("Привязать"), fragmentCard);
	setChannelBtn->setObjectName(QStringLiteral("CrimsonBtn"));
	auto *clearChannelBtn = new QPushButton(QStringLiteral("Убрать"), fragmentCard);
	channelRow->addWidget(channelEdit, 1);
	channelRow->addWidget(setChannelBtn);
	channelRow->addWidget(clearChannelBtn);
	fragmentLayout->addLayout(channelRow);

	// Anonymous +888 phone
	auto *phoneRow = new QHBoxLayout();
	auto *phoneEdit = new QLineEdit(
		currentOverride.anonymousPhone.has_value()
			? (u'+' + *currentOverride.anonymousPhone)
			: QString(),
		fragmentCard);
	phoneEdit->setPlaceholderText(QStringLiteral("+888 0123 4567"));
	auto *random888Btn = new QPushButton(QStringLiteral("Рандом +888"), fragmentCard);
	auto *applyPhoneBtn = new QPushButton(QStringLiteral("Задать"), fragmentCard);
	applyPhoneBtn->setObjectName(QStringLiteral("CrimsonBtn"));
	auto *clearPhoneBtn = new QPushButton(QStringLiteral("Сброс"), fragmentCard);
	phoneRow->addWidget(phoneEdit, 1);
	phoneRow->addWidget(random888Btn);
	phoneRow->addWidget(applyPhoneBtn);
	phoneRow->addWidget(clearPhoneBtn);
	fragmentLayout->addLayout(phoneRow);

	// NFT usernames
	auto *unameRow = new QHBoxLayout();
	auto *unameEdit = new QLineEdit(fragmentCard);
	unameEdit->setPlaceholderText(QStringLiteral("Добавить NFT-юзер (@xenon или xenon)"));
	auto *addUnameBtn = new QPushButton(QStringLiteral("+ NFT юзер"), fragmentCard);
	addUnameBtn->setObjectName(QStringLiteral("CrimsonBtn"));
	auto *clearUnamesBtn = new QPushButton(QStringLiteral("Сброс"), fragmentCard);
	unameRow->addWidget(unameEdit, 1);
	unameRow->addWidget(addUnameBtn);
	unameRow->addWidget(clearUnamesBtn);
	fragmentLayout->addLayout(unameRow);

	auto *unameChipsHost = new QWidget(fragmentCard);
	auto *unameChipsLayout = new QHBoxLayout(unameChipsHost);
	unameChipsLayout->setContentsMargins(0, 0, 0, 0);
	unameChipsLayout->setSpacing(6);
	fragmentLayout->addWidget(unameChipsHost);
	cardsLayout->addWidget(fragmentCard);

	auto rebuildChips = std::make_shared<std::function<void()>>();
	*rebuildChips = [=] {
		ClearLayoutItems(unameChipsLayout);
		const auto u = resolveUser();
		if (!u) {
			return;
		}
		const auto ov = GetProfileOverride(u);
		if (!ov || !ov->nftUsernames.has_value()) {
			auto *hint = new QLabel(
				QStringLiteral("Используются серверные юзернеймы."),
				unameChipsHost);
			hint->setObjectName(QStringLiteral("MutedLabel"));
			unameChipsLayout->addWidget(hint);
			unameChipsLayout->addStretch(1);
			return;
		}
		for (const auto &handle : *ov->nftUsernames) {
			auto *chip = new QPushButton(
				QStringLiteral("@%1  ×").arg(handle),
				unameChipsHost);
			chip->setObjectName(QStringLiteral("ChipBtn"));
			QObject::connect(chip, &QPushButton::clicked, dialog, [=] {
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
				}
			});
			unameChipsLayout->addWidget(chip);
		}
		unameChipsLayout->addStretch(1);
	};
	(*rebuildChips)();

	QObject::connect(setChannelBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			showStatus(QStringLiteral("Ищем канал..."));
			ResolvePersonalChannel(u, channelEdit->text(), [=](bool ok, QString msg) {
				if (!*alive) {
					return;
				}
				showStatus(msg);
				(void)ok;
			});
		}
	});
	QObject::connect(clearChannelBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			SetPersonalChannelOverride(u, std::nullopt, 0);
			channelEdit->clear();
			showStatus(QStringLiteral("Личный канал сброшен."));
		}
	});
	QObject::connect(random888Btn, &QPushButton::clicked, dialog, [=] {
		const auto digits = GenerateRandom888Digits();
		phoneEdit->setText(u'+' + digits);
		if (const auto u = resolveUser()) {
			SetAnonymousPhoneOverride(u, digits);
			showStatus(QStringLiteral("Выдан случайный анонимный номер +%1.").arg(digits));
		}
	});
	QObject::connect(applyPhoneBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			const auto raw = phoneEdit->text().trimmed();
			SetAnonymousPhoneOverride(u, raw.isEmpty() ? std::optional<QString>() : raw);
			showStatus(raw.isEmpty()
				? QStringLiteral("Номер сброшен к оригиналу.")
				: QStringLiteral("Локальный номер обновлён."));
		}
	});
	QObject::connect(clearPhoneBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			SetAnonymousPhoneOverride(u, std::nullopt);
			phoneEdit->clear();
			showStatus(QStringLiteral("Номер возвращён к серверному."));
		}
	});
	QObject::connect(addUnameBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			auto text = unameEdit->text().trimmed();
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
	});
	QObject::connect(clearUnamesBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			SetNftUsernamesOverride(u, std::nullopt);
			(*rebuildChips)();
			showStatus(QStringLiteral("Юзернеймы возвращены к серверным."));
		}
	});

	// --- Card 4: Emoji Status & NFT Gifts ---
	auto *nftCard = CreateGlassCard(
		container,
		QStringLiteral("Эмодзи-статус и NFT-гифты"),
		QStringLiteral(
			"Нажмите на эмодзи ниже для статуса или добавьте NFT-подарок по ссылке t.me/nft/... либо создайте свой."));
	auto *nftLayout = qobject_cast<QVBoxLayout*>(nftCard->layout());

	// Quick emoji status picker strip
	auto *emojiRow = new QHBoxLayout();
	emojiRow->setSpacing(6);
	struct PendingEmojiThumb {
		QPointer<QPushButton> btn;
		std::shared_ptr<Data::DocumentMedia> media;
	};
	auto pendingThumbs = std::make_shared<std::vector<PendingEmojiThumb>>();
	auto downloadLifetime = std::make_shared<rpl::lifetime>();
	const auto docs = CollectAvailableStatusDocs(session, 10);
	for (const auto &doc : docs) {
		auto *btn = new QPushButton(nftCard);
		btn->setObjectName(QStringLiteral("EmojiTile"));
		const auto media = doc->createMediaView();
		media->checkStickerSmall();
		if (const auto img = media->getStickerSmallNow();
				img && !img->isNull() && !img->original().isNull()) {
			btn->setIcon(QIcon(QPixmap::fromImage(img->original())));
			btn->setIconSize(QSize(24, 24));
		} else {
			btn->setText(doc->sticker() && !doc->sticker()->alt.isEmpty()
				? doc->sticker()->alt
				: QStringLiteral("★"));
			pendingThumbs->push_back({ QPointer<QPushButton>(btn), media });
		}
		btn->setToolTip(QStringLiteral("Поставить как эмодзи-статус (ID %1)").arg(doc->id));
		QObject::connect(btn, &QPushButton::clicked, dialog, [=] {
			if (const auto u = resolveUser()) {
				if (!u->isPremium()) {
					SetPremiumOverride(u, true);
					const QSignalBlocker blockPremium(premiumCheck);
					premiumCheck->setChecked(true);
				}
				SetEmojiStatusOverride(u, EmojiStatusId{ .documentId = doc->id });
				showStatus(QStringLiteral("Эмодзи-статус установлен (ID %1).").arg(doc->id));
			}
		});
		emojiRow->addWidget(btn);
	}
	if (!pendingThumbs->empty()) {
		session->downloaderTaskFinished(
		) | rpl::on_next([pendingThumbs, alive, dlgPtr] {
			if (!*alive || !dlgPtr) {
				return;
			}
			for (auto it = pendingThumbs->begin(); it != pendingThumbs->end();) {
				if (!it->btn) {
					it = pendingThumbs->erase(it);
					continue;
				}
				if (const auto img = it->media->getStickerSmallNow();
						img && !img->isNull() && !img->original().isNull()) {
					it->btn->setText(QString());
					it->btn->setIcon(QIcon(QPixmap::fromImage(img->original())));
					it->btn->setIconSize(QSize(24, 24));
					it = pendingThumbs->erase(it);
				} else {
					++it;
				}
			}
		}, *downloadLifetime);
	}
	auto *clearEmojiBtn = new QPushButton(QStringLiteral("Сброс статуса"), nftCard);
	emojiRow->addStretch(1);
	emojiRow->addWidget(clearEmojiBtn);
	nftLayout->addLayout(emojiRow);

	// Custom docId row
	auto *docIdRow = new QHBoxLayout();
	auto *docIdEdit = new QLineEdit(nftCard);
	docIdEdit->setPlaceholderText(QStringLiteral("Custom Emoji ID (числовой Document ID)"));
	auto *setDocIdBtn = new QPushButton(QStringLiteral("Поставить по ID"), nftCard);
	docIdRow->addWidget(docIdEdit, 1);
	docIdRow->addWidget(setDocIdBtn);
	nftLayout->addLayout(docIdRow);

	// Real t.me/nft link resolver
	auto *nftLinkRow = new QHBoxLayout();
	auto *nftLinkEdit = new QLineEdit(nftCard);
	nftLinkEdit->setPlaceholderText(QStringLiteral("https://t.me/nft/PlushPepe-1 или PlushPepe-1"));
	auto *addNftBtn = new QPushButton(QStringLiteral("+ NFT в профиль"), nftCard);
	addNftBtn->setObjectName(QStringLiteral("CrimsonBtn"));
	auto *wearNftBtn = new QPushButton(QStringLiteral("★ NFT + Статус"), nftCard);
	wearNftBtn->setObjectName(QStringLiteral("CrimsonBtn"));
	nftLinkRow->addWidget(nftLinkEdit, 1);
	nftLinkRow->addWidget(addNftBtn);
	nftLinkRow->addWidget(wearNftBtn);
	nftLayout->addLayout(nftLinkRow);

	// Synthetic local NFT creator
	auto *synthRow = new QHBoxLayout();
	auto *synthTitleEdit = new QLineEdit(nftCard);
	synthTitleEdit->setPlaceholderText(QStringLiteral("Название своего NFT (напр. Xenon Crown)"));
	auto *synthNumSpin = new QSpinBox(nftCard);
	synthNumSpin->setRange(1, 999999);
	synthNumSpin->setPrefix(QStringLiteral("#"));
	synthNumSpin->setValue(1);
	auto *createSynthBtn = new QPushButton(QStringLiteral("+ Создать свой NFT"), nftCard);
	auto *wearSynthBtn = new QPushButton(QStringLiteral("★ Создать и в статус"), nftCard);
	synthRow->addWidget(synthTitleEdit, 1);
	synthRow->addWidget(synthNumSpin);
	synthRow->addWidget(createSynthBtn);
	synthRow->addWidget(wearSynthBtn);
	nftLayout->addLayout(synthRow);

	// List of active custom gifts
	auto *giftsListHost = new QWidget(nftCard);
	auto *giftsListLayout = new QVBoxLayout(giftsListHost);
	giftsListLayout->setContentsMargins(0, 4, 0, 0);
	giftsListLayout->setSpacing(6);
	nftLayout->addWidget(giftsListHost);
	cardsLayout->addWidget(nftCard);

	const auto presetIdx = std::make_shared<int>(0);
	auto rebuildGiftsList = std::make_shared<std::function<void()>>();
	*rebuildGiftsList = [=] {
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
			emptyLbl->setObjectName(QStringLiteral("MutedLabel"));
			giftsListLayout->addWidget(emptyLbl);
			return;
		}
		for (const auto &g : custom) {
			auto *rowW = new QWidget(giftsListHost);
			auto *rowL = new QHBoxLayout(rowW);
			rowL->setContentsMargins(0, 0, 0, 0);
			const auto titleText = g.info.unique
				? Data::UniqueGiftName(*g.info.unique)
				: QStringLiteral("Gift #%1").arg(g.giftNum);
			auto *nameLbl = new QLabel(titleText, rowW);
			auto *wearBtn = new QPushButton(QStringLiteral("★ В статус"), rowW);
			auto *delBtn = new QPushButton(QStringLiteral("Удалить"), rowW);
			delBtn->setObjectName(QStringLiteral("DangerOutlineBtn"));
			rowL->addWidget(nameLbl, 1);
			rowL->addWidget(wearBtn);
			rowL->addWidget(delBtn);

			QObject::connect(wearBtn, &QPushButton::clicked, dialog, [=] {
				if (const auto target = resolveUser(); target && g.info.unique) {
					if (!target->isPremium()) {
						SetPremiumOverride(target, true);
						const QSignalBlocker blockPremium(premiumCheck);
						premiumCheck->setChecked(true);
					}
					const auto statusId = target->owner().emojiStatuses().fromUniqueGift(
						*g.info.unique);
					SetEmojiStatusOverride(target, statusId);
					showStatus(QStringLiteral("NFT \"%1\" установлен как эмодзи-статус.")
						.arg(titleText));
				}
			});
			QObject::connect(delBtn, &QPushButton::clicked, dialog, [=] {
				if (const auto target = resolveUser()) {
					RemoveCustomGift(target, g.info.id);
					if (*rebuildGiftsList) {
						(*rebuildGiftsList)();
					}
					showStatus(QStringLiteral("Подарок \"%1\" удалён.").arg(titleText));
				}
			});
			giftsListLayout->addWidget(rowW);
		}
	};
	(*rebuildGiftsList)();

	QObject::connect(clearEmojiBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			SetEmojiStatusOverride(u, std::nullopt);
			showStatus(QStringLiteral("Эмодзи-статус сброшен к серверному."));
		}
	});
	QObject::connect(setDocIdBtn, &QPushButton::clicked, dialog, [=] {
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
	});

	const auto triggerNftFetch = [=](bool asStatus) {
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
		AddNftGiftFromLinkOrSlug(u, link, asStatus, [=](bool ok, QString msg) {
			if (!*alive || !dlgPtr) {
				return;
			}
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
		});
	};
	QObject::connect(addNftBtn, &QPushButton::clicked, dialog, [=] {
		triggerNftFetch(false);
	});
	QObject::connect(wearNftBtn, &QPushButton::clicked, dialog, [=] {
		triggerNftFetch(true);
	});

	const auto triggerSynthGift = [=](bool asStatus) {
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
	};
	QObject::connect(createSynthBtn, &QPushButton::clicked, dialog, [=] {
		triggerSynthGift(false);
	});
	QObject::connect(wearSynthBtn, &QPushButton::clicked, dialog, [=] {
		triggerSynthGift(true);
	});

	QObject::connect(resetAllBtn, &QPushButton::clicked, dialog, [=] {
		if (const auto u = resolveUser()) {
			ResetProfileOverride(u);
			{
				const QSignalBlocker blockFrozen(frozenCheck);
				const QSignalBlocker blockDeleted(deletedCheck);
				const QSignalBlocker blockPremium(premiumCheck);
				frozenCheck->setChecked(false);
				deletedCheck->setChecked(false);
				premiumCheck->setChecked(u->isPremium());
			}
			firstEdit->setText(u->firstName);
			lastEdit->setText(u->lastName);
			bioEdit->setPlainText(u->about());
			phoneEdit->clear();
			channelEdit->clear();
			refreshAvatarPreview();
			if (*rebuildChips) {
				(*rebuildChips)();
			}
			if (*rebuildGiftsList) {
				(*rebuildGiftsList)();
			}
			showStatus(QStringLiteral("Все локальные изменения профиля сброшены."));
		}
	});

	QObject::connect(dialog, &QObject::destroyed, [
			rebuildChips,
			rebuildGiftsList,
			downloadLifetime,
			pendingThumbs] {
		*rebuildChips = nullptr;
		*rebuildGiftsList = nullptr;
		downloadLifetime->destroy();
		pendingThumbs->clear();
	});

	// Footer
	auto *footerRow = new QHBoxLayout();
	footerRow->addStretch(1);
	auto *closeBtn = new QPushButton(QStringLiteral("Готово"), dialog);
	closeBtn->setObjectName(QStringLiteral("CrimsonBtn"));
	QObject::connect(closeBtn, &QPushButton::clicked, dialog, &QDialog::accept);
	footerRow->addWidget(closeBtn);
	rootLayout->addLayout(footerRow);

	dialog->show();
	dialog->raise();
	dialog->activateWindow();
}

} // namespace Xenongram
