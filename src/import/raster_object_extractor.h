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

#ifndef OPENORIENTEERING_RASTER_OBJECT_EXTRACTOR_H
#define OPENORIENTEERING_RASTER_OBJECT_EXTRACTOR_H

#include <vector>

#include <QImage>
#include <QPointF>
#include <QRgb>
#include <QString>

namespace OpenOrienteering {

class Map;
class Symbol;


/**
 * Extracts a single pixel region or stroke of a raster map image for the
 * interactive import of map objects.
 *
 * The color of the clicked image pixel is the reference of the region: the
 * region consists of the connected pixels whose color is within a tolerance
 * from the clicked color, which keeps adjacent areas of similar colors of the
 * symbol set (e.g. light and heavy traffic pavement) apart, even if the raster
 * uses a different color profile than the symbol set. The distance from the
 * clicked color to the nearest color of the symbol set is used to identify the
 * palette color of the region and to choose the tolerance.
 *
 * In Area mode the region is traced along its pixel boundaries, including its
 * holes. In Line mode the clicked region is thinned to its skeleton and the
 * skeleton is traced into one or more polylines (parts), which may be joined
 * across the gaps of a dashed line.
 *
 * Magnetic north lines and north arrow markers of the image are removed from
 * a private copy of the image, so that areas crossed by the lines are extracted
 * as a whole; the given image is not changed.
 */
class RasterObjectExtractor
{
public:
	enum class Mode
	{
		/// Trace solid filled regions.
		Area,
		/// Trace the skeleton of a stroke.
		Line
	};
	
	enum class Status
	{
		Ok,
		/// The image is empty or the symbol set has no usable colors.
		NotAvailable,
		/// The position is outside the image.
		OutsideImage,
		/// The connected region is smaller than the minimum area.
		TooSmall,
		/// The connected region covers more than the allowed fraction of the image.
		TooLarge,
		/// The clicked pixels are too wide to be a stroke.
		TooWide,
		/// The connected stroke network is larger than the allowed pixel count.
		TooLong,
		/// The clicked stroke is shorter than the minimum line length.
		TooShort
	};
	
	struct Options
	{
		/// Minimum number of pixels of an extracted region.
		int min_area_pixels = 16;
		/**
		 * Maximum area of an extracted region as a fraction of the image area.
		 *
		 * Regions larger than this are rejected as an accidental click on the
		 * background of the image (e.g. the white area around the map).
		 */
		double max_area_fraction = 0.5;
		Mode mode = Mode::Area;
		/**
		 * Maximum color difference (Lab distance) from the clicked color for
		 * the pixels of the region; 0 or less chooses the tolerance from the
		 * distances between the colors of the symbol set.
		 */
		double color_tolerance = 0.0;
		/// Line mode: maximum number of matching pixels of a stroke network.
		int max_line_pixels = 250000;
		/// Line mode: minimum length of an extracted line part.
		double min_line_length = 8.0;
		/// Line mode: maximum width of the clicked stroke (0 disables the check).
		double max_stroke_width = 12.0;
		/**
		 * Line mode: maximum gap between the strokes of a dashed line which are
		 * joined into one line (0 disables joining).
		 */
		double max_stroke_gap = 0.0;
		/**
		 * Line mode: maximum length of a stroke which may be joined to the
		 * clicked stroke across a gap (e.g. the dash length of a dashed line);
		 * 0 means no limit.
		 */
		double max_joined_stroke_length = 0.0;
		/**
		 * Line mode: branches from junctions to free ends shorter than this
		 * are removed from the skeleton as thinning artifacts or symbol
		 * decorations (e.g. the ticks of a fence symbol); 0 uses min_line_length.
		 */
		double max_spur_length = 0.0;
	};
	
	/// A closed boundary loop in image coordinates (pixel corners).
	struct Loop
	{
		std::vector<QPointF> points;
	};
	
	/// An extracted region: an outer boundary loop and its holes.
	struct Region
	{
		Loop outer;
		std::vector<Loop> holes;
	};
	
	/// An extracted line part in image coordinates (pixel corners).
	struct LinePath
	{
		std::vector<QPointF> points;
		/// True if the first and the last point of the part are connected.
		bool closed = false;
	};
	
	struct Result
	{
		Status status = Status::NotAvailable;
		/// The palette color nearest to the clicked color.
		QRgb color = 0;
		QString color_name;
		/// The color tolerance (Lab distance) which was used for the region.
		double color_tolerance = 0.0;
		/// Number of pixels of the region.
		int pixel_count = 0;
		/// The regions of the extracted object; empty unless status is Ok.
		std::vector<Region> regions;
		/// The line parts of the extracted object; empty unless status is Ok.
		std::vector<LinePath> paths;
	};
	
	/**
	 * Creates an extractor for the image and the symbol set of the map.
	 *
	 * The image is copied/converted once to the opaque RGB format used by the
	 * analysis and freed of magnetic north lines; the colors of the symbol set
	 * are sampled once. The given image is not modified.
	 */
	RasterObjectExtractor(const QImage& image, const Map& map);
	~RasterObjectExtractor();
	
	RasterObjectExtractor(const RasterObjectExtractor&) = delete;
	RasterObjectExtractor& operator=(const RasterObjectExtractor&) = delete;
	
	/// Returns the prepared image used by the analysis.
	const QImage& image() const;
	
	/**
	 * Extracts the connected region of the pixel at the given image position.
	 *
	 * Coordinates are image coordinates in pixels: (0, 0) is the top-left
	 * corner of the image and (width, height) is the bottom-right corner, i.e.
	 * the pixel (x, y) covers the square from (x, y) to (x + 1, y + 1).
	 * The returned loop and line points are in the same coordinate system.
	 *
	 * The region consists of the connected pixels whose color is within the
	 * tolerance from the color under the cursor. In Area mode, regions of any
	 * size can be extracted; only regions covering more than
	 * Options::max_area_fraction of the image are rejected. In Line mode the
	 * connected stroke network (including the strokes of a dashed line when
	 * Options::max_stroke_gap is positive) is limited to
	 * Options::max_line_pixels.
	 */
	Result extract(const QPointF& image_pos) const;
	Result extract(const QPointF& image_pos, const Options& options) const;
	
	/**
	 * Returns the line-mode options derived from the given line symbol.
	 *
	 * The stroke width, the dash pattern and the periodic decorations of the
	 * symbol (e.g. fence ticks) define the limits for the extraction of lines
	 * in an image with the given pixel size. If the pixel size is unknown, the
	 * fallback defaults are returned.
	 */
	static Options lineOptionsForSymbol(const Symbol* symbol, double pixel_mm);
	
	/// Returns a short human-readable description of a status code.
	static QString statusMessage(Status status);
	
private:
	class Private;
	Private* const d;
};


}  // namespace OpenOrienteering

#endif  // OPENORIENTEERING_RASTER_OBJECT_EXTRACTOR_H
