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

#include "import/raster_map_importer.h"
#include "import/raster_analysis.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <functional>
#include <limits>
#include <utility>
#include <vector>

#include <QColor>
#include <QCoreApplication>
#include <QHash>
#include <QLineF>
#include <QPainter>
#include <QPointF>
#include <QSet>
#include <QVector>

#include "core/map.h"
#include "core/map_color.h"
#include "core/map_coord.h"
#include "core/map_part.h"
#include "core/objects/object.h"
#include "core/symbols/area_symbol.h"
#include "core/symbols/combined_symbol.h"
#include "core/symbols/line_symbol.h"
#include "core/symbols/symbol.h"
#include "import/raster_object_extractor.h"
#include "templates/template.h"
#include "undo/object_undo.h"


namespace OpenOrienteering {

using namespace RasterAnalysis;

namespace {

constexpr double pi = 3.14159265358979323846;

QString progressMessage(const char* text)
{
	return QCoreApplication::translate("OpenOrienteering::RasterMapImporter", text);
}

/// Throttles progress reports to changes of the displayed percent or message.
class ProgressReporter
{
public:
	explicit ProgressReporter(const RasterMapImporter::ProgressCallback& callback)
	 : callback(callback) {}
	
	void report(double fraction, const QString& message)
	{
		if (!callback)
			return;
		auto const percent = qBound(0, int(std::lround(fraction * 100.0)), 100);
		if (percent == last_percent && message == last_message)
			return;
		last_percent = percent;
		last_message = message;
		callback(percent, message);
	}
	
private:
	const RasterMapImporter::ProgressCallback& callback;
	int last_percent = -1;
	QString last_message;
};

// ---------------------------------------------------------------------------
// Magnetic north line and arrow removal

// North lines are rendered as a few pixels at low resolutions and up to
// roughly a dozen pixels at 600 dpi; wide blue areas are much wider.
constexpr int north_line_max_width = 16;
constexpr int north_line_max_band_width = 24;
constexpr int dark_line_threshold = 115;
constexpr int dark_line_min_contrast = 50;

bool isBlueishPixel(QRgb rgb)
{
	auto const r = qRed(rgb);
	auto const g = qGreen(rgb);
	auto const b = qBlue(rgb);
	auto const max_value = std::max({ r, g, b });
	auto const min_value = std::min({ r, g, b });
	// The lower limit also catches dark blends of the blue line with underlying
	// dark symbols or anti-aliased edges.
	if (max_value < 45)
		return false;
	auto const delta = max_value - min_value;
	if (delta <= 0)
		return false;
	auto const saturation = double(delta) / double(max_value);
	if (saturation < 0.30)
		return false;
	double hue;
	if (max_value == r)
		hue = 60.0 * std::fmod(double(g - b) / double(delta), 6.0);
	else if (max_value == g)
		hue = 60.0 * (double(b - r) / double(delta) + 2.0);
	else
		hue = 60.0 * (double(r - g) / double(delta) + 4.0);
	if (hue < 0.0)
		hue += 360.0;
	return hue >= 165.0 && hue <= 215.0;
}

int pixelLuminance(QRgb rgb)
{
	return (299 * qRed(rgb) + 587 * qGreen(rgb) + 114 * qBlue(rgb)) / 1000;
}

/**
 * Builds masks of pixels that can belong to thin vertical lines: blue runs
 * of the north line color (including anti-aliased blends) and dark runs
 * which are visibly darker than the background on both sides.
 */
void buildNorthLineMasks(const QImage& image, std::vector<uchar>& blue_mask, std::vector<uchar>& dark_mask)
{
	auto const width = image.width();
	auto const height = image.height();
	blue_mask.assign(std::size_t(width * height), 0);
	dark_mask.assign(std::size_t(width * height), 0);
	
	for (int y = 0; y < height; ++y)
	{
		auto const* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
		auto const row_offset = std::size_t(y * width);
		int x = 0;
		while (x < width)
		{
			if (isBlueishPixel(line[x]))
			{
				int end = x + 1;
				while (end < width && isBlueishPixel(line[end]))
					++end;
				if (end - x <= north_line_max_width)
				{
					for (int k = x; k < end; ++k)
						blue_mask[row_offset + std::size_t(k)] = 1;
				}
				x = end;
				continue;
			}
			if (pixelLuminance(line[x]) <= dark_line_threshold)
			{
				int end = x + 1;
				while (end < width && pixelLuminance(line[end]) <= dark_line_threshold
				       && !isBlueishPixel(line[end]))
					++end;
				if (end - x <= north_line_max_width && x > 0 && end < width)
				{
					int brightest = 0;
					for (int k = x; k < end; ++k)
						brightest = std::max(brightest, pixelLuminance(line[k]));
					auto const left_lum = pixelLuminance(line[x - 1]);
					auto const right_lum = pixelLuminance(line[end]);
					if (left_lum >= brightest + dark_line_min_contrast
					    && right_lum >= brightest + dark_line_min_contrast)
					{
						for (int k = x; k < end; ++k)
							dark_mask[row_offset + std::size_t(k)] = 1;
					}
				}
				x = end;
				continue;
			}
			++x;
		}
	}
}

struct NorthLineCandidate
{
	int x0 = 0;
	int x1 = 0;
	double center = 0.0;
	int hits = 0;
	int extent = 0;
	int first_y = 0;
	int last_y = 0;
	double coverage = 0.0;
};

std::vector<NorthLineCandidate> findNorthLineCandidates(const std::vector<uchar>& mask, int width, int height)
{
	std::vector<int> counts(std::size_t(width), 0);
	for (int y = 0; y < height; ++y)
	{
		auto const* row = mask.data() + std::size_t(y * width);
		for (int x = 0; x < width; ++x)
		{
			if (row[x])
				++counts[std::size_t(x)];
		}
	}
	
	auto const min_hits = std::max(20, height / 40);
	std::vector<NorthLineCandidate> candidates;
	int x = 0;
	while (x < width)
	{
		if (counts[std::size_t(x)] < min_hits)
		{
			++x;
			continue;
		}
		int end = x + 1;
		while (end < width && counts[std::size_t(end)] >= min_hits)
			++end;
		if (end - x <= north_line_max_band_width)
		{
			std::vector<int> hit_rows;
			for (int y = 0; y < height; ++y)
			{
				for (int bx = x; bx < end; ++bx)
				{
					if (mask[std::size_t(y * width + bx)])
					{
						hit_rows.push_back(y);
						break;
					}
				}
			}
			// Group the hits into vertical clusters separated by large gaps,
			// e.g. unrelated blue features far away from the line.
			auto const max_gap = std::max(8, height / 15);
			std::size_t best_begin = 0;
			std::size_t best_end = 0;
			int best_hits = 0;
			std::size_t cluster_begin = 0;
			for (std::size_t i = 1; i <= hit_rows.size(); ++i)
			{
				if (i < hit_rows.size() && hit_rows[i] - hit_rows[i - 1] <= max_gap)
					continue;
				int cluster_hits = 0;
				for (auto j = cluster_begin; j < i; ++j)
				{
					auto const y = hit_rows[j];
					for (int bx = x; bx < end; ++bx)
					{
						if (mask[std::size_t(y * width + bx)])
							++cluster_hits;
					}
				}
				if (cluster_hits > best_hits)
				{
					best_hits = cluster_hits;
					best_begin = cluster_begin;
					best_end = i - 1;
				}
				cluster_begin = i;
			}
			if (best_hits > 0)
			{
				auto const first_y = hit_rows[best_begin];
				auto const last_y = hit_rows[best_end];
				double weighted_x = 0.0;
				for (auto j = best_begin; j <= best_end; ++j)
				{
					auto const y = hit_rows[j];
					for (int bx = x; bx < end; ++bx)
					{
						if (mask[std::size_t(y * width + bx)])
							weighted_x += bx;
					}
				}
				NorthLineCandidate candidate;
				candidate.x0 = x;
				candidate.x1 = end - 1;
				candidate.center = weighted_x / double(best_hits);
				candidate.hits = best_hits;
				candidate.extent = last_y - first_y + 1;
				candidate.first_y = first_y;
				candidate.last_y = last_y;
				candidate.coverage = double(best_end - best_begin + 1) / double(candidate.extent);
				candidates.push_back(candidate);
			}
		}
		x = end;
	}
	return candidates;
}

struct NorthLineSequence
{
	std::vector<std::size_t> members;
};

NorthLineSequence findNorthLineSequence(const std::vector<NorthLineCandidate>& candidates,
                                        int width, int height, bool blue_category)
{
	NorthLineSequence best;
	auto const min_extent = int(0.35 * height);
	auto const min_coverage = blue_category ? 0.35 : 0.40;
	
	std::vector<std::size_t> strong;
	for (std::size_t i = 0; i < candidates.size(); ++i)
	{
		auto const& candidate = candidates[i];
		if (candidate.extent >= min_extent && candidate.coverage >= min_coverage)
			strong.push_back(i);
	}
	if (strong.size() < 2)
		return best;
	std::sort(strong.begin(), strong.end(), [&candidates](std::size_t lhs, std::size_t rhs) {
		return candidates[lhs].center < candidates[rhs].center;
	});
	
	std::vector<double> steps;
	for (std::size_t i = 0; i + 1 < strong.size(); ++i)
		steps.push_back(candidates[strong[i + 1]].center - candidates[strong[i]].center);
	
	double best_error = std::numeric_limits<double>::max();
	for (auto const step : steps)
	{
		if (step < 6.0)
			continue;
		auto const tolerance = std::max(2.5, 0.06 * step);
		for (auto const anchor_index : strong)
		{
			auto const anchor = candidates[anchor_index].center;
			std::vector<std::size_t> members;
			double error = 0.0;
			for (auto const index : strong)
			{
				auto const center = candidates[index].center;
				auto const rounded = std::round((center - anchor) / step);
				auto const deviation = std::abs(center - (anchor + rounded * step));
				if (deviation <= tolerance)
				{
					members.push_back(index);
					error += deviation;
				}
			}
			if (members.size() < 2)
				continue;
			// Two lines are only accepted if they both span most of the map
			// and do not look like the two sides of a rectangular frame.
			if (members.size() == 2)
			{
				auto const& lhs = candidates[members[0]];
				auto const& rhs = candidates[members[1]];
				if (std::min(lhs.extent, rhs.extent) < int(0.5 * height))
					continue;
				if (std::abs(lhs.first_y - rhs.first_y) <= 2 && std::abs(lhs.last_y - rhs.last_y) <= 2)
					continue;
			}
			if (members.size() > best.members.size()
			    || (members.size() == best.members.size() && error < best_error))
			{
				best.members = std::move(members);
				best_error = error;
			}
		}
	}
	if (best.members.empty())
		return best;
	
	std::sort(best.members.begin(), best.members.end(), [&candidates](std::size_t lhs, std::size_t rhs) {
		return candidates[lhs].center < candidates[rhs].center;
	});
	auto const first = candidates[best.members.front()].center;
	auto const last = candidates[best.members.back()].center;
	auto const step = (last - first) / double(best.members.size() - 1);
	if (step <= 0.0)
	{
		best.members.clear();
		return best;
	}
	
	// Extend the regular grid with weaker lines (for example lines clipped by
	// the map boundary).
	auto const extension_tolerance = std::max(2.0, 0.025 * step);
	std::vector<uchar> included(candidates.size(), 0);
	for (auto const index : best.members)
		included[index] = 1;
	auto const min_extension_hits = std::max(20, height / 40);
	auto const min_k = -int(std::ceil(first / step)) - 1;
	auto const max_k = int(std::ceil((double(width) - first) / step)) + 1;
	for (int k = min_k; k <= max_k; ++k)
	{
		if (k == 0)
			continue;
		auto const expected = first + double(k) * step;
		if (expected < 0.0 || expected > double(width - 1))
			continue;
		for (std::size_t index = 0; index < candidates.size(); ++index)
		{
			if (included[index])
				continue;
			auto const& candidate = candidates[index];
			if (std::abs(candidate.center - expected) > extension_tolerance)
				continue;
			if (candidate.coverage < 0.5 || candidate.extent < min_extension_hits || candidate.hits < min_extension_hits)
				continue;
			best.members.push_back(index);
			included[index] = 1;
		}
	}
	return best;
}

bool solveLinearSystem4(double a[4][4], double b[4], double x[4])
{
	for (int i = 0; i < 4; ++i)
	{
		int pivot = i;
		for (int r = i + 1; r < 4; ++r)
		{
			if (std::abs(a[r][i]) > std::abs(a[pivot][i]))
				pivot = r;
		}
		if (std::abs(a[pivot][i]) < 1e-9)
			return false;
		if (pivot != i)
		{
			for (int c = 0; c < 4; ++c)
				std::swap(a[i][c], a[pivot][c]);
			std::swap(b[i], b[pivot]);
		}
		for (int r = i + 1; r < 4; ++r)
		{
			auto const factor = a[r][i] / a[i][i];
			for (int c = i; c < 4; ++c)
				a[r][c] -= factor * a[i][c];
			b[r] -= factor * b[i];
		}
	}
	for (int i = 3; i >= 0; --i)
	{
		double sum = b[i];
		for (int c = i + 1; c < 4; ++c)
			sum -= a[i][c] * x[c];
		x[i] = sum / a[i][i];
	}
	return true;
}

struct LineColorModel
{
	QRgb color = 0;
	bool valid = false;
};

/**
 * Estimates the line color and its opacity from pixels where the line is drawn
 * over a uniform background: pixel = opacity * line_color + (1 - opacity) * background.
 */
LineColorModel estimateLineColorModel(const QImage& image, const std::vector<uchar>& mask,
                                      const std::vector<NorthLineCandidate>& candidates,
                                      const NorthLineSequence& sequence)
{
	LineColorModel model;
	auto const width = image.width();
	
	struct Sample
	{
		double p[3];
		double b[3];
	};
	std::vector<Sample> samples;
	for (auto const index : sequence.members)
	{
		auto const& candidate = candidates[index];
		if (candidate.x0 <= 0 || candidate.x1 + 1 >= width)
			continue;
		for (int y = candidate.first_y; y <= candidate.last_y; ++y)
		{
			auto const* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
			auto const left = line[candidate.x0 - 1];
			auto const right = line[candidate.x1 + 1];
			if (left != right)
				continue;
			for (int x = candidate.x0; x <= candidate.x1; ++x)
			{
				if (!mask[std::size_t(y * width + x)])
					continue;
				auto const pixel = line[x];
				if (pixel == left)
					continue;
				Sample sample;
				sample.p[0] = qRed(pixel); sample.p[1] = qGreen(pixel); sample.p[2] = qBlue(pixel);
				sample.b[0] = qRed(left); sample.b[1] = qGreen(left); sample.b[2] = qBlue(left);
				samples.push_back(sample);
			}
		}
	}
	if (samples.size() < 8)
		return model;
	
	// The line color and the blend factor cannot be separated when all
	// backgrounds are the same.
	double min_b[3] = { 1e9, 1e9, 1e9 };
	double max_b[3] = { -1e9, -1e9, -1e9 };
	for (auto const& sample : samples)
	{
		for (int c = 0; c < 3; ++c)
		{
			min_b[c] = std::min(min_b[c], sample.b[c]);
			max_b[c] = std::max(max_b[c], sample.b[c]);
		}
	}
	if (max_b[0] - min_b[0] < 20.0 && max_b[1] - min_b[1] < 20.0 && max_b[2] - min_b[2] < 20.0)
		return model;
	
	auto const solve = [](const std::vector<Sample>& list, double d[3], double& beta) -> bool {
		if (list.size() < 8)
			return false;
		double a[4][4] = {};
		double rhs[4] = {};
		double sum_b[3] = {};
		double sum_p[3] = {};
		double sum_bb = 0.0;
		double sum_pb = 0.0;
		for (auto const& sample : list)
		{
			for (int c = 0; c < 3; ++c)
			{
				sum_b[c] += sample.b[c];
				sum_p[c] += sample.p[c];
				sum_bb += sample.b[c] * sample.b[c];
				sum_pb += sample.p[c] * sample.b[c];
			}
		}
		auto const n = double(list.size());
		for (int c = 0; c < 3; ++c)
		{
			a[c][c] = n;
			a[c][3] = sum_b[c];
			a[3][c] = sum_b[c];
			rhs[c] = sum_p[c];
		}
		a[3][3] = sum_bb;
		rhs[3] = sum_pb;
		double x[4] = {};
		if (!solveLinearSystem4(a, rhs, x))
			return false;
		d[0] = x[0]; d[1] = x[1]; d[2] = x[2];
		beta = x[3];
		return true;
	};
	
	double d[3] = {};
	double beta = 0.0;
	if (!solve(samples, d, beta))
		return model;
	
	// Discard samples that do not follow the blend model (e.g. overprinted
	// symbols) and solve again.
	std::vector<double> residuals;
	residuals.reserve(samples.size());
	for (auto const& sample : samples)
	{
		double sum = 0.0;
		for (int c = 0; c < 3; ++c)
		{
			auto const error = sample.p[c] - (d[c] + beta * sample.b[c]);
			sum += error * error;
		}
		residuals.push_back(std::sqrt(sum));
	}
	std::vector<double> sorted = residuals;
	std::sort(sorted.begin(), sorted.end());
	auto const median = sorted[sorted.size() / 2];
	auto const limit = std::max(15.0, 4.0 * median);
	std::vector<Sample> inliers;
	for (std::size_t i = 0; i < samples.size(); ++i)
	{
		if (residuals[i] <= limit)
			inliers.push_back(samples[i]);
	}
	if (inliers.size() < 8)
		return model;
	if (inliers.size() != samples.size() && solve(inliers, d, beta))
	{
		std::vector<double> inlier_residuals;
		for (auto const& sample : inliers)
		{
			double sum = 0.0;
			for (int c = 0; c < 3; ++c)
			{
				auto const error = sample.p[c] - (d[c] + beta * sample.b[c]);
				sum += error * error;
			}
			inlier_residuals.push_back(std::sqrt(sum));
		}
		std::sort(inlier_residuals.begin(), inlier_residuals.end());
		if (inlier_residuals[inlier_residuals.size() / 2] > 20.0)
			return model;
	}
	
	auto const alpha = 1.0 - beta;
	if (alpha < 0.1 || alpha > 1.05)
		return model;
	model.color = qRgb(qBound(0, int(std::lround(d[0] / alpha)), 255),
	                   qBound(0, int(std::lround(d[1] / alpha)), 255),
	                   qBound(0, int(std::lround(d[2] / alpha)), 255));
	model.valid = true;
	return model;
}

struct BlendFit
{
	double alpha = 0.0;
	double residual = 1e9;
};

/// Fits pixel = alpha * line_color + (1 - alpha) * background, with alpha in [0, 1].
BlendFit fitLineBlend(QRgb pixel, QRgb background, QRgb line_color)
{
	double const pr = qRed(pixel), pg = qGreen(pixel), pb = qBlue(pixel);
	double const sr = qRed(background), sg = qGreen(background), sb = qBlue(background);
	double const dr = double(qRed(line_color)) - sr;
	double const dg = double(qGreen(line_color)) - sg;
	double const db = double(qBlue(line_color)) - sb;
	double const denom = dr * dr + dg * dg + db * db;
	if (denom < 1e-6)
		return {};
	auto const alpha = qBound(0.0, ((pr - sr) * dr + (pg - sg) * dg + (pb - sb) * db) / denom, 1.0);
	double const er = pr - (sr + alpha * dr);
	double const eg = pg - (sg + alpha * dg);
	double const eb = pb - (sb + alpha * db);
	BlendFit fit;
	fit.alpha = alpha;
	fit.residual = std::sqrt(er * er + eg * eg + eb * eb);
	return fit;
}

void fillNorthLine(std::vector<uchar>& mask, QImage& image, const NorthLineCandidate& candidate,
                   const LineColorModel& model)
{
	auto const width = image.width();
	auto const x0 = candidate.x0;
	auto const x1 = candidate.x1;
	if (x0 <= 0 && x1 + 1 >= width)
		return;
	constexpr int max_halo_pixels = 4;
	
	auto const pixelAt = [&image](int x, int y) -> QRgb {
		return reinterpret_cast<const QRgb*>(image.constScanLine(y))[x];
	};
	auto const setPixel = [&image](int x, int y, QRgb rgb) {
		reinterpret_cast<QRgb*>(image.scanLine(y))[x] = rgb;
	};
	
	for (int y = candidate.first_y; y <= candidate.last_y; ++y)
	{
		int x = x0;
		while (x <= x1)
		{
			if (!mask[std::size_t(y * width + x)])
			{
				++x;
				continue;
			}
			// Find the complete run of line pixels in this row.
			int run_start = x;
			while (run_start > 0 && mask[std::size_t(y * width + run_start - 1)])
				--run_start;
			int run_end = x;
			while (run_end + 1 < width && mask[std::size_t(y * width + run_end + 1)])
				++run_end;
			
			// Include anti-aliased edge pixels which are blends of the line
			// color with the background next to them.
			if (model.valid)
			{
				for (int i = 0; i < max_halo_pixels && run_start >= 2; ++i)
				{
					auto const pixel = pixelAt(run_start - 1, y);
					auto const background = pixelAt(run_start - 2, y);
					auto const fit = fitLineBlend(pixel, background, model.color);
					if (fit.alpha > 0.05 && fit.alpha <= 0.95 && fit.residual <= 20.0)
						--run_start;
					else
						break;
				}
				for (int i = 0; i < max_halo_pixels && run_end + 2 < width; ++i)
				{
					auto const pixel = pixelAt(run_end + 1, y);
					auto const background = pixelAt(run_end + 2, y);
					auto const fit = fitLineBlend(pixel, background, model.color);
					if (fit.alpha > 0.05 && fit.alpha <= 0.95 && fit.residual <= 20.0)
						++run_end;
					else
						break;
				}
			}
			for (int k = run_start; k <= run_end; ++k)
				mask[std::size_t(y * width + k)] = 0;
			
			auto const have_left = run_start > 0;
			auto const have_right = run_end + 1 < width;
			auto const left_color = have_left ? pixelAt(run_start - 1, y) : QRgb(0);
			auto const right_color = have_right ? pixelAt(run_end + 1, y) : QRgb(0);
			auto const run_width = run_end - run_start + 1;
			for (int k = run_start; k <= run_end; ++k)
			{
				QRgb replacement;
				if (have_left && have_right)
				{
					if (left_color == right_color)
					{
						replacement = left_color;
					}
					else
					{
						// The left half of the line continues the area on the left,
						// the right half continues the area on the right.
						auto const left_preferred = (k - run_start) * 2 < run_width;
						if (model.valid)
						{
							auto const pixel = pixelAt(k, y);
							auto const fit_left = fitLineBlend(pixel, left_color, model.color);
							auto const fit_right = fitLineBlend(pixel, right_color, model.color);
							if (run_width == 1)
							{
								// Choose the side which the pixel is a blend with.
								if (fit_right.residual + 6.0 < fit_left.residual)
									replacement = right_color;
								else if (fit_left.residual + 6.0 < fit_right.residual)
									replacement = left_color;
								else
									replacement = left_preferred ? left_color : right_color;
							}
							else
							{
								auto const preferred_residual = left_preferred ? fit_left.residual : fit_right.residual;
								auto const other_residual = left_preferred ? fit_right.residual : fit_left.residual;
								if (preferred_residual > 30.0 && other_residual + 15.0 < preferred_residual)
									replacement = left_preferred ? right_color : left_color;
								else
									replacement = left_preferred ? left_color : right_color;
							}
						}
						else
						{
							replacement = left_preferred ? left_color : right_color;
						}
					}
				}
				else
				{
					replacement = have_left ? left_color : right_color;
				}
				setPixel(k, y, replacement);
			}
			x = run_end + 1;
		}
	}
}

bool isTriangularNorthArrow(const std::vector<int>& members, int width,
                            int min_x, int max_x, int min_y, int max_y)
{
	auto const bw = max_x - min_x + 1;
	auto const bh = max_y - min_y + 1;
	if (bw < 10 || bh < 10 || bw > 120 || bh > 120)
		return false;
	auto const aspect = double(bw) / double(bh);
	if (aspect < 0.75 || aspect > 1.35)
		return false;
	auto const fill = double(members.size()) / double(bw * bh);
	if (fill < 0.40 || fill > 0.60)
		return false;
	
	std::vector<int> row_min(std::size_t(bh), std::numeric_limits<int>::max());
	std::vector<int> row_max(std::size_t(bh), -1);
	std::vector<int> row_count(std::size_t(bh), 0);
	for (auto const index : members)
	{
		auto const y = index / width - min_y;
		auto const x = index % width;
		row_min[std::size_t(y)] = std::min(row_min[std::size_t(y)], x);
		row_max[std::size_t(y)] = std::max(row_max[std::size_t(y)], x);
		++row_count[std::size_t(y)];
	}
	std::vector<int> lengths(std::size_t(bh), 0);
	for (int i = 0; i < bh; ++i)
	{
		if (row_count[std::size_t(i)] <= 0)
			return false;
		if (row_max[std::size_t(i)] - row_min[std::size_t(i)] + 1 != row_count[std::size_t(i)])
			return false;
		lengths[std::size_t(i)] = row_count[std::size_t(i)];
	}
	// Accept triangles pointing up (apex at the top) or down (apex at the bottom).
	if (lengths.front() > 3)
	{
		if (lengths.back() > 3)
			return false;
		std::reverse(lengths.begin(), lengths.end());
	}
	auto const base = lengths.back();
	if (base < 0.85 * bw)
		return false;
	for (int i = 1; i < bh; ++i)
	{
		if (lengths[std::size_t(i)] < lengths[std::size_t(i - 1)] - 1)
			return false;
		auto const expected = double(base) * double(i + 1) / double(bh);
		if (std::abs(double(lengths[std::size_t(i)]) - expected) > 0.12 * bw)
			return false;
	}
	return true;
}

int removeNorthArrowMarkers(QImage& image)
{
	auto const width = image.width();
	auto const height = image.height();
	auto const pixel_count = std::size_t(width * height);
	std::vector<uchar> mask(pixel_count, 0);
	for (int y = 0; y < height; ++y)
	{
		auto const* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
		auto const offset = std::size_t(y * width);
		for (int x = 0; x < width; ++x)
		{
			if (isBlueishPixel(line[x]))
				mask[offset + std::size_t(x)] = 1;
		}
	}
	
	std::vector<uchar> visited(pixel_count, 0);
	std::vector<int> stack;
	std::vector<int> members;
	int removed = 0;
	for (int start_y = 0; start_y < height; ++start_y)
	{
		for (int start_x = 0; start_x < width; ++start_x)
		{
			auto const start = std::size_t(start_y * width + start_x);
			if (!mask[start] || visited[start])
				continue;
			members.clear();
			stack.clear();
			stack.push_back(int(start));
			visited[start] = 1;
			int min_x = start_x, max_x = start_x, min_y = start_y, max_y = start_y;
			while (!stack.empty())
			{
				auto const index = stack.back();
				stack.pop_back();
				members.push_back(index);
				auto const px = index % width;
				auto const py = index / width;
				min_x = std::min(min_x, px);
				max_x = std::max(max_x, px);
				min_y = std::min(min_y, py);
				max_y = std::max(max_y, py);
				for (int dy = -1; dy <= 1; ++dy)
				{
					for (int dx = -1; dx <= 1; ++dx)
					{
						if (dx == 0 && dy == 0)
							continue;
						auto const nx = px + dx;
						auto const ny = py + dy;
						if (nx < 0 || nx >= width || ny < 0 || ny >= height)
							continue;
						auto const nindex = std::size_t(ny * width + nx);
						if (mask[nindex] && !visited[nindex])
						{
							visited[nindex] = 1;
							stack.push_back(int(nindex));
						}
					}
				}
			}
			if (members.size() < 150 || members.size() > 5000)
				continue;
			if (!isTriangularNorthArrow(members, width, min_x, max_x, min_y, max_y))
				continue;
			
			// North arrow markers sit on a uniform, non-blue background.
			QHash<QRgb, int> ring_counts;
			int ring_total = 0;
			for (int y = std::max(0, min_y - 2); y <= std::min(height - 1, max_y + 2); ++y)
			{
				auto const* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
				for (int x = std::max(0, min_x - 2); x <= std::min(width - 1, max_x + 2); ++x)
				{
					if (mask[std::size_t(y * width + x)])
						continue;
					++ring_counts[line[x] & 0xFFFFFFu];
					++ring_total;
				}
			}
			if (ring_total <= 0)
				continue;
			QRgb dominant = 0;
			int dominant_count = 0;
			for (auto it = ring_counts.constBegin(); it != ring_counts.constEnd(); ++it)
			{
				if (it.value() > dominant_count)
				{
					dominant = it.key();
					dominant_count = it.value();
				}
			}
			if (double(dominant_count) / double(ring_total) < 0.85 || isBlueishPixel(dominant))
				continue;
			for (auto const index : members)
				reinterpret_cast<QRgb*>(image.scanLine(index / width))[index % width] = dominant;
			++removed;
		}
	}
	return removed;
}

// ---------------------------------------------------------------------------
// Geometry analysis

double normalizeAngle(double angle)
{
	angle = std::fmod(angle, pi);
	if (angle < 0.0)
		angle += pi;
	return angle;
}

double angleDifference(double lhs, double rhs)
{
	auto difference = std::fmod(std::abs(lhs - rhs), pi);
	if (difference > 0.5 * pi)
		difference = pi - difference;
	return difference;
}

double weightedMedian(std::vector<std::pair<double, double>>& samples)
{
	if (samples.empty())
		return 0.0;
	std::sort(samples.begin(), samples.end(), [](const std::pair<double, double>& lhs, const std::pair<double, double>& rhs) {
		return lhs.first < rhs.first;
	});
	double total_weight = 0.0;
	for (auto const& sample : samples)
		total_weight += sample.second;
	if (total_weight <= 0.0)
		return samples[samples.size() / 2].first;
	double cumulative = 0.0;
	for (auto const& sample : samples)
	{
		cumulative += sample.second;
		if (cumulative >= 0.5 * total_weight)
			return sample.first;
	}
	return samples.back().first;
}

double simpleMedian(std::vector<double> values)
{
	if (values.empty())
		return 0.0;
	std::sort(values.begin(), values.end());
	auto const count = values.size();
	return count % 2 ? values[count / 2] : 0.5 * (values[count / 2 - 1] + values[count / 2]);
}

enum ComponentKind
{
	ComponentNoise = 0,
	ComponentSolid = 1,
	ComponentLine = 2,
	ComponentHatch = 3,
};

struct ComponentStats
{
	int color_index = -1;
	int area = 0;
	int perimeter = 0;
	double centroid_x = 0.0;
	double centroid_y = 0.0;
	double thickness = 0.0;
	double max_thickness = 0.0;
	double length = 0.0;
	double elongation = 1.0;
	double angle = 0.0;
	int kind = ComponentNoise;
	int hatch_group = -1;
};

struct HatchGroup
{
	int color_index = -1;
	double spacing = 0.0;
	double stroke_width = 0.0;
	double angle = 0.0;
	std::vector<int> components;
};

void labelComponents(int color_index, int width, int height,
                     const std::vector<int>& pixel_classes,
                     const std::vector<float>& dt,
                     std::vector<int>& pixel_components,
                     std::vector<ComponentStats>& components,
                     int min_component_area)
{
	static constexpr int dx[8] = { 1, -1, 0, 0, 1, 1, -1, -1 };
	static constexpr int dy[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
	
	std::vector<int> stack;
	for (int start_y = 0; start_y < height; ++start_y)
	{
		for (int start_x = 0; start_x < width; ++start_x)
		{
			auto const start = std::size_t(start_y * width + start_x);
			if (pixel_classes[start] != color_index || pixel_components[start] >= 0)
				continue;
			
			components.emplace_back();
			auto const comp_index = int(components.size()) - 1;
			auto& comp = components.back();
			comp.color_index = color_index;
			
			int area = 0;
			int perimeter = 0;
			auto min_x = start_x, max_x = start_x, min_y = start_y, max_y = start_y;
			double sum_x = 0.0, sum_y = 0.0;
			double sum_xx = 0.0, sum_yy = 0.0, sum_xy = 0.0;
			float max_dt = 0.0f;
			
			stack.clear();
			stack.push_back(int(start));
			pixel_components[start] = comp_index;
			while (!stack.empty())
			{
				auto const index = stack.back();
				stack.pop_back();
				auto const px = index % width;
				auto const py = index / width;
				++area;
				max_dt = std::max(max_dt, dt[std::size_t(index)]);
				min_x = std::min(min_x, px);
				max_x = std::max(max_x, px);
				min_y = std::min(min_y, py);
				max_y = std::max(max_y, py);
				sum_x += px;
				sum_y += py;
				sum_xx += double(px) * px;
				sum_yy += double(py) * py;
				sum_xy += double(px) * py;
				
				for (int k = 0; k < 8; ++k)
				{
					auto const nx = px + dx[k];
					auto const ny = py + dy[k];
					if (nx < 0 || nx >= width || ny < 0 || ny >= height)
					{
						if (k < 4)
							++perimeter;
						continue;
					}
					auto const nindex = std::size_t(ny * width + nx);
					if (pixel_classes[nindex] != color_index)
					{
						if (k < 4)
							++perimeter;
						continue;
					}
					if (pixel_components[nindex] < 0)
					{
						pixel_components[nindex] = comp_index;
						stack.push_back(int(nindex));
					}
				}
			}
			
			comp.area = area;
			comp.perimeter = perimeter;
			comp.centroid_x = sum_x / area;
			comp.centroid_y = sum_y / area;
			comp.thickness = perimeter > 0 ? 2.0 * double(area) / double(perimeter) : 0.0;
			comp.max_thickness = max_dt > 0.0f ? 2.0 * double(max_dt) - 1.0 : 0.0;
			comp.length = comp.thickness > 0.0 ? double(area) / comp.thickness : 0.0;
			
			auto const cx = comp.centroid_x;
			auto const cy = comp.centroid_y;
			auto const sxx = sum_xx - area * cx * cx;
			auto const syy = sum_yy - area * cy * cy;
			auto const sxy = sum_xy - area * cx * cy;
			auto const term = std::sqrt((sxx - syy) * (sxx - syy) + 4.0 * sxy * sxy);
			auto const lambda1 = 0.5 * (sxx + syy + term);
			auto const lambda2 = std::max(0.0, 0.5 * (sxx + syy - term));
			comp.elongation = lambda1 > 1e-9
			                  ? std::min(100.0, std::sqrt(lambda1 / std::max(lambda2, 1e-6)))
			                  : 1.0;
			comp.angle = normalizeAngle(0.5 * std::atan2(2.0 * sxy, sxx - syy));
			comp.kind = area < min_component_area ? ComponentNoise : ComponentLine;
		}
	}
}


// ---------------------------------------------------------------------------
// Symbol property helpers

double linePartWidth(const Symbol* symbol)
{
	if (symbol->getType() != Symbol::Line)
		return 0.0;
	auto const* line = static_cast<const LineSymbol*>(symbol);
	double width = line->getLineWidth();
	if (line->hasBorder())
	{
		auto const& left = line->getBorder();
		if (left.isVisible())
			width += 2.0 * left.width;
		if (line->areBordersDifferent())
		{
			auto const& right = line->getRightBorder();
			if (right.isVisible())
				width += 2.0 * right.width;
		}
	}
	return width;
}

double lineSymbolWidth(const Symbol* symbol)
{
	if (symbol->getType() == Symbol::Line)
		return linePartWidth(symbol);
	if (symbol->getType() == Symbol::Combined)
	{
		auto const* combined = static_cast<const CombinedSymbol*>(symbol);
		double width = 0.0;
		for (int i = 0; i < combined->getNumParts(); ++i)
			width += linePartWidth(combined->getPart(i));
		return width;
	}
	return 0.0;
}

double lineDecorationPenalty(const Symbol* symbol)
{
	if (symbol->getType() == Symbol::Line)
	{
		auto const* line = static_cast<const LineSymbol*>(symbol);
		double penalty = 0.0;
		if (line->hasBorder()
		    && (line->getBorder().isVisible() || (line->areBordersDifferent() && line->getRightBorder().isVisible())))
			penalty += 0.3;
		if (line->getStartSymbol() || line->getMidSymbol() || line->getEndSymbol() || line->getDashSymbol())
			penalty += 0.3;
		return penalty;
	}
	if (symbol->getType() == Symbol::Combined)
	{
		auto const* combined = static_cast<const CombinedSymbol*>(symbol);
		double penalty = 0.0;
		for (int i = 0; i < combined->getNumParts(); ++i)
			penalty += lineDecorationPenalty(combined->getPart(i));
		return penalty;
	}
	return 0.0;
}

struct LineDashInfo
{
	bool dashed = false;
	double dash_length = 0.0;
	double break_length = 0.0;
};

LineDashInfo lineSymbolDash(const Symbol* symbol)
{
	if (symbol->getType() == Symbol::Line)
	{
		auto const* line = static_cast<const LineSymbol*>(symbol);
		LineDashInfo info;
		info.dashed = line->isDashed();
		info.dash_length = line->getDashLength();
		info.break_length = line->getBreakLength();
		return info;
	}
	if (symbol->getType() == Symbol::Combined)
	{
		auto const* combined = static_cast<const CombinedSymbol*>(symbol);
		for (int i = 0; i < combined->getNumParts(); ++i)
		{
			auto const info = lineSymbolDash(combined->getPart(i));
			if (info.dashed)
				return info;
		}
	}
	return {};
}

struct LinePatternInfo
{
	double spacing = 0.0;
	double width = 0.0;
	double angle = 0.0;
	bool matched_color = false;
};

bool findLinePattern(const Symbol* symbol, QRgb rgb, LinePatternInfo& out, bool& found)
{
	if (symbol->getType() == Symbol::Area)
	{
		auto const* area = static_cast<const AreaSymbol*>(symbol);
		for (int i = 0; i < area->getNumFillPatterns(); ++i)
		{
			auto const& pattern = area->getFillPattern(i);
			if (pattern.type != AreaSymbol::FillPattern::LinePattern)
				continue;
			LinePatternInfo info;
			info.spacing = pattern.line_spacing;
			info.width = pattern.line_width;
			info.angle = normalizeAngle(pattern.angle);
			if (pattern.line_color)
			{
				auto const& qcolor = static_cast<const QColor&>(*pattern.line_color);
				info.matched_color = (qcolor.rgb() & 0xFFFFFFu) == (rgb & 0xFFFFFFu);
			}
			if (!found || (info.matched_color && !out.matched_color))
			{
				out = info;
				found = true;
			}
		}
		return found;
	}
	if (symbol->getType() == Symbol::Combined)
	{
		auto const* combined = static_cast<const CombinedSymbol*>(symbol);
		for (int i = 0; i < combined->getNumParts(); ++i)
		{
			if (findLinePattern(combined->getPart(i), rgb, out, found) && out.matched_color)
				return true;
		}
	}
	return found;
}

bool hasMatchingLinePattern(const Symbol* symbol, QRgb rgb)
{
	LinePatternInfo info;
	bool found = false;
	findLinePattern(symbol, rgb, info, found);
	return found && info.matched_color;
}

double patternMatchScore(double angle, double spacing, double width,
                         const LinePatternInfo& pattern, double pixel_mm)
{
	auto const angle_error = angleDifference(angle, pattern.angle);
	if (angle_error > 0.35)
		return -1.0;
	
	auto const measured_ratio = spacing / std::max(width, 0.5);
	auto const symbol_ratio = pattern.spacing / std::max(pattern.width, 1.0);
	auto const ratio_error = std::abs(std::log(std::max(measured_ratio, 0.01) / std::max(symbol_ratio, 0.01)));
	if (ratio_error > 0.8)
		return -1.0;
	
	auto score = 2.0 * angle_error + ratio_error;
	if (pixel_mm > 0.0)
	{
		auto const measured_spacing_mm = spacing * pixel_mm;
		auto const symbol_spacing_mm = pattern.spacing / 1000.0;
		auto const measured_width_mm = width * pixel_mm;
		auto const symbol_width_mm = pattern.width / 1000.0;
		auto const spacing_error = symbol_spacing_mm > 0.0
		                           ? std::abs(std::log(std::max(measured_spacing_mm, 0.005) / symbol_spacing_mm))
		                           : 1.0;
		if (spacing_error > 0.7)
			return -1.0;
		auto const width_error = symbol_width_mm > 0.0
		                         ? std::abs(std::log(std::max(measured_width_mm, 0.005) / symbol_width_mm))
		                         : 1.0;
		score += 1.5 * spacing_error + 0.5 * width_error;
	}
	return score;
}

double scoreAreaSymbol(const Symbol* symbol)
{
	double score = 0.0;
	if (symbol->getType() == Symbol::Combined)
		score += 1.0;
	if (hasFillPatterns(symbol))
		score += 1.2;
	if (!isBaseSymbol(symbol))
		score += 0.8;
	if (symbol->getType() == Symbol::Area
	    && static_cast<const AreaSymbol*>(symbol)->getMinimumArea() <= 0)
		score += 0.4;
	return score;
}

double scoreLineSymbol(const Symbol* symbol, QRgb color, double measured_width_mm,
                       double solid_share, double dash_length_px, double pixel_mm,
                       bool has_line_content)
{
	double score = 0.0;
	auto const symbol_width = lineSymbolWidth(symbol);
	if (pixel_mm > 0.0 && has_line_content)
	{
		auto const symbol_width_mm = symbol_width / 1000.0;
		if (symbol_width_mm > 0.0)
		{
			// The rendered strokes have a minimum visual width due to
			// anti-aliasing and downsampling; combine it in quadrature with
			// the nominal symbol width before comparing.
			constexpr double min_render_px = 1.3;
			auto const symbol_px = symbol_width_mm / pixel_mm;
			auto const expected_px = std::sqrt(symbol_px * symbol_px + min_render_px * min_render_px);
			auto const measured_px = measured_width_mm / pixel_mm;
			score += 3.0 * std::abs(std::log((measured_px + 0.2) / (expected_px + 0.2)));
		}
		else
			score += 1.5;
	}
	auto const dash = lineSymbolDash(symbol);
	if (dash.dashed)
	{
		if (has_line_content && solid_share > 0.65)
			score += 1.2;
		else if (dash_length_px > 0.0 && pixel_mm > 0.0 && dash.dash_length > 0.0)
		{
			auto const expected_px = dash.dash_length / 1000.0 / pixel_mm;
			score += 1.0 * std::abs(std::log((dash_length_px + 1.0) / (expected_px + 1.0)));
		}
	}
	else if (has_line_content && solid_share < 0.35 && dash_length_px > 0.0)
	{
		score += 1.0;
	}
	if (!isBaseSymbol(symbol))
		score += 1.0;
	score += lineDecorationPenalty(symbol);
	// Black line features are mostly man-made; prefer the man-made symbol
	// group over rock/cliff and boundary symbols for neutral dark colors.
	auto const code = symbol->getNumberComponent(0);
	if (code >= 200 && code < 500)
	{
		auto const red = qRed(color);
		auto const green = qGreen(color);
		auto const blue = qBlue(color);
		auto const chroma = std::max({ red, green, blue }) - std::min({ red, green, blue });
		auto const luminance = 0.299 * red + 0.587 * green + 0.114 * blue;
		auto const neutral_dark = chroma < 30 && luminance < 120;
		score += neutral_dark ? 0.6 : 0.15;
	}
	return score;
}

bool containsFootprintKeyword(const QString& name)
{
	return name.contains(QStringLiteral("footprint"), Qt::CaseInsensitive)
	       || name.contains(QStringLiteral("minimum width"), Qt::CaseInsensitive);
}

/// Returns true for the "footprint" and "minimum width" line symbols.
///
/// These symbols represent narrow areas of the fill color of an area symbol
/// (e.g. a narrow paved area or a narrow unentered area) and share the color
/// with it. In the full import the raster pixels of the color are areas when
/// the symbol set has an area symbol for the color, so these line symbols are
/// not used as line candidates for such colors.
bool isFootprintLineSymbol(const Symbol* symbol)
{
	if (!symbol)
		return false;
	if (containsFootprintKeyword(symbol->getName()))
		return true;
	if (symbol->getType() == Symbol::Combined)
	{
		auto const* combined = static_cast<const CombinedSymbol*>(symbol);
		for (int i = 0; i < combined->getNumParts(); ++i)
		{
			if (containsFootprintKeyword(combined->getPart(i)->getName()))
				return true;
		}
	}
	return false;
}

/// Returns the generic line symbol of the symbol set for uncertain line features.
///
/// The ISSprOM symbol sets have the line symbol 501.1 (step or edge of paved
/// area, black) which is used for most man-made line features of sprint maps.
/// When the evidence does not clearly point at another line symbol (a color
/// which contains a mix of different symbols, or strokes which match the
/// candidate poorly), this generic symbol is safer than a wrong guess: the
/// cartographer can replace the symbol afterwards.
const Symbol* genericLineSymbol(const QList<const Symbol*>& symbols)
{
	for (auto const* symbol : symbols)
	{
		if (symbol->getType() == Symbol::Line
		    && symbol->getNumberComponent(0) == 501
		    && symbol->getNumberComponent(1) == 1)
			return symbol;
	}
	return nullptr;
}

void analyzeColor(int color_index, const PaletteEntry& entry, int color_pixel_count,
                  double pixel_mm,
                  int comp_start, int comp_count,
                  std::vector<ComponentStats>& components,
                  std::vector<HatchGroup>& hatch_groups,
                  RasterMapImporter::ColorInfo& info)
{
	info = {};
	info.rgb = entry.rgb;
	info.color_name = entry.name;
	info.pixel_count = color_pixel_count;
	info.area_symbols = entry.area_symbols;
	for (auto const* symbol : entry.area_symbols)
	{
		if (hasMatchingLinePattern(symbol, entry.rgb))
			info.pattern_symbols.append(symbol);
	}
	
	// The "footprint" and "minimum width" line symbols represent narrow areas
	// of the fill color of an area symbol. When the symbol set has an area
	// symbol for the color, the pixels of the color are areas; these symbols
	// must not turn the areas into lines.
	auto const has_area_symbol = !entry.area_symbols.isEmpty();
	for (auto const* symbol : entry.line_symbols)
	{
		if (has_area_symbol && isFootprintLineSymbol(symbol))
			continue;
		info.line_symbols.append(symbol);
	}
	
	auto const is_white = qRed(entry.rgb) > 245 && qGreen(entry.rgb) > 245 && qBlue(entry.rgb) > 245;
	
	// The rendered widths the strokes of the color are expected to have: the
	// widths of the line symbols and the hatch line widths of the pattern-fill
	// symbols. A stroke has a minimum visual width due to anti-aliasing, which
	// is combined in quadrature with the nominal width (see scoreLineSymbol).
	std::vector<double> expected_widths;
	if (pixel_mm > 0.0)
	{
		for (auto const* symbol : info.line_symbols)
		{
			auto const width_mm = lineSymbolWidth(symbol) / 1000.0;
			if (width_mm > 0.0)
				expected_widths.push_back(std::hypot(width_mm / pixel_mm, 1.3));
		}
		for (auto const* symbol : info.pattern_symbols)
		{
			LinePatternInfo pattern;
			bool found = false;
			findLinePattern(symbol, entry.rgb, pattern, found);
			if (found && pattern.width > 0.0)
				expected_widths.push_back(std::hypot(0.001 * pattern.width / pixel_mm, 1.3));
		}
	}
	
	// Estimate the typical stroke width from reliably thin (elongated)
	// components; this is the classification heuristic of the colors which
	// have no area symbol.
	std::vector<std::pair<double, double>> width_samples;
	for (int k = 0; k < comp_count; ++k)
	{
		auto const& comp = components[std::size_t(comp_start + k)];
		if (comp.area < 3)
			continue;
		if (comp.elongation >= 2.5 && comp.length >= 6.0 * std::max(comp.max_thickness, 1.0))
			width_samples.push_back({ comp.thickness, comp.length });
	}
	double stroke_width = weightedMedian(width_samples);
	
	std::vector<int> stroke_candidates;
	int solid_pixels = 0;
	int line_pixels = 0;
	int hatch_pixels = 0;
	for (int k = 0; k < comp_count; ++k)
	{
		auto& comp = components[std::size_t(comp_start + k)];
		if (comp.area < 3)
		{
			comp.kind = ComponentNoise;
			continue;
		}
		bool solid = false;
		bool stroke = false;
		if (has_area_symbol && !expected_widths.empty())
		{
			// The palette defines the expected stroke widths of the color: a
			// component is a stroke only when it is elongated and its
			// thickness is close to the rendered width of a line symbol (or
			// of a hatch pattern) of the color. Everything else is a filled
			// area; in particular, the long bands of an area fill no longer
			// compete with the area symbol.
			auto const thickness = std::max(comp.thickness, 0.5);
			auto const elongated = comp.elongation >= 2.0 || comp.length >= 6.0 * thickness;
			auto width_match = false;
			for (auto const expected : expected_widths)
			{
				if (thickness >= 0.5 * expected && thickness <= 1.6 * expected)
				{
					width_match = true;
					break;
				}
			}
			stroke = elongated && width_match;
			solid = !stroke && comp.area >= 9;
		}
		else if (has_area_symbol)
		{
			// The color has an area symbol but no line symbol (and no hatch
			// pattern) which could produce strokes: all regions are areas.
			solid = comp.area >= 9;
		}
		else if (stroke_width <= 0.0)
		{
			solid = comp.max_thickness >= 2.0 && comp.area >= 9;
		}
		else
		{
			// The average thickness (2 * area / perimeter) identifies the
			// stroke-like components reliably even when the strokes of the
			// color have different widths (e.g. the dashes and fences which
			// share the black color with thinner boundary lines of a network).
			auto const thickness = std::max(comp.thickness, 0.5);
			auto const thin = thickness <= 2.5 * stroke_width;
			if (thin)
			{
				// Thin components are strokes when they are elongated, long
				// compared with their thickness (this includes outlines of
				// areas), or narrow without bulges; the remaining squat ones
				// are filled areas (e.g. buildings).
				auto const long_shape = comp.elongation >= 2.0
				                        || comp.length >= 6.0 * thickness
				                        || (comp.max_thickness <= 2.0 * stroke_width
				                            && comp.length >= 6.0 * std::max(comp.max_thickness, 1.0));
				stroke = long_shape;
				solid = !long_shape && comp.area >= 9;
			}
			else
			{
				// Thick components are filled areas; only tiny elongated
				// fragments are kept as strokes.
				stroke = comp.area < 9 && comp.elongation >= 2.0;
				solid = !stroke && comp.area >= 9;
			}
		}
		if (solid)
		{
			comp.kind = ComponentSolid;
			solid_pixels += comp.area;
		}
		else if (stroke)
		{
			comp.kind = ComponentLine;
			stroke_candidates.push_back(comp_start + k);
			line_pixels += comp.area;
		}
		else
		{
			comp.kind = ComponentNoise;
		}
	}
	
	// Detect regularly spaced parallel strokes (hatched areas).
	struct HatchCandidate
	{
		int component;
		double angle;
		double cx;
		double cy;
		double length;
		double width;
	};
	std::vector<HatchCandidate> candidates;
	for (auto const comp_index : stroke_candidates)
	{
		auto const& comp = components[std::size_t(comp_index)];
		if (comp.elongation >= 2.5 && comp.length >= 2.5 * std::max(comp.thickness, 0.5))
		{
			candidates.push_back({
				comp_index, comp.angle, comp.centroid_x, comp.centroid_y,
				comp.length, std::max(comp.thickness, 0.5)
			});
		}
	}
	
	if (candidates.size() >= 4 && !info.pattern_symbols.isEmpty())
	{
		std::vector<int> parent(candidates.size());
		for (std::size_t i = 0; i < parent.size(); ++i)
			parent[i] = int(i);
		auto findRoot = [&parent](int value) {
			while (parent[std::size_t(value)] != value)
			{
				parent[std::size_t(value)] = parent[std::size_t(parent[std::size_t(value)])];
				value = parent[std::size_t(value)];
			}
			return value;
		};
		auto unite = [&parent, &findRoot](int a, int b) {
			a = findRoot(a);
			b = findRoot(b);
			if (a != b)
				parent[std::size_t(b)] = a;
		};
		
		for (std::size_t a = 0; a < candidates.size(); ++a)
		{
			for (std::size_t b = a + 1; b < candidates.size(); ++b)
			{
				if (angleDifference(candidates[a].angle, candidates[b].angle) > 0.18)
					continue;
				auto const theta = 0.5 * (candidates[a].angle + candidates[b].angle);
				auto const nx = -std::sin(theta);
				auto const ny = std::cos(theta);
				auto const tx = std::cos(theta);
				auto const ty = std::sin(theta);
				auto const dx = candidates[b].cx - candidates[a].cx;
				auto const dy = candidates[b].cy - candidates[a].cy;
				auto const perpendicular = std::abs(dx * nx + dy * ny);
				auto const along = std::abs(dx * tx + dy * ty);
				auto const avg_width = 0.5 * (candidates[a].width + candidates[b].width);
				if (perpendicular <= 1.2 * avg_width)
					continue;
				if (perpendicular > std::max(12.0, 8.0 * avg_width))
					continue;
				if (along > 0.85 * (candidates[a].length + candidates[b].length) + 2.0)
					continue;
				unite(int(a), int(b));
			}
		}
		
		std::vector<std::vector<int>> groups(candidates.size());
		for (std::size_t i = 0; i < candidates.size(); ++i)
			groups[std::size_t(findRoot(int(i)))].push_back(int(i));
		
		QHash<const Symbol*, double> symbol_length;
		QHash<const Symbol*, double> symbol_score;
		for (auto const& group : groups)
		{
			if (group.size() < 4)
				continue;
			double sum_sin = 0.0, sum_cos = 0.0;
			for (auto const member : group)
			{
				sum_sin += std::sin(2.0 * candidates[std::size_t(member)].angle);
				sum_cos += std::cos(2.0 * candidates[std::size_t(member)].angle);
			}
			auto const angle = normalizeAngle(0.5 * std::atan2(sum_sin, sum_cos));
			double angle_deviation = 0.0;
			double total_length = 0.0;
			for (auto const member : group)
			{
				angle_deviation += angleDifference(angle, candidates[std::size_t(member)].angle);
				total_length += candidates[std::size_t(member)].length;
			}
			angle_deviation /= double(group.size());
			if (angle_deviation > 0.17 || total_length < 12.0)
				continue;
			
			std::vector<double> spacings;
			std::vector<double> widths;
			auto const nx = -std::sin(angle);
			auto const ny = std::cos(angle);
			for (auto const member : group)
			{
				auto const& current = candidates[std::size_t(member)];
				double nearest = std::numeric_limits<double>::max();
				for (auto const other : group)
				{
					if (other == member)
						continue;
					auto const& next = candidates[std::size_t(other)];
					auto const distance = std::abs((next.cx - current.cx) * nx + (next.cy - current.cy) * ny);
					if (distance > 1.0 * current.width && distance < nearest)
						nearest = distance;
				}
				if (nearest < std::numeric_limits<double>::max())
					spacings.push_back(nearest);
				widths.push_back(current.width);
			}
			if (spacings.size() < 3)
				continue;
			auto const spacing = simpleMedian(spacings);
			auto const width = simpleMedian(widths);
			if (spacing < 1.15 * width)
				continue;
			double mean_spacing = 0.0;
			for (auto const value : spacings)
				mean_spacing += value;
			mean_spacing /= double(spacings.size());
			double variance = 0.0;
			for (auto const value : spacings)
				variance += (value - mean_spacing) * (value - mean_spacing);
			variance /= double(spacings.size());
			auto const variation = mean_spacing > 0.0 ? std::sqrt(variance) / mean_spacing : 1.0;
			if (variation > 0.45)
				continue;
			
			const Symbol* best_symbol = nullptr;
			double best_score = std::numeric_limits<double>::max();
			for (auto const* symbol : info.pattern_symbols)
			{
				LinePatternInfo pattern;
				bool found = false;
				findLinePattern(symbol, entry.rgb, pattern, found);
				if (!found)
					continue;
				auto const score = patternMatchScore(angle, spacing, width, pattern, pixel_mm);
				if (score >= 0.0 && score < best_score)
				{
					best_score = score;
					best_symbol = symbol;
				}
			}
			if (!best_symbol)
				continue;
			
			HatchGroup hatch_group;
			hatch_group.color_index = color_index;
			hatch_group.spacing = spacing;
			hatch_group.stroke_width = width;
			hatch_group.angle = angle;
			auto const hatch_index = int(hatch_groups.size());
			hatch_groups.push_back(std::move(hatch_group));
			for (auto const member : group)
			{
				auto const component_index = candidates[std::size_t(member)].component;
				hatch_groups[std::size_t(hatch_index)].components.push_back(component_index);
				auto& comp = components[std::size_t(component_index)];
				comp.kind = ComponentHatch;
				comp.hatch_group = hatch_index;
				line_pixels -= comp.area;
				hatch_pixels += comp.area;
			}
			symbol_length[best_symbol] += total_length;
			symbol_score[best_symbol] += best_score;
		}
	
		const Symbol* best_hatch = nullptr;
		double best_length = 0.0;
		double best_avg_score = std::numeric_limits<double>::max();
		for (auto it = symbol_length.constBegin(); it != symbol_length.constEnd(); ++it)
		{
			auto const average_score = symbol_score.value(it.key()) / std::max(1.0, double(it.value()));
			if (it.value() > best_length + 1e-6
			    || (std::abs(it.value() - best_length) <= 1e-6 && average_score < best_avg_score))
			{
				best_length = it.value();
				best_avg_score = average_score;
				best_hatch = it.key();
			}
		}
		if (best_hatch)
		{
			info.hatch_like = !is_white;
			info.default_hatch_symbol = is_white ? nullptr : best_hatch;
			info.pattern_symbols.removeAll(best_hatch);
			info.pattern_symbols.prepend(best_hatch);
		}
		for (auto const& group : hatch_groups)
		{
			if (group.color_index == color_index)
			{
				info.hatch_spacing_mm = pixel_mm > 0.0 ? group.spacing * pixel_mm : 0.0;
				break;
			}
		}
	}
	
	// Line statistics.
	std::vector<std::pair<double, double>> line_widths;
	std::vector<double> dash_lengths;
	double total_line_length = 0.0;
	double solid_line_length = 0.0;
	for (auto const comp_index : stroke_candidates)
	{
		auto const& comp = components[std::size_t(comp_index)];
		if (comp.kind != ComponentLine)
			continue;
		auto const width = std::max(comp.thickness, 0.5);
		auto const length = std::max(comp.length, width);
		line_widths.push_back({ width, length });
		total_line_length += length;
		if (length > 8.0 * width)
			solid_line_length += length;
		else
			dash_lengths.push_back(std::max(length - width, width));
	}
	auto const measured_width_px = weightedMedian(line_widths);
	auto const measured_width_mm = pixel_mm > 0.0 ? measured_width_px * pixel_mm : 0.0;
	auto const solid_share = total_line_length > 0.0 ? solid_line_length / total_line_length : 1.0;
	auto const dash_length_px = simpleMedian(dash_lengths);
	if (has_area_symbol)
		stroke_width = measured_width_px;
	
	// Length of the dash-like strokes: short components whose thickness is
	// close to the typical width of the long strokes. This ignores dots,
	// ticks and other small components which share the color with the lines.
	std::vector<double> dash_like_lengths;
	if (stroke_width > 0.0)
	{
		for (auto const comp_index : stroke_candidates)
		{
			auto const& comp = components[std::size_t(comp_index)];
			if (comp.kind != ComponentLine)
				continue;
			auto const width = std::max(comp.thickness, 0.5);
			auto const length = std::max(comp.length, width);
			if (length > 8.0 * width || length < 2.0 * width)
				continue;
			if (width < 0.6 * stroke_width || width > 1.6 * stroke_width)
				continue;
			// The length estimate of a component includes its width: a dash of
			// length L and width w has 2*area/perimeter = L*w/(L+w) and
			// area/thickness = L+w. Subtract the width to measure the dash.
			dash_like_lengths.push_back(std::max(length - width, width));
		}
	}
	auto const dash_like_px = simpleMedian(dash_like_lengths);
	
	if (!is_white)
	{
		info.area_like = solid_pixels > 0;
		info.line_like = line_pixels > 0;
		if (!info.hatch_like)
			info.hatch_like = hatch_pixels > 0;
		
		// Rank area symbols.
		std::vector<std::pair<double, const Symbol*>> scored_areas;
		scored_areas.reserve(std::size_t(info.area_symbols.size()));
		for (auto const* symbol : info.area_symbols)
			scored_areas.push_back({ scoreAreaSymbol(symbol), symbol });
		std::stable_sort(scored_areas.begin(), scored_areas.end(), [](const std::pair<double, const Symbol*>& lhs,
		                                                              const std::pair<double, const Symbol*>& rhs) {
			return lhs.first < rhs.first;
		});
		info.area_symbols.clear();
		for (auto const& item : scored_areas)
			info.area_symbols.append(item.second);
		
		// Rank line symbols.
		std::vector<std::pair<double, const Symbol*>> scored_lines;
		scored_lines.reserve(std::size_t(info.line_symbols.size()));
		for (auto const* symbol : info.line_symbols)
		{
			auto const score = scoreLineSymbol(symbol, entry.rgb, measured_width_mm, solid_share,
			                                   dash_length_px, pixel_mm, info.line_like);
			scored_lines.push_back({ score, symbol });
		}
		std::stable_sort(scored_lines.begin(), scored_lines.end(), [](const std::pair<double, const Symbol*>& lhs,
		                                                              const std::pair<double, const Symbol*>& rhs) {
			return lhs.first < rhs.first;
		});
		info.line_symbols.clear();
		for (auto const& item : scored_lines)
			info.line_symbols.append(item.second);
		
		// A clear winner with a good match keeps its symbol; otherwise the
		// generic line symbol (501.1) is used if the symbol set provides it.
		constexpr double confident_score = 0.6;
		constexpr double confident_margin = 0.5;
		if (info.area_like && !info.area_symbols.isEmpty())
			info.default_area_symbol = info.area_symbols.first();
		if (info.line_like && !info.line_symbols.isEmpty())
		{
			auto const* best = info.line_symbols.first();
			auto const* fallback = genericLineSymbol(info.line_symbols);
			auto const use_fallback = [&]() {
				if (!fallback || best == fallback)
					return false;
				auto const best_score = scored_lines.front().first;
				auto const runner_up = scored_lines.size() > 1
					? scored_lines[1].first
					: std::numeric_limits<double>::max();
				return !(best_score <= confident_score && runner_up - best_score >= confident_margin);
			}();
			info.default_line_symbol = use_fallback ? fallback : best;
		}
		if (!info.hatch_like)
			info.default_hatch_symbol = nullptr;
		info.line_width_mm = measured_width_mm;
		info.line_stroke_width_mm = pixel_mm > 0.0 ? stroke_width * pixel_mm : 0.0;
		info.line_dash_length_mm = pixel_mm > 0.0 ? dash_like_px * pixel_mm : 0.0;
		info.line_solid_share = solid_share;
	}
}

void dilateBinary(std::vector<uchar>& mask, int width, int height, int radius)
{
	if (radius <= 0 || mask.empty())
		return;
	std::vector<uchar> horizontal(mask.size(), 0);
	for (int y = 0; y < height; ++y)
	{
		auto const row = std::size_t(y * width);
		for (int x = 0; x < width; ++x)
		{
			for (int k = std::max(0, x - radius); k <= std::min(width - 1, x + radius); ++k)
			{
				if (mask[row + std::size_t(k)])
				{
					horizontal[row + std::size_t(x)] = 1;
					break;
				}
			}
		}
	}
	for (int y = 0; y < height; ++y)
	{
		for (int x = 0; x < width; ++x)
		{
			uchar value = 0;
			for (int k = std::max(0, y - radius); k <= std::min(height - 1, y + radius); ++k)
			{
				if (horizontal[std::size_t(k * width + x)])
				{
					value = 1;
					break;
				}
			}
			mask[std::size_t(y * width + x)] = value;
		}
	}
}

void erodeBinary(std::vector<uchar>& mask, int width, int height, int radius)
{
	if (radius <= 0 || mask.empty())
		return;
	std::vector<uchar> horizontal(mask.size(), 0);
	for (int y = 0; y < height; ++y)
	{
		auto const row = std::size_t(y * width);
		for (int x = 0; x < width; ++x)
		{
			uchar value = 1;
			for (int k = std::max(0, x - radius); k <= std::min(width - 1, x + radius); ++k)
			{
				if (!mask[row + std::size_t(k)])
				{
					value = 0;
					break;
				}
			}
			horizontal[row + std::size_t(x)] = value;
		}
	}
	for (int y = 0; y < height; ++y)
	{
		for (int x = 0; x < width; ++x)
		{
			uchar value = 1;
			for (int k = std::max(0, y - radius); k <= std::min(height - 1, y + radius); ++k)
			{
				if (!horizontal[std::size_t(k * width + x)])
				{
					value = 0;
					break;
				}
			}
			mask[std::size_t(y * width + x)] = value;
		}
	}
}

}  // namespace


QImage RasterMapImporter::prepareImage(const QImage& image)
{
	if (image.isNull())
		return {};
	// Format_RGB32 is opaque already; returning a shared copy avoids copying
	// the pixels every time the prepared image is passed on.
	if (image.format() == QImage::Format_RGB32)
		return image;
	QImage normalized(image.size(), QImage::Format_RGB32);
	normalized.fill(Qt::white);
	QPainter painter(&normalized);
	painter.drawImage(0, 0, image);
	painter.end();
	return normalized;
}

QList<RasterMapImporter::PaletteColor> RasterMapImporter::paletteColors(const Map& map)
{
	std::vector<PaletteEntry> palette;
	buildPalette(map, palette);
	QList<PaletteColor> result;
	result.reserve(int(palette.size()));
	QHash<QRgb, int> index_by_rgb;
	for (int i = 0; i < int(palette.size()); ++i)
	{
		PaletteColor color;
		color.rgb = palette[std::size_t(i)].rgb;
		color.name = palette[std::size_t(i)].name;
		result.append(color);
		index_by_rgb.insert(color.rgb & 0xFFFFFFu, i);
	}
	
	// Choose a representative symbol for each color: the symbol with the lowest
	// number which uses the color as its dominant one.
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
	auto const number_less = [](const Symbol* lhs, const Symbol* rhs) {
		for (int i = 0; i < 3; ++i)
		{
			auto const lhs_number = lhs->getNumberComponent(i);
			auto const rhs_number = rhs->getNumberComponent(i);
			if (lhs_number != rhs_number)
				return lhs_number < rhs_number;
		}
		return false;
	};
	std::vector<const Symbol*> representatives(palette.size(), nullptr);
	for (int i = 0; i < map.getNumSymbols(); ++i)
	{
		auto const* symbol = map.getSymbol(i);
		if (!symbol || symbol->isHelperSymbol() || symbol->isHidden() || combined_parts.contains(symbol))
			continue;
		if (symbol->getNumberAsString().isEmpty())
			continue;
		auto const* color = symbol->guessDominantColor();
		if (!color)
			continue;
		auto const rgb = QColor(static_cast<const QColor&>(*color)).rgb() & 0xFFFFFFu;
		auto const found = index_by_rgb.constFind(rgb);
		if (found == index_by_rgb.constEnd())
			continue;
		auto& representative = representatives[std::size_t(found.value())];
		if (!representative || number_less(symbol, representative))
			representative = symbol;
	}
	for (int i = 0; i < int(palette.size()); ++i)
	{
		auto const* symbol = representatives[std::size_t(i)];
		if (!symbol)
			continue;
		result[i].symbol_code = symbol->getNumberAsString();
		result[i].symbol_name = symbol->getNumberAndPlainTextName();
	}
	return result;
}

namespace {

struct CuratedColorEntry
{
	const char* label;
	const char* title;
	const char* color_name;
	const char* color_name_alt;
	const char* symbol_code;
	const char* symbol_code_alt;
	/// Fixed color, or 0xFFFFFFFF to resolve the color by name or symbol.
	QRgb fixed_rgb;
	/// Screen color of the official IOF colour definitions, or 0xFFFFFFFF if unknown.
	QRgb official_rgb;
	/// Screen color derived from the CMYK values of the symbol set, or 0xFFFFFFFF if unknown.
	QRgb legacy_rgb;
};

// The colors of ISSprOM maps, in display order. The labels are the numbers
// of the symbols which are commonly associated with the colors. The alternate
// names and codes cover the different color tables of ISSprOM templates.
//
// The official colors are the sRGB values of the ISSprOM specification PDF
// ("IOF ISSprOM 2019-2 Revision 6"), which is the FOGRA39 conversion of the
// IOF printing colors and is used by the current symbol sets. The legacy
// colors are the naive conversions of the symbol set CMYK values, which older
// symbol sets and the rasters exported with them contain.
const CuratedColorEntry issprOM_reference_colors[] = {
	{ "Black",   "Black 100%",                              nullptr,                          nullptr,                                    nullptr,  nullptr,   0x000000u, 0x000000u, 0x000000u },
	{ "521",     "521 Building",                            "Black 50%",                      "Black 50% for large buildings and tramway", "521",   nullptr,   0xFFFFFFFFu, 0x9d9d9cu, 0x7f7f7fu },
	{ "214",     "214 Bare rock",                           "Black 35%",                      "Black 35% area symbols",                   "214",   nullptr,   0xFFFFFFFFu, 0xbcbcbcu, 0xa6a6a6u },

	{ "522",     "522 Canopy",                              "Black 20%",                      "Black 20% for canopy",                     "522",   nullptr,   0xFFFFFFFFu, 0xdadadau, 0xccccccu },
	{ "101",     "101 Contour",                             "Brown 100%",                     "Brown 100%",                               "101",   nullptr,   0xFFFFFFFFu, 0xd07500u, 0xd15c00u },
	{ "301",     "301 Uncrossable body of water",           "Blue 70%",                       "Blue 70% area symbols",                    "301.3", "301.4",   0xFFFFFFFFu, 0x0bbbefu, 0x4dffffu },
	{ "302",     "302 Crossable body of water",             "Blue 30%",                       "Blue 30% area symbols",                    "302.1", "302.2",   0xFFFFFFFFu, 0xbce4fau, 0xb2ffffu },
	{ "303",     "303 Water features",                      "Blue 100%",                      "Blue 100% area symbols",                   "303",   nullptr,   0xFFFFFFFFu, 0x009fe3u, 0x00ffffu },
	{ "401",     "401 Open land",                           "Yellow 100%",                    "Yellow 100% area symbols",                 "401",   nullptr,   0xFFFFFFFFu, 0xfcc246u, 0xffba36u },
	{ "403",     "403 Rough open land",                     "Yellow 50%",                     "Yellow 50% area symbols",                  "403",   nullptr,   0xFFFFFFFFu, 0xffe0a9u, 0xffdd9au },
	{ "406",     "406 Vegetation: slow running",            "Green 30%",                      "Green 30% area symbols",                   "406",   nullptr,   0xFFFFFFFFu, 0xd1e6cau, 0xc5ffb9u },
	{ "408",     "408 Vegetation: walk",                    "Green 60%",                      "Green 60% area symbols",                   "408",   nullptr,   0xFFFFFFFFu, 0x9bcb90u, 0x8bff74u },
	{ "410",     "410 Impassable vegetation",               "Green 100%",                     "Green 100% area symbols",                  "410",   nullptr,   0xFFFFFFFFu, 0x31aa47u, 0x3dff17u },
	{ "411",     "411 Uncrossable vegetation",              "Dark green",                     "Dark green area symbols",                  "411",   nullptr,   0xFFFFFFFFu, 0x00774au, 0x00b224u },
	{ "501.5",   "501.5 Paved area, light traffic",         "Lower brown 30%",                "Brown 30% for paved area",                 "501.5", "501.0",   0xFFFFFFFFu, 0xf4d5b4u, 0xf1c9a9u },
	{ "501.11",  "501.11 Paved area, heavy traffic",        "Lower brown 50%",                "Brown 50% for paved area",                 "501.11", "501.0.1", 0xFFFFFFFFu, 0xeab983u, 0xe8a774u },
	{ "520",     "520 Area that shall not be entered",      "Green 50%/Yellow 100%",          "Yellow 100% + Green 50%",                  "520",   nullptr,   0xFFFFFFFFu, 0xb1a61bu, 0x9eba1du },
	{ "714",     "714 Temporary construction or closed area", "Purple 50%",                   "Purple 50% area symbol",                   "714",   nullptr,   0xFFFFFFFFu, 0xd3a4ccu, 0xd293ffu },
	{ "White",   "White 100%",                              nullptr,                          nullptr,                                    nullptr,  nullptr,   0xFFFFFFu, 0xffffffu, 0xffffffu },
};

bool hasSymbolCode(const Map& map, const QString& code)
{
	for (int i = 0; i < map.getNumSymbols(); ++i)
	{
		auto const* symbol = map.getSymbol(i);
		if (symbol && symbol->getNumberAsString() == code)
			return true;
	}
	return false;
}

bool isIssprOM(const Map& map)
{
	return (hasSymbolCode(map, QStringLiteral("501.5")) || hasSymbolCode(map, QStringLiteral("501.0")))
	       && hasSymbolCode(map, QStringLiteral("714"));
}

}  // namespace


QList<RasterMapImporter::PaletteColor> RasterMapImporter::referencePalette(const Map& map)
{
	if (!isIssprOM(map))
		return paletteColors(map);
	
	std::vector<PaletteEntry> palette;
	buildPalette(map, palette);
	
	// Colors by name; the first palette entry provides the name of a color.
	QHash<QString, QRgb> colors_by_name;
	QHash<QRgb, QString> names_by_rgb;
	for (auto const& entry : palette)
	{
		auto const rgb = entry.rgb & 0xFFFFFFu;
		if (!names_by_rgb.contains(rgb))
			names_by_rgb.insert(rgb, entry.name);
		if (!entry.name.isEmpty())
			colors_by_name.insert(entry.name.toLower(), rgb);
	}
	
	// Dominant color of each symbol, for entries which cannot be resolved by color name.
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
	QHash<QString, QRgb> colors_by_symbol;
	for (int i = 0; i < map.getNumSymbols(); ++i)
	{
		auto const* symbol = map.getSymbol(i);
		if (!symbol || symbol->isHelperSymbol() || symbol->isHidden() || combined_parts.contains(symbol))
			continue;
		auto const code = symbol->getNumberAsString();
		if (code.isEmpty() || colors_by_symbol.contains(code))
			continue;
		auto const* color = symbol->guessDominantColor();
		if (!color)
			continue;
		colors_by_symbol.insert(code, QColor(static_cast<const QColor&>(*color)).rgb() & 0xFFFFFFu);
	}
	
	QList<PaletteColor> result;
	for (auto const& entry : issprOM_reference_colors)
	{
		auto rgb = entry.fixed_rgb;
		QString label = QString::fromLatin1(entry.label);
		QString title = QString::fromLatin1(entry.title);
		QString const symbol_code = entry.symbol_code ? QString::fromLatin1(entry.symbol_code) : QString();
		QString const symbol_code_alt = entry.symbol_code_alt ? QString::fromLatin1(entry.symbol_code_alt) : QString();
		if (!symbol_code_alt.isEmpty() && hasSymbolCode(map, symbol_code_alt) && !hasSymbolCode(map, symbol_code))
		{
			if (label == symbol_code)
			{
				label = symbol_code_alt;
				title.replace(0, int(symbol_code.size()), label);
			}
		}
		if (rgb == 0xFFFFFFFFu)
		{
			bool resolved = false;
			const char* const codes[] = { entry.symbol_code, entry.symbol_code_alt };
			const char* const names[] = { entry.color_name, entry.color_name_alt };
			// A main symbol (e.g. 521 Building) defines the color by itself: it
			// may use another color of the template than the curated color name
			// suggests (buildings of the older ISSprOM template are filled with
			// "Black 60%"). Fill parts and other sub-symbols (codes with a
			// sub-number) are resolved by the curated color name instead, since
			// their color is only a part of the combined symbol.
			for (auto const* code : codes)
			{
				if (resolved || !code)
					continue;
				QString const code_string = QString::fromLatin1(code);
				if (code_string.contains(QLatin1Char('.')))
					continue;
				auto const found = colors_by_symbol.constFind(code_string);
				if (found != colors_by_symbol.constEnd())
				{
					rgb = found.value();
					resolved = true;
				}
			}
			for (auto const* name : names)
			{
				if (resolved || !name)
					continue;
				auto const found = colors_by_name.constFind(QString::fromLatin1(name).toLower());
				if (found != colors_by_name.constEnd())
				{
					rgb = found.value();
					resolved = true;
				}
			}
			for (auto const* code : codes)
			{
				if (resolved || !code)
					continue;
				auto const found = colors_by_symbol.constFind(QString::fromLatin1(code));
				if (found != colors_by_symbol.constEnd())
				{
					rgb = found.value();
					resolved = true;
				}
			}
			for (auto const* name : names)
			{
				if (resolved || !name)
					continue;
				QString const name_query = QString::fromLatin1(name).toLower();
				QString best_name;
				QRgb best_rgb = 0;
				for (auto it = colors_by_name.constBegin(); it != colors_by_name.constEnd(); ++it)
				{
					if (!it.key().contains(name_query))
						continue;
					if (best_name.isEmpty() || it.key().size() < best_name.size()
					    || (it.key().size() == best_name.size() && it.key() < best_name))
					{
						best_name = it.key();
						best_rgb = it.value();
					}
				}
				if (!best_name.isEmpty())
				{
					rgb = best_rgb;
					resolved = true;
				}
			}
			if (!resolved)
				continue;
		}
		
		PaletteColor color;
		color.rgb = rgb & 0xFFFFFFu;
		color.name = names_by_rgb.value(color.rgb);
		color.symbol_code = label;
		color.symbol_name = title;
		color.official_rgb = entry.official_rgb;
		color.legacy_rgb = entry.legacy_rgb;
		result.append(color);
	}
	return result;
}

QList<RasterMapImporter::ColorReference> RasterMapImporter::suggestReferences(
    const QImage& image, const Map& map, bool remove_north_lines, const ProgressCallback& progress)
{
	QList<ColorReference> result;
	auto prepared = prepareImage(image);
	if (prepared.isNull())
		return result;
	if (remove_north_lines)
		removeNorthLines(prepared);
	auto const width = prepared.width();
	auto const height = prepared.height();
	
	std::vector<PaletteEntry> palette;
	buildPalette(map, palette);
	if (palette.empty())
		return result;
	QSet<QRgb> offered_colors;
	for (auto const& color : referencePalette(map))
		offered_colors.insert(color.rgb & 0xFFFFFFu);
	std::vector<ReferenceEntry> references;
	buildReferences(palette, alternativePaletteColors(map), {}, references);
	auto const lookup = buildColorLookup(references);
	
	ProgressReporter reporter(progress);
	auto const classifying_message = progressMessage("Classifying image pixels...");
	auto const cleanup_message = progressMessage("Cleaning up color edges...");
	auto const collecting_message = progressMessage("Collecting reference colors...");
	reporter.report(0.0, classifying_message);
	std::vector<int> pixel_classes;
	classifyPixels(prepared, lookup, pixel_classes, [&reporter, &classifying_message](double fraction) {
		reporter.report(0.4 * fraction, classifying_message);
	});
	reporter.report(0.4, cleanup_message);
	std::vector<int> pixel_counts;
	quantizeColors(prepared, lookup, int(palette.size()), pixel_classes, pixel_counts,
	               [&reporter, &cleanup_message](double fraction) {
		reporter.report(0.4 + 0.5 * fraction, cleanup_message);
	});
	
	reporter.report(0.9, collecting_message);
	// Collect the actual image colors which were kept as their own palette
	// color (in tolerance, not reassigned to a neighbor).
	std::vector<QHash<QRgb, int>> samples(palette.size());
	for (int y = 0; y < height; ++y)
	{
		auto const* line = reinterpret_cast<const QRgb*>(prepared.constScanLine(y));
		auto const* row = pixel_classes.data() + std::size_t(y) * std::size_t(width);
		for (int x = 0; x < width; ++x)
		{
			auto const color_class = row[x];
			if (color_class < 0)
				continue;
			auto const bin = std::size_t(pixelBin(line[x]));
			if (!lookup.in_tolerance[bin])
				continue;
			auto const reference = int(lookup.best[bin]);
			if (reference < 0 || int(lookup.reference_class[std::size_t(reference)]) != color_class)
				continue;
			++samples[std::size_t(color_class)][line[x] & 0xFFFFFFu];
		}
	}
	
	for (std::size_t i = 0; i < palette.size(); ++i)
	{
		if (!offered_colors.contains(palette[i].rgb & 0xFFFFFFu))
			continue;
		auto const& histogram = samples[i];
		if (histogram.isEmpty())
			continue;
		QList<QPair<int, QRgb>> colors;
		colors.reserve(histogram.size());
		for (auto it = histogram.constBegin(); it != histogram.constEnd(); ++it)
			colors.append({ it.value(), it.key() });
		std::sort(colors.begin(), colors.end(), [](const QPair<int, QRgb>& lhs, const QPair<int, QRgb>& rhs) {
			return lhs.first > rhs.first;
		});
		auto const top_count = colors.front().first;
		for (int k = 0; k < colors.size() && k < 4; ++k)
		{
			if (colors[k].first * 4 < top_count)
				break;
			ColorReference reference;
			reference.sample = colors[k].second;
			reference.palette_color = palette[i].rgb;
			result.append(reference);
		}
	}
	reporter.report(1.0, progressMessage("Analysis finished"));
	return result;
}

QList<int> RasterMapImporter::referenceMatchCounts(const QHash<QRgb, int>& color_counts,
                                                   const QList<PaletteColor>& palette,
                                                   const QList<ColorReference>& references,
                                                   QList<QPair<QRgb, int>>* unmatched)
{
	QList<int> counts;
	counts.reserve(palette.size());
	for (int i = 0; i < palette.size(); ++i)
		counts.append(0);
	if (unmatched)
		unmatched->clear();
	if (color_counts.isEmpty() || palette.isEmpty())
		return counts;
	
	QHash<QRgb, int> palette_index_by_rgb;
	for (int i = 0; i < palette.size(); ++i)
		palette_index_by_rgb.insert(palette[i].rgb & 0xFFFFFFu, i);
	
	struct ReferenceInfo
	{
		QRgb rgb;
		LabColor lab;
		int palette_index;
	};
	QVector<ReferenceInfo> infos;
	for (auto const& reference : references)
	{
		auto const palette_color = reference.palette_color & 0xFFFFFFu;
		auto const found = palette_index_by_rgb.constFind(palette_color);
		if (found == palette_index_by_rgb.constEnd())
			continue;
		auto const sample = reference.sample & 0xFFFFFFu;
		infos.append({ sample, rgbToLab(sample), found.value() });
	}
	if (infos.isEmpty())
		return counts;
	
	QList<QPair<QRgb, int>> unmatched_colors;
	for (auto it = color_counts.constBegin(); it != color_counts.constEnd(); ++it)
	{
		auto const rgb = it.key() & 0xFFFFFFu;
		auto const count = it.value();
		auto const lab = rgbToLab(rgb);
		double best_distance = std::numeric_limits<double>::max();
		int best_reference = -1;
		for (int i = 0; i < infos.size(); ++i)
		{
			auto const distance = labDistanceSquared(lab, infos[i].lab);
			if (distance < best_distance)
			{
				best_distance = distance;
				best_reference = i;
			}
		}
		if (best_reference >= 0 && std::sqrt(best_distance) <= lookup_max_distance)
		{
			counts[infos[best_reference].palette_index] += count;
			continue;
		}
		if (!unmatched)
			continue;
		// Blends of two reference colors (antialiased edges, overprint) are not
		// reported as unmatched colors.
		auto blended = false;
		for (int i = 0; i < infos.size() && !blended; ++i)
		{
			for (int j = i + 1; j < infos.size(); ++j)
			{
				int residual = 0;
				auto const t = blendWeight(rgb, infos[i].rgb, infos[j].rgb, residual);
				if (residual <= 4 && t >= 0.15 && t <= 0.85)
				{
					blended = true;
					break;
				}
			}
		}
		if (!blended)
			unmatched_colors.append({ rgb, count });
	}
	if (unmatched)
	{
		std::sort(unmatched_colors.begin(), unmatched_colors.end(),
		          [](const QPair<QRgb, int>& lhs, const QPair<QRgb, int>& rhs) {
			return lhs.second > rhs.second;
		});
		*unmatched = unmatched_colors;
	}
	return counts;
}


RasterMapImporter::NorthLineRemoval RasterMapImporter::removeNorthLines(QImage& image)
{
	NorthLineRemoval result;
	if (image.isNull())
		return result;
	if (image.format() != QImage::Format_RGB32)
		image = image.convertToFormat(QImage::Format_RGB32);
	auto const width = image.width();
	auto const height = image.height();
	if (width < 16 || height < 16)
		return result;
	
	std::vector<uchar> blue_mask;
	std::vector<uchar> dark_mask;
	buildNorthLineMasks(image, blue_mask, dark_mask);
	
	auto const remove_category = [&](std::vector<uchar>& mask, bool blue_category) {
		auto candidates = findNorthLineCandidates(mask, width, height);
		auto const sequence = findNorthLineSequence(candidates, width, height, blue_category);
		if (sequence.members.empty())
			return;
		auto const model = estimateLineColorModel(image, mask, candidates, sequence);
		for (auto const index : sequence.members)
		{
			fillNorthLine(mask, image, candidates[index], model);
			++result.lines;
		}
	};
	remove_category(blue_mask, true);
	remove_category(dark_mask, false);
	
	result.arrows = removeNorthArrowMarkers(image);
	return result;
}


class RasterMapImporter::Private
{
public:
	QImage image;
	double dpi = 0.0;
	double pixel_mm = 0.0;
	std::vector<PaletteEntry> palette;
	std::vector<int> pixel_classes;
	std::vector<int> pixel_counts;
	std::vector<int> pixel_components;
	std::vector<ComponentStats> components;
	std::vector<HatchGroup> hatch_groups;
	std::vector<ColorInfo> palette_colors;
	QList<ColorInfo> colors;
};


RasterMapImporter::RasterMapImporter(const QImage& image, const Map& map, double dpi,
                                     const ProgressCallback& progress, bool remove_north_lines,
                                     const QList<ColorReference>& references)
: d(new Private)
{
	auto const preparing_message = progressMessage("Preparing image...");
	auto const removing_lines_message = progressMessage("Removing magnetic north lines...");
	auto const palette_message = progressMessage("Building color palette...");
	auto const classifying_message = progressMessage("Classifying image pixels...");
	auto const cleanup_message = progressMessage("Cleaning up color edges...");
	auto const analyzing_message = progressMessage("Analyzing colors...");
	
	ProgressReporter reporter(progress);
	reporter.report(0.0, preparing_message);
	d->image = prepareImage(image);
	if (remove_north_lines && !d->image.isNull())
	{
		reporter.report(0.01, removing_lines_message);
		removeNorthLines(d->image);
	}
	auto const width = d->image.width();
	auto const height = d->image.height();
	d->dpi = dpi > 0.0 && std::isfinite(dpi) ? dpi : 0.0;
	d->pixel_mm = d->dpi > 0.0 ? 25.4 / d->dpi : 0.0;
	
	reporter.report(0.02, palette_message);
	buildPalette(map, d->palette);
	d->palette_colors.assign(d->palette.size(), ColorInfo{});
	std::vector<ReferenceEntry> reference_entries;
	buildReferences(d->palette, alternativePaletteColors(map), references, reference_entries);
	auto const lookup = buildColorLookup(reference_entries);
	reporter.report(0.05, classifying_message);
	classifyPixels(d->image, lookup, d->pixel_classes,
	               [&reporter, &classifying_message](double fraction) {
		reporter.report(0.05 + 0.25 * fraction, classifying_message);
	});
	reporter.report(0.30, cleanup_message);
	quantizeColors(d->image, lookup, int(d->palette.size()), d->pixel_classes, d->pixel_counts,
	               [&reporter, &cleanup_message](double fraction) {
		reporter.report(0.30 + 0.20 * fraction, cleanup_message);
	});
	
	auto const total_pixels = qint64(width) * qint64(height);
	auto const min_pixels = std::max<qint64>(16, total_pixels / 20000);
	auto const color_count = std::max<std::size_t>(1, d->palette.size());
	
	d->pixel_components.assign(std::size_t(width * height), -1);
	d->components.clear();
	d->hatch_groups.clear();
	
	std::vector<float> dt;
	for (std::size_t i = 0; i < d->palette.size(); ++i)
	{
		auto const base = 0.50 + 0.48 * double(i) / double(color_count);
		reporter.report(base, analyzing_message);
		
		auto const count = d->pixel_counts[i];
		if (count < min_pixels)
			continue;
		
		computeDistanceTransform(d->pixel_classes, width, height, int(i), dt);
		auto const comp_start = int(d->components.size());
		labelComponents(int(i), width, height, d->pixel_classes, dt, d->pixel_components,
		                d->components, 3);
		auto const comp_count = int(d->components.size()) - comp_start;
		
		reporter.report(base + 0.24 / double(color_count), analyzing_message);
		analyzeColor(int(i), d->palette[i], int(count), d->pixel_mm,
		             comp_start, comp_count, d->components, d->hatch_groups,
		             d->palette_colors[i]);
	}
	
	for (std::size_t i = 0; i < d->palette.size(); ++i)
	{
		if (d->pixel_counts[i] >= min_pixels)
			d->colors.append(d->palette_colors[i]);
	}
	std::sort(d->colors.begin(), d->colors.end(), [](const ColorInfo& lhs, const ColorInfo& rhs) {
		return lhs.pixel_count > rhs.pixel_count;
	});
	reporter.report(1.0, progressMessage("Analysis finished"));
}

RasterMapImporter::~RasterMapImporter()
{
	delete d;
}

const QList<RasterMapImporter::ColorInfo>& RasterMapImporter::colors() const
{
	return d->colors;
}

#ifdef WITH_COVE
namespace {

/**
 * Maximum length (in paper millimeters) of a branch from a junction to a free
 * end which is removed as a decoration when the line symbol does not describe
 * its decorations: the thinning artifacts of thick strokes, the ticks of
 * fence symbols and point symbols placed on lines (e.g. benches on the edge
 * of a paved area).
 */
constexpr double line_decoration_spur_mm = 1.0;

double medianValue(std::vector<double> values)
{
	if (values.empty())
		return 0.0;
	std::sort(values.begin(), values.end());
	auto const count = values.size();
	return count % 2 ? values[count / 2] : 0.5 * (values[count / 2 - 1] + values[count / 2]);
}

/**
 * Detects the dash pattern of dashed strokes from traced skeleton fragments.
 *
 * The dashes of a dashed line are short open fragments which face each other
 * across a small gap and have equal lengths. Pairs of mutual best facing
 * fragments define the typical dash length and the typical gap (both in
 * pixels). Returns false if no consistent pattern is found.
 */
bool detectDashPattern(const std::vector<SkeletonFragment>& fragments,
                       double pixel_mm, double min_length, double stroke_width,
                       double& dash_length, double& gap)
{
	// The longest dashes of the common orienteering symbol sets are 4.5 mm.
	double const max_search = pixel_mm > 0.0 ? 5.5 / pixel_mm : std::max(30.0, 20.0 * stroke_width);
	auto const count = fragments.size();
	std::vector<double> lengths(count, 0.0);
	for (std::size_t fi = 0; fi < count; ++fi)
		lengths[fi] = polylineLength(fragments[fi].points, fragments[fi].closed);
	
	struct End
	{
		std::size_t fragment;
		QPointF point;
		QPointF direction;
	};
	std::vector<End> ends;
	for (std::size_t fi = 0; fi < count; ++fi)
	{
		auto const& fragment = fragments[fi];
		if (fragment.closed || fragment.points.size() < 2 || !fragment.start_free || !fragment.end_free)
			continue;
		if (lengths[fi] < std::max(min_length, 2.0 * stroke_width) || lengths[fi] > max_search)
			continue;
		auto const size = fragment.points.size();
		auto const span = std::min<std::size_t>(size - 1, 5);
		ends.push_back({ fi, fragment.points.front(), fragment.points.front() - fragment.points[span] });
		ends.push_back({ fi, fragment.points.back(), fragment.points.back() - fragment.points[size - 1 - span] });
	}
	auto const end_count = ends.size();
	if (end_count < 4)
		return false;
	
	auto const cell_size = std::max(1.0, max_search);
	auto const cellKey = [](int cx, int cy) -> quint64 {
		return (quint64(quint32(cx)) << 32) | quint32(cy);
	};
	QHash<quint64, std::vector<int>> grid;
	for (int i = 0; i < int(end_count); ++i)
	{
		grid[cellKey(int(std::floor(ends[std::size_t(i)].point.x() / cell_size)),
		             int(std::floor(ends[std::size_t(i)].point.y() / cell_size)))].push_back(i);
	}
	
	constexpr double min_alignment = 0.8;
	std::vector<int> best(end_count, -1);
	std::vector<double> best_distance(end_count, std::numeric_limits<double>::max());
	for (int i = 0; i < int(end_count); ++i)
	{
		auto const& a = ends[std::size_t(i)];
		auto const a_length = std::hypot(a.direction.x(), a.direction.y());
		if (a_length <= 0.0)
			continue;
		auto const a_stroke = lengths[a.fragment];
		int const min_cx = int(std::floor((a.point.x() - max_search) / cell_size));
		int const max_cx = int(std::floor((a.point.x() + max_search) / cell_size));
		int const min_cy = int(std::floor((a.point.y() - max_search) / cell_size));
		int const max_cy = int(std::floor((a.point.y() + max_search) / cell_size));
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
					if (distance < 1.0 || distance > max_search || distance >= best_distance[std::size_t(i)])
						continue;
					auto const b_length = std::hypot(b.direction.x(), b.direction.y());
					if (b_length <= 0.0)
						continue;
					auto const vx = dx / distance;
					auto const vy = dy / distance;
					if ((vx * a.direction.x() + vy * a.direction.y()) / a_length < min_alignment)
						continue;
					if ((vx * b.direction.x() + vy * b.direction.y()) / b_length > -min_alignment)
						continue;
					if ((a.direction.x() * b.direction.x() + a.direction.y() * b.direction.y())
					    / (a_length * b_length) > -min_alignment)
						continue;
					// The dashes of one line symbol have equal lengths, and the
					// gap is not much larger than the dashes (it equals the dash
					// length in symbols with equal dashes and breaks).
					auto const b_stroke = lengths[b.fragment];
					if (std::max(a_stroke, b_stroke) > 1.6 * std::min(a_stroke, b_stroke))
						continue;
					if (distance > 1.3 * std::min(a_stroke, b_stroke))
						continue;
					best[std::size_t(i)] = j;
					best_distance[std::size_t(i)] = distance;
				}
			}
		}
	}
	
	std::vector<double> dash_lengths;
	std::vector<double> gaps;
	for (int i = 0; i < int(end_count); ++i)
	{
		auto const j = best[std::size_t(i)];
		if (j < 0 || best[std::size_t(j)] != i)
			continue;
		dash_lengths.push_back(lengths[ends[std::size_t(i)].fragment]);
		gaps.push_back(best_distance[std::size_t(i)]);
	}
	if (dash_lengths.size() < 4)
		return false;
	dash_length = medianValue(dash_lengths);
	gap = medianValue(gaps);
	return dash_length > 0.0 && gap > 0.0;
}

/// Confidence of the line symbol choice of a cluster: a clear winner within
/// the score threshold is used, otherwise the generic line symbol (if the
/// color has it) is safer than a wrong guess. The score includes the symbol
/// priors (e.g. 0.6 for the man-made symbols of dark colors), so the
/// threshold leaves room for small measurement differences of the raster.
constexpr double confident_line_score = 1.2;
constexpr double confident_line_margin = 0.5;

/// A branch of the skeleton between a junction and a free end: a thinning
/// artifact or the tick of a decorated line symbol (e.g. a fence).
struct SkeletonSpur
{
	QPointF junction;
	double length = 0.0;
};

std::vector<SkeletonSpur> findSkeletonSpurs(const std::vector<SkeletonFragment>& fragments,
                                            double max_length)
{
	std::vector<SkeletonSpur> spurs;
	for (auto const& fragment : fragments)
	{
		if (fragment.closed || fragment.points.size() < 2 || fragment.start_free == fragment.end_free)
			continue;
		auto const length = polylineLength(fragment.points, false);
		if (length <= 0.0 || length > max_length)
			continue;
		spurs.push_back({ fragment.start_free ? fragment.points.back() : fragment.points.front(), length });
	}
	return spurs;
}

/// Measures the stroke width of a skeleton fragment on the distance transform
/// of the stroke mask.
double skeletonFragmentWidth(const SkeletonFragment& fragment,
                             const std::vector<float>& dt, int width, int height)
{
	std::vector<double> samples;
	samples.reserve(fragment.points.size());
	for (auto const& point : fragment.points)
	{
		auto const x = int(std::floor(point.x()));
		auto const y = int(std::floor(point.y()));
		if (x < 0 || x >= width || y < 0 || y >= height)
			continue;
		auto const value = dt[std::size_t(y * width + x)];
		samples.push_back(std::max(1.0, 2.0 * value - 1.0));
	}
	return medianValue(std::move(samples));
}

std::vector<double> fragmentArcLengths(const SkeletonFragment& fragment)
{
	std::vector<double> arc(fragment.points.size(), 0.0);
	for (std::size_t i = 1; i < fragment.points.size(); ++i)
	{
		auto const dx = fragment.points[i].x() - fragment.points[i - 1].x();
		auto const dy = fragment.points[i].y() - fragment.points[i - 1].y();
		arc[i] = arc[i - 1] + std::hypot(dx, dy);
	}
	return arc;
}

struct LineFragmentFeature
{
	SkeletonFragment fragment;
	std::vector<double> arc;
	double length = 0.0;
	double width = 1.0;
	bool decorated = false;
	double decoration_period = 0.0;
	double decoration_length = 0.0;
};

struct LineFragmentCluster
{
	std::vector<int> members;
	bool dash = false;
	bool decorated = false;
	double width_px = 1.0;
	double solid_share = 1.0;
	double dash_length_px = 0.0;
	double gap_px = 0.0;
	double decoration_period_px = 0.0;
	double decoration_length_px = 0.0;
	double center_log_width = 0.0;
	double center_weight = 0.0;
	const Symbol* symbol = nullptr;
	bool confident = false;
};

/// Scores a line symbol against the features of a cluster of fragments.
double scoreLineCluster(const Symbol* symbol, QRgb color,
                        const LineFragmentCluster& cluster, double pixel_mm)
{
	auto const measured_width_mm = pixel_mm > 0.0 ? cluster.width_px * pixel_mm : 0.0;
	auto score = scoreLineSymbol(symbol, color, measured_width_mm, cluster.solid_share,
	                             cluster.dash_length_px, pixel_mm, true);
	auto const spec = lineSymbolSpec(symbol);
	constexpr double max_mismatch = 1.5;
	if (cluster.decorated)
	{
		if (spec.decorated)
		{
			// The cluster has decorations: undo the general decoration penalty.
			score -= 0.4;
			if (spec.period_mm > 0.0 && pixel_mm > 0.0 && cluster.decoration_period_px > 0.0)
			{
				auto const measured_period = cluster.decoration_period_px * pixel_mm;
				score += std::min(max_mismatch, std::abs(std::log(measured_period / spec.period_mm)));
			}
			// Symbols which draw several marks per spot have a denser pattern
			// than the measured one.
			if (spec.mid_symbols_per_spot > 1 && spec.mid_symbol_distance_mm > 0.0
			    && spec.mid_symbol_distance_mm < 0.5 * spec.period_mm)
				score += 0.8;
		}
		else
			score += 0.8;
	}
	else if (cluster.dash_length_px > 0.0 && cluster.solid_share < 0.35)
	{
		if (spec.dashed && spec.break_mm > 0.0 && pixel_mm > 0.0 && cluster.gap_px > 0.0)
		{
			// The skeleton ends of the dashes are shortened by about half the
			// stroke width on each side, so the measured gap contains the width.
			auto const measured_break = std::max(cluster.gap_px - cluster.width_px, 0.5);
			auto const expected_break_px = spec.break_mm / pixel_mm;
			score += std::min(max_mismatch, std::abs(std::log((measured_break + 1.0) / (expected_break_px + 1.0))));
		}
	}
	return score;
}

}  // namespace
#endif  // WITH_COVE

int RasterMapImporter::createObjects(Map& map, const Template& templ,
                                     const QList<ColorMapping>& mappings,
                                     const ProgressCallback& progress) const
{
#ifdef WITH_COVE
	auto const areas_message = progressMessage("Tracing areas...");
	auto const patterns_message = progressMessage("Tracing hatched areas...");
	auto const lines_message = progressMessage("Tracing lines...");
	auto const finishing_message = progressMessage("Finishing map objects...");
	
	ProgressReporter reporter(progress);
	reporter.report(0.0, areas_message);
	
	QHash<QRgb, const Symbol*> area_by_color;
	QHash<QRgb, const Symbol*> line_by_color;
	QHash<QRgb, const Symbol*> hatch_by_color;
	for (auto const& mapping : mappings)
	{
		auto const rgb = mapping.color & 0xFFFFFFu;
		if (mapping.area_symbol && isAreaLikeSymbol(mapping.area_symbol))
			area_by_color.insert(rgb, mapping.area_symbol);
		if (mapping.line_symbol && isLineLikeSymbol(mapping.line_symbol))
			line_by_color.insert(rgb, mapping.line_symbol);
		if (mapping.hatch_symbol && isAreaLikeSymbol(mapping.hatch_symbol))
			hatch_by_color.insert(rgb, mapping.hatch_symbol);
	}
	if ((area_by_color.isEmpty() && line_by_color.isEmpty() && hatch_by_color.isEmpty())
	    || d->image.isNull())
	{
		reporter.report(1.0, finishing_message);
		return 0;
	}
	
	std::vector<Object*> created_objects;
	auto const width = d->image.width();
	auto const height = d->image.height();
	auto const pixel_count = std::size_t(width * height);
	auto const transformCorner = [&templ, width, height](const QPointF& point) {
		return MapCoord(templ.templateToMap(QPointF(point.x() - 0.5 * width, point.y() - 0.5 * height)));
	};
	
	auto const registerObject = [&map, &created_objects](PathObject* object) {
		object->setTag(QStringLiteral("generator"), QStringLiteral("raster_import"));
		map.addObject(object);
		created_objects.push_back(object);
	};
	
	auto addAreaObjects = [&](const Symbol* symbol, const std::vector<uchar>& mask,
	                          double progress_base, double progress_share,
	                          const QString& message) {
		constexpr double min_area = 10.0;
		auto const loops = traceBoundaryLoops(mask, width, height, min_area,
		                                      [&reporter, progress_base, progress_share, &message](double fraction) {
			reporter.report(progress_base + progress_share * fraction, message);
		});
		if (loops.empty())
			return;
		
		std::vector<int> outer_indices;
		std::vector<int> hole_indices;
		for (std::size_t loop_index = 0; loop_index < loops.size(); ++loop_index)
		{
			if (loops[loop_index].area > 0.0)
				outer_indices.push_back(int(loop_index));
			else
				hole_indices.push_back(int(loop_index));
		}
		std::vector<std::vector<int>> holes_for_outer(outer_indices.size());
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
				holes_for_outer[std::size_t(best_outer)].push_back(hole_index);
		}
		
		for (std::size_t oi = 0; oi < outer_indices.size(); ++oi)
		{
			auto const& outer_loop = loops[std::size_t(outer_indices[oi])];
			auto const& holes = holes_for_outer[oi];
			MapCoordVector coords;
			auto appendClosedPart = [&coords, &outer_loop, &loops, &transformCorner](int hole_index, bool more_parts_follow) {
				auto const& points = hole_index >= 0 ? loops[std::size_t(hole_index)].points : outer_loop.points;
				if (points.size() < 3)
					return;
				auto const first_index = coords.size();
				for (auto const& point : points)
					coords.push_back(transformCorner(point));
				auto closing = coords[first_index];
				closing.setClosePoint(true);
				closing.setHolePoint(more_parts_follow);
				coords.push_back(closing);
			};
			appendClosedPart(-1, !holes.empty());
			if (coords.empty())
				continue;
			for (std::size_t hi = 0; hi < holes.size(); ++hi)
				appendClosedPart(holes[hi], hi + 1 < holes.size());
			
			auto* object = new PathObject(symbol, std::move(coords));
			object->closeAllParts();
			registerObject(object);
		}
	};
	
	auto addLineObjects = [&](const QList<const Symbol*>& candidate_symbols,
	                          const std::vector<uchar>& mask,
	                          QRgb color_rgb,
	                          double progress_base, double progress_share,
	                          const QString& message) {
		if (candidate_symbols.isEmpty() || mask.empty())
			return;
		auto const template_scale = std::max(std::abs(templ.getTemplateScaleX()),
		                                     std::abs(templ.getTemplateScaleY()));
		auto const pixel_mm = template_scale > 0.0 ? template_scale : d->pixel_mm;
		
		std::vector<uchar> skeleton;
		if (!skeletonize(mask, width, height, skeleton,
		                 [&reporter, progress_base, progress_share, &message](double fraction) {
			reporter.report(progress_base + progress_share * 0.25 * fraction, message);
		}))
			return;
		reporter.report(progress_base + progress_share * 0.25, message);
		
		// Measure the decoration ticks before pruning: they identify the
		// decorated line symbols of the color (e.g. fences). Pruning removes
		// the thinning artifacts and the decorations, so that the main
		// strokes are joined across them.
		auto const spur_length = pixel_mm > 0.0
		                         ? std::max(line_decoration_spur_mm / pixel_mm, 8.0)
		                         : 8.0;
		auto const raw_fragments = traceSkeleton(skeleton, width, height, 0.0, 0.0);
		auto const spurs = findSkeletonSpurs(raw_fragments, spur_length);
		pruneSkeletonSpurs(skeleton, width, height, spur_length);
		reporter.report(progress_base + progress_share * 0.35, message);
		
		// Each branch of the skeleton becomes a separate line object: the
		// cartographer can join the parts afterwards if wanted.
		auto fragments = traceSkeleton(skeleton, width, height, 0.0, 0.0);
		skeleton.clear();
		skeleton.shrink_to_fit();
		
		std::vector<float> dt;
		computeDistanceTransform(mask, width, height, dt);
		std::vector<LineFragmentFeature> features;
		features.reserve(fragments.size());
		for (auto& fragment : fragments)
		{
			if (fragment.points.size() < 2)
				continue;
			LineFragmentFeature feature;
			feature.fragment = std::move(fragment);
			feature.arc = fragmentArcLengths(feature.fragment);
			feature.length = feature.arc.empty() ? 0.0 : feature.arc.back();
			if (feature.fragment.closed && !feature.arc.empty())
			{
				auto const& front = feature.fragment.points.front();
				auto const& back = feature.fragment.points.back();
				feature.length += std::hypot(front.x() - back.x(), front.y() - back.y());
			}
			feature.width = skeletonFragmentWidth(feature.fragment, dt, width, height);
			features.push_back(std::move(feature));
		}
		dt.clear();
		dt.shrink_to_fit();
		if (features.empty())
			return;
		
		if (!spurs.empty())
		{
			// Attach each decoration tick to the nearest main line.
			constexpr double attach_radius = 1.75;
			constexpr double attach_cell = 4.0;
			auto const cellKey = [](int cx, int cy) -> quint64 {
				return (quint64(quint32(cx)) << 32) | quint32(cy);
			};
			QHash<quint64, std::vector<std::pair<int, int>>> grid;
			for (int fi = 0; fi < int(features.size()); ++fi)
			{
				auto const& points = features[std::size_t(fi)].fragment.points;
				for (int pi = 0; pi < int(points.size()); ++pi)
				{
					grid[cellKey(int(std::floor(points[std::size_t(pi)].x() / attach_cell)),
					             int(std::floor(points[std::size_t(pi)].y() / attach_cell)))]
					    .emplace_back(fi, pi);
				}
			}
			std::vector<std::vector<std::pair<double, double>>> attachments(features.size());
			for (auto const& spur : spurs)
			{
				int best_fragment = -1;
				int best_point = -1;
				double best_distance = attach_radius;
				auto const cx = int(std::floor(spur.junction.x() / attach_cell));
				auto const cy = int(std::floor(spur.junction.y() / attach_cell));
				for (int dy = -1; dy <= 1; ++dy)
				{
					for (int dx = -1; dx <= 1; ++dx)
					{
						auto const found = grid.constFind(cellKey(cx + dx, cy + dy));
						if (found == grid.constEnd())
							continue;
						for (auto const& entry : found.value())
						{
							auto const& point = features[std::size_t(entry.first)].fragment.points[std::size_t(entry.second)];
							auto const distance = std::hypot(point.x() - spur.junction.x(), point.y() - spur.junction.y());
							if (distance < best_distance)
							{
								best_distance = distance;
								best_fragment = entry.first;
								best_point = entry.second;
							}
						}
					}
				}
				if (best_fragment >= 0)
				{
					auto const& feature = features[std::size_t(best_fragment)];
					attachments[std::size_t(best_fragment)].emplace_back(feature.arc[std::size_t(best_point)], spur.length);
				}
			}
			for (std::size_t fi = 0; fi < features.size(); ++fi)
			{
				auto& list = attachments[fi];
				if (list.size() < 3)
					continue;
				std::sort(list.begin(), list.end());
				// Ticks on both sides of the line meet at the same position.
				std::vector<std::pair<double, double>> merged;
				for (auto const& item : list)
				{
					if (!merged.empty() && item.first - merged.back().first <= 2.5)
					{
						merged.back().first = 0.5 * (merged.back().first + item.first);
						merged.back().second = std::max(merged.back().second, item.second);
					}
					else
						merged.emplace_back(item);
				}
				if (merged.size() < 3)
					continue;
				std::vector<double> gaps;
				std::vector<double> tick_lengths;
				for (std::size_t i = 1; i < merged.size(); ++i)
					gaps.push_back(merged[i].first - merged[i - 1].first);
				for (auto const& item : merged)
					tick_lengths.push_back(item.second);
				auto const gap = medianValue(gaps);
				auto const tick = medianValue(tick_lengths);
				if (gap < 2.0 * tick || tick < 2.0)
					continue;
				double mean_gap = 0.0;
				for (auto const value : gaps)
					mean_gap += value;
				mean_gap /= double(gaps.size());
				double variance = 0.0;
				for (auto const value : gaps)
					variance += (value - mean_gap) * (value - mean_gap);
				variance /= double(gaps.size());
				if (mean_gap <= 0.0 || std::sqrt(variance) / mean_gap > 0.30)
					continue;
				features[fi].decorated = true;
				features[fi].decoration_period = gap;
				features[fi].decoration_length = tick;
			}
		}
		reporter.report(progress_base + progress_share * 0.50, message);
		
		// Cluster the fragments by their features: dashes by length and
		// width, decorated main lines by width, the remaining solid strokes
		// by width. Each cluster gets its own line symbol.
		std::vector<LineFragmentCluster> clusters;
		auto const max_search = pixel_mm > 0.0 ? 5.5 / pixel_mm : 200.0;
		std::vector<int> dash_candidates;
		for (int fi = 0; fi < int(features.size()); ++fi)
		{
			auto const& feature = features[std::size_t(fi)];
			if (feature.decorated || feature.fragment.closed)
				continue;
			if (!feature.fragment.start_free || !feature.fragment.end_free)
				continue;
			if (feature.length < std::max(4.0, 2.0 * feature.width) || feature.length > max_search)
				continue;
			dash_candidates.push_back(fi);
		}
		std::sort(dash_candidates.begin(), dash_candidates.end(), [&features](int lhs, int rhs) {
			return features[std::size_t(lhs)].length < features[std::size_t(rhs)].length;
		});
		std::vector<uchar> assigned(features.size(), 0);
		for (auto const seed : dash_candidates)
		{
			if (assigned[std::size_t(seed)])
				continue;
			auto const seed_length = features[std::size_t(seed)].length;
			auto const seed_width = features[std::size_t(seed)].width;
			std::vector<int> group;
			for (auto const other : dash_candidates)
			{
				if (assigned[std::size_t(other)])
					continue;
				auto const& feature = features[std::size_t(other)];
				if (feature.length < seed_length / 1.5 || feature.length > seed_length * 1.5)
					continue;
				if (feature.width < seed_width / 1.5 || feature.width > seed_width * 1.5)
					continue;
				group.push_back(other);
			}
			for (auto const index : group)
				assigned[std::size_t(index)] = 1;
			if (group.size() < 4)
				continue;
			std::vector<SkeletonFragment> subset;
			subset.reserve(group.size());
			std::vector<std::pair<double, double>> width_samples;
			for (auto const index : group)
			{
				auto const& feature = features[std::size_t(index)];
				subset.push_back(feature.fragment);
				width_samples.emplace_back(feature.width, feature.length);
			}
			auto const group_width = std::max(1.0, weightedMedian(width_samples));
			double dash_length = 0.0;
			double dash_gap = 0.0;
			if (!detectDashPattern(subset, pixel_mm, 0.0, group_width, dash_length, dash_gap))
				continue;
			LineFragmentCluster cluster;
			cluster.members = group;
			cluster.dash = true;
			cluster.width_px = group_width;
			cluster.dash_length_px = dash_length;
			cluster.gap_px = dash_gap;
			clusters.push_back(std::move(cluster));
		}
		
		auto const addWidthClusters = [&](bool decorated) {
			for (int fi = 0; fi < int(features.size()); ++fi)
			{
				if (assigned[std::size_t(fi)] || features[std::size_t(fi)].decorated != decorated)
					continue;
				auto const width = std::max(features[std::size_t(fi)].width, 0.5);
				auto const length = std::max(features[std::size_t(fi)].length, 1.0);
				int best = -1;
				double best_mismatch = 0.0;
				for (int ci = 0; ci < int(clusters.size()); ++ci)
				{
					auto const& cluster = clusters[std::size_t(ci)];
					if (cluster.dash || cluster.decorated != decorated || cluster.members.empty())
						continue;
					auto const center = std::exp(cluster.center_log_width / std::max(cluster.center_weight, 1e-6));
					auto const mismatch = std::abs(std::log(width / std::max(center, 0.01)));
					if (mismatch <= std::log(1.35) && (best < 0 || mismatch < best_mismatch))
					{
						best = ci;
						best_mismatch = mismatch;
					}
				}
				if (best < 0)
				{
					LineFragmentCluster cluster;
					cluster.decorated = decorated;
					clusters.push_back(std::move(cluster));
					best = int(clusters.size()) - 1;
				}
				auto& cluster = clusters[std::size_t(best)];
				cluster.members.push_back(fi);
				cluster.center_log_width += length * std::log(width);
				cluster.center_weight += length;
			}
		};
		addWidthClusters(true);
		addWidthClusters(false);
		reporter.report(progress_base + progress_share * 0.60, message);
		
		// Summarize each cluster and choose its line symbol.
		const Symbol* const generic = genericLineSymbol(candidate_symbols);
		for (auto& cluster : clusters)
		{
			std::vector<std::pair<double, double>> width_samples;
			double total_length = 0.0;
			double solid_length = 0.0;
			std::vector<double> periods;
			std::vector<double> tick_lengths;
			for (auto const index : cluster.members)
			{
				auto const& feature = features[std::size_t(index)];
				width_samples.emplace_back(feature.width, feature.length);
				total_length += feature.length;
				if (feature.length > 8.0 * std::max(feature.width, 1.0))
					solid_length += feature.length;
				if (feature.decorated)
				{
					periods.push_back(feature.decoration_period);
					tick_lengths.push_back(feature.decoration_length);
				}
			}
			cluster.width_px = std::max(1.0, weightedMedian(width_samples));
			cluster.solid_share = cluster.dash ? 0.0
			                     : (total_length > 0.0 ? solid_length / total_length : 1.0);
			cluster.decoration_period_px = medianValue(periods);
			cluster.decoration_length_px = medianValue(tick_lengths);
			
			std::vector<std::pair<double, const Symbol*>> scored;
			scored.reserve(std::size_t(candidate_symbols.size()));
			for (auto const* symbol : candidate_symbols)
				scored.emplace_back(scoreLineCluster(symbol, color_rgb, cluster, pixel_mm), symbol);
			std::stable_sort(scored.begin(), scored.end(), [](const std::pair<double, const Symbol*>& lhs,
			                                                   const std::pair<double, const Symbol*>& rhs) {
				return lhs.first < rhs.first;
			});
			auto const* best = scored.front().second;
			cluster.symbol = best;
			cluster.confident = true;
			if (scored.size() > 1)
			{
				auto const best_score = scored.front().first;
				auto const runner_up = scored[1].first;
				cluster.confident = best_score <= confident_line_score
				                    && runner_up - best_score >= confident_line_margin;
				if (!cluster.confident)
					cluster.symbol = generic ? generic : best;
			}
		}
		reporter.report(progress_base + progress_share * 0.70, message);
		
		// Join the dashes of dashed clusters and create the line objects.
		for (auto& cluster : clusters)
		{
			auto const* symbol = cluster.symbol;
			if (!symbol)
				continue;
			auto const options = RasterObjectExtractor::lineOptionsForSymbol(symbol, pixel_mm);
			auto const stroke_width_px = std::max(1.0, cluster.width_px);
			std::vector<SkeletonFragment> cluster_fragments;
			cluster_fragments.reserve(cluster.members.size());
			for (auto const index : cluster.members)
				cluster_fragments.push_back(std::move(features[std::size_t(index)].fragment));
			
			if (cluster.dash || cluster.solid_share < 0.65)
			{
				FragmentLinkOptions link_options;
				link_options.stroke_width = stroke_width_px;
				bool join = false;
				if (cluster.confident && options.max_stroke_gap > 0.0 && options.max_joined_stroke_length > 0.0)
				{
					// The matched dashed symbol defines the pattern.
					link_options.max_gap = options.max_stroke_gap + stroke_width_px + 1.0;
					link_options.max_fragment_length = options.max_joined_stroke_length;
					join = true;
				}
				else
				{
					// Uncertain clusters fall back to the pattern measured on
					// the fragments (like the interactive import tool does when
					// the symbol does not define dashes).
					double dash_length = 0.0;
					double dash_gap = 0.0;
					if (detectDashPattern(cluster_fragments, pixel_mm, options.min_line_length, stroke_width_px,
					                      dash_length, dash_gap))
					{
						link_options.max_gap = 1.3 * dash_gap;
						link_options.max_fragment_length = 1.6 * dash_length;
						join = true;
					}
				}
				if (join)
					cluster_fragments = linkSkeletonFragments(cluster_fragments, link_options);
			}
			
			for (auto const& fragment : cluster_fragments)
			{
				if (polylineLength(fragment.points, fragment.closed) < options.min_line_length)
					continue;
				MapCoordVector coords;
				if (fragment.closed)
				{
					auto const points = regularizeClosedPolyline(fragment.points);
					if (points.size() < 3)
						continue;
					coords.reserve(points.size() + 1);
					for (auto const& point : points)
						coords.push_back(transformCorner(point));
					auto closing = coords.front();
					closing.setClosePoint(true);
					coords.push_back(closing);
				}
				else
				{
					auto const points = regularizeOpenPolyline(fragment.points);
					if (points.size() < 2)
						continue;
					coords.reserve(points.size());
					for (auto const& point : points)
						coords.push_back(transformCorner(point));
				}
				auto* object = new PathObject(symbol, std::move(coords));
				registerObject(object);
			}
		}
		reporter.report(progress_base + progress_share, message);
	};
	
	// The areas are created first and own their pixels: the strokes are
	// traced only from the remaining pixels of the colors.
	auto const palette_count = std::max<std::size_t>(1, d->palette.size());
	auto const area_total = 0.53;
	auto const line_total = 0.39;
	auto const area_base = 0.02;
	auto const line_base = 0.55;
	
	for (std::size_t i = 0; i < d->palette.size(); ++i)
	{
		auto const rgb = d->palette[i].rgb;
		auto const* area_symbol = area_by_color.value(rgb, nullptr);
		auto const* hatch_symbol = hatch_by_color.value(rgb, nullptr);
		if ((!area_symbol && !hatch_symbol) || d->pixel_counts[i] <= 0)
			continue;
		auto const base = area_base + area_total * double(i) / double(palette_count);
		auto const share = area_total / double(palette_count);
		
		std::vector<uchar> area_mask;
		int area_filled = 0;
		if (area_symbol)
		{
			area_mask.assign(pixel_count, 0);
			for (std::size_t index = 0; index < pixel_count; ++index)
			{
				auto const comp_index = d->pixel_components[index];
				if (comp_index < 0)
					continue;
				auto const& comp = d->components[std::size_t(comp_index)];
				if (comp.color_index != int(i))
					continue;
				if (comp.kind == ComponentSolid)
				{
					area_mask[index] = 1;
					++area_filled;
				}
			}
		}
		
		double cursor = base;
		auto const area_share = hatch_symbol ? share * 0.6 : share;
		auto const pattern_share = hatch_symbol ? share * 0.4 : 0.0;
		if (area_symbol)
		{
			reporter.report(cursor, areas_message);
			if (area_filled == 0)
			{
				// Fallback for colors mapped manually to an area symbol although
				// no solid regions were detected: trace the whole color mask.
				area_mask.assign(pixel_count, 0);
				for (std::size_t index = 0; index < pixel_count; ++index)
				{
					if (d->pixel_classes[index] == int(i))
						area_mask[index] = 1;
				}
			}
			addAreaObjects(area_symbol, area_mask, cursor, area_share, areas_message);
			cursor += area_share;
		}
		
		if (hatch_symbol)
		{
			reporter.report(cursor, patterns_message);
			std::vector<std::size_t> color_groups;
			for (std::size_t group_index = 0; group_index < d->hatch_groups.size(); ++group_index)
			{
				if (d->hatch_groups[group_index].color_index == int(i))
					color_groups.push_back(group_index);
			}
			for (std::size_t color_group_index = 0; color_group_index < color_groups.size(); ++color_group_index)
			{
				auto const group_index = color_groups[color_group_index];
				auto const& group = d->hatch_groups[group_index];
				std::vector<uchar> zone_mask(pixel_count, 0);
				int filled = 0;
				for (std::size_t index = 0; index < pixel_count; ++index)
				{
					auto const comp_index = d->pixel_components[index];
					if (comp_index >= 0 && d->components[std::size_t(comp_index)].hatch_group == int(group_index))
					{
						zone_mask[index] = 1;
						++filled;
					}
				}
				if (filled == 0)
					continue;
				auto const radius = std::max(1, int(std::ceil(0.5 * (group.spacing - group.stroke_width))) + 1);
				dilateBinary(zone_mask, width, height, radius);
				erodeBinary(zone_mask, width, height, radius);
				auto const group_share = pattern_share / double(color_groups.size());
				addAreaObjects(hatch_symbol, zone_mask,
				               cursor + group_share * double(color_group_index), group_share,
				               patterns_message);
			}
			cursor += pattern_share;
		}
	}
	
	for (std::size_t i = 0; i < d->palette.size(); ++i)
	{
		auto const rgb = d->palette[i].rgb;
		auto const* line_symbol = line_by_color.value(rgb, nullptr);
		if (!line_symbol || d->pixel_counts[i] <= 0)
			continue;
		auto const base = line_base + line_total * double(i) / double(palette_count);
		auto const share = line_total / double(palette_count);
		
		std::vector<uchar> line_mask(pixel_count, 0);
		int line_filled = 0;
		int area_filled = 0;
		for (std::size_t index = 0; index < pixel_count; ++index)
		{
			auto const comp_index = d->pixel_components[index];
			if (comp_index < 0)
				continue;
			auto const& comp = d->components[std::size_t(comp_index)];
			if (comp.color_index != int(i))
				continue;
			if (comp.kind == ComponentLine)
			{
				line_mask[index] = 1;
				++line_filled;
			}
			else if (comp.kind == ComponentSolid)
				++area_filled;
		}
		if (line_filled == 0)
		{
			if (area_filled > 0)
				continue;
			// Fallback for colors mapped manually to a line symbol without
			// detected strokes: trace the whole color mask.
			for (std::size_t index = 0; index < pixel_count; ++index)
			{
				if (d->pixel_classes[index] == int(i))
					line_mask[index] = 1;
			}
		}
		
		auto candidates = d->palette_colors[i].line_symbols;
		if (candidates.isEmpty() || !candidates.contains(line_symbol))
			candidates = QList<const Symbol*>{ line_symbol };
		reporter.report(base, lines_message);
		addLineObjects(candidates, line_mask, rgb, base, share, lines_message);
	}
	
	reporter.report(0.98, finishing_message);
	if (!created_objects.empty())
	{
		auto* part = map.getCurrentPart();
		auto* undo_step = new DeleteObjectsUndoStep(&map);
		for (auto const* object : created_objects)
			undo_step->addObject(part->findObjectIndex(object));
		map.push(undo_step);
		map.setObjectsDirty();
		map.emitSelectionChanged();
	}
	reporter.report(1.0, finishing_message);
	return int(created_objects.size());
#else
	Q_UNUSED(map)
	Q_UNUSED(templ)
	Q_UNUSED(mappings)
	Q_UNUSED(progress)
	return 0;
#endif
}

}  // namespace OpenOrienteering
