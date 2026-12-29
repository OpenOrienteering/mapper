/*
 *    Copyright 2012, 2013 Thomas Schöps
 *    Copyright 2013-2017, 2026 Kai Pastor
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


#include "edit_line_tool.h"

#include <algorithm>
#include <map>
#include <memory>
#include <limits>
#include <utility>
#include <vector>

#include <Qt>
#include <QtGlobal>
#include <QtMath>
#include <QFlags>
#include <QLatin1String>
#include <QKeyEvent>
#include <QLocale>
#include <QMouseEvent>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QString>

#include "core/map.h"
#include "core/map_part.h"
#include "core/map_view.h"
#include "core/path_coord.h"
#include "core/objects/object.h"
#include "core/objects/object_mover.h"
#include "core/objects/text_object.h"
#include "core/renderables/renderable.h"
#include "core/symbols/combined_symbol.h"
#include "core/symbols/symbol.h"
#include "gui/modifier_key.h"
#include "gui/map/map_editor.h"
#include "gui/map/map_widget.h"
#include "gui/widgets/key_button_bar.h"
#include "gui/widgets/symbol_widget.h"
#include "tools/object_selector.h"
#include "tools/point_handles.h"
#include "tools/tool.h"
#include "tools/tool_base.h"
#include "tools/tool_helpers.h"
#include "undo/object_undo.h"
#include "undo/undo.h"
#include "util/util.h"


namespace
{
	/**
	 * Maximum number of objects in the selection for which point handles
	 * will still be displayed (and can be edited).
	 */
	unsigned int max_objects_for_handle_display = 10;
}


namespace OpenOrienteering {

namespace
{
	/// Maximum distance (in map millimeters) at which a line coincides with an area edge.
	constexpr double border_tolerance = 0.05;
	
	/**
	 * The geometry of a single edge of a closed area part.
	 */
	struct BorderEdge
	{
		const PathObject* area = nullptr;
		PathPartVector::size_type part_index = 0;
		MapCoordVector::size_type start_index = 0;
		MapCoordVector::size_type end_index = 0;
		MapCoordVector coords;
		
		bool isValid() const
		{
			return area && coords.size() >= 2 && end_index > start_index;
		}
		
		MapCoordF startPos() const { return MapCoordF(coords.front()); }
		MapCoordF endPos() const { return MapCoordF(coords.back()); }
		
		MapCoordF pointAt(double t) const
		{
			const auto p0 = startPos();
			if (coords.size() == 2)
				return p0 + (endPos() - p0) * t;
			const MapCoordF p1 { coords[1] };
			const MapCoordF p2 { coords[2] };
			const auto p3 = endPos();
			const double u = 1.0 - t;
			return p0 * (u * u * u) + p1 * (3.0 * u * u * t)
			       + p2 * (3.0 * u * t * t) + p3 * (t * t * t);
		}
		
		double length() const
		{
			if (coords.size() == 2)
				return startPos().distanceTo(endPos());
			double result = 0;
			auto prev = startPos();
			for (int i = 1; i <= 32; ++i)
			{
				const auto next = pointAt(double(i) / 32);
				result += prev.distanceTo(next);
				prev = next;
			}
			return result;
		}
	};
	
	/**
	 * Information about a line object covering an area edge.
	 */
	struct LineCoverage
	{
		PathObject* object = nullptr;
		PathCoord::length_type begin_clen = 0;
		PathCoord::length_type end_clen = 0;
		bool closed = false;
		bool wraps = false;
	};
	
	enum class BorderToggleResult
	{
		Changed,
		Unchanged,
		NoSymbol,
	};
	
	bool isBorderLineSymbol(const Symbol* symbol)
	{
		if (!symbol)
			return false;
		const auto types = symbol->getContainedTypes();
		return (types & Symbol::Line) && !(types & Symbol::Area);
	}
	
	bool makeBorderEdge(const PathObject* area, MapCoordVector::size_type start_index, BorderEdge& out)
	{
		if (!area || start_index >= area->getCoordinateCount())
			return false;
		const auto& part = *area->findPartForIndex(start_index);
		if (!part.isClosed() || start_index < part.first_index || start_index > part.last_index)
			return false;
		if (area->isCurveHandle(start_index))
			return false;
		if (start_index == part.last_index)
		{
			if (part.last_index == part.first_index)
				return false;
			start_index = part.prevCoordIndex(start_index);
		}
		const auto end_index = part.nextCoordIndex(start_index);
		if (end_index <= start_index || end_index > part.last_index)
			return false;
		
		const auto first = area->getCoordinate(start_index);
		const auto end = area->getCoordinate(end_index);
		const MapCoord::Flags::Int keep_flags = MapCoord::DashPoint | MapCoord::GapPoint;
		if (first.isCurveStart())
		{
			if (end_index != start_index + 3)
				return false;
			MapCoord curve_start = first;
			curve_start.setFlags(first.flags() & (keep_flags | MapCoord::CurveStart));
			MapCoord handle_1 = area->getCoordinate(start_index + 1);
			MapCoord handle_2 = area->getCoordinate(start_index + 2);
			handle_1.setFlags(0);
			handle_2.setFlags(0);
			MapCoord curve_end = end;
			curve_end.setFlags(end.flags() & keep_flags);
			out.coords = { curve_start, handle_1, handle_2, curve_end };
		}
		else
		{
			MapCoord line_start = first;
			line_start.setFlags(first.flags() & keep_flags);
			MapCoord line_end = end;
			line_end.setFlags(end.flags() & keep_flags);
			out.coords = { line_start, line_end };
		}
		out.area = area;
		out.part_index = area->findPartIndexForIndex(start_index);
		out.start_index = start_index;
		out.end_index = end_index;
		return out.isValid();
	}
	
	bool findLineCoverage(PathObject* line, const BorderEdge& edge, LineCoverage& out)
	{
		if (!line || line == edge.area || !isBorderLineSymbol(line->getSymbol()))
			return false;
		const auto& parts = line->parts();
		if (parts.size() != 1)
			return false;
		const auto& part = parts.front();
		if (part.empty() || part.path_coords.size() < 2)
			return false;
		line->update();
		QRectF line_extent = line->getExtent();
		if (!line_extent.isValid())
			return false;
		line_extent.adjust(-border_tolerance, -border_tolerance, border_tolerance, border_tolerance);
		QRectF edge_rect;
		for (const auto& coord : edge.coords)
			rectIncludeSafe(edge_rect, QPointF(coord.x(), coord.y()));
		if (!line_extent.intersects(edge_rect))
			return false;
		
		const auto c_start = line->findClosestPointTo(edge.startPos());
		const auto c_end = line->findClosestPointTo(edge.endPos());
		const double tolerance_sq = border_tolerance * border_tolerance;
		if (c_start.distance_squared > tolerance_sq || c_end.distance_squared > tolerance_sq)
			return false;
		
		const double edge_length = edge.length();
		const double start_clen = c_start.path_coord.clen;
		const double end_clen = c_end.path_coord.clen;
		const double min_clen = qMin(start_clen, end_clen);
		const double max_clen = qMax(start_clen, end_clen);
		const double part_length = part.path_coords.back().clen;
		if (part_length <= 0)
			return false;
		
		double arc_length;
		bool wraps = false;
		if (part.isClosed())
		{
			const double direct = max_clen - min_clen;
			const double wrapped = part_length - direct;
			if (qAbs(direct - edge_length) <= qAbs(wrapped - edge_length))
				arc_length = direct;
			else
			{
				arc_length = wrapped;
				wraps = true;
			}
		}
		else
			arc_length = max_clen - min_clen;
		
		if (qAbs(arc_length - edge_length) > qMax(8.0 * border_tolerance, 0.02 * edge_length))
			return false;
		
		for (const double t : { 0.125, 0.25, 0.5, 0.75, 0.875 })
		{
			const auto sample = edge.pointAt(t);
			const auto closest = line->findClosestPointTo(sample);
			if (closest.distance_squared > tolerance_sq)
				return false;
			if (!part.isClosed()
			    && (closest.path_coord.clen < min_clen - 0.1 || closest.path_coord.clen > max_clen + 0.1))
				return false;
		}
		
		out.object = line;
		out.begin_clen = static_cast<PathCoord::length_type>(min_clen);
		out.end_clen = static_cast<PathCoord::length_type>(max_clen);
		out.closed = part.isClosed();
		out.wraps = wraps;
		return true;
	}
	
	std::vector<PathObject*> cutCoveredLine(const LineCoverage& coverage)
	{
		std::vector<PathObject*> result;
		PathObject* line = coverage.object;
		Q_ASSERT(line && line->parts().size() == 1);
		const auto& part = line->parts().front();
		const auto part_begin = part.path_coords.front().clen;
		const auto part_end = part.path_coords.back().clen;
		constexpr double eps = 1e-3;
		const bool covers_whole_line = coverage.begin_clen <= part_begin + eps
		                               && coverage.end_clen >= part_end - eps;
		if (!coverage.closed)
		{
			if (covers_whole_line)
				return result;
			if (coverage.begin_clen > part_begin + eps)
			{
				auto* before = line->duplicate();
				before->changePathBounds(0, part_begin, coverage.begin_clen);
				result.push_back(before);
			}
			if (coverage.end_clen < part_end - eps)
			{
				auto* after = line->duplicate();
				after->changePathBounds(0, coverage.end_clen, part_end);
				result.push_back(after);
			}
		}
		else if (!coverage.wraps)
		{
			if (covers_whole_line)
				return result;
			auto* remaining = line->duplicate();
			remaining->changePathBounds(0, coverage.end_clen, coverage.begin_clen);
			result.push_back(remaining);
		}
		else
		{
			auto* remaining = line->duplicate();
			remaining->changePathBounds(0, coverage.begin_clen, coverage.end_clen);
			result.push_back(remaining);
		}
		return result;
	}
	
	MapCoordVector buildRestChainCoords(const PathObject& area, const BorderEdge& edge)
	{
		const auto& part = *area.findPartForIndex(edge.start_index);
		std::vector<MapCoordVector::size_type> nodes;
		for (auto i = part.first_index; i <= part.last_index; )
		{
			if (part.isClosed() && i == part.last_index)
				break;
			nodes.push_back(i);
			i += area.getCoordinate(i).isCurveStart() ? 3 : 1;
		}
		const auto pos = std::find(nodes.begin(), nodes.end(), edge.start_index);
		MapCoordVector out;
		if (pos == nodes.end() || nodes.size() < 2)
			return out;
		const auto start_pos = static_cast<std::size_t>(pos - nodes.begin());
		const auto count = nodes.size();
		out.reserve(count * 2);
		for (std::size_t step = 1; step <= count; ++step)
		{
			const auto node_index = nodes[(start_pos + step) % count];
			const bool is_last = (step == count);
			MapCoord coord = area.getCoordinate(node_index);
			MapCoord::Flags::Int keep_flags = MapCoord::DashPoint | MapCoord::GapPoint;
			if (!is_last)
				keep_flags |= MapCoord::CurveStart;
			coord.setFlags(coord.flags() & keep_flags);
			out.push_back(coord);
			if (!is_last && coord.isCurveStart())
			{
				MapCoord handle_1 = area.getCoordinate(node_index + 1);
				MapCoord handle_2 = area.getCoordinate(node_index + 2);
				handle_1.setFlags(0);
				handle_2.setFlags(0);
				out.push_back(handle_1);
				out.push_back(handle_2);
			}
		}
		return out;
	}
	
	const Symbol* findExistingBorderSymbol(const PathObject* area, const MapPart* map_part)
	{
		for (int i = 0; i < map_part->getNumObjects(); ++i)
		{
			const Object* object = map_part->getObject(i);
			if (!object || object == area || object->getType() != Object::Path)
				continue;
			auto* line = const_cast<PathObject*>(object->asPath());
			if (!isBorderLineSymbol(line->getSymbol()))
				continue;
			for (const auto& part : area->parts())
			{
				if (!part.isClosed())
					continue;
				for (auto index = part.first_index; index < part.last_index; )
				{
					BorderEdge edge;
					LineCoverage coverage;
					if (makeBorderEdge(area, index, edge) && findLineCoverage(line, edge, coverage))
						return line->getSymbol();
					const auto next = part.nextCoordIndex(index);
					if (next <= index)
						break;
					index = next;
				}
			}
		}
		return nullptr;
	}
	
	BorderToggleResult commitBorderChanges(
	        Map* map,
	        PathObject* area,
	        const Symbol* new_area_symbol,
	        const std::vector<Object*>& objects_to_remove,
	        const std::vector<PathObject*>& objects_to_add)
	{
		MapPart* map_part = map->getCurrentPart();
		const bool switch_symbol = new_area_symbol && new_area_symbol != area->getSymbol();
		if (!switch_symbol && objects_to_remove.empty() && objects_to_add.empty())
			return BorderToggleResult::Unchanged;
		
		auto* undo_step = new CombinedUndoStep(map);
		
		if (switch_symbol)
		{
			const int area_index = map_part->findObjectIndex(area);
			Q_ASSERT(area_index >= 0);
			auto* switch_step = new SwitchSymbolUndoStep(map);
			switch_step->addObject(area_index, area->getSymbol());
			undo_step->push(switch_step);
		}
		
		std::vector<std::pair<int, Object*>> removed;
		for (auto* object : objects_to_remove)
		{
			const int index = map_part->findObjectIndex(object);
			Q_ASSERT(index >= 0);
			removed.emplace_back(index, object);
		}
		std::sort(removed.begin(), removed.end(), [](const auto& a, const auto& b) {
			return a.first > b.first;
		});
		if (!removed.empty())
		{
			auto* remove_step = new AddObjectsUndoStep(map);
			for (const auto& entry : removed)
				remove_step->addObject(entry.first, entry.second);
			undo_step->push(remove_step);
		}
		for (const auto& entry : removed)
		{
			if (map->isObjectSelected(entry.second))
				map->removeObjectFromSelection(entry.second, false);
			map->releaseObject(entry.second);
		}
		
		if (switch_symbol)
		{
			const bool ok = area->setSymbol(new_area_symbol, false);
			Q_ASSERT(ok);
			Q_UNUSED(ok);
			area->update();
		}
		
		if (!objects_to_add.empty())
		{
			auto* add_step = new DeleteObjectsUndoStep(map);
			for (auto* object : objects_to_add)
			{
				const int index = map->addObject(object);
				add_step->addObject(index);
			}
			undo_step->push(add_step);
		}
		
		map->push(undo_step);
		map->setObjectsDirty();
		map->emitSelectionEdited();
		return BorderToggleResult::Changed;
	}
	
	BorderToggleResult toggleBorder(Map* map, MapEditorController* editor, const BorderEdge& edge)
	{
		PathObject* area = const_cast<PathObject*>(edge.area);
		MapPart* map_part = map->getCurrentPart();
		const Symbol* area_symbol = area->getSymbol();
		
		const CombinedSymbol* combined = area_symbol && area_symbol->getType() == Symbol::Combined
		        ? static_cast<const CombinedSymbol*>(area_symbol) : nullptr;
		const Symbol* area_part_symbol = nullptr;
		std::vector<const Symbol*> line_part_symbols;
		if (combined)
		{
			for (int i = 0; i < combined->getNumParts(); ++i)
			{
				const Symbol* part_symbol = combined->getPart(i);
				if (!part_symbol)
					continue;
				const auto types = part_symbol->getContainedTypes();
				if ((types & Symbol::Area) && !(types & Symbol::Line) && !area_part_symbol)
					area_part_symbol = part_symbol;
				if ((types & Symbol::Line) && !(types & Symbol::Area))
					line_part_symbols.push_back(part_symbol);
			}
			if (!area_part_symbol)
			{
				for (int i = 0; i < combined->getNumParts(); ++i)
				{
					const Symbol* part_symbol = combined->getPart(i);
					if (part_symbol && (part_symbol->getContainedTypes() & Symbol::Area))
					{
						area_part_symbol = part_symbol;
						break;
					}
				}
			}
		}
		const bool has_own_border = combined && area_part_symbol && !line_part_symbols.empty();
		
		std::vector<LineCoverage> coverages;
		for (int i = 0; i < map_part->getNumObjects(); ++i)
		{
			Object* object = map_part->getObject(i);
			if (!object || object == area || object->getType() != Object::Path)
				continue;
			auto* line = object->asPath();
			LineCoverage coverage;
			if (findLineCoverage(line, edge, coverage))
			{
				const bool already_found = std::any_of(coverages.begin(), coverages.end(), [line](const LineCoverage& item) {
					return item.object == line;
				});
				if (!already_found)
					coverages.push_back(coverage);
			}
		}
		
		const bool border_exists = has_own_border || !coverages.empty();
		std::vector<Object*> objects_to_remove;
		std::vector<PathObject*> objects_to_add;
		const Symbol* new_area_symbol = nullptr;
		
		if (!border_exists)
		{
			const Symbol* border_symbol = findExistingBorderSymbol(area, map_part);
			if (!border_symbol && combined && !line_part_symbols.empty())
				border_symbol = line_part_symbols.front();
			if (!border_symbol)
			{
				const Symbol* selected_symbol = editor && editor->getSymbolWidget()
				        ? editor->getSymbolWidget()->getSingleSelectedSymbol() : nullptr;
				if (isBorderLineSymbol(selected_symbol))
					border_symbol = selected_symbol;
			}
			if (!border_symbol)
				return BorderToggleResult::NoSymbol;
			objects_to_add.push_back(new PathObject(border_symbol, edge.coords));
		}
		else
		{
			if (has_own_border)
			{
				new_area_symbol = area_part_symbol;
				const auto rest_coords = buildRestChainCoords(*area, edge);
				if (rest_coords.size() >= 2)
				{
					for (const Symbol* line_symbol : line_part_symbols)
						objects_to_add.push_back(new PathObject(line_symbol, rest_coords));
				}
				const auto& parts = area->parts();
				for (PathPartVector::size_type i = 0; i < parts.size(); ++i)
				{
					const auto& part = parts[i];
					if (i == edge.part_index || !part.isClosed())
						continue;
					MapCoordVector coords;
					coords.reserve(part.size());
					for (auto index = part.first_index; index <= part.last_index; ++index)
						coords.push_back(area->getCoordinate(index));
					for (const Symbol* line_symbol : line_part_symbols)
						objects_to_add.push_back(new PathObject(line_symbol, coords));
				}
			}
			for (const auto& coverage : coverages)
			{
				objects_to_remove.push_back(coverage.object);
				const auto pieces = cutCoveredLine(coverage);
				objects_to_add.insert(objects_to_add.end(), pieces.begin(), pieces.end());
			}
		}
		
		return commitBorderChanges(map, area, new_area_symbol, objects_to_remove, objects_to_add);
	}
	
}  // namespace


EditLineTool::EditLineTool(MapEditorController* editor, QAction* tool_action)
 : EditTool(editor, EditLine, tool_action)
 , highlight_renderables(new MapRenderables(map()))
{
	// nothing
}

EditLineTool::~EditLineTool()
{
	if (highlight_object)
		highlight_renderables->removeRenderablesOfObject(highlight_object, false);
	delete highlight_object;
}

void EditLineTool::beginToggleBorder()
{
	const PathObject* area = nullptr;
	if (map()->getNumSelectedObjects() == 1)
	{
		const auto* object = map()->getFirstSelectedObject();
		if (object && object->getType() == Object::Path)
			area = object->asPath();
	}
	const auto* symbol = area ? area->getSymbol() : nullptr;
	if (!symbol || !(symbol->getContainedTypes() & Symbol::Area))
		return;
	
	border_toggle_active = true;
	updateStatusText();
}

void EditLineTool::cancelToggleBorder()
{
	if (!border_toggle_active)
		return;
	
	border_toggle_active = false;
	updateStatusText();
}

QString EditLineTool::borderToggleStatusText() const
{
	return tr("<b>Click</b> on an edge of the selected area: add or remove the border. <b>Esc</b>: cancel.");
}

void EditLineTool::toggleBorderAtClick()
{
	PathObject* area = nullptr;
	if (map()->getNumSelectedObjects() == 1)
	{
		auto* object = map()->getFirstSelectedObject();
		if (object && object->getType() == Object::Path)
			area = object->asPath();
	}
	const Symbol* symbol = area ? area->getSymbol() : nullptr;
	if (!area || !symbol || !(symbol->getContainedTypes() & Symbol::Area))
	{
		cancelToggleBorder();
		return;
	}
	if (hover_state != OverPathEdge || hover_object != area)
	{
		setStatusBarText(borderToggleStatusText());
		return;
	}
	BorderEdge edge;
	if (!makeBorderEdge(area, hover_line, edge))
	{
		setStatusBarText(borderToggleStatusText());
		return;
	}
	const auto result = toggleBorder(map(), editor, edge);
	if (result == BorderToggleResult::NoSymbol)
	{
		setStatusBarText(tr("No border symbol available. Select a line symbol in the Symbol dock."));
		return;
	}
	if (result == BorderToggleResult::Changed)
	{
		updateHoverState(cur_pos_map);
		updateDirtyRect();
		updateStatusText();
	}
	else
	{
		setStatusBarText(borderToggleStatusText());
	}
}

bool EditLineTool::mousePressEvent(QMouseEvent* event, const MapCoordF& map_coord, MapWidget* widget)
{
	if (waiting_for_mouse_release)
	{
		if (event->buttons() & ~event->button())
			return true;
		waiting_for_mouse_release = false;
	}
	
	return MapEditorToolBase::mousePressEvent(event, map_coord, widget);
}

bool EditLineTool::mouseMoveEvent(QMouseEvent* event, const MapCoordF& map_coord, MapWidget* widget)
{
	if (waiting_for_mouse_release)
	{
		if (event->buttons())
			return true;
		waiting_for_mouse_release = false;
	}
	
	return MapEditorToolBase::mouseMoveEvent(event, map_coord, widget);
}

bool EditLineTool::mouseReleaseEvent(QMouseEvent* event, const MapCoordF& map_coord, MapWidget* widget)
{
	if (waiting_for_mouse_release)
	{
		waiting_for_mouse_release = !event->buttons();
		return true;
	}
	
	return MapEditorToolBase::mouseReleaseEvent(event, map_coord, widget);
}

void EditLineTool::mouseMove()
{
	updateHoverState(cur_pos_map);
}

void EditLineTool::clickPress()
{
	if (border_toggle_active)
	{
		updateHoverState(click_pos_map);
		toggleBorderAtClick();
		waiting_for_mouse_release = true;
		click_timer.restart();
		return;
	}
	
	if (hover_state == OverPathEdge &&
		active_modifiers & Qt::ControlModifier)
	{
		Q_ASSERT(hover_object);
		Q_ASSERT(hover_object->getType() == Object::Path);
		
		auto path = hover_object->asPath()->findPartForIndex(hover_line);
		
		// Toggle segment between straight line and curve
		createReplaceUndoStep(hover_object);
		
		// hover_object is going to be modified. Non-const getCoordinate is fine.
		MapCoord& start_coord = hover_object->getCoordinateRef(hover_line);
		if (start_coord.isCurveStart())
		{
			// Convert to straight segment
			/// \todo Provide a PathObject::convertToStraight(hover_line) ?
			hover_object->deleteCoordinate(hover_line + 1, false);
		}
		else
		{
			// Convert to curve
			/// \todo Provide a PathObject::convertToCurve(hover_line) ?
			start_coord.setCurveStart(true);
			const MapCoord end_coord = hover_object->getCoordinate(hover_line + 1);
			double baseline = start_coord.distanceTo(end_coord);
			
			bool tangent_ok = false;
			MapCoordF start_tangent = path->calculateTangent(hover_line, true, tangent_ok);
			if (!tangent_ok)
				start_tangent = MapCoordF(end_coord - start_coord);
			start_tangent.normalize();
			
			MapCoordF end_tangent = path->calculateTangent(hover_line + 1, false, tangent_ok);
			if (!tangent_ok)
				end_tangent = MapCoordF(start_coord - end_coord);
			else
				end_tangent = -end_tangent;
			end_tangent.normalize();
			
			double handle_distance = baseline * BEZIER_HANDLE_DISTANCE;
			MapCoord handle = start_coord + MapCoord(start_tangent * handle_distance);
			handle.setFlags(0);
			hover_object->addCoordinate(hover_line + 1, handle);
			handle = end_coord + MapCoord(end_tangent * handle_distance);
			handle.setFlags(0);
			hover_object->addCoordinate(hover_line + 2, handle);
		}
		
		hover_object->update();
		map()->emitSelectionEdited();
		
		// Make sure that the highlight object is recreated
		deleteHighlightObject();
		updateHoverState(cur_pos_map);
		waiting_for_mouse_release = true;
	}
	
	click_timer.restart();
}

void EditLineTool::clickRelease()
{
	// Maximum time in milliseconds a click may take to cause
	// a selection change if hovering over a handle / frame.
	// If the click takes longer, it is assumed that the user
	// wanted to move the objects instead and no selection change is done.
	const int selection_click_time_threshold = 150;
	
	if (hover_state != OverNothing &&
		click_timer.elapsed() >= selection_click_time_threshold)
	{
		return;
	}
	
	object_selector->selectAt(cur_pos_map, cur_map_widget->getMapView()->pixelToLength(clickTolerance()), active_modifiers & Qt::ShiftModifier);
	updateHoverState(cur_pos_map);
}

void EditLineTool::dragStart()
{
	updateHoverState(click_pos_map);
	
	Map* map = this->map();
	if (hover_state == OverNothing)
	{
		box_selection = true;
	}
	else
	{
		startEditing(map->selectedObjects());
		snap_exclude_object = hover_object;
		
		// Collect elements to move
		object_mover.reset(new ObjectMover(map, click_pos_map));
		if (hoveringOverFrame())
		{
			for (auto object : map->selectedObjects())
				object_mover->addObject(object);
		}
		else
		{
			Q_ASSERT(hover_object);
			
			object_mover->addLine(hover_object, hover_line);
			
			if (!hover_object->getCoordinate(hover_line).isCurveStart())
				angle_helper->setActive(true);
		}
		
		// Set up angle tool helper
		angle_helper->setCenter(click_pos_map);
		if (hoveringOverFrame())
		{
			setupAngleHelperFromEditedObjects();
		}
		else if (hover_object->getType() == Object::Path)
		{
			auto path = hover_object->asPath()->findPartForIndex(hover_line);
			
			angle_helper->clearAngles();
			bool ok = false;
			MapCoordF tangent = path->calculateTangent(hover_line, false, ok);
			if (ok)
				angle_helper->addAngles(-tangent.angle(), M_PI/2);
			tangent = path->calculateTangent(hover_line, true, ok);
			if (ok)
				angle_helper->addAngles(-tangent.angle(), M_PI/2);
			
			int end_index = hover_line + (hover_object->getCoordinate(hover_line).isCurveStart() ? 3 : 1);
			tangent = path->calculateTangent(end_index, false, ok);
			if (ok)
				angle_helper->addAngles(-tangent.angle(), M_PI/2);
			tangent = path->calculateTangent(end_index, true, ok);
			if (ok)
				angle_helper->addAngles(-tangent.angle(), M_PI/2);
		}
		
		// Apply modifier keys to tool helpers
		// using inverted logic for angle helper
		activateAngleHelperWhileEditing(!(active_modifiers & Qt::ControlModifier));
		if (active_modifiers & Qt::ShiftModifier)
			activateSnapHelperWhileEditing();
	}
}

void EditLineTool::dragMove()
{
	if (editingInProgress())
	{
		if (snapped_to_pos && handle_offset != MapCoordF(0, 0))
		{
			// Snapped to a position. Correct the handle offset, so the
			// object moves to this position exactly.
			click_pos_map += handle_offset;
			object_mover->setStartPos(click_pos_map);
			handle_offset = MapCoordF(0, 0);
		}
		
		qint32 dx, dy;
		object_mover->move(constrained_pos_map, ObjectMover::HandleOpMode::Never, &dx, &dy);
		if (highlight_object)
		{
			highlight_renderables->removeRenderablesOfObject(highlight_object, false);
			highlight_object->move(dx, dy);
			highlight_object->update();
			highlight_renderables->insertRenderablesOfObject(highlight_object);
		}
		
		updatePreviewObjectsAsynchronously();
	}
	else if (box_selection)
	{
		updateDirtyRect();
	}
}

void EditLineTool::dragFinish()
{
	if (editingInProgress())
	{
		finishEditing();
		angle_helper->setActive(false);
		snap_helper->setFilter(SnappingToolHelper::NoSnapping);
		updateStatusText();
	}
	else if (box_selection)
	{
		object_selector->selectBox(click_pos_map, cur_pos_map, active_modifiers & Qt::ShiftModifier);
		box_selection = false;
	}
}

void EditLineTool::dragCanceled()
{
	if (editingInProgress())
	{
		updateDirtyRect(); // Catch the selection extent including the highlight_object
		abortEditing();
		angle_helper->setActive(false);
		snap_helper->setFilter(SnappingToolHelper::NoSnapping);
		hover_state = OverNothing;
		deleteHighlightObject();
	}
	waiting_for_mouse_release = true;
	box_selection = false;
	updateDirtyRect(); // Catch the changed selection extent
}

bool EditLineTool::keyPress(QKeyEvent* event)
{
	switch(event->key())
	{
	case EditTool::DeleteObjectKey:
		if (map()->getNumSelectedObjects() > 0 && !editingInProgress())
			deleteSelectedObjects();
		return true;
		
	case Qt::Key_Escape:
		if (isDragging())
			cancelDragging();
		else if (border_toggle_active)
			cancelToggleBorder();
		else if (map()->getNumSelectedObjects() > 0 && !waiting_for_mouse_release)
			map()->clearObjectSelection(true);
		else
			return false;
		updateStatusText();
		return true;
		
	case Qt::Key_Control:
		if (editingInProgress())
			// This tool uses inverted logic.
			activateAngleHelperWhileEditing(false);
		updateStatusText();
		return false; // not consuming Ctrl
	
	case Qt::Key_Shift:
		if (editingInProgress())
			activateSnapHelperWhileEditing();
		updateStatusText();
		return false; // not consuming Shift
		
	}
	return false;
}

bool EditLineTool::keyRelease(QKeyEvent* event)
{
	switch(event->key())
	{
	case Qt::Key_Control:
		if (editingInProgress())
			// This tool uses inverted logic.
			activateAngleHelperWhileEditing(true);
		updateStatusText();
		return false; // not consuming Ctrl
		
	case Qt::Key_Shift:
		if (editingInProgress())
			activateSnapHelperWhileEditing(false);
		updateStatusText();
		return false; // not consuming Shift
		
	}
	return false;
}

void EditLineTool::initImpl()
{
	objectSelectionChangedImpl();
	
	if (editor->isInMobileMode())
	{
		// Create key replacement bar
		key_button_bar = new KeyButtonBar(editor->getMainWidget());
		key_button_bar->addModifierButton(Qt::ShiftModifier, tr("Snap", "Snap to existing objects"));
		key_button_bar->addModifierButton(Qt::ControlModifier, tr("Toggle curve", "Toggle between curved and flat segment"));
		editor->showPopupWidget(key_button_bar, QString{});
	}
}

void EditLineTool::objectSelectionChangedImpl()
{
	if (border_toggle_active)
		border_toggle_active = false;
	
	if (isDragging())
	{
		cancelDragging();
	}
	else
	{
		updateHoverState(cur_pos_map);
		updateDirtyRect();
		updateStatusText();
	}
}

int EditLineTool::updateDirtyRectImpl(QRectF& rect)
{
	bool show_object_points = map()->selectedObjects().size() <= max_objects_for_handle_display;
	
	selection_extent = QRectF();
	map()->includeSelectionRect(selection_extent);

	const auto frame_extension = 0.001 * cur_map_widget->getMapView()
	                             ->pixelToLength(clickTolerance()); // in mm
	selection_extent.adjust(-frame_extension, -frame_extension,
	                        frame_extension, frame_extension);
	
	rectInclude(rect, selection_extent);
	int pixel_border = show_object_points ? pointHandles().displayRadius() : 1;
	
	// Control points
	if (show_object_points)
	{
		for (auto object : map()->selectedObjects())
			object->includeControlPointsRect(rect);
	}
	
	// Box selection
	if (isDragging() && box_selection)
	{
		rectIncludeSafe(rect, click_pos_map);
		rectIncludeSafe(rect, cur_pos_map);
	}
	
	return pixel_border;
}

void EditLineTool::drawImpl(QPainter* painter, MapWidget* widget)
{
	auto num_selected_objects = map()->selectedObjects().size();
	if (num_selected_objects > 0)
	{
		drawSelectionOrPreviewObjects(painter, widget);
		
		Object* object = *map()->selectedObjectsBegin();
		if (num_selected_objects == 1 &&
		    object->getType() == Object::Text &&
		    !object->asText()->hasSingleAnchor())
		{
			drawBoundingPath(painter, widget, object->asText()->controlPoints(), hoveringOverFrame() ? active_color : selection_color);
		}
		else if (selection_extent.isValid())
		{
			drawBoundingBox(painter, widget, selection_extent, hoveringOverFrame() ? active_color : selection_color);
		}
		
		if (num_selected_objects <= max_objects_for_handle_display)
		{
			for (const auto* object: map()->selectedObjects())
			{
				auto hover_point = std::numeric_limits<MapCoordVector::size_type>::max();
				pointHandles().draw(painter, widget, object, hover_point, false, PointHandles::DisabledHandleState);
			}
		}
		
		if (!highlight_renderables->empty())
			map()->drawSelection(painter, true, widget, highlight_renderables.data(), true);
	}
	
	// Box selection
	if (isDragging() && box_selection)
		drawSelectionBox(painter, widget, click_pos_map, cur_pos_map);
}

void EditLineTool::updatePreviewObjects()
{
	updateStatusText();
	MapEditorToolBase::updatePreviewObjects();
}

void EditLineTool::deleteHighlightObject()
{
	if (highlight_object)
	{
		highlight_renderables->removeRenderablesOfObject(highlight_object, false);
		delete highlight_object;
		highlight_object = nullptr;
	}
}

void EditLineTool::updateStatusText()
{
	if (border_toggle_active)
	{
		setStatusBarText(borderToggleStatusText());
		return;
	}
	
	QString text;
	if (editingInProgress())
	{
		MapCoordF drag_vector = constrained_pos_map - click_pos_map;
		text = ::OpenOrienteering::EditTool::tr("<b>Coordinate offset:</b> %1, %2 mm  <b>Distance:</b> %3 m ").arg(
		         QLocale().toString(drag_vector.x(), 'f', 1),
		         QLocale().toString(-drag_vector.y(), 'f', 1),
		         QLocale().toString(0.001 * map()->getScaleDenominator() * drag_vector.length(), 'f', 1))
		       + QLatin1String("| ");
		
		if (angle_helper->isActive())
			text += tr("<b>%1</b>: Free movement. ").arg(ModifierKey::control());
		if (!(active_modifiers & Qt::ShiftModifier))
			text += ::OpenOrienteering::EditTool::tr("<b>%1</b>: Snap to existing objects. ").arg(ModifierKey::shift());
		if (text.endsWith(QLatin1String("| ")))
			text.chop(2); // Remove "| "
	}
	else
	{
		text = ::OpenOrienteering::EditTool::tr("<b>Click</b>: Select a single object. <b>Drag</b>: Select multiple objects. <b>%1+Click</b>: Toggle selection. ").arg(ModifierKey::shift());
		if (map()->getNumSelectedObjects() > 0)
		{
			text += ::OpenOrienteering::EditTool::tr("<b>%1</b>: Delete selected objects. ").arg(ModifierKey(DeleteObjectKey));
			
			if (map()->selectedObjects().size() <= max_objects_for_handle_display)
			{
				if (active_modifiers & Qt::ControlModifier)
					text = tr("<b>%1+Click</b> on segment: Toggle between straight and curved. ").arg(ModifierKey::control());
				else
					text += ::OpenOrienteering::MapEditorTool::tr("More: %1").arg(ModifierKey::control());
			}
		}
	}
	setStatusBarText(text);
}

void EditLineTool::updateHoverState(const MapCoordF& cursor_pos)
{
	HoverState new_hover_state = OverNothing;
	const PathObject* new_hover_object = nullptr;
	MapCoordVector::size_type new_hover_line = 0;
	
	if (!map()->selectedObjects().empty())
	{
		// Check selected objects
		if (map()->selectedObjects().size() <= max_objects_for_handle_display)
		{
			auto click_tolerance_sq = qPow(0.001 * cur_map_widget->getMapView()->pixelToLength(clickTolerance()), 2);
			auto best_distance_sq = std::numeric_limits<double>::max();
			
			for (auto object : map()->selectedObjects())
			{
				if (object->getType() == Object::Path)
				{
					PathObject* path = object->asPath();
					auto closest = path->findClosestPointTo(cursor_pos);
					
					if (closest.distance_squared >= +0.0 &&
					    closest.distance_squared < best_distance_sq &&
					    closest.distance_squared < qMax(click_tolerance_sq, qPow(path->getSymbol()->calculateLargestLineExtent(), 2)))
					{
						new_hover_state  = OverPathEdge;
						new_hover_object = path;
						new_hover_line   = closest.path_coord.index;
						best_distance_sq = closest.distance_squared;
						handle_offset    = closest.path_coord.pos - cursor_pos;
						
						const auto part = path->findPartForIndex(new_hover_line);
						if (new_hover_line == part->last_index)
						{
							new_hover_line = part->prevCoordIndex(new_hover_line);
						}
					}
				}
			}
		}
		
		// Check bounding box
		if (new_hover_state != OverPathEdge && selection_extent.isValid())
		{
			QRectF selection_extent_viewport = cur_map_widget->mapToViewport(selection_extent);
			if (pointOverRectangle(cur_map_widget->mapToViewport(cursor_pos), selection_extent_viewport))
			{
				new_hover_state = OverFrame;
				new_hover_object  = nullptr;
				handle_offset = closestPointOnRect(cursor_pos, selection_extent) - cursor_pos;
			}
		}
	}
		
	// Apply possible changes
	if (new_hover_state  != hover_state ||
	    new_hover_line   != hover_line  ||
		new_hover_object != hover_object)
	{
		deleteHighlightObject();
		
		hover_state  = new_hover_state;
		// We have got a Map*, so we may get a PathObject*.
		hover_object = const_cast<PathObject*>(new_hover_object);
		hover_line   = new_hover_line;
		
		if (hover_state == OverPathEdge)
		{
			Q_ASSERT(hover_object);
			
			// Extract hover line
			highlight_object = new PathObject(map()->getCoveringCombinedLine(), *hover_object, hover_line);
			highlight_object->update();
			highlight_renderables->insertRenderablesOfObject(highlight_object);
		}
		
		effective_start_drag_distance = (hover_state == OverNothing) ? startDragDistance() : 0;
		updateDirtyRect();
	}
}


void EditLineTool::applyViewChanges(MapView::ChangeFlags change)
{
	if (change == MapView::ZoomChange)
		updateDirtyRect(); // the bounding rectangle extent changes
}


}  // namespace OpenOrienteering
