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
#include "xenongram/xenongram_ram_optimizer.h"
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
	{ 1, "DC 1 · Майами", "США (Восток)", "149.154.175.50" },
	{ 2, "DC 2 · Амстердам", "Европа (Нидерланды)", "149.154.167.51" },
	{ 3, "DC 3 · Майами", "США (Восток)", "149.154.175.100" },
	{ 4, "DC 4 · Амстердам", "Европа (Нидерланды)", "149.154.167.91" },
	{ 5, "DC 5 · Сингапур", "Азия", "149.154.171.5" },
}};

[[nodiscard]] QString ReadCpuSimdSummary() {
	uint8_t buf[160] = {};
	const auto len = xg_cpu_simd_summary(buf, sizeof(buf));
	if (len > 0) {
		return QString::fromUtf8(reinterpret_cast<const char*>(buf), int(len));
	}
	return QStringLiteral("Rust Core v0.4 · LTO");
}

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
		setTitle(rpl::single(QStringLiteral("Пинг серверов Telegram (DC1–DC5)")));

		auto *root = new QWidget(this);
		root->setObjectName(QStringLiteral("XenonStudioRoot"));
		root->setStyleSheet(StudioModalStyleSheet());
		ApplyObsidianDarkPalette(root);

		auto *outer = new QVBoxLayout(root);
		outer->setContentsMargins(14, 10, 14, 10);
		outer->setSpacing(10);

		const int activeDc = int(_controller->session().mainDcId());
		_summaryLabel = new QLabel(
			QStringLiteral("Активный дата-центр сессии: DC %1 · Измеряем TCP RTT в 5 потоках Rust...")
				.arg(activeDc),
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
				? QStringLiteral("%1  ★ ВАШ DC").arg(QString::fromUtf8(meta.city))
				: QString::fromUtf8(meta.city);
			auto *nameLbl = new QLabel(titleStr, card);
			nameLbl->setStyleSheet(isCurrent
				? QStringLiteral("font-weight: 700; font-size: 13px; color: %1;")
					.arg(Theme::CurrentAccentPalette().bright.name(QColor::HexRgb))
				: QStringLiteral("font-weight: 700; font-size: 13px;"));
			topRow->addWidget(nameLbl, 1);

			auto *pingLbl = new QLabel(QStringLiteral("Замер..."), card);
			pingLbl->setStyleSheet(QStringLiteral(
				"font-family: monospace; font-weight: 700; font-size: 13px;"));
			topRow->addWidget(pingLbl, 0);
			cardLayout->addLayout(topRow);

			auto *subLbl = MakeMutedHint(
				QStringLiteral("%1 · ожидание ответа TCP:443").arg(QString::fromUtf8(meta.region)),
				card);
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
			rpl::single(QStringLiteral("Повторить тест")),
			[=] { runPingTest(); },
			_styles.cancelButton);
		addButton(
			rpl::single(QStringLiteral("Закрыть")),
			[=] { closeBox(); },
			_styles.primaryButton);

		setDimensions(560, 520, true);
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
		_summaryLabel->setText(QStringLiteral(
			"Активный DC %1 · Выполняется параллельный замер TCP RTT (3 пакета на каждый DC)...")
			.arg(activeDc));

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
				_rows[i].subLabel->setText(QStringLiteral("%1 · %2:%3 · замер...")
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
					"%1 · %2:%3 · min %4 / max %5 мс · jitter ±%6 мс · пакеты %7/%8")
					.arg(QString::fromUtf8(meta.region))
					.arg(QString::fromStdString(ips[i]))
					.arg(ports[i])
					.arg(minMs, 0, 'f', 1)
					.arg(maxMs, 0, 'f', 1)
					.arg(jitMs, 0, 'f', 1)
					.arg(r.ok_count)
					.arg(r.total_count));

				// Visual quality bar: lower latency = fuller bar.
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
				ui.subLabel->setText(QStringLiteral("%1 · %2:%3 · таймаут TCP-соединения")
					.arg(QString::fromUtf8(meta.region))
					.arg(QString::fromStdString(ips[i]))
					.arg(ports[i]));
				ui.bar->setValue(0);
			}
		}

		if (bestDc > 0) {
			_summaryLabel->setText(QStringLiteral(
				"Ваш активный сервер: DC %1 · Самый быстрый дата-центр сейчас: DC %2 (%3 мс)")
				.arg(activeDc)
				.arg(bestDc)
				.arg(double(bestAvgUs) / 1000.0, 0, 'f', 1));
		} else {
			_summaryLabel->setText(QStringLiteral(
				"Не удалось напрямую подключиться к DC1–DC5 (возможно, активен системный прокси или нет сети)."));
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
		tabs->addTab(buildGhostPrivacyTab(tabs), QStringLiteral("Призрак и Приватность"));
		tabs->addTab(buildToolsTab(tabs), QStringLiteral("Инструменты"));
		tabs->addTab(buildDesignTimeTab(tabs), QStringLiteral("Дизайн и Время"));
		tabs->addTab(buildNetworkPerfTab(tabs), QStringLiteral("Сеть и Оптимизация"));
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
		const int targetW = std::clamp(winW - 44, 580, 740);
		const int targetH = std::clamp(winH - 96, 520, 680);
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

		// Card 1: Ghost Mode
		auto *ghostCard = new QFrame(inner);
		ghostCard->setObjectName(QStringLiteral("XenonCard"));
		auto *gl = new QVBoxLayout(ghostCard);
		gl->setContentsMargins(12, 12, 12, 12);
		gl->setSpacing(8);

		gl->addWidget(MakeSectionHeading(QStringLiteral("GHOST MODE · ПОЛНЫЙ ПРИЗРАК"), ghostCard));

		auto *masterWrap = new XenonWrapCheck(
			QStringLiteral("Включить весь Ghost Mode (максимальная невидимость)"),
			ghostCard);
		masterWrap->setChecked(Settings::GhostAllEnabled());
		gl->addWidget(masterWrap);

		auto *dontReadWrap = new XenonWrapCheck(
			QStringLiteral("Никогда не отправлять «Прочитано» (чаты, каналы, ГС, сторис, реакции)"),
			ghostCard);
		dontReadWrap->setChecked(Settings::GhostDontReadMessages());
		gl->addWidget(dontReadWrap);
		gl->addWidget(MakeMutedHint(
			QStringLiteral("Блокирует 100% клиентских пакетов прочтения (ReadHistory, ReadContents, ReadStories, ReadMentions/Reactions) даже при отправке. В ЛС сам сервер Telegram может засчитать прочтение при приёме вашего ответа — до отправки чат гарантированно остаётся непрочитанным."),
			ghostCard));

		auto *alwaysOfflineWrap = new XenonWrapCheck(
			QStringLiteral("НИКОГДА не быть в онлайне (всегда Оффлайн)"),
			ghostCard);
		alwaysOfflineWrap->setChecked(Settings::GhostAlwaysOffline());
		gl->addWidget(alwaysOfflineWrap);
		gl->addWidget(MakeMutedHint(
			QStringLiteral("Принудительно блокирует статус Online и мгновенно отправляет Offline сразу после каждого отправленного сообщения."),
			ghostCard));

		auto *hideTypingWrap = new XenonWrapCheck(
			QStringLiteral("Скрывать любой статус активности (печатает, ГС, кружок, стикер, файл)"),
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
					? QStringLiteral("Ghost Mode включён: невидимка активна")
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

		// Card 2: Self-destruct saver & NoForwards bypass
		auto *privCard = new QFrame(inner);
		privCard->setObjectName(QStringLiteral("XenonCard"));
		auto *pl = new QVBoxLayout(privCard);
		pl->setContentsMargins(12, 12, 12, 12);
		pl->setSpacing(8);

		pl->addWidget(MakeSectionHeading(QStringLiteral("МЕДИА И ЗАЩИТА КОНТЕНТА"), privCard));

		auto *ttlWrap = new XenonWrapCheck(
			QStringLiteral("Сейвер сгорающих медиа (1-view / таймер — фото, видео, ГС, кружки)"),
			privCard);
		ttlWrap->setChecked(Settings::SaveSelfDestructMedia());
		pl->addWidget(ttlWrap);
		pl->addWidget(MakeMutedHint(
			QStringLiteral("Запрещает локальное сгорание и очистку самоуничтожающихся медиа, отключает автозакрытие просмотра и автоматически сохраняет копию на диск."),
			privCard));

		auto *ttlRow = new QHBoxLayout();
		ttlRow->setSpacing(8);
		auto *ttlCountLbl = MakeMutedHint(
			QStringLiteral("Сохранено сгорающих файлов: %1").arg(Settings::CountSavedTtlFiles()),
			privCard);
		auto *openTtlBtn = new QPushButton(QStringLiteral("Открыть папку сохранённых"), privCard);
		openTtlBtn->setObjectName(QStringLiteral("XenonBtn"));
		openTtlBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(openTtlBtn, &QPushButton::clicked, this, [] {
			const auto dir = Settings::SavedTtlMediaDir();
			QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
		});
		ttlRow->addWidget(ttlCountLbl, 1);
		ttlRow->addWidget(openTtlBtn);
		pl->addLayout(ttlRow);

		auto *nfWrap = new XenonWrapCheck(
			QStringLiteral("Обход запрета копирования и сохранения (NoForwards Bypass)"),
			privCard);
		nfWrap->setChecked(Settings::BypassNoForwards());
		pl->addWidget(nfWrap);
		pl->addWidget(MakeMutedHint(
			QStringLiteral("Позволяет копировать текст, сохранять фото/видео/файлы и снимает блокировку скриншотов в закрытых каналах, чатах и ЛС с запретом сохранения."),
			privCard));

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
		layout->setSpacing(10);

		const auto weakCtrl = base::make_weak(_controller);

		auto addToolCard = [&](
				const QString &title,
				const QString &desc,
				const QString &btnText,
				bool accentBtn,
				std::function<void()> onClick) {
			auto *card = new QFrame(inner);
			card->setObjectName(QStringLiteral("XenonCard"));
			auto *row = new QHBoxLayout(card);
			row->setContentsMargins(12, 11, 12, 11);
			row->setSpacing(12);

			auto *textCol = new QVBoxLayout();
			textCol->setSpacing(3);
			auto *t = new QLabel(title, card);
			t->setStyleSheet(QStringLiteral("font-weight: 700; font-size: 13px;"));
			textCol->addWidget(t);
			textCol->addWidget(MakeMutedHint(desc, card));
			row->addLayout(textCol, 1);

			auto *btn = new QPushButton(btnText, card);
			btn->setObjectName(accentBtn ? QStringLiteral("XenonAccentBtn") : QStringLiteral("XenonBtn"));
			btn->setCursor(Qt::PointingHandCursor);
			QObject::connect(btn, &QPushButton::clicked, this, [cb = std::move(onClick)] {
				cb();
			});
			row->addWidget(btn, 0, Qt::AlignVCenter);
			layout->addWidget(card);
		};

		addToolCard(
			QStringLiteral("Студия эмодзи (Lottie / Паки)"),
			QStringLiteral("Локальный редактор анимированных эмодзи 1024×1024, привязка слоёв, превью, шрифты и создание стикер/эмодзи-паков."),
			QStringLiteral("Открыть"),
			true,
			[weakCtrl] {
				if (const auto ctrl = weakCtrl.get()) {
					ShowEmojiCreatorBox(ctrl);
				}
			});

		addToolCard(
			QStringLiteral("Удалённые сообщения (Anti-Delete)"),
			QStringLiteral("Показ удалённых сообщений с прозрачностью 75% и иконкой корзины, настройка прозрачности и управление архивом."),
			QStringLiteral("Настроить"),
			false,
			[weakCtrl] {
				if (const auto ctrl = weakCtrl.get()) {
					ShowAntiDeleteSettingsBox(ctrl);
				}
			});

		addToolCard(
			QStringLiteral("Фейк-СМС (Конструктор)"),
			QStringLiteral("Создание локальных фейковых и удалённых сообщений с поиском реальных профилей Telegram по юзернейму."),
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

		addToolCard(
			QStringLiteral("Локальный профиль (Подмена)"),
			QStringLiteral("Локальная кастомизация имени, аватарки, статуса и оформление своего или чужого профиля."),
			QStringLiteral("Открыть"),
			false,
			[weakCtrl] {
				if (const auto ctrl = weakCtrl.get()) {
					ShowLocalProfileBox(ctrl, ctrl->session().user());
				}
			});

		addToolCard(
			QStringLiteral("Генератор цитат (Quotes)"),
			QStringLiteral("Создание стильных карточек-цитат из сообщений активного чата или произвольного текста."),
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

		addToolCard(
			QStringLiteral("Рисовалка (Xenon Paint)"),
			QStringLiteral("Быстрый графический редактор с Rust RLE-отменой; готовый рисунок копируется в буфер обмена."),
			QStringLiteral("Рисовать"),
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
									strong->showToast(QStringLiteral("Рисунок скопирован в буфер обмена"));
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

		// Card 1: Accent & Liquid Glass Design
		auto *designCard = new QFrame(inner);
		designCard->setObjectName(QStringLiteral("XenonCard"));
		auto *dl = new QVBoxLayout(designCard);
		dl->setContentsMargins(12, 12, 12, 12);
		dl->setSpacing(9);

		dl->addWidget(MakeSectionHeading(QStringLiteral("ДИЗАЙН · ЦВЕТ И LIQUID GLASS"), designCard));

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

		auto *pickBtn = new QPushButton(QStringLiteral("Выбрать любой цвет..."), designCard);
		pickBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
		pickBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(pickBtn, &QPushButton::clicked, this, [updateSwatch] {
			PickObsidianColorAsync(
				Theme::AccentColor(),
				QStringLiteral("Цвет акцента Xenongram"),
				false,
				[updateSwatch](QColor chosen) {
					if (chosen.isValid()) {
						Theme::SetAccentColor(chosen, true);
						Theme::RepaintAllWindows();
						updateSwatch(chosen);
					}
				});
		});
		colorRow->addWidget(swatch);
		colorRow->addWidget(hexLabel, 1);
		colorRow->addWidget(pickBtn);
		dl->addLayout(colorRow);

		// Quick accent palette chips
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
				updateSwatch(c);
			});
			chipsFlow->addWidget(chip);
		}
		dl->addWidget(chipsHost);

		// Transparency slider
		auto *trLbl = MakeMutedHint(
			QStringLiteral("Прозрачность стекла: %1%").arg(Theme::GlassTransparencyPercent()),
			designCard);
		dl->addWidget(trLbl);
		auto *trSlider = new QSlider(Qt::Horizontal, designCard);
		trSlider->setObjectName(QStringLiteral("XenonSlider"));
		trSlider->setRange(15, 85);
		trSlider->setValue(Theme::GlassTransparencyPercent());
		QObject::connect(trSlider, &QSlider::valueChanged, this, [trLbl](int val) {
			Theme::SetGlassTransparencyPercent(val, true);
			trLbl->setText(QStringLiteral("Прозрачность стекла: %1%").arg(val));
			Theme::RepaintAllWindows();
		});
		dl->addWidget(trSlider);

		// Glow slider
		auto *glLbl = MakeMutedHint(
			QStringLiteral("Свечение акцента: %1%").arg(Theme::GlassGlowPercent()),
			designCard);
		dl->addWidget(glLbl);
		auto *glSlider = new QSlider(Qt::Horizontal, designCard);
		glSlider->setObjectName(QStringLiteral("XenonSlider"));
		glSlider->setRange(35, 160);
		glSlider->setValue(Theme::GlassGlowPercent());
		QObject::connect(glSlider, &QSlider::valueChanged, this, [glLbl](int val) {
			Theme::SetGlassGlowPercent(val, true);
			glLbl->setText(QStringLiteral("Свечение акцента: %1%").arg(val));
			Theme::RepaintAllWindows();
		});
		dl->addWidget(glSlider);

		// Glass presets + Reset
		auto *glassBtnHost = new QWidget(designCard);
		auto *glassFlow = new XenonFlowLayout(glassBtnHost, 6, 6);
		auto addGlassPreset = [&](const QString &name, int trPct, int glPct) {
			auto *b = new QPushButton(name, glassBtnHost);
			b->setObjectName(QStringLiteral("XenonBtn"));
			b->setCursor(Qt::PointingHandCursor);
			QObject::connect(b, &QPushButton::clicked, this, [trSlider, glSlider, trPct, glPct] {
				trSlider->setValue(trPct);
				glSlider->setValue(glPct);
			});
			glassFlow->addWidget(b);
		};
		addGlassPreset(QStringLiteral("Кристалл"), 78, 125);
		addGlassPreset(QStringLiteral("Баланс"), 66, 105);
		addGlassPreset(QStringLiteral("Матовый"), 34, 80);

		auto *resetBtn = new QPushButton(QStringLiteral("Сбросить дизайн"), glassBtnHost);
		resetBtn->setObjectName(QStringLiteral("XenonDangerBtn"));
		resetBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(resetBtn, &QPushButton::clicked, this, [trSlider, glSlider, updateSwatch] {
			Theme::ResetAccentColor(true);
			trSlider->setValue(66);
			glSlider->setValue(105);
			Theme::RepaintAllWindows();
			updateSwatch(Theme::AccentColor());
		});
		glassFlow->addWidget(resetBtn);
		dl->addWidget(glassBtnHost);

		layout->addWidget(designCard);

		// Card 2: Exact Time Format (HH:mm / HH:mm:ss / HH:mm:ss.zzz)
		auto *timeCard = new QFrame(inner);
		timeCard->setObjectName(QStringLiteral("XenonCard"));
		auto *tl = new QVBoxLayout(timeCard);
		tl->setContentsMargins(12, 12, 12, 12);
		tl->setSpacing(8);

		tl->addWidget(MakeSectionHeading(QStringLiteral("ТОЧНОЕ ВРЕМЯ СООБЩЕНИЙ"), timeCard));
		tl->addWidget(MakeMutedHint(
			QStringLiteral("Показывает секунды и точные миллисекунды прямо на пузырях сообщений и в подсказке при наведении. Для новых входящих и исходящих сообщений миллисекунды фиксируются в реальном времени и сохраняются в Rust-хранилище."),
			timeCard));

		auto *modeHost = new QWidget(timeCard);
		auto *modeFlow = new XenonFlowLayout(modeHost, 6, 6);
		auto *btnNormal = new QPushButton(QStringLiteral("Обычное (14:23)"), modeHost);
		auto *btnSec = new QPushButton(QStringLiteral("Секунды (14:23:09)"), modeHost);
		auto *btnMs = new QPushButton(QStringLiteral("Миллисекунды (14:23:09.417)"), modeHost);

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

	QWidget *buildNetworkPerfTab(QWidget *parent) {
		QWidget *inner = nullptr;
		auto *scroll = CreateDarkScrollArea(parent, &inner);
		auto *layout = new QVBoxLayout(inner);
		layout->setContentsMargins(10, 10, 10, 10);
		layout->setSpacing(10);

		const auto weakCtrl = base::make_weak(_controller);

		// Card 1: Telegram DC Ping Tester
		auto *pingCard = new QFrame(inner);
		pingCard->setObjectName(QStringLiteral("XenonCard"));
		auto *pl = new QVBoxLayout(pingCard);
		pl->setContentsMargins(12, 12, 12, 12);
		pl->setSpacing(8);

		pl->addWidget(MakeSectionHeading(QStringLiteral("СЕТЬ И ДАТА-ЦЕНТРЫ TELEGRAM"), pingCard));
		pl->addWidget(MakeMutedHint(
			QStringLiteral("Текущий активный сервер вашей сессии: DC %1. Нажмите кнопку ниже, чтобы замерить точный пинг (RTT в мс + джиттер) до всех 5 дата-центров Telegram параллельно в Rust.")
				.arg(int(_controller->session().mainDcId())),
			pingCard));

		auto *pingBtn = new QPushButton(QStringLiteral("Проверить пинг до серверов"), pingCard);
		pingBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
		pingBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(pingBtn, &QPushButton::clicked, this, [weakCtrl] {
			if (const auto ctrl = weakCtrl.get()) {
				ShowDcPingBox(ctrl);
			}
		});
		pl->addWidget(pingBtn, 0, Qt::AlignLeft);
		layout->addWidget(pingCard);

		// Card 2: Rust + C++ + OS Extreme Optimization Status
		auto *perfCard = new QFrame(inner);
		perfCard->setObjectName(QStringLiteral("XenonCard"));
		auto *ol = new QVBoxLayout(perfCard);
		ol->setContentsMargins(12, 12, 12, 12);
		ol->setSpacing(8);

		ol->addWidget(MakeSectionHeading(QStringLiteral("ОПТИМИЗАЦИИ RUST + C++ + ЯДРО LINUX"), perfCard));

		auto *simdLbl = new QLabel(
			QStringLiteral("Активное ускорение CPU: %1").arg(ReadCpuSimdSummary()),
			perfCard);
		simdLbl->setStyleSheet(QStringLiteral("font-weight: 700; color: #34D399;"));
		simdLbl->setWordWrap(true);
		ol->addWidget(simdLbl);

		ol->addWidget(MakeMutedHint(
			QStringLiteral("• Rust Core v0.4 (LTO, codegen-units=1, panic=abort): 3-этапный оптический композитор Liquid Glass (AVX2-размытие + Vibrancy + преломление краёв), градиенты/скругление/дизеринг lib_ui, заливка Paint, бинарный O(1) архив Анти-Удаления (XGD1), UTF-8 нечёткий поиск (Кириллица+Латиница), Lottie XOR/Alpha и RLE-сжатие\n"
				"• C++ и сборка: O(1) хэш-кэши пузырей/стекла, дебаунс записи архива, per-unit -O3/-funroll-loops, lld --gc-sections + --icf=safe\n"
				"• Linux RAM & CPU: glibc 2-arena tuning, malloc_trim, kernel PR_SET_TIMERSLACK (50 мс в свёрнутом состоянии -> 0% фоновой нагрузки)"),
			perfCard));

		auto *ramRow = new QHBoxLayout();
		ramRow->setSpacing(10);
		auto *ramLbl = new QLabel(perfCard);
		ramLbl->setStyleSheet(QStringLiteral("font-family: monospace; font-weight: 700;"));
		auto refreshRam = [ramLbl] {
			const double rssMb = double(xg_process_rss_kb()) / 1024.0;
			const double anonMb = double(xg_process_anon_kb()) / 1024.0;
			ramLbl->setText(QStringLiteral("RAM RSS: %1 МБ · Anon: %2 МБ")
				.arg(rssMb, 0, 'f', 1)
				.arg(anonMb, 0, 'f', 1));
		};
		refreshRam();

		auto *trimBtn = new QPushButton(QStringLiteral("Очистить RAM сейчас"), perfCard);
		trimBtn->setObjectName(QStringLiteral("XenonBtn"));
		trimBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(trimBtn, &QPushButton::clicked, this, [refreshRam, weakCtrl] {
			const double beforeMb = double(xg_process_rss_kb()) / 1024.0;
			ScheduleMemoryTrim(true);
			refreshRam();
			const double afterMb = double(xg_process_rss_kb()) / 1024.0;
			if (const auto ctrl = weakCtrl.get()) {
				ctrl->showToast(QStringLiteral("Очистка выполнена: %1 → %2 МБ RSS")
					.arg(beforeMb, 0, 'f', 1)
					.arg(afterMb, 0, 'f', 1));
			}
		});
		ramRow->addWidget(ramLbl, 1);
		ramRow->addWidget(trimBtn);
		ol->addLayout(ramRow);

		layout->addWidget(perfCard);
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
