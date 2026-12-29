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

#ifndef OPENORIENTEERING_RASTER_MAP_IMPORTER_H
#define OPENORIENTEERING_RASTER_MAP_IMPORTER_H

#include <functional>

#include <QHash>
#include <QImage>
#include <QList>
#include <QPair>
#include <QRgb>
#include <QString>

namespace OpenOrienteering {

class Map;
class Symbol;
class Template;


/**
 * Converts a rendered raster map image into vector objects of a map.
 *
 * Colors of the image are matched against the colors of the map's symbol set
 * and quantized. The regions of each color are classified by their geometry
 * and by the symbols the palette provides for the color: areas are created
 * first and own their pixels; lines are traced from the remaining pixels by
 * thinning the stroke mask and tracing the resulting skeletons, and regular
 * parallel strokes (hatched areas) are merged back into area objects using a
 * pattern-fill symbol. The line fragments are grouped into clusters by their
 * stroke width, dash pattern and decorations, and each cluster is matched
 * against the line symbols of its color.
 */
class RasterMapImporter
{
public:
	/**
	 * Callback for progress feedback during analysis and object creation.
	 *
	 * @param percent Overall progress in the range [0, 100], non-decreasing.
	 * @param message Human-readable description of the current step.
	 */
	using ProgressCallback = std::function<void(int percent, const QString& message)>;
	
	struct ColorInfo
	{
		QRgb rgb = 0;
		QString color_name;
		int pixel_count = 0;
		/// True if the color contains thin strokes which are not part of a hatch pattern.
		bool line_like = false;
		/// True if the color contains solid filled regions.
		bool area_like = false;
		/// True if the color contains regularly spaced parallel strokes (hatch).
		bool hatch_like = false;
		/// Area symbols of this color, best match first.
		QList<const Symbol*> area_symbols;
		/// Pattern-fill area symbols of this color, best match first.
		QList<const Symbol*> pattern_symbols;
		/// Line symbols of this color, best match first.
		QList<const Symbol*> line_symbols;
		/// Suggested symbol for solid areas; null if the color has no solid regions.
		const Symbol* default_area_symbol = nullptr;
		/// Suggested pattern symbol for hatched regions; null if no hatch was detected.
		const Symbol* default_hatch_symbol = nullptr;
		/// Suggested symbol for lines; null if the color has no line strokes.
		const Symbol* default_line_symbol = nullptr;
		/// Measured width of the line strokes in paper millimeters (0 if unknown or no lines).
		double line_width_mm = 0.0;
		/**
		 * Typical width of the elongated line strokes in paper millimeters
		 * (0 if unknown or no lines). Unlike line_width_mm, small components
		 * (dots, short ticks, noise) do not affect this value.
		 */
		double line_stroke_width_mm = 0.0;
		/// Measured length of the dashes (short strokes) in paper millimeters; 0 if none.
		double line_dash_length_mm = 0.0;
		/// Share of the line stroke length which belongs to long (solid) strokes.
		double line_solid_share = 1.0;
		/// Measured spacing of the hatch pattern in paper millimeters (0 if unknown or no hatch).
		double hatch_spacing_mm = 0.0;
	};
	
	struct ColorMapping
	{
		QRgb color = 0;
		const Symbol* area_symbol = nullptr;
		const Symbol* line_symbol = nullptr;
		const Symbol* hatch_symbol = nullptr;
	};
	
	struct NorthLineRemoval
	{
		int lines = 0;
		int arrows = 0;
	};
	
	/// A color sampled in the raster image which represents a color of the symbol set.
	struct ColorReference
	{
		QRgb sample = 0;
		QRgb palette_color = 0;
	};
	
	/// A color of the symbol set palette which can be assigned to imported regions.
	struct PaletteColor
	{
		QRgb rgb = 0;
		QString name;
		/// Number of a representative symbol using this color, e.g. "301.1"; may be empty.
		QString symbol_code;
		/// Number and plain name of the representative symbol, e.g. "301.1 Water body".
		QString symbol_name;
		/**
		 * Screen color of the official IOF colour definitions (sRGB), or 0xFFFFFFFF
		 * if unknown.
		 *
		 * The IOF defines the map colors as printing colors (CMYK); their official
		 * screen colors are the sRGB values of the specification PDF. Symbol sets
		 * may store the official colors or the colors which Mapper derives from the
		 * CMYK values; the wizard matches the image colors against whichever of
		 * the two tables the image was rendered with.
		 */
		QRgb official_rgb = 0xFFFFFFFFu;
		/// Screen color derived from the CMYK values of the symbol set, or 0xFFFFFFFF if unknown.
		QRgb legacy_rgb = 0xFFFFFFFFu;
	};
	
	/// Returns the assignable colors of the symbol set palette.
	static QList<PaletteColor> paletteColors(const Map& map);
	
	/**
	 * Returns the colors offered in the reference colors dialog, in display order.
	 *
	 * For symbol sets with a curated color profile (ISSprOM 2019) this is the
	 * profile's list of map colors labeled with the numbers of the symbols
	 * which represent them; for other sets all palette colors are returned.
	 */
	static QList<PaletteColor> referencePalette(const Map& map);
	
	/// Flattens the image to an opaque RGB image, as used by the analysis.
	static QImage prepareImage(const QImage& image);
	
	/**
	 * Suggests reference colors for the image.
	 *
	 * Classifies the image against the palette and returns the dominant image
	 * colors representing each palette color, so that the comparison can use
	 * the colors actually rendered in the image instead of the palette values.
	 */
	static QList<ColorReference> suggestReferences(const QImage& image, const Map& map,
	                                               bool remove_north_lines = false,
	                                               const ProgressCallback& progress = {});
	
	/**
	 * Counts the image pixels matched to the palette colors by the given references.
	 *
	 * @param color_counts Histogram of the exact image colors.
	 * @param palette      Palette colors; the returned counts are indexed like this list.
	 * @param references   Reference colors to match against.
	 * @param unmatched    If not null, receives the image colors which are far from
	 *                     all references (excluding blends of reference colors),
	 *                     together with their pixel counts, ordered by count.
	 */
	static QList<int> referenceMatchCounts(const QHash<QRgb, int>& color_counts,
	                                       const QList<PaletteColor>& palette,
	                                       const QList<ColorReference>& references,
	                                       QList<QPair<QRgb, int>>* unmatched = nullptr);
	
	/**
	 * Removes magnetic north lines and north arrow markers from a map image.
	 *
	 * Detects thin, straight, vertical lines (blue or dark) which span most
	 * of the image and are evenly spaced, replaces their pixels with the
	 * neighboring map colors, and removes isolated blue triangular north
	 * arrow markers which lie on uniform background. Returns the numbers of
	 * removed lines and arrows.
	 */
	static NorthLineRemoval removeNorthLines(QImage& image);
	
	/**
	 * Analyzes the colors of the image.
	 *
	 * The image colors are matched against the reference colors of the map's
	 * symbol set. For symbol sets with a curated color profile, the two screen
	 * color tables of the symbol set (the official IOF screen colors and the
	 * colors derived from the CMYK values) are recognized automatically.
	 *
	 * @param dpi Resolution of the image on the map paper, used to compare
	 *            measured stroke widths and pattern spacings with the symbol
	 *            definitions. Pass 0 if unknown; relative heuristics are used then.
	 * @param progress Optional progress callback.
	 * @param remove_north_lines If true, magnetic north lines and arrows are
	 *            removed from the image before the color analysis.
	 * @param references Optional reference colors sampled in the image. Each
	 *            sample is treated as a representation of the given palette color.
	 *            If empty, the palette colors themselves are used as references.
	 */
	RasterMapImporter(const QImage& image, const Map& map, double dpi = 0.0,
	                  const ProgressCallback& progress = {}, bool remove_north_lines = true,
	                  const QList<ColorReference>& references = {});
	~RasterMapImporter();
	
	RasterMapImporter(const RasterMapImporter&) = delete;
	RasterMapImporter& operator=(const RasterMapImporter&) = delete;
	
	/** Returns the colors found in the image, ordered by pixel count. */
	const QList<ColorInfo>& colors() const;
	
	/**
	 * Creates map objects for the given color-to-symbol assignments.
	 *
	 * The template must belong to the map and be loaded, since it defines the
	 * transformation from image pixels to map coordinates. The map must be the
	 * one used for the color analysis (the symbol set defines the color palette).
	 *
	 * Returns the number of created objects.
	 */
	int createObjects(Map& map, const Template& templ, const QList<ColorMapping>& mappings,
	                  const ProgressCallback& progress = {}) const;
	
private:
	class Private;
	Private* const d;
};


}  // namespace OpenOrienteering

#endif  // OPENORIENTEERING_RASTER_MAP_IMPORTER_H
