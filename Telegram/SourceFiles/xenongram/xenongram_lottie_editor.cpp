/*
This file is part of Xenongram (based on Telegram Desktop).
*/
#include "xenongram/xenongram_lottie_editor.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonValue>
#include <QtGui/QPainterPath>

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>

namespace Xenongram::LottieEdit {
namespace {

constexpr auto kMaxUnpackedBytes = 4 * 1024 * 1024;

[[nodiscard]] double Round3(double v) {
	if (!std::isfinite(v)) {
		return 0.0;
	}
	const double r = std::round(v * 1000.0) / 1000.0;
	return (r == -0.0) ? 0.0 : r;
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
	QJsonArray arr;
	arr.append(Round3(c.redF()));
	arr.append(Round3(c.greenF()));
	arr.append(Round3(c.blueF()));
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
	double r = arr[0].toDouble();
	double g = arr[1].toDouble();
	double b = arr[2].toDouble();
	// Some Lottie exports store 0..255 instead of 0..1.
	if (r > 1.001 || g > 1.001 || b > 1.001) {
		r /= 255.0;
		g /= 255.0;
		b /= 255.0;
	}
	if (out) {
		out->setRgbF(
			float(std::clamp(r, 0.0, 1.0)),
			float(std::clamp(g, 0.0, 1.0)),
			float(std::clamp(b, 0.0, 1.0)));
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
	if (animated == 0) {
		QJsonValue k = prop.value(QStringLiteral("k"));
		if (k.isDouble() && idx == 0) {
			prop.insert(QStringLiteral("k"), applyScalar(k.toDouble()));
		} else if (k.isArray()) {
			QJsonArray arr = k.toArray();
			if (idx >= 0 && idx < arr.size() && arr[idx].isDouble()) {
				arr[idx] = applyScalar(arr[idx].toDouble());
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
					if (idx >= 0 && idx < arr.size() && arr[idx].isDouble()) {
						arr[idx] = applyScalar(arr[idx].toDouble());
						kf.insert(key, arr);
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
	bool replace = false;
	int changed = 0;
};

[[nodiscard]] bool ColorMatchesTarget(const QColor &c, QRgb targetRgb) {
	// Allow tiny quantization tolerance from float<->uint8 roundtrip.
	const int dr = std::abs(c.red() - qRed(targetRgb));
	const int dg = std::abs(c.green() - qGreen(targetRgb));
	const int db = std::abs(c.blue() - qBlue(targetRgb));
	return (dr <= 2 && dg <= 2 && db <= 2);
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
	if (ctx.replace && ColorMatchesTarget(c, ctx.targetRgb)) {
		arr[0] = Round3(ctx.replacement.redF());
		arr[1] = Round3(ctx.replacement.greenF());
		arr[2] = Round3(ctx.replacement.blueF());
		++ctx.changed;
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
			if (ctx.replace && ColorMatchesTarget(solid, ctx.targetRgb)) {
				layer.insert(
					QStringLiteral("sc"),
					ctx.replacement.name(QColor::HexRgb));
				++ctx.changed;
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
	// If already plain JSON, return directly.
	if (bytes.size() >= 2 && uint8_t(bytes[0]) != 0x1F) {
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

QByteArray PackJsonToTgs(const QJsonObject &root, bool compactPrecision) {
	const QJsonObject clean = compactPrecision ? RoundJsonValue(root).toObject() : root;
	const QByteArray json = QJsonDocument(clean).toJson(QJsonDocument::Compact);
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
	meta.w = std::max(16, root.value(QStringLiteral("w")).toInt(512));
	meta.h = std::max(16, root.value(QStringLiteral("h")).toInt(512));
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

std::vector<ColorSwatch> ExtractPalette(
		const QJsonObject &root,
		int scopeIdx,
		int layerArrayIdx) {
	QJsonObject copy = root;
	std::map<QRgb, ColorSwatch> map;
	ColorVisitContext ctx;
	ctx.palette = &map;
	ctx.replace = false;
	VisitLayerScopes(copy, scopeIdx, [&](int sIdx, QJsonArray &layers) -> bool {
		(void)sIdx;
		for (int i = 0; i < layers.size(); ++i) {
			if (layerArrayIdx >= 0 && i != layerArrayIdx) {
				continue;
			}
			QJsonObject l = layers[i].toObject();
			VisitLayerForColors(l, ctx);
		}
		return false;
	});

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
	bool updated = false;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		if (layerArrayIdx < 0 || layerArrayIdx >= layers.size() || layers.size() <= 1) {
			return false;
		}
		const int removedInd = layers[layerArrayIdx].toObject().value(QStringLiteral("ind")).toInt(-1);
		layers.removeAt(layerArrayIdx);
		for (int i = 0; i < layers.size(); ++i) {
			QJsonObject l = layers[i].toObject();
			if (l.value(QStringLiteral("parent")).toInt(-1) == removedInd) {
				l.remove(QStringLiteral("parent"));
				layers[i] = l;
			}
		}
		updated = true;
		return true;
	});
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

int ReplaceColor(
		QJsonObject &root,
		QRgb targetRgb,
		const QColor &replacement,
		ColorChannelFilter filter,
		int scopeIdx,
		int layerArrayIdx) {
	if (!replacement.isValid()) {
		return 0;
	}
	ColorVisitContext ctx;
	ctx.filter = filter;
	ctx.targetRgb = targetRgb;
	ctx.replacement = replacement;
	ctx.replace = true;
	VisitLayerScopes(root, scopeIdx, [&](int, QJsonArray &layers) -> bool {
		const int before = ctx.changed;
		for (int i = 0; i < layers.size(); ++i) {
			if (layerArrayIdx >= 0 && i != layerArrayIdx) {
				continue;
			}
			QJsonObject l = layers[i].toObject();
			VisitLayerForColors(l, ctx);
			layers[i] = l;
		}
		return ctx.changed != before;
	});
	return ctx.changed;
}

int ShiftDocumentHue(QJsonObject &root, double hueDeltaDegrees) {
	const auto palette = ExtractPalette(root);
	int total = 0;
	for (const auto &sw : palette) {
		int h = 0, s = 0, v = 0;
		sw.color.getHsv(&h, &s, &v);
		if (h < 0 || s < 18) {
			continue; // preserve neutral blacks/whites/grays cleanly
		}
		int newH = int(std::lround(h + hueDeltaDegrees)) % 360;
		if (newH < 0) {
			newH += 360;
		}
		total += ReplaceColor(
			root,
			sw.rgb,
			QColor::fromHsv(newH, s, v).toRgb(),
			ColorChannelFilter::All);
	}
	return total;
}

int RecolorToAccent(QJsonObject &root, const QColor &accentColor) {
	if (!accentColor.isValid()) {
		return 0;
	}
	const auto palette = ExtractPalette(root);
	int th = 0, ts = 0, tv = 0;
	accentColor.getHsv(&th, &ts, &tv);
	if (th < 0) {
		th = 0;
	}
	int total = 0;
	for (const auto &sw : palette) {
		int h = 0, s = 0, v = 0;
		sw.color.getHsv(&h, &s, &v);
		if (h < 0 || s < 22) {
			continue; // Keep crisp white/black highlights/outlines intact
		}
		const QColor shifted = QColor::fromHsv(
			th,
			std::clamp(int(std::lround(ts * 0.55 + s * 0.45)), 24, 255),
			std::clamp(int(std::lround(v * 0.72 + tv * 0.28)), 28, 255)).toRgb();
		total += ReplaceColor(root, sw.rgb, shifted, ColorChannelFilter::All);
	}
	return total;
}

bool AddVectorTextLayer(QJsonObject &root, const TextOverlaySpec &spec) {
	const QString clean = spec.text.trimmed();
	if (clean.isEmpty()) {
		return false;
	}
	const int docW = std::max(32, root.value(QStringLiteral("w")).toInt(512));
	const int docH = std::max(32, root.value(QStringLiteral("h")).toInt(512));
	const double ip = root.value(QStringLiteral("ip")).toDouble(0.0);
	const double op = root.value(QStringLiteral("op")).toDouble(180.0);

	QFont font = spec.font;
	font.setPixelSize(std::clamp(int(std::lround(spec.fontSize)), 10, 320));
	QPainterPath textPath;
	textPath.addText(0.0, 0.0, font, clean);
	const QRectF bounds = textPath.boundingRect();
	if (bounds.isEmpty()) {
		return false;
	}
	const QJsonArray glyphShapes = VectorizeTextPathToShapes(textPath, bounds.center());
	if (glyphShapes.isEmpty()) {
		return false;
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

	QJsonArray shapesArr;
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
	layer.insert(QStringLiteral("bm"), 1); // Screen blend highlight!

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
	const QColor pCol = primary.isValid() ? primary : QColor(214, 34, 64);
	const QColor sCol = secondary.isValid() ? secondary : QColor(245, 76, 108);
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

		const QString targetRefId = asset.value(QStringLiteral("id")).toString();
		for (int i = 0; i < topLayers.size(); ++i) {
			QJsonObject l = topLayers[i].toObject();
			const int ty = l.value(QStringLiteral("ty")).toInt(4);
			const bool isTargetPrecomp = (ty == 0 && l.value(QStringLiteral("refId")).toString() == targetRefId);
			const bool isNextPrecompMatteDonor = (i + 1 < topLayers.size()) && [&] {
				const auto nxt = topLayers[i + 1].toObject();
				return nxt.value(QStringLiteral("ty")).toInt(4) == 0
					&& nxt.value(QStringLiteral("refId")).toString() == targetRefId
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

} // namespace Xenongram::LottieEdit
