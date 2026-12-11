/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_quote_box.h"

#include "api/api_chat_participants.h"
#include "api/api_sending.h"
#include "apiwrap.h"
#include "base/flat_set.h"
#include "base/random.h"
#include "base/unixtime.h"
#include "core/file_utilities.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_document.h"
#include "data/data_history_messages.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include "storage/localimageloader.h"
#include "storage/storage_sparse_ids_list.h"
#include "ui/abstract_button.h"
#include "ui/empty_userpic.h"
#include "ui/layers/box_content.h"
#include "ui/painter.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "xenongram/xenongram_deleted_store.h"
#include "xenongram/xenongram_fake_batch_panel.h"
#include "xenongram/xenongram_fake_store.h"
#include "xenongram/xenongram_paint_box.h"
#include "xenongram/xenongram_quote_renderer.h"
#include "xenongram/xenongram_ram_optimizer.h"
#include "xenongram/xenongram_styles.h"
#include "xenongram/xenongram_theme.h"
#include "xenongram/xenongram_types.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <crl/crl_async.h>
#include <crl/crl_on_main.h>

#include <QtCore/QBuffer>
#include <QtCore/QDate>
#include <QtCore/QDateTime>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTime>
#include <QtCore/QTimer>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QRegularExpressionValidator>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include "xenongram/xenongram_color_picker.h"
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QRadioButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSlider>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStyle>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <vector>

namespace Xenongram {
namespace {

constexpr auto kPreviewFpsFallback = 20;
constexpr auto kPreviewDebounceMs = 120;
constexpr auto kThumbMaxSide = 320;
constexpr auto kAvatarRenderSize = 128;
constexpr auto kPaintBgWidth = 680;
constexpr auto kPaintBgHeight = 320;
constexpr auto kPaintAvatarSize = 256;
constexpr auto kMinMultiColors = 2;
constexpr auto kMaxMultiColors = 6;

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
const auto kXenonCheckBorder = QColor(0x52, 0x52, 0x62);

[[nodiscard]] QImage RenderPeerAvatar(not_null<PeerData*> peer, int size = kAvatarRenderSize) {
	if (size <= 0) {
		return QImage();
	}
	peer->loadUserpic();
	auto view = peer->createUserpicView();
	QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
	image.setDevicePixelRatio(1.0);
	image.fill(Qt::transparent);
	QPainter p(&image);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	peer->paintUserpic(p, view, 0, 0, size, true);
	p.end();
	return image;
}

[[nodiscard]] QImage MakeCircularAvatar(const QImage &source, int size = kAvatarRenderSize) {
	if (source.isNull() || size <= 0) {
		return QImage();
	}
	const auto minSide = std::min(source.width(), source.height());
	const auto cropRect = QRect(
		(source.width() - minSide) / 2,
		(source.height() - minSide) / 2,
		minSide,
		minSide);
	const auto square = source.copy(cropRect).scaled(
		size,
		size,
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation);
	QImage out(size, size, QImage::Format_ARGB32_Premultiplied);
	out.setDevicePixelRatio(1.0);
	out.fill(Qt::transparent);
	QPainter p(&out);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	QPainterPath clip;
	clip.addEllipse(0, 0, size, size);
	p.setClipPath(clip);
	p.drawImage(0, 0, square);
	p.end();
	return out;
}

[[nodiscard]] QString InitialsFromName(const QString &name) {
	const auto parts = name.trimmed().split(
		QRegularExpression(QStringLiteral("\\s+")),
		Qt::SkipEmptyParts);
	if (parts.isEmpty()) {
		return QStringLiteral("?");
	}
	auto result = QString();
	result += parts.front().at(0).toUpper();
	if (parts.size() > 1) {
		result += parts.back().at(0).toUpper();
	}
	return result;
}

[[nodiscard]] QColor ColorFromPeer(PeerData *peer, const HiddenSenderInfo *hidden) {
	if (peer) {
		return Ui::EmptyUserpic::UserpicColor(peer->colorIndex()).color1->c;
	}
	if (hidden) {
		return Ui::EmptyUserpic::UserpicColor(hidden->colorIndex).color1->c;
	}
	return kXenonCrimson;
}

[[nodiscard]] QString ExtractItemText(not_null<HistoryItem*> item) {
	auto text = item->originalText().text.trimmed();
	if (!text.isEmpty()) {
		return text;
	}
	return item->inReplyText().text.trimmed();
}

void ExtractReplyInfo(
		not_null<HistoryItem*> item,
		QString &outAuthor,
		QString &outText) {
	outAuthor.clear();
	outText.clear();
	const auto reply = item->Get<HistoryMessageReply>();
	if (!reply) {
		return;
	}
	const auto &fields = reply->fields();
	HistoryItem *resolved = reply->resolvedMessage.get();
	if (!resolved && fields.messageId) {
		const auto targetPeer = fields.externalPeerId
			? fields.externalPeerId
			: item->history()->peer->id;
		resolved = item->history()->owner().message(targetPeer, fields.messageId);
	}
	if (resolved) {
		if (const auto from = resolved->displayFrom()) {
			outAuthor = from->name();
		} else if (const auto hidden = resolved->displayHiddenSenderInfo()) {
			outAuthor = hidden->name;
		} else {
			outAuthor = resolved->author()->name();
		}
	} else if (!fields.externalSenderName.isEmpty()) {
		outAuthor = fields.externalSenderName;
	} else if (fields.externalSenderId) {
		if (const auto peer = item->history()->owner().peerLoaded(fields.externalSenderId)) {
			outAuthor = peer->name();
		}
	} else if (fields.externalPeerId) {
		if (const auto peer = item->history()->owner().peerLoaded(fields.externalPeerId)) {
			outAuthor = peer->name();
		}
	}

	if (!fields.quote.text.trimmed().isEmpty()) {
		outText = fields.quote.text.trimmed();
	} else if (resolved) {
		outText = ExtractItemText(resolved);
	}
	if (outAuthor.isEmpty() && !outText.isEmpty()) {
		outAuthor = QStringLiteral("Ответ");
	} else if (!outAuthor.isEmpty() && outText.isEmpty()) {
		outText = QStringLiteral("Сообщение");
	}
}

[[nodiscard]] QString HexString(const QColor &color) {
	return color.name(QColor::HexRgb).toUpper();
}

[[nodiscard]] std::optional<QColor> ParseHexColor(const QString &input) {
	auto trimmed = input.trimmed();
	if (trimmed.isEmpty()) {
		return std::nullopt;
	}
	if (!trimmed.startsWith(QLatin1Char('#'))) {
		trimmed.prepend(QLatin1Char('#'));
	}
	if (trimmed.size() != 7) {
		return std::nullopt;
	}
	const QColor c(trimmed);
	if (!c.isValid()) {
		return std::nullopt;
	}
	return c;
}

[[nodiscard]] QString CompactSnippet(const QString &text, int maxLen = 34) {
	auto clean = text.simplified();
	if (clean.isEmpty()) {
		return QStringLiteral("Медиа");
	}
	if (clean.size() > maxLen) {
		clean = clean.left(maxLen - 1) + QStringLiteral("…");
	}
	return clean;
}

[[nodiscard]] QByteArray EncodeImageWebp(const QImage &image, int quality = 87) {
	if (image.isNull()) {
		return QByteArray();
	}
	QByteArray bytes;
	QBuffer buffer(&bytes);
	if (!buffer.open(QIODevice::WriteOnly)) {
		return QByteArray();
	}
	if (!image.save(&buffer, "WEBP", quality)) {
		bytes.clear();
		QBuffer pngBuffer(&bytes);
		if (pngBuffer.open(QIODevice::WriteOnly)) {
			image.save(&pngBuffer, "PNG");
		}
	}
	return bytes;
}

[[nodiscard]] std::shared_ptr<FilePrepareResult> PrepareQuoteFile(
		MTP::DcId dcId,
		DocumentId id,
		const RenderedQuote &rendered,
		FileLoadTo to) {
	const auto video = rendered.animated;
	const auto size = rendered.size.isEmpty()
		? QSize(512, 256)
		: rendered.size;
	const auto filename = video
		? QStringLiteral("quote.webm")
		: QStringLiteral("quote.webp");
	const auto mime = video
		? QStringLiteral("video/webm")
		: QStringLiteral("image/webp");

	QVector<MTPDocumentAttribute> attributes;
	attributes.push_back(MTP_documentAttributeFilename(MTP_string(filename)));
	attributes.push_back(MTP_documentAttributeSticker(
		MTP_flags(0),
		MTP_string(QStringLiteral("💬")),
		MTP_inputStickerSetEmpty(),
		MTPMaskCoords()));
	if (video) {
		const auto durationSec = std::max(rendered.durationMs, 100) / 1000.0;
		attributes.push_back(MTP_documentAttributeVideo(
			MTP_flags(MTPDdocumentAttributeVideo::Flag::f_nosound),
			MTP_double(durationSec),
			MTP_int(size.width()),
			MTP_int(size.height()),
			MTPint(),
			MTPdouble(),
			MTPstring()));
	} else {
		attributes.push_back(MTP_documentAttributeImageSize(
			MTP_int(size.width()),
			MTP_int(size.height())));
	}

	QImage goodThumb;
	QByteArray goodThumbBytes;
	QImage thumbImage;
	QByteArray thumbBytes;
	QVector<MTPPhotoSize> mtpThumbs;
	if (!rendered.previewFrames.empty() && !rendered.previewFrames.front().isNull()) {
		goodThumb = rendered.previewFrames.front();
		goodThumbBytes = EncodeImageWebp(goodThumb, 88);
		if (goodThumb.width() > kThumbMaxSide || goodThumb.height() > kThumbMaxSide) {
			thumbImage = goodThumb.scaled(
				kThumbMaxSide,
				kThumbMaxSide,
				Qt::KeepAspectRatio,
				Qt::SmoothTransformation);
		} else {
			thumbImage = goodThumb;
		}
		thumbBytes = EncodeImageWebp(thumbImage, 85);
		if (!thumbImage.isNull() && !thumbBytes.isEmpty()) {
			mtpThumbs.push_back(MTP_photoSize(
				MTP_string(),
				MTP_int(thumbImage.width()),
				MTP_int(thumbImage.height()),
				MTP_int(0)));
		}
	}

	auto result = MakePreparedFile({
		.id = id,
		.type = SendMediaType::File,
		.to = std::move(to),
	});
	result->filename = filename;
	result->filemime = mime;
	result->content = rendered.bytes;
	result->filesize = rendered.bytes.size();
	result->setFileData(rendered.bytes);
	result->thumb = std::move(thumbImage);
	if (video && !thumbBytes.isEmpty()) {
		result->thumbId = base::RandomValue<uint64>();
		result->thumbname = QStringLiteral("thumb.webp");
		result->setThumbData(thumbBytes);
	}
	result->goodThumbnail = std::move(goodThumb);
	result->goodThumbnailBytes = std::move(goodThumbBytes);
	result->document = MTP_document(
		MTP_flags(0),
		MTP_long(id),
		MTP_long(0),
		MTP_bytes(),
		MTP_int(base::unixtime::now()),
		MTP_string(mime),
		MTP_long(rendered.bytes.size()),
		MTP_vector<MTPPhotoSize>(std::move(mtpThumbs)),
		MTPVector<MTPVideoSize>(),
		MTP_int(dcId),
		MTP_vector<MTPDocumentAttribute>(std::move(attributes)));
	return result;
}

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

class PreviewCanvas final : public QWidget {
public:
	explicit PreviewCanvas(QWidget *parent = nullptr)
	: QWidget(parent) {
		setMinimumHeight(240);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	}

	void setFrame(const QImage &frame) {
		_frame = frame;
		update();
	}

	void setPlaceholder(const QString &text) {
		_placeholder = text;
		if (_frame.isNull()) {
			update();
		}
	}

	void setDeletedPreview(bool deleted, qreal opacity, const QString &timeText = QStringLiteral("12:00")) {
		_deletedPreview = deleted;
		_deletedOpacity = std::clamp(opacity, 0.10, 1.0);
		_previewTimeText = timeText.isEmpty() ? QStringLiteral("12:00") : timeText;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const QRectF outerRect = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
		QPainterPath clip;
		clip.addRoundedRect(outerRect, 10.0, 10.0);

		p.save();
		p.setClipPath(clip);

		constexpr auto kCell = 12;
		const QColor cellA(0x13, 0x13, 0x18);
		const QColor cellB(0x1A, 0x1A, 0x22);
		for (int y = 0; y < height(); y += kCell) {
			const int row = y / kCell;
			for (int x = 0; x < width(); x += kCell) {
				const int col = x / kCell;
				p.fillRect(
					QRect(x, y, kCell, kCell),
					((row + col) % 2 == 0) ? cellA : cellB);
			}
		}

		if (!_frame.isNull()) {
			const QRect avail = rect().adjusted(14, 14, -14, -14);
			if (avail.width() > 8 && avail.height() > 8) {
				const QSize targetSize = _frame.size().scaled(
					avail.size(),
					Qt::KeepAspectRatio);
				const QRect drawRect(
					avail.x() + (avail.width() - targetSize.width()) / 2,
					avail.y() + (avail.height() - targetSize.height()) / 2,
					targetSize.width(),
					targetSize.height());
				p.save();
				if (_deletedPreview) {
					p.setOpacity(_deletedOpacity);
				}
				p.drawImage(drawRect, _frame);
				if (_deletedPreview) {
					// Draw bottom-right trash icon + clock badge inside the faded bubble preview.
					QFont tf = font();
					tf.setPixelSize(11);
					const int timeW = QFontMetrics(tf).horizontalAdvance(_previewTimeText);
					const int pillW = std::max(58, timeW + 30);
					const int pillH = 22;
					const QRect pillRect(
						drawRect.right() - pillW - 8,
						drawRect.bottom() - pillH - 6,
						pillW,
						pillH);
					p.setPen(Qt::NoPen);
					p.setBrush(QColor(12, 12, 18, 175));
					p.drawRoundedRect(pillRect, 7.0, 7.0);
					Xenongram::PaintDeletedTrashIcon(
						p,
						QRectF(pillRect.left() + 5, pillRect.top() + 3.5, 14.5, 14.5),
						QColor(242, 108, 124));
					p.setFont(tf);
					p.setPen(QColor(232, 234, 242));
					p.drawText(
						pillRect.adjusted(22, 0, -5, 0),
						Qt::AlignRight | Qt::AlignVCenter,
						_previewTimeText);
				}
				p.restore();
			}
		} else if (!_placeholder.isEmpty()) {
			p.setPen(kXenonSubText);
			QFont f = font();
			f.setPixelSize(13);
			p.setFont(f);
			p.drawText(rect(), Qt::AlignCenter, _placeholder);
		}
		p.restore();

		p.setPen(QPen(kXenonBorder, 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(outerRect, 10.0, 10.0);
	}

private:
	QImage _frame;
	QString _placeholder = QStringLiteral("Генерация превью…");
	bool _deletedPreview = false;
	qreal _deletedOpacity = 0.25;
	QString _previewTimeText = QStringLiteral("12:00");
};

class AvatarCircleWidget final : public QWidget {
public:
	explicit AvatarCircleWidget(QWidget *parent = nullptr)
	: QWidget(parent) {
		setFixedSize(48, 48);
	}

	void setData(const QImage &avatar, const QString &name, const QColor &fallback) {
		_avatar = avatar;
		_name = name;
		_fallback = fallback.isValid() ? fallback : kXenonCrimson;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);

		const QRectF circle(1.5, 1.5, width() - 3.0, height() - 3.0);
		if (!_avatar.isNull()) {
			QPainterPath clip;
			clip.addEllipse(circle);
			p.save();
			p.setClipPath(clip);
			p.drawImage(circle, _avatar);
			p.restore();
		} else {
			p.setPen(Qt::NoPen);
			p.setBrush(_fallback);
			p.drawEllipse(circle);

			p.setPen(kXenonText);
			QFont f = font();
			f.setPixelSize(16);
			f.setBold(true);
			p.setFont(f);
			p.drawText(circle, Qt::AlignCenter, InitialsFromName(_name));
		}

		p.setPen(QPen(kXenonBorder, 1.5));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(circle);
	}

private:
	QImage _avatar;
	QString _name;
	QColor _fallback = kXenonCrimson;
};

class StyleSwatchWidget final : public QWidget {
public:
	explicit StyleSwatchWidget(const QuoteStyle &style, QWidget *parent = nullptr)
	: QWidget(parent)
	, _style(style) {
		setFixedSize(20, 20);
		setAttribute(Qt::WA_TransparentForMouseEvents);
		if (!style.customPngPath.isEmpty()) {
			const QImage bg = LoadStyleBackground(style);
			if (!bg.isNull()) {
				_customThumb = bg.scaled(20, 20, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
			}
		}
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		const QRectF r(1.0, 1.0, width() - 2.0, height() - 2.0);
		QPainterPath path;
		path.addRoundedRect(r, 5.0, 5.0);

		p.save();
		p.setClipPath(path);
		if (!_customThumb.isNull()) {
			p.drawImage(r, _customThumb);
		} else {
			QLinearGradient grad(r.topLeft(), r.bottomRight());
			grad.setColorAt(0.0, _style.bgColor);
			grad.setColorAt(1.0, _style.bgColorEnd.isValid() ? _style.bgColorEnd : _style.bgColor);
			p.fillRect(r, grad);
		}
		p.restore();

		p.setPen(Qt::NoPen);
		p.setBrush(_style.nameColor.isValid() ? _style.nameColor : kXenonText);
		p.drawEllipse(QPointF(width() * 0.5, height() * 0.5), 3.0, 3.0);

		p.setPen(QPen(_style.borderColor.isValid() ? _style.borderColor : kXenonBorder, 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(r, 5.0, 5.0);
	}

private:
	QuoteStyle _style;
	QImage _customThumb;
};

struct XenonBoxStyles {
	XenonBoxStyles()
	: bg(kXenonBg)
	, surfaceDark(kXenonSurface)
	, elevated(kXenonElevated)
	, hover(kXenonHover)
	, ripple(kXenonRipple)
	, textPrimary(kXenonText)
	, textSecondary(kXenonSubText)
	, accentFg(Theme::CurrentAccentPalette().contrastFg)
	, crimson(Theme::CurrentAccentPalette().primary)
	, crimsonHover(Theme::CurrentAccentPalette().hover)
	, crimsonRipple(Theme::CurrentAccentPalette().deep)
	, checkUntoggled(kXenonCheckBorder)
	, box(st::defaultBox)
	, cancelButton(st::defaultBoxButton)
	, sendButton(st::defaultBoxButton)
	, replyCheck(st::defaultCheck)
	, replyCheckbox(st::defaultBoxCheckbox) {
		cancelButton.textFg = textPrimary.color();
		cancelButton.textFgOver = textPrimary.color();
		cancelButton.textBg = elevated.color();
		cancelButton.textBgOver = hover.color();
		cancelButton.ripple.color = ripple.color();
		cancelButton.height = 36;
		cancelButton.textTop = 8;

		sendButton.textFg = accentFg.color();
		sendButton.textFgOver = accentFg.color();
		sendButton.textBg = crimson.color();
		sendButton.textBgOver = crimsonHover.color();
		sendButton.ripple.color = crimsonRipple.color();
		sendButton.height = 36;
		sendButton.textTop = 8;

		box.bg = bg.color();
		box.title.textFg = textPrimary.color();
		box.titleAdditionalFg = textSecondary.color();
		box.button = cancelButton;
		box.buttonHeight = 36;
		box.buttonPadding = QMargins(10, 10, 16, 12);

		replyCheck.bg = surfaceDark.color();
		replyCheck.untoggledFg = checkUntoggled.color();
		replyCheck.toggledFg = crimson.color();

		replyCheckbox.textFg = textSecondary.color();
		replyCheckbox.textFgActive = textPrimary.color();
		replyCheckbox.width = -16;
		replyCheckbox.margin = QMargins(4, 9, 8, 9);
		replyCheckbox.rippleBg = elevated.color();
		replyCheckbox.rippleBgActive = hover.color();
		replyCheckbox.ripple.color = ripple.color();
	}

	style::owned_color bg;
	style::owned_color surfaceDark;
	style::owned_color elevated;
	style::owned_color hover;
	style::owned_color ripple;
	style::owned_color textPrimary;
	style::owned_color textSecondary;
	style::owned_color accentFg;
	style::owned_color crimson;
	style::owned_color crimsonHover;
	style::owned_color crimsonRipple;
	style::owned_color checkUntoggled;

	style::Box box;
	style::RoundButton cancelButton;
	style::RoundButton sendButton;
	style::Check replyCheck;
	style::Checkbox replyCheckbox;
};

[[nodiscard]] QString StudioStyleSheet() {
	const auto pal = Theme::CurrentAccentPalette();
	const auto rgb = QStringLiteral("%1, %2, %3")
		.arg(pal.primary.red())
		.arg(pal.primary.green())
		.arg(pal.primary.blue());
	const auto hexBase = pal.primary.name(QColor::HexRgb);
	const auto hexHover = pal.hover.name(QColor::HexRgb);
	const auto hexBright = pal.bright.name(QColor::HexRgb);
	const auto hexFg = pal.contrastFg.name(QColor::HexRgb);
	auto qss = QStringLiteral(R"(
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
	font-size: 12px;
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
QLabel#XenonBadgeAnimated {
	background-color: rgba(200, 30, 58, 0.16);
	border: 1px solid rgba(200, 30, 58, 0.55);
	border-radius: 6px;
	color: #FF6B84;
	padding: 3px 8px;
	font-size: 11px;
	font-weight: 600;
}
QLabel#XenonOneOffBadge {
	background-color: rgba(200, 30, 58, 0.14);
	border: 1px solid rgba(200, 30, 58, 0.5);
	border-radius: 6px;
	color: #F4F4F6;
	padding: 4px 8px;
	font-size: 12px;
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
QPushButton#XenonBtn:checked {
	background-color: rgba(200, 30, 58, 0.18);
	border-color: #C81E3A;
	color: #FFFFFF;
	font-weight: 600;
}
QPushButton#XenonAccentBtn {
	background-color: rgba(200, 30, 58, 0.16);
	color: #F4F4F6;
	border: 1px solid rgba(200, 30, 58, 0.6);
	border-radius: 7px;
	padding: 7px 12px;
	font-size: 12px;
	font-weight: 600;
}
QPushButton#XenonAccentBtn:hover {
	background-color: rgba(200, 30, 58, 0.28);
	border-color: #E12748;
}
QPushButton#XenonAccentBtn:checked {
	background-color: #C81E3A;
	border-color: #E12748;
	color: __ACCENT_FG__;
}
QPushButton#XenonIconDangerBtn {
	background-color: transparent;
	color: #9494A3;
	border: none;
	border-radius: 4px;
	font-size: 13px;
	font-weight: 600;
	padding: 0px;
}
QPushButton#XenonIconDangerBtn:hover {
	background-color: rgba(200, 30, 58, 0.24);
	color: #FF6B84;
}
QFrame#XenonStyleCard {
	background-color: #18181F;
	border: 1px solid #262630;
	border-radius: 7px;
}
QFrame#XenonStyleCard[active="true"] {
	background-color: rgba(200, 30, 58, 0.16);
	border: 1px solid #C81E3A;
}
QPushButton#XenonStyleSelect {
	background-color: transparent;
	border: none;
	color: #E8E8EE;
	text-align: left;
	font-size: 12px;
	font-weight: 500;
	padding: 4px 2px;
}
QPushButton#XenonStyleSelect:hover {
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
QListWidget#XenonPeerList {
	background-color: #0E0E13;
	border: 1px solid #262630;
	border-radius: 7px;
	color: #F4F4F6;
	outline: none;
	padding: 2px;
}
QListWidget#XenonPeerList::item {
	border-radius: 5px;
	padding: 4px 6px;
}
QListWidget#XenonPeerList::item:hover {
	background-color: #18181F;
}
QListWidget#XenonPeerList::item:selected {
	background-color: rgba(200, 30, 58, 0.22);
	color: #FFFFFF;
}
QRadioButton#XenonRadio, QCheckBox#XenonCheck {
	color: #D4D4DF;
	spacing: 6px;
	font-size: 12px;
}
QRadioButton#XenonRadio::indicator, QCheckBox#XenonCheck::indicator {
	width: 14px;
	height: 14px;
	border: 1.5px solid #525262;
	background-color: #0E0E13;
}
QRadioButton#XenonRadio::indicator {
	border-radius: 8px;
}
QCheckBox#XenonCheck::indicator {
	border-radius: 4px;
}
QRadioButton#XenonRadio::indicator:checked, QCheckBox#XenonCheck::indicator:checked {
	border-color: #C81E3A;
	background-color: #C81E3A;
}
QSlider#XenonSlider::groove:horizontal {
	height: 5px;
	background: #262630;
	border-radius: 2px;
}
QSlider#XenonSlider::sub-page:horizontal {
	background: #C81E3A;
	border-radius: 2px;
}
QSlider#XenonSlider::handle:horizontal {
	background: #F4F4F6;
	border: 2px solid #C81E3A;
	width: 14px;
	height: 14px;
	margin: -5px 0;
	border-radius: 8px;
}
QPushButton#XenonTabBtn {
	background-color: #121217;
	color: #9494A3;
	border: 1px solid #262630;
	border-radius: 8px;
	padding: 8px 12px;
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
	color: __ACCENT_FG__;
}
QComboBox#XenonCombo, QSpinBox#XenonSpin {
	background-color: #0E0E13;
	color: #F4F4F6;
	border: 1px solid #262630;
	border-radius: 7px;
	padding: 4px 8px;
	font-size: 12px;
	min-height: 22px;
}
QComboBox#XenonCombo:focus, QSpinBox#XenonSpin:focus {
	border-color: #C81E3A;
}
QComboBox#XenonCombo::drop-down {
	border: none;
	width: 20px;
}
QComboBox#XenonCombo QAbstractItemView {
	background-color: #121217;
	color: #F4F4F6;
	border: 1px solid #3A3A4A;
	selection-background-color: rgba(200, 30, 58, 0.35);
	selection-color: #FFFFFF;
	outline: none;
}
QSpinBox#XenonSpin::up-button, QSpinBox#XenonSpin::down-button {
	background-color: #18181F;
	border-left: 1px solid #262630;
	width: 14px;
}
QSpinBox#XenonSpin::up-button:hover, QSpinBox#XenonSpin::down-button:hover {
	background-color: #24242F;
}
)");
	qss.replace(QStringLiteral("200, 30, 58"), rgb);
	qss.replace(QStringLiteral("#C81E3A"), hexBase);
	qss.replace(QStringLiteral("#E12748"), hexHover);
	qss.replace(QStringLiteral("#FF6B84"), hexBright);
	qss.replace(QStringLiteral("__ACCENT_FG__"), hexFg);
	return qss;
}

void UpdateColorButtonSwatch(not_null<QPushButton*> button, const QColor &color, bool withText = false) {
	const QColor use = color.isValid() ? color : kXenonCrimson;
	const auto luminance = 0.299 * use.redF() + 0.587 * use.greenF() + 0.114 * use.blueF();
	const QString textColor = (luminance > 0.62) ? QStringLiteral("#09090B") : QStringLiteral("#F4F4F6");
	if (withText) {
		button->setText(HexString(use));
	}
	button->setStyleSheet(QStringLiteral(
		"QPushButton { background-color: %1; color: %2; border: 1px solid #3A3A4A; "
		"border-radius: 6px; padding: 4px 8px; font-size: 11px; font-weight: 600; }"
		"QPushButton:hover { border-color: #F4F4F6; }"
	).arg(HexString(use), textColor));
}

class QuoteBox final : public Ui::BoxContent {
public:
	enum class StudioMode {
		QuoteSticker,
		LocalFake,
	};

	QuoteBox(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		std::vector<FullMsgId> itemIds);

	QuoteBox(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		StudioMode mode,
		not_null<PeerData*> peer,
		std::vector<FullMsgId> itemIds,
		FullMsgId editingFakeId = {});

	~QuoteBox() override;

	void setInnerFocus() override;

protected:
	void prepare() override;
	void paintEvent(QPaintEvent *e) override;

private:
	struct SourceEntry {
		FullMsgId itemId;
		PeerId peerId = 0;
		QString authorName;
		QString text;
		QColor fallbackColor = kXenonCrimson;
		QString replyAuthor;
		QString replyText;
		QImage renderedAvatar;
	};

	enum class AvatarMode {
		Original,
		Custom,
		None,
	};

	void loadInitialItems(const std::vector<FullMsgId> &itemIds);
	void initializeFakeSeed();
	[[nodiscard]] std::optional<SourceEntry> buildSourceEntry(not_null<HistoryItem*> item) const;
	[[nodiscard]] HistoryItem *findNextHistoryItem(FullMsgId afterId) const;
	void setupUi();
	void buildFakeTabHeader(not_null<QVBoxLayout*> outerLayout);
	void buildLeftColumn(not_null<QHBoxLayout*> rootLayout);
	void buildRightColumn(not_null<QHBoxLayout*> rootLayout);
	void buildLocalFakeSection(not_null<QVBoxLayout*> parentLayout);
	void buildStyleSection(not_null<QVBoxLayout*> parentLayout);
	void buildNickEffectSection(not_null<QVBoxLayout*> parentLayout);
	void buildAvatarSection(not_null<QVBoxLayout*> parentLayout);
	void buildFakeSection(not_null<QVBoxLayout*> parentLayout);
	void subscribeSessionUpdates();

	void setActiveFakePanel(int index);
	void updateSendButtonState();
	void reloadStyleButtons();
	void updateOneOffBadge();
	void updateNickEffectVisibility();
	void rebuildMultiColorChips();
	void updateAvatarPreview();
	void refreshChainUi();
	void refreshPeerList();
	void scheduleSearchUsernameResolve();
	void triggerPeerPrefixSearch(const QString &rawInput);
	void scheduleAuthorUsernameResolve();
	void triggerUsernameResolve(
		const QString &rawInput,
		bool bindToAuthor,
		bool replaceAuthorText = false);
	void bindResolvedAuthorPeer(not_null<PeerData*> peer, bool replaceAuthorText);
	void refreshAuthorHintText(const QString &customNote = QString(), bool isError = false);
	void applyPeerSelection(PeerId peerId);

	[[nodiscard]] QuoteSpec currentSpec() const;
	void schedulePreviewRebuild();
	void rebuildPreviewNow();
	void advanceAnimationFrame();

	void openBackgroundPaint();
	void openAvatarPaint();
	void chooseAvatarFile();
	void addNextMessage();
	void removeChainedMessage(int index);
	void sendQuote();
	void finishLocalFakeSubmit(not_null<Main::Session*> session, FakeMessageMeta meta);
	void submitLocalFakeSingle();
	void submitLocalFakeBatch();

	const not_null<Window::SessionController*> _controller;
	const base::weak_ptr<Main::Session> _sessionWeak;
	const StudioMode _studioMode = StudioMode::QuoteSticker;
	PeerData *_targetPeer = nullptr;
	FullMsgId _editingFakeId;
	XenonBoxStyles _styles;

	History *_history = nullptr;
	FullMsgId _primaryItemId;
	std::vector<SourceEntry> _sourceEntries;

	QString _styleId = QStringLiteral("xenon");
	QImage _oneOffBackground;
	NickEffect _nameEffect;
	AvatarMode _avatarMode = AvatarMode::Original;
	QImage _customAvatar;

	bool _fakeMode = false;
	bool _fakeInitialized = false;
	PeerId _fakePeerId = 0;
	QColor _fakeFallbackColor = kXenonCrimson;
	QImage _fakePeerAvatar;
	QString _seedAuthorName;
	QString _seedText;
	QString _seedReplyAuthor;
	QString _seedReplyText;
	bool _seedHasReply = false;
	bool _requestedLastParticipants = false;
	bool _requestedAdmins = false;
	base::flat_map<PeerId, QIcon> _peerAvatarCache;
	std::vector<PeerId> _resolvedSearchPeers;
	int _resolveRequestSeq = 0;
	int _peerSearchSeq = 0;
	bool _peerServerSearching = false;

	bool _localUseCustomBubble = true;
	bool _localOutgoing = false;
	bool _localMarkRead = true;
	bool _localEdited = false;
	bool _localDeleted = false;
	bool _localShowSenderNameInPm = false;
	bool _localCustomTime = false;
	int _localHour = 12;
	int _localMinute = 0;
	qint64 _editingOriginalDate = 0;
	qint64 _editingOriginalReplyMsgId = 0;

	RenderedQuote _previewQuote;
	int _frameIndex = 0;
	bool _sending = false;
	int _activeFakePanel = 0;

	QTimer _animTimer;
	QTimer _rebuildTimer;
	QTimer _peerResolveTimer;
	QTimer _authorResolveTimer;

	QPushButton *_tabPanel1Btn = nullptr;
	QPushButton *_tabPanel2Btn = nullptr;
	QStackedWidget *_modeStack = nullptr;
	FakeBatchPanel *_fakeBatchPanel = nullptr;

	PreviewCanvas *_previewCanvas = nullptr;
	QLabel *_sizeBadge = nullptr;
	QWidget *_chainCard = nullptr;
	QVBoxLayout *_chainListLayout = nullptr;
	QPushButton *_addNextBtn = nullptr;

	QGridLayout *_stylesGrid = nullptr;
	QWidget *_stylesGridWidget = nullptr;
	QWidget *_oneOffBadgeRow = nullptr;
	QLabel *_oneOffBadgeLabel = nullptr;

	QPushButton *_modeThemeBtn = nullptr;
	QPushButton *_modeSolidBtn = nullptr;
	QPushButton *_modeRgbBtn = nullptr;
	QPushButton *_modeMultiBtn = nullptr;
	QLabel *_themeModeHint = nullptr;
	QWidget *_solidPanel = nullptr;
	QPushButton *_solidSwatchBtn = nullptr;
	QLineEdit *_solidHexEdit = nullptr;

	QWidget *_rgbPanel = nullptr;
	QRadioButton *_rgbCycleRadio = nullptr;
	QRadioButton *_rgbCustomRadio = nullptr;
	QPushButton *_glowSwatchBtn = nullptr;
	QSlider *_glowSlider = nullptr;
	QLabel *_glowPercentLabel = nullptr;

	QWidget *_multiPanel = nullptr;
	QWidget *_multiChipsWidget = nullptr;
	QGridLayout *_multiChipsGrid = nullptr;
	QPushButton *_addMultiColorBtn = nullptr;
	QPushButton *_patWaveBtn = nullptr;
	QPushButton *_patGradientBtn = nullptr;
	QPushButton *_patPulseBtn = nullptr;

	AvatarCircleWidget *_avatarCircle = nullptr;

	QCheckBox *_localCustomBubbleCheck = nullptr;
	QLabel *_localBubbleHint = nullptr;
	QPushButton *_dirIncomingBtn = nullptr;
	QPushButton *_dirOutgoingBtn = nullptr;
	QCheckBox *_localReadCheck = nullptr;
	QCheckBox *_localEditedCheck = nullptr;
	QCheckBox *_localDeletedCheck = nullptr;
	QCheckBox *_localShowNameInPmCheck = nullptr;
	QCheckBox *_localCustomTimeCheck = nullptr;
	QSpinBox *_localHourSpin = nullptr;
	QSpinBox *_localMinuteSpin = nullptr;

	QPushButton *_fakeToggleBtn = nullptr;
	QWidget *_fakeBody = nullptr;
	QLineEdit *_peerSearchEdit = nullptr;
	QListWidget *_peerList = nullptr;
	QLineEdit *_fakeAuthorEdit = nullptr;
	QLabel *_fakeAuthorHint = nullptr;
	QPlainTextEdit *_fakeTextEdit = nullptr;
	QCheckBox *_fakeReplyCheck = nullptr;
	QWidget *_fakeReplyContainer = nullptr;
	QLineEdit *_fakeReplyAuthorEdit = nullptr;
	QLineEdit *_fakeReplyTextEdit = nullptr;

	rpl::variable<QString> _sendButtonText;
	QPointer<Ui::Checkbox> _replyOriginalCheck;
	QPointer<Ui::RoundButton> _sendButton;
	QPointer<Ui::RoundButton> _cancelButton;
};

QuoteBox::QuoteBox(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	std::vector<FullMsgId> itemIds)
: Ui::BoxContent()
, _controller(controller)
, _sessionWeak(&controller->session())
, _studioMode(StudioMode::QuoteSticker)
, _animTimer(this)
, _rebuildTimer(this)
, _peerResolveTimer(this)
, _authorResolveTimer(this)
, _sendButtonText(QStringLiteral("Отправить квоту")) {
	Q_UNUSED(parent);
	loadInitialItems(itemIds);
}

QuoteBox::QuoteBox(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	StudioMode mode,
	not_null<PeerData*> peer,
	std::vector<FullMsgId> itemIds,
	FullMsgId editingFakeId)
: Ui::BoxContent()
, _controller(controller)
, _sessionWeak(&controller->session())
, _studioMode(mode)
, _targetPeer(peer)
, _editingFakeId(editingFakeId)
, _animTimer(this)
, _rebuildTimer(this)
, _peerResolveTimer(this)
, _authorResolveTimer(this)
, _sendButtonText(mode == StudioMode::LocalFake
	? (editingFakeId
		? QStringLiteral("Сохранить изменения")
		: QStringLiteral("Создать локальное смс"))
	: QStringLiteral("Отправить квоту")) {
	Q_UNUSED(parent);
	_history = controller->session().data().history(peer).get();
	if (!editingFakeId && !itemIds.empty()) {
		loadInitialItems(itemIds);
	}
	if (_studioMode == StudioMode::LocalFake || _sourceEntries.empty()) {
		initializeFakeSeed();
	}
}

QuoteBox::~QuoteBox() {
	_animTimer.stop();
	_rebuildTimer.stop();
	_peerResolveTimer.stop();
	_authorResolveTimer.stop();
	_previewQuote.previewFrames.clear();
	_oneOffBackground = QImage();
	_customAvatar = QImage();
	_fakePeerAvatar = QImage();
	_sourceEntries.clear();
	_peerAvatarCache.clear();
	ScheduleMemoryTrim(true);
}

void QuoteBox::setInnerFocus() {
	setFocus();
}

void QuoteBox::loadInitialItems(const std::vector<FullMsgId> &itemIds) {
	const auto session = _sessionWeak.get();
	if (!session) {
		return;
	}
	base::flat_set<FullMsgId> seen;
	for (const auto &id : itemIds) {
		if (!id || !seen.emplace(id).second) {
			continue;
		}
		if (const auto item = session->data().message(id)) {
			if (auto entry = buildSourceEntry(item)) {
				if (!_history) {
					_history = item->history();
				}
				if (!_primaryItemId) {
					_primaryItemId = item->fullId();
				}
				_sourceEntries.push_back(std::move(*entry));
			}
		}
	}
}

void QuoteBox::initializeFakeSeed() {
	_fakeMode = true;
	_fakeInitialized = true;

	const auto nowTime = QDateTime::currentDateTime().time();
	_localHour = nowTime.hour();
	_localMinute = nowTime.minute();

	const auto session = _sessionWeak.get();
	if (!session) {
		return;
	}

	if (_editingFakeId) {
		if (const auto item = session->data().message(_editingFakeId)) {
			if (const auto entry = FindFakeEntry(item)) {
				const auto &m = entry->meta;
				_localUseCustomBubble = m.useCustomBubble;
				if (!m.styleId.isEmpty()) {
					_styleId = m.styleId;
				}
				_oneOffBackground = m.oneOffBackground;
				_nameEffect = m.nameEffect;
				if (m.hideAvatar) {
					_avatarMode = AvatarMode::None;
				} else if (m.hasCustomAvatar && !m.customAvatar.isNull()) {
					_avatarMode = AvatarMode::Custom;
					_customAvatar = m.customAvatar;
				} else {
					_avatarMode = AvatarMode::Original;
				}
				_localOutgoing = m.outgoing;
				_localShowSenderNameInPm = m.showSenderNameInPm;
				_localMarkRead = m.markRead;
				_localEdited = m.edited;
				_localDeleted = m.deleted;
				_fakePeerId = PeerId(m.authorPeerId);
				_seedAuthorName = m.authorName;
				_fakeFallbackColor = m.fallbackColor.isValid()
					? m.fallbackColor
					: kXenonCrimson;
				_seedText = m.text;
				_seedReplyAuthor = m.replyAuthor;
				_seedReplyText = m.replyText;
				_seedHasReply = !m.replyAuthor.isEmpty() || !m.replyText.isEmpty();
				_editingOriginalDate = m.date;
				_editingOriginalReplyMsgId = m.replyToMsgId;
				if (m.date > 0) {
					const auto dt = QDateTime::fromSecsSinceEpoch(m.date);
					_localHour = dt.time().hour();
					_localMinute = dt.time().minute();
				}
				if (_fakePeerId) {
					if (const auto p = session->data().peerLoaded(_fakePeerId)) {
						_fakePeerAvatar = RenderPeerAvatar(p, kAvatarRenderSize);
					}
				}
				return;
			}
		}
	}

	if (!_sourceEntries.empty()) {
		const auto &first = _sourceEntries.front();
		_fakePeerId = first.peerId;
		_fakeFallbackColor = first.fallbackColor;
		_fakePeerAvatar = first.renderedAvatar;
		_seedAuthorName = first.authorName;
		if (_studioMode == StudioMode::QuoteSticker) {
			_seedText = first.text;
			_seedReplyAuthor = first.replyAuthor;
			_seedReplyText = first.replyText;
			_seedHasReply = !first.replyAuthor.isEmpty() || !first.replyText.isEmpty();
		} else {
			_localOutgoing = (_fakePeerId == session->userPeerId());
		}
		return;
	}

	PeerData *seedPeer = _targetPeer
		? _targetPeer
		: (_history ? _history->peer.get() : nullptr);
	if (seedPeer && (seedPeer->isChat() || seedPeer->isMegagroup())) {
		seedPeer = session->user();
	}
	if (seedPeer) {
		_fakePeerId = seedPeer->id;
		_fakeFallbackColor = ColorFromPeer(seedPeer, nullptr);
		_fakePeerAvatar = RenderPeerAvatar(seedPeer, kAvatarRenderSize);
		_seedAuthorName = seedPeer->name();
		_localOutgoing = (seedPeer->id == session->userPeerId());
	} else {
		_seedAuthorName = QStringLiteral("Пользователь");
	}
	if (_studioMode == StudioMode::QuoteSticker) {
		_seedText = QStringLiteral("Текст квоты");
	}
}

std::optional<QuoteBox::SourceEntry> QuoteBox::buildSourceEntry(
		not_null<HistoryItem*> item) const {
	if (item->isEmpty()) {
		return std::nullopt;
	}
	SourceEntry entry;
	entry.itemId = item->fullId();

	const auto displayFrom = item->displayFrom();
	const auto hidden = item->displayHiddenSenderInfo();
	if (displayFrom) {
		entry.peerId = displayFrom->id;
		entry.authorName = displayFrom->name();
		entry.renderedAvatar = RenderPeerAvatar(displayFrom, kAvatarRenderSize);
		entry.fallbackColor = ColorFromPeer(displayFrom, nullptr);
	} else if (hidden) {
		entry.authorName = hidden->name;
		entry.fallbackColor = ColorFromPeer(nullptr, hidden);
	} else {
		const auto author = item->author();
		entry.peerId = author->id;
		entry.authorName = author->name();
		entry.renderedAvatar = RenderPeerAvatar(author, kAvatarRenderSize);
		entry.fallbackColor = ColorFromPeer(author, nullptr);
	}

	if (entry.authorName.trimmed().isEmpty()) {
		entry.authorName = QStringLiteral("Telegram");
	}
	entry.text = ExtractItemText(item);
	if (entry.text.isEmpty() && item->isService()) {
		entry.text = item->notificationText().text.trimmed();
	}
	ExtractReplyInfo(item, entry.replyAuthor, entry.replyText);
	return entry;
}

HistoryItem *QuoteBox::findNextHistoryItem(FullMsgId afterId) const {
	const auto session = _sessionWeak.get();
	if (!session || !_history || !afterId) {
		return nullptr;
	}
	const auto anchor = session->data().message(afterId);
	if (!anchor) {
		return nullptr;
	}
	const auto primaryTopic = _history->isForum()
		? anchor->topicRootId()
		: MsgId(0);
	auto alreadyAdded = [&](FullMsgId id) {
		return std::any_of(
			_sourceEntries.begin(),
			_sourceEntries.end(),
			[&](const SourceEntry &e) { return e.itemId == id; });
	};
	auto isEligible = [&](HistoryItem *candidate) -> bool {
		if (!candidate
			|| candidate->isEmpty()
			|| candidate->isService()
			|| alreadyAdded(candidate->fullId())) {
			return false;
		}
		if (_history->isForum() && candidate->topicRootId() != primaryTopic) {
			return false;
		}
		return !ExtractItemText(candidate).isEmpty();
	};

	if (const auto view = anchor->mainView()) {
		for (auto next = view->nextInBlocks(); next; next = next->nextInBlocks()) {
			const auto item = next->data();
			if (isEligible(item)) {
				return item;
			}
		}
	}

	if (const auto msgs = _history->maybeMessages()) {
		const auto snap = msgs->snapshot(
			Storage::SparseIdsListQuery(afterId.msg, 0, 32));
		for (const auto msgId : snap.messageIds) {
			if (msgId <= afterId.msg) {
				continue;
			}
			if (const auto candidate = session->data().message(_history->peer->id, msgId)) {
				if (isEligible(candidate)) {
					return candidate;
				}
			}
		}
	}

	bool passedAnchor = false;
	for (const auto &block : _history->blocks) {
		for (const auto &elem : block->messages) {
			const auto candidate = elem->data();
			if (!passedAnchor) {
				if (candidate->fullId() == afterId) {
					passedAnchor = true;
				}
				continue;
			}
			if (isEligible(candidate)) {
				return candidate;
			}
		}
	}
	return nullptr;
}

void QuoteBox::prepare() {
	setStyle(_styles.box);
	setNoContentMargin(true);
	if (_studioMode == StudioMode::LocalFake) {
		setTitle(_editingFakeId
			? QStringLiteral("Xenongram · Редактировать фейк смс")
			: QStringLiteral("Xenongram · Локальные фейк сообщения"));
	} else {
		setTitle(QStringLiteral("Xenongram · Quote Studio"));
	}

	auto closeBtn = object_ptr<XenonCloseButton>(this);
	closeBtn->setClickedCallback([=] {
		closeBox();
	});
	addTopButton(std::move(closeBtn));

	const auto styles = LoadStyles();
	if (!styles.empty() && !_editingFakeId) {
		const auto hasXenon = std::any_of(
			styles.begin(),
			styles.end(),
			[](const QuoteStyle &s) { return s.id == QStringLiteral("xenon"); });
		_styleId = hasXenon ? QStringLiteral("xenon") : styles.front().id;
	}

	setupUi();
	subscribeSessionUpdates();

	_animTimer.setInterval(1000 / kPreviewFpsFallback);
	QObject::connect(&_animTimer, &QTimer::timeout, this, [=] {
		advanceAnimationFrame();
	});

	_rebuildTimer.setSingleShot(true);
	_rebuildTimer.setInterval(kPreviewDebounceMs);
	QObject::connect(&_rebuildTimer, &QTimer::timeout, this, [=] {
		rebuildPreviewNow();
	});

	_peerResolveTimer.setSingleShot(true);
	_peerResolveTimer.setInterval(260);
	QObject::connect(&_peerResolveTimer, &QTimer::timeout, this, [=] {
		if (_peerSearchEdit) {
			triggerPeerPrefixSearch(_peerSearchEdit->text());
		}
	});

	_authorResolveTimer.setSingleShot(true);
	_authorResolveTimer.setInterval(320);
	QObject::connect(&_authorResolveTimer, &QTimer::timeout, this, [=] {
		if (_fakeAuthorEdit) {
			triggerUsernameResolve(_fakeAuthorEdit->text(), true);
		}
	});

	if (!_editingFakeId) {
		auto replyCheck = object_ptr<Ui::Checkbox>(
			this,
			QStringLiteral("Ответить на исходное сообщение"),
			false,
			_styles.replyCheckbox,
			_styles.replyCheck);
		_replyOriginalCheck = replyCheck.data();
		addLeftButton(std::move(replyCheck));
		if (_replyOriginalCheck && !_primaryItemId) {
			_replyOriginalCheck->setDisabled(true);
		}
	}

	_sendButton = addButton(
		_sendButtonText.value(),
		[=] { sendQuote(); },
		_styles.sendButton);
	_cancelButton = addButton(
		rpl::single(QStringLiteral("Отмена")),
		[=] { closeBox(); },
		_styles.cancelButton);

	const auto winSize = _controller->widget()->size();
	const auto boxWidth = std::clamp(winSize.width() - 48, 640, 860);
	const auto boxHeight = std::clamp(winSize.height() - 150, 440, 560);
	setDimensions(boxWidth, boxHeight, true);

	if (_fakeMode) {
		refreshPeerList();
	}
	updateSendButtonState();
	updateOneOffBadge();
	updateNickEffectVisibility();
	rebuildMultiColorChips();
	updateAvatarPreview();
	refreshChainUi();
	rebuildPreviewNow();
}

void QuoteBox::paintEvent(QPaintEvent *e) {
	Ui::BoxContent::paintEvent(e);
	QPainter p(this);
	p.setPen(QPen(kXenonBorder, 1.0));
	p.drawLine(0, 0, width(), 0);
	p.drawLine(0, height() - 1, width(), height() - 1);
}

void QuoteBox::setupUi() {
	setObjectName(QStringLiteral("XenonStudioRoot"));
	setStyleSheet(StudioStyleSheet());

	auto *outerLayout = new QVBoxLayout(this);
	outerLayout->setContentsMargins(14, 10, 14, 12);
	outerLayout->setSpacing(10);

	if (_studioMode == StudioMode::LocalFake) {
		buildFakeTabHeader(outerLayout);
	}

	_modeStack = new QStackedWidget(this);
	auto *page0 = new QWidget(_modeStack);
	auto *rootLayout = new QHBoxLayout(page0);
	rootLayout->setContentsMargins(0, 0, 0, 0);
	rootLayout->setSpacing(12);

	buildLeftColumn(rootLayout);
	buildRightColumn(rootLayout);
	_modeStack->addWidget(page0);

	if (_studioMode == StudioMode::LocalFake && _history) {
		_fakeBatchPanel = new FakeBatchPanel(_modeStack, _controller, _history->peer);
		_fakeBatchPanel->setCountChangedCallback([=] {
			updateSendButtonState();
		});
		_fakeBatchPanel->setStatusCallback([=](const QString &msg) {
			showToast(msg);
		});
		_modeStack->addWidget(_fakeBatchPanel);
	}

	outerLayout->addWidget(_modeStack, 1);
}

void QuoteBox::buildFakeTabHeader(not_null<QVBoxLayout*> outerLayout) {
	auto *tabBar = new QFrame(this);
	tabBar->setObjectName(QStringLiteral("XenonCard"));
	auto *tabLayout = new QHBoxLayout(tabBar);
	tabLayout->setContentsMargins(8, 6, 8, 6);
	tabLayout->setSpacing(8);

	_tabPanel1Btn = new QPushButton(
		QStringLiteral("Как квота (одно стильное смс)"),
		tabBar);
	_tabPanel1Btn->setObjectName(QStringLiteral("XenonTabBtn"));
	_tabPanel1Btn->setCheckable(true);
	_tabPanel1Btn->setChecked(true);
	_tabPanel1Btn->setCursor(Qt::PointingHandCursor);

	_tabPanel2Btn = new QPushButton(
		QStringLiteral("Несколько смс + шаблоны"),
		tabBar);
	_tabPanel2Btn->setObjectName(QStringLiteral("XenonTabBtn"));
	_tabPanel2Btn->setCheckable(true);
	_tabPanel2Btn->setChecked(false);
	_tabPanel2Btn->setCursor(Qt::PointingHandCursor);
	_tabPanel2Btn->setEnabled(!_editingFakeId);

	auto *group = new QButtonGroup(tabBar);
	group->setExclusive(true);
	group->addButton(_tabPanel1Btn, 0);
	group->addButton(_tabPanel2Btn, 1);

	QObject::connect(_tabPanel1Btn, &QPushButton::clicked, this, [=] {
		setActiveFakePanel(0);
	});
	QObject::connect(_tabPanel2Btn, &QPushButton::clicked, this, [=] {
		setActiveFakePanel(1);
	});

	tabLayout->addWidget(_tabPanel1Btn, 1);
	tabLayout->addWidget(_tabPanel2Btn, 1);
	outerLayout->addWidget(tabBar);
}

void QuoteBox::setActiveFakePanel(int index) {
	if (!_modeStack || _studioMode != StudioMode::LocalFake) {
		return;
	}
	const int clamped = (_fakeBatchPanel && !_editingFakeId)
		? std::clamp(index, 0, 1)
		: 0;
	_activeFakePanel = clamped;
	_modeStack->setCurrentIndex(clamped);
	if (_tabPanel1Btn) {
		_tabPanel1Btn->setChecked(clamped == 0);
	}
	if (_tabPanel2Btn) {
		_tabPanel2Btn->setChecked(clamped == 1);
	}
	if (clamped == 0 && _previewQuote.animated && _previewQuote.previewFrames.size() > 1) {
		_animTimer.start();
	} else if (clamped == 1) {
		_animTimer.stop();
	}
	updateSendButtonState();
}

void QuoteBox::updateSendButtonState() {
	if (_studioMode != StudioMode::LocalFake) {
		_sendButtonText = QStringLiteral("Отправить квоту");
		return;
	}
	if (_activeFakePanel == 1) {
		const int count = _fakeBatchPanel ? _fakeBatchPanel->sendableMessageCount() : 0;
		_sendButtonText = (count > 0)
			? QStringLiteral("Создать сообщения (%1)").arg(count)
			: QStringLiteral("Создать сообщения");
		return;
	}
	_sendButtonText = _editingFakeId
		? QStringLiteral("Сохранить изменения")
		: QStringLiteral("Создать локальное смс");
}

void QuoteBox::buildLeftColumn(not_null<QHBoxLayout*> rootLayout) {
	auto *leftFrame = new QFrame(this);
	leftFrame->setObjectName(QStringLiteral("XenonCard"));
	leftFrame->setMinimumWidth(290);
	leftFrame->setMaximumWidth(370);

	auto *leftLayout = new QVBoxLayout(leftFrame);
	leftLayout->setContentsMargins(12, 12, 12, 12);
	leftLayout->setSpacing(10);

	auto *topRow = new QHBoxLayout();
	topRow->setContentsMargins(0, 0, 0, 0);
	topRow->setSpacing(8);

	auto *title = new QLabel(QStringLiteral("ПРЕВЬЮ"), leftFrame);
	title->setObjectName(QStringLiteral("XenonSectionTitle"));
	topRow->addWidget(title);
	topRow->addStretch(1);

	_sizeBadge = new QLabel(QStringLiteral("512×— · WEBP"), leftFrame);
	_sizeBadge->setObjectName(QStringLiteral("XenonBadge"));
	topRow->addWidget(_sizeBadge);
	leftLayout->addLayout(topRow);

	_previewCanvas = new PreviewCanvas(leftFrame);
	leftLayout->addWidget(_previewCanvas, 1);

	_chainCard = new QFrame(leftFrame);
	_chainCard->setObjectName(QStringLiteral("XenonCard"));
	auto *chainLayout = new QVBoxLayout(_chainCard);
	chainLayout->setContentsMargins(10, 8, 10, 8);
	chainLayout->setSpacing(6);

	auto *chainHeader = new QLabel(QStringLiteral("ЦЕПОЧКА СООБЩЕНИЙ"), _chainCard);
	chainHeader->setObjectName(QStringLiteral("XenonSectionTitle"));
	chainLayout->addWidget(chainHeader);

	_chainListLayout = new QVBoxLayout();
	_chainListLayout->setContentsMargins(0, 0, 0, 0);
	_chainListLayout->setSpacing(4);
	chainLayout->addLayout(_chainListLayout);

	_addNextBtn = new QPushButton(QStringLiteral("+ Добавить следующее сообщение"), _chainCard);
	_addNextBtn->setObjectName(QStringLiteral("XenonBtn"));
	_addNextBtn->setCursor(Qt::PointingHandCursor);
	QObject::connect(_addNextBtn, &QPushButton::clicked, this, [=] {
		addNextMessage();
	});
	chainLayout->addWidget(_addNextBtn);

	leftLayout->addWidget(_chainCard);
	rootLayout->addWidget(leftFrame, 4);
}

void QuoteBox::buildRightColumn(not_null<QHBoxLayout*> rootLayout) {
	auto *scrollArea = new QScrollArea(this);
	scrollArea->setObjectName(QStringLiteral("XenonScrollArea"));
	scrollArea->setWidgetResizable(true);
	scrollArea->setFrameShape(QFrame::NoFrame);
	scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	auto *scrollContent = new QWidget(scrollArea);
	scrollContent->setObjectName(QStringLiteral("XenonScrollContent"));
	auto *rightLayout = new QVBoxLayout(scrollContent);
	rightLayout->setContentsMargins(0, 0, 6, 0);
	rightLayout->setSpacing(10);

	if (_studioMode == StudioMode::LocalFake) {
		buildFakeSection(rightLayout);
		buildLocalFakeSection(rightLayout);
		buildStyleSection(rightLayout);
		buildNickEffectSection(rightLayout);
		buildAvatarSection(rightLayout);
	} else {
		buildStyleSection(rightLayout);
		buildNickEffectSection(rightLayout);
		buildAvatarSection(rightLayout);
		buildFakeSection(rightLayout);
	}
	rightLayout->addStretch(1);

	scrollArea->setWidget(scrollContent);
	rootLayout->addWidget(scrollArea, 6);
}

void QuoteBox::buildLocalFakeSection(not_null<QVBoxLayout*> parentLayout) {
	auto *card = new QFrame(this);
	card->setObjectName(QStringLiteral("XenonCard"));
	auto *layout = new QVBoxLayout(card);
	layout->setContentsMargins(12, 10, 12, 12);
	layout->setSpacing(8);

	auto *header = new QLabel(QStringLiteral("ПАРАМЕТРЫ ЛОКАЛЬНОГО СМС"), card);
	header->setObjectName(QStringLiteral("XenonSectionTitle"));
	layout->addWidget(header);

	auto *dirRow = new QHBoxLayout();
	dirRow->setContentsMargins(0, 0, 0, 0);
	dirRow->setSpacing(6);

	_dirIncomingBtn = new QPushButton(QStringLiteral("Входящее (слева)"), card);
	_dirIncomingBtn->setObjectName(QStringLiteral("XenonBtn"));
	_dirIncomingBtn->setCheckable(true);
	_dirIncomingBtn->setChecked(!_localOutgoing);
	_dirIncomingBtn->setCursor(Qt::PointingHandCursor);

	_dirOutgoingBtn = new QPushButton(QStringLiteral("Исходящее (от меня)"), card);
	_dirOutgoingBtn->setObjectName(QStringLiteral("XenonBtn"));
	_dirOutgoingBtn->setCheckable(true);
	_dirOutgoingBtn->setChecked(_localOutgoing);
	_dirOutgoingBtn->setCursor(Qt::PointingHandCursor);

	auto *dirGroup = new QButtonGroup(card);
	dirGroup->setExclusive(true);
	dirGroup->addButton(_dirIncomingBtn, 0);
	dirGroup->addButton(_dirOutgoingBtn, 1);

	QObject::connect(_dirIncomingBtn, &QPushButton::clicked, this, [=] {
		_localOutgoing = false;
	});
	QObject::connect(_dirOutgoingBtn, &QPushButton::clicked, this, [=] {
		_localOutgoing = true;
		if (const auto session = _sessionWeak.get()) {
			const auto self = session->user();
			if (_fakePeerId != self->id) {
				applyPeerSelection(self->id);
			}
		}
	});

	dirRow->addWidget(_dirIncomingBtn, 1);
	dirRow->addWidget(_dirOutgoingBtn, 1);
	layout->addLayout(dirRow);

	_localCustomBubbleCheck = new QCheckBox(
		QStringLiteral("Стиль квоты на пузыре (фон / Paint / свечение ника)"),
		card);
	_localCustomBubbleCheck->setObjectName(QStringLiteral("XenonCheck"));
	_localCustomBubbleCheck->setChecked(_localUseCustomBubble);
	layout->addWidget(_localCustomBubbleCheck);

	_localBubbleHint = new QLabel(
		QStringLiteral("Выкл. — обычный пузырь Telegram без кастомного фона"),
		card);
	_localBubbleHint->setObjectName(QStringLiteral("XenonMuted"));
	_localBubbleHint->setVisible(!_localUseCustomBubble);
	layout->addWidget(_localBubbleHint);

	QObject::connect(_localCustomBubbleCheck, &QCheckBox::toggled, this, [=](bool checked) {
		_localUseCustomBubble = checked;
		if (_localBubbleHint) {
			_localBubbleHint->setVisible(!checked);
		}
		rebuildPreviewNow();
	});

	auto *flagsRow = new QHBoxLayout();
	flagsRow->setContentsMargins(0, 0, 0, 0);
	flagsRow->setSpacing(12);

	_localReadCheck = new QCheckBox(QStringLiteral("Прочитано ✓✓"), card);
	_localReadCheck->setObjectName(QStringLiteral("XenonCheck"));
	_localReadCheck->setChecked(_localMarkRead);
	QObject::connect(_localReadCheck, &QCheckBox::toggled, this, [=](bool checked) {
		_localMarkRead = checked;
	});
	flagsRow->addWidget(_localReadCheck);

	_localEditedCheck = new QCheckBox(QStringLiteral("Пометка «изм.»"), card);
	_localEditedCheck->setObjectName(QStringLiteral("XenonCheck"));
	_localEditedCheck->setChecked(_localEdited);
	QObject::connect(_localEditedCheck, &QCheckBox::toggled, this, [=](bool checked) {
		_localEdited = checked;
	});
	flagsRow->addWidget(_localEditedCheck);

	_localDeletedCheck = new QCheckBox(QStringLiteral("Удалённое (корзина + 75%)"), card);
	_localDeletedCheck->setObjectName(QStringLiteral("XenonCheck"));
	_localDeletedCheck->setChecked(_localDeleted);
	QObject::connect(_localDeletedCheck, &QCheckBox::toggled, this, [=](bool checked) {
		_localDeleted = checked;
		rebuildPreviewNow();
	});
	flagsRow->addWidget(_localDeletedCheck);

	_localShowNameInPmCheck = new QCheckBox(QStringLiteral("Имя в ЛС"), card);
	_localShowNameInPmCheck->setObjectName(QStringLiteral("XenonCheck"));
	_localShowNameInPmCheck->setChecked(_localShowSenderNameInPm);
	_localShowNameInPmCheck->setVisible(_history && _history->peer->isUser());
	QObject::connect(_localShowNameInPmCheck, &QCheckBox::toggled, this, [=](bool checked) {
		_localShowSenderNameInPm = checked;
	});
	flagsRow->addWidget(_localShowNameInPmCheck);
	flagsRow->addStretch(1);
	layout->addLayout(flagsRow);

	auto *timeRow = new QHBoxLayout();
	timeRow->setContentsMargins(0, 0, 0, 0);
	timeRow->setSpacing(6);

	_localCustomTimeCheck = new QCheckBox(QStringLiteral("Своё время:"), card);
	_localCustomTimeCheck->setObjectName(QStringLiteral("XenonCheck"));
	_localCustomTimeCheck->setChecked(bool(_editingFakeId));
	_localCustomTime = bool(_editingFakeId);
	timeRow->addWidget(_localCustomTimeCheck);

	_localHourSpin = new QSpinBox(card);
	_localHourSpin->setObjectName(QStringLiteral("XenonSpin"));
	_localHourSpin->setRange(0, 23);
	_localHourSpin->setWrapping(true);
	_localHourSpin->setValue(_localHour);
	_localHourSpin->setEnabled(_localCustomTime);
	timeRow->addWidget(_localHourSpin);

	auto *colon = new QLabel(QStringLiteral(":"), card);
	colon->setObjectName(QStringLiteral("XenonMuted"));
	timeRow->addWidget(colon);

	_localMinuteSpin = new QSpinBox(card);
	_localMinuteSpin->setObjectName(QStringLiteral("XenonSpin"));
	_localMinuteSpin->setRange(0, 59);
	_localMinuteSpin->setWrapping(true);
	_localMinuteSpin->setValue(_localMinute);
	_localMinuteSpin->setEnabled(_localCustomTime);
	timeRow->addWidget(_localMinuteSpin);
	timeRow->addStretch(1);

	QObject::connect(_localCustomTimeCheck, &QCheckBox::toggled, this, [=](bool checked) {
		_localCustomTime = checked;
		if (_localHourSpin) {
			_localHourSpin->setEnabled(checked);
		}
		if (_localMinuteSpin) {
			_localMinuteSpin->setEnabled(checked);
		}
		if (_studioMode == StudioMode::LocalFake) {
			rebuildPreviewNow();
		}
	});
	QObject::connect(
		_localHourSpin,
		QOverload<int>::of(&QSpinBox::valueChanged),
		this,
		[=](int val) {
			_localHour = val;
			if (_studioMode == StudioMode::LocalFake) {
				rebuildPreviewNow();
			}
		});
	QObject::connect(
		_localMinuteSpin,
		QOverload<int>::of(&QSpinBox::valueChanged),
		this,
		[=](int val) {
			_localMinute = val;
			if (_studioMode == StudioMode::LocalFake) {
				rebuildPreviewNow();
			}
		});
	layout->addLayout(timeRow);

	parentLayout->addWidget(card);
}

void QuoteBox::buildStyleSection(not_null<QVBoxLayout*> parentLayout) {
	auto *card = new QFrame(this);
	card->setObjectName(QStringLiteral("XenonCard"));
	auto *layout = new QVBoxLayout(card);
	layout->setContentsMargins(12, 10, 12, 12);
	layout->setSpacing(8);

	auto *header = new QLabel(QStringLiteral("СТИЛЬ КВОТЫ"), card);
	header->setObjectName(QStringLiteral("XenonSectionTitle"));
	layout->addWidget(header);

	_stylesGridWidget = new QWidget(card);
	_stylesGrid = new QGridLayout(_stylesGridWidget);
	_stylesGrid->setContentsMargins(0, 0, 0, 0);
	_stylesGrid->setHorizontalSpacing(6);
	_stylesGrid->setVerticalSpacing(6);
	layout->addWidget(_stylesGridWidget);

	auto *editBgBtn = new QPushButton(QStringLiteral("Редактировать фон (Paint)"), card);
	editBgBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	editBgBtn->setCursor(Qt::PointingHandCursor);
	QObject::connect(editBgBtn, &QPushButton::clicked, this, [=] {
		openBackgroundPaint();
	});
	layout->addWidget(editBgBtn);

	_oneOffBadgeRow = new QWidget(card);
	auto *badgeLayout = new QHBoxLayout(_oneOffBadgeRow);
	badgeLayout->setContentsMargins(0, 0, 0, 0);
	badgeLayout->setSpacing(6);

	_oneOffBadgeLabel = new QLabel(QStringLiteral("Разовый фон из Paint"), _oneOffBadgeRow);
	_oneOffBadgeLabel->setObjectName(QStringLiteral("XenonOneOffBadge"));
	badgeLayout->addWidget(_oneOffBadgeLabel, 1);

	auto *clearBtn = new QPushButton(QStringLiteral("×"), _oneOffBadgeRow);
	clearBtn->setObjectName(QStringLiteral("XenonIconDangerBtn"));
	clearBtn->setFixedSize(24, 24);
	clearBtn->setToolTip(QStringLiteral("Сбросить разовый фон"));
	clearBtn->setCursor(Qt::PointingHandCursor);
	QObject::connect(clearBtn, &QPushButton::clicked, this, [=] {
		_oneOffBackground = QImage();
		updateOneOffBadge();
		schedulePreviewRebuild();
	});
	badgeLayout->addWidget(clearBtn);
	layout->addWidget(_oneOffBadgeRow);

	reloadStyleButtons();
	parentLayout->addWidget(card);
}

void QuoteBox::buildNickEffectSection(not_null<QVBoxLayout*> parentLayout) {
	auto *card = new QFrame(this);
	card->setObjectName(QStringLiteral("XenonCard"));
	auto *layout = new QVBoxLayout(card);
	layout->setContentsMargins(12, 10, 12, 12);
	layout->setSpacing(8);

	auto *header = new QLabel(QStringLiteral("ЦВЕТ И АНИМАЦИЯ НИКА"), card);
	header->setObjectName(QStringLiteral("XenonSectionTitle"));
	layout->addWidget(header);

	auto *modesRow = new QHBoxLayout();
	modesRow->setContentsMargins(0, 0, 0, 0);
	modesRow->setSpacing(6);

	auto *modeGroup = new QButtonGroup(card);
	modeGroup->setExclusive(true);

	const auto makeModeBtn = [&](const QString &text, NickEffectMode mode) {
		auto *btn = new QPushButton(text, card);
		btn->setObjectName(QStringLiteral("XenonBtn"));
		btn->setCheckable(true);
		btn->setCursor(Qt::PointingHandCursor);
		btn->setChecked(_nameEffect.mode == mode);
		modeGroup->addButton(btn);
		modesRow->addWidget(btn, 1);
		QObject::connect(btn, &QPushButton::clicked, this, [=] {
			_nameEffect.mode = mode;
			updateNickEffectVisibility();
			schedulePreviewRebuild();
		});
		return btn;
	};

	_modeThemeBtn = makeModeBtn(QStringLiteral("По стилю"), NickEffectMode::Theme);
	_modeSolidBtn = makeModeBtn(QStringLiteral("Один цвет"), NickEffectMode::Solid);
	_modeRgbBtn = makeModeBtn(QStringLiteral("RGB Glowing"), NickEffectMode::RgbGlow);
	_modeMultiBtn = makeModeBtn(QStringLiteral("Мультицвет"), NickEffectMode::Multicolor);
	layout->addLayout(modesRow);

	_themeModeHint = new QLabel(
		QStringLiteral("Используется цвет имени выбранного стиля квоты."),
		card);
	_themeModeHint->setObjectName(QStringLiteral("XenonMuted"));
	_themeModeHint->setWordWrap(true);
	layout->addWidget(_themeModeHint);

	// Solid color subpanel.
	_solidPanel = new QWidget(card);
	auto *solidLayout = new QHBoxLayout(_solidPanel);
	solidLayout->setContentsMargins(0, 2, 0, 0);
	solidLayout->setSpacing(8);

	_solidSwatchBtn = new QPushButton(_solidPanel);
	_solidSwatchBtn->setFixedSize(88, 30);
	_solidSwatchBtn->setCursor(Qt::PointingHandCursor);
	UpdateColorButtonSwatch(_solidSwatchBtn, _nameEffect.solidColor, true);

	_solidHexEdit = new QLineEdit(HexString(_nameEffect.solidColor), _solidPanel);
	_solidHexEdit->setObjectName(QStringLiteral("XenonInput"));
	_solidHexEdit->setPlaceholderText(QStringLiteral("#RRGGBB"));
	_solidHexEdit->setMaxLength(7);
	_solidHexEdit->setValidator(new QRegularExpressionValidator(
		QRegularExpression(QStringLiteral("^#?[0-9A-Fa-f]{0,6}$")),
		_solidHexEdit));

	QObject::connect(_solidSwatchBtn, &QPushButton::clicked, this, [=, weak = QPointer<QuoteBox>(this)] {
		if (!weak) {
			return;
		}
		Xenongram::PickObsidianColorAsync(
			weak->_nameEffect.solidColor,
			QStringLiteral("Цвет ника"),
			false,
			[weak](QColor picked) {
				if (weak && picked.isValid()) {
					weak->_nameEffect.solidColor = picked;
					UpdateColorButtonSwatch(weak->_solidSwatchBtn, picked, true);
					QSignalBlocker blocker(weak->_solidHexEdit);
					weak->_solidHexEdit->setText(HexString(picked));
					weak->schedulePreviewRebuild();
				}
			});
	});
	QObject::connect(_solidHexEdit, &QLineEdit::textEdited, this, [=](const QString &text) {
		if (const auto parsed = ParseHexColor(text)) {
			_nameEffect.solidColor = *parsed;
			UpdateColorButtonSwatch(_solidSwatchBtn, *parsed, true);
			schedulePreviewRebuild();
		}
	});

	solidLayout->addWidget(_solidSwatchBtn);
	solidLayout->addWidget(_solidHexEdit, 1);
	layout->addWidget(_solidPanel);

	// RGB Glowing subpanel.
	_rgbPanel = new QWidget(card);
	auto *rgbLayout = new QVBoxLayout(_rgbPanel);
	rgbLayout->setContentsMargins(0, 2, 0, 0);
	rgbLayout->setSpacing(8);

	auto *rgbModeRow = new QHBoxLayout();
	rgbModeRow->setContentsMargins(0, 0, 0, 0);
	rgbModeRow->setSpacing(10);

	_rgbCycleRadio = new QRadioButton(QStringLiteral("RGB-перелив"), _rgbPanel);
	_rgbCycleRadio->setObjectName(QStringLiteral("XenonRadio"));
	_rgbCustomRadio = new QRadioButton(QStringLiteral("Свой цвет свечения"), _rgbPanel);
	_rgbCustomRadio->setObjectName(QStringLiteral("XenonRadio"));
	_rgbCycleRadio->setChecked(_nameEffect.rgbCycle);
	_rgbCustomRadio->setChecked(!_nameEffect.rgbCycle);

	_glowSwatchBtn = new QPushButton(_rgbPanel);
	_glowSwatchBtn->setFixedSize(84, 28);
	_glowSwatchBtn->setCursor(Qt::PointingHandCursor);
	UpdateColorButtonSwatch(_glowSwatchBtn, _nameEffect.glowColor, true);
	_glowSwatchBtn->setVisible(!_nameEffect.rgbCycle);

	QObject::connect(_rgbCycleRadio, &QRadioButton::toggled, this, [=](bool checked) {
		_nameEffect.rgbCycle = checked;
		_glowSwatchBtn->setVisible(!checked);
		schedulePreviewRebuild();
	});
	QObject::connect(_glowSwatchBtn, &QPushButton::clicked, this, [=, weak = QPointer<QuoteBox>(this)] {
		if (!weak) {
			return;
		}
		Xenongram::PickObsidianColorAsync(
			weak->_nameEffect.glowColor,
			QStringLiteral("Цвет свечения"),
			false,
			[weak](QColor picked) {
				if (weak && picked.isValid()) {
					weak->_nameEffect.glowColor = picked;
					UpdateColorButtonSwatch(weak->_glowSwatchBtn, picked, true);
					weak->schedulePreviewRebuild();
				}
			});
	});

	rgbModeRow->addWidget(_rgbCycleRadio);
	rgbModeRow->addWidget(_rgbCustomRadio);
	rgbModeRow->addWidget(_glowSwatchBtn);
	rgbModeRow->addStretch(1);
	rgbLayout->addLayout(rgbModeRow);

	auto *sliderRow = new QHBoxLayout();
	sliderRow->setContentsMargins(0, 0, 0, 0);
	sliderRow->setSpacing(8);
	auto *sliderLbl = new QLabel(QStringLiteral("Интенсивность"), _rgbPanel);
	sliderLbl->setObjectName(QStringLiteral("XenonMuted"));

	_glowSlider = new QSlider(Qt::Horizontal, _rgbPanel);
	_glowSlider->setObjectName(QStringLiteral("XenonSlider"));
	_glowSlider->setRange(20, 200);
	const int initialPct = std::clamp(
		int(std::lround(_nameEffect.glowIntensity * 100.0)),
		20,
		200);
	_glowSlider->setValue(initialPct);

	_glowPercentLabel = new QLabel(
		QStringLiteral("%1%").arg(initialPct),
		_rgbPanel);
	_glowPercentLabel->setObjectName(QStringLiteral("XenonMuted"));
	_glowPercentLabel->setFixedWidth(40);
	_glowPercentLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

	QObject::connect(_glowSlider, &QSlider::valueChanged, this, [=](int val) {
		_nameEffect.glowIntensity = val / 100.0;
		_glowPercentLabel->setText(QStringLiteral("%1%").arg(val));
		schedulePreviewRebuild();
	});

	sliderRow->addWidget(sliderLbl);
	sliderRow->addWidget(_glowSlider, 1);
	sliderRow->addWidget(_glowPercentLabel);
	rgbLayout->addLayout(sliderRow);
	layout->addWidget(_rgbPanel);

	// Multicolor subpanel (2..6 user-picked colors, NO rainbow/TG presets).
	_multiPanel = new QWidget(card);
	auto *multiLayout = new QVBoxLayout(_multiPanel);
	multiLayout->setContentsMargins(0, 2, 0, 0);
	multiLayout->setSpacing(8);

	_multiChipsWidget = new QWidget(_multiPanel);
	_multiChipsGrid = new QGridLayout(_multiChipsWidget);
	_multiChipsGrid->setContentsMargins(0, 0, 0, 0);
	_multiChipsGrid->setHorizontalSpacing(6);
	_multiChipsGrid->setVerticalSpacing(6);
	multiLayout->addWidget(_multiChipsWidget);

	auto *multiBottomRow = new QHBoxLayout();
	multiBottomRow->setContentsMargins(0, 0, 0, 0);
	multiBottomRow->setSpacing(6);

	_addMultiColorBtn = new QPushButton(QStringLiteral("+ Добавить цвет"), _multiPanel);
	_addMultiColorBtn->setObjectName(QStringLiteral("XenonBtn"));
	_addMultiColorBtn->setCursor(Qt::PointingHandCursor);
	QObject::connect(_addMultiColorBtn, &QPushButton::clicked, this, [=, weak = QPointer<QuoteBox>(this)] {
		if (!weak || int(weak->_nameEffect.multiColors.size()) >= kMaxMultiColors) {
			return;
		}
		Xenongram::PickObsidianColorAsync(
			kXenonCrimsonHover,
			QStringLiteral("Добавить цвет"),
			false,
			[weak](QColor picked) {
				if (weak && picked.isValid()
						&& int(weak->_nameEffect.multiColors.size()) < kMaxMultiColors) {
					weak->_nameEffect.multiColors.push_back(picked);
					weak->rebuildMultiColorChips();
					weak->schedulePreviewRebuild();
				}
			});
	});
	multiBottomRow->addWidget(_addMultiColorBtn);
	multiBottomRow->addStretch(1);

	auto *patternGroup = new QButtonGroup(_multiPanel);
	patternGroup->setExclusive(true);
	const auto makePatternBtn = [&](const QString &text, MultiPattern pat) {
		auto *btn = new QPushButton(text, _multiPanel);
		btn->setObjectName(QStringLiteral("XenonBtn"));
		btn->setCheckable(true);
		btn->setCursor(Qt::PointingHandCursor);
		btn->setChecked(_nameEffect.multiPattern == pat);
		patternGroup->addButton(btn);
		multiBottomRow->addWidget(btn);
		QObject::connect(btn, &QPushButton::clicked, this, [=] {
			_nameEffect.multiPattern = pat;
			schedulePreviewRebuild();
		});
		return btn;
	};
	_patWaveBtn = makePatternBtn(QStringLiteral("Волна"), MultiPattern::Wave);
	_patGradientBtn = makePatternBtn(QStringLiteral("Градиент"), MultiPattern::Gradient);
	_patPulseBtn = makePatternBtn(QStringLiteral("Пульсация"), MultiPattern::Pulse);

	multiLayout->addLayout(multiBottomRow);
	layout->addWidget(_multiPanel);

	parentLayout->addWidget(card);
}

void QuoteBox::buildAvatarSection(not_null<QVBoxLayout*> parentLayout) {
	auto *card = new QFrame(this);
	card->setObjectName(QStringLiteral("XenonCard"));
	auto *layout = new QVBoxLayout(card);
	layout->setContentsMargins(12, 10, 12, 12);
	layout->setSpacing(8);

	auto *header = new QLabel(QStringLiteral("АВАТАРКА АВТОРА"), card);
	header->setObjectName(QStringLiteral("XenonSectionTitle"));
	layout->addWidget(header);

	auto *row = new QHBoxLayout();
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(12);

	_avatarCircle = new AvatarCircleWidget(card);
	row->addWidget(_avatarCircle);

	auto *btnGrid = new QGridLayout();
	btnGrid->setContentsMargins(0, 0, 0, 0);
	btnGrid->setSpacing(6);

	const auto makeAvatarBtn = [&](const QString &label, int r, int c, auto slot) {
		auto *btn = new QPushButton(label, card);
		btn->setObjectName(QStringLiteral("XenonBtn"));
		btn->setCursor(Qt::PointingHandCursor);
		QObject::connect(btn, &QPushButton::clicked, this, std::move(slot));
		btnGrid->addWidget(btn, r, c);
	};

	makeAvatarBtn(QStringLiteral("Файл…"), 0, 0, [=] { chooseAvatarFile(); });
	makeAvatarBtn(QStringLiteral("Нарисовать 1:1"), 0, 1, [=] { openAvatarPaint(); });
	makeAvatarBtn(QStringLiteral("Оригинал"), 1, 0, [=] {
		_avatarMode = AvatarMode::Original;
		_customAvatar = QImage();
		updateAvatarPreview();
		schedulePreviewRebuild();
	});
	makeAvatarBtn(QStringLiteral("Без фото (инициалы)"), 1, 1, [=] {
		_avatarMode = AvatarMode::None;
		_customAvatar = QImage();
		updateAvatarPreview();
		schedulePreviewRebuild();
	});

	row->addLayout(btnGrid, 1);
	layout->addLayout(row);
	parentLayout->addWidget(card);
}

void QuoteBox::buildFakeSection(not_null<QVBoxLayout*> parentLayout) {
	auto *card = new QFrame(this);
	card->setObjectName(QStringLiteral("XenonCard"));
	auto *layout = new QVBoxLayout(card);
	layout->setContentsMargins(12, 10, 12, 12);
	layout->setSpacing(8);

	if (_studioMode == StudioMode::LocalFake || _sourceEntries.empty()) {
		auto *header = new QLabel(
			_studioMode == StudioMode::LocalFake
				? QStringLiteral("ОТПРАВИТЕЛЬ И ТЕКСТ СООБЩЕНИЯ")
				: QStringLiteral("СВОЯ КВОТА (ПУСТОЙ ЧАТ / КАСТОМ)"),
			card);
		header->setObjectName(QStringLiteral("XenonSectionTitle"));
		layout->addWidget(header);
		_fakeMode = true;
	} else {
		_fakeToggleBtn = new QPushButton(QStringLiteral("Сделать сообщение фейковым"), card);
		_fakeToggleBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
		_fakeToggleBtn->setCheckable(true);
		_fakeToggleBtn->setChecked(_fakeMode);
		_fakeToggleBtn->setCursor(Qt::PointingHandCursor);
		layout->addWidget(_fakeToggleBtn);
	}

	_fakeBody = new QWidget(card);
	_fakeBody->setVisible(_fakeMode);
	auto *fakeLayout = new QVBoxLayout(_fakeBody);
	fakeLayout->setContentsMargins(0, 4, 0, 0);
	fakeLayout->setSpacing(8);

	auto *peerLabel = new QLabel(QStringLiteral("Быстрый поиск автора (в чате и по @username)"), _fakeBody);
	peerLabel->setObjectName(QStringLiteral("XenonMuted"));
	fakeLayout->addWidget(peerLabel);

	_peerSearchEdit = new QLineEdit(_fakeBody);
	_peerSearchEdit->setObjectName(QStringLiteral("XenonInput"));
	_peerSearchEdit->setPlaceholderText(
		QStringLiteral("Введи юзернейм (напр. avaika) или имя…"));
	QObject::connect(_peerSearchEdit, &QLineEdit::textChanged, this, [=] {
		refreshPeerList();
		scheduleSearchUsernameResolve();
	});
	QObject::connect(_peerSearchEdit, &QLineEdit::returnPressed, this, [=] {
		_peerResolveTimer.stop();
		triggerPeerPrefixSearch(_peerSearchEdit->text());
	});
	fakeLayout->addWidget(_peerSearchEdit);

	_peerList = new QListWidget(_fakeBody);
	_peerList->setObjectName(QStringLiteral("XenonPeerList"));
	_peerList->setIconSize(QSize(24, 24));
	_peerList->setFixedHeight(88);
	QObject::connect(_peerList, &QListWidget::itemClicked, this, [=](QListWidgetItem *item) {
		if (!item) {
			return;
		}
		const auto rawId = item->data(Qt::UserRole).toULongLong();
		if (rawId != 0) {
			applyPeerSelection(PeerId(rawId));
		}
	});
	fakeLayout->addWidget(_peerList);

	auto *nameLabel = new QLabel(QStringLiteral("Имя или @username автора"), _fakeBody);
	nameLabel->setObjectName(QStringLiteral("XenonMuted"));
	fakeLayout->addWidget(nameLabel);

	auto *authorRow = new QHBoxLayout();
	authorRow->setContentsMargins(0, 0, 0, 0);
	authorRow->setSpacing(6);

	_fakeAuthorEdit = new QLineEdit(_fakeBody);
	_fakeAuthorEdit->setObjectName(QStringLiteral("XenonInput"));
	_fakeAuthorEdit->setPlaceholderText(
		QStringLiteral("Имя или @username (найдёт профиль)…"));
	if (_fakeInitialized && !_seedAuthorName.isEmpty()) {
		_fakeAuthorEdit->setText(_seedAuthorName);
	}
	QObject::connect(_fakeAuthorEdit, &QLineEdit::textChanged, this, [=](const QString &text) {
		const auto session = _sessionWeak.get();
		const auto trimmed = text.trimmed();
		const auto currentPeer = (session && _fakePeerId != 0)
			? session->data().peerLoaded(_fakePeerId)
			: nullptr;
		if (LooksLikeExplicitUsername(trimmed)) {
			const auto uname = ExtractLookupUsername(trimmed);
			if (const auto cached = session ? session->data().peerByUsername(uname) : nullptr) {
				bindResolvedAuthorPeer(cached, false);
				return;
			}
			_fakePeerId = 0;
			_fakePeerAvatar = QImage();
			refreshAuthorHintText(
				QStringLiteral("Поиск профиля @%1…").arg(uname),
				false);
			scheduleAuthorUsernameResolve();
		} else {
			_authorResolveTimer.stop();
			if (trimmed.isEmpty()) {
				_fakePeerId = 0;
				_fakePeerAvatar = QImage();
			} else if (currentPeer
				&& trimmed.compare(currentPeer->name().trimmed(), Qt::CaseInsensitive) != 0) {
				_fakePeerId = 0;
				_fakePeerAvatar = QImage();
			}
			refreshAuthorHintText();
		}
		updateAvatarPreview();
		schedulePreviewRebuild();
	});
	QObject::connect(_fakeAuthorEdit, &QLineEdit::returnPressed, this, [=] {
		_authorResolveTimer.stop();
		triggerUsernameResolve(_fakeAuthorEdit->text(), true, true);
	});
	authorRow->addWidget(_fakeAuthorEdit, 1);

	auto *findAuthorBtn = new QPushButton(QStringLiteral("Найти @"), _fakeBody);
	findAuthorBtn->setObjectName(QStringLiteral("XenonAccentBtn"));
	findAuthorBtn->setFixedHeight(32);
	QObject::connect(findAuthorBtn, &QPushButton::clicked, this, [=] {
		_authorResolveTimer.stop();
		if (_fakeAuthorEdit) {
			triggerUsernameResolve(_fakeAuthorEdit->text(), true, true);
		}
	});
	authorRow->addWidget(findAuthorBtn);
	fakeLayout->addLayout(authorRow);

	_fakeAuthorHint = new QLabel(_fakeBody);
	_fakeAuthorHint->setObjectName(QStringLiteral("XenonMuted"));
	_fakeAuthorHint->setWordWrap(true);
	fakeLayout->addWidget(_fakeAuthorHint);
	refreshAuthorHintText();

	auto *textLabel = new QLabel(QStringLiteral("Текст сообщения"), _fakeBody);
	textLabel->setObjectName(QStringLiteral("XenonMuted"));
	fakeLayout->addWidget(textLabel);

	_fakeTextEdit = new QPlainTextEdit(_fakeBody);
	_fakeTextEdit->setObjectName(QStringLiteral("XenonTextEdit"));
	_fakeTextEdit->setPlaceholderText(_studioMode == StudioMode::LocalFake
		? QStringLiteral("Текст локального сообщения…")
		: QStringLiteral("Текст фейк-цитаты…"));
	_fakeTextEdit->setFixedHeight(78);
	if (_fakeInitialized && !_seedText.isEmpty()) {
		_fakeTextEdit->setPlainText(_seedText);
	}
	QObject::connect(_fakeTextEdit, &QPlainTextEdit::textChanged, this, [=] {
		schedulePreviewRebuild();
	});
	fakeLayout->addWidget(_fakeTextEdit);

	_fakeReplyCheck = new QCheckBox(QStringLiteral("Ответ (реплей)"), _fakeBody);
	_fakeReplyCheck->setObjectName(QStringLiteral("XenonCheck"));
	if (_fakeInitialized) {
		_fakeReplyCheck->setChecked(_seedHasReply);
	}
	fakeLayout->addWidget(_fakeReplyCheck);

	_fakeReplyContainer = new QWidget(_fakeBody);
	_fakeReplyContainer->setVisible(_fakeInitialized && _seedHasReply);
	auto *replyLayout = new QHBoxLayout(_fakeReplyContainer);
	replyLayout->setContentsMargins(0, 0, 0, 0);
	replyLayout->setSpacing(6);

	_fakeReplyAuthorEdit = new QLineEdit(_fakeReplyContainer);
	_fakeReplyAuthorEdit->setObjectName(QStringLiteral("XenonInput"));
	_fakeReplyAuthorEdit->setPlaceholderText(QStringLiteral("Имя ответа…"));
	if (_fakeInitialized && !_seedReplyAuthor.isEmpty()) {
		_fakeReplyAuthorEdit->setText(_seedReplyAuthor);
	}
	_fakeReplyTextEdit = new QLineEdit(_fakeReplyContainer);
	_fakeReplyTextEdit->setObjectName(QStringLiteral("XenonInput"));
	_fakeReplyTextEdit->setPlaceholderText(QStringLiteral("Текст ответа…"));
	if (_fakeInitialized && !_seedReplyText.isEmpty()) {
		_fakeReplyTextEdit->setText(_seedReplyText);
	}

	QObject::connect(_fakeReplyAuthorEdit, &QLineEdit::textChanged, this, [=] {
		schedulePreviewRebuild();
	});
	QObject::connect(_fakeReplyTextEdit, &QLineEdit::textChanged, this, [=] {
		schedulePreviewRebuild();
	});
	QObject::connect(_fakeReplyCheck, &QCheckBox::toggled, this, [=](bool checked) {
		_fakeReplyContainer->setVisible(checked);
		schedulePreviewRebuild();
	});

	replyLayout->addWidget(_fakeReplyAuthorEdit, 2);
	replyLayout->addWidget(_fakeReplyTextEdit, 3);
	fakeLayout->addWidget(_fakeReplyContainer);

	if (_fakeToggleBtn) {
		QObject::connect(_fakeToggleBtn, &QPushButton::toggled, this, [=](bool checked) {
			_fakeMode = checked;
			_fakeBody->setVisible(checked);
			if (checked && !_fakeInitialized) {
				_fakeInitialized = true;
				if (!_sourceEntries.empty()) {
					const auto &first = _sourceEntries.front();
					_fakePeerId = first.peerId;
					_fakeFallbackColor = first.fallbackColor;
					_fakePeerAvatar = first.renderedAvatar;
					{
						QSignalBlocker b1(_fakeAuthorEdit);
						QSignalBlocker b2(_fakeTextEdit);
						QSignalBlocker b3(_fakeReplyAuthorEdit);
						QSignalBlocker b4(_fakeReplyTextEdit);
						QSignalBlocker b5(_fakeReplyCheck);
						_fakeAuthorEdit->setText(first.authorName);
						_fakeTextEdit->setPlainText(first.text);
						const bool hasReply = !first.replyAuthor.isEmpty() || !first.replyText.isEmpty();
						_fakeReplyCheck->setChecked(hasReply);
						_fakeReplyContainer->setVisible(hasReply);
						_fakeReplyAuthorEdit->setText(first.replyAuthor);
						_fakeReplyTextEdit->setText(first.replyText);
					}
				}
				refreshPeerList();
			}
			refreshChainUi();
			updateAvatarPreview();
			schedulePreviewRebuild();
		});
	}

	layout->addWidget(_fakeBody);
	parentLayout->addWidget(card);
}

void QuoteBox::subscribeSessionUpdates() {
	const auto session = _sessionWeak.get();
	if (!session) {
		return;
	}
	if (_history) {
		session->changes().peerUpdates(
			_history->peer,
			Data::PeerUpdate::Flag::Members | Data::PeerUpdate::Flag::Admins
		) | rpl::on_next([=] {
			if (_fakeMode) {
				refreshPeerList();
			}
			if (_fakeBatchPanel) {
				_fakeBatchPanel->refreshPeers();
			}
		}, lifetime());
	}

	session->changes().peerUpdates(
		Data::PeerUpdate::Flag::Photo
	) | rpl::on_next([=](const Data::PeerUpdate &update) {
		_peerAvatarCache.remove(update.peer->id);
		bool updatedQuote = false;
		for (auto &entry : _sourceEntries) {
			if (entry.peerId == update.peer->id) {
				entry.renderedAvatar = RenderPeerAvatar(update.peer, kAvatarRenderSize);
				updatedQuote = true;
			}
		}
		if (_fakePeerId == update.peer->id) {
			_fakePeerAvatar = RenderPeerAvatar(update.peer, kAvatarRenderSize);
			updatedQuote = true;
		}
		if (_fakeMode) {
			refreshPeerList();
		}
		if (_fakeBatchPanel) {
			_fakeBatchPanel->refreshPeers();
		}
		if (updatedQuote) {
			updateAvatarPreview();
			schedulePreviewRebuild();
		}
	}, lifetime());
}

void QuoteBox::reloadStyleButtons() {
	if (!_stylesGrid || !_stylesGridWidget) {
		return;
	}
	while (QLayoutItem *child = _stylesGrid->takeAt(0)) {
		if (QWidget *w = child->widget()) {
			w->deleteLater();
		}
		delete child;
	}

	const auto styles = LoadStyles();
	if (styles.empty()) {
		return;
	}
	const bool idValid = std::any_of(
		styles.begin(),
		styles.end(),
		[&](const QuoteStyle &s) { return s.id == _styleId; });
	if (!idValid) {
		_styleId = styles.front().id;
	}

	constexpr int kColumns = 3;
	for (int i = 0; i < int(styles.size()); ++i) {
		const auto &style = styles[i];
		const bool isActive = (style.id == _styleId);

		auto *card = new QFrame(_stylesGridWidget);
		card->setObjectName(QStringLiteral("XenonStyleCard"));
		card->setProperty("active", isActive);
		card->setMinimumHeight(34);

		auto *cardLayout = new QHBoxLayout(card);
		cardLayout->setContentsMargins(6, 3, style.isBuiltin ? 6 : 4, 3);
		cardLayout->setSpacing(6);

		auto *swatch = new StyleSwatchWidget(style, card);
		cardLayout->addWidget(swatch);

		auto *selectBtn = new QPushButton(style.name, card);
		selectBtn->setObjectName(QStringLiteral("XenonStyleSelect"));
		selectBtn->setCursor(Qt::PointingHandCursor);
		selectBtn->setToolTip(style.name);
		const QString styleId = style.id;
		QObject::connect(selectBtn, &QPushButton::clicked, this, [=] {
			_styleId = styleId;
			_oneOffBackground = QImage();
			if (_localCustomBubbleCheck && !_localCustomBubbleCheck->isChecked()) {
				_localCustomBubbleCheck->setChecked(true);
			}
			updateOneOffBadge();
			reloadStyleButtons();
			schedulePreviewRebuild();
		});
		cardLayout->addWidget(selectBtn, 1);

		if (!style.isBuiltin) {
			auto *delBtn = new QPushButton(QStringLiteral("×"), card);
			delBtn->setObjectName(QStringLiteral("XenonIconDangerBtn"));
			delBtn->setFixedSize(20, 20);
			delBtn->setToolTip(QStringLiteral("Удалить стиль"));
			delBtn->setCursor(Qt::PointingHandCursor);
			QObject::connect(delBtn, &QPushButton::clicked, this, [=] {
				if (DeleteCustomStyle(styleId)) {
					if (_styleId == styleId) {
						_styleId = QStringLiteral("xenon");
					}
					reloadStyleButtons();
					if (_fakeBatchPanel) {
						_fakeBatchPanel->refreshStyles();
					}
					schedulePreviewRebuild();
				}
			});
			cardLayout->addWidget(delBtn);
		}

		_stylesGrid->addWidget(card, i / kColumns, i % kColumns);
	}
}

void QuoteBox::updateOneOffBadge() {
	if (_oneOffBadgeRow) {
		_oneOffBadgeRow->setVisible(!_oneOffBackground.isNull());
	}
}

void QuoteBox::updateNickEffectVisibility() {
	const auto mode = _nameEffect.mode;
	if (_themeModeHint) {
		_themeModeHint->setVisible(mode == NickEffectMode::Theme);
	}
	if (_solidPanel) {
		_solidPanel->setVisible(mode == NickEffectMode::Solid);
	}
	if (_rgbPanel) {
		_rgbPanel->setVisible(mode == NickEffectMode::RgbGlow);
	}
	if (_multiPanel) {
		_multiPanel->setVisible(mode == NickEffectMode::Multicolor);
	}
}

void QuoteBox::rebuildMultiColorChips() {
	if (!_multiChipsGrid || !_multiChipsWidget) {
		return;
	}
	while (QLayoutItem *child = _multiChipsGrid->takeAt(0)) {
		if (QWidget *w = child->widget()) {
			w->deleteLater();
		}
		delete child;
	}

	constexpr int kChipCols = 3;
	const int count = int(_nameEffect.multiColors.size());
	for (int i = 0; i < count; ++i) {
		auto *chip = new QFrame(_multiChipsWidget);
		chip->setObjectName(QStringLiteral("XenonStyleCard"));
		auto *chipLayout = new QHBoxLayout(chip);
		chipLayout->setContentsMargins(4, 3, count > kMinMultiColors ? 3 : 4, 3);
		chipLayout->setSpacing(4);

		auto *swatchBtn = new QPushButton(chip);
		swatchBtn->setMinimumWidth(64);
		swatchBtn->setFixedHeight(24);
		swatchBtn->setCursor(Qt::PointingHandCursor);
		UpdateColorButtonSwatch(swatchBtn, _nameEffect.multiColors[i], true);
		QObject::connect(swatchBtn, &QPushButton::clicked, this, [
				=,
				weak = QPointer<QuoteBox>(this),
				weakBtn = QPointer<QPushButton>(swatchBtn)] {
			if (!weak || i >= int(weak->_nameEffect.multiColors.size())) {
				return;
			}
			Xenongram::PickObsidianColorAsync(
				weak->_nameEffect.multiColors[i],
				QStringLiteral("Цвет текста"),
				false,
				[weak, weakBtn, i](QColor picked) {
					if (weak && picked.isValid() && i < int(weak->_nameEffect.multiColors.size())) {
						weak->_nameEffect.multiColors[i] = picked;
						if (weakBtn) {
							UpdateColorButtonSwatch(weakBtn, picked, true);
						}
						weak->schedulePreviewRebuild();
					}
				});
		});
		chipLayout->addWidget(swatchBtn, 1);

		if (count > kMinMultiColors) {
			auto *removeBtn = new QPushButton(QStringLiteral("×"), chip);
			removeBtn->setObjectName(QStringLiteral("XenonIconDangerBtn"));
			removeBtn->setFixedSize(18, 18);
			removeBtn->setToolTip(QStringLiteral("Удалить цвет"));
			removeBtn->setCursor(Qt::PointingHandCursor);
			QObject::connect(removeBtn, &QPushButton::clicked, this, [=] {
				if (int(_nameEffect.multiColors.size()) <= kMinMultiColors
					|| i >= int(_nameEffect.multiColors.size())) {
					return;
				}
				_nameEffect.multiColors.erase(_nameEffect.multiColors.begin() + i);
				rebuildMultiColorChips();
				schedulePreviewRebuild();
			});
			chipLayout->addWidget(removeBtn);
		}
		_multiChipsGrid->addWidget(chip, i / kChipCols, i % kChipCols);
	}

	if (_addMultiColorBtn) {
		_addMultiColorBtn->setEnabled(count < kMaxMultiColors);
	}
}

void QuoteBox::updateAvatarPreview() {
	if (!_avatarCircle) {
		return;
	}
	QString name;
	QColor fallback = kXenonCrimson;
	QImage origAvatar;
	if (_fakeMode) {
		name = _fakeAuthorEdit ? _fakeAuthorEdit->text().trimmed() : QString();
		if (name.isEmpty()) {
			name = QStringLiteral("Аноним");
		}
		fallback = _fakeFallbackColor;
		origAvatar = _fakePeerAvatar;
	} else if (!_sourceEntries.empty()) {
		const auto &first = _sourceEntries.front();
		name = first.authorName;
		fallback = first.fallbackColor;
		origAvatar = first.renderedAvatar;
	}

	QImage shown;
	switch (_avatarMode) {
	case AvatarMode::Original:
		shown = origAvatar;
		break;
	case AvatarMode::Custom:
		shown = _customAvatar;
		break;
	case AvatarMode::None:
		shown = QImage();
		break;
	}
	_avatarCircle->setData(shown, name, fallback);
}

void QuoteBox::refreshChainUi() {
	if (!_chainCard || !_chainListLayout || !_addNextBtn) {
		return;
	}
	_chainCard->setVisible(!_fakeMode);
	if (_fakeMode) {
		return;
	}

	while (QLayoutItem *child = _chainListLayout->takeAt(0)) {
		if (QWidget *w = child->widget()) {
			w->deleteLater();
		}
		delete child;
	}

	const int count = int(_sourceEntries.size());
	for (int i = 0; i < count; ++i) {
		const auto &entry = _sourceEntries[i];
		auto *rowWidget = new QWidget(_chainCard);
		auto *rowLayout = new QHBoxLayout(rowWidget);
		rowLayout->setContentsMargins(0, 0, 0, 0);
		rowLayout->setSpacing(6);

		auto *lbl = new QLabel(
			QStringLiteral("%1. %2: %3").arg(
				QString::number(i + 1),
				entry.authorName,
				CompactSnippet(entry.text, 28)),
			rowWidget);
		lbl->setObjectName(QStringLiteral("XenonMuted"));
		rowLayout->addWidget(lbl, 1);

		if (count > 1) {
			auto *rmBtn = new QPushButton(QStringLiteral("×"), rowWidget);
			rmBtn->setObjectName(QStringLiteral("XenonIconDangerBtn"));
			rmBtn->setFixedSize(20, 20);
			rmBtn->setToolTip(QStringLiteral("Убрать сообщение"));
			rmBtn->setCursor(Qt::PointingHandCursor);
			QObject::connect(rmBtn, &QPushButton::clicked, this, [=] {
				removeChainedMessage(i);
			});
			rowLayout->addWidget(rmBtn);
		}
		_chainListLayout->addWidget(rowWidget);
	}

	const bool hasNext = !_sourceEntries.empty()
		&& (findNextHistoryItem(_sourceEntries.back().itemId) != nullptr);
	_addNextBtn->setEnabled(hasNext);
	_addNextBtn->setText(hasNext
		? QStringLiteral("+ Добавить следующее сообщение")
		: QStringLiteral("Нет следующего сообщения"));
}

void QuoteBox::refreshPeerList() {
	if (!_peerList) {
		return;
	}
	const auto session = _sessionWeak.get();
	if (!session) {
		return;
	}

	base::flat_set<PeerId> seen;
	base::flat_set<PeerId> inChatIds;
	std::vector<not_null<PeerData*>> peers;
	const auto addPeer = [&](PeerData *peer, bool fromChat) {
		if (!peer || peer->isServiceUser() || peer->isSavedHiddenAuthor()) {
			return;
		}
		if (fromChat) {
			inChatIds.emplace(peer->id);
		}
		if (seen.emplace(peer->id).second) {
			peers.push_back(peer);
		}
	};

	addPeer(session->user(), true);
	if (_history) {
		const auto chatPeer = _history->peer.get();
		if (chatPeer->isUser() || chatPeer->isBroadcast()) {
			addPeer(chatPeer, true);
		}
		if (const auto chat = chatPeer->asChat()) {
			for (const auto &u : chat->lastAuthors) {
				addPeer(u, true);
			}
			for (const auto &u : chat->participants) {
				addPeer(u, true);
			}
		} else if (const auto channel = chatPeer->asChannel()) {
			if (channel->isMegagroup() && channel->mgInfo) {
				if (!channel->canViewMembers()) {
					if (!channel->mgInfo->adminsLoaded && !_requestedAdmins) {
						_requestedAdmins = true;
						session->api().chatParticipants().requestAdmins(channel);
					}
					for (const auto &userId : channel->mgInfo->admins) {
						addPeer(channel->owner().userLoaded(userId), true);
					}
				} else if ((channel->mgInfo->lastParticipants.empty()
						|| channel->lastParticipantsRequestNeeded())
					&& !_requestedLastParticipants) {
					_requestedLastParticipants = true;
					session->api().chatParticipants().requestLast(channel);
				}
				for (const auto &u : channel->mgInfo->lastParticipants) {
					addPeer(u, true);
				}
				for (const auto &[u, admin] : channel->mgInfo->lastAdmins) {
					addPeer(u, true);
				}
			}
		}

		int scanned = 0;
		for (auto bi = _history->blocks.rbegin();
			bi != _history->blocks.rend() && scanned < 200;
			++bi) {
			const auto &msgs = (*bi)->messages;
			for (auto mi = msgs.rbegin();
				mi != msgs.rend() && scanned < 200;
				++mi) {
				++scanned;
				const auto item = (*mi)->data();
				addPeer(item->displayFrom(), true);
				addPeer(item->author(), true);
			}
		}

		if (const auto msgs = _history->maybeMessages()) {
			const auto anchor = _primaryItemId.msg
				? _primaryItemId.msg
				: ShowAtTheEndMsgId;
			const auto snap = msgs->snapshot(
				Storage::SparseIdsListQuery(anchor, 80, 40));
			for (const auto msgId : snap.messageIds) {
				if (const auto item = session->data().message(_history->peer->id, msgId)) {
					addPeer(item->displayFrom(), true);
					addPeer(item->author(), true);
				}
			}
		}
	}

	const QString rawFilter = _peerSearchEdit
		? _peerSearchEdit->text().trimmed().toLower()
		: QString();
	QString cleanFilter = rawFilter;
	while (cleanFilter.startsWith(QLatin1Char('@'))) {
		cleanFilter.remove(0, 1);
	}
	cleanFilter = cleanFilter.trimmed();

	for (const auto resolvedId : _resolvedSearchPeers) {
		addPeer(session->data().peerLoaded(resolvedId), false);
	}
	if (cleanFilter.size() >= 3) {
		addPeer(session->data().peerByUsername(cleanFilter), false);
	}

	struct RankedPeer {
		not_null<PeerData*> peer;
		int score = 99;
		bool inChat = false;
	};
	std::vector<RankedPeer> ranked;
	for (const auto &peer : peers) {
		const QString nameLower = peer->name().toLower();
		const QString unameLower = peer->username().toLower();
		const bool inChat = inChatIds.contains(peer->id);
		if (cleanFilter.isEmpty()) {
			ranked.push_back({ peer, 0, inChat });
			continue;
		}
		int score = 99;
		if (!unameLower.isEmpty() && unameLower == cleanFilter) {
			score = 0;
		} else if (!unameLower.isEmpty() && unameLower.startsWith(cleanFilter)) {
			score = 1;
		} else if (nameLower.startsWith(rawFilter) || nameLower.startsWith(cleanFilter)) {
			score = 2;
		} else if (!unameLower.isEmpty() && unameLower.contains(cleanFilter)) {
			score = 3;
		} else if (nameLower.contains(rawFilter) || nameLower.contains(cleanFilter)) {
			score = 4;
		} else {
			continue;
		}
		ranked.push_back({ peer, score, inChat });
	}

	if (!cleanFilter.isEmpty()) {
		std::stable_sort(ranked.begin(), ranked.end(), [](const RankedPeer &a, const RankedPeer &b) {
			if (a.score != b.score) return a.score < b.score;
			if (a.inChat != b.inChat) return a.inChat && !b.inChat;
			return false;
		});
	}

	const int maxShow = cleanFilter.isEmpty() ? 6 : 16;
	_peerList->setFixedHeight(cleanFilter.isEmpty() ? 88 : 126);
	_peerList->clear();

	if (ranked.empty() && !cleanFilter.isEmpty()) {
		auto *emptyItem = new QListWidgetItem(
			_peerServerSearching
				? QStringLiteral("Поиск «%1» в чате и Telegram…").arg(cleanFilter)
				: QStringLiteral("Никого не найдено по «%1»").arg(cleanFilter));
		emptyItem->setFlags(Qt::NoItemFlags);
		_peerList->addItem(emptyItem);
		return;
	}

	const int count = std::min(maxShow, int(ranked.size()));
	for (int i = 0; i < count; ++i) {
		const auto peer = ranked[i].peer;
		const QString name = peer->name();
		const QString uname = peer->username();
		QString label = name;
		if (!uname.isEmpty()) {
			label += QStringLiteral("  (@%1)").arg(uname);
		}
		if (!cleanFilter.isEmpty() && ranked[i].inChat) {
			label += QStringLiteral(" · в чате");
		}
		auto *item = new QListWidgetItem(label);
		item->setData(Qt::UserRole, qulonglong(peer->id.value));
		auto iconIt = _peerAvatarCache.find(peer->id);
		if (iconIt == _peerAvatarCache.end()) {
			const QImage avatar = RenderPeerAvatar(peer, 48);
			if (!avatar.isNull()) {
				iconIt = _peerAvatarCache.emplace(
					peer->id,
					QIcon(QPixmap::fromImage(avatar))).first;
			}
		}
		if (iconIt != _peerAvatarCache.end()) {
			item->setIcon(iconIt->second);
		}
		_peerList->addItem(item);
	}
}

void QuoteBox::refreshAuthorHintText(const QString &customNote, bool isError) {
	if (!_fakeAuthorHint) {
		return;
	}
	const auto &pal = Theme::CurrentAccentPalette();
	if (!customNote.isEmpty()) {
		_fakeAuthorHint->setText(customNote);
		_fakeAuthorHint->setStyleSheet(isError
			? QStringLiteral("color: #F87171;")
			: QStringLiteral("color: %1;").arg(pal.bright.name()));
		return;
	}
	const auto session = _sessionWeak.get();
	if (session && _fakePeerId != 0) {
		if (const auto peer = session->data().peerLoaded(_fakePeerId)) {
			const QString uname = peer->username();
			const QString tag = uname.isEmpty()
				? QString()
				: QStringLiteral(" (@%1)").arg(uname);
			_fakeAuthorHint->setText(
				QStringLiteral("Профиль привязан: %1%2 · клик откроет профиль")
					.arg(peer->name(), tag));
			_fakeAuthorHint->setStyleSheet(
				QStringLiteral("color: %1;").arg(pal.bright.name()));
			return;
		}
	}
	_fakeAuthorHint->setText(
		QStringLiteral("Введи @username — скрипт найдёт реальный профиль и аватар"));
	_fakeAuthorHint->setStyleSheet(QString());
}

void QuoteBox::bindResolvedAuthorPeer(not_null<PeerData*> peer, bool replaceAuthorText) {
	const auto session = _sessionWeak.get();
	if (!session) {
		return;
	}
	peer->loadUserpic();
	_fakePeerId = peer->id;
	_fakeFallbackColor = ColorFromPeer(peer, nullptr);
	_fakePeerAvatar = RenderPeerAvatar(peer, kAvatarRenderSize);
	_avatarMode = AvatarMode::Original;
	_customAvatar = QImage();

	if (std::find(
			_resolvedSearchPeers.begin(),
			_resolvedSearchPeers.end(),
			peer->id) == _resolvedSearchPeers.end()) {
		_resolvedSearchPeers.insert(_resolvedSearchPeers.begin(), peer->id);
	}

	if (_studioMode == StudioMode::LocalFake) {
		_localOutgoing = (peer->id == session->userPeerId());
		if (_dirOutgoingBtn && _dirIncomingBtn) {
			_dirOutgoingBtn->setChecked(_localOutgoing);
			_dirIncomingBtn->setChecked(!_localOutgoing);
		}
		if (_localShowNameInPmCheck && _history && _history->peer->isUser()) {
			const bool otherPeerInPm = (peer->id != _history->peer->id) && !_localOutgoing;
			if (otherPeerInPm) {
				_localShowNameInPmCheck->setChecked(true);
			}
		}
	}

	if (replaceAuthorText && _fakeAuthorEdit) {
		QSignalBlocker blocker(_fakeAuthorEdit);
		_fakeAuthorEdit->setText(peer->name());
	}
	refreshAuthorHintText();
	updateAvatarPreview();
	schedulePreviewRebuild();
}

void QuoteBox::scheduleSearchUsernameResolve() {
	if (!_peerSearchEdit) {
		return;
	}
	QString clean = _peerSearchEdit->text().trimmed();
	while (clean.startsWith(QLatin1Char('@'))) {
		clean.remove(0, 1);
	}
	clean = clean.trimmed();
	if (clean.size() < 2) {
		_peerServerSearching = false;
		_peerResolveTimer.stop();
		return;
	}
	_peerServerSearching = true;
	_peerResolveTimer.start();
}

void QuoteBox::triggerPeerPrefixSearch(const QString &rawInput) {
	const auto session = _sessionWeak.get();
	if (!session) {
		return;
	}
	QString clean = rawInput.trimmed();
	while (clean.startsWith(QLatin1Char('@'))) {
		clean.remove(0, 1);
	}
	clean = clean.trimmed();
	if (clean.size() < 2) {
		_peerServerSearching = false;
		refreshPeerList();
		return;
	}
	_peerServerSearching = true;
	const int reqSeq = ++_peerSearchSeq;
	const auto weakSelf = base::make_weak(this);
	SearchPeersAsync(
		session,
		_history ? _history->peer.get() : nullptr,
		rawInput,
		[weakSelf, reqSeq](std::vector<not_null<PeerData*>> found) {
			const auto strongSelf = weakSelf.get();
			if (!strongSelf || reqSeq != strongSelf->_peerSearchSeq) {
				return;
			}
			strongSelf->_peerServerSearching = false;
			for (const auto &peer : found) {
				if (std::find(
						strongSelf->_resolvedSearchPeers.begin(),
						strongSelf->_resolvedSearchPeers.end(),
						peer->id) == strongSelf->_resolvedSearchPeers.end()) {
					strongSelf->_resolvedSearchPeers.push_back(peer->id);
				}
			}
			strongSelf->refreshPeerList();
		});
}

void QuoteBox::scheduleAuthorUsernameResolve() {
	if (!_fakeAuthorEdit) {
		return;
	}
	const QString raw = _fakeAuthorEdit->text().trimmed();
	if (LooksLikeExplicitUsername(raw) && ExtractLookupUsername(raw).size() >= 3) {
		_authorResolveTimer.start();
	} else {
		_authorResolveTimer.stop();
	}
}

void QuoteBox::triggerUsernameResolve(
		const QString &rawInput,
		bool bindToAuthor,
		bool replaceAuthorText) {
	const auto session = _sessionWeak.get();
	if (!session) {
		return;
	}
	const QString uname = ExtractLookupUsername(rawInput);
	if (uname.size() < 3) {
		if (bindToAuthor) {
			refreshAuthorHintText(
				QStringLiteral("Для поиска профиля введи @username (минимум 3 символа)"),
				true);
		}
		return;
	}

	if (const auto cached = session->data().peerByUsername(uname)) {
		if (std::find(
				_resolvedSearchPeers.begin(),
				_resolvedSearchPeers.end(),
				cached->id) == _resolvedSearchPeers.end()) {
			_resolvedSearchPeers.insert(_resolvedSearchPeers.begin(), cached->id);
		}
		refreshPeerList();
		if (bindToAuthor) {
			bindResolvedAuthorPeer(cached, replaceAuthorText);
		}
		return;
	}

	if (bindToAuthor) {
		refreshAuthorHintText(
			QStringLiteral("Ищем @%1 в Telegram…").arg(uname),
			false);
	}
	const int reqSeq = ++_resolveRequestSeq;
	const auto weakSelf = base::make_weak(this);
	ResolvePeerByUsername(
		session,
		rawInput,
		[weakSelf, reqSeq, bindToAuthor, replaceAuthorText, uname](
				PeerData *peer,
				QString err) {
			const auto strongSelf = weakSelf.get();
			if (!strongSelf) {
				return;
			}
			if (!peer) {
				if (bindToAuthor && reqSeq == strongSelf->_resolveRequestSeq) {
					strongSelf->refreshAuthorHintText(
						err.isEmpty()
							? QStringLiteral("Профиль @%1 не найден").arg(uname)
							: err,
						true);
				}
				return;
			}
			if (std::find(
					strongSelf->_resolvedSearchPeers.begin(),
					strongSelf->_resolvedSearchPeers.end(),
					peer->id) == strongSelf->_resolvedSearchPeers.end()) {
				strongSelf->_resolvedSearchPeers.insert(
					strongSelf->_resolvedSearchPeers.begin(),
					peer->id);
			}
			strongSelf->refreshPeerList();
			if (strongSelf->_peerList && strongSelf->_peerList->count() > 0 && !bindToAuthor) {
				strongSelf->_peerList->setCurrentRow(0);
			}
			if (bindToAuthor && reqSeq == strongSelf->_resolveRequestSeq) {
				strongSelf->bindResolvedAuthorPeer(peer, replaceAuthorText);
			}
		});
}

void QuoteBox::applyPeerSelection(PeerId peerId) {
	const auto session = _sessionWeak.get();
	if (!session) {
		return;
	}
	const auto peer = session->data().peerLoaded(peerId);
	if (!peer) {
		return;
	}
	bindResolvedAuthorPeer(peer, true);
}

QuoteSpec QuoteBox::currentSpec() const {
	QuoteSpec spec;
	spec.styleId = _styleId;
	spec.oneOffBackground = _oneOffBackground;
	spec.nameEffect = _nameEffect;

	if (_fakeMode) {
		QuoteEntry entry;
		entry.authorName = _fakeAuthorEdit ? _fakeAuthorEdit->text().trimmed() : QString();
		if (LooksLikeExplicitUsername(entry.authorName) && _fakePeerId != 0) {
			if (const auto session = _sessionWeak.get()) {
				if (const auto peer = session->data().peerLoaded(_fakePeerId)) {
					const auto realName = peer->name().trimmed();
					if (!realName.isEmpty()) {
						entry.authorName = realName;
					}
				}
			}
		}
		if (entry.authorName.isEmpty()) {
			entry.authorName = QStringLiteral("Аноним");
		}
		entry.text = _fakeTextEdit ? _fakeTextEdit->toPlainText().trimmed() : QString();
		if (entry.text.isEmpty()) {
			entry.text = QStringLiteral("…");
		}
		entry.fallbackColor = _fakeFallbackColor;
		switch (_avatarMode) {
		case AvatarMode::Original:
			entry.avatar = _fakePeerAvatar;
			break;
		case AvatarMode::Custom:
			entry.avatar = _customAvatar;
			break;
		case AvatarMode::None:
			entry.avatar = QImage();
			break;
		}
		if (_fakeReplyCheck && _fakeReplyCheck->isChecked()) {
			entry.replyAuthor = _fakeReplyAuthorEdit
				? _fakeReplyAuthorEdit->text().trimmed()
				: QString();
			entry.replyText = _fakeReplyTextEdit
				? _fakeReplyTextEdit->text().trimmed()
				: QString();
			if (!entry.replyText.isEmpty() && entry.replyAuthor.isEmpty()) {
				entry.replyAuthor = QStringLiteral("Ответ");
			}
		}
		spec.entries.push_back(std::move(entry));
	} else {
		for (int i = 0; i < int(_sourceEntries.size()); ++i) {
			const auto &src = _sourceEntries[i];
			QuoteEntry entry;
			entry.authorName = src.authorName;
			entry.text = src.text;
			entry.fallbackColor = src.fallbackColor;
			entry.replyAuthor = src.replyAuthor;
			entry.replyText = src.replyText;
			if (i == 0) {
				switch (_avatarMode) {
				case AvatarMode::Original:
					entry.avatar = src.renderedAvatar;
					break;
				case AvatarMode::Custom:
					entry.avatar = _customAvatar;
					break;
				case AvatarMode::None:
					entry.avatar = QImage();
					break;
				}
			} else {
				entry.avatar = src.renderedAvatar;
			}
			spec.entries.push_back(std::move(entry));
		}
	}
	return spec;
}

void QuoteBox::schedulePreviewRebuild() {
	_rebuildTimer.start();
}

void QuoteBox::rebuildPreviewNow() {
	const auto spec = currentSpec();
	_previewQuote = BuildPreviewFrames(spec, 30);
	_frameIndex = 0;

	if (_previewCanvas) {
		if (_studioMode == StudioMode::LocalFake) {
			const QString tStr = (_localCustomTimeCheck && _localCustomTimeCheck->isChecked())
				? QStringLiteral("%1:%2")
					.arg(_localHourSpin ? _localHourSpin->value() : _localHour, 2, 10, QLatin1Char('0'))
					.arg(_localMinuteSpin ? _localMinuteSpin->value() : _localMinute, 2, 10, QLatin1Char('0'))
				: QTime::currentTime().toString(QStringLiteral("hh:mm"));
			_previewCanvas->setDeletedPreview(
				_localDeleted,
				Xenongram::DeletedOpacityForPercent(Xenongram::DeletedTransparencyPercent()),
				tStr);
		} else {
			_previewCanvas->setDeletedPreview(false, 1.0);
		}
		if (!_previewQuote.previewFrames.empty()) {
			_previewCanvas->setFrame(_previewQuote.previewFrames.front());
		} else {
			_previewCanvas->setFrame(QImage());
		}
	}

	if (_sizeBadge) {
		const QSize sz = _previewQuote.size.isEmpty()
			? QSize(512, 0)
			: _previewQuote.size;
		const QString heightStr = (sz.height() > 0)
			? QString::number(sz.height())
			: QStringLiteral("—");
		if (_studioMode == StudioMode::LocalFake) {
			if (!_localUseCustomBubble) {
				_sizeBadge->setObjectName(QStringLiteral("XenonBadge"));
				_sizeBadge->setText(QStringLiteral("ОБЫЧНЫЙ ПУЗЫРЬ TELEGRAM"));
			} else if (_previewQuote.animated) {
				_sizeBadge->setObjectName(QStringLiteral("XenonBadgeAnimated"));
				_sizeBadge->setText(QStringLiteral("ЛОКАЛЬНОЕ СМС · Анимация"));
			} else {
				_sizeBadge->setObjectName(QStringLiteral("XenonBadge"));
				_sizeBadge->setText(QStringLiteral("ЛОКАЛЬНОЕ СМС · LIVE"));
			}
		} else if (_previewQuote.animated) {
			_sizeBadge->setObjectName(QStringLiteral("XenonBadgeAnimated"));
			_sizeBadge->setText(QStringLiteral("%1×%2 · VP9 WEBM · Анимация")
				.arg(sz.width())
				.arg(heightStr));
		} else {
			_sizeBadge->setObjectName(QStringLiteral("XenonBadge"));
			_sizeBadge->setText(QStringLiteral("%1×%2 · WEBP")
				.arg(sz.width())
				.arg(heightStr));
		}
		_sizeBadge->style()->unpolish(_sizeBadge);
		_sizeBadge->style()->polish(_sizeBadge);
	}

	if (_previewQuote.animated && _previewQuote.previewFrames.size() > 1) {
		const int fps = std::clamp(_previewQuote.previewFps, 1, 60);
		_animTimer.setInterval(std::max(16, 1000 / fps));
		if (!_animTimer.isActive()) {
			_animTimer.start();
		}
	} else {
		_animTimer.stop();
	}
}

void QuoteBox::advanceAnimationFrame() {
	if (_previewQuote.previewFrames.empty() || !_previewCanvas) {
		_animTimer.stop();
		return;
	}
	_frameIndex = (_frameIndex + 1) % int(_previewQuote.previewFrames.size());
	_previewCanvas->setFrame(_previewQuote.previewFrames[_frameIndex]);
}

void QuoteBox::openBackgroundPaint() {
	QImage currentBg = _oneOffBackground;
	if (currentBg.isNull()) {
		if (const auto style = FindStyle(_styleId)) {
			currentBg = LoadStyleBackground(*style);
			if (currentBg.isNull()) {
				currentBg = QImage(kPaintBgWidth, kPaintBgHeight, QImage::Format_ARGB32_Premultiplied);
				QPainter p(&currentBg);
				QLinearGradient grad(0, 0, kPaintBgWidth, kPaintBgHeight);
				grad.setColorAt(0.0, style->bgColor);
				grad.setColorAt(1.0, style->bgColorEnd.isValid() ? style->bgColorEnd : style->bgColor);
				p.fillRect(currentBg.rect(), grad);
			}
		}
	}
	if (currentBg.isNull()) {
		currentBg = QImage(kPaintBgWidth, kPaintBgHeight, QImage::Format_ARGB32_Premultiplied);
		currentBg.fill(kXenonSurface);
	} else if (currentBg.size() != QSize(kPaintBgWidth, kPaintBgHeight)) {
		const QImage scaled = currentBg.scaled(
			QSize(kPaintBgWidth, kPaintBgHeight),
			Qt::KeepAspectRatioByExpanding,
			Qt::SmoothTransformation);
		currentBg = scaled.copy(
			(scaled.width() - kPaintBgWidth) / 2,
			(scaled.height() - kPaintBgHeight) / 2,
			kPaintBgWidth,
			kPaintBgHeight);
	}

	QPointer<QuoteBox> weak(this);
	ShowPaintDialog(
		window(),
		QSize(kPaintBgWidth, kPaintBgHeight),
		currentBg,
		true,
		[weak](QImage img) {
			if (!weak || img.isNull()) {
				return;
			}
			weak->_oneOffBackground = std::move(img);
			if (weak->_localCustomBubbleCheck && !weak->_localCustomBubbleCheck->isChecked()) {
				weak->_localCustomBubbleCheck->setChecked(true);
			}
			weak->updateOneOffBadge();
			weak->schedulePreviewRebuild();
		},
		[weak](QString name, QImage img) {
			if (!weak || img.isNull()) {
				return;
			}
			const auto saved = SaveCustomStyle(name, img);
			weak->_oneOffBackground = QImage();
			weak->_styleId = saved.id;
			if (weak->_localCustomBubbleCheck && !weak->_localCustomBubbleCheck->isChecked()) {
				weak->_localCustomBubbleCheck->setChecked(true);
			}
			weak->updateOneOffBadge();
			weak->reloadStyleButtons();
			if (weak->_fakeBatchPanel) {
				weak->_fakeBatchPanel->refreshStyles();
			}
			weak->showToast(QStringLiteral("Стиль сохранён"));
			weak->schedulePreviewRebuild();
		});
}

void QuoteBox::openAvatarPaint() {
	QImage initImg(kPaintAvatarSize, kPaintAvatarSize, QImage::Format_ARGB32_Premultiplied);
	initImg.fill(Qt::transparent);

	QImage source;
	if (_avatarMode == AvatarMode::Custom && !_customAvatar.isNull()) {
		source = _customAvatar;
	} else if (_fakeMode && !_fakePeerAvatar.isNull()) {
		source = _fakePeerAvatar;
	} else if (!_fakeMode && !_sourceEntries.empty()) {
		source = _sourceEntries.front().renderedAvatar;
	}
	if (!source.isNull()) {
		QPainter p(&initImg);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		p.drawImage(initImg.rect(), source);
	}

	QPointer<QuoteBox> weak(this);
	ShowPaintDialog(
		window(),
		QSize(kPaintAvatarSize, kPaintAvatarSize),
		initImg,
		false,
		[weak](QImage img) {
			if (!weak || img.isNull()) {
				return;
			}
			weak->_customAvatar = MakeCircularAvatar(img, kAvatarRenderSize);
			weak->_avatarMode = AvatarMode::Custom;
			weak->updateAvatarPreview();
			weak->schedulePreviewRebuild();
		});
}

void QuoteBox::chooseAvatarFile() {
	QPointer<QuoteBox> weak(this);
	FileDialog::GetOpenPath(
		window(),
		QStringLiteral("Выбрать аватарку"),
		FileDialog::ImagesFilter(),
		[weak](FileDialog::OpenResult &&res) {
			if (!weak || (res.paths.isEmpty() && res.remoteContent.isEmpty())) {
				return;
			}
			const QImage loaded = !res.paths.isEmpty()
				? QImage(res.paths.front())
				: QImage::fromData(res.remoteContent);
			if (loaded.isNull()) {
				weak->showToast(QStringLiteral("Не удалось открыть изображение"));
				return;
			}
			weak->_customAvatar = MakeCircularAvatar(loaded, kAvatarRenderSize);
			weak->_avatarMode = AvatarMode::Custom;
			weak->updateAvatarPreview();
			weak->schedulePreviewRebuild();
		});
}

void QuoteBox::addNextMessage() {
	if (_sourceEntries.empty()) {
		return;
	}
	const auto nextItem = findNextHistoryItem(_sourceEntries.back().itemId);
	if (!nextItem) {
		refreshChainUi();
		return;
	}
	if (auto entry = buildSourceEntry(nextItem)) {
		_sourceEntries.push_back(std::move(*entry));
		refreshChainUi();
		schedulePreviewRebuild();
	}
}

void QuoteBox::removeChainedMessage(int index) {
	if (index < 0
		|| index >= int(_sourceEntries.size())
		|| _sourceEntries.size() <= 1) {
		return;
	}
	_sourceEntries.erase(_sourceEntries.begin() + index);
	_primaryItemId = _sourceEntries.front().itemId;
	refreshChainUi();
	updateAvatarPreview();
	schedulePreviewRebuild();
}

void QuoteBox::sendQuote() {
	if (_sending) {
		return;
	}
	if (_studioMode == StudioMode::LocalFake) {
		if (_activeFakePanel == 1) {
			submitLocalFakeBatch();
		} else {
			submitLocalFakeSingle();
		}
		return;
	}
	const auto session = _sessionWeak.get();
	if (!session || !_history) {
		closeBox();
		return;
	}

	const QuoteSpec spec = currentSpec();
	if (spec.entries.empty()) {
		showToast(QStringLiteral("Нет данных для квоты"));
		return;
	}

	FullReplyTo replyTo;
	if (_primaryItemId) {
		if (const auto original = session->data().message(_primaryItemId)) {
			if (_history->isForum()) {
				replyTo.topicRootId = original->topicRootId();
			}
			if (_history->peer->amMonoforumAdmin()) {
				replyTo.monoforumPeerId = original->sublistPeerId();
			}
			if (_replyOriginalCheck && _replyOriginalCheck->checked()) {
				replyTo.messageId = original->fullId();
			}
		} else if (_replyOriginalCheck && _replyOriginalCheck->checked()) {
			replyTo.messageId = _primaryItemId;
		}
	}

	_sending = true;
	showLoading(true);
	if (_sendButton) {
		_sendButton->setDisabled(true);
	}

	const auto weakSelf = base::make_weak(this);
	const auto weakController = base::make_weak(_controller);
	const auto weakSession = _sessionWeak;
	const auto targetPeerId = _history->peer->id;

	crl::async([spec, weakSelf, weakController, weakSession, targetPeerId, replyTo]() mutable {
		auto rendered = EncodeQuoteSticker(spec);
		crl::on_main(weakSelf, [
			weakSelf,
			weakController,
			weakSession,
			targetPeerId,
			replyTo,
			rendered = std::move(rendered)
		]() mutable {
			const auto strongSelf = weakSelf.get();
			const auto session = weakSession.get();
			if (!strongSelf || !session) {
				return;
			}
			const auto targetHistory = session->data().historyLoaded(targetPeerId);
			if (!targetHistory) {
				return;
			}
			if (rendered.bytes.isEmpty()) {
				strongSelf->_sending = false;
				strongSelf->showLoading(false);
				if (strongSelf->_sendButton) {
					strongSelf->_sendButton->setDisabled(false);
				}
				strongSelf->showToast(QStringLiteral("Ошибка кодирования стикера"));
				return;
			}

			const auto documentId = base::RandomValue<DocumentId>();
			auto prepared = PrepareQuoteFile(
				session->mainDcId(),
				documentId,
				rendered,
				FileLoadTo(
					targetHistory->peer->id,
					Api::SendOptions(),
					replyTo,
					MsgId()));

			Api::SendConfirmedFile(session, prepared);
			strongSelf->closeBox();
			if (const auto controller = weakController.get()) {
				controller->showToast(QStringLiteral("Квота отправлена"));
			}
		});
	});
}

void QuoteBox::finishLocalFakeSubmit(
		not_null<Main::Session*> session,
		FakeMessageMeta meta) {
	if (!_history) {
		closeBox();
		return;
	}
	const auto weakController = base::make_weak(_controller);
	bool editedExisting = false;
	if (_editingFakeId) {
		if (const auto existing = session->data().message(_editingFakeId)) {
			UpdateLocalFakeMessage(existing, std::move(meta));
			editedExisting = true;
		} else {
			CreateLocalFakeMessage(_history, std::move(meta));
		}
	} else {
		CreateLocalFakeMessage(_history, std::move(meta));
	}

	closeBox();
	if (const auto controller = weakController.get()) {
		controller->showToast(editedExisting
			? QStringLiteral("Локальное смс обновлено")
			: QStringLiteral("Локальное смс добавлено в чат"));
	}
}

void QuoteBox::submitLocalFakeSingle() {
	const auto session = _sessionWeak.get();
	if (!session || !_history) {
		closeBox();
		return;
	}
	if (_sending) {
		return;
	}

	const QString text = _fakeTextEdit ? _fakeTextEdit->toPlainText().trimmed() : QString();
	if (text.isEmpty()) {
		showToast(QStringLiteral("Введи текст сообщения"));
		if (_fakeTextEdit) {
			_fakeTextEdit->setFocus();
		}
		return;
	}

	FakeMessageMeta meta;
	meta.peerId = _history->peer->id.value;
	meta.useCustomBubble = _localCustomBubbleCheck
		? _localCustomBubbleCheck->isChecked()
		: true;
	meta.styleId = _styleId;
	meta.oneOffBackground = _oneOffBackground;
	meta.nameEffect = _nameEffect;
	meta.hideAvatar = (_avatarMode == AvatarMode::None);
	meta.hasCustomAvatar = (_avatarMode == AvatarMode::Custom && !_customAvatar.isNull());
	if (meta.hasCustomAvatar) {
		meta.customAvatar = _customAvatar;
	}
	meta.outgoing = _localOutgoing;
	meta.showSenderNameInPm = _localShowNameInPmCheck && _localShowNameInPmCheck->isChecked();
	meta.markRead = !_localReadCheck || _localReadCheck->isChecked();
	meta.edited = _localEditedCheck && _localEditedCheck->isChecked();
	meta.deleted = _localDeletedCheck && _localDeletedCheck->isChecked();
	meta.authorPeerId = _fakePeerId.value;
	meta.authorName = _fakeAuthorEdit ? _fakeAuthorEdit->text().trimmed() : QString();
	if (meta.authorName.isEmpty()) {
		meta.authorName = meta.outgoing
			? session->user()->name()
			: (_history->peer->isUser() ? _history->peer->name() : QStringLiteral("Аноним"));
	}
	meta.fallbackColor = _fakeFallbackColor;
	meta.text = text;

	if (_fakeReplyCheck && _fakeReplyCheck->isChecked()) {
		meta.replyAuthor = _fakeReplyAuthorEdit
			? _fakeReplyAuthorEdit->text().trimmed()
			: QString();
		meta.replyText = _fakeReplyTextEdit
			? _fakeReplyTextEdit->text().trimmed()
			: QString();
		if (!meta.replyText.isEmpty() && meta.replyAuthor.isEmpty()) {
			meta.replyAuthor = QStringLiteral("Ответ");
		}
	} else if (_replyOriginalCheck && _replyOriginalCheck->checked() && _primaryItemId) {
		meta.replyToMsgId = _primaryItemId.msg.bare;
	} else if (_editingFakeId && _editingOriginalReplyMsgId != 0) {
		meta.replyToMsgId = _editingOriginalReplyMsgId;
	}

	if (_localCustomTimeCheck && _localCustomTimeCheck->isChecked()) {
		const auto baseDate = (_editingOriginalDate > 0)
			? QDateTime::fromSecsSinceEpoch(_editingOriginalDate).date()
			: QDate::currentDate();
		const int hh = _localHourSpin ? _localHourSpin->value() : _localHour;
		const int mm = _localMinuteSpin ? _localMinuteSpin->value() : _localMinute;
		meta.date = QDateTime(baseDate, QTime(hh, mm, 0)).toSecsSinceEpoch();
	} else if (_editingFakeId && _editingOriginalDate > 0) {
		meta.date = _editingOriginalDate;
	} else {
		meta.date = qint64(base::unixtime::now());
	}

	const bool explicitUsername = LooksLikeExplicitUsername(meta.authorName);
	if (explicitUsername && meta.authorPeerId == 0) {
		const QString uname = ExtractLookupUsername(meta.authorName);
		if (const auto cached = session->data().peerByUsername(uname)) {
			cached->loadUserpic();
			meta.authorPeerId = cached->id.value;
			if (!cached->name().trimmed().isEmpty()) {
				meta.authorName = cached->name().trimmed();
			}
			meta.fallbackColor = ColorFromPeer(cached, nullptr);
			if (_history->peer->isUser()
				&& cached->id != _history->peer->id
				&& !meta.outgoing) {
				meta.showSenderNameInPm = true;
			}
		} else if (uname.size() >= 3) {
			_sending = true;
			showLoading(true);
			if (_sendButton) {
				_sendButton->setDisabled(true);
			}
			const auto weakSelf = base::make_weak(this);
			const auto weakSession = _sessionWeak;
			ResolvePeerByUsername(
				session,
				meta.authorName,
				[weakSelf, weakSession, meta = std::move(meta)](
						PeerData *peer,
						QString) mutable {
					const auto strongSelf = weakSelf.get();
					const auto strongSession = weakSession.get();
					if (!strongSelf) {
						return;
					}
					strongSelf->_sending = false;
					strongSelf->showLoading(false);
					if (strongSelf->_sendButton) {
						strongSelf->_sendButton->setDisabled(false);
					}
					if (!strongSession || !strongSelf->_history) {
						strongSelf->closeBox();
						return;
					}
					if (peer) {
						meta.authorPeerId = peer->id.value;
						if (!peer->name().trimmed().isEmpty()) {
							meta.authorName = peer->name().trimmed();
						}
						meta.fallbackColor = ColorFromPeer(peer, nullptr);
						if (strongSelf->_history->peer->isUser()
							&& peer->id != strongSelf->_history->peer->id
							&& !meta.outgoing) {
							meta.showSenderNameInPm = true;
						}
					}
					strongSelf->finishLocalFakeSubmit(strongSession, std::move(meta));
				});
			return;
		}
	} else if (explicitUsername && meta.authorPeerId != 0) {
		if (const auto resolved = session->data().peerLoaded(PeerId(meta.authorPeerId))) {
			if (!resolved->name().trimmed().isEmpty()) {
				meta.authorName = resolved->name().trimmed();
			}
			if (_history->peer->isUser()
				&& resolved->id != _history->peer->id
				&& !meta.outgoing) {
				meta.showSenderNameInPm = true;
			}
		}
	}

	finishLocalFakeSubmit(session, std::move(meta));
}

void QuoteBox::submitLocalFakeBatch() {
	const auto session = _sessionWeak.get();
	if (!session || !_history) {
		closeBox();
		return;
	}
	if (_sending) {
		return;
	}
	auto msgs = _fakeBatchPanel
		? _fakeBatchPanel->collectMessages()
		: std::vector<FakeTemplateMessage>{};
	if (msgs.empty()) {
		showToast(QStringLiteral("Добавь хотя бы одно сообщение с текстом"));
		return;
	}
	const FullMsgId replyTarget = (_replyOriginalCheck && _replyOriginalCheck->checked())
		? _primaryItemId
		: FullMsgId();
	_sending = true;
	showLoading(true);
	if (_sendButton) {
		_sendButton->setDisabled(true);
	}
	const auto weakSelf = base::make_weak(this);
	const auto weakController = base::make_weak(_controller);
	CreateLocalFakeBatchAsync(
		_history,
		std::move(msgs),
		replyTarget,
		[weakSelf, weakController](int count) {
			if (const auto strongSelf = weakSelf.get()) {
				strongSelf->_sending = false;
				strongSelf->showLoading(false);
				if (strongSelf->_sendButton) {
					strongSelf->_sendButton->setDisabled(false);
				}
				strongSelf->closeBox();
			}
			if (const auto controller = weakController.get()) {
				controller->showToast(
					QStringLiteral("Добавлено локальных смс: %1").arg(count));
			}
		});
}

} // namespace

void ShowQuoteBox(
		not_null<Window::SessionController*> controller,
		std::vector<FullMsgId> itemIds) {
	if (itemIds.empty()) {
		return;
	}
	bool hasValid = false;
	PeerData *peer = nullptr;
	for (const auto &id : itemIds) {
		if (const auto item = controller->session().data().message(id)) {
			if (!item->isEmpty()) {
				hasValid = true;
				peer = item->history()->peer;
				break;
			}
		}
	}
	if (!hasValid || !peer) {
		return;
	}
	ShowQuoteBoxForPeer(controller, peer, std::move(itemIds));
}

void ShowQuoteBoxForPeer(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		std::vector<FullMsgId> itemIds) {
	auto box = Box<QuoteBox>(
		controller,
		QuoteBox::StudioMode::QuoteSticker,
		peer,
		std::move(itemIds));
	controller->show(std::move(box));
}

void ShowFakeMessageBox(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		FullMsgId sourceItemId,
		FullMsgId editingFakeId) {
	std::vector<FullMsgId> items;
	if (sourceItemId) {
		items.push_back(sourceItemId);
	}
	auto box = Box<QuoteBox>(
		controller,
		QuoteBox::StudioMode::LocalFake,
		peer,
		std::move(items),
		editingFakeId);
	controller->show(std::move(box));
}

void FillChatContextMenuActions(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		PeerData *peer,
		std::vector<FullMsgId> itemIds,
		HistoryItem *targetItem) {
	if (!peer && targetItem) {
		peer = targetItem->history()->peer;
	}
	if (!peer) {
		return;
	}

	if (!menu->empty()) {
		menu->addSeparator();
	}

	const FullMsgId sourceId = (targetItem && !targetItem->isEmpty())
		? targetItem->fullId()
		: (itemIds.empty() ? FullMsgId() : itemIds.front());
	const base::weak_ptr<Main::Session> weakSession(&controller->session());
	const base::weak_ptr<Window::SessionController> weakController(controller);

	menu->addAction(
		QStringLiteral("Создать квоту"),
		[weakController, weakSession, peerId = peer->id, itemIds = std::move(itemIds)]() mutable {
			const auto strongController = weakController.get();
			const auto strongSession = weakSession.get();
			if (!strongController || !strongSession) {
				return;
			}
			if (const auto targetPeer = strongSession->data().peerLoaded(peerId)) {
				ShowQuoteBoxForPeer(strongController, targetPeer, std::move(itemIds));
			}
		},
		&st::menuIconStickers);

	menu->addAction(
		QStringLiteral("Создать фейк смс"),
		[weakController, weakSession, peerId = peer->id, sourceId]() {
			const auto strongController = weakController.get();
			const auto strongSession = weakSession.get();
			if (!strongController || !strongSession) {
				return;
			}
			if (const auto targetPeer = strongSession->data().peerLoaded(peerId)) {
				ShowFakeMessageBox(strongController, targetPeer, sourceId);
			}
		},
		&st::menuIconEdit);

	if (targetItem && IsLocalFakeMessage(targetItem)) {
		const FullMsgId fakeId = targetItem->fullId();
		menu->addAction(
			QStringLiteral("Редактировать фейк смс"),
			[weakController, weakSession, peerId = peer->id, fakeId]() {
				const auto strongController = weakController.get();
				const auto strongSession = weakSession.get();
				if (!strongController || !strongSession) {
					return;
				}
				if (const auto targetPeer = strongSession->data().peerLoaded(peerId)) {
					ShowFakeMessageBox(strongController, targetPeer, {}, fakeId);
				}
			},
			&st::menuIconEdit);

		menu->addAction(
			QStringLiteral("Удалить локальное смс"),
			[weakSession, fakeId]() {
				if (const auto strongSession = weakSession.get()) {
					if (const auto item = strongSession->data().message(fakeId)) {
						RemoveLocalFakeMessage(item);
					}
				}
			},
			&st::menuIconDelete);
	} else if (targetItem && targetItem->isXenongramDeleted()) {
		const FullMsgId delId = targetItem->fullId();
		menu->addAction(
			QStringLiteral("Удалить навсегда (из корзины)"),
			[weakSession, delId]() {
				if (const auto strongSession = weakSession.get()) {
					if (const auto item = strongSession->data().message(delId)) {
						PermanentlyEraseDeletedItem(item);
					}
				}
			},
			&st::menuIconDelete);
	}
}

} // namespace Xenongram
