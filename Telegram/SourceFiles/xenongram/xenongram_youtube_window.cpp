/*
This file is part of Xenongram (based on Telegram Desktop).
Standalone optimized YouTube desktop window with persistent Google Sign-In.
*/
#include "xenongram/xenongram_youtube_window.h"

#include "base/event_filter.h"
#include "base/platform/base_platform_info.h"
#include "base/qt_signal_producer.h"
#include "core/click_handler_types.h"
#include "core/file_utilities.h"
#include "crl/crl_on_main.h"
#include "mainwindow.h"
#include "styles/palette.h"
#include "styles/style_iv.h"
#include "styles/style_payments.h"
#include "styles/style_settings.h"
#include "styles/style_window.h"
#include "ui/basic_click_handlers.h"
#include "ui/chat/attach/attach_bot_webview.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/rp_window.h"
#include "ui/wrap/padding_wrap.h"
#include "webview/webview_dialog.h"
#include "webview/webview_embed.h"
#include "webview/webview_interface.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "xenongram/xenongram_settings.h"
#include "xenongram/xenongram_theme.h"

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QStringList>
#include <QtCore/QUrl>
#include <QtGui/QFont>
#include <QtGui/QFontMetrics>
#include <QtGui/QGuiApplication>
#include <QtGui/QIcon>
#include <QtGui/QKeyEvent>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QPixmap>
#include <QtGui/QScreen>
#include <QtGui/QWindow>

#include <algorithm>
#include <cmath>
#include <memory>

namespace Xenongram {
namespace {

constexpr auto kYouTubeHomeUrl = "https://www.youtube.com/";
constexpr auto kGoogleSignInUrl =
	"https://accounts.google.com/ServiceLogin?service=youtube&continue=https%3A%2F%2Fwww.youtube.com%2F";
constexpr auto kToolbarHeight = 46;
constexpr auto kDefaultWidth = 1200;
constexpr auto kDefaultHeight = 760;
constexpr auto kMinWidth = 540;
constexpr auto kMinHeight = 400;
constexpr auto kZoomMin = 50;
constexpr auto kZoomMax = 200;
constexpr auto kZoomStep = 10;

void PaintYouTubeBadge(QPainter &p, const QRectF &target) {
	PainterHighQualityEnabler hq(p);

	// Iconic YouTube 16:11.2 rounded rectangle badge centered inside target.
	const auto maxW = target.width();
	const auto maxH = target.height();
	auto badgeW = maxW;
	auto badgeH = badgeW * 0.70;
	if (badgeH > maxH) {
		badgeH = maxH;
		badgeW = badgeH / 0.70;
	}
	const auto badge = QRectF(
		target.center().x() - badgeW * 0.5,
		target.center().y() - badgeH * 0.5,
		badgeW,
		badgeH);
	const auto radius = badgeH * 0.27;

	QLinearGradient grad(badge.topLeft(), badge.bottomLeft());
	grad.setColorAt(0.0, QColor(255, 20, 62));
	grad.setColorAt(0.55, QColor(255, 0, 51));
	grad.setColorAt(1.0, QColor(218, 0, 38));

	p.setPen(Qt::NoPen);
	p.setBrush(grad);
	p.drawRoundedRect(badge, radius, radius);

	// Subtle top optical gloss rim for crisp rendering on dark & light themes.
	QLinearGradient gloss(badge.topLeft(), QPointF(badge.left(), badge.center().y()));
	gloss.setColorAt(0.0, QColor(255, 255, 255, 58));
	gloss.setColorAt(1.0, QColor(255, 255, 255, 0));
	p.setBrush(gloss);
	p.drawRoundedRect(badge.adjusted(0.5, 0.5, -0.5, -badgeH * 0.45), radius * 0.85, radius * 0.85);

	// Pure white centered play triangle with slight optical rightward shift.
	const auto cx = badge.center().x() + badgeW * 0.03;
	const auto cy = badge.center().y();
	const auto triH = badgeH * 0.46;
	const auto triW = triH * 0.86;
	QPainterPath tri;
	tri.moveTo(cx - triW * 0.48, cy - triH * 0.5);
	tri.lineTo(cx + triW * 0.56, cy);
	tri.lineTo(cx - triW * 0.48, cy + triH * 0.5);
	tri.closeSubpath();
	p.setBrush(Qt::white);
	p.drawPath(tri);
}

[[nodiscard]] QIcon CreateYouTubeAppIcon() {
	QIcon icon;
	for (const int size : { 32, 64, 128 }) {
		QPixmap pm(size, size);
		pm.fill(Qt::transparent);
		QPainter p(&pm);
		const auto pad = size * 0.08;
		PaintYouTubeBadge(
			p,
			QRectF(pad, pad, size - 2.0 * pad, size - 2.0 * pad));
		icon.addPixmap(pm);
	}
	return icon;
}

[[nodiscard]] QString YouTubeDataBaseDir() {
	const auto base = Settings::WorkingDir().isEmpty()
		? QDir::currentPath()
		: Settings::WorkingDir();
	const auto tdata = QDir(base).filePath(u"tdata"_q);
	QDir().mkpath(tdata);
	return tdata;
}

[[nodiscard]] QString YouTubeStoragePath() {
	const auto dir = QDir(YouTubeDataBaseDir()).filePath(u"xenongram_youtube"_q);
	QDir().mkpath(dir);
	return dir;
}

[[nodiscard]] QString YouTubeStateJsonPath() {
	return QDir(YouTubeDataBaseDir()).filePath(u"xenongram_youtube_state.json"_q);
}

[[nodiscard]] bool IsGoogleOrYouTubeHost(const QString &rawHost) {
	const auto host = rawHost.toLower();
	if (host.isEmpty()) {
		return false;
	}
	static const QStringList kExact = {
		u"youtube.com"_q,
		u"youtu.be"_q,
		u"youtube-nocookie.com"_q,
		u"google.com"_q,
		u"accounts.google.com"_q,
		u"myaccount.google.com"_q,
		u"consent.google.com"_q,
		u"gds.google.com"_q,
		u"g.co"_q,
	};
	if (kExact.contains(host)) {
		return true;
	}
	static const QStringList kSuffixes = {
		u".youtube.com"_q,
		u".youtu.be"_q,
		u".youtube-nocookie.com"_q,
		u".google.com"_q,
		u".googleapis.com"_q,
		u".gstatic.com"_q,
		u".googleusercontent.com"_q,
		u".ggpht.com"_q,
		u".ytimg.com"_q,
	};
	for (const auto &suffix : kSuffixes) {
		if (host.endsWith(suffix)) {
			return true;
		}
	}
	// Regional Google sign-in redirects (e.g. accounts.google.de / accounts.google.ru / google.co.uk).
	if (host.startsWith(u"accounts.google."_q)
		|| host.startsWith(u"consent.google."_q)
		|| host.startsWith(u"myaccount.google."_q)) {
		return true;
	}
	return false;
}

[[nodiscard]] bool IsAllowedInWindowScheme(const QString &scheme) {
	const auto s = scheme.toLower();
	return s == u"https"_q
		|| s == u"http"_q
		|| s == u"about"_q
		|| s == u"blob"_q
		|| s == u"data"_q
		|| s == u"javascript"_q;
}

[[nodiscard]] QByteArray BuildYouTubeOptimizerScript(bool darkMode) {
	// Strictly scoped to *.youtube.com so accounts.google.com & all OAuth / 2FA / Passkey flows
	// remain 100% untouched and authentic.
	QByteArray script = R"JS(
(() => {
  try {
    const host = (location && location.hostname) ? location.hostname.toLowerCase() : '';
    if (!/(^|\.)youtube\.com$/.test(host)) {
      return;
    }
    if (window.__xgYouTubeOptInstalled) {
      return;
    }
    window.__xgYouTubeOptInstalled = true;

    const DARK_DEFAULT = )JS";
	script += darkMode ? "true" : "false";
	script += R"JS(;

    // Respect user's explicit YouTube theme preference; only default to dark when Xenongram is dark
    // and no PREF theme flag is already stored.
    if (DARK_DEFAULT) {
      try {
        if (!/(?:^|;\s*)PREF=[^;]*f6=/.test(document.cookie || '')) {
          document.cookie = 'PREF=f6=400; domain=.youtube.com; path=/; max-age=31536000; SameSite=Lax';
        }
      } catch (e) {}
    }

    // Bridge HTML5 video fullscreen <-> native Qt standalone window fullscreen.
    const notifyFs = () => {
      try {
        const active = !!(
          document.fullscreenElement
          || document.webkitFullscreenElement
          || document.webkitCurrentFullScreenElement
        );
        if (window.external && typeof window.external.invoke === 'function') {
          window.external.invoke(JSON.stringify({ type: 'xg_yt_fs', active }));
        }
      } catch (e) {}
    };
    document.addEventListener('fullscreenchange', notifyFs, true);
    document.addEventListener('webkitfullscreenchange', notifyFs, true);

    // Lightweight CSS optimizations:
    // 1. Disable ambient mode canvas (#cinematics) - huge Linux WebKitGTK GPU/CPU win.
    // 2. Virtualize off-screen feed cards & comments with content-visibility for smooth 60fps scroll & lower RAM.
    // 3. Hide static non-player ad/promo banners without interfering with player playback.
    const injectStyle = () => {
      if (document.getElementById('xg-yt-perf-css')) {
        return true;
      }
      const root = document.head || document.documentElement;
      if (!root) {
        return false;
      }
      const st = document.createElement('style');
      st.id = 'xg-yt-perf-css';
      st.textContent = `
        #cinematics,
        #cinematics-container,
        .ytp-ambient-mode-canvas {
          display: none !important;
        }
        ytd-rich-item-renderer,
        ytd-video-renderer,
        ytd-compact-video-renderer,
        ytd-grid-video-renderer,
        ytd-comment-thread-renderer {
          content-visibility: auto;
          contain-intrinsic-size: auto 260px;
        }
        ytd-ad-slot-renderer,
        #masthead-ad,
        ytd-banner-promo-renderer,
        ytd-promoted-sparkles-web-renderer,
        ytd-display-ad-renderer,
        ytd-in-feed-ad-layout-renderer,
        ytd-mealbar-promo-renderer,
        #player-ads {
          display: none !important;
        }
        ::-webkit-scrollbar {
          width: 10px;
          height: 10px;
        }
        ::-webkit-scrollbar-track {
          background: transparent;
        }
        ::-webkit-scrollbar-thumb {
          background: rgba(140, 140, 155, 0.36);
          border-radius: 5px;
          border: 2px solid transparent;
          background-clip: content-box;
        }
        ::-webkit-scrollbar-thumb:hover {
          background: rgba(160, 160, 178, 0.58);
          background-clip: content-box;
        }
      `;
      root.appendChild(st);
      return true;
    };

    if (!injectStyle()) {
      const obs = new MutationObserver(() => {
        if (injectStyle()) {
          obs.disconnect();
        }
      });
      obs.observe(document, { childList: true, subtree: true });
    }

    // Pause inline hover-preview videos when window is hidden/minimized,
    // while keeping the main watch player running for background music/podcasts.
    document.addEventListener('visibilitychange', () => {
      if (!document.hidden) {
        return;
      }
      try {
        document.querySelectorAll('video').forEach((v) => {
          if (!v.classList.contains('html5-main-video') && !v.paused) {
            v.pause();
          }
        });
      } catch (e) {}
    });
  } catch (e) {}
})();
)JS";
	return script;
}

class ToolbarButton final : public Ui::AbstractButton {
public:
	ToolbarButton(
		QWidget *parent,
		Fn<void(QPainter&, QRect, bool over, bool down, bool disabled)> paint)
	: AbstractButton(parent)
	, _paint(std::move(paint)) {
		setPointerCursor(true);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		Q_UNUSED(e);
		QPainter p(this);
		if (_paint) {
			_paint(p, rect(), isOver(), isDown(), isDisabled());
		}
	}

	void onStateChanged(State was, StateChangeSource source) override {
		Q_UNUSED(was);
		Q_UNUSED(source);
		update();
	}

private:
	Fn<void(QPainter&, QRect, bool, bool, bool)> _paint;
};

struct SavedWindowState {
	QRect geometry;
	bool maximized = false;
	int zoom = 100;
};

[[nodiscard]] SavedWindowState LoadWindowState() {
	SavedWindowState state;
	QFile f(YouTubeStateJsonPath());
	if (!f.open(QIODevice::ReadOnly)) {
		return state;
	}
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) {
		return state;
	}
	const auto o = doc.object();
	const auto x = o.value(u"x"_q).toInt(0);
	const auto y = o.value(u"y"_q).toInt(0);
	const auto w = o.value(u"w"_q).toInt(0);
	const auto h = o.value(u"h"_q).toInt(0);
	if (w >= kMinWidth && h >= kMinHeight) {
		state.geometry = QRect(x, y, w, h);
	}
	state.maximized = o.value(u"maximized"_q).toBool(false);
	state.zoom = std::clamp(o.value(u"zoom"_q).toInt(100), kZoomMin, kZoomMax);
	return state;
}

void SaveWindowState(const SavedWindowState &state) {
	QJsonObject o;
	if (state.geometry.isValid()
		&& state.geometry.width() >= kMinWidth
		&& state.geometry.height() >= kMinHeight) {
		o.insert(u"x"_q, state.geometry.x());
		o.insert(u"y"_q, state.geometry.y());
		o.insert(u"w"_q, state.geometry.width());
		o.insert(u"h"_q, state.geometry.height());
	}
	o.insert(u"maximized"_q, state.maximized);
	o.insert(u"zoom"_q, std::clamp(state.zoom, kZoomMin, kZoomMax));

	QSaveFile f(YouTubeStateJsonPath());
	if (f.open(QIODevice::WriteOnly)) {
		f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
		f.commit();
	}
}

[[nodiscard]] QRect ClampGeometryToScreens(
		const QRect &saved,
		QWidget *anchorWidget) {
	QScreen *targetScreen = nullptr;
	if (saved.isValid()) {
		for (auto *s : QGuiApplication::screens()) {
			if (s && s->availableGeometry().intersects(saved)) {
				targetScreen = s;
				break;
			}
		}
	}
	if (!targetScreen && anchorWidget) {
		targetScreen = anchorWidget->screen();
	}
	if (!targetScreen) {
		targetScreen = QGuiApplication::primaryScreen();
	}
	const auto avail = targetScreen
		? targetScreen->availableGeometry()
		: QRect(80, 60, 1280, 800);

	if (saved.isValid()
		&& saved.width() >= kMinWidth
		&& saved.height() >= kMinHeight) {
		const auto w = std::min(saved.width(), avail.width());
		const auto h = std::min(saved.height(), avail.height());
		const auto x = std::clamp(saved.x(), avail.left(), std::max(avail.left(), avail.right() - w + 1));
		const auto y = std::clamp(saved.y(), avail.top(), std::max(avail.top(), avail.bottom() - h + 1));
		return QRect(x, y, w, h);
	}

	const auto w = std::min(kDefaultWidth, std::max(kMinWidth, avail.width() - 80));
	const auto h = std::min(kDefaultHeight, std::max(kMinHeight, avail.height() - 80));
	QPoint center = avail.center();
	if (anchorWidget && anchorWidget->isVisible()) {
		center = anchorWidget->frameGeometry().center() + QPoint(36, 28);
	}
	const auto x = std::clamp(center.x() - w / 2, avail.left(), std::max(avail.left(), avail.right() - w + 1));
	const auto y = std::clamp(center.y() - h / 2, avail.top(), std::max(avail.top(), avail.bottom() - h + 1));
	return QRect(x, y, w, h);
}

class YouTubeWindow final {
public:
	explicit YouTubeWindow(QWidget *anchorWidget);
	~YouTubeWindow();

	void activate();
	void navigate(const QString &url);

private:
	void createWindow(QWidget *anchorWidget);
	void createToolbar();
	void createWebview();
	void layoutToolbar(int width);
	void layoutContent();
	void setVideoFullscreen(bool fullscreen);
	void toggleWindowFullscreen();
	void setZoom(int zoom);
	void adjustZoom(int delta);
	void updateWindowTitle();
	void showWebviewError();
	void showWebviewError(TextWithEntities text);
	void saveGeometryNow();
	void requestClose();

	std::unique_ptr<Ui::RpWindow> _window;
	Ui::RpWidget *_toolbar = nullptr;
	Ui::RpWidget *_container = nullptr;
	Ui::IconButton *_back = nullptr;
	Ui::IconButton *_forward = nullptr;
	ToolbarButton *_reload = nullptr;
	ToolbarButton *_home = nullptr;
	Ui::RpWidget *_titleWidget = nullptr;
	ToolbarButton *_googleBtn = nullptr;
	ToolbarButton *_zoomOut = nullptr;
	ToolbarButton *_zoomReset = nullptr;
	ToolbarButton *_zoomIn = nullptr;
	ToolbarButton *_openExternal = nullptr;

	std::unique_ptr<Webview::Window> _webview;
	QString _currentUrl = QString::fromLatin1(kYouTubeHomeUrl);
	QString _pageTitle = QStringLiteral("YouTube");
	bool _loading = false;
	bool _inVideoFullscreen = false;
	bool _wasMaximizedBeforeFs = false;
	bool _closing = false;
	QRect _normalGeometry;
	int _zoom = 100;
	rpl::lifetime _lifetime;
};

std::unique_ptr<YouTubeWindow> gYouTubeWindow;
bool gQuitHookInstalled = false;

YouTubeWindow::YouTubeWindow(QWidget *anchorWidget) {
	createWindow(anchorWidget);
	createWebview();
	if (_webview && _webview->widget()) {
		_webview->navigate(_currentUrl);
	}
}

YouTubeWindow::~YouTubeWindow() {
	_closing = true;
	saveGeometryNow();
	if (_window) {
		_window->hide();
	}
	base::take(_webview);
	_window = nullptr;
}

void YouTubeWindow::createWindow(QWidget *anchorWidget) {
	const auto saved = LoadWindowState();
	_zoom = saved.zoom;

	_window = std::make_unique<Ui::RpWindow>();
	const auto window = _window.get();
	window->setWindowIcon(CreateYouTubeAppIcon());
	window->setTitle(QStringLiteral("YouTube — Xenongram"));
	window->setMinimumSize({
		std::max(kMinWidth, st::windowMinWidth),
		std::max(kMinHeight, st::windowMinHeight),
	});

	const auto initialRect = ClampGeometryToScreens(saved.geometry, anchorWidget);
	_normalGeometry = initialRect;
	window->setGeometry(initialRect);

	createToolbar();

	_container = Ui::CreateChild<Ui::RpWidget>(window->body().get());
	_container->paintRequest() | rpl::on_next([=](QRect clip) {
		QPainter(_container).fillRect(clip, st::windowBg);
	}, _container->lifetime());
	_container->show();

	window->body()->sizeValue() | rpl::on_next([=](QSize) {
		layoutContent();
	}, _lifetime);

	style::PaletteChanged() | rpl::on_next([=] {
		if (_toolbar) {
			_toolbar->update();
		}
		if (_titleWidget) {
			_titleWidget->update();
		}
		if (_container) {
			_container->update();
		}
	}, _lifetime);

	base::qt_signal_producer(
		qApp,
		&QGuiApplication::focusWindowChanged
	) | rpl::filter([=](QWindow *focused) {
		const auto handle = window->window()->windowHandle();
		return _webview && handle && (focused == handle);
	}) | rpl::on_next([=] {
		if (_webview) {
			_webview->focus();
		}
	}, window->lifetime());

	window->geometryValue(
	) | rpl::distinct_until_changed(
	) | rpl::skip(1) | rpl::on_next([=](QRect rect) {
		if (!window->isFullScreen() && !window->isMaximized()
			&& rect.width() >= kMinWidth && rect.height() >= kMinHeight) {
			_normalGeometry = rect;
		}
		saveGeometryNow();
	}, window->lifetime());

	window->events() | rpl::on_next([=](not_null<QEvent*> e) {
		if (e->type() == QEvent::Close) {
			requestClose();
		} else if (e->type() == QEvent::KeyPress) {
			const auto key = static_cast<QKeyEvent*>(e.get());
			const auto command = Platform::IsMac()
				? Qt::MetaModifier
				: Qt::ControlModifier;
			if (key->key() == Qt::Key_F11) {
				toggleWindowFullscreen();
			} else if (key->key() == Qt::Key_F5) {
				if (_webview) {
					_webview->reload();
				}
			} else if ((key->modifiers() & Qt::AltModifier) && key->key() == Qt::Key_Left) {
				if (_webview) {
					_webview->eval("window.history.back();");
				}
			} else if ((key->modifiers() & Qt::AltModifier) && key->key() == Qt::Key_Right) {
				if (_webview) {
					_webview->eval("window.history.forward();");
				}
			} else if (key->modifiers() & command) {
				if (key->key() == Qt::Key_W) {
					requestClose();
				} else if (key->key() == Qt::Key_R) {
					if (_webview) {
						_webview->reload();
					}
				} else if (key->key() == Qt::Key_Plus || key->key() == Qt::Key_Equal) {
					adjustZoom(+kZoomStep);
				} else if (key->key() == Qt::Key_Minus) {
					adjustZoom(-kZoomStep);
				} else if (key->key() == Qt::Key_0) {
					setZoom(100);
				}
			}
		}
	}, window->lifetime());

	base::install_event_filter(window, qApp, [=](not_null<QEvent*> e) {
		if (e->type() != QEvent::ShortcutOverride || !window->isActiveWindow()) {
			return base::EventFilterResult::Continue;
		}
		const auto event = static_cast<QKeyEvent*>(e.get());
		const auto command = Platform::IsMac()
			? Qt::MetaModifier
			: Qt::ControlModifier;
		if (event->key() == Qt::Key_F11) {
			toggleWindowFullscreen();
			return base::EventFilterResult::Cancel;
		}
		if (event->key() == Qt::Key_F5) {
			if (_webview) {
				_webview->reload();
			}
			return base::EventFilterResult::Cancel;
		}
		if (event->modifiers() & Qt::AltModifier) {
			if (event->key() == Qt::Key_Left && _webview) {
				_webview->eval("window.history.back();");
				return base::EventFilterResult::Cancel;
			}
			if (event->key() == Qt::Key_Right && _webview) {
				_webview->eval("window.history.forward();");
				return base::EventFilterResult::Cancel;
			}
		}
		if (!(event->modifiers() & command)) {
			return base::EventFilterResult::Continue;
		}
		if (event->key() == Qt::Key_Plus || event->key() == Qt::Key_Equal) {
			adjustZoom(+kZoomStep);
			return base::EventFilterResult::Cancel;
		} else if (event->key() == Qt::Key_Minus) {
			adjustZoom(-kZoomStep);
			return base::EventFilterResult::Cancel;
		} else if (event->key() == Qt::Key_0) {
			setZoom(100);
			return base::EventFilterResult::Cancel;
		} else if (event->key() == Qt::Key_R) {
			if (_webview) {
				_webview->reload();
			}
			return base::EventFilterResult::Cancel;
		} else if (event->key() == Qt::Key_W) {
			requestClose();
			return base::EventFilterResult::Cancel;
		}
		return base::EventFilterResult::Continue;
	});

	if (saved.maximized) {
		window->showMaximized();
	} else {
		window->show();
	}
	layoutContent();
}

void YouTubeWindow::createToolbar() {
	const auto body = _window->body().get();
	_toolbar = Ui::CreateChild<Ui::RpWidget>(body);
	_toolbar->paintRequest() | rpl::on_next([=](QRect clip) {
		QPainter p(_toolbar);
		p.fillRect(clip, st::windowBg);
		// Subtle bottom divider hairline + red YouTube loading indicator while navigating.
		const auto h = _toolbar->height();
		const auto w = _toolbar->width();
		p.fillRect(0, h - 1, w, 1, st::shadowFg);
		if (_loading) {
			p.fillRect(0, h - 2, w, 2, QColor(255, 0, 51, 210));
		}
	}, _toolbar->lifetime());

	_back = Ui::CreateChild<Ui::IconButton>(_toolbar, st::ivBack);
	_back->setToolTip(QStringLiteral("Назад (Alt+←)"));
	_back->setClickedCallback([=] {
		if (_webview) {
			_webview->eval("window.history.back();");
		}
	});
	_back->setDisabled(true);

	_forward = Ui::CreateChild<Ui::IconButton>(_toolbar, st::ivForward);
	_forward->setToolTip(QStringLiteral("Вперёд (Alt+→)"));
	_forward->setClickedCallback([=] {
		if (_webview) {
			_webview->eval("window.history.forward();");
		}
	});
	_forward->setDisabled(true);

	_reload = Ui::CreateChild<ToolbarButton>(
		_toolbar,
		[](QPainter &p, QRect r, bool over, bool down, bool disabled) {
			PainterHighQualityEnabler hq(p);
			if (over || down) {
				auto bg = st::windowBgOver->c;
				if (down) {
					bg.setAlpha(std::min(255, bg.alpha() + 30));
				}
				p.setPen(Qt::NoPen);
				p.setBrush(bg);
				p.drawRoundedRect(r.adjusted(2, 2, -2, -2), 8, 8);
			}
			const auto fg = disabled ? st::windowSubTextFg->c : st::windowFg->c;
			QPen pen(fg, 1.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
			const auto arcRect = QRectF(r.center().x() - 7.0, r.center().y() - 7.0, 14.0, 14.0);
			p.drawArc(arcRect, 35 * 16, 295 * 16);
			// Arrow head at top-right of the arc.
			const QPointF tip(arcRect.right() - 1.2, arcRect.top() + 3.2);
			QPainterPath arrow;
			arrow.moveTo(tip.x() - 4.2, tip.y() - 0.8);
			arrow.lineTo(tip.x() + 0.4, tip.y() + 0.3);
			arrow.lineTo(tip.x() - 0.6, tip.y() - 4.2);
			p.drawPath(arrow);
		});
	_reload->resize(36, 36);
	_reload->setToolTip(QStringLiteral("Обновить (Ctrl+R)"));
	_reload->setClickedCallback([=] {
		if (_webview) {
			_webview->reload();
		}
	});

	_home = Ui::CreateChild<ToolbarButton>(
		_toolbar,
		[](QPainter &p, QRect r, bool over, bool down, bool) {
			PainterHighQualityEnabler hq(p);
			if (over || down) {
				auto bg = st::windowBgOver->c;
				if (down) {
					bg.setAlpha(std::min(255, bg.alpha() + 30));
				}
				p.setPen(Qt::NoPen);
				p.setBrush(bg);
				p.drawRoundedRect(r.adjusted(1, 2, -1, -2), 9, 9);
			}
			PaintYouTubeBadge(p, QRectF(r.left() + 8, r.center().y() - 9.0, 25.0, 18.0));
			QFont f = p.font();
			f.setPixelSize(14);
			f.setWeight(QFont::DemiBold);
			p.setFont(f);
			p.setPen(st::windowFg->c);
			p.drawText(
				QRect(r.left() + 39, r.top(), r.width() - 44, r.height()),
				Qt::AlignVCenter | Qt::AlignLeft,
				QStringLiteral("YouTube"));
		});
	_home->resize(108, 36);
	_home->setToolTip(QStringLiteral("Главная YouTube"));
	_home->setClickedCallback([=] {
		navigate(QString::fromLatin1(kYouTubeHomeUrl));
	});

	_titleWidget = Ui::CreateChild<Ui::RpWidget>(_toolbar);
	_titleWidget->setAttribute(Qt::WA_TransparentForMouseEvents);
	_titleWidget->paintRequest() | rpl::on_next([=] {
		QPainter p(_titleWidget);
		QFont f = p.font();
		f.setPixelSize(13);
		f.setWeight(QFont::Medium);
		p.setFont(f);
		const auto fm = QFontMetrics(f);
		const auto display = _pageTitle.isEmpty()
			? QStringLiteral("YouTube")
			: _pageTitle;
		const auto elided = fm.elidedText(
			display,
			Qt::ElideRight,
			std::max(0, _titleWidget->width() - 8));
		p.setPen(st::windowSubTextFg->c);
		p.drawText(
			_titleWidget->rect().adjusted(4, 0, -4, 0),
			Qt::AlignVCenter | Qt::AlignLeft,
			elided);
	}, _titleWidget->lifetime());

	_googleBtn = Ui::CreateChild<ToolbarButton>(
		_toolbar,
		[](QPainter &p, QRect r, bool over, bool down, bool) {
			PainterHighQualityEnabler hq(p);
			const auto dark = Theme::IsDarkPalette();
			auto bg = dark ? QColor(255, 255, 255, over ? 30 : 18) : QColor(0, 0, 0, over ? 22 : 12);
			if (down) {
				bg.setAlpha(std::min(255, bg.alpha() + 20));
			}
			const auto pill = QRectF(r).adjusted(1.5, 4.0, -1.5, -4.0);
			p.setPen(QPen(dark ? QColor(255, 255, 255, 36) : QColor(0, 0, 0, 26), 1.0));
			p.setBrush(bg);
			p.drawRoundedRect(pill, pill.height() * 0.5, pill.height() * 0.5);

			// Colorful Google "G" dot emblem + label.
			const auto cx = pill.left() + 14.0;
			const auto cy = pill.center().y();
			const auto rad = 5.5;
			p.setPen(QPen(QColor(66, 133, 244), 2.1, Qt::SolidLine, Qt::RoundCap));
			p.drawArc(QRectF(cx - rad, cy - rad, rad * 2, rad * 2), -15 * 16, 80 * 16);
			p.setPen(QPen(QColor(234, 67, 53), 2.1, Qt::SolidLine, Qt::RoundCap));
			p.drawArc(QRectF(cx - rad, cy - rad, rad * 2, rad * 2), 65 * 16, 90 * 16);
			p.setPen(QPen(QColor(251, 188, 5), 2.1, Qt::SolidLine, Qt::RoundCap));
			p.drawArc(QRectF(cx - rad, cy - rad, rad * 2, rad * 2), 155 * 16, 75 * 16);
			p.setPen(QPen(QColor(52, 168, 83), 2.1, Qt::SolidLine, Qt::RoundCap));
			p.drawArc(QRectF(cx - rad, cy - rad, rad * 2, rad * 2), 230 * 16, 115 * 16);
			p.setPen(QPen(QColor(66, 133, 244), 2.0, Qt::SolidLine, Qt::RoundCap));
			p.drawLine(QPointF(cx, cy), QPointF(cx + rad, cy));

			QFont f = p.font();
			f.setPixelSize(12);
			f.setWeight(QFont::DemiBold);
			p.setFont(f);
			p.setPen(st::windowFg->c);
			const auto label = (r.width() >= 82)
				? QStringLiteral("Google")
				: QStringLiteral("Вход");
			p.drawText(
				QRectF(pill.left() + 25.0, pill.top(), pill.width() - 33.0, pill.height()),
				Qt::AlignVCenter | Qt::AlignLeft,
				label);
		});
	_googleBtn->resize(92, 36);
	_googleBtn->setToolTip(QStringLiteral("Войти / переключить аккаунт Google"));
	_googleBtn->setClickedCallback([=] {
		navigate(QString::fromLatin1(kGoogleSignInUrl));
	});

	const auto makeSmallBtn = [&](const QString &glyph, const QString &tip, int w, Fn<void()> onClick) {
		auto *btn = Ui::CreateChild<ToolbarButton>(
			_toolbar,
			[glyph](QPainter &p, QRect r, bool over, bool down, bool) {
				PainterHighQualityEnabler hq(p);
				if (over || down) {
					auto bg = st::windowBgOver->c;
					if (down) {
						bg.setAlpha(std::min(255, bg.alpha() + 30));
					}
					p.setPen(Qt::NoPen);
					p.setBrush(bg);
					p.drawRoundedRect(r.adjusted(1, 3, -1, -3), 8, 8);
				}
				QFont f = p.font();
				f.setPixelSize(glyph.size() > 2 ? 11 : 15);
				f.setWeight(glyph.size() > 2 ? QFont::Medium : QFont::DemiBold);
				p.setFont(f);
				p.setPen(glyph.size() > 2 ? st::windowSubTextFg->c : st::windowFg->c);
				p.drawText(r, Qt::AlignCenter, glyph);
			});
		btn->resize(w, 36);
		btn->setToolTip(tip);
		btn->setClickedCallback(std::move(onClick));
		return btn;
	};

	_zoomOut = makeSmallBtn(
		QStringLiteral("−"),
		QStringLiteral("Уменьшить масштаб (Ctrl+−)"),
		28,
		[=] { adjustZoom(-kZoomStep); });

	_zoomReset = Ui::CreateChild<ToolbarButton>(
		_toolbar,
		[=](QPainter &p, QRect r, bool over, bool down, bool) {
			PainterHighQualityEnabler hq(p);
			if (over || down) {
				auto bg = st::windowBgOver->c;
				if (down) {
					bg.setAlpha(std::min(255, bg.alpha() + 30));
				}
				p.setPen(Qt::NoPen);
				p.setBrush(bg);
				p.drawRoundedRect(r.adjusted(1, 4, -1, -4), 7, 7);
			}
			QFont f = p.font();
			f.setPixelSize(11);
			f.setWeight(QFont::Medium);
			p.setFont(f);
			p.setPen(st::windowSubTextFg->c);
			p.drawText(r, Qt::AlignCenter, QString::number(_zoom) + QChar('%'));
		});
	_zoomReset->resize(44, 36);
	_zoomReset->setToolTip(QStringLiteral("Сбросить масштаб (Ctrl+0)"));
	_zoomReset->setClickedCallback([=] { setZoom(100); });

	_zoomIn = makeSmallBtn(
		QStringLiteral("+"),
		QStringLiteral("Увеличить масштаб (Ctrl++)"),
		28,
		[=] { adjustZoom(+kZoomStep); });

	_openExternal = makeSmallBtn(
		QStringLiteral("↗"),
		QStringLiteral("Открыть текущую страницу в браузере"),
		32,
		[=] {
			const auto target = _currentUrl.isEmpty()
				? QString::fromLatin1(kYouTubeHomeUrl)
				: _currentUrl;
			File::OpenUrl(target);
		});

	_toolbar->show();
}

void YouTubeWindow::layoutToolbar(int width) {
	if (!_toolbar) {
		return;
	}
	_toolbar->setGeometry(0, 0, width, kToolbarHeight);
	const auto cy = [&](QWidget *w) {
		return (kToolbarHeight - w->height()) / 2;
	};

	auto left = 4;
	if (_back) {
		_back->moveToLeft(left, (kToolbarHeight - _back->height()) / 2, width);
		left += _back->width() - 6;
	}
	if (_forward) {
		_forward->moveToLeft(left, (kToolbarHeight - _forward->height()) / 2, width);
		left += _forward->width() - 2;
	}
	if (_reload) {
		_reload->moveToLeft(left, cy(_reload), width);
		left += _reload->width() + 4;
	}
	if (_home) {
		_home->moveToLeft(left, cy(_home), width);
		left += _home->width() + 8;
	}

	auto right = width - 8;
	if (_openExternal) {
		right -= _openExternal->width();
		_openExternal->moveToLeft(right, cy(_openExternal), width);
		right -= 4;
	}
	const auto showZoom = (width >= 720);
	if (_zoomIn) {
		_zoomIn->setVisible(showZoom);
		if (showZoom) {
			right -= _zoomIn->width();
			_zoomIn->moveToLeft(right, cy(_zoomIn), width);
		}
	}
	if (_zoomReset) {
		_zoomReset->setVisible(showZoom);
		if (showZoom) {
			right -= _zoomReset->width();
			_zoomReset->moveToLeft(right, cy(_zoomReset), width);
		}
	}
	if (_zoomOut) {
		_zoomOut->setVisible(showZoom);
		if (showZoom) {
			right -= _zoomOut->width();
			_zoomOut->moveToLeft(right, cy(_zoomOut), width);
			right -= 8;
		}
	}
	if (_googleBtn) {
		const auto gw = (width >= 640) ? 92 : 68;
		_googleBtn->resize(gw, 36);
		right -= gw;
		_googleBtn->moveToLeft(right, cy(_googleBtn), width);
		right -= 8;
	}

	if (_titleWidget) {
		const auto titleW = std::max(0, right - left);
		_titleWidget->setGeometry(left, 0, titleW, kToolbarHeight);
		_titleWidget->setVisible(titleW >= 60);
	}
}

void YouTubeWindow::layoutContent() {
	if (!_window || !_container) {
		return;
	}
	const auto size = _window->body()->size();
	const auto toolbarH = (_toolbar && !_inVideoFullscreen) ? kToolbarHeight : 0;
	if (_toolbar) {
		_toolbar->setVisible(!_inVideoFullscreen);
		if (!_inVideoFullscreen) {
			layoutToolbar(size.width());
		}
	}
	_container->setGeometry(0, toolbarH, size.width(), std::max(0, size.height() - toolbarH));
	if (_webview) {
		if (const auto w = _webview->widget()) {
			w->setGeometry(_container->rect());
		}
	}
}

void YouTubeWindow::createWebview() {
	Expects(!_webview);
	const auto window = _window.get();

	_webview = std::make_unique<Webview::Window>(
		_container,
		Webview::WindowConfig{
			.opaqueBg = st::windowBg->c,
			.storageId = Webview::StorageId{
				.path = YouTubeStoragePath(),
				.token = Webview::LegacyStorageIdToken(),
			},
			.safe = false,
			.allowThirdPartyCookies = true,
		});
	const auto raw = _webview.get();

	window->lifetime().add([=] {
		base::take(_webview);
	});

	const auto widget = raw->widget();
	if (!widget) {
		base::take(_webview);
		showWebviewError();
		return;
	}

	QObject::connect(widget, &QObject::destroyed, [=] {
		if (!_webview || _closing) {
			return;
		}
		crl::on_main(window, [=] {
			showWebviewError({ QStringLiteral("WebView процесс YouTube неожиданно завершился. Закройте и откройте окно заново.") });
		});
		base::take(_webview);
	});

	_container->sizeValue() | rpl::on_next([=](QSize size) {
		if (const auto w = raw->widget()) {
			w->setGeometry(QRect(QPoint(), size));
		}
	}, _container->lifetime());
	widget->setGeometry(_container->rect());
	widget->show();

	if (const auto zc = raw->zoomController()) {
		zc->zoomValue() | rpl::on_next([=](int value) {
			if (value > 0) {
				_zoom = std::clamp(value, kZoomMin, kZoomMax);
				if (_zoomReset) {
					_zoomReset->update();
				}
			}
		}, _webview->lifetime());
		zc->setZoom(_zoom);
	}

	raw->setNavigationPolicyHandler([=](const QString &uri, bool newWindow) {
		const auto parsed = QUrl(uri);
		if (!IsAllowedInWindowScheme(parsed.scheme())) {
			return false;
		}
		if (!newWindow) {
			return true;
		}
		// Keep Google Sign-In OAuth popups & YouTube links inside the persistent session window.
		if (IsGoogleOrYouTubeHost(parsed.host())) {
			crl::on_main(window, [=] {
				if (_webview) {
					_webview->navigate(uri);
				}
			});
			return false;
		}
		// Open external links from descriptions/channels in the system browser.
		crl::on_main(window, [=] {
			File::OpenUrl(uri);
		});
		return false;
	});

	raw->setNavigationStartHandler([=] {
		_loading = true;
		if (_toolbar) {
			_toolbar->update();
		}
	});

	raw->setNavigationDoneHandler([=](bool) {
		_loading = false;
		if (_toolbar) {
			_toolbar->update();
		}
	});

	raw->setFullscreenChangedHandler([=](bool fullscreen) {
		setVideoFullscreen(fullscreen);
	});

	raw->setMessageHandler([=](const QJsonDocument &doc) {
		if (!doc.isObject()) {
			return;
		}
		const auto obj = doc.object();
		if (obj.value(u"type"_q).toString() == u"xg_yt_fs"_q) {
			const auto active = obj.value(u"active"_q).toBool(false);
			crl::on_main(window, [=] {
				setVideoFullscreen(active);
			});
		}
	});

	raw->setPermissionHandler([](
			Webview::PermissionType type,
			std::function<void(bool)> result) {
		if (!result) {
			return;
		}
		// Allow voice search microphone on YouTube if requested; deny geolocation/camera by default.
		result(type == Webview::PermissionType::Microphone);
	});

	raw->navigationHistoryState() | rpl::on_next([=](Webview::NavigationHistoryState state) {
		if (_back) {
			_back->setDisabled(!state.canGoBack);
		}
		if (_forward) {
			_forward->setDisabled(!state.canGoForward);
		}
		const auto url = QString::fromStdString(state.url);
		if (!url.isEmpty() && url != u"about:blank"_q) {
			_currentUrl = url;
		}
		const auto title = QString::fromStdString(state.title).trimmed();
		if (!title.isEmpty()) {
			_pageTitle = title;
		}
		updateWindowTitle();
		if (_titleWidget) {
			_titleWidget->update();
		}
	}, _webview->lifetime());

	raw->init(BuildYouTubeOptimizerScript(Theme::IsDarkPalette()));
}

void YouTubeWindow::setVideoFullscreen(bool fullscreen) {
	if (!_window || _inVideoFullscreen == fullscreen) {
		return;
	}
	_inVideoFullscreen = fullscreen;
	if (fullscreen) {
		_wasMaximizedBeforeFs = _window->isMaximized();
		if (!_window->isMaximized() && !_window->isFullScreen()) {
			_normalGeometry = _window->geometry();
		}
		_window->showFullScreen();
	} else {
		if (_wasMaximizedBeforeFs) {
			_window->showMaximized();
		} else {
			_window->showNormal();
			if (_normalGeometry.isValid()) {
				_window->setGeometry(_normalGeometry);
			}
		}
	}
	layoutContent();
}

void YouTubeWindow::toggleWindowFullscreen() {
	if (!_window) {
		return;
	}
	const auto target = !(_inVideoFullscreen || _window->isFullScreen());
	if (!target && _webview) {
		_webview->eval(
			"if (document.fullscreenElement) { document.exitFullscreen().catch(()=>{}); }"
			" else if (document.webkitFullscreenElement) { document.webkitExitFullscreen(); }");
	}
	setVideoFullscreen(target);
}

void YouTubeWindow::setZoom(int zoom) {
	_zoom = std::clamp(zoom, kZoomMin, kZoomMax);
	if (_webview) {
		if (const auto zc = _webview->zoomController()) {
			zc->setZoom(_zoom);
		}
	}
	if (_zoomReset) {
		_zoomReset->update();
	}
	saveGeometryNow();
}

void YouTubeWindow::adjustZoom(int delta) {
	setZoom(_zoom + delta);
}

void YouTubeWindow::updateWindowTitle() {
	if (!_window) {
		return;
	}
	if (_pageTitle.isEmpty() || _pageTitle == u"YouTube"_q) {
		_window->setTitle(QStringLiteral("YouTube — Xenongram"));
	} else {
		_window->setTitle(_pageTitle);
	}
}

void YouTubeWindow::activate() {
	if (!_window) {
		return;
	}
	if (_window->isMinimized()) {
		_window->showNormal();
	} else if (_window->isHidden()) {
		_window->show();
	}
	_window->raise();
	_window->activateWindow();
	_window->setFocus();
	if (_webview) {
		_webview->focus();
	}
}

void YouTubeWindow::navigate(const QString &url) {
	_currentUrl = url;
	if (_webview && _webview->widget()) {
		_webview->navigate(url);
		_webview->focus();
	}
}

void YouTubeWindow::showWebviewError() {
	const auto available = Webview::Availability();
	if (available.error != Webview::Available::Error::None) {
		showWebviewError(Ui::BotWebView::ErrorText(available));
	} else {
		showWebviewError({ QStringLiteral("Не удалось инициализировать встроенный WebView (WebKitGTK).") });
	}
}

void YouTubeWindow::showWebviewError(TextWithEntities text) {
	if (!_container) {
		return;
	}
	const auto wrap = Ui::CreateChild<Ui::RpWidget>(_container);
	const auto error = Ui::CreateChild<Ui::PaddingWrap<Ui::FlatLabel>>(
		wrap,
		object_ptr<Ui::FlatLabel>(
			wrap,
			rpl::single(std::move(text)),
			st::paymentsCriticalError),
		st::paymentsCriticalErrorPadding);
	error->entity()->setClickHandlerFilter([=](
			const ClickHandlerPtr &handler,
			Qt::MouseButton) {
		const auto entity = handler->getTextEntity();
		if (entity.type != EntityType::CustomUrl) {
			return true;
		}
		File::OpenUrl(entity.data);
		return false;
	});
	_container->sizeValue() | rpl::on_next([=](QSize size) {
		wrap->setGeometry(QRect(QPoint(), size));
		error->resizeToWidth(size.width());
		error->moveToLeft(0, std::max(0, (size.height() - error->height()) / 2));
	}, wrap->lifetime());
	wrap->show();
}

void YouTubeWindow::saveGeometryNow() {
	if (!_window) {
		return;
	}
	SavedWindowState state;
	state.geometry = _normalGeometry.isValid() ? _normalGeometry : _window->geometry();
	state.maximized = _window->isMaximized() || (_inVideoFullscreen && _wasMaximizedBeforeFs);
	state.zoom = _zoom;
	SaveWindowState(state);
}

void YouTubeWindow::requestClose() {
	if (_closing) {
		return;
	}
	_closing = true;
	saveGeometryNow();
	const auto destroyLater = [] {
		crl::on_main([] {
			gYouTubeWindow.reset();
		});
	};
	if (Webview::InsideBlockingPopup()) {
		Webview::RunWhenBlockingPopupFinished(destroyLater);
	} else {
		destroyLater();
	}
}

} // namespace

void ShowYouTubeWindow(Window::SessionController *controller) {
	if (!gQuitHookInstalled && qApp) {
		gQuitHookInstalled = true;
		QObject::connect(qApp, &QCoreApplication::aboutToQuit, [] {
			gYouTubeWindow.reset();
		});
	}
	if (gYouTubeWindow) {
		gYouTubeWindow->activate();
		return;
	}
	QWidget *anchor = nullptr;
	if (controller) {
		anchor = controller->window().widget().get();
	}
	gYouTubeWindow = std::make_unique<YouTubeWindow>(anchor);
	gYouTubeWindow->activate();
}

void CloseYouTubeWindow() {
	gYouTubeWindow.reset();
}

void AttachYouTubeLogoIcon(
		not_null<Ui::AbstractButton*> button,
		const style::SettingsButton &st) {
	const auto icon = Ui::CreateChild<Ui::RpWidget>(button.get());
	icon->setAttribute(Qt::WA_TransparentForMouseEvents);
	icon->resize(24, 24);
	icon->paintRequest() | rpl::on_next([=] {
		QPainter p(icon);
		PaintYouTubeBadge(p, QRectF(0.5, 3.0, 23.0, 18.0));
	}, icon->lifetime());
	button->sizeValue() | rpl::on_next([=, left = st.iconLeft](QSize size) {
		icon->moveToLeft(
			left,
			(size.height() - icon->height()) / 2,
			size.width());
	}, icon->lifetime());
	icon->show();
}

} // namespace Xenongram
