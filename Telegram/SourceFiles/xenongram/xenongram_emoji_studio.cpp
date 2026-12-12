/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_emoji_studio.h"

#include "apiwrap.h"
#include "boxes/abstract_box.h"
#include "core/file_utilities.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_session.h"
#include "data/stickers/data_stickers.h"
#include "data/stickers/data_stickers_set.h"
#include "lottie/details/lottie_frame_provider.h"
#include "lottie/details/lottie_frame_provider_direct.h"
#include "lottie/lottie_animation.h"
#include "lottie/lottie_common.h"
#include "lottie/lottie_single_player.h"
#include "main/main_session.h"
#include "mainwindow.h"
#include "ui/boxes/confirm_box.h"
#include "ui/image/image.h"
#include "ui/layers/box_content.h"
#include "ui/style/style_core_scale.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "xenongram/xenongram_box_chrome.h"
#include "xenongram/xenongram_color_picker.h"
#include "xenongram/xenongram_emoji_overrides.h"
#include "xenongram/xenongram_lottie_editor.h"
#include "xenongram/xenongram_pack_creator.h"
#include "xenongram/xenongram_ram_optimizer.h"
#include "xenongram/xenongram_theme.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QSignalBlocker>
#include <QtCore/QStandardPaths>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QVariant>
#include <QtGui/QFont>
#include <QtGui/QFontDatabase>
#include <QtGui/QFontMetrics>
#include <QtGui/QGuiApplication>
#include <QtGui/QIcon>
#include <QtGui/QImage>
#include <QtGui/QKeySequence>
#include <QtGui/QLinearGradient>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPaintEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QPixmap>
#include <QtGui/QRadialGradient>
#include <QtGui/QShortcut>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMenu>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStyle>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <rpl/lifetime.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace Xenongram {
namespace {

constexpr int kMaxUndoHistory = 40;
constexpr int kPreviewRenderBox = 512;
constexpr int kHitProbeBox = 160;
constexpr int kMaxBBoxCacheEntries = 256;

void EnsureStudioFontsRegistered() {
	static const bool registered = [] {
		const char *kBundled[] = {
			":/gui/fonts/OpenSans-Regular.ttf",
			":/gui/fonts/OpenSans-SemiBold.ttf",
			":/gui/fonts/OpenSans-Italic.ttf",
			":/gui/fonts/OpenSans-SemiBoldItalic.ttf",
			":/gui/fonts/Vazirmatn-UI-NL-Regular.ttf",
			":/gui/fonts/Vazirmatn-UI-NL-SemiBold.ttf",
		};
		for (const char *res : kBundled) {
			QFontDatabase::addApplicationFont(QString::fromLatin1(res));
		}
		return true;
	}();
	(void)registered;
}

[[nodiscard]] QStringList CuratedFontFamilies() {
	EnsureStudioFontsRegistered();
	static const QStringList kPreferred = {
		QStringLiteral("Open Sans"),
		QStringLiteral("Vazirmatn UI NL"),
		QStringLiteral("Inter"),
		QStringLiteral("Montserrat"),
		QStringLiteral("Rubik"),
		QStringLiteral("Roboto"),
		QStringLiteral("Oswald"),
		QStringLiteral("Bebas Neue"),
		QStringLiteral("Poppins"),
		QStringLiteral("Raleway"),
		QStringLiteral("Comfortaa"),
		QStringLiteral("Caveat"),
		QStringLiteral("Lobster"),
		QStringLiteral("Pacifico"),
		QStringLiteral("Playfair Display"),
		QStringLiteral("Merriweather"),
		QStringLiteral("Press Start 2P"),
		QStringLiteral("Source Sans 3"),
		QStringLiteral("Source Serif 4"),
		QStringLiteral("Noto Sans"),
		QStringLiteral("Noto Serif"),
		QStringLiteral("Noto Sans Mono"),
		QStringLiteral("Ubuntu"),
		QStringLiteral("Ubuntu Mono"),
		QStringLiteral("DejaVu Sans"),
		QStringLiteral("DejaVu Serif"),
		QStringLiteral("DejaVu Sans Mono"),
		QStringLiteral("Liberation Sans"),
		QStringLiteral("Liberation Serif"),
		QStringLiteral("Liberation Mono"),
		QStringLiteral("JetBrains Mono"),
		QStringLiteral("Fira Sans"),
		QStringLiteral("Fira Code"),
		QStringLiteral("Cascadia Code"),
		QStringLiteral("PT Sans"),
		QStringLiteral("PT Serif"),
		QStringLiteral("PT Mono"),
		QStringLiteral("Cantarell"),
		QStringLiteral("Impact"),
		QStringLiteral("Georgia"),
		QStringLiteral("Arial"),
		QStringLiteral("Times New Roman"),
		QStringLiteral("Courier New"),
	};
	const QStringList allFamilies = QFontDatabase::families();
	auto isUsable = [](const QString &fam) {
		if (fam.isEmpty() || fam.startsWith(QLatin1Char('.'))) {
			return false;
		}
		if (!QFontDatabase::isScalable(fam)) {
			return false;
		}
		const QString lower = fam.toLower();
		return !lower.contains(QStringLiteral("emoji"))
			&& !lower.contains(QStringLiteral("dingbat"))
			&& !lower.contains(QStringLiteral("symbol"))
			&& !lower.contains(QStringLiteral("webdings"))
			&& !lower.contains(QStringLiteral("wingdings"))
			&& !lower.contains(QStringLiteral("math"));
	};

	QStringList out;
	for (const QString &pref : kPreferred) {
		for (const QString &fam : allFamilies) {
			if (fam.compare(pref, Qt::CaseInsensitive) == 0 && isUsable(fam) && !out.contains(fam)) {
				out.push_back(fam);
			}
		}
	}
	QStringList rest;
	for (const QString &fam : allFamilies) {
		if (out.contains(fam) || !isUsable(fam)) {
			continue;
		}
		const auto systems = QFontDatabase::writingSystems(fam);
		if (systems.contains(QFontDatabase::Cyrillic)
			|| systems.contains(QFontDatabase::Latin)
			|| systems.contains(QFontDatabase::Any)) {
			rest.push_back(fam);
		}
	}
	rest.sort(Qt::CaseInsensitive);
	out.append(rest);
	if (out.isEmpty()) {
		out = allFamilies;
	}
	return out;
}

void StyleDarkCombo(QComboBox *combo) {
	if (!combo) {
		return;
	}
	ApplyObsidianDarkPalette(combo);
	if (auto *v = combo->view()) {
		ApplyObsidianDarkPalette(v);
	}
}

[[nodiscard]] QRectF ComputeTightAlphaNormRect(const QImage &raw) {
	if (raw.isNull() || raw.width() <= 0 || raw.height() <= 0) {
		return QRectF();
	}
	const QImage img = (raw.format() == QImage::Format_ARGB32_Premultiplied)
		? raw
		: raw.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const int w = img.width();
	const int h = img.height();
	int minX = w;
	int minY = h;
	int maxX = -1;
	int maxY = -1;
	for (int y = 0; y < h; ++y) {
		const auto *line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
		for (int x = 0; x < w; ++x) {
			if (qAlpha(line[x]) >= 12) {
				if (x < minX) minX = x;
				if (x > maxX) maxX = x;
				if (y < minY) minY = y;
				if (y > maxY) maxY = y;
			}
		}
	}
	if (maxX < minX || maxY < minY) {
		return QRectF();
	}
	return QRectF(
		qreal(minX) / qreal(w),
		qreal(minY) / qreal(h),
		qreal(maxX - minX + 1) / qreal(w),
		qreal(maxY - minY + 1) / qreal(h));
}

[[nodiscard]] bool HitTestProbePixel(const QImage &raw, qreal nx, qreal ny) {
	if (raw.isNull() || raw.width() <= 0 || raw.height() <= 0) {
		return false;
	}
	const QImage img = (raw.format() == QImage::Format_ARGB32_Premultiplied)
		? raw
		: raw.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const int w = img.width();
	const int h = img.height();
	const int cx = std::clamp(int(std::floor(nx * w)), 0, w - 1);
	const int cy = std::clamp(int(std::floor(ny * h)), 0, h - 1);
	for (int dy = -2; dy <= 2; ++dy) {
		const int y = cy + dy;
		if (y < 0 || y >= h) {
			continue;
		}
		const auto *line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
		for (int dx = -2; dx <= 2; ++dx) {
			const int x = cx + dx;
			if (x >= 0 && x < w && qAlpha(line[x]) >= 14) {
				return true;
			}
		}
	}
	return false;
}

class LayerRowWidget final : public QWidget {
public:
	LayerRowWidget(
		QListWidget *list,
		QListWidgetItem *item,
		bool checked,
		const QString &labelText,
		const QString &tooltipText,
		bool hasParent,
		bool inSoloPreview,
		std::function<void(bool)> onToggleVisible,
		std::function<void()> onTogglePreview,
		std::function<void(const QPoint &globalPos)> onContextMenu,
		QWidget *parent = nullptr)
	: QWidget(parent)
	, _list(list)
	, _item(item)
	, _onContextMenu(std::move(onContextMenu)) {
		setAutoFillBackground(false);
		setToolTip(tooltipText);
		auto *row = new QHBoxLayout(this);
		row->setContentsMargins(6, 2, 6, 2);
		row->setSpacing(6);

		auto *chk = new QCheckBox(this);
		chk->setChecked(checked);
		chk->setToolTip(QStringLiteral("Показать / скрыть слой"));
		QObject::connect(chk, &QCheckBox::toggled, this, std::move(onToggleVisible));
		row->addWidget(chk, 0);

		auto *lbl = new QLabel(labelText, this);
		lbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
		lbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		const bool dark = Xenongram::Theme::IsDarkPalette();
		const auto pal = Xenongram::Theme::ActiveAccentPalette();
		lbl->setStyleSheet(hasParent
			? QStringLiteral("color: %1; background: transparent; font-size: 11.5px; font-weight: 600;")
				.arg((dark ? pal.bright : pal.deep).name(QColor::HexRgb))
			: QStringLiteral("color: %1; background: transparent; font-size: 11.5px;")
				.arg(dark ? QStringLiteral("#EAEAF2") : QStringLiteral("#181922")));
		row->addWidget(lbl, 1);

		auto *pvBtn = new QPushButton(
			inSoloPreview ? QStringLiteral("Выйти") : QStringLiteral("Превью"),
			this);
		pvBtn->setCursor(Qt::PointingHandCursor);
		pvBtn->setFixedHeight(22);
		pvBtn->setMinimumWidth(58);
		pvBtn->setToolTip(inSoloPreview
			? QStringLiteral("Вернуться к полному виду эмодзи")
			: QStringLiteral("Открыть превью только этого слоя"));
		pvBtn->setStyleSheet(inSoloPreview
			? QStringLiteral("padding: 1px 8px; font-size: 10.5px; font-weight: 700; background: %1; border: 1px solid %2; color: %3; border-radius: 6px;")
				.arg(pal.primary.name(QColor::HexRgb), pal.bright.name(QColor::HexRgb), pal.textOnAccent.name(QColor::HexRgb))
			: QStringLiteral("padding: 1px 8px; font-size: 10.5px; background: %1; color: %2; border: 1px solid %3; border-radius: 6px;")
				.arg(
					dark ? QStringLiteral("rgba(34, 38, 52, 210)") : QStringLiteral("rgba(232, 237, 248, 220)"),
					dark ? QStringLiteral("#D4D9EC") : QStringLiteral("#232738"),
					dark ? QStringLiteral("rgba(255, 255, 255, 36)") : QStringLiteral("rgba(18, 28, 48, 42)")));
		QObject::connect(pvBtn, &QPushButton::clicked, this, [this, fn = std::move(onTogglePreview)] {
			if (_list && _item) {
				_list->setCurrentItem(_item);
			}
			fn();
		});
		row->addWidget(pvBtn, 0);
	}

protected:
	void mousePressEvent(QMouseEvent *event) override {
		if (_list && _item) {
			_list->setCurrentItem(_item);
		}
		if (event->button() == Qt::RightButton) {
			if (_onContextMenu) {
				_onContextMenu(event->globalPosition().toPoint());
			}
			event->accept();
			return;
		}
		if (event->button() == Qt::LeftButton) {
			event->accept();
			return;
		}
		QWidget::mousePressEvent(event);
	}

	void contextMenuEvent(QContextMenuEvent *event) override {
		if (_list && _item) {
			_list->setCurrentItem(_item);
		}
		if (_onContextMenu) {
			_onContextMenu(event->globalPos());
			event->accept();
			return;
		}
		QWidget::contextMenuEvent(event);
	}

private:
	QListWidget *_list = nullptr;
	QListWidgetItem *_item = nullptr;
	std::function<void(const QPoint &)> _onContextMenu;
};

class LottiePreviewCanvas final : public QWidget {
public:
	explicit LottiePreviewCanvas(QWidget *parent = nullptr)
	: QWidget(parent)
	, _renderer(Lottie::MakeFrameRenderer()) {
		setMinimumSize(320, 320);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
		setMouseTracking(true);
	}

	std::function<void(int currentFrame, int totalFrames)> onFrameUpdated;
	std::function<void(const QString &error)> onLoadError;
	std::function<void(int scopeIdx, int arrayIndex)> onLayerClicked;
	std::function<void()> onDragStarted;
	std::function<void(double dx, double dy, double scaleFactor, double rotDeg, const QString &hud)> onDragPreview;
	std::function<void(double dx, double dy, double scaleFactor, double rotDeg, bool cancelled)> onDragCommit;
	std::function<void(double scaleFactor, double rotDeg)> onWheelTransform;

	void setEditableDocument(const QJsonObject &doc, const QByteArray &plainJson, bool preserveFrame = true) {
		const int savedFrame = preserveFrame ? _currentFrame : 0;
		_docJson = doc;
		++_docRevision;
		_bboxCache.clear();
		_selProvider.reset();
		_selToken.reset();
		_hudText.clear();
		setDocumentJson(plainJson);
		if (preserveFrame && savedFrame > 0 && _totalFrames > 1) {
			_currentFrame = std::clamp(savedFrame, 0, _totalFrames - 1);
			renderScrubFrame(_currentFrame);
		}
		rebuildSelectedLayerProvider();
	}

	void setLiveDragPreview(const QJsonObject &doc, const QByteArray &plainJson, const QString &hudText) {
		_docJson = doc;
		++_docRevision;
		_bboxCache.clear();
		_lastJson = plainJson;
		_hudText = hudText;
		_playing = false;
		if (!plainJson.isEmpty()) {
			_directProvider = std::make_unique<Lottie::FrameProviderDirect>(Lottie::Quality::High);
			if (_directProvider->load(plainJson, nullptr)) {
				const auto &info = _directProvider->information();
				_totalFrames = std::max(1, info.framesCount);
				_directImgBox = QSize(kPreviewRenderBox, kPreviewRenderBox) * style::DevicePixelRatio();
				_directToken.reset();
				_scrubImage = _directProvider->construct(
					_directToken,
					Lottie::FrameRequest{ _directImgBox });
				const int idx = std::clamp(_currentFrame, 0, std::max(0, _totalFrames - 1));
				if (idx > 0) {
					_directProvider->render(
						_directToken,
						_scrubImage,
						Lottie::FrameRequest{ _directImgBox },
						idx);
				}
			} else {
				_directProvider.reset();
			}
		}
		rebuildSelectedLayerProvider();
		update();
	}

	void clearHudText() {
		if (!_hudText.isEmpty()) {
			_hudText.clear();
			update();
		}
	}

	void setSoloPreviewState(bool active, const QString &layerName) {
		_soloPreviewActive = active;
		_soloPreviewName = layerName;
		update();
	}

	void setSelectedLayer(int scopeIdx, int arrayIndex, const QString &name) {
		const bool changed = (_selectedScopeIdx != scopeIdx)
			|| (_selectedArrayIdx != arrayIndex)
			|| (_selectedName != name);
		_selectedScopeIdx = scopeIdx;
		_selectedArrayIdx = arrayIndex;
		_selectedName = name;
		if (changed) {
			_lastSelRect = QRectF();
			rebuildSelectedLayerProvider();
			update();
		}
	}

	void setDocumentJson(const QByteArray &plainJson) {
		_player.reset();
		_directProvider.reset();
		_directToken.reset();
		_scrubImage = QImage();
		_totalFrames = 0;
		_currentFrame = 0;
		_hasError = false;
		_lastJson = plainJson;

		if (plainJson.isEmpty()) {
			update();
			return;
		}

		// Direct synchronous provider for frame-accurate paused scrubbing.
		_directProvider = std::make_unique<Lottie::FrameProviderDirect>(Lottie::Quality::High);
		if (_directProvider->load(plainJson, nullptr)) {
			const auto &info = _directProvider->information();
			_totalFrames = std::max(1, info.framesCount);
			_directImgBox = QSize(kPreviewRenderBox, kPreviewRenderBox) * style::DevicePixelRatio();
			_scrubImage = _directProvider->construct(
				_directToken,
				Lottie::FrameRequest{ _directImgBox });
		} else {
			_directProvider.reset();
		}

		const auto boxSize = QSize(kPreviewRenderBox, kPreviewRenderBox) * style::DevicePixelRatio();
		_player = std::make_unique<Lottie::SinglePlayer>(
			plainJson,
			Lottie::FrameRequest{ boxSize },
			Lottie::Quality::High,
			nullptr,
			_renderer);

		_player->updates(
		) | rpl::on_next_error([=](Lottie::Update upd) {
			if (const auto *info = std::get_if<Lottie::Information>(&upd.data)) {
				_totalFrames = std::max(1, info->framesCount);
				if (onFrameUpdated) {
					onFrameUpdated(_currentFrame, _totalFrames);
				}
				update();
			} else if (std::holds_alternative<Lottie::DisplayFrameRequest>(upd.data)) {
				if (_playing) {
					update();
				}
			}
		}, [=](Lottie::Error) {
			_hasError = true;
			if (onLoadError) {
				onLoadError(QStringLiteral("Не удалось декодировать Lottie JSON"));
			}
			update();
		}, _player->lifetime());

		if (!_playing) {
			renderScrubFrame(_currentFrame);
		}
		update();
	}

	void setPlaying(bool playing) {
		if (_playing == playing) {
			return;
		}
		_playing = playing;
		if (!_playing) {
			if (_player && _player->ready()) {
				_currentFrame = _player->frameIndex();
			}
			renderScrubFrame(_currentFrame);
		}
		update();
	}

	[[nodiscard]] bool isPlaying() const {
		return _playing;
	}

	void seekToFrame(int frameIdx) {
		const int maxFrame = std::max(0, _totalFrames - 1);
		_currentFrame = std::clamp(frameIdx, 0, maxFrame);
		_playing = false;
		renderScrubFrame(_currentFrame);
		if (onFrameUpdated) {
			onFrameUpdated(_currentFrame, _totalFrames);
		}
		update();
	}

	void setCheckerboardDark(bool dark) {
		_darkChecker = dark;
		update();
	}

	[[nodiscard]] int totalFrames() const {
		return _totalFrames;
	}

protected:
	void mouseMoveEvent(QMouseEvent *event) override {
		const QPointF pos = event->position();
		if (_dragHandle != DragHandle::None) {
			if (_dragHandle == DragHandle::MovePending) {
				if (std::hypot(pos.x() - _dragStartPos.x(), pos.y() - _dragStartPos.y()) < 4.0) {
					QWidget::mouseMoveEvent(event);
					return;
				}
				_dragHandle = DragHandle::Move;
			}
			if (!_dragCallbackStarted && onDragStarted) {
				_dragCallbackStarted = true;
				onDragStarted();
			}
			QString hud;
			computeDragTransform(_dragHandle, pos, _dragDx, _dragDy, _dragScale, _dragRot, hud);
			setCursor(cursorForHandle(_dragHandle));
			if (onDragPreview) {
				onDragPreview(_dragDx, _dragDy, _dragScale, _dragRot, hud);
			}
			event->accept();
			return;
		}
		const DragHandle hoverH = hitHandleAt(pos);
		if (hoverH != DragHandle::None) {
			setCursor(hoverH == DragHandle::MovePending ? Qt::OpenHandCursor : cursorForHandle(hoverH));
		} else if (!_lastRenderRect.isEmpty() && _lastRenderRect.contains(pos)) {
			setCursor(Qt::PointingHandCursor);
		} else {
			unsetCursor();
		}
		QWidget::mouseMoveEvent(event);
	}

	void mousePressEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton) {
			const QPointF pos = event->position();
			if (_selectedArrayIdx >= 0 && !_lastSelRect.isEmpty()) {
				const DragHandle h = hitHandleAt(pos);
				if (h != DragHandle::None) {
					_dragHandle = h;
					_dragStartPos = pos;
					_dragAnchorSelRect = _lastSelRect;
					_dragCallbackStarted = false;
					_dragDx = 0.0;
					_dragDy = 0.0;
					_dragScale = 1.0;
					_dragRot = 0.0;
					if (h != DragHandle::MovePending && onDragStarted) {
						_dragCallbackStarted = true;
						onDragStarted();
					}
					setCursor(h == DragHandle::MovePending ? Qt::ClosedHandCursor : cursorForHandle(h));
					event->accept();
					return;
				}
			}
			if (onLayerClicked) {
				if (const auto hit = hitTestLayerAt(pos)) {
					onLayerClicked(hit->first, hit->second);
					event->accept();
					return;
				}
			}
		} else if (event->button() == Qt::RightButton && _dragHandle != DragHandle::None) {
			const bool wasStarted = _dragCallbackStarted;
			_dragHandle = DragHandle::None;
			_dragCallbackStarted = false;
			_hudText.clear();
			unsetCursor();
			if (wasStarted && onDragCommit) {
				onDragCommit(0.0, 0.0, 1.0, 0.0, true);
			}
			update();
			event->accept();
			return;
		}
		QWidget::mousePressEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton && _dragHandle != DragHandle::None) {
			const DragHandle was = _dragHandle;
			const bool wasStarted = _dragCallbackStarted;
			_dragHandle = DragHandle::None;
			_dragCallbackStarted = false;
			unsetCursor();
			if (was == DragHandle::MovePending) {
				if (onLayerClicked) {
					if (const auto hit = hitTestLayerAt(event->position())) {
						if (hit->first != _selectedScopeIdx || hit->second != _selectedArrayIdx) {
							onLayerClicked(hit->first, hit->second);
						}
					}
				}
			} else if (wasStarted && onDragCommit) {
				onDragCommit(_dragDx, _dragDy, _dragScale, _dragRot, false);
			}
			event->accept();
			return;
		}
		QWidget::mouseReleaseEvent(event);
	}

	void wheelEvent(QWheelEvent *event) override {
		if (_selectedArrayIdx >= 0 && onWheelTransform) {
			const auto mods = event->modifiers();
			if (mods & (Qt::ControlModifier | Qt::ShiftModifier)) {
				const qreal dy = !event->angleDelta().isNull()
					? qreal(event->angleDelta().y()) / 120.0
					: qreal(event->pixelDelta().y()) / 40.0;
				if (std::abs(dy) > 1e-4) {
					if (mods & Qt::ShiftModifier) {
						onWheelTransform(1.0, dy * 6.0);
					} else {
						const double scaleMul = std::clamp(std::pow(1.08, dy), 0.5, 2.0);
						onWheelTransform(scaleMul, 0.0);
					}
					event->accept();
					return;
				}
			}
		}
		QWidget::wheelEvent(event);
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const auto pal = Xenongram::Theme::CurrentAccentPalette();
		const QRectF r = rect().adjusted(1, 1, -1, -1);

		// Matte studio desk around the square workspace artboard
		QPainterPath outerClip;
		outerClip.addRoundedRect(r, 12.0, 12.0);
		p.setClipPath(outerClip);
		p.fillRect(rect(), _darkChecker ? QColor(9, 10, 15) : QColor(214, 219, 230));

		const int side = std::max(64, std::min(width() - 28, height() - 28));
		const QRectF dst(
			(width() - side) * 0.5,
			(height() - side) * 0.5,
			side,
			side);

		// Draw transparency checkerboard strictly inside the workspace composition bounds
		// so outer padding never misleads the user into dragging layers off-artboard.
		QPainterPath artClip;
		artClip.addRoundedRect(dst, 8.0, 8.0);
		p.save();
		p.setClipPath(artClip, Qt::IntersectClip);
		if (_darkChecker) {
			const int tile = 14;
			const QColor c1(15, 16, 24);
			const QColor c2(23, 25, 36);
			const int x0 = int(std::floor(dst.left()));
			const int y0 = int(std::floor(dst.top()));
			const int x1 = int(std::ceil(dst.right()));
			const int y1 = int(std::ceil(dst.bottom()));
			for (int y = y0; y < y1; y += tile) {
				for (int x = x0; x < x1; x += tile) {
					const bool odd = (((x - x0) / tile + (y - y0) / tile) & 1) != 0;
					p.fillRect(QRect(x, y, tile, tile), odd ? c2 : c1);
				}
			}
		} else {
			p.fillRect(dst, QColor(242, 244, 250));
		}
		QRadialGradient aura(dst.center(), dst.width() * 0.52);
		aura.setColorAt(0.0, QColor(pal.primary.red(), pal.primary.green(), pal.primary.blue(), 40));
		aura.setColorAt(0.7, QColor(pal.deep.red(), pal.deep.green(), pal.deep.blue(), 14));
		aura.setColorAt(1.0, QColor(0, 0, 0, 0));
		p.fillRect(dst, aura);
		p.restore();

		p.setClipping(false);
		p.setPen(QPen(QColor(255, 255, 255, 28), 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(r, 12.0, 12.0);

		// Crisp artboard frame showing exact workspace composition boundaries
		const int compW = std::max(32, _docJson.value(QStringLiteral("w")).toInt(1024));
		const int compH = std::max(32, _docJson.value(QStringLiteral("h")).toInt(1024));
		QColor artBorder = _soloPreviewActive ? QColor(244, 63, 94, 190) : QColor(pal.bright.red(), pal.bright.green(), pal.bright.blue(), 110);
		p.setPen(QPen(artBorder, 1.4));
		p.drawRoundedRect(dst, 8.0, 8.0);

		{
			QFont tagFont = font();
			tagFont.setPixelSize(9);
			tagFont.setWeight(QFont::DemiBold);
			p.setFont(tagFont);
			p.setPen(QColor(156, 164, 186, 180));
			p.drawText(
				QRectF(dst.left() + 6.0, dst.top() - 13.0, 140.0, 13.0),
				Qt::AlignLeft | Qt::AlignVCenter,
				QStringLiteral("%1×%2").arg(compW).arg(compH));
		}

		QImage frameImg;
		if (_playing && _player && _player->ready()) {
			const auto req = Lottie::FrameRequest{
				QSize(kPreviewRenderBox, kPreviewRenderBox) * style::DevicePixelRatio()
			};
			const auto info = _player->frameInfo(req);
			frameImg = info.image;
			_currentFrame = info.index;
			_totalFrames = std::max(1, _player->framesCount());
			_player->markFrameShown();
			if (onFrameUpdated && (_lastNotifiedFrame != _currentFrame || _lastNotifiedTotal != _totalFrames)) {
				_lastNotifiedFrame = _currentFrame;
				_lastNotifiedTotal = _totalFrames;
				onFrameUpdated(_currentFrame, _totalFrames);
			}
		} else if (!_scrubImage.isNull()) {
			frameImg = _scrubImage;
		} else if (_player && _player->ready()) {
			frameImg = _player->frame();
		}

		if (!frameImg.isNull()) {
			const QSizeF scaledSz = QSizeF(frameImg.size()).scaled(dst.size(), Qt::KeepAspectRatio);
			const QRectF targetRect(
				dst.left() + (dst.width() - scaledSz.width()) * 0.5,
				dst.top() + (dst.height() - scaledSz.height()) * 0.5,
				scaledSz.width(),
				scaledSz.height());
			_lastRenderRect = targetRect;
			p.drawImage(targetRect, frameImg);

			paintSelectedLayerOverlay(p, r, targetRect, pal);
		} else if (_hasError) {
			_lastRenderRect = QRectF();
			_lastSelRect = QRectF();
			p.setPen(QColor(245, 90, 114));
			p.drawText(r, Qt::AlignCenter, QStringLiteral("Ошибка рендера кадра"));
		} else {
			_lastRenderRect = QRectF();
			_lastSelRect = QRectF();
			p.setPen(QColor(152, 160, 182));
			p.drawText(r, Qt::AlignCenter, QStringLiteral("Выберите эмодзи или шаблон слева"));
		}

		if (!_hudText.isEmpty()) {
			QFont hudFont = font();
			hudFont.setPixelSize(11);
			hudFont.setWeight(QFont::DemiBold);
			p.setFont(hudFont);
			const QFontMetrics fm(hudFont);
			const qreal hudW = fm.horizontalAdvance(_hudText) + 18.0;
			const qreal hudH = 22.0;
			const QRectF hudRect(
				r.center().x() - hudW * 0.5,
				r.bottom() - hudH - 8.0,
				hudW,
				hudH);
			p.setPen(QPen(pal.bright, 1.1));
			p.setBrush(QColor(10, 11, 16, 232));
			p.drawRoundedRect(hudRect, 7.0, 7.0);
			p.setPen(QColor(248, 249, 255));
			p.drawText(hudRect, Qt::AlignCenter, _hudText);
		}
	}

private:
	enum class DragHandle {
		None,
		MovePending,
		Move,
		ScaleTopLeft,
		ScaleTopRight,
		ScaleBottomLeft,
		ScaleBottomRight,
		ScaleLeft,
		ScaleRight,
		ScaleTop,
		ScaleBottom,
		Rotate,
	};

	struct BBoxCacheEntry {
		quint64 rev = 0;
		int scopeIdx = -2;
		int arrayIdx = -1;
		int frameIdx = 0;
		QRectF normRect;
	};

	void rebuildSelectedLayerProvider() {
		_selProvider.reset();
		_selToken.reset();
		if (_selectedArrayIdx < 0 || _docJson.isEmpty()) {
			return;
		}
		const QJsonObject isolated = LottieEdit::BuildIsolatedLayerJson(
			_docJson,
			_selectedScopeIdx,
			_selectedArrayIdx,
			true);
		const QByteArray bytes = LottieEdit::ExportCompactJsonBytes(isolated, false);
		if (bytes.isEmpty()) {
			return;
		}
		auto prov = std::make_unique<Lottie::FrameProviderDirect>(Lottie::Quality::High);
		if (prov->load(bytes, nullptr)) {
			QImage warmup = prov->construct(_selToken, Lottie::FrameRequest{ QSize(kHitProbeBox, kHitProbeBox) });
			(void)warmup;
			_selProvider = std::move(prov);
		}
	}

	void storeCachedNormBBox(int scopeIdx, int arrayIdx, int frameIdx, const QRectF &norm) {
		for (auto &e : _bboxCache) {
			if (e.rev == _docRevision
				&& e.scopeIdx == scopeIdx
				&& e.arrayIdx == arrayIdx
				&& e.frameIdx == frameIdx) {
				e.normRect = norm;
				return;
			}
		}
		if (int(_bboxCache.size()) >= kMaxBBoxCacheEntries) {
			_bboxCache.erase(_bboxCache.begin());
		}
		_bboxCache.push_back({ _docRevision, scopeIdx, arrayIdx, frameIdx, norm });
	}

	[[nodiscard]] std::optional<QRectF> lookupCachedNormBBox(
			int scopeIdx,
			int arrayIdx,
			int frameIdx) const {
		for (const auto &e : _bboxCache) {
			if (e.rev == _docRevision
				&& e.scopeIdx == scopeIdx
				&& e.arrayIdx == arrayIdx
				&& e.frameIdx == frameIdx) {
				return e.normRect;
			}
		}
		return std::nullopt;
	}

	[[nodiscard]] QRectF selectedLayerNormBBox(int frameIdx) {
		if (_selectedArrayIdx < 0) {
			return QRectF();
		}
		const int idx = std::clamp(frameIdx, 0, std::max(0, _totalFrames - 1));
		if (const auto cached = lookupCachedNormBBox(_selectedScopeIdx, _selectedArrayIdx, idx)) {
			return *cached;
		}
		if (!_selProvider || !_selProvider->valid()) {
			return QRectF();
		}
		const int selMax = std::max(0, _selProvider->information().framesCount - 1);
		const int selIdx = std::clamp(idx, 0, selMax);
		QImage probe;
		_selProvider->render(
			_selToken,
			probe,
			Lottie::FrameRequest{ QSize(kHitProbeBox, kHitProbeBox) },
			selIdx);
		const QRectF norm = ComputeTightAlphaNormRect(probe);
		storeCachedNormBBox(_selectedScopeIdx, _selectedArrayIdx, idx, norm);
		return norm;
	}

	[[nodiscard]] DragHandle hitHandleAt(const QPointF &pos) const {
		if (_selectedArrayIdx < 0 || _lastSelRect.isEmpty()) {
			return DragHandle::None;
		}
		auto nearPt = [&](const QPointF &target, qreal radius) {
			return std::hypot(pos.x() - target.x(), pos.y() - target.y()) <= radius;
		};
		if (!_lastRotateKnob.isNull() && nearPt(_lastRotateKnob, 10.0)) {
			return DragHandle::Rotate;
		}
		if (nearPt(_lastSelRect.topLeft(), 9.5)) return DragHandle::ScaleTopLeft;
		if (nearPt(_lastSelRect.topRight(), 9.5)) return DragHandle::ScaleTopRight;
		if (nearPt(_lastSelRect.bottomLeft(), 9.5)) return DragHandle::ScaleBottomLeft;
		if (nearPt(_lastSelRect.bottomRight(), 9.5)) return DragHandle::ScaleBottomRight;

		const QPointF center = _lastSelRect.center();
		if (nearPt(QPointF(_lastSelRect.left(), center.y()), 8.5)) return DragHandle::ScaleLeft;
		if (nearPt(QPointF(_lastSelRect.right(), center.y()), 8.5)) return DragHandle::ScaleRight;
		if (nearPt(QPointF(center.x(), _lastSelRect.top()), 8.5)) return DragHandle::ScaleTop;
		if (nearPt(QPointF(center.x(), _lastSelRect.bottom()), 8.5)) return DragHandle::ScaleBottom;

		if (_lastSelRect.adjusted(-4.0, -4.0, 4.0, 4.0).contains(pos)) {
			return DragHandle::MovePending;
		}
		return DragHandle::None;
	}

	[[nodiscard]] Qt::CursorShape cursorForHandle(DragHandle h) const {
		switch (h) {
		case DragHandle::ScaleTopLeft:
		case DragHandle::ScaleBottomRight: return Qt::SizeFDiagCursor;
		case DragHandle::ScaleTopRight:
		case DragHandle::ScaleBottomLeft: return Qt::SizeBDiagCursor;
		case DragHandle::ScaleLeft:
		case DragHandle::ScaleRight: return Qt::SizeHorCursor;
		case DragHandle::ScaleTop:
		case DragHandle::ScaleBottom: return Qt::SizeVerCursor;
		case DragHandle::Rotate: return Qt::CrossCursor;
		case DragHandle::Move:
		case DragHandle::MovePending: return Qt::SizeAllCursor;
		case DragHandle::None: return Qt::ArrowCursor;
		}
		return Qt::ArrowCursor;
	}

	void computeDragTransform(
			DragHandle h,
			const QPointF &curPos,
			double &outDx,
			double &outDy,
			double &outScale,
			double &outRot,
			QString &outHud) const {
		outDx = 0.0;
		outDy = 0.0;
		outScale = 1.0;
		outRot = 0.0;
		const double compW = std::max(32.0, _docJson.value(QStringLiteral("w")).toDouble(1024.0));
		const double compH = std::max(32.0, _docJson.value(QStringLiteral("h")).toDouble(1024.0));
		const qreal renW = std::max<qreal>(16.0, _lastRenderRect.width());
		const qreal renH = std::max<qreal>(16.0, _lastRenderRect.height());
		const QPointF center = _dragAnchorSelRect.center();

		if (h == DragHandle::Move) {
			outDx = (curPos.x() - _dragStartPos.x()) / renW * compW;
			outDy = (curPos.y() - _dragStartPos.y()) / renH * compH;
			outHud = QStringLiteral("X %1%2   Y %3%4")
				.arg(outDx >= 0.0 ? QStringLiteral("+") : QString())
				.arg(int(std::lround(outDx)))
				.arg(outDy >= 0.0 ? QStringLiteral("+") : QString())
				.arg(int(std::lround(outDy)));
			return;
		}
		if (h == DragHandle::Rotate) {
			const double a0 = std::atan2(_dragStartPos.y() - center.y(), _dragStartPos.x() - center.x());
			const double a1 = std::atan2(curPos.y() - center.y(), curPos.x() - center.x());
			double deg = (a1 - a0) * 180.0 / 3.14159265358979323846;
			while (deg > 180.0) deg -= 360.0;
			while (deg < -180.0) deg += 360.0;
			if (QGuiApplication::keyboardModifiers() & Qt::ShiftModifier) {
				deg = std::round(deg / 15.0) * 15.0;
			}
			outRot = deg;
			outHud = QStringLiteral("Поворот %1%2°")
				.arg(deg >= 0.0 ? QStringLiteral("+") : QString())
				.arg(int(std::lround(deg)));
			return;
		}
		double mul = 1.0;
		if (h == DragHandle::ScaleLeft || h == DragHandle::ScaleRight) {
			const qreal d0 = std::max<qreal>(6.0, std::abs(_dragStartPos.x() - center.x()));
			const qreal d1 = std::abs(curPos.x() - center.x());
			mul = d1 / d0;
		} else if (h == DragHandle::ScaleTop || h == DragHandle::ScaleBottom) {
			const qreal d0 = std::max<qreal>(6.0, std::abs(_dragStartPos.y() - center.y()));
			const qreal d1 = std::abs(curPos.y() - center.y());
			mul = d1 / d0;
		} else {
			const qreal d0 = std::max<qreal>(8.0, std::hypot(_dragStartPos.x() - center.x(), _dragStartPos.y() - center.y()));
			const qreal d1 = std::hypot(curPos.x() - center.x(), curPos.y() - center.y());
			mul = d1 / d0;
		}
		outScale = std::clamp(mul, 0.12, 5.0);
		outHud = QStringLiteral("Масштаб %1%").arg(int(std::lround(outScale * 100.0)));
	}

	void paintSelectedLayerOverlay(
			QPainter &p,
			const QRectF &bounds,
			const QRectF &renderRect,
			const Theme::AccentPalette &pal) {
		if (_selectedArrayIdx < 0) {
			_lastSelRect = QRectF();
			_lastRotateKnob = QPointF();
			return;
		}
		const int frameIdx = std::clamp(_currentFrame, 0, std::max(0, _totalFrames - 1));
		const QRectF norm = selectedLayerNormBBox(frameIdx);
		if (norm.isEmpty()) {
			// Layer was moved beyond the render bounds or hidden: draw a clamped edge grab marker
			// so the user can always drag it straight back onto the artboard.
			const auto st = LottieEdit::ReadLayerTransform(_docJson, _selectedScopeIdx, _selectedArrayIdx);
			const double compW = std::max(32.0, _docJson.value(QStringLiteral("w")).toDouble(1024.0));
			const double compH = std::max(32.0, _docJson.value(QStringLiteral("h")).toDouble(1024.0));
			const qreal px = std::clamp(
				renderRect.left() + (st.x / compW) * renderRect.width(),
				bounds.left() + 26.0,
				bounds.right() - 26.0);
			const qreal py = std::clamp(
				renderRect.top() + (st.y / compH) * renderRect.height(),
				bounds.top() + 26.0,
				bounds.bottom() - 26.0);
			const QRectF fallbackRect(px - 18.0, py - 18.0, 36.0, 36.0);
			_lastSelRect = fallbackRect;
			_lastRotateKnob = QPointF();

			p.save();
			p.setPen(QPen(QColor(251, 191, 36, 220), 1.6, Qt::DashLine));
			p.setBrush(QColor(251, 191, 36, 36));
			p.drawRoundedRect(fallbackRect, 7.0, 7.0);
			QFont f = font();
			f.setPixelSize(10);
			f.setWeight(QFont::DemiBold);
			p.setFont(f);
			const QString tip = QStringLiteral("За краем %1×%2 · тяни внутрь")
				.arg(int(compW))
				.arg(int(compH));
			const qreal tw = QFontMetrics(f).horizontalAdvance(tip) + 14.0;
			const QRectF tr(
				std::clamp(px - tw * 0.5, bounds.left() + 6.0, std::max(bounds.left() + 6.0, bounds.right() - tw - 6.0)),
				(py + 42.0 < bounds.bottom()) ? (py + 22.0) : (py - 42.0),
				tw,
				18.0);
			p.setBrush(QColor(14, 15, 22, 232));
			p.setPen(QPen(QColor(251, 191, 36, 200), 1.0));
			p.drawRoundedRect(tr, 5.0, 5.0);
			p.setPen(QColor(253, 230, 138));
			p.drawText(tr, Qt::AlignCenter, tip);
			p.restore();
			return;
		}

		QRectF selRect(
			renderRect.left() + norm.left() * renderRect.width(),
			renderRect.top() + norm.top() * renderRect.height(),
			std::max(12.0, norm.width() * renderRect.width()),
			std::max(12.0, norm.height() * renderRect.height()));
		selRect = selRect.adjusted(-4.0, -4.0, 4.0, 4.0)
			.intersected(bounds.adjusted(6.0, 6.0, -6.0, -6.0));
		if (selRect.width() < 6.0 || selRect.height() < 6.0) {
			_lastSelRect = QRectF();
			_lastRotateKnob = QPointF();
			return;
		}
		_lastSelRect = selRect;

		p.save();

		QColor fillCol = pal.primary;
		fillCol.setAlpha(18);
		p.setPen(Qt::NoPen);
		p.setBrush(fillCol);
		p.drawRoundedRect(selRect, 5.0, 5.0);

		QColor haloCol = pal.bright;
		haloCol.setAlpha(86);
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(haloCol, 3.0));
		p.drawRoundedRect(selRect, 5.0, 5.0);

		QPen outlinePen(pal.bright, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		p.setPen(outlinePen);
		p.drawRoundedRect(selRect, 5.0, 5.0);

		// Rotate stem + circular knob (flip downward when near top edge so it stays inside bounds)
		const bool rotTop = (selRect.top() - 22.0 >= bounds.top() + 2.0);
		const qreal rotBaseY = rotTop ? selRect.top() : selRect.bottom();
		const qreal rotKnobY = rotTop ? (selRect.top() - 16.0) : (selRect.bottom() + 16.0);
		const QPointF rotBase(selRect.center().x(), rotBaseY);
		_lastRotateKnob = QPointF(selRect.center().x(), rotKnobY);
		p.setPen(QPen(pal.bright, 1.4));
		p.drawLine(rotBase, _lastRotateKnob);
		p.setBrush(QColor(250, 250, 255));
		p.setPen(QPen(pal.primary, 1.7));
		p.drawEllipse(_lastRotateKnob, 4.5, 4.5);

		// 4 corner resize handles
		const std::array<QPointF, 4> corners = {
			selRect.topLeft(),
			selRect.topRight(),
			selRect.bottomLeft(),
			selRect.bottomRight(),
		};
		for (const auto &pt : corners) {
			const QRectF hRect(pt.x() - 4.0, pt.y() - 4.0, 8.0, 8.0);
			p.setBrush(QColor(250, 250, 255));
			p.setPen(QPen(pal.primary, 1.5));
			p.drawRoundedRect(hRect, 2.5, 2.5);
		}

		// 4 side resize pill handles
		const QPointF center = selRect.center();
		const auto drawSidePill = [&](const QPointF &pt, bool horizontal) {
			const qreal w = horizontal ? 9.0 : 5.0;
			const qreal h = horizontal ? 5.0 : 9.0;
			p.setBrush(QColor(246, 247, 255));
			p.setPen(QPen(pal.primary, 1.3));
			p.drawRoundedRect(QRectF(pt.x() - w * 0.5, pt.y() - h * 0.5, w, h), 2.5, 2.5);
		};
		drawSidePill(QPointF(center.x(), selRect.top()), true);
		drawSidePill(QPointF(center.x(), selRect.bottom()), true);
		drawSidePill(QPointF(selRect.left(), center.y()), false);
		drawSidePill(QPointF(selRect.right(), center.y()), false);

		// Compact layer name chip (placed opposite side to rotate handle to avoid overlap)
		const QString chipText = _selectedName.isEmpty()
			? QStringLiteral("Слой #%1").arg(_selectedArrayIdx + 1)
			: _selectedName;
		QFont chipFont = font();
		chipFont.setPixelSize(10);
		chipFont.setWeight(QFont::DemiBold);
		p.setFont(chipFont);
		const QFontMetrics fm(chipFont);
		const int textW = std::min(150, fm.horizontalAdvance(chipText));
		const QString elided = fm.elidedText(chipText, Qt::ElideRight, textW);
		const qreal chipW = textW + 14.0;
		const qreal chipH = 18.0;
		const qreal chipX = std::clamp(
			selRect.left(),
			bounds.left() + 6.0,
			std::max(bounds.left() + 6.0, bounds.right() - chipW - 6.0));
		const qreal chipY = rotTop
			? std::min(bounds.bottom() - chipH - 5.0, selRect.bottom() + 6.0)
			: std::max(bounds.top() + 5.0, selRect.top() - chipH - 6.0);
		const QRectF chipRect(chipX, chipY, chipW, chipH);
		p.setPen(QPen(pal.bright, 1.0));
		p.setBrush(QColor(11, 12, 18, 224));
		p.drawRoundedRect(chipRect, 5.0, 5.0);
		p.setPen(QColor(246, 247, 252));
		p.drawText(chipRect.adjusted(6.0, 0.0, -6.0, 0.0), Qt::AlignCenter, elided);

		p.restore();
	}

	[[nodiscard]] std::optional<std::pair<int, int>> hitTestLayerAt(const QPointF &pos) {
		if (_lastRenderRect.isEmpty() || !_lastRenderRect.contains(pos) || _docJson.isEmpty()) {
			return std::nullopt;
		}
		const qreal nx = (pos.x() - _lastRenderRect.left()) / _lastRenderRect.width();
		const qreal ny = (pos.y() - _lastRenderRect.top()) / _lastRenderRect.height();
		const int idx = std::clamp(_currentFrame, 0, std::max(0, _totalFrames - 1));
		const auto candidates = LottieEdit::CollectHitCandidates(_docJson);
		if (candidates.empty()) {
			return std::nullopt;
		}

		struct BBoxFallback {
			int scopeIdx = -1;
			int arrayIdx = -1;
			qreal area = 1e9;
		};
		std::optional<BBoxFallback> bboxHit;

		for (const auto &c : candidates) {
			const QJsonObject isolated = LottieEdit::BuildIsolatedLayerJson(
				_docJson,
				c.scopeIdx,
				c.arrayIndex,
				false);
			const QByteArray bytes = LottieEdit::ExportCompactJsonBytes(isolated, false);
			if (bytes.isEmpty()) {
				continue;
			}
			Lottie::FrameProviderDirect prov(Lottie::Quality::High);
			if (!prov.load(bytes, nullptr) || !prov.valid()) {
				continue;
			}
			const int maxCand = std::max(0, prov.information().framesCount - 1);
			const int candIdx = std::clamp(idx, 0, maxCand);
			std::unique_ptr<Lottie::FrameProviderToken> tok;
			QImage probe = prov.construct(tok, Lottie::FrameRequest{ QSize(kHitProbeBox, kHitProbeBox) });
			if (candIdx > 0) {
				prov.render(tok, probe, Lottie::FrameRequest{ QSize(kHitProbeBox, kHitProbeBox) }, candIdx);
			}
			const QRectF norm = ComputeTightAlphaNormRect(probe);
			if (norm.isEmpty()) {
				storeCachedNormBBox(c.scopeIdx, c.arrayIndex, idx, QRectF());
				continue;
			}
			storeCachedNormBBox(c.scopeIdx, c.arrayIndex, idx, norm);
			if (HitTestProbePixel(probe, nx, ny)) {
				return std::make_pair(c.scopeIdx, c.arrayIndex);
			}
			if (norm.adjusted(-0.025, -0.025, 0.025, 0.025).contains(QPointF(nx, ny))) {
				const qreal area = norm.width() * norm.height();
				if (!bboxHit || area < bboxHit->area) {
					bboxHit = BBoxFallback{ c.scopeIdx, c.arrayIndex, area };
				}
			}
		}

		if (bboxHit) {
			return std::make_pair(bboxHit->scopeIdx, bboxHit->arrayIdx);
		}
		return std::nullopt;
	}

	void renderScrubFrame(int frameIdx) {
		if (!_directProvider || !_directProvider->valid() || !_directToken) {
			return;
		}
		const int maxIdx = std::max(0, _totalFrames - 1);
		const int idx = std::clamp(frameIdx, 0, maxIdx);
		_directProvider->render(
			_directToken,
			_scrubImage,
			Lottie::FrameRequest{ _directImgBox },
			idx);
	}

	std::shared_ptr<Lottie::FrameRenderer> _renderer;
	std::unique_ptr<Lottie::SinglePlayer> _player;
	std::unique_ptr<Lottie::FrameProviderDirect> _directProvider;
	std::unique_ptr<Lottie::FrameProviderToken> _directToken;
	std::unique_ptr<Lottie::FrameProviderDirect> _selProvider;
	std::unique_ptr<Lottie::FrameProviderToken> _selToken;
	QSize _directImgBox;
	QImage _scrubImage;
	QByteArray _lastJson;
	QJsonObject _docJson;
	quint64 _docRevision = 0;
	QRectF _lastRenderRect;
	int _selectedScopeIdx = -2;
	int _selectedArrayIdx = -1;
	QString _selectedName;
	QRectF _lastSelRect;
	QPointF _lastRotateKnob;
	DragHandle _dragHandle = DragHandle::None;
	QPointF _dragStartPos;
	QRectF _dragAnchorSelRect;
	bool _dragCallbackStarted = false;
	double _dragDx = 0.0;
	double _dragDy = 0.0;
	double _dragScale = 1.0;
	double _dragRot = 0.0;
	QString _hudText;
	std::vector<BBoxCacheEntry> _bboxCache;
	int _totalFrames = 0;
	int _currentFrame = 0;
	int _lastNotifiedFrame = -1;
	int _lastNotifiedTotal = -1;
	bool _playing = true;
	bool _darkChecker = true;
	bool _hasError = false;
	bool _soloPreviewActive = false;
	QString _soloPreviewName;
};

class EmojiCreatorBox final : public Ui::BoxContent {
public:
	EmojiCreatorBox(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		DocumentData *initialEmoji)
	: Ui::BoxContent()
	, _controllerWeak(controller)
	, _sessionWeak(&controller->session())
	, _initialEmoji(initialEmoji) {
	}

	~EmojiCreatorBox() override {
		Xenongram::ScheduleMemoryTrim(true);
	}

	void openDocumentEmojiPublic(not_null<DocumentData*> doc) {
		openDocumentEmoji(doc);
	}

protected:
	void prepare() override {
		setStyle(_styles.box);
		setNoContentMargin(true);
		setTitle(rpl::single(QStringLiteral("Xenongram Studio · Редактор эмодзи")));

		auto closeBtn = object_ptr<XenonModalCloseButton>(this);
		closeBtn->setClickedCallback([=] {
			closeBox();
		});
		addTopButton(std::move(closeBtn));

		_studioRoot = new QWidget(this);
		_studioRoot->setObjectName(QStringLiteral("XenonStudioRoot"));
		applyObsidianTheme();
		buildUi();
		connectSessionSignals();

		_clearOverrideBtn = addLeftButton(
			rpl::single(QStringLiteral("Снять патч")),
			[=] { removeOverrideForCurrent(); },
			_styles.cancelButton);
		addButton(
			rpl::single(QStringLiteral("Закрыть")),
			[=] { closeBox(); },
			_styles.cancelButton);
		_applyOverrideBtn = addButton(
			rpl::single(QStringLiteral("Применить локально")),
			[=] { applyOverrideForCurrent(); },
			_styles.primaryButton);

		auto *wrap = new QVBoxLayout(this);
		wrap->setContentsMargins(0, 0, 0, 0);
		wrap->addWidget(_studioRoot);

		if (_initialEmoji) {
			openDocumentEmoji(_initialEmoji);
		} else {
			loadTemplatePreset(LottieEdit::EmojiTemplateKind::TextBadge);
		}
		refreshPackList();
		updateTargetHeader();

		int winW = 1180;
		int winH = 780;
		if (const auto ctrl = _controllerWeak.get()) {
			if (const auto w = ctrl->widget().get()) {
				const auto sz = w->size();
				if (sz.width() > 320 && sz.height() > 240) {
					winW = sz.width();
					winH = sz.height();
				}
			}
		}
		const int targetW = std::clamp(winW - 12, 1024, 1760);
		const int targetH = std::clamp(winH - 36, 720, 1024);
		setDimensions(targetW, targetH, true);
	}

private:
	enum class SourceFilter {
		AllPacks,
		OverridesOnly,
		TemplatesOnly,
	};

	struct SelectedLayerRef {
		int scopeIdx = -2;
		int arrayIndex = -1;
		int ind = -1;
		QString name;
	};

	void showStudioNotice(
			const QString &title,
			const QString &body,
			bool isError = false) {
		if (isError) {
			Ui::show(
				Ui::MakeInformBox(title + QStringLiteral("\n\n") + body),
				Ui::LayerOption::KeepOther);
			return;
		}
		showToast(title + QStringLiteral(": ") + body);
	}

	void applyObsidianTheme() {
		const bool isDark = Theme::IsDarkPalette();
		const auto pal = Theme::CurrentAccentPalette();
		const QString pHex = pal.primary.name(QColor::HexRgb);
		const QString bHex = pal.bright.name(QColor::HexRgb);
		const QString dHex = pal.deep.name(QColor::HexRgb);
		const QString fgHex = pal.contrastFg.name(QColor::HexRgb);

		ApplyObsidianDarkPalette(_studioRoot);

		const QString studioExtra = QStringLiteral(
			"QWidget#XenonStudioRoot QLabel { color: %7; background: transparent; }"
			"QFrame#StudioGlass { background-color: %8; border: 1px solid %9; border-radius: 12px; }"
			"QLabel#StudioTitle { color: %10; font-size: 14px; font-weight: 700; }"
			"QLabel#StudioSection { color: %11; font-size: 10px; font-weight: 700; letter-spacing: 0.7px; }"
			"QLabel#StudioMuted { color: %12; font-size: 11.5px; }"
			"QLabel#StudioBadgeOk {"
			"  background: rgba(54,204,126,34); color: %13;"
			"  border: 1px solid rgba(72,220,142,95); border-radius: 7px;"
			"  padding: 3px 8px; font-size: 11px; font-weight: 700;"
			"}"
			"QLabel#StudioBadgeWarn {"
			"  background: rgba(235,68,94,42); color: %14;"
			"  border: 1px solid rgba(245,88,114,115); border-radius: 7px;"
			"  padding: 3px 8px; font-size: 11px; font-weight: 700;"
			"}"
			"QLabel#StudioBadgeInfo {"
			"  background: %15; color: %7;"
			"  border: 1px solid %9; border-radius: 7px;"
			"  padding: 3px 8px; font-size: 11px; font-weight: 600;"
			"}"
			"QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox {"
			"  background-color: %16; color: %10;"
			"  border: 1px solid %9; border-radius: 8px;"
			"  padding: 4px 8px; font-size: 12px;"
			"  selection-background-color: %1; selection-color: %17;"
			"}"
			"QComboBox::drop-down { border: none; width: 18px; }"
			"QComboBox QAbstractItemView {"
			"  background-color: %8; color: %10;"
			"  border: 1px solid %18; outline: none;"
			"  selection-background-color: %1; selection-color: %17;"
			"}"
			"QSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::up-button, QDoubleSpinBox::down-button {"
			"  background-color: %15; border-left: 1px solid %9; width: 16px;"
			"}"
			"QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: %2; }"
			"QListWidget { background-color: %16; color: %7; border: 1px solid %9; border-radius: 9px; padding: 4px; outline: none; }"
			"QListWidget::item { border-radius: 6px; padding: 4px 6px; margin: 1px 0; color: %7; }"
			"QListWidget::item:selected { background: rgba(%4,%5,%6,58); border: 1px solid %2; color: %10; }"
			"QListWidget::item:hover { background: %19; }"
			"QTabWidget#XenonTabs::pane, QTabWidget#XenonTabs > QStackedWidget { background-color: %8; border: 1px solid %9; border-radius: 10px; }"
			"QTabBar::tab { background: %16; color: %12; border: 1px solid %9; border-bottom: none; border-top-left-radius: 8px; border-top-right-radius: 8px; padding: 5px 10px; margin-right: 3px; font-size: 11px; font-weight: 600; }"
			"QTabBar::tab:selected { background: %1; color: %17; border-color: %2; }"
			"QPushButton { background: %15; color: %7; border: 1px solid %9; border-radius: 8px; padding: 5px 9px; font-size: 11.5px; font-weight: 600; }"
			"QPushButton:hover { background: %19; border-color: %18; }"
			"QPushButton:checked, QPushButton#StudioPrimary { background: %1; border-color: %2; color: %17; }"
			"QPushButton#StudioPrimary:hover { background: %2; }"
			"QPushButton#StudioDanger { background: rgba(214,34,64,34); border-color: rgba(245,76,108,100); color: %14; }"
			"QPushButton#StudioDanger:hover { background: rgba(214,34,64,62); }"
			"QPushButton:disabled { color: %20; background: %8; border-color: %9; }"
			"QCheckBox { color: %7; font-size: 12px; spacing: 7px; background: transparent; }"
			"QCheckBox::indicator { width: 15px; height: 15px; border-radius: 4px; border: 1.5px solid %21; background: %16; }"
			"QCheckBox::indicator:checked { background: %1; border-color: %2; }"
			"QSlider::groove:horizontal { height: 5px; border-radius: 2.5px; background: %22; }"
			"QSlider::sub-page:horizontal { border-radius: 2.5px; background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 %3, stop:1 %2); }"
			"QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: #FFFFFF; border: 2px solid %1; }"
			"QScrollArea, QScrollArea#XenonScrollArea, QWidget#XenonScrollContent, QWidget#qt_scrollarea_viewport { background-color: %8; color: %10; border: none; }"
			"QScrollBar:vertical { background: %16; width: 8px; margin: 2px; border-radius: 4px; }"
			"QScrollBar::handle:vertical { background: %23; min-height: 24px; border-radius: 4px; }"
			"QScrollBar::handle:vertical:hover { background: %1; }"
			"QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
			"QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }"
			"QMenu { background-color: %8; color: %10; border: 1px solid %18; border-radius: 9px; padding: 4px; }"
			"QMenu::item { padding: 6px 14px; border-radius: 6px; color: %10; }"
			"QMenu::item:selected { background-color: %1; color: %17; }"
			"QMenu::separator { height: 1px; background: %9; margin: 4px 8px; }"
			"QSplitter::handle { background: %9; width: 2px; }")
			.arg(pHex, bHex, dHex)
			.arg(pal.primary.red())
			.arg(pal.primary.green())
			.arg(pal.primary.blue())
			.arg(
				isDark ? QStringLiteral("#EAECEF") : QStringLiteral("#1E2436"),
				isDark ? QStringLiteral("#12141D") : QStringLiteral("#FFFFFF"),
				isDark ? QStringLiteral("rgba(255,255,255,0.11)") : QStringLiteral("rgba(18,28,48,0.13)"),
				isDark ? QStringLiteral("#F4F5FA") : QStringLiteral("#141824"),
				isDark ? QStringLiteral("#9DA7BE") : QStringLiteral("#56617A"),
				isDark ? QStringLiteral("#9499AC") : QStringLiteral("#5E677E"),
				isDark ? QStringLiteral("#6EF0A8") : QStringLiteral("#15803D"),
				isDark ? QStringLiteral("#FF94A6") : QStringLiteral("#B91C3C"),
				isDark ? QStringLiteral("#191C28") : QStringLiteral("#EDF1F9"),
				isDark ? QStringLiteral("#0D0F17") : QStringLiteral("#F8FAFE"),
				fgHex,
				isDark ? QStringLiteral("rgba(255,255,255,0.22)") : QStringLiteral("rgba(18,28,48,0.24)"),
				isDark ? QStringLiteral("#232735") : QStringLiteral("#E2E8F4"),
				isDark ? QStringLiteral("#5C6074") : QStringLiteral("#9AA3B5"),
				isDark ? QStringLiteral("#525870") : QStringLiteral("#9BA5BA"),
				isDark ? QStringLiteral("#232736") : QStringLiteral("#D7DFEE"),
				isDark ? QStringLiteral("#2D3244") : QStringLiteral("#C4CDDF"));

		_studioRoot->setStyleSheet(StudioModalStyleSheet() + studioExtra);
	}

	void buildUi() {
		auto *root = new QVBoxLayout(_studioRoot);
		root->setContentsMargins(12, 6, 12, 8);
		root->setSpacing(8);

		// Compact two-row header toolbar (never overflows/clips)
		auto *headerCard = new QFrame(_studioRoot);
		headerCard->setObjectName(QStringLiteral("StudioGlass"));
		auto *hdrCol = new QVBoxLayout(headerCard);
		hdrCol->setContentsMargins(12, 8, 12, 8);
		hdrCol->setSpacing(6);

		auto *hdrTop = new QHBoxLayout();
		hdrTop->setSpacing(8);
		_targetLabel = new QLabel(QStringLiteral("Локальный редактор Lottie / .TGS"), headerCard);
		_targetLabel->setObjectName(QStringLiteral("StudioMuted"));
		hdrTop->addWidget(_targetLabel, 1);

		_metaBadge = new QLabel(QStringLiteral("1024×1024 · 60 FPS"), headerCard);
		_metaBadge->setObjectName(QStringLiteral("StudioBadgeInfo"));
		hdrTop->addWidget(_metaBadge);

		_sizeBadge = new QLabel(QStringLiteral("TGS: 0 / 64 KB"), headerCard);
		_sizeBadge->setObjectName(QStringLiteral("StudioBadgeOk"));
		hdrTop->addWidget(_sizeBadge);
		hdrCol->addLayout(hdrTop);

		auto *hdrTools = new XenonFlowLayout(6, 6);
		_undoBtn = new QPushButton(QStringLiteral("Отмена"), headerCard);
		_undoBtn->setCursor(Qt::PointingHandCursor);
		_undoBtn->setEnabled(false);
		QObject::connect(_undoBtn, &QPushButton::clicked, this, [this] { undo(); });
		hdrTools->addWidget(_undoBtn);

		_redoBtn = new QPushButton(QStringLiteral("Повтор"), headerCard);
		_redoBtn->setCursor(Qt::PointingHandCursor);
		_redoBtn->setEnabled(false);
		QObject::connect(_redoBtn, &QPushButton::clicked, this, [this] { redo(); });
		hdrTools->addWidget(_redoBtn);

		_resetBtn = new QPushButton(QStringLiteral("Сброс"), headerCard);
		_resetBtn->setCursor(Qt::PointingHandCursor);
		_resetBtn->setEnabled(false);
		QObject::connect(_resetBtn, &QPushButton::clicked, this, [this] { resetToOriginal(); });
		hdrTools->addWidget(_resetBtn);

		auto *importBtn = new QPushButton(QStringLiteral("Импорт"), headerCard);
		importBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(importBtn, &QPushButton::clicked, this, [this] { importFromFile(); });
		hdrTools->addWidget(importBtn);

		auto *exportTgsBtn = new QPushButton(QStringLiteral(".tgs"), headerCard);
		exportTgsBtn->setToolTip(QStringLiteral("Экспорт .tgs"));
		exportTgsBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(exportTgsBtn, &QPushButton::clicked, this, [this] { exportToFile(true); });
		hdrTools->addWidget(exportTgsBtn);

		auto *exportJsonBtn = new QPushButton(QStringLiteral(".json"), headerCard);
		exportJsonBtn->setToolTip(QStringLiteral("Экспорт Lottie .json"));
		exportJsonBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(exportJsonBtn, &QPushButton::clicked, this, [this] { exportToFile(false); });
		hdrTools->addWidget(exportJsonBtn);

		_addToPackBtn = new QPushButton(QStringLiteral("+ В пак"), headerCard);
		_addToPackBtn->setToolTip(QStringLiteral("Добавить текущий эмодзи/стикер в очередь создания пака"));
		_addToPackBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(_addToPackBtn, &QPushButton::clicked, this, [this] { addCurrentToPackQueue(); });
		hdrTools->addWidget(_addToPackBtn);

		_openPackCreatorBtn = new QPushButton(QStringLiteral("Стикерпак"), headerCard);
		_openPackCreatorBtn->setObjectName(QStringLiteral("StudioPrimary"));
		_openPackCreatorBtn->setToolTip(QStringLiteral("Создать настоящий стикерпак или эмодзи-пак в Telegram"));
		_openPackCreatorBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(_openPackCreatorBtn, &QPushButton::clicked, this, [this] { openPackCreatorBox(); });
		hdrTools->addWidget(_openPackCreatorBtn);
		hdrCol->addLayout(hdrTools);

		root->addWidget(headerCard);

		new QShortcut(QKeySequence::Undo, _studioRoot, [this] { undo(); });
		new QShortcut(QKeySequence::Redo, _studioRoot, [this] { redo(); });
		auto connectDeleteShortcut = [&](Qt::Key key) {
			auto *sc = new QShortcut(QKeySequence(key), _studioRoot);
			sc->setContext(Qt::WidgetWithChildrenShortcut);
			QObject::connect(sc, &QShortcut::activated, this, [this] {
				QWidget *fw = _studioRoot ? _studioRoot->focusWidget() : nullptr;
				if (qobject_cast<QLineEdit*>(fw)
						|| qobject_cast<QSpinBox*>(fw)
						|| qobject_cast<QDoubleSpinBox*>(fw)) {
					return;
				}
				deleteSelectedLayer();
			});
		};
		connectDeleteShortcut(Qt::Key_Delete);
		connectDeleteShortcut(Qt::Key_Backspace);

		// 3-column studio workspace
		auto *splitter = new QSplitter(Qt::Horizontal, _studioRoot);
		splitter->setChildrenCollapsible(false);

		auto *leftCol = buildLeftLibraryColumn();
		leftCol->setMinimumWidth(210);
		auto *centerCol = buildCenterStageColumn();
		centerCol->setMinimumWidth(380);
		auto *rightCol = buildRightInspectorColumn();
		rightCol->setMinimumWidth(330);

		splitter->addWidget(leftCol);
		splitter->addWidget(centerCol);
		splitter->addWidget(rightCol);

		splitter->setStretchFactor(0, 2);
		splitter->setStretchFactor(1, 5);
		splitter->setStretchFactor(2, 3);
		splitter->setSizes({ 240, 520, 400 });
		root->addWidget(splitter, 1);

		_statusLabel = new QLabel(QStringLiteral("Клик по элементу выделяет слой · Тяни углы/ручку для размера и поворота · Ctrl+колёсико — масштаб"), _studioRoot);
		_statusLabel->setObjectName(QStringLiteral("StudioMuted"));
		root->addWidget(_statusLabel);
	}

	QWidget *buildLeftLibraryColumn() {
		auto *card = new QFrame(this);
		card->setObjectName(QStringLiteral("StudioGlass"));
		ApplyObsidianDarkPalette(card);
		auto *lay = new QVBoxLayout(card);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(8);

		auto *hdrRow = new QHBoxLayout();
		auto *lbl = new QLabel(QStringLiteral("ЭМОДЗИ И ШАБЛОНЫ"), card);
		lbl->setObjectName(QStringLiteral("StudioSection"));
		hdrRow->addWidget(lbl);
		hdrRow->addStretch(1);

		auto *syncBtn = new QPushButton(QStringLiteral("Обновить"), card);
		syncBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(syncBtn, &QPushButton::clicked, this, [this] {
			if (const auto s = _sessionWeak.get()) {
				s->api().updateCustomEmoji();
				setStatus(QStringLiteral("Запрос списка наборов эмодзи с сервера..."));
			}
		});
		hdrRow->addWidget(syncBtn);
		lay->addLayout(hdrRow);

		// Mode pills (flow wrap cleanly even inside 210px column)
		auto *modeRow = new XenonFlowLayout(4, 4);
		_tabAllBtn = new QPushButton(QStringLiteral("Скачанные"), card);
		_tabOverridesBtn = new QPushButton(QStringLiteral("Патчи"), card);
		_tabTemplatesBtn = new QPushButton(QStringLiteral("Шаблоны"), card);
		for (auto *btn : { _tabAllBtn, _tabOverridesBtn, _tabTemplatesBtn }) {
			btn->setCheckable(true);
			btn->setCursor(Qt::PointingHandCursor);
			modeRow->addWidget(btn);
		}
		_tabAllBtn->setChecked(true);
		auto setMode = [this](SourceFilter f) {
			_sourceFilter = f;
			_tabAllBtn->setChecked(f == SourceFilter::AllPacks);
			_tabOverridesBtn->setChecked(f == SourceFilter::OverridesOnly);
			_tabTemplatesBtn->setChecked(f == SourceFilter::TemplatesOnly);
			if (_packCombo) {
				_packCombo->setVisible(f == SourceFilter::AllPacks);
			}
			rebuildEmojiGrid();
		};
		QObject::connect(_tabAllBtn, &QPushButton::clicked, this, [setMode] { setMode(SourceFilter::AllPacks); });
		QObject::connect(_tabOverridesBtn, &QPushButton::clicked, this, [setMode] { setMode(SourceFilter::OverridesOnly); });
		QObject::connect(_tabTemplatesBtn, &QPushButton::clicked, this, [setMode] { setMode(SourceFilter::TemplatesOnly); });
		lay->addLayout(modeRow);

		_searchEdit = new QLineEdit(card);
		_searchEdit->setPlaceholderText(QStringLiteral("Фильтр по названию или эмодзи..."));
		QObject::connect(_searchEdit, &QLineEdit::textChanged, this, [this] {
			rebuildEmojiGrid();
		});
		lay->addWidget(_searchEdit);

		_packCombo = new QComboBox(card);
		StyleDarkCombo(_packCombo);
		QObject::connect(_packCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
			loadSelectedPackFromServerIfNeeded();
			rebuildEmojiGrid();
		});
		lay->addWidget(_packCombo);

		_emojiList = new QListWidget(card);
		ApplyObsidianDarkPalette(_emojiList);
		_emojiList->setViewMode(QListWidget::IconMode);
		_emojiList->setResizeMode(QListWidget::Adjust);
		_emojiList->setIconSize(QSize(44, 44));
		_emojiList->setGridSize(QSize(72, 74));
		_emojiList->setSpacing(4);
		_emojiList->setWordWrap(true);
		QObject::connect(_emojiList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
			onEmojiGridItemClicked(item);
		});
		lay->addWidget(_emojiList, 1);

		return card;
	}

	QWidget *buildCenterStageColumn() {
		auto *col = new QWidget(this);
		auto *lay = new QVBoxLayout(col);
		lay->setContentsMargins(0, 0, 0, 0);
		lay->setSpacing(10);

		// Canvas + Timeline Card
		auto *stageCard = new QFrame(col);
		stageCard->setObjectName(QStringLiteral("StudioGlass"));
		auto *stageLay = new QVBoxLayout(stageCard);
		stageLay->setContentsMargins(12, 10, 12, 12);
		stageLay->setSpacing(8);

		auto *stageHdr = new XenonFlowLayout(6, 4);
		auto *stageTitle = new QLabel(QStringLiteral("ЖИВОЙ ПРЕВЬЮ 60 FPS"), stageCard);
		stageTitle->setObjectName(QStringLiteral("StudioSection"));
		stageHdr->addWidget(stageTitle);

		auto *pickHint = new QLabel(QStringLiteral("· тяни углы/верхнюю ручку"), stageCard);
		pickHint->setObjectName(QStringLiteral("StudioMuted"));
		stageHdr->addWidget(pickHint);

		auto *bgToggle = new QCheckBox(QStringLiteral("Тёмная сетка"), stageCard);
		bgToggle->setChecked(true);
		QObject::connect(bgToggle, &QCheckBox::toggled, this, [this](bool dark) {
			if (_canvas) {
				_canvas->setCheckerboardDark(dark);
			}
		});
		stageHdr->addWidget(bgToggle);
		stageLay->addLayout(stageHdr);

		// Solo-layer preview banner with dedicated Exit button
		const bool isDarkTheme = Xenongram::Theme::IsDarkPalette();
		const auto accPal = Xenongram::Theme::ActiveAccentPalette();
		_layerPreviewBanner = new QFrame(stageCard);
		_layerPreviewBanner->setStyleSheet(QStringLiteral(
			"QFrame { background: rgba(%1, %2, %3, %4); border: 1px solid rgba(%5, %6, %7, 150); border-radius: 9px; }")
			.arg(accPal.primary.red())
			.arg(accPal.primary.green())
			.arg(accPal.primary.blue())
			.arg(isDarkTheme ? 42 : 28)
			.arg(accPal.bright.red())
			.arg(accPal.bright.green())
			.arg(accPal.bright.blue()));
		auto *bannerRow = new QHBoxLayout(_layerPreviewBanner);
		bannerRow->setContentsMargins(10, 5, 8, 5);
		bannerRow->setSpacing(8);
		_layerPreviewLabel = new QLabel(QStringLiteral("Превью только слоя"), _layerPreviewBanner);
		_layerPreviewLabel->setStyleSheet(QStringLiteral(
			"color: %1; font-size: 11.5px; font-weight: 700; background: transparent; border: none;")
			.arg(isDarkTheme ? QStringLiteral("#FFF1F2") : QStringLiteral("#881337")));
		bannerRow->addWidget(_layerPreviewLabel, 1);
		auto *exitPreviewBtn = new QPushButton(QStringLiteral("Выйти из превью"), _layerPreviewBanner);
		exitPreviewBtn->setCursor(Qt::PointingHandCursor);
		exitPreviewBtn->setMinimumWidth(124);
		exitPreviewBtn->setStyleSheet(QStringLiteral(
			"padding: 4px 10px; font-size: 11px; font-weight: 700; background: %1; border: 1px solid %2; color: %3; border-radius: 7px;")
			.arg(accPal.primary.name(QColor::HexRgb), accPal.bright.name(QColor::HexRgb), accPal.textOnAccent.name(QColor::HexRgb)));
		QObject::connect(exitPreviewBtn, &QPushButton::clicked, this, [this] {
			exitLayerSoloPreview();
		});
		bannerRow->addWidget(exitPreviewBtn);
		_layerPreviewBanner->hide();
		stageLay->addWidget(_layerPreviewBanner);

		_canvas = new LottiePreviewCanvas(stageCard);
		_canvas->onFrameUpdated = [this](int cur, int total) {
			if (!_timelineSlider || !_frameLabel) {
				return;
			}
			const int maxF = std::max(0, total - 1);
			if (_timelineSlider->maximum() != maxF) {
				_timelineSlider->setRange(0, maxF);
			}
			if (!_scrubbingSlider) {
				QSignalBlocker blocker(_timelineSlider);
				_timelineSlider->setValue(std::clamp(cur, 0, maxF));
			}
			_frameLabel->setText(QStringLiteral("Кадр %1 / %2").arg(cur + 1).arg(std::max(1, total)));
		};
		_canvas->onLoadError = [this](const QString &err) {
			setStatus(err);
		};
		_canvas->onLayerClicked = [this](int scopeIdx, int arrayIndex) {
			selectLayerFromCanvas(scopeIdx, arrayIndex);
		};
		_canvas->onDragStarted = [this] {
			if (_selectedLayer.arrayIndex < 0) {
				return;
			}
			_dragBaseDoc = _docJson;
			_dragActive = true;
			if (_canvas && _canvas->isPlaying()) {
				_canvas->setPlaying(false);
				if (_playPauseBtn) {
					_playPauseBtn->setText(QStringLiteral("Пуск"));
				}
			}
		};
		_canvas->onDragPreview = [this](double dx, double dy, double scaleFactor, double rotDeg, const QString &hud) {
			if (!_dragActive || _dragBaseDoc.isEmpty() || _selectedLayer.arrayIndex < 0) {
				return;
			}
			QJsonObject previewDoc = _dragBaseDoc;
			if (LottieEdit::ApplyLayerTransformDelta(
					previewDoc,
					_selectedLayer.scopeIdx,
					_selectedLayer.arrayIndex,
					dx,
					dy,
					scaleFactor,
					rotDeg,
					1.0)) {
				_docJson = previewDoc;
				const QJsonObject canvasDoc = _soloPreviewLayer
					? LottieEdit::BuildIsolatedLayerJson(
						previewDoc,
						_soloPreviewLayer->scopeIdx,
						_soloPreviewLayer->arrayIndex,
						true)
					: previewDoc;
				const QByteArray compactJson = LottieEdit::ExportCompactJsonBytes(canvasDoc, false);
				if (_canvas) {
					_canvas->setLiveDragPreview(canvasDoc, compactJson, hud);
				}
				_meta = LottieEdit::InspectDocument(_docJson);
				syncSelectedLayerInspector();
			}
		};
		_canvas->onDragCommit = [this](double dx, double dy, double scaleFactor, double rotDeg, bool cancelled) {
			if (!_dragActive) {
				return;
			}
			_dragActive = false;
			if (_canvas) {
				_canvas->clearHudText();
			}
			const bool noop = cancelled || (std::abs(dx) < 0.25 && std::abs(dy) < 0.25
				&& std::abs(scaleFactor - 1.0) < 0.004 && std::abs(rotDeg) < 0.25);
			_docJson = _dragBaseDoc;
			_dragBaseDoc = QJsonObject();
			if (noop) {
				refreshAllAfterDocChange();
				return;
			}
			applyDocMutation(QStringLiteral("Трансформация на холсте"), [&](QJsonObject &doc) {
				return LottieEdit::ApplyLayerTransformDelta(
					doc,
					_selectedLayer.scopeIdx,
					_selectedLayer.arrayIndex,
					dx,
					dy,
					scaleFactor,
					rotDeg,
					1.0);
			});
		};
		_canvas->onWheelTransform = [this](double scaleFactor, double rotDeg) {
			if (_selectedLayer.arrayIndex < 0) {
				return;
			}
			applyDocMutation(
				std::abs(rotDeg) > 1e-4 ? QStringLiteral("Поворот слоя") : QStringLiteral("Масштаб слоя"),
				[&](QJsonObject &doc) {
					return LottieEdit::ApplyLayerTransformDelta(
						doc,
						_selectedLayer.scopeIdx,
						_selectedLayer.arrayIndex,
						0.0,
						0.0,
						scaleFactor,
						rotDeg,
						1.0);
				});
		};
		stageLay->addWidget(_canvas, 1);

		// Timeline scrubber row
		auto *transport = new QHBoxLayout();
		transport->setSpacing(8);

		_playPauseBtn = new QPushButton(QStringLiteral("Пауза"), stageCard);
		_playPauseBtn->setCursor(Qt::PointingHandCursor);
		_playPauseBtn->setMinimumWidth(82);
		QObject::connect(_playPauseBtn, &QPushButton::clicked, this, [this] {
			if (!_canvas) {
				return;
			}
			const bool nextPlay = !_canvas->isPlaying();
			_canvas->setPlaying(nextPlay);
			_playPauseBtn->setText(nextPlay ? QStringLiteral("Пауза") : QStringLiteral("Пуск"));
		});
		transport->addWidget(_playPauseBtn);

		_timelineSlider = new QSlider(Qt::Horizontal, stageCard);
		_timelineSlider->setRange(0, 60);
		QObject::connect(_timelineSlider, &QSlider::sliderPressed, this, [this] {
			_scrubbingSlider = true;
			if (_canvas && _canvas->isPlaying()) {
				_canvas->setPlaying(false);
				if (_playPauseBtn) {
					_playPauseBtn->setText(QStringLiteral("Пуск"));
				}
			}
		});
		QObject::connect(_timelineSlider, &QSlider::sliderReleased, this, [this] {
			_scrubbingSlider = false;
		});
		QObject::connect(_timelineSlider, &QSlider::valueChanged, this, [this](int frame) {
			if (_scrubbingSlider || (_canvas && !_canvas->isPlaying())) {
				if (_canvas) {
					_canvas->seekToFrame(frame);
				}
			}
		});
		transport->addWidget(_timelineSlider, 1);

		_frameLabel = new QLabel(QStringLiteral("Кадр 1 / 60"), stageCard);
		_frameLabel->setObjectName(QStringLiteral("StudioMuted"));
		_frameLabel->setMinimumWidth(92);
		transport->addWidget(_frameLabel);
		stageLay->addLayout(transport);

		// Quick transform strip for direct layer scale/rotate/flip/center on stage (wraps cleanly)
		auto *quickBar = new XenonFlowLayout(4, 4);
		auto addStageQuick = [&](const QString &txt, const QString &tip, auto fn) {
			auto *b = new QPushButton(txt, stageCard);
			b->setCursor(Qt::PointingHandCursor);
			b->setToolTip(tip);
			b->setStyleSheet(QStringLiteral("padding: 4px 8px; font-size: 11px;"));
			QObject::connect(b, &QPushButton::clicked, this, fn);
			quickBar->addWidget(b);
		};
		addStageQuick(QStringLiteral("-15%"), QStringLiteral("Уменьшить выбранный слой"), [this] {
			if (_selectedLayer.arrayIndex < 0) return;
			applyDocMutation(QStringLiteral("Уменьшение слоя"), [&](QJsonObject &doc) {
				return LottieEdit::ApplyLayerTransformDelta(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex, 0.0, 0.0, 0.85, 0.0, 1.0);
			});
		});
		addStageQuick(QStringLiteral("+15%"), QStringLiteral("Увеличить выбранный слой"), [this] {
			if (_selectedLayer.arrayIndex < 0) return;
			applyDocMutation(QStringLiteral("Увеличение слоя"), [&](QJsonObject &doc) {
				return LottieEdit::ApplyLayerTransformDelta(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex, 0.0, 0.0, 1.15, 0.0, 1.0);
			});
		});
		addStageQuick(QStringLiteral("-15°"), QStringLiteral("Повернуть влево"), [this] {
			if (_selectedLayer.arrayIndex < 0) return;
			applyDocMutation(QStringLiteral("Поворот -15°"), [&](QJsonObject &doc) {
				return LottieEdit::ApplyLayerTransformDelta(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex, 0.0, 0.0, 1.0, -15.0, 1.0);
			});
		});
		addStageQuick(QStringLiteral("+15°"), QStringLiteral("Повернуть вправо"), [this] {
			if (_selectedLayer.arrayIndex < 0) return;
			applyDocMutation(QStringLiteral("Поворот +15°"), [&](QJsonObject &doc) {
				return LottieEdit::ApplyLayerTransformDelta(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex, 0.0, 0.0, 1.0, 15.0, 1.0);
			});
		});
		addStageQuick(QStringLiteral("Отр.X"), QStringLiteral("Отразить по горизонтали"), [this] {
			if (_selectedLayer.arrayIndex < 0) return;
			applyDocMutation(QStringLiteral("Отражение X"), [&](QJsonObject &doc) {
				return LottieEdit::FlipLayer(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex, true, false);
			});
		});
		addStageQuick(QStringLiteral("Отр.Y"), QStringLiteral("Отразить по вертикали"), [this] {
			if (_selectedLayer.arrayIndex < 0) return;
			applyDocMutation(QStringLiteral("Отражение Y"), [&](QJsonObject &doc) {
				return LottieEdit::FlipLayer(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex, false, true);
			});
		});
		addStageQuick(QStringLiteral("Центр"), QStringLiteral("Поместить слой в центр"), [this] {
			if (_selectedLayer.arrayIndex < 0) return;
			applyDocMutation(QStringLiteral("Центрирование слоя"), [&](QJsonObject &doc) {
				return LottieEdit::CenterLayerInComp(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex);
			});
		});
		stageLay->addLayout(quickBar);

		lay->addWidget(stageCard, 3);

		// Layer tree card
		auto *layerCard = new QFrame(col);
		layerCard->setObjectName(QStringLiteral("StudioGlass"));
		auto *layerLay = new QVBoxLayout(layerCard);
		layerLay->setContentsMargins(12, 10, 12, 10);
		layerLay->setSpacing(6);

		auto *layerHdr = new XenonFlowLayout(5, 4);
		auto *layerTitle = new QLabel(QStringLiteral("СЛОИ (ПКМ — ПРИКРЕПИТЬ)"), layerCard);
		layerTitle->setObjectName(QStringLiteral("StudioSection"));
		layerHdr->addWidget(layerTitle);

		auto addSmallBtn = [&](const QString &label, auto fn) {
			auto *btn = new QPushButton(label, layerCard);
			btn->setCursor(Qt::PointingHandCursor);
			btn->setStyleSheet(QStringLiteral("padding: 4px 9px; font-size: 11px;"));
			QObject::connect(btn, &QPushButton::clicked, this, fn);
			layerHdr->addWidget(btn);
			return btn;
		};
		addSmallBtn(QStringLiteral("Вверх"), [this] { moveSelectedLayer(-1); });
		addSmallBtn(QStringLiteral("Вниз"), [this] { moveSelectedLayer(1); });
		addSmallBtn(QStringLiteral("Соло"), [this] { soloSelectedLayer(); });
		addSmallBtn(QStringLiteral("Дубль"), [this] { duplicateSelectedLayer(); });
		auto *delBtn = addSmallBtn(QStringLiteral("Удалить"), [this] { deleteSelectedLayer(); });
		delBtn->setObjectName(QStringLiteral("StudioDanger"));

		layerLay->addLayout(layerHdr);

		_layerList = new QListWidget(layerCard);
		_layerList->setContextMenuPolicy(Qt::CustomContextMenu);
		QObject::connect(_layerList, &QListWidget::currentRowChanged, this, [this](int row) {
			onLayerSelectionChanged(row);
		});
		QObject::connect(_layerList, &QListWidget::customContextMenuRequested, this, [this](const QPoint &pt) {
			if (auto *item = _layerList->itemAt(pt)) {
				_layerList->setCurrentItem(item);
				showLayerContextMenu(
					_layerList->viewport()->mapToGlobal(pt),
					item->data(Qt::UserRole).toInt(),
					item->data(Qt::UserRole + 1).toInt());
			}
		});
		layerLay->addWidget(_layerList, 1);
		ApplyObsidianDarkPalette(layerCard);
		ApplyObsidianDarkPalette(_layerList);

		lay->addWidget(layerCard, 2);
		return col;
	}

	QWidget *buildRightInspectorColumn() {
		auto *card = new QFrame(this);
		card->setObjectName(QStringLiteral("StudioGlass"));
		ApplyObsidianDarkPalette(card);
		auto *lay = new QVBoxLayout(card);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(8);

		auto *hdr = new QLabel(QStringLiteral("ИНСПЕКТОР СВОЙСТВ"), card);
		hdr->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(hdr);

		auto *tabs = new QTabWidget(card);
		tabs->setObjectName(QStringLiteral("XenonTabs"));
		ApplyObsidianDarkPalette(tabs);
		tabs->addTab(buildLayerTab(), QStringLiteral("Слой"));
		tabs->addTab(buildColorsTab(), QStringLiteral("Цвета"));
		tabs->addTab(buildTextTab(), QStringLiteral("Текст"));
		tabs->addTab(buildEffectsTab(), QStringLiteral("Эффекты"));
		for (auto *sw : tabs->findChildren<QStackedWidget*>()) {
			sw->setAutoFillBackground(true);
			ApplyObsidianDarkPalette(sw);
		}
		lay->addWidget(tabs, 1);

		return card;
	}

	QWidget *buildLayerTab() {
		QWidget *box = nullptr;
		auto *scroll = CreateDarkScrollArea(this, &box);
		auto *lay = new QVBoxLayout(box);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(9);

		_selectedLayerBadge = new QLabel(QStringLiteral("Слой не выбран"), box);
		_selectedLayerBadge->setObjectName(QStringLiteral("StudioBadgeInfo"));
		_selectedLayerBadge->setWordWrap(true);
		lay->addWidget(_selectedLayerBadge);

		_layerVisibleCheck = new QCheckBox(QStringLiteral("Видимый слой"), box);
		QObject::connect(_layerVisibleCheck, &QCheckBox::toggled, this, [this](bool vis) {
			if (_updatingInspector || _selectedLayer.arrayIndex < 0) {
				return;
			}
			applyDocMutation(QStringLiteral("Видимость слоя"), [&](QJsonObject &doc) {
				return LottieEdit::SetLayerHidden(
					doc,
					_selectedLayer.scopeIdx,
					_selectedLayer.arrayIndex,
					!vis);
			});
		});
		lay->addWidget(_layerVisibleCheck);

		auto *parRow = new QHBoxLayout();
		auto *parLbl = new QLabel(QStringLiteral("Родитель:"), box);
		parLbl->setObjectName(QStringLiteral("StudioMuted"));
		parRow->addWidget(parLbl);
		_layerParentCombo = new QComboBox(box);
		StyleDarkCombo(_layerParentCombo);
		QObject::connect(_layerParentCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
			if (_updatingInspector || _selectedLayer.arrayIndex < 0 || !_layerParentCombo) {
				return;
			}
			const int targetParentInd = _layerParentCombo->currentData().toInt();
			applyDocMutation(
				targetParentInd >= 0
					? QStringLiteral("Прикрепить к #%1").arg(targetParentInd)
					: QStringLiteral("Открепить слой"),
				[&](QJsonObject &doc) {
					return LottieEdit::SetLayerParent(
						doc,
						_selectedLayer.scopeIdx,
						_selectedLayer.arrayIndex,
						targetParentInd);
				});
		});
		parRow->addWidget(_layerParentCombo, 1);
		lay->addLayout(parRow);

		auto *posGrid = new QGridLayout();
		posGrid->setSpacing(6);

		auto makeSpin = [&](double minV, double maxV, double step, const QString &suffix) {
			auto *sp = new QDoubleSpinBox(box);
			sp->setRange(minV, maxV);
			sp->setSingleStep(step);
			sp->setDecimals(1);
			if (!suffix.isEmpty()) {
				sp->setSuffix(suffix);
			}
			return sp;
		};

		_trXSpin = makeSpin(-2048.0, 2048.0, 4.0, QStringLiteral(" px"));
		_trYSpin = makeSpin(-2048.0, 2048.0, 4.0, QStringLiteral(" px"));
		_trScaleSpin = makeSpin(5.0, 600.0, 5.0, QStringLiteral("%"));
		_trRotSpin = makeSpin(-720.0, 720.0, 5.0, QStringLiteral("°"));
		_trOpacitySpin = makeSpin(0.0, 100.0, 5.0, QStringLiteral("%"));
		_trIpSpin = makeSpin(0.0, 9999.0, 1.0, QString());
		_trOpSpin = makeSpin(1.0, 9999.0, 1.0, QString());

		posGrid->addWidget(new QLabel(QStringLiteral("Позиция X:"), box), 0, 0);
		posGrid->addWidget(_trXSpin, 0, 1);
		posGrid->addWidget(new QLabel(QStringLiteral("Позиция Y:"), box), 0, 2);
		posGrid->addWidget(_trYSpin, 0, 3);

		posGrid->addWidget(new QLabel(QStringLiteral("Масштаб:"), box), 1, 0);
		posGrid->addWidget(_trScaleSpin, 1, 1);
		posGrid->addWidget(new QLabel(QStringLiteral("Поворот:"), box), 1, 2);
		posGrid->addWidget(_trRotSpin, 1, 3);

		posGrid->addWidget(new QLabel(QStringLiteral("Непрозр.:"), box), 2, 0);
		posGrid->addWidget(_trOpacitySpin, 2, 1);
		posGrid->addWidget(new QLabel(QStringLiteral("Кадр IP / OP:"), box), 3, 0);
		posGrid->addWidget(_trIpSpin, 3, 1);
		posGrid->addWidget(_trOpSpin, 3, 2, 1, 2);

		lay->addLayout(posGrid);

		for (auto *sp : { _trXSpin, _trYSpin, _trScaleSpin, _trRotSpin, _trOpacitySpin, _trIpSpin, _trOpSpin }) {
			QObject::connect(sp, &QDoubleSpinBox::editingFinished, this, [this] {
				if (!_updatingInspector && _selectedLayer.arrayIndex >= 0) {
					applySelectedLayerTransformFromSpins();
				}
			});
		}

		auto *applyTransformBtn = new QPushButton(QStringLiteral("Применить трансформацию и тайминг"), box);
		applyTransformBtn->setObjectName(QStringLiteral("StudioPrimary"));
		applyTransformBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(applyTransformBtn, &QPushButton::clicked, this, [this] {
			applySelectedLayerTransformFromSpins();
		});
		lay->addWidget(applyTransformBtn);

		// Quick nudges (wrap cleanly at narrow widths)
		auto *nudgeRow = new XenonFlowLayout(4, 4);
		auto addNudge = [&](const QString &t, double dx, double dy, double s, double r) {
			auto *b = new QPushButton(t, box);
			b->setCursor(Qt::PointingHandCursor);
			QObject::connect(b, &QPushButton::clicked, this, [this, dx, dy, s, r] {
				if (_selectedLayer.arrayIndex < 0) {
					return;
				}
				applyDocMutation(QStringLiteral("Сдвиг слоя"), [&](QJsonObject &doc) {
					return LottieEdit::ApplyLayerTransformDelta(
						doc,
						_selectedLayer.scopeIdx,
						_selectedLayer.arrayIndex,
						dx,
						dy,
						s,
						r,
						1.0);
				});
			});
			nudgeRow->addWidget(b);
		};
		addNudge(QStringLiteral("←"), -10.0, 0.0, 1.0, 0.0);
		addNudge(QStringLiteral("→"), 10.0, 0.0, 1.0, 0.0);
		addNudge(QStringLiteral("↑"), 0.0, -10.0, 1.0, 0.0);
		addNudge(QStringLiteral("↓"), 0.0, 10.0, 1.0, 0.0);
		addNudge(QStringLiteral("+10%"), 0.0, 0.0, 1.1, 0.0);
		addNudge(QStringLiteral("-10%"), 0.0, 0.0, 0.9, 0.0);
		addNudge(QStringLiteral("+15°"), 0.0, 0.0, 1.0, 15.0);
		lay->addLayout(nudgeRow);

		// Flip & Center row (wrap cleanly)
		auto *alignRow = new XenonFlowLayout(4, 4);
		auto addAlignBtn = [&](const QString &label, auto fn) {
			auto *b = new QPushButton(label, box);
			b->setCursor(Qt::PointingHandCursor);
			QObject::connect(b, &QPushButton::clicked, this, fn);
			alignRow->addWidget(b);
		};
		addAlignBtn(QStringLiteral("Отр. гориз."), [this] {
			if (_selectedLayer.arrayIndex < 0) return;
			applyDocMutation(QStringLiteral("Отражение X"), [&](QJsonObject &doc) {
				return LottieEdit::FlipLayer(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex, true, false);
			});
		});
		addAlignBtn(QStringLiteral("Отр. верт."), [this] {
			if (_selectedLayer.arrayIndex < 0) return;
			applyDocMutation(QStringLiteral("Отражение Y"), [&](QJsonObject &doc) {
				return LottieEdit::FlipLayer(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex, false, true);
			});
		});
		addAlignBtn(QStringLiteral("В центр"), [this] {
			if (_selectedLayer.arrayIndex < 0) return;
			applyDocMutation(QStringLiteral("Центрирование"), [&](QJsonObject &doc) {
				return LottieEdit::CenterLayerInComp(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex);
			});
		});
		lay->addLayout(alignRow);

		// Vector shape generator
		auto *shapeLbl = new QLabel(QStringLiteral("+ ДОБАВИТЬ ВЕКТОРНУЮ ФИГУРУ"), box);
		shapeLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(shapeLbl);

		auto *shapeGrid = new QGridLayout();
		shapeGrid->setSpacing(5);
		const std::array<std::pair<QString, LottieEdit::VectorShapeKind>, 6> kShapes = {{
			{ QStringLiteral("Круг"), LottieEdit::VectorShapeKind::Circle },
			{ QStringLiteral("Прямоуг."), LottieEdit::VectorShapeKind::RoundedRect },
			{ QStringLiteral("Звезда"), LottieEdit::VectorShapeKind::Star },
			{ QStringLiteral("Сердце"), LottieEdit::VectorShapeKind::Heart },
			{ QStringLiteral("Ромб"), LottieEdit::VectorShapeKind::Diamond },
			{ QStringLiteral("Кольцо"), LottieEdit::VectorShapeKind::Ring },
		}};
		for (int i = 0; i < int(kShapes.size()); ++i) {
			auto *sb = new QPushButton(kShapes[i].first, box);
			sb->setCursor(Qt::PointingHandCursor);
			const auto kind = kShapes[i].second;
			const QString shapeName = kShapes[i].first;
			QObject::connect(sb, &QPushButton::clicked, this, [this, kind, shapeName] {
				const auto pal = Theme::CurrentAccentPalette();
				applyDocMutation(QStringLiteral("Фигура: %1").arg(shapeName), [&](QJsonObject &doc) {
					return LottieEdit::AddVectorShapeLayer(doc, kind, pal.primary, pal.bright, 4.0, 160.0);
				});
			});
			shapeGrid->addWidget(sb, i / 3, i % 3);
		}
		lay->addLayout(shapeGrid);

		// Keyframe motion presets
		auto *motionLbl = new QLabel(QStringLiteral("АНИМАЦИЯ СЛОЯ (KEYFRAMES)"), box);
		motionLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(motionLbl);

		auto *motionGrid = new QGridLayout();
		motionGrid->setSpacing(5);
		const std::array<std::pair<QString, LottieEdit::LayerMotionKind>, 6> kMotions = {{
			{ QStringLiteral("Пульс"), LottieEdit::LayerMotionKind::Pulse },
			{ QStringLiteral("Вращение"), LottieEdit::LayerMotionKind::Spin },
			{ QStringLiteral("Прыжок"), LottieEdit::LayerMotionKind::Bounce },
			{ QStringLiteral("Парение"), LottieEdit::LayerMotionKind::FloatY },
			{ QStringLiteral("Появление"), LottieEdit::LayerMotionKind::PopIn },
			{ QStringLiteral("Тряска"), LottieEdit::LayerMotionKind::Shake },
		}};
		for (int i = 0; i < int(kMotions.size()); ++i) {
			auto *mb = new QPushButton(kMotions[i].first, box);
			mb->setCursor(Qt::PointingHandCursor);
			const auto mkind = kMotions[i].second;
			const QString mname = kMotions[i].first;
			QObject::connect(mb, &QPushButton::clicked, this, [this, mkind, mname] {
				if (_selectedLayer.arrayIndex < 0) {
					return;
				}
				applyDocMutation(QStringLiteral("Анимация: %1").arg(mname), [&](QJsonObject &doc) {
					return LottieEdit::ApplyLayerMotionPreset(
						doc,
						_selectedLayer.scopeIdx,
						_selectedLayer.arrayIndex,
						mkind);
				});
			});
			motionGrid->addWidget(mb, i / 3, i % 3);
		}
		lay->addLayout(motionGrid);

		// Stroke scaler (matching userbot outlineThickness capability)
		auto *strokeLbl = new QLabel(QStringLiteral("ТОЛЩИНА ОБВОДКИ (STROKE)"), box);
		strokeLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(strokeLbl);

		auto *strokeRow = new QHBoxLayout();
		_strokeScaleSpin = makeSpin(20.0, 400.0, 10.0, QStringLiteral("%"));
		_strokeScaleSpin->setValue(125.0);
		strokeRow->addWidget(_strokeScaleSpin, 1);

		auto *applyStrokeLayerBtn = new QPushButton(QStringLiteral("К слою"), box);
		applyStrokeLayerBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(applyStrokeLayerBtn, &QPushButton::clicked, this, [this] {
			if (_selectedLayer.arrayIndex < 0) {
				return;
			}
			const double f = _strokeScaleSpin->value() / 100.0;
			applyDocMutation(QStringLiteral("Обводка слоя"), [&](QJsonObject &doc) {
				return LottieEdit::ScaleStrokeWidths(
					doc,
					f,
					_selectedLayer.scopeIdx,
					_selectedLayer.arrayIndex) > 0;
			});
		});
		strokeRow->addWidget(applyStrokeLayerBtn);

		auto *applyStrokeAllBtn = new QPushButton(QStringLiteral("Ко всему"), box);
		applyStrokeAllBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(applyStrokeAllBtn, &QPushButton::clicked, this, [this] {
			const double f = _strokeScaleSpin->value() / 100.0;
			applyDocMutation(QStringLiteral("Обводка эмодзи"), [&](QJsonObject &doc) {
				return LottieEdit::ScaleStrokeWidths(doc, f, -2, -1) > 0;
			});
		});
		strokeRow->addWidget(applyStrokeAllBtn);
		lay->addLayout(strokeRow);

		lay->addStretch(1);
		return scroll;
	}

	QWidget *buildColorsTab() {
		QWidget *box = nullptr;
		auto *scroll = CreateDarkScrollArea(this, &box);
		auto *lay = new QVBoxLayout(box);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(8);

		auto *ctrlRow = new XenonFlowLayout(6, 6);
		auto *colorScopeWrap = new XenonWrapCheck(QStringLiteral("Только выбранный слой"), box);
		_colorScopeSelectedCheck = colorScopeWrap->check();
		QObject::connect(_colorScopeSelectedCheck, &QCheckBox::toggled, this, [this] {
			rebuildPaletteList();
		});
		ctrlRow->addWidget(colorScopeWrap);

		_colorFilterCombo = new QComboBox(box);
		StyleDarkCombo(_colorFilterCombo);
		_colorFilterCombo->addItem(QStringLiteral("Все каналы"), int(LottieEdit::ColorChannelFilter::All));
		_colorFilterCombo->addItem(QStringLiteral("Только заливка"), int(LottieEdit::ColorChannelFilter::FillOnly));
		_colorFilterCombo->addItem(QStringLiteral("Только обводка"), int(LottieEdit::ColorChannelFilter::StrokeOnly));
		QObject::connect(_colorFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
			rebuildPaletteList();
		});
		ctrlRow->addWidget(_colorFilterCombo);
		lay->addLayout(ctrlRow);

		auto colorTargetParams = [this]() {
			const auto filter = static_cast<LottieEdit::ColorChannelFilter>(
				_colorFilterCombo ? _colorFilterCombo->currentData().toInt() : 0);
			const bool onlySelected = _colorScopeSelectedCheck
				&& _colorScopeSelectedCheck->isChecked()
				&& _selectedLayer.arrayIndex >= 0;
			const int scope = onlySelected ? _selectedLayer.scopeIdx : -2;
			const int layerIdx = onlySelected ? _selectedLayer.arrayIndex : -1;
			return std::tuple<LottieEdit::ColorChannelFilter, int, int>(filter, scope, layerIdx);
		};

		// One-click color presets
		auto *presetLbl = new QLabel(QStringLiteral("ПРЕСЕТЫ ПЕРЕКРАСКИ"), box);
		presetLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(presetLbl);

		auto *presetGrid = new QGridLayout();
		presetGrid->setSpacing(5);
		const std::array<std::pair<QString, LottieEdit::ColorPresetKind>, 7> kPresets = {{
			{ QStringLiteral("Акцент"), LottieEdit::ColorPresetKind::Accent },
			{ QStringLiteral("Золото"), LottieEdit::ColorPresetKind::GoldWarm },
			{ QStringLiteral("Кибер-циан"), LottieEdit::ColorPresetKind::CyberCyan },
			{ QStringLiteral("Кримзон"), LottieEdit::ColorPresetKind::CrimsonNeon },
			{ QStringLiteral("Изумруд"), LottieEdit::ColorPresetKind::EmeraldMint },
			{ QStringLiteral("Фиолет"), LottieEdit::ColorPresetKind::VioletGlow },
			{ QStringLiteral("Ч/Б Моно"), LottieEdit::ColorPresetKind::Monochrome },
		}};
		for (int i = 0; i < int(kPresets.size()); ++i) {
			auto *pb = new QPushButton(kPresets[i].first, box);
			if (i == 0) {
				pb->setObjectName(QStringLiteral("StudioPrimary"));
			}
			pb->setCursor(Qt::PointingHandCursor);
			const auto kind = kPresets[i].second;
			const QString pname = kPresets[i].first;
			QObject::connect(pb, &QPushButton::clicked, this, [this, colorTargetParams, kind, pname] {
				const auto [filter, scope, layerIdx] = colorTargetParams();
				const QColor acc = Theme::AccentColor();
				applyDocMutation(QStringLiteral("Пресет: %1").arg(pname), [&](QJsonObject &doc) {
					return LottieEdit::ApplyColorPreset(doc, kind, acc, filter, scope, layerIdx) > 0;
				});
			});
			presetGrid->addWidget(pb, i / 3, i % 3);
		}
		lay->addLayout(presetGrid);

		// Hue / Saturation / Brightness sliders
		auto *hsvLbl = new QLabel(QStringLiteral("ТОН / НАСЫЩЕННОСТЬ / ЯРКОСТЬ (HSV)"), box);
		hsvLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(hsvLbl);

		auto makeSliderRow = [&](const QString &name, int minV, int maxV, int defV, const QString &unit, QSlider *&outS, QLabel *&outL) {
			auto *row = new QHBoxLayout();
			auto *nl = new QLabel(name, box);
			nl->setMinimumWidth(62);
			nl->setObjectName(QStringLiteral("StudioMuted"));
			row->addWidget(nl);

			outS = new QSlider(Qt::Horizontal, box);
			outS->setRange(minV, maxV);
			outS->setValue(defV);
			row->addWidget(outS, 1);

			outL = new QLabel(QStringLiteral("%1%2").arg(defV).arg(unit), box);
			outL->setMinimumWidth(48);
			outL->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
			outL->setObjectName(QStringLiteral("StudioMuted"));
			row->addWidget(outL);

			QObject::connect(outS, &QSlider::valueChanged, this, [outL, unit](int val) {
				outL->setText(QStringLiteral("%1%2").arg(val).arg(unit));
			});
			lay->addLayout(row);
		};
		makeSliderRow(QStringLiteral("Тон:"), -180, 180, 0, QStringLiteral("°"), _hueSlider, _hueValueLabel);
		makeSliderRow(QStringLiteral("Насыщ.:"), 20, 200, 100, QStringLiteral("%"), _satSlider, _satValueLabel);
		makeSliderRow(QStringLiteral("Яркость:"), 40, 180, 100, QStringLiteral("%"), _valSlider, _valValueLabel);

		auto *tintWrap = new XenonWrapCheck(QStringLiteral("Тонировать также белые / чёрные / серые слои"), box);
		_tintNeutralsCheck = tintWrap->check();
		_tintNeutralsCheck->setChecked(true);
		lay->addWidget(tintWrap);

		auto *hsvBtnRow = new QHBoxLayout();
		auto *applyHsvBtn = new QPushButton(QStringLiteral("Применить тон и яркость"), box);
		applyHsvBtn->setObjectName(QStringLiteral("StudioPrimary"));
		applyHsvBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(applyHsvBtn, &QPushButton::clicked, this, [this, colorTargetParams] {
			const int deg = _hueSlider ? _hueSlider->value() : 0;
			const int sat = _satSlider ? _satSlider->value() : 100;
			const int val = _valSlider ? _valSlider->value() : 100;
			if (deg == 0 && sat == 100 && val == 100) {
				return;
			}
			const auto [filter, scope, layerIdx] = colorTargetParams();
			const bool tintNeut = _tintNeutralsCheck && _tintNeutralsCheck->isChecked();
			applyDocMutation(QStringLiteral("Настройка HSV"), [&](QJsonObject &doc) {
				return LottieEdit::ShiftDocumentHsv(
					doc,
					double(deg),
					double(sat) / 100.0,
					double(val) / 100.0,
					tintNeut,
					filter,
					scope,
					layerIdx) > 0;
			});
			if (_hueSlider) _hueSlider->setValue(0);
			if (_satSlider) _satSlider->setValue(100);
			if (_valSlider) _valSlider->setValue(100);
		});
		hsvBtnRow->addWidget(applyHsvBtn, 1);

		auto *resetHsvBtn = new QPushButton(QStringLiteral("Сброс"), box);
		resetHsvBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(resetHsvBtn, &QPushButton::clicked, this, [this] {
			if (_hueSlider) _hueSlider->setValue(0);
			if (_satSlider) _satSlider->setValue(100);
			if (_valSlider) _valSlider->setValue(100);
		});
		hsvBtnRow->addWidget(resetHsvBtn);
		lay->addLayout(hsvBtnRow);

		// Replacement tolerance + Palette swatches
		auto *tolRow = new QHBoxLayout();
		auto *tolLbl = new QLabel(QStringLiteral("Допуск замены цвета:"), box);
		tolLbl->setObjectName(QStringLiteral("StudioMuted"));
		tolRow->addWidget(tolLbl);
		_colorTolSlider = new QSlider(Qt::Horizontal, box);
		_colorTolSlider->setRange(4, 64);
		_colorTolSlider->setValue(28);
		tolRow->addWidget(_colorTolSlider, 1);
		_colorTolLabel = new QLabel(QStringLiteral("28"), box);
		_colorTolLabel->setMinimumWidth(30);
		_colorTolLabel->setObjectName(QStringLiteral("StudioMuted"));
		tolRow->addWidget(_colorTolLabel);
		QObject::connect(_colorTolSlider, &QSlider::valueChanged, this, [this](int val) {
			if (_colorTolLabel) _colorTolLabel->setText(QString::number(val));
		});
		lay->addLayout(tolRow);

		auto *palLbl = new QLabel(QStringLiteral("ПАЛИТРА (КЛИК — ЗАМЕНИТЬ ВНУТРИ ОКНА)"), box);
		palLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(palLbl);

		_paletteList = new QListWidget(box);
		ApplyObsidianDarkPalette(_paletteList);
		_paletteList->setMinimumHeight(185);
		QObject::connect(_paletteList, &QListWidget::itemClicked, this, [this, colorTargetParams](QListWidgetItem *item) {
			if (!item) {
				return;
			}
			const QRgb targetRgb = QRgb(item->data(Qt::UserRole).toUInt());
			const QColor current(targetRgb);
			const auto [filter, scope, layerIdx] = colorTargetParams();
			const int tol = _colorTolSlider ? _colorTolSlider->value() : 28;
			const QPointer<EmojiCreatorBox> guard(this);
			PickObsidianColorAsync(
				current,
				QStringLiteral("Замена цвета слоя/эмодзи"),
				false,
				[guard, targetRgb, filter, scope, layerIdx, tol](const QColor &picked) {
					if (!guard || !picked.isValid()) {
						return;
					}
					guard->applyDocMutation(QStringLiteral("Замена цвета"), [&](QJsonObject &doc) {
						return LottieEdit::ReplaceColor(doc, targetRgb, picked, filter, scope, layerIdx, tol) > 0;
					});
				});
		});
		lay->addWidget(_paletteList, 1);
		return scroll;
	}

	QWidget *buildTextTab() {
		QWidget *box = nullptr;
		auto *scroll = CreateDarkScrollArea(this, &box);
		auto *lay = new QVBoxLayout(box);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(8);

		_allFontFamilies = CuratedFontFamilies();
		auto *hdr = new QLabel(
			QStringLiteral("ВЕКТОРНЫЙ ТЕКСТ (%1 ШРИФТОВ)").arg(_allFontFamilies.size()),
			box);
		hdr->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(hdr);

		_textInput = new QLineEdit(box);
		_textInput->setPlaceholderText(QStringLiteral("Введите текст для эмодзи..."));
		_textInput->setText(QStringLiteral("XENON"));
		lay->addWidget(_textInput);

		// Live font/style preview strip
		_textPreviewLabel = new QLabel(QStringLiteral("XENON"), box);
		_textPreviewLabel->setAlignment(Qt::AlignCenter);
		_textPreviewLabel->setMinimumHeight(44);
		lay->addWidget(_textPreviewLabel);

		_textFontFilterEdit = new QLineEdit(box);
		_textFontFilterEdit->setPlaceholderText(QStringLiteral("Поиск шрифта среди %1 (напр. Sans, Mono, Serif)...").arg(_allFontFamilies.size()));
		lay->addWidget(_textFontFilterEdit);

		auto *fontRow = new QHBoxLayout();
		_textFontCombo = new QComboBox(box);
		StyleDarkCombo(_textFontCombo);
		auto populateFontCombo = [this](const QString &filter) {
			if (!_textFontCombo) return;
			const QString prev = _textFontCombo->currentData().toString();
			const QString q = filter.trimmed().toLower();
			QSignalBlocker blocker(_textFontCombo);
			_textFontCombo->clear();
			int idx = 0;
			int restoreIdx = -1;
			for (const QString &fam : _allFontFamilies) {
				if (!q.isEmpty() && !fam.toLower().contains(q)) {
					continue;
				}
				_textFontCombo->addItem(fam, fam);
				_textFontCombo->setItemData(idx, QFont(fam, 11), Qt::FontRole);
				if (fam == prev) {
					restoreIdx = idx;
				}
				++idx;
			}
			if (restoreIdx >= 0) {
				_textFontCombo->setCurrentIndex(restoreIdx);
			}
		};
		populateFontCombo(QString());
		QObject::connect(_textFontFilterEdit, &QLineEdit::textChanged, this, [this, populateFontCombo](const QString &text) {
			populateFontCombo(text);
			updateTextPreview();
		});
		fontRow->addWidget(_textFontCombo, 1);

		_textSizeSpin = new QDoubleSpinBox(box);
		_textSizeSpin->setRange(14.0, 520.0);
		_textSizeSpin->setValue(120.0);
		_textSizeSpin->setSuffix(QStringLiteral(" px"));
		fontRow->addWidget(_textSizeSpin);
		lay->addLayout(fontRow);

		auto *styleRow = new XenonFlowLayout(6, 6);
		_textWeightCombo = new QComboBox(box);
		StyleDarkCombo(_textWeightCombo);
		_textWeightCombo->addItem(QStringLiteral("Тонкий (300)"), int(QFont::Light));
		_textWeightCombo->addItem(QStringLiteral("Обычный (400)"), int(QFont::Normal));
		_textWeightCombo->addItem(QStringLiteral("Полужирный (600)"), int(QFont::DemiBold));
		_textWeightCombo->addItem(QStringLiteral("Жирный (700)"), int(QFont::Bold));
		_textWeightCombo->addItem(QStringLiteral("Экстра (900)"), int(QFont::Black));
		_textWeightCombo->setCurrentIndex(1);
		styleRow->addWidget(_textWeightCombo);

		_textItalicCheck = new QCheckBox(QStringLiteral("Курсив"), box);
		styleRow->addWidget(_textItalicCheck);

		auto *trkLbl = new QLabel(QStringLiteral("Трекинг:"), box);
		trkLbl->setObjectName(QStringLiteral("StudioMuted"));
		styleRow->addWidget(trkLbl);
		_textTrackingSpin = new QDoubleSpinBox(box);
		_textTrackingSpin->setRange(-8.0, 40.0);
		_textTrackingSpin->setSingleStep(1.0);
		_textTrackingSpin->setDecimals(0);
		_textTrackingSpin->setValue(0.0);
		_textTrackingSpin->setSuffix(QStringLiteral(" px"));
		styleRow->addWidget(_textTrackingSpin);
		lay->addLayout(styleRow);

		// Quick typography presets
		auto *presetRow = new XenonFlowLayout(4, 4);
		auto addTxtPreset = [&](const QString &label, auto fn) {
			auto *b = new QPushButton(label, box);
			b->setCursor(Qt::PointingHandCursor);
			b->setStyleSheet(QStringLiteral("padding: 4px 8px; font-size: 11px;"));
			QObject::connect(b, &QPushButton::clicked, this, fn);
			presetRow->addWidget(b);
		};
		addTxtPreset(QStringLiteral("Неон"), [this] {
			const auto pal = Theme::CurrentAccentPalette();
			_textFillColor = QColor(248, 250, 255);
			_textStrokeColor = pal.bright;
			_textStrokeWidthSpin->setValue(5.0);
			_textBgPillCheck->setChecked(false);
			_textWarpCombo->setCurrentIndex(0);
			updateColorButtonChip(_textFillBtn, _textFillColor);
			updateColorButtonChip(_textStrokeBtn, _textStrokeColor);
			updateTextPreview();
		});
		addTxtPreset(QStringLiteral("Стикер"), [this] {
			_textFillColor = QColor(255, 255, 255);
			_textStrokeColor = QColor(12, 12, 18);
			_textStrokeWidthSpin->setValue(8.0);
			_textBgPillCheck->setChecked(false);
			updateColorButtonChip(_textFillBtn, _textFillColor);
			updateColorButtonChip(_textStrokeBtn, _textStrokeColor);
			updateTextPreview();
		});
		addTxtPreset(QStringLiteral("Арка"), [this] {
			_textFillColor = Theme::CurrentAccentPalette().bright;
			_textStrokeColor = QColor(10, 10, 16);
			_textStrokeWidthSpin->setValue(5.0);
			_textWarpCombo->setCurrentIndex(1);
			updateColorButtonChip(_textFillBtn, _textFillColor);
			updateColorButtonChip(_textStrokeBtn, _textStrokeColor);
			updateTextPreview();
		});
		addTxtPreset(QStringLiteral("Плашка"), [this] {
			const auto pal = Theme::CurrentAccentPalette();
			_textFillColor = QColor(250, 250, 255);
			_textStrokeWidthSpin->setValue(0.0);
			_textBgPillCheck->setChecked(true);
			_textBgPillColor = QColor(pal.deep.red(), pal.deep.green(), pal.deep.blue(), 230);
			updateColorButtonChip(_textFillBtn, _textFillColor);
			updateColorButtonChip(_textBgBtn, _textBgPillColor);
			updateTextPreview();
		});
		lay->addLayout(presetRow);

		auto *colRow = new QHBoxLayout();
		_textFillColor = QColor(248, 250, 255);
		_textStrokeColor = Theme::AccentColor();
		_textBgPillColor = QColor(14, 15, 24, 224);

		_textFillBtn = new QPushButton(QStringLiteral("Заливка"), box);
		_textFillBtn->setCursor(Qt::PointingHandCursor);
		updateColorButtonChip(_textFillBtn, _textFillColor);
		QObject::connect(_textFillBtn, &QPushButton::clicked, this, [this] {
			const QPointer<EmojiCreatorBox> guard(this);
			PickObsidianColorAsync(
				_textFillColor,
				QStringLiteral("Цвет заливки текста"),
				false,
				[guard](const QColor &c) {
					if (!guard || !c.isValid()) return;
					guard->_textFillColor = c;
					guard->updateColorButtonChip(guard->_textFillBtn, guard->_textFillColor);
					guard->updateTextPreview();
				});
		});
		colRow->addWidget(_textFillBtn, 1);

		_textStrokeBtn = new QPushButton(QStringLiteral("Обводка"), box);
		_textStrokeBtn->setCursor(Qt::PointingHandCursor);
		updateColorButtonChip(_textStrokeBtn, _textStrokeColor);
		QObject::connect(_textStrokeBtn, &QPushButton::clicked, this, [this] {
			const QPointer<EmojiCreatorBox> guard(this);
			PickObsidianColorAsync(
				_textStrokeColor,
				QStringLiteral("Цвет обводки текста"),
				false,
				[guard](const QColor &c) {
					if (!guard || !c.isValid()) return;
					guard->_textStrokeColor = c;
					guard->updateColorButtonChip(guard->_textStrokeBtn, guard->_textStrokeColor);
					guard->updateTextPreview();
				});
		});
		colRow->addWidget(_textStrokeBtn, 1);

		_textStrokeWidthSpin = new QDoubleSpinBox(box);
		_textStrokeWidthSpin->setRange(0.0, 24.0);
		_textStrokeWidthSpin->setSingleStep(1.0);
		_textStrokeWidthSpin->setValue(0.0);
		_textStrokeWidthSpin->setSuffix(QStringLiteral(" px"));
		colRow->addWidget(_textStrokeWidthSpin);
		lay->addLayout(colRow);

		// Background Pill + Text Warp (wraps cleanly)
		auto *pillRow = new XenonFlowLayout(6, 6);
		_textBgPillCheck = new QCheckBox(QStringLiteral("Фоновая плашка"), box);
		pillRow->addWidget(_textBgPillCheck);

		_textBgBtn = new QPushButton(QStringLiteral("Цвет плашки"), box);
		_textBgBtn->setCursor(Qt::PointingHandCursor);
		updateColorButtonChip(_textBgBtn, _textBgPillColor);
		QObject::connect(_textBgBtn, &QPushButton::clicked, this, [this] {
			const QPointer<EmojiCreatorBox> guard(this);
			PickObsidianColorAsync(
				_textBgPillColor,
				QStringLiteral("Цвет фоновой плашки"),
				true,
				[guard](const QColor &c) {
					if (!guard || !c.isValid()) return;
					guard->_textBgPillColor = c;
					guard->updateColorButtonChip(guard->_textBgBtn, guard->_textBgPillColor);
					guard->updateTextPreview();
				});
		});
		pillRow->addWidget(_textBgBtn);

		_textWarpCombo = new QComboBox(box);
		StyleDarkCombo(_textWarpCombo);
		_textWarpCombo->addItem(QStringLiteral("Ровно"), int(LottieEdit::TextWarpKind::None));
		_textWarpCombo->addItem(QStringLiteral("Дуга ↑"), int(LottieEdit::TextWarpKind::ArcUp));
		_textWarpCombo->addItem(QStringLiteral("Дуга ↓"), int(LottieEdit::TextWarpKind::ArcDown));
		_textWarpCombo->addItem(QStringLiteral("Волна"), int(LottieEdit::TextWarpKind::Wave));
		pillRow->addWidget(_textWarpCombo);
		lay->addLayout(pillRow);

		QObject::connect(_textInput, &QLineEdit::textChanged, this, [this] { updateTextPreview(); });
		QObject::connect(_textFontCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { updateTextPreview(); });
		QObject::connect(_textWeightCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { updateTextPreview(); });
		QObject::connect(_textItalicCheck, &QCheckBox::toggled, this, [this] { updateTextPreview(); });
		QObject::connect(_textBgPillCheck, &QCheckBox::toggled, this, [this] { updateTextPreview(); });
		updateTextPreview();

		auto *parentLbl = new QLabel(QStringLiteral("ПРИВЯЗКА К ДВИЖЕНИЮ СЛОЯ"), box);
		parentLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(parentLbl);

		_textParentCombo = new QComboBox(box);
		StyleDarkCombo(_textParentCombo);
		lay->addWidget(_textParentCombo);

		auto *offRow = new QHBoxLayout();
		offRow->addWidget(new QLabel(QStringLiteral("Смещение X:"), box));
		_textOffXSpin = new QDoubleSpinBox(box);
		_textOffXSpin->setRange(-1024.0, 1024.0);
		_textOffXSpin->setSingleStep(8.0);
		_textOffXSpin->setValue(0.0);
		offRow->addWidget(_textOffXSpin, 1);

		offRow->addWidget(new QLabel(QStringLiteral("Y:"), box));
		_textOffYSpin = new QDoubleSpinBox(box);
		_textOffYSpin->setRange(-1024.0, 1024.0);
		_textOffYSpin->setSingleStep(8.0);
		_textOffYSpin->setValue(0.0);
		offRow->addWidget(_textOffYSpin, 1);
		lay->addLayout(offRow);

		auto *animLbl = new QLabel(QStringLiteral("АНИМАЦИЯ ПОЯВЛЕНИЯ ТЕКСТА"), box);
		animLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(animLbl);

		_textAnimCombo = new QComboBox(box);
		StyleDarkCombo(_textAnimCombo);
		_textAnimCombo->addItem(QStringLiteral("Без анимации (статично)"), int(LottieEdit::TextAnimKind::None));
		_textAnimCombo->addItem(QStringLiteral("Выпрыгивание (Pop)"), int(LottieEdit::TextAnimKind::Pop));
		_textAnimCombo->addItem(QStringLiteral("Плавное появление (Fade)"), int(LottieEdit::TextAnimKind::Fade));
		_textAnimCombo->addItem(QStringLiteral("Дыхание (Breathe)"), int(LottieEdit::TextAnimKind::Breathe));
		_textAnimCombo->addItem(QStringLiteral("Пульсация (Pulse)"), int(LottieEdit::TextAnimKind::Pulse));
		_textAnimCombo->setCurrentIndex(0);
		lay->addWidget(_textAnimCombo);

		auto *addTextBtn = new QPushButton(QStringLiteral("Наложить текст на слой"), box);
		addTextBtn->setObjectName(QStringLiteral("StudioPrimary"));
		addTextBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(addTextBtn, &QPushButton::clicked, this, [this] {
			const QString txt = _textInput->text().trimmed();
			if (txt.isEmpty()) {
				showStudioNotice(QStringLiteral("Пустой текст"), QStringLiteral("Введите текст для наложения."), true);
				return;
			}
			const QString selectedFam = _textFontCombo ? _textFontCombo->currentData().toString() : QString();
			const QString fam = selectedFam.isEmpty() ? QStringLiteral("Open Sans") : selectedFam;
			QFont f(fam);
			const int wVal = _textWeightCombo ? _textWeightCombo->currentData().toInt() : int(QFont::Bold);
			f.setWeight(static_cast<QFont::Weight>(wVal));
			f.setItalic(_textItalicCheck && _textItalicCheck->isChecked());

			LottieEdit::TextOverlaySpec spec;
			spec.text = txt;
			spec.font = f;
			spec.fontSize = _textSizeSpin->value();
			spec.letterSpacing = _textTrackingSpin ? _textTrackingSpin->value() : 0.0;
			spec.fillColor = _textFillColor;
			spec.strokeColor = _textStrokeColor;
			spec.strokeWidth = _textStrokeWidthSpin->value();
			spec.hasBgPill = _textBgPillCheck && _textBgPillCheck->isChecked();
			spec.bgPillColor = _textBgPillColor;
			spec.warp = static_cast<LottieEdit::TextWarpKind>(_textWarpCombo ? _textWarpCombo->currentData().toInt() : 0);
			spec.offsetX = _textOffXSpin->value();
			spec.offsetY = _textOffYSpin->value();
			const QVariantList ref = _textParentCombo->currentData().toList();
			if (ref.size() == 2) {
				spec.parentScopeIdx = ref[0].toInt();
				spec.parentLayerInd = ref[1].toInt();
			} else {
				spec.parentScopeIdx = -1;
				spec.parentLayerInd = -1;
			}
			spec.anim = static_cast<LottieEdit::TextAnimKind>(_textAnimCombo->currentData().toInt());

			applyDocMutation(QStringLiteral("Текст на слой"), [&](QJsonObject &doc) {
				return LottieEdit::AddVectorTextLayer(doc, spec);
			});
		});
		lay->addWidget(addTextBtn);

		lay->addStretch(1);
		return scroll;
	}

	QWidget *buildEffectsTab() {
		QWidget *box = nullptr;
		auto *scroll = CreateDarkScrollArea(this, &box);
		auto *lay = new QVBoxLayout(box);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(9);

		auto *fxScopeWrap = new XenonWrapCheck(QStringLiteral("Применять только к выбранному слою"), box);
		_fxScopeSelectedCheck = fxScopeWrap->check();
		lay->addWidget(fxScopeWrap);

		auto scopePair = [this]() -> std::pair<int, int> {
			if (_fxScopeSelectedCheck && _fxScopeSelectedCheck->isChecked() && _selectedLayer.arrayIndex >= 0) {
				return { _selectedLayer.scopeIdx, _selectedLayer.arrayIndex };
			}
			return { -2, -1 };
		};

		// Shimmer
		auto *shimmerLbl = new QLabel(QStringLiteral("ПЕРЕЛИВ (SHIMMER)"), box);
		shimmerLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(shimmerLbl);

		const auto pal = Theme::CurrentAccentPalette();
		_fxShimmerC1 = pal.primary;
		_fxShimmerC2 = pal.bright;

		auto *shimRow = new XenonFlowLayout(6, 6);
		_fxShimmerBtn1 = new QPushButton(QStringLiteral("Цвет 1"), box);
		_fxShimmerBtn1->setCursor(Qt::PointingHandCursor);
		updateColorButtonChip(_fxShimmerBtn1, _fxShimmerC1);
		QObject::connect(_fxShimmerBtn1, &QPushButton::clicked, this, [this] {
			const QPointer<EmojiCreatorBox> guard(this);
			PickObsidianColorAsync(
				_fxShimmerC1,
				QStringLiteral("Shimmer — цвет 1"),
				false,
				[guard](const QColor &c) {
					if (!guard || !c.isValid()) return;
					guard->_fxShimmerC1 = c;
					guard->updateColorButtonChip(guard->_fxShimmerBtn1, guard->_fxShimmerC1);
				});
		});
		shimRow->addWidget(_fxShimmerBtn1);

		_fxShimmerBtn2 = new QPushButton(QStringLiteral("Цвет 2"), box);
		_fxShimmerBtn2->setCursor(Qt::PointingHandCursor);
		updateColorButtonChip(_fxShimmerBtn2, _fxShimmerC2);
		QObject::connect(_fxShimmerBtn2, &QPushButton::clicked, this, [this] {
			const QPointer<EmojiCreatorBox> guard(this);
			PickObsidianColorAsync(
				_fxShimmerC2,
				QStringLiteral("Shimmer — цвет 2"),
				false,
				[guard](const QColor &c) {
					if (!guard || !c.isValid()) return;
					guard->_fxShimmerC2 = c;
					guard->updateColorButtonChip(guard->_fxShimmerBtn2, guard->_fxShimmerC2);
				});
		});
		shimRow->addWidget(_fxShimmerBtn2);

		auto *applyShim = new QPushButton(QStringLiteral("Shimmer"), box);
		applyShim->setObjectName(QStringLiteral("StudioPrimary"));
		applyShim->setCursor(Qt::PointingHandCursor);
		QObject::connect(applyShim, &QPushButton::clicked, this, [this, scopePair] {
			const auto [sc, idx] = scopePair();
			applyDocMutation(QStringLiteral("Эффект Shimmer"), [&](QJsonObject &doc) {
				LottieEdit::ApplyShimmerEffect(doc, _fxShimmerC1, _fxShimmerC2, sc, idx);
				return true;
			});
		});
		shimRow->addWidget(applyShim);
		lay->addLayout(shimRow);

		// Glitch
		auto *glitchLbl = new QLabel(QStringLiteral("ТРЯСКА / GLITCH"), box);
		glitchLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(glitchLbl);

		auto *glitchRow = new QHBoxLayout();
		_fxGlitchSpin = new QDoubleSpinBox(box);
		_fxGlitchSpin->setRange(2.0, 48.0);
		_fxGlitchSpin->setValue(14.0);
		_fxGlitchSpin->setSuffix(QStringLiteral(" px"));
		glitchRow->addWidget(_fxGlitchSpin, 1);
		auto *applyGlitch = new QPushButton(QStringLiteral("Применить Glitch"), box);
		applyGlitch->setCursor(Qt::PointingHandCursor);
		QObject::connect(applyGlitch, &QPushButton::clicked, this, [this] {
			const double amp = _fxGlitchSpin->value();
			applyDocMutation(QStringLiteral("Эффект Glitch"), [&](QJsonObject &doc) {
				LottieEdit::ApplyGlitchEffect(doc, amp);
				return true;
			});
		});
		glitchRow->addWidget(applyGlitch);
		lay->addLayout(glitchRow);

		// Hologram + Metal (wrap cleanly)
		auto *fxBtns = new XenonFlowLayout(6, 6);
		auto *holoBtn = new QPushButton(QStringLiteral("Hologram (Голограмма)"), box);
		holoBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(holoBtn, &QPushButton::clicked, this, [this, scopePair] {
			const auto [sc, idx] = scopePair();
			applyDocMutation(QStringLiteral("Эффект Hologram"), [&](QJsonObject &doc) {
				LottieEdit::ApplyHologramEffect(doc, sc, idx);
				return true;
			});
		});
		fxBtns->addWidget(holoBtn);

		auto *metalBtn = new QPushButton(QStringLiteral("Metal / Chrome"), box);
		metalBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(metalBtn, &QPushButton::clicked, this, [this, scopePair] {
			const auto [sc, idx] = scopePair();
			applyDocMutation(QStringLiteral("Эффект Metal"), [&](QJsonObject &doc) {
				LottieEdit::ApplyMetalEffect(doc, sc, idx);
				return true;
			});
		});
		fxBtns->addWidget(metalBtn);
		lay->addLayout(fxBtns);

		// Pixelate
		auto *pixLbl = new QLabel(QStringLiteral("ПИКСЕЛИЗАЦИЯ ВЕКТОРА"), box);
		pixLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(pixLbl);

		auto *pixRow = new QHBoxLayout();
		_fxPixelSpin = new QSpinBox(box);
		_fxPixelSpin->setRange(4, 48);
		_fxPixelSpin->setValue(16);
		_fxPixelSpin->setSuffix(QStringLiteral(" px"));
		pixRow->addWidget(_fxPixelSpin, 1);
		auto *applyPix = new QPushButton(QStringLiteral("Pixelate"), box);
		applyPix->setCursor(Qt::PointingHandCursor);
		QObject::connect(applyPix, &QPushButton::clicked, this, [this, scopePair] {
			const int step = _fxPixelSpin->value();
			const auto [sc, idx] = scopePair();
			applyDocMutation(QStringLiteral("Пикселизация"), [&](QJsonObject &doc) {
				LottieEdit::ApplyPixelateEffect(doc, step, sc, idx);
				return true;
			});
		});
		pixRow->addWidget(applyPix);
		lay->addLayout(pixRow);

		// Speed retime
		auto *spdLbl = new QLabel(QStringLiteral("СКОРОСТЬ АНИМАЦИИ (RETIME)"), box);
		spdLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(spdLbl);

		auto *spdRow = new QHBoxLayout();
		_fxSpeedSpin = new QDoubleSpinBox(box);
		_fxSpeedSpin->setRange(0.25, 3.5);
		_fxSpeedSpin->setSingleStep(0.25);
		_fxSpeedSpin->setValue(1.5);
		_fxSpeedSpin->setSuffix(QStringLiteral("x"));
		spdRow->addWidget(_fxSpeedSpin, 1);
		auto *applySpd = new QPushButton(QStringLiteral("Применить скорость"), box);
		applySpd->setCursor(Qt::PointingHandCursor);
		QObject::connect(applySpd, &QPushButton::clicked, this, [this] {
			const double mult = _fxSpeedSpin->value();
			applyDocMutation(QStringLiteral("Скорость %1x").arg(mult, 0, 'f', 2), [&](QJsonObject &doc) {
				LottieEdit::RetimeSpeed(doc, mult);
				return true;
			});
		});
		spdRow->addWidget(applySpd);
		lay->addLayout(spdRow);

		lay->addStretch(1);
		return scroll;
	}

	void connectSessionSignals() {
		const auto session = _sessionWeak.get();
		if (!session) {
			return;
		}
		session->data().stickers().updated(
			Data::StickersType::Emoji
		) | rpl::on_next([this] {
			refreshPackList();
		}, _lifetime);

		session->downloaderTaskFinished(
		) | rpl::on_next([this] {
			tryFinishPendingEmojiDownload();
			if (!_thumbRefreshTimer.isActive()) {
				_thumbRefreshTimer.start(120);
			}
		}, _lifetime);

		_thumbRefreshTimer.setSingleShot(true);
		QObject::connect(&_thumbRefreshTimer, &QTimer::timeout, this, [this] {
			refreshLoadedThumbnailsInGrid();
		});
	}

	void refreshPackList() {
		if (!_packCombo) {
			return;
		}
		const auto session = _sessionWeak.get();
		if (!session) {
			return;
		}
		const uint64 prevSetId = _packCombo->currentData().toULongLong();
		QSignalBlocker blocker(_packCombo);
		_packCombo->clear();

		const auto &stickers = session->data().stickers();
		const auto &sets = stickers.sets();

		_packCombo->addItem(QStringLiteral("Все установленные наборы"), QVariant::fromValue(quint64(0)));

		const auto addSetIfPresent = [&](uint64 setId, const QString &fallbackTitle) {
			const auto it = sets.find(setId);
			if (it == sets.end()
				|| (it->second->stickers.empty()
					&& !(it->second->flags & Data::StickersSetFlag::NotLoaded))) {
				return;
			}
			const auto &set = it->second;
			const QString title = set->title.isEmpty() ? fallbackTitle : set->title;
			const QString suffix = (set->flags & Data::StickersSetFlag::NotLoaded)
				? QStringLiteral(" (загрузка...)")
				: QStringLiteral(" (%1)").arg(set->stickers.size());
			_packCombo->addItem(title + suffix, QVariant::fromValue(quint64(setId)));
		};

		addSetIfPresent(Data::Stickers::RecentSetId, QStringLiteral("Недавние эмодзи"));
		for (const auto setId : stickers.emojiSetsOrder()) {
			addSetIfPresent(setId, QStringLiteral("Набор #%1").arg(setId));
		}

		// Request unloaded emoji packs proactively if user hasn't fetched them yet.
		if (stickers.emojiSetsOrder().empty()) {
			session->api().updateCustomEmoji();
		}

		int restoreIdx = 0;
		for (int i = 0; i < _packCombo->count(); ++i) {
			if (_packCombo->itemData(i).toULongLong() == prevSetId) {
				restoreIdx = i;
				break;
			}
		}
		_packCombo->setCurrentIndex(restoreIdx);
		loadSelectedPackFromServerIfNeeded();
		rebuildEmojiGrid();
	}

	void loadSelectedPackFromServerIfNeeded() {
		const auto session = _sessionWeak.get();
		if (!session || !_packCombo) {
			return;
		}
		const uint64 selectedId = _packCombo->currentData().toULongLong();
		const auto &stickers = session->data().stickers();
		const auto &sets = stickers.sets();

		bool scheduled = false;
		auto maybeSchedule = [&](uint64 id) {
			const auto it = sets.find(id);
			if (it != sets.end() && (it->second->flags & Data::StickersSetFlag::NotLoaded)) {
				session->api().scheduleStickerSetRequest(it->second->id, it->second->accessHash);
				scheduled = true;
			}
		};

		if (selectedId == 0) {
			int limit = 0;
			for (const auto id : stickers.emojiSetsOrder()) {
				maybeSchedule(id);
				if (++limit >= 24) {
					break;
				}
			}
		} else {
			maybeSchedule(selectedId);
		}
		if (scheduled) {
			session->api().requestStickerSets();
		}
	}

	void rebuildEmojiGrid() {
		if (!_emojiList) {
			return;
		}
		_emojiList->clear();
		_gridDocs.clear();
		_gridDocViews.clear();

		const QString query = _searchEdit ? _searchEdit->text().trimmed().toLower() : QString();

		if (_sourceFilter == SourceFilter::TemplatesOnly) {
			struct TplDef {
				LottieEdit::EmojiTemplateKind kind;
				const char *name;
			};
			const std::vector<TplDef> templates = {
				{ LottieEdit::EmojiTemplateKind::TextBadge, "Плашка-бейдж" },
				{ LottieEdit::EmojiTemplateKind::CyberEmblem, "Кибер-эмблема" },
				{ LottieEdit::EmojiTemplateKind::Katana, "Катана" },
				{ LottieEdit::EmojiTemplateKind::Shield, "Щит" },
				{ LottieEdit::EmojiTemplateKind::Crown, "Корона" },
				{ LottieEdit::EmojiTemplateKind::PulseRing, "Пульс-кольцо" },
			};
			const auto pal = Theme::CurrentAccentPalette();
			for (const auto &tpl : templates) {
				const QString title = QString::fromUtf8(tpl.name);
				if (!query.isEmpty() && !title.toLower().contains(query)) {
					continue;
				}
				const auto doc = LottieEdit::BuildTemplateEmojiDoc(tpl.kind, pal.primary, pal.bright);
				const QImage thumb = Lottie::ReadThumbnail(LottieEdit::ExportCompactJsonBytes(doc, false));
				auto *item = new QListWidgetItem(title, _emojiList);
				if (!thumb.isNull()) {
					item->setIcon(QIcon(QPixmap::fromImage(thumb)));
				}
				item->setData(Qt::UserRole, int(tpl.kind));
				item->setData(Qt::UserRole + 1, QStringLiteral("template"));
				_emojiList->addItem(item);
			}
			return;
		}

		const auto session = _sessionWeak.get();
		if (!session) {
			return;
		}
		const auto &stickers = session->data().stickers();
		const auto &sets = stickers.sets();

		if (_sourceFilter == SourceFilter::OverridesOnly) {
			const auto records = listAndSortOverrides();
			for (const auto &rec : records) {
				const auto doc = session->data().document(rec.documentId);
				const QString title = rec.label.isEmpty()
					? QStringLiteral("ID %1").arg(rec.documentId)
					: rec.label;
				if (!query.isEmpty() && !title.toLower().contains(query)) {
					continue;
				}
				auto *item = new QListWidgetItem(title, _emojiList);
				item->setData(Qt::UserRole, QVariant::fromValue(quint64(rec.documentId)));
				item->setData(Qt::UserRole + 1, QStringLiteral("override"));
				const QImage patchThumb = Lottie::ReadThumbnail(
					LottieEdit::UnpackTgsBytes(GetEmojiOverrideTgs(rec.documentId)));
				if (!patchThumb.isNull()) {
					item->setIcon(QIcon(QPixmap::fromImage(patchThumb)));
				}
				if (doc && !doc->isNull()) {
					_gridDocs.push_back(doc);
					auto view = doc->createMediaView();
					if (patchThumb.isNull()) {
						if (const auto img = view->thumbnail(); img && !img->isNull()) {
							item->setIcon(QIcon(QPixmap::fromImage(img->original())));
						}
					}
					_gridDocViews.emplace_back(item, std::move(view));
				}
				_emojiList->addItem(item);
			}
			return;
		}

		// AllPacks or selected pack
		const uint64 selectedId = _packCombo ? _packCombo->currentData().toULongLong() : 0;
		std::vector<uint64> setIds;
		if (selectedId != 0) {
			setIds.push_back(selectedId);
		} else {
			setIds.push_back(Data::Stickers::RecentSetId);
			for (const auto id : stickers.emojiSetsOrder()) {
				setIds.push_back(id);
			}
		}

		std::vector<DocumentId> seenIds;
		constexpr int kMaxGridEntries = 320;
		for (const auto setId : setIds) {
			const auto it = sets.find(setId);
			if (it == sets.end()) {
				continue;
			}
			const auto &set = it->second;
			const bool packMatch = query.isEmpty() || set->title.toLower().contains(query);
			for (const auto doc : set->stickers) {
				if (std::find(seenIds.begin(), seenIds.end(), doc->id) != seenIds.end()) {
					continue;
				}
				const auto *st = doc->sticker();
				const QString alt = st ? st->alt : QString();
				if (!packMatch && !alt.toLower().contains(query)) {
					continue;
				}
				seenIds.push_back(doc->id);

				const bool isTgs = st && st->isLottie();
				const bool hasPatch = HasEmojiOverride(doc->id);
				QString caption;
				if (hasPatch) {
					caption = QStringLiteral("[Патч] ");
				} else if (!isTgs) {
					caption = QStringLiteral("[Static] ");
				}
				caption += alt.isEmpty() ? set->title.left(7) : alt;

				auto *item = new QListWidgetItem(caption, _emojiList);
				item->setData(Qt::UserRole, QVariant::fromValue(quint64(doc->id)));
				item->setData(Qt::UserRole + 1, QStringLiteral("doc"));
				item->setToolTip(QStringLiteral("%1 · ID %2%3")
					.arg(set->title)
					.arg(doc->id)
					.arg(isTgs ? QStringLiteral(" (.tgs)") : QStringLiteral(" (не-TGS)")));

				auto view = doc->createMediaView();
				bool iconSet = false;
				if (hasPatch) {
					const QImage patchThumb = Lottie::ReadThumbnail(
						LottieEdit::UnpackTgsBytes(GetEmojiOverrideTgs(doc->id)));
					if (!patchThumb.isNull()) {
						item->setIcon(QIcon(QPixmap::fromImage(patchThumb)));
						iconSet = true;
					}
				}
				if (!iconSet) {
					if (const auto img = view->thumbnail(); img && !img->isNull()) {
						item->setIcon(QIcon(QPixmap::fromImage(img->original())));
					} else if (const auto stImg = view->getStickerSmallNow(); stImg && !stImg->isNull()) {
						item->setIcon(QIcon(QPixmap::fromImage(stImg->original())));
					} else {
						doc->loadThumbnail(doc->stickerSetOrigin());
					}
				}
				_gridDocs.push_back(doc);
				_gridDocViews.emplace_back(item, std::move(view));
				_emojiList->addItem(item);

				if (int(seenIds.size()) >= kMaxGridEntries) {
					break;
				}
			}
			if (int(seenIds.size()) >= kMaxGridEntries) {
				break;
			}
		}
	}

	[[nodiscard]] std::vector<EmojiOverrideRecord> listAndSortOverrides() {
		return ListEmojiOverrides();
	}

	void refreshLoadedThumbnailsInGrid() {
		for (const auto &pair : _gridDocViews) {
			auto *item = pair.first;
			const auto &view = pair.second;
			if (!item || !view || !item->icon().isNull()) {
				continue;
			}
			if (const auto img = view->thumbnail(); img && !img->isNull()) {
				item->setIcon(QIcon(QPixmap::fromImage(img->original())));
			} else if (const auto stImg = view->getStickerSmallNow(); stImg && !stImg->isNull()) {
				item->setIcon(QIcon(QPixmap::fromImage(stImg->original())));
			}
		}
	}

	void onEmojiGridItemClicked(QListWidgetItem *item) {
		if (!item) {
			return;
		}
		const QString kind = item->data(Qt::UserRole + 1).toString();
		if (kind == QStringLiteral("template")) {
			const auto tplKind = static_cast<LottieEdit::EmojiTemplateKind>(item->data(Qt::UserRole).toInt());
			loadTemplatePreset(tplKind);
			return;
		}
		const auto session = _sessionWeak.get();
		if (!session) {
			return;
		}
		const DocumentId docId = item->data(Qt::UserRole).toULongLong();
		const auto doc = session->data().document(docId);
		if (doc->isNull()) {
			return;
		}
		openDocumentEmoji(doc);
	}

	void openDocumentEmoji(not_null<DocumentData*> doc) {
		_currentDocId = doc->id;
		const auto *st = doc->sticker();
		_currentDocLabel = (st && !st->alt.isEmpty())
			? st->alt
			: QStringLiteral("Эмодзи #%1").arg(doc->id);

		// Cancel waiting on any prior emoji.
		_pendingDocId = 0;
		_pendingMedia.reset();

		// Check if an override is already installed for this emoji.
		if (HasEmojiOverride(doc->id)) {
			const QByteArray overrideBytes = GetEmojiOverrideTgs(doc->id);
			QJsonObject parsed;
			QString err;
			if (LottieEdit::ParseTgsJson(overrideBytes, &parsed, &err)) {
				// Also try loading untouched original from disk/media for Reset button.
				QJsonObject origParsed;
				const auto media = doc->createMediaView();
				const QByteArray rawOrig = readRawDocumentBytes(doc, media);
				if (!rawOrig.isEmpty() && LottieEdit::ParseTgsJson(rawOrig, &origParsed, nullptr)) {
					_originalDocJson = origParsed;
				} else {
					_originalDocJson = parsed;
				}
				loadEditableDocument(parsed, true);
				setStatus(QStringLiteral("Открыт активный локальный патч для эмодзи #%1").arg(doc->id));
				return;
			}
		}

		if (st && !st->isLottie()) {
			setStatus(QStringLiteral("Эмодзи #%1 использует статичный WEBP/WEBM; для векторной правки выберите TGS или шаблон (можно применить шаблон на этот ID).").arg(doc->id));
			updateTargetHeader();
			return;
		}

		auto media = doc->createMediaView();
		const QByteArray rawBytes = readRawDocumentBytes(doc, media);
		if (!rawBytes.isEmpty()) {
			QJsonObject parsed;
			QString err;
			if (LottieEdit::ParseTgsJson(rawBytes, &parsed, &err)) {
				_originalDocJson = parsed;
				loadEditableDocument(parsed, true);
				setStatus(QStringLiteral("Эмодзи #%1 загружен в студию").arg(doc->id));
				return;
			}
		}

		// Auto-download .tgs automatically right on selection!
		_pendingDocId = doc->id;
		_pendingMedia = media;
		doc->forceToCache(true);
		doc->resetCancelled();
		_pendingMedia->automaticLoad(doc->stickerSetOrigin(), nullptr);
		_pendingMedia->checkStickerLarge();
		updateTargetHeader();
		setStatus(QStringLiteral("Автозагрузка .tgs эмодзи #%1 с серверов Telegram...").arg(doc->id));
	}

	void tryFinishPendingEmojiDownload() {
		if (_pendingDocId == 0 || !_pendingMedia) {
			return;
		}
		const auto session = _sessionWeak.get();
		if (!session) {
			return;
		}
		const auto doc = session->data().document(_pendingDocId);
		if (doc->isNull()) {
			_pendingDocId = 0;
			_pendingMedia.reset();
			return;
		}
		const QByteArray rawBytes = readRawDocumentBytes(doc, _pendingMedia);
		if (rawBytes.isEmpty()) {
			return;
		}
		QJsonObject parsed;
		QString err;
		if (LottieEdit::ParseTgsJson(rawBytes, &parsed, &err)) {
			const DocumentId finishedId = _pendingDocId;
			_pendingDocId = 0;
			_pendingMedia.reset();
			_originalDocJson = parsed;
			loadEditableDocument(parsed, true);
			setStatus(QStringLiteral("Эмодзи #%1 автоматически скачан и готов к настройке").arg(finishedId));
		}
	}

	[[nodiscard]] QByteArray readRawDocumentBytes(
			not_null<DocumentData*> doc,
			const std::shared_ptr<Data::DocumentMedia> &media) const {
		if (media && !media->bytes().isEmpty()) {
			return media->bytes();
		}
		const QString path = doc->filepath(true);
		if (!path.isEmpty()) {
			QFile f(path);
			if (f.open(QIODevice::ReadOnly)) {
				return f.readAll();
			}
		}
		return {};
	}

	void loadTemplatePreset(LottieEdit::EmojiTemplateKind kind) {
		const auto pal = Theme::CurrentAccentPalette();
		const QJsonObject tpl = LottieEdit::BuildTemplateEmojiDoc(
			kind,
			pal.primary,
			pal.bright,
			_textInput ? _textInput->text().trimmed() : QString());
		_originalDocJson = tpl;
		loadEditableDocument(tpl, true);
		setStatus(QStringLiteral("Загружен шаблон: %1").arg(tpl.value(QStringLiteral("nm")).toString()));
	}

	void loadEditableDocument(const QJsonObject &doc, bool resetHistory) {
		_docJson = doc;
		LottieEdit::EnsureWorkspace1024(_docJson);
		if (resetHistory) {
			if (_originalDocJson.isEmpty()) {
				_originalDocJson = _docJson;
			} else {
				LottieEdit::EnsureWorkspace1024(_originalDocJson);
			}
			_undoStack.clear();
			_redoStack.clear();
			_soloPreviewLayer.reset();
		}
		refreshAllAfterDocChange();
	}

	void syncCanvasDocument(bool preserveFrame = true) {
		if (_soloPreviewLayer) {
			bool valid = false;
			QString soloName = _soloPreviewLayer->name;
			for (const auto &l : _meta.layers) {
				if (l.scopeIdx == _soloPreviewLayer->scopeIdx
					&& l.arrayIndex == _soloPreviewLayer->arrayIndex) {
					valid = true;
					soloName = l.name;
					break;
				}
			}
			if (!valid) {
				_soloPreviewLayer.reset();
			} else {
				_soloPreviewLayer->name = soloName;
			}
		}

		if (_layerPreviewBanner) {
			if (_soloPreviewLayer) {
				if (_layerPreviewLabel) {
					_layerPreviewLabel->setText(
						QStringLiteral("Превью только слоя: #%1 %2")
							.arg(_soloPreviewLayer->ind >= 0 ? _soloPreviewLayer->ind : (_soloPreviewLayer->arrayIndex + 1))
							.arg(_soloPreviewLayer->name));
				}
				_layerPreviewBanner->show();
			} else {
				_layerPreviewBanner->hide();
			}
		}

		if (!_canvas) {
			return;
		}
		if (_soloPreviewLayer) {
			const QJsonObject isolated = LottieEdit::BuildIsolatedLayerJson(
				_docJson,
				_soloPreviewLayer->scopeIdx,
				_soloPreviewLayer->arrayIndex,
				true);
			const QByteArray compactJson = LottieEdit::ExportCompactJsonBytes(isolated, false);
			_canvas->setSoloPreviewState(true, _soloPreviewLayer->name);
			_canvas->setEditableDocument(isolated, compactJson, preserveFrame);
		} else {
			const QByteArray compactJson = LottieEdit::ExportCompactJsonBytes(_docJson, false);
			_canvas->setSoloPreviewState(false, QString());
			_canvas->setEditableDocument(_docJson, compactJson, preserveFrame);
		}
	}

	void toggleLayerSoloPreview(int scopeIdx, int arrayIdx, int ind, const QString &name) {
		if (_soloPreviewLayer
			&& _soloPreviewLayer->scopeIdx == scopeIdx
			&& _soloPreviewLayer->arrayIndex == arrayIdx) {
			exitLayerSoloPreview();
			return;
		}
		_soloPreviewLayer = SelectedLayerRef{ scopeIdx, arrayIdx, ind, name };
		syncCanvasDocument(true);
		rebuildLayerTree();
		setStatus(QStringLiteral("Превью только слоя: %1").arg(name));
	}

	void exitLayerSoloPreview() {
		if (!_soloPreviewLayer) {
			return;
		}
		_soloPreviewLayer.reset();
		syncCanvasDocument(true);
		rebuildLayerTree();
		setStatus(QStringLiteral("Возврат к полному превью эмодзи"));
	}

	[[nodiscard]] bool wouldCreateParentCycle(int scopeIdx, int childInd, int candidateParentInd) const {
		if (candidateParentInd < 0 || candidateParentInd == childInd) {
			return candidateParentInd == childInd;
		}
		int cur = candidateParentInd;
		for (int hops = 0; hops <= int(_meta.layers.size()); ++hops) {
			if (cur == childInd) {
				return true;
			}
			int nextParent = -1;
			for (const auto &l : _meta.layers) {
				if (l.scopeIdx == scopeIdx && l.ind == cur) {
					nextParent = l.parentInd;
					break;
				}
			}
			if (nextParent < 0) {
				return false;
			}
			cur = nextParent;
		}
		return true;
	}

	void showLayerContextMenu(const QPoint &globalPos, int scopeIdx, int arrayIdx) {
		const LottieEdit::LayerInfo *target = nullptr;
		for (const auto &l : _meta.layers) {
			if (l.scopeIdx == scopeIdx && l.arrayIndex == arrayIdx) {
				target = &l;
				break;
			}
		}
		if (!target) {
			return;
		}

		QMenu menu(this);
		ApplyObsidianDarkPalette(&menu);
		const bool inSolo = _soloPreviewLayer
			&& _soloPreviewLayer->scopeIdx == scopeIdx
			&& _soloPreviewLayer->arrayIndex == arrayIdx;
		menu.addAction(
			inSolo ? QStringLiteral("Выйти из превью слоя") : QStringLiteral("Превью только этого слоя"),
			[this, sc = target->scopeIdx, arr = target->arrayIndex, ind = target->ind, nm = target->name] {
				toggleLayerSoloPreview(sc, arr, ind, nm);
			});

		menu.addSeparator();
		auto *attachSub = menu.addMenu(QStringLiteral("Прикрепить к слою (Parent)"));
		ApplyObsidianDarkPalette(attachSub);

		auto *detachAct = attachSub->addAction(QStringLiteral("Без родителя (независимый слой)"));
		detachAct->setCheckable(true);
		detachAct->setChecked(target->parentInd < 0);
		QObject::connect(detachAct, &QAction::triggered, this, [this, scopeIdx, arrayIdx] {
			applyDocMutation(QStringLiteral("Открепление слоя"), [&](QJsonObject &doc) {
				return LottieEdit::SetLayerParent(doc, scopeIdx, arrayIdx, -1);
			});
		});

		attachSub->addSeparator();
		for (const auto &cand : _meta.layers) {
			if (cand.scopeIdx != scopeIdx || cand.ind == target->ind) {
				continue;
			}
			if (wouldCreateParentCycle(scopeIdx, target->ind, cand.ind)) {
				continue;
			}
			const QString cap = QStringLiteral("#%1 · %2").arg(cand.ind).arg(cand.name);
			auto *act = attachSub->addAction(cap);
			act->setCheckable(true);
			act->setChecked(target->parentInd == cand.ind);
			const int targetParentInd = cand.ind;
			QObject::connect(act, &QAction::triggered, this, [this, scopeIdx, arrayIdx, targetParentInd, cap] {
				applyDocMutation(QStringLiteral("Прикрепить к %1").arg(cap), [&](QJsonObject &doc) {
					return LottieEdit::SetLayerParent(doc, scopeIdx, arrayIdx, targetParentInd);
				});
			});
		}

		if (target->parentInd >= 0) {
			menu.addAction(QStringLiteral("Открепить от родителя"), [this, scopeIdx, arrayIdx] {
				applyDocMutation(QStringLiteral("Открепление слоя"), [&](QJsonObject &doc) {
					return LottieEdit::SetLayerParent(doc, scopeIdx, arrayIdx, -1);
				});
			});
		}

		menu.addSeparator();
		menu.addAction(QStringLiteral("Поднять выше"), [this] { moveSelectedLayer(-1); });
		menu.addAction(QStringLiteral("Опустить ниже"), [this] { moveSelectedLayer(1); });
		menu.addAction(QStringLiteral("В центр холста"), [this, scopeIdx, arrayIdx] {
			applyDocMutation(QStringLiteral("Центрирование слоя"), [&](QJsonObject &doc) {
				return LottieEdit::CenterLayerInComp(doc, scopeIdx, arrayIdx);
			});
		});
		menu.addAction(QStringLiteral("Дублировать слой"), [this] { duplicateSelectedLayer(); });
		menu.addAction(QStringLiteral("Соло (скрыть остальные)"), [this] { soloSelectedLayer(); });
		menu.addSeparator();
		const QPointer<EmojiCreatorBox> guard(this);
		menu.addAction(QStringLiteral("Удалить слой"), [guard, scopeIdx, arrayIdx] {
			if (guard) {
				guard->deleteLayerExplicit(scopeIdx, arrayIdx);
			}
		});

		menu.exec(globalPos);
	}

	template <typename MutateFn>
	void applyDocMutation(const QString &actionName, MutateFn &&fn) {
		QJsonObject copy = _docJson;
		if (!fn(copy)) {
			setStatus(QStringLiteral("%1: нет изменений").arg(actionName));
			return;
		}
		_undoStack.push_back(_docJson);
		if (int(_undoStack.size()) > kMaxUndoHistory) {
			_undoStack.erase(_undoStack.begin());
		}
		_redoStack.clear();
		_docJson = std::move(copy);
		refreshAllAfterDocChange();
		setStatus(QStringLiteral("Применено: %1").arg(actionName));
	}

	void undo() {
		if (_undoStack.empty()) {
			return;
		}
		_redoStack.push_back(_docJson);
		_docJson = std::move(_undoStack.back());
		_undoStack.pop_back();
		refreshAllAfterDocChange();
		setStatus(QStringLiteral("Отменено действие"));
	}

	void redo() {
		if (_redoStack.empty()) {
			return;
		}
		_undoStack.push_back(_docJson);
		_docJson = std::move(_redoStack.back());
		_redoStack.pop_back();
		refreshAllAfterDocChange();
		setStatus(QStringLiteral("Повторено действие"));
	}

	void resetToOriginal() {
		if (_originalDocJson.isEmpty()) {
			return;
		}
		_undoStack.push_back(_docJson);
		_redoStack.clear();
		_docJson = _originalDocJson;
		refreshAllAfterDocChange();
		setStatus(QStringLiteral("Сброшено к исходному состоянию"));
	}

	void refreshAllAfterDocChange() {
		const QJsonObject exportNorm = LottieEdit::EnsureValidTelegramTgsDoc(_docJson);
		_lastPackedTgs = LottieEdit::PackJsonToTgs(exportNorm, true);
		_meta = LottieEdit::InspectDocument(_docJson);

		rebuildLayerTree();
		syncCanvasDocument(true);
		updateTargetHeader();
		updateBadges();
		rebuildTextParentCombo();
		rebuildPaletteList();
		syncSelectedLayerInspector();

		if (_undoBtn) {
			_undoBtn->setEnabled(!_undoStack.empty());
		}
		if (_redoBtn) {
			_redoBtn->setEnabled(!_redoStack.empty());
		}
		if (_resetBtn) {
			_resetBtn->setEnabled(!_originalDocJson.isEmpty() && (_docJson != _originalDocJson));
		}
	}

	void updateTargetHeader() {
		if (_targetLabel) {
			if (_currentDocId != 0) {
				const bool patched = HasEmojiOverride(_currentDocId);
				_targetLabel->setText(QStringLiteral("Цель патча: %1 (ID %2)%3")
					.arg(_currentDocLabel)
					.arg(_currentDocId)
					.arg(patched ? QStringLiteral(" · АКТИВЕН ПАТЧ") : QString()));
			} else {
				_targetLabel->setText(QStringLiteral("Режим холста: локальный .tgs проект (выберите эмодзи слева)"));
			}
		}
		if (_applyOverrideBtn) {
			_applyOverrideBtn->setDisabled(_currentDocId == 0 || _lastPackedTgs.isEmpty());
		}
		if (_clearOverrideBtn) {
			_clearOverrideBtn->setDisabled(_currentDocId == 0 || !HasEmojiOverride(_currentDocId));
		}
	}

	void updateBadges() {
		if (_metaBadge) {
			_metaBadge->setText(QStringLiteral("%1×%2 · %3 FPS · %4 сл.")
				.arg(_meta.w)
				.arg(_meta.h)
				.arg(int(std::lround(_meta.fr)))
				.arg(int(_meta.layers.size())));
		}
		if (_sizeBadge) {
			const double kb = double(_lastPackedTgs.size()) / 1024.0;
			const bool ok = _lastPackedTgs.size() <= LottieEdit::kTelegramTgsMaxBytes;
			_sizeBadge->setText(QStringLiteral("TGS: %1 / 64.0 KB").arg(kb, 0, 'f', 1));
			_sizeBadge->setObjectName(ok ? QStringLiteral("StudioBadgeOk") : QStringLiteral("StudioBadgeWarn"));
			_sizeBadge->style()->unpolish(_sizeBadge);
			_sizeBadge->style()->polish(_sizeBadge);
		}
	}

	void rebuildLayerTree() {
		if (!_layerList) {
			return;
		}
		_updatingLayerTree = true;
		_layerList->clear();

		auto findParentName = [&](int scopeIdx, int parentInd) -> QString {
			if (parentInd < 0) return QString();
			for (const auto &cand : _meta.layers) {
				if (cand.scopeIdx == scopeIdx && cand.ind == parentInd) {
					return cand.name;
				}
			}
			return QStringLiteral("#%1").arg(parentInd);
		};

		int nextSelectedRow = -1;
		for (int i = 0; i < int(_meta.layers.size()); ++i) {
			const auto &l = _meta.layers[i];
			const QString typeTag = [&] {
				switch (l.ty) {
				case 0: return QStringLiteral("[Pre]");
				case 1: return QStringLiteral("[Solid]");
				case 3: return QStringLiteral("[Null]");
				case 4: return QStringLiteral("[Shape]");
				default: return QStringLiteral("[T%1]").arg(l.ty);
				}
			}();
			const QString pName = findParentName(l.scopeIdx, l.parentInd);
			const QString parentTag = (l.parentInd >= 0)
				? QStringLiteral("  ↳ #%1 %2").arg(l.parentInd).arg(pName)
				: QString();
			const QString label = QStringLiteral("%1 #%2 %3%4  [%5..%6]")
				.arg(typeTag)
				.arg(l.ind)
				.arg(l.name, parentTag)
				.arg(int(std::lround(l.ip)))
				.arg(int(std::lround(l.op)));
			const QString tip = l.parentInd >= 0
				? QStringLiteral("%1\nПрикреплён к слою #%2 (%3)\nПКМ — сменить родителя")
					.arg(label).arg(l.parentInd).arg(pName)
				: QStringLiteral("%1\nПКМ — прикрепить к другому слою").arg(label);

			auto *item = new QListWidgetItem(_layerList);
			item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
			item->setSizeHint(QSize(0, 30));
			item->setData(Qt::UserRole, l.scopeIdx);
			item->setData(Qt::UserRole + 1, l.arrayIndex);
			item->setData(Qt::UserRole + 2, l.ind);
			item->setData(Qt::UserRole + 3, l.name);
			_layerList->addItem(item);

			const bool inSolo = _soloPreviewLayer
				&& _soloPreviewLayer->scopeIdx == l.scopeIdx
				&& _soloPreviewLayer->arrayIndex == l.arrayIndex;

			auto *rowWidget = new LayerRowWidget(
				_layerList,
				item,
				!l.hidden,
				label,
				tip,
				l.parentInd >= 0,
				inSolo,
				[this, sc = l.scopeIdx, arr = l.arrayIndex](bool vis) {
					if (_updatingLayerTree) return;
					applyDocMutation(QStringLiteral("Видимость слоя"), [&](QJsonObject &doc) {
						return LottieEdit::SetLayerHidden(doc, sc, arr, !vis);
					});
				},
				[this, sc = l.scopeIdx, arr = l.arrayIndex, ind = l.ind, nm = l.name] {
					toggleLayerSoloPreview(sc, arr, ind, nm);
				},
				[this, sc = l.scopeIdx, arr = l.arrayIndex](const QPoint &gp) {
					showLayerContextMenu(gp, sc, arr);
				},
				_layerList);
			_layerList->setItemWidget(item, rowWidget);

			if (l.scopeIdx == _selectedLayer.scopeIdx && l.arrayIndex == _selectedLayer.arrayIndex) {
				nextSelectedRow = i;
			}
		}

		if (nextSelectedRow < 0 && _layerList->count() > 0) {
			nextSelectedRow = 0;
		}
		if (nextSelectedRow >= 0 && nextSelectedRow < _layerList->count()) {
			_layerList->setCurrentRow(nextSelectedRow);
			updateSelectedLayerFromItem(_layerList->item(nextSelectedRow));
		} else {
			_selectedLayer = SelectedLayerRef{};
		}
		_updatingLayerTree = false;
		if (_canvas) {
			_canvas->setSelectedLayer(
				_selectedLayer.scopeIdx,
				_selectedLayer.arrayIndex,
				_selectedLayer.name);
		}
	}

	void updateSelectedLayerFromItem(QListWidgetItem *item) {
		if (!item) {
			_selectedLayer = SelectedLayerRef{};
			return;
		}
		_selectedLayer.scopeIdx = item->data(Qt::UserRole).toInt();
		_selectedLayer.arrayIndex = item->data(Qt::UserRole + 1).toInt();
		_selectedLayer.ind = item->data(Qt::UserRole + 2).toInt();
		_selectedLayer.name = item->data(Qt::UserRole + 3).toString();
	}

	void selectLayerFromCanvas(int scopeIdx, int arrayIndex) {
		if (!_layerList) {
			return;
		}
		for (int row = 0; row < _layerList->count(); ++row) {
			auto *item = _layerList->item(row);
			if (!item) {
				continue;
			}
			if (item->data(Qt::UserRole).toInt() == scopeIdx
				&& item->data(Qt::UserRole + 1).toInt() == arrayIndex) {
				_layerList->setCurrentRow(row);
				_layerList->scrollToItem(item);
				setStatus(QStringLiteral("Выбран слой на холсте: %1").arg(_selectedLayer.name));
				return;
			}
		}
	}

	void onLayerSelectionChanged(int row) {
		if (_updatingLayerTree || !_layerList) {
			return;
		}
		updateSelectedLayerFromItem(_layerList->item(row));
		syncSelectedLayerInspector();
		if (_canvas) {
			_canvas->setSelectedLayer(
				_selectedLayer.scopeIdx,
				_selectedLayer.arrayIndex,
				_selectedLayer.name);
		}
		if (_colorScopeSelectedCheck && _colorScopeSelectedCheck->isChecked()) {
			rebuildPaletteList();
		}
	}

	void syncSelectedLayerInspector() {
		_updatingInspector = true;
		if (_selectedLayer.arrayIndex < 0) {
			if (_selectedLayerBadge) {
				_selectedLayerBadge->setText(QStringLiteral("Выберите слой в списке слева"));
			}
			if (_layerParentCombo) {
				QSignalBlocker b(_layerParentCombo);
				_layerParentCombo->clear();
				_layerParentCombo->setEnabled(false);
			}
			_updatingInspector = false;
			return;
		}

		const auto st = LottieEdit::ReadLayerTransform(
			_docJson,
			_selectedLayer.scopeIdx,
			_selectedLayer.arrayIndex);

		bool hidden = false;
		int currentParentInd = -1;
		for (const auto &l : _meta.layers) {
			if (l.scopeIdx == _selectedLayer.scopeIdx && l.arrayIndex == _selectedLayer.arrayIndex) {
				hidden = l.hidden;
				currentParentInd = l.parentInd;
				break;
			}
		}

		if (_selectedLayerBadge) {
			const QString pTxt = (currentParentInd >= 0)
				? QStringLiteral(" · ↳ #%1").arg(currentParentInd)
				: QString();
			_selectedLayerBadge->setText(QStringLiteral("Слой #%1 · %2%3%4")
				.arg(_selectedLayer.ind)
				.arg(_selectedLayer.name)
				.arg(_selectedLayer.scopeIdx >= 0
					? QStringLiteral(" (Precomp %1)").arg(_selectedLayer.scopeIdx)
					: QString())
				.arg(pTxt));
		}
		if (_layerParentCombo) {
			QSignalBlocker b(_layerParentCombo);
			_layerParentCombo->setEnabled(true);
			_layerParentCombo->clear();
			_layerParentCombo->addItem(QStringLiteral("Без привязки (сам по себе)"), -1);
			int selParentComboIdx = 0;
			for (const auto &cand : _meta.layers) {
				if (cand.scopeIdx != _selectedLayer.scopeIdx || cand.ind == _selectedLayer.ind) {
					continue;
				}
				if (wouldCreateParentCycle(_selectedLayer.scopeIdx, _selectedLayer.ind, cand.ind)) {
					continue;
				}
				_layerParentCombo->addItem(
					QStringLiteral("#%1 · %2").arg(cand.ind).arg(cand.name),
					cand.ind);
				if (cand.ind == currentParentInd) {
					selParentComboIdx = _layerParentCombo->count() - 1;
				}
			}
			_layerParentCombo->setCurrentIndex(selParentComboIdx);
		}
		if (_layerVisibleCheck) _layerVisibleCheck->setChecked(!hidden);
		if (_trXSpin) _trXSpin->setValue(st.x);
		if (_trYSpin) _trYSpin->setValue(st.y);
		if (_trScaleSpin) _trScaleSpin->setValue(st.scaleX);
		if (_trRotSpin) _trRotSpin->setValue(st.rotation);
		if (_trOpacitySpin) _trOpacitySpin->setValue(st.opacity);
		if (_trIpSpin) _trIpSpin->setValue(st.ip);
		if (_trOpSpin) _trOpSpin->setValue(st.op);
		_updatingInspector = false;
	}

	void applySelectedLayerTransformFromSpins() {
		if (_selectedLayer.arrayIndex < 0) {
			return;
		}
		const auto cur = LottieEdit::ReadLayerTransform(
			_docJson,
			_selectedLayer.scopeIdx,
			_selectedLayer.arrayIndex);
		const double dx = _trXSpin->value() - cur.x;
		const double dy = _trYSpin->value() - cur.y;
		const double scaleFactor = (std::abs(cur.scaleX) > 1e-3)
			? (_trScaleSpin->value() / cur.scaleX)
			: (_trScaleSpin->value() / 100.0);
		const double dRot = _trRotSpin->value() - cur.rotation;
		const double opScale = (std::abs(cur.opacity) > 1e-3)
			? (_trOpacitySpin->value() / cur.opacity)
			: (_trOpacitySpin->value() / 100.0);
		const double newIp = _trIpSpin->value();
		const double newOp = std::max(newIp + 1.0, _trOpSpin->value());

		applyDocMutation(QStringLiteral("Трансформация слоя"), [&](QJsonObject &doc) {
			bool a = LottieEdit::ApplyLayerTransformDelta(
				doc,
				_selectedLayer.scopeIdx,
				_selectedLayer.arrayIndex,
				dx,
				dy,
				scaleFactor,
				dRot,
				opScale);
			bool b = LottieEdit::SetLayerTiming(
				doc,
				_selectedLayer.scopeIdx,
				_selectedLayer.arrayIndex,
				newIp,
				newOp);
			return a || b;
		});
	}

	void moveSelectedLayer(int delta) {
		if (_selectedLayer.arrayIndex < 0) {
			return;
		}
		const int oldScope = _selectedLayer.scopeIdx;
		const int oldIdx = _selectedLayer.arrayIndex;
		const int targetIdx = oldIdx + delta;
		applyDocMutation(delta < 0 ? QStringLiteral("Слой выше") : QStringLiteral("Слой ниже"), [&](QJsonObject &doc) {
			if (!LottieEdit::MoveLayerOrder(doc, oldScope, oldIdx, delta)) {
				return false;
			}
			_selectedLayer.arrayIndex = targetIdx;
			if (_soloPreviewLayer && _soloPreviewLayer->scopeIdx == oldScope) {
				if (_soloPreviewLayer->arrayIndex == oldIdx) {
					_soloPreviewLayer->arrayIndex = targetIdx;
				} else if (_soloPreviewLayer->arrayIndex == targetIdx) {
					_soloPreviewLayer->arrayIndex = oldIdx;
				}
			}
			return true;
		});
	}

	void soloSelectedLayer() {
		if (_selectedLayer.arrayIndex < 0) {
			return;
		}
		applyDocMutation(QStringLiteral("Соло слоя"), [&](QJsonObject &doc) {
			return LottieEdit::ToggleSoloLayer(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex);
		});
	}

	void duplicateSelectedLayer() {
		if (_selectedLayer.arrayIndex < 0) {
			return;
		}
		applyDocMutation(QStringLiteral("Дубликат слоя"), [&](QJsonObject &doc) {
			return LottieEdit::DuplicateLayer(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex);
		});
	}

	void deleteLayerExplicit(int delScope, int delIdx) {
		if (delIdx < 0) {
			if (auto *cur = _layerList ? _layerList->currentItem() : nullptr) {
				delScope = cur->data(Qt::UserRole).toInt();
				delIdx = cur->data(Qt::UserRole + 1).toInt();
			}
		}
		if (delIdx < 0) {
			setStatus(QStringLiteral("Удаление слоя: выберите слой в списке"));
			return;
		}
		applyDocMutation(QStringLiteral("Удаление слоя"), [&](QJsonObject &doc) {
			if (!LottieEdit::DeleteLayer(doc, delScope, delIdx)) {
				return false;
			}
			if (_soloPreviewLayer) {
				if (_soloPreviewLayer->scopeIdx == delScope) {
					if (_soloPreviewLayer->arrayIndex == delIdx) {
						_soloPreviewLayer.reset();
					} else if (_soloPreviewLayer->arrayIndex > delIdx) {
						_soloPreviewLayer->arrayIndex -= 1;
					}
				} else {
					const auto nextMeta = LottieEdit::InspectDocument(doc);
					bool stillValid = false;
					for (const auto &l : nextMeta.layers) {
						if (l.scopeIdx == _soloPreviewLayer->scopeIdx
								&& l.arrayIndex == _soloPreviewLayer->arrayIndex) {
							stillValid = true;
							break;
						}
					}
					if (!stillValid) {
						_soloPreviewLayer.reset();
					}
				}
			}
			return true;
		});
	}

	void deleteSelectedLayer() {
		int delScope = _selectedLayer.scopeIdx;
		int delIdx = _selectedLayer.arrayIndex;
		if (delIdx < 0 && _layerList) {
			if (auto *cur = _layerList->currentItem()) {
				delScope = cur->data(Qt::UserRole).toInt();
				delIdx = cur->data(Qt::UserRole + 1).toInt();
			}
		}
		deleteLayerExplicit(delScope, delIdx);
	}

	void rebuildTextParentCombo() {
		if (!_textParentCombo) {
			return;
		}
		const QVariant prevData = _textParentCombo->currentData();
		_textParentCombo->clear();
		_textParentCombo->addItem(
			QStringLiteral("Центр холста (независимый слой)"),
			QVariant(QVariantList{ -1, -1 }));

		for (const auto &l : _meta.layers) {
			const QString label = QStringLiteral("#%1 %2%3")
				.arg(l.ind)
				.arg(l.name)
				.arg(l.scopeIdx >= 0 ? QStringLiteral(" [Pre %1]").arg(l.scopeIdx) : QString());
			_textParentCombo->addItem(
				label,
				QVariant(QVariantList{ l.scopeIdx, l.ind }));
		}
		for (int i = 0; i < _textParentCombo->count(); ++i) {
			if (_textParentCombo->itemData(i) == prevData) {
				_textParentCombo->setCurrentIndex(i);
				break;
			}
		}
	}

	void rebuildPaletteList() {
		if (!_paletteList) {
			return;
		}
		_paletteList->clear();

		const bool onlySelected = _colorScopeSelectedCheck && _colorScopeSelectedCheck->isChecked()
			&& _selectedLayer.arrayIndex >= 0;
		const auto palette = onlySelected
			? LottieEdit::ExtractPalette(_docJson, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex)
			: _meta.palette;

		for (const auto &sw : palette) {
			QPixmap pix(22, 22);
			pix.fill(Qt::transparent);
			{
				QPainter qp(&pix);
				qp.setRenderHint(QPainter::Antialiasing, true);
				qp.setPen(QPen(QColor(255, 255, 255, 90), 1.0));
				qp.setBrush(sw.color);
				qp.drawRoundedRect(QRectF(1.0, 1.0, 20.0, 20.0), 5.0, 5.0);
			}
			QStringList tags;
			if (sw.inFill) tags.append(QStringLiteral("Заливка"));
			if (sw.inStroke) tags.append(QStringLiteral("Обводка"));
			if (sw.inGradient) tags.append(QStringLiteral("Градиент"));
			const QString title = QStringLiteral("%1   ·   %2 (%3×)")
				.arg(sw.color.name(QColor::HexRgb).toUpper())
				.arg(tags.join(QStringLiteral("/")))
				.arg(sw.occurrences);

			auto *item = new QListWidgetItem(QIcon(pix), title, _paletteList);
			item->setData(Qt::UserRole, quint32(sw.rgb));
			_paletteList->addItem(item);
		}
	}

	void updateColorButtonChip(QPushButton *btn, const QColor &col) {
		if (!btn) {
			return;
		}
		QPixmap pix(16, 16);
		pix.fill(Qt::transparent);
		{
			QPainter p(&pix);
			p.setRenderHint(QPainter::Antialiasing, true);
			p.setPen(QPen(QColor(255, 255, 255, 110), 1.0));
			p.setBrush(col);
			p.drawRoundedRect(QRectF(1, 1, 14, 14), 4, 4);
		}
		btn->setIcon(QIcon(pix));
	}

	void applyOverrideForCurrent() {
		if (_currentDocId == 0 || _lastPackedTgs.isEmpty()) {
			return;
		}
		const auto session = _sessionWeak.get();
		if (!session) {
			return;
		}
		if (SetEmojiOverrideTgs(session, _currentDocId, _lastPackedTgs, _currentDocLabel)) {
			updateTargetHeader();
			rebuildEmojiGrid();
			if (const auto ctrl = _controllerWeak.get()) {
				ctrl->showToast(QStringLiteral("Локальный патч применён к эмодзи #%1!").arg(_currentDocId));
			}
			setStatus(QStringLiteral("Локальный патч сохранён и применён во всём клиенте."));
		} else {
			showStudioNotice(QStringLiteral("Ошибка сохранения"), QStringLiteral("Не удалось записать локальный патч .tgs на диск."), true);
		}
	}

	void removeOverrideForCurrent() {
		if (_currentDocId == 0) {
			return;
		}
		const auto session = _sessionWeak.get();
		if (!session) {
			return;
		}
		if (ClearEmojiOverride(session, _currentDocId)) {
			updateTargetHeader();
			rebuildEmojiGrid();
			if (const auto ctrl = _controllerWeak.get()) {
				ctrl->showToast(QStringLiteral("Локальный патч снят с эмодзи #%1").arg(_currentDocId));
			}
			setStatus(QStringLiteral("Локальный патч удалён — восстановлен оригинальный эмодзи."));
		}
	}

	void updateTextPreview() {
		if (!_textPreviewLabel || !_textInput) {
			return;
		}
		const QString selectedFam = _textFontCombo ? _textFontCombo->currentData().toString() : QString();
		const QString fam = selectedFam.isEmpty() ? QStringLiteral("Open Sans") : selectedFam;
		QFont pf(fam);
		const int wVal = _textWeightCombo ? _textWeightCombo->currentData().toInt() : int(QFont::Bold);
		pf.setWeight(static_cast<QFont::Weight>(wVal));
		pf.setItalic(_textItalicCheck && _textItalicCheck->isChecked());
		pf.setPixelSize(20);
		_textPreviewLabel->setFont(pf);
		const QString txt = _textInput->text().trimmed();
		_textPreviewLabel->setText(txt.isEmpty() ? QStringLiteral("XENON") : txt);
		const bool bgOn = _textBgPillCheck && _textBgPillCheck->isChecked();
		const QString bgCss = bgOn
			? _textBgPillColor.name(QColor::HexArgb)
			: QStringLiteral("#0B0B10");
		const QString borderCss = bgOn
			? QStringLiteral("#3C3C52")
			: QStringLiteral("#23232E");
		_textPreviewLabel->setStyleSheet(QStringLiteral(
			"QLabel { background-color: %1; color: %2; border: 1px solid %3;"
			" border-radius: 9px; padding: 6px 10px; }")
			.arg(bgCss, _textFillColor.name(QColor::HexRgb), borderCss));
	}

	void updatePackQueueButton() {
		if (!_addToPackBtn) {
			return;
		}
		_addToPackBtn->setText(_queuedPackItems.empty()
			? QStringLiteral("+ В пак")
			: QStringLiteral("+ В пак (%1)").arg(int(_queuedPackItems.size())));
	}

	[[nodiscard]] PackStickerQueueItem currentCanvasTgsItem() const {
		PackStickerQueueItem item;
		item.label = _currentDocLabel.isEmpty()
			? QStringLiteral("Стикер #%1").arg(_queuedPackItems.size() + 1)
			: _currentDocLabel;
		const QJsonObject normDoc = LottieEdit::EnsureValidTelegramTgsDoc(_docJson);
		item.tgsBytes = LottieEdit::PackJsonToTgs(normDoc, true);
		const QByteArray compactJson = LottieEdit::ExportCompactJsonBytes(normDoc, false);
		if (!compactJson.isEmpty()) {
			Lottie::FrameProviderDirect prov(Lottie::Quality::High);
			if (prov.load(compactJson, nullptr) && prov.valid()) {
				std::unique_ptr<Lottie::FrameProviderToken> tok;
				const QImage thumb = prov.construct(tok, Lottie::FrameRequest{ QSize(96, 96) });
				if (!thumb.isNull()) {
					item.thumbnail = thumb;
				}
			}
		}
		return item;
	}

	void addCurrentToPackQueue() {
		if (_docJson.isEmpty()) {
			showStudioNotice(QStringLiteral("Пустой холст"), QStringLiteral("Сначала выберите или создайте эмодзи."), true);
			return;
		}
		PackStickerQueueItem item = currentCanvasTgsItem();
		if (item.tgsBytes.isEmpty()) {
			showStudioNotice(QStringLiteral("Ошибка TGS"), QStringLiteral("Не удалось запаковать холст в .tgs."), true);
			return;
		}
		_queuedPackItems.push_back(std::move(item));
		updatePackQueueButton();
		setStatus(QStringLiteral("Добавлено в очередь пака (%1 шт.).").arg(int(_queuedPackItems.size())));
		showToast(QStringLiteral("Добавлено в очередь пака (%1 шт.)").arg(int(_queuedPackItems.size())));
	}

	void openPackCreatorBox() {
		const auto ctrl = _controllerWeak.get();
		if (!ctrl) {
			return;
		}
		PackStickerQueueItem currentItem;
		if (!_docJson.isEmpty()) {
			currentItem = currentCanvasTgsItem();
		}
		const QPointer<EmojiCreatorBox> guard(this);
		Ui::show(
			Box<PackCreatorBox>(
				ctrl,
				&_queuedPackItems,
				std::move(currentItem),
				true,
				[guard] {
					if (guard) {
						guard->updatePackQueueButton();
					}
				}),
			Ui::LayerOption::KeepOther);
	}

	void importFromFile() {
		const QPointer<EmojiCreatorBox> guard(this);
		FileDialog::GetOpenPath(
			window(),
			QStringLiteral("Открыть .tgs или Lottie .json"),
			QStringLiteral("Lottie / Telegram Emoji (*.tgs *.json);;") + FileDialog::AllFilesFilter(),
			[guard](FileDialog::OpenResult &&res) {
				if (!guard || (res.paths.isEmpty() && res.remoteContent.isEmpty())) {
					return;
				}
				QByteArray raw = res.remoteContent;
				QString fileName = QStringLiteral("clipboard.tgs");
				if (!res.paths.isEmpty()) {
					const QString path = res.paths.front();
					fileName = QFileInfo(path).fileName();
					QFile f(path);
					if (!f.open(QIODevice::ReadOnly)) {
						guard->showStudioNotice(QStringLiteral("Ошибка"), QStringLiteral("Не удалось открыть файл."), true);
						return;
					}
					raw = f.readAll();
				}
				QJsonObject parsed;
				QString err;
				if (!LottieEdit::ParseTgsJson(raw, &parsed, &err)) {
					guard->showStudioNotice(QStringLiteral("Некорректный файл"), err, true);
					return;
				}
				guard->_originalDocJson = parsed;
				guard->loadEditableDocument(parsed, true);
				guard->setStatus(QStringLiteral("Загружен файл: %1").arg(fileName));
			});
	}

	void exportToFile(bool packedTgs) {
		const QByteArray payload = packedTgs
			? _lastPackedTgs
			: LottieEdit::ExportCompactJsonBytes(_docJson, true);
		if (payload.isEmpty()) {
			showStudioNotice(QStringLiteral("Ошибка"), QStringLiteral("Сборка файла дала пустой результат."), true);
			return;
		}
		const QString filter = packedTgs
			? QStringLiteral("Telegram Animated Sticker/Emoji (*.tgs);;") + FileDialog::AllFilesFilter()
			: QStringLiteral("Lottie JSON (*.json);;") + FileDialog::AllFilesFilter();
		const QString defName = packedTgs
			? QStringLiteral("xenon_emoji.tgs")
			: QStringLiteral("xenon_emoji.json");
		const QPointer<EmojiCreatorBox> guard(this);
		FileDialog::GetWritePath(
			window(),
			packedTgs ? QStringLiteral("Сохранить .tgs") : QStringLiteral("Сохранить .json"),
			filter,
			defName,
			[guard, payload](const QString &path) {
				if (!guard || path.isEmpty()) {
					return;
				}
				QSaveFile sf(path);
				if (!sf.open(QIODevice::WriteOnly) || sf.write(payload) != payload.size() || !sf.commit()) {
					guard->showStudioNotice(QStringLiteral("Ошибка записи"), QStringLiteral("Не удалось записать файл на диск."), true);
					return;
				}
				guard->setStatus(QStringLiteral("Сохранено в %1 (%2 байт)").arg(QFileInfo(path).fileName()).arg(payload.size()));
			});
	}

	void setStatus(const QString &text) {
		if (_statusLabel) {
			_statusLabel->setText(text);
		}
	}

	base::weak_ptr<Window::SessionController> _controllerWeak;
	base::weak_ptr<Main::Session> _sessionWeak;
	DocumentData *_initialEmoji = nullptr;
	XenonModalStyles _styles;
	QWidget *_studioRoot = nullptr;
	rpl::lifetime _lifetime;

	DocumentId _currentDocId = 0;
	QString _currentDocLabel;
	DocumentId _pendingDocId = 0;
	std::shared_ptr<Data::DocumentMedia> _pendingMedia;

	QJsonObject _originalDocJson;
	QJsonObject _docJson;
	QJsonObject _dragBaseDoc;
	bool _dragActive = false;
	LottieEdit::LottieMeta _meta;
	QByteArray _lastPackedTgs;
	std::vector<QJsonObject> _undoStack;
	std::vector<QJsonObject> _redoStack;
	std::vector<PackStickerQueueItem> _queuedPackItems;

	SelectedLayerRef _selectedLayer;
	std::optional<SelectedLayerRef> _soloPreviewLayer;
	bool _updatingLayerTree = false;
	bool _updatingInspector = false;
	bool _scrubbingSlider = false;

	SourceFilter _sourceFilter = SourceFilter::AllPacks;
	std::vector<not_null<DocumentData*>> _gridDocs;
	std::vector<std::pair<QListWidgetItem*, std::shared_ptr<Data::DocumentMedia>>> _gridDocViews;
	QTimer _thumbRefreshTimer;

	QLabel *_targetLabel = nullptr;
	QLabel *_metaBadge = nullptr;
	QLabel *_sizeBadge = nullptr;
	QLabel *_statusLabel = nullptr;
	QPushButton *_undoBtn = nullptr;
	QPushButton *_redoBtn = nullptr;
	QPushButton *_resetBtn = nullptr;
	QPushButton *_addToPackBtn = nullptr;
	QPushButton *_openPackCreatorBtn = nullptr;
	QPointer<Ui::RoundButton> _clearOverrideBtn;
	QPointer<Ui::RoundButton> _applyOverrideBtn;

	QPushButton *_tabAllBtn = nullptr;
	QPushButton *_tabOverridesBtn = nullptr;
	QPushButton *_tabTemplatesBtn = nullptr;
	QLineEdit *_searchEdit = nullptr;
	QComboBox *_packCombo = nullptr;
	QListWidget *_emojiList = nullptr;

	QFrame *_layerPreviewBanner = nullptr;
	QLabel *_layerPreviewLabel = nullptr;
	LottiePreviewCanvas *_canvas = nullptr;
	QPushButton *_playPauseBtn = nullptr;
	QSlider *_timelineSlider = nullptr;
	QLabel *_frameLabel = nullptr;
	QListWidget *_layerList = nullptr;

	QLabel *_selectedLayerBadge = nullptr;
	QCheckBox *_layerVisibleCheck = nullptr;
	QComboBox *_layerParentCombo = nullptr;
	QDoubleSpinBox *_trXSpin = nullptr;
	QDoubleSpinBox *_trYSpin = nullptr;
	QDoubleSpinBox *_trScaleSpin = nullptr;
	QDoubleSpinBox *_trRotSpin = nullptr;
	QDoubleSpinBox *_trOpacitySpin = nullptr;
	QDoubleSpinBox *_trIpSpin = nullptr;
	QDoubleSpinBox *_trOpSpin = nullptr;
	QDoubleSpinBox *_strokeScaleSpin = nullptr;

	QCheckBox *_colorScopeSelectedCheck = nullptr;
	QComboBox *_colorFilterCombo = nullptr;
	QSlider *_hueSlider = nullptr;
	QLabel *_hueValueLabel = nullptr;
	QSlider *_satSlider = nullptr;
	QLabel *_satValueLabel = nullptr;
	QSlider *_valSlider = nullptr;
	QLabel *_valValueLabel = nullptr;
	QCheckBox *_tintNeutralsCheck = nullptr;
	QSlider *_colorTolSlider = nullptr;
	QLabel *_colorTolLabel = nullptr;
	QListWidget *_paletteList = nullptr;

	QLineEdit *_textInput = nullptr;
	QLabel *_textPreviewLabel = nullptr;
	QLineEdit *_textFontFilterEdit = nullptr;
	QStringList _allFontFamilies;
	QComboBox *_textFontCombo = nullptr;
	QDoubleSpinBox *_textSizeSpin = nullptr;
	QComboBox *_textWeightCombo = nullptr;
	QCheckBox *_textItalicCheck = nullptr;
	QDoubleSpinBox *_textTrackingSpin = nullptr;
	QPushButton *_textFillBtn = nullptr;
	QPushButton *_textStrokeBtn = nullptr;
	QDoubleSpinBox *_textStrokeWidthSpin = nullptr;
	QCheckBox *_textBgPillCheck = nullptr;
	QPushButton *_textBgBtn = nullptr;
	QComboBox *_textWarpCombo = nullptr;
	QComboBox *_textParentCombo = nullptr;
	QDoubleSpinBox *_textOffXSpin = nullptr;
	QDoubleSpinBox *_textOffYSpin = nullptr;
	QComboBox *_textAnimCombo = nullptr;
	QColor _textFillColor;
	QColor _textStrokeColor;
	QColor _textBgPillColor;

	QCheckBox *_fxScopeSelectedCheck = nullptr;
	QPushButton *_fxShimmerBtn1 = nullptr;
	QPushButton *_fxShimmerBtn2 = nullptr;
	QDoubleSpinBox *_fxGlitchSpin = nullptr;
	QSpinBox *_fxPixelSpin = nullptr;
	QDoubleSpinBox *_fxSpeedSpin = nullptr;
	QColor _fxShimmerC1;
	QColor _fxShimmerC2;
};

} // namespace

void ShowEmojiCreatorBox(
		not_null<Window::SessionController*> controller,
		DocumentData *initialEmoji) {
	static QPointer<EmojiCreatorBox> activeBox;
	if (activeBox) {
		if (initialEmoji) {
			activeBox->openDocumentEmojiPublic(initialEmoji);
		}
		activeBox->raise();
		activeBox->setFocus();
		return;
	}

	auto box = Box<EmojiCreatorBox>(controller, initialEmoji);
	activeBox = box.data();
	controller->show(std::move(box));
}

} // namespace Xenongram
