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


#ifndef OPENORIENTEERING_MEASURE_TOOL_H
#define OPENORIENTEERING_MEASURE_TOOL_H

#include <QObject>
#include <QPoint>
#include <QVector>

#include "core/map_coord.h"
#include "tools/tool_base.h"

class QAction;
class QKeyEvent;
class QMouseEvent;
class QPainter;
class QRectF;

namespace OpenOrienteering {

class MapEditorController;
class MapWidget;


/**
 * Interactive ruler tool.
 *
 * Supports a straight segment created by dragging or by two clicks,
 * moving the segment, dragging its endpoints, and an optional freehand
 * curve (Shift + drag). Distances are reported in real-world meters.
 */
class MeasureTool : public MapEditorToolBase
{
	Q_OBJECT
public:
	explicit MeasureTool(MapEditorController* editor, QAction* tool_action = nullptr);
	~MeasureTool() override;
	
	/// Measured length in map millimeters.
	double measuredDistance() const;
	/// Measured length in real-world meters.
	double realDistanceMeters() const;
	
	bool hasMeasurement() const;
	
	/// Clears the current measurement.
	void clearMeasurement();
	
signals:
	void measurementChanged();
	
protected:
	void updateStatusText() override;
	void objectSelectionChangedImpl() override;
	
	void clickPress() override;
	void clickRelease() override;
	void dragStart() override;
	void dragMove() override;
	void dragFinish() override;
	void dragCanceled() override;
	bool keyPress(QKeyEvent* event) override;
	
	bool mousePressEvent(QMouseEvent* event, const MapCoordF& map_coord, MapWidget* widget) override;
	bool mouseReleaseEvent(QMouseEvent* event, const MapCoordF& map_coord, MapWidget* widget) override;
	
	void drawImpl(QPainter* painter, MapWidget* widget) override;
	int updateDirtyRectImpl(QRectF& rect) override;
	
private:
	enum class DragKind
	{
		None,
		StartNew,
		HandleStart,
		HandleEnd,
		Body,
		Curve
	};
	
	QPointF viewportPoint(MapWidget* widget, const MapCoordF& pos) const;
	void notifyChanged();
	
	MapCoordF p1;
	MapCoordF p2;
	bool has_segment = false;
	bool building = false;
	
	QVector<MapCoordF> curve;
	bool curve_active = false;
	
	DragKind drag_kind = DragKind::None;
	MapCoordF drag_offset1;
	MapCoordF drag_offset2;
	
	QPoint right_press_pos;
};


}  // namespace OpenOrienteering

#endif
