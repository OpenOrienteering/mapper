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

#include "tools/import_object_tool.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <Qt>
#include <QApplication>
#include <QCursor>
#include <QPointF>

#include "core/map.h"
#include "core/map_coord.h"
#include "core/map_part.h"
#include "core/map_view.h"
#include "core/objects/object.h"
#include "core/symbols/symbol.h"
#include "gui/map/map_editor.h"
#include "gui/map/map_widget.h"
#include "import/raster_object_extractor.h"
#include "templates/template.h"
#include "templates/template_image.h"
#include "undo/object_undo.h"

namespace OpenOrienteering {

namespace {

/// Minimum number of pixels of an imported region.
constexpr int min_area_pixels = 16;
/// Maximum area of an imported region as a fraction of the image area.
constexpr double max_area_fraction = 0.5;

bool isAreaSymbol(const Symbol* symbol)
{
	auto const type = symbol->getType();
	if (type == Symbol::Area)
		return true;
	return type == Symbol::Combined && symbol->getContainedTypes().testFlag(Symbol::Area);
}

bool isLineSymbol(const Symbol* symbol)
{
	auto const type = symbol->getType();
	if (type == Symbol::Line)
		return true;
	if (type == Symbol::Combined && !symbol->getContainedTypes().testFlag(Symbol::Area))
		return symbol->getContainedTypes().testFlag(Symbol::Line);
	return false;
}

}  // namespace


ImportObjectTool::ImportObjectTool(MapEditorController* editor, QAction* tool_action)
: MapEditorToolBase(QCursor(Qt::CrossCursor), ImportObject, editor, tool_action)
{
	useTouchCursor(false);
	connect(editor, &MapEditorController::activeSymbolChanged, this, &ImportObjectTool::symbolChanged);
}

ImportObjectTool::~ImportObjectTool() = default;

const Symbol* ImportObjectTool::targetSymbol() const
{
	auto const* symbol = editor->activeSymbol();
	return symbol && (isAreaSymbol(symbol) || isLineSymbol(symbol)) ? symbol : nullptr;
}

void ImportObjectTool::setColorTolerance(double tolerance)
{
	color_tolerance = std::max(0.0, tolerance);
}

void ImportObjectTool::symbolChanged(const Symbol*)
{
	if (!last_message.isEmpty())
		setMessage(QString{});
	else
		updateStatusText();
}

void ImportObjectTool::initImpl()
{
	// The color lookup table depends on the symbol set colors and symbols.
	connect(map(), &Map::symbolChanged, this, [this]() { invalidateCache(); });
	connect(map(), &Map::colorChanged, this, [this]() { invalidateCache(); });
}

void ImportObjectTool::invalidateCache()
{
	cached_extractor.reset();
	cached_template = nullptr;
	cached_image_key = 0;
}

void ImportObjectTool::setMessage(const QString& message)
{
	last_message = message;
	updateStatusText();
	emit statusChanged(last_message);
}

void ImportObjectTool::updateStatusText()
{
	QString text = tr("<b>Click</b> on the underlay image to import the area or line under the cursor. "
	                  "The object uses the symbol selected in the Symbol dock.");
	if (!last_message.isEmpty())
	{
		text += QLatin1String(" | ");
		text += last_message;
	}
	setStatusBarText(text);
}

void ImportObjectTool::objectSelectionChangedImpl()
{}

TemplateImage* ImportObjectTool::findTemplate(const MapCoordF& map_pos) const
{
	auto* map = this->map();
	if (!map)
		return nullptr;
	auto const* view = mapWidget() ? mapWidget()->getMapView() : nullptr;
	// Templates are drawn in the order of the template list, so search from the top.
	for (int i = map->getNumTemplates() - 1; i >= 0; --i)
	{
		auto* temp = map->getTemplate(i);
		auto* image_temp = qobject_cast<TemplateImage*>(temp);
		if (!image_temp || image_temp->getTemplateState() != Template::Loaded)
			continue;
		if (view && !view->getTemplateVisibility(image_temp).visible)
			continue;
		auto const& image = image_temp->getImage();
		if (image.isNull())
			continue;
		// Inverse of the pixel-to-map transformation used by the map import:
		// pixel centers are at (x, y) -> (x, y) - (0.5 * width, 0.5 * height)
		// in the template image coordinates used by templateToMap().
		auto const template_pos = image_temp->mapToTemplate(map_pos);
		auto const x = template_pos.x() + 0.5 * image.width();
		auto const y = template_pos.y() + 0.5 * image.height();
		if (x >= 0.0 && y >= 0.0 && x < image.width() && y < image.height())
			return image_temp;
	}
	return nullptr;
}

void ImportObjectTool::clickRelease()
{
	auto* map = this->map();
	if (!map)
		return;
	
	auto const* symbol = targetSymbol();
	if (!symbol)
	{
		setMessage(editor->activeSymbol()
		           ? tr("The symbol selected in the Symbol dock is not an area or line symbol.")
		           : tr("Select an area or line symbol in the Symbol dock first."));
		return;
	}
	
	auto* templ = findTemplate(click_pos_map);
	if (!templ)
	{
		setMessage(tr("No visible underlay image at the clicked position."));
		return;
	}
	auto const& image = templ->getImage();
	struct WaitCursor
	{
		WaitCursor() { QApplication::setOverrideCursor(Qt::WaitCursor); }
		~WaitCursor() { QApplication::restoreOverrideCursor(); }
	} wait_cursor;
	if (!cached_extractor || cached_template != templ || cached_image_key != image.cacheKey())
	{
		// Creating the extractor prepares the image, which takes a moment for
		// large images (including the removal of magnetic north lines).
		cached_extractor = std::make_unique<RasterObjectExtractor>(image, *map);
		cached_template = templ;
		cached_image_key = image.cacheKey();
	}
	
	auto const width = image.width();
	auto const height = image.height();
	auto const template_pos = templ->mapToTemplate(click_pos_map);
	auto const image_pos = QPointF(template_pos.x() + 0.5 * width, template_pos.y() + 0.5 * height);
	
	auto const line_mode = isLineSymbol(symbol);
	RasterObjectExtractor::Options options;
	options.color_tolerance = color_tolerance;
	if (line_mode)
	{
		// The template scale is the map size of one image pixel.
		auto const pixel_mm = std::max(std::abs(templ->getTemplateScaleX()), std::abs(templ->getTemplateScaleY()));
		options = RasterObjectExtractor::lineOptionsForSymbol(symbol, pixel_mm);
		options.color_tolerance = color_tolerance;
	}
	else
	{
		options.min_area_pixels = min_area_pixels;
		options.max_area_fraction = max_area_fraction;
	}
	auto const result = cached_extractor->extract(image_pos, options);
	if (result.status != RasterObjectExtractor::Status::Ok)
	{
		setMessage(RasterObjectExtractor::statusMessage(result.status));
		return;
	}
	
	auto const transformCorner = [templ, width, height](const QPointF& point) {
		return MapCoord(templ->templateToMap(QPointF(point.x() - 0.5 * width, point.y() - 0.5 * height)));
	};
	MapCoordVector coords;
	
	if (line_mode)
	{
		int point_count = 0;
		int part_count = 0;
		for (std::size_t pi = 0; pi < result.paths.size(); ++pi)
		{
			auto const& path = result.paths[pi];
			auto const more_parts_follow = pi + 1 < result.paths.size();
			if (path.closed)
			{
				if (path.points.size() < 3)
					continue;
				auto const first_index = coords.size();
				for (auto const& point : path.points)
					coords.push_back(transformCorner(point));
				auto closing = coords[first_index];
				closing.setClosePoint(true);
				closing.setHolePoint(more_parts_follow);
				coords.push_back(closing);
			}
			else
			{
				if (path.points.size() < 2)
					continue;
				auto const first_index = coords.size();
				for (auto const& point : path.points)
					coords.push_back(transformCorner(point));
				if (more_parts_follow && coords.size() > first_index)
					coords.back().setHolePoint(true);
			}
			point_count += int(path.points.size());
			++part_count;
		}
		if (coords.empty())
		{
			setMessage(RasterObjectExtractor::statusMessage(RasterObjectExtractor::Status::TooShort));
			return;
		}
		auto* object = new PathObject(symbol, std::move(coords));
		object->setTag(QStringLiteral("generator"), QStringLiteral("raster_object_import"));
		map->addObject(object);
		auto* part = map->getCurrentPart();
		auto* undo_step = new DeleteObjectsUndoStep(map);
		undo_step->addObject(part->findObjectIndex(object));
		map->push(undo_step);
		map->setObjectsDirty();
		map->emitSelectionChanged();
		setMessage(tr("Imported line with %1 (%2 points in %3 parts, color tolerance %4).")
		           .arg(symbol->getNumberAndPlainTextName())
		           .arg(point_count)
		           .arg(part_count)
		           .arg(result.color_tolerance, 0, 'f', 1));
		return;
	}
	
	auto const appendPart = [&coords, &transformCorner](const RasterObjectExtractor::Loop& loop, bool more_parts_follow) {
		if (loop.points.size() < 3)
			return;
		auto const first_index = coords.size();
		for (auto const& point : loop.points)
			coords.push_back(transformCorner(point));
		auto closing = coords[first_index];
		closing.setClosePoint(true);
		closing.setHolePoint(more_parts_follow);
		coords.push_back(closing);
	};
	int point_count = 0;
	for (auto const& region : result.regions)
	{
		if (region.outer.points.size() < 3)
			continue;
		appendPart(region.outer, !region.holes.empty());
		point_count += int(region.outer.points.size());
		for (std::size_t hi = 0; hi < region.holes.size(); ++hi)
		{
			appendPart(region.holes[hi], hi + 1 < region.holes.size());
			point_count += int(region.holes[hi].points.size());
		}
	}
	if (coords.empty())
	{
		setMessage(RasterObjectExtractor::statusMessage(RasterObjectExtractor::Status::TooSmall));
		return;
	}
	
	auto* object = new PathObject(symbol, std::move(coords));
	object->closeAllParts();
	object->setTag(QStringLiteral("generator"), QStringLiteral("raster_object_import"));
	map->addObject(object);
	auto* part = map->getCurrentPart();
	auto* undo_step = new DeleteObjectsUndoStep(map);
	undo_step->addObject(part->findObjectIndex(object));
	map->push(undo_step);
	map->setObjectsDirty();
	map->emitSelectionChanged();
	
	setMessage(tr("Imported area with %1 (%2 points, color tolerance %3).")
	           .arg(symbol->getNumberAndPlainTextName())
	           .arg(point_count)
	           .arg(result.color_tolerance, 0, 'f', 1));
}


}  // namespace OpenOrienteering
