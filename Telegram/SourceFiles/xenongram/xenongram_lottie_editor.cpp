/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_lottie_editor.h"

#include "xenongram/rust_core/xenongram_rust.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonValue>
#include <QtGui/QFontMetricsF>
#include <QtGui/QPainterPath>
#include <QtGui/QTransform>

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <set>

namespace Xenongram::LottieEdit {
namespace {

constexpr auto kMaxUnpackedBytes = 4 * 1024 * 1024;

[[nodiscard]] double Round3(double v) {
	return xg_lottie_round3(v);
}

[[nodiscard]] QJsonValue RoundJsonValue(const QJsonValue &val) {
	if (val.isDouble()) {
		return Round3(val.toDouble());
	}
	if (val.isArray()) {
		QJsonArray out;
		for (const auto &el : val.toArray()) {
			out.append(RoundJsonValue(el));
		}
		return out;
	}
	if (val.isObject()) {
		QJsonObject out;
		const auto obj = val.toObject();
		for (auto it = obj.begin(); it != obj.end(); ++it) {
			out.insert(it.key(), RoundJsonValue(it.value()));
		}
		return out;
	}
	return val;
}

[[nodiscard]] QJsonArray MakeRgbArray(const QColor &c) {
	double rgb[3] = { 0.0, 0.0, 0.0 };
	xg_lottie_argb_to_norm_rgb(uint32_t(c.rgba()), rgb);
	QJsonArray arr;
	arr.append(rgb[0]);
	arr.append(rgb[1]);
	arr.append(rgb[2]);
	arr.append(1);
	return arr;
}

[[nodiscard]] QJsonArray MakeVec2(double x, double y) {
	QJsonArray arr;
	arr.append(Round3(x));
	arr.append(Round3(y));
	return arr;
}

[[nodiscard]] QJsonObject MakeStaticProp(const QJsonValue &k) {
	QJsonObject o;
	o.insert(QStringLiteral("a"), 0);
	o.insert(QStringLiteral("k"), k);
	return o;
}

[[nodiscard]] bool ReadColorArr(const QJsonArray &arr, QColor *out) {
	if (arr.size() < 3) {
		return false;
	}
	const uint32_t argb = xg_lottie_norm_rgb_to_argb(
		arr[0].toDouble(),
		arr[1].toDouble(),
		arr[2].toDouble());
	if (out) {
		*out = QColor::fromRgba(QRgb(argb));
	}
	return true;
}

[[nodiscard]] QColor QuantizeColorBucket(const QColor &c) {
	return QColor(c.red(), c.green(), c.blue());
}

[[nodiscard]] int NextUniqueLayerInd(const QJsonObject &root) {
	int maxInd = 0;
	const auto scan = [&](const QJsonArray &arr) {
		for (const auto &v : arr) {
			if (v.isObject()) {
				maxInd = std::max(maxInd, v.toObject().value(QStringLiteral("ind")).toInt(0));
			}
		}
	};
	scan(root.value(QStringLiteral("layers")).toArray());
	const auto assets = root.value(QStringLiteral("assets")).toArray();
	for (const auto &a : assets) {
		if (a.isObject()) {
			scan(a.toObject().value(QStringLiteral("layers")).toArray());
		}
	}
	return maxInd + 1;
}

template <typename FnScope>
void VisitLayerScopes(QJsonObject &root, int scopeFilter, FnScope &&visitor) {
	if (scopeFilter == -2 || scopeFilter == -1) {
		QJsonArray layers = root.value(QStringLiteral("layers")).toArray();
		if (visitor(-1, layers)) {
			root.insert(QStringLiteral("layers"), layers);
		}
	}
	if (scopeFilter == -2 || scopeFilter >= 0) {
		QJsonArray assets = root.value(QStringLiteral("assets")).toArray();
		bool assetsDirty = false;
		for (int i = 0; i < assets.size(); ++i) {
			if (scopeFilter >= 0 && i != scopeFilter) {
				continue;
			}
			QJsonObject asset = assets[i].toObject();
			if (!asset.contains(QStringLiteral("layers"))) {
				continue;
			}
			QJsonArray sub = asset.value(QStringLiteral("layers")).toArray();
			if (visitor(i, sub)) {
				asset.insert(QStringLiteral("layers"), sub);
				assets[i] = asset;
				assetsDirty = true;
			}
		}
		if (assetsDirty) {
			root.insert(QStringLiteral("assets"), assets);
		}
	}
}

void ShiftAnimatableVector(QJsonObject &prop, int idx, double delta, bool multiply) {
	if (prop.isEmpty()) {
		return;
	}
	if (prop.value(QStringLiteral("s")).toBool(false) && (idx == 0 || idx == 1)) {
		const QString subKey = (idx == 0) ? QStringLiteral("x") : QStringLiteral("y");
		QJsonObject sub = prop.value(subKey).toObject();
		if (sub.isEmpty()) {
			sub = MakeStaticProp(0.0);
		}
		ShiftAnimatableVector(sub, 0, delta, multiply);
		prop.insert(subKey, sub);
		return;
	}
	const int animated = prop.value(QStringLiteral("a")).toInt(0);
	auto applyScalar = [&](double v) {
		return Round3(multiply ? (v * delta) : (v + delta));
	};
	auto transformJsonArray = [&](QJsonArray &arr, bool mulFlag) {
		if (idx < 0 || idx >= arr.size() || !arr[idx].isDouble()) {
			return false;
		}
		std::vector<double> vals;
		vals.reserve(size_t(arr.size()));
		for (int j = 0; j < arr.size(); ++j) {
			vals.push_back(arr[j].toDouble());
		}
		if (!xg_lottie_transform_vec_f64(vals.data(), vals.size(), size_t(idx), delta, mulFlag)) {
			return false;
		}
		arr[idx] = vals[size_t(idx)];
		return true;
	};
	if (animated == 0) {
		QJsonValue k = prop.value(QStringLiteral("k"));
		if (k.isDouble() && idx == 0) {
			prop.insert(QStringLiteral("k"), applyScalar(k.toDouble()));
		} else if (k.isArray()) {
			QJsonArray arr = k.toArray();
			if (transformJsonArray(arr, multiply)) {
				prop.insert(QStringLiteral("k"), arr);
			}
		}
	} else {
		QJsonArray kArr = prop.value(QStringLiteral("k")).toArray();
		for (int i = 0; i < kArr.size(); ++i) {
			QJsonObject kf = kArr[i].toObject();
			if (kf.isEmpty()) {
				continue;
			}
			for (const QLatin1String key : { QLatin1String("s"), QLatin1String("e") }) {
				if (!kf.contains(key)) {
					continue;
				}
				QJsonValue kv = kf.value(key);
				if (kv.isDouble() && idx == 0) {
					kf.insert(key, applyScalar(kv.toDouble()));
				} else if (kv.isArray()) {
					QJsonArray arr = kv.toArray();
					if (transformJsonArray(arr, multiply)) {
						kf.insert(key, arr);
					}
				}
			}
			if (multiply) {
				for (const QLatin1String tKey : { QLatin1String("to"), QLatin1String("ti") }) {
					if (!kf.contains(tKey)) {
						continue;
					}
					QJsonArray arr = kf.value(tKey).toArray();
					if (transformJsonArray(arr, true)) {
						kf.insert(tKey, arr);
					}
				}
			}
			kArr[i] = kf;
		}
		prop.insert(QStringLiteral("k"), kArr);
	}
}

struct ColorVisitContext {
	std::map<QRgb, ColorSwatch> *palette = nullptr;
	ColorChannelFilter filter = ColorChannelFilter::All;
	QRgb targetRgb = 0;
	QColor replacement;
	int tolerance = 26;
	std::function<QColor(const QColor &)> transformFn;
	bool replace = false;
	int changed = 0;
};

[[nodiscard]] bool ColorMatchesTarget(const QColor &c, QRgb targetRgb, int tolerance) {
	const int dr = std::abs(c.red() - qRed(targetRgb));
	const int dg = std::abs(c.green() - qGreen(targetRgb));
	const int db = std::abs(c.blue() - qBlue(targetRgb));
	const int tol = std::max(0, tolerance);
	return (dr <= tol && dg <= tol && db <= tol);
}

void RecordOrReplaceRgbArray(
		QJsonArray &arr,
		ColorVisitContext &ctx,
		bool isStroke,
		bool isGradient) {
	QColor c;
	if (!ReadColorArr(arr, &c)) {
		return;
	}
	if (ctx.palette) {
		auto &entry = (*ctx.palette)[QuantizeColorBucket(c).rgb()];
		entry.rgb = QuantizeColorBucket(c).rgb();
		entry.color = QuantizeColorBucket(c);
		entry.occurrences += 1;
		if (isStroke) {
			entry.inStroke = true;
		} else {
			entry.inFill = true;
		}
		if (isGradient) {
			entry.inGradient = true;
		}
	}
	if (ctx.replace) {
		QColor outCol;
		if (ctx.transformFn) {
			outCol = ctx.transformFn(c);
		} else if (ColorMatchesTarget(c, ctx.targetRgb, ctx.tolerance)) {
			outCol = ctx.replacement;
		}
		if (outCol.isValid() && outCol.rgb() != c.rgb()) {
			arr[0] = Round3(outCol.redF());
			arr[1] = Round3(outCol.greenF());
			arr[2] = Round3(outCol.blueF());
			++ctx.changed;
		}
	}
}

void ProcessGradientStops(
		QJsonArray &stops,
		int colorStopCount,
		ColorVisitContext &ctx,
		bool isStroke) {
	const int count = (colorStopCount > 0)
		? std::min(colorStopCount, int(stops.size() / 4))
		: (stops.size() / 4);
	for (int i = 0; i < count; ++i) {
		const int base = i * 4;
		if (base + 3 >= stops.size()) {
			break;
		}
		QJsonArray tuple;
		tuple.append(stops[base + 1]);
		tuple.append(stops[base + 2]);
		tuple.append(stops[base + 3]);
		RecordOrReplaceRgbArray(tuple, ctx, isStroke, true);
		if (ctx.replace) {
			stops[base + 1] = tuple[0];
			stops[base + 2] = tuple[1];
			stops[base + 3] = tuple[2];
		}
	}
}

void ProcessColorProperty(QJsonObject &prop, ColorVisitContext &ctx, bool isStroke) {
	const int animated = prop.value(QStringLiteral("a")).toInt(0);
	if (animated == 0) {
		QJsonArray arr = prop.value(QStringLiteral("k")).toArray();
		RecordOrReplaceRgbArray(arr, ctx, isStroke, false);
		if (ctx.replace) {
			prop.insert(QStringLiteral("k"), arr);
		}
	} else {
		QJsonArray kArr = prop.value(QStringLiteral("k")).toArray();
		for (int i = 0; i < kArr.size(); ++i) {
			QJsonObject kf = kArr[i].toObject();
			for (const QLatin1String key : { QLatin1String("s"), QLatin1String("e") }) {
				if (kf.value(key).isArray()) {
					QJsonArray arr = kf.value(key).toArray();
					RecordOrReplaceRgbArray(arr, ctx, isStroke, false);
					if (ctx.replace) {
						kf.insert(key, arr);
					}
				}
			}
			kArr[i] = kf;
		}
		if (ctx.replace) {
			prop.insert(QStringLiteral("k"), kArr);
		}
	}
}

void VisitShapesTree(QJsonArray &shapes, ColorVisitContext &ctx) {
	for (int i = 0; i < shapes.size(); ++i) {
		QJsonObject sh = shapes[i].toObject();
		const QString ty = sh.value(QStringLiteral("ty")).toString();
		if (ty == QStringLiteral("gr") && sh.contains(QStringLiteral("it"))) {
			QJsonArray sub = sh.value(QStringLiteral("it")).toArray();
			VisitShapesTree(sub, ctx);
			if (ctx.replace) {
				sh.insert(QStringLiteral("it"), sub);
				shapes[i] = sh;
			}
		} else if (ty == QStringLiteral("fl") || ty == QStringLiteral("st")) {
			const bool isStroke = (ty == QStringLiteral("st"));
			const bool allowed = (ctx.filter == ColorChannelFilter::All)
				|| (ctx.filter == ColorChannelFilter::FillOnly && !isStroke)
				|| (ctx.filter == ColorChannelFilter::StrokeOnly && isStroke);
			if (allowed && sh.value(QStringLiteral("c")).isObject()) {
				QJsonObject cObj = sh.value(QStringLiteral("c")).toObject();
				ProcessColorProperty(cObj, ctx, isStroke);
				if (ctx.replace) {
					sh.insert(QStringLiteral("c"), cObj);
					shapes[i] = sh;
				}
			}
		} else if (ty == QStringLiteral("gf") || ty == QStringLiteral("gs")) {
			const bool isStroke = (ty == QStringLiteral("gs"));
			const bool allowed = (ctx.filter == ColorChannelFilter::All)
				|| (ctx.filter == ColorChannelFilter::FillOnly && !isStroke)
				|| (ctx.filter == ColorChannelFilter::StrokeOnly && isStroke);
			if (allowed && sh.value(QStringLiteral("g")).isObject()) {
				QJsonObject gObj = sh.value(QStringLiteral("g")).toObject();
				const int pCount = gObj.value(QStringLiteral("p")).toInt(0);
				QJsonObject kObj = gObj.value(QStringLiteral("k")).toObject();
				if (kObj.value(QStringLiteral("a")).toInt(0) == 0) {
					QJsonArray stops = kObj.value(QStringLiteral("k")).toArray();
					ProcessGradientStops(stops, pCount, ctx, isStroke);
					if (ctx.replace) {
						kObj.insert(QStringLiteral("k"), stops);
					}
				} else {
					QJsonArray kfs = kObj.value(QStringLiteral("k")).toArray();
					for (int k = 0; k < kfs.size(); ++k) {
						QJsonObject kf = kfs[k].toObject();
						for (const QLatin1String key : { QLatin1String("s"), QLatin1String("e") }) {
							if (kf.value(key).isArray()) {
								QJsonArray stops = kf.value(key).toArray();
								ProcessGradientStops(stops, pCount, ctx, isStroke);
								if (ctx.replace) {
									kf.insert(key, stops);
								}
							}
						}
						kfs[k] = kf;
					}
					if (ctx.replace) {
						kObj.insert(QStringLiteral("k"), kfs);
					}
				}
				if (ctx.replace) {
					gObj.insert(QStringLiteral("k"), kObj);
					sh.insert(QStringLiteral("g"), gObj);
					shapes[i] = sh;
				}
			}
		}
	}
}

void VisitLayerForColors(QJsonObject &layer, ColorVisitContext &ctx) {
	if (layer.contains(QStringLiteral("shapes"))) {
		QJsonArray shapes = layer.value(QStringLiteral("shapes")).toArray();
		VisitShapesTree(shapes, ctx);
		if (ctx.replace) {
			layer.insert(QStringLiteral("shapes"), shapes);
		}
	}
	if (ctx.filter != ColorChannelFilter::StrokeOnly
		&& layer.value(QStringLiteral("ty")).toInt() == 1
		&& layer.contains(QStringLiteral("sc"))) {
		const QColor solid(layer.value(QStringLiteral("sc")).toString());
		if (solid.isValid()) {
			if (ctx.palette) {
				auto &entry = (*ctx.palette)[QuantizeColorBucket(solid).rgb()];
				entry.rgb = QuantizeColorBucket(solid).rgb();
				entry.color = QuantizeColorBucket(solid);
				entry.occurrences += 1;
				entry.inFill = true;
			}
			if (ctx.replace) {
				QColor outCol;
				if (ctx.transformFn) {
					outCol = ctx.transformFn(solid);
				} else if (ColorMatchesTarget(solid, ctx.targetRgb, ctx.tolerance)) {
					outCol = ctx.replacement;
				}
				if (outCol.isValid() && outCol.rgb() != solid.rgb()) {
					layer.insert(
						QStringLiteral("sc"),
						outCol.name(QColor::HexRgb));
					++ctx.changed;
				}
			}
		}
	}
}

[[nodiscard]] QJsonObject BuildLottieShapeFromSubpath(
		const std::vector<QPointF> &pts,
		const std::vector<QPointF> &inTangents,
		const std::vector<QPointF> &outTangents,
		bool closed,
		const QString &name) {
	QJsonArray vArr, iArr, oArr;
	for (size_t k = 0; k < pts.size(); ++k) {
		vArr.append(MakeVec2(pts[k].x(), pts[k].y()));
		iArr.append(MakeVec2(inTangents[k].x(), inTangents[k].y()));
		oArr.append(MakeVec2(outTangents[k].x(), outTangents[k].y()));
	}
	QJsonObject ksVal;
	ksVal.insert(QStringLiteral("c"), closed);
	ksVal.insert(QStringLiteral("v"), vArr);
	ksVal.insert(QStringLiteral("i"), iArr);
	ksVal.insert(QStringLiteral("o"), oArr);

	QJsonObject sh;
	sh.insert(QStringLiteral("ty"), QStringLiteral("sh"));
	sh.insert(QStringLiteral("nm"), name);
	sh.insert(QStringLiteral("ks"), MakeStaticProp(ksVal));
	sh.insert(QStringLiteral("d"), 1);
	return sh;
}

[[nodiscard]] QJsonArray VectorizeTextPathToShapes(
		const QPainterPath &rawPath,
		const QPointF &centerOffset) {
	QJsonArray items;
	const int n = rawPath.elementCount();
	if (n <= 0) {
		return items;
	}

	std::vector<QPointF> pts;
	std::vector<QPointF> inT;
	std::vector<QPointF> outT;
	int contourIndex = 0;

	const auto flushContour = [&] {
		if (pts.size() < 2) {
			pts.clear();
			inT.clear();
			outT.clear();
			return;
		}
		bool closed = false;
		if ((pts.front() - pts.back()).manhattanLength() < 0.05) {
			// Merge closing vertex tangents onto vertex 0 cleanly like Lottie closed paths.
			inT[0] = inT.back();
			pts.pop_back();
			inT.pop_back();
			outT.pop_back();
			closed = true;
		} else {
			closed = true;
		}
		if (pts.size() >= 2) {
			items.append(BuildLottieShapeFromSubpath(
				pts,
				inT,
				outT,
				closed,
				QStringLiteral("Glyph_%1").arg(++contourIndex)));
		}
		pts.clear();
		inT.clear();
		outT.clear();
	};

	for (int idx = 0; idx < n; ++idx) {
		const auto el = rawPath.elementAt(idx);
		const QPointF pt(el.x - centerOffset.x(), el.y - centerOffset.y());
		switch (el.type) {
		case QPainterPath::MoveToElement:
			flushContour();
			pts.push_back(pt);
			inT.emplace_back(0.0, 0.0);
			outT.emplace_back(0.0, 0.0);
			break;
		case QPainterPath::LineToElement:
			pts.push_back(pt);
			inT.emplace_back(0.0, 0.0);
			outT.emplace_back(0.0, 0.0);
			break;
		case QPainterPath::CurveToElement: {
			if (idx + 2 < n && !pts.empty()) {
				const auto elC2 = rawPath.elementAt(idx + 1);
				const auto elEnd = rawPath.elementAt(idx + 2);
				const QPointF c1 = pt;
				const QPointF c2(elC2.x - centerOffset.x(), elC2.y - centerOffset.y());
				const QPointF end(elEnd.x - centerOffset.x(), elEnd.y - centerOffset.y());
				outT.back() = c1 - pts.back();
				pts.push_back(end);
				inT.push_back(c2 - end);
				outT.emplace_back(0.0, 0.0);
				idx += 2;
			}
			break;
		}
		case QPainterPath::CurveToDataElement:
			break;
		}
	}
	flushContour();
	return items;
}

void RetimeShapeProp(QJsonValue &v, double speedMult) {
	if (v.isArray()) {
		QJsonArray arr = v.toArray();
		for (int i = 0; i < arr.size(); ++i) {
			QJsonValue el = arr[i];
			RetimeShapeProp(el, speedMult);
			arr[i] = el;
		}
		v = arr;
	} else if (v.isObject()) {
		QJsonObject obj = v.toObject();
		if (obj.contains(QStringLiteral("a")) && obj.value(QStringLiteral("a")).toInt(0) == 1
			&& obj.value(QStringLiteral("k")).isArray()) {
			QJsonArray kfs = obj.value(QStringLiteral("k")).toArray();
			for (int i = 0; i < kfs.size(); ++i) {
				QJsonObject kf = kfs[i].toObject();
				if (kf.contains(QStringLiteral("t"))) {
					kf.insert(QStringLiteral("t"), Round3(kf.value(QStringLiteral("t")).toDouble() / speedMult));
					kfs[i] = kf;
				}
			}
			obj.insert(QStringLiteral("k"), kfs);
		}
		for (auto it = obj.begin(); it != obj.end(); ++it) {
			if (it.key() != QStringLiteral("k") || it.value().isObject()) {
				QJsonValue child = it.value();
				RetimeShapeProp(child, speedMult);
				it.value() = child;
			}
		}
		v = obj;
	}
}

void PixelateShapes(QJsonArray &shapes, int gridStep) {
	const double step = std::max(2, gridStep);
	const auto quantize = [step](double x) {
		return Round3(std::round(x / step) * step);
	};
	for (int i = 0; i < shapes.size(); ++i) {
		QJsonObject sh = shapes[i].toObject();
		const QString ty = sh.value(QStringLiteral("ty")).toString();
		if (ty == QStringLiteral("gr") && sh.contains(QStringLiteral("it"))) {
			QJsonArray sub = sh.value(QStringLiteral("it")).toArray();
			PixelateShapes(sub, gridStep);
			sh.insert(QStringLiteral("it"), sub);
			shapes[i] = sh;
		} else if (ty == QStringLiteral("sh") && sh.value(QStringLiteral("ks")).isObject()) {
			QJsonObject ks = sh.value(QStringLiteral("ks")).toObject();
			const auto quantShapeObj = [&](QJsonObject pathObj) {
				QJsonArray vArr = pathObj.value(QStringLiteral("v")).toArray();
				QJsonArray iArr;
				QJsonArray oArr;
				for (int j = 0; j < vArr.size(); ++j) {
					QJsonArray pt = vArr[j].toArray();
					if (pt.size() >= 2) {
						pt[0] = quantize(pt[0].toDouble());
						pt[1] = quantize(pt[1].toDouble());
						vArr[j] = pt;
					}
					iArr.append(MakeVec2(0.0, 0.0));
					oArr.append(MakeVec2(0.0, 0.0));
				}
				pathObj.insert(QStringLiteral("v"), vArr);
				pathObj.insert(QStringLiteral("i"), iArr);
				pathObj.insert(QStringLiteral("o"), oArr);
				return pathObj;
			};
			if (ks.value(QStringLiteral("a")).toInt(0) == 0 && ks.value(QStringLiteral("k")).isObject()) {
				ks.insert(QStringLiteral("k"), quantShapeObj(ks.value(QStringLiteral("k")).toObject()));
			} else if (ks.value(QStringLiteral("k")).isArray()) {
				QJsonArray kfs = ks.value(QStringLiteral("k")).toArray();
				for (int k = 0; k < kfs.size(); ++k) {
					QJsonObject kf = kfs[k].toObject();
					if (kf.value(QStringLiteral("s")).isArray()) {
						QJsonArray sArr = kf.value(QStringLiteral("s")).toArray();
						if (!sArr.isEmpty() && sArr[0].isObject()) {
							sArr[0] = quantShapeObj(sArr[0].toObject());
							kf.insert(QStringLiteral("s"), sArr);
						}
					}
					if (kf.value(QStringLiteral("e")).isArray()) {
						QJsonArray eArr = kf.value(QStringLiteral("e")).toArray();
						if (!eArr.isEmpty() && eArr[0].isObject()) {
							eArr[0] = quantShapeObj(eArr[0].toObject());
							kf.insert(QStringLiteral("e"), eArr);
						}
					}
					kfs[k] = kf;
				}
				ks.insert(QStringLiteral("k"), kfs);
			}
			sh.insert(QStringLiteral("ks"), ks);
			shapes[i] = sh;
		}
	}
}

void ApplyHologramShapes(QJsonArray &shapes, double ip, double op) {
	const std::array<QColor, 6> rainbow = {
		QColor::fromHsv(0, 220, 255),
		QColor::fromHsv(60, 220, 255),
		QColor::fromHsv(120, 220, 255),
		QColor::fromHsv(180, 220, 255),
		QColor::fromHsv(240, 220, 255),
		QColor::fromHsv(300, 220, 255),
	};
	const double span = std::max(6.0, op - ip);
	for (int i = 0; i < shapes.size(); ++i) {
		QJsonObject sh = shapes[i].toObject();
		const QString ty = sh.value(QStringLiteral("ty")).toString();
		if (ty == QStringLiteral("gr") && sh.contains(QStringLiteral("it"))) {
			QJsonArray sub = sh.value(QStringLiteral("it")).toArray();
			ApplyHologramShapes(sub, ip, op);
			sh.insert(QStringLiteral("it"), sub);
			shapes[i] = sh;
		} else if (ty == QStringLiteral("fl") || ty == QStringLiteral("st")) {
			QJsonArray kfs;
			for (size_t s = 0; s < rainbow.size(); ++s) {
				const size_t next = (s + 1) % rainbow.size();
				QJsonObject kf;
				kf.insert(QStringLiteral("t"), Round3(ip + span * double(s) / double(rainbow.size())));
				kf.insert(QStringLiteral("s"), MakeRgbArray(rainbow[s]));
				kf.insert(QStringLiteral("e"), MakeRgbArray(rainbow[next]));
				kfs.append(kf);
			}
			QJsonObject endKf;
			endKf.insert(QStringLiteral("t"), Round3(op));
			kfs.append(endKf);
			QJsonObject cObj;
			cObj.insert(QStringLiteral("a"), 1);
			cObj.insert(QStringLiteral("k"), kfs);
			sh.insert(QStringLiteral("c"), cObj);
			shapes[i] = sh;
		}
	}
}

void ApplyMetalShapes(QJsonArray &shapes, double ip, double op) {
	const double span = std::max(6.0, op - ip);
	const auto makeStopArray = [](const QColor &a, const QColor &b, const QColor &c) {
		QJsonArray arr;
		arr.append(0);
		arr.append(Round3(a.redF()));
		arr.append(Round3(a.greenF()));
		arr.append(Round3(a.blueF()));
		arr.append(0.5);
		arr.append(Round3(b.redF()));
		arr.append(Round3(b.greenF()));
		arr.append(Round3(b.blueF()));
		arr.append(1);
		arr.append(Round3(c.redF()));
		arr.append(Round3(c.greenF()));
		arr.append(Round3(c.blueF()));
		return arr;
	};
	for (int i = 0; i < shapes.size(); ++i) {
		QJsonObject sh = shapes[i].toObject();
		const QString ty = sh.value(QStringLiteral("ty")).toString();
		if (ty == QStringLiteral("gr") && sh.contains(QStringLiteral("it"))) {
			QJsonArray sub = sh.value(QStringLiteral("it")).toArray();
			ApplyMetalShapes(sub, ip, op);
			sh.insert(QStringLiteral("it"), sub);
			shapes[i] = sh;
		} else if (ty == QStringLiteral("fl")) {
			QJsonObject gf;
			gf.insert(QStringLiteral("ty"), QStringLiteral("gf"));
			gf.insert(QStringLiteral("nm"), QStringLiteral("MetalFill"));
			gf.insert(QStringLiteral("t"), 1);
			gf.insert(QStringLiteral("o"), sh.value(QStringLiteral("o")).isObject()
				? sh.value(QStringLiteral("o"))
				: QJsonValue(MakeStaticProp(100)));
			gf.insert(QStringLiteral("r"), sh.value(QStringLiteral("r")).toInt(1));

			QJsonArray sKfs;
			QJsonObject s1;
			s1.insert(QStringLiteral("t"), Round3(ip));
			s1.insert(QStringLiteral("s"), MakeVec2(-180, -180));
			s1.insert(QStringLiteral("e"), MakeVec2(180, 180));
			sKfs.append(s1);
			QJsonObject s2;
			s2.insert(QStringLiteral("t"), Round3(ip + span * 0.5));
			s2.insert(QStringLiteral("s"), MakeVec2(180, 180));
			s2.insert(QStringLiteral("e"), MakeVec2(-180, -180));
			sKfs.append(s2);
			QJsonObject s3;
			s3.insert(QStringLiteral("t"), Round3(op));
			sKfs.append(s3);
			QJsonObject sProp;
			sProp.insert(QStringLiteral("a"), 1);
			sProp.insert(QStringLiteral("k"), sKfs);
			gf.insert(QStringLiteral("s"), sProp);
			gf.insert(QStringLiteral("e"), MakeStaticProp(MakeVec2(180, -120)));

			QJsonObject g;
			g.insert(QStringLiteral("p"), 3);
			g.insert(QStringLiteral("k"), MakeStaticProp(makeStopArray(
				QColor(82, 88, 102),
				QColor(238, 242, 250),
				QColor(110, 118, 134))));
			gf.insert(QStringLiteral("g"), g);
			shapes[i] = gf;
		}
	}
}

} // namespace

QByteArray UnpackTgsBytes(const QByteArray &bytes) {
	if (bytes.isEmpty()) {
		return {};
	}
	// If already plain JSON (not gzip magic 0x1F 0x8B), return directly.
	if (!xg_lottie_is_gzip(
			reinterpret_cast<const uint8_t*>(bytes.constData()),
			size_t(bytes.size()))) {
		return bytes;
	}
	z_stream zs{};
	zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(bytes.constData()));
	zs.avail_in = uInt(bytes.size());
	if (inflateInit2(&zs, 15 + 32) != Z_OK) {
		return {};
	}
	QByteArray out;
	char buf[16384];
	int ret = Z_OK;
	while (ret == Z_OK) {
		zs.next_out = reinterpret_cast<Bytef*>(buf);
		zs.avail_out = sizeof(buf);
		ret = inflate(&zs, Z_NO_FLUSH);
		const int produced = int(sizeof(buf) - zs.avail_out);
		if (produced > 0) {
			if (out.size() + produced > kMaxUnpackedBytes) {
				inflateEnd(&zs);
				return {};
			}
			out.append(buf, produced);
		}
	}
	inflateEnd(&zs);
	return (ret == Z_STREAM_END) ? out : QByteArray();
}

bool ParseTgsJson(
		const QByteArray &bytes,
		QJsonObject *outRoot,
		QString *outError) {
	if (bytes.isEmpty()) {
		if (outError) {
			*outError = QStringLiteral("Пустые данные .tgs");
		}
		return false;
	}
	const QByteArray rawJson = UnpackTgsBytes(bytes);
	if (rawJson.isEmpty()) {
		if (outError) {
			*outError = QStringLiteral("Не удалось распаковать GZIP (.tgs)");
		}
		return false;
	}
	QJsonParseError err{};
	const auto doc = QJsonDocument::fromJson(rawJson, &err);
	if (err.error != QJsonParseError::NoError || !doc.isObject()) {
		if (outError) {
			*outError = QStringLiteral("Некорректный JSON Lottie: %1").arg(err.errorString());
		}
		return false;
	}
	if (outRoot) {
		*outRoot = doc.object();
	}
	return true;
}

QByteArray CompressJsonGzip(const QJsonObject &obj) {
	const QByteArray json = QJsonDocument(obj).toJson(QJsonDocument::Compact);
	if (json.isEmpty()) {
		return {};
	}
	z_stream zs{};
	if (deflateInit2(
			&zs,
			Z_BEST_COMPRESSION,
			Z_DEFLATED,
			15 + 16,
			8,
			Z_DEFAULT_STRATEGY) != Z_OK) {
		return {};
	}
	zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(json.constData()));
	zs.avail_in = uInt(json.size());

	QByteArray out;
	out.reserve(json.size() / 2);
	char buf[16384];
	int ret = Z_OK;
	while (ret == Z_OK) {
		zs.next_out = reinterpret_cast<Bytef*>(buf);
		zs.avail_out = sizeof(buf);
		ret = deflate(&zs, Z_FINISH);
		const int produced = int(sizeof(buf) - zs.avail_out);
		if (produced > 0) {
			out.append(buf, produced);
		}
	}
	deflateEnd(&zs);
	return (ret == Z_STREAM_END) ? out : QByteArray();
}

void StripNonEssentialForSize(QJsonValue &val) {
	if (val.isArray()) {
		QJsonArray arr = val.toArray();
		for (int i = 0; i < arr.size(); ++i) {
			QJsonValue el = arr[i];
			StripNonEssentialForSize(el);
			arr[i] = el;
		}
		val = arr;
	} else if (val.isObject()) {
		QJsonObject obj = val.toObject();
		obj.remove(QStringLiteral("nm"));
		obj.remove(QStringLiteral("mn"));
		for (auto it = obj.begin(); it != obj.end(); ++it) {
			QJsonValue v = it.value();
			StripNonEssentialForSize(v);
			obj.insert(it.key(), v);
		}
		val = obj;
	} else if (val.isDouble()) {
		const double r = std::round(val.toDouble() * 100.0) / 100.0;
		val = (r == -0.0) ? 0.0 : r;
	}
}

QByteArray PackJsonToTgs(const QJsonObject &root, bool compactPrecision) {
	const QJsonObject clean = compactPrecision ? RoundJsonValue(root).toObject() : root;
	QByteArray out = CompressJsonGzip(clean);
	if (compactPrecision && out.size() > kTelegramTgsMaxBytes) {
		QJsonValue slimVal(clean);
		StripNonEssentialForSize(slimVal);
		const QByteArray slim = CompressJsonGzip(slimVal.toObject());
		if (!slim.isEmpty() && slim.size() < out.size()) {
			out = slim;
		}
	}
	return out;
}

QByteArray ExportCompactJsonBytes(const QJsonObject &root, bool pretty) {
	const QJsonObject clean = RoundJsonValue(root).toObject();
	return QJsonDocument(clean).toJson(
		pretty ? QJsonDocument::Indented : QJsonDocument::Compact);
}

LottieMeta InspectDocument(const QJsonObject &root) {
	LottieMeta meta;
	meta.fr = root.value(QStringLiteral("fr")).toDouble(60.0);
	meta.ip = root.value(QStringLiteral("ip")).toDouble(0.0);
	meta.op = root.value(QStringLiteral("op")).toDouble(180.0);
	meta.w = std::max(16, root.value(QStringLiteral("w")).toInt(1024));
	meta.h = std::max(16, root.value(QStringLiteral("h")).toInt(1024));
	meta.name = root.value(QStringLiteral("nm")).toString();

	const auto inspectArr = [&](int scopeIdx, const QJsonArray &arr) {
		for (int i = 0; i < arr.size(); ++i) {
			const auto l = arr[i].toObject();
			LayerInfo info;
			info.scopeIdx = scopeIdx;
			info.arrayIndex = i;
			info.ind = l.value(QStringLiteral("ind")).toInt(i + 1);
			info.ty = l.value(QStringLiteral("ty")).toInt(4);
			info.parentInd = l.contains(QStringLiteral("parent"))
				? l.value(QStringLiteral("parent")).toInt(-1)
				: -1;
			info.name = l.value(QStringLiteral("nm")).toString();
			if (info.name.isEmpty()) {
				info.name = QStringLiteral("Layer %1").arg(info.ind);
			}
			info.hidden = l.value(QStringLiteral("hd")).toBool(false);
			info.ip = l.value(QStringLiteral("ip")).toDouble(meta.ip);
			info.op = l.value(QStringLiteral("op")).toDouble(meta.op);
			info.st = l.value(QStringLiteral("st")).toDouble(0.0);
			info.shapeCount = l.value(QStringLiteral("shapes")).toArray().size();
			meta.layers.push_back(std::move(info));
		}
	};

	inspectArr(-1, root.value(QStringLiteral("layers")).toArray());
	const auto assets = root.value(QStringLiteral("assets")).toArray();
	for (int a = 0; a < assets.size(); ++a) {
		const auto asset = assets[a].toObject();
		if (asset.contains(QStringLiteral("layers"))) {
			inspectArr(a, asset.value(QStringLiteral("layers")).toArray());
		}
	}

	meta.palette = ExtractPalette(root);
	return meta;
}

void VisitTargetColorsRecursive(
	QJsonObject &root,
	int scopeIdx,
	int layerArrayIdx,
	ColorVisitContext &ctx);

std::vector<ColorSwatch> ExtractPalette(
		const QJsonObject &root,
		int scopeIdx,
		int layerArrayIdx) {
	QJsonObject copy = root;
	std::map<QRgb, ColorSwatch> map;
	ColorVisitContext ctx;
	ctx.palette = &map;
	ctx.replace = false;
	VisitTargetColorsRecursive(copy, scopeIdx, layerArrayIdx, ctx);

	std::vector<ColorSwatch> out;
	out.reserve(map.size());
	for (const auto &[rgb, swatch] : map) {
		(void)rgb;
		out.push_back(swatch);
	}
	std::sort(out.begin(), out.end(), [](const ColorSwatch &a, const ColorSwatch &b) {
		return a.occurrences > b.occurrences;
	});
	return out;
}

LayerTransformState ReadLayerTransform(
		const QJsonObject &root,
		int scopeIdx,
		int layerArrayIdx) {
	LayerTransformState out;
	out.ip = root.value(QStringLiteral("ip")).toDouble(0.0);
	out.op = root.value(QStringLiteral("op")).toDouble(180.0);

	QJsonObject copy = root;
	VisitLayerScopes(copy, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return false;
		}
		const auto l = layers[layerArrayIdx].toObject();
		out.ip = l.value(QStringLiteral("ip")).toDouble(out.ip);
		out.op = l.value(QStringLiteral("op")).toDouble(out.op);
		const auto ks = l.value(QStringLiteral("ks")).toObject();

		auto readVec = [](auto &&self, const QJsonObject &prop, int idx, double defVal) -> double {
			if (prop.isEmpty()) {
				return defVal;
			}
			if (prop.value(QStringLiteral("s")).toBool(false) && (idx == 0 || idx == 1)) {
				const QString subKey = (idx == 0) ? QStringLiteral("x") : QStringLiteral("y");
				return self(self, prop.value(subKey).toObject(), 0, defVal);
			}
			const QJsonValue v = (prop.value(QStringLiteral("a")).toInt(0) == 0)
				? prop.value(QStringLiteral("k"))
				: [&]() -> QJsonValue {
					const auto arr = prop.value(QStringLiteral("k")).toArray();
					return (!arr.isEmpty() && arr[0].isObject())
						? arr[0].toObject().value(QStringLiteral("s"))
						: QJsonValue();
				}();
			if (v.isDouble() && idx == 0) {
				return v.toDouble();
			}
			if (v.isArray()) {
				const auto a = v.toArray();
				if (idx >= 0 && idx < a.size() && a[idx].isDouble()) {
					return a[idx].toDouble();
				}
			}
			return defVal;
		};

		out.x = readVec(readVec, ks.value(QStringLiteral("p")).toObject(), 0, 0.0);
		out.y = readVec(readVec, ks.value(QStringLiteral("p")).toObject(), 1, 0.0);
		out.scaleX = readVec(readVec, ks.value(QStringLiteral("s")).toObject(), 0, 100.0);
		out.scaleY = readVec(readVec, ks.value(QStringLiteral("s")).toObject(), 1, 100.0);
		out.rotation = readVec(readVec, ks.value(QStringLiteral("r")).toObject(), 0, 0.0);
		out.opacity = readVec(readVec, ks.value(QStringLiteral("o")).toObject(), 0, 100.0);
		return false;
	});
	return out;
}

bool SetLayerHidden(QJsonObject &root, int scopeIdx, int layerArrayIdx, bool hidden) {
	bool updated = false;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return false;
		}
		QJsonObject l = layers[layerArrayIdx].toObject();
		if (hidden) {
			l.insert(QStringLiteral("hd"), true);
		} else {
			l.remove(QStringLiteral("hd"));
		}
		layers[layerArrayIdx] = l;
		updated = true;
		return true;
	});
	return updated;
}

bool ToggleSoloLayer(QJsonObject &root, int scopeIdx, int layerArrayIdx) {
	bool updated = false;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return false;
		}
		bool allOthersHidden = true;
		for (int i = 0; i < layers.size(); ++i) {
			if (i == layerArrayIdx) {
				continue;
			}
			if (!layers[i].toObject().value(QStringLiteral("hd")).toBool(false)) {
				allOthersHidden = false;
				break;
			}
		}
		for (int i = 0; i < layers.size(); ++i) {
			QJsonObject l = layers[i].toObject();
			if (allOthersHidden) {
				l.remove(QStringLiteral("hd"));
			} else if (i == layerArrayIdx) {
				l.remove(QStringLiteral("hd"));
			} else {
				l.insert(QStringLiteral("hd"), true);
			}
			layers[i] = l;
		}
		updated = true;
		return true;
	});
	return updated;
}

bool SetLayerTiming(QJsonObject &root, int scopeIdx, int layerArrayIdx, double ip, double op) {
	bool updated = false;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return false;
		}
		QJsonObject l = layers[layerArrayIdx].toObject();
		const double safeIp = std::max(0.0, ip);
		const double safeOp = std::max(safeIp + 1.0, op);
		l.insert(QStringLiteral("ip"), Round3(safeIp));
		l.insert(QStringLiteral("op"), Round3(safeOp));
		layers[layerArrayIdx] = l;
		updated = true;
		return true;
	});
	return updated;
}

bool MoveLayerOrder(QJsonObject &root, int scopeIdx, int layerArrayIdx, int delta) {
	bool updated = false;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		const int target = layerArrayIdx + delta;
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()
			|| target < 0 || target >= layers.size() || target == layerArrayIdx) {
			return false;
		}
		const QJsonValue tmp = layers[layerArrayIdx];
		layers[layerArrayIdx] = layers[target];
		layers[target] = tmp;
		updated = true;
		return true;
	});
	return updated;
}

bool DuplicateLayer(QJsonObject &root, int scopeIdx, int layerArrayIdx) {
	const int newInd = NextUniqueLayerInd(root);
	bool updated = false;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return false;
		}
		QJsonObject clone = layers[layerArrayIdx].toObject();
		clone.insert(QStringLiteral("ind"), newInd);
		clone.insert(
			QStringLiteral("nm"),
			clone.value(QStringLiteral("nm")).toString(QStringLiteral("Layer"))
				+ QStringLiteral(" (копия)"));
		layers.insert(layerArrayIdx, clone);
		updated = true;
		return true;
	});
	return updated;
}

bool DeleteLayer(QJsonObject &root, int scopeIdx, int layerArrayIdx) {
	int removedInd = -1;
	int removedParentInd = -1;
	bool canDelete = false;
	std::vector<int> childIndices;

	auto findTarget = [&](const QJsonArray &layers, int sc) {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return;
		}
		if (sc < 0 && layers.size() <= 1) {
			const auto first = layers[0].toObject();
			if (first.value(QStringLiteral("ty")).toInt(4) == 3
					&& first.value(QStringLiteral("hd")).toBool(false)) {
				return;
			}
		}
		const QJsonObject removedObj = layers[layerArrayIdx].toObject();
		removedInd = removedObj.value(QStringLiteral("ind")).toInt(layerArrayIdx + 1);
		removedParentInd = removedObj.value(QStringLiteral("parent")).toInt(-1);
		for (int i = 0; i < layers.size(); ++i) {
			if (i == layerArrayIdx) continue;
			if (layers[i].toObject().value(QStringLiteral("parent")).toInt(-1) == removedInd) {
				childIndices.push_back(i);
			}
		}
		canDelete = true;
	};

	if (scopeIdx < 0) {
		findTarget(root.value(QStringLiteral("layers")).toArray(), -1);
	} else {
		const auto assets = root.value(QStringLiteral("assets")).toArray();
		if (scopeIdx < assets.size()) {
			findTarget(assets[scopeIdx].toObject().value(QStringLiteral("layers")).toArray(), scopeIdx);
		}
	}
	if (!canDelete) {
		return false;
	}

	// Preserve children's world transforms before removing the parent layer.
	for (const int childIdx : childIndices) {
		if (!SetLayerParent(root, scopeIdx, childIdx, removedParentInd)) {
			VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
				if (childIdx >= 0 && childIdx < layers.size()) {
					QJsonObject cl = layers[childIdx].toObject();
					if (removedParentInd >= 0) {
						cl.insert(QStringLiteral("parent"), removedParentInd);
					} else {
						cl.remove(QStringLiteral("parent"));
					}
					layers[childIdx] = cl;
					return true;
				}
				return false;
			});
		}
	}

	bool updated = false;
	bool wasPrecompLayer = false;
	VisitLayerScopes(root, scopeIdx, [&](int sc, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return false;
		}
		const QJsonObject removedObj = layers[layerArrayIdx].toObject();
		wasPrecompLayer = (removedObj.value(QStringLiteral("ty")).toInt(4) == 0);
		const bool wasMatteDonor = (removedObj.value(QStringLiteral("td")).toInt(0) > 0);
		if (wasMatteDonor && layerArrayIdx + 1 < layers.size()) {
			QJsonObject nxt = layers[layerArrayIdx + 1].toObject();
			nxt.remove(QStringLiteral("tt"));
			layers[layerArrayIdx + 1] = nxt;
		}
		layers.removeAt(layerArrayIdx);
		for (int i = 0; i < layers.size(); ++i) {
			QJsonObject l = layers[i].toObject();
			if (removedInd >= 0 && l.value(QStringLiteral("parent")).toInt(-1) == removedInd) {
				l.remove(QStringLiteral("parent"));
				layers[i] = l;
			}
		}
		if (sc < 0 && layers.isEmpty()) {
			const double compW = std::max(32.0, root.value(QStringLiteral("w")).toDouble(1024.0));
			const double compH = std::max(32.0, root.value(QStringLiteral("h")).toDouble(1024.0));
			QJsonObject emptyNull;
			emptyNull.insert(QStringLiteral("ddd"), 0);
			emptyNull.insert(QStringLiteral("ind"), 1);
			emptyNull.insert(QStringLiteral("ty"), 3);
			emptyNull.insert(QStringLiteral("nm"), QStringLiteral("Пустой слой"));
			emptyNull.insert(QStringLiteral("hd"), true);
			emptyNull.insert(QStringLiteral("ip"), root.value(QStringLiteral("ip")).toDouble(0.0));
			emptyNull.insert(QStringLiteral("op"), root.value(QStringLiteral("op")).toDouble(180.0));
			emptyNull.insert(QStringLiteral("st"), 0);
			QJsonObject ks;
			ks.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0, 0)));
			ks.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(compW * 0.5, compH * 0.5)));
			ks.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(100, 100)));
			ks.insert(QStringLiteral("r"), MakeStaticProp(0));
			ks.insert(QStringLiteral("o"), MakeStaticProp(0));
			emptyNull.insert(QStringLiteral("ks"), ks);
			layers.append(emptyNull);
		}
		updated = true;
		return true;
	});

	if (updated && wasPrecompLayer && root.contains(QStringLiteral("assets"))) {
		QSet<QString> reachableIds;
		auto collectRefs = [&](const QJsonArray &arr) {
			for (const auto &v : arr) {
				const auto l = v.toObject();
				if (l.value(QStringLiteral("ty")).toInt(4) == 0) {
					const QString refId = l.value(QStringLiteral("refId")).toString();
					if (!refId.isEmpty()) {
						reachableIds.insert(refId);
					}
				}
			}
		};
		collectRefs(root.value(QStringLiteral("layers")).toArray());
		const QJsonArray assets = root.value(QStringLiteral("assets")).toArray();
		bool changed = true;
		while (changed) {
			changed = false;
			for (const auto &av : assets) {
				const auto a = av.toObject();
				const QString aid = a.value(QStringLiteral("id")).toString();
				if (reachableIds.contains(aid)) {
					const int before = reachableIds.size();
					collectRefs(a.value(QStringLiteral("layers")).toArray());
					if (reachableIds.size() > before) {
						changed = true;
					}
				}
			}
		}
		QJsonArray pruned;
		for (const auto &av : assets) {
			const auto a = av.toObject();
			if (!a.contains(QStringLiteral("layers"))
					|| reachableIds.contains(a.value(QStringLiteral("id")).toString())) {
				pruned.append(a);
			}
		}
		if (pruned.size() != assets.size()) {
			root.insert(QStringLiteral("assets"), pruned);
		}
	}
	return updated;
}

bool ApplyLayerTransformDelta(
		QJsonObject &root,
		int scopeIdx,
		int layerArrayIdx,
		double dx,
		double dy,
		double scaleFactor,
		double rotationDelta,
		double opacityScale) {
	bool updated = false;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return false;
		}
		QJsonObject l = layers[layerArrayIdx].toObject();
		QJsonObject ks = l.value(QStringLiteral("ks")).toObject();
		if (dx != 0.0 || dy != 0.0) {
			QJsonObject p = ks.value(QStringLiteral("p")).toObject();
			if (p.isEmpty()) {
				p = MakeStaticProp(MakeVec2(dx, dy));
			} else {
				if (dx != 0.0) ShiftAnimatableVector(p, 0, dx, false);
				if (dy != 0.0) ShiftAnimatableVector(p, 1, dy, false);
			}
			ks.insert(QStringLiteral("p"), p);
		}
		if (std::abs(scaleFactor - 1.0) > 1e-4) {
			QJsonObject s = ks.value(QStringLiteral("s")).toObject();
			if (s.isEmpty()) {
				QJsonArray arr;
				arr.append(Round3(100.0 * scaleFactor));
				arr.append(Round3(100.0 * scaleFactor));
				arr.append(100);
				s = MakeStaticProp(arr);
			} else {
				ShiftAnimatableVector(s, 0, scaleFactor, true);
				ShiftAnimatableVector(s, 1, scaleFactor, true);
			}
			ks.insert(QStringLiteral("s"), s);
		}
		if (rotationDelta != 0.0) {
			QJsonObject r = ks.value(QStringLiteral("r")).toObject();
			if (r.isEmpty()) {
				r = MakeStaticProp(Round3(rotationDelta));
			} else {
				ShiftAnimatableVector(r, 0, rotationDelta, false);
			}
			ks.insert(QStringLiteral("r"), r);
		}
		if (std::abs(opacityScale - 1.0) > 1e-4) {
			QJsonObject o = ks.value(QStringLiteral("o")).toObject();
			if (o.isEmpty()) {
				o = MakeStaticProp(Round3(std::clamp(100.0 * opacityScale, 0.0, 100.0)));
			} else {
				ShiftAnimatableVector(o, 0, opacityScale, true);
			}
			ks.insert(QStringLiteral("o"), o);
		}
		l.insert(QStringLiteral("ks"), ks);
		layers[layerArrayIdx] = l;
		updated = true;
		return true;
	});
	return updated;
}

void VisitTargetColorsRecursive(
		QJsonObject &root,
		int scopeIdx,
		int layerArrayIdx,
		ColorVisitContext &ctx) {
	if (layerArrayIdx < 0) {
		VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
			const int before = ctx.changed;
			for (int i = 0; i < layers.size(); ++i) {
				QJsonObject l = layers[i].toObject();
				VisitLayerForColors(l, ctx);
				layers[i] = l;
			}
			return ctx.changed != before;
		});
		return;
	}

	std::set<QString> precompRefIds;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx >= layers.size()) {
			return false;
		}
		const int before = ctx.changed;
		QJsonObject l = layers[layerArrayIdx].toObject();
		if (l.value(QStringLiteral("ty")).toInt() == 0) {
			const QString ref = l.value(QStringLiteral("refId")).toString();
			if (!ref.isEmpty()) {
				precompRefIds.insert(ref);
			}
		}
		VisitLayerForColors(l, ctx);
		layers[layerArrayIdx] = l;
		return ctx.changed != before;
	});

	if (!precompRefIds.empty()) {
		QJsonArray assets = root.value(QStringLiteral("assets")).toArray();
		bool assetsDirty = false;
		for (int a = 0; a < assets.size(); ++a) {
			QJsonObject asset = assets[a].toObject();
			if (precompRefIds.count(asset.value(QStringLiteral("id")).toString())
				&& asset.contains(QStringLiteral("layers"))) {
				const int before = ctx.changed;
				QJsonArray sub = asset.value(QStringLiteral("layers")).toArray();
				for (int j = 0; j < sub.size(); ++j) {
					QJsonObject sl = sub[j].toObject();
					VisitLayerForColors(sl, ctx);
					sub[j] = sl;
				}
				if (ctx.changed != before) {
					asset.insert(QStringLiteral("layers"), sub);
					assets[a] = asset;
					assetsDirty = true;
				}
			}
		}
		if (assetsDirty) {
			root.insert(QStringLiteral("assets"), assets);
		}
	}
}

int ReplaceColor(
		QJsonObject &root,
		QRgb targetRgb,
		const QColor &replacement,
		ColorChannelFilter filter,
		int scopeIdx,
		int layerArrayIdx,
		int tolerance) {
	if (!replacement.isValid()) {
		return 0;
	}
	ColorVisitContext ctx;
	ctx.filter = filter;
	ctx.targetRgb = targetRgb;
	ctx.replacement = replacement;
	ctx.tolerance = tolerance;
	ctx.replace = true;
	VisitTargetColorsRecursive(root, scopeIdx, layerArrayIdx, ctx);
	return ctx.changed;
}

int ShiftDocumentHsv(
		QJsonObject &root,
		double hueDeltaDegrees,
		double satScale,
		double valScale,
		bool tintNeutrals,
		ColorChannelFilter filter,
		int scopeIdx,
		int layerArrayIdx) {
	ColorVisitContext ctx;
	ctx.filter = filter;
	ctx.replace = true;
	ctx.transformFn = [=](const QColor &c) -> QColor {
		int h = 0, s = 0, v = 0;
		c.getHsv(&h, &s, &v);
		const bool isNeutral = (h < 0 || s < 14);
		if (isNeutral && !tintNeutrals && std::abs(valScale - 1.0) < 0.01) {
			return c;
		}
		int newH = isNeutral ? 0 : (int(std::lround(h + hueDeltaDegrees)) % 360);
		if (newH < 0) {
			newH += 360;
		}
		const int newS = isNeutral && !tintNeutrals
			? s
			: std::clamp(int(std::lround((isNeutral ? 96.0 : double(s)) * satScale)), 0, 255);
		const int newV = std::clamp(int(std::lround(v * valScale)), 0, 255);
		return QColor::fromHsv(newH, newS, newV).toRgb();
	};
	VisitTargetColorsRecursive(root, scopeIdx, layerArrayIdx, ctx);
	return ctx.changed;
}

int ShiftDocumentHue(QJsonObject &root, double hueDeltaDegrees) {
	return ShiftDocumentHsv(root, hueDeltaDegrees, 1.0, 1.0, false);
}

int RecolorToAccent(
		QJsonObject &root,
		const QColor &accentColor,
		int scopeIdx,
		int layerArrayIdx) {
	if (!accentColor.isValid()) {
		return 0;
	}
	int th = 0, ts = 0, tv = 0;
	accentColor.getHsv(&th, &ts, &tv);
	if (th < 0) {
		th = 0;
	}
	ColorVisitContext ctx;
	ctx.replace = true;
	ctx.transformFn = [=](const QColor &c) -> QColor {
		int h = 0, s = 0, v = 0;
		c.getHsv(&h, &s, &v);
		if (h < 0 || s < 16) {
			return c;
		}
		return QColor::fromHsv(
			th,
			std::clamp(int(std::lround(ts * 0.62 + s * 0.38)), 28, 255),
			std::clamp(int(std::lround(v * 0.72 + tv * 0.28)), 28, 255)).toRgb();
	};
	VisitTargetColorsRecursive(root, scopeIdx, layerArrayIdx, ctx);
	return ctx.changed;
}

int ApplyColorPreset(
		QJsonObject &root,
		ColorPresetKind preset,
		const QColor &accentColor,
		ColorChannelFilter filter,
		int scopeIdx,
		int layerArrayIdx) {
	if (preset == ColorPresetKind::Accent) {
		ColorVisitContext ctx;
		ctx.filter = filter;
		ctx.replace = true;
		int th = 0, ts = 0, tv = 0;
		accentColor.getHsv(&th, &ts, &tv);
		if (th < 0) th = 0;
		ctx.transformFn = [=](const QColor &c) -> QColor {
			int h = 0, s = 0, v = 0;
			c.getHsv(&h, &s, &v);
			if (h < 0 || s < 16) return c;
			return QColor::fromHsv(
				th,
				std::clamp(int(std::lround(ts * 0.65 + s * 0.35)), 32, 255),
				std::clamp(int(std::lround(v * 0.72 + tv * 0.28)), 30, 255)).toRgb();
		};
		VisitTargetColorsRecursive(root, scopeIdx, layerArrayIdx, ctx);
		return ctx.changed;
	}
	if (preset == ColorPresetKind::Monochrome) {
		return ShiftDocumentHsv(root, 0.0, 0.0, 1.0, false, filter, scopeIdx, layerArrayIdx);
	}
	QColor target;
	switch (preset) {
	case ColorPresetKind::GoldWarm: target = QColor(246, 186, 54); break;
	case ColorPresetKind::CyberCyan: target = QColor(34, 211, 238); break;
	case ColorPresetKind::CrimsonNeon: target = QColor(244, 63, 94); break;
	case ColorPresetKind::EmeraldMint: target = QColor(34, 211, 136); break;
	case ColorPresetKind::VioletGlow: target = QColor(168, 85, 247); break;
	default: target = accentColor; break;
	}
	int th = 0, ts = 0, tv = 0;
	target.getHsv(&th, &ts, &tv);
	ColorVisitContext ctx;
	ctx.filter = filter;
	ctx.replace = true;
	ctx.transformFn = [=](const QColor &c) -> QColor {
		int h = 0, s = 0, v = 0;
		c.getHsv(&h, &s, &v);
		if (h < 0 || s < 14) {
			return c;
		}
		return QColor::fromHsv(
			th,
			std::clamp(int(std::lround(ts * 0.72 + s * 0.28)), 40, 255),
			std::clamp(int(std::lround(v * 0.75 + tv * 0.25)), 35, 255)).toRgb();
	};
	VisitTargetColorsRecursive(root, scopeIdx, layerArrayIdx, ctx);
	return ctx.changed;
}

bool AddVectorTextLayer(QJsonObject &root, const TextOverlaySpec &spec) {
	const QString clean = spec.text.trimmed();
	if (clean.isEmpty()) {
		return false;
	}
	const int docW = std::max(32, root.value(QStringLiteral("w")).toInt(1024));
	const int docH = std::max(32, root.value(QStringLiteral("h")).toInt(1024));
	const double ip = root.value(QStringLiteral("ip")).toDouble(0.0);
	const double op = root.value(QStringLiteral("op")).toDouble(180.0);

	QFont font = spec.font;
	font.setPixelSize(std::clamp(int(std::lround(spec.fontSize)), 10, 640));
	if (std::abs(spec.letterSpacing) > 0.1) {
		font.setLetterSpacing(QFont::AbsoluteSpacing, spec.letterSpacing);
	}

	QPainterPath textPath;
	if (spec.warp == TextWarpKind::None || clean.size() <= 1) {
		textPath.addText(0.0, 0.0, font, clean);
	} else {
		const QFontMetricsF fm(font);
		std::vector<double> advances;
		double totalW = 0.0;
		for (int idx = 0; idx < clean.size(); ++idx) {
			const double adv = fm.horizontalAdvance(clean.mid(idx, 1)) + spec.letterSpacing;
			advances.push_back(adv);
			totalW += adv;
		}
		totalW = std::max(1.0, totalW);
		double cursorX = -totalW * 0.5;
		for (int idx = 0; idx < clean.size(); ++idx) {
			const QString ch = clean.mid(idx, 1);
			const double adv = advances[idx];
			const double midX = cursorX + adv * 0.5;
			const double tNorm = midX / (totalW * 0.5); // -1 .. +1
			QPainterPath glyph;
			glyph.addText(-adv * 0.5, 0.0, font, ch);
			QTransform tr;
			if (spec.warp == TextWarpKind::Wave) {
				const double dy = std::sin(tNorm * 3.14159265) * (spec.fontSize * 0.24);
				const double slopeDeg = std::cos(tNorm * 3.14159265) * 18.0;
				tr.translate(midX, dy);
				tr.rotate(slopeDeg);
			} else {
				const double sign = (spec.warp == TextWarpKind::ArcUp) ? 1.0 : -1.0;
				const double dy = sign * (tNorm * tNorm - 0.35) * (spec.fontSize * 0.36);
				const double rotDeg = sign * tNorm * 22.0;
				tr.translate(midX, dy);
				tr.rotate(rotDeg);
			}
			textPath.addPath(tr.map(glyph));
			cursorX += adv;
		}
	}

	const QRectF bounds = textPath.boundingRect();
	if (bounds.isEmpty()) {
		return false;
	}
	const QJsonArray glyphShapes = VectorizeTextPathToShapes(textPath, bounds.center());
	if (glyphShapes.isEmpty()) {
		return false;
	}

	QJsonArray shapesArr;
	if (spec.hasBgPill) {
		const double padX = std::max(14.0, spec.fontSize * 0.28);
		const double padY = std::max(10.0, spec.fontSize * 0.18);
		const double pillW = bounds.width() + padX * 2.0;
		const double pillH = bounds.height() + padY * 2.0;
		QJsonObject rc;
		rc.insert(QStringLiteral("ty"), QStringLiteral("rc"));
		rc.insert(QStringLiteral("d"), 1);
		rc.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(pillW, pillH)));
		rc.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(0, 0)));
		rc.insert(QStringLiteral("r"), MakeStaticProp(Round3(std::min(pillW, pillH) * 0.34)));

		QJsonObject bgFl;
		bgFl.insert(QStringLiteral("ty"), QStringLiteral("fl"));
		bgFl.insert(QStringLiteral("nm"), QStringLiteral("PillFill"));
		bgFl.insert(QStringLiteral("c"), MakeStaticProp(MakeRgbArray(spec.bgPillColor)));
		bgFl.insert(QStringLiteral("o"), MakeStaticProp(std::clamp(int(std::lround(spec.bgPillColor.alphaF() * 100.0)), 15, 100)));
		bgFl.insert(QStringLiteral("r"), 1);

		QJsonObject pillTr;
		pillTr.insert(QStringLiteral("ty"), QStringLiteral("tr"));
		pillTr.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(0, 0)));
		pillTr.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0, 0)));
		pillTr.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(100, 100)));
		pillTr.insert(QStringLiteral("r"), MakeStaticProp(0));
		pillTr.insert(QStringLiteral("o"), MakeStaticProp(100));

		QJsonObject pillGrp;
		pillGrp.insert(QStringLiteral("ty"), QStringLiteral("gr"));
		pillGrp.insert(QStringLiteral("nm"), QStringLiteral("TextPill"));
		pillGrp.insert(QStringLiteral("it"), QJsonArray{ rc, bgFl, pillTr });
		shapesArr.append(pillGrp);
	}

	QJsonArray groupItems = glyphShapes;
	QJsonObject fl;
	fl.insert(QStringLiteral("ty"), QStringLiteral("fl"));
	fl.insert(QStringLiteral("nm"), QStringLiteral("TextFill"));
	fl.insert(QStringLiteral("c"), MakeStaticProp(MakeRgbArray(spec.fillColor)));
	fl.insert(QStringLiteral("o"), MakeStaticProp(100));
	fl.insert(QStringLiteral("r"), 2); // EvenOdd ensures glyph counters/holes punch out cleanly
	groupItems.append(fl);

	if (spec.strokeWidth > 0.05) {
		QJsonObject st;
		st.insert(QStringLiteral("ty"), QStringLiteral("st"));
		st.insert(QStringLiteral("nm"), QStringLiteral("TextStroke"));
		st.insert(QStringLiteral("c"), MakeStaticProp(MakeRgbArray(spec.strokeColor)));
		st.insert(QStringLiteral("o"), MakeStaticProp(100));
		st.insert(QStringLiteral("w"), MakeStaticProp(Round3(spec.strokeWidth)));
		st.insert(QStringLiteral("lc"), 2);
		st.insert(QStringLiteral("lj"), 2);
		groupItems.append(st);
	}

	QJsonObject groupTr;
	groupTr.insert(QStringLiteral("ty"), QStringLiteral("tr"));
	groupTr.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(0, 0)));
	groupTr.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0, 0)));
	groupTr.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(100, 100)));
	groupTr.insert(QStringLiteral("r"), MakeStaticProp(0));
	groupTr.insert(QStringLiteral("o"), MakeStaticProp(100));
	groupItems.append(groupTr);

	QJsonObject group;
	group.insert(QStringLiteral("ty"), QStringLiteral("gr"));
	group.insert(QStringLiteral("nm"), QStringLiteral("TextGroup"));
	group.insert(QStringLiteral("it"), groupItems);

	shapesArr.append(group);

	// Anchor relative to parent layer's local anchor pivot when attached, else canvas center + offset.
	int resolvedScopeIdx = -1;
	QPointF parentAnchor(0.0, 0.0);
	bool foundParent = false;
	if (spec.parentLayerInd >= 0) {
		auto findParentInLayers = [&](const QJsonArray &arr) -> bool {
			for (const auto &lv : arr) {
				if (!lv.isObject()) {
					continue;
				}
				const auto lo = lv.toObject();
				if (lo.value(QStringLiteral("ind")).toInt(-1) == spec.parentLayerInd) {
					const auto aProp = lo.value(QStringLiteral("ks")).toObject().value(QStringLiteral("a")).toObject();
					const QJsonValue av = (aProp.value(QStringLiteral("a")).toInt(0) == 0)
						? aProp.value(QStringLiteral("k"))
						: [&]() -> QJsonValue {
							const auto ka = aProp.value(QStringLiteral("k")).toArray();
							return (!ka.isEmpty() && ka[0].isObject())
								? ka[0].toObject().value(QStringLiteral("s"))
								: QJsonValue();
						}();
					if (av.isArray()) {
						const auto aa = av.toArray();
						if (aa.size() >= 2) {
							parentAnchor = QPointF(aa[0].toDouble(), aa[1].toDouble());
						}
					}
					return true;
				}
			}
			return false;
		};
		if (spec.parentScopeIdx >= 0) {
			const auto assets = root.value(QStringLiteral("assets")).toArray();
			if (spec.parentScopeIdx < assets.size()) {
				const auto ao = assets[spec.parentScopeIdx].toObject();
				if (findParentInLayers(ao.value(QStringLiteral("layers")).toArray())) {
					resolvedScopeIdx = spec.parentScopeIdx;
					foundParent = true;
				}
			}
		}
		if (!foundParent && findParentInLayers(root.value(QStringLiteral("layers")).toArray())) {
			resolvedScopeIdx = -1;
			foundParent = true;
		}
		if (!foundParent) {
			const auto assets = root.value(QStringLiteral("assets")).toArray();
			for (int i = 0; i < assets.size(); ++i) {
				const auto ao = assets[i].toObject();
				if (ao.contains(QStringLiteral("layers"))
					&& findParentInLayers(ao.value(QStringLiteral("layers")).toArray())) {
					resolvedScopeIdx = i;
					foundParent = true;
					break;
				}
			}
		}
	}

	QPointF anchorPos(
		(foundParent ? parentAnchor.x() : docW * 0.5) + spec.offsetX,
		(foundParent ? parentAnchor.y() : docH * 0.5) + spec.offsetY);

	QJsonObject ks;
	ks.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0, 0)));
	ks.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(anchorPos.x(), anchorPos.y())));
	ks.insert(QStringLiteral("r"), MakeStaticProp(0));

	QJsonObject sProp = MakeStaticProp(MakeVec2(100, 100));
	QJsonObject oProp = MakeStaticProp(100);
	const double span = std::max(8.0, op - ip);

	switch (spec.anim) {
	case TextAnimKind::Fade: {
		QJsonArray kfs;
		const double t1 = ip + std::min(15.0, span * 0.25);
		const double t2 = std::max(t1 + 1.0, op - std::min(15.0, span * 0.25));
		QJsonObject k1;
		k1.insert(QStringLiteral("t"), Round3(ip));
		k1.insert(QStringLiteral("s"), QJsonArray{ 0 });
		k1.insert(QStringLiteral("e"), QJsonArray{ 100 });
		kfs.append(k1);
		QJsonObject k2;
		k2.insert(QStringLiteral("t"), Round3(t1));
		k2.insert(QStringLiteral("s"), QJsonArray{ 100 });
		k2.insert(QStringLiteral("e"), QJsonArray{ 100 });
		kfs.append(k2);
		QJsonObject k3;
		k3.insert(QStringLiteral("t"), Round3(t2));
		k3.insert(QStringLiteral("s"), QJsonArray{ 100 });
		k3.insert(QStringLiteral("e"), QJsonArray{ 0 });
		kfs.append(k3);
		QJsonObject k4;
		k4.insert(QStringLiteral("t"), Round3(op));
		kfs.append(k4);
		oProp.insert(QStringLiteral("a"), 1);
		oProp.insert(QStringLiteral("k"), kfs);
		break;
	}
	case TextAnimKind::Pop: {
		QJsonArray kfs;
		QJsonObject k1;
		k1.insert(QStringLiteral("t"), Round3(ip));
		k1.insert(QStringLiteral("s"), MakeVec2(0, 0));
		k1.insert(QStringLiteral("e"), MakeVec2(114, 114));
		kfs.append(k1);
		QJsonObject k2;
		k2.insert(QStringLiteral("t"), Round3(ip + std::min(12.0, span * 0.2)));
		k2.insert(QStringLiteral("s"), MakeVec2(114, 114));
		k2.insert(QStringLiteral("e"), MakeVec2(100, 100));
		kfs.append(k2);
		QJsonObject k3;
		k3.insert(QStringLiteral("t"), Round3(ip + std::min(20.0, span * 0.35)));
		kfs.append(k3);
		sProp.insert(QStringLiteral("a"), 1);
		sProp.insert(QStringLiteral("k"), kfs);
		break;
	}
	case TextAnimKind::Breathe: {
		QJsonArray kfs;
		QJsonObject k1;
		k1.insert(QStringLiteral("t"), Round3(ip));
		k1.insert(QStringLiteral("s"), MakeVec2(95, 95));
		k1.insert(QStringLiteral("e"), MakeVec2(107, 107));
		kfs.append(k1);
		QJsonObject k2;
		k2.insert(QStringLiteral("t"), Round3(ip + span * 0.5));
		k2.insert(QStringLiteral("s"), MakeVec2(107, 107));
		k2.insert(QStringLiteral("e"), MakeVec2(95, 95));
		kfs.append(k2);
		QJsonObject k3;
		k3.insert(QStringLiteral("t"), Round3(op));
		kfs.append(k3);
		sProp.insert(QStringLiteral("a"), 1);
		sProp.insert(QStringLiteral("k"), kfs);
		break;
	}
	case TextAnimKind::Pulse: {
		QJsonArray kfs;
		QJsonObject k1;
		k1.insert(QStringLiteral("t"), Round3(ip));
		k1.insert(QStringLiteral("s"), QJsonArray{ 65 });
		k1.insert(QStringLiteral("e"), QJsonArray{ 100 });
		kfs.append(k1);
		QJsonObject k2;
		k2.insert(QStringLiteral("t"), Round3(ip + span * 0.5));
		k2.insert(QStringLiteral("s"), QJsonArray{ 100 });
		k2.insert(QStringLiteral("e"), QJsonArray{ 65 });
		kfs.append(k2);
		QJsonObject k3;
		k3.insert(QStringLiteral("t"), Round3(op));
		kfs.append(k3);
		oProp.insert(QStringLiteral("a"), 1);
		oProp.insert(QStringLiteral("k"), kfs);
		break;
	}
	case TextAnimKind::None:
		break;
	}

	ks.insert(QStringLiteral("s"), sProp);
	ks.insert(QStringLiteral("o"), oProp);

	QJsonObject layer;
	layer.insert(QStringLiteral("ddd"), 0);
	layer.insert(QStringLiteral("ind"), NextUniqueLayerInd(root));
	layer.insert(QStringLiteral("ty"), 4);
	layer.insert(
		QStringLiteral("nm"),
		spec.layerName.isEmpty() ? QStringLiteral("Текст: %1").arg(clean.left(18)) : spec.layerName);
	if (foundParent) {
		layer.insert(QStringLiteral("parent"), spec.parentLayerInd);
	}
	layer.insert(QStringLiteral("sr"), 1);
	layer.insert(QStringLiteral("ks"), ks);
	layer.insert(QStringLiteral("ao"), 0);
	layer.insert(QStringLiteral("shapes"), shapesArr);
	layer.insert(QStringLiteral("ip"), Round3(ip));
	layer.insert(QStringLiteral("op"), Round3(op));
	layer.insert(QStringLiteral("st"), 0);
	layer.insert(QStringLiteral("bm"), 0);

	if (resolvedScopeIdx >= 0) {
		QJsonArray assets = root.value(QStringLiteral("assets")).toArray();
		if (resolvedScopeIdx < assets.size()) {
			QJsonObject asset = assets[resolvedScopeIdx].toObject();
			QJsonArray subLayers = asset.value(QStringLiteral("layers")).toArray();
			subLayers.prepend(layer);
			asset.insert(QStringLiteral("layers"), subLayers);
			assets[resolvedScopeIdx] = asset;
			root.insert(QStringLiteral("assets"), assets);
			return true;
		}
	}
	QJsonArray layers = root.value(QStringLiteral("layers")).toArray();
	layers.prepend(layer);
	root.insert(QStringLiteral("layers"), layers);
	return true;
}

void ApplyShimmerEffect(
		QJsonObject &root,
		const QColor &primary,
		const QColor &secondary,
		int scopeIdx,
		int layerArrayIdx) {
	const int w = std::max(32, root.value(QStringLiteral("w")).toInt(512));
	const int h = std::max(32, root.value(QStringLiteral("h")).toInt(512));
	const double ip = root.value(QStringLiteral("ip")).toDouble(0.0);
	const double op = root.value(QStringLiteral("op")).toDouble(180.0);
	const double span = std::max(6.0, op - ip);

	QJsonObject rectSh;
	rectSh.insert(QStringLiteral("ty"), QStringLiteral("rc"));
	rectSh.insert(QStringLiteral("nm"), QStringLiteral("ShimmerSweep"));
	rectSh.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(w * 0.9, h * 0.9)));
	rectSh.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(0, 0)));
	rectSh.insert(QStringLiteral("r"), MakeStaticProp(Round3(w * 0.2)));

	QJsonObject gs;
	gs.insert(QStringLiteral("ty"), QStringLiteral("gs"));
	gs.insert(QStringLiteral("nm"), QStringLiteral("ShimmerStroke"));
	gs.insert(QStringLiteral("w"), MakeStaticProp(Round3(std::max(10.0, w * 0.045))));
	gs.insert(QStringLiteral("o"), MakeStaticProp(78));
	gs.insert(QStringLiteral("t"), 1);
	gs.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(-w * 0.45, -h * 0.45)));
	gs.insert(QStringLiteral("e"), MakeStaticProp(MakeVec2(w * 0.45, h * 0.45)));

	QJsonArray stops;
	stops.append(0);
	stops.append(Round3(primary.redF()));
	stops.append(Round3(primary.greenF()));
	stops.append(Round3(primary.blueF()));
	stops.append(0.5);
	stops.append(Round3(secondary.redF()));
	stops.append(Round3(secondary.greenF()));
	stops.append(Round3(secondary.blueF()));
	stops.append(1);
	stops.append(Round3(primary.redF()));
	stops.append(Round3(primary.greenF()));
	stops.append(Round3(primary.blueF()));

	QJsonObject g;
	g.insert(QStringLiteral("p"), 3);
	g.insert(QStringLiteral("k"), MakeStaticProp(stops));
	gs.insert(QStringLiteral("g"), g);

	QJsonObject grTr;
	grTr.insert(QStringLiteral("ty"), QStringLiteral("tr"));
	grTr.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(0, 0)));
	grTr.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0, 0)));
	grTr.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(100, 100)));
	grTr.insert(QStringLiteral("r"), MakeStaticProp(0));
	grTr.insert(QStringLiteral("o"), MakeStaticProp(100));

	QJsonArray itArr;
	itArr.append(rectSh);
	itArr.append(gs);
	itArr.append(grTr);

	QJsonObject group;
	group.insert(QStringLiteral("ty"), QStringLiteral("gr"));
	group.insert(QStringLiteral("nm"), QStringLiteral("ShimmerGroup"));
	group.insert(QStringLiteral("it"), itArr);

	QJsonArray rKfs;
	QJsonObject rk1;
	rk1.insert(QStringLiteral("t"), Round3(ip));
	rk1.insert(QStringLiteral("s"), QJsonArray{ 0 });
	rk1.insert(QStringLiteral("e"), QJsonArray{ 360 });
	rKfs.append(rk1);
	QJsonObject rk2;
	rk2.insert(QStringLiteral("t"), Round3(ip + span));
	rKfs.append(rk2);
	QJsonObject rProp;
	rProp.insert(QStringLiteral("a"), 1);
	rProp.insert(QStringLiteral("k"), rKfs);

	QJsonObject ks;
	ks.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0, 0)));
	ks.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(w * 0.5, h * 0.5)));
	ks.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(100, 100)));
	ks.insert(QStringLiteral("r"), rProp);
	ks.insert(QStringLiteral("o"), MakeStaticProp(85));

	QJsonObject layer;
	layer.insert(QStringLiteral("ddd"), 0);
	layer.insert(QStringLiteral("ind"), NextUniqueLayerInd(root));
	layer.insert(QStringLiteral("ty"), 4);
	layer.insert(QStringLiteral("nm"), QStringLiteral("Эффект: Shimmer"));
	layer.insert(QStringLiteral("ks"), ks);
	layer.insert(QStringLiteral("shapes"), QJsonArray{ group });
	layer.insert(QStringLiteral("ip"), Round3(ip));
	layer.insert(QStringLiteral("op"), Round3(op));
	layer.insert(QStringLiteral("st"), 0);
	layer.insert(QStringLiteral("bm"), 0); // Telegram TGS strictly requires bm = 0!

	QJsonArray layers = root.value(QStringLiteral("layers")).toArray();
	if (scopeIdx == -1 && layerArrayIdx >= 0 && layerArrayIdx < layers.size()) {
		layer.insert(
			QStringLiteral("parent"),
			layers[layerArrayIdx].toObject().value(QStringLiteral("ind")).toInt(0));
		layer.insert(
			QStringLiteral("ks"),
			[&](QJsonObject k) {
				k.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(0, 0)));
				return k;
			}(ks));
	}
	layers.prepend(layer);
	root.insert(QStringLiteral("layers"), layers);
}

void ApplyGlitchEffect(QJsonObject &root, double intensity) {
	const double ip = root.value(QStringLiteral("ip")).toDouble(0.0);
	const double op = root.value(QStringLiteral("op")).toDouble(180.0);
	const double span = std::max(10.0, op - ip);
	const double amp = std::clamp(intensity, 2.0, 48.0);

	// Deduplicate any previously applied GlitchShake null layer instead of stacking nulls.
	QJsonArray layers = root.value(QStringLiteral("layers")).toArray();
	int existingInd = -1;
	int existingIdx = -1;
	for (int i = 0; i < layers.size(); ++i) {
		const auto l = layers[i].toObject();
		if (l.value(QStringLiteral("ty")).toInt() == 3
			&& l.value(QStringLiteral("nm")).toString() == QStringLiteral("Эффект: GlitchShake")) {
			existingInd = l.value(QStringLiteral("ind")).toInt(-1);
			existingIdx = i;
			break;
		}
	}
	const int glitchInd = (existingInd >= 0) ? existingInd : NextUniqueLayerInd(root);

	QJsonArray pKfs;
	const std::array<QPointF, 7> pattern = { {
		{ 0.0, 0.0 },
		{ amp, -amp * 0.4 },
		{ -amp * 0.9, amp * 0.35 },
		{ amp * 0.55, amp * 0.2 },
		{ -amp * 0.4, -amp * 0.25 },
		{ 0.0, 0.0 },
		{ 0.0, 0.0 },
	} };
	for (size_t i = 0; i + 1 < pattern.size(); ++i) {
		QJsonObject kf;
		kf.insert(QStringLiteral("t"), Round3(ip + span * double(i) / double(pattern.size() - 1)));
		kf.insert(QStringLiteral("s"), MakeVec2(pattern[i].x(), pattern[i].y()));
		kf.insert(QStringLiteral("e"), MakeVec2(pattern[i + 1].x(), pattern[i + 1].y()));
		pKfs.append(kf);
	}
	QJsonObject endKf;
	endKf.insert(QStringLiteral("t"), Round3(op));
	pKfs.append(endKf);

	QJsonObject pProp;
	pProp.insert(QStringLiteral("a"), 1);
	pProp.insert(QStringLiteral("k"), pKfs);

	QJsonObject ks;
	ks.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0, 0)));
	ks.insert(QStringLiteral("p"), pProp);
	ks.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(100, 100)));
	ks.insert(QStringLiteral("r"), MakeStaticProp(0));
	ks.insert(QStringLiteral("o"), MakeStaticProp(100));

	QJsonObject nullLayer;
	nullLayer.insert(QStringLiteral("ddd"), 0);
	nullLayer.insert(QStringLiteral("ind"), glitchInd);
	nullLayer.insert(QStringLiteral("ty"), 3);
	nullLayer.insert(QStringLiteral("nm"), QStringLiteral("Эффект: GlitchShake"));
	nullLayer.insert(QStringLiteral("ks"), ks);
	nullLayer.insert(QStringLiteral("ip"), Round3(ip));
	nullLayer.insert(QStringLiteral("op"), Round3(op));
	nullLayer.insert(QStringLiteral("st"), 0);

	if (existingIdx >= 0) {
		layers[existingIdx] = nullLayer;
	} else {
		for (int i = 0; i < layers.size(); ++i) {
			QJsonObject l = layers[i].toObject();
			if (!l.contains(QStringLiteral("parent"))) {
				l.insert(QStringLiteral("parent"), glitchInd);
				layers[i] = l;
			}
		}
		layers.append(nullLayer);
	}
	root.insert(QStringLiteral("layers"), layers);
}

void ApplyHologramEffect(QJsonObject &root, int scopeIdx, int layerArrayIdx) {
	const double ip = root.value(QStringLiteral("ip")).toDouble(0.0);
	const double op = root.value(QStringLiteral("op")).toDouble(180.0);
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		bool dirty = false;
		for (int i = 0; i < layers.size(); ++i) {
			if (layerArrayIdx >= 0 && i != layerArrayIdx) {
				continue;
			}
			QJsonObject l = layers[i].toObject();
			if (l.contains(QStringLiteral("shapes"))) {
				QJsonArray shapes = l.value(QStringLiteral("shapes")).toArray();
				ApplyHologramShapes(shapes, ip, op);
				l.insert(QStringLiteral("shapes"), shapes);
				layers[i] = l;
				dirty = true;
			}
		}
		return dirty;
	});
}

void ApplyMetalEffect(QJsonObject &root, int scopeIdx, int layerArrayIdx) {
	const double ip = root.value(QStringLiteral("ip")).toDouble(0.0);
	const double op = root.value(QStringLiteral("op")).toDouble(180.0);
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		bool dirty = false;
		for (int i = 0; i < layers.size(); ++i) {
			if (layerArrayIdx >= 0 && i != layerArrayIdx) {
				continue;
			}
			QJsonObject l = layers[i].toObject();
			if (l.contains(QStringLiteral("shapes"))) {
				QJsonArray shapes = l.value(QStringLiteral("shapes")).toArray();
				ApplyMetalShapes(shapes, ip, op);
				l.insert(QStringLiteral("shapes"), shapes);
				layers[i] = l;
				dirty = true;
			}
		}
		return dirty;
	});
}

void ApplyPixelateEffect(QJsonObject &root, int gridStep, int scopeIdx, int layerArrayIdx) {
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		bool dirty = false;
		for (int i = 0; i < layers.size(); ++i) {
			if (layerArrayIdx >= 0 && i != layerArrayIdx) {
				continue;
			}
			QJsonObject l = layers[i].toObject();
			if (l.contains(QStringLiteral("shapes"))) {
				QJsonArray shapes = l.value(QStringLiteral("shapes")).toArray();
				PixelateShapes(shapes, gridStep);
				l.insert(QStringLiteral("shapes"), shapes);
				layers[i] = l;
				dirty = true;
			}
		}
		return dirty;
	});
}

void RetimeSpeed(QJsonObject &root, double speedMultiplier) {
	const double s = std::clamp(speedMultiplier, 0.2, 4.0);
	if (std::abs(s - 1.0) < 1e-4) {
		return;
	}
	const double oldIp = root.value(QStringLiteral("ip")).toDouble(0.0);
	const double oldOp = root.value(QStringLiteral("op")).toDouble(180.0);
	root.insert(QStringLiteral("ip"), Round3(oldIp / s));
	root.insert(QStringLiteral("op"), Round3(std::max(oldIp / s + 1.0, oldOp / s)));

	VisitLayerScopes(root, -2, [&](int, QJsonArray &layers) -> bool {
		for (int i = 0; i < layers.size(); ++i) {
			QJsonObject l = layers[i].toObject();
			const double lip = l.value(QStringLiteral("ip")).toDouble(oldIp);
			const double lop = l.value(QStringLiteral("op")).toDouble(oldOp);
			const double lst = l.value(QStringLiteral("st")).toDouble(0.0);
			l.insert(QStringLiteral("ip"), Round3(lip / s));
			l.insert(QStringLiteral("op"), Round3(std::max(lip / s + 1.0, lop / s)));
			l.insert(QStringLiteral("st"), Round3(lst / s));

			QJsonValue ksVal = l.value(QStringLiteral("ks"));
			RetimeShapeProp(ksVal, s);
			l.insert(QStringLiteral("ks"), ksVal);

			if (l.contains(QStringLiteral("shapes"))) {
				QJsonValue shVal = l.value(QStringLiteral("shapes"));
				RetimeShapeProp(shVal, s);
				l.insert(QStringLiteral("shapes"), shVal);
			}
			layers[i] = l;
		}
		return true;
	});
}

int ScaleStrokeWidths(
		QJsonObject &root,
		double scaleFactor,
		int scopeIdx,
		int layerArrayIdx) {
	const double factor = std::clamp(scaleFactor, 0.1, 10.0);
	if (std::abs(factor - 1.0) < 1e-4) {
		return 0;
	}
	int changed = 0;

	auto scaleWidthProp = [&](QJsonObject &wObj) -> bool {
		if (wObj.isEmpty()) {
			return false;
		}
		bool did = false;
		const int animated = wObj.value(QStringLiteral("a")).toInt(0);
		auto clampW = [&](double v) {
			return Round3(std::max(0.25, v * factor));
		};
		if (animated == 0) {
			const QJsonValue kv = wObj.value(QStringLiteral("k"));
			if (kv.isDouble()) {
				wObj.insert(QStringLiteral("k"), clampW(kv.toDouble()));
				did = true;
			} else if (kv.isArray()) {
				QJsonArray arr = kv.toArray();
				if (!arr.isEmpty() && arr[0].isDouble()) {
					arr[0] = clampW(arr[0].toDouble());
					wObj.insert(QStringLiteral("k"), arr);
					did = true;
				}
			}
		} else if (wObj.value(QStringLiteral("k")).isArray()) {
			QJsonArray kfs = wObj.value(QStringLiteral("k")).toArray();
			for (int i = 0; i < kfs.size(); ++i) {
				QJsonObject kf = kfs[i].toObject();
				for (const QLatin1String key : { QLatin1String("s"), QLatin1String("e") }) {
					const QJsonValue kv = kf.value(key);
					if (kv.isDouble()) {
						kf.insert(key, clampW(kv.toDouble()));
						did = true;
					} else if (kv.isArray()) {
						QJsonArray arr = kv.toArray();
						if (!arr.isEmpty() && arr[0].isDouble()) {
							arr[0] = clampW(arr[0].toDouble());
							kf.insert(key, arr);
							did = true;
						}
					}
				}
				kfs[i] = kf;
			}
			wObj.insert(QStringLiteral("k"), kfs);
		}
		return did;
	};

	const auto visitShapes = [&](auto &&self, QJsonArray &shapes) -> void {
		for (int i = 0; i < shapes.size(); ++i) {
			QJsonObject sh = shapes[i].toObject();
			const QString ty = sh.value(QStringLiteral("ty")).toString();
			if (ty == QStringLiteral("gr") && sh.contains(QStringLiteral("it"))) {
				QJsonArray sub = sh.value(QStringLiteral("it")).toArray();
				self(self, sub);
				sh.insert(QStringLiteral("it"), sub);
				shapes[i] = sh;
			} else if ((ty == QStringLiteral("st") || ty == QStringLiteral("gs"))
				&& sh.value(QStringLiteral("w")).isObject()) {
				QJsonObject wObj = sh.value(QStringLiteral("w")).toObject();
				if (scaleWidthProp(wObj)) {
					sh.insert(QStringLiteral("w"), wObj);
					shapes[i] = sh;
					++changed;
				}
			}
		}
	};

	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		const int before = changed;
		for (int i = 0; i < layers.size(); ++i) {
			if (layerArrayIdx >= 0 && i != layerArrayIdx) {
				continue;
			}
			QJsonObject l = layers[i].toObject();
			if (l.contains(QStringLiteral("shapes"))) {
				QJsonArray shapes = l.value(QStringLiteral("shapes")).toArray();
				visitShapes(visitShapes, shapes);
				l.insert(QStringLiteral("shapes"), shapes);
				layers[i] = l;
			}
		}
		return changed != before;
	});
	return changed;
}

QJsonObject BuildTemplateEmojiDoc(
		EmojiTemplateKind kind,
		const QColor &primary,
		const QColor &secondary,
		const QString &label) {
	const QColor pCol = primary.isValid() ? primary : QColor(10, 132, 255);
	const QColor sCol = secondary.isValid() ? secondary : QColor(90, 200, 250);
	const QColor darkCore(
		std::max(10, pCol.red() / 5),
		std::max(10, pCol.green() / 5),
		std::max(16, pCol.blue() / 5 + 6));

	constexpr double kIp = 0.0;
	constexpr double kOp = 120.0;

	auto makePolyPath = [](const std::vector<QPointF> &pts) {
		QPainterPath path;
		if (pts.empty()) {
			return path;
		}
		path.moveTo(pts.front());
		for (size_t i = 1; i < pts.size(); ++i) {
			path.lineTo(pts[i]);
		}
		path.closeSubpath();
		return path;
	};

	auto makeShapeGroup = [](
			const QPainterPath &path,
			const QColor &fill,
			const QColor &stroke,
			double strokeW,
			const QString &groupName,
			int fillOpacity = 100) {
		QJsonArray items = VectorizeTextPathToShapes(path, QPointF(0.0, 0.0));
		if (fill.isValid()) {
			QJsonObject fl;
			fl.insert(QStringLiteral("ty"), QStringLiteral("fl"));
			fl.insert(QStringLiteral("nm"), QStringLiteral("Fill"));
			fl.insert(QStringLiteral("c"), MakeStaticProp(MakeRgbArray(fill)));
			fl.insert(QStringLiteral("o"), MakeStaticProp(fillOpacity));
			fl.insert(QStringLiteral("r"), 2);
			items.append(fl);
		}
		if (stroke.isValid() && strokeW > 0.1) {
			QJsonObject st;
			st.insert(QStringLiteral("ty"), QStringLiteral("st"));
			st.insert(QStringLiteral("nm"), QStringLiteral("Stroke"));
			st.insert(QStringLiteral("c"), MakeStaticProp(MakeRgbArray(stroke)));
			st.insert(QStringLiteral("o"), MakeStaticProp(100));
			st.insert(QStringLiteral("w"), MakeStaticProp(Round3(strokeW)));
			st.insert(QStringLiteral("lc"), 2);
			st.insert(QStringLiteral("lj"), 2);
			items.append(st);
		}
		QJsonObject tr;
		tr.insert(QStringLiteral("ty"), QStringLiteral("tr"));
		tr.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(0, 0)));
		tr.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0, 0)));
		tr.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(100, 100)));
		tr.insert(QStringLiteral("r"), MakeStaticProp(0));
		tr.insert(QStringLiteral("o"), MakeStaticProp(100));
		items.append(tr);

		QJsonObject gr;
		gr.insert(QStringLiteral("ty"), QStringLiteral("gr"));
		gr.insert(QStringLiteral("nm"), groupName);
		gr.insert(QStringLiteral("it"), items);
		return gr;
	};

	auto makePulseScale = [&] {
		QJsonArray kfs;
		QJsonObject k1;
		k1.insert(QStringLiteral("t"), 0);
		k1.insert(QStringLiteral("s"), MakeVec2(95, 95));
		k1.insert(QStringLiteral("e"), MakeVec2(105, 105));
		kfs.append(k1);
		QJsonObject k2;
		k2.insert(QStringLiteral("t"), 60);
		k2.insert(QStringLiteral("s"), MakeVec2(105, 105));
		k2.insert(QStringLiteral("e"), MakeVec2(95, 95));
		kfs.append(k2);
		QJsonObject k3;
		k3.insert(QStringLiteral("t"), kOp);
		kfs.append(k3);
		QJsonObject prop;
		prop.insert(QStringLiteral("a"), 1);
		prop.insert(QStringLiteral("k"), kfs);
		return prop;
	};

	auto makeLayer = [&](
			int ind,
			const QString &name,
			const QJsonArray &shapes,
			QPointF pos = QPointF(256.0, 256.0),
			QJsonObject scaleProp = QJsonObject(),
			QJsonObject rotProp = QJsonObject(),
			QJsonObject opProp = QJsonObject()) {
		QJsonObject ks;
		ks.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0, 0)));
		ks.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(pos.x(), pos.y())));
		ks.insert(QStringLiteral("s"), scaleProp.isEmpty() ? MakeStaticProp(MakeVec2(100, 100)) : scaleProp);
		ks.insert(QStringLiteral("r"), rotProp.isEmpty() ? MakeStaticProp(0) : rotProp);
		ks.insert(QStringLiteral("o"), opProp.isEmpty() ? MakeStaticProp(100) : opProp);

		QJsonObject l;
		l.insert(QStringLiteral("ddd"), 0);
		l.insert(QStringLiteral("ind"), ind);
		l.insert(QStringLiteral("ty"), 4);
		l.insert(QStringLiteral("nm"), name);
		l.insert(QStringLiteral("sr"), 1);
		l.insert(QStringLiteral("ks"), ks);
		l.insert(QStringLiteral("ao"), 0);
		l.insert(QStringLiteral("shapes"), shapes);
		l.insert(QStringLiteral("ip"), kIp);
		l.insert(QStringLiteral("op"), kOp);
		l.insert(QStringLiteral("st"), 0);
		l.insert(QStringLiteral("bm"), 0);
		return l;
	};

	QJsonObject doc;
	doc.insert(QStringLiteral("v"), QStringLiteral("5.7.1"));
	doc.insert(QStringLiteral("fr"), 60);
	doc.insert(QStringLiteral("ip"), kIp);
	doc.insert(QStringLiteral("op"), kOp);
	doc.insert(QStringLiteral("w"), 512);
	doc.insert(QStringLiteral("h"), 512);
	doc.insert(QStringLiteral("ddd"), 0);
	doc.insert(QStringLiteral("assets"), QJsonArray());

	QJsonArray layers;
	QString docName = QStringLiteral("XenonTemplate");

	switch (kind) {
	case EmojiTemplateKind::TextBadge: {
		docName = QStringLiteral("Плашка-бейдж");
		QPainterPath plate;
		plate.addRoundedRect(QRectF(-210, -108, 420, 216), 54, 54);
		QPainterPath gloss;
		gloss.addRoundedRect(QRectF(-192, -92, 384, 52), 26, 26);

		layers.append(makeLayer(
			2,
			QStringLiteral("Блик"),
			QJsonArray{ makeShapeGroup(gloss, QColor(255, 255, 255), QColor(), 0.0, QStringLiteral("Gloss"), 24) },
			QPointF(256, 256),
			makePulseScale()));
		layers.append(makeLayer(
			1,
			QStringLiteral("Подложка"),
			QJsonArray{ makeShapeGroup(plate, darkCore, pCol, 12.0, QStringLiteral("BadgePlate"), 96) },
			QPointF(256, 256),
			makePulseScale()));

		doc.insert(QStringLiteral("layers"), layers);
		doc.insert(QStringLiteral("nm"), docName);

		TextOverlaySpec txt;
		txt.text = label.trimmed().isEmpty() ? QStringLiteral("XENON") : label.trimmed();
		txt.font = QFont(QStringLiteral("Inter"), 72, QFont::Black);
		txt.fontSize = (txt.text.size() <= 4) ? 108.0 : (txt.text.size() <= 7 ? 78.0 : 56.0);
		txt.fillColor = QColor(248, 250, 255);
		txt.strokeColor = sCol;
		txt.strokeWidth = 5.0;
		txt.parentLayerInd = 1;
		txt.parentScopeIdx = -1;
		txt.anim = TextAnimKind::Pop;
		txt.layerName = QStringLiteral("Текст бейджа");
		AddVectorTextLayer(doc, txt);
		return doc;
	}
	case EmojiTemplateKind::CyberEmblem: {
		docName = QStringLiteral("Кибер-эмблема");
		constexpr double kPi = 3.14159265358979323846;
		std::vector<QPointF> hexPts;
		for (int i = 0; i < 6; ++i) {
			const double a = (i * 60.0 - 90.0) * kPi / 180.0;
			hexPts.emplace_back(std::cos(a) * 198.0, std::sin(a) * 198.0);
		}
		const QPainterPath bolt = makePolyPath({
			{ 28, -118 }, { -68, 10 }, { -4, 10 },
			{ -32, 120 }, { 74, -12 }, { 10, -12 }
		});
		QJsonArray rKfs;
		QJsonObject r1;
		r1.insert(QStringLiteral("t"), 0);
		r1.insert(QStringLiteral("s"), QJsonArray{ 0 });
		r1.insert(QStringLiteral("e"), QJsonArray{ 360 });
		rKfs.append(r1);
		QJsonObject r2;
		r2.insert(QStringLiteral("t"), kOp);
		rKfs.append(r2);
		QJsonObject rot;
		rot.insert(QStringLiteral("a"), 1);
		rot.insert(QStringLiteral("k"), rKfs);

		layers.append(makeLayer(
			2,
			QStringLiteral("Молния"),
			QJsonArray{ makeShapeGroup(bolt, QColor(248, 250, 255), sCol, 7.0, QStringLiteral("Bolt"), 100) },
			QPointF(256, 256),
			makePulseScale()));
		layers.append(makeLayer(
			1,
			QStringLiteral("Гексагон"),
			QJsonArray{ makeShapeGroup(makePolyPath(hexPts), darkCore, pCol, 14.0, QStringLiteral("Hex"), 96) },
			QPointF(256, 256),
			QJsonObject(),
			rot));
		break;
	}
	case EmojiTemplateKind::Katana: {
		docName = QStringLiteral("Катана");
		const QPainterPath blade = makePolyPath({
			{ -155, 130 }, { 130, -165 }, { 168, -168 }, { 142, -120 }, { -132, 152 }
		});
		const QPainterPath guard = makePolyPath({
			{ -122, 72 }, { -62, 132 }, { -76, 148 }, { -136, 88 }
		});
		const QPainterPath hilt = makePolyPath({
			{ -106, 118 }, { -86, 138 }, { -146, 198 }, { -166, 178 }
		});
		QPainterPath arcGlow;
		arcGlow.addEllipse(QRectF(-188, -188, 376, 376));

		QJsonArray rk;
		QJsonObject k1;
		k1.insert(QStringLiteral("t"), 0);
		k1.insert(QStringLiteral("s"), QJsonArray{ -6 });
		k1.insert(QStringLiteral("e"), QJsonArray{ 6 });
		rk.append(k1);
		QJsonObject k2;
		k2.insert(QStringLiteral("t"), 60);
		k2.insert(QStringLiteral("s"), QJsonArray{ 6 });
		k2.insert(QStringLiteral("e"), QJsonArray{ -6 });
		rk.append(k2);
		QJsonObject k3;
		k3.insert(QStringLiteral("t"), kOp);
		rk.append(k3);
		QJsonObject slashRot;
		slashRot.insert(QStringLiteral("a"), 1);
		slashRot.insert(QStringLiteral("k"), rk);

		layers.append(makeLayer(
			3,
			QStringLiteral("Рукоять и гарда"),
			QJsonArray{
				makeShapeGroup(guard, sCol, QColor(255, 255, 255), 4.0, QStringLiteral("Tsuba"), 100),
				makeShapeGroup(hilt, pCol, darkCore, 6.0, QStringLiteral("Tsuka"), 100),
			},
			QPointF(256, 256),
			QJsonObject(),
			slashRot));
		layers.append(makeLayer(
			2,
			QStringLiteral("Клинок"),
			QJsonArray{ makeShapeGroup(blade, QColor(240, 245, 255), sCol, 6.0, QStringLiteral("Blade"), 100) },
			QPointF(256, 256),
			QJsonObject(),
			slashRot));
		layers.append(makeLayer(
			1,
			QStringLiteral("Аура"),
			QJsonArray{ makeShapeGroup(arcGlow, darkCore, pCol, 8.0, QStringLiteral("Aura"), 68) },
			QPointF(256, 256),
			makePulseScale()));
		break;
	}
	case EmojiTemplateKind::Shield: {
		docName = QStringLiteral("Щит");
		const QPainterPath shield = makePolyPath({
			{ 0, -196 }, { 164, -138 }, { 142, 42 }, { 0, 198 }, { -142, 42 }, { -164, -138 }
		});
		const QPainterPath star = makePolyPath({
			{ 0, -82 }, { 24, -22 }, { 86, -22 }, { 36, 16 }, { 56, 78 },
			{ 0, 40 }, { -56, 78 }, { -36, 16 }, { -86, -22 }, { -24, -22 }
		});
		layers.append(makeLayer(
			2,
			QStringLiteral("Звезда"),
			QJsonArray{ makeShapeGroup(star, QColor(248, 250, 255), sCol, 5.0, QStringLiteral("Star"), 100) },
			QPointF(256, 256),
			makePulseScale()));
		layers.append(makeLayer(
			1,
			QStringLiteral("Корпус щита"),
			QJsonArray{ makeShapeGroup(shield, darkCore, pCol, 14.0, QStringLiteral("Shield"), 96) },
			QPointF(256, 256)));
		break;
	}
	case EmojiTemplateKind::Crown: {
		docName = QStringLiteral("Корона");
		const QPainterPath crown = makePolyPath({
			{ -164, 108 }, { -186, -78 }, { -74, 18 }, { 0, -124 },
			{ 74, 18 }, { 186, -78 }, { 164, 108 }
		});
		QPainterPath gems;
		gems.addEllipse(QPointF(0, -148), 22, 22);
		gems.addEllipse(QPointF(-188, -104), 17, 17);
		gems.addEllipse(QPointF(188, -104), 17, 17);

		layers.append(makeLayer(
			2,
			QStringLiteral("Кристаллы"),
			QJsonArray{ makeShapeGroup(gems, sCol, QColor(255, 255, 255), 5.0, QStringLiteral("Gems"), 100) },
			QPointF(256, 256),
			makePulseScale()));
		layers.append(makeLayer(
			1,
			QStringLiteral("Корона"),
			QJsonArray{ makeShapeGroup(crown, pCol, QColor(250, 245, 232), 8.0, QStringLiteral("Crown"), 100) },
			QPointF(256, 256),
			makePulseScale()));
		break;
	}
	case EmojiTemplateKind::PulseRing: {
		docName = QStringLiteral("Пульс-кольцо");
		QPainterPath ring;
		ring.addEllipse(QRectF(-150, -150, 300, 300));
		QPainterPath core;
		core.addEllipse(QRectF(-88, -88, 176, 176));
		const QPainterPath diamond = makePolyPath({
			{ 0, -48 }, { 48, 0 }, { 0, 48 }, { -48, 0 }
		});

		QJsonArray sk;
		QJsonObject s1;
		s1.insert(QStringLiteral("t"), 0);
		s1.insert(QStringLiteral("s"), MakeVec2(68, 68));
		s1.insert(QStringLiteral("e"), MakeVec2(126, 126));
		sk.append(s1);
		QJsonObject s2;
		s2.insert(QStringLiteral("t"), kOp);
		sk.append(s2);
		QJsonObject ringScale;
		ringScale.insert(QStringLiteral("a"), 1);
		ringScale.insert(QStringLiteral("k"), sk);

		QJsonArray ok;
		QJsonObject o1;
		o1.insert(QStringLiteral("t"), 0);
		o1.insert(QStringLiteral("s"), QJsonArray{ 92 });
		o1.insert(QStringLiteral("e"), QJsonArray{ 0 });
		ok.append(o1);
		QJsonObject o2;
		o2.insert(QStringLiteral("t"), kOp);
		ok.append(o2);
		QJsonObject ringOp;
		ringOp.insert(QStringLiteral("a"), 1);
		ringOp.insert(QStringLiteral("k"), ok);

		layers.append(makeLayer(
			3,
			QStringLiteral("Ромб"),
			QJsonArray{ makeShapeGroup(diamond, QColor(250, 252, 255), QColor(), 0.0, QStringLiteral("Diamond"), 100) },
			QPointF(256, 256),
			makePulseScale()));
		layers.append(makeLayer(
			2,
			QStringLiteral("Ядро"),
			QJsonArray{ makeShapeGroup(core, pCol, sCol, 10.0, QStringLiteral("Core"), 96) },
			QPointF(256, 256),
			makePulseScale()));
		layers.append(makeLayer(
			1,
			QStringLiteral("Волна"),
			QJsonArray{ makeShapeGroup(ring, QColor(), sCol, 14.0, QStringLiteral("Ring"), 0) },
			QPointF(256, 256),
			ringScale,
			QJsonObject(),
			ringOp));
		break;
	}
	}

	doc.insert(QStringLiteral("nm"), docName);
	doc.insert(QStringLiteral("layers"), layers);
	EnsureWorkspace1024(doc);
	return doc;
}

std::vector<LayerHitCandidate> CollectHitCandidates(const QJsonObject &root) {
	std::vector<LayerHitCandidate> out;
	const auto assets = root.value(QStringLiteral("assets")).toArray();

	auto findAssetIndex = [&](const QString &refId) -> int {
		if (refId.isEmpty()) {
			return -1;
		}
		for (int a = 0; a < assets.size(); ++a) {
			const auto asset = assets[a].toObject();
			if (asset.value(QStringLiteral("id")).toString() == refId
				&& asset.contains(QStringLiteral("layers"))) {
				return a;
			}
		}
		return -1;
	};

	auto collectScope = [&](
			auto &&self,
			int scopeIdx,
			const QJsonArray &layers,
			int parentPrecompIdx,
			int depth) -> void {
		if (depth > 8) {
			return;
		}
		for (int i = 0; i < layers.size(); ++i) {
			const auto l = layers[i].toObject();
			if (l.value(QStringLiteral("hd")).toBool(false)) {
				continue;
			}
			// Matte donors (td > 0) only mask the layer beneath them and render nothing on their own.
			if (l.value(QStringLiteral("td")).toInt(0) > 0) {
				continue;
			}
			const int ty = l.value(QStringLiteral("ty")).toInt(4);
			// Skip Null (3) and Camera (13) utility layers.
			if (ty == 3 || ty == 13) {
				continue;
			}
			const int ind = l.value(QStringLiteral("ind")).toInt(i + 1);
			QString name = l.value(QStringLiteral("nm")).toString();
			if (name.isEmpty()) {
				name = QStringLiteral("Layer %1").arg(ind);
			}
			if (ty == 0) {
				const int assetIdx = findAssetIndex(l.value(QStringLiteral("refId")).toString());
				if (assetIdx >= 0) {
					const auto subLayers = assets[assetIdx].toObject().value(QStringLiteral("layers")).toArray();
					const auto before = out.size();
					self(self, assetIdx, subLayers, (parentPrecompIdx >= 0) ? parentPrecompIdx : i, depth + 1);
					if (out.size() > before) {
						continue;
					}
				}
			}
			LayerHitCandidate c;
			c.scopeIdx = scopeIdx;
			c.arrayIndex = i;
			c.ind = ind;
			c.name = std::move(name);
			c.parentPrecompArrayIdx = parentPrecompIdx;
			out.push_back(std::move(c));
		}
	};

	collectScope(collectScope, -1, root.value(QStringLiteral("layers")).toArray(), -1, 0);
	return out;
}

QJsonObject BuildIsolatedLayerJson(
		const QJsonObject &root,
		int scopeIdx,
		int layerArrayIdx,
		bool revealIfHidden) {
	QJsonObject copy = root;
	QJsonArray topLayers = copy.value(QStringLiteral("layers")).toArray();
	QJsonArray assets = copy.value(QStringLiteral("assets")).toArray();

	auto isolateArray = [&](QJsonArray &arr, int keepIdx) {
		if (keepIdx < 0 || keepIdx >= arr.size()) {
			return;
		}
		const auto keptObj = arr[keepIdx].toObject();
		const int matteMode = keptObj.value(QStringLiteral("tt")).toInt(0);
		const bool keepPrevMatteDonor = (matteMode > 0 && keepIdx > 0);
		for (int i = 0; i < arr.size(); ++i) {
			QJsonObject l = arr[i].toObject();
			if (i == keepIdx) {
				if (revealIfHidden) {
					l.remove(QStringLiteral("hd"));
				}
			} else if (keepPrevMatteDonor && i == keepIdx - 1) {
				if (revealIfHidden) {
					l.remove(QStringLiteral("hd"));
				}
			} else if (l.value(QStringLiteral("ty")).toInt(4) != 3) {
				// Preserve Null layers so parent transform chains remain intact.
				l.insert(QStringLiteral("hd"), true);
			}
			arr[i] = l;
		}
	};

	if (scopeIdx < 0) {
		isolateArray(topLayers, layerArrayIdx);
	} else if (scopeIdx < assets.size()) {
		QJsonObject asset = assets[scopeIdx].toObject();
		QJsonArray subLayers = asset.value(QStringLiteral("layers")).toArray();
		isolateArray(subLayers, layerArrayIdx);
		asset.insert(QStringLiteral("layers"), subLayers);
		assets[scopeIdx] = asset;

		QSet<QString> neededRefIds;
		const QString targetRefId = asset.value(QStringLiteral("id")).toString();
		if (!targetRefId.isEmpty()) {
			neededRefIds.insert(targetRefId);
		}
		bool addedRef = true;
		while (addedRef) {
			addedRef = false;
			for (int a = 0; a < assets.size(); ++a) {
				if (a == scopeIdx) {
					continue;
				}
				QJsonObject parentAsset = assets[a].toObject();
				const QString parentId = parentAsset.value(QStringLiteral("id")).toString();
				QJsonArray pLayers = parentAsset.value(QStringLiteral("layers")).toArray();
				bool referencesTarget = false;
				for (int i = 0; i < pLayers.size(); ++i) {
					const auto l = pLayers[i].toObject();
					if (l.value(QStringLiteral("ty")).toInt(4) == 0
							&& neededRefIds.contains(l.value(QStringLiteral("refId")).toString())) {
						referencesTarget = true;
						break;
					}
				}
				if (!referencesTarget) {
					continue;
				}
				for (int i = 0; i < pLayers.size(); ++i) {
					QJsonObject l = pLayers[i].toObject();
					const int ty = l.value(QStringLiteral("ty")).toInt(4);
					const bool isNeeded = (ty == 0 && neededRefIds.contains(l.value(QStringLiteral("refId")).toString()));
					const bool isMatteDonor = (i + 1 < pLayers.size()) && [&] {
						const auto nxt = pLayers[i + 1].toObject();
						return nxt.value(QStringLiteral("ty")).toInt(4) == 0
							&& neededRefIds.contains(nxt.value(QStringLiteral("refId")).toString())
							&& nxt.value(QStringLiteral("tt")).toInt(0) > 0;
					}();
					if (isNeeded || isMatteDonor) {
						if (revealIfHidden) {
							l.remove(QStringLiteral("hd"));
						}
					} else if (ty != 3) {
						l.insert(QStringLiteral("hd"), true);
					}
					pLayers[i] = l;
				}
				parentAsset.insert(QStringLiteral("layers"), pLayers);
				assets[a] = parentAsset;
				if (!parentId.isEmpty() && !neededRefIds.contains(parentId)) {
					neededRefIds.insert(parentId);
					addedRef = true;
				}
			}
		}

		for (int i = 0; i < topLayers.size(); ++i) {
			QJsonObject l = topLayers[i].toObject();
			const int ty = l.value(QStringLiteral("ty")).toInt(4);
			const bool isTargetPrecomp = (ty == 0 && neededRefIds.contains(l.value(QStringLiteral("refId")).toString()));
			const bool isNextPrecompMatteDonor = (i + 1 < topLayers.size()) && [&] {
				const auto nxt = topLayers[i + 1].toObject();
				return nxt.value(QStringLiteral("ty")).toInt(4) == 0
					&& neededRefIds.contains(nxt.value(QStringLiteral("refId")).toString())
					&& nxt.value(QStringLiteral("tt")).toInt(0) > 0;
			}();
			if (isTargetPrecomp || isNextPrecompMatteDonor) {
				if (revealIfHidden) {
					l.remove(QStringLiteral("hd"));
				}
			} else if (ty != 3) {
				l.insert(QStringLiteral("hd"), true);
			}
			topLayers[i] = l;
		}
		copy.insert(QStringLiteral("assets"), assets);
	}

	copy.insert(QStringLiteral("layers"), topLayers);
	return copy;
}

bool FlipLayer(QJsonObject &root, int scopeIdx, int layerArrayIdx, bool horizontal, bool vertical) {
	if (!horizontal && !vertical) {
		return false;
	}
	bool updated = false;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return false;
		}
		QJsonObject l = layers[layerArrayIdx].toObject();
		QJsonObject ks = l.value(QStringLiteral("ks")).toObject();
		QJsonObject s = ks.value(QStringLiteral("s")).toObject();
		if (s.isEmpty()) {
			s = MakeStaticProp(QJsonArray{
				horizontal ? -100.0 : 100.0,
				vertical ? -100.0 : 100.0,
				100.0,
			});
		} else {
			if (horizontal) ShiftAnimatableVector(s, 0, -1.0, true);
			if (vertical) ShiftAnimatableVector(s, 1, -1.0, true);
		}
		ks.insert(QStringLiteral("s"), s);
		l.insert(QStringLiteral("ks"), ks);
		layers[layerArrayIdx] = l;
		updated = true;
		return true;
	});
	return updated;
}

bool CenterLayerInComp(QJsonObject &root, int scopeIdx, int layerArrayIdx) {
	const double cx = std::max(16, root.value(QStringLiteral("w")).toInt(1024)) * 0.5;
	const double cy = std::max(16, root.value(QStringLiteral("h")).toInt(1024)) * 0.5;
	bool updated = false;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return false;
		}
		QJsonObject l = layers[layerArrayIdx].toObject();
		QJsonObject ks = l.value(QStringLiteral("ks")).toObject();
		ks.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(cx, cy)));
		l.insert(QStringLiteral("ks"), ks);
		layers[layerArrayIdx] = l;
		updated = true;
		return true;
	});
	return updated;
}

bool AddVectorShapeLayer(
		QJsonObject &root,
		VectorShapeKind kind,
		const QColor &fillColor,
		const QColor &strokeColor,
		double strokeWidth,
		double sizePx) {
	const int docW = std::max(32, root.value(QStringLiteral("w")).toInt(1024));
	const int docH = std::max(32, root.value(QStringLiteral("h")).toInt(1024));
	const double ip = root.value(QStringLiteral("ip")).toDouble(0.0);
	const double op = root.value(QStringLiteral("op")).toDouble(180.0);
	const double sz = std::clamp(sizePx, 24.0, 880.0);
	const double r = sz * 0.5;

	QJsonArray groupItems;
	QString nm = QStringLiteral("Фигура");
	bool isRing = (kind == VectorShapeKind::Ring);

	if (kind == VectorShapeKind::Circle || kind == VectorShapeKind::Ring) {
		nm = isRing ? QStringLiteral("Кольцо") : QStringLiteral("Круг");
		QJsonObject el;
		el.insert(QStringLiteral("ty"), QStringLiteral("el"));
		el.insert(QStringLiteral("d"), 1);
		el.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(sz, sz)));
		el.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(0, 0)));
		groupItems.append(el);
	} else if (kind == VectorShapeKind::RoundedRect) {
		nm = QStringLiteral("Скругл. блок");
		QJsonObject rc;
		rc.insert(QStringLiteral("ty"), QStringLiteral("rc"));
		rc.insert(QStringLiteral("d"), 1);
		rc.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(sz, sz * 0.78)));
		rc.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(0, 0)));
		rc.insert(QStringLiteral("r"), MakeStaticProp(Round3(sz * 0.2)));
		groupItems.append(rc);
	} else if (kind == VectorShapeKind::Diamond) {
		nm = QStringLiteral("Ромб");
		QPainterPath path;
		path.moveTo(0.0, -r);
		path.lineTo(r * 0.85, 0.0);
		path.lineTo(0.0, r);
		path.lineTo(-r * 0.85, 0.0);
		path.closeSubpath();
		for (const auto &v : VectorizeTextPathToShapes(path, QPointF(0, 0))) {
			groupItems.append(v);
		}
	} else if (kind == VectorShapeKind::Star) {
		nm = QStringLiteral("Звезда");
		QPainterPath path;
		const double inner = r * 0.44;
		for (int i = 0; i < 10; ++i) {
			const double rad = (i % 2 == 0) ? r : inner;
			const double ang = (-90.0 + i * 36.0) * 3.141592653589793 / 180.0;
			const QPointF pt(std::cos(ang) * rad, std::sin(ang) * rad);
			if (i == 0) path.moveTo(pt);
			else path.lineTo(pt);
		}
		path.closeSubpath();
		for (const auto &v : VectorizeTextPathToShapes(path, QPointF(0, 0))) {
			groupItems.append(v);
		}
	} else if (kind == VectorShapeKind::Heart) {
		nm = QStringLiteral("Сердце");
		QPainterPath path;
		path.moveTo(0.0, r * 0.82);
		path.cubicTo(-r * 1.15, r * 0.12, -r * 0.98, -r * 0.85, 0.0, -r * 0.30);
		path.cubicTo(r * 0.98, -r * 0.85, r * 1.15, r * 0.12, 0.0, r * 0.82);
		path.closeSubpath();
		for (const auto &v : VectorizeTextPathToShapes(path, QPointF(0, 0))) {
			groupItems.append(v);
		}
	}

	if (!isRing && fillColor.isValid()) {
		QJsonObject fl;
		fl.insert(QStringLiteral("ty"), QStringLiteral("fl"));
		fl.insert(QStringLiteral("nm"), QStringLiteral("ShapeFill"));
		fl.insert(QStringLiteral("c"), MakeStaticProp(MakeRgbArray(fillColor)));
		fl.insert(QStringLiteral("o"), MakeStaticProp(100));
		fl.insert(QStringLiteral("r"), 1);
		groupItems.append(fl);
	}
	const double effectiveStroke = isRing ? std::max(8.0, strokeWidth) : strokeWidth;
	if (effectiveStroke > 0.1 && (isRing ? fillColor.isValid() : strokeColor.isValid())) {
		QJsonObject st;
		st.insert(QStringLiteral("ty"), QStringLiteral("st"));
		st.insert(QStringLiteral("nm"), QStringLiteral("ShapeStroke"));
		st.insert(QStringLiteral("c"), MakeStaticProp(MakeRgbArray(isRing ? fillColor : strokeColor)));
		st.insert(QStringLiteral("o"), MakeStaticProp(100));
		st.insert(QStringLiteral("w"), MakeStaticProp(Round3(effectiveStroke)));
		st.insert(QStringLiteral("lc"), 2);
		st.insert(QStringLiteral("lj"), 2);
		groupItems.append(st);
	}

	QJsonObject gTr;
	gTr.insert(QStringLiteral("ty"), QStringLiteral("tr"));
	gTr.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(0, 0)));
	gTr.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0, 0)));
	gTr.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(100, 100)));
	gTr.insert(QStringLiteral("r"), MakeStaticProp(0));
	gTr.insert(QStringLiteral("o"), MakeStaticProp(100));
	groupItems.append(gTr);

	QJsonObject group;
	group.insert(QStringLiteral("ty"), QStringLiteral("gr"));
	group.insert(QStringLiteral("nm"), nm);
	group.insert(QStringLiteral("it"), groupItems);

	QJsonObject ks;
	ks.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0, 0)));
	ks.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(docW * 0.5, docH * 0.5)));
	ks.insert(QStringLiteral("s"), MakeStaticProp(MakeVec2(100, 100)));
	ks.insert(QStringLiteral("r"), MakeStaticProp(0));
	ks.insert(QStringLiteral("o"), MakeStaticProp(100));

	QJsonObject layer;
	layer.insert(QStringLiteral("ddd"), 0);
	layer.insert(QStringLiteral("ind"), NextUniqueLayerInd(root));
	layer.insert(QStringLiteral("ty"), 4);
	layer.insert(QStringLiteral("nm"), nm);
	layer.insert(QStringLiteral("sr"), 1);
	layer.insert(QStringLiteral("ks"), ks);
	layer.insert(QStringLiteral("ao"), 0);
	layer.insert(QStringLiteral("shapes"), QJsonArray{ group });
	layer.insert(QStringLiteral("ip"), Round3(ip));
	layer.insert(QStringLiteral("op"), Round3(op));
	layer.insert(QStringLiteral("st"), 0);
	layer.insert(QStringLiteral("bm"), 0);

	QJsonArray layers = root.value(QStringLiteral("layers")).toArray();
	layers.prepend(layer);
	root.insert(QStringLiteral("layers"), layers);
	return true;
}

bool ApplyLayerMotionPreset(
		QJsonObject &root,
		int scopeIdx,
		int layerArrayIdx,
		LayerMotionKind kind) {
	const double rootIp = root.value(QStringLiteral("ip")).toDouble(0.0);
	const double rootOp = root.value(QStringLiteral("op")).toDouble(60.0);
	const auto cur = ReadLayerTransform(root, scopeIdx, layerArrayIdx);
	const double ip = std::min(cur.ip, rootIp);
	const double op = std::max(ip + 16.0, std::max(cur.op, rootOp));
	const double span = op - ip;

	bool updated = false;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return false;
		}
		QJsonObject l = layers[layerArrayIdx].toObject();
		QJsonObject ks = l.value(QStringLiteral("ks")).toObject();

		const auto makeKf = [](double t, const QJsonValue &s, const QJsonValue &e) {
			QJsonObject k;
			k.insert(QStringLiteral("t"), Round3(t));
			if (!s.isUndefined() && !s.isNull()) k.insert(QStringLiteral("s"), s);
			if (!e.isUndefined() && !e.isNull()) k.insert(QStringLiteral("e"), e);
			k.insert(QStringLiteral("i"), QJsonObject{
				{ QStringLiteral("x"), QJsonArray{ 0.42 } },
				{ QStringLiteral("y"), QJsonArray{ 1.0 } },
			});
			k.insert(QStringLiteral("o"), QJsonObject{
				{ QStringLiteral("x"), QJsonArray{ 0.58 } },
				{ QStringLiteral("y"), QJsonArray{ 0.0 } },
			});
			return k;
		};

		switch (kind) {
		case LayerMotionKind::Pulse: {
			const auto s0 = MakeVec2(cur.scaleX, cur.scaleY);
			const auto s1 = MakeVec2(cur.scaleX * 1.18, cur.scaleY * 1.18);
			QJsonObject prop;
			prop.insert(QStringLiteral("a"), 1);
			prop.insert(QStringLiteral("k"), QJsonArray{
				makeKf(ip, s0, s1),
				makeKf(ip + span * 0.5, s1, s0),
				QJsonObject{ { QStringLiteral("t"), Round3(op) } },
			});
			ks.insert(QStringLiteral("s"), prop);
			break;
		}
		case LayerMotionKind::PopIn: {
			const auto s0 = MakeVec2(cur.scaleX * 0.08, cur.scaleY * 0.08);
			const auto s1 = MakeVec2(cur.scaleX * 1.14, cur.scaleY * 1.14);
			const auto s2 = MakeVec2(cur.scaleX, cur.scaleY);
			QJsonObject prop;
			prop.insert(QStringLiteral("a"), 1);
			prop.insert(QStringLiteral("k"), QJsonArray{
				makeKf(ip, s0, s1),
				makeKf(ip + std::min(12.0, span * 0.25), s1, s2),
				QJsonObject{ { QStringLiteral("t"), Round3(ip + std::min(20.0, span * 0.40)) } },
			});
			ks.insert(QStringLiteral("s"), prop);
			break;
		}
		case LayerMotionKind::Spin: {
			QJsonObject prop;
			prop.insert(QStringLiteral("a"), 1);
			prop.insert(QStringLiteral("k"), QJsonArray{
				makeKf(ip, QJsonArray{ Round3(cur.rotation) }, QJsonArray{ Round3(cur.rotation + 360.0) }),
				QJsonObject{ { QStringLiteral("t"), Round3(op) } },
			});
			ks.insert(QStringLiteral("r"), prop);
			break;
		}
		case LayerMotionKind::FloatY: {
			const auto p0 = MakeVec2(cur.x, cur.y - 14.0);
			const auto p1 = MakeVec2(cur.x, cur.y + 14.0);
			QJsonObject prop;
			prop.insert(QStringLiteral("a"), 1);
			prop.insert(QStringLiteral("k"), QJsonArray{
				makeKf(ip, p0, p1),
				makeKf(ip + span * 0.5, p1, p0),
				QJsonObject{ { QStringLiteral("t"), Round3(op) } },
			});
			ks.insert(QStringLiteral("p"), prop);
			break;
		}
		case LayerMotionKind::Bounce: {
			const auto p0 = MakeVec2(cur.x, cur.y);
			const auto pUp = MakeVec2(cur.x, cur.y - 26.0);
			QJsonObject prop;
			prop.insert(QStringLiteral("a"), 1);
			prop.insert(QStringLiteral("k"), QJsonArray{
				makeKf(ip, p0, pUp),
				makeKf(ip + span * 0.35, pUp, p0),
				makeKf(ip + span * 0.65, p0, pUp),
				makeKf(ip + span * 0.85, pUp, p0),
				QJsonObject{ { QStringLiteral("t"), Round3(op) } },
			});
			ks.insert(QStringLiteral("p"), prop);
			break;
		}
		case LayerMotionKind::Shake: {
			QJsonObject prop;
			prop.insert(QStringLiteral("a"), 1);
			prop.insert(QStringLiteral("k"), QJsonArray{
				makeKf(ip, QJsonArray{ Round3(cur.rotation) }, QJsonArray{ Round3(cur.rotation - 10.0) }),
				makeKf(ip + span * 0.25, QJsonArray{ Round3(cur.rotation - 10.0) }, QJsonArray{ Round3(cur.rotation + 10.0) }),
				makeKf(ip + span * 0.50, QJsonArray{ Round3(cur.rotation + 10.0) }, QJsonArray{ Round3(cur.rotation - 6.0) }),
				makeKf(ip + span * 0.75, QJsonArray{ Round3(cur.rotation - 6.0) }, QJsonArray{ Round3(cur.rotation) }),
				QJsonObject{ { QStringLiteral("t"), Round3(op) } },
			});
			ks.insert(QStringLiteral("r"), prop);
			break;
		}
		}

		l.insert(QStringLiteral("ks"), ks);
		layers[layerArrayIdx] = l;
		updated = true;
		return true;
	});
	return updated;
}

namespace {

void RescaleComposition(QJsonObject &copy, int targetW, int targetH) {
	const int w = std::max(16, copy.value(QStringLiteral("w")).toInt(1024));
	const int h = std::max(16, copy.value(QStringLiteral("h")).toInt(1024));
	if (w == targetW && h == targetH) {
		copy.insert(QStringLiteral("w"), targetW);
		copy.insert(QStringLiteral("h"), targetH);
		return;
	}
	const double scale = std::min(double(targetW) / w, double(targetH) / h);
	const double offX = (targetW - w * scale) * 0.5;
	const double offY = (targetH - h * scale) * 0.5;

	QJsonArray layers = copy.value(QStringLiteral("layers")).toArray();
	std::set<int> validInds;
	for (int i = 0; i < layers.size(); ++i) {
		const int ind = layers[i].toObject().value(QStringLiteral("ind")).toInt(i + 1);
		validInds.insert(ind);
	}
	for (int i = 0; i < layers.size(); ++i) {
		QJsonObject l = layers[i].toObject();
		if (l.isEmpty()) {
			continue;
		}
		const int parentInd = l.value(QStringLiteral("parent")).toInt(-1);
		const bool hasValidParent = (parentInd >= 0 && validInds.count(parentInd) > 0);
		if (hasValidParent) {
			continue;
		}
		if (l.contains(QStringLiteral("parent"))) {
			l.remove(QStringLiteral("parent"));
		}
		QJsonObject ks = l.value(QStringLiteral("ks")).toObject();

		QJsonObject p = ks.value(QStringLiteral("p")).toObject();
		if (p.isEmpty()) {
			p = MakeStaticProp(MakeVec2(offX, offY));
		} else {
			ShiftAnimatableVector(p, 0, scale, true);
			ShiftAnimatableVector(p, 1, scale, true);
			if (std::abs(offX) > 1e-4) ShiftAnimatableVector(p, 0, offX, false);
			if (std::abs(offY) > 1e-4) ShiftAnimatableVector(p, 1, offY, false);
		}
		ks.insert(QStringLiteral("p"), p);

		QJsonObject s = ks.value(QStringLiteral("s")).toObject();
		if (s.isEmpty()) {
			QJsonArray sArr;
			sArr.append(Round3(100.0 * scale));
			sArr.append(Round3(100.0 * scale));
			sArr.append(100);
			s = MakeStaticProp(sArr);
		} else {
			ShiftAnimatableVector(s, 0, scale, true);
			ShiftAnimatableVector(s, 1, scale, true);
		}
		ks.insert(QStringLiteral("s"), s);

		l.insert(QStringLiteral("ks"), ks);
		layers[i] = l;
	}
	copy.insert(QStringLiteral("layers"), layers);
	copy.insert(QStringLiteral("w"), targetW);
	copy.insert(QStringLiteral("h"), targetH);
}

QJsonObject SanitizeTgsObjectRecursive(const QJsonObject &obj) {
	QJsonObject out;
	for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
		const QString &key = it.key();
		// Telegram's .tgs specification rejects expressions ("x"), effects ("ef"),
		// layer styles ("sy"), and non-normal blend modes ("bm" != 0).
		if (key == QStringLiteral("x")
			|| key == QStringLiteral("ef")
			|| key == QStringLiteral("sy")) {
			continue;
		}
		if (key == QStringLiteral("bm")) {
			if (it.value().toInt(0) != 0) {
				continue;
			}
		}
		const QJsonValue &val = it.value();
		if (val.isObject()) {
			out.insert(key, SanitizeTgsObjectRecursive(val.toObject()));
		} else if (val.isArray()) {
			QJsonArray srcArr = val.toArray();
			QJsonArray dstArr;
			for (const QJsonValue &elem : srcArr) {
				if (elem.isObject()) {
					dstArr.append(SanitizeTgsObjectRecursive(elem.toObject()));
				} else {
					dstArr.append(elem);
				}
			}
			out.insert(key, dstArr);
		} else {
			out.insert(key, val);
		}
	}
	return out;
}

void SanitizeTgsLayersArray(QJsonArray &layers, double compIp, double compOp) {
	QJsonArray cleaned;
	for (int i = 0; i < layers.size(); ++i) {
		QJsonObject l = layers[i].toObject();
		if (l.isEmpty()) {
			continue;
		}
		const int ty = l.value(QStringLiteral("ty")).toInt(4);
		if (ty != 0 && ty != 1 && ty != 3 && ty != 4) {
			continue;
		}
		if (!l.contains(QStringLiteral("ind"))) {
			l.insert(QStringLiteral("ind"), i + 1);
		}
		if (!l.contains(QStringLiteral("ip"))) {
			l.insert(QStringLiteral("ip"), compIp);
		}
		if (!l.contains(QStringLiteral("op"))) {
			l.insert(QStringLiteral("op"), compOp);
		}
		if (!l.contains(QStringLiteral("st"))) {
			l.insert(QStringLiteral("st"), compIp);
		}
		if (!l.contains(QStringLiteral("sr"))) {
			l.insert(QStringLiteral("sr"), 1);
		}
		l.insert(QStringLiteral("ddd"), 0);
		cleaned.append(l);
	}
	layers = cleaned;
}

} // namespace

void EnsureWorkspace1024(QJsonObject &root) {
	RescaleComposition(root, 1024, 1024);
}

QJsonObject EnsureValidTelegramTgsDoc(const QJsonObject &root) {
	QJsonObject copy = SanitizeTgsObjectRecursive(root);
	RescaleComposition(copy, 512, 512);
	copy.insert(QStringLiteral("v"), QStringLiteral("5.5.2"));
	copy.insert(QStringLiteral("tgs"), 1);
	copy.insert(QStringLiteral("ddd"), 0);

	const double fr = copy.value(QStringLiteral("fr")).toDouble(60.0);
	if (std::abs(fr - 60.0) > 0.1 && std::abs(fr - 30.0) > 0.1) {
		copy.insert(QStringLiteral("fr"), (fr < 45.0) ? 30 : 60);
	}
	const double effFr = (copy.value(QStringLiteral("fr")).toDouble(60.0) <= 35.0) ? 30.0 : 60.0;
	double ip = std::max(0.0, copy.value(QStringLiteral("ip")).toDouble(0.0));
	double op = copy.value(QStringLiteral("op")).toDouble(60.0);
	const double maxSpan = effFr * 3.0;
	if (op <= ip) {
		op = ip + effFr;
	}
	if (op - ip > maxSpan) {
		op = Round3(ip + maxSpan);
	}
	copy.insert(QStringLiteral("ip"), Round3(ip));
	copy.insert(QStringLiteral("op"), Round3(op));

	QJsonArray layers = copy.value(QStringLiteral("layers")).toArray();
	SanitizeTgsLayersArray(layers, ip, op);
	if (layers.isEmpty()) {
		QJsonObject ks;
		ks.insert(QStringLiteral("a"), MakeStaticProp(MakeVec2(0.0, 0.0)));
		ks.insert(QStringLiteral("p"), MakeStaticProp(MakeVec2(256.0, 256.0)));
		ks.insert(QStringLiteral("s"), MakeStaticProp(QJsonArray{ 100, 100, 100 }));
		ks.insert(QStringLiteral("r"), MakeStaticProp(0));
		ks.insert(QStringLiteral("o"), MakeStaticProp(0));
		QJsonObject dummy;
		dummy.insert(QStringLiteral("ddd"), 0);
		dummy.insert(QStringLiteral("ind"), NextUniqueLayerInd(copy));
		dummy.insert(QStringLiteral("ty"), 4);
		dummy.insert(QStringLiteral("nm"), QStringLiteral("EmptyLayer"));
		dummy.insert(QStringLiteral("sr"), 1);
		dummy.insert(QStringLiteral("ks"), ks);
		dummy.insert(QStringLiteral("shapes"), QJsonArray{});
		dummy.insert(QStringLiteral("ip"), Round3(ip));
		dummy.insert(QStringLiteral("op"), Round3(op));
		dummy.insert(QStringLiteral("st"), Round3(ip));
		layers.append(dummy);
	}
	copy.insert(QStringLiteral("layers"), layers);

	if (copy.contains(QStringLiteral("assets"))) {
		QJsonArray assets = copy.value(QStringLiteral("assets")).toArray();
		QJsonArray validAssets;
		for (const auto &av : assets) {
			QJsonObject a = av.toObject();
			if (!a.contains(QStringLiteral("layers"))) {
				continue;
			}
			QJsonArray sub = a.value(QStringLiteral("layers")).toArray();
			SanitizeTgsLayersArray(sub, ip, op);
			a.insert(QStringLiteral("layers"), sub);
			validAssets.append(a);
		}
		copy.insert(QStringLiteral("assets"), validAssets);
	}
	return copy;
}

bool SetLayerParent(QJsonObject &root, int scopeIdx, int layerArrayIdx, int parentInd) {
	auto readComp = [](const QJsonObject &prop, int idx, double defVal) -> double {
		if (prop.isEmpty()) {
			return defVal;
		}
		if (prop.value(QStringLiteral("s")).toBool(false) && (idx == 0 || idx == 1)) {
			const auto sub = prop.value((idx == 0) ? QStringLiteral("x") : QStringLiteral("y")).toObject();
			const QJsonValue sv = (sub.value(QStringLiteral("a")).toInt(0) == 0)
				? sub.value(QStringLiteral("k"))
				: [&]() -> QJsonValue {
					const auto ka = sub.value(QStringLiteral("k")).toArray();
					return (!ka.isEmpty() && ka[0].isObject()) ? ka[0].toObject().value(QStringLiteral("s")) : QJsonValue();
				}();
			if (sv.isDouble()) return sv.toDouble();
			if (sv.isArray() && !sv.toArray().isEmpty()) return sv.toArray()[0].toDouble(defVal);
			return defVal;
		}
		const QJsonValue v = (prop.value(QStringLiteral("a")).toInt(0) == 0)
			? prop.value(QStringLiteral("k"))
			: [&]() -> QJsonValue {
				const auto ka = prop.value(QStringLiteral("k")).toArray();
				return (!ka.isEmpty() && ka[0].isObject()) ? ka[0].toObject().value(QStringLiteral("s")) : QJsonValue();
			}();
		if (v.isDouble() && idx == 0) return v.toDouble();
		if (v.isArray()) {
			const auto arr = v.toArray();
			if (idx >= 0 && idx < arr.size() && arr[idx].isDouble()) {
				return arr[idx].toDouble();
			}
		}
		return defVal;
	};

	auto findByInd = [](const QJsonArray &layers, int ind) -> int {
		for (int i = 0; i < layers.size(); ++i) {
			if (layers[i].toObject().value(QStringLiteral("ind")).toInt(i + 1) == ind) {
				return i;
			}
		}
		return -1;
	};

	auto localTransform = [&](const QJsonObject &layer, double &sx, double &sy, double &rot) -> QTransform {
		const QJsonObject ks = layer.value(QStringLiteral("ks")).toObject();
		const double px = readComp(ks.value(QStringLiteral("p")).toObject(), 0, 0.0);
		const double py = readComp(ks.value(QStringLiteral("p")).toObject(), 1, 0.0);
		const double ax = readComp(ks.value(QStringLiteral("a")).toObject(), 0, 0.0);
		const double ay = readComp(ks.value(QStringLiteral("a")).toObject(), 1, 0.0);
		sx = readComp(ks.value(QStringLiteral("s")).toObject(), 0, 100.0);
		sy = readComp(ks.value(QStringLiteral("s")).toObject(), 1, 100.0);
		rot = readComp(ks.value(QStringLiteral("r")).toObject(), 0, 0.0);
		QTransform t;
		t.translate(px, py);
		t.rotate(rot);
		t.scale(sx / 100.0, sy / 100.0);
		t.translate(-ax, -ay);
		return t;
	};

	auto chainFromLayer = [&](const QJsonArray &layers, int startIdx, double &outSx, double &outSy, double &outRot) -> QTransform {
		outSx = 100.0;
		outSy = 100.0;
		outRot = 0.0;
		std::vector<int> indices;
		std::set<int> visited;
		int cur = startIdx;
		while (cur >= 0 && cur < layers.size() && visited.insert(cur).second) {
			indices.push_back(cur);
			const int pInd = layers[cur].toObject().value(QStringLiteral("parent")).toInt(-1);
			cur = (pInd >= 0) ? findByInd(layers, pInd) : -1;
		}
		QTransform m;
		for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
			double lx = 100.0, ly = 100.0, lr = 0.0;
			m = m * localTransform(layers[*it].toObject(), lx, ly, lr);
			outSx *= (lx / 100.0);
			outSy *= (ly / 100.0);
			outRot += lr;
		}
		return m;
	};

	bool updated = false;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size()) {
			return false;
		}
		QJsonObject l = layers[layerArrayIdx].toObject();
		const int childInd = l.value(QStringLiteral("ind")).toInt(layerArrayIdx + 1);
		if (!l.contains(QStringLiteral("ind"))) {
			l.insert(QStringLiteral("ind"), childInd);
		}
		const int oldParentInd = l.value(QStringLiteral("parent")).toInt(-1);
		if (oldParentInd == parentInd) {
			return false;
		}

		int newParentArrayIdx = -1;
		if (parentInd >= 0) {
			if (parentInd == childInd) {
				return false;
			}
			newParentArrayIdx = findByInd(layers, parentInd);
			if (newParentArrayIdx < 0) {
				return false;
			}
			QJsonObject pObj = layers[newParentArrayIdx].toObject();
			if (!pObj.contains(QStringLiteral("ind"))) {
				pObj.insert(QStringLiteral("ind"), parentInd);
				layers[newParentArrayIdx] = pObj;
			}
			// Guard against cycles
			std::set<int> visited;
			int walk = newParentArrayIdx;
			while (walk >= 0 && walk < layers.size() && visited.insert(walk).second) {
				const int wInd = layers[walk].toObject().value(QStringLiteral("ind")).toInt(walk + 1);
				if (wInd == childInd) {
					return false;
				}
				const int nextInd = layers[walk].toObject().value(QStringLiteral("parent")).toInt(-1);
				walk = (nextInd >= 0) ? findByInd(layers, nextInd) : -1;
			}
		}

		double oldPsx = 100.0, oldPsy = 100.0, oldProt = 0.0;
		QTransform oldParentM;
		if (oldParentInd >= 0) {
			const int oldPIdx = findByInd(layers, oldParentInd);
			if (oldPIdx >= 0) {
				oldParentM = chainFromLayer(layers, oldPIdx, oldPsx, oldPsy, oldProt);
			}
		}

		double newPsx = 100.0, newPsy = 100.0, newProt = 0.0;
		QTransform newParentM;
		if (newParentArrayIdx >= 0) {
			newParentM = chainFromLayer(layers, newParentArrayIdx, newPsx, newPsy, newProt);
		}

		QJsonObject ks = l.value(QStringLiteral("ks")).toObject();
		const double curPx = readComp(ks.value(QStringLiteral("p")).toObject(), 0, 0.0);
		const double curPy = readComp(ks.value(QStringLiteral("p")).toObject(), 1, 0.0);
		const QPointF worldP = oldParentM.map(QPointF(curPx, curPy));

		bool invOk = false;
		const QTransform invNew = newParentM.inverted(&invOk);
		const QPointF nextP = invOk ? invNew.map(worldP) : worldP;
		const double dx = nextP.x() - curPx;
		const double dy = nextP.y() - curPy;

		if (std::abs(dx) > 1e-4 || std::abs(dy) > 1e-4) {
			QJsonObject p = ks.value(QStringLiteral("p")).toObject();
			if (p.isEmpty()) {
				p = MakeStaticProp(MakeVec2(nextP.x(), nextP.y()));
			} else {
				if (std::abs(dx) > 1e-4) ShiftAnimatableVector(p, 0, dx, false);
				if (std::abs(dy) > 1e-4) ShiftAnimatableVector(p, 1, dy, false);
			}
			ks.insert(QStringLiteral("p"), p);
		}

		const double sfX = (std::abs(newPsx) > 1.0) ? (oldPsx / newPsx) : 1.0;
		const double sfY = (std::abs(newPsy) > 1.0) ? (oldPsy / newPsy) : 1.0;
		if (std::abs(sfX - 1.0) > 1e-4 || std::abs(sfY - 1.0) > 1e-4) {
			QJsonObject s = ks.value(QStringLiteral("s")).toObject();
			if (s.isEmpty()) {
				QJsonArray arr;
				arr.append(Round3(100.0 * sfX));
				arr.append(Round3(100.0 * sfY));
				arr.append(100);
				s = MakeStaticProp(arr);
			} else {
				ShiftAnimatableVector(s, 0, sfX, true);
				ShiftAnimatableVector(s, 1, sfY, true);
			}
			ks.insert(QStringLiteral("s"), s);
		}

		const double dRot = oldProt - newProt;
		if (std::abs(dRot) > 1e-4) {
			QJsonObject r = ks.value(QStringLiteral("r")).toObject();
			if (r.isEmpty()) {
				r = MakeStaticProp(Round3(dRot));
			} else {
				ShiftAnimatableVector(r, 0, dRot, false);
			}
			ks.insert(QStringLiteral("r"), r);
		}

		l.insert(QStringLiteral("ks"), ks);
		if (parentInd >= 0) {
			l.insert(QStringLiteral("parent"), parentInd);
		} else {
			l.remove(QStringLiteral("parent"));
		}
		layers[layerArrayIdx] = l;
		updated = true;
		return true;
	});
	return updated;
}

} // namespace Xenongram::LottieEdit
