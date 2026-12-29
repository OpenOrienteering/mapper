/*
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

#include "measure_tool.h"

#include <cmath>

#include <Qt>
#include <QCursor>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QRectF>

#include "core/map.h"
#include "core/map_coord.h"
#include "gui/map/map_widget.h"
#include "tools/tool.h"
#include "util/util.h"

namespace OpenOrienteering {

namespace {

constexpr double handle_radius_px = 5.0;
constexpr double hit_radius_px = 9.0;
constexpr double curve_point_spacing_px = 2.0;
constexpr int dirty_border_px = 48;

double distance(const MapCoordF& a, const MapCoordF& b)
{
	return std::hypot(b.x() - a.x(), b.y() - a.y());
}

double pointToSegmentDistancePx(const QPointF& point, const QPointF& a, const QPointF& b)
{
	auto const dx = b.x() - a.x();
	auto const dy = b.y() - a.y();
	auto const len_sq = dx * dx + dy * dy;
	if (len_sq <= 0.0)
		return std::hypot(point.x() - a.x(), point.y() - a.y());
	auto t = ((point.x() - a.x()) * dx + (point.y() - a.y()) * dy) / len_sq;
	t = qBound(0.0, t, 1.0);
	auto const px = a.x() + t * dx;
	auto const py = a.y() + t * dy;
	return std::hypot(point.x() - px, point.y() - py);
}

}  // namespace


MeasureTool::MeasureTool(MapEditorController* editor, QAction* tool_action)
 : MapEditorToolBase(QCursor(Qt::CrossCursor), Measure, editor, tool_action)
{
	useTouchCursor(false);
}

MeasureTool::~MeasureTool() = default;

double MeasureTool::measuredDistance() const
{
	if (curve.size() >= 2)
	{
		double total = 0.0;
		for (int i = 1; i < curve.size(); ++i)
			total += distance(curve[i - 1], curve[i]);
		return total;
	}
	if (has_segment)
		return distance(p1, p2);
	return 0.0;
}

double MeasureTool::realDistanceMeters() const
{
	if (!map())
		return 0.0;
	return measuredDistance() * map()->getScaleDenominator() / 1000.0;
}

bool MeasureTool::hasMeasurement() const
{
	return has_segment || curve.size() >= 2;
}

void MeasureTool::clearMeasurement()
{
	p1 = p2 = MapCoordF();
	has_segment = false;
	building = false;
	curve.clear();
	curve_active = false;
	drag_kind = DragKind::None;
	updateDirtyRect();
	updateStatusText();
	emit measurementChanged();
}

void MeasureTool::notifyChanged()
{
	updateDirtyRect();
	updateStatusText();
	emit measurementChanged();
}

QPointF MeasureTool::viewportPoint(MapWidget* widget, const MapCoordF& pos) const
{
	return widget->mapToViewport(QPointF(pos.x(), pos.y()));
}

void MeasureTool::updateStatusText()
{
	QString text = tr("<b>Drag</b> or <b>click twice</b>: measure a straight distance. "
	                  "<b>Shift+Drag</b>: freehand curve. "
	                  "Drag handles or the line to adjust. Right-click or <b>Esc</b>: clear.");
	if (hasMeasurement())
	{
		QString const distance_text = QString::number(realDistanceMeters(), 'f', realDistanceMeters() < 10.0 ? 2 : 1);
		text += QLatin1String(" | ");
		text += tr("Distance: %1 m").arg(distance_text);
	}
	setStatusBarText(text);
}

void MeasureTool::objectSelectionChangedImpl()
{}

void MeasureTool::clickPress()
{
	drag_kind = DragKind::None;
	
	if (building)
	{
		drag_kind = DragKind::HandleEnd;
		return;
	}
	
	if (has_segment && curve.size() < 2)
	{
		auto* const widget = mapWidget();
		if (widget)
		{
			auto const cursor = QPointF(cur_pos);
			auto const start = viewportPoint(widget, p1);
			auto const end = viewportPoint(widget, p2);
			if (std::hypot(cursor.x() - start.x(), cursor.y() - start.y()) <= hit_radius_px)
			{
				drag_kind = DragKind::HandleStart;
				return;
			}
			if (std::hypot(cursor.x() - end.x(), cursor.y() - end.y()) <= hit_radius_px)
			{
				drag_kind = DragKind::HandleEnd;
				return;
			}
			if (pointToSegmentDistancePx(cursor, start, end) <= hit_radius_px)
			{
				drag_kind = DragKind::Body;
				drag_offset1 = MapCoordF(p1.x() - click_pos_map.x(), p1.y() - click_pos_map.y());
				drag_offset2 = MapCoordF(p2.x() - click_pos_map.x(), p2.y() - click_pos_map.y());
				return;
			}
		}
	}
	
	drag_kind = DragKind::StartNew;
}

void MeasureTool::clickRelease()
{
	if (building)
	{
		p2 = cur_pos_map;
		has_segment = distance(p1, p2) > 0.0;
		building = false;
		drag_kind = DragKind::None;
		notifyChanged();
		return;
	}
	
	if (drag_kind == DragKind::StartNew)
	{
		curve.clear();
		p1 = cur_pos_map;
		p2 = cur_pos_map;
		has_segment = false;
		building = true;
		drag_kind = DragKind::None;
		notifyChanged();
		return;
	}
	
	drag_kind = DragKind::None;
}

void MeasureTool::dragStart()
{
	switch (drag_kind)
	{
	case DragKind::StartNew:
		if ((active_modifiers & Qt::ShiftModifier) && !building)
		{
			curve.clear();
			has_segment = false;
			curve_active = true;
			curve.append(click_pos_map);
			drag_kind = DragKind::Curve;
			break;
		}
		curve.clear();
		curve_active = false;
		if (!building)
		{
			p1 = click_pos_map;
		}
		p2 = cur_pos_map;
		has_segment = true;
		building = false;
		break;
	case DragKind::Curve:
		break;
	default:
		break;
	}
	notifyChanged();
}

void MeasureTool::dragMove()
{
	switch (drag_kind)
	{
	case DragKind::StartNew:
		p2 = cur_pos_map;
		has_segment = true;
		break;
	case DragKind::HandleStart:
		p1 = cur_pos_map;
		has_segment = true;
		break;
	case DragKind::HandleEnd:
		p2 = cur_pos_map;
		has_segment = true;
		break;
	case DragKind::Body:
		p1 = MapCoordF(click_pos_map.x() + drag_offset1.x(), click_pos_map.y() + drag_offset1.y());
		p2 = MapCoordF(click_pos_map.x() + drag_offset2.x(), click_pos_map.y() + drag_offset2.y());
		has_segment = true;
		break;
	case DragKind::Curve:
	{
		auto* const widget = mapWidget();
		if (!curve.isEmpty() && widget)
		{
			auto const last = viewportPoint(widget, curve.last());
			auto const current = viewportPoint(widget, cur_pos_map);
			if (std::hypot(current.x() - last.x(), current.y() - last.y()) >= curve_point_spacing_px)
				curve.append(cur_pos_map);
		}
		else if (curve.isEmpty())
		{
			curve.append(click_pos_map);
		}
		break;
	}
	default:
		break;
	}
	notifyChanged();
}

void MeasureTool::dragFinish()
{
	if (drag_kind == DragKind::Curve)
	{
		if (curve.isEmpty() || curve.last() != cur_pos_map)
			curve.append(cur_pos_map);
		curve_active = false;
		if (curve.size() < 2)
			curve.clear();
		drag_kind = DragKind::None;
		notifyChanged();
		return;
	}
	drag_kind = DragKind::None;
	notifyChanged();
}

void MeasureTool::dragCanceled()
{
	if (drag_kind == DragKind::Curve)
	{
		curve.clear();
		curve_active = false;
	}
	drag_kind = DragKind::None;
	notifyChanged();
}

bool MeasureTool::keyPress(QKeyEvent* event)
{
	if (event->key() == Qt::Key_Escape)
	{
		if (building)
		{
			building = false;
			drag_kind = DragKind::None;
			notifyChanged();
			return true;
		}
		if (hasMeasurement() || curve_active)
		{
			clearMeasurement();
			return true;
		}
	}
	return false;
}

bool MeasureTool::mousePressEvent(QMouseEvent* event, const MapCoordF& map_coord, MapWidget* widget)
{
	if (event->button() == Qt::RightButton)
		right_press_pos = event->pos();
	return MapEditorToolBase::mousePressEvent(event, map_coord, widget);
}

bool MeasureTool::mouseReleaseEvent(QMouseEvent* event, const MapCoordF& map_coord, MapWidget* widget)
{
	if (event->button() == Qt::RightButton)
	{
		if ((event->pos() - right_press_pos).manhattanLength() < 5 && hasMeasurement())
		{
			clearMeasurement();
			return true;
		}
	}
	return MapEditorToolBase::mouseReleaseEvent(event, map_coord, widget);
}

void MeasureTool::drawImpl(QPainter* painter, MapWidget* widget)
{
	drawSelectionOrPreviewObjects(painter, widget, false);
	
	if (!has_segment && curve.size() < 2 && !building)
		return;
	
	painter->save();
	painter->setRenderHint(QPainter::Antialiasing, true);
	
	QPen pen(QColor(200, 30, 30));
	pen.setWidthF(2.0);
	pen.setCosmetic(true);
	painter->setPen(pen);
	
	QPointF label_pos;
	if (curve.size() >= 2)
	{
		QPolygonF polygon;
		polygon.reserve(curve.size());
		for (auto const& point : curve)
			polygon.append(viewportPoint(widget, point));
		painter->drawPolyline(polygon);
		if (polygon.size() > 1)
		{
			auto const start = polygon.front();
			auto const end = polygon.back();
			painter->setBrush(QColor(255, 255, 255));
			painter->drawEllipse(start, handle_radius_px, handle_radius_px);
			painter->drawEllipse(end, handle_radius_px, handle_radius_px);
			label_pos = polygon.at(polygon.size() / 2);
		}
	}
	else
	{
		auto const end_map = building ? cur_pos_map : p2;
		auto const start = viewportPoint(widget, p1);
		auto const end = viewportPoint(widget, end_map);
		painter->drawLine(start, end);
		painter->setBrush(QColor(255, 255, 255));
		painter->drawEllipse(start, handle_radius_px, handle_radius_px);
		painter->drawEllipse(end, handle_radius_px, handle_radius_px);
		label_pos = (start + end) / 2.0;
	}
	
	auto const real_m = realDistanceMeters();
	if (real_m > 0.0)
	{
		QString const text = QString::number(real_m, 'f', real_m < 10.0 ? 2 : 1) + QLatin1String(" m");
		QFont font = painter->font();
		font.setBold(true);
		painter->setFont(font);
		QFontMetricsF const metrics(font);
		auto const text_rect = metrics.boundingRect(text).adjusted(-5, -3, 5, 3);
		QRectF box(label_pos.x() - text_rect.width() / 2.0, label_pos.y() - text_rect.height() - 10.0,
		           text_rect.width(), text_rect.height());
		painter->setPen(QPen(QColor(200, 30, 30), 1.0));
		painter->setBrush(QColor(255, 255, 255, 230));
		painter->drawRoundedRect(box, 4.0, 4.0);
		painter->setPen(QColor(30, 30, 30));
		painter->drawText(box, Qt::AlignCenter, text);
	}
	
	painter->restore();
}

int MeasureTool::updateDirtyRectImpl(QRectF& rect)
{
	if (has_segment)
	{
		rectIncludeSafe(rect, QPointF(p1.x(), p1.y()));
		rectIncludeSafe(rect, QPointF(p2.x(), p2.y()));
		rectIncludeSafe(rect, QPointF((p1.x() + p2.x()) / 2.0, (p1.y() + p2.y()) / 2.0));
	}
	for (auto const& point : curve)
		rectIncludeSafe(rect, QPointF(point.x(), point.y()));
	if (building)
		rectIncludeSafe(rect, QPointF(cur_pos_map.x(), cur_pos_map.y()));
	return dirty_border_px;
}

}  // namespace OpenOrienteering
