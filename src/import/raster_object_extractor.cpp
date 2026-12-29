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

#include "import/raster_object_extractor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

#include <QCoreApplication>
#include <QPointF>

#include "core/map.h"
#include "import/raster_analysis.h"
#include "import/raster_map_importer.h"

namespace OpenOrienteering {

using namespace RasterAnalysis;

namespace {

/// Loops smaller than this area (in pixels) are dropped.
constexpr double min_loop_area = 1.0;
/// Minimum line length and maximum stroke width used when the pixel size is unknown.
constexpr double fallback_min_line_length = 8.0;
constexpr double fallback_max_stroke_width = 12.0;
/// Margin of the allowed stroke width relative to the line symbol width.
constexpr double max_stroke_width_factor = 1.6;
/// Margin added to the break length of a dashed line when joining the strokes.
constexpr double max_stroke_gap_factor = 1.25;
/// Margin of the dash length when joining the strokes of a dashed line.
constexpr double max_dash_length_factor = 1.5;
/// Share of the period of periodic line decorations (e.g. fence ticks) which
/// is treated as a decoration and removed from the skeleton.
constexpr double decoration_spur_factor = 0.35;

QString message(const char* text)
{
	return QCoreApplication::translate("OpenOrienteering::RasterObjectExtractor", text);
}

#ifdef WITH_COVE

struct LineExtractionResult
{
	RasterObjectExtractor::Status status = RasterObjectExtractor::Status::NotAvailable;
	int pixel_count = 0;
	std::vector<RasterObjectExtractor::LinePath> paths;
};

struct ComponentBox
{
	int min_x = 0;
	int max_x = 0;
	int min_y = 0;
	int max_y = 0;
};

LineExtractionResult extractLineMode(const QImage& image, int px, int py,
                                     const RasterObjectExtractor::Options& options,
                                     const LabColor& clicked_lab, double tolerance)
{
	LineExtractionResult out;
	auto const width = image.width();
	auto const height = image.height();
	auto const tolerance_squared = tolerance * tolerance;
	auto const pixelAt = [&image](int x, int y) -> QRgb {
		return reinterpret_cast<const QRgb*>(image.constScanLine(y))[x] & 0xFFFFFFu;
	};
	auto const matches = [&pixelAt, &clicked_lab, tolerance_squared](int x, int y) {
		return labDistanceSquared(rgbToLab(pixelAt(x, y)), clicked_lab) <= tolerance_squared;
	};
	
	// 0 = not visited, 1 = selected, 2 = not matching or rejected, 3 = being traced.
	auto const max_pixels = std::max(1, options.max_line_pixels);
	std::vector<uchar> mask(std::size_t(width) * std::size_t(height), 0);
	int64_t total_pixels = 0;
	int64_t accepted_pixels = 0;
	bool too_long = false;
	
	struct FloodResult
	{
		ComponentBox box;
		int count = 0;
		/// True if the component exceeds the per-component pixel limit.
		bool exceeded = false;
	};
	
	// Adds the 4-connected matching component of the pixel to the mask with
	// the given value. A positive component_limit rejects components which
	// grow beyond it without visiting the rest of them.
	auto const flood = [&](int sx, int sy, uchar value, int64_t component_limit) {
		FloodResult result;
		result.box = ComponentBox{ sx, sx, sy, sy };
		std::vector<int> stack;
		stack.reserve(4096);
		auto const start = std::size_t(sy) * std::size_t(width) + std::size_t(sx);
		mask[start] = value;
		stack.push_back(int(start));
		while (!stack.empty())
		{
			auto const index = stack.back();
			stack.pop_back();
			++total_pixels;
			++result.count;
			if (total_pixels > max_pixels)
			{
				too_long = true;
				break;
			}
			if (component_limit > 0 && result.count > component_limit)
			{
				result.exceeded = true;
				break;
			}
			auto const cx = index % width;
			auto const cy = index / width;
			result.box.min_x = std::min(result.box.min_x, cx);
			result.box.max_x = std::max(result.box.max_x, cx);
			result.box.min_y = std::min(result.box.min_y, cy);
			result.box.max_y = std::max(result.box.max_y, cy);
			const int nx[4] = { cx - 1, cx + 1, cx, cx };
			const int ny[4] = { cy, cy, cy - 1, cy + 1 };
			for (int k = 0; k < 4; ++k)
			{
				if (nx[k] < 0 || nx[k] >= width || ny[k] < 0 || ny[k] >= height)
					continue;
				auto const neighbor = std::size_t(ny[k]) * std::size_t(width) + std::size_t(nx[k]);
				if (mask[neighbor])
					continue;
				if (!matches(nx[k], ny[k]))
				{
					mask[neighbor] = 2;
					continue;
				}
				mask[neighbor] = value;
				stack.push_back(int(neighbor));
			}
		}
		return result;
	};
	auto const convertComponent = [&](const ComponentBox& box, uchar from, uchar to) {
		int count = 0;
		for (int y = box.min_y; y <= box.max_y; ++y)
		{
			auto const row = std::size_t(y) * std::size_t(width);
			for (int x = box.min_x; x <= box.max_x; ++x)
			{
				if (mask[row + std::size_t(x)] == from)
				{
					mask[row + std::size_t(x)] = to;
					++count;
				}
			}
		}
		return count;
	};
	auto const traceComponent = [&](const ComponentBox& box, uchar value) {
		auto const box_w = box.max_x - box.min_x + 1;
		auto const box_h = box.max_y - box.min_y + 1;
		std::vector<uchar> region(std::size_t(box_w) * std::size_t(box_h), 0);
		for (int y = box.min_y; y <= box.max_y; ++y)
		{
			auto const row = std::size_t(y) * std::size_t(width);
			auto const region_row = std::size_t(y - box.min_y) * std::size_t(box_w);
			for (int x = box.min_x; x <= box.max_x; ++x)
			{
				if (mask[row + std::size_t(x)] == value)
					region[region_row + std::size_t(x - box.min_x)] = 1;
			}
		}
		std::vector<uchar> skeleton;
		if (!skeletonize(region, box_w, box_h, skeleton))
			return std::vector<SkeletonFragment>{};
		auto const spur_length = options.max_spur_length > 0.0
			? options.max_spur_length
			: options.min_line_length;
		pruneSkeletonSpurs(skeleton, box_w, box_h, spur_length);
		return traceSkeleton(skeleton, box_w, box_h, double(box.min_x), double(box.min_y));
	};
	
	// The clicked stroke.
	auto const clicked_flood = flood(px, py, 3, 0);
	auto const clicked_box = clicked_flood.box;
	if (too_long)
	{
		out.status = RasterObjectExtractor::Status::TooLong;
		return out;
	}
	
	// The width of the stroke is its maximum thickness from the distance transform.
	double stroke_width = 1.0;
	{
		auto const box_w = clicked_box.max_x - clicked_box.min_x + 1;
		auto const box_h = clicked_box.max_y - clicked_box.min_y + 1;
		std::vector<uchar> region(std::size_t(box_w) * std::size_t(box_h), 0);
		for (int y = clicked_box.min_y; y <= clicked_box.max_y; ++y)
		{
			auto const row = std::size_t(y) * std::size_t(width);
			auto const region_row = std::size_t(y - clicked_box.min_y) * std::size_t(box_w);
			for (int x = clicked_box.min_x; x <= clicked_box.max_x; ++x)
			{
				if (mask[row + std::size_t(x)] == 3)
					region[region_row + std::size_t(x - clicked_box.min_x)] = 1;
			}
		}
		std::vector<float> dt;
		computeDistanceTransform(region, box_w, box_h, dt);
		float max_dt = 0.0f;
		for (auto const value : dt)
			max_dt = std::max(max_dt, value);
		double const thickness = std::max(1.0, 2.0 * double(max_dt) - 1.0);
		stroke_width = thickness;
		if (options.max_stroke_width > 0.0 && thickness > options.max_stroke_width)
		{
			out.status = RasterObjectExtractor::Status::TooWide;
			return out;
		}
	}
	
	std::vector<SkeletonFragment> fragments = traceComponent(clicked_box, 3);
	if (fragments.size() > 1)
	{
		// Only the stroke under the cursor is imported. The other branches of a
		// junction belong to other objects (for example the boundary which the
		// path joins), and the user can join the lines afterwards if wanted.
		QPointF const click_point(px + 0.5, py + 0.5);
		std::size_t nearest = 0;
		double nearest_distance = std::numeric_limits<double>::max();
		for (std::size_t i = 0; i < fragments.size(); ++i)
		{
			auto const distance = distanceToFragment(fragments[i], click_point);
			if (distance < nearest_distance)
			{
				nearest_distance = distance;
				nearest = i;
			}
		}
		SkeletonFragment selected = std::move(fragments[nearest]);
		fragments.clear();
		fragments.push_back(std::move(selected));
	}
	accepted_pixels += convertComponent(clicked_box, 3, 1);
	std::vector<std::array<int, 2>> links(fragments.size(), { -1, -1 });
	std::vector<std::array<uchar, 2>> done(fragments.size(), { 0, 0 });
	std::vector<std::pair<int, int>> queue;
	for (int fi = 0; fi < int(fragments.size()); ++fi)
	{
		if (fragments[std::size_t(fi)].closed || fragments[std::size_t(fi)].points.size() < 2)
			continue;
		if (fragments[std::size_t(fi)].start_free)
			queue.emplace_back(fi, 0);
		if (fragments[std::size_t(fi)].end_free)
			queue.emplace_back(fi, 1);
	}
	
	// Join the free ends to the strokes of the same color across the gaps of a
	// dashed line.
	double const gap = options.max_stroke_gap;
	while (!queue.empty() && gap > 0.0 && !too_long)
	{
		auto const item = queue.back();
		queue.pop_back();
		auto const fi = item.first;
		auto const end = item.second;
		if (links[std::size_t(fi)][std::size_t(end)] >= 0 || done[std::size_t(fi)][std::size_t(end)])
			continue;
		done[std::size_t(fi)][std::size_t(end)] = 1;
		auto const& fragment = fragments[std::size_t(fi)];
		auto const size = fragment.points.size();
		if (size < 2)
			continue;
		auto const end_point = end == 0 ? fragment.points.front() : fragment.points.back();
		auto const span = std::min<std::size_t>(size - 1, 5);
		auto const inner_point = end == 0 ? fragment.points[span] : fragment.points[size - 1 - span];
		auto const direction = end_point - inner_point;
		auto const direction_length = std::hypot(direction.x(), direction.y());
		if (direction_length <= 0.0)
			continue;
		
		double const radius = std::ceil(gap + stroke_width + 1.0);
		// A joined stroke is expected to be a dash, not an area or a network.
		int64_t const candidate_limit = options.max_joined_stroke_length > 0.0
			? int64_t(std::ceil(options.max_joined_stroke_length * std::max(2.0, 2.0 * stroke_width)))
			: 0;
		int const x0 = std::max(0, int(std::floor(end_point.x() - radius)));
		int const x1 = std::min(width - 1, int(std::ceil(end_point.x() + radius)));
		int const y0 = std::max(0, int(std::floor(end_point.y() - radius)));
		int const y1 = std::min(height - 1, int(std::ceil(end_point.y() + radius)));
		struct Candidate
		{
			double score;
			int x;
			int y;
		};
		std::vector<Candidate> candidates;
		for (int y = y0; y <= y1; ++y)
		{
			for (int x = x0; x <= x1; ++x)
			{
				auto const index = std::size_t(y) * std::size_t(width) + std::size_t(x);
				if (mask[index] != 0)
					continue;
				QPointF const offset(x + 0.5 - end_point.x(), y + 0.5 - end_point.y());
				auto const distance = std::hypot(offset.x(), offset.y());
				if (distance < 1.0 || distance > radius)
					continue;
				auto const alignment = (offset.x() * direction.x() + offset.y() * direction.y())
				                       / (distance * direction_length);
				if (alignment < 0.7)
					continue;
				if (!matches(x, y))
				{
					mask[index] = 2;
					continue;
				}
				candidates.push_back({ distance - 0.5 * alignment, x, y });
			}
		}
		std::sort(candidates.begin(), candidates.end(), [](const Candidate& lhs, const Candidate& rhs) {
			return lhs.score < rhs.score;
		});
		auto const attempts = std::min<std::size_t>(candidates.size(), 16);
		for (std::size_t attempt = 0; attempt < attempts && !too_long; ++attempt)
		{
			auto const cx = candidates[attempt].x;
			auto const cy = candidates[attempt].y;
			auto const candidate_index = std::size_t(cy) * std::size_t(width) + std::size_t(cx);
			if (mask[candidate_index] != 0)
				continue;
			auto const candidate_flood = flood(cx, cy, 3, candidate_limit);
			if (too_long)
				break;
			auto const box = candidate_flood.box;
			if (candidate_flood.exceeded)
			{
				convertComponent(box, 3, 2);
				continue;
			}
			auto new_fragments = traceComponent(box, 3);
			int best_fragment = -1;
			int best_end = -1;
			double best_distance = std::numeric_limits<double>::max();
			for (std::size_t k = 0; k < new_fragments.size(); ++k)
			{
				auto const& candidate_fragment = new_fragments[k];
				if (candidate_fragment.closed || candidate_fragment.points.size() < 2)
					continue;
				// Only a stroke which looks like a dash can continue the clicked
				// line; longer branches of the component are other objects.
				if (options.max_joined_stroke_length > 0.0
				    && polylineLength(candidate_fragment.points, candidate_fragment.closed)
				       > options.max_joined_stroke_length)
					continue;
				for (int e = 0; e < 2; ++e)
				{
					bool const free = e == 0 ? candidate_fragment.start_free : candidate_fragment.end_free;
					if (!free)
						continue;
					auto const& end_of_candidate = e == 0
						? candidate_fragment.points.front()
						: candidate_fragment.points.back();
					auto const distance = std::hypot(end_of_candidate.x() - end_point.x(),
					                                 end_of_candidate.y() - end_point.y());
					if (distance > radius + stroke_width || distance >= best_distance)
						continue;
					auto const candidate_size = candidate_fragment.points.size();
					auto const candidate_span = std::min<std::size_t>(candidate_size - 1, 5);
					auto const candidate_inner = e == 0
						? candidate_fragment.points[candidate_span]
						: candidate_fragment.points[candidate_size - 1 - candidate_span];
					auto const candidate_direction = end_of_candidate - candidate_inner;
					auto const candidate_direction_length = std::hypot(candidate_direction.x(),
					                                                   candidate_direction.y());
					auto const to_endpoint = end_point - end_of_candidate;
					auto const to_endpoint_length = std::hypot(to_endpoint.x(), to_endpoint.y());
					if (candidate_direction_length <= 0.0 || to_endpoint_length <= 0.0)
						continue;
					auto const alignment = (candidate_direction.x() * to_endpoint.x()
					                        + candidate_direction.y() * to_endpoint.y())
					                       / (candidate_direction_length * to_endpoint_length);
					if (alignment < 0.6)
						continue;
					// The stroke must continue in the same direction, not turn back.
					auto const continuation = (candidate_direction.x() * direction.x()
					                           + candidate_direction.y() * direction.y())
					                          / (candidate_direction_length * direction_length);
					if (continuation > -0.6)
						continue;
					best_fragment = int(k);
					best_end = e;
					best_distance = distance;
				}
			}
			if (best_fragment < 0)
			{
				convertComponent(box, 3, 2);
				continue;
			}
			accepted_pixels += convertComponent(box, 3, 1);
			// Only the dash fragment is added; its other branches belong to
			// other objects and are not part of the imported line.
			auto const linked_fragment = int(fragments.size());
			fragments.push_back(std::move(new_fragments[std::size_t(best_fragment)]));
			links.push_back({ -1, -1 });
			done.push_back({ 0, 0 });
			links[std::size_t(fi)][std::size_t(end)] = linked_fragment * 2 + best_end;
			links[std::size_t(linked_fragment)][std::size_t(best_end)] = fi * 2 + end;
			auto const& added = fragments[std::size_t(linked_fragment)];
			for (int e = 0; e < 2; ++e)
			{
				if (e == best_end)
					continue;
				bool const free = e == 0 ? added.start_free : added.end_free;
				if (free)
					queue.emplace_back(linked_fragment, e);
			}
			break;
		}
	}
	if (too_long)
	{
		out.status = RasterObjectExtractor::Status::TooLong;
		out.pixel_count = int(accepted_pixels);
		return out;
	}
	
	// Assemble the fragments into chains and simplify them.
	double const min_length = std::max(0.0, options.min_line_length);
	std::vector<RasterObjectExtractor::LinePath> paths;
	auto const addPath = [&paths, min_length](std::vector<QPointF>&& raw_points, bool closed) {
		if (polylineLength(raw_points, closed) < min_length)
			return;
		RasterObjectExtractor::LinePath path;
		path.closed = closed;
		if (closed)
		{
			path.points = regularizeClosedPolyline(raw_points);
			if (path.points.size() < 3)
				return;
		}
		else
		{
			path.points = regularizeOpenPolyline(raw_points);
			if (path.points.size() < 2)
				return;
		}
		paths.push_back(std::move(path));
	};
	std::vector<uchar> visited(fragments.size(), 0);
	auto const appendFragment = [&fragments](std::vector<QPointF>& points, int fi, int enter) {
		auto const& raw = fragments[std::size_t(fi)].points;
		if (enter == 0)
			points.insert(points.end(), raw.begin(), raw.end());
		else
			points.insert(points.end(), raw.rbegin(), raw.rend());
	};
	// Chains starting at an unlinked end.
	for (int fi = 0; fi < int(fragments.size()); ++fi)
	{
		if (visited[std::size_t(fi)] || fragments[std::size_t(fi)].closed)
			continue;
		for (int end = 0; end < 2; ++end)
		{
			if (visited[std::size_t(fi)])
				break;
			if (links[std::size_t(fi)][std::size_t(end)] >= 0)
				continue;
			std::vector<QPointF> points;
			int current = fi;
			int enter = end;
			while (true)
			{
				visited[std::size_t(current)] = 1;
				appendFragment(points, current, enter);
				auto const next = links[std::size_t(current)][std::size_t(1 - enter)];
				if (next < 0)
					break;
				auto const next_fragment = next / 2;
				auto const next_end = next % 2;
				if (visited[std::size_t(next_fragment)])
					break;
				current = next_fragment;
				enter = next_end;
			}
			addPath(std::move(points), false);
		}
	}
	// Closed loops and cycles of linked fragments.
	for (int fi = 0; fi < int(fragments.size()); ++fi)
	{
		if (visited[std::size_t(fi)])
			continue;
		if (fragments[std::size_t(fi)].closed)
		{
			visited[std::size_t(fi)] = 1;
			addPath(std::vector<QPointF>(fragments[std::size_t(fi)].points), true);
			continue;
		}
		std::vector<QPointF> points;
		int current = fi;
		int enter = 0;
		while (!visited[std::size_t(current)])
		{
			visited[std::size_t(current)] = 1;
			appendFragment(points, current, enter);
			auto const next = links[std::size_t(current)][std::size_t(1 - enter)];
			if (next < 0)
				break;
			current = next / 2;
			enter = next % 2;
		}
		addPath(std::move(points), true);
	}
	
	out.pixel_count = int(accepted_pixels);
	if (paths.empty())
	{
		out.status = RasterObjectExtractor::Status::TooShort;
		return out;
	}
	out.status = RasterObjectExtractor::Status::Ok;
	out.paths = std::move(paths);
	return out;
}

#endif  // WITH_COVE

}  // namespace


class RasterObjectExtractor::Private
{
public:
	QImage image;
	std::vector<PaletteEntry> palette;
	std::vector<LabColor> reference_lab;
	std::vector<qint16> reference_class;
	bool ready = false;
};


RasterObjectExtractor::RasterObjectExtractor(const QImage& image, const Map& map)
: d(new Private)
{
	d->image = RasterMapImporter::prepareImage(image);
	if (d->image.isNull())
		return;
	// Magnetic north lines split the areas of the raster. They are removed from
	// the private analysis copy only: the underlay image is not changed, and the
	// line pixels take the colors of the neighboring areas.
	RasterMapImporter::removeNorthLines(d->image);
	buildPalette(map, d->palette);
	if (d->palette.empty())
		return;
	std::vector<ReferenceEntry> references;
	buildReferences(d->palette, alternativePaletteColors(map), {}, references);
	d->reference_lab.reserve(references.size());
	d->reference_class.reserve(references.size());
	for (auto const& entry : references)
	{
		d->reference_lab.push_back(rgbToLab(entry.rgb));
		d->reference_class.push_back(qint16(entry.palette_index));
	}
	d->ready = !d->reference_lab.empty();
}

RasterObjectExtractor::~RasterObjectExtractor()
{
	delete d;
}

const QImage& RasterObjectExtractor::image() const
{
	return d->image;
}

RasterObjectExtractor::Result RasterObjectExtractor::extract(const QPointF& image_pos) const
{
	return extract(image_pos, Options{});
}

RasterObjectExtractor::Result RasterObjectExtractor::extract(const QPointF& image_pos, const Options& options) const
{
	Result result;
	if (!d->ready)
	{
		result.status = Status::NotAvailable;
		return result;
	}
	
	auto const width = d->image.width();
	auto const height = d->image.height();
	auto const px = int(std::floor(image_pos.x()));
	auto const py = int(std::floor(image_pos.y()));
	if (px < 0 || py < 0 || px >= width || py >= height)
	{
		result.status = Status::OutsideImage;
		return result;
	}
	
	// The color under the cursor is the reference of the region. Rasters may be
	// rendered with another color profile than the symbol set, and neighboring
	// areas of the symbol set may be close to each other (e.g. light and heavy
	// traffic pavement), so the palette color of the click is not precise
	// enough as a reference.
	auto const clicked_rgb = reinterpret_cast<const QRgb*>(d->image.constScanLine(py))[px] & 0xFFFFFFu;
	auto const clicked_lab = rgbToLab(clicked_rgb);
	int nearest_index = -1;
	auto const auto_tolerance = automaticColorTolerance(d->reference_lab, clicked_lab, nearest_index);
	auto const tolerance = options.color_tolerance > 0.0
		? std::clamp(options.color_tolerance, 0.1, max_color_tolerance)
		: auto_tolerance;
	auto const palette_index = d->reference_class[std::size_t(nearest_index)];
	result.color = d->palette[std::size_t(palette_index)].rgb;
	result.color_name = d->palette[std::size_t(palette_index)].name;
	result.color_tolerance = tolerance;
	
#ifdef WITH_COVE
	if (options.mode == Mode::Line)
	{
		auto line_result = extractLineMode(d->image, px, py, options, clicked_lab, tolerance);
		result.status = line_result.status;
		result.pixel_count = line_result.pixel_count;
		result.paths = std::move(line_result.paths);
		return result;
	}
	
	// Flood fill the connected region of the clicked color in the whole image.
	// The fill aborts early once the region exceeds the allowed area, which
	// keeps an accidental click on the image background fast.
	auto const pixel_count = std::size_t(width) * std::size_t(height);
	auto const max_area = int64_t(double(pixel_count) * std::clamp(options.max_area_fraction, 0.0, 1.0));
	auto const tolerance_squared = tolerance * tolerance;
	auto const matches = [&clicked_lab, tolerance_squared](QRgb rgb) {
		return labDistanceSquared(rgbToLab(rgb), clicked_lab) <= tolerance_squared;
	};
	// 0 = not visited, 1 = in the region, 2 = rejected
	std::vector<uchar> mask(pixel_count, 0);
	std::vector<int> stack;
	stack.reserve(4096);
	auto const start_index = py * width + px;
	mask[std::size_t(start_index)] = 1;
	stack.push_back(start_index);
	int64_t count = 0;
	int min_x = px;
	int max_x = px;
	int min_y = py;
	int max_y = py;
	bool too_large = false;
	while (!stack.empty())
	{
		auto const index = stack.back();
		stack.pop_back();
		++count;
		if (count > max_area)
		{
			too_large = true;
			break;
		}
		auto const cx = index % width;
		auto const cy = index / width;
		min_x = std::min(min_x, cx);
		max_x = std::max(max_x, cx);
		min_y = std::min(min_y, cy);
		max_y = std::max(max_y, cy);
		auto const try_push = [&](int nx, int ny) {
			if (nx < 0 || nx >= width || ny < 0 || ny >= height)
				return;
			auto const neighbor = std::size_t(ny) * std::size_t(width) + std::size_t(nx);
			if (mask[neighbor])
				return;
			auto const rgb = reinterpret_cast<const QRgb*>(d->image.constScanLine(ny))[nx] & 0xFFFFFFu;
			if (!matches(rgb))
			{
				mask[neighbor] = 2;
				return;
			}
			mask[neighbor] = 1;
			stack.push_back(int(neighbor));
		};
		try_push(cx - 1, cy);
		try_push(cx + 1, cy);
		try_push(cx, cy - 1);
		try_push(cx, cy + 1);
	}
	result.pixel_count = int(count);
	if (too_large)
	{
		result.status = Status::TooLarge;
		return result;
	}
	if (count < options.min_area_pixels)
	{
		result.status = Status::TooSmall;
		return result;
	}
	
	// Trace the boundary of the region on its bounding box only.
	auto const box_w = max_x - min_x + 1;
	auto const box_h = max_y - min_y + 1;
	std::vector<uchar> region(std::size_t(box_w) * std::size_t(box_h), 0);
	for (int y = min_y; y <= max_y; ++y)
	{
		auto const row = std::size_t(y) * std::size_t(width);
		auto const region_row = std::size_t(y - min_y) * std::size_t(box_w);
		for (int x = min_x; x <= max_x; ++x)
		{
			if (mask[row + std::size_t(x)] == 1)
				region[region_row + std::size_t(x - min_x)] = 1;
		}
	}
	auto const loops = traceBoundaryLoops(region, box_w, box_h, min_loop_area);
	auto const offset_x = double(min_x);
	auto const offset_y = double(min_y);
	
	std::vector<int> outer_indices;
	std::vector<int> hole_indices;
	for (std::size_t loop_index = 0; loop_index < loops.size(); ++loop_index)
	{
		if (loops[loop_index].points.size() < 3)
			continue;
		if (loops[loop_index].area > 0.0)
			outer_indices.push_back(int(loop_index));
		else
			hole_indices.push_back(int(loop_index));
	}
	if (outer_indices.empty())
	{
		result.status = Status::TooSmall;
		return result;
	}
	
	auto shiftedLoop = [&loops, offset_x, offset_y](int loop_index) {
		Loop loop;
		loop.points.reserve(loops[std::size_t(loop_index)].points.size());
		for (auto const& point : loops[std::size_t(loop_index)].points)
			loop.points.emplace_back(point.x() + offset_x, point.y() + offset_y);
		return loop;
	};
	
	std::vector<Region> regions(outer_indices.size());
	for (std::size_t oi = 0; oi < outer_indices.size(); ++oi)
		regions[oi].outer = shiftedLoop(outer_indices[oi]);
	
	// Assign each hole to the smallest outer loop which contains it.
	for (auto const hole_index : hole_indices)
	{
		auto const& hole = loops[std::size_t(hole_index)];
		if (hole.points.empty())
			continue;
		auto const& probe = hole.points.front();
		int best_outer = -1;
		double best_area = std::numeric_limits<double>::max();
		for (std::size_t oi = 0; oi < outer_indices.size(); ++oi)
		{
			auto const& outer = loops[std::size_t(outer_indices[oi])];
			if (outer.area < best_area && pointInPolygon(probe, outer.points))
			{
				best_outer = int(oi);
				best_area = outer.area;
			}
		}
		if (best_outer >= 0)
			regions[std::size_t(best_outer)].holes.push_back(shiftedLoop(hole_index));
	}
	
	result.status = Status::Ok;
	result.regions = std::move(regions);
	return result;
#else
	Q_UNUSED(options)
	result.status = Status::NotAvailable;
	return result;
#endif
}

RasterObjectExtractor::Options RasterObjectExtractor::lineOptionsForSymbol(const Symbol* symbol, double pixel_mm)
{
	Options options;
	options.mode = Mode::Line;
	options.min_line_length = fallback_min_line_length;
	options.max_stroke_width = fallback_max_stroke_width;
	options.max_stroke_gap = 0.0;
	options.max_joined_stroke_length = 0.0;
	options.max_spur_length = 0.0;
	auto const spec = lineSymbolSpec(symbol);
	if (!(pixel_mm > 0.0))
		return options;
	auto const width_px = spec.width_mm > 0.0 ? spec.width_mm / pixel_mm : 0.0;
	if (width_px > 0.0)
		options.max_stroke_width = std::max(max_stroke_width_factor * width_px, 4.0);
	if (spec.dashed)
	{
		auto const dash_px = spec.dash_mm / pixel_mm;
		options.min_line_length = std::max(4.0, 0.5 * dash_px);
		options.max_stroke_gap = max_stroke_gap_factor * spec.break_mm / pixel_mm;
		options.max_joined_stroke_length = max_dash_length_factor * dash_px;
	}
	else if (width_px > 0.0)
	{
		options.min_line_length = std::max(fallback_min_line_length, 2.0 * width_px);
	}
	if (spec.decorated && spec.period_mm > 0.0)
		options.max_spur_length = std::max(options.min_line_length,
		                                   decoration_spur_factor * spec.period_mm / pixel_mm);
	return options;
}

QString RasterObjectExtractor::statusMessage(Status status)
{
	switch (status)
	{
	case Status::Ok:
		return {};
	case Status::NotAvailable:
		return message("Cannot analyze the underlay image colors.");
	case Status::OutsideImage:
		return message("Click inside the underlay image.");
	case Status::TooSmall:
		return message("The clicked area is too small.");
	case Status::TooLarge:
		return message("The clicked area is too large: it covers more than half of the image.");
	case Status::TooWide:
		return message("The clicked pixels are too wide to be a line.");
	case Status::TooLong:
		return message("The clicked line network is too large.");
	case Status::TooShort:
		return message("The clicked line is too short.");
	}
	return {};
}


}  // namespace OpenOrienteering
