/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_emoji_studio.h"

#include "apiwrap.h"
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
#include <QtGui/QFontMetrics>
#include <QtGui/QIcon>
#include <QtGui/QImage>
#include <QtGui/QKeySequence>
#include <QtGui/QLinearGradient>
#include <QtGui/QMouseEvent>
#include <QtGui/QPaintEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QPixmap>
#include <QtGui/QRadialGradient>
#include <QtGui/QShortcut>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFontComboBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QSplitter>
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
constexpr int kPreviewRenderBox = 240;
constexpr int kHitProbeBox = 96;
constexpr int kMaxBBoxCacheEntries = 256;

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

class LottiePreviewCanvas final : public QWidget {
public:
	explicit LottiePreviewCanvas(QWidget *parent = nullptr)
	: QWidget(parent)
	, _renderer(Lottie::MakeFrameRenderer()) {
		setMinimumSize(252, 240);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		setFixedHeight(252);
		setMouseTracking(true);
	}

	std::function<void(int currentFrame, int totalFrames)> onFrameUpdated;
	std::function<void(const QString &error)> onLoadError;
	std::function<void(int scopeIdx, int arrayIndex)> onLayerClicked;

	void setEditableDocument(const QJsonObject &doc, const QByteArray &plainJson) {
		_docJson = doc;
		++_docRevision;
		_bboxCache.clear();
		_selProvider.reset();
		_selToken.reset();
		setDocumentJson(plainJson);
		rebuildSelectedLayerProvider();
	}

	void setSelectedLayer(int scopeIdx, int arrayIndex, const QString &name) {
		const bool changed = (_selectedScopeIdx != scopeIdx)
			|| (_selectedArrayIdx != arrayIndex)
			|| (_selectedName != name);
		_selectedScopeIdx = scopeIdx;
		_selectedArrayIdx = arrayIndex;
		_selectedName = name;
		if (changed) {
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
		if (!_lastRenderRect.isEmpty() && _lastRenderRect.contains(event->position())) {
			setCursor(Qt::PointingHandCursor);
		} else {
			unsetCursor();
		}
		QWidget::mouseMoveEvent(event);
	}

	void mousePressEvent(QMouseEvent *event) override {
		if (event->button() == Qt::LeftButton && onLayerClicked) {
			if (const auto hit = hitTestLayerAt(event->position())) {
				onLayerClicked(hit->first, hit->second);
				event->accept();
				return;
			}
		}
		QWidget::mousePressEvent(event);
	}

	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const auto pal = Xenongram::Theme::CurrentAccentPalette();
		const QRectF r = rect().adjusted(1, 1, -1, -1);

		// Obsidian backdrop + soft radial accent aura
		QPainterPath clipPath;
		clipPath.addRoundedRect(r, 12.0, 12.0);
		p.setClipPath(clipPath);

		if (_darkChecker) {
			const int tile = 14;
			const QColor c1(14, 15, 22);
			const QColor c2(21, 23, 33);
			for (int y = 0; y < height(); y += tile) {
				for (int x = 0; x < width(); x += tile) {
					const bool odd = ((x / tile + y / tile) & 1) != 0;
					p.fillRect(QRect(x, y, tile, tile), odd ? c2 : c1);
				}
			}
		} else {
			p.fillRect(rect(), QColor(235, 238, 245));
		}

		QRadialGradient aura(r.center(), r.width() * 0.48);
		aura.setColorAt(0.0, QColor(pal.primary.red(), pal.primary.green(), pal.primary.blue(), 46));
		aura.setColorAt(0.65, QColor(pal.deep.red(), pal.deep.green(), pal.deep.blue(), 16));
		aura.setColorAt(1.0, QColor(0, 0, 0, 0));
		p.fillRect(r, aura);

		p.setClipping(false);
		p.setPen(QPen(QColor(255, 255, 255, 28), 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(r, 12.0, 12.0);

		const int side = std::max(32, std::min(width() - 28, height() - 28));
		const QRectF dst(
			(width() - side) * 0.5,
			(height() - side) * 0.5,
			side,
			side);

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
			p.setPen(QColor(245, 90, 114));
			p.drawText(r, Qt::AlignCenter, QStringLiteral("Ошибка рендера кадра"));
		} else {
			_lastRenderRect = QRectF();
			p.setPen(QColor(152, 160, 182));
			p.drawText(r, Qt::AlignCenter, QStringLiteral("Выберите эмодзи или шаблон слева"));
		}
	}

private:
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

	void paintSelectedLayerOverlay(
			QPainter &p,
			const QRectF &bounds,
			const QRectF &renderRect,
			const Theme::AccentPalette &pal) {
		if (_selectedArrayIdx < 0) {
			return;
		}
		const int frameIdx = std::clamp(_currentFrame, 0, std::max(0, _totalFrames - 1));
		const QRectF norm = selectedLayerNormBBox(frameIdx);
		if (norm.isEmpty()) {
			return;
		}

		QRectF selRect(
			renderRect.left() + norm.left() * renderRect.width(),
			renderRect.top() + norm.top() * renderRect.height(),
			std::max(10.0, norm.width() * renderRect.width()),
			std::max(10.0, norm.height() * renderRect.height()));
		selRect = selRect.adjusted(-4.0, -4.0, 4.0, 4.0)
			.intersected(bounds.adjusted(4.0, 4.0, -4.0, -4.0));
		if (selRect.width() < 6.0 || selRect.height() < 6.0) {
			return;
		}

		p.save();

		// Subtle tinted interior highlight + crisp outer glow + Obsidian dashed stroke
		QColor fillCol = pal.primary;
		fillCol.setAlpha(20);
		p.setPen(Qt::NoPen);
		p.setBrush(fillCol);
		p.drawRoundedRect(selRect, 5.0, 5.0);

		QColor haloCol = pal.bright;
		haloCol.setAlpha(90);
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(haloCol, 3.0));
		p.drawRoundedRect(selRect, 5.0, 5.0);

		QPen dashPen(pal.bright, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		p.setPen(dashPen);
		p.drawRoundedRect(selRect, 5.0, 5.0);

		// 4 crisp corner handles
		const std::array<QPointF, 4> corners = {
			selRect.topLeft(),
			selRect.topRight(),
			selRect.bottomLeft(),
			selRect.bottomRight(),
		};
		for (const auto &pt : corners) {
			const QRectF hRect(pt.x() - 3.5, pt.y() - 3.5, 7.0, 7.0);
			p.setBrush(QColor(250, 250, 255));
			p.setPen(QPen(pal.primary, 1.5));
			p.drawRoundedRect(hRect, 2.0, 2.0);
		}

		// Compact layer name chip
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
		qreal chipX = std::clamp(
			selRect.left(),
			bounds.left() + 6.0,
			std::max(bounds.left() + 6.0, bounds.right() - chipW - 6.0));
		qreal chipY = (selRect.top() - chipH - 4.0 >= bounds.top() + 5.0)
			? (selRect.top() - chipH - 4.0)
			: std::min(bounds.bottom() - chipH - 5.0, selRect.bottom() + 4.0);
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
	std::vector<BBoxCacheEntry> _bboxCache;
	int _totalFrames = 0;
	int _currentFrame = 0;
	int _lastNotifiedFrame = -1;
	int _lastNotifiedTotal = -1;
	bool _playing = true;
	bool _darkChecker = true;
	bool _hasError = false;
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
		const int targetW = std::clamp(winW - 36, 860, 1140);
		const int targetH = std::clamp(winH - 76, 540, 720);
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
			if (const auto ctrl = _controllerWeak.get()) {
				ctrl->show(Ui::MakeInformBox(title + QStringLiteral("\n\n") + body));
				return;
			}
		}
		showToast(title + QStringLiteral(": ") + body);
	}

	void applyObsidianTheme() {
		const auto pal = Theme::CurrentAccentPalette();
		const QString pHex = pal.primary.name(QColor::HexRgb);
		const QString bHex = pal.bright.name(QColor::HexRgb);
		const QString dHex = pal.deep.name(QColor::HexRgb);

		const QString studioExtra = QStringLiteral(
			"QFrame#StudioGlass {"
			"  background-color: #121217;"
			"  border: 1px solid #262630; border-radius: 10px;"
			"}"
			"QLabel#StudioTitle { color: #F4F4F6; font-size: 14px; font-weight: 700; }"
			"QLabel#StudioSection { color: #9DA7BE; font-size: 10px; font-weight: 700; letter-spacing: 0.7px; }"
			"QLabel#StudioMuted { color: #9494A3; font-size: 11.5px; }"
			"QLabel#StudioBadgeOk {"
			"  background: rgba(54,204,126,34); color: #6EF0A8;"
			"  border: 1px solid rgba(72,220,142,95); border-radius: 7px;"
			"  padding: 3px 8px; font-size: 11px; font-weight: 700;"
			"}"
			"QLabel#StudioBadgeWarn {"
			"  background: rgba(235,68,94,42); color: #FF94A6;"
			"  border: 1px solid rgba(245,88,114,115); border-radius: 7px;"
			"  padding: 3px 8px; font-size: 11px; font-weight: 700;"
			"}"
			"QLabel#StudioBadgeInfo {"
			"  background: #18181F; color: #D4DAEA;"
			"  border: 1px solid #262630; border-radius: 7px;"
			"  padding: 3px 8px; font-size: 11px; font-weight: 600;"
			"}"
			"QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QFontComboBox {"
			"  background: #0E0E13; color: #F4F4F6;"
			"  border: 1px solid #262630; border-radius: 7px;"
			"  padding: 4px 8px; font-size: 12px;"
			"}"
			"QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus {"
			"  border-color: %2;"
			"}"
			"QListWidget {"
			"  background: #0E0E13; color: #E8E8EE;"
			"  border: 1px solid #262630; border-radius: 8px; padding: 4px; outline: none;"
			"}"
			"QListWidget::item { border-radius: 6px; padding: 4px 6px; margin: 1px 0; }"
			"QListWidget::item:selected { background: rgba(%4,%5,%6,64); border: 1px solid %2; color: #FFFFFF; }"
			"QListWidget::item:hover { background: #1A1A23; }"
			"QTabWidget::pane {"
			"  background: #121217; border: 1px solid #262630; border-radius: 9px;"
			"}"
			"QTabBar::tab {"
			"  background: #0E0E13; color: #9494A3;"
			"  border: 1px solid #262630; border-bottom: none;"
			"  border-top-left-radius: 7px; border-top-right-radius: 7px;"
			"  padding: 5px 10px; margin-right: 3px; font-size: 11px; font-weight: 600;"
			"}"
			"QTabBar::tab:selected { background: %1; color: #FFFFFF; border-color: %2; }"
			"QPushButton {"
			"  background: #18181F; color: #E8E8EE;"
			"  border: 1px solid #262630; border-radius: 7px;"
			"  padding: 5px 10px; font-size: 11.5px; font-weight: 600;"
			"}"
			"QPushButton:hover { background: #22222C; border-color: #3A3A4A; }"
			"QPushButton:checked, QPushButton#StudioPrimary { background: %1; border-color: %2; color: #FFFFFF; }"
			"QPushButton#StudioPrimary:hover { background: %2; }"
			"QPushButton#StudioDanger { background: rgba(214,34,64,34); border-color: rgba(245,76,108,100); color: #FFB6C2; }"
			"QPushButton#StudioDanger:hover { background: rgba(214,34,64,62); }"
			"QPushButton:disabled { color: #5C5C6C; background: #121217; border-color: #1E1E26; }"
			"QCheckBox { color: #D4D4DF; font-size: 12px; spacing: 7px; }"
			"QCheckBox::indicator { width: 15px; height: 15px; border-radius: 4px; border: 1.5px solid #525262; background: #0E0E13; }"
			"QCheckBox::indicator:checked { background: %1; border-color: %2; }"
			"QSlider::groove:horizontal { height: 5px; border-radius: 2.5px; background: #23232E; }"
			"QSlider::sub-page:horizontal { border-radius: 2.5px; background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 %3, stop:1 %2); }"
			"QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: #F4F4F6; border: 2px solid %1; }"
			"QScrollArea { background: transparent; border: none; }"
			"QSplitter::handle { background: #262630; width: 2px; }")
			.arg(pHex, bHex, dHex)
			.arg(pal.primary.red())
			.arg(pal.primary.green())
			.arg(pal.primary.blue());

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

		_metaBadge = new QLabel(QStringLiteral("512×512 · 60 FPS"), headerCard);
		_metaBadge->setObjectName(QStringLiteral("StudioBadgeInfo"));
		hdrTop->addWidget(_metaBadge);

		_sizeBadge = new QLabel(QStringLiteral("TGS: 0 / 64 KB"), headerCard);
		_sizeBadge->setObjectName(QStringLiteral("StudioBadgeOk"));
		hdrTop->addWidget(_sizeBadge);
		hdrCol->addLayout(hdrTop);

		auto *hdrTools = new QHBoxLayout();
		hdrTools->setSpacing(6);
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

		hdrTools->addStretch(1);

		auto *importBtn = new QPushButton(QStringLiteral("Открыть .tgs/.json"), headerCard);
		importBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(importBtn, &QPushButton::clicked, this, [this] { importFromFile(); });
		hdrTools->addWidget(importBtn);

		auto *exportTgsBtn = new QPushButton(QStringLiteral("Экспорт .tgs"), headerCard);
		exportTgsBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(exportTgsBtn, &QPushButton::clicked, this, [this] { exportToFile(true); });
		hdrTools->addWidget(exportTgsBtn);

		auto *exportJsonBtn = new QPushButton(QStringLiteral("Экспорт .json"), headerCard);
		exportJsonBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(exportJsonBtn, &QPushButton::clicked, this, [this] { exportToFile(false); });
		hdrTools->addWidget(exportJsonBtn);
		hdrCol->addLayout(hdrTools);

		root->addWidget(headerCard);

		new QShortcut(QKeySequence::Undo, _studioRoot, [this] { undo(); });
		new QShortcut(QKeySequence::Redo, _studioRoot, [this] { redo(); });

		// 3-column studio workspace
		auto *splitter = new QSplitter(Qt::Horizontal, _studioRoot);
		splitter->setChildrenCollapsible(false);

		auto *leftCol = buildLeftLibraryColumn();
		leftCol->setMinimumWidth(205);
		auto *centerCol = buildCenterStageColumn();
		centerCol->setMinimumWidth(275);
		auto *rightCol = buildRightInspectorColumn();
		rightCol->setMinimumWidth(275);

		splitter->addWidget(leftCol);
		splitter->addWidget(centerCol);
		splitter->addWidget(rightCol);

		splitter->setStretchFactor(0, 2);
		splitter->setStretchFactor(1, 3);
		splitter->setStretchFactor(2, 3);
		splitter->setSizes({ 240, 345, 345 });
		root->addWidget(splitter, 1);

		_statusLabel = new QLabel(QStringLiteral("Кликни по элементу на стикере, чтобы выбрать его слой"), _studioRoot);
		_statusLabel->setObjectName(QStringLiteral("StudioMuted"));
		root->addWidget(_statusLabel);
	}

	QWidget *buildLeftLibraryColumn() {
		auto *card = new QFrame(this);
		card->setObjectName(QStringLiteral("StudioGlass"));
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

		// Mode pills
		auto *modeRow = new QHBoxLayout();
		modeRow->setSpacing(4);
		_tabAllBtn = new QPushButton(QStringLiteral("Скачанные"), card);
		_tabOverridesBtn = new QPushButton(QStringLiteral("Патчи"), card);
		_tabTemplatesBtn = new QPushButton(QStringLiteral("Шаблоны"), card);
		for (auto *btn : { _tabAllBtn, _tabOverridesBtn, _tabTemplatesBtn }) {
			btn->setCheckable(true);
			btn->setCursor(Qt::PointingHandCursor);
			modeRow->addWidget(btn, 1);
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
		QObject::connect(_packCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
			loadSelectedPackFromServerIfNeeded();
			rebuildEmojiGrid();
		});
		lay->addWidget(_packCombo);

		_emojiList = new QListWidget(card);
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

		auto *stageHdr = new QHBoxLayout();
		auto *stageTitle = new QLabel(QStringLiteral("ЖИВОЙ ПРЕВЬЮ 60 FPS"), stageCard);
		stageTitle->setObjectName(QStringLiteral("StudioSection"));
		stageHdr->addWidget(stageTitle);

		auto *pickHint = new QLabel(QStringLiteral("· клик выбирает слой"), stageCard);
		pickHint->setObjectName(QStringLiteral("StudioMuted"));
		stageHdr->addWidget(pickHint);
		stageHdr->addStretch(1);

		auto *bgToggle = new QCheckBox(QStringLiteral("Тёмная сетка"), stageCard);
		bgToggle->setChecked(true);
		QObject::connect(bgToggle, &QCheckBox::toggled, this, [this](bool dark) {
			if (_canvas) {
				_canvas->setCheckerboardDark(dark);
			}
		});
		stageHdr->addWidget(bgToggle);
		stageLay->addLayout(stageHdr);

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
		stageLay->addWidget(_canvas);

		// Timeline scrubber row
		auto *transport = new QHBoxLayout();
		transport->setSpacing(8);

		_playPauseBtn = new QPushButton(QStringLiteral("Пауза"), stageCard);
		_playPauseBtn->setCursor(Qt::PointingHandCursor);
		_playPauseBtn->setFixedWidth(74);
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

		lay->addWidget(stageCard);

		// Layer tree card
		auto *layerCard = new QFrame(col);
		layerCard->setObjectName(QStringLiteral("StudioGlass"));
		auto *layerLay = new QVBoxLayout(layerCard);
		layerLay->setContentsMargins(12, 10, 12, 10);
		layerLay->setSpacing(6);

		auto *layerHdr = new QHBoxLayout();
		auto *layerTitle = new QLabel(QStringLiteral("СЛОИ КОМПОЗИЦИИ"), layerCard);
		layerTitle->setObjectName(QStringLiteral("StudioSection"));
		layerHdr->addWidget(layerTitle);
		layerHdr->addStretch(1);

		auto addSmallBtn = [&](const QString &label, auto fn) {
			auto *btn = new QPushButton(label, layerCard);
			btn->setCursor(Qt::PointingHandCursor);
			btn->setStyleSheet(QStringLiteral("padding: 4px 8px; font-size: 11px;"));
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
		QObject::connect(_layerList, &QListWidget::currentRowChanged, this, [this](int row) {
			onLayerSelectionChanged(row);
		});
		QObject::connect(_layerList, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
			onLayerItemCheckChanged(item);
		});
		layerLay->addWidget(_layerList, 1);

		lay->addWidget(layerCard, 1);
		return col;
	}

	QWidget *buildRightInspectorColumn() {
		auto *card = new QFrame(this);
		card->setObjectName(QStringLiteral("StudioGlass"));
		auto *lay = new QVBoxLayout(card);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(8);

		auto *hdr = new QLabel(QStringLiteral("ИНСПЕКТОР СВОЙСТВ"), card);
		hdr->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(hdr);

		auto *tabs = new QTabWidget(card);
		tabs->addTab(buildLayerTab(), QStringLiteral("Слой"));
		tabs->addTab(buildColorsTab(), QStringLiteral("Цвета"));
		tabs->addTab(buildTextTab(), QStringLiteral("Текст"));
		tabs->addTab(buildEffectsTab(), QStringLiteral("Эффекты"));
		lay->addWidget(tabs, 1);

		return card;
	}

	QWidget *buildLayerTab() {
		auto *scroll = new QScrollArea(this);
		scroll->setWidgetResizable(true);
		auto *box = new QWidget(scroll);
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

		// Quick nudges
		auto *nudgeRow = new QHBoxLayout();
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
		scroll->setWidget(box);
		return scroll;
	}

	QWidget *buildColorsTab() {
		auto *box = new QWidget(this);
		auto *lay = new QVBoxLayout(box);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(8);

		auto *ctrlRow = new QHBoxLayout();
		_colorScopeSelectedCheck = new QCheckBox(QStringLiteral("Только выбранный слой"), box);
		QObject::connect(_colorScopeSelectedCheck, &QCheckBox::toggled, this, [this] {
			rebuildPaletteList();
		});
		ctrlRow->addWidget(_colorScopeSelectedCheck);
		ctrlRow->addStretch(1);

		_colorFilterCombo = new QComboBox(box);
		_colorFilterCombo->addItem(QStringLiteral("Все каналы"), int(LottieEdit::ColorChannelFilter::All));
		_colorFilterCombo->addItem(QStringLiteral("Только заливка"), int(LottieEdit::ColorChannelFilter::FillOnly));
		_colorFilterCombo->addItem(QStringLiteral("Только обводка"), int(LottieEdit::ColorChannelFilter::StrokeOnly));
		QObject::connect(_colorFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
			rebuildPaletteList();
		});
		ctrlRow->addWidget(_colorFilterCombo);
		lay->addLayout(ctrlRow);

		auto *quickRow = new QHBoxLayout();
		auto *accentBtn = new QPushButton(QStringLiteral("В акцент Xenongram"), box);
		accentBtn->setObjectName(QStringLiteral("StudioPrimary"));
		accentBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(accentBtn, &QPushButton::clicked, this, [this] {
			const QColor acc = Theme::AccentColor();
			applyDocMutation(QStringLiteral("Акцент Xenongram"), [&](QJsonObject &doc) {
				return LottieEdit::RecolorToAccent(doc, acc) > 0;
			});
		});
		quickRow->addWidget(accentBtn);
		lay->addLayout(quickRow);

		// Hue shift row
		auto *hueHdr = new QHBoxLayout();
		auto *hueLbl = new QLabel(QStringLiteral("СДВИГ ОТТЕНКА (HUE)"), box);
		hueLbl->setObjectName(QStringLiteral("StudioSection"));
		hueHdr->addWidget(hueLbl);
		hueHdr->addStretch(1);
		_hueValueLabel = new QLabel(QStringLiteral("0°"), box);
		_hueValueLabel->setObjectName(QStringLiteral("StudioMuted"));
		hueHdr->addWidget(_hueValueLabel);
		lay->addLayout(hueHdr);

		auto *hueRow = new QHBoxLayout();
		_hueSlider = new QSlider(Qt::Horizontal, box);
		_hueSlider->setRange(-180, 180);
		_hueSlider->setValue(0);
		QObject::connect(_hueSlider, &QSlider::valueChanged, this, [this](int val) {
			if (_hueValueLabel) {
				_hueValueLabel->setText(QStringLiteral("%1°").arg(val));
			}
		});
		hueRow->addWidget(_hueSlider, 1);

		auto *applyHueBtn = new QPushButton(QStringLiteral("Сдвинуть"), box);
		applyHueBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(applyHueBtn, &QPushButton::clicked, this, [this] {
			const int deg = _hueSlider->value();
			if (deg == 0) {
				return;
			}
			applyDocMutation(QStringLiteral("Сдвиг оттенка"), [&](QJsonObject &doc) {
				return LottieEdit::ShiftDocumentHue(doc, double(deg)) > 0;
			});
			_hueSlider->setValue(0);
		});
		hueRow->addWidget(applyHueBtn);
		lay->addLayout(hueRow);

		auto *palLbl = new QLabel(QStringLiteral("ПАЛИТРА (КЛИК — ЗАМЕНИТЬ ЦВЕТ)"), box);
		palLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(palLbl);

		_paletteList = new QListWidget(box);
		QObject::connect(_paletteList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
			if (!item) {
				return;
			}
			const QRgb targetRgb = QRgb(item->data(Qt::UserRole).toUInt());
			const QColor current(targetRgb);
			const QColor picked = PickObsidianColor(
				current,
				this,
				QStringLiteral("Замена цвета слоя/эмодзи"),
				false);
			if (!picked.isValid()) {
				return;
			}
			const auto filter = static_cast<LottieEdit::ColorChannelFilter>(
				_colorFilterCombo->currentData().toInt());
			const bool onlySelected = _colorScopeSelectedCheck->isChecked() && _selectedLayer.arrayIndex >= 0;
			const int scope = onlySelected ? _selectedLayer.scopeIdx : -2;
			const int layerIdx = onlySelected ? _selectedLayer.arrayIndex : -1;
			applyDocMutation(QStringLiteral("Замена цвета"), [&](QJsonObject &doc) {
				return LottieEdit::ReplaceColor(doc, targetRgb, picked, filter, scope, layerIdx) > 0;
			});
		});
		lay->addWidget(_paletteList, 1);
		return box;
	}

	QWidget *buildTextTab() {
		auto *scroll = new QScrollArea(this);
		scroll->setWidgetResizable(true);
		auto *box = new QWidget(scroll);
		auto *lay = new QVBoxLayout(box);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(8);

		auto *hdr = new QLabel(QStringLiteral("ВЕКТОРНЫЙ ТЕКСТ НА СЛОЙ"), box);
		hdr->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(hdr);

		_textInput = new QLineEdit(box);
		_textInput->setPlaceholderText(QStringLiteral("Введите текст для эмодзи..."));
		_textInput->setText(QStringLiteral("XENON"));
		lay->addWidget(_textInput);

		auto *fontRow = new QHBoxLayout();
		_textFontCombo = new QFontComboBox(box);
		_textFontCombo->setCurrentFont(QFont(QStringLiteral("Inter")));
		fontRow->addWidget(_textFontCombo, 1);

		_textSizeSpin = new QDoubleSpinBox(box);
		_textSizeSpin->setRange(14.0, 260.0);
		_textSizeSpin->setValue(84.0);
		_textSizeSpin->setSuffix(QStringLiteral(" px"));
		fontRow->addWidget(_textSizeSpin);
		lay->addLayout(fontRow);

		auto *styleRow = new QHBoxLayout();
		_textBoldCheck = new QCheckBox(QStringLiteral("Жирный"), box);
		_textBoldCheck->setChecked(true);
		_textItalicCheck = new QCheckBox(QStringLiteral("Курсив"), box);
		styleRow->addWidget(_textBoldCheck);
		styleRow->addWidget(_textItalicCheck);
		styleRow->addStretch(1);
		lay->addLayout(styleRow);

		auto *colRow = new QHBoxLayout();
		_textFillColor = QColor(248, 250, 255);
		_textStrokeColor = Theme::AccentColor();

		_textFillBtn = new QPushButton(QStringLiteral("Цвет текста"), box);
		_textFillBtn->setCursor(Qt::PointingHandCursor);
		updateColorButtonChip(_textFillBtn, _textFillColor);
		QObject::connect(_textFillBtn, &QPushButton::clicked, this, [this] {
			const QColor c = PickObsidianColor(_textFillColor, this, QStringLiteral("Цвет заливки текста"), false);
			if (c.isValid()) {
				_textFillColor = c;
				updateColorButtonChip(_textFillBtn, _textFillColor);
			}
		});
		colRow->addWidget(_textFillBtn, 1);

		_textStrokeBtn = new QPushButton(QStringLiteral("Обводка"), box);
		_textStrokeBtn->setCursor(Qt::PointingHandCursor);
		updateColorButtonChip(_textStrokeBtn, _textStrokeColor);
		QObject::connect(_textStrokeBtn, &QPushButton::clicked, this, [this] {
			const QColor c = PickObsidianColor(_textStrokeColor, this, QStringLiteral("Цвет обводки текста"), false);
			if (c.isValid()) {
				_textStrokeColor = c;
				updateColorButtonChip(_textStrokeBtn, _textStrokeColor);
			}
		});
		colRow->addWidget(_textStrokeBtn, 1);

		_textStrokeWidthSpin = new QDoubleSpinBox(box);
		_textStrokeWidthSpin->setRange(0.0, 24.0);
		_textStrokeWidthSpin->setSingleStep(1.0);
		_textStrokeWidthSpin->setValue(4.0);
		_textStrokeWidthSpin->setSuffix(QStringLiteral(" px"));
		colRow->addWidget(_textStrokeWidthSpin);
		lay->addLayout(colRow);

		auto *parentLbl = new QLabel(QStringLiteral("ПРИВЯЗКА К ДВИЖЕНИЮ СЛОЯ"), box);
		parentLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(parentLbl);

		_textParentCombo = new QComboBox(box);
		lay->addWidget(_textParentCombo);

		auto *offRow = new QHBoxLayout();
		offRow->addWidget(new QLabel(QStringLiteral("Смещение X:"), box));
		_textOffXSpin = new QDoubleSpinBox(box);
		_textOffXSpin->setRange(-512.0, 512.0);
		_textOffXSpin->setSingleStep(8.0);
		_textOffXSpin->setValue(0.0);
		offRow->addWidget(_textOffXSpin, 1);

		offRow->addWidget(new QLabel(QStringLiteral("Y:"), box));
		_textOffYSpin = new QDoubleSpinBox(box);
		_textOffYSpin->setRange(-512.0, 512.0);
		_textOffYSpin->setSingleStep(8.0);
		_textOffYSpin->setValue(0.0);
		offRow->addWidget(_textOffYSpin, 1);
		lay->addLayout(offRow);

		auto *animLbl = new QLabel(QStringLiteral("АНИМАЦИЯ ПОЯВЛЕНИЯ ТЕКСТА"), box);
		animLbl->setObjectName(QStringLiteral("StudioSection"));
		lay->addWidget(animLbl);

		_textAnimCombo = new QComboBox(box);
		_textAnimCombo->addItem(QStringLiteral("Без анимации (статично)"), int(LottieEdit::TextAnimKind::None));
		_textAnimCombo->addItem(QStringLiteral("Выпрыгивание (Pop)"), int(LottieEdit::TextAnimKind::Pop));
		_textAnimCombo->addItem(QStringLiteral("Плавное появление (Fade)"), int(LottieEdit::TextAnimKind::Fade));
		_textAnimCombo->addItem(QStringLiteral("Дыхание (Breathe)"), int(LottieEdit::TextAnimKind::Breathe));
		_textAnimCombo->addItem(QStringLiteral("Пульсация (Pulse)"), int(LottieEdit::TextAnimKind::Pulse));
		_textAnimCombo->setCurrentIndex(1);
		lay->addWidget(_textAnimCombo);

		auto *addTextBtn = new QPushButton(QStringLiteral("Наложить текст на слой"), box);
		addTextBtn->setObjectName(QStringLiteral("StudioPrimary"));
		addTextBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(addTextBtn, &QPushButton::clicked, this, [this] {
			const QString txt = _textInput->text().trimmed();
			if (txt.isEmpty()) {
				showStudioNotice(QStringLiteral("Пустой текст"), QStringLiteral("Введите текст для наложения."), false);
				return;
			}
			QFont f = _textFontCombo->currentFont();
			f.setBold(_textBoldCheck->isChecked());
			f.setItalic(_textItalicCheck->isChecked());

			LottieEdit::TextOverlaySpec spec;
			spec.text = txt;
			spec.font = f;
			spec.fontSize = _textSizeSpin->value();
			spec.fillColor = _textFillColor;
			spec.strokeColor = _textStrokeColor;
			spec.strokeWidth = _textStrokeWidthSpin->value();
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
		scroll->setWidget(box);
		return scroll;
	}

	QWidget *buildEffectsTab() {
		auto *scroll = new QScrollArea(this);
		scroll->setWidgetResizable(true);
		auto *box = new QWidget(scroll);
		auto *lay = new QVBoxLayout(box);
		lay->setContentsMargins(10, 10, 10, 10);
		lay->setSpacing(9);

		_fxScopeSelectedCheck = new QCheckBox(QStringLiteral("Применять только к выбранному слою"), box);
		lay->addWidget(_fxScopeSelectedCheck);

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

		auto *shimRow = new QHBoxLayout();
		_fxShimmerBtn1 = new QPushButton(QStringLiteral("Цвет 1"), box);
		_fxShimmerBtn1->setCursor(Qt::PointingHandCursor);
		updateColorButtonChip(_fxShimmerBtn1, _fxShimmerC1);
		QObject::connect(_fxShimmerBtn1, &QPushButton::clicked, this, [this] {
			const QColor c = PickObsidianColor(_fxShimmerC1, this, QStringLiteral("Shimmer — цвет 1"), false);
			if (c.isValid()) {
				_fxShimmerC1 = c;
				updateColorButtonChip(_fxShimmerBtn1, _fxShimmerC1);
			}
		});
		shimRow->addWidget(_fxShimmerBtn1);

		_fxShimmerBtn2 = new QPushButton(QStringLiteral("Цвет 2"), box);
		_fxShimmerBtn2->setCursor(Qt::PointingHandCursor);
		updateColorButtonChip(_fxShimmerBtn2, _fxShimmerC2);
		QObject::connect(_fxShimmerBtn2, &QPushButton::clicked, this, [this] {
			const QColor c = PickObsidianColor(_fxShimmerC2, this, QStringLiteral("Shimmer — цвет 2"), false);
			if (c.isValid()) {
				_fxShimmerC2 = c;
				updateColorButtonChip(_fxShimmerBtn2, _fxShimmerC2);
			}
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
		shimRow->addWidget(applyShim, 1);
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

		// Hologram + Metal
		auto *fxBtns = new QHBoxLayout();
		auto *holoBtn = new QPushButton(QStringLiteral("Hologram (Голограмма)"), box);
		holoBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(holoBtn, &QPushButton::clicked, this, [this, scopePair] {
			const auto [sc, idx] = scopePair();
			applyDocMutation(QStringLiteral("Эффект Hologram"), [&](QJsonObject &doc) {
				LottieEdit::ApplyHologramEffect(doc, sc, idx);
				return true;
			});
		});
		fxBtns->addWidget(holoBtn, 1);

		auto *metalBtn = new QPushButton(QStringLiteral("Metal / Chrome"), box);
		metalBtn->setCursor(Qt::PointingHandCursor);
		QObject::connect(metalBtn, &QPushButton::clicked, this, [this, scopePair] {
			const auto [sc, idx] = scopePair();
			applyDocMutation(QStringLiteral("Эффект Metal"), [&](QJsonObject &doc) {
				LottieEdit::ApplyMetalEffect(doc, sc, idx);
				return true;
			});
		});
		fxBtns->addWidget(metalBtn, 1);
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
		scroll->setWidget(box);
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
		if (resetHistory) {
			_undoStack.clear();
			_redoStack.clear();
		}
		refreshAllAfterDocChange();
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
		const QByteArray compactJson = LottieEdit::ExportCompactJsonBytes(_docJson, false);
		_lastPackedTgs = LottieEdit::PackJsonToTgs(_docJson, true);
		_meta = LottieEdit::InspectDocument(_docJson);

		if (_canvas) {
			_canvas->setEditableDocument(_docJson, compactJson);
		}
		updateTargetHeader();
		updateBadges();
		rebuildLayerTree();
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
			const QString parentTag = (l.parentInd >= 0)
				? QStringLiteral(" -> #%1").arg(l.parentInd)
				: QString();
			const QString label = QStringLiteral("%1 %2%3  [%4..%5]")
				.arg(typeTag, l.name, parentTag)
				.arg(int(std::lround(l.ip)))
				.arg(int(std::lround(l.op)));

			auto *item = new QListWidgetItem(label, _layerList);
			item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable | Qt::ItemIsEnabled);
			item->setCheckState(l.hidden ? Qt::Unchecked : Qt::Checked);
			item->setData(Qt::UserRole, l.scopeIdx);
			item->setData(Qt::UserRole + 1, l.arrayIndex);
			item->setData(Qt::UserRole + 2, l.ind);
			item->setData(Qt::UserRole + 3, l.name);
			_layerList->addItem(item);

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

	void onLayerItemCheckChanged(QListWidgetItem *item) {
		if (_updatingLayerTree || !item) {
			return;
		}
		const int scopeIdx = item->data(Qt::UserRole).toInt();
		const int arrayIdx = item->data(Qt::UserRole + 1).toInt();
		const bool hidden = (item->checkState() != Qt::Checked);
		applyDocMutation(QStringLiteral("Видимость слоя"), [&](QJsonObject &doc) {
			return LottieEdit::SetLayerHidden(doc, scopeIdx, arrayIdx, hidden);
		});
	}

	void syncSelectedLayerInspector() {
		_updatingInspector = true;
		if (_selectedLayer.arrayIndex < 0) {
			if (_selectedLayerBadge) {
				_selectedLayerBadge->setText(QStringLiteral("Выберите слой в списке слева"));
			}
			_updatingInspector = false;
			return;
		}

		const auto st = LottieEdit::ReadLayerTransform(
			_docJson,
			_selectedLayer.scopeIdx,
			_selectedLayer.arrayIndex);

		bool hidden = false;
		for (const auto &l : _meta.layers) {
			if (l.scopeIdx == _selectedLayer.scopeIdx && l.arrayIndex == _selectedLayer.arrayIndex) {
				hidden = l.hidden;
				break;
			}
		}

		if (_selectedLayerBadge) {
			_selectedLayerBadge->setText(QStringLiteral("Слой #%1 · %2%3")
				.arg(_selectedLayer.ind)
				.arg(_selectedLayer.name)
				.arg(_selectedLayer.scopeIdx >= 0
					? QStringLiteral(" (Precomp %1)").arg(_selectedLayer.scopeIdx)
					: QString()));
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
		const int targetIdx = _selectedLayer.arrayIndex + delta;
		applyDocMutation(delta < 0 ? QStringLiteral("Слой выше") : QStringLiteral("Слой ниже"), [&](QJsonObject &doc) {
			if (!LottieEdit::MoveLayerOrder(doc, oldScope, _selectedLayer.arrayIndex, delta)) {
				return false;
			}
			_selectedLayer.arrayIndex = targetIdx;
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

	void deleteSelectedLayer() {
		if (_selectedLayer.arrayIndex < 0) {
			return;
		}
		applyDocMutation(QStringLiteral("Удаление слоя"), [&](QJsonObject &doc) {
			return LottieEdit::DeleteLayer(doc, _selectedLayer.scopeIdx, _selectedLayer.arrayIndex);
		});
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

	void importFromFile() {
		const QString path = QFileDialog::getOpenFileName(
			this,
			QStringLiteral("Открыть .tgs или Lottie .json"),
			QString(),
			QStringLiteral("Lottie / Telegram Emoji (*.tgs *.json);;Все файлы (*)"));
		if (path.isEmpty()) {
			return;
		}
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly)) {
			showStudioNotice(QStringLiteral("Ошибка"), QStringLiteral("Не удалось открыть файл."), true);
			return;
		}
		QJsonObject parsed;
		QString err;
		if (!LottieEdit::ParseTgsJson(f.readAll(), &parsed, &err)) {
			showStudioNotice(QStringLiteral("Некорректный файл"), err, true);
			return;
		}
		_originalDocJson = parsed;
		loadEditableDocument(parsed, true);
		setStatus(QStringLiteral("Загружен файл: %1").arg(QFileInfo(path).fileName()));
	}

	void exportToFile(bool packedTgs) {
		const QString filter = packedTgs
			? QStringLiteral("Telegram Animated Sticker/Emoji (*.tgs)")
			: QStringLiteral("Lottie JSON (*.json)");
		const QString defName = packedTgs
			? QStringLiteral("xenon_emoji.tgs")
			: QStringLiteral("xenon_emoji.json");
		const QString path = QFileDialog::getSaveFileName(
			this,
			packedTgs ? QStringLiteral("Сохранить .tgs") : QStringLiteral("Сохранить .json"),
			QStandardPaths::writableLocation(QStandardPaths::DownloadLocation) + QLatin1Char('/') + defName,
			filter);
		if (path.isEmpty()) {
			return;
		}
		const QByteArray payload = packedTgs
			? _lastPackedTgs
			: LottieEdit::ExportCompactJsonBytes(_docJson, true);
		if (payload.isEmpty()) {
			showStudioNotice(QStringLiteral("Ошибка"), QStringLiteral("Сборка файла дала пустой результат."), true);
			return;
		}
		QSaveFile sf(path);
		if (!sf.open(QIODevice::WriteOnly) || sf.write(payload) != payload.size() || !sf.commit()) {
			showStudioNotice(QStringLiteral("Ошибка записи"), QStringLiteral("Не удалось записать файл на диск."), true);
			return;
		}
		setStatus(QStringLiteral("Сохранено в %1 (%2 байт)").arg(QFileInfo(path).fileName()).arg(payload.size()));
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
	LottieEdit::LottieMeta _meta;
	QByteArray _lastPackedTgs;
	std::vector<QJsonObject> _undoStack;
	std::vector<QJsonObject> _redoStack;

	SelectedLayerRef _selectedLayer;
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
	QPointer<Ui::RoundButton> _clearOverrideBtn;
	QPointer<Ui::RoundButton> _applyOverrideBtn;

	QPushButton *_tabAllBtn = nullptr;
	QPushButton *_tabOverridesBtn = nullptr;
	QPushButton *_tabTemplatesBtn = nullptr;
	QLineEdit *_searchEdit = nullptr;
	QComboBox *_packCombo = nullptr;
	QListWidget *_emojiList = nullptr;

	LottiePreviewCanvas *_canvas = nullptr;
	QPushButton *_playPauseBtn = nullptr;
	QSlider *_timelineSlider = nullptr;
	QLabel *_frameLabel = nullptr;
	QListWidget *_layerList = nullptr;

	QLabel *_selectedLayerBadge = nullptr;
	QCheckBox *_layerVisibleCheck = nullptr;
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
	QListWidget *_paletteList = nullptr;

	QLineEdit *_textInput = nullptr;
	QFontComboBox *_textFontCombo = nullptr;
	QDoubleSpinBox *_textSizeSpin = nullptr;
	QCheckBox *_textBoldCheck = nullptr;
	QCheckBox *_textItalicCheck = nullptr;
	QPushButton *_textFillBtn = nullptr;
	QPushButton *_textStrokeBtn = nullptr;
	QDoubleSpinBox *_textStrokeWidthSpin = nullptr;
	QComboBox *_textParentCombo = nullptr;
	QDoubleSpinBox *_textOffXSpin = nullptr;
	QDoubleSpinBox *_textOffYSpin = nullptr;
	QComboBox *_textAnimCombo = nullptr;
	QColor _textFillColor;
	QColor _textStrokeColor;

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
		return;
	}

	auto box = Box<EmojiCreatorBox>(controller, initialEmoji);
	activeBox = box.data();
	controller->show(std::move(box));
}

} // namespace Xenongram
