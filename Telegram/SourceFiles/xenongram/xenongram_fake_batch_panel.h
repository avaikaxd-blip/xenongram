/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include "base/basic_types.h"
#include "data/data_msg_id.h"
#include "xenongram/xenongram_types.h"

#include <QtGui/QIcon>
#include <QtWidgets/QWidget>

#include <functional>
#include <vector>

class History;
class PeerData;
class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QVBoxLayout;

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace Xenongram {

class FakeBatchPanel final : public QWidget {
public:
	FakeBatchPanel(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer);

	void refreshPeers();
	void refreshStyles();
	void refreshTemplates(const QString &selectTemplateId = QString());

	[[nodiscard]] std::vector<FakeTemplateMessage> collectMessages() const;
	[[nodiscard]] int messageCount() const;
	[[nodiscard]] int sendableMessageCount() const;

	void setCountChangedCallback(std::function<void()> callback);
	void setStatusCallback(std::function<void(const QString &)> callback);

private:
	struct PeerChoice {
		FakeSenderKind kind = FakeSenderKind::Partner;
		PeerId peerId = 0;
		QString label;
		QIcon icon;
	};

	struct RowWidgets {
		QFrame *card = nullptr;
		QLabel *indexLabel = nullptr;
		QComboBox *senderCombo = nullptr;
		QLineEdit *customAuthorEdit = nullptr;
		QPushButton *moveUpBtn = nullptr;
		QPushButton *moveDownBtn = nullptr;
		QPushButton *duplicateBtn = nullptr;
		QPushButton *removeBtn = nullptr;
		QPlainTextEdit *textEdit = nullptr;
		QComboBox *styleCombo = nullptr;
		QComboBox *replyCombo = nullptr;
		QSpinBox *offsetSpin = nullptr;
		QCheckBox *readCheck = nullptr;
		QCheckBox *editedCheck = nullptr;
		QCheckBox *deletedCheck = nullptr;
		QCheckBox *showNameInPmCheck = nullptr;
	};

	void setupUi();
	void buildTemplateCard(not_null<QVBoxLayout*> rootLayout);
	void buildMessagesArea(not_null<QVBoxLayout*> rootLayout);

	void addRow(const FakeTemplateMessage &initial = FakeTemplateMessage(), bool focusText = false);
	void removeRow(int index);
	void moveRow(int index, int delta);
	void duplicateRow(int index);
	void loadTemplateByIndex(int comboIndex);
	void loadMessages(const std::vector<FakeTemplateMessage> &messages);

	void openSaveTemplatePrompt();
	void closeSaveTemplatePrompt();
	void confirmSaveTemplate();
	void deleteSelectedTemplate();

	void syncRowIndicesAndReplies();
	void populateSenderCombo(not_null<QComboBox*> combo, const FakeTemplateMessage &desired) const;
	void populateStyleCombo(not_null<QComboBox*> combo, const FakeTemplateMessage &desired) const;
	void updateRowCustomAuthorVisibility(int index);
	[[nodiscard]] FakeTemplateMessage readRow(int index) const;
	[[nodiscard]] FakeTemplateMessage defaultNewRowSpec() const;

	void gatherPeerChoices();
	[[nodiscard]] QIcon peerIcon(not_null<PeerData*> peer);
	void notifyCountChanged();
	void notifyStatus(const QString &text);

	const not_null<Window::SessionController*> _controller;
	const base::weak_ptr<Main::Session> _sessionWeak;
	const not_null<PeerData*> _peer;
	History *_history = nullptr;
	bool _isPrivateChat = false;
	bool _isSelfChat = false;
	bool _requestedLastParticipants = false;
	bool _requestedAdmins = false;
	bool _updatingUi = false;

	std::vector<PeerChoice> _peerChoices;
	std::vector<QuoteStyle> _styles;
	std::vector<FakeTemplate> _templates;
	std::vector<RowWidgets> _rows;

	QComboBox *_templateCombo = nullptr;
	QPushButton *_openSaveBtn = nullptr;
	QPushButton *_deleteTemplateBtn = nullptr;
	QWidget *_savePromptBar = nullptr;
	QLineEdit *_templateNameEdit = nullptr;
	QPushButton *_confirmSaveBtn = nullptr;
	QPushButton *_cancelSaveBtn = nullptr;

	QLabel *_countHeaderLabel = nullptr;
	QPushButton *_addRowBtn = nullptr;
	QScrollArea *_rowsScroll = nullptr;
	QWidget *_rowsContainer = nullptr;
	QVBoxLayout *_rowsLayout = nullptr;

	std::function<void()> _onCountChanged;
	std::function<void(const QString &)> _onStatus;
};

} // namespace Xenongram
