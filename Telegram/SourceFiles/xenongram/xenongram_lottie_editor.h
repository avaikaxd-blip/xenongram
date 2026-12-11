/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QJsonObject>
#include <QtCore/QPointF>
#include <QtCore/QString>
#include <QtGui/QColor>
#include <QtGui/QFont>

#include <vector>

namespace Xenongram::LottieEdit {

inline constexpr int kTelegramTgsMaxBytes = 64 * 1024;

struct LayerInfo {
	int scopeIdx = -1; // -1 = root "layers", >= 0 = assets[scopeIdx].layers
	int arrayIndex = 0;
	int ind = 0;
	int ty = 4;
	int parentInd = -1;
	QString name;
	bool hidden = false;
	double ip = 0.0;
	double op = 60.0;
	double st = 0.0;
	int shapeCount = 0;
};

struct LayerTransformState {
	double x = 0.0;
	double y = 0.0;
	double scaleX = 100.0;
	double scaleY = 100.0;
	double rotation = 0.0;
	double opacity = 100.0;
	double ip = 0.0;
	double op = 60.0;
};

struct ColorSwatch {
	QRgb rgb = 0;
	QColor color;
	int occurrences = 0;
	bool inFill = false;
	bool inStroke = false;
	bool inGradient = false;
};

struct LottieMeta {
	double fr = 60.0;
	double ip = 0.0;
	double op = 180.0;
	int w = 1024;
	int h = 1024;
	QString name;
	std::vector<LayerInfo> layers;
	std::vector<ColorSwatch> palette;
};

enum class TextAnimKind {
	None,
	Fade,
	Pop,
	Breathe,
	Pulse,
};

enum class TextWarpKind {
	None,
	ArcUp,
	ArcDown,
	Wave,
};

struct TextOverlaySpec {
	QString text;
	QFont font;
	double fontSize = 84.0;
	double letterSpacing = 0.0;
	QColor fillColor = QColor(255, 255, 255);
	QColor strokeColor = QColor(12, 12, 18);
	double strokeWidth = 0.0;
	bool hasBgPill = false;
	QColor bgPillColor = QColor(16, 17, 26, 224);
	TextWarpKind warp = TextWarpKind::None;
	double offsetX = 0.0;
	double offsetY = 0.0;
	int parentScopeIdx = -1; // -1 = root comp, >= 0 = assets[idx]
	int parentLayerInd = -1; // -1 = independent center layer
	TextAnimKind anim = TextAnimKind::None;
	QString layerName;
};

enum class VectorShapeKind {
	Circle,
	RoundedRect,
	Star,
	Heart,
	Diamond,
	Ring,
};

enum class LayerMotionKind {
	Pulse,
	Spin,
	Bounce,
	FloatY,
	PopIn,
	Shake,
};

enum class ColorPresetKind {
	Accent,
	GoldWarm,
	CyberCyan,
	CrimsonNeon,
	EmeraldMint,
	VioletGlow,
	Monochrome,
};

enum class EmojiTemplateKind {
	TextBadge,
	CyberEmblem,
	Katana,
	Shield,
	Crown,
	PulseRing,
};

// Serialization / compression
[[nodiscard]] QByteArray UnpackTgsBytes(const QByteArray &bytes);
[[nodiscard]] bool ParseTgsJson(
	const QByteArray &bytes,
	QJsonObject *outRoot,
	QString *outError = nullptr);
[[nodiscard]] QByteArray PackJsonToTgs(
	const QJsonObject &root,
	bool compactPrecision = true);
[[nodiscard]] QByteArray ExportCompactJsonBytes(
	const QJsonObject &root,
	bool pretty = false);

// Inspection
[[nodiscard]] LottieMeta InspectDocument(const QJsonObject &root);
[[nodiscard]] std::vector<ColorSwatch> ExtractPalette(
	const QJsonObject &root,
	int scopeIdx = -2,
	int layerArrayIdx = -1);
[[nodiscard]] LayerTransformState ReadLayerTransform(
	const QJsonObject &root,
	int scopeIdx,
	int layerArrayIdx);

// Layer editing (returns false if indices invalid)
bool SetLayerHidden(QJsonObject &root, int scopeIdx, int layerArrayIdx, bool hidden);
bool ToggleSoloLayer(QJsonObject &root, int scopeIdx, int layerArrayIdx);
bool SetLayerTiming(QJsonObject &root, int scopeIdx, int layerArrayIdx, double ip, double op);
bool MoveLayerOrder(QJsonObject &root, int scopeIdx, int layerArrayIdx, int delta);
bool DuplicateLayer(QJsonObject &root, int scopeIdx, int layerArrayIdx);
bool DeleteLayer(QJsonObject &root, int scopeIdx, int layerArrayIdx);
bool ApplyLayerTransformDelta(
	QJsonObject &root,
	int scopeIdx,
	int layerArrayIdx,
	double dx,
	double dy,
	double scaleFactor,
	double rotationDelta,
	double opacityScale);

// Recoloring (scopeIdx == -2 targets entire document)
enum class ColorChannelFilter {
	All,
	FillOnly,
	StrokeOnly,
};

int ReplaceColor(
	QJsonObject &root,
	QRgb targetRgb,
	const QColor &replacement,
	ColorChannelFilter filter = ColorChannelFilter::All,
	int scopeIdx = -2,
	int layerArrayIdx = -1,
	int tolerance = 26);

int ShiftDocumentHsv(
	QJsonObject &root,
	double hueDeltaDegrees,
	double satScale = 1.0,
	double valScale = 1.0,
	bool tintNeutrals = false,
	ColorChannelFilter filter = ColorChannelFilter::All,
	int scopeIdx = -2,
	int layerArrayIdx = -1);

int ShiftDocumentHue(QJsonObject &root, double hueDeltaDegrees);
int RecolorToAccent(
	QJsonObject &root,
	const QColor &accentColor,
	int scopeIdx = -2,
	int layerArrayIdx = -1);
int ApplyColorPreset(
	QJsonObject &root,
	ColorPresetKind preset,
	const QColor &accentColor,
	ColorChannelFilter filter = ColorChannelFilter::All,
	int scopeIdx = -2,
	int layerArrayIdx = -1);
int ScaleStrokeWidths(
	QJsonObject &root,
	double scaleFactor,
	int scopeIdx = -2,
	int layerArrayIdx = -1);

// Native Qt glyph vectorization -> Lottie cubic Bezier shapes attached to target parent layer
bool AddVectorTextLayer(QJsonObject &root, const TextOverlaySpec &spec);

// Full Lottie Creator layer helpers (shapes, flip, center, keyframe motion, Telegram .tgs normalizer)
bool FlipLayer(QJsonObject &root, int scopeIdx, int layerArrayIdx, bool horizontal, bool vertical);
bool CenterLayerInComp(QJsonObject &root, int scopeIdx, int layerArrayIdx);
bool SetLayerParent(QJsonObject &root, int scopeIdx, int layerArrayIdx, int parentInd);
bool AddVectorShapeLayer(
	QJsonObject &root,
	VectorShapeKind kind,
	const QColor &fillColor,
	const QColor &strokeColor,
	double strokeWidth = 4.0,
	double sizePx = 150.0);
bool ApplyLayerMotionPreset(
	QJsonObject &root,
	int scopeIdx,
	int layerArrayIdx,
	LayerMotionKind kind);
void EnsureWorkspace1024(QJsonObject &root);
[[nodiscard]] QJsonObject EnsureValidTelegramTgsDoc(const QJsonObject &root);

// Procedural crisp vector emoji presets ready for further Studio customization
[[nodiscard]] QJsonObject BuildTemplateEmojiDoc(
	EmojiTemplateKind kind,
	const QColor &primary,
	const QColor &secondary,
	const QString &label = QString());

// Effects (userbot parity + speed control)
void ApplyShimmerEffect(
	QJsonObject &root,
	const QColor &primary,
	const QColor &secondary,
	int scopeIdx = -2,
	int layerArrayIdx = -1);
void ApplyGlitchEffect(QJsonObject &root, double intensity = 10.0);
void ApplyHologramEffect(QJsonObject &root, int scopeIdx = -2, int layerArrayIdx = -1);
void ApplyMetalEffect(QJsonObject &root, int scopeIdx = -2, int layerArrayIdx = -1);
void ApplyPixelateEffect(
	QJsonObject &root,
	int gridStep = 16,
	int scopeIdx = -2,
	int layerArrayIdx = -1);
void RetimeSpeed(QJsonObject &root, double speedMultiplier);

// Interactive canvas hit-testing & isolated single-layer preview
struct LayerHitCandidate {
	int scopeIdx = -1;
	int arrayIndex = -1;
	int ind = -1;
	QString name;
	int parentPrecompArrayIdx = -1;
};

[[nodiscard]] std::vector<LayerHitCandidate> CollectHitCandidates(
	const QJsonObject &root);

[[nodiscard]] QJsonObject BuildIsolatedLayerJson(
	const QJsonObject &root,
	int scopeIdx,
	int layerArrayIdx,
	bool revealIfHidden = false);

} // namespace Xenongram::LottieEdit
