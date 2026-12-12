/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include "api/api_stickers_creator.h"
#include "apiwrap.h"
#include "base/random.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "boxes/abstract_box.h"
#include "data/data_document.h"
#include "data/data_file_origin.h"
#include "data/data_session.h"
#include "data/data_types.h"
#include "data/stickers/data_stickers.h"
#include "data/stickers/data_stickers_set.h"
#include "lottie/lottie_common.h"
#include "main/main_session.h"
#include "mtproto/sender.h"
#include "storage/file_upload.h"
#include "storage/localimageloader.h"
#include "storage/storage_account.h"
#include "ui/layers/box_content.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "xenongram/xenongram_box_chrome.h"
#include "xenongram/xenongram_lottie_editor.h"

#include <QtCore/QByteArray>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QIcon>
#include <QtGui/QImage>
#include <QtGui/QPixmap>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <memory>
#include <vector>

namespace Xenongram {

struct PackStickerQueueItem {
	QString label;
	QString emoji = QString::fromUtf8("\xF0\x9F\x98\x8E");
	QByteArray tgsBytes;
	QImage thumbnail;
};

class PackCreatorBox final : public Ui::BoxContent {
public:
	PackCreatorBox(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		std::vector<PackStickerQueueItem> *sharedQueue,
		PackStickerQueueItem currentCanvasItem,
		bool defaultEmojiMode = true,
		Fn<void()> onQueueChanged = nullptr)
	: Ui::BoxContent()
	, _controllerWeak(controller)
	, _sessionWeak(&controller->session())
	, _sharedQueue(sharedQueue)
	, _currentCanvasItem(std::move(currentCanvasItem))
	, _defaultEmojiMode(defaultEmojiMode)
	, _onQueueChanged(std::move(onQueueChanged))
	, _api(&controller->session().mtp())
	, _mode(defaultEmojiMode ? 1 : 0) {
		_uploadWatchdog.setSingleShot(true);
		QObject::connect(&_uploadWatchdog, &QTimer::timeout, this, [=] {
			if (_uploading) {
				cancelUpload();
				finishWithError(QStringLiteral("Таймаут загрузки файла на сервер Telegram — попробуйте ещё раз."));
			}
		});
	}

	~PackCreatorBox() override {
		cancelUpload();
	}

protected:
	void prepare() override {
		setStyle(_styles.box);
		setNoContentMargin(true);
		setTitle(rpl::single(QStringLiteral("Xenongram · Создать стикерпак / эмодзи-пак")));

		auto closeBtn = object_ptr<XenonModalCloseButton>(this);
		closeBtn->setClickedCallback([=] { closeBox(); });
		addTopButton(std::move(closeBtn));

		_root = new QWidget(this);
		_root->setObjectName(QStringLiteral("XenonStudioRoot"));
		ApplyObsidianDarkPalette(_root);
		_root->setStyleSheet(StudioModalStyleSheet());

		auto *outer = new QVBoxLayout(_root);
		outer->setContentsMargins(14, 6, 14, 10);
		outer->setSpacing(10);

		// Mode selector card
		auto *modeCard = new QFrame(_root);
		modeCard->setObjectName(QStringLiteral("XenonCard"));
		auto *modeLay = new QVBoxLayout(modeCard);
		modeLay->setContentsMargins(12, 10, 12, 10);
		modeLay->setSpacing(8);

		auto *modeLbl = new QLabel(QStringLiteral("ТИП ПУБЛИКАЦИИ В TELEGRAM"), modeCard);
		modeLbl->setObjectName(QStringLiteral("XenonSectionTitle"));
		modeLay->addWidget(modeLbl);

		auto *modeRow = new XenonFlowLayout(6, 6);
		_newStickerBtn = new QPushButton(QStringLiteral("Новый стикерпак"), modeCard);
		_newEmojiBtn = new QPushButton(QStringLiteral("Новый эмодзи-пак"), modeCard);
		_existingSetBtn = new QPushButton(QStringLiteral("В существующий пак"), modeCard);
		for (auto *b : { _newStickerBtn, _newEmojiBtn, _existingSetBtn }) {
			b->setObjectName(QStringLiteral("XenonBtn"));
			b->setCheckable(true);
			b->setCursor(Qt::PointingHandCursor);
			modeRow->addWidget(b);
		}
		_newStickerBtn->setChecked(_mode == 0);
		_newEmojiBtn->setChecked(_mode == 1);
		_existingSetBtn->setChecked(_mode == 2);
		QObject::connect(_newStickerBtn, &QPushButton::clicked, this, [=] { setTargetMode(0); });
		QObject::connect(_newEmojiBtn, &QPushButton::clicked, this, [=] { setTargetMode(1); });
		QObject::connect(_existingSetBtn, &QPushButton::clicked, this, [=] { setTargetMode(2); });
		modeLay->addLayout(modeRow);

		// New set metadata block
		_newMetaWidget = new QWidget(modeCard);
		auto *metaLay = new QVBoxLayout(_newMetaWidget);
		metaLay->setContentsMargins(0, 4, 0, 0);
		metaLay->setSpacing(6);

		_titleEdit = new QLineEdit(_newMetaWidget);
		_titleEdit->setObjectName(QStringLiteral("XenonInput"));
		_titleEdit->setPlaceholderText(QStringLiteral("Название пака (например: Xenon Pack)…"));
		_titleEdit->setText(QStringLiteral("Xenongram Custom"));
		metaLay->addWidget(_titleEdit);

		auto *shortRow = new QHBoxLayout();
		shortRow->setSpacing(6);
		_shortNameEdit = new QLineEdit(_newMetaWidget);
		_shortNameEdit->setObjectName(QStringLiteral("XenonInput"));
		_shortNameEdit->setPlaceholderText(QStringLiteral("Короткая ссылка: my_xenon_pack (латиница/_)"));
		shortRow->addWidget(_shortNameEdit, 1);

		auto *suggestBtn = new QPushButton(QStringLiteral("Авто-ссылка"), _newMetaWidget);
		suggestBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
		suggestBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(suggestBtn, &QPushButton::clicked, this, [=] { requestSuggestedShortName(); });
		shortRow->addWidget(suggestBtn);
		metaLay->addLayout(shortRow);

		_linkPreviewLbl = new QLabel(_newMetaWidget);
		_linkPreviewLbl->setObjectName(QStringLiteral("XenonMuted"));
		metaLay->addWidget(_linkPreviewLbl);
		QObject::connect(_shortNameEdit, &QLineEdit::textChanged, this, [=] { updateLinkPreview(); });
		modeLay->addWidget(_newMetaWidget);

		// Existing owned sets block
		_existingWidget = new QWidget(modeCard);
		auto *exLay = new QVBoxLayout(_existingWidget);
		exLay->setContentsMargins(0, 4, 0, 0);
		exLay->setSpacing(6);
		_existingSetCombo = new QComboBox(_existingWidget);
		_existingSetCombo->setObjectName(QStringLiteral("XenonCombo"));
		ApplyObsidianDarkPalette(_existingSetCombo);
		if (auto *v = _existingSetCombo->view()) {
			ApplyObsidianDarkPalette(v);
		}
		exLay->addWidget(_existingSetCombo);
		_existingWidget->hide();
		modeLay->addWidget(_existingWidget);
		outer->addWidget(modeCard);

		// Items in pack queue card
		auto *itemsCard = new QFrame(_root);
		itemsCard->setObjectName(QStringLiteral("XenonCard"));
		auto *itemsLay = new QVBoxLayout(itemsCard);
		itemsLay->setContentsMargins(12, 10, 12, 10);
		itemsLay->setSpacing(7);

		auto *itemsHdr = new XenonFlowLayout(6, 6);
		_itemsTitleLabel = new QLabel(
			(_mode == 1)
				? QStringLiteral("ЭМОДЗИ В ПАКЕ (.TGS 512×512)")
				: QStringLiteral("СТИКЕРЫ В ПАКЕ (.TGS 512×512)"),
			itemsCard);
		_itemsTitleLabel->setObjectName(QStringLiteral("XenonSectionTitle"));
		itemsHdr->addWidget(_itemsTitleLabel);

		auto *addCurrentBtn = new QPushButton(QStringLiteral("+ Текущий с холста"), itemsCard);
		addCurrentBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
		addCurrentBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(addCurrentBtn, &QPushButton::clicked, this, [=] { addCurrentToList(); });
		itemsHdr->addWidget(addCurrentBtn);

		auto *removeBtn = new QPushButton(QStringLiteral("Убрать"), itemsCard);
		removeBtn->setObjectName(QStringLiteral("XenonDangerBtn"));
		removeBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(removeBtn, &QPushButton::clicked, this, [=] { removeSelectedItem(); });
		itemsHdr->addWidget(removeBtn);
		itemsLay->addLayout(itemsHdr);

		_itemsList = new QListWidget(itemsCard);
		_itemsList->setObjectName(QStringLiteral("XenonList"));
		_itemsList->setIconSize(QSize(34, 34));
		_itemsList->setMinimumHeight(130);
		ApplyObsidianDarkPalette(_itemsList);
		QObject::connect(_itemsList, &QListWidget::currentRowChanged, this, [=](int row) {
			if (row >= 0 && row < int(workingItems().size()) && _emojiEdit) {
				QSignalBlocker b(_emojiEdit);
				_emojiEdit->setText(workingItems()[row].emoji);
			}
		});
		itemsLay->addWidget(_itemsList, 1);

		// Selected item emoji tag row (wraps cleanly)
		auto *emojiRow = new XenonFlowLayout(6, 6);
		emojiRow->addWidget(new QLabel(QStringLiteral("Эмодзи-тег:"), itemsCard));
		_emojiEdit = new QLineEdit(itemsCard);
		_emojiEdit->setObjectName(QStringLiteral("XenonInput"));
		_emojiEdit->setMinimumWidth(72);
		_emojiEdit->setMaximumWidth(112);
		_emojiEdit->setMaxLength(16);
		auto applyEmojiTag = [=](const QString &t) {
			const int row = _itemsList ? _itemsList->currentRow() : -1;
			auto &vec = workingItems();
			if (row >= 0 && row < int(vec.size()) && !t.trimmed().isEmpty()) {
				vec[row].emoji = normalizeTelegramEmoji(t);
				if (auto *it = _itemsList->item(row)) {
					it->setText(QStringLiteral("%1  %2 (%3 KB)")
						.arg(vec[row].emoji, vec[row].label)
						.arg(double(vec[row].tgsBytes.size()) / 1024.0, 0, 'f', 1));
				}
			}
		};
		QObject::connect(_emojiEdit, &QLineEdit::textEdited, this, applyEmojiTag);
		emojiRow->addWidget(_emojiEdit);

		const QStringList quickEmojis = {
			QString::fromUtf8("\xF0\x9F\x98\x8E"),
			QString::fromUtf8("\xF0\x9F\x94\xA5"),
			QString::fromUtf8("\xE2\x9C\xA8"),
			QString::fromUtf8("\xE2\x9D\xA4"),
			QString::fromUtf8("\xF0\x9F\x91\x8D"),
			QString::fromUtf8("\xF0\x9F\x92\x80"),
			QString::fromUtf8("\xF0\x9F\xA4\x96"),
		};
		for (const auto &em : quickEmojis) {
			auto *eb = new QPushButton(em, itemsCard);
			eb->setObjectName(QStringLiteral("XenonBtn"));
			eb->setFixedSize(32, 28);
			eb->setCursor(Qt::PointingHandCursor);
			QObject::connect(eb, &QPushButton::clicked, this, [=] {
				if (_emojiEdit) {
					_emojiEdit->setText(em);
					applyEmojiTag(em);
				}
			});
			emojiRow->addWidget(eb);
		}
		itemsLay->addLayout(emojiRow);
		outer->addWidget(itemsCard, 1);

		_progressLabel = new QLabel(QStringLiteral("Готово к загрузке в Telegram"), _root);
		_progressLabel->setObjectName(QStringLiteral("XenonMuted"));
		_progressLabel->setWordWrap(true);
		outer->addWidget(_progressLabel);

		auto *wrap = new QVBoxLayout(this);
		wrap->setContentsMargins(0, 0, 0, 0);
		wrap->addWidget(_root);

		addLeftButton(
			rpl::single(QStringLiteral("Очистить очередь")),
			[=] {
				workingItems().clear();
				rebuildItemsList();
				if (_onQueueChanged) {
					_onQueueChanged();
				}
			},
			_styles.cancelButton);
		addButton(
			rpl::single(QStringLiteral("Закрыть")),
			[=] { closeBox(); },
			_styles.cancelButton);
		_publishBtn = addButton(
			rpl::single(QStringLiteral("Создать и загрузить")),
			[=] { startPublish(); },
			_styles.primaryButton);

		// Ensure current edited canvas is present if queue is empty
		if (workingItems().empty() && !_currentCanvasItem.tgsBytes.isEmpty()) {
			workingItems().push_back(_currentCanvasItem);
		}
		setTargetMode(_mode);
		populateOwnedSets();
		rebuildItemsList();
		if (_shortNameEdit && _shortNameEdit->text().isEmpty()) {
			_shortNameEdit->setText(generateFallbackShortName());
		}
		updateLinkPreview();

		int winW = 1080;
		int winH = 760;
		if (const auto ctrl = _controllerWeak.get()) {
			if (const auto w = ctrl->widget().get()) {
				const auto sz = w->size();
				if (sz.width() > 400 && sz.height() > 360) {
					winW = sz.width();
					winH = sz.height();
				}
			}
		}
		setDimensions(std::clamp(winW - 48, 580, 720), std::clamp(winH - 64, 540, 680), true);
	}

private:
	struct OwnedSetRef {
		StickerSetIdentifier identifier;
		bool isEmoji = false;
		QString title;
		int count = 0;
	};

	[[nodiscard]] std::vector<PackStickerQueueItem> &workingItems() {
		return _sharedQueue ? *_sharedQueue : _localItems;
	}

	void setTargetMode(int mode) {
		_mode = mode;
		_newStickerBtn->setChecked(mode == 0);
		_newEmojiBtn->setChecked(mode == 1);
		_existingSetBtn->setChecked(mode == 2);
		_newMetaWidget->setVisible(mode == 0 || mode == 1);
		_existingWidget->setVisible(mode == 2);
		if (_itemsTitleLabel) {
			_itemsTitleLabel->setText((mode == 1)
				? QStringLiteral("ЭМОДЗИ В ПАКЕ (.TGS 512×512)")
				: QStringLiteral("СТИКЕРЫ В ПАКЕ (.TGS 512×512)"));
		}
		updateLinkPreview();
	}

	[[nodiscard]] QString generateFallbackShortName() const {
		return QStringLiteral("xenon_%1").arg(base::RandomValue<uint32>() % 900000 + 100000);
	}

	[[nodiscard]] static QString normalizeTelegramEmoji(const QString &raw) {
		QString s = raw.trimmed();
		s.remove(QChar(0xFE0F));
		s.remove(QChar(0xFE0E));
		s = s.trimmed();
		return s.isEmpty() ? QString::fromUtf8("\xF0\x9F\x98\x8E") : s;
	}

	void updateLinkPreview() {
		if (!_linkPreviewLbl) {
			return;
		}
		if (_mode == 2) {
			_linkPreviewLbl->clear();
			return;
		}
		const QString sn = sanitizeShortName(_shortNameEdit ? _shortNameEdit->text() : QString());
		_linkPreviewLbl->setText(sn.isEmpty()
			? QStringLiteral("Ссылка сгенерируется автоматически при создании")
			: QStringLiteral("Ссылка: https://t.me/%1/%2")
				.arg(_mode == 1 ? QStringLiteral("addemoji") : QStringLiteral("addstickers"), sn));
	}

	[[nodiscard]] static QString sanitizeShortName(const QString &raw) {
		QString s = raw.trimmed();
		s.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_]")), QStringLiteral("_"));
		s.replace(QRegularExpression(QStringLiteral("_+")), QStringLiteral("_"));
		while (!s.isEmpty() && s.front() == QLatin1Char('_')) {
			s.remove(0, 1);
		}
		while (!s.isEmpty() && s.back() == QLatin1Char('_')) {
			s.chop(1);
		}
		if (!s.isEmpty() && !s.front().isLetter()) {
			s.prepend(QLatin1Char('x'));
		}
		s = s.left(60);
		while (!s.isEmpty() && s.back() == QLatin1Char('_')) {
			s.chop(1);
		}
		return s;
	}

	void requestSuggestedShortName() {
		const auto session = _sessionWeak.get();
		if (!session || !_titleEdit) {
			return;
		}
		const QString title = _titleEdit->text().trimmed().isEmpty()
			? QStringLiteral("Xenongram")
			: _titleEdit->text().trimmed();
		_api.request(MTPstickers_SuggestShortName(MTP_string(title)))
			.done(crl::guard(this, [=](const MTPstickers_SuggestedShortName &res) {
				const QString s = qs(res.data().vshort_name());
				if (!s.isEmpty() && _shortNameEdit) {
					_shortNameEdit->setText(s);
				}
			})).fail(crl::guard(this, [=](const MTP::Error &) {
				if (_shortNameEdit) {
					_shortNameEdit->setText(generateFallbackShortName());
				}
			})).send();
	}

	void populateOwnedSets() {
		_ownedSets.clear();
		if (!_existingSetCombo) {
			return;
		}
		_existingSetCombo->clear();
		const auto session = _sessionWeak.get();
		if (!session) {
			return;
		}
		const auto &stickers = session->data().stickers();
		const auto &sets = stickers.sets();
		const auto collectOrder = [&](const Data::StickersSetsOrder &order, bool isEmoji) {
			for (const auto setId : order) {
				const auto it = sets.find(setId);
				if (it == sets.end()) {
					continue;
				}
				const auto set = it->second.get();
				if (!(set->flags & Data::StickersSetFlag::AmCreator)) {
					continue;
				}
				OwnedSetRef ref;
				ref.identifier = set->identifier();
				ref.isEmoji = isEmoji;
				ref.title = set->title;
				ref.count = set->count;
				_existingSetCombo->addItem(
					QStringLiteral("[%1] %2 (%3 шт.)")
						.arg(isEmoji ? QStringLiteral("Эмодзи") : QStringLiteral("Стикеры"))
						.arg(set->title)
						.arg(set->count),
					int(_ownedSets.size()));
				_ownedSets.push_back(std::move(ref));
			}
		};
		collectOrder(stickers.setsOrder(), false);
		collectOrder(stickers.emojiSetsOrder(), true);
		if (_ownedSets.empty()) {
			_existingSetCombo->addItem(QStringLiteral("У вас пока нет созданных паков — создайте новый выше"), -1);
		}
	}

	void addCurrentToList() {
		if (_currentCanvasItem.tgsBytes.isEmpty()) {
			showToast(QStringLiteral("Нет готового .tgs на холсте"));
			return;
		}
		workingItems().push_back(_currentCanvasItem);
		rebuildItemsList();
		if (_onQueueChanged) {
			_onQueueChanged();
		}
		if (_itemsList && _itemsList->count() > 0) {
			_itemsList->setCurrentRow(_itemsList->count() - 1);
		}
	}

	void removeSelectedItem() {
		if (!_itemsList) {
			return;
		}
		const int row = _itemsList->currentRow();
		auto &vec = workingItems();
		if (row >= 0 && row < int(vec.size())) {
			vec.erase(vec.begin() + row);
			rebuildItemsList();
			if (_onQueueChanged) {
				_onQueueChanged();
			}
		}
	}

	void rebuildItemsList() {
		if (!_itemsList) {
			return;
		}
		_itemsList->clear();
		const auto &vec = workingItems();
		for (int i = 0; i < int(vec.size()); ++i) {
			const auto &it = vec[i];
			auto *row = new QListWidgetItem(
				QStringLiteral("%1  %2 (%3 KB)")
					.arg(it.emoji, it.label)
					.arg(double(it.tgsBytes.size()) / 1024.0, 0, 'f', 1),
				_itemsList);
			if (!it.thumbnail.isNull()) {
				row->setIcon(QIcon(QPixmap::fromImage(it.thumbnail)));
			}
			_itemsList->addItem(row);
		}
		if (_itemsList->count() > 0) {
			_itemsList->setCurrentRow(0);
			if (_emojiEdit) {
				QSignalBlocker b(_emojiEdit);
				_emojiEdit->setText(vec[0].emoji);
			}
		}
	}

	void startPublish() {
		if (_uploading) {
			return;
		}
		const auto session = _sessionWeak.get();
		if (!session) {
			return;
		}
		auto &items = workingItems();
		if (items.empty()) {
			showToast(QStringLiteral("Добавь хотя бы один стикер в очередь"));
			return;
		}
		for (auto &it : items) {
			QJsonObject parsed;
			if (LottieEdit::ParseTgsJson(it.tgsBytes, &parsed, nullptr)) {
				const QByteArray normalized = LottieEdit::PackJsonToTgs(
					LottieEdit::EnsureValidTelegramTgsDoc(parsed),
					true);
				if (!normalized.isEmpty()) {
					it.tgsBytes = normalized;
				}
			}
			it.emoji = normalizeTelegramEmoji(it.emoji);
			if (it.tgsBytes.size() > LottieEdit::kTelegramTgsMaxBytes) {
				showToast(QStringLiteral("Стикер «%1» превышает лимит Telegram 64 KB")
					.arg(it.label));
				return;
			}
		}
		if (_mode == 2) {
			const int idx = _existingSetCombo ? _existingSetCombo->currentData().toInt() : -1;
			if (idx < 0 || idx >= int(_ownedSets.size())) {
				showToast(QStringLiteral("Выберите существующий созданный вами пак"));
				return;
			}
		} else {
			if (_titleEdit && _titleEdit->text().trimmed().isEmpty()) {
				showToast(QStringLiteral("Введите название нового пака"));
				return;
			}
		}

		_uploading = true;
		if (_publishBtn) {
			_publishBtn->setDisabled(true);
		}
		_uploadedDocs.clear();
		_uploadIndex = 0;
		uploadNextItem();
	}

	void uploadNextItem() {
		const auto session = _sessionWeak.get();
		const auto &items = workingItems();
		if (!session) {
			finishWithError(QStringLiteral("Сессия закрыта"));
			return;
		}
		if (_uploadIndex >= int(items.size())) {
			finalizePackRequest();
			return;
		}

		const auto &item = items[_uploadIndex];
		const bool isEmojiTarget = (_mode == 1)
			|| (_mode == 2 && _existingSetCombo && _existingSetCombo->currentData().toInt() >= 0
				&& _ownedSets[_existingSetCombo->currentData().toInt()].isEmoji);
		const QString filename = isEmojiTarget
			? QStringLiteral("emoji_%1.tgs").arg(_uploadIndex + 1)
			: QStringLiteral("sticker_%1.tgs").arg(_uploadIndex + 1);
		const QString mime = QStringLiteral("application/x-tgsticker");

		if (_progressLabel) {
			_progressLabel->setText(
				QStringLiteral("Загрузка .tgs %1 из %2 на серверы Telegram…")
					.arg(_uploadIndex + 1)
					.arg(int(items.size())));
		}

		const auto docId = base::RandomValue<DocumentId>();
		auto attributes = QVector<MTPDocumentAttribute>{
			MTP_documentAttributeFilename(MTP_string(filename)),
			MTP_documentAttributeImageSize(MTP_int(512), MTP_int(512)),
		};
		auto ready = MakePreparedFile({
			.id = docId,
			.type = SendMediaType::File,
		});
		ready->filename = filename;
		ready->filemime = mime;
		ready->content = item.tgsBytes;
		ready->filesize = item.tgsBytes.size();
		ready->setFileData(item.tgsBytes);
		ready->document = MTP_document(
			MTP_flags(0),
			MTP_long(docId),
			MTP_long(0),
			MTP_bytes(),
			MTP_int(base::unixtime::now()),
			MTP_string(mime),
			MTP_long(item.tgsBytes.size()),
			MTP_vector<MTPPhotoSize>(),
			MTPVector<MTPVideoSize>(),
			MTP_int(session->mtp().mainDcId()),
			MTP_vector<MTPDocumentAttribute>(attributes));

		_uploadLifetime.destroy();
		_activeUploadId = FullMsgId(
			session->userPeerId(),
			session->data().nextLocalMessageId());

		session->uploader().documentReady(
		) | rpl::filter([id = _activeUploadId](const Storage::UploadedMedia &data) {
			return data.fullId == id;
		}) | rpl::on_next(crl::guard(this, [=](const Storage::UploadedMedia &data) {
			_uploadWatchdog.stop();
			_uploadLifetime.destroy();
			_activeUploadId = FullMsgId();
			commitUploadedMedia(data.info.file, filename, mime, item.emoji);
		}), _uploadLifetime);

		session->uploader().documentFailed(
		) | rpl::filter([id = _activeUploadId](const FullMsgId &id_) {
			return id_ == id;
		}) | rpl::on_next(crl::guard(this, [=] {
			_uploadWatchdog.stop();
			_uploadLifetime.destroy();
			_activeUploadId = FullMsgId();
			finishWithError(QStringLiteral("Ошибка загрузки файла на сервер Telegram"));
		}), _uploadLifetime);

		session->uploader().documentProgress(
		) | rpl::filter([id = _activeUploadId](const FullMsgId &id_) {
			return id_ == id;
		}) | rpl::on_next(crl::guard(this, [=] {
			_uploadWatchdog.start(35000);
			if (const auto s = _sessionWeak.get()) {
				const auto doc = s->data().document(docId);
				if (doc && doc->uploading() && doc->uploadingData && doc->uploadingData->size > 0 && _progressLabel) {
					const int pct = int((doc->uploadingData->offset * 100) / doc->uploadingData->size);
					_progressLabel->setText(
						QStringLiteral("Загрузка .tgs %1 из %2 (%3%)…")
							.arg(_uploadIndex + 1)
							.arg(int(items.size()))
							.arg(std::clamp(pct, 0, 100)));
				}
			}
		}), _uploadLifetime);

		_uploadWatchdog.start(35000);
		session->uploader().upload(_activeUploadId, ready);
	}

	void commitUploadedMedia(
			const MTPInputFile &file,
			const QString &filename,
			const QString &mime,
			const QString &emoji) {
		auto attributes = QVector<MTPDocumentAttribute>{
			MTP_documentAttributeFilename(MTP_string(filename)),
			MTP_documentAttributeSticker(
				MTP_flags(0),
				MTP_string(emoji),
				MTP_inputStickerSetEmpty(),
				MTPMaskCoords()),
			MTP_documentAttributeImageSize(MTP_int(512), MTP_int(512)),
		};
		const auto media = MTP_inputMediaUploadedDocument(
			MTP_flags(0),
			file,
			MTPInputFile(),
			MTP_string(mime),
			MTP_vector<MTPDocumentAttribute>(std::move(attributes)),
			MTP_vector<MTPInputDocument>(),
			MTPInputPhoto(),
			MTP_int(0),
			MTP_int(0));

		_activeReqId = _api.request(MTPmessages_UploadMedia(
			MTP_flags(0),
			MTPstring(),
			MTP_inputPeerSelf(),
			media
		)).done(crl::guard(this, [=](const MTPMessageMedia &result) {
			_activeReqId = 0;
			MTPInputDocument inputDoc;
			bool ok = false;
			result.match([&](const MTPDmessageMediaDocument &d) {
				if (const auto doc = d.vdocument()) {
					doc->match([&](const MTPDdocument &meta) {
						inputDoc = MTP_inputDocument(
							meta.vid(),
							meta.vaccess_hash(),
							meta.vfile_reference());
						ok = true;
					}, [](const auto &) {});
				}
			}, [](const auto &) {});
			if (!ok) {
				finishWithError(QStringLiteral("Сервер не вернул документ стикера"));
				return;
			}
			_uploadedDocs.push_back(MTP_inputStickerSetItem(
				MTP_flags(0),
				inputDoc,
				MTP_string(emoji),
				MTPMaskCoords(),
				MTPstring()));
			++_uploadIndex;
			uploadNextItem();
		})).fail(crl::guard(this, [=](const MTP::Error &err) {
			_activeReqId = 0;
			finishWithError(QStringLiteral("UploadMedia: %1").arg(err.type()));
		})).handleFloodErrors().send();
	}

	void finalizePackRequest() {
		const auto session = _sessionWeak.get();
		if (!session || _uploadedDocs.empty()) {
			finishWithError(QStringLiteral("Нет загруженных документов"));
			return;
		}
		if (_mode == 2) {
			const int idx = _existingSetCombo ? _existingSetCombo->currentData().toInt() : -1;
			if (idx < 0 || idx >= int(_ownedSets.size())) {
				finishWithError(QStringLiteral("Пак больше не выбран"));
				return;
			}
			_targetExistingSet = _ownedSets[idx].identifier;
			_targetIsEmoji = _ownedSets[idx].isEmoji;
			_addSetIdx = 0;
			addNextToExistingSet();
			return;
		}

		const bool isEmoji = (_mode == 1);
		const QString title = _titleEdit ? _titleEdit->text().trimmed() : QStringLiteral("Xenongram");
		QString shortName = sanitizeShortName(_shortNameEdit ? _shortNameEdit->text() : QString());
		if (shortName.size() < 4) {
			shortName = generateFallbackShortName();
		}
		_createRetryCount = 0;
		sendCreateStickerSetRequest(title, shortName, isEmoji);
	}

	void sendCreateStickerSetRequest(
			const QString &title,
			const QString &shortName,
			bool isEmoji) {
		if (_progressLabel) {
			_progressLabel->setText(QStringLiteral("Создание пака «%1»…").arg(title));
		}

		using Flag = MTPstickers_CreateStickerSet::Flag;
		auto flags = Flag::f_software | (isEmoji ? Flag::f_emojis : MTPstickers_CreateStickerSet::Flags(0));

		_activeReqId = _api.request(MTPstickers_CreateStickerSet(
			MTP_flags(flags),
			MTP_inputUserSelf(),
			MTP_string(title),
			MTP_string(shortName),
			MTPInputDocument(),
			MTP_vector<MTPInputStickerSetItem>(_uploadedDocs),
			MTP_string("xenongram")
		)).done(crl::guard(this, [=](const MTPmessages_StickerSet &result) {
			_activeReqId = 0;
			_uploading = false;
			if (const auto s = _sessionWeak.get()) {
				result.match([&](const MTPDmessages_stickerSet &data) {
					const auto set = s->data().stickers().feedSetFull(data);
					s->data().stickers().installLocally(set->id);
					if (isEmoji) {
						s->local().writeInstalledCustomEmoji();
						s->api().updateCustomEmoji();
					}
					s->data().stickers().notifyUpdated(
						isEmoji ? Data::StickersType::Emoji : Data::StickersType::Stickers);
				}, [](const auto &) {});
			}
			const QString url = QStringLiteral("https://t.me/%1/%2")
				.arg(isEmoji ? QStringLiteral("addemoji") : QStringLiteral("addstickers"), shortName);
			if (auto *cb = QGuiApplication::clipboard()) {
				cb->setText(url);
			}
			workingItems().clear();
			if (_onQueueChanged) {
				_onQueueChanged();
			}
			const auto weakCtrl = _controllerWeak;
			closeBox();
			if (const auto ctrl = weakCtrl.get()) {
				ctrl->showToast(QStringLiteral("Пак создан и установлен! Ссылка скопирована: %1").arg(url));
			}
		})).fail(crl::guard(this, [=](const MTP::Error &err) {
			_activeReqId = 0;
			const QString code = err.type();
			if ((code.contains(QStringLiteral("SHORT_NAME_OCCUPIED"))
					|| code.contains(QStringLiteral("SHORT_NAME_INVALID")))
					&& _createRetryCount < 2) {
				++_createRetryCount;
				const QString fresh = generateFallbackShortName();
				if (_shortNameEdit) {
					_shortNameEdit->setText(fresh);
					updateLinkPreview();
				}
				sendCreateStickerSetRequest(title, fresh, isEmoji);
				return;
			}
			finishWithError(QStringLiteral("CreateStickerSet: %1").arg(code));
		})).handleFloodErrors().send();
	}

	void addNextToExistingSet() {
		const auto session = _sessionWeak.get();
		if (!session) {
			finishWithError(QStringLiteral("Сессия закрыта"));
			return;
		}
		if (_addSetIdx >= int(_uploadedDocs.size())) {
			_uploading = false;
			workingItems().clear();
			if (_onQueueChanged) {
				_onQueueChanged();
			}
			const auto weakCtrl = _controllerWeak;
			closeBox();
			if (const auto ctrl = weakCtrl.get()) {
				ctrl->showToast(QStringLiteral("Добавлено в пак: %1").arg(int(_uploadedDocs.size())));
			}
			return;
		}
		_activeReqId = _api.request(MTPstickers_AddStickerToSet(
			Data::InputStickerSet(_targetExistingSet),
			_uploadedDocs[_addSetIdx]
		)).done(crl::guard(this, [=](const MTPmessages_StickerSet &result) {
			_activeReqId = 0;
			if (const auto s = _sessionWeak.get()) {
				result.match([&](const MTPDmessages_stickerSet &data) {
					s->data().stickers().feedSetFull(data);
					s->data().stickers().notifyUpdated(
						_targetIsEmoji ? Data::StickersType::Emoji : Data::StickersType::Stickers);
				}, [](const auto &) {});
			}
			++_addSetIdx;
			addNextToExistingSet();
		})).fail(crl::guard(this, [=](const MTP::Error &err) {
			_activeReqId = 0;
			finishWithError(QStringLiteral("AddStickerToSet: %1").arg(err.type()));
		})).handleFloodErrors().send();
	}

	void finishWithError(const QString &msg) {
		_uploading = false;
		if (_publishBtn) {
			_publishBtn->setDisabled(false);
		}
		if (_progressLabel) {
			_progressLabel->setText(msg);
		}
		showToast(msg);
	}

	void cancelUpload() {
		_uploadWatchdog.stop();
		if (_activeUploadId) {
			if (const auto s = _sessionWeak.get()) {
				s->uploader().cancel(_activeUploadId);
			}
			_activeUploadId = FullMsgId();
		}
		if (_activeReqId) {
			_api.request(_activeReqId).cancel();
			_activeReqId = 0;
		}
		_uploadLifetime.destroy();
	}

	base::weak_ptr<Window::SessionController> _controllerWeak;
	base::weak_ptr<Main::Session> _sessionWeak;
	std::vector<PackStickerQueueItem> *_sharedQueue = nullptr;
	std::vector<PackStickerQueueItem> _localItems;
	PackStickerQueueItem _currentCanvasItem;
	bool _defaultEmojiMode = true;
	Fn<void()> _onQueueChanged;
	MTP::Sender _api;
	XenonModalStyles _styles;

	QWidget *_root = nullptr;
	int _mode = 1;
	QPushButton *_newStickerBtn = nullptr;
	QPushButton *_newEmojiBtn = nullptr;
	QPushButton *_existingSetBtn = nullptr;
	QWidget *_newMetaWidget = nullptr;
	QLineEdit *_titleEdit = nullptr;
	QLineEdit *_shortNameEdit = nullptr;
	QLabel *_linkPreviewLbl = nullptr;
	QWidget *_existingWidget = nullptr;
	QComboBox *_existingSetCombo = nullptr;
	QLabel *_itemsTitleLabel = nullptr;
	QListWidget *_itemsList = nullptr;
	QLineEdit *_emojiEdit = nullptr;
	QLabel *_progressLabel = nullptr;
	QPointer<Ui::RoundButton> _publishBtn;

	std::vector<OwnedSetRef> _ownedSets;
	bool _uploading = false;
	QTimer _uploadWatchdog;
	int _createRetryCount = 0;
	FullMsgId _activeUploadId;
	mtpRequestId _activeReqId = 0;
	rpl::lifetime _uploadLifetime;
	int _uploadIndex = 0;
	int _addSetIdx = 0;
	bool _targetIsEmoji = false;
	StickerSetIdentifier _targetExistingSet;
	QVector<MTPInputStickerSetItem> _uploadedDocs;
};

} // namespace Xenongram
