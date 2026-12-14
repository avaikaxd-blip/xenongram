/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_settings_box.h"

#include "api/api_updates.h"
#include "apiwrap.h"
#include "base/weak_ptr.h"
#include "core/file_utilities.h"
#include "crl/crl_async.h"
#include "crl/crl_on_main.h"
#include "data/data_histories.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_key.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include "mainwindow.h"
#include "mtproto/mtp_instance.h"
#include "mtproto/mtproto_dc_options.h"
#include "ui/layers/box_content.h"
#include "window/window_session_controller.h"
#include "xenongram/rust_core/xenongram_rust.h"
#include "xenongram/xenongram_box_chrome.h"
#include "xenongram/xenongram_color_picker.h"
#include "xenongram/xenongram_deleted_store.h"
#include "xenongram/xenongram_emoji_studio.h"
#include "xenongram/xenongram_paint_box.h"
#include "xenongram/xenongram_profile_box.h"
#include "xenongram/xenongram_quote_box.h"
#include "xenongram/xenongram_settings.h"
#include "xenongram/xenongram_theme.h"

#include <QtCore/QByteArray>
#include <QtCore/QDir>
#include <QtCore/QPointer>
#include <QtCore/QSignalBlocker>
#include <QtCore/QString>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSlider>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <array>
#include <climits>
#include <functional>
#include <string>
#include <vector>

namespace Xenongram {
namespace {

struct DcMeta {
	int id = 0;
	const char *city = "";
	const char *region = "";
	const char *fallbackIp = "";
};

constexpr std::array<DcMeta, 5> kTelegramDcs = {{
	{ 1, "DC 1 · Майами", "США", "149.154.175.50" },
	{ 2, "DC 2 · Амстердам", "Нидерланды", "149.154.167.51" },
	{ 3, "DC 3 · Майами", "США", "149.154.175.100" },
	{ 4, "DC 4 · Амстердам", "Нидерланды", "149.154.167.91" },
	{ 5, "DC 5 · Сингапур", "Сингапур", "149.154.171.5" },
}};

void ForceImmediateOfflineIfNeeded(Window::SessionController *controller) {
	if (!controller || !Settings::GhostAlwaysOffline()) {
		return;
	}
	controller->session().api().request(
		MTPaccount_UpdateStatus(MTP_boolTrue())
	).send();
	controller->session().updates().updateOnline();
}

void RefreshAllOpenHistoryLayouts(Window::SessionController *controller) {
	if (!controller) {
		return;
	}
	auto &data = controller->session().data();
	const auto current = controller->activeChatCurrent();
	if (const auto history = current.history()) {
		for (const auto &block : history->blocks) {
			for (const auto &view : block->messages) {
				if (view) {
					view->itemDataChanged();
					data.requestViewResize(view.get());
				}
			}
		}
		history->setHasPendingResizedItems();
	}
	if (const auto w = controller->widget().get()) {
		w->update();
	}
}

[[nodiscard]] QLabel *MakeSectionHeading(const QString &text, QWidget *parent) {
	auto *lbl = new QLabel(text, parent);
	lbl->setObjectName(QStringLiteral("XenonSectionTitle"));
	lbl->setWordWrap(true);
	return lbl;
}

[[nodiscard]] QLabel *MakeMutedHint(const QString &text, QWidget *parent) {
	auto *lbl = new QLabel(text, parent);
	lbl->setObjectName(QStringLiteral("XenonMuted"));
	lbl->setWordWrap(true);
	return lbl;
}

// =========================================================================
// Telegram DC1..DC5 Real Rust TCP RTT Ping Modal
// =========================================================================
class DcPingBox final : public Ui::BoxContent {
public:
	explicit DcPingBox(QWidget *, not_null<Window::SessionController*> controller)
	: _controller(controller) {
	}

protected:
	void prepare() override {
		setStyle(_styles.box);
		setTitle(rpl::single(QStringLiteral("Пинг серверов Telegram")));

		auto *root = new QWidget(this);
		root->setObjectName(QStringLiteral("XenonStudioRoot"));
		root->setStyleSheet(StudioModalStyleSheet());
		ApplyObsidianDarkPalette(root);

		auto *outer = new QVBoxLayout(root);
		outer->setContentsMargins(14, 10, 14, 10);
		outer->setSpacing(10);

		const int activeDc = int(_controller->session().mainDcId());
		_summaryLabel = new QLabel(
			QStringLiteral("Активный сервер: DC %1").arg(activeDc),
			root);
		_summaryLabel->setObjectName(QStringLiteral("XenonMuted"));
		_summaryLabel->setWordWrap(true);
		outer->addWidget(_summaryLabel);

		QWidget *scrollInner = nullptr;
		auto *scroll = CreateDarkScrollArea(root, &scrollInner);
		auto *listLayout = new QVBoxLayout(scrollInner);
		listLayout->setContentsMargins(2, 2, 4, 2);
		listLayout->setSpacing(8);

		for (int i = 0; i < 5; ++i) {
			const auto &meta = kTelegramDcs[i];
			const bool isCurrent = (meta.id == activeDc);

			auto *card = new QFrame(scrollInner);
			card->setObjectName(QStringLiteral("XenonCard"));
			auto *cardLayout = new QVBoxLayout(card);
			cardLayout->setContentsMargins(12, 10, 12, 10);
			cardLayout->setSpacing(6);

			auto *topRow = new QHBoxLayout();
			topRow->setSpacing(8);

			const auto titleStr = isCurrent
				? QStringLiteral("%1 · активный").arg(QString::fromUtf8(meta.city))
				: QString::fromUtf8(meta.city);
			auto *nameLbl = new QLabel(titleStr, card);
			nameLbl->setStyleSheet(isCurrent
				? QStringLiteral("font-weight: 700; font-size: 13px; color: %1;")
					.arg(Theme::CurrentAccentPalette().bright.name(QColor::HexRgb))
				: QStringLiteral("font-weight: 700; font-size: 13px;"));
			topRow->addWidget(nameLbl, 1);

			auto *pingLbl = new QLabel(QStringLiteral("..."), card);
			pingLbl->setStyleSheet(QStringLiteral(
				"font-family: monospace; font-weight: 700; font-size: 13px;"));
			topRow->addWidget(pingLbl, 0);
			cardLayout->addLayout(topRow);

			auto *subLbl = MakeMutedHint(QString::fromUtf8(meta.region), card);
			cardLayout->addWidget(subLbl);

			auto *bar = new QProgressBar(card);
			bar->setRange(0, 100);
			bar->setValue(0);
			bar->setTextVisible(false);
			bar->setFixedHeight(6);
			bar->setStyleSheet(QStringLiteral(
				"QProgressBar { background: rgba(255,255,255,0.08); border: none; border-radius: 3px; }"
				"QProgressBar::chunk { background: %1; border-radius: 3px; }")
				.arg(Theme::CurrentAccentPalette().primary.name(QColor::HexRgb)));
			cardLayout->addWidget(bar);

			_rows[i] = RowUi{ pingLbl, subLbl, bar };
			listLayout->addWidget(card);
		}
		listLayout->addStretch(1);
		outer->addWidget(scroll, 1);

		auto *wrap = new QVBoxLayout(this);
		wrap->setContentsMargins(0, 0, 0, 0);
		wrap->addWidget(root);

		addLeftButton(
			rpl::single(QStringLiteral("Обновить")),
			[=] { runPingTest(); },
			_styles.cancelButton);
		addButton(
			rpl::single(QStringLiteral("Закрыть")),
			[=] { closeBox(); },
			_styles.primaryButton);

		setDimensions(540, 500, true);
		runPingTest();
	}

private:
	struct RowUi {
		QLabel *pingLabel = nullptr;
		QLabel *subLabel = nullptr;
		QProgressBar *bar = nullptr;
	};

	void runPingTest() {
		if (_probing) {
			return;
		}
		_probing = true;
		const int activeDc = int(_controller->session().mainDcId());
		_summaryLabel->setText(QStringLiteral("Активный сервер: DC %1 · Замер...").arg(activeDc));

		std::array<std::string, 5> ips;
		std::array<uint16_t, 5> ports{};
		const auto &dcOptions = _controller->session().mtp().dcOptions();
		for (int i = 0; i < 5; ++i) {
			const auto &meta = kTelegramDcs[i];
			ips[i] = meta.fallbackIp;
			ports[i] = 443;
			const auto variants = dcOptions.lookup(
				meta.id,
				MTP::DcType::Regular,
				false);
			const auto &v4tcp = variants.data[MTP::DcOptions::Variants::IPv4][MTP::DcOptions::Variants::Tcp];
			if (!v4tcp.empty() && !v4tcp.front().ip.empty()) {
				ips[i] = v4tcp.front().ip;
				ports[i] = uint16_t(v4tcp.front().port > 0 ? v4tcp.front().port : 443);
			}
			if (_rows[i].pingLabel) {
				_rows[i].pingLabel->setText(QStringLiteral("..."));
			}
			if (_rows[i].subLabel) {
				_rows[i].subLabel->setText(QStringLiteral("%1 · %2:%3")
					.arg(QString::fromUtf8(meta.region))
					.arg(QString::fromStdString(ips[i]))
					.arg(ports[i]));
			}
			if (_rows[i].bar) {
				_rows[i].bar->setValue(12);
			}
		}

		QPointer<DcPingBox> guard(this);
		crl::async([guard, ips, ports, activeDc] {
			std::array<const char*, 5> ipPtrs{};
			for (int i = 0; i < 5; ++i) {
				ipPtrs[i] = ips[i].c_str();
			}
			std::array<XgDcPingResult, 5> results{};
			xg_ping_telegram_dcs(
				ipPtrs.data(),
				ports.data(),
				5,
				3,
				1800,
				results.data());

			crl::on_main([guard, ips, ports, results, activeDc] {
				if (!guard) {
					return;
				}
				guard->applyResults(ips, ports, results, activeDc);
			});
		});
	}

	void applyResults(
			const std::array<std::string, 5> &ips,
			const std::array<uint16_t, 5> &ports,
			const std::array<XgDcPingResult, 5> &results,
			int activeDc) {
		_probing = false;
		int bestDc = 0;
		int bestAvgUs = INT_MAX;

		for (int i = 0; i < 5; ++i) {
			const auto &r = results[i];
			const auto &meta = kTelegramDcs[i];
			auto &ui = _rows[i];
			if (r.ok_count > 0 && r.avg_us > 0) {
				const double avgMs = double(r.avg_us) / 1000.0;
				const double minMs = double(r.min_us) / 1000.0;
				const double maxMs = double(r.max_us) / 1000.0;
				const double jitMs = double(r.jitter_us) / 1000.0;
				if (r.avg_us < bestAvgUs) {
					bestAvgUs = r.avg_us;
					bestDc = meta.id;
				}

				const QString colorHex = (avgMs < 55.0)
					? QStringLiteral("#34D399")
					: (avgMs < 130.0)
					? QStringLiteral("#FBBF24")
					: QStringLiteral("#FB7185");
				ui.pingLabel->setText(QStringLiteral("%1 мс").arg(avgMs, 0, 'f', 1));
				ui.pingLabel->setStyleSheet(QStringLiteral(
					"font-family: monospace; font-weight: 800; font-size: 13.5px; color: %1;")
					.arg(colorHex));
				ui.subLabel->setText(QStringLiteral(
					"%1 · %2:%3 · %4–%5 мс · ±%6 мс")
					.arg(QString::fromUtf8(meta.region))
					.arg(QString::fromStdString(ips[i]))
					.arg(ports[i])
					.arg(minMs, 0, 'f', 1)
					.arg(maxMs, 0, 'f', 1)
					.arg(jitMs, 0, 'f', 1));

				const int qualityPct = std::clamp(int(100.0 - (avgMs / 2.6)), 8, 100);
				ui.bar->setValue(qualityPct);
				ui.bar->setStyleSheet(QStringLiteral(
					"QProgressBar { background: rgba(255,255,255,0.08); border: none; border-radius: 3px; }"
					"QProgressBar::chunk { background: %1; border-radius: 3px; }")
					.arg(colorHex));
			} else {
				ui.pingLabel->setText(QStringLiteral("Недоступен"));
				ui.pingLabel->setStyleSheet(QStringLiteral(
					"font-family: monospace; font-weight: 700; font-size: 13px; color: #FB7185;"));
				ui.subLabel->setText(QStringLiteral("%1 · %2:%3 · таймаут")
					.arg(QString::fromUtf8(meta.region))
					.arg(QString::fromStdString(ips[i]))
					.arg(ports[i]));
				ui.bar->setValue(0);
			}
		}

		if (bestDc > 0) {
			_summaryLabel->setText(QStringLiteral(
				"Ваш сервер: DC %1 · Быстрее всего: DC %2 (%3 мс)")
				.arg(activeDc)
				.arg(bestDc)
				.arg(double(bestAvgUs) / 1000.0, 0, 'f', 1));
		} else {
			_summaryLabel->setText(QStringLiteral("Нет прямого подключения к DC1–DC5."));
		}
	}

	const not_null<Window::SessionController*> _controller;
	XenonModalStyles _styles;
	QLabel *_summaryLabel = nullptr;
	std::array<RowUi, 5> _rows{};
	bool _probing = false;
};

// =========================================================================
// Unified "Настройки Xenongram" Hub Modal
// =========================================================================
class XenongramSettingsBox final : public Ui::BoxContent {
public:
	XenongramSettingsBox(
		QWidget *,
		not_null<Window::SessionController*> controller,
		int initialTab)
	: _controller(controller)
	, _initialTab(std::clamp(initialTab, 0, 3)) {
	}

protected:
	void prepare() override {
		setStyle(_styles.box);
		setTitle(rpl::single(QStringLiteral("Настройки Xenongram")));

		_root = new QWidget(this);
		_root->setObjectName(QStringLiteral("XenonStudioRoot"));
		_root->setStyleSheet(StudioModalStyleSheet());
		ApplyObsidianDarkPalette(_root);

		auto *outer = new QVBoxLayout(_root);
		outer->setContentsMargins(14, 8, 14, 8);
		outer->setSpacing(10);

		auto *tabs = new QTabWidget(_root);
		tabs->setObjectName(QStringLiteral("XenonTabs"));
		tabs->addTab(buildGhostPrivacyTab(tabs), QStringLiteral("Призрак"));
		tabs->addTab(buildToolsTab(tabs), QStringLiteral("Инструменты"));
		tabs->addTab(buildDesignTimeTab(tabs), QStringLiteral("Дизайн"));
		tabs->addTab(buildNetworkTab(tabs), QStringLiteral("Сеть"));
		tabs->setCurrentIndex(_initialTab);
		outer->addWidget(tabs, 1);

		auto *wrap = new QVBoxLayout(this);
		wrap->setContentsMargins(0, 0, 0, 0);
		wrap->addWidget(_root);

		addButton(
			rpl::single(QStringLiteral("Готово")),
			[=] { closeBox(); },
			_styles.primaryButton);

		int winW = 1080;
		int winH = 760;
		if (const auto w = _controller->widget().get()) {
			const auto sz = w->size();
			if (sz.width() > 360 && sz.height() > 300) {
				winW = sz.width();
				winH = sz.height();
			}
		}
		const int targetW = std::clamp(winW - 44, 560, 720);
		const int targetH = std::clamp(winH - 96, 500, 660);
		setDimensions(targetW, targetH, true);
	}

private:
	QWidget *buildGhostPrivacyTab(QWidget *parent) {
		QWidget *inner = nullptr;
		auto *scroll = CreateDarkScrollArea(parent, &inner);
		auto *layout = new QVBoxLayout(inner);
		layout->setContentsMargins(10, 10, 10, 10);
		layout->setSpacing(10);

		const auto weakCtrl = base::make_weak(_controller);

		auto *ghostCard = new QFrame(inner);
		ghostCard->setObjectName(QStringLiteral("XenonCard"));
		auto *gl = new QVBoxLayout(ghostCard);
		gl->setContentsMargins(12, 12, 12, 12);
		gl->setSpacing(8);

		gl->addWidget(MakeSectionHeading(QStringLiteral("GHOST MODE"), ghostCard));

		auto *masterWrap = new XenonWrapCheck(QStringLiteral("Включить Ghost Mode"), ghostCard);
		masterWrap->setChecked(Settings::GhostAllEnabled());
		gl->addWidget(masterWrap);

		auto *dontReadWrap = new XenonWrapCheck(
			QStringLiteral("Не отправлять «Прочитано»"),
			ghostCard);
		dontReadWrap->setChecked(Settings::GhostDontReadMessages());
		gl->addWidget(dontReadWrap);

		auto *alwaysOfflineWrap = new XenonWrapCheck(
			QStringLiteral("Всегда оффлайн"),
			ghostCard);
		alwaysOfflineWrap->setChecked(Settings::GhostAlwaysOffline());
		gl->addWidget(alwaysOfflineWrap);

		auto *hideTypingWrap = new XenonWrapCheck(
			QStringLiteral("Скрывать статус набора и записи"),
			ghostCard);
		hideTypingWrap->setChecked(Settings::GhostHideTyping());
		gl->addWidget(hideTypingWrap);

		auto syncMaster = [masterWrap, dontReadWrap, alwaysOfflineWrap, hideTypingWrap] {
			QSignalBlocker blk(masterWrap->check());
			masterWrap->setChecked(
				dontReadWrap->isChecked()
				&& alwaysOfflineWrap->isChecked()
				&& hideTypingWrap->isChecked());
		};

		QObject::connect(masterWrap->check(), &QCheckBox::toggled, this, [=](bool on) {
			{
				QSignalBlocker b1(dontReadWrap->check());
				QSignalBlocker b2(alwaysOfflineWrap->check());
				QSignalBlocker b3(hideTypingWrap->check());
				dontReadWrap->setChecked(on);
				alwaysOfflineWrap->setChecked(on);
				hideTypingWrap->setChecked(on);
			}
			Settings::SetGhostAllEnabled(on);
			if (const auto ctrl = weakCtrl.get()) {
				ForceImmediateOfflineIfNeeded(ctrl);
				ctrl->showToast(on
					? QStringLiteral("Ghost Mode включён")
					: QStringLiteral("Ghost Mode отключён"));
			}
		});
		QObject::connect(dontReadWrap->check(), &QCheckBox::toggled, this, [=](bool on) {
			Settings::SetGhostDontReadMessages(on);
			syncMaster();
		});
		QObject::connect(alwaysOfflineWrap->check(), &QCheckBox::toggled, this, [=](bool on) {
			Settings::SetGhostAlwaysOffline(on);
			if (const auto ctrl = weakCtrl.get()) {
				ForceImmediateOfflineIfNeeded(ctrl);
			}
			syncMaster();
		});
		QObject::connect(hideTypingWrap->check(), &QCheckBox::toggled, this, [=](bool on) {
			Settings::SetGhostHideTyping(on);
			syncMaster();
		});

		layout->addWidget(ghostCard);

		auto *privCard = new QFrame(inner);
		privCard->setObjectName(QStringLiteral("XenonCard"));
		auto *pl = new QVBoxLayout(privCard);
		pl->setContentsMargins(12, 12, 12, 12);
		pl->setSpacing(8);

		pl->addWidget(MakeSectionHeading(QStringLiteral("МЕДИА И КОПИРОВАНИЕ"), privCard));

		auto *ttlWrap = new XenonWrapCheck(
			QStringLiteral("Сохранять сгорающие медиа"),
			privCard);
		ttlWrap->setChecked(Settings::SaveSelfDestructMedia());
		pl->addWidget(ttlWrap);

		auto *ttlRow = new QHBoxLayout();
		ttlRow->setSpacing(8);
		auto *ttlCountLbl = MakeMutedHint(
			QStringLiteral("Сохранённых файлов: %1").arg(Settings::CountSavedTtlFiles()),
			privCard);
		auto *openTtlBtn = new QPushButton(QStringLiteral("Папка"), privCard);
		openTtlBtn->setObjectName(QStringLiteral("XenonBtn"));
		openTtlBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(openTtlBtn, &QPushButton::clicked, this, [] {
			QDesktopServices::openUrl(QUrl::fromLocalFile(Settings::SavedTtlMediaDir()));
		});
		ttlRow->addWidget(ttlCountLbl, 1);
		ttlRow->addWidget(openTtlBtn);
		pl->addLayout(ttlRow);

		auto *nfWrap = new XenonWrapCheck(
			QStringLiteral("Обход запрета копирования"),
			privCard);
		nfWrap->setChecked(Settings::BypassNoForwards());
		pl->addWidget(nfWrap);

		QObject::connect(ttlWrap->check(), &QCheckBox::toggled, this, [](bool on) {
			Settings::SetSaveSelfDestructMedia(on);
		});
		QObject::connect(nfWrap->check(), &QCheckBox::toggled, this, [](bool on) {
			Settings::SetBypassNoForwards(on);
		});

		layout->addWidget(privCard);
		layout->addStretch(1);
		return scroll;
	}

	QWidget *buildToolsTab(QWidget *parent) {
		QWidget *inner = nullptr;
		auto *scroll = CreateDarkScrollArea(parent, &inner);
		auto *layout = new QVBoxLayout(inner);
		layout->setContentsMargins(10, 10, 10, 10);
		layout->setSpacing(8);

		const auto weakCtrl = base::make_weak(_controller);

		auto addToolRow = [&](
				const QString &title,
				const QString &btnText,
				bool accentBtn,
				std::function<void()> onClick) {
			auto *card = new QFrame(inner);
			card->setObjectName(QStringLiteral("XenonCard"));
			auto *row = new QHBoxLayout(card);
			row->setContentsMargins(12, 10, 12, 10);
			row->setSpacing(12);

			auto *t = new QLabel(title, card);
			t->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 13px;"));
			row->addWidget(t, 1);

			auto *btn = new QPushButton(btnText, card);
			btn->setObjectName(accentBtn ? QStringLiteral("XenonAccentBtn") : QStringLiteral("XenonBtn"));
			btn->setCursor(Qt::PointingHandCursor);
			QObject::connect(btn, &QPushButton::clicked, this, [cb = std::move(onClick)] {
				cb();
			});
			row->addWidget(btn, 0, Qt::AlignVCenter);
			layout->addWidget(card);
		};

		addToolRow(
			QStringLiteral("Редактор эмодзи и стикеров"),
			QStringLiteral("Открыть"),
			true,
			[weakCtrl] {
				if (const auto ctrl = weakCtrl.get()) {
					ShowEmojiCreatorBox(ctrl);
				}
			});

		addToolRow(
			QStringLiteral("Удалённые сообщения"),
			QStringLiteral("Настроить"),
			false,
			[weakCtrl] {
				if (const auto ctrl = weakCtrl.get()) {
					ShowAntiDeleteSettingsBox(ctrl);
				}
			});

		addToolRow(
			QStringLiteral("Фейк-сообщения"),
			QStringLiteral("Создать"),
			false,
			[weakCtrl] {
				if (const auto ctrl = weakCtrl.get()) {
					PeerData *peer = ctrl->activeChatCurrent().peer();
					if (!peer) {
						peer = ctrl->session().user();
					}
					ShowFakeMessageBox(ctrl, peer);
				}
			});

		addToolRow(
			QStringLiteral("Локальный профиль"),
			QStringLiteral("Открыть"),
			false,
			[weakCtrl] {
				if (const auto ctrl = weakCtrl.get()) {
					ShowLocalProfileBox(ctrl, ctrl->session().user());
				}
			});

		addToolRow(
			QStringLiteral("Цитаты"),
			QStringLiteral("Открыть"),
			false,
			[weakCtrl] {
				if (const auto ctrl = weakCtrl.get()) {
					PeerData *peer = ctrl->activeChatCurrent().peer();
					if (!peer) {
						peer = ctrl->session().user();
					}
					ShowQuoteBoxForPeer(ctrl, peer);
				}
			});

		addToolRow(
			QStringLiteral("Рисовалка"),
			QStringLiteral("Открыть"),
			false,
			[weakCtrl] {
				if (const auto ctrl = weakCtrl.get()) {
					ShowPaintDialog(
						ctrl->widget().get(),
						QSize(960, 640),
						QImage(),
						false,
						[weakCtrl](QImage img) {
							if (!img.isNull()) {
								if (auto *cb = QGuiApplication::clipboard()) {
									cb->setImage(img);
								}
								if (const auto strong = weakCtrl.get()) {
									strong->showToast(QStringLiteral("Скопировано в буфер обмена"));
								}
							}
						});
				}
			});

		layout->addStretch(1);
		return scroll;
	}

	QWidget *buildDesignTimeTab(QWidget *parent) {
		QWidget *inner = nullptr;
		auto *scroll = CreateDarkScrollArea(parent, &inner);
		auto *layout = new QVBoxLayout(inner);
		layout->setContentsMargins(10, 10, 10, 10);
		layout->setSpacing(10);

		const auto weakCtrl = base::make_weak(_controller);

		auto *designCard = new QFrame(inner);
		designCard->setObjectName(QStringLiteral("XenonCard"));
		auto *dl = new QVBoxLayout(designCard);
		dl->setContentsMargins(12, 12, 12, 12);
		dl->setSpacing(9);

		dl->addWidget(MakeSectionHeading(QStringLiteral("LIQUID GLASS 2.0"), designCard));

		auto *colorRow = new QHBoxLayout();
		colorRow->setSpacing(10);
		auto *swatch = new QLabel(designCard);
		swatch->setFixedSize(26, 26);
		auto *hexLabel = new QLabel(designCard);
		hexLabel->setStyleSheet(QStringLiteral("font-family: monospace; font-weight: 700;"));
		auto updateSwatch = [this, swatch, hexLabel](const QColor &c) {
			swatch->setStyleSheet(QStringLiteral(
				"background: %1; border-radius: 13px; border: 2px solid rgba(255,255,255,0.45);")
				.arg(c.name(QColor::HexRgb)));
			hexLabel->setText(c.name(QColor::HexRgb).toUpper());
			if (_root) {
				_root->setStyleSheet(StudioModalStyleSheet());
			}
		};
		updateSwatch(Theme::AccentColor());

		auto *pickBtn = new QPushButton(QStringLiteral("Цвет..."), designCard);
		pickBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
		pickBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(pickBtn, &QPushButton::clicked, this, [updateSwatch] {
			PickObsidianColorAsync(
				Theme::AccentColor(),
				QStringLiteral("Цвет акцента"),
				false,
				[updateSwatch](QColor chosen) {
					if (chosen.isValid()) {
						Theme::SetAccentColor(chosen, true);
						Theme::RepaintAllWindows();
						updateSwatch(Theme::AccentColor());
					}
				});
		});
		colorRow->addWidget(swatch);
		colorRow->addWidget(hexLabel, 1);
		colorRow->addWidget(pickBtn);
		dl->addLayout(colorRow);

		auto *chipsHost = new QWidget(designCard);
		auto *chipsFlow = new XenonFlowLayout(chipsHost, 6, 6);
		struct AccentPreset { const char *name; QColor color; };
		const std::array<AccentPreset, 8> presets = {{
			{ "Рубин", QColor(214, 34, 64) },
			{ "Неон", QColor(0, 198, 255) },
			{ "Аметист", QColor(148, 86, 255) },
			{ "Изумруд", QColor(16, 185, 129) },
			{ "Золото", QColor(245, 158, 11) },
			{ "Роза", QColor(236, 72, 153) },
			{ "Сапфир", QColor(59, 130, 246) },
			{ "Серебро", QColor(148, 163, 184) },
		}};
		for (const auto &pr : presets) {
			auto *chip = new QPushButton(QString::fromUtf8(pr.name), chipsHost);
			chip->setObjectName(QStringLiteral("XenonBtn"));
			chip->setCursor(Qt::PointingHandCursor);
			chip->setStyleSheet(QStringLiteral(
				"QPushButton { border-left: 4px solid %1; padding: 5px 10px; }")
				.arg(pr.color.name(QColor::HexRgb)));
			QObject::connect(chip, &QPushButton::clicked, this, [c = pr.color, updateSwatch] {
				Theme::SetAccentColor(c, true);
				Theme::RepaintAllWindows();
				updateSwatch(Theme::AccentColor());
			});
			chipsFlow->addWidget(chip);
		}
		dl->addWidget(chipsHost);

		auto *adaptiveWrap = new XenonWrapCheck(
			QStringLiteral("Адаптивный цвет под обои"),
			designCard);
		adaptiveWrap->setChecked(xg_cfg_adaptive_chat_tint());
		QObject::connect(adaptiveWrap->check(), &QCheckBox::toggled, this, [updateSwatch](bool on) {
			xg_cfg_set_adaptive_chat_tint(on);
			Theme::SaveThemePreferences();
			Theme::RepaintAllWindows();
			updateSwatch(Theme::AccentColor());
		});
		dl->addWidget(adaptiveWrap);

		auto makeOpticsSlider = [&](
				const QString &title,
				const QString &unit,
				int minV,
				int maxV,
				int curV,
				std::function<void(int)> onChanged) -> QSlider* {
			auto *lbl = MakeMutedHint(
				QStringLiteral("%1: %2%3").arg(title).arg(curV).arg(unit),
				designCard);
			dl->addWidget(lbl);
			auto *sl = new QSlider(Qt::Horizontal, designCard);
			sl->setObjectName(QStringLiteral("XenonSlider"));
			sl->setRange(minV, maxV);
			sl->setValue(curV);
			QObject::connect(sl, &QSlider::valueChanged, this, [lbl, title, unit, cb = std::move(onChanged)](int val) {
				lbl->setText(QStringLiteral("%1: %2%3").arg(title).arg(val).arg(unit));
				cb(val);
			});
			dl->addWidget(sl);
			return sl;
		};

		auto *trSlider = makeOpticsSlider(
			QStringLiteral("Прозрачность"),
			QStringLiteral("%"),
			15,
			85,
			Theme::GlassTransparencyPercent(),
			[](int val) {
				Theme::SetGlassTransparencyPercent(val, true);
			});

		auto *blurSlider = makeOpticsSlider(
			QStringLiteral("Размытие"),
			QStringLiteral("%"),
			25,
			150,
			int(xg_cfg_glass_blur()),
			[](int val) {
				xg_cfg_set_glass_blur(int32_t(val));
				Theme::SaveThemePreferences();
				Theme::RepaintAllWindows();
			});

		auto *vibSlider = makeOpticsSlider(
			QStringLiteral("Насыщенность"),
			QStringLiteral("%"),
			80,
			165,
			int(xg_cfg_glass_vibrancy()),
			[](int val) {
				xg_cfg_set_glass_vibrancy(int32_t(val));
				Theme::SaveThemePreferences();
				Theme::RepaintAllWindows();
			});

		auto *refSlider = makeOpticsSlider(
			QStringLiteral("Преломление краёв"),
			QStringLiteral(" px"),
			0,
			4,
			int(xg_cfg_glass_refract()),
			[](int val) {
				xg_cfg_set_glass_refract(int32_t(val));
				Theme::SaveThemePreferences();
				Theme::RepaintAllWindows();
			});

		auto *glSlider = makeOpticsSlider(
			QStringLiteral("Свечение"),
			QStringLiteral("%"),
			35,
			160,
			Theme::GlassGlowPercent(),
			[](int val) {
				Theme::SetGlassGlowPercent(val, true);
			});

		auto *glassBtnHost = new QWidget(designCard);
		auto *glassFlow = new XenonFlowLayout(glassBtnHost, 6, 6);
		auto addGlassPreset = [&](const QString &name, int trPct, int blurPct, int vibPct, int refPx, int glPct) {
			auto *b = new QPushButton(name, glassBtnHost);
			b->setObjectName(QStringLiteral("XenonBtn"));
			b->setCursor(Qt::PointingHandCursor);
			QObject::connect(b, &QPushButton::clicked, this, [=] {
				trSlider->setValue(trPct);
				blurSlider->setValue(blurPct);
				vibSlider->setValue(vibPct);
				refSlider->setValue(refPx);
				glSlider->setValue(glPct);
			});
			glassFlow->addWidget(b);
		};
		addGlassPreset(QStringLiteral("Кристалл"), 78, 115, 138, 2, 120);
		addGlassPreset(QStringLiteral("Баланс"), 66, 100, 125, 2, 105);
		addGlassPreset(QStringLiteral("Матовый"), 34, 135, 105, 1, 75);

		auto *resetBtn = new QPushButton(QStringLiteral("Сбросить"), glassBtnHost);
		resetBtn->setObjectName(QStringLiteral("XenonDangerBtn"));
		resetBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(resetBtn, &QPushButton::clicked, this, [=] {
			Theme::ResetAccentColor(true);
			{
				QSignalBlocker b0(adaptiveWrap->check());
				adaptiveWrap->setChecked(xg_cfg_adaptive_chat_tint());
			}
			trSlider->setValue(Theme::GlassTransparencyPercent());
			blurSlider->setValue(int(xg_cfg_glass_blur()));
			vibSlider->setValue(int(xg_cfg_glass_vibrancy()));
			refSlider->setValue(int(xg_cfg_glass_refract()));
			glSlider->setValue(Theme::GlassGlowPercent());
			updateSwatch(Theme::AccentColor());
		});
		glassFlow->addWidget(resetBtn);
		dl->addWidget(glassBtnHost);

		layout->addWidget(designCard);

		auto *timeCard = new QFrame(inner);
		timeCard->setObjectName(QStringLiteral("XenonCard"));
		auto *tl = new QVBoxLayout(timeCard);
		tl->setContentsMargins(12, 12, 12, 12);
		tl->setSpacing(8);

		tl->addWidget(MakeSectionHeading(QStringLiteral("ВРЕМЯ СООБЩЕНИЙ"), timeCard));

		auto *modeHost = new QWidget(timeCard);
		auto *modeFlow = new XenonFlowLayout(modeHost, 6, 6);
		auto *btnNormal = new QPushButton(QStringLiteral("14:23"), modeHost);
		auto *btnSec = new QPushButton(QStringLiteral("14:23:09"), modeHost);
		auto *btnMs = new QPushButton(QStringLiteral("14:23:09.417"), modeHost);

		for (auto *b : { btnNormal, btnSec, btnMs }) {
			b->setObjectName(QStringLiteral("XenonBtn"));
			b->setCheckable(true);
			b->setCursor(Qt::PointingHandCursor);
			modeFlow->addWidget(b);
		}
		auto syncTimeBtns = [btnNormal, btnSec, btnMs](Settings::TimeFormatMode m) {
			btnNormal->setChecked(m == Settings::TimeFormatMode::Normal);
			btnSec->setChecked(m == Settings::TimeFormatMode::Seconds);
			btnMs->setChecked(m == Settings::TimeFormatMode::Milliseconds);
		};
		syncTimeBtns(Settings::TimeDisplayMode());

		auto applyTimeMode = [syncTimeBtns, weakCtrl](Settings::TimeFormatMode m) {
			Settings::SetTimeDisplayMode(m);
			syncTimeBtns(m);
			if (const auto ctrl = weakCtrl.get()) {
				RefreshAllOpenHistoryLayouts(ctrl);
			}
		};
		QObject::connect(btnNormal, &QPushButton::clicked, this, [applyTimeMode] {
			applyTimeMode(Settings::TimeFormatMode::Normal);
		});
		QObject::connect(btnSec, &QPushButton::clicked, this, [applyTimeMode] {
			applyTimeMode(Settings::TimeFormatMode::Seconds);
		});
		QObject::connect(btnMs, &QPushButton::clicked, this, [applyTimeMode] {
			applyTimeMode(Settings::TimeFormatMode::Milliseconds);
		});
		tl->addWidget(modeHost);

		layout->addWidget(timeCard);
		layout->addStretch(1);
		return scroll;
	}

	QWidget *buildNetworkTab(QWidget *parent) {
		QWidget *inner = nullptr;
		auto *scroll = CreateDarkScrollArea(parent, &inner);
		auto *layout = new QVBoxLayout(inner);
		layout->setContentsMargins(10, 10, 10, 10);
		layout->setSpacing(10);

		const auto weakCtrl = base::make_weak(_controller);

		auto *pingCard = new QFrame(inner);
		pingCard->setObjectName(QStringLiteral("XenonCard"));
		auto *pl = new QVBoxLayout(pingCard);
		pl->setContentsMargins(12, 12, 12, 12);
		pl->setSpacing(10);

		pl->addWidget(MakeSectionHeading(QStringLiteral("СЕРВЕРЫ TELEGRAM"), pingCard));
		pl->addWidget(MakeMutedHint(
			QStringLiteral("Активный сервер: DC %1").arg(int(_controller->session().mainDcId())),
			pingCard));

		auto *pingBtn = new QPushButton(QStringLiteral("Проверить пинг"), pingCard);
		pingBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
		pingBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(pingBtn, &QPushButton::clicked, this, [weakCtrl] {
			if (const auto ctrl = weakCtrl.get()) {
				ShowDcPingBox(ctrl);
			}
		});
		pl->addWidget(pingBtn, 0, Qt::AlignLeft);
		layout->addWidget(pingCard);

		layout->addStretch(1);
		return scroll;
	}

	const not_null<Window::SessionController*> _controller;
	int _initialTab = 0;
	XenonModalStyles _styles;
	QWidget *_root = nullptr;
};

} // namespace

void ShowXenongramSettingsBox(
		not_null<Window::SessionController*> controller,
		int initialTab) {
	controller->show(Box<XenongramSettingsBox>(controller, initialTab));
}

void ShowDcPingBox(not_null<Window::SessionController*> controller) {
	controller->show(Box<DcPingBox>(controller));
}

} // namespace Xenongram
