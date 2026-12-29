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

#ifndef OPENORIENTEERING_RASTER_ANALYSIS_H
#define OPENORIENTEERING_RASTER_ANALYSIS_H

#include <array>
#include <cstddef>
#include <functional>
#include <vector>

#include <QtGlobal>
#include <QHash>
#include <QImage>
#include <QList>
#include <QPointF>
#include <QRgb>
#include <QString>

#include "import/raster_map_importer.h"

namespace OpenOrienteering {

class Map;
class Symbol;

/**
 * Shared color analysis and geometry helpers of the raster import features.
 *
 * The functions of this namespace map the colors of a raster image to the
 * colors of the map's symbol set and trace pixel regions along their pixel
 * boundaries. They are used by RasterMapImporter (full map import) and by
 * RasterObjectExtractor (interactive import of single objects).
 */
namespace RasterAnalysis {

using FractionCallback = std::function<void(double fraction)>;

// ---------------------------------------------------------------------------
// Color matching (Lab color space)

struct LabColor
{
	double l;
	double a;
	double b;
};

double linearizeSrgb(double value);
LabColor rgbToLab(QRgb rgb);
double labDistanceSquared(const LabColor& lhs, const LabColor& rhs);

/// Minimum and maximum of the automatic color tolerance (Lab distance).
constexpr double min_color_tolerance = 3.0;
constexpr double max_color_tolerance = 30.0;

/**
 * Returns the automatic color tolerance around a color of the image.
 *
 * The tolerance is half the distance from the nearest reference color to the
 * nearest other reference color, clamped to the allowed range. It keeps the
 * neighboring colors of the symbol set apart, with a margin for antialiasing
 * and small color deviations. Sets nearest_index to the nearest reference color.
 */
double automaticColorTolerance(const std::vector<LabColor>& reference_lab,
                               const LabColor& color,
                               int& nearest_index);


// ---------------------------------------------------------------------------
// Symbol set palette

/// A color of the symbol set together with the symbols which can use it.
struct PaletteEntry
{
	QRgb rgb = 0;
	QString name;
	QList<const Symbol*> area_symbols;
	QList<const Symbol*> line_symbols;
};

bool isBaseSymbol(const Symbol* symbol);
bool isAreaLikeSymbol(const Symbol* symbol);
bool isLineLikeSymbol(const Symbol* symbol);
bool hasFillPatterns(const Symbol* symbol);
bool isSolidAreaSymbol(const Symbol* symbol);
void sortSymbols(QList<const Symbol*>& symbols, bool prefer_solid_areas);
void buildPalette(const Map& map, std::vector<PaletteEntry>& palette);


// ---------------------------------------------------------------------------
// Lookup table and pixel classification

constexpr int lookup_size = 1 << 18;
constexpr int lookup_rank_count = 8;
constexpr double lookup_max_distance = 30.0;
constexpr int blend_max_residual = 15;
/// Radius of the search for reference colors around an ambiguous pixel.
constexpr int seed_search_radius = 2;
constexpr int seed_window_size = (2 * seed_search_radius + 1) * (2 * seed_search_radius + 1) - 1;
constexpr int neighbor_dx[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
constexpr int neighbor_dy[8] = { -1, -1, -1, 0, 0, 1, 1, 1 };

/// 6-bit RGB bin of a color; the bin center is at most 2 levels away from a color.
inline int pixelBin(QRgb rgb)
{
	return ((qRed(rgb) >> 2) << 12) | ((qGreen(rgb) >> 2) << 6) | (qBlue(rgb) >> 2);
}

/// A color sampled in the raster image representing a palette color.
struct ReferenceEntry
{
	QRgb rgb = 0;
	int palette_index = -1;
};

/// Classification of 6-bit RGB bins against the reference colors.
struct ColorLookup
{
	/// Nearest reference color of each bin (unrestricted by any distance threshold).
	std::vector<qint16> best;
	/// True if the nearest color is within tolerance, even if the runner-up is close.
	std::vector<uchar> in_tolerance;
	/// True if the nearest color is within tolerance and clearly separated from the runner-up.
	std::vector<uchar> confident;
	/// Reference color which lies in the bin, or -1; the pixels of such a bin are
	/// (nearly) reference colors and serve as the sides of blend detection.
	std::vector<qint16> tight_reference;
	/// Reference colors ordered by distance, nearest first; used to choose among neighbor colors.
	std::vector<std::array<qint16, lookup_rank_count>> ranked;
	std::vector<QRgb> reference_rgb;
	std::vector<LabColor> reference_lab;
	std::vector<qint16> reference_class;
};

/// Maps the palette colors to the other screen color table of the symbol set:
/// the official IOF screen colors for symbol sets which use the legacy colors,
/// and vice versa. The official colors have a curated pair; for the remaining
/// custom RGB colors the other color is derived from the CMYK values, i.e. it
/// is the color which the older symbol sets use.
QHash<QRgb, QRgb> alternativePaletteColors(const Map& map);

/**
 * Builds the default reference entries from the palette.
 *
 * Uses the palette colors which area or line symbols can assign to map objects.
 * For symbol sets with two screen color tables, the color of the other table
 * is added as a reference of the same palette color too, so that one palette
 * color is recognized whether the raster image was rendered with the official
 * screen colors or with the legacy colors.
 */
void buildDefaultReferences(const std::vector<PaletteEntry>& palette,
                            const QHash<QRgb, QRgb>& alternatives,
                            std::vector<ReferenceEntry>& references);

/**
 * Builds the reference entries used for classifying the image pixels.
 *
 * If user_references are given, they define the reference colors; otherwise
 * the default references of the palette are used.
 */
void buildReferences(const std::vector<PaletteEntry>& palette,
                     const QHash<QRgb, QRgb>& alternatives,
                     const QList<RasterMapImporter::ColorReference>& user_references,
                     std::vector<ReferenceEntry>& references);

ColorLookup buildColorLookup(const std::vector<ReferenceEntry>& references);

void classifyPixels(const QImage& image, const ColorLookup& lookup,
                    std::vector<int>& pixel_classes,
                    const FractionCallback& progress = {});

/// Fits the pixel as a blend t * a + (1 - t) * b and returns t.
double blendWeight(QRgb pixel, QRgb a, QRgb b, int& residual);

int nearestNeighborColor(QRgb pixel, int bin, const ColorLookup& lookup,
                         const int* colors, int color_count);

/// Chooses the color of an ambiguous pixel from its own reference color and
/// the reference colors around it. Returns -1 if the pixel must stay unresolved.
int resolveAmbiguousPixel(QRgb pixel, int bin, const ColorLookup& lookup,
                          const int* colors, const int* counts, int color_count,
                          bool own_supported);

/// Removes confident labels of pixels which are actually blends of two tight neighbors.
void rejectBlendSeeds(const QImage& image, const ColorLookup& lookup, std::vector<int>& pixel_classes);

/// Collects the distinct reference colors of the seeds within the given radius around a pixel.
int collectSeedColors(const std::vector<qint16>& seeds, int width, int height,
                      int x, int y, int radius, int* colors, int* counts);

void quantizeColors(const QImage& image, const ColorLookup& lookup, int palette_size,
                    std::vector<int>& pixel_classes, std::vector<int>& pixel_counts,
                    const FractionCallback& progress = {});


// ---------------------------------------------------------------------------
// Distance transform

/// Computes the chamfer distance of the mask pixels from the nearest other pixel.
void computeDistanceTransform(const std::vector<uchar>& mask, int width, int height,
                              std::vector<float>& dt);

/// Computes the chamfer distance of the pixels of the color from the nearest other pixel.
void computeDistanceTransform(const std::vector<int>& pixel_classes, int width, int height,
                              int color_index, std::vector<float>& dt);


// ---------------------------------------------------------------------------
// Line symbol properties

/// Parameters of a line symbol which affect the vectorization of raster strokes.
struct LineSymbolSpec
{
	/// Width of the line including its visible borders, in paper millimeters.
	double width_mm = 0.0;
	bool dashed = false;
	double dash_mm = 0.0;
	double break_mm = 0.0;
	/// True if the symbol draws periodic marks along the line (e.g. fence ticks).
	bool decorated = false;
	double period_mm = 0.0;
	/**
	 * Number of marks per period and their distance, for symbols which draw
	 * several marks per spot (e.g. a fence and a prominent line feature both
	 * have ticks with the same period, but the prominent feature draws two
	 * ticks close together).
	 */
	int mid_symbols_per_spot = 1;
	double mid_symbol_distance_mm = 0.0;
};

/// Returns the parameters of the given line or combined symbol.
LineSymbolSpec lineSymbolSpec(const Symbol* symbol);


// ---------------------------------------------------------------------------
// Region boundary tracing and skeletons

#ifdef WITH_COVE

/// Thins a binary mask (0/1) to a one-pixel wide skeleton with the Rosenfeld algorithm.
bool skeletonize(const std::vector<uchar>& mask, int width, int height,
                 std::vector<uchar>& skeleton,
                 const FractionCallback& progress = {});

/// A traced skeleton chain in image coordinates (pixel centers).
struct SkeletonFragment
{
	std::vector<QPointF> points;
	bool closed = false;
	/// True if the end is a free endpoint rather than a junction.
	bool start_free = false;
	bool end_free = false;
};

/// Traces a one-pixel wide skeleton into chains between junctions and free ends.
std::vector<SkeletonFragment> traceSkeleton(const std::vector<uchar>& skeleton, int width, int height,
                                            double offset_x = 0.0, double offset_y = 0.0);

/**
 * Removes the short branches from junctions to free endpoints.
 *
 * This removes the spurs which thinning produces at the ends of thick strokes
 * and the decorations of line symbols (e.g. the ticks of a fence), while the
 * junction pixels stay in place and the main strokes are joined.
 */
void pruneSkeletonSpurs(std::vector<uchar>& skeleton, int width, int height, double max_length);

double polylineLength(const std::vector<QPointF>& points, bool closed);

/// Returns the distance from the point to the nearest point of the fragment.
double distanceToFragment(const SkeletonFragment& fragment, const QPointF& point);

/// Options for joining the free ends of skeleton fragments across gaps.
struct FragmentLinkOptions
{
	/// Maximum gap between the ends of the joined fragments; 0 disables joining.
	double max_gap = 0.0;
	/// Maximum length of a joined fragment (e.g. the dash length); 0 = no limit.
	double max_fragment_length = 0.0;
	double stroke_width = 1.0;
	/// Only fragments for which this returns true may be joined; empty = all.
	std::function<bool(std::size_t)> can_join = {};
};

/**
 * Joins the free ends of skeleton fragments which face each other across a
 * small gap (e.g. the dashes of a dashed line) into continuous chains.
 */
std::vector<SkeletonFragment> linkSkeletonFragments(const std::vector<SkeletonFragment>& fragments,
                                                    const FragmentLinkOptions& options);

/// Simplifies an open polyline and straightens its long straight sections.
std::vector<QPointF> regularizeOpenPolyline(const std::vector<QPointF>& points);

/// Simplifies a closed polyline and straightens its straight sections.
std::vector<QPointF> regularizeClosedPolyline(const std::vector<QPointF>& points);

double signedArea(const std::vector<QPointF>& points);

bool pointInPolygon(const QPointF& point, const std::vector<QPointF>& polygon);

double pointLineDistance(const QPointF& point, const QPointF& a, const QPointF& b);

void simplifyPolyline(const std::vector<QPointF>& input,
                      std::size_t first, std::size_t last,
                      double tolerance,
                      std::vector<char>& keep);

std::vector<QPointF> simplifyClosedLoop(const std::vector<QPointF>& input, double tolerance);

/// A traced pixel boundary loop in pixel corner coordinates.
struct BoundaryLoop
{
	std::vector<QPointF> points;
	double area = 0.0;
};

std::vector<BoundaryLoop> traceBoundaryLoops(const std::vector<uchar>& mask,
                                             int width, int height,
                                             double min_area,
                                             const FractionCallback& progress = {});

#endif

}  // namespace RasterAnalysis
}  // namespace OpenOrienteering

#endif  // OPENORIENTEERING_RASTER_ANALYSIS_H
