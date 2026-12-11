/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_fake_batch_panel.h"

#include "api/api_chat_participants.h"
#include "apiwrap.h"
#include "base/flat_map.h"
#include "base/flat_set.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_histories.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include "window/window_session_controller.h"
#include "xenongram/xenongram_fake_store.h"
#include "xenongram/xenongram_styles.h"

#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <utility>

namespace Xenongram {
namespace {

constexpr int kPeerIconSize = 20;

[[nodiscard]] QIcon RenderPeerComboIcon(not_null<PeerData*> peer) {
	peer->loadUserpic();
	auto view = peer->createUserpicView();
	QImage image(
		kPeerIconSize,
		kPeerIconSize,
		QImage::Format_ARGB32_Premultiplied);
	image.setDevicePixelRatio(1.0);
	image.fill(Qt::transparent);
	QPainter p(&image);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	peer->paintUserpic(p, view, 0, 0, kPeerIconSize, true);
	p.end();
	return QIcon(QPixmap::fromImage(std::move(image)));
}

[[nodiscard]] QString ElideShort(const QString &text, int maxLen = 24) {
	const auto clean = text.simplified();
	if (clean.size() <= maxLen) {
		return clean;
	}
	return clean.left(maxLen - 1) + QStringLiteral("…");
}

} // namespace

FakeBatchPanel::FakeBatchPanel(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer)
: QWidget(parent)
, _controller(controller)
, _sessionWeak(&controller->session())
, _peer(peer)
, _isPrivateChat(peer->isUser() && !peer->isSelf())
, _isSelfChat(peer->isSelf()) {
	if (const auto session = _sessionWeak.get()) {
		_history = session->data().history(peer).get();
	}
	gatherPeerChoices();
	_styles = LoadStyles();
	setupUi();
	refreshTemplates();

	// Start with two alternating starter rows in PMs, or one clean row otherwise.
	std::vector<FakeTemplateMessage> initial;
	if (_isPrivateChat) {
		FakeTemplateMessage a;
		a.senderKind = FakeSenderKind::Partner;
		a.markRead = true;
		initial.push_back(std::move(a));

		FakeTemplateMessage b;
		b.senderKind = FakeSenderKind::Me;
		b.offsetSeconds = 5;
		b.markRead = true;
		initial.push_back(std::move(b));
	} else {
		initial.push_back(defaultNewRowSpec());
	}
	loadMessages(initial);
}

void FakeBatchPanel::setupUi() {
	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(10);

	buildTemplateCard(root);
	buildMessagesArea(root);
}

void FakeBatchPanel::buildTemplateCard(not_null<QVBoxLayout*> rootLayout) {
	auto *card = new QFrame(this);
	card->setObjectName(QStringLiteral("XenonCard"));
	auto *layout = new QVBoxLayout(card);
	layout->setContentsMargins(12, 10, 12, 10);
	layout->setSpacing(8);

	auto *head = new QHBoxLayout();
	head->setContentsMargins(0, 0, 0, 0);
	head->setSpacing(8);

	auto *title = new QLabel(QStringLiteral("ШАБЛОНЫ ЦЕПОЧЕК"), card);
	title->setObjectName(QStringLiteral("XenonSectionTitle"));
	head->addWidget(title);
	head->addStretch(1);

	auto *hint = new QLabel(QStringLiteral("Выбор сразу загружает смс"), card);
	hint->setObjectName(QStringLiteral("XenonMuted"));
	head->addWidget(hint);
	layout->addLayout(head);

	auto *row = new QHBoxLayout();
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(6);

	_templateCombo = new QComboBox(card);
	_templateCombo->setObjectName(QStringLiteral("XenonCombo"));
	QObject::connect(
		_templateCombo,
		QOverload<int>::of(&QComboBox::currentIndexChanged),
		this,
		[=](int index) {
			if (!_updatingUi) {
				loadTemplateByIndex(index);
			}
		});
	row->addWidget(_templateCombo, 1);

	_openSaveBtn = new QPushButton(QStringLiteral("Сохранить"), card);
	_openSaveBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	_openSaveBtn->setCursor(Qt::PointingHandCursor);
	QObject::connect(_openSaveBtn, &QPushButton::clicked, this, [=] {
		if (_savePromptBar && _savePromptBar->isVisible()) {
			closeSaveTemplatePrompt();
		} else {
			openSaveTemplatePrompt();
		}
	});
	row->addWidget(_openSaveBtn);

	_deleteTemplateBtn = new QPushButton(QStringLiteral("✕"), card);
	_deleteTemplateBtn->setObjectName(QStringLiteral("XenonIconDangerBtn"));
	_deleteTemplateBtn->setFixedSize(28, 28);
	_deleteTemplateBtn->setToolTip(QStringLiteral("Удалить выбранный шаблон"));
	_deleteTemplateBtn->setCursor(Qt::PointingHandCursor);
	QObject::connect(_deleteTemplateBtn, &QPushButton::clicked, this, [=] {
		deleteSelectedTemplate();
	});
	row->addWidget(_deleteTemplateBtn);
	layout->addLayout(row);

	_savePromptBar = new QWidget(card);
	_savePromptBar->setVisible(false);
	auto *saveLayout = new QHBoxLayout(_savePromptBar);
	saveLayout->setContentsMargins(0, 2, 0, 0);
	saveLayout->setSpacing(6);

	_templateNameEdit = new QLineEdit(_savePromptBar);
	_templateNameEdit->setObjectName(QStringLiteral("XenonInput"));
	_templateNameEdit->setPlaceholderText(QStringLiteral("Название шаблона (например: Прайс / Диалог)…"));
	QObject::connect(_templateNameEdit, &QLineEdit::returnPressed, this, [=] {
		confirmSaveTemplate();
	});
	saveLayout->addWidget(_templateNameEdit, 1);

	_confirmSaveBtn = new QPushButton(QStringLiteral("Сохранить шаблон"), _savePromptBar);
	_confirmSaveBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	_confirmSaveBtn->setCursor(Qt::PointingHandCursor);
	QObject::connect(_confirmSaveBtn, &QPushButton::clicked, this, [=] {
		confirmSaveTemplate();
	});
	saveLayout->addWidget(_confirmSaveBtn);

	_cancelSaveBtn = new QPushButton(QStringLiteral("Отмена"), _savePromptBar);
	_cancelSaveBtn->setObjectName(QStringLiteral("XenonBtn"));
	_cancelSaveBtn->setCursor(Qt::PointingHandCursor);
	QObject::connect(_cancelSaveBtn, &QPushButton::clicked, this, [=] {
		closeSaveTemplatePrompt();
	});
	saveLayout->addWidget(_cancelSaveBtn);

	layout->addWidget(_savePromptBar);
	rootLayout->addWidget(card);
}

void FakeBatchPanel::buildMessagesArea(not_null<QVBoxLayout*> rootLayout) {
	auto *headerRow = new QHBoxLayout();
	headerRow->setContentsMargins(2, 0, 2, 0);
	headerRow->setSpacing(8);

	_countHeaderLabel = new QLabel(QStringLiteral("ЛОКАЛЬНЫЕ СООБЩЕНИЯ"), this);
	_countHeaderLabel->setObjectName(QStringLiteral("XenonSectionTitle"));
	headerRow->addWidget(_countHeaderLabel);
	headerRow->addStretch(1);

	_addRowBtn = new QPushButton(QStringLiteral("+ Добавить сообщение"), this);
	_addRowBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	_addRowBtn->setCursor(Qt::PointingHandCursor);
	QObject::connect(_addRowBtn, &QPushButton::clicked, this, [=] {
		addRow(defaultNewRowSpec(), true);
	});
	headerRow->addWidget(_addRowBtn);
	rootLayout->addLayout(headerRow);

	_rowsScroll = new QScrollArea(this);
	_rowsScroll->setObjectName(QStringLiteral("XenonScrollArea"));
	_rowsScroll->setWidgetResizable(true);
	_rowsScroll->setFrameShape(QFrame::NoFrame);
	_rowsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	_rowsContainer = new QWidget(_rowsScroll);
	_rowsContainer->setObjectName(QStringLiteral("XenonScrollContent"));
	_rowsLayout = new QVBoxLayout(_rowsContainer);
	_rowsLayout->setContentsMargins(0, 0, 6, 4);
	_rowsLayout->setSpacing(8);
	_rowsLayout->addStretch(1);

	_rowsScroll->setWidget(_rowsContainer);
	rootLayout->addWidget(_rowsScroll, 1);
}

void FakeBatchPanel::gatherPeerChoices() {
	_peerChoices.clear();
	const auto session = _sessionWeak.get();
	if (!session) {
		return;
	}
	const auto selfUser = session->user();

	if (_isPrivateChat) {
		PeerChoice partnerChoice;
		partnerChoice.kind = FakeSenderKind::Partner;
		partnerChoice.peerId = _peer->id;
		partnerChoice.label = QStringLiteral("От собеседника (%1)")
			.arg(ElideShort(_peer->name(), 22));
		partnerChoice.icon = peerIcon(_peer);
		_peerChoices.push_back(std::move(partnerChoice));

		PeerChoice meChoice;
		meChoice.kind = FakeSenderKind::Me;
		meChoice.peerId = selfUser->id;
		meChoice.label = QStringLiteral("От меня (%1)")
			.arg(ElideShort(selfUser->name(), 22));
		meChoice.icon = peerIcon(selfUser);
		_peerChoices.push_back(std::move(meChoice));
	} else if (_isSelfChat) {
		PeerChoice meChoice;
		meChoice.kind = FakeSenderKind::Me;
		meChoice.peerId = selfUser->id;
		meChoice.label = QStringLiteral("От меня (%1)")
			.arg(ElideShort(selfUser->name(), 22));
		meChoice.icon = peerIcon(selfUser);
		_peerChoices.push_back(std::move(meChoice));
	} else {
		base::flat_set<PeerId> seen;
		std::vector<not_null<PeerData*>> members;
		const auto addMember = [&](PeerData *candidate) {
			if (!candidate
				|| candidate->isServiceUser()
				|| candidate->isSavedHiddenAuthor()
				|| candidate == selfUser) {
				return;
			}
			if (seen.emplace(candidate->id).second) {
				members.push_back(candidate);
			}
		};

		PeerChoice meChoice;
		meChoice.kind = FakeSenderKind::Me;
		meChoice.peerId = selfUser->id;
		meChoice.label = QStringLiteral("От меня (%1)")
			.arg(ElideShort(selfUser->name(), 22));
		meChoice.icon = peerIcon(selfUser);
		_peerChoices.push_back(std::move(meChoice));

		if (_peer->isBroadcast()) {
			addMember(_peer);
		}
		if (const auto chat = _peer->asChat()) {
			for (const auto &u : chat->participants) {
				addMember(u);
			}
			for (const auto &u : chat->lastAuthors) {
				addMember(u);
			}
		} else if (const auto channel = _peer->asChannel()) {
			if (channel->isMegagroup() && channel->mgInfo) {
				if (!channel->canViewMembers()) {
					if (!channel->mgInfo->adminsLoaded && !_requestedAdmins) {
						_requestedAdmins = true;
						session->api().chatParticipants().requestAdmins(channel);
					}
					for (const auto &userId : channel->mgInfo->admins) {
						addMember(channel->owner().userLoaded(userId));
					}
				} else if ((channel->mgInfo->lastParticipants.empty()
						|| channel->lastParticipantsRequestNeeded())
					&& !_requestedLastParticipants) {
					_requestedLastParticipants = true;
					session->api().chatParticipants().requestLast(channel);
				}
				for (const auto &u : channel->mgInfo->lastParticipants) {
					addMember(u);
				}
				for (const auto &[u, admin] : channel->mgInfo->lastAdmins) {
					addMember(u);
				}
			}
		}
		if (_history) {
			int scanned = 0;
			for (auto bi = _history->blocks.rbegin();
				bi != _history->blocks.rend() && scanned < 150;
				++bi) {
				const auto &msgs = (*bi)->messages;
				for (auto mi = msgs.rbegin();
					mi != msgs.rend() && scanned < 150;
					++mi) {
					++scanned;
					const auto item = (*mi)->data();
					addMember(item->displayFrom());
					addMember(item->author());
				}
			}
		}

		for (const auto &member : members) {
			PeerChoice choice;
			choice.kind = FakeSenderKind::ChatPeer;
			choice.peerId = member->id;
			const auto uname = member->username();
			choice.label = uname.isEmpty()
				? ElideShort(member->name(), 28)
				: QStringLiteral("%1 (@%2)").arg(ElideShort(member->name(), 18), uname);
			choice.icon = peerIcon(member);
			_peerChoices.push_back(std::move(choice));
		}

		if (members.empty()) {
			PeerChoice chatChoice;
			chatChoice.kind = FakeSenderKind::Partner;
			chatChoice.peerId = _peer->id;
			chatChoice.label = QStringLiteral("От чата (%1)").arg(ElideShort(_peer->name(), 22));
			chatChoice.icon = peerIcon(_peer);
			_peerChoices.push_back(std::move(chatChoice));
		}
	}

	PeerChoice customChoice;
	customChoice.kind = FakeSenderKind::CustomName;
	customChoice.peerId = 0;
	customChoice.label = QStringLiteral("Своё имя…");
	_peerChoices.push_back(std::move(customChoice));
}

QIcon FakeBatchPanel::peerIcon(not_null<PeerData*> peer) {
	return RenderPeerComboIcon(peer);
}

void FakeBatchPanel::refreshPeers() {
	std::vector<FakeTemplateMessage> current;
	current.reserve(_rows.size());
	for (int i = 0; i < int(_rows.size()); ++i) {
		current.push_back(readRow(i));
	}
	gatherPeerChoices();
	const bool prev = _updatingUi;
	_updatingUi = true;
	for (int i = 0; i < int(_rows.size()); ++i) {
		populateSenderCombo(_rows[i].senderCombo, current[i]);
		updateRowCustomAuthorVisibility(i);
	}
	_updatingUi = prev;
}

void FakeBatchPanel::refreshStyles() {
	_styles = LoadStyles();
	const bool prev = _updatingUi;
	_updatingUi = true;
	for (int i = 0; i < int(_rows.size()); ++i) {
		const auto spec = readRow(i);
		populateStyleCombo(_rows[i].styleCombo, spec);
	}
	_updatingUi = prev;
}

void FakeBatchPanel::refreshTemplates(const QString &selectTemplateId) {
	_templates = LoadFakeTemplates();
	if (!_templateCombo) {
		return;
	}
	const bool prev = _updatingUi;
	_updatingUi = true;
	_templateCombo->clear();
	_templateCombo->addItem(QStringLiteral("Выбрать сохранённый шаблон…"), QString());
	int targetIndex = 0;
	for (const auto &tpl : _templates) {
		const int idx = _templateCombo->count();
		_templateCombo->addItem(
			QStringLiteral("%1 (%2 смс)").arg(tpl.name).arg(tpl.messages.size()),
			tpl.id);
		if (!selectTemplateId.isEmpty() && tpl.id == selectTemplateId) {
			targetIndex = idx;
		}
	}
	_templateCombo->setCurrentIndex(targetIndex);
	if (_deleteTemplateBtn) {
		_deleteTemplateBtn->setEnabled(targetIndex > 0);
	}
	_updatingUi = prev;
}

void FakeBatchPanel::populateSenderCombo(
		not_null<QComboBox*> combo,
		const FakeTemplateMessage &desired) const {
	combo->clear();
	int selectedIdx = 0;
	for (int i = 0; i < int(_peerChoices.size()); ++i) {
		const auto &choice = _peerChoices[i];
		combo->addItem(choice.icon, choice.label, QVariant::fromValue<qulonglong>(choice.peerId.value));
		if (choice.kind == desired.senderKind) {
			if (choice.kind != FakeSenderKind::ChatPeer
				|| choice.peerId.value == desired.senderPeerId) {
				selectedIdx = i;
			}
		}
	}

	// If a saved template came from PM ("Partner") and is loaded in a group chat,
	// default to the first non-self chat member if available.
	if (desired.senderKind == FakeSenderKind::Partner && !_isPrivateChat && !_isSelfChat) {
		for (int i = 0; i < int(_peerChoices.size()); ++i) {
			if (_peerChoices[i].kind == FakeSenderKind::ChatPeer
				|| _peerChoices[i].kind == FakeSenderKind::Partner) {
				selectedIdx = i;
				break;
			}
		}
	} else if (desired.senderKind == FakeSenderKind::ChatPeer && _isPrivateChat) {
		for (int i = 0; i < int(_peerChoices.size()); ++i) {
			if (_peerChoices[i].peerId.value == desired.senderPeerId
				&& _peerChoices[i].kind != FakeSenderKind::CustomName) {
				selectedIdx = i;
				break;
			}
		}
	}

	combo->setCurrentIndex(std::clamp(selectedIdx, 0, std::max(0, combo->count() - 1)));
}

void FakeBatchPanel::populateStyleCombo(
		not_null<QComboBox*> combo,
		const FakeTemplateMessage &desired) const {
	combo->clear();
	combo->addItem(QStringLiteral("Обычный стиль Telegram"), QString());
	int selectedIdx = 0;
	for (const auto &style : _styles) {
		const int idx = combo->count();
		combo->addItem(QStringLiteral("Квота: %1").arg(style.name), style.id);
		if (desired.useCustomBubble && desired.styleId == style.id) {
			selectedIdx = idx;
		}
	}
	combo->setCurrentIndex(selectedIdx);
}

FakeTemplateMessage FakeBatchPanel::defaultNewRowSpec() const {
	FakeTemplateMessage next;
	next.markRead = true;
	if (!_rows.empty()) {
		const auto prev = readRow(int(_rows.size()) - 1);
		if (_isPrivateChat) {
			next.senderKind = (prev.senderKind == FakeSenderKind::Partner)
				? FakeSenderKind::Me
				: FakeSenderKind::Partner;
		} else {
			next.senderKind = prev.senderKind;
			next.senderPeerId = prev.senderPeerId;
		}
		if (prev.offsetSeconds > 0) {
			next.offsetSeconds = prev.offsetSeconds + 5;
		}
	} else {
		next.senderKind = _isPrivateChat
			? FakeSenderKind::Partner
			: (_isSelfChat ? FakeSenderKind::Me : FakeSenderKind::ChatPeer);
		if (next.senderKind == FakeSenderKind::ChatPeer) {
			for (const auto &choice : _peerChoices) {
				if (choice.kind == FakeSenderKind::ChatPeer) {
					next.senderPeerId = choice.peerId.value;
					break;
				}
			}
			if (next.senderPeerId == 0 && !_peerChoices.empty()) {
				next.senderKind = _peerChoices.front().kind;
				next.senderPeerId = _peerChoices.front().peerId.value;
			}
		}
	}
	return next;
}

void FakeBatchPanel::addRow(const FakeTemplateMessage &initial, bool focusText) {
	if (!_rowsContainer || !_rowsLayout) {
		return;
	}

	auto *card = new QFrame(_rowsContainer);
	card->setObjectName(QStringLiteral("XenonStyleCard"));
	auto *cardLayout = new QVBoxLayout(card);
	cardLayout->setContentsMargins(10, 8, 10, 8);
	cardLayout->setSpacing(6);

	RowWidgets w;
	w.card = card;

	// Header row: #idx + sender combo + reorder/duplicate/remove buttons.
	auto *topRow = new QHBoxLayout();
	topRow->setContentsMargins(0, 0, 0, 0);
	topRow->setSpacing(6);

	w.indexLabel = new QLabel(QStringLiteral("#%1").arg(_rows.size() + 1), card);
	w.indexLabel->setObjectName(QStringLiteral("XenonBadge"));
	topRow->addWidget(w.indexLabel);

	w.senderCombo = new QComboBox(card);
	w.senderCombo->setObjectName(QStringLiteral("XenonCombo"));
	populateSenderCombo(w.senderCombo, initial);
	topRow->addWidget(w.senderCombo, 1);

	w.moveUpBtn = new QPushButton(QStringLiteral("↑"), card);
	w.moveUpBtn->setObjectName(QStringLiteral("XenonBtn"));
	w.moveUpBtn->setFixedSize(26, 26);
	w.moveUpBtn->setCursor(Qt::PointingHandCursor);
	topRow->addWidget(w.moveUpBtn);

	w.moveDownBtn = new QPushButton(QStringLiteral("↓"), card);
	w.moveDownBtn->setObjectName(QStringLiteral("XenonBtn"));
	w.moveDownBtn->setFixedSize(26, 26);
	w.moveDownBtn->setCursor(Qt::PointingHandCursor);
	topRow->addWidget(w.moveDownBtn);

	w.duplicateBtn = new QPushButton(QStringLiteral("Коп."), card);
	w.duplicateBtn->setObjectName(QStringLiteral("XenonBtn"));
	w.duplicateBtn->setFixedHeight(26);
	w.duplicateBtn->setCursor(Qt::PointingHandCursor);
	topRow->addWidget(w.duplicateBtn);

	w.removeBtn = new QPushButton(QStringLiteral("✕"), card);
	w.removeBtn->setObjectName(QStringLiteral("XenonIconDangerBtn"));
	w.removeBtn->setFixedSize(26, 26);
	w.removeBtn->setCursor(Qt::PointingHandCursor);
	topRow->addWidget(w.removeBtn);

	cardLayout->addLayout(topRow);

	// Custom author input (only shown for CustomName).
	w.customAuthorEdit = new QLineEdit(card);
	w.customAuthorEdit->setObjectName(QStringLiteral("XenonInput"));
	w.customAuthorEdit->setPlaceholderText(QStringLiteral("Имя или @username (найдёт профиль)…"));
	w.customAuthorEdit->setText(initial.customAuthorName);
	cardLayout->addWidget(w.customAuthorEdit);

	// Message body.
	w.textEdit = new QPlainTextEdit(card);
	w.textEdit->setObjectName(QStringLiteral("XenonTextEdit"));
	w.textEdit->setPlaceholderText(QStringLiteral("Текст сообщения…"));
	w.textEdit->setPlainText(initial.text);
	w.textEdit->setFixedHeight(58);
	cardLayout->addWidget(w.textEdit);

	// Bottom row: style + reply + offset + read/edited/show-name flags.
	auto *metaRow = new QHBoxLayout();
	metaRow->setContentsMargins(0, 0, 0, 0);
	metaRow->setSpacing(6);

	w.styleCombo = new QComboBox(card);
	w.styleCombo->setObjectName(QStringLiteral("XenonCombo"));
	populateStyleCombo(w.styleCombo, initial);
	metaRow->addWidget(w.styleCombo, 1);

	w.replyCombo = new QComboBox(card);
	w.replyCombo->setObjectName(QStringLiteral("XenonCombo"));
	w.replyCombo->setMinimumWidth(112);
	metaRow->addWidget(w.replyCombo);

	w.offsetSpin = new QSpinBox(card);
	w.offsetSpin->setObjectName(QStringLiteral("XenonSpin"));
	w.offsetSpin->setRange(-86400, 86400);
	w.offsetSpin->setSingleStep(5);
	w.offsetSpin->setSpecialValueText(QStringLiteral("Авто (+сек)"));
	w.offsetSpin->setSuffix(QStringLiteral(" с"));
	w.offsetSpin->setToolTip(QStringLiteral("Сдвиг времени от текущего момента"));
	w.offsetSpin->setValue(initial.offsetSeconds);
	metaRow->addWidget(w.offsetSpin);
	cardLayout->addLayout(metaRow);

	auto *flagsRow = new QHBoxLayout();
	flagsRow->setContentsMargins(0, 0, 0, 0);
	flagsRow->setSpacing(10);

	w.readCheck = new QCheckBox(QStringLiteral("✓✓"), card);
	w.readCheck->setObjectName(QStringLiteral("XenonCheck"));
	w.readCheck->setToolTip(QStringLiteral("Пометить прочитанным"));
	w.readCheck->setChecked(initial.markRead);
	flagsRow->addWidget(w.readCheck);

	w.editedCheck = new QCheckBox(QStringLiteral("изм."), card);
	w.editedCheck->setObjectName(QStringLiteral("XenonCheck"));
	w.editedCheck->setChecked(initial.edited);
	flagsRow->addWidget(w.editedCheck);

	w.deletedCheck = new QCheckBox(QStringLiteral("удал."), card);
	w.deletedCheck->setObjectName(QStringLiteral("XenonCheck"));
	w.deletedCheck->setToolTip(QStringLiteral("Удалённое фейковое смс (прозрачность 75% + корзина)"));
	w.deletedCheck->setChecked(initial.deleted);
	flagsRow->addWidget(w.deletedCheck);

	w.showNameInPmCheck = new QCheckBox(QStringLiteral("Имя в ЛС"), card);
	w.showNameInPmCheck->setObjectName(QStringLiteral("XenonCheck"));
	w.showNameInPmCheck->setChecked(initial.showSenderNameInPm);
	w.showNameInPmCheck->setVisible(_isPrivateChat);
	flagsRow->addWidget(w.showNameInPmCheck);
	flagsRow->addStretch(1);
	cardLayout->addLayout(flagsRow);

	const auto findCardIndex = [this, card]() -> int {
		for (int i = 0; i < int(_rows.size()); ++i) {
			if (_rows[i].card == card) {
				return i;
			}
		}
		return -1;
	};

	QObject::connect(
		w.senderCombo,
		QOverload<int>::of(&QComboBox::currentIndexChanged),
		card,
		[this, findCardIndex] {
			if (!_updatingUi) {
				if (const int idx = findCardIndex(); idx >= 0) {
					updateRowCustomAuthorVisibility(idx);
				}
			}
		});
	QObject::connect(w.textEdit, &QPlainTextEdit::textChanged, card, [=] {
		if (!_updatingUi) {
			notifyCountChanged();
		}
	});
	QObject::connect(w.moveUpBtn, &QPushButton::clicked, card, [this, findCardIndex] {
		if (const int idx = findCardIndex(); idx >= 0) {
			moveRow(idx, -1);
		}
	});
	QObject::connect(w.moveDownBtn, &QPushButton::clicked, card, [this, findCardIndex] {
		if (const int idx = findCardIndex(); idx >= 0) {
			moveRow(idx, 1);
		}
	});
	QObject::connect(w.duplicateBtn, &QPushButton::clicked, card, [this, findCardIndex] {
		if (const int idx = findCardIndex(); idx >= 0) {
			duplicateRow(idx);
		}
	});
	QObject::connect(w.removeBtn, &QPushButton::clicked, card, [this, findCardIndex] {
		if (const int idx = findCardIndex(); idx >= 0) {
			removeRow(idx);
		}
	});

	// Insert before trailing stretch item.
	const int insertPos = std::max(0, _rowsLayout->count() - 1);
	_rowsLayout->insertWidget(insertPos, card);
	_rows.push_back(w);

	const int newIndex = int(_rows.size()) - 1;
	updateRowCustomAuthorVisibility(newIndex);
	syncRowIndicesAndReplies();

	if (initial.replyToTemplateIndex >= 0
		&& initial.replyToTemplateIndex < newIndex
		&& _rows[newIndex].replyCombo) {
		const int found = _rows[newIndex].replyCombo->findData(initial.replyToTemplateIndex);
		if (found >= 0) {
			_rows[newIndex].replyCombo->setCurrentIndex(found);
		}
	}

	if (focusText && w.textEdit) {
		w.textEdit->setFocus();
	}
	notifyCountChanged();
}

void FakeBatchPanel::removeRow(int index) {
	if (index < 0 || index >= int(_rows.size()) || _rows.size() <= 1) {
		return;
	}
	auto card = _rows[index].card;
	_rows.erase(_rows.begin() + index);
	if (card) {
		_rowsLayout->removeWidget(card);
		card->deleteLater();
	}
	syncRowIndicesAndReplies();
	notifyCountChanged();
}

void FakeBatchPanel::moveRow(int index, int delta) {
	const int target = index + delta;
	if (index < 0
		|| index >= int(_rows.size())
		|| target < 0
		|| target >= int(_rows.size())
		|| index == target) {
		return;
	}
	std::swap(_rows[index], _rows[target]);

	// Re-order cards in the QVBoxLayout cleanly before the stretch item.
	for (const auto &row : _rows) {
		_rowsLayout->removeWidget(row.card);
	}
	const int insertBase = std::max(0, _rowsLayout->count() - 1);
	for (int i = 0; i < int(_rows.size()); ++i) {
		_rowsLayout->insertWidget(insertBase + i, _rows[i].card);
	}
	syncRowIndicesAndReplies();
}

void FakeBatchPanel::duplicateRow(int index) {
	if (index < 0 || index >= int(_rows.size())) {
		return;
	}
	auto copy = readRow(index);
	if (copy.offsetSeconds != 0) {
		copy.offsetSeconds += 5;
	}
	addRow(copy, true);
}

void FakeBatchPanel::syncRowIndicesAndReplies() {
	const bool prev = _updatingUi;
	_updatingUi = true;
	const int total = int(_rows.size());
	for (int i = 0; i < total; ++i) {
		auto &w = _rows[i];
		if (w.indexLabel) {
			w.indexLabel->setText(QStringLiteral("#%1").arg(i + 1));
		}
		if (w.moveUpBtn) {
			w.moveUpBtn->setEnabled(i > 0);
		}
		if (w.moveDownBtn) {
			w.moveDownBtn->setEnabled(i + 1 < total);
		}
		if (w.removeBtn) {
			w.removeBtn->setEnabled(total > 1);
		}
		if (w.replyCombo) {
			const int prevReply = w.replyCombo->currentData().toInt();
			w.replyCombo->clear();
			w.replyCombo->addItem(QStringLiteral("Без ответа"), -1);
			for (int prevIdx = 0; prevIdx < i; ++prevIdx) {
				w.replyCombo->addItem(
					QStringLiteral("Ответ на #%1").arg(prevIdx + 1),
					prevIdx);
			}
			const int found = (prevReply >= 0 && prevReply < i)
				? w.replyCombo->findData(prevReply)
				: 0;
			w.replyCombo->setCurrentIndex(std::max(0, found));
		}
	}
	if (_countHeaderLabel) {
		_countHeaderLabel->setText(QStringLiteral("СООБЩЕНИЯ (%1)").arg(total));
	}
	_updatingUi = prev;
}

void FakeBatchPanel::updateRowCustomAuthorVisibility(int index) {
	if (index < 0 || index >= int(_rows.size())) {
		return;
	}
	const auto &w = _rows[index];
	const int choiceIdx = w.senderCombo ? w.senderCombo->currentIndex() : -1;
	const bool isCustom = (choiceIdx >= 0 && choiceIdx < int(_peerChoices.size()))
		&& (_peerChoices[choiceIdx].kind == FakeSenderKind::CustomName);
	if (w.customAuthorEdit) {
		w.customAuthorEdit->setVisible(isCustom);
	}
}

FakeTemplateMessage FakeBatchPanel::readRow(int index) const {
	FakeTemplateMessage out;
	if (index < 0 || index >= int(_rows.size())) {
		return out;
	}
	const auto &w = _rows[index];
	const int choiceIdx = w.senderCombo ? w.senderCombo->currentIndex() : -1;
	if (choiceIdx >= 0 && choiceIdx < int(_peerChoices.size())) {
		out.senderKind = _peerChoices[choiceIdx].kind;
		out.senderPeerId = _peerChoices[choiceIdx].peerId.value;
	}
	out.customAuthorName = w.customAuthorEdit
		? w.customAuthorEdit->text().trimmed()
		: QString();
	out.text = w.textEdit ? w.textEdit->toPlainText().trimmed() : QString();
	if (w.styleCombo) {
		out.styleId = w.styleCombo->currentData().toString();
		out.useCustomBubble = !out.styleId.isEmpty();
	}
	out.replyToTemplateIndex = w.replyCombo
		? w.replyCombo->currentData().toInt()
		: -1;
	out.offsetSeconds = w.offsetSpin ? w.offsetSpin->value() : 0;
	out.markRead = w.readCheck ? w.readCheck->isChecked() : true;
	out.edited = w.editedCheck ? w.editedCheck->isChecked() : false;
	out.deleted = w.deletedCheck ? w.deletedCheck->isChecked() : false;
	out.showSenderNameInPm = w.showNameInPmCheck
		? w.showNameInPmCheck->isChecked()
		: false;
	return out;
}

std::vector<FakeTemplateMessage> FakeBatchPanel::collectMessages() const {
	std::vector<FakeTemplateMessage> out;
	out.reserve(_rows.size());
	std::vector<int> indexMap(_rows.size(), -1);
	for (int i = 0; i < int(_rows.size()); ++i) {
		auto msg = readRow(i);
		if (msg.text.isEmpty()) {
			continue;
		}
		if (msg.replyToTemplateIndex >= 0
			&& msg.replyToTemplateIndex < i) {
			msg.replyToTemplateIndex = indexMap[msg.replyToTemplateIndex];
		} else {
			msg.replyToTemplateIndex = -1;
		}
		indexMap[i] = int(out.size());
		out.push_back(std::move(msg));
	}
	return out;
}

int FakeBatchPanel::messageCount() const {
	return int(_rows.size());
}

int FakeBatchPanel::sendableMessageCount() const {
	int count = 0;
	for (int i = 0; i < int(_rows.size()); ++i) {
		if (_rows[i].textEdit && !_rows[i].textEdit->toPlainText().trimmed().isEmpty()) {
			++count;
		}
	}
	return count;
}

void FakeBatchPanel::loadMessages(const std::vector<FakeTemplateMessage> &messages) {
	const bool prev = _updatingUi;
	_updatingUi = true;
	for (const auto &w : _rows) {
		if (w.card) {
			_rowsLayout->removeWidget(w.card);
			w.card->deleteLater();
		}
	}
	_rows.clear();
	_updatingUi = prev;

	if (messages.empty()) {
		addRow(defaultNewRowSpec(), false);
		return;
	}
	for (const auto &msg : messages) {
		addRow(msg, false);
	}
}

void FakeBatchPanel::loadTemplateByIndex(int comboIndex) {
	if (!_templateCombo) {
		return;
	}
	if (_deleteTemplateBtn) {
		_deleteTemplateBtn->setEnabled(comboIndex > 0);
	}
	const auto tplId = _templateCombo->itemData(comboIndex).toString();
	if (tplId.isEmpty()) {
		return;
	}
	for (const auto &tpl : _templates) {
		if (tpl.id == tplId) {
			loadMessages(tpl.messages);
			notifyStatus(QStringLiteral("Шаблон «%1» загружен (%2 смс)")
				.arg(tpl.name)
				.arg(tpl.messages.size()));
			return;
		}
	}
}

void FakeBatchPanel::openSaveTemplatePrompt() {
	if (!_savePromptBar) {
		return;
	}
	_savePromptBar->setVisible(true);
	if (_templateNameEdit) {
		if (_templateCombo && _templateCombo->currentIndex() > 0) {
			const auto id = _templateCombo->currentData().toString();
			for (const auto &tpl : _templates) {
				if (tpl.id == id) {
					_templateNameEdit->setText(tpl.name);
					break;
				}
			}
		}
		_templateNameEdit->setFocus();
		_templateNameEdit->selectAll();
	}
}

void FakeBatchPanel::closeSaveTemplatePrompt() {
	if (_savePromptBar) {
		_savePromptBar->setVisible(false);
	}
}

void FakeBatchPanel::confirmSaveTemplate() {
	std::vector<FakeTemplateMessage> toSave;
	for (int i = 0; i < int(_rows.size()); ++i) {
		toSave.push_back(readRow(i));
	}
	const bool hasAnyText = std::any_of(
		toSave.begin(),
		toSave.end(),
		[](const FakeTemplateMessage &m) { return !m.text.isEmpty(); });
	if (!hasAnyText) {
		notifyStatus(QStringLiteral("Напиши текст хотя бы в одном сообщении"));
		return;
	}
	const QString name = _templateNameEdit
		? _templateNameEdit->text().trimmed()
		: QString();
	if (name.isEmpty()) {
		notifyStatus(QStringLiteral("Введи название шаблона"));
		if (_templateNameEdit) {
			_templateNameEdit->setFocus();
		}
		return;
	}

	const auto saved = SaveFakeTemplate(name, std::move(toSave));
	if (saved.id.isEmpty()) {
		notifyStatus(QStringLiteral("Не удалось сохранить шаблон"));
		return;
	}
	closeSaveTemplatePrompt();
	refreshTemplates(saved.id);
	notifyStatus(QStringLiteral("Шаблон «%1» сохранён").arg(saved.name));
}

void FakeBatchPanel::deleteSelectedTemplate() {
	if (!_templateCombo || _templateCombo->currentIndex() <= 0) {
		return;
	}
	const auto tplId = _templateCombo->currentData().toString();
	if (tplId.isEmpty()) {
		return;
	}
	if (DeleteFakeTemplate(tplId)) {
		refreshTemplates();
		notifyStatus(QStringLiteral("Шаблон удалён"));
	}
}

void FakeBatchPanel::setCountChangedCallback(std::function<void()> callback) {
	_onCountChanged = std::move(callback);
}

void FakeBatchPanel::setStatusCallback(std::function<void(const QString &)> callback) {
	_onStatus = std::move(callback);
}

void FakeBatchPanel::notifyCountChanged() {
	if (_onCountChanged) {
		_onCountChanged();
	}
}

void FakeBatchPanel::notifyStatus(const QString &text) {
	if (_onStatus) {
		_onStatus(text);
	}
}

} // namespace Xenongram
