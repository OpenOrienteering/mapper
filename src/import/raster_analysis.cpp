/*
 *    Copyright 2026
 *
 *    This file is part of OpenOrienteering.
 *
 *    OpenOrienteering is free software: you can redistribute it and/or modify
 *    it under the terms of the GNU General Public License as published by
 *    the Free Software Foundation, either version 3 of the License, or
 *    (at your option) any later version.
 *
 *    OpenOrienteering is distributed in the hope that it will be useful,
 *    but WITHOUT ANY WARRANTY; without even the implied warranty of
 *    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *    GNU General Public License for more details.
 *
 *    You should have received a copy of the GNU General Public License
 *    along with OpenOrienteering.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "import/raster_analysis.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>

#include <QColor>
#include <QHash>
#include <QLineF>
#include <QPoint>
#include <QPointF>
#include <QSet>
#include <QVector>

#include "core/map.h"
#include "core/map_color.h"
#include "core/symbols/area_symbol.h"
#include "core/symbols/combined_symbol.h"
#include "core/symbols/line_symbol.h"
#include "core/symbols/symbol.h"

namespace OpenOrienteering {
namespace RasterAnalysis {


double linearizeSrgb(double value)
{
	return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

LabColor rgbToLab(QRgb rgb)
{
	auto const r = linearizeSrgb(qRed(rgb) / 255.0);
	auto const g = linearizeSrgb(qGreen(rgb) / 255.0);
	auto const b = linearizeSrgb(qBlue(rgb) / 255.0);
	
	// D65
	auto const x = (0.4124564 * r + 0.3575761 * g + 0.1804375 * b) / 0.95047;
	auto const y = (0.2126729 * r + 0.7151522 * g + 0.0721750 * b);
	auto const z = (0.0193339 * r + 0.1191920 * g + 0.9503041 * b) / 1.08883;
	
	auto const f = [](double t) {
		return t > 0.008856 ? std::cbrt(t) : (7.787 * t + 16.0 / 116.0);
	};
	auto const fx = f(x);
	auto const fy = f(y);
	auto const fz = f(z);
	return { 116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz) };
}

double labDistanceSquared(const LabColor& lhs, const LabColor& rhs)
{
	auto const dl = lhs.l - rhs.l;
	auto const da = lhs.a - rhs.a;
	auto const db = lhs.b - rhs.b;
	return dl * dl + da * da + db * db;
}

double automaticColorTolerance(const std::vector<LabColor>& reference_lab,
                               const LabColor& color,
                               int& nearest_index)
{
	nearest_index = -1;
	auto nearest_distance = std::numeric_limits<double>::max();
	for (std::size_t i = 0; i < reference_lab.size(); ++i)
	{
		auto const distance = labDistanceSquared(color, reference_lab[i]);
		if (distance < nearest_distance)
		{
			nearest_distance = distance;
			nearest_index = int(i);
		}
	}
	if (nearest_index < 0)
		return min_color_tolerance;
	
	auto separation = std::numeric_limits<double>::max();
	for (std::size_t i = 0; i < reference_lab.size(); ++i)
	{
		if (int(i) == nearest_index)
			continue;
		auto const distance = labDistanceSquared(reference_lab[std::size_t(nearest_index)], reference_lab[i]);
		if (distance > 1e-6)
			separation = std::min(separation, distance);
	}
	if (separation == std::numeric_limits<double>::max())
		return max_color_tolerance;
	return std::clamp(0.5 * std::sqrt(separation), min_color_tolerance, max_color_tolerance);
}


bool isBaseSymbol(const Symbol* symbol)
{
	// Missing number components are stored as -1.
	return symbol->getNumberComponent(1) <= 0 && symbol->getNumberComponent(2) <= 0;
}

bool isAreaLikeSymbol(const Symbol* symbol)
{
	auto const type = symbol->getType();
	if (type == Symbol::Area)
		return true;
	if (type == Symbol::Combined)
		return symbol->getContainedTypes().testFlag(Symbol::Area);
	return false;
}

bool isLineLikeSymbol(const Symbol* symbol)
{
	auto const type = symbol->getType();
	if (type == Symbol::Line)
		return true;
	if (type == Symbol::Combined)
	{
		auto const contained = symbol->getContainedTypes();
		return !contained.testFlag(Symbol::Area) && contained.testFlag(Symbol::Line);
	}
	return false;
}

namespace {

double linePartWidthMm(const LineSymbol* line)
{
	double width = line->getLineWidth();
	if (line->hasBorder())
	{
		if (line->getBorder().isVisible())
			width += 2.0 * line->getBorder().width;
		if (line->areBordersDifferent() && line->getRightBorder().isVisible())
			width += 2.0 * line->getRightBorder().width;
	}
	return width * 0.001;
}

void collectLineSpec(const Symbol* symbol, LineSymbolSpec& spec)
{
	if (symbol->getType() == Symbol::Line)
	{
		auto const* line = static_cast<const LineSymbol*>(symbol);
		spec.width_mm = std::max(spec.width_mm, linePartWidthMm(line));
		if (!spec.dashed && line->isDashed() && line->getDashLength() > 0 && line->getBreakLength() > 0)
		{
			spec.dashed = true;
			spec.dash_mm = 0.001 * line->getDashLength();
			spec.break_mm = 0.001 * line->getBreakLength();
		}
		if ((line->getMidSymbol() || line->getDashSymbol()) && line->getSegmentLength() > 0)
		{
			spec.decorated = true;
			spec.period_mm = std::max(spec.period_mm, 0.001 * line->getSegmentLength());
			if (line->getMidSymbol() && line->getMidSymbolsPerSpot() > 1 && line->getMidSymbolDistance() > 0)
			{
				spec.mid_symbols_per_spot = std::max(spec.mid_symbols_per_spot, line->getMidSymbolsPerSpot());
				spec.mid_symbol_distance_mm = 0.001 * line->getMidSymbolDistance();
			}
		}
	}
	else if (symbol->getType() == Symbol::Combined)
	{
		auto const* combined = static_cast<const CombinedSymbol*>(symbol);
		for (int i = 0; i < combined->getNumParts(); ++i)
			collectLineSpec(combined->getPart(i), spec);
	}
}

}  // namespace

LineSymbolSpec lineSymbolSpec(const Symbol* symbol)
{
	LineSymbolSpec spec;
	if (symbol)
		collectLineSpec(symbol, spec);
	return spec;
}

bool hasFillPatterns(const Symbol* symbol)
{
	if (symbol->getType() == Symbol::Area)
		return static_cast<const AreaSymbol*>(symbol)->getNumFillPatterns() > 0;
	if (symbol->getType() == Symbol::Combined)
	{
		auto const* combined = static_cast<const CombinedSymbol*>(symbol);
		for (int i = 0; i < combined->getNumParts(); ++i)
		{
			if (hasFillPatterns(combined->getPart(i)))
				return true;
		}
	}
	return false;
}

bool isSolidAreaSymbol(const Symbol* symbol)
{
	return symbol->getType() == Symbol::Area && !hasFillPatterns(symbol);
}

void sortSymbols(QList<const Symbol*>& symbols, bool prefer_solid_areas)
{
	std::sort(symbols.begin(), symbols.end(), [prefer_solid_areas](const Symbol* lhs, const Symbol* rhs) {
		auto const lhs_base = isBaseSymbol(lhs);
		auto const rhs_base = isBaseSymbol(rhs);
		if (lhs_base != rhs_base)
			return lhs_base;
		if (prefer_solid_areas && lhs_base && rhs_base)
		{
			auto const lhs_solid = isSolidAreaSymbol(lhs);
			auto const rhs_solid = isSolidAreaSymbol(rhs);
			if (lhs_solid != rhs_solid)
				return lhs_solid;
		}
		for (int i = 0; i < 3; ++i)
		{
			auto const lhs_part = lhs->getNumberComponent(i);
			auto const rhs_part = rhs->getNumberComponent(i);
			if (lhs_part != rhs_part)
				return lhs_part < rhs_part;
		}
		if (prefer_solid_areas)
		{
			auto const lhs_solid = isSolidAreaSymbol(lhs);
			auto const rhs_solid = isSolidAreaSymbol(rhs);
			if (lhs_solid != rhs_solid)
				return lhs_solid;
		}
		return lhs->getName() < rhs->getName();
	});
}

void buildPalette(const Map& map, std::vector<PaletteEntry>& palette)
{
	palette.clear();
	QHash<QRgb, int> index_by_rgb;
	
	auto addColor = [&palette, &index_by_rgb](QRgb rgb, const QString& name) {
		rgb &= 0xFFFFFFu;
		auto const found = index_by_rgb.constFind(rgb);
		if (found != index_by_rgb.constEnd())
		{
			auto& entry = palette[std::size_t(found.value())];
			if (entry.name.isEmpty())
				entry.name = name;
			return found.value();
		}
		auto const index = int(palette.size());
		PaletteEntry entry;
		entry.rgb = rgb;
		entry.name = name;
		palette.push_back(std::move(entry));
		index_by_rgb.insert(rgb, index);
		return index;
	};
	
	for (int i = 0; i < map.getNumColors(); ++i)
	{
		auto const* color = map.getColor(i);
		if (!color)
			continue;
		auto const& qcolor = static_cast<const QColor&>(*color);
		addColor(qcolor.rgb() & 0xFFFFFFu, color->getName());
	}
	
	// Symbols used as parts of combined symbols are not assignable on their own.
	QSet<const Symbol*> combined_parts;
	for (int i = 0; i < map.getNumSymbols(); ++i)
	{
		auto const* symbol = map.getSymbol(i);
		if (symbol && symbol->getType() == Symbol::Combined)
		{
			auto const* combined = static_cast<const CombinedSymbol*>(symbol);
			for (int part = 0; part < combined->getNumParts(); ++part)
				combined_parts.insert(combined->getPart(part));
		}
	}
	
	for (int i = 0; i < map.getNumSymbols(); ++i)
	{
		auto const* symbol = map.getSymbol(i);
		if (!symbol || symbol->isHelperSymbol() || symbol->isHidden())
			continue;
		// A sub-symbol which exists only as a part of a combined symbol (e.g.
		// "Building, fill") is not assignable on its own, but a main symbol
		// reused by a combined symbol (e.g. 401 Open land, which is also the
		// fill of 412 Cultivated land) is a symbol of its own.
		if (combined_parts.contains(symbol) && !isBaseSymbol(symbol))
			continue;
		auto const type = symbol->getType();
		auto is_area = type == Symbol::Area;
		auto is_line = type == Symbol::Line;
		if (type == Symbol::Combined)
		{
			auto const contained = symbol->getContainedTypes();
			if (contained & Symbol::Area)
				is_area = true;
			else if (contained & Symbol::Line)
				is_line = true;
		}
		if (!is_area && !is_line)
			continue;
		auto const* color = symbol->guessDominantColor();
		if (!color)
			continue;
		auto const& qcolor = static_cast<const QColor&>(*color);
		auto const rgb = qcolor.rgb() & 0xFFFFFFu;
		auto const index = addColor(rgb, color->getName());
		if (is_area)
			palette[std::size_t(index)].area_symbols.append(symbol);
		else
			palette[std::size_t(index)].line_symbols.append(symbol);
	}
	
	for (auto& entry : palette)
	{
		sortSymbols(entry.area_symbols, true);
		sortSymbols(entry.line_symbols, false);
	}
}


/// Maps the palette colors to the other screen color table of the symbol set,
/// as far as it has a curated color profile: the official IOF screen colors
/// for symbol sets which use the legacy colors, and vice versa.
QHash<QRgb, QRgb> alternativePaletteColors(const Map& map)
{
	QHash<QRgb, QRgb> result;
	for (auto const& color : RasterMapImporter::referencePalette(map))
	{
		if (color.official_rgb == 0xFFFFFFFFu || color.legacy_rgb == 0xFFFFFFFFu)
			continue;
		auto const rgb = color.rgb & 0xFFFFFFu;
		auto const official = color.official_rgb & 0xFFFFFFu;
		auto const legacy = color.legacy_rgb & 0xFFFFFFu;
		auto const alternative = rgb == official ? legacy : official;
		if (alternative != rgb)
			result.insert(rgb, alternative);
	}
	// Palette colors without a curated pair (auxiliary colors of the template,
	// or colors under names unknown to the curated table) have the other screen
	// color too: for custom RGB values it is the color which Mapper derives
	// from the CMYK values, i.e. the color of the older symbol sets.
	for (int i = 0; i < map.getNumColors(); ++i)
	{
		auto const* color = map.getColor(i);
		if (!color || color->getRgbColorMethod() != MapColor::CustomColor
		    || color->getCmykColorMethod() == MapColor::RgbColor)
			continue;
		auto const& qcolor = static_cast<const QColor&>(*color);
		auto const rgb = qcolor.rgb() & 0xFFFFFFu;
		if (result.contains(rgb))
			continue;
		auto const legacy = QColor(color->getCmyk()).rgb() & 0xFFFFFFu;
		if (legacy != rgb)
			result.insert(rgb, legacy);
	}
	return result;
}

void buildDefaultReferences(const std::vector<PaletteEntry>& palette,
                            const QHash<QRgb, QRgb>& alternatives,
                            std::vector<ReferenceEntry>& references)
{
	references.clear();
	references.reserve(palette.size() + alternatives.size());
	for (std::size_t i = 0; i < palette.size(); ++i)
	{
		// A color which no area or line symbol uses cannot produce map objects,
		// so it must not take the pixels of the other colors.
		if (palette[i].area_symbols.isEmpty() && palette[i].line_symbols.isEmpty())
			continue;
		auto const rgb = palette[i].rgb & 0xFFFFFFu;
		references.push_back({ rgb, int(i) });
		auto const found = alternatives.constFind(rgb);
		if (found != alternatives.constEnd())
		{
			auto const alternative = found.value() & 0xFFFFFFu;
			if (alternative != rgb)
				references.push_back({ alternative, int(i) });
		}
	}
}

void buildReferences(const std::vector<PaletteEntry>& palette,
                     const QHash<QRgb, QRgb>& alternatives,
                     const QList<RasterMapImporter::ColorReference>& user_references,
                     std::vector<ReferenceEntry>& references)
{
	references.clear();
	if (user_references.isEmpty())
	{
		buildDefaultReferences(palette, alternatives, references);
		return;
	}
	
	QHash<QRgb, int> palette_index_by_rgb;
	for (std::size_t i = 0; i < palette.size(); ++i)
		palette_index_by_rgb.insert(palette[i].rgb, int(i));
	
	QSet<quint64> seen;
	for (auto const& reference : user_references)
	{
		auto const sample = reference.sample & 0xFFFFFFu;
		auto const palette_color = reference.palette_color & 0xFFFFFFu;
		auto const found = palette_index_by_rgb.constFind(palette_color);
		if (found == palette_index_by_rgb.constEnd())
			continue;
		auto const key = (quint64(sample) << 32) | quint64(palette_color);
		if (seen.contains(key))
			continue;
		seen.insert(key);
		references.push_back({ sample, found.value() });
	}
	if (references.empty())
		buildDefaultReferences(palette, alternatives, references);
}

ColorLookup buildColorLookup(const std::vector<ReferenceEntry>& references)
{
	ColorLookup lookup;
	lookup.best.assign(lookup_size, -1);
	lookup.in_tolerance.assign(lookup_size, 0);
	lookup.confident.assign(lookup_size, 0);
	lookup.tight_reference.assign(lookup_size, -1);
	lookup.ranked.resize(lookup_size);
	for (auto& ranked : lookup.ranked)
		ranked.fill(-1);
	if (references.empty())
		return lookup;
	
	lookup.reference_rgb.reserve(references.size());
	lookup.reference_lab.reserve(references.size());
	lookup.reference_class.reserve(references.size());
	for (auto const& entry : references)
	{
		lookup.reference_rgb.push_back(entry.rgb);
		lookup.reference_lab.push_back(rgbToLab(entry.rgb));
		lookup.reference_class.push_back(qint16(entry.palette_index));
	}
	
	// The separation margin is derived from the closest pair of reference colors
	// of different palette colors (e.g. 406 and 408): a pixel is unambiguous
	// only when the runner-up color is clearly farther away than the nearest
	// color. Two reference colors of the same palette color (the color tables
	// of a symbol set) do not make a pixel ambiguous.
	auto min_separation_squared = std::numeric_limits<double>::max();
	for (std::size_t i = 0; i < lookup.reference_lab.size(); ++i)
	{
		for (std::size_t j = i + 1; j < lookup.reference_lab.size(); ++j)
		{
			if (lookup.reference_class[i] == lookup.reference_class[j])
				continue;
			auto const distance_squared = labDistanceSquared(lookup.reference_lab[i], lookup.reference_lab[j]);
			if (distance_squared > 1e-6)
				min_separation_squared = std::min(min_separation_squared, distance_squared);
		}
	}
	auto const separation_margin = min_separation_squared < std::numeric_limits<double>::max()
		? std::clamp(0.5 * std::sqrt(min_separation_squared), 2.0, 8.0)
		: 2.0;
	
	for (int bin = 0; bin < lookup_size; ++bin)
	{
		auto const r = ((bin >> 12) & 63) * 4 + 2;
		auto const g = ((bin >> 6) & 63) * 4 + 2;
		auto const b = (bin & 63) * 4 + 2;
		auto const bin_lab = rgbToLab(qRgb(r, g, b));
		auto& ranked = lookup.ranked[std::size_t(bin)];
		int ranked_count = 0;
		double rank_distance[lookup_rank_count];
		for (std::size_t i = 0; i < lookup.reference_lab.size(); ++i)
		{
			auto const distance = std::sqrt(labDistanceSquared(bin_lab, lookup.reference_lab[i]));
			if (ranked_count == lookup_rank_count && !(distance < rank_distance[lookup_rank_count - 1]))
				continue;
			int pos = ranked_count < lookup_rank_count ? ranked_count : lookup_rank_count - 1;
			while (pos > 0 && distance < rank_distance[pos - 1])
			{
				rank_distance[pos] = rank_distance[pos - 1];
				ranked[std::size_t(pos)] = ranked[std::size_t(pos - 1)];
				--pos;
			}
			rank_distance[pos] = distance;
			ranked[std::size_t(pos)] = qint16(i);
			if (ranked_count < lookup_rank_count)
				++ranked_count;
		}
		if (ranked_count == 0)
			continue;
		auto const best_index = ranked[0];
		auto const best_distance = rank_distance[0];
		lookup.best[std::size_t(bin)] = best_index;
		lookup.in_tolerance[std::size_t(bin)] = best_distance <= lookup_max_distance;
		auto second_distance = std::numeric_limits<double>::max();
		auto const best_class = lookup.reference_class[std::size_t(best_index)];
		for (int rank = 1; rank < ranked_count; ++rank)
		{
			auto const candidate = ranked[std::size_t(rank)];
			if (lookup.reference_class[std::size_t(candidate)] == best_class)
				continue;
			second_distance = rank_distance[rank];
			break;
		}
		if (best_distance <= lookup_max_distance && second_distance - best_distance >= separation_margin)
			lookup.confident[std::size_t(bin)] = 1;
	}
	
	// The bin which contains a reference color represents that reference color
	// and its immediate neighbors, independent of where the bin center is.
	for (std::size_t i = 0; i < lookup.reference_rgb.size(); ++i)
	{
		auto const bin = std::size_t(pixelBin(lookup.reference_rgb[i] & 0xFFFFFFu));
		auto const existing = lookup.tight_reference[bin];
		if (existing < 0 || lookup.best[bin] == qint16(i))
			lookup.tight_reference[bin] = qint16(i);
	}
	return lookup;
}

void classifyPixels(const QImage& image,
                    const ColorLookup& lookup,
                    std::vector<int>& pixel_classes,
                    const FractionCallback& progress)
{
	auto const width = image.width();
	auto const height = image.height();
	pixel_classes.assign(std::size_t(width) * std::size_t(height), -1);
	if (lookup.best.empty())
		return;
	
	for (int y = 0; y < height; ++y)
	{
		auto const* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
		auto* out = pixel_classes.data() + std::size_t(y) * std::size_t(width);
		for (int x = 0; x < width; ++x)
		{
			auto const bin = pixelBin(line[x]);
			if (lookup.confident[std::size_t(bin)])
				out[x] = lookup.best[std::size_t(bin)];
		}
		if (progress && ((y % 16) == 15 || y + 1 == height))
			progress(double(y + 1) / double(height));
	}
}

/// Fits the pixel as a blend t * a + (1 - t) * b and returns t.
double blendWeight(QRgb pixel, QRgb a, QRgb b, int& residual)
{
	auto const dr = qRed(a) - qRed(b);
	auto const dg = qGreen(a) - qGreen(b);
	auto const db = qBlue(a) - qBlue(b);
	auto const length_squared = dr * dr + dg * dg + db * db;
	if (length_squared <= 0)
	{
		residual = std::numeric_limits<int>::max();
		return 0.5;
	}
	auto const t = std::clamp(
		double((qRed(pixel) - qRed(b)) * dr + (qGreen(pixel) - qGreen(b)) * dg + (qBlue(pixel) - qBlue(b)) * db)
			/ double(length_squared), 0.0, 1.0);
	auto const expected_r = int(std::lround(qRed(b) + t * dr));
	auto const expected_g = int(std::lround(qGreen(b) + t * dg));
	auto const expected_b = int(std::lround(qBlue(b) + t * db));
	residual = std::max({ std::abs(qRed(pixel) - expected_r), std::abs(qGreen(pixel) - expected_g),
	                      std::abs(qBlue(pixel) - expected_b) });
	return t;
}

int nearestNeighborColor(QRgb pixel, int bin, const ColorLookup& lookup,
                         const int* colors, int color_count)
{
	auto const& ranked = lookup.ranked[std::size_t(bin)];
	for (int rank = 0; rank < lookup_rank_count; ++rank)
	{
		auto const candidate = ranked[std::size_t(rank)];
		if (candidate < 0)
			break;
		for (int i = 0; i < color_count; ++i)
		{
			if (colors[i] == candidate)
				return candidate;
		}
	}
	// None of the top-ranked reference colors is a neighbor; compare directly.
	auto const pixel_lab = rgbToLab(pixel);
	auto best_color = colors[0];
	auto best_distance = std::numeric_limits<double>::max();
	for (int i = 0; i < color_count; ++i)
	{
		auto const distance = labDistanceSquared(pixel_lab, lookup.reference_lab[std::size_t(colors[i])]);
		if (distance < best_distance)
		{
			best_distance = distance;
			best_color = colors[i];
		}
	}
	return best_color;
}

/// Chooses the color of an ambiguous pixel from its own reference color and
/// the reference colors around it. Returns -1 if the pixel must stay unresolved.
int resolveAmbiguousPixel(QRgb pixel, int bin, const ColorLookup& lookup,
                          const int* colors, const int* counts, int color_count,
                          bool own_supported)
{
	if (color_count >= 2)
	{
		auto best_residual = blend_max_residual + 1;
		auto best_weight = 0.0;
		auto best_a = -1;
		auto best_b = -1;
		auto best_count = 0;
		for (int i = 0; i < color_count; ++i)
		{
			for (int j = i + 1; j < color_count; ++j)
			{
				int residual = 0;
				auto const t = blendWeight(pixel, lookup.reference_rgb[std::size_t(colors[i])],
				                           lookup.reference_rgb[std::size_t(colors[j])], residual);
				auto const dominant_count = t >= 0.5 ? counts[i] : counts[j];
				if (residual < best_residual
				    || (residual == best_residual && dominant_count > best_count))
				{
					best_residual = residual;
					best_weight = t;
					best_a = colors[i];
					best_b = colors[j];
					best_count = dominant_count;
				}
			}
		}
		if (best_residual <= blend_max_residual)
		{
			// Assign the pixel to the dominant component of the blend; this keeps
			// the geometric width of thin antialiased lines instead of growing them.
			constexpr double tie_margin = 0.04;
			if (best_weight >= 0.5 + tie_margin)
				return best_a;
			if (best_weight <= 0.5 - tie_margin)
				return best_b;
			int const tie_colors[2] = { best_a, best_b };
			return nearestNeighborColor(pixel, bin, lookup, tie_colors, 2);
		}
	}
	
	// Not a blend of the neighbors. A color which is within palette tolerance
	// and forms a region of its own keeps its nearest palette color, even if
	// another palette color happens to be close (e.g. scanned colors which are
	// slightly shifted from the symbol set palette).
	auto const own_color = int(lookup.best[std::size_t(bin)]);
	if (lookup.in_tolerance[std::size_t(bin)])
	{
		if (own_supported)
			return own_color;
		if (color_count > 0)
			return nearestNeighborColor(pixel, bin, lookup, colors, color_count);
		return own_color;
	}
	if (color_count > 0)
		return nearestNeighborColor(pixel, bin, lookup, colors, color_count);
	return -1;
}

/// Removes confident labels of pixels which are actually blends of two tight
/// neighbors (e.g. an antialiased edge of a black line which happens to be
/// closest to "Black 50-65%"), so that they are reassigned from the neighbors.
/// A neighbor is tight if its color is a reference color.
void rejectBlendSeeds(const QImage& image, const ColorLookup& lookup, std::vector<int>& pixel_classes)
{
	auto const width = image.width();
	auto const height = image.height();
	for (int y = 0; y < height; ++y)
	{
		auto const* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
		for (int x = 0; x < width; ++x)
		{
			auto const index = std::size_t(y) * std::size_t(width) + std::size_t(x);
			auto const current = pixel_classes[index];
			if (current < 0 || lookup.tight_reference[std::size_t(pixelBin(line[x]))] >= 0)
				continue;
			int colors[8];
			int color_count = 0;
			for (int k = 0; k < 8; ++k)
			{
				auto const nx = x + neighbor_dx[k];
				auto const ny = y + neighbor_dy[k];
				if (nx < 0 || nx >= width || ny < 0 || ny >= height)
					continue;
				auto const neighbor = reinterpret_cast<const QRgb*>(image.constScanLine(ny))[nx];
				auto const candidate = int(lookup.tight_reference[std::size_t(pixelBin(neighbor))]);
				if (candidate < 0 || std::find(colors, colors + color_count, candidate) != colors + color_count)
					continue;
				colors[color_count++] = candidate;
			}
			if (color_count < 2 || std::find(colors, colors + color_count, current) != colors + color_count)
				continue;
			
			auto best_residual = blend_max_residual + 1;
			auto dominant = -1;
			for (int i = 0; i < color_count; ++i)
			{
				for (int j = i + 1; j < color_count; ++j)
				{
					int residual = 0;
					auto const t = blendWeight(line[x], lookup.reference_rgb[std::size_t(colors[i])],
					                           lookup.reference_rgb[std::size_t(colors[j])], residual);
					if (residual < best_residual)
					{
						best_residual = residual;
						dominant = t >= 0.5 ? colors[i] : colors[j];
					}
				}
			}
			if (best_residual <= blend_max_residual && dominant != current)
				pixel_classes[index] = -1;
		}
	}
}

/// Collects the distinct reference colors of the confidently classified
/// pixels ("seeds") within the given radius around a pixel.
int collectSeedColors(const std::vector<qint16>& seeds, int width, int height,
                      int x, int y, int radius, int* colors, int* counts)
{
	auto const x0 = std::max(0, x - radius);
	auto const x1 = std::min(width - 1, x + radius);
	auto const y0 = std::max(0, y - radius);
	auto const y1 = std::min(height - 1, y + radius);
	int color_count = 0;
	for (int ny = y0; ny <= y1; ++ny)
	{
		auto const* row = seeds.data() + std::size_t(ny) * std::size_t(width);
		for (int nx = x0; nx <= x1; ++nx)
		{
			if (nx == x && ny == y)
				continue;
			auto const label = row[nx];
			if (label < 0)
				continue;
			auto const found = std::find(colors, colors + color_count, int(label));
			if (found != colors + color_count)
				++counts[found - colors];
			else
			{
				colors[color_count] = label;
				counts[color_count] = 1;
				++color_count;
			}
		}
	}
	return color_count;
}

void quantizeColors(const QImage& image,
                    const ColorLookup& lookup,
                    int palette_size,
                    std::vector<int>& pixel_classes,
                    std::vector<int>& pixel_counts,
                    const FractionCallback& progress)
{
	auto const width = image.width();
	auto const height = image.height();
	pixel_counts.assign(std::size_t(palette_size), 0);
	if (lookup.reference_class.empty())
		return;
	
	rejectBlendSeeds(image, lookup, pixel_classes);
	
	// The confidently classified pixels are the reference set of the image.
	// Every other pixel is compared with the reference colors only, never with
	// the colors assigned to its neighbors: otherwise a color could spread from
	// pixel to pixel along a chain of ambiguous pixels, e.g. through a gap in
	// a fence.
	std::vector<qint16> seeds(pixel_classes.size(), -1);
	for (std::size_t i = 0; i < pixel_classes.size(); ++i)
		seeds[i] = qint16(pixel_classes[i]);
	
	for (int y = 0; y < height; ++y)
	{
		auto const* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
		auto* row = pixel_classes.data() + std::size_t(y) * std::size_t(width);
		auto* seed_row = seeds.data() + std::size_t(y) * std::size_t(width);
		for (int x = 0; x < width; ++x)
		{
			if (seed_row[x] >= 0)
				continue;
			int colors[seed_window_size];
			int counts[seed_window_size];
			auto color_count = collectSeedColors(seeds, width, height, x, y, 1, colors, counts);
			if (color_count < 2)
				color_count = collectSeedColors(seeds, width, height, x, y, seed_search_radius, colors, counts);
			auto const rgb = line[x];
			auto const bin = pixelBin(rgb);
			auto const own_color = int(lookup.best[std::size_t(bin)]);
			auto const own_class = own_color >= 0 ? int(lookup.reference_class[std::size_t(own_color)]) : -1;
			auto own_supported = false;
			if (lookup.in_tolerance[std::size_t(bin)])
			{
				for (int k = 0; k < 8 && !own_supported; ++k)
				{
					auto const nx = x + neighbor_dx[k];
					auto const ny = y + neighbor_dy[k];
					if (nx < 0 || nx >= width || ny < 0 || ny >= height)
						continue;
					auto const label = seeds[std::size_t(ny) * std::size_t(width) + std::size_t(nx)];
					if (label >= 0 && int(lookup.reference_class[std::size_t(label)]) == own_class)
						own_supported = true;
					else if (label < 0)
					{
						auto const neighbor = reinterpret_cast<const QRgb*>(image.constScanLine(ny))[nx];
						auto const neighbor_best = int(lookup.best[std::size_t(pixelBin(neighbor))]);
						own_supported = neighbor_best >= 0
						                && int(lookup.reference_class[std::size_t(neighbor_best)]) == own_class;
					}
				}
			}
			auto const resolved = resolveAmbiguousPixel(rgb, bin, lookup,
			                                            colors, counts, color_count, own_supported);
			if (resolved >= 0)
				row[x] = resolved;
		}
		if (progress && ((y % 64) == 63 || y + 1 == height))
			progress(double(y + 1) / double(height));
	}
	
	// Pixels without any resolved neighbor in reach take the nearest reference
	// color. Reference indices are then mapped to the palette color classes.
	for (int y = 0; y < height; ++y)
	{
		auto const* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
		auto* row = pixel_classes.data() + std::size_t(y) * std::size_t(width);
		for (int x = 0; x < width; ++x)
		{
			auto reference = row[x];
			if (reference < 0)
				reference = lookup.best[std::size_t(pixelBin(line[x]))];
			auto const color_class = reference >= 0 ? int(lookup.reference_class[std::size_t(reference)]) : -1;
			row[x] = color_class;
			if (color_class >= 0)
				++pixel_counts[std::size_t(color_class)];
		}
	}
}


namespace {

template <typename Foreground>
void computeDistanceTransformImpl(Foreground is_foreground, int width, int height, std::vector<float>& dt)
{
	constexpr float inf = 1.0e9f;
	constexpr float diagonal = 1.41421356f;
	
	dt.assign(std::size_t(width) * std::size_t(height), 0.0f);
	for (std::size_t i = 0; i < dt.size(); ++i)
		dt[i] = is_foreground(i) ? inf : 0.0f;
	
	for (int y = 0; y < height; ++y)
	{
		for (int x = 0; x < width; ++x)
		{
			auto const index = std::size_t(y * width + x);
			auto value = dt[index];
			if (value <= 0.0f)
				continue;
			if (x == 0 || y == 0)
				value = std::min(value, 1.0f);
			if (x > 0)
				value = std::min(value, dt[index - 1] + 1.0f);
			if (y > 0)
			{
				value = std::min(value, dt[index - width] + 1.0f);
				if (x > 0)
					value = std::min(value, dt[index - width - 1] + diagonal);
				if (x + 1 < width)
					value = std::min(value, dt[index - width + 1] + diagonal);
			}
			dt[index] = value;
		}
	}
	for (int y = height - 1; y >= 0; --y)
	{
		for (int x = width - 1; x >= 0; --x)
		{
			auto const index = std::size_t(y * width + x);
			auto value = dt[index];
			if (value <= 0.0f)
				continue;
			if (x + 1 == width || y + 1 == height)
				value = std::min(value, 1.0f);
			if (x + 1 < width)
				value = std::min(value, dt[index + 1] + 1.0f);
			if (y + 1 < height)
			{
				value = std::min(value, dt[index + width] + 1.0f);
				if (x + 1 < width)
					value = std::min(value, dt[index + width + 1] + diagonal);
				if (x > 0)
					value = std::min(value, dt[index + width - 1] + diagonal);
			}
			dt[index] = value;
		}
	}
}

}  // namespace


void computeDistanceTransform(const std::vector<uchar>& mask, int width, int height,
                              std::vector<float>& dt)
{
	computeDistanceTransformImpl([&mask](std::size_t i) { return mask[i] != 0; }, width, height, dt);
}

void computeDistanceTransform(const std::vector<int>& pixel_classes, int width, int height,
                              int color_index, std::vector<float>& dt)
{
	computeDistanceTransformImpl([&pixel_classes, color_index](std::size_t i) {
		return pixel_classes[i] == color_index;
	}, width, height, dt);
}


#ifdef WITH_COVE
namespace {

/**
 * Deletion table of the Rosenfeld thinning for the 3x3 neighborhood
 * (bits abcdefghi for the neighbors a b c / d e f / g h i).
 *
 * The table matches the one of the libvectorizer (cove) thinning which was
 * used before; implementing the thinning locally avoids the per-pixel QImage
 * accesses, which are too slow for large rasters.
 */
constexpr char thinning_delete_table[512 + 1] =
	"0000000000000000000000000001000100000000000000000000001100000001"
	"0000000000000000000000000001000100000000000000000000001100000001"
	"0000000000000000000000000000000000000000000000000000000000000000"
	"0000000000000000000000001101110100000000000000000000000000000000"
	"0000000000000000000000000001000100000000000000000000001100000001"
	"0000000000000000000000000001000100000000000000000000001100000001"
	"0000000000000000000000000000000000000000000000001100111100000000"
	"0000000000000000000000001101110100000000000000001100111111001100";

/// Thins the binary 0/1 pixel buffer (Rosenfeld); the border pixels stay.
void thinRosenfeld(std::vector<uchar>& data, int width, int height)
{
	if (width < 2 || height < 2)
		return;
	auto* const pixels = data.data();
	auto const row_size = std::size_t(width);
	auto const pixel_at = [pixels, row_size](int x, int y) -> unsigned int {
		return pixels[std::size_t(y) * row_size + std::size_t(x)] ? 1u : 0u;
	};
	static constexpr unsigned int masks[4] = { 0200, 0002, 0040, 0010 };
	std::vector<unsigned char> qb(static_cast<std::size_t>(width), 0);
	unsigned int count = 0;
	do
	{
		count = 0;
		for (auto const mask : masks)
		{
			unsigned int p = pixel_at(0, 0);
			for (int x = 0; x < width - 1; ++x)
			{
				p = ((p << 1) & 0006u) | pixel_at(x + 1, 0);
				qb[std::size_t(x)] = static_cast<unsigned char>(p);
			}
			unsigned int q = 0;
			for (int y = 0; y < height - 1; ++y)
			{
				q = qb[0];
				p = ((q << 2) & 0330u) | pixel_at(0, y + 1);
				for (int x = 0; x < width - 1; ++x)
				{
					q = qb[std::size_t(x)];
					p = ((p << 1) & 0666u) | ((q << 3) & 0110u) | pixel_at(x + 1, y + 1);
					qb[std::size_t(x)] = static_cast<unsigned char>(p);
					if ((p & mask) == 0 && thinning_delete_table[p] == '1')
					{
						++count;
						pixels[std::size_t(y) * row_size + std::size_t(x)] = 0;
					}
				}
				p = (p << 1) & 0666u;
				if ((p & mask) == 0 && thinning_delete_table[p] == '1')
				{
					++count;
					pixels[std::size_t(y) * row_size + std::size_t(width - 1)] = 0;
				}
			}
			q = qb[0];
			p = (q << 2) & 0330u;
			for (int x = 0; x < width; ++x)
			{
				q = qb[std::size_t(x)];
				p = ((p << 1) & 0666u) | ((q << 3) & 0110u);
				if ((p & mask) == 0 && thinning_delete_table[p] == '1')
				{
					++count;
					pixels[std::size_t(height - 1) * row_size + std::size_t(x)] = 0;
				}
			}
		}
	} while (count > 0);
}

}  // namespace

bool skeletonize(const std::vector<uchar>& mask, int width, int height,
                 std::vector<uchar>& skeleton,
                 const FractionCallback& progress)
{
	auto const size = std::size_t(width) * std::size_t(height);
	if (width <= 0 || height <= 0 || mask.size() != size)
		return false;
	skeleton.assign(mask.begin(), mask.end());
	thinRosenfeld(skeleton, width, height);
	if (progress)
		progress(1.0);
	return true;
}

namespace {

/// Skeleton directions ordered clockwise, starting with east.
constexpr int skeleton_dx[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
constexpr int skeleton_dy[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };

/// Returns true if the pixel has a skeleton neighbor in the given direction.
///
/// Diagonal neighbors are ignored when one of the two orthogonal pixels in
/// between is a skeleton pixel, so that diagonal steps do not form triangles.
bool hasSkeletonNeighbor(const std::vector<uchar>& skeleton, int width, int height, int x, int y, int dir)
{
	auto const nx = x + skeleton_dx[dir];
	auto const ny = y + skeleton_dy[dir];
	if (nx < 0 || nx >= width || ny < 0 || ny >= height
	    || !skeleton[std::size_t(ny) * std::size_t(width) + std::size_t(nx)])
		return false;
	if (dir % 2 != 0)
	{
		if (skeleton[std::size_t(y) * std::size_t(width) + std::size_t(x + skeleton_dx[dir])]
		    || skeleton[std::size_t(y + skeleton_dy[dir]) * std::size_t(width) + std::size_t(x)])
			return false;
	}
	return true;
}

double distanceToSegment(const QPointF& point, const QPointF& a, const QPointF& b)
{
	auto const dx = b.x() - a.x();
	auto const dy = b.y() - a.y();
	auto const length_squared = dx * dx + dy * dy;
	if (length_squared <= 0.0)
		return std::hypot(point.x() - a.x(), point.y() - a.y());
	auto const t = std::clamp(((point.x() - a.x()) * dx + (point.y() - a.y()) * dy) / length_squared, 0.0, 1.0);
	return std::hypot(point.x() - (a.x() + t * dx), point.y() - (a.y() + t * dy));
}

}  // namespace

std::vector<SkeletonFragment> traceSkeleton(const std::vector<uchar>& skeleton, int width, int height,
                                            double offset_x, double offset_y)
{
	auto const size = std::size_t(width) * std::size_t(height);
	std::vector<uchar> degree(size, 0);
	std::vector<uchar> used(size, 0);
	for (int y = 0; y < height; ++y)
	{
		for (int x = 0; x < width; ++x)
		{
			auto const index = std::size_t(y) * std::size_t(width) + std::size_t(x);
			if (!skeleton[index])
				continue;
			uchar bits = 0;
			for (int dir = 0; dir < 8; ++dir)
			{
				if (hasSkeletonNeighbor(skeleton, width, height, x, y, dir))
					bits |= static_cast<uchar>(1u << dir);
			}
			degree[index] = bits;
		}
	}
	auto const degreeOf = [&degree](std::size_t index) {
		int count = 0;
		for (int dir = 0; dir < 8; ++dir)
			count += (degree[index] & (1u << dir)) ? 1 : 0;
		return count;
	};
	auto const pointOf = [offset_x, offset_y](int x, int y) {
		return QPointF(offset_x + x + 0.5, offset_y + y + 0.5);
	};
	auto const indexOf = [width](int x, int y) {
		return std::size_t(y) * std::size_t(width) + std::size_t(x);
	};
	
	std::vector<SkeletonFragment> fragments;
	// Chains between pixels which are not plain path pixels (endpoints and junctions).
	for (int sy = 0; sy < height; ++sy)
	{
		for (int sx = 0; sx < width; ++sx)
		{
			auto const start_index = indexOf(sx, sy);
			if (!skeleton[start_index])
				continue;
			auto const start_degree = degreeOf(start_index);
			if (start_degree == 2)
				continue;
			for (int first_dir = 0; first_dir < 8; ++first_dir)
			{
				if (!(degree[start_index] & (1u << first_dir))
				    || (used[start_index] & (1u << first_dir)))
					continue;
				std::vector<QPointF> points;
				points.push_back(pointOf(sx, sy));
				used[start_index] |= static_cast<uchar>(1u << first_dir);
				int cx = sx + skeleton_dx[first_dir];
				int cy = sy + skeleton_dy[first_dir];
				if (cx < 0 || cx >= width || cy < 0 || cy >= height)
					continue;
				used[indexOf(cx, cy)] |= static_cast<uchar>(1u << ((first_dir + 4) % 8));
				int back_dir = (first_dir + 4) % 8;
				while (true)
				{
					points.push_back(pointOf(cx, cy));
					auto const index = indexOf(cx, cy);
					if (index == start_index || degreeOf(index) != 2)
						break;
					int next_dir = -1;
					for (int dir = 0; dir < 8; ++dir)
					{
						if (dir != back_dir && (degree[index] & (1u << dir)) && !(used[index] & (1u << dir)))
						{
							next_dir = dir;
							break;
						}
					}
					if (next_dir < 0)
						break;
					used[index] |= static_cast<uchar>(1u << next_dir);
					cx += skeleton_dx[next_dir];
					cy += skeleton_dy[next_dir];
					if (cx < 0 || cx >= width || cy < 0 || cy >= height)
						break;
					used[indexOf(cx, cy)] |= static_cast<uchar>(1u << ((next_dir + 4) % 8));
					back_dir = (next_dir + 4) % 8;
				}
				SkeletonFragment fragment;
				fragment.points = std::move(points);
				fragment.start_free = start_degree == 1;
				fragment.end_free = cx >= 0 && cx < width && cy >= 0 && cy < height
				                    && degreeOf(indexOf(cx, cy)) == 1;
				fragments.push_back(std::move(fragment));
			}
		}
	}
	// Closed loops without endpoints or junctions (all pixels have degree 2).
	for (int sy = 0; sy < height; ++sy)
	{
		for (int sx = 0; sx < width; ++sx)
		{
			auto const start_index = indexOf(sx, sy);
			if (!skeleton[start_index] || degreeOf(start_index) != 2)
				continue;
			if ((degree[start_index] & ~used[start_index]) == 0)
				continue;
			std::vector<QPointF> points;
			points.push_back(pointOf(sx, sy));
			int cx = sx;
			int cy = sy;
			bool closed = false;
			while (true)
			{
				auto const index = indexOf(cx, cy);
				int next_dir = -1;
				for (int dir = 0; dir < 8; ++dir)
				{
					if ((degree[index] & (1u << dir)) && !(used[index] & (1u << dir)))
					{
						next_dir = dir;
						break;
					}
				}
				if (next_dir < 0)
					break;
				used[index] |= static_cast<uchar>(1u << next_dir);
				cx += skeleton_dx[next_dir];
				cy += skeleton_dy[next_dir];
				if (cx < 0 || cx >= width || cy < 0 || cy >= height)
					break;
				auto const next_index = indexOf(cx, cy);
				used[next_index] |= static_cast<uchar>(1u << ((next_dir + 4) % 8));
				if (next_index == start_index)
				{
					closed = true;
					break;
				}
				points.push_back(pointOf(cx, cy));
			}
			if (closed && points.size() >= 3)
			{
				SkeletonFragment fragment;
				fragment.points = std::move(points);
				fragment.closed = true;
				fragments.push_back(std::move(fragment));
			}
		}
	}
	return fragments;
}

void pruneSkeletonSpurs(std::vector<uchar>& skeleton, int width, int height, double max_length)
{
	if (max_length <= 0.0)
		return;
	auto const indexOf = [width](int x, int y) {
		return std::size_t(y) * std::size_t(width) + std::size_t(x);
	};
	for (int pass = 0; pass < 4; ++pass)
	{
		std::vector<std::size_t> to_remove;
		for (int sy = 0; sy < height; ++sy)
		{
			for (int sx = 0; sx < width; ++sx)
			{
				auto const start_index = indexOf(sx, sy);
				if (!skeleton[start_index])
					continue;
				int start_degree = 0;
				for (int dir = 0; dir < 8; ++dir)
					start_degree += hasSkeletonNeighbor(skeleton, width, height, sx, sy, dir) ? 1 : 0;
				if (start_degree != 1)
					continue;
				std::vector<std::size_t> path;
				path.push_back(start_index);
				int cx = sx;
				int cy = sy;
				int back_dir = -1;
				double length = 0.0;
				bool reached_junction = false;
				while (true)
				{
					int degree = 0;
					int next_dir = -1;
					for (int dir = 0; dir < 8; ++dir)
					{
						if (!hasSkeletonNeighbor(skeleton, width, height, cx, cy, dir))
							continue;
						++degree;
						if (dir != back_dir)
							next_dir = dir;
					}
					if (back_dir >= 0 && degree != 2)
					{
						reached_junction = degree >= 3;
						break;
					}
					if (next_dir < 0)
						break;
					length += next_dir % 2 == 0 ? 1.0 : std::sqrt(2.0);
					if (length > max_length)
						break;
					cx += skeleton_dx[next_dir];
					cy += skeleton_dy[next_dir];
					path.push_back(indexOf(cx, cy));
					back_dir = (next_dir + 4) % 8;
				}
				if (reached_junction && length <= max_length && path.size() >= 2)
				{
					for (std::size_t i = 0; i + 1 < path.size(); ++i)
						to_remove.push_back(path[i]);
				}
			}
		}
		if (to_remove.empty())
			break;
		for (auto const index : to_remove)
			skeleton[index] = 0;
	}
}

double polylineLength(const std::vector<QPointF>& points, bool closed)
{
	double length = 0.0;
	for (std::size_t i = 1; i < points.size(); ++i)
		length += std::hypot(points[i].x() - points[i - 1].x(), points[i].y() - points[i - 1].y());
	if (closed && points.size() > 1)
		length += std::hypot(points.front().x() - points.back().x(), points.front().y() - points.back().y());
	return length;
}

double distanceToFragment(const SkeletonFragment& fragment, const QPointF& point)
{
	double best = std::numeric_limits<double>::max();
	auto const& points = fragment.points;
	for (std::size_t i = 1; i < points.size(); ++i)
		best = std::min(best, distanceToSegment(point, points[i - 1], points[i]));
	if (fragment.closed && points.size() > 2)
		best = std::min(best, distanceToSegment(point, points.back(), points.front()));
	return best;
}

std::vector<SkeletonFragment> linkSkeletonFragments(const std::vector<SkeletonFragment>& fragments,
                                                    const FragmentLinkOptions& options)
{
	auto const count = fragments.size();
	if (options.max_gap <= 0.0 || count < 2)
		return fragments;
	
	auto const joinable = [&fragments, &options](std::size_t index) {
		auto const& fragment = fragments[index];
		if (fragment.closed || fragment.points.size() < 2)
			return false;
		if (options.max_fragment_length > 0.0
		    && polylineLength(fragment.points, false) > options.max_fragment_length)
			return false;
		return !options.can_join || options.can_join(index);
	};
	
	struct End
	{
		std::size_t fragment;
		int end;
		QPointF point;
		QPointF direction;
	};
	std::vector<End> ends;
	for (std::size_t i = 0; i < count; ++i)
	{
		if (!joinable(i))
			continue;
		auto const& fragment = fragments[i];
		auto const size = fragment.points.size();
		auto const span = std::min<std::size_t>(size - 1, 5);
		if (fragment.start_free)
			ends.push_back({ i, 0, fragment.points.front(), fragment.points.front() - fragment.points[span] });
		if (fragment.end_free)
			ends.push_back({ i, 1, fragment.points.back(), fragment.points.back() - fragment.points[size - 1 - span] });
	}
	auto const end_count = ends.size();
	if (end_count < 2)
		return fragments;
	
	// Only the free ends of the fragments are linked, so the search radius stays
	// small; a spatial hash keeps the search local on large images.
	auto const radius = std::ceil(options.max_gap + options.stroke_width + 1.0);
	auto const accept_distance = radius + options.stroke_width;
	auto const cell_size = std::max(1.0, radius);
	auto const cellKey = [](int cx, int cy) -> quint64 {
		return (quint64(quint32(cx)) << 32) | quint32(cy);
	};
	QHash<quint64, std::vector<int>> grid;
	for (int i = 0; i < int(end_count); ++i)
	{
		grid[cellKey(int(std::floor(ends[std::size_t(i)].point.x() / cell_size)),
		             int(std::floor(ends[std::size_t(i)].point.y() / cell_size)))].push_back(i);
	}
	
	constexpr double min_alignment = 0.6;
	std::vector<int> best(end_count, -1);
	std::vector<double> best_distance(end_count, std::numeric_limits<double>::max());
	for (int i = 0; i < int(end_count); ++i)
	{
		auto const& a = ends[std::size_t(i)];
		auto const a_length = std::hypot(a.direction.x(), a.direction.y());
		if (a_length <= 0.0)
			continue;
		int const min_cx = int(std::floor((a.point.x() - accept_distance) / cell_size));
		int const max_cx = int(std::floor((a.point.x() + accept_distance) / cell_size));
		int const min_cy = int(std::floor((a.point.y() - accept_distance) / cell_size));
		int const max_cy = int(std::floor((a.point.y() + accept_distance) / cell_size));
		for (int cy = min_cy; cy <= max_cy; ++cy)
		{
			for (int cx = min_cx; cx <= max_cx; ++cx)
			{
				auto const found = grid.constFind(cellKey(cx, cy));
				if (found == grid.constEnd())
					continue;
				for (auto const j : found.value())
				{
					if (j == i)
						continue;
					auto const& b = ends[std::size_t(j)];
					if (b.fragment == a.fragment)
						continue;
					auto const dx = b.point.x() - a.point.x();
					auto const dy = b.point.y() - a.point.y();
					auto const distance = std::hypot(dx, dy);
					if (distance < 1.0 || distance > accept_distance || distance >= best_distance[std::size_t(i)])
						continue;
					auto const b_length = std::hypot(b.direction.x(), b.direction.y());
					if (b_length <= 0.0)
						continue;
					auto const vx = dx / distance;
					auto const vy = dy / distance;
					// The candidate end must lie in the forward direction of this end.
					if ((vx * a.direction.x() + vy * a.direction.y()) / a_length < min_alignment)
						continue;
					// The candidate end must point back toward this end.
					if ((vx * b.direction.x() + vy * b.direction.y()) / b_length > -min_alignment)
						continue;
					// Both strokes must continue in the same direction (not turn back).
					auto const continuation = (a.direction.x() * b.direction.x() + a.direction.y() * b.direction.y())
					                          / (a_length * b_length);
					if (continuation > -min_alignment)
						continue;
					best[std::size_t(i)] = j;
					best_distance[std::size_t(i)] = distance;
				}
			}
		}
	}
	
	// Link only pairs of ends which are the best partner of each other.
	std::vector<std::array<int, 2>> links(count, { -1, -1 });
	for (int i = 0; i < int(end_count); ++i)
	{
		auto const j = best[std::size_t(i)];
		if (j < 0 || best[std::size_t(j)] != i)
			continue;
		auto const& a = ends[std::size_t(i)];
		auto const& b = ends[std::size_t(j)];
		links[a.fragment][std::size_t(a.end)] = int(b.fragment) * 2 + b.end;
		links[b.fragment][std::size_t(b.end)] = int(a.fragment) * 2 + a.end;
	}
	
	std::vector<uchar> visited(count, 0);
	std::vector<SkeletonFragment> result;
	result.reserve(count);
	auto const appendFragment = [&fragments](std::vector<QPointF>& points, std::size_t fragment_index, int enter) {
		auto const& raw = fragments[fragment_index].points;
		if (enter == 0)
			points.insert(points.end(), raw.begin(), raw.end());
		else
			points.insert(points.end(), raw.rbegin(), raw.rend());
	};
	auto const chainFrom = [&](std::size_t start, int enter_end, bool closed) {
		SkeletonFragment chain;
		chain.closed = closed;
		auto current = start;
		auto enter = enter_end;
		while (!visited[current])
		{
			visited[current] = 1;
			appendFragment(chain.points, current, enter);
			auto const next = links[current][std::size_t(1 - enter)];
			if (next < 0)
				break;
			current = std::size_t(next / 2);
			enter = next % 2;
		}
		return chain;
	};
	// Chains which start or end at an unlinked end.
	for (std::size_t fi = 0; fi < count; ++fi)
	{
		if (visited[fi])
			continue;
		if (fragments[fi].closed)
		{
			visited[fi] = 1;
			result.push_back(fragments[fi]);
			continue;
		}
		if (links[fi][0] >= 0 && links[fi][1] >= 0)
			continue;
		auto const enter_end = links[fi][0] < 0 ? 0 : 1;
		result.push_back(chainFrom(fi, enter_end, false));
	}
	// Cycles of linked fragments.
	for (std::size_t fi = 0; fi < count; ++fi)
	{
		if (visited[fi])
			continue;
		result.push_back(chainFrom(fi, 0, true));
	}
	return result;
}

double signedArea(const std::vector<QPointF>& points)
{
	double sum = 0.0;
	auto const count = points.size();
	for (std::size_t i = 0; i < count; ++i)
	{
		auto const& a = points[i];
		auto const& b = points[(i + 1) % count];
		sum += a.x() * b.y() - b.x() * a.y();
	}
	return sum / 2.0;
}

bool pointInPolygon(const QPointF& point, const std::vector<QPointF>& polygon)
{
	bool inside = false;
	auto const count = polygon.size();
	for (std::size_t i = 0, j = count - 1; i < count; j = i++)
	{
		auto const& a = polygon[i];
		auto const& b = polygon[j];
		if (((a.y() > point.y()) != (b.y() > point.y()))
		    && (point.x() < (b.x() - a.x()) * (point.y() - a.y()) / (b.y() - a.y()) + a.x()))
		{
			inside = !inside;
		}
	}
	return inside;
}

double pointLineDistance(const QPointF& point, const QPointF& a, const QPointF& b)
{
	auto const dx = b.x() - a.x();
	auto const dy = b.y() - a.y();
	auto const length_squared = dx * dx + dy * dy;
	if (length_squared <= 0.0)
		return QLineF(a, point).length();
	return std::abs(dy * point.x() - dx * point.y() + b.x() * a.y() - b.y() * a.x()) / std::sqrt(length_squared);
}

void simplifyPolyline(const std::vector<QPointF>& input,
                      std::size_t first, std::size_t last,
                      double tolerance,
                      std::vector<char>& keep)
{
	std::vector<std::pair<std::size_t, std::size_t>> stack;
	stack.emplace_back(first, last);
	while (!stack.empty())
	{
		auto const range = stack.back();
		stack.pop_back();
		if (range.second <= range.first + 1)
			continue;
		double max_distance = -1.0;
		std::size_t max_index = range.first;
		for (std::size_t i = range.first + 1; i < range.second; ++i)
		{
			auto const distance = pointLineDistance(input[i], input[range.first], input[range.second]);
			if (distance > max_distance)
			{
				max_distance = distance;
				max_index = i;
			}
		}
		if (max_distance > tolerance)
		{
			keep[max_index] = 1;
			stack.emplace_back(range.first, max_index);
			stack.emplace_back(max_index, range.second);
		}
	}
}

std::vector<QPointF> simplifyClosedLoop(const std::vector<QPointF>& input, double tolerance)
{
	auto const count = input.size();
	if (count < 4)
		return input;
	
	std::size_t farthest = 0;
	double farthest_distance = -1.0;
	for (std::size_t i = 1; i < count; ++i)
	{
		auto const dx = input[i].x() - input[0].x();
		auto const dy = input[i].y() - input[0].y();
		auto const distance = dx * dx + dy * dy;
		if (distance > farthest_distance)
		{
			farthest_distance = distance;
			farthest = i;
		}
	}
	if (farthest == 0)
		return input;
	
	std::vector<char> keep(count, 0);
	keep[0] = 1;
	keep[farthest] = 1;
	simplifyPolyline(input, 0, farthest, tolerance, keep);
	
	// Second half, including the closing segment back to point 0.
	std::vector<QPointF> second_half;
	second_half.reserve(count - farthest + 1);
	for (std::size_t i = farthest; i < count; ++i)
		second_half.push_back(input[i]);
	second_half.push_back(input[0]);
	std::vector<char> keep_second(second_half.size(), 0);
	keep_second[0] = 1;
	keep_second.back() = 1;
	simplifyPolyline(second_half, 0, second_half.size() - 1, tolerance, keep_second);
	
	std::vector<QPointF> result;
	result.reserve(count);
	for (std::size_t i = 0; i <= farthest; ++i)
	{
		if (keep[i])
			result.push_back(input[i]);
	}
	for (std::size_t i = farthest + 1; i < count; ++i)
	{
		if (keep_second[i - farthest])
			result.push_back(input[i]);
	}
	return result;
}

namespace {

constexpr double contour_pi = 3.14159265358979323846;

// Contours smaller than this perimeter (in pixels) are simplified as before,
// without smoothing: smoothing would remove their shape.
constexpr double regularize_min_perimeter = 50.0;
constexpr double regularize_step = 1.0;
constexpr double regularize_min_sigma = 0.8;
constexpr double regularize_max_sigma = 2.0;
constexpr double regularize_simplify_tolerance = 0.9;
constexpr double regularize_line_fit_tolerance = 0.75;
/// Window (in pixels along the contour) for measuring the turning angle.
constexpr double regularize_corner_window = 4.0;
/// Minimum turning angle of a corner, in degrees.
constexpr double regularize_corner_angle = 35.0;
constexpr double regularize_snap_angle = 2.0;
constexpr double regularize_intersection_limit = 2.0;

struct FittedLine
{
	QPointF origin;
	QPointF direction;
};

/// Resamples the closed loop at approximately equal distances.
std::vector<QPointF> resampleClosedLoop(const std::vector<QPointF>& points, double step)
{
	std::vector<QPointF> result;
	auto const count = points.size();
	result.reserve(count * 2);
	for (std::size_t i = 0; i < count; ++i)
	{
		auto const& a = points[i];
		auto const& b = points[(i + 1) % count];
		auto const length = std::hypot(b.x() - a.x(), b.y() - a.y());
		auto const parts = std::max<std::size_t>(1, std::size_t(std::lround(length / step)));
		for (std::size_t j = 0; j < parts; ++j)
		{
			auto const t = double(j) / double(parts);
			result.emplace_back(a.x() + (b.x() - a.x()) * t, a.y() + (b.y() - a.y()) * t);
		}
	}
	return result;
}

/// Smooths the evenly sampled closed loop with a Gaussian kernel.
void smoothClosedLoop(std::vector<QPointF>& points, double sigma)
{
	auto const count = points.size();
	if (count < 8 || sigma <= 0.0)
		return;
	int const radius = std::max(1, int(std::ceil(3.0 * sigma)));
	if (count <= std::size_t(2 * radius))
		return;
	std::vector<double> weights(std::size_t(2 * radius + 1));
	double weight_sum = 0.0;
	for (int j = -radius; j <= radius; ++j)
	{
		auto const weight = std::exp(-0.5 * (double(j) / sigma) * (double(j) / sigma));
		weights[std::size_t(j + radius)] = weight;
		weight_sum += weight;
	}
	std::vector<QPointF> smoothed(count);
	for (std::size_t i = 0; i < count; ++i)
	{
		double sx = 0.0;
		double sy = 0.0;
		for (int j = -radius; j <= radius; ++j)
		{
			auto index = (int(i) + j) % int(count);
			if (index < 0)
				index += int(count);
			auto const weight = weights[std::size_t(j + radius)];
			sx += points[std::size_t(index)].x() * weight;
			sy += points[std::size_t(index)].y() * weight;
		}
		smoothed[i] = QPointF(sx / weight_sum, sy / weight_sum);
	}
	points = std::move(smoothed);
}

/// Simplifies an open polyline (a chain between two corners) by the RDP algorithm.
std::vector<QPointF> simplifyOpenChain(const std::vector<QPointF>& points, double tolerance)
{
	if (points.size() < 3)
		return points;
	std::vector<char> keep(points.size(), 0);
	keep.front() = 1;
	keep.back() = 1;
	simplifyPolyline(points, 0, points.size() - 1, tolerance, keep);
	std::vector<QPointF> result;
	result.reserve(points.size());
	for (std::size_t i = 0; i < points.size(); ++i)
	{
		if (keep[i])
			result.push_back(points[i]);
	}
	return result;
}

double turnAngleDegrees(const QPointF& before, const QPointF& at, const QPointF& after)
{
	auto const v1x = at.x() - before.x();
	auto const v1y = at.y() - before.y();
	auto const v2x = after.x() - at.x();
	auto const v2y = after.y() - at.y();
	auto const l1 = std::hypot(v1x, v1y);
	auto const l2 = std::hypot(v2x, v2y);
	if (l1 <= 0.0 || l2 <= 0.0)
		return 0.0;
	auto const dot = std::clamp((v1x * v2x + v1y * v2y) / (l1 * l2), -1.0, 1.0);
	return std::acos(dot) * 180.0 / contour_pi;
}

/// Fits a line through the points in the index range [first, last] by principal-axis analysis.
bool fitLine(const std::vector<QPointF>& points, std::size_t first, std::size_t last, FittedLine& line)
{
	if (last <= first)
		return false;
	auto const count = double(last - first + 1);
	double mx = 0.0;
	double my = 0.0;
	for (std::size_t i = first; i <= last; ++i)
	{
		mx += points[i].x();
		my += points[i].y();
	}
	mx /= count;
	my /= count;
	double sxx = 0.0;
	double syy = 0.0;
	double sxy = 0.0;
	for (std::size_t i = first; i <= last; ++i)
	{
		auto const dx = points[i].x() - mx;
		auto const dy = points[i].y() - my;
		sxx += dx * dx;
		syy += dy * dy;
		sxy += dx * dy;
	}
	auto const theta = 0.5 * std::atan2(2.0 * sxy, sxx - syy);
	line.origin = QPointF(mx, my);
	line.direction = QPointF(std::cos(theta), std::sin(theta));
	return true;
}

bool intersectLines(const FittedLine& a, const FittedLine& b, QPointF& result)
{
	auto const det = a.direction.x() * (-b.direction.y()) - a.direction.y() * (-b.direction.x());
	if (std::abs(det) < 1e-9)
		return false;
	auto const rx = b.origin.x() - a.origin.x();
	auto const ry = b.origin.y() - a.origin.y();
	auto const t = (rx * (-b.direction.y()) - ry * (-b.direction.x())) / det;
	result = QPointF(a.origin.x() + t * a.direction.x(), a.origin.y() + t * a.direction.y());
	return true;
}

/**
 * Simplifies a traced pixel-boundary loop and straightens its edges.
 *
 * The pixel boundary of a raster region is a staircase, and anti-aliased image
 * edges make it wiggle by about one pixel. The loop is resampled and smoothed
 * along its length in sub-pixel precision. Corners are the local maxima of the
 * turning angle of the smoothed contour. Each straight section between two
 * corners is replaced by its least-squares line (snapped to horizontal or
 * vertical when very close), and the corners are the intersections of the
 * adjacent lines. Curved sections keep the smoothed simplification.
 */
std::vector<QPointF> regularizeClosedLoop(const std::vector<QPointF>& corners)
{
	double perimeter = 0.0;
	auto const corner_count = corners.size();
	for (std::size_t i = 0; i < corner_count; ++i)
	{
		auto const& a = corners[i];
		auto const& b = corners[(i + 1) % corner_count];
		perimeter += std::hypot(b.x() - a.x(), b.y() - a.y());
	}
	if (perimeter < regularize_min_perimeter)
		return simplifyClosedLoop(corners, 0.75);
	
	auto dense = resampleClosedLoop(corners, regularize_step);
	auto const sigma = std::clamp(perimeter / 30.0, regularize_min_sigma, regularize_max_sigma);
	smoothClosedLoop(dense, sigma);
	auto const count = dense.size();
	int const window = int(std::max(1.0, regularize_corner_window));
	if (count < 8 || count <= std::size_t(2 * window))
		return simplifyClosedLoop(corners, 0.75);
	
	// Turning angle of the smoothed contour, measured over a small window.
	std::vector<double> turns(count, 0.0);
	for (std::size_t i = 0; i < count; ++i)
	{
		auto const before = dense[(i + count - std::size_t(window)) % count];
		auto const after = dense[(i + std::size_t(window)) % count];
		turns[i] = turnAngleDegrees(before, dense[i], after);
	}
	// Corners are the local maxima of the turning angle above the threshold.
	std::vector<std::size_t> corner_indices;
	for (std::size_t i = 0; i < count; ++i)
	{
		if (turns[i] < regularize_corner_angle)
			continue;
		bool is_maximum = true;
		for (int j = -window; j <= window && is_maximum; ++j)
		{
			if (j == 0)
				continue;
			auto index = int(i) + j;
			if (index < 0)
				index += int(count);
			else if (index >= int(count))
				index -= int(count);
			auto const other = std::size_t(index);
			if (turns[other] > turns[i] || (turns[other] == turns[i] && other < i))
				is_maximum = false;
		}
		if (is_maximum)
			corner_indices.push_back(i);
	}
	auto const fitFallback = [&dense, &corners]() {
		auto const simplified = simplifyClosedLoop(dense, regularize_simplify_tolerance);
		if (simplified.size() >= 3)
			return simplified;
		return simplifyClosedLoop(corners, 0.75);
	};
	if (corner_indices.empty())
		return fitFallback();
	
	struct Chain
	{
		bool straight = false;
		FittedLine line;
		std::vector<QPointF> points;
	};
	auto const k = corner_indices.size();
	std::vector<Chain> chains(k);
	for (std::size_t ci = 0; ci < k; ++ci)
	{
		auto const start = corner_indices[ci];
		auto const end = corner_indices[(ci + 1) % k];
		Chain& chain = chains[ci];
		auto i = start;
		while (true)
		{
			chain.points.push_back(dense[i]);
			if (i == end)
				break;
			i = (i + 1) % count;
			if (chain.points.size() > count)
				break;
		}
		auto const size = chain.points.size();
		auto const trim = std::min(std::size_t(window), size / 4);
		auto const fit_first = trim;
		auto const fit_last = size - 1 - trim;
		if (fit_last >= fit_first + 2 && fitLine(chain.points, fit_first, fit_last, chain.line))
		{
			auto const dx = chain.line.direction.x();
			auto const dy = chain.line.direction.y();
			double residual = 0.0;
			for (std::size_t p = fit_first; p <= fit_last; ++p)
			{
				auto const px = chain.points[p].x() - chain.line.origin.x();
				auto const py = chain.points[p].y() - chain.line.origin.y();
				residual = std::max(residual, std::abs(px * dy - py * dx));
			}
			if (residual <= regularize_line_fit_tolerance)
			{
				chain.straight = true;
				auto angle = std::fmod(std::atan2(dy, dx) * 180.0 / contour_pi + 180.0, 180.0);
				if (angle < 0.0)
					angle += 180.0;
				if (angle < regularize_snap_angle || angle > 180.0 - regularize_snap_angle)
					chain.line.direction = QPointF(1.0, 0.0);
				else if (std::abs(angle - 90.0) < regularize_snap_angle)
					chain.line.direction = QPointF(0.0, 1.0);
			}
		}
	}
	
	std::vector<QPointF> result;
	result.reserve(2 * k);
	for (std::size_t ci = 0; ci < k; ++ci)
	{
		auto corner_point = dense[corner_indices[ci]];
		auto const& previous = chains[(ci + k - 1) % k];
		auto const& next = chains[ci];
		if (previous.straight && next.straight)
		{
			QPointF intersection;
			if (intersectLines(previous.line, next.line, intersection)
			    && std::hypot(intersection.x() - corner_point.x(), intersection.y() - corner_point.y())
			       <= regularize_intersection_limit)
			{
				corner_point = intersection;
			}
		}
		result.push_back(corner_point);
		if (!next.straight && next.points.size() > 2)
		{
			// Keep the simplified shape of curved sections, without the corners.
			auto const simplified = simplifyOpenChain(next.points, regularize_simplify_tolerance);
			for (std::size_t p = 1; p + 1 < simplified.size(); ++p)
				result.push_back(simplified[p]);
		}
	}
	if (result.size() < 3)
		return simplifyClosedLoop(corners, 0.75);
	return result;
}

/// Resamples an open polyline at approximately equal distances, keeping its endpoints.
std::vector<QPointF> resampleOpenPolyline(const std::vector<QPointF>& points, double step)
{
	std::vector<QPointF> result;
	if (points.empty())
		return result;
	result.reserve(points.size() * 2);
	result.push_back(points.front());
	for (std::size_t i = 0; i + 1 < points.size(); ++i)
	{
		auto const& a = points[i];
		auto const& b = points[i + 1];
		auto const length = std::hypot(b.x() - a.x(), b.y() - a.y());
		if (length <= 0.0)
			continue;
		auto const parts = std::max<std::size_t>(1, std::size_t(std::lround(length / step)));
		for (std::size_t j = 1; j < parts; ++j)
		{
			auto const t = double(j) / double(parts);
			result.emplace_back(a.x() + (b.x() - a.x()) * t, a.y() + (b.y() - a.y()) * t);
		}
		result.push_back(b);
	}
	return result;
}

/// Smooths an evenly sampled open polyline with a Gaussian kernel.
void smoothOpenPolyline(std::vector<QPointF>& points, double sigma)
{
	auto const count = points.size();
	if (count < 8 || sigma <= 0.0)
		return;
	int const radius = std::max(1, int(std::ceil(3.0 * sigma)));
	std::vector<double> weights(std::size_t(2 * radius + 1));
	for (int j = -radius; j <= radius; ++j)
		weights[std::size_t(j + radius)] = std::exp(-0.5 * (double(j) / sigma) * (double(j) / sigma));
	std::vector<QPointF> smoothed(count);
	for (std::size_t i = 0; i < count; ++i)
	{
		double sx = 0.0;
		double sy = 0.0;
		double sum = 0.0;
		for (int j = -radius; j <= radius; ++j)
		{
			auto const pos = std::ptrdiff_t(i) + j;
			if (pos < 0 || pos >= std::ptrdiff_t(count))
				continue;
			auto const weight = weights[std::size_t(j + radius)];
			sx += points[std::size_t(pos)].x() * weight;
			sy += points[std::size_t(pos)].y() * weight;
			sum += weight;
		}
		smoothed[i] = QPointF(sx / sum, sy / sum);
	}
	points = std::move(smoothed);
}

/**
 * Simplifies an open traced polyline and straightens its straight sections.
 *
 * The endpoints of the polyline are kept exactly, so that the branches of a
 * junction, which share the same skeleton pixel, still meet after processing.
 * Long chains between corners are replaced by their least-squares line
 * (snapped to horizontal or vertical when very close); curved chains keep the
 * smoothed simplification.
 */
std::vector<QPointF> regularizeOpenPolylineImpl(const std::vector<QPointF>& input)
{
	auto const input_count = input.size();
	if (input_count < 3)
		return input;
	double length = 0.0;
	for (std::size_t i = 0; i + 1 < input_count; ++i)
		length += std::hypot(input[i + 1].x() - input[i].x(), input[i + 1].y() - input[i].y());
	
	auto const first_point = input.front();
	auto const last_point = input.back();
	auto dense = resampleOpenPolyline(input, regularize_step);
	auto const sigma = std::clamp(length / 30.0, regularize_min_sigma, regularize_max_sigma);
	smoothOpenPolyline(dense, sigma);
	dense.front() = first_point;
	dense.back() = last_point;
	auto const count = dense.size();
	int const window = int(std::max(1.0, regularize_corner_window));
	if (count < 8 || count <= std::size_t(2 * window + 2))
		return simplifyOpenChain(dense, regularize_simplify_tolerance);
	
	std::vector<double> turns(count, 0.0);
	for (std::size_t i = std::size_t(window); i + std::size_t(window) < count; ++i)
		turns[i] = turnAngleDegrees(dense[i - std::size_t(window)], dense[i], dense[i + std::size_t(window)]);
	std::vector<std::size_t> corner_indices;
	for (std::size_t i = std::size_t(window); i + std::size_t(window) < count; ++i)
	{
		if (turns[i] < regularize_corner_angle)
			continue;
		bool is_maximum = true;
		for (int j = -window; j <= window && is_maximum; ++j)
		{
			if (j == 0)
				continue;
			auto const other = std::ptrdiff_t(i) + j;
			if (other < 0 || other >= std::ptrdiff_t(count))
				continue;
			auto const other_index = std::size_t(other);
			if (turns[other_index] > turns[i] || (turns[other_index] == turns[i] && other_index < i))
				is_maximum = false;
		}
		if (is_maximum)
			corner_indices.push_back(i);
	}
	
	std::vector<std::size_t> bounds;
	bounds.reserve(corner_indices.size() + 2);
	bounds.push_back(0);
	for (auto const index : corner_indices)
		bounds.push_back(index);
	bounds.push_back(count - 1);
	
	struct Chain
	{
		bool straight = false;
		FittedLine line;
		std::vector<QPointF> points;
	};
	std::vector<Chain> chains(bounds.size() - 1);
	for (std::size_t ci = 0; ci < chains.size(); ++ci)
	{
		auto& chain = chains[ci];
		chain.points.reserve(bounds[ci + 1] - bounds[ci] + 1);
		for (auto i = bounds[ci]; i <= bounds[ci + 1]; ++i)
			chain.points.push_back(dense[i]);
		auto const size = chain.points.size();
		auto const trim = std::min(std::size_t(window), size / 4);
		auto const fit_first = trim;
		auto const fit_last = size - 1 - trim;
		if (fit_last >= fit_first + 2 && fitLine(chain.points, fit_first, fit_last, chain.line))
		{
			auto const dx = chain.line.direction.x();
			auto const dy = chain.line.direction.y();
			double residual = 0.0;
			for (auto p = fit_first; p <= fit_last; ++p)
			{
				auto const px = chain.points[p].x() - chain.line.origin.x();
				auto const py = chain.points[p].y() - chain.line.origin.y();
				residual = std::max(residual, std::abs(px * dy - py * dx));
			}
			if (residual <= regularize_line_fit_tolerance)
			{
				chain.straight = true;
				auto angle = std::fmod(std::atan2(dy, dx) * 180.0 / contour_pi + 180.0, 180.0);
				if (angle < 0.0)
					angle += 180.0;
				if (angle < regularize_snap_angle || angle > 180.0 - regularize_snap_angle)
					chain.line.direction = QPointF(1.0, 0.0);
				else if (std::abs(angle - 90.0) < regularize_snap_angle)
					chain.line.direction = QPointF(0.0, 1.0);
			}
		}
	}
	
	std::vector<QPointF> result;
	result.reserve(2 * chains.size() + 4);
	result.push_back(first_point);
	for (std::size_t ci = 0; ci < chains.size(); ++ci)
	{
		if (ci > 0)
		{
			auto corner_point = dense[bounds[ci]];
			auto const& previous = chains[ci - 1];
			auto const& next = chains[ci];
			if (previous.straight && next.straight)
			{
				QPointF intersection;
				if (intersectLines(previous.line, next.line, intersection)
				    && std::hypot(intersection.x() - corner_point.x(), intersection.y() - corner_point.y())
				       <= regularize_intersection_limit)
				{
					corner_point = intersection;
				}
			}
			result.push_back(corner_point);
		}
		auto const& chain = chains[ci];
		if (!chain.straight && chain.points.size() > 2)
		{
			auto const simplified = simplifyOpenChain(chain.points, regularize_simplify_tolerance);
			for (std::size_t p = 1; p + 1 < simplified.size(); ++p)
				result.push_back(simplified[p]);
		}
	}
	result.push_back(last_point);
	
	std::vector<QPointF> cleaned;
	cleaned.reserve(result.size());
	for (auto const& point : result)
	{
		if (!cleaned.empty() && QLineF(cleaned.back(), point).length() < 1e-6)
			continue;
		cleaned.push_back(point);
	}
	if (cleaned.size() < 2)
	{
		cleaned.clear();
		cleaned.push_back(first_point);
		cleaned.push_back(last_point);
	}
	return cleaned;
}

}  // namespace


std::vector<QPointF> regularizeOpenPolyline(const std::vector<QPointF>& points)
{
	return regularizeOpenPolylineImpl(points);
}

std::vector<QPointF> regularizeClosedPolyline(const std::vector<QPointF>& points)
{
	return regularizeClosedLoop(points);
}


std::vector<BoundaryLoop> traceBoundaryLoops(const std::vector<uchar>& mask,
                                             int width, int height,
                                             double min_area,
                                             const FractionCallback& progress)
{
	auto const grid_width = width + 1;
	auto const vertex_count = std::size_t(grid_width * (height + 1));
	std::vector<uchar> outgoing(vertex_count, 0);
	std::vector<uchar> used(vertex_count, 0);
	
	auto const filled = [&mask, width, height](int x, int y) {
		return x >= 0 && x < width && y >= 0 && y < height
		       && mask[std::size_t(y * width + x)] != 0;
	};
	
	for (int y = 0; y < height; ++y)
	{
		for (int x = 0; x < width; ++x)
		{
			if (!filled(x, y))
				continue;
			// Directions: 0 = right, 1 = down, 2 = left, 3 = up.
			if (!filled(x, y - 1))
				outgoing[std::size_t(y * grid_width + x)] |= 1u << 0;
			if (!filled(x + 1, y))
				outgoing[std::size_t(y * grid_width + x + 1)] |= 1u << 1;
			if (!filled(x, y + 1))
				outgoing[std::size_t((y + 1) * grid_width + x + 1)] |= 1u << 2;
			if (!filled(x - 1, y))
				outgoing[std::size_t((y + 1) * grid_width + x)] |= 1u << 3;
		}
		if (progress && ((y % 16) == 15 || y + 1 == height))
			progress(0.25 * double(y + 1) / double(height));
	}
	
	static constexpr int dx[4] = { 1, 0, -1, 0 };
	static constexpr int dy[4] = { 0, 1, 0, -1 };
	
	std::vector<BoundaryLoop> loops;
	std::vector<QPoint> path;
	path.reserve(1024);
	
	for (int sy = 0; sy <= height; ++sy)
	{
		if (progress && ((sy % 16) == 15 || sy == height))
			progress(0.25 + 0.75 * double(sy + 1) / double(height + 1));
		for (int sx = 0; sx <= width; ++sx)
		{
			for (int start_dir = 0; start_dir < 4; ++start_dir)
			{
				auto const start_index = std::size_t(sy * grid_width + sx);
				if (!(outgoing[start_index] & (1u << start_dir))
				    || (used[start_index] & (1u << start_dir)))
					continue;
				
				path.clear();
				int x = sx;
				int y = sy;
				int dir = start_dir;
				while (true)
				{
					path.emplace_back(x, y);
					used[std::size_t(y * grid_width + x)] |= static_cast<uchar>(1u << dir);
					auto const next_x = x + dx[dir];
					auto const next_y = y + dy[dir];
					if (next_x == sx && next_y == sy)
						break;
					
					auto const next_index = std::size_t(next_y * grid_width + next_x);
					auto const available = static_cast<unsigned int>(outgoing[next_index] & ~used[next_index]);
					int next_dir = -1;
					static constexpr int turn_order[4] = { 1, 0, 3, 2 };
					for (auto const offset : turn_order)
					{
						auto const candidate = (dir + offset) % 4;
						if (available & (1u << candidate))
						{
							next_dir = candidate;
							break;
						}
					}
					if (next_dir < 0)
					{
						// Should not happen for a properly built boundary graph.
						path.clear();
						break;
					}
					x = next_x;
					y = next_y;
					dir = next_dir;
				}
				
				if (path.size() < 4)
					continue;
				
				// Drop collinear vertices (the pixel-boundary trace has unit steps).
				std::vector<QPointF> corners;
				corners.reserve(path.size());
				auto const count = path.size();
				for (std::size_t i = 0; i < count; ++i)
				{
					auto const& prev = path[(i + count - 1) % count];
					auto const& cur = path[i];
					auto const& next = path[(i + 1) % count];
					auto const d1 = cur - prev;
					auto const d2 = next - cur;
					if (d1 != d2)
						corners.emplace_back(cur.x(), cur.y());
				}
				if (corners.size() < 3)
					continue;
				
				auto const area = signedArea(corners);
				if (std::abs(area) < min_area)
					continue;
				
				auto simplified = regularizeClosedLoop(corners);
				if (simplified.size() < 3)
					continue;
				
				BoundaryLoop loop;
				loop.points = std::move(simplified);
				loop.area = area;
				loops.push_back(std::move(loop));
			}
		}
	}
	return loops;
}
#endif

}  // namespace RasterAnalysis
}  // namespace OpenOrienteering
